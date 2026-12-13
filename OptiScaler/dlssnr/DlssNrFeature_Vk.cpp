#include "pch.h"

#include "DlssNrFeature_Vk.h"
#include "DlssNrFeature_Dx12.h"
#include <dlssnr/DlssNrPassOrder.h>
#include <dlssnr/DlssNrPipeline.h>

#include <Config.h>
#include <State.h>
#include <Util.h>
#include <NVNGX_Parameter.h>

#include <shaders/dlssnr/DlssNr_Vk.h>
#include <shaders/dlssnr/DlssNr_Guide_Vk.h>
#include <shaders/dlssnr/DlssNr_Guides.h>
#include <shaders/dlssnr/DlssNr_StartupGuard.h>
#include <dlssnr/DlssNrTransition.h>
#include <shaders/output_scaling/OS_Vk.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace DlssNr
{

namespace
{

// The forwarder's Vulkan surface. The model checks its caller's module path and requires nvngx.dll in
// it, whichever API is being used, so these calls go through the same shim the D3D12 path does.
using PFN_VkProbe = int(__cdecl*)(const wchar_t*);
using PFN_VkInit = int(__cdecl*)(const wchar_t*, const wchar_t*, void*, void*, void*, int);
using PFN_VkCreate = void*(__cdecl*)(void*, void*, unsigned int, unsigned int, int, float, int, float, float, float,
                                     int, int);
using PFN_VkEvaluate = int(__cdecl*)(void*, void*, void*, void*, void*, void*, void*, unsigned int, unsigned int,
                                     unsigned int, unsigned int, unsigned int, unsigned int, unsigned int, unsigned int,
                                     unsigned int, unsigned int, int, int, float, int, float, float, float, int, float,
                                     float);
using PFN_VkRelease = void(__cdecl*)(void*);
using PFN_NrSetFloatSlot = void(__cdecl*)(int);
using PFN_NrProbeFloat = void(__cdecl*)(void*, const char*, float, int);

// One image this pass owns: the storage, the view, and the NGX wrapper that describes it. Kept
// together because they are created, resized and destroyed as one thing.
struct OwnedImage
{
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    NVSDK_NGX_Resource_VK ngx {};
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t width = 0;
    uint32_t height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;

    bool Valid() const { return image != VK_NULL_HANDLE && view != VK_NULL_HANDLE; }
};

struct NrPassTuning
{
    float intensity = 1.0f;
    float structure = 1.0f;
    float tone = 1.0f;
    float skin = -1.0f;
    bool autoMask = true;
    bool operator==(const NrPassTuning&) const = default;
};

const char* DlssNrGuideModeName(DlssNrPostSrGuideMode mode)
{
    switch (mode)
    {
    case DlssNrPostSrGuideMode::Native: return "native";
    case DlssNrPostSrGuideMode::Upscale: return "upscale";
    case DlssNrPostSrGuideMode::LowResolution: return "low-resolution";
    case DlssNrPostSrGuideMode::Auto: return "auto";
    default: return "unknown";
    }
}

DlssNrPostSrGuideMode ConfiguredDlssNrGuideMode(const Config& cfg)
{
    const auto mode = cfg.DlssNrPostSrGuideModeSetting.value_or_default();
    return mode < DlssNrPostSrGuideMode::Count ? mode : DlssNrPostSrGuideMode::Auto;
}

bool FormatSupports(VkPhysicalDevice physicalDevice, VkFormat format, VkFormatFeatureFlags required)
{
    if (physicalDevice == VK_NULL_HANDLE || format == VK_FORMAT_UNDEFINED)
        return false;

    VkFormatProperties properties {};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &properties);
    return (properties.optimalTilingFeatures & required) == required;
}

// The layout NGX inputs arrive in. Depth included: OptiScaler's Vulkan->D3D12 bridge and its depth
// transfer pass read the same NGX depth as SHADER_READ_ONLY_OPTIMAL across many games. This used to
// declare DEPTH_STENCIL_READ_ONLY_OPTIMAL for depth -- a descriptor layout that does not match the
// image's actual layout is undefined, and strategy B (the only reader) lost the device in Endfield.
VkImageLayout GuideSourceLayout(VkFormat /*format*/)
{
    return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

bool GuideUpscaleFormatsSupported(VkPhysicalDevice physicalDevice, const NVSDK_NGX_Resource_VK* depth,
                                  const NVSDK_NGX_Resource_VK* motion)
{
    constexpr VkFormatFeatureFlags outputFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                                     VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    constexpr VkFormatFeatureFlags inputFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if (depth == nullptr || motion == nullptr ||
        !FormatSupports(physicalDevice, depth->Resource.ImageViewInfo.Format, inputFeatures) ||
        !FormatSupports(physicalDevice, motion->Resource.ImageViewInfo.Format, inputFeatures))
        return false;

    return FormatSupports(physicalDevice, VK_FORMAT_R32_SFLOAT, outputFeatures) &&
           FormatSupports(physicalDevice, VK_FORMAT_R32G32_SFLOAT, outputFeatures);
}

unsigned int PassPreset(const Config& cfg, unsigned int pass)
{
    const unsigned int source = PassSourceIndex(cfg, pass);
    const unsigned int base = std::min(cfg.DlssNrPreset.value_or_default(), 3u);
    if (source == 1 && cfg.DlssNrPass2Preset.has_value())
        return std::min(cfg.DlssNrPass2Preset.value(), 3u);
    if (source == 2 && cfg.DlssNrPass3Preset.has_value())
        return std::min(cfg.DlssNrPass3Preset.value(), 3u);
    return base;
}

unsigned int PassStyle(const Config& cfg, unsigned int pass)
{
    const unsigned int source = PassSourceIndex(cfg, pass);
    const unsigned int base = std::min(cfg.DlssNrStyle.value_or_default(), 2u);
    if (source == 1 && cfg.DlssNrPass2Style.has_value())
        return std::min(cfg.DlssNrPass2Style.value(), 2u);
    if (source == 2 && cfg.DlssNrPass3Style.has_value())
        return std::min(cfg.DlssNrPass3Style.value(), 2u);
    return base;
}

NrPassTuning PassTuning(const Config& cfg, unsigned int pass)
{
    const unsigned int source = PassSourceIndex(cfg, pass);
    NrPassTuning result { cfg.DlssNrIntensity.value_or_default(),
                          cfg.DlssNrLocalStructure.value_or_default(),
                          source == 0 ? cfg.DlssNrLocalTone.value_or_default() : 0.0f,
                          cfg.DlssNrSkinStructure.value_or_default(),
                          cfg.DlssNrAutoMask.value_or_default() };
    if (source == 1)
    {
        if (cfg.DlssNrPass2Intensity.has_value()) result.intensity = cfg.DlssNrPass2Intensity.value();
        if (cfg.DlssNrPass2LocalStructure.has_value()) result.structure = cfg.DlssNrPass2LocalStructure.value();
        if (cfg.DlssNrPass2LocalTone.has_value()) result.tone = cfg.DlssNrPass2LocalTone.value();
        if (cfg.DlssNrPass2SkinStructure.has_value()) result.skin = cfg.DlssNrPass2SkinStructure.value();
        if (cfg.DlssNrPass2AutoMask.has_value()) result.autoMask = cfg.DlssNrPass2AutoMask.value();
    }
    else if (source == 2)
    {
        if (cfg.DlssNrPass3Intensity.has_value()) result.intensity = cfg.DlssNrPass3Intensity.value();
        if (cfg.DlssNrPass3LocalStructure.has_value()) result.structure = cfg.DlssNrPass3LocalStructure.value();
        if (cfg.DlssNrPass3LocalTone.has_value()) result.tone = cfg.DlssNrPass3LocalTone.value();
        if (cfg.DlssNrPass3SkinStructure.has_value()) result.skin = cfg.DlssNrPass3SkinStructure.value();
        if (cfg.DlssNrPass3AutoMask.has_value()) result.autoMask = cfg.DlssNrPass3AutoMask.value();
    }
    const auto bounded = [](float value, float fallback, float minimum) {
        return std::isfinite(value) ? std::clamp(value, minimum, 2.0f) : fallback;
    };
    result.intensity = bounded(result.intensity, 1.0f, 0.0f);
    result.structure = bounded(result.structure, 1.0f, 0.0f);
    result.tone = bounded(result.tone, source == 0 ? 1.0f : 0.0f, 0.0f);
    result.skin = bounded(result.skin, -1.0f, -1.0f);
    return result;
}

struct VkState
{
    bool failed = false;
    const char* reason = "";

    HMODULE forwarder = nullptr;
    PFN_VkProbe probe = nullptr;
    PFN_VkInit init = nullptr;
    PFN_VkCreate create = nullptr;
    PFN_VkEvaluate evaluate = nullptr;
    PFN_VkRelease release = nullptr;

    // The driver's capability block does not always use the public header's float vtable slot.
    // These optional forwarder exports let the Vulkan path discover the live slot just like DX12.
    PFN_NrSetFloatSlot setFloatSlot = nullptr;
    PFN_NrProbeFloat probeFloat = nullptr;
    bool floatSlotKnown = false;

    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;

    bool ngxInitialised = false;
    void* feature = nullptr;
    std::array<void*, MaxPassCount> passFeatures {};
    std::array<bool, MaxPassCount> passNeedsReset { true, true, true };
    // A subsequent callback need not mean the create buffer was submitted. Poll a GPU-written event
    // instead of using callback/frame counters as evidence of readiness.
    std::array<VkEvent, MaxPassCount> createdEvents {};
    std::array<NrPassTuning, MaxPassCount> builtTuning {};
    std::array<unsigned int, MaxPassCount> builtPreset {};
    std::array<unsigned int, MaxPassCount> builtStyle {};
    NrTuningTransition tuningTransition;
    unsigned int activePasses = 0;
    bool frameGenerationPaused = false;
    DlssNrStartupGuard startupGuard;
    bool builtBeforeUpscale = false;
    NVSDK_NGX_Parameter* capabilityParams = nullptr;

    // What the model writes, the proxy it is shown, and the frame as the upscaler left it.
    OwnedImage output;
    // Extra NR layers ping-pong between this and output. It is retained after lowering the count:
    // an already-recorded command buffer may still reference it, so immediate destruction is unsafe.
    OwnedImage passScratch;
    OwnedImage proxy;
    OwnedImage keep;
    // Private, format-matched Color input used when NR is placed before SR. The game-owned input is
    // never written, so the upscaler receives this image for one evaluate and the hook restores the
    // original NGX parameter immediately afterwards.
    OwnedImage preUpscale;
    bool preUpscaleReadPending = false;

    // The proxy at the model's working size, when that is below the frame. The model -- 98% of the
    // cost -- then runs on this instead of the full proxy, which is the whole point of the working
    // scale slider. Unused (and never created) at scale 1, so the default path is unchanged.
    OwnedImage proxySmall;

    // Supersampling (working scale > 1): the model runs above native, superUp enlarges the proxy to
    // that size and superDown averages the answer (output) back into outputNative at native for a 1:1
    // composite. nrScaler is the filter both were built with, so a changed DlssNrScalingDownscaler
    // rebuilds them. Unused and never created at scale <= 1.
    OwnedImage outputNative;
    std::unique_ptr<OS_Vk> superUp;
    std::unique_ptr<OS_Vk> superDown;
    Scaler nrScaler = Scaler::Count;

    std::unique_ptr<DlssNr_Vk> pass;
    std::unique_ptr<DlssNr_Guide_Vk> guidePass;
    OwnedImage depthUpscaled;
    OwnedImage motionUpscaled;
    // 亚原生工作尺寸下与输入颜色像素对齐的引导图缓存（MatchGuides）
    OwnedImage depthSmall;
    OwnedImage motionSmall;
    // Depth-aspect-only views of the game's depth image, one per guide upscale, destroyed when their
    // ring slot comes round again. Not cached by VkImage: a destroyed image's handle can be reused.
    std::array<VkImageView, 16> depthReadViews {};
    uint32_t depthReadViewSlot = 0;
    DlssNrPostSrGuideMode guideStrategy = DlssNrPostSrGuideMode::Auto;
    bool guideStrategyValid = false;

    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t workWidth = 0;
    uint32_t workHeight = 0;
    bool reset = true;
    bool pendingDlssReset = false;
    unsigned long long frames = 0;
    unsigned long long evaluateCalls = 0;
    const char* waitingReason = "";

    // Timing. A pair of timestamps per frame across a ring, read back three frames later: a query
    // read the frame it was written stalls the CPU on the GPU, which would cost more than the pass
    // it is measuring. Vulkan reports ticks, and timestampPeriod is how many nanoseconds a tick is.
    VkQueryPool queryPool = VK_NULL_HANDLE;
    float timestampPeriod = 0.0f;
    unsigned long long timedFrames = 0;
    std::optional<double> lastGpuTime;

    // Whether the game hands over an exposure texture, and what it said when it did.
    bool exposureOffered = false;
    bool exposureEverOffered = false;

    // The game's own exposure, read off its 1x1 texture, and the scale it multiplied its buffer by.
    //
    // gameExposure holds its last good value rather than resetting when a frame arrives without a
    // texture: GTA V dropped it three times in one session on the D3D12 path, and falling back to a
    // default on those frames is a flicker, not a fallback.
    float gameExposure = 0.0f;
    float gamePreExposure = 1.0f;

    // Shared 64x64 R32_FLOAT tile means plus the 1x1 GPU exposure result. The readback ring is only
    // for the menu/diagnostic courier; encode and resolve consume autoExposure directly.
    OwnedImage meter;
    OwnedImage autoExposure;
    VkBuffer meterReadback[4] = {};
    VkDeviceMemory meterReadbackMemory[4] = {};
    void* meterMapped[4] = {};
    unsigned long long meterFrames = 0;
    // 0 = none, 1 = game's ExposureTexture, 2 = OptiScaler automatic exposure.
    uint32_t meterKind[4] = {};
    float meterPreExposure[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    uint32_t exposureReadbackSource = 0;
    float autoExposureValue = 0.0f;
    float autoExposurePreExposure = 1.0f;
    unsigned long long autoExposureFrames = 0;
    bool autoExposureActive = false;
};

// Shared 64x64 luminance grid. Game-exposure mode only writes texel (0,0); automatic exposure uses
// all 4096 tile means, matching the D3D12 path.
constexpr uint32_t kMeterSide = 64;
constexpr VkDeviceSize kMeterBytes = kMeterSide * kMeterSide * sizeof(float);

// Four, so the slot being read is four frames behind the slot being written and the read never waits
// on the GPU. Same depth as the D3D12 meter's ring, for the same reason.
constexpr unsigned long long kMeterSlots = 4;

// Eight frames of timestamp pairs. Resetting a query slot that a pending command buffer still writes
// is undefined, and four frames in flight is not a ceiling with Streamline and Reflex in the chain.
constexpr uint32_t kTimingSlots = 8;

VkState g_vkDefault;
std::array<VkState, 3> g_vkIsolated;
VkState* g_activeVk = &g_vkDefault;
VkState* g_lastVk = &g_vkDefault;

VkState& VkContextState(DlssNr::PipelineRuntimeContext context)
{
    switch (context)
    {
    case DlssNr::PipelineRuntimeContext::BeforeSr:
        return g_vkIsolated[0];
    case DlssNr::PipelineRuntimeContext::BetweenSrFg:
        return g_vkIsolated[1];
    case DlssNr::PipelineRuntimeContext::AfterFg:
        return g_vkIsolated[2];
    case DlssNr::PipelineRuntimeContext::Shared:
    default:
        return g_vkDefault;
    }
}

VkState& ActiveVkState() { return *g_activeVk; }

struct VkContextScope
{
    VkState* previous = nullptr;

    explicit VkContextScope(DlssNr::PipelineRuntimeContext context) : previous(g_activeVk)
    {
        g_activeVk = &VkContextState(context);
        g_lastVk = g_activeVk;
    }

    ~VkContextScope() { g_activeVk = previous; }
};

#define g_vk (ActiveVkState())

VkDevice g_vkDeviceOwner = VK_NULL_HANDLE;
bool g_vkNgxInitialised = false;
std::mutex g_vkMutex;

void AdoptVkApi(VkState& destination, const VkState& source)
{
    destination.forwarder = source.forwarder;
    destination.probe = source.probe;
    destination.init = source.init;
    destination.create = source.create;
    destination.evaluate = source.evaluate;
    destination.release = source.release;
    destination.setFloatSlot = source.setFloatSlot;
    destination.probeFloat = source.probeFloat;
}

VkState* FindVkApiState()
{
    for (VkState* candidate : { &g_vkDefault, &g_vkIsolated[0], &g_vkIsolated[1], &g_vkIsolated[2] })
        if (candidate->forwarder != nullptr && candidate->create != nullptr && candidate->evaluate != nullptr)
            return candidate;

    return nullptr;
}

void Fail(const char* why)
{
    if (g_vk.failed)
        return;

    g_vk.failed = true;
    g_vk.reason = why;
    LOG_ERROR("DLSS-NR Vulkan unavailable: {}", why);
}

// ---------------------------------------------------------------------------------------------
// Images this pass owns
// ---------------------------------------------------------------------------------------------

void DestroyImage(OwnedImage& img)
{
    if (g_vk.device == VK_NULL_HANDLE)
        return;

    if (img.view != VK_NULL_HANDLE)
        vkDestroyImageView(g_vk.device, img.view, nullptr);

    if (img.image != VK_NULL_HANDLE)
        vkDestroyImage(g_vk.device, img.image, nullptr);

    if (img.memory != VK_NULL_HANDLE)
        vkFreeMemory(g_vk.device, img.memory, nullptr);

    img = OwnedImage {};
}

uint32_t FindMemoryTypeIndex(uint32_t typeBits, VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memProps {};
    vkGetPhysicalDeviceMemoryProperties(g_vk.physicalDevice, &memProps);

    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i)
    {
        if ((typeBits & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & properties) == properties)
            return i;
    }

    return UINT32_MAX;
}

// STORAGE and SAMPLED both, because every one of these is written by one dispatch and read by the
// next; TRANSFER_SRC so a capture can copy it out without a second surface.
// Build the OS_Vk resample descriptor for one of our own images. OS_Vk reads Width/Height/Format from
// this (the NR override makes it size from the images, not the current feature).
static VkImageInfo ImageInfoOf(const OwnedImage& img)
{
    VkImageInfo info {};
    info.ImageView = img.view;
    info.Image = img.image;
    info.SubresourceRange = VkImageSubresourceRange { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    info.Format = img.format;
    info.Width = img.width;
    info.Height = img.height;
    return info;
}

bool CreateImage(OwnedImage& img, uint32_t width, uint32_t height, VkFormat format, bool readWrite)
{
    DestroyImage(img);

    VkImageCreateInfo info {};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = { width, height, 1 };
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(g_vk.device, &info, nullptr, &img.image) != VK_SUCCESS)
    {
        LOG_ERROR("DLSS-NR Vulkan: could not create a {}x{} image", width, height);
        return false;
    }

    VkMemoryRequirements req {};
    vkGetImageMemoryRequirements(g_vk.device, img.image, &req);

    VkMemoryAllocateInfo alloc {};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = FindMemoryTypeIndex(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(g_vk.device, &alloc, nullptr, &img.memory) != VK_SUCCESS ||
        vkBindImageMemory(g_vk.device, img.image, img.memory, 0) != VK_SUCCESS)
    {
        LOG_ERROR("DLSS-NR Vulkan: could not back a {}x{} image", width, height);
        DestroyImage(img);
        return false;
    }

    VkImageViewCreateInfo view {};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = img.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

    if (vkCreateImageView(g_vk.device, &view, nullptr, &img.view) != VK_SUCCESS)
    {
        LOG_ERROR("DLSS-NR Vulkan: could not view a {}x{} image", width, height);
        DestroyImage(img);
        return false;
    }

    img.width = width;
    img.height = height;
    img.format = format;
    img.layout = VK_IMAGE_LAYOUT_UNDEFINED;

    // The NGX wrapper. Filled once, because none of it changes until the image is recreated.
    img.ngx.Type = NVSDK_NGX_RESOURCE_VK_TYPE_VK_IMAGEVIEW;
    img.ngx.Resource.ImageViewInfo.ImageView = img.view;
    img.ngx.Resource.ImageViewInfo.Image = img.image;
    img.ngx.Resource.ImageViewInfo.SubresourceRange = view.subresourceRange;
    img.ngx.Resource.ImageViewInfo.Format = format;
    img.ngx.Resource.ImageViewInfo.Width = width;
    img.ngx.Resource.ImageViewInfo.Height = height;
    img.ngx.ReadWrite = readWrite;

    return true;
}

// The ring of host-visible buffers the meter's grid is copied into, created once and mapped for
// good. HOST_COHERENT so the read needs no invalidate; it is universally available for a buffer this
// small and the alternative is a vkInvalidateMappedMemoryRanges on a path that runs every frame.
bool CreateMeterReadback()
{
    for (unsigned long long i = 0; i < kMeterSlots; ++i)
    {
        if (g_vk.meterReadback[i] != VK_NULL_HANDLE)
            continue;

        VkBufferCreateInfo info {};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = kMeterBytes;
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        if (vkCreateBuffer(g_vk.device, &info, nullptr, &g_vk.meterReadback[i]) != VK_SUCCESS)
        {
            LOG_WARN("DLSS-NR Vulkan: could not create the exposure readback buffer");
            return false;
        }

        VkMemoryRequirements req {};
        vkGetBufferMemoryRequirements(g_vk.device, g_vk.meterReadback[i], &req);

        VkMemoryAllocateInfo alloc {};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = FindMemoryTypeIndex(
            req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

        if (alloc.memoryTypeIndex == UINT32_MAX ||
            vkAllocateMemory(g_vk.device, &alloc, nullptr, &g_vk.meterReadbackMemory[i]) != VK_SUCCESS ||
            vkBindBufferMemory(g_vk.device, g_vk.meterReadback[i], g_vk.meterReadbackMemory[i], 0) != VK_SUCCESS ||
            vkMapMemory(g_vk.device, g_vk.meterReadbackMemory[i], 0, kMeterBytes, 0, &g_vk.meterMapped[i]) !=
                VK_SUCCESS)
        {
            LOG_WARN("DLSS-NR Vulkan: could not back the exposure readback buffer");
            return false;
        }
    }

    return true;
}

void DestroyMeterReadback()
{
    for (unsigned long long i = 0; i < kMeterSlots; ++i)
    {
        if (g_vk.meterReadbackMemory[i] != VK_NULL_HANDLE)
        {
            if (g_vk.meterMapped[i] != nullptr)
                vkUnmapMemory(g_vk.device, g_vk.meterReadbackMemory[i]);

            vkFreeMemory(g_vk.device, g_vk.meterReadbackMemory[i], nullptr);
        }

        if (g_vk.meterReadback[i] != VK_NULL_HANDLE)
            vkDestroyBuffer(g_vk.device, g_vk.meterReadback[i], nullptr);

        g_vk.meterMapped[i] = nullptr;
        g_vk.meterReadbackMemory[i] = VK_NULL_HANDLE;
        g_vk.meterReadback[i] = VK_NULL_HANDLE;
    }

    g_vk.meterFrames = 0;
}

struct VkExposureTrimAnchor
{
    float key = 0.0f;
    float trim = 1.0f;
};

std::vector<VkExposureTrimAnchor> ParseExposureTrimAnchorsVk(const std::string& text)
{
    std::vector<VkExposureTrimAnchor> out;
    size_t pos = 0;

    while (pos < text.size() && out.size() < 8)
    {
        const size_t semi = text.find(';', pos);
        const std::string token =
            text.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos);
        pos = semi == std::string::npos ? text.size() : semi + 1;
        const size_t colon = token.find(':');
        if (colon == std::string::npos)
            continue;

        try
        {
            const float key = std::stof(token.substr(0, colon));
            const float trim = std::stof(token.substr(colon + 1));
            if (std::isfinite(key) && key > 1e-8f && std::isfinite(trim) && trim > 0.0f)
                out.push_back({ key, std::clamp(trim, 0.25f, 50.0f) });
        }
        catch (...)
        {
        }
    }

    std::sort(out.begin(), out.end(),
              [](const VkExposureTrimAnchor& a, const VkExposureTrimAnchor& b) { return a.key < b.key; });
    return out;
}

float ExposureTrimForRuntimeVk(float key, float fallback, const std::vector<VkExposureTrimAnchor>& anchors,
                               bool preview)
{
    fallback = std::clamp(fallback, 0.25f, 50.0f);
    if (preview || anchors.empty() || !(std::isfinite(key) && key > 1e-8f))
        return fallback;
    if (anchors.size() == 1)
        return anchors[0].trim;
    if (key <= anchors.front().key)
        return anchors.front().trim;
    if (key >= anchors.back().key)
        return anchors.back().trim;

    for (size_t i = 0; i + 1 < anchors.size(); ++i)
    {
        const auto& a = anchors[i];
        const auto& b = anchors[i + 1];
        if (key >= a.key && key <= b.key && b.key > a.key * 1.000001f)
        {
            const float t = (std::log(key) - std::log(a.key)) /
                            (std::log(b.key) - std::log(a.key));
            return std::clamp(std::exp(std::log(a.trim) + t * (std::log(b.trim) - std::log(a.trim))),
                              0.25f, 50.0f);
        }
    }

    return anchors.back().trim;
}

void FillAutoExposureTrimConstantsVk(DlssNrConstants& params, const Config& cfg)
{
    params.ExposureTrim = std::clamp(cfg.DlssNrAutoExposureTrim.value_or_default(), 0.25f, 50.0f);
    params.ExposureTrimPreview = cfg.DlssNrAutoExposureTrimPreview.value_or_default() ? 1u : 0u;
    const auto anchors = ParseExposureTrimAnchorsVk(cfg.DlssNrAutoExposureTrimAnchors.value_or_default());
    params.ExposureTrimAnchorCount = (uint32_t) std::min<size_t>(anchors.size(), 8);
    float* pairs = &params.ExposureTrimAnchorExposure0;
    for (size_t i = 0; i < params.ExposureTrimAnchorCount; ++i)
    {
        pairs[i * 2 + 0] = anchors[i].key;
        pairs[i * 2 + 1] = anchors[i].trim;
    }
}

// A layout transition with the access masks that go with it. Vulkan has no equivalent of D3D12's
// state promotion, so every read and every write says which layout it needs and this is how it gets
// there. Tracked per image so a no-op transition is not recorded.
void Transition(VkCommandBuffer cmd, OwnedImage& img, VkImageLayout to, bool dependency = false)
{
    if (img.image == VK_NULL_HANDLE || (img.layout == to && !dependency))
        return;

    VkImageMemoryBarrier barrier {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = img.layout;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = img.image;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    const VkPipelineStageFlags sourceStage = img.layout == VK_IMAGE_LAYOUT_UNDEFINED
                                                 ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
                                                 : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = img.layout == VK_IMAGE_LAYOUT_UNDEFINED
                                ? 0
                                : VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(cmd, sourceStage, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1,
                         &barrier);

    img.layout = to;
}

// A resource the game owns. Its layout is the game's business, so this records the transition and
// puts it back exactly as it was rather than tracking it.
void TransitionForeign(VkCommandBuffer cmd, VkImage image, VkImageSubresourceRange range, VkImageLayout from,
                       VkImageLayout to)
{
    if (image == VK_NULL_HANDLE || from == to)
        return;

    VkImageMemoryBarrier barrier {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = range;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
}

// ---------------------------------------------------------------------------------------------
// ResidualAcrossRR (Vulkan). Port of the D3D12 bridge in DlssNr_Dx12.cpp.
//
// With Ray Reconstruction, DLSSD keeps the game's original Color, so a pre-SR NR edit cannot be fed to
// it. Instead the pre-SR seam runs NR as usual into its private image, and dlssnr_residual's
// Accumulate blends (edited - original) into an MV-reprojected history layer; the post-RR seam's
// Apply adds that layer, scaled by the NR strength, onto RR's output. The per-frame ray-tracing noise
// in the delta averages out; the enhancement follows the geometry and persists.
//
// The bridge crosses the RR seam, so it lives outside the per-stage contexts (the pre-SR seam records
// it, the post-RR seam consumes it) and is paired to one evaluate by its command buffer and
// parameter block, so a residual can never be applied to a different call than the one that made it.
// ---------------------------------------------------------------------------------------------

struct VkResidualState
{
    VkDevice device = VK_NULL_HANDLE;
    std::unique_ptr<DlssNr_Vk> pass;  // shares DlssNr_Vk's layout; uses its residual pipeline
    OwnedImage history[2];            // accumulated enhancement layer at render size, ping-pong
    unsigned int index = 0;           // which history holds the latest layer
    bool primed = false;              // false -> take the current delta whole (cold start, cut, rebuild)
    bool storeValid = false;          // a layer was produced for the pending pair
    VkCommandBuffer pairCmd = VK_NULL_HANDLE;
    NVSDK_NGX_Parameter* pairParams = nullptr;
};

VkResidualState g_vkResidual;

void DestroyResidualImage(OwnedImage& img)
{
    if (g_vkResidual.device != VK_NULL_HANDLE)
    {
        if (img.view != VK_NULL_HANDLE)
            vkDestroyImageView(g_vkResidual.device, img.view, nullptr);
        if (img.image != VK_NULL_HANDLE)
            vkDestroyImage(g_vkResidual.device, img.image, nullptr);
        if (img.memory != VK_NULL_HANDLE)
            vkFreeMemory(g_vkResidual.device, img.memory, nullptr);
    }

    img = OwnedImage {};
}

void ResetResidualBridge()
{
    g_vkResidual.primed = false;
    g_vkResidual.storeValid = false;
    g_vkResidual.pairCmd = VK_NULL_HANDLE;
    g_vkResidual.pairParams = nullptr;
}

void ShutdownResidualBridge(bool deviceAlive)
{
    ResetResidualBridge();
    g_vkResidual.index = 0;

    if (!deviceAlive)
    {
        // Same rule as ShutdownVkContext: never touch handles of a device that is gone.
        g_vkResidual.pass.release();
        g_vkResidual.history[0] = OwnedImage {};
        g_vkResidual.history[1] = OwnedImage {};
        g_vkResidual.device = VK_NULL_HANDLE;
        return;
    }

    if (g_vkResidual.device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(g_vkResidual.device);

    g_vkResidual.pass.reset();
    DestroyResidualImage(g_vkResidual.history[0]);
    DestroyResidualImage(g_vkResidual.history[1]);
    g_vkResidual.device = VK_NULL_HANDLE;
}

bool EnsureResidualBridge(VkDevice device, VkPhysicalDevice physicalDevice, uint32_t width, uint32_t height)
{
    if (g_vkResidual.device != VK_NULL_HANDLE && g_vkResidual.device != device)
        ShutdownResidualBridge(false); // a different device: its handles are not ours to destroy

    g_vkResidual.device = device;

    if (g_vkResidual.pass == nullptr)
    {
        g_vkResidual.pass = std::make_unique<DlssNr_Vk>("DLSS-NR Vulkan residual", device, physicalDevice);
        if (!g_vkResidual.pass->IsInit() || !g_vkResidual.pass->HasResidual())
        {
            g_vkResidual.pass.reset();
            return false;
        }
    }

    bool resized = false;
    for (OwnedImage& history : g_vkResidual.history)
        resized = resized || !history.Valid() || history.width != width || history.height != height;

    if (resized)
    {
        // Earlier frames' command buffers can still read the old layers.
        if (g_vkResidual.history[0].Valid() || g_vkResidual.history[1].Valid())
            vkDeviceWaitIdle(device);

        DestroyResidualImage(g_vkResidual.history[0]);
        DestroyResidualImage(g_vkResidual.history[1]);

        // CreateImage allocates on the active context's device, which is this same device.
        if (!CreateImage(g_vkResidual.history[0], width, height, VK_FORMAT_R16G16B16A16_SFLOAT, true) ||
            !CreateImage(g_vkResidual.history[1], width, height, VK_FORMAT_R16G16B16A16_SFLOAT, true))
        {
            DestroyResidualImage(g_vkResidual.history[0]);
            DestroyResidualImage(g_vkResidual.history[1]);
            return false;
        }

        g_vkResidual.index = 0;
        g_vkResidual.primed = false;
    }

    return true;
}

// Pre-SR seam: blend (edited - original) into the reprojected history layer. `edited` is NR's private
// resolve output; the game's Color was never written.
bool AccumulateVkResidual(VkCommandBuffer cmd, NVSDK_NGX_Parameter* params, VkDevice device,
                          VkPhysicalDevice physicalDevice, const NVSDK_NGX_Resource_VK* colour, OwnedImage& edited,
                          const NVSDK_NGX_Resource_VK* motion, uint32_t width, uint32_t height,
                          const DlssNr::GuideRegion& motionRegion, bool reset)
{
    g_vkResidual.storeValid = false;
    g_vkResidual.pairCmd = VK_NULL_HANDLE;
    g_vkResidual.pairParams = nullptr;

    if (!EnsureResidualBridge(device, physicalDevice, width, height))
        return false;

    if (reset)
        g_vkResidual.primed = false;

    float mvScaleX = 1.0f;
    float mvScaleY = 1.0f;
    params->Get(NVSDK_NGX_Parameter_MV_Scale_X, &mvScaleX);
    params->Get(NVSDK_NGX_Parameter_MV_Scale_Y, &mvScaleY);
    if (!std::isfinite(mvScaleX) || mvScaleX == 0.0f)
        mvScaleX = 1.0f;
    if (!std::isfinite(mvScaleY) || mvScaleY == 0.0f)
        mvScaleY = 1.0f;

    const unsigned int prev = g_vkResidual.index & 1u;
    const unsigned int cur = prev ^ 1u;

    Transition(cmd, edited, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Transition(cmd, g_vkResidual.history[prev], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Transition(cmd, g_vkResidual.history[cur], VK_IMAGE_LAYOUT_GENERAL);

    DlssNrConstants accum {};
    accum.Mode = DlssNrResidualMode_Accumulate;
    accum.Width = width;
    accum.Height = height;
    accum.ResidualBlend = std::clamp(Config::Instance()->DlssNrResidualAcrossRrBlend.value_or_default(), 0.01f, 1.0f);
    accum.ResidualHistoryValid = g_vkResidual.primed ? 1u : 0u;
    accum.GuideWidth = motionRegion.width;
    accum.GuideHeight = motionRegion.height;
    accum.ResidualMotionBaseX = motionRegion.x;
    accum.ResidualMotionBaseY = motionRegion.y;
    accum.MvScaleX = mvScaleX / (float) width;
    accum.MvScaleY = mvScaleY / (float) height;

    // The game's Color is read in GENERAL, as the encode reads it; its motion vectors in
    // SHADER_READ_ONLY_OPTIMAL, the NGX input layout the guide upscale reads them in.
    const bool ok = g_vkResidual.pass->DispatchResidual(
        cmd, accum, width, height, colour->Resource.ImageViewInfo.ImageView, edited.view,
        g_vkResidual.history[prev].view, motion->Resource.ImageViewInfo.ImageView, g_vkResidual.history[cur].view,
        VK_IMAGE_LAYOUT_GENERAL, GuideSourceLayout(motion->Resource.ImageViewInfo.Format));

    Transition(cmd, g_vkResidual.history[cur], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    if (!ok)
    {
        g_vkResidual.primed = false;
        return false;
    }

    g_vkResidual.index = cur;
    g_vkResidual.primed = true;
    g_vkResidual.storeValid = true;
    g_vkResidual.pairCmd = cmd;
    g_vkResidual.pairParams = params;
    return true;
}

// Post-RR seam: RR output += layer * strength, in place. Each invocation reads and writes only its own
// pixel of the output, which is legal with both descriptors in GENERAL. Consumes only the layer made by
// this same evaluate; anything else leaves RR's output untouched.
bool ApplyVkResidual(VkCommandBuffer cmd, NVSDK_NGX_Parameter* params, const NVSDK_NGX_Resource_VK* output)
{
    const bool paired = g_vkResidual.pairCmd == cmd && g_vkResidual.pairParams == params;
    const bool ready = g_vkResidual.storeValid;
    g_vkResidual.storeValid = false;
    g_vkResidual.pairCmd = VK_NULL_HANDLE;
    g_vkResidual.pairParams = nullptr;

    const auto& cfg = *Config::Instance();
    const float strength = cfg.DlssNrTransferStrength.value_or_default();
    OwnedImage& layer = g_vkResidual.history[g_vkResidual.index & 1u];

    if (!paired || !ready || g_vkResidual.pass == nullptr || !layer.Valid() || output == nullptr ||
        !cfg.DlssNrApplyModel.value_or_default() || !std::isfinite(strength) || strength <= 0.0f)
    {
        g_vkResidual.primed = false;
        return false;
    }

    // RR has just written its output; make that visible to this read-modify-write.
    VkMemoryBarrier before {};
    before.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    before.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                           VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                         &before, 0, nullptr, 0, nullptr);

    Transition(cmd, layer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    const VkImageView outputView = output->Resource.ImageViewInfo.ImageView;
    DlssNrConstants apply {};
    apply.Mode = DlssNrResidualMode_Apply;
    apply.Width = output->Resource.ImageViewInfo.Width;
    apply.Height = output->Resource.ImageViewInfo.Height;
    apply.TransferStrength = std::clamp(strength, 0.0f, 1.0f);

    if (!g_vkResidual.pass->DispatchResidual(cmd, apply, apply.Width, apply.Height, outputView, layer.view,
                                             VK_NULL_HANDLE, VK_NULL_HANDLE, outputView, VK_IMAGE_LAYOUT_GENERAL))
    {
        g_vkResidual.primed = false;
        return false;
    }

    return true;
}
// ---------------------------------------------------------------------------------------------
// Bring-up
// ---------------------------------------------------------------------------------------------

bool LoadForwarder()
{
    if (g_vk.forwarder != nullptr)
        return g_vk.create != nullptr;

    if (g_activeVk != &g_vkDefault)
    {
        if (auto* shared = FindVkApiState(); shared != nullptr)
        {
            AdoptVkApi(g_vk, *shared);
            return true;
        }
    }

    auto path = Util::FindFilePath(Util::DllPath().remove_filename(), "nvngx.dll_dlssnr.dll");

    if (!path.has_value())
        path = Util::FindFilePath(Util::ExePath().remove_filename(), "nvngx.dll_dlssnr.dll");

    if (!path.has_value())
    {
        Fail("nvngx.dll_dlssnr.dll was not found beside OptiScaler or the game");
        return false;
    }

    g_vk.forwarder = LoadLibraryW(path->wstring().c_str());

    if (g_vk.forwarder == nullptr)
    {
        Fail("the forwarder would not load");
        return false;
    }

    g_vk.probe = (PFN_VkProbe) GetProcAddress(g_vk.forwarder, "dlssnr_vk_probe");
    g_vk.init = (PFN_VkInit) GetProcAddress(g_vk.forwarder, "dlssnr_vk_init");
    g_vk.create = (PFN_VkCreate) GetProcAddress(g_vk.forwarder, "dlssnr_vk_create");
    g_vk.evaluate = (PFN_VkEvaluate) GetProcAddress(g_vk.forwarder, "dlssnr_vk_evaluate_v2");
    g_vk.release = (PFN_VkRelease) GetProcAddress(g_vk.forwarder, "dlssnr_vk_release");
    // Optional so an older forwarder continues to work with the header's default slot.
    g_vk.setFloatSlot = (PFN_NrSetFloatSlot) GetProcAddress(g_vk.forwarder, "dlssnr_call_set_float_slot");
    g_vk.probeFloat = (PFN_NrProbeFloat) GetProcAddress(g_vk.forwarder, "dlssnr_call_probe_float");

    if (g_vk.init == nullptr || g_vk.create == nullptr || g_vk.evaluate == nullptr || g_vk.release == nullptr)
    {
        Fail("Update nvngx.dll_dlssnr.dll from the complete release (NR v2 exports required)");
        return false;
    }

    return true;
}

// Discover where the live NGX capability block stores floats. The public SDK header's slot is not
// guaranteed to match the driver's own block, so write an exactly representable value through each
// candidate and accept only the slot that reads it back through the typed getter.
void DiscoverFloatSlot(NVSDK_NGX_Parameter* params)
{
    if (g_vk.floatSlotKnown || params == nullptr || g_vk.probeFloat == nullptr || g_vk.setFloatSlot == nullptr)
        return;

    g_vk.floatSlotKnown = true;

    static const char* kProbeKey = "DLSSNR.OptiScalerFloatProbe";
    static const int kCandidates[] = { 1, 2, 5, 6, 7, 4, 3, 0 };
    const float expected = 0.375f;

    for (int slot : kCandidates)
    {
        float readBack = 0.0f;
        g_vk.probeFloat(params, kProbeKey, expected, slot);

        if (params->Get(kProbeKey, &readBack) == NVSDK_NGX_Result_Success && readBack == expected)
        {
            g_vk.setFloatSlot(slot);
            LOG_INFO("DLSS-NR Vulkan: float parameters go through vtable slot {}", slot);
            return;
        }
    }

    LOG_ERROR("DLSS-NR Vulkan could not find the float setter: intensity, local structure, local tone "
              "and skin structure will have no effect. The uint parameters still apply.");
}

// Whether a format can hold linear, open-ended light. A frame the game already tone mapped has white
// at 1 and must not be encoded a second time; an 8-bit or normalised format cannot be scene-referred
// whatever the game says. The D3D12 path asks the same question of DXGI formats.
bool FormatCanHoldLinearHdr(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32B32A32_SFLOAT:
    case VK_FORMAT_R16G16B16_SFLOAT:
    case VK_FORMAT_R32G32B32_SFLOAT:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32:
        return true;
    default:
        return false;
    }
}

// The create flags the game gave its own upscaler, which is where HDR and inverted depth are stated.
// Read from the parameter block rather than configured, because they describe the game's buffers and
// getting either wrong is silent: an encoded frame encoded twice, or depth read backwards.
unsigned int GameCreateFlags(NVSDK_NGX_Parameter* params)
{
    unsigned int flags = 0;

    if (params != nullptr)
        params->Get(NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags, &flags);

    return flags;
}

// NGX can hand us a non-null wrapper while the image-view payload is still unavailable (or while a
// different resource kind is present). Do not let those transient parameter blocks turn into a Vulkan
// validation error or a model read from an uninitialised guide.
bool ValidVkGuideResource(const NVSDK_NGX_Resource_VK* resource)
{
    return resource != nullptr && resource->Type == NVSDK_NGX_RESOURCE_VK_TYPE_VK_IMAGEVIEW &&
           resource->Resource.ImageViewInfo.ImageView != VK_NULL_HANDLE &&
           resource->Resource.ImageViewInfo.Width != 0 && resource->Resource.ImageViewInfo.Height != 0;
}

std::optional<std::filesystem::path> FindSnippet()
{
    auto snippet = Util::FindFilePath(Util::DllPath().remove_filename(), "nvngx_dlssnr.dll");

    if (!snippet.has_value())
        snippet = Util::FindFilePath(Util::ExePath().remove_filename(), "nvngx_dlssnr.dll");

    return snippet;
}

} // namespace

// ---------------------------------------------------------------------------------------------

void ShutdownVkContext(bool deviceAlive);
void ShutdownAllVkContexts(bool deviceAlive);

bool IsRunningVk()
{
    for (const VkState* state : { &g_vkDefault, &g_vkIsolated[0], &g_vkIsolated[1], &g_vkIsolated[2] })
        if (state->feature != nullptr && !state->failed)
            return true;

    return false;
}

const char* FailureReasonVk()
{
    if (g_lastVk->failed)
        return g_lastVk->reason;

    for (const VkState* state : { &g_vkDefault, &g_vkIsolated[0], &g_vkIsolated[1], &g_vkIsolated[2] })
        if (state->failed)
            return state->reason;

    return "";
}

void RetryAfterFailureVk()
{
    std::lock_guard<std::mutex> lock(g_vkMutex);
    ResetResidualBridge();
    for (VkState* state : { &g_vkDefault, &g_vkIsolated[0], &g_vkIsolated[1], &g_vkIsolated[2] })
    {
        state->failed = false;
        state->reason = "";
        state->waitingReason = "";
        state->reset = true;
        state->passNeedsReset.fill(true);
        state->activePasses = 0;
        state->frameGenerationPaused = false;
        state->pendingDlssReset = true;
        state->guideStrategy = DlssNrPostSrGuideMode::Auto;
        state->guideStrategyValid = false;
    }
}

bool ConsumePendingDlssResetVk()
{
    std::lock_guard<std::mutex> lock(g_vkMutex);
    bool result = false;
    for (VkState* state : { &g_vkDefault, &g_vkIsolated[0], &g_vkIsolated[1], &g_vkIsolated[2] })
    {
        result = result || state->pendingDlssReset;
        state->pendingDlssReset = false;
    }
    return result;
}

bool HasSeenUpscalerVk()
{
    for (const VkState* state : { &g_vkDefault, &g_vkIsolated[0], &g_vkIsolated[1], &g_vkIsolated[2] })
        if (state->evaluateCalls != 0)
            return true;

    return false;
}

const char* WaitingReasonVk() { return g_lastVk->failed ? "" : g_lastVk->waitingReason; }

unsigned long long FramesVk() { return g_lastVk->frames; }

unsigned int ActivePassesVk() { return g_lastVk->activePasses; }

bool ExposureOfferedVk() { return g_lastVk->exposureOffered; }

ExposureStatus GameExposureStatusVk()
{
    const VkState& state = *g_lastVk;
    ExposureStatus s {};
    s.seenFrames = state.frames;
    s.offeredNow = state.exposureOffered;
    s.everOffered = state.exposureEverOffered;
    s.exposure = state.gameExposure;
    s.preExposure = state.gamePreExposure;
    return s;
}

AutoExposureStatus GetAutoExposureStatusVk()
{
    const VkState& state = *g_lastVk;
    AutoExposureStatus s {};
    s.seenFrames = state.autoExposureFrames;
    // Resource allocation only means the pass is capable of metering. Match the D3D12 status and
    // report active only after this frame actually dispatched the automatic-exposure stages.
    s.active = state.autoExposureActive;
    s.exposure = state.autoExposureValue;
    s.preExposure = state.autoExposurePreExposure;
    return s;
}

std::optional<double> LastGpuTimeVk() { return g_lastVk->lastGpuTime; }

// A view of the game's depth that is legal to sample: depth aspect only. The game's own view of a
// combined depth/stencil image carries both aspects, and a sampled descriptor must name exactly one.
// A fresh view per call, destroyed when its ring slot comes round sixteen calls later -- caching by
// VkImage is unsafe because a destroyed image's handle can be handed out again.
static VkImageView DepthReadView(VkDevice device, const NVSDK_NGX_Resource_VK* depth)
{
    const VkFormat format = depth->Resource.ImageViewInfo.Format;
    const bool depthFormat = format == VK_FORMAT_D16_UNORM || format == VK_FORMAT_X8_D24_UNORM_PACK32 ||
                             format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D16_UNORM_S8_UINT ||
                             format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT;

    if (!depthFormat || depth->Resource.ImageViewInfo.Image == VK_NULL_HANDLE)
        return depth->Resource.ImageViewInfo.ImageView;

    VkImageView& slot = g_vk.depthReadViews[g_vk.depthReadViewSlot];
    g_vk.depthReadViewSlot = (g_vk.depthReadViewSlot + 1) % (uint32_t) g_vk.depthReadViews.size();

    if (slot != VK_NULL_HANDLE)
    {
        vkDestroyImageView(device, slot, nullptr);
        slot = VK_NULL_HANDLE;
    }

    const VkImageSubresourceRange& range = depth->Resource.ImageViewInfo.SubresourceRange;
    VkImageViewCreateInfo info {};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    info.image = depth->Resource.ImageViewInfo.Image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = format;
    info.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, range.baseMipLevel, 1, range.baseArrayLayer, 1 };

    if (vkCreateImageView(device, &info, nullptr, &slot) != VK_SUCCESS)
    {
        slot = VK_NULL_HANDLE;
        return depth->Resource.ImageViewInfo.ImageView;
    }

    return slot;
}

static void EvaluateVk(VkCommandBuffer cmdBuffer, NVSDK_NGX_Parameter* params, VkInstance instance,
                       VkPhysicalDevice physicalDevice, VkDevice device, bool beforeUpscale,
                       NVSDK_NGX_Resource_VK** preUpscaleResult, bool rayReconstruction,
                       bool afterRayReconstruction)
{
    if (preUpscaleResult != nullptr)
        *preUpscaleResult = nullptr;

    auto& cfg = *Config::Instance();

    const auto startupMode = cfg.DlssNrStartupGuard.value_or_default();
    if (startupMode == DlssNrStartupGuardMode::Frames)
    {
        const auto startupSkip = cfg.DlssNrSkipInitialFrames.value_or(-1);
        if (startupSkip > 0 && State::Instance().frameCount < static_cast<uint64_t>(startupSkip))
        {
            static bool loggedStartupSkip = false;
            if (!loggedStartupSkip)
            {
                loggedStartupSkip = true;
                LOG_INFO("DLSS-NR Vulkan: legacy frame startup guard is holding NR for {} host frames", startupSkip);
            }
            return;
        }
    }

    if (cfg.DlssNrDeferredDlss.value_or_default())
    {
        static bool warnedDeferred = false;
        if (!warnedDeferred)
        {
            LOG_WARN("DLSS-NR DeferredDLSS requires the D3D12 path or a D3D12 bridge; "
                     "native Vulkan leaves the clean SR frame unchanged");
            warnedDeferred = true;
        }
        return;
    }

    if (cfg.DlssNrFinishedPicture.value_or_default())
        return; // finished-picture composition requires a native D3D12 swapchain

    if (!cfg.DlssNrEnabled.value_or_default())
        return;

    if (cmdBuffer == VK_NULL_HANDLE || params == nullptr || device == VK_NULL_HANDLE ||
        physicalDevice == VK_NULL_HANDLE)
        return;

    std::lock_guard<std::mutex> lock(g_vkMutex);
    const auto pipeline = RuntimePipeline(cfg);
    // Ray Reconstruction keeps the game's Color, so pre-SR layers run after RR (see the pipeline header).
    const bool preSrAfterRR = PreSrLayersRunAfterRR(cfg, rayReconstruction);
    // ResidualAcrossRR: the pre-SR seam records an edit RR cannot take as input, the post-RR seam adds
    // it back onto RR's output (see the bridge above EvaluateVk).
    const bool residualBridge =
        rayReconstruction && !preSrAfterRR && cfg.DlssNrApplyAfterRR.value_or_default() && pipeline.beforeSr > 0 &&
        ShouldCarryResidualAcrossRR(pipeline, cfg.DlssNrResidualAcrossRr.has_value()
                                                  ? std::optional<bool>(cfg.DlssNrResidualAcrossRr.value())
                                                  : std::nullopt);
    const VkContextScope contextScope(PipelineContextFor(pipeline, beforeUpscale, false, preSrAfterRR));

    ++g_vk.evaluateCalls;

    if (g_vk.failed)
        return;

    if (IsFrameGenerationPaused())
    {
        if (!g_vk.frameGenerationPaused)
        {
            g_vk.frameGenerationPaused = true;
            LOG_INFO("DLSS-NR Vulkan: frame generation paused; holding the clean upscaler frame");
        }
        g_vk.reset = true;
        g_vk.passNeedsReset.fill(true);
        g_vk.preUpscaleReadPending = false;
        g_vk.waitingReason = "frame generation is paused; holding the clean frame";
        return;
    }

    if (g_vk.frameGenerationPaused)
    {
        g_vk.frameGenerationPaused = false;
        g_vk.reset = true;
        g_vk.passNeedsReset.fill(true);
        g_vk.preUpscaleReadPending = false;
        LOG_INFO("DLSS-NR Vulkan: frame generation resumed; resetting NR temporal history");
    }

    g_vk.waitingReason = "initialising the Vulkan model";

    // The game's own resources, already wrapped: NGX hands Vulkan resources over as
    // NVSDK_NGX_Resource_VK, so only this pass's own images need building.
    NVSDK_NGX_Resource_VK* colour = nullptr;
    NVSDK_NGX_Resource_VK* depth = nullptr;
    NVSDK_NGX_Resource_VK* motion = nullptr;

    params->Get(beforeUpscale ? NVSDK_NGX_Parameter_Color : NVSDK_NGX_Parameter_Output,
                (void**) &colour);
    params->Get(NVSDK_NGX_Parameter_Depth, (void**) &depth);
    params->Get(NVSDK_NGX_Parameter_MotionVectors, (void**) &motion);

    // The game's exposure, now read rather than only counted.
    //
    // What blocked this was the layout: a descriptor names the layout its image will be in when the
    // shader runs, NVIDIA's Vulkan header does not use the word "layout" once, and a barrier is no
    // safer because it needs the layout it is coming from. Three things in this tree answer it, and
    // they agree. FSR2Feature_Vk hands this same texture to FidelityFX as COMPUTE_READ, which its
    // Vulkan backend maps to SHADER_READ_ONLY_OPTIMAL, on a path that works in these games. The
    // D3D12-on-Vulkan bridge transitions the game's exposure image out of SHADER_READ_ONLY_OPTIMAL,
    // on a path that works. And the header stating nothing means there is no contract to break --
    // the convention is the contract.
    //
    // So it is bound in SHADER_READ_ONLY_OPTIMAL and no barrier is recorded: this never transitions a
    // resource it does not own. If a game turns out to leave it somewhere else the cost is a wrong
    // number, not a lost device, and the gate on the readback throws a wrong number away.
    NVSDK_NGX_Resource_VK* exposure = nullptr;
    float preExposure = 1.0f;
    const bool havePre =
        params->Get(NVSDK_NGX_Parameter_DLSS_Pre_Exposure, &preExposure) == NVSDK_NGX_Result_Success;

    params->Get(NVSDK_NGX_Parameter_ExposureTexture, (void**) &exposure);

    const bool gameExposureImageValid =
        exposure != nullptr && exposure->Type == NVSDK_NGX_RESOURCE_VK_TYPE_VK_IMAGEVIEW &&
        exposure->Resource.ImageViewInfo.ImageView != VK_NULL_HANDLE;

    static bool saidExposure = false;

    if (!saidExposure)
    {
        saidExposure = true;
        LOG_INFO("DLSS-NR Vulkan: exposure from the game: DLSS.Pre.Exposure {}, ExposureTexture {}",
                 havePre ? std::to_string(preExposure) : std::string("not supplied"),
                 exposure != nullptr ? "supplied" : "not supplied");
    }

    g_vk.exposureOffered = exposure != nullptr;
    g_vk.exposureEverOffered = g_vk.exposureEverOffered || g_vk.exposureOffered;

    if (havePre && std::isfinite(preExposure) && preExposure > 0.0f)
        g_vk.gamePreExposure = preExposure;

    const uint32_t requestedWhitePointSource = cfg.DlssNrWhitePointSource.value_or_default();
    const bool automaticSelection = requestedWhitePointSource == 4;
    if (requestedWhitePointSource != g_vk.exposureReadbackSource)
    {
        g_vk.exposureReadbackSource = requestedWhitePointSource;
        g_vk.meterFrames = 0;
        for (uint32_t& kind : g_vk.meterKind)
            kind = 0u;
        g_vk.autoExposureValue = 0.0f;
        g_vk.autoExposurePreExposure = 1.0f;
    }
    g_vk.autoExposureActive = false;

    // Take the grid written four dispatches ago. Retired by now, so this reads mapped memory rather
    // than waiting on the GPU -- which is the whole reason for the ring.
    if (g_vk.meterFrames >= kMeterSlots)
    {
        const void* mapped = g_vk.meterMapped[g_vk.meterFrames % kMeterSlots];

        if (mapped != nullptr)
        {
            float measured = 0.0f;
            std::memcpy(&measured, mapped, sizeof(float));

            if (g_vk.meterKind[g_vk.meterFrames % kMeterSlots] == 1u &&
                std::isfinite(measured) && measured > 0.0f)
                g_vk.gameExposure = measured;
            else if (g_vk.meterKind[g_vk.meterFrames % kMeterSlots] == 2u &&
                     std::isfinite(measured) && measured > 0.0f)
            {
                g_vk.autoExposureValue = measured;
                g_vk.autoExposurePreExposure = g_vk.meterPreExposure[g_vk.meterFrames % kMeterSlots];
            }
        }
    }

    // Said when it moves by more than a fiftieth, not every frame. Enough to see in a log that the
    // number is the game's and that it tracks the scene, without a line per frame.
    static float loggedExposure = -1.0f;

    if (g_vk.gameExposure > 1e-6f &&
        std::abs(loggedExposure - g_vk.gameExposure) > std::max(0.02f * g_vk.gameExposure, 1e-5f))
    {
        loggedExposure = g_vk.gameExposure;
        LOG_INFO("DLSS-NR Vulkan: the game's exposure is {}, pre-exposure {}, so white point {}",
                 g_vk.gameExposure, g_vk.gamePreExposure, g_vk.gamePreExposure / g_vk.gameExposure);
    }

    if (colour == nullptr || depth == nullptr || motion == nullptr)
    {
        static bool said = false;

        if (!said)
        {
            said = true;
            LOG_INFO("DLSS-NR Vulkan: the parameter block carried no {}",
                     colour == nullptr ? "output" : (depth == nullptr ? "depth" : "motion vectors"));
        }

        g_vk.waitingReason = colour == nullptr ? (beforeUpscale ? "the upscaler did not provide a Color input image"
                                                               : "the upscaler did not provide an output image")
                                                : (depth == nullptr ? "the upscaler did not provide depth"
                                                                     : "the upscaler did not provide motion vectors");

        return;
    }

    if (!ValidVkGuideResource(colour) || !ValidVkGuideResource(depth) || !ValidVkGuideResource(motion))
    {
        static bool saidInvalid = false;

        if (!saidInvalid)
        {
            saidInvalid = true;
            LOG_WARN("DLSS-NR Vulkan: the parameter block carried an invalid output, depth, or motion image view");
        }

        g_vk.waitingReason = "the upscaler provided an invalid output, depth, or motion image view";

        return;
    }

    if (residualBridge && !beforeUpscale)
    {
        // Post-RR seam: add the pre-SR edit recorded by this same evaluate onto RR's output first.
        const bool applied = ApplyVkResidual(cmdBuffer, params, colour);

        static bool announcedResidual = false;
        if (applied && !announcedResidual)
        {
            announcedResidual = true;
            LOG_INFO("DLSS-NR Vulkan: residual-across-RR active -- MV-reprojected accumulator, blend {:.2f}",
                     std::clamp(cfg.DlssNrResidualAcrossRrBlend.value_or_default(), 0.01f, 1.0f));
        }

        // A residual-only topology (NR -> RR) is complete here. With an NR layer after SR as well
        // (NR -> RR -> NR -> FG) the residual is only the bridge, and that layer runs on as usual.
        if (pipeline.betweenSrFg == 0)
        {
            if (applied)
                g_vk.waitingReason = "";
            return;
        }
    }

    if (residualBridge && beforeUpscale &&
        (cfg.DlssNrHoldFrame.value_or_default() || cfg.DlssNrDebugView.value_or_default() != 0 ||
         cfg.DlssNrCompare.value_or_default() != 0 || cfg.DlssNrShowSkinMask.value_or_default()))
    {
        // Same restriction as D3D12: those views write the frame directly, which the residual cannot carry.
        ResetResidualBridge();
        g_vk.waitingReason = "disable Hold frame, Compare and Debug view for residual-across-RR";
        return;
    }

    const uint32_t width = colour->Resource.ImageViewInfo.Width;
    const uint32_t height = colour->Resource.ImageViewInfo.Height;
    // Reject a pre-SR format before touching the shared session. Otherwise every pre/post fallback
    // pair could rebuild the session twice and invalidate commands recorded earlier in this buffer.
    if (beforeUpscale && colour->Resource.ImageViewInfo.Format != VK_FORMAT_R16G16B16A16_SFLOAT)
    {
        g_vk.waitingReason = "pre-SR NR requires an FP16 DLSS Color input; falling back to post-SR NR";
        return;
    }
    const unsigned int createFlags = GameCreateFlags(params);
    uint32_t renderWidth = 0;
    uint32_t renderHeight = 0;
    uint32_t depthX = 0;
    uint32_t depthY = 0;
    uint32_t motionX = 0;
    uint32_t motionY = 0;

    params->Get(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, &renderWidth);
    params->Get(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, &renderHeight);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_Depth_Subrect_Base_X, &depthX);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_Depth_Subrect_Base_Y, &depthY);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_X, &motionX);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_Y, &motionY);

    uint32_t outputWidth = width;
    uint32_t outputHeight = height;
    uint32_t declaredWidth = 0;
    uint32_t declaredHeight = 0;
    params->Get(NVSDK_NGX_Parameter_OutWidth, &declaredWidth);
    params->Get(NVSDK_NGX_Parameter_OutHeight, &declaredHeight);

    if (!beforeUpscale && declaredWidth != 0 && declaredHeight != 0)
    {
        outputWidth = declaredWidth;
        outputHeight = declaredHeight;
    }

    const auto guides = ResolveGuideRegions(
        { depth->Resource.ImageViewInfo.Width, depth->Resource.ImageViewInfo.Height },
        { motion->Resource.ImageViewInfo.Width, motion->Resource.ImageViewInfo.Height },
        { renderWidth, renderHeight }, { outputWidth, outputHeight },
        (createFlags & NVSDK_NGX_DLSS_Feature_Flags_MVLowRes) != 0, depthX, depthY, motionX, motionY);

    if (!guides.depth.valid() || !guides.motion.valid())
    {
        static bool saidInvalidRegion = false;

        if (!saidInvalidRegion)
        {
            saidInvalidRegion = true;
            LOG_WARN("DLSS-NR Vulkan: depth or motion subrect is outside its image allocation");
        }

        g_vk.waitingReason = "the depth or motion subrect is outside its image allocation";

        return;
    }

    if (startupMode == DlssNrStartupGuardMode::Auto)
    {
        // Epoch: presented frames when the Vulkan present hook is counting them. If it is not (a
        // present path we do not hook), fall back to evaluate calls so the guard can still arm --
        // weaker, since two seams in one frame count twice, but never stuck. The offset keeps the
        // epoch monotonic when the present counter starts moving later.
        const uint64_t presented = State::Instance().frameCount;
        const uint64_t epoch = presented != 0 ? (1ull << 40) + presented : g_vk.evaluateCalls;

        // The game's reset for THIS frame, not g_vk.reset: that one is our own history flag, starts
        // true and is cleared only after a successful evaluate -- which the guard sits in front of,
        // so passing it kept the guard resetting itself forever.
        unsigned int gameResetNow = 0;
        params->Get(NVSDK_NGX_Parameter_Reset, &gameResetNow);

        DlssNrStartupContract contract {};
        contract.submissionEpoch = epoch;
        contract.historyKey = reinterpret_cast<uintptr_t>(params);
        // Stage-invariant sizes: before SR `width` is the render size and after SR the display size,
        // so a shared state seeing both seams would never observe the same contract twice. The depth
        // guide is render-sized in both, and the declared output is the display size in both.
        contract.renderWidth = renderWidth != 0 ? renderWidth : guides.depth.width;
        contract.renderHeight = renderHeight != 0 ? renderHeight : guides.depth.height;
        contract.outputWidth = declaredWidth != 0 ? declaredWidth : outputWidth;
        contract.outputHeight = declaredHeight != 0 ? declaredHeight : outputHeight;
        contract.depthBaseX = depthX;
        contract.depthBaseY = depthY;
        contract.motionBaseX = motionX;
        contract.motionBaseY = motionY;
        contract.beforeUpscale = beforeUpscale;
        contract.afterRayReconstruction = afterRayReconstruction;
        contract.motionVectorsLowResolution = (createFlags & NVSDK_NGX_DLSS_Feature_Flags_MVLowRes) != 0;
        const bool valid = contract.renderWidth != 0 && contract.renderHeight != 0 &&
                           contract.outputWidth != 0 && contract.outputHeight != 0;
        if (!g_vk.startupGuard.Observe(contract, valid, gameResetNow != 0))
        {
            g_vk.waitingReason = "waiting for a stable Vulkan resource contract";

            static bool loggedEpochFallback = false;
            if (presented == 0 && !loggedEpochFallback)
            {
                loggedEpochFallback = true;
                LOG_INFO("DLSS-NR Vulkan: no presented-frame count yet; startup guard is using evaluate calls");
            }

            return;
        }
    }

    const auto configuredGuideMode = ConfiguredDlssNrGuideMode(cfg);
    const bool mvLowRes = (createFlags & NVSDK_NGX_DLSS_Feature_Flags_MVLowRes) != 0;
    const bool depthInverted = (createFlags & NVSDK_NGX_DLSS_Feature_Flags_DepthInverted) != 0;
    const uint32_t sourceGuideWidth = guides.depth.width;
    const uint32_t sourceGuideHeight = guides.depth.height;
    const uint32_t sourceMotionWidth = guides.motion.width;
    const uint32_t sourceMotionHeight = guides.motion.height;
    uint32_t guideWidth = sourceGuideWidth;
    uint32_t guideHeight = sourceGuideHeight;
    uint32_t motionWidth = sourceMotionWidth;
    uint32_t motionHeight = sourceMotionHeight;
    uint32_t depthBaseX = guides.depth.x;
    uint32_t depthBaseY = guides.depth.y;
    uint32_t motionBaseX = guides.motion.x;
    uint32_t motionBaseY = guides.motion.y;
    const bool guideMismatch = guides.depth.width != outputWidth ||
                                guides.depth.height != outputHeight ||
                                guides.motion.width != outputWidth ||
                                guides.motion.height != outputHeight;
    NVSDK_NGX_Resource_VK* depthForEvaluate = depth;
    NVSDK_NGX_Resource_VK* motionForEvaluate = motion;
    bool guideWasUpscaled = false;

    if (width == 0 || height == 0)
    {
        g_vk.waitingReason = "the upscaler output has no size";
        return;
    }

    if (!beforeUpscale)
    {
        if (configuredGuideMode == DlssNrPostSrGuideMode::LowResolution && !mvLowRes)
        {
            LOG_WARN("DLSS-NR Vulkan: low-resolution post-SR guides require MVLowRes; skipping NR2 safely");
            g_vk.waitingReason = "Vulkan low-resolution post-SR guides require the MVLowRes contract";
            return;
        }

        if (configuredGuideMode == DlssNrPostSrGuideMode::Native && guideMismatch)
        {
            LOG_WARN("DLSS-NR Vulkan: native post-SR guides do not match the target; skipping NR2 safely "
                     "(depth {}x{}, motion {}x{}, target {}x{})", sourceGuideWidth, sourceGuideHeight,
                     sourceMotionWidth, sourceMotionHeight, outputWidth, outputHeight);
            g_vk.waitingReason = "Vulkan native post-SR guides do not match the target resolution";
            return;
        }
    }

    // The model's working size. The slider is a fraction of the frame; at 1 it is the frame, and the
    // reduced path below never runs, so automatic mode uses the active frame extent on every seam.
    // Above 1 the model supersamples (up to 2x): the proxy is enlarged, the model runs above native,
    // and superDown averages the answer back. Vulkan matches the D3D12 cap.
    const float workScale = EffectiveWorkingScale(cfg);
    const uint32_t workWidth = WorkingExtent(width, workScale);
    const uint32_t workHeight = WorkingExtent(height, workScale);
    const bool reduced = workWidth != width || workHeight != height;

    g_vk.instance = instance;
    g_vk.physicalDevice = physicalDevice;

    // A device change invalidates everything. The OLD device is presumed dead here -- the game
    // destroyed it, which already freed every resource made on it -- so abandon those handles rather
    // than call vkDestroy*/wait-idle on a dead device (that would be use-after-free). Rebuild fresh.
    if (g_vkDeviceOwner != VK_NULL_HANDLE && g_vkDeviceOwner != device)
    {
        ShutdownAllVkContexts(false);
        g_vkNgxInitialised = false;
    }
    g_vkDeviceOwner = device;

    if (g_vk.device != device)
    {
        ShutdownVkContext(false);
        g_vk.device = device;
        g_vk.instance = instance;
        g_vk.physicalDevice = physicalDevice;
    }

    if (!LoadForwarder())
        return;

    // Initialise NGX on this device, once. The snippet path is the model itself; the forwarder loads
    // it so the caller gate sees a module named nvngx.dll.
    if (!g_vkNgxInitialised)
    {
        auto snippet = FindSnippet();

        if (!snippet.has_value())
        {
            Fail("nvngx_dlssnr.dll was not found beside OptiScaler or the game");
            return;
        }

        const int probe = g_vk.probe != nullptr ? g_vk.probe(snippet->wstring().c_str()) : 0;

        // Four bits, one per entry point. Anything short of fifteen means the model's Vulkan surface
        // is not entirely reachable and there is no point going further.
        if (probe != 15)
        {
            LOG_ERROR("DLSS-NR Vulkan: the model's Vulkan surface is incomplete (probe {})", probe);
            Fail("the model does not expose a complete Vulkan surface");
            return;
        }

        const int result =
            g_vk.init(snippet->wstring().c_str(), State::Instance().NVNGX_ApplicationDataPath.c_str(),
                      (void*) instance, (void*) physicalDevice, (void*) device, 0x0000015);

        if (result != 1)
        {
            LOG_ERROR("DLSS-NR Vulkan: NVSDK_NGX_VULKAN_Init_Ext returned {}", result);
            Fail("the model would not initialise on this Vulkan device");
            return;
        }

        g_vkNgxInitialised = true;
        g_vk.ngxInitialised = true;
        LOG_INFO("DLSS-NR Vulkan: the model initialised on this device");
    }

    if (g_vk.capabilityParams == nullptr)
    {
        if (NVSDK_NGX_VULKAN_AllocateParameters(&g_vk.capabilityParams) != NVSDK_NGX_Result_Success ||
            g_vk.capabilityParams == nullptr)
        {
            Fail("a parameter block could not be allocated");
            return;
        }
    }

    // Discover the live block before any feature parameters or presets are written.
    DiscoverFloatSlot(g_vk.capabilityParams);

    if (g_vk.queryPool == VK_NULL_HANDLE)
    {
        VkPhysicalDeviceProperties props {};
        vkGetPhysicalDeviceProperties(physicalDevice, &props);

        // A period of zero means the device does not support timestamps on this queue. The pass runs
        // regardless; it simply reports no cost, which is what the D3D12 path does when its heap is
        // unavailable.
        g_vk.timestampPeriod = props.limits.timestampPeriod;

        if (g_vk.timestampPeriod > 0.0f)
        {
            VkQueryPoolCreateInfo info {};
            info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            info.queryType = VK_QUERY_TYPE_TIMESTAMP;
            info.queryCount = kTimingSlots * 2;

            if (vkCreateQueryPool(device, &info, nullptr, &g_vk.queryPool) != VK_SUCCESS)
            {
                g_vk.queryPool = VK_NULL_HANDLE;
                LOG_INFO("DLSS-NR Vulkan: no timestamp pool, the pass will not report its cost");
            }
        }
    }

    if (g_vk.pass == nullptr)
    {
        g_vk.pass = std::make_unique<DlssNr_Vk>("Neural Rendering", device, physicalDevice);

        if (!g_vk.pass->IsInit())
        {
            g_vk.pass.reset();
            Fail("the composition pass could not be created");
            return;
        }
    }

    const auto passRange = PipelinePassesForStage(cfg, beforeUpscale, false, preSrAfterRR);
    if (preSrAfterRR && !beforeUpscale)
    {
        static bool announcedPreSrAfterRR = false;
        if (!announcedPreSrAfterRR)
        {
            announcedPreSrAfterRR = true;
            LOG_INFO("DLSS-NR Vulkan: Ray Reconstruction keeps the game's Color, so the pre-SR NR layer(s) "
                     "run after RR instead (enable ResidualAcrossRR to keep a pre-RR edit)");
        }
    }
    const unsigned int requestedPasses = passRange.count;
    const unsigned int passOffset = passRange.offset;
    const unsigned int requestedPassEnd = std::min(passOffset + requestedPasses, MaxPassCount);

    if (requestedPasses == 0 || passOffset >= MaxPassCount || requestedPassEnd <= passOffset)
    {
        g_vk.waitingReason = "the selected pipeline has no NR layer for this stage";
        return;
    }

    // Do not evaluate, rebuild, or destroy features whose creation is still merely recorded.
    // The event is retained until teardown; it may still be referenced by the game's command buffer.
    for (unsigned int pass = 0; pass < MaxPassCount; ++pass)
    {
        if (g_vk.createdEvents[pass] == VK_NULL_HANDLE)
            continue;
        const VkResult ready = vkGetEventStatus(device, g_vk.createdEvents[pass]);
        if (ready == VK_EVENT_RESET)
        {
            g_vk.waitingReason = "waiting for Vulkan NR feature creation to complete on the GPU";
            return;
        }
        if (ready != VK_EVENT_SET)
        {
            Fail("could not query Vulkan NR feature creation completion");
            return;
        }
    }

    bool rawTuningChanged = false;
    // Check inactive-but-already-built layers too. A user can tune pass 2 while running one pass;
    // keeping that stale feature around would make the later pass silently ignore the new setting.
    for (unsigned int pass = 0; pass < MaxPassCount; ++pass)
    {
        if ((pass == 0 ? g_vk.feature : g_vk.passFeatures[pass]) != nullptr &&
            (g_vk.builtTuning[pass] != PassTuning(cfg, pass) ||
             g_vk.builtPreset[pass] != PassPreset(cfg, pass) ||
             g_vk.builtStyle[pass] != PassStyle(cfg, pass)))
            rawTuningChanged = true;
    }

    const bool dimensionChanged = g_vk.width != width || g_vk.height != height ||
                                  g_vk.workWidth != workWidth || g_vk.workHeight != workHeight;
    const bool tuningOnlyChanged = g_vk.feature != nullptr && rawTuningChanged && !dimensionChanged;
    if (tuningOnlyChanged)
        g_vk.tuningTransition.StartOrReverse(true);
    else if (!rawTuningChanged)
        g_vk.tuningTransition.CancelIfSettingReverted(false, g_vk.feature != nullptr);
    const bool tuningTransitionRebuild =
        tuningOnlyChanged && g_vk.tuningTransition.phase == NrTuningTransition::Phase::AwaitingCreate;
    const bool tuningChanged = rawTuningChanged &&
                               (!tuningOnlyChanged || tuningTransitionRebuild);

    // Resize. The feature is built for a size and has to be rebuilt when the frame OR the working
    // size changes -- moving the slider is a rebuild, which is why it is compared here.
    if (dimensionChanged || tuningChanged)
    {
        // This block releases the feature and frees the surfaces below IMMEDIATELY. A frame-size
        // change is already fenced by the game -- it recreates the swapchain around it -- but moving
        // the working-scale slider is not: the game is mid-flight and previous frames' command
        // buffers still reference the feature and images about to be destroyed. Freeing a Vulkan
        // resource that in-flight GPU work still touches is device removal (ERR_GFX_STATE, reproduced
        // on RDR2 and Enshrouded by dragging the model-resolution slider). Drain the device first.
        // Only the rare resize path reaches here, so the CPU stall is a one-off hitch, not per-frame.
        if (g_vk.device != VK_NULL_HANDLE && vkDeviceWaitIdle(g_vk.device) != VK_SUCCESS)
        {
            Fail("the Vulkan device could not be drained before rebuilding NR");
            return;
        }

        if (g_vk.feature != nullptr && g_vk.release != nullptr)
        {
            g_vk.release(g_vk.feature);
            g_vk.feature = nullptr;
        }

        for (unsigned int pass = 1; pass < MaxPassCount; ++pass)
        {
            if (g_vk.passFeatures[pass] != nullptr && g_vk.release != nullptr)
                g_vk.release(g_vk.passFeatures[pass]);
            g_vk.passFeatures[pass] = nullptr;
            g_vk.passNeedsReset[pass] = true;
        }
        for (auto& event : g_vk.createdEvents)
        {
            if (event != VK_NULL_HANDLE)
                vkDestroyEvent(device, event, nullptr);
            event = VK_NULL_HANDLE;
        }
        g_vk.activePasses = 0;

        const VkFormat working = VK_FORMAT_R16G16B16A16_SFLOAT;

        // The meter and the 1x1 result are fixed-size resources, so they are built once alongside the
        // rest of the pass. Both are storage + sampled because the two reduction stages run back to back.
        const bool meterReady =
            (g_vk.meter.Valid() || CreateImage(g_vk.meter, kMeterSide, kMeterSide,
                                                VK_FORMAT_R32_SFLOAT, true)) &&
            (g_vk.autoExposure.Valid() || CreateImage(g_vk.autoExposure, 1, 1, VK_FORMAT_R32_SFLOAT, true)) &&
            CreateMeterReadback();

        if (!meterReady)
            LOG_WARN("DLSS-NR Vulkan: no exposure meter; automatic exposure is unavailable");

        DestroyImage(g_vk.proxySmall);
        DestroyImage(g_vk.passScratch);
        DestroyImage(g_vk.outputNative);
        DestroyImage(g_vk.preUpscale);
        DestroyImage(g_vk.depthUpscaled);
        DestroyImage(g_vk.motionUpscaled);
        DestroyImage(g_vk.depthSmall);
        DestroyImage(g_vk.motionSmall);
        g_vk.guideStrategyValid = false;
        g_vk.preUpscaleReadPending = false;

        // output is the model's target, so it is the working size. proxy and keep are full: proxy is
        // the source the downsample reads, keep is the untouched frame the resolve composites onto.
        // outputNative is the native buffer the supersample down-leg averages the answer into.
        const bool ok = CreateImage(g_vk.output, workWidth, workHeight, working, true) &&
                        CreateImage(g_vk.proxy, width, height, working, true) &&
                        CreateImage(g_vk.keep, width, height, working, true) &&
                        (!reduced || CreateImage(g_vk.proxySmall, workWidth, workHeight, working, true)) &&
                        (workScale <= 1.0f || CreateImage(g_vk.outputNative, width, height, working, true));

        if (!ok)
        {
            Fail("the pass could not allocate its own surfaces");
            return;
        }

        g_vk.width = width;
        g_vk.height = height;
        g_vk.workWidth = workWidth;
        g_vk.workHeight = workHeight;
        // A rebuilt feature restarts the edit; do not reproject a layer made by the old one.
        if (residualBridge)
            g_vkResidual.primed = false;
        g_vk.builtBeforeUpscale = beforeUpscale;
        g_vk.reset = true;
    }

    // The second layer must never use the first layer's output as both input and output. Allocate
    // a second owned image once and retain it when the user drops back to one pass: previous command
    // buffers can still contain references to it until the game's next fence.
    if (requestedPasses > 1 && !g_vk.passScratch.Valid())
    {
        if (!CreateImage(g_vk.passScratch, workWidth, workHeight, VK_FORMAT_R16G16B16A16_SFLOAT, true))
        {
            Fail("could not allocate Vulkan NR multi-pass image; reduce passes or retry");
            return;
        }
        else
        {
            g_vk.passNeedsReset[1] = true;
            g_vk.passNeedsReset[2] = true;
        }
    }

    if (beforeUpscale && (!g_vk.preUpscale.Valid() || g_vk.preUpscale.width != width ||
                          g_vk.preUpscale.height != height ||
                          g_vk.preUpscale.format != VK_FORMAT_R16G16B16A16_SFLOAT))
    {
        if (g_vk.preUpscale.Valid())
            vkDeviceWaitIdle(device);
        g_vk.preUpscaleReadPending = false;

        VkFormatProperties formatProperties {};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R16G16B16A16_SFLOAT, &formatProperties);
        if ((formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) == 0)
        {
            g_vk.waitingReason = "the Vulkan device does not support FP16 storage images";
            return;
        }

        if (!CreateImage(g_vk.preUpscale, width, height, VK_FORMAT_R16G16B16A16_SFLOAT, true))
        {
            g_vk.waitingReason = "the private pre-SR Color image could not be created";
            return;
        }
    }

    if (g_vk.feature == nullptr)
    {
        VkEventCreateInfo eventInfo { VK_STRUCTURE_TYPE_EVENT_CREATE_INFO };
        if (vkCreateEvent(device, &eventInfo, nullptr, &g_vk.createdEvents[0]) != VK_SUCCESS)
        {
            Fail("could not create the Vulkan NR readiness event");
            return;
        }
        const auto tuning = PassTuning(cfg, 0);
        g_vk.feature = g_vk.create(
            (void*) cmdBuffer, g_vk.capabilityParams, workWidth, workHeight, (int) PassPreset(cfg, 0),
            tuning.intensity, (int) PassStyle(cfg, 0), tuning.structure, tuning.tone, tuning.skin,
            tuning.autoMask ? 1 : 0, 1);

        if (g_vk.feature == nullptr)
        {
            vkDestroyEvent(device, g_vk.createdEvents[0], nullptr);
            g_vk.createdEvents[0] = VK_NULL_HANDLE;
            Fail("the model would not build a feature on this device");
            return;
        }

        LOG_INFO("DLSS-NR Vulkan: feature up at {}x{} (frame {}x{})", workWidth, workHeight, width, height);
        g_vk.builtTuning[0] = tuning;
        g_vk.tuningTransition.FeatureCreated(tuningTransitionRebuild);
        g_vk.builtPreset[0] = PassPreset(cfg, 0);
        g_vk.builtStyle[0] = PassStyle(cfg, 0);
        vkCmdSetEvent(cmdBuffer, g_vk.createdEvents[0], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        g_vk.reset = true;
        g_vk.waitingReason = "waiting for Vulkan NR feature creation to complete on the GPU";
        return;
    }

    // Build at most one missing additional temporal feature per callback. The model's create call
    // records work on this command buffer; evaluating it before this buffer has been submitted is a
    // known GPU-hang pattern on the D3D12 sibling path. GPU-event staging confirms completion
    // without stalling the whole device every frame.
    if (passOffset > 0 || g_vk.passScratch.Valid())
    {
        for (unsigned int pass = std::max(1u, passOffset); pass < requestedPassEnd; ++pass)
        {
            if (g_vk.passFeatures[pass] != nullptr)
                continue;

            VkEventCreateInfo eventInfo { VK_STRUCTURE_TYPE_EVENT_CREATE_INFO };
            if (vkCreateEvent(device, &eventInfo, nullptr, &g_vk.createdEvents[pass]) != VK_SUCCESS)
            {
                Fail("could not create the Vulkan NR readiness event");
                return;
            }
            const auto tuning = PassTuning(cfg, pass);
            g_vk.passFeatures[pass] = g_vk.create(
                (void*) cmdBuffer, g_vk.capabilityParams, workWidth, workHeight, (int) PassPreset(cfg, pass),
                tuning.intensity, (int) PassStyle(cfg, pass), tuning.structure, tuning.tone, tuning.skin,
                tuning.autoMask ? 1 : 0, 1);

            if (g_vk.passFeatures[pass] == nullptr)
            {
                vkDestroyEvent(device, g_vk.createdEvents[pass], nullptr);
                g_vk.createdEvents[pass] = VK_NULL_HANDLE;
                LOG_ERROR("DLSS-NR Vulkan: feature for pass {} could not be created", pass + 1);
                Fail("an additional Vulkan NR layer could not be created; reduce passes or retry");
                return;
            }

            g_vk.passNeedsReset[pass] = true;
            g_vk.reset = true; // Other layers skipped frames while the new layer was being built.
            g_vk.builtTuning[pass] = tuning;
            g_vk.builtPreset[pass] = PassPreset(cfg, pass);
            g_vk.builtStyle[pass] = PassStyle(cfg, pass);
            vkCmdSetEvent(cmdBuffer, g_vk.createdEvents[pass], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            LOG_INFO("DLSS-NR Vulkan: feature for pass {} built; waiting for GPU completion", pass + 1);
            g_vk.waitingReason = "waiting for Vulkan NR feature creation to complete on the GPU";
            return;
        }
    }

    // From here the call has all required Vulkan inputs and is no longer waiting for the game's
    // parameter block. A later failure is latched and shown separately by FailureReasonVk().
    g_vk.waitingReason = "";

    // Strategy B is a Vulkan-only explicit guide resample. It is deliberately attempted only for a
    // mismatched post-SR guide; matching guides use strategy A without an unnecessary extra pass.
    //
    // heokami-037 to -044 made Auto prefer C here while B lost the Vulkan device in Arknights: Endfield.
    // The cause was the guide shaders' SPIR-V bindings (every resource at binding 0), fixed in
    // heokami-044; Auto is B -> C -> A again, as on D3D12.
    if (!beforeUpscale && guideMismatch &&
        (configuredGuideMode == DlssNrPostSrGuideMode::Upscale ||
         configuredGuideMode == DlssNrPostSrGuideMode::Auto))
    {
        const auto tryGuideUpscale = [&]() -> bool
        {
            if (!GuideUpscaleFormatsSupported(physicalDevice, depth, motion))
            {
                LOG_WARN("DLSS-NR Vulkan: guide upscale formats are unsupported on this device");
                return false;
            }

            if (g_vk.guidePass == nullptr)
            {
                auto candidate = std::make_unique<DlssNr_Guide_Vk>(
                    "DLSS-NR Vulkan guide", device, physicalDevice);
                if (!candidate->IsInit())
                {
                    LOG_WARN("DLSS-NR Vulkan: guide upscale compute pass could not be created");
                    return false;
                }
                g_vk.guidePass = std::move(candidate);
            }

            const auto ensureGuideImage = [&](OwnedImage& image, VkFormat format) -> bool
            {
                if (image.Valid() && image.width == outputWidth && image.height == outputHeight &&
                    image.format == format)
                    return true;

                if (image.Valid())
                    vkDeviceWaitIdle(device);
                return CreateImage(image, outputWidth, outputHeight, format, false);
            };

            if (!ensureGuideImage(g_vk.depthUpscaled, VK_FORMAT_R32_SFLOAT) ||
                !ensureGuideImage(g_vk.motionUpscaled, VK_FORMAT_R32G32_SFLOAT))
                return false;

            const uint32_t guideDiag = cfg.DlssNrGuideUpscaleDiag.value_or_default();
            static uint32_t loggedGuideDiag = 0;
            if (guideDiag != 0 && loggedGuideDiag != guideDiag)
            {
                loggedGuideDiag = guideDiag;
                static const char* const kDiagNames[] = {
                    "off", "upscale runs, model gets the game's guides",
                    "game guides not read, model gets zeroed upscaled guides",
                    "only the game's depth is read, model gets the game's guides",
                    "only the game's motion is read, model gets the game's guides" };
                LOG_WARN("DLSS-NR Vulkan: guide upscale diagnostic mode {} active ({})", guideDiag,
                         kDiagNames[std::min(guideDiag, 4u)]);
            }

            // What the game handed over, once per change: the shape of an image is the first suspect
            // when sampling it is what fails, and Vulkan cannot be asked for it after creation.
            {
                static VkImage loggedDepthImage = VK_NULL_HANDLE;
                static VkImage loggedMotionImage = VK_NULL_HANDLE;
                const auto describe = [](const char* what, const NVSDK_NGX_Resource_VK* r)
                {
                    const auto& info = r->Resource.ImageViewInfo;
                    LOG_INFO("DLSS-NR Vulkan guide source {}: format {}, {}x{}, aspect 0x{:X}, mips {}+{}, "
                             "layers {}+{}, type {}, read/write {}",
                             what, (int) info.Format, info.Width, info.Height,
                             (uint32_t) info.SubresourceRange.aspectMask, info.SubresourceRange.baseMipLevel,
                             info.SubresourceRange.levelCount, info.SubresourceRange.baseArrayLayer,
                             info.SubresourceRange.layerCount, (int) r->Type, r->ReadWrite ? "yes" : "no");
                };
                if (depth->Resource.ImageViewInfo.Image != loggedDepthImage)
                {
                    loggedDepthImage = depth->Resource.ImageViewInfo.Image;
                    describe("depth", depth);
                }
                if (motion->Resource.ImageViewInfo.Image != loggedMotionImage)
                {
                    loggedMotionImage = motion->Resource.ImageViewInfo.Image;
                    describe("motion", motion);
                }
            }

            if (guideDiag == 2)
            {
                // Half of strategy B: the model consumes full-resolution guides, but nothing reads the
                // game's images. Zeroed guides are wrong to look at and harmless to the GPU.
                const VkClearColorValue zero {};
                const VkImageSubresourceRange colourRange { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

                for (OwnedImage* image : { &g_vk.depthUpscaled, &g_vk.motionUpscaled })
                {
                    Transition(cmdBuffer, *image, VK_IMAGE_LAYOUT_GENERAL);
                    vkCmdClearColorImage(cmdBuffer, image->image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &colourRange);

                    VkImageMemoryBarrier cleared {};
                    cleared.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                    cleared.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    cleared.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                    cleared.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
                    cleared.newLayout = VK_IMAGE_LAYOUT_GENERAL;
                    cleared.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    cleared.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    cleared.image = image->image;
                    cleared.subresourceRange = colourRange;
                    vkCmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1,
                                         &cleared);

                    Transition(cmdBuffer, *image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                }
            }

            DlssNrGuideUpscaleConstants depthConstants {};
            depthConstants.SourceWidth = depth->Resource.ImageViewInfo.Width;
            depthConstants.SourceHeight = depth->Resource.ImageViewInfo.Height;
            depthConstants.SourceBaseX = guides.depth.x;
            depthConstants.SourceBaseY = guides.depth.y;
            depthConstants.SourceActiveWidth = guides.depth.width;
            depthConstants.SourceActiveHeight = guides.depth.height;
            depthConstants.TargetWidth = outputWidth;
            depthConstants.TargetHeight = outputHeight;
            depthConstants.DepthInverted = depthInverted ? 1u : 0u;

            DlssNrGuideUpscaleConstants motionConstants = depthConstants;
            motionConstants.SourceWidth = motion->Resource.ImageViewInfo.Width;
            motionConstants.SourceHeight = motion->Resource.ImageViewInfo.Height;
            motionConstants.SourceBaseX = guides.motion.x;
            motionConstants.SourceBaseY = guides.motion.y;
            motionConstants.SourceActiveWidth = guides.motion.width;
            motionConstants.SourceActiveHeight = guides.motion.height;

            Transition(cmdBuffer, g_vk.depthUpscaled, VK_IMAGE_LAYOUT_GENERAL);
            Transition(cmdBuffer, g_vk.motionUpscaled, VK_IMAGE_LAYOUT_GENERAL);
            const bool skipDepthRead = guideDiag == 2 || guideDiag == 4;
            const bool skipMotionRead = guideDiag == 2 || guideDiag == 3;
            const bool depthOk = skipDepthRead || g_vk.guidePass->DispatchDepth(
                cmdBuffer, depthConstants, DepthReadView(device, depth), g_vk.depthUpscaled.view,
                GuideSourceLayout(depth->Resource.ImageViewInfo.Format));
            const bool motionOk = depthOk && (skipMotionRead || g_vk.guidePass->DispatchMotion(
                cmdBuffer, motionConstants, motion->Resource.ImageViewInfo.ImageView,
                g_vk.motionUpscaled.view, GuideSourceLayout(motion->Resource.ImageViewInfo.Format)));
            if (!depthOk || !motionOk)
            {
                // A partial dispatch can leave one or both private outputs in GENERAL. Restore their
                // tracked layouts before Auto falls through to strategy C/A; otherwise the next frame
                // would reuse an image with a stale layout and can trigger a Vulkan validation error or
                // device loss.
                Transition(cmdBuffer, g_vk.depthUpscaled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                Transition(cmdBuffer, g_vk.motionUpscaled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                LOG_WARN("DLSS-NR Vulkan: guide upscale dispatch failed (depth {}, motion {})",
                         depthOk ? "ok" : "failed", motionOk ? "ok" : "failed");
                return false;
            }

            Transition(cmdBuffer, g_vk.depthUpscaled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            Transition(cmdBuffer, g_vk.motionUpscaled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

            // Diagnostic modes 1, 3 and 4: the game's guides (both, depth only, motion only) are read and
            // upscaled, but the model evaluates with the originals, exactly as strategy C would.
            if (guideDiag == 1 || guideDiag == 3 || guideDiag == 4)
                return true;

            depthForEvaluate = &g_vk.depthUpscaled.ngx;
            motionForEvaluate = &g_vk.motionUpscaled.ngx;
            guideWidth = outputWidth;
            guideHeight = outputHeight;
            motionWidth = outputWidth;
            motionHeight = outputHeight;
            depthBaseX = 0;
            depthBaseY = 0;
            motionBaseX = 0;
            motionBaseY = 0;
            guideWasUpscaled = true;
            // Once per change of state, not once per frame.
            if (!g_vk.guideStrategyValid || g_vk.guideStrategy != DlssNrPostSrGuideMode::Upscale)
                LOG_INFO("DLSS-NR Vulkan: post-SR guide strategy B selected ({}x{} -> {}x{})",
                         sourceGuideWidth, sourceGuideHeight, outputWidth, outputHeight);
            return true;
        };

        if (!tryGuideUpscale())
        {
            if (configuredGuideMode == DlssNrPostSrGuideMode::Upscale)
            {
                g_vk.waitingReason = "Vulkan post-SR guide upscale is unavailable";
                return;
            }

            if (mvLowRes)
            {
                LOG_WARN("DLSS-NR Vulkan: Auto guide strategy B unavailable, falling back to C");
                LOG_INFO("DLSS-NR Vulkan: post-SR guide strategy C selected");
            }
            else
            {
                LOG_WARN("DLSS-NR Vulkan: Auto guide strategy B unavailable, falling back to C");
                LOG_WARN("DLSS-NR Vulkan: Auto guide strategy C unavailable, falling back to A");
                g_vk.waitingReason = "Vulkan post-SR guides do not match the target resolution";
                return;
            }
        }
    }

    if (!beforeUpscale && !guideWasUpscaled && configuredGuideMode == DlssNrPostSrGuideMode::Auto &&
        !guideMismatch)
        LOG_INFO("DLSS-NR Vulkan: Auto guide strategy A selected");

    const auto actualGuideStrategy = guideWasUpscaled
                                         ? DlssNrPostSrGuideMode::Upscale
                                         : (guideMismatch ? (mvLowRes ? DlssNrPostSrGuideMode::LowResolution
                                                                      : DlssNrPostSrGuideMode::Native)
                                                           : DlssNrPostSrGuideMode::Native);
    if (!beforeUpscale && (!g_vk.guideStrategyValid || g_vk.guideStrategy != actualGuideStrategy))
    {
        g_vk.guideStrategy = actualGuideStrategy;
        g_vk.guideStrategyValid = true;
        g_vk.reset = true;
        g_vk.pendingDlssReset = true;
        g_vk.passNeedsReset.fill(true);
        LOG_INFO("DLSS-NR Vulkan: active post-SR guide strategy is {}",
                 DlssNrGuideModeName(actualGuideStrategy));
    }

    // -----------------------------------------------------------------------------------------
    // Encode: the frame the upscaler wrote -> a display-referred proxy, plus an untouched copy
    // -----------------------------------------------------------------------------------------

    const bool gameSaysHdr = (createFlags & NVSDK_NGX_DLSS_Feature_Flags_IsHDR) != 0;

    // The game asking the upscaler to forget its history -- a cut, a teleport, a load. Same omission
    // as the D3D12 path had: the model's history was only ever reset by things that happened to us,
    // never by anything that happened in the game.
    {
        unsigned int gameReset = 0;

        if (params->Get(NVSDK_NGX_Parameter_Reset, &gameReset) == NVSDK_NGX_Result_Success &&
            gameReset != 0)
        {
            g_vk.reset = true;

            static unsigned long long resets = 0;
            ++resets;

            if (resets <= 3 || resets % 100 == 0)
                LOG_INFO("DLSS-NR Vulkan: the game asked for a history reset ({} so far)", resets);
        }
    }

    // Both have to agree. A game can set the HDR flag on a buffer that cannot hold open-ended light,
    // and encoding an already tone-mapped frame a second time looks washed out and banded.
    const bool linearHdr = gameSaysHdr && FormatCanHoldLinearHdr(colour->Resource.ImageViewInfo.Format);

    // The same rule as the D3D12 path, deliberately spelled the same way: the game divides its frame
    // by preExposure and multiplies by exposure, so undoing that is the divisor this pass wants, and
    // the slider becomes a trim on top rather than the answer.
    //
    // The trim is bounded here, at the point of use, rather than at the slider. Someone who found 64
    // by hand on the manual path and then switches the exposure source on keeps that 64 in their ini;
    // bounding it in the menu would leave the picture wrong for a reason the menu no longer showed.
    // Their value stays in the config untouched, so switching back to manual restores it.
    float whitePoint = cfg.DlssNrWhitePointScale.value_or_default();

    static bool saidEncoding = false;

    if (!saidEncoding)
    {
        saidEncoding = true;
        LOG_INFO("DLSS-NR Vulkan: the game's buffer is {} (flag {}, format {}), depth {}",
                 linearHdr ? "linear HDR" : "already tone-mapped", gameSaysHdr ? "set" : "clear",
                 (int) colour->Resource.ImageViewInfo.Format, depthInverted ? "inverted" : "normal");
    }

    DlssNrConstants encode {};
    encode.Mode = DlssNrMode_Encode;
    encode.Width = width;
    encode.Height = height;
    encode.WhitePoint = whitePoint;
    encode.Passthrough = linearHdr ? 0u : 1u;
    encode.ReversibleMode = cfg.DlssNrReversibleMode.value_or_default();
    encode.ApplyModel = cfg.DlssNrApplyModel.value_or_default() ? 1u : 0u;
    const float transitionWeight = std::clamp(g_vk.tuningTransition.weight, 0.0f, 1.0f);
    encode.TransferStrength = cfg.DlssNrTransferStrength.value_or_default() * transitionWeight;
    const auto strength = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 1.0f; };
    encode.SkinProtection = cfg.DlssNrSkinProtection.value_or_default();
    encode.ShowSkinMask = cfg.DlssNrShowSkinMask.value_or_default();
    encode.SkinDetail = strength(cfg.DlssNrSkinDetail.value_or_default());
    encode.SkinColour = cfg.DlssNrSkinToneEnabled.value_or_default() ? strength(cfg.DlssNrSkinColour.value_or_default()) : 0.0f;
    encode.EnvironmentDetail = strength(cfg.DlssNrEnvironmentDetail.value_or_default());
    encode.EnvironmentColour = strength(cfg.DlssNrEnvironmentColour.value_or_default());
    encode.ColourStrength = cfg.DlssNrColourStrength.value_or_default() * transitionWeight;
    encode.ChromaGuard = std::isfinite(cfg.DlssNrChromaGuard.value_or_default())
                             ? std::clamp(cfg.DlssNrChromaGuard.value_or_default(), 0.0f, 4.0f)
                             : 0.0f;
    encode.MaxRatio = cfg.DlssNrMaxRatio.value_or_default();
    encode.Transfer = cfg.DlssNrTransfer.value_or_default();
    encode.DebugScale = cfg.DlssNrWhitePointScale.value_or_default();
    encode.GuideWidth = guideWidth;
    encode.GuideHeight = guideHeight;
    const float framePreExposure =
        (std::isfinite(preExposure) && preExposure > 1e-6f) ? preExposure : 1.0f;
    encode.PreExposure = framePreExposure;
    encode.AutoExposureShadowProtection =
        std::clamp(cfg.DlssNrAutoExposureShadowProtection.value_or_default(), 0.0f, 100.0f);
    FillAutoExposureTrimConstantsVk(encode, cfg);

    bool usingAutoExposure = false;

    // Same-frame automatic exposure: raw linear HDR -> 64x64 exact tile means -> 1x1 exposure.
    // The 1x1 image is passed through the existing motion descriptor slot, preserving the Vulkan
    // descriptor layout and avoiding a new binding in the shared shader.
    const bool gameExposureReady = gameExposureImageValid && g_vk.gameExposure > 1e-6f;

    if ((requestedWhitePointSource == 2 || (automaticSelection && !gameExposureReady)) && linearHdr &&
        g_vk.meter.Valid() &&
        g_vk.autoExposure.Valid())
    {
        DlssNrConstants meterParams = encode;
        meterParams.Mode = DlssNrMode_AutoExposure;
        meterParams.Width = kMeterSide;
        meterParams.Height = kMeterSide;
        meterParams.ExposureSourceWidth = width;
        meterParams.ExposureSourceHeight = height;

        Transition(cmdBuffer, g_vk.meter, VK_IMAGE_LAYOUT_GENERAL);
        if (g_vk.pass->Dispatch(cmdBuffer, meterParams, kMeterSide, kMeterSide,
                                colour->Resource.ImageViewInfo.ImageView, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                VK_NULL_HANDLE, g_vk.meter.view, VK_NULL_HANDLE,
                                VK_IMAGE_LAYOUT_GENERAL))
        {
            Transition(cmdBuffer, g_vk.meter, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            Transition(cmdBuffer, g_vk.autoExposure, VK_IMAGE_LAYOUT_GENERAL);

            DlssNrConstants exposureParams = meterParams;
            exposureParams.Width = 1;
            exposureParams.Height = 1;
            if (g_vk.pass->Dispatch(cmdBuffer, exposureParams, 1, 1, g_vk.meter.view, VK_NULL_HANDLE,
                                    VK_NULL_HANDLE, VK_NULL_HANDLE, g_vk.autoExposure.view, VK_NULL_HANDLE,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
            {
                Transition(cmdBuffer, g_vk.autoExposure, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                usingAutoExposure = true;
                g_vk.autoExposureActive = true;
                encode.UseExposureWhitePoint = 1u;

                const unsigned long long slot = g_vk.meterFrames % kMeterSlots;
                g_vk.meterKind[slot] = 2u;
                g_vk.meterPreExposure[slot] = framePreExposure;
                if (g_vk.meterReadback[slot] != VK_NULL_HANDLE)
                {
                    Transition(cmdBuffer, g_vk.autoExposure, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

                    VkBufferImageCopy region {};
                    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                    region.imageExtent = { 1, 1, 1 };
                    vkCmdCopyImageToBuffer(cmdBuffer, g_vk.autoExposure.image,
                                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                           g_vk.meterReadback[slot], 1, &region);
                    Transition(cmdBuffer, g_vk.autoExposure, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

                    VkBufferMemoryBarrier toHost {};
                    toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                    toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                    toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    toHost.buffer = g_vk.meterReadback[slot];
                    toHost.offset = 0;
                    toHost.size = kMeterBytes;
                    vkCmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &toHost, 0,
                                         nullptr);
                    g_vk.meterFrames++;
                    ++g_vk.autoExposureFrames;
                }
            }
        }
    }

    uint32_t effectiveWhitePointSource = requestedWhitePointSource;
    if (automaticSelection)
        effectiveWhitePointSource = gameExposureReady
                                        ? 1u
                                        : (usingAutoExposure || g_vk.autoExposureValue > 1e-6f ? 2u : 0u);

    if (effectiveWhitePointSource == 1 && g_vk.gameExposure > 1e-6f)
    {
        const float baseWhitePoint = g_vk.gamePreExposure / g_vk.gameExposure;
        const auto anchors = ParseExposureTrimAnchorsVk(cfg.DlssNrGameExposureTrimAnchors.value_or_default());
        const float trim = ExposureTrimForRuntimeVk(
            baseWhitePoint, cfg.DlssNrWhitePointTrim.value_or_default(), anchors,
            cfg.DlssNrGameExposureTrimPreview.value_or_default());
        whitePoint = std::clamp(baseWhitePoint * trim, 0.01f, 4096.0f);
    }
    else if (effectiveWhitePointSource == 2 && g_vk.autoExposureValue > 1e-6f)
    {
        const float baseWhitePoint = g_vk.autoExposurePreExposure / g_vk.autoExposureValue;
        const auto anchors = ParseExposureTrimAnchorsVk(cfg.DlssNrAutoExposureTrimAnchors.value_or_default());
        const float trim = ExposureTrimForRuntimeVk(
            baseWhitePoint, cfg.DlssNrAutoExposureTrim.value_or_default(), anchors,
            cfg.DlssNrAutoExposureTrimPreview.value_or_default());
        whitePoint = std::clamp(baseWhitePoint * trim, 0.01f, 4096.0f);
    }
    encode.WhitePoint = whitePoint;

    // Open the measurement. Reset immediately before writing: a query pool slot must be reset before
    // it is written again, and doing it here rather than at the end keeps the two in one place.
    const uint32_t timingSlot = (uint32_t) (g_vk.timedFrames % kTimingSlots);

    if (g_vk.queryPool != VK_NULL_HANDLE)
    {
        vkCmdResetQueryPool(cmdBuffer, g_vk.queryPool, timingSlot * 2, 2);
        vkCmdWriteTimestamp(cmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_vk.queryPool, timingSlot * 2);
    }

    // The game's colour is read here and written at the end. Its layout on arrival is GENERAL, which
    // is what NGX requires of a resource it is handed, so it is left alone.
    Transition(cmdBuffer, g_vk.proxy, VK_IMAGE_LAYOUT_GENERAL);
    Transition(cmdBuffer, g_vk.keep, VK_IMAGE_LAYOUT_GENERAL);

    // Read in GENERAL, which is the layout it is actually in.
    //
    // This slot used to take the default and declare SHADER_READ_ONLY_OPTIMAL, which disagreed with
    // the comment four lines up and with the resolve below -- the resolve writes this same image as a
    // storage image, which is only legal in GENERAL, and nothing transitions it in between. It is the
    // upscaler's output, a storage image the upscaler has just written, so GENERAL is what it is.
    // Inert on the only hardware this model runs on, wrong everywhere it is read.
    if (!g_vk.pass->Dispatch(cmdBuffer, encode, width, height, colour->Resource.ImageViewInfo.ImageView,
                             VK_NULL_HANDLE, VK_NULL_HANDLE,
                             usingAutoExposure ? g_vk.autoExposure.view : VK_NULL_HANDLE, g_vk.proxy.view,
                             g_vk.keep.view,
                             VK_IMAGE_LAYOUT_GENERAL))
    {
        Fail("the encode dispatch failed");
        return;
    }

    // The model's input: the full proxy, or a downsampled copy of it when the working scale is below
    // the frame. Mirrors the D3D12 path -- the encode always writes a full proxy, and a separate
    // downsample makes the small one the model actually reads.
    OwnedImage* modelInput = &g_vk.proxy;

    if (reduced && g_vk.proxySmall.Valid())
    {
        bool built = false;

        if (workScale > 1.0f)
        {
            // Supersample: upscale the proxy to the super-native working size with the chosen filter so
            // the model sees a clean input. Rebuild both scalers when the NR downscaler changed (baked
            // at construction). proxy -> SHADER_READ_ONLY (sampled), proxySmall -> GENERAL (storage).
            const Scaler wantScaler = cfg.DlssNrScalingDownscaler.value_or_default();
            if (g_vk.nrScaler != wantScaler)
            {
                // Rebuilding frees the old scalers' pipelines/descriptors. The filter dropdown changes
                // no size, so this does NOT go through the resize block's drain -- and prior frames'
                // submitted command buffers still bind these pipelines. Freeing them under in-flight GPU
                // work is device removal (the same hazard the resize path drains for). Drain first. A
                // filter change is rare, so the one-off stall is a hitch, not a per-frame cost.
                if (g_vk.device != VK_NULL_HANDLE)
                    vkDeviceWaitIdle(g_vk.device);
                g_vk.superUp.reset();
                g_vk.superDown.reset();
                g_vk.nrScaler = wantScaler;
            }
            if (!g_vk.superUp)
                g_vk.superUp = std::make_unique<OS_Vk>("DLSS-NR VK supersample up", device, physicalDevice,
                                                       true, wantScaler);
            if (!g_vk.superDown)
                g_vk.superDown = std::make_unique<OS_Vk>("DLSS-NR VK supersample down", device,
                                                         physicalDevice, false, wantScaler);

            Transition(cmdBuffer, g_vk.proxy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            Transition(cmdBuffer, g_vk.proxySmall, VK_IMAGE_LAYOUT_GENERAL);

            VkImageInfo upin = ImageInfoOf(g_vk.proxy);
            VkImageInfo upout = ImageInfoOf(g_vk.proxySmall);

            if (g_vk.superUp && g_vk.superUp->IsInit() && g_vk.superUp->Dispatch(cmdBuffer, upin, upout))
                built = true;
            else
            {
                static bool warnedVkSuper = false;
                if (!warnedVkSuper)
                {
                    warnedVkSuper = true;
                    LOG_WARN("DLSS-NR Vulkan supersample: upscaler unavailable, falling back to box enlarge.");
                }
            }
        }

        if (!built)
        {
            DlssNrConstants down = encode;
            down.Mode = DlssNrMode_Downsample;
            down.Width = workWidth;
            down.Height = workHeight;

            Transition(cmdBuffer, g_vk.proxy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            Transition(cmdBuffer, g_vk.proxySmall, VK_IMAGE_LAYOUT_GENERAL);

            if (!g_vk.pass->Dispatch(cmdBuffer, down, workWidth, workHeight, g_vk.proxy.view, VK_NULL_HANDLE,
                                     VK_NULL_HANDLE, VK_NULL_HANDLE, g_vk.proxySmall.view, VK_NULL_HANDLE,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
            {
                Fail("the downsample dispatch failed");
                return;
            }
        }

        modelInput = &g_vk.proxySmall;
    }

    // -----------------------------------------------------------------------------------------
    // The meter: the game's 1x1 exposure -> texel (0,0) of the grid -> a buffer the CPU can read
    // -----------------------------------------------------------------------------------------

    // The motion slot carries it, because the meter has no use for motion vectors and the shader is
    // one shader with a fixed set of bindings. The source slot is left empty and gets the dummy.
    //
    // Gated on the setting that consumes the answer, which is not merely tidy. This is the only place
    // the pass binds a resource it does not own on a guess about its layout, and the guess is good
    // but it is still a guess. A user who has not asked for the exposure source never has the game's
    // image touched at all, so if some engine does leave it somewhere unexpected, the blast radius is
    // people who turned the thing on rather than everyone on Vulkan.
    if ((cfg.DlssNrWhitePointSource.value_or_default() == 1 || automaticSelection) &&
        gameExposureImageValid && g_vk.meter.Valid())
    {
        const unsigned long long slot = g_vk.meterFrames % kMeterSlots;

        if (g_vk.meterReadback[slot] != VK_NULL_HANDLE)
        {
            g_vk.meterKind[slot] = 1u;
            DlssNrConstants meter = encode;
            meter.Mode = DlssNrMode_Meter;
            meter.Width = kMeterSide;
            meter.Height = kMeterSide;

            Transition(cmdBuffer, g_vk.meter, VK_IMAGE_LAYOUT_GENERAL);

            if (g_vk.pass->Dispatch(cmdBuffer, meter, kMeterSide, kMeterSide, VK_NULL_HANDLE, VK_NULL_HANDLE,
                                    VK_NULL_HANDLE, exposure->Resource.ImageViewInfo.ImageView, g_vk.meter.view,
                                    VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
            {
                Transition(cmdBuffer, g_vk.meter, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

                VkBufferImageCopy region {};
                region.bufferOffset = 0;
                region.bufferRowLength = 0;
                region.bufferImageHeight = 0;
                region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                region.imageOffset = { 0, 0, 0 };
                region.imageExtent = { kMeterSide, kMeterSide, 1 };

                vkCmdCopyImageToBuffer(cmdBuffer, g_vk.meter.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       g_vk.meterReadback[slot], 1, &region);

                // The copy has to be visible to a host read, and only the host will read it.
                VkBufferMemoryBarrier toHost {};
                toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
                toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                toHost.buffer = g_vk.meterReadback[slot];
                toHost.offset = 0;
                toHost.size = kMeterBytes;

                vkCmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                                     nullptr, 1, &toHost, 0, nullptr);

                g_vk.meterFrames++;
            }
        }
    }

    // -----------------------------------------------------------------------------------------
    // The model
    // -----------------------------------------------------------------------------------------

    bool matchedGuides = false;
    const uint32_t matchDiag = cfg.DlssNrGuideUpscaleDiag.value_or_default();
    const bool needMatchGuides = reduced && workWidth < width && cfg.DlssNrMatchGuides.value_or_default() &&
                                 matchDiag == 0 &&
                                 (guideWidth != workWidth || guideHeight != workHeight ||
                                  motionWidth != workWidth || motionHeight != workHeight ||
                                  depthBaseX != 0 || depthBaseY != 0 || motionBaseX != 0 || motionBaseY != 0);
    if (needMatchGuides)
    {
        const bool formatsSupported = (depthForEvaluate != depth && motionForEvaluate != motion) ||
                                      GuideUpscaleFormatsSupported(physicalDevice, depth, motion);
        if (formatsSupported)
        {
            if (g_vk.guidePass == nullptr)
            {
                auto candidate = std::make_unique<DlssNr_Guide_Vk>(
                    "DLSS-NR Vulkan guide", device, physicalDevice);
                if (candidate->IsInit())
                    g_vk.guidePass = std::move(candidate);
            }

            const auto ensureSmallGuide = [&](OwnedImage& image, VkFormat format) -> bool
            {
                if (image.Valid() && image.width == workWidth && image.height == workHeight &&
                    image.format == format)
                    return true;
                if (image.Valid())
                    vkDeviceWaitIdle(device);
                return CreateImage(image, workWidth, workHeight, format, false);
            };

            if (g_vk.guidePass != nullptr &&
                ensureSmallGuide(g_vk.depthSmall, VK_FORMAT_R32_SFLOAT) &&
                ensureSmallGuide(g_vk.motionSmall, VK_FORMAT_R32G32_SFLOAT))
            {
                const bool depthFromUpscaled = (depthForEvaluate == &g_vk.depthUpscaled.ngx);
                const bool motionFromUpscaled = (motionForEvaluate == &g_vk.motionUpscaled.ngx);
                const VkImageView srcDepthView =
                    depthFromUpscaled ? g_vk.depthUpscaled.view : DepthReadView(device, depth);
                const VkImageLayout srcDepthLayout =
                    depthFromUpscaled ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                      : GuideSourceLayout(depth->Resource.ImageViewInfo.Format);
                const VkImageView srcMotionView =
                    motionFromUpscaled ? g_vk.motionUpscaled.view : motion->Resource.ImageViewInfo.ImageView;
                const VkImageLayout srcMotionLayout =
                    motionFromUpscaled ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                       : GuideSourceLayout(motion->Resource.ImageViewInfo.Format);

                DlssNrGuideUpscaleConstants depthConstants {};
                depthConstants.SourceWidth = depthForEvaluate->Resource.ImageViewInfo.Width;
                depthConstants.SourceHeight = depthForEvaluate->Resource.ImageViewInfo.Height;
                depthConstants.SourceBaseX = depthBaseX;
                depthConstants.SourceBaseY = depthBaseY;
                depthConstants.SourceActiveWidth = guideWidth;
                depthConstants.SourceActiveHeight = guideHeight;
                depthConstants.TargetWidth = workWidth;
                depthConstants.TargetHeight = workHeight;
                depthConstants.DepthInverted = depthInverted ? 1u : 0u;

                DlssNrGuideUpscaleConstants motionConstants = depthConstants;
                motionConstants.SourceWidth = motionForEvaluate->Resource.ImageViewInfo.Width;
                motionConstants.SourceHeight = motionForEvaluate->Resource.ImageViewInfo.Height;
                motionConstants.SourceBaseX = motionBaseX;
                motionConstants.SourceBaseY = motionBaseY;
                motionConstants.SourceActiveWidth = motionWidth;
                motionConstants.SourceActiveHeight = motionHeight;

                Transition(cmdBuffer, g_vk.depthSmall, VK_IMAGE_LAYOUT_GENERAL);
                Transition(cmdBuffer, g_vk.motionSmall, VK_IMAGE_LAYOUT_GENERAL);

                const bool depthOk = g_vk.guidePass->DispatchDepth(
                    cmdBuffer, depthConstants, srcDepthView, g_vk.depthSmall.view, srcDepthLayout);
                const bool motionOk = depthOk && g_vk.guidePass->DispatchMotion(
                    cmdBuffer, motionConstants, srcMotionView, g_vk.motionSmall.view, srcMotionLayout);

                Transition(cmdBuffer, g_vk.depthSmall, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                Transition(cmdBuffer, g_vk.motionSmall, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

                if (depthOk && motionOk)
                {
                    depthForEvaluate = &g_vk.depthSmall.ngx;
                    motionForEvaluate = &g_vk.motionSmall.ngx;
                    guideWidth = workWidth;
                    guideHeight = workHeight;
                    motionWidth = workWidth;
                    motionHeight = workHeight;
                    depthBaseX = 0;
                    depthBaseY = 0;
                    motionBaseX = 0;
                    motionBaseY = 0;
                    matchedGuides = true;
                }
            }
        }

        static uint32_t loggedVkMatchW = 0, loggedVkMatchH = 0, loggedVkSrcW = 0;
        if (matchedGuides && (loggedVkMatchW != workWidth || loggedVkMatchH != workHeight || loggedVkSrcW != width))
        {
            loggedVkMatchW = workWidth;
            loggedVkMatchH = workHeight;
            loggedVkSrcW = width;
            LOG_INFO("DLSS-NR Vulkan guides matched to working size: depth and motion {}x{} for {}x{} model "
                     "(frame {}x{})",
                     workWidth, workHeight, workWidth, workHeight, width, height);
        }
    }

    float mvX = 1.0f;
    float mvY = 1.0f;
    params->Get(NVSDK_NGX_Parameter_MV_Scale_X, &mvX);
    params->Get(NVSDK_NGX_Parameter_MV_Scale_Y, &mvY);

    // A zero scale is the SDK's "not supplied" value. Invalid values can arrive from a partially
    // populated Vulkan parameter block; falling back keeps one bad frame from poisoning history.
    if (!std::isfinite(mvX) || mvX == 0.0f)
        mvX = 1.0f;
    if (!std::isfinite(mvY) || mvY == 0.0f)
        mvY = 1.0f;

    const float rawMvX = mvX;
    const float rawMvY = mvY;
    const bool renderMotionScale = cfg.DlssNrRenderMotionScale.value_or_default();
    uint32_t mvRefW = width;
    uint32_t mvRefH = height;

    if (!renderMotionScale)
    {
        if (guideWasUpscaled)
        {
            mvX *= sourceMotionWidth != 0 ? (float) outputWidth / sourceMotionWidth : 1.0f;
            mvY *= sourceMotionHeight != 0 ? (float) outputHeight / sourceMotionHeight : 1.0f;
        }
        mvX *= (float) workWidth / width;
        mvY *= (float) workHeight / height;
    }
    else
    {
        mvRefW = mvLowRes ? (renderWidth != 0 ? renderWidth : width) : (outputWidth != 0 ? outputWidth : width);
        mvRefH = mvLowRes ? (renderHeight != 0 ? renderHeight : height) : (outputHeight != 0 ? outputHeight : height);
        mvX = rawMvX * (mvRefW != 0 ? (float) motionWidth / (float) mvRefW : 1.0f);
        mvY = rawMvY * (mvRefH != 0 ? (float) motionHeight / (float) mvRefH : 1.0f);
    }

    static uint32_t loggedVkRefW = 0, loggedVkGuideW = 0, loggedVkWorkW = 0;
    static float loggedVkMvX = 0.0f;
    if (loggedVkRefW != mvRefW || loggedVkGuideW != motionWidth || loggedVkWorkW != workWidth ||
        loggedVkMvX != mvX)
    {
        loggedVkRefW = mvRefW;
        loggedVkGuideW = motionWidth;
        loggedVkWorkW = workWidth;
        loggedVkMvX = mvX;
        LOG_INFO("DLSS-NR Vulkan metadata: depth {}x{} at {},{}; motion {}x{} at {},{}; "
                 "MV scale {:.2f}x{:.2f} (raw {}x{}, ref {}x{}, {}); low-res {}",
                 guideWidth, guideHeight, depthBaseX, depthBaseY, motionWidth, motionHeight, motionBaseX,
                 motionBaseY, mvX, mvY, rawMvX, rawMvY, mvRefW, mvRefH,
                 !renderMotionScale ? "RenderMotionScale=false"
                                    : (matchedGuides ? "matched to working size" : "active region"),
                 mvLowRes ? "yes" : "no");
    }

    unsigned int effectivePasses = 0;
    for (unsigned int localPass = 0; localPass < requestedPasses; ++localPass)
    {
        const unsigned int pass = passOffset + localPass;
        const void* feature = pass == 0 ? g_vk.feature : g_vk.passFeatures[pass];
        if (feature == nullptr)
            break;
        ++effectivePasses;
    }

    OwnedImage* passInput = modelInput;
    OwnedImage* passOutput = &g_vk.output;
    OwnedImage* finalAnswer = nullptr;
    const bool resetAll = g_vk.reset;
    for (unsigned int pass = 0; pass < MaxPassCount; ++pass)
        if (pass < passOffset || pass >= passOffset + effectivePasses)
            g_vk.passNeedsReset[pass] = true;
    for (unsigned int localPass = 0; localPass < effectivePasses; ++localPass)
    {
        const unsigned int pass = passOffset + localPass;
        void* const feature = pass == 0 ? g_vk.feature : g_vk.passFeatures[pass];
        const auto& tuning = g_vk.builtTuning[pass];
        const bool reset = resetAll || g_vk.passNeedsReset[pass];

        // NGX receives read/write resource wrappers in GENERAL, matching the original single-pass
        // path. GENERAL->GENERAL still requires a memory dependency between model dispatches.
        Transition(cmdBuffer, *passInput, VK_IMAGE_LAYOUT_GENERAL, true);
        Transition(cmdBuffer, *passOutput, VK_IMAGE_LAYOUT_GENERAL, true);

        const int evaluated = g_vk.evaluate(
            (void*) cmdBuffer, feature, g_vk.capabilityParams, &passInput->ngx, depthForEvaluate,
            motionForEvaluate, &passOutput->ngx, workWidth, workHeight, guideWidth, guideHeight,
            motionWidth, motionHeight, depthBaseX, depthBaseY, motionBaseX, motionBaseY,
            depthInverted ? 1 : 0,
            reset ? 1 : 0, tuning.intensity, (int) g_vk.builtStyle[pass], tuning.structure, tuning.tone,
            tuning.skin, tuning.autoMask ? 1 : 0, mvX, mvY);

        if (evaluated != 1)
        {
            LOG_ERROR("DLSS-NR Vulkan: pass {} evaluate returned {}", pass + 1, evaluated);
            Fail("the model refused to evaluate");
            return;
        }

        g_vk.passNeedsReset[pass] = false;

        finalAnswer = passOutput;
        if (localPass + 1 < effectivePasses)
        {
            passInput = finalAnswer;
            passOutput = passOutput == &g_vk.output ? &g_vk.passScratch : &g_vk.output;
        }
    }

    g_vk.reset = false;

    // Move the tuning cross-fade along once per frame, as the D3D12 path does. It was never advanced
    // here, so a preset, style or strength change left the transition in FadeOut for good: the
    // feature was never rebuilt and the new setting never reached the model. Same epoch as the
    // startup guard -- presented frames, or evaluate calls when presents are not being counted.
    {
        const uint64_t presented = State::Instance().frameCount;
        g_vk.tuningTransition.Advance(presented != 0 ? (1ull << 40) + presented : g_vk.evaluateCalls);
    }

    if (g_vk.activePasses != effectivePasses)
        LOG_INFO("DLSS-NR Vulkan: {} of {} requested model passes evaluated", effectivePasses, requestedPasses);
    g_vk.activePasses = effectivePasses;

    // -----------------------------------------------------------------------------------------
    // Resolve: proxy + the model's answer + the untouched copy -> the frame
    // -----------------------------------------------------------------------------------------

    DlssNrConstants resolve = encode;
    resolve.Mode = DlssNrMode_Resolve;
    // ResidualAcrossRR records the whole edit here; the NR strength is applied once, after RR.
    if (residualBridge && beforeUpscale)
        resolve.TransferStrength = 1.0f;

    // Supersampling down-leg (Vulkan). Average the Nx model answer back to native with the chosen
    // filter so the resolve composites a native answer against the native proxy 1:1 -- not the single
    // bilinear tap the Nx answer would otherwise get, which aliases the model's detail into noise. On
    // failure it falls back to the Nx pair (modelInput + output), the old behaviour.
    OwnedImage* resolveProxy = modelInput;
    OwnedImage* resolveAnswer = finalAnswer;

    if (workScale > 1.0f && g_vk.superDown && g_vk.superDown->IsInit() && g_vk.outputNative.Valid())
    {
        Transition(cmdBuffer, *finalAnswer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        Transition(cmdBuffer, g_vk.outputNative, VK_IMAGE_LAYOUT_GENERAL);

        VkImageInfo dsin = ImageInfoOf(*finalAnswer);
        VkImageInfo dsout = ImageInfoOf(g_vk.outputNative);

        if (g_vk.superDown->Dispatch(cmdBuffer, dsin, dsout))
        {
            resolveProxy = &g_vk.proxy;
            resolveAnswer = &g_vk.outputNative;
        }
    }

    Transition(cmdBuffer, *resolveProxy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Transition(cmdBuffer, *resolveAnswer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Transition(cmdBuffer, g_vk.keep, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    VkImageView resolveTarget = colour->Resource.ImageViewInfo.ImageView;
    if (beforeUpscale)
    {
        Transition(cmdBuffer, g_vk.preUpscale, VK_IMAGE_LAYOUT_GENERAL);
        resolveTarget = g_vk.preUpscale.view;

        // This image was handed to the upscaler on the previous frame. Queue order alone does not
        // make its read complete before this frame's storage write; make the read-to-write dependency
        // explicit before reusing the same private image.
        if (g_vk.preUpscaleReadPending)
        {
            VkImageMemoryBarrier reuseBarrier {};
            reuseBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            reuseBarrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            reuseBarrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            reuseBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            reuseBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            reuseBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reuseBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            reuseBarrier.image = g_vk.preUpscale.image;
            reuseBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdPipelineBarrier(cmdBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                                 &reuseBarrier);
        }
    }

    if (!g_vk.pass->Dispatch(cmdBuffer, resolve, width, height, resolveProxy->view, resolveAnswer->view,
                             g_vk.keep.view, usingAutoExposure ? g_vk.autoExposure.view : VK_NULL_HANDLE,
                             resolveTarget,
                             VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
    {
        Fail("the resolve dispatch failed");
        return;
    }

    if (beforeUpscale)
        g_vk.preUpscaleReadPending = true;

    if (residualBridge && beforeUpscale)
    {
        // The private result is not handed to RR; it becomes the residual instead.
        g_vk.preUpscaleReadPending = false;
        if (!AccumulateVkResidual(cmdBuffer, params, device, physicalDevice, colour, g_vk.preUpscale, motion, width,
                                  height, guides.motion, resetAll))
        {
            static bool warnedResidual = false;
            if (!warnedResidual)
            {
                warnedResidual = true;
                LOG_WARN("DLSS-NR Vulkan: residual-across-RR could not record this frame; RR output stays unedited");
            }
        }
    }
    ++g_vk.frames;

    // Close it, and read the pair from three frames ago -- retired by now, so the read does not wait.
    if (g_vk.queryPool != VK_NULL_HANDLE)
    {
        vkCmdWriteTimestamp(cmdBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_vk.queryPool, timingSlot * 2 + 1);
        g_vk.timedFrames++;

        if (g_vk.timedFrames > kTimingSlots)
        {
            const uint32_t readSlot = (uint32_t) (g_vk.timedFrames % kTimingSlots);
            uint64_t ticks[2] = {};

            // Without WAIT: a slot this old is retired, and if it somehow is not, NOT_READY is the
            // right answer rather than a stall.
            if (vkGetQueryPoolResults(device, g_vk.queryPool, readSlot * 2, 2, sizeof(ticks), ticks, sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
                ticks[1] > ticks[0])
            {
                const double ms = (double) (ticks[1] - ticks[0]) * (double) g_vk.timestampPeriod / 1e6;

                // A pass that appears to have taken over a second did not; the queue was reset under
                // it or the pair straddled a device change.
                if (ms > 0.0 && ms < 1000.0)
                    g_vk.lastGpuTime = ms;
            }
        }
    }

    static bool reported = false;

    if (!reported && g_vk.frames > 2)
    {
        reported = true;
        LOG_INFO("DLSS-NR Vulkan: running natively at {}x{}, guides {}x{}", width, height, guideWidth, guideHeight);
    }

    if (beforeUpscale && preUpscaleResult != nullptr)
        *preUpscaleResult = &g_vk.preUpscale.ngx;
}

void EvaluateAfterUpscaleVk(VkCommandBuffer cmdBuffer, NVSDK_NGX_Parameter* params, VkInstance instance,
                            VkPhysicalDevice physicalDevice, VkDevice device, bool rayReconstruction,
                            bool afterRayReconstruction)
{
    EvaluateVk(cmdBuffer, params, instance, physicalDevice, device, false, nullptr, rayReconstruction,
               afterRayReconstruction);
}

NVSDK_NGX_Resource_VK* EvaluateBeforeUpscaleVk(VkCommandBuffer cmdBuffer, NVSDK_NGX_Parameter* params,
                                               VkInstance instance, VkPhysicalDevice physicalDevice,
                                               VkDevice device, bool rayReconstruction)
{
    NVSDK_NGX_Resource_VK* result = nullptr;
    EvaluateVk(cmdBuffer, params, instance, physicalDevice, device, true, &result, rayReconstruction, false);
    return result;
}

void ShutdownVkContext(bool deviceAlive)
{
    if (!deviceAlive)
    {
        // The device these handles belong to is gone (a device change was detected). Destroying a
        // VkDevice already frees every resource created on it, so touch NOTHING on the old device --
        // no wait-idle, no vkDestroy*, no NGX release, and crucially no DlssNr_Vk destructor (it would
        // vkDestroy its pipelines on the dead device). Abandon the handles; the driver reclaimed them
        // when the device died. The one-off CPU-side leak of the pass object is the rare cost of a
        // device recreation, and far cheaper than the use-after-free it replaces. Zeroing the
        // OwnedImage/meter handles matters: the resize path gates on `.Valid()`, so a stale non-null
        // handle from the dead device would be reused on the NEW device and crash.
        g_vk.pass.release();
        g_vk.guidePass.release();
        g_vk.superUp.release();
        g_vk.superDown.release();
        g_vk.depthUpscaled = OwnedImage {};
        g_vk.motionUpscaled = OwnedImage {};
        g_vk.depthSmall = OwnedImage {};
        g_vk.motionSmall = OwnedImage {};
        g_vk.depthReadViews.fill(VK_NULL_HANDLE);
        g_vk.guideStrategy = DlssNrPostSrGuideMode::Auto;
        g_vk.guideStrategyValid = false;
        g_vk.nrScaler = Scaler::Count;
        g_vk.feature = nullptr;
        g_vk.passFeatures.fill(nullptr);
        g_vk.createdEvents.fill(VK_NULL_HANDLE);
        g_vk.passNeedsReset.fill(true);
        g_vk.activePasses = 0;
        g_vk.frameGenerationPaused = false;
        g_vk.capabilityParams = nullptr;
        g_vk.floatSlotKnown = false;
        g_vk.queryPool = VK_NULL_HANDLE;
        g_vk.output = OwnedImage {};
        g_vk.passScratch = OwnedImage {};
        g_vk.proxy = OwnedImage {};
        g_vk.proxySmall = OwnedImage {};
        g_vk.preUpscale = OwnedImage {};
        g_vk.preUpscaleReadPending = false;
        g_vk.outputNative = OwnedImage {};
        g_vk.keep = OwnedImage {};
        g_vk.meter = OwnedImage {};
        g_vk.autoExposure = OwnedImage {};

        for (int i = 0; i < 4; ++i)
        {
            g_vk.meterReadback[i] = VK_NULL_HANDLE;
            g_vk.meterReadbackMemory[i] = VK_NULL_HANDLE;
            g_vk.meterMapped[i] = nullptr;
        }

        g_vk.device = VK_NULL_HANDLE;
        g_vk.width = 0;
        g_vk.height = 0;
        g_vk.workWidth = 0;
        g_vk.workHeight = 0;
        g_vk.timedFrames = 0;
        g_vk.meterFrames = 0;
        for (uint32_t& kind : g_vk.meterKind)
            kind = 0u;
        for (float& value : g_vk.meterPreExposure)
            value = 1.0f;
        g_vk.exposureReadbackSource = 0;
        g_vk.exposureOffered = false;
        g_vk.exposureEverOffered = false;
        g_vk.gameExposure = 0.0f;
        g_vk.gamePreExposure = 1.0f;
        g_vk.autoExposureValue = 0.0f;
        g_vk.autoExposurePreExposure = 1.0f;
        g_vk.autoExposureFrames = 0;
        g_vk.autoExposureActive = false;
        g_vk.lastGpuTime.reset();
        g_vk.evaluateCalls = 0;
        g_vk.waitingReason = "";
        g_vk.failed = false;
        g_vk.reason = "";
        g_vk.ngxInitialised = false;
        g_vk.reset = true;
        return;
    }

    // The device is alive (real teardown): drain before freeing so nothing the GPU is still using is
    // destroyed under it, the same rule as the resize path.
    if (g_vk.device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(g_vk.device);

    if (g_vk.feature != nullptr && g_vk.release != nullptr)
        g_vk.release(g_vk.feature);

    g_vk.feature = nullptr;
    for (unsigned int pass = 1; pass < MaxPassCount; ++pass)
    {
        if (g_vk.passFeatures[pass] != nullptr && g_vk.release != nullptr)
            g_vk.release(g_vk.passFeatures[pass]);
        g_vk.passFeatures[pass] = nullptr;
    }
    for (auto& event : g_vk.createdEvents)
    {
        if (event != VK_NULL_HANDLE)
            vkDestroyEvent(g_vk.device, event, nullptr);
        event = VK_NULL_HANDLE;
    }
    g_vk.passNeedsReset.fill(true);
    g_vk.activePasses = 0;
    g_vk.frameGenerationPaused = false;
    DestroyImage(g_vk.output);
    DestroyImage(g_vk.passScratch);
    DestroyImage(g_vk.proxy);
    DestroyImage(g_vk.proxySmall);
    DestroyImage(g_vk.outputNative);
    DestroyImage(g_vk.preUpscale);
    DestroyImage(g_vk.depthUpscaled);
    DestroyImage(g_vk.motionUpscaled);
    DestroyImage(g_vk.depthSmall);
    DestroyImage(g_vk.motionSmall);
    for (VkImageView& view : g_vk.depthReadViews)
    {
        if (view != VK_NULL_HANDLE)
            vkDestroyImageView(g_vk.device, view, nullptr);
        view = VK_NULL_HANDLE;
    }
    g_vk.guideStrategy = DlssNrPostSrGuideMode::Auto;
    g_vk.guideStrategyValid = false;
    g_vk.preUpscaleReadPending = false;
    DestroyImage(g_vk.keep);
    DestroyImage(g_vk.meter);
    DestroyImage(g_vk.autoExposure);
    DestroyMeterReadback();

    g_vk.pass.reset();
    g_vk.guidePass.reset();
    g_vk.superUp.reset();
    g_vk.superDown.reset();
    g_vk.nrScaler = Scaler::Count;

    if (g_vk.capabilityParams != nullptr)
    {
        NVSDK_NGX_VULKAN_DestroyParameters(g_vk.capabilityParams);
        g_vk.capabilityParams = nullptr;
    }
    g_vk.floatSlotKnown = false;

    if (g_vk.queryPool != VK_NULL_HANDLE && g_vk.device != VK_NULL_HANDLE)
    {
        vkDestroyQueryPool(g_vk.device, g_vk.queryPool, nullptr);
        g_vk.queryPool = VK_NULL_HANDLE;
    }

    g_vk.timedFrames = 0;
    for (uint32_t& kind : g_vk.meterKind)
        kind = 0u;
    for (float& value : g_vk.meterPreExposure)
        value = 1.0f;
    g_vk.exposureReadbackSource = 0;
    g_vk.exposureOffered = false;
    g_vk.exposureEverOffered = false;
    g_vk.gameExposure = 0.0f;
    g_vk.gamePreExposure = 1.0f;
    g_vk.autoExposureValue = 0.0f;
    g_vk.autoExposurePreExposure = 1.0f;
    g_vk.autoExposureFrames = 0;
    g_vk.autoExposureActive = false;
    g_vk.lastGpuTime.reset();
    g_vk.evaluateCalls = 0;
    g_vk.waitingReason = "";
    g_vk.failed = false;
    g_vk.reason = "";

    g_vk.device = VK_NULL_HANDLE;
    g_vk.width = 0;
    g_vk.height = 0;
    g_vk.ngxInitialised = false;
    g_vk.reset = true;
}

void ShutdownAllVkContexts(bool deviceAlive)
{
    for (const auto context : { PipelineRuntimeContext::Shared,
                                PipelineRuntimeContext::BeforeSr,
                                PipelineRuntimeContext::BetweenSrFg,
                                PipelineRuntimeContext::AfterFg })
    {
        const VkContextScope contextScope(context);
        ShutdownVkContext(deviceAlive);
    }
}

void ShutdownVk(bool deviceAlive)
{
    std::lock_guard<std::mutex> lock(g_vkMutex);
    ShutdownAllVkContexts(deviceAlive);
    ShutdownResidualBridge(deviceAlive);

    g_vkDeviceOwner = VK_NULL_HANDLE;
    g_vkNgxInitialised = false;
}

} // namespace DlssNr

