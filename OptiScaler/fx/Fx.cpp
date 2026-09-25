#include "pch.h"
#include "Fx.h"

#include <Config.h>
#include <State.h>
#include <misc/IdentifyGpu.h>

#include <d3d12.h>
#include <include/d3dx/d3dx12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>

#include <shaders/fx/precompile/FX_Shader.h>

namespace Fx
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr size_t kSlotCount = 4;
constexpr UINT kConstantBufferSize = 256;
constexpr UINT kThreadGroupSize = 8;

struct alignas(256) FxConstants
{
    float Resolution[2] {};
    float Intensity = 1.0f;
    float Brightness = 0.0f;

    float Exposure = 0.0f;
    float Contrast = 0.0f;
    float Saturation = 0.0f;
    float HueShift = 0.0f;

    float Temperature = 0.0f;
    float Tint = 0.0f;
    float Shadows = 0.0f;
    float Midtones = 0.0f;

    float Highlights = 0.0f;
    float Whites = 0.0f;
    float Blacks = 0.0f;
    float Vignette = 0.0f;

    float Sharpen = 0.0f;
    float FilmGrain = 0.0f;
    float ChromaticAberration = 0.0f;
    float Vibrance = 0.0f;
    float Clarity = 0.0f;
    float Texture = 0.0f;
    float Dehaze = 0.0f;
    float Blur = 0.0f;
    float Bloom = 0.0f;
    float Denoise = 0.0f;
    float FrameSeed = 0.0f;
    float TemporalSmoothing = 0.0f;
    float HistoryValid = 0.0f;

    float InvResolution[2] {};
    float Padding[2] {};
};
static_assert(sizeof(FxConstants) == kConstantBufferSize);

struct Slot
{
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> input;
    ComPtr<ID3D12Resource> output;
    ComPtr<ID3D12Resource> constants;
    ComPtr<ID3D12DescriptorHeap> descriptors;

    UINT64 fenceValue = 0;
    UINT width = 0;
    UINT height = 0;
    DXGI_FORMAT resourceFormat = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT viewFormat = DXGI_FORMAT_UNKNOWN;

    void ReleaseCommands()
    {
        commands.Reset();
        allocator.Reset();
    }

    void ReleaseAll()
    {
        commands.Reset();
        allocator.Reset();
        fence.Reset();
        input.Reset();
        output.Reset();
        constants.Reset();
        descriptors.Reset();
        fenceValue = 0;
        width = 0;
        height = 0;
        resourceFormat = DXGI_FORMAT_UNKNOWN;
        viewFormat = DXGI_FORMAT_UNKNOWN;
    }
};

struct Runtime
{
    std::mutex mutex;
    ComPtr<ID3D12Device> device;
    ComPtr<IUnknown> commandQueueIdentity;
    ComPtr<ID3D12RootSignature> rootSignature;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12Resource> history;
    std::array<Slot, kSlotCount> slots;
    UINT historyWidth = 0;
    UINT historyHeight = 0;
    DXGI_FORMAT historyResourceFormat = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT historyViewFormat = DXGI_FORMAT_UNKNOWN;
    UINT64 nextFenceValue = 0;
    UINT64 frameCounter = 0;
    std::string status;
    bool historyValid = false;
    bool disabled = false;
};

Runtime& GetRuntime()
{
    static Runtime runtime;
    return runtime;
}

void SetStatus(Runtime& runtime, const char* message)
{
    if (runtime.status != message)
    {
        runtime.status = message;
        LOG_INFO("FX finished picture: {}", message);
    }
}

