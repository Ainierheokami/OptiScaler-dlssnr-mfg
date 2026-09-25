// Writes out the frames this pass is arguing about, so questions get settled by measurement.
//
// Every comparison so far has been two separate video captures: different camera paths, different
// exposure, and H.264 in between throwing away exactly the high-frequency temporal detail the argument
// is about. Normalising for all that leaves conclusions that need hedging.
//
// This captures the same frames twice instead. The pass already holds the frame as the upscaler produced
// it and the frame after the model's edit, so both are written for the same run of consecutive frames --
// a perfect control, with nothing varying but the thing under test. Flicker in one against flicker in
// the other is then a direct answer rather than an inference.
//
// Raw, because a codec is the confound. A manifest alongside says how to read them.

#pragma once

#include <windows.h>
#include <d3d12.h>

#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace capture
{
// Bounded on purpose: this writes hundreds of megabytes and must not be able to fill a drive. Each run
// overwrites the last.
constexpr unsigned int kMaxFrames = 8;

struct Shot
{
    ID3D12Resource* readback = nullptr;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout = {};
    unsigned long long bytes = 0;
};

enum class RecordResult
{
    Ignored,
    Captured,
    DescriptorMismatch,
    InvalidCandidate
};

// Captures a run of consecutive frames of two images at once.
class FrameCapture
{
  public:
    // Asks for a capture. Ignored if one is already running.
    void request(unsigned int frames)
    {
        if (active_)
            return;

        wanted_ = frames > kMaxFrames ? kMaxFrames : frames;
        captured_ = 0;
        descriptorMismatchReported_ = false;
        failureReason_.clear();
        beforeDesc_ = {};
        afterDesc_ = {};
        active_ = wanted_ > 0;
    }

    bool isActive() const { return active_; }
    unsigned int progress() const { return captured_; }
    const D3D12_RESOURCE_DESC& capturedBeforeDesc() const { return beforeDesc_; }
    const D3D12_RESOURCE_DESC& capturedAfterDesc() const { return afterDesc_; }
    const char* failureReason() const { return failureReason_.c_str(); }

    // Records copies of both images for this frame. Both must be in the state given.
    // No D3D12 command is recorded until both candidates and both readback footprints have been
    // validated. Capture is diagnostic-only: an invalid candidate disables capture for this session,
    // but never changes the NR render path.
    RecordResult record(ID3D12GraphicsCommandList* cmd, ID3D12Device* device, ID3D12Resource* before,
                        D3D12_RESOURCE_STATES beforeState, ID3D12Resource* after,
                        D3D12_RESOURCE_STATES afterState)
    {
        if (!active_)
            return RecordResult::Ignored;

        if (cmd == nullptr || device == nullptr || before == nullptr || after == nullptr)
            return disable("the command list, device, or capture resource is null");

        // Recording stops the moment the run is complete, and does not resume until write() has
        // released everything. ready_ is acted on several frames later because the caller has to let
        // the GPU finish with these copies before mapping them.
        if (ready_ || captured_ >= wanted_)
            return RecordResult::Ignored;

        if (!validState(beforeState) || !validState(afterState))
            return disable("the capture resource state contains unsupported D3D12 state bits");

        CopyPlan beforePlan = {};
        CopyPlan afterPlan = {};
        const char* reason = nullptr;
        if (!buildPlan(device, before, beforePlan, reason) ||
            !buildPlan(device, after, afterPlan, reason))
        {
            return disable(reason);
        }

        if (!beforeShots_.empty() &&
            (!sameCopyShape(beforeDesc_, beforePlan.desc) || !sameCopyShape(afterDesc_, afterPlan.desc)))
        {
            // The same command list can contain NR passes at different resolutions (for example,
            // pre-SR and post-SR). A placed footprint is tied to the descriptor used to create it;
            // reusing it for the other pass records an invalid CopyTextureRegion command. Keep the
            // capture alive and wait for the next pass with the original shape instead.
            if (!descriptorMismatchReported_)
            {
                descriptorMismatchReported_ = true;
                return RecordResult::DescriptorMismatch;
            }
            return RecordResult::Ignored;
        }

        if (!ensure(device, beforePlan, afterPlan))
            return disable(failureReason_.empty() ? "readback allocation failed" : failureReason_.c_str());

        // ensure() sizes the vectors to wanted_. Belt and braces: an index into them is never taken
        // on trust again.
        if (captured_ >= beforeShots_.size() || captured_ >= afterShots_.size())
            return disable("the capture readback slot is out of range");

        // Validate the actual readback resources immediately before the first command. This also
        // protects against a partially-created vector or a buffer whose footprint does not cover the
        // complete source subresource.
        if (!fitsShot(beforePlan, beforeShots_[captured_]) ||
            !fitsShot(afterPlan, afterShots_[captured_]))
        {
            return disable("the readback buffer does not cover the complete texture footprint");
        }

        if (!copy(cmd, before, beforeState, beforeShots_[captured_]) ||
            !copy(cmd, after, afterState, afterShots_[captured_]))
        {
            return disable("the capture copy could not be validated");
        }
        ++captured_;

        if (captured_ >= wanted_)
            ready_ = true;

        return RecordResult::Captured;
    }

    // True once every frame has been copied and the GPU has been waited for. The caller does the waiting,
    // since it owns the fence.
    bool readyToWrite() const { return ready_; }

    // Writes what was captured and releases everything. Returns the directory, or an empty string.
    std::string write(const std::filesystem::path& directory)
    {
        if (!ready_)
            return {};

        // A dark frame -- a menu, a loading screen -- measures nothing. Discard the run and quietly
        // re-arm for the same length, so the set that finally lands is of actual gameplay.
        if (captured_ > 0 && isDark(beforeShots_[0]))
        {
            const unsigned int frames = wanted_;
            release();
            request(frames);
            return {};
        }

        std::error_code ec;
        std::filesystem::create_directories(directory, ec);

        for (unsigned int i = 0; i < captured_; ++i)
        {
            dump(directory, "before", i, beforeShots_[i]);
            dump(directory, "after", i, afterShots_[i]);
        }

        writeManifest(directory);
        release();
        return directory.string();
    }

    void release()
    {
        releaseShots(beforeShots_);
        releaseShots(afterShots_);
        active_ = false;
        ready_ = false;
        captured_ = 0;
        wanted_ = 0;
        beforeDesc_ = {};
        afterDesc_ = {};
        descriptorMismatchReported_ = false;
        failureReason_.clear();
    }

  private:
    struct CopyPlan
    {
        D3D12_RESOURCE_DESC desc = {};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout = {};
        unsigned int numRows = 0;
        unsigned long long rowBytes = 0;
        unsigned long long bytes = 0;
    };

    static bool validState(D3D12_RESOURCE_STATES state)
    {
        constexpr unsigned int knownStates =
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_INDEX_BUFFER) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_RENDER_TARGET) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_UNORDERED_ACCESS) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_DEPTH_WRITE) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_DEPTH_READ) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_STREAM_OUT) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_COPY_DEST) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_COPY_SOURCE) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_RESOLVE_DEST) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_RESOLVE_SOURCE) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE) |
            static_cast<unsigned int>(D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE);
        return (static_cast<unsigned int>(state) & ~knownStates) == 0;
    }

    static bool isDepthOrStencil(DXGI_FORMAT f)
    {
        switch (f)
        {
        case DXGI_FORMAT_D16_UNORM:
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
        case DXGI_FORMAT_D32_FLOAT:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        case DXGI_FORMAT_R24G8_TYPELESS:
        case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
        case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
        case DXGI_FORMAT_R32G8X24_TYPELESS:
        case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
        case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT:
            return true;
        default:
            return false;
        }
    }

    static bool isPlanar(DXGI_FORMAT f)
    {
        switch (f)
        {
        case DXGI_FORMAT_NV12:
        case DXGI_FORMAT_P010:
        case DXGI_FORMAT_P016:
        case DXGI_FORMAT_420_OPAQUE:
        case DXGI_FORMAT_NV11:
            return true;
        default:
            return false;
        }
    }

    static bool isTypeless(DXGI_FORMAT f)
    {
        switch (f)
        {
        case DXGI_FORMAT_R32G32B32A32_TYPELESS:
        case DXGI_FORMAT_R32G32B32_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R32G32_TYPELESS:
        case DXGI_FORMAT_R32G8X24_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R16G16_TYPELESS:
        case DXGI_FORMAT_R32_TYPELESS:
        case DXGI_FORMAT_R8G8_TYPELESS:
        case DXGI_FORMAT_R16_TYPELESS:
        case DXGI_FORMAT_R8_TYPELESS:
        case DXGI_FORMAT_R24G8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
            return true;
        default:
            return false;
        }
    }

    static bool sameCopyShape(const D3D12_RESOURCE_DESC& a, const D3D12_RESOURCE_DESC& b)
    {
        return a.Dimension == b.Dimension && a.Alignment == b.Alignment && a.Width == b.Width &&
               a.Height == b.Height && a.DepthOrArraySize == b.DepthOrArraySize &&
               a.MipLevels == b.MipLevels && a.Format == b.Format &&
               a.SampleDesc.Count == b.SampleDesc.Count &&
               a.SampleDesc.Quality == b.SampleDesc.Quality && a.Layout == b.Layout &&
               a.Flags == b.Flags;
    }

    static bool sameFootprint(const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& a,
                              const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& b)
    {
        return a.Offset == b.Offset && a.Footprint.Format == b.Footprint.Format &&
               a.Footprint.Width == b.Footprint.Width && a.Footprint.Height == b.Footprint.Height &&
               a.Footprint.Depth == b.Footprint.Depth && a.Footprint.RowPitch == b.Footprint.RowPitch;
    }

    static void releaseShots(std::vector<Shot>& shots)
    {
        for (auto& shot : shots)
        {
            if (shot.readback != nullptr)
                shot.readback->Release();
            shot.readback = nullptr;
        }
        shots.clear();
    }

    static bool buildPlan(ID3D12Device* device, ID3D12Resource* resource, CopyPlan& plan,
                          const char*& reason)
    {
        if (device == nullptr || resource == nullptr)
        {
            reason = "the capture device or resource is null";
            return false;
        }

        const D3D12_RESOURCE_DESC source = resource->GetDesc();
        if (source.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D)
        {
            reason = "the capture resource is not a 2D texture";
            return false;
        }
        if (source.Width == 0 || source.Height == 0)
        {
            reason = "the capture resource has zero dimensions";
            return false;
        }
        if (source.DepthOrArraySize != 1 || source.MipLevels != 1)
        {
            reason = "the capture resource is an array or has multiple mip levels";
            return false;
        }
        if (source.SampleDesc.Count != 1 || source.SampleDesc.Quality != 0)
        {
            reason = "multisample capture resources are not supported";
            return false;
        }
        if ((source.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) != 0)
        {
            reason = "depth/stencil capture resources are not supported";
            return false;
        }
        if (source.Layout != D3D12_TEXTURE_LAYOUT_UNKNOWN)
        {
            reason = "the capture resource uses an unsupported texture layout";
            return false;
        }

        const DXGI_FORMAT copyFormat = TypedForCopy(source.Format);
        if (copyFormat == DXGI_FORMAT_UNKNOWN || isDepthOrStencil(source.Format) ||
            isDepthOrStencil(copyFormat) || isPlanar(source.Format) || isPlanar(copyFormat) ||
            (isTypeless(source.Format) && copyFormat == source.Format))
        {
            reason = "the capture resource format cannot be copied safely";
            return false;
        }

        D3D12_RESOURCE_DESC typed = source;
        typed.Format = copyFormat;

        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout = {};
        unsigned int numRows = 0;
        unsigned long long rowBytes = 0;
        unsigned long long total = 0;
        device->GetCopyableFootprints(&typed, 0, 1, 0, &layout, &numRows, &rowBytes, &total);

        if (total == 0 || numRows == 0 || rowBytes == 0 || layout.Footprint.Depth != 1 ||
            layout.Footprint.RowPitch == 0 || layout.Footprint.RowPitch < rowBytes)
        {
            reason = "D3D12 returned an invalid texture footprint";
            return false;
        }

        const unsigned long long rowPitch = layout.Footprint.RowPitch;
        if (rowPitch > std::numeric_limits<unsigned long long>::max() / numRows)
        {
            reason = "the texture footprint size overflowed";
            return false;
        }
        const unsigned long long footprintBytes = rowPitch * numRows;
        if (layout.Offset > std::numeric_limits<unsigned long long>::max() - footprintBytes ||
            layout.Offset + footprintBytes > total ||
            total > static_cast<unsigned long long>(std::numeric_limits<SIZE_T>::max()))
        {
            reason = "the readback footprint is not covered by its allocation";
            return false;
        }

        plan.desc = typed;
        plan.layout = layout;
        plan.numRows = numRows;
        plan.rowBytes = rowBytes;
        plan.bytes = total;
        reason = nullptr;
        return true;
    }

    static bool fitsShot(const CopyPlan& plan, const Shot& shot)
    {
        if (shot.readback == nullptr || shot.bytes < plan.bytes || !sameFootprint(shot.layout, plan.layout))
            return false;

        const D3D12_RESOURCE_DESC desc = shot.readback->GetDesc();
        return desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && desc.Width >= plan.bytes &&
               desc.Height == 1 && desc.DepthOrArraySize == 1 && desc.MipLevels == 1 &&
               desc.Format == DXGI_FORMAT_UNKNOWN && desc.SampleDesc.Count == 1 &&
               desc.Layout == D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    }

    bool ensure(ID3D12Device* device, const CopyPlan& beforePlan, const CopyPlan& afterPlan)
    {
        if (!beforeShots_.empty())
            return true;

        std::vector<Shot> beforeShots;
        std::vector<Shot> afterShots;
        try
        {
            beforeShots.resize(wanted_);
            afterShots.resize(wanted_);
        }
        catch (...)
        {
            failureReason_ = "the capture readback vectors could not be allocated";
            return false;
        }

        const char* reason = nullptr;
        for (unsigned int i = 0; i < wanted_; ++i)
        {
            if (!alloc(device, beforePlan, beforeShots[i], reason) ||
                !alloc(device, afterPlan, afterShots[i], reason))
            {
                releaseShots(beforeShots);
                releaseShots(afterShots);
                failureReason_ = reason != nullptr ? reason : "a capture readback buffer could not be allocated";
                return false;
            }
        }

        beforeDesc_ = beforePlan.desc;
        afterDesc_ = afterPlan.desc;
        beforeShots_ = std::move(beforeShots);
        afterShots_ = std::move(afterShots);
        return true;
    }

    static bool alloc(ID3D12Device* device, const CopyPlan& plan, Shot& shot, const char*& reason)
    {
        if (device == nullptr || plan.bytes == 0)
        {
            reason = "the capture readback allocation has no device or size";
            return false;
        }

        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_READBACK;

        D3D12_RESOURCE_DESC buf = {};
        buf.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buf.Width = plan.bytes;
        buf.Height = 1;
        buf.DepthOrArraySize = 1;
        buf.MipLevels = 1;
        buf.Format = DXGI_FORMAT_UNKNOWN;
        buf.SampleDesc.Count = 1;
        buf.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        const HRESULT result = device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&shot.readback));
        if (FAILED(result) || shot.readback == nullptr)
        {
            reason = "D3D12 could not allocate the capture readback buffer";
            shot.readback = nullptr;
            return false;
        }

        shot.layout = plan.layout;
        shot.bytes = plan.bytes;
        return true;
    }

    static DXGI_FORMAT TypedForCopy(DXGI_FORMAT f)
    {
        switch (f)
        {
        case DXGI_FORMAT_R32G32B32A32_TYPELESS:
            return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case DXGI_FORMAT_R32G32B32_TYPELESS:
            return DXGI_FORMAT_R32G32B32_FLOAT;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case DXGI_FORMAT_R32G32_TYPELESS:
            return DXGI_FORMAT_R32G32_FLOAT;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
            return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R16G16_TYPELESS:
            return DXGI_FORMAT_R16G16_FLOAT;
        case DXGI_FORMAT_R32_TYPELESS:
            return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R8G8_TYPELESS:
            return DXGI_FORMAT_R8G8_UNORM;
        case DXGI_FORMAT_R8_TYPELESS:
            return DXGI_FORMAT_R8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
            return DXGI_FORMAT_B8G8R8X8_UNORM;
        default:
            return f;
        }
    }

    static bool copy(ID3D12GraphicsCommandList* cmd, ID3D12Resource* src, D3D12_RESOURCE_STATES state,
                     const Shot& shot)
    {
        if (cmd == nullptr || src == nullptr || shot.readback == nullptr || shot.bytes == 0)
            return false;

        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = src;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = state;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;

        const bool needsTransition = state != D3D12_RESOURCE_STATE_COPY_SOURCE;

        if (needsTransition)
            cmd->ResourceBarrier(1, &b);

        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = shot.readback;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = shot.layout;

        D3D12_TEXTURE_COPY_LOCATION source = {};
        source.pResource = src;
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        source.SubresourceIndex = 0;

        cmd->CopyTextureRegion(&dst, 0, 0, 0, &source, nullptr);

        if (needsTransition)
        {
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            b.Transition.StateAfter = state;
            cmd->ResourceBarrier(1, &b);
        }
        return true;
    }

    RecordResult disable(const char* reason)
    {
        const std::string message = reason != nullptr ? reason : "the capture candidate is invalid";
        releaseShots(beforeShots_);
        releaseShots(afterShots_);
        active_ = false;
        ready_ = false;
        captured_ = 0;
        wanted_ = 0;
        descriptorMismatchReported_ = false;
        failureReason_ = message;
        return RecordResult::InvalidCandidate;
    }

    // Mean byte value across the image, sampled sparsely. Correct for 8-bit and 10-bit surfaces;
    // float surfaces of dark content read higher, which only means a float capture is never discarded.
    static bool isDark(Shot& shot)
    {
        if (shot.readback == nullptr || shot.bytes == 0)
            return false;

        void* mapped = nullptr;
        D3D12_RANGE range = { 0, (SIZE_T) shot.bytes };

        if (FAILED(shot.readback->Map(0, &range, &mapped)) || mapped == nullptr)
            return false;

        const unsigned char* p = (const unsigned char*) mapped;
        unsigned long long total = 0;
        unsigned long long count = 0;

        for (unsigned long long i = 0; i < shot.bytes; i += 1021)
        {
            total += p[i];
            ++count;
        }

        D3D12_RANGE written = { 0, 0 };
        shot.readback->Unmap(0, &written);
        return count > 0 && total / count < 4;
    }

    static void dump(const std::filesystem::path& dir, const char* which, unsigned int index, Shot& shot)
    {
        if (shot.readback == nullptr)
            return;

        void* mapped = nullptr;
        D3D12_RANGE range = { 0, (SIZE_T) shot.bytes };

        if (FAILED(shot.readback->Map(0, &range, &mapped)) || mapped == nullptr)
            return;

        char name[64];
        std::snprintf(name, sizeof(name), "%s_%02u.raw", which, index);
        const auto path = dir / name;

        if (std::FILE* f = _wfopen(path.wstring().c_str(), L"wb"))
        {
            std::fwrite(mapped, 1, (size_t) shot.bytes, f);
            std::fclose(f);
        }

        D3D12_RANGE written = { 0, 0 };
        shot.readback->Unmap(0, &written);
    }

    void writeManifest(const std::filesystem::path& dir)
    {
        const auto path = dir / "manifest.txt";

        if (std::FILE* f = _wfopen(path.wstring().c_str(), L"wt"))
        {
            std::fprintf(f, "frames %u\n", captured_);
            std::fprintf(f, "before width %llu height %u format %d rowPitch %u\n",
                         (unsigned long long) beforeDesc_.Width, beforeDesc_.Height,
                         (int) beforeDesc_.Format,
                         beforeShots_.empty() ? 0 : beforeShots_[0].layout.Footprint.RowPitch);
            std::fprintf(f, "after width %llu height %u format %d rowPitch %u\n",
                         (unsigned long long) afterDesc_.Width, afterDesc_.Height, (int) afterDesc_.Format,
                         afterShots_.empty() ? 0 : afterShots_[0].layout.Footprint.RowPitch);
            std::fprintf(f, "\nbefore_NN.raw is the frame as the upscaler produced it.\n");
            std::fprintf(f, "after_NN.raw is the same frame once the model's edit was applied.\n");
            std::fprintf(f, "Consecutive frames, same run, so the pair is a control.\n");
            std::fclose(f);
        }
    }

    std::vector<Shot> beforeShots_;
    std::vector<Shot> afterShots_;
    D3D12_RESOURCE_DESC beforeDesc_ = {};
    D3D12_RESOURCE_DESC afterDesc_ = {};
    unsigned int wanted_ = 0;
    unsigned int captured_ = 0;
    bool active_ = false;
    bool ready_ = false;
    bool descriptorMismatchReported_ = false;
    std::string failureReason_;
};
} // namespace capture