bool HasEffectSettings()
{
    const auto* config = Config::Instance();
    if (config == nullptr || !config->FxEnabled.value_or_default())
        return false;

    if (config->FxIntensity.value_or_default() <= 0.0001f)
        return false;

    constexpr float epsilon = 0.0001f;
    return std::abs(config->FxBrightness.value_or_default()) > epsilon ||
           std::abs(config->FxExposure.value_or_default()) > epsilon ||
           std::abs(config->FxContrast.value_or_default()) > epsilon ||
           std::abs(config->FxSaturation.value_or_default()) > epsilon ||
           std::abs(config->FxHueShift.value_or_default()) > epsilon ||
           std::abs(config->FxTemperature.value_or_default()) > epsilon ||
           std::abs(config->FxTint.value_or_default()) > epsilon ||
           std::abs(config->FxShadows.value_or_default()) > epsilon ||
           std::abs(config->FxMidtones.value_or_default()) > epsilon ||
           std::abs(config->FxHighlights.value_or_default()) > epsilon ||
           std::abs(config->FxWhites.value_or_default()) > epsilon ||
           std::abs(config->FxBlacks.value_or_default()) > epsilon ||
           std::abs(config->FxVignette.value_or_default()) > epsilon ||
           std::abs(config->FxSharpen.value_or_default()) > epsilon ||
           std::abs(config->FxFilmGrain.value_or_default()) > epsilon ||
           std::abs(config->FxChromaticAberration.value_or_default()) > epsilon ||
           std::abs(config->FxVibrance.value_or_default()) > epsilon ||
           std::abs(config->FxClarity.value_or_default()) > epsilon ||
           std::abs(config->FxTexture.value_or_default()) > epsilon ||
           std::abs(config->FxDehaze.value_or_default()) > epsilon ||
           std::abs(config->FxBlur.value_or_default()) > epsilon ||
           std::abs(config->FxBloom.value_or_default()) > epsilon ||
           std::abs(config->FxDenoise.value_or_default()) > epsilon;
}

bool ResolveFormat(DXGI_FORMAT resourceFormat, DXGI_FORMAT& viewFormat)
{
    switch (resourceFormat)
    {
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        viewFormat = DXGI_FORMAT_R10G10B10A2_UNORM;
        return true;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        viewFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
        return true;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        viewFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
        return true;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        viewFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
        return true;
    default:
        viewFormat = DXGI_FORMAT_UNKNOWN;
        return false;
    }
}

bool HasRequiredFormatSupport(ID3D12Device* device, DXGI_FORMAT format)
{
    if (device == nullptr || format == DXGI_FORMAT_UNKNOWN)
        return false;

    D3D12_FEATURE_DATA_FORMAT_SUPPORT support { format };
    const HRESULT result = device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support));
    if (FAILED(result))
    {
        LOG_WARN("FX: CheckFeatureSupport failed for format {}: {:08X}", static_cast<int>(format),
                 static_cast<unsigned>(result));
        return false;
    }

    const auto required1 = D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_SHADER_LOAD;
    const auto required2 = D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE;
    return (support.Support1 & required1) == required1 && (support.Support2 & required2) != 0;
}

bool IsFenceComplete(const Slot& slot)
{
    if (!slot.fence || slot.fenceValue == 0)
        return true;

    const UINT64 completed = slot.fence->GetCompletedValue();
    return completed != UINT64_MAX && completed >= slot.fenceValue;
}

void Transition(ID3D12GraphicsCommandList* commands, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    if (commands == nullptr || resource == nullptr || before == after)
        return;

    D3D12_RESOURCE_BARRIER barrier {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    commands->ResourceBarrier(1, &barrier);
}

HRESULT CreateRootSignature(ID3D12Device* device, ID3D12RootSignature** rootSignature)
{
    if (device == nullptr || rootSignature == nullptr)
        return E_INVALIDARG;

    D3D12_DESCRIPTOR_RANGE ranges[3] {};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = 2;
    ranges[0].BaseShaderRegister = 0;
    ranges[0].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = 1;
    ranges[1].BaseShaderRegister = 0;
    ranges[1].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
    ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
    ranges[2].NumDescriptors = 1;
    ranges[2].BaseShaderRegister = 0;
    ranges[2].OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER parameter {};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable.NumDescriptorRanges = _countof(ranges);
    parameter.DescriptorTable.pDescriptorRanges = ranges;

    D3D12_ROOT_SIGNATURE_DESC description {};
    description.NumParameters = 1;
    description.pParameters = &parameter;
    description.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    ComPtr<ID3DBlob> signature;
    ComPtr<ID3DBlob> errors;
    HRESULT result = D3D12SerializeRootSignature(&description, D3D_ROOT_SIGNATURE_VERSION_1,
                                                  &signature, &errors);
    if (FAILED(result))
    {
        if (errors != nullptr)
            LOG_ERROR("FX: root signature serialization failed: {}", static_cast<const char*>(errors->GetBufferPointer()));
        return result;
    }

    return device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                       IID_PPV_ARGS(rootSignature));
}

HRESULT CreateTexture(ID3D12Device* device, const D3D12_RESOURCE_DESC& sourceDesc,
                      D3D12_RESOURCE_FLAGS flags, ID3D12Resource** resource)
{
    if (device == nullptr || resource == nullptr)
        return E_INVALIDARG;

    D3D12_RESOURCE_DESC description = sourceDesc;
    description.Flags = flags;

    D3D12_HEAP_PROPERTIES heap {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;

    return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                                           D3D12_RESOURCE_STATE_COMMON, nullptr,
                                           IID_PPV_ARGS(resource));
}

HRESULT CreateDescriptors(ID3D12Device* device, Slot& slot, ID3D12Resource* history)
{
    if (device == nullptr || history == nullptr)
        return E_INVALIDARG;

    D3D12_DESCRIPTOR_HEAP_DESC heapDescription {};
    heapDescription.NumDescriptors = 4;
    heapDescription.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDescription.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

    HRESULT result = device->CreateDescriptorHeap(&heapDescription, IID_PPV_ARGS(&slot.descriptors));
    if (FAILED(result))
        return result;

    const UINT descriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpu = slot.descriptors->GetCPUDescriptorHandleForHeapStart();

    D3D12_SHADER_RESOURCE_VIEW_DESC srv {};
    srv.Format = slot.viewFormat;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    device->CreateShaderResourceView(slot.input.Get(), &srv, cpu);

    cpu.ptr += descriptorSize;
    device->CreateShaderResourceView(history, &srv, cpu);

    cpu.ptr += descriptorSize;
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav {};
    uav.Format = slot.viewFormat;
    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    device->CreateUnorderedAccessView(slot.output.Get(), nullptr, &uav, cpu);

    cpu.ptr += descriptorSize;
    D3D12_CONSTANT_BUFFER_VIEW_DESC cbv {};
    cbv.BufferLocation = slot.constants->GetGPUVirtualAddress();
    cbv.SizeInBytes = kConstantBufferSize;
    device->CreateConstantBufferView(&cbv, cpu);

    return S_OK;
}

bool CreateSlot(ID3D12Device* device, const D3D12_RESOURCE_DESC& sourceDesc,
                DXGI_FORMAT viewFormat, ID3D12Resource* history, Slot& slot)
{
    if (device == nullptr)
        return false;

    if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&slot.fence))) ||
        FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator))) ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot.allocator.Get(), nullptr,
                                          IID_PPV_ARGS(&slot.commands))))
    {
        slot.ReleaseAll();
        return false;
    }

    HRESULT result = slot.commands->Close();
    if (FAILED(result))
    {
        LOG_ERROR("FX: initial command list Close failed: {:08X}", static_cast<unsigned>(result));
        slot.ReleaseAll();
        return false;
    }

    result = CreateTexture(device, sourceDesc, D3D12_RESOURCE_FLAG_NONE, &slot.input);
    if (FAILED(result))
    {
        LOG_ERROR("FX: input texture creation failed: {:08X}", static_cast<unsigned>(result));
        slot.ReleaseAll();
        return false;
    }

    result = CreateTexture(device, sourceDesc, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, &slot.output);
    if (FAILED(result))
    {
        LOG_ERROR("FX: output texture creation failed: {:08X}", static_cast<unsigned>(result));
        slot.ReleaseAll();
        return false;
    }

    D3D12_RESOURCE_DESC constantDescription = CD3DX12_RESOURCE_DESC::Buffer(kConstantBufferSize);
    D3D12_HEAP_PROPERTIES uploadHeap {};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
    uploadHeap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    uploadHeap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    result = device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &constantDescription,
                                             D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                             IID_PPV_ARGS(&slot.constants));
    if (FAILED(result))
    {
        LOG_ERROR("FX: constant buffer creation failed: {:08X}", static_cast<unsigned>(result));
        slot.ReleaseAll();
        return false;
    }

    slot.width = static_cast<UINT>(sourceDesc.Width);
    slot.height = sourceDesc.Height;
    slot.resourceFormat = sourceDesc.Format;
    slot.viewFormat = viewFormat;
    result = CreateDescriptors(device, slot, history);
    if (FAILED(result))
    {
        LOG_ERROR("FX: descriptor creation failed: {:08X}", static_cast<unsigned>(result));
        slot.ReleaseAll();
        return false;
    }

    slot.input->SetName(L"FX_Input");
    slot.output->SetName(L"FX_Output");
    slot.constants->SetName(L"FX_Constants");
    slot.commands->SetName(L"FX_CommandList");
    return true;
}

bool EnsureRuntime(Runtime& runtime, ID3D12Device* device, ID3D12CommandQueue* queue)
{
    if (runtime.disabled || device == nullptr || queue == nullptr)
        return false;

    ComPtr<IUnknown> commandQueueIdentity;
    HRESULT result = queue->QueryInterface(IID_PPV_ARGS(&commandQueueIdentity));
    if (FAILED(result) || commandQueueIdentity == nullptr)
    {
        SetStatus(runtime, "Could not identify the presentation queue; FX skipped.");
        LOG_WARN("FX: presentation queue does not expose IUnknown: {:08X}", static_cast<unsigned>(result));
        return false;
    }

    if (runtime.device != nullptr && runtime.device.Get() != device)
    {
        runtime.disabled = true;
        SetStatus(runtime, "The graphics device changed; FX is disabled until restart.");
        LOG_WARN("FX: graphics device changed while the runtime was active");
        return false;
    }

    if (runtime.commandQueueIdentity != nullptr &&
        runtime.commandQueueIdentity.Get() != commandQueueIdentity.Get())
    {
        runtime.disabled = true;
        SetStatus(runtime, "The presentation queue changed; FX is disabled until restart.");
        LOG_WARN("FX: presentation command queue changed while the runtime was active");
        return false;
    }

    if (runtime.device == nullptr)
    {
        runtime.device = device;
        runtime.commandQueueIdentity = commandQueueIdentity;
        result = CreateRootSignature(device, &runtime.rootSignature);
        if (FAILED(result))
        {
            runtime.disabled = true;
            SetStatus(runtime, "Could not create the FX root signature.");
            LOG_ERROR("FX: CreateRootSignature failed: {:08X}", static_cast<unsigned>(result));
            return false;
        }

        D3D12_COMPUTE_PIPELINE_STATE_DESC pipelineDescription {};
        pipelineDescription.pRootSignature = runtime.rootSignature.Get();
        pipelineDescription.CS.pShaderBytecode = FX_cso;
        pipelineDescription.CS.BytecodeLength = sizeof(FX_cso);
        result = device->CreateComputePipelineState(&pipelineDescription, IID_PPV_ARGS(&runtime.pipeline));
        if (FAILED(result))
        {
            runtime.disabled = true;
            SetStatus(runtime, "Could not create the FX pipeline.");
            LOG_ERROR("FX: CreateComputePipelineState failed: {:08X}", static_cast<unsigned>(result));
            return false;
        }

        LOG_INFO("FX: initialized DX12 compute pipeline");
    }

    return true;
}

bool AllSlotsComplete(const Runtime& runtime)
{
    for (const auto& slot : runtime.slots)
    {
        if (!IsFenceComplete(slot))
            return false;
    }

    return true;
}

bool EnsureHistory(Runtime& runtime, ID3D12Device* device, const D3D12_RESOURCE_DESC& sourceDesc,
                   DXGI_FORMAT viewFormat)
{
    const UINT width = static_cast<UINT>(sourceDesc.Width);
    const UINT height = static_cast<UINT>(sourceDesc.Height);
    const bool shapeMatches = runtime.history != nullptr && runtime.historyWidth == width &&
                               runtime.historyHeight == height &&
                               runtime.historyResourceFormat == sourceDesc.Format &&
                               runtime.historyViewFormat == viewFormat;
    if (shapeMatches)
        return true;

    // Do not release a history texture while a previously submitted FX list can still sample or
    // copy it. ResizeBuffers normally waits for the queue, but keeping this guard here also covers
    // games that change the swapchain dimensions without an explicit idle point.
    if (!AllSlotsComplete(runtime))
    {
        SetStatus(runtime, "Waiting for previous FX frames before recreating temporal history.");
        return false;
    }

    runtime.history.Reset();
    runtime.historyValid = false;
    runtime.historyWidth = 0;
    runtime.historyHeight = 0;
    runtime.historyResourceFormat = DXGI_FORMAT_UNKNOWN;
    runtime.historyViewFormat = DXGI_FORMAT_UNKNOWN;

    const HRESULT result = CreateTexture(device, sourceDesc, D3D12_RESOURCE_FLAG_NONE, &runtime.history);
    if (FAILED(result))
    {
        SetStatus(runtime, "Could not allocate temporal FX history; FX skipped.");
        LOG_ERROR("FX: temporal history texture creation failed: {:08X}", static_cast<unsigned>(result));
        return false;
    }

    runtime.history->SetName(L"FX_TemporalHistory");
    runtime.historyWidth = width;
    runtime.historyHeight = height;
    runtime.historyResourceFormat = sourceDesc.Format;
    runtime.historyViewFormat = viewFormat;
    return true;
}

Slot* AcquireSlot(Runtime& runtime, ID3D12Device* device, const D3D12_RESOURCE_DESC& sourceDesc,
                  DXGI_FORMAT viewFormat)
{
    for (auto& slot : runtime.slots)
    {
        if (!IsFenceComplete(slot))
            continue;

        const bool shapeMatches = slot.input != nullptr && slot.output != nullptr &&
                                   slot.width == sourceDesc.Width && slot.height == sourceDesc.Height &&
                                   slot.resourceFormat == sourceDesc.Format && slot.viewFormat == viewFormat;
        if (!shapeMatches)
            slot.ReleaseAll();

        if (slot.commands == nullptr &&
            !CreateSlot(device, sourceDesc, viewFormat, runtime.history.Get(), slot))
        {
            SetStatus(runtime, "Could not allocate an FX frame slot.");
            continue;
        }

        HRESULT result = slot.allocator->Reset();
        if (FAILED(result))
        {
            LOG_ERROR("FX: command allocator Reset failed: {:08X}", static_cast<unsigned>(result));
            slot.ReleaseCommands();
            continue;
        }

        result = slot.commands->Reset(slot.allocator.Get(), nullptr);
        if (FAILED(result))
        {
            LOG_ERROR("FX: command list Reset failed: {:08X}", static_cast<unsigned>(result));
            slot.ReleaseCommands();
            continue;
        }

        return &slot;
    }

    SetStatus(runtime, "Waiting for a previous FX frame to finish; skipping this frame.");
    return nullptr;
}

bool UpdateConstants(Slot& slot, const FxConstants& constants)
{
    D3D12_RANGE readRange { 0, 0 };
    void* mapped = nullptr;
    HRESULT result = slot.constants->Map(0, &readRange, &mapped);
    if (FAILED(result) || mapped == nullptr)
        return false;

    std::memcpy(mapped, &constants, sizeof(constants));
    slot.constants->Unmap(0, nullptr);
    return true;
}

FxConstants ReadConstants(UINT width, UINT height, UINT64 frame, bool historyValid)
{
    const auto* config = Config::Instance();
    FxConstants constants {};
    constants.Resolution[0] = static_cast<float>(width);
    constants.Resolution[1] = static_cast<float>(height);
    constants.InvResolution[0] = 1.0f / static_cast<float>(width);
    constants.InvResolution[1] = 1.0f / static_cast<float>(height);
    constants.Intensity = config->FxIntensity.value_or_default();
    constants.Brightness = config->FxBrightness.value_or_default();
    constants.Exposure = config->FxExposure.value_or_default();
    constants.Contrast = config->FxContrast.value_or_default();
    constants.Saturation = config->FxSaturation.value_or_default();
    constants.HueShift = config->FxHueShift.value_or_default();
    constants.Temperature = config->FxTemperature.value_or_default();
    constants.Tint = config->FxTint.value_or_default();
    constants.Shadows = config->FxShadows.value_or_default();
    constants.Midtones = config->FxMidtones.value_or_default();
    constants.Highlights = config->FxHighlights.value_or_default();
    constants.Whites = config->FxWhites.value_or_default();
    constants.Blacks = config->FxBlacks.value_or_default();
    constants.Vignette = config->FxVignette.value_or_default();
    constants.Sharpen = config->FxSharpen.value_or_default();
    constants.FilmGrain = config->FxFilmGrain.value_or_default();
    constants.ChromaticAberration = config->FxChromaticAberration.value_or_default();
    constants.Vibrance = config->FxVibrance.value_or_default();
    constants.Clarity = config->FxClarity.value_or_default();
    constants.Texture = config->FxTexture.value_or_default();
    constants.Dehaze = config->FxDehaze.value_or_default();
    constants.Blur = config->FxBlur.value_or_default();
    constants.Bloom = config->FxBloom.value_or_default();
    constants.Denoise = config->FxDenoise.value_or_default();
    constants.FrameSeed = static_cast<float>(frame & 0x00ffffffu);
    constants.TemporalSmoothing = std::clamp(config->FxTemporalSmoothing.value_or_default(), 0.0f, 0.90f);
    constants.HistoryValid = historyValid && constants.TemporalSmoothing > 0.0001f ? 1.0f : 0.0f;
    return constants;
}

void RecordAndSubmit(Runtime& runtime, Slot& slot, ID3D12Resource* backBuffer,
                     ID3D12CommandQueue* queue, UINT width, UINT height)
{
    const bool historyAvailable = runtime.history != nullptr;
    const FxConstants constants = ReadConstants(width, height, ++runtime.frameCounter,
                                                 runtime.historyValid && historyAvailable);
    const bool useHistory = historyAvailable && constants.TemporalSmoothing > 0.0001f;
    if (!useHistory)
        runtime.historyValid = false;

    if (!UpdateConstants(slot, constants))
    {
        LOG_ERROR("FX: constant buffer Map failed; command list discarded");
        slot.ReleaseCommands();
        return;
    }

    ID3D12GraphicsCommandList* commands = slot.commands.Get();
    Transition(commands, backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(commands, slot.input.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    commands->CopyResource(slot.input.Get(), backBuffer);
    Transition(commands, slot.input.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    Transition(commands, backBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    Transition(commands, slot.output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (useHistory)
        Transition(commands, runtime.history.Get(), D3D12_RESOURCE_STATE_COMMON,
                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    ID3D12DescriptorHeap* descriptorHeaps[] = { slot.descriptors.Get() };
    commands->SetDescriptorHeaps(_countof(descriptorHeaps), descriptorHeaps);
    commands->SetComputeRootSignature(runtime.rootSignature.Get());
    commands->SetPipelineState(runtime.pipeline.Get());
    commands->SetComputeRootDescriptorTable(0, slot.descriptors->GetGPUDescriptorHandleForHeapStart());
    commands->Dispatch((width + kThreadGroupSize - 1) / kThreadGroupSize,
                       (height + kThreadGroupSize - 1) / kThreadGroupSize, 1);

    Transition(commands, slot.output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
               D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (useHistory)
        Transition(commands, runtime.history.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                   D3D12_RESOURCE_STATE_COPY_DEST);
    Transition(commands, backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
    commands->CopyResource(backBuffer, slot.output.Get());
    if (useHistory)
        commands->CopyResource(runtime.history.Get(), slot.output.Get());
    Transition(commands, backBuffer, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    Transition(commands, slot.output.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    Transition(commands, slot.input.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
               D3D12_RESOURCE_STATE_COMMON);
    if (useHistory)
        Transition(commands, runtime.history.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_COMMON);

    HRESULT result = commands->Close();
    if (FAILED(result))
    {
        // Never submit a command list after Close() reports an error. Discard the list and let a
        // fresh slot command list be created on a later frame instead of propagating bad state to
        // the game's queue.
        LOG_ERROR("FX: command list Close failed: {:08X}; command list was not submitted",
                  static_cast<unsigned>(result));
        SetStatus(runtime, "FX command recording failed; skipping this frame.");
        slot.ReleaseCommands();
        return;
    }

    ID3D12CommandList* lists[] = { commands };
    queue->ExecuteCommandLists(1, lists);

    const UINT64 fenceValue = ++runtime.nextFenceValue;
    result = queue->Signal(slot.fence.Get(), fenceValue);
    slot.fenceValue = fenceValue;
    if (FAILED(result))
    {
        // ExecuteCommandLists has already handed the list to the GPU. Do not release or reuse the
        // slot because the failed Signal leaves its completion state unknown.
        runtime.disabled = true;
        SetStatus(runtime, "The graphics queue stopped; FX is disabled until restart.");
        LOG_ERROR("FX: queue Signal failed after ExecuteCommandLists: {:08X}", static_cast<unsigned>(result));
        return;
    }

    runtime.historyValid = useHistory;
    SetStatus(runtime, "Applying FX after frame generation / finished-picture processing.");
}
}

void ApplyToFinishedPicture(IDXGISwapChain* swapchain, ID3D12CommandQueue* queue)
{
    if (swapchain == nullptr || queue == nullptr ||
        State::Instance().swapchainApi != DX12 ||
        State::Instance().swapchainInteropApi != SwapchainInteropApi::None ||
        IdentifyGpu::getPrimaryGpu().usesDxvk || State::Instance().isShuttingDown)
        return;

    std::lock_guard<std::mutex> lock(GetRuntime().mutex);
    Runtime& runtime = GetRuntime();
    if (!HasEffectSettings())
    {
        // Do not let a history from a previous FX session bleed into the first frame after the
        // user re-enables the filter or changes all controls back above zero.
        runtime.historyValid = false;
        return;
    }

    if (runtime.disabled)
        return;

    const D3D12_COMMAND_QUEUE_DESC queueDescription = queue->GetDesc();
    if (queueDescription.Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
    {
        SetStatus(runtime, "The presentation queue is not a direct DX12 queue; FX skipped.");
        return;
    }

    ComPtr<ID3D12Device> device;
    HRESULT result = queue->GetDevice(IID_PPV_ARGS(&device));
    if (FAILED(result) || device == nullptr)
    {
        SetStatus(runtime, "Could not identify the DX12 device; FX skipped.");
        return;
    }

    if (!EnsureRuntime(runtime, device.Get(), queue))
        return;

    ComPtr<IDXGISwapChain3> swapChain3;
    result = swapchain->QueryInterface(IID_PPV_ARGS(&swapChain3));
    if (FAILED(result) || swapChain3 == nullptr)
    {
        SetStatus(runtime, "The swapchain does not expose IDXGISwapChain3; FX skipped.");
        return;
    }

    ComPtr<ID3D12Resource> backBuffer;
    result = swapChain3->GetBuffer(swapChain3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&backBuffer));
    if (FAILED(result) || backBuffer == nullptr)
    {
        SetStatus(runtime, "Could not acquire the current backbuffer; FX skipped.");
        return;
    }

    const D3D12_RESOURCE_DESC sourceDescription = backBuffer->GetDesc();
    if (sourceDescription.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        sourceDescription.SampleDesc.Count != 1 || sourceDescription.SampleDesc.Quality != 0 ||
        sourceDescription.DepthOrArraySize != 1 || sourceDescription.MipLevels != 1 ||
        sourceDescription.Width == 0 || sourceDescription.Height == 0 ||
        sourceDescription.Width > std::numeric_limits<UINT>::max() || sourceDescription.Height > std::numeric_limits<UINT>::max())
    {
        SetStatus(runtime, "The current backbuffer shape is not supported by FX.");
        return;
    }

    DXGI_FORMAT viewFormat = DXGI_FORMAT_UNKNOWN;
    if (!ResolveFormat(sourceDescription.Format, viewFormat))
    {
        SetStatus(runtime, "The current backbuffer format is not supported by FX.");
        return;
    }

    if (!HasRequiredFormatSupport(device.Get(), viewFormat))
    {
        SetStatus(runtime, "The current backbuffer format has no typed UAV support; FX skipped.");
        return;
    }

    if (!EnsureHistory(runtime, device.Get(), sourceDescription, viewFormat))
        return;

    Slot* slot = AcquireSlot(runtime, device.Get(), sourceDescription, viewFormat);
    if (slot == nullptr)
        return;

    RecordAndSubmit(runtime, *slot, backBuffer.Get(), queue,
                    static_cast<UINT>(sourceDescription.Width), sourceDescription.Height);
}
}
