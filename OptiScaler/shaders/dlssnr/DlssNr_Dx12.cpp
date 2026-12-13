#include "pch.h"

#include <set>
#include <wrl/client.h>
#include <resource_tracking/ResTrack_Dx12.h>

#include <dlssnr/DlssNr.h>
#include <dlssnr/DlssNrPassOrder.h>
#include <dlssnr/DlssNrPipeline.h>
#include <dlssnr/DlssNrNative.h>
#include <dlssnr/ResidualFg.h>
#include <DirectXMath.h>


#include <dlssnr/DlssNr_Capture.h>
#include <dlssnr/DlssNr_Proxy.h>
#include <dlssnr/DlssNr_ExposureScan.h>

#include "DlssNr_Dx12.h"
#include "DlssNr_ActiveColor.h"
#include "DlssNr_Guides.h"
#include "DlssNr_TemporalContext.h"
#include "DlssNr_SubmissionView.h"
#include <shaders/dlssnr/DlssNr_StartupGuard.h>
#include <dlssnr/DlssNrTransition.h>

#include <Config.h>
#include <State.h>
#include <Util.h>

#include <proxies/NVNGX_Proxy.h>
#include <hooks/D3D12_Hooks.h>
#include <gpu_time/GpuTime_Dx12.h>
#include "DlssNr_GpuTime.h"

#include <mutex>
#include <algorithm>
#include <cstring>
#include "precompile/DlssNr_Shader.h"
#include "precompile/dlssnr_residual_Shader.h"
#include "precompile/dlssnr_finished_color_Shader.h"
#include "precompile/dlssnr_guide_depth_Shader.h"
#include "precompile/dlssnr_guide_motion_Shader.h"
#include "DlssNr_ResidualPair.h"
#include "../output_scaling/OS_Dx12.h"

namespace
{
// Streamline may expose a proxy command list while the queue hook receives the underlying
// command list. All lifetime tracking must compare the same identity on both sides. The helper
// intentionally returns an identity-only pointer; callers that need lifetime ownership retain
// the original command-list reference separately.
ID3D12CommandList* DlssNrCommandListIdentity(ID3D12CommandList* commandList)
{
    if (commandList == nullptr)
        return nullptr;

    ID3D12GraphicsCommandList* realCommand = nullptr;
    if (Util::CheckForRealObject("DlssNrCommandListIdentity", commandList,
                                 reinterpret_cast<IUnknown**>(&realCommand)))
        return realCommand;

    return commandList;
}

bool DlssNrCommandListsMatch(ID3D12CommandList* left, ID3D12CommandList* right)
{
    return left != nullptr && right != nullptr &&
           DlssNrCommandListIdentity(left) == DlssNrCommandListIdentity(right);
}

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

// NGX result codes, by name.
//
// A user's log recently read "init 0x-452FFFFF", which is an int formatted as hex and is
// undiagnosable by anyone. It was 0xBAD00001, FeatureNotSupported -- a complete answer, printed as
// noise. Names cost nothing and turn a bug report into a diagnosis.
const char* NgxResultName(unsigned int r)
{
    switch (r)
    {
    case 0x1: return "Success";
    case 0xBAD00001: return "FAIL_FeatureNotSupported";
    case 0xBAD00002: return "FAIL_PlatformError";
    case 0xBAD00003: return "FAIL_FeatureAlreadyExists";
    case 0xBAD00004: return "FAIL_FeatureNotFound";
    case 0xBAD00005: return "FAIL_InvalidParameter";
    case 0xBAD00006: return "FAIL_ScratchBufferTooSmall";
    case 0xBAD00007: return "FAIL_NotInitialized";
    case 0xBAD00008: return "FAIL_UnsupportedInputFormat";
    case 0xBAD00009: return "FAIL_RWFlagMissing";
    case 0xBAD0000A: return "FAIL_MissingInput";
    case 0xBAD0000B: return "FAIL_UnableToInitializeFeature";
    case 0xBAD0000C: return "FAIL_OutOfDate";
    case 0xBAD0000D: return "FAIL_OutOfGPUMemory";
    case 0xBAD0000E: return "FAIL_UnsupportedFormat";
    case 0xBAD0000F: return "FAIL_UnableToWriteToAppDataPath";
    case 0xBAD00010: return "FAIL_UnsupportedParameter";
    case 0xBAD00011: return "FAIL_Denied";
    case 0xBAD00012: return "FAIL_NotImplemented";
    default: return "unknown";
    }
}

// Does the driver's own nvngx.dll dispatch Neural Rendering?
//
// The trick is that correct parameters are not needed to find out, because the KIND of failure is
// the answer. A dispatcher that has never heard of feature 18 rejects it before looking at anything:
//
//   FeatureNotFound / FeatureNotSupported / NotImplemented -- the driver does not route it, and the
//       forwarder is necessary rather than merely tolerated.
//   MissingInput / InvalidParameter / UnsupportedParameter -- the driver DOES route it. It reached
//       the feature, which then complained about the arguments. That is the win: it means the whole
//       forwarder, and the per-game copy of the model, can go.
//   Success -- better still, though not expected from an empty parameter block.
//
// Once per session, and only when asked for.
void ProbeProxyDispatch(ID3D12GraphicsCommandList* cmdList)
{
    static bool done = false;

    if (done)
        return;

    done = true;

    if (!NVNGXProxy::IsDx12Inited())
    {
        LOG_INFO("DLSS-NR proxy probe: the driver's nvngx is not initialised here, nothing to ask");
        return;
    }

    const auto allocate = NVNGXProxy::D3D12_AllocateParameters();
    const auto destroy = NVNGXProxy::D3D12_DestroyParameters();
    const auto create = NVNGXProxy::D3D12_CreateFeature();
    const auto release = NVNGXProxy::D3D12_ReleaseFeature();

    if (allocate == nullptr || create == nullptr)
    {
        LOG_INFO("DLSS-NR proxy probe: the driver's nvngx does not export what the probe needs");
        return;
    }

    NVSDK_NGX_Parameter* params = nullptr;

    if (allocate(&params) != NVSDK_NGX_Result_Success || params == nullptr)
    {
        LOG_INFO("DLSS-NR proxy probe: could not allocate a parameter block");
        return;
    }

    // Feature 18, and a feature that certainly does not exist, asked the same way.
    //
    // A single result cannot answer this. "UnableToInitializeFeature" for 18 looks like the
    // dispatcher having found the feature and failed to start it on an empty parameter block -- but
    // it might equally be what this dispatcher says about anything it cannot set up. The control
    // settles it: if a nonsense id comes back differently, the difference is knowledge of feature
    // 18. If both come back the same, the first result meant nothing.
    NVSDK_NGX_Handle* handle = nullptr;
    const auto result = (unsigned int) create(cmdList, (NVSDK_NGX_Feature) 18, params, &handle);

    if (handle != nullptr && release != nullptr)
        release(handle);

    NVSDK_NGX_Handle* controlHandle = nullptr;
    const auto control =
        (unsigned int) create(cmdList, (NVSDK_NGX_Feature) 200, params, &controlHandle);

    if (controlHandle != nullptr && release != nullptr)
        release(controlHandle);

    LOG_INFO("DLSS-NR proxy probe: feature 18 -> 0x{:X} ({}), control feature 200 -> 0x{:X} ({})",
             result, NgxResultName(result), control, NgxResultName(control));

    const bool rejectedOutright =
        result == 0xBAD00004 || result == 0xBAD00001 || result == 0xBAD00012;

    if (result == control)
        LOG_INFO("DLSS-NR proxy probe: both answers identical, so this says nothing about feature 18 "
                 "-- the driver treats it exactly as it treats a feature that does not exist");
    else if (rejectedOutright)
        LOG_INFO("DLSS-NR proxy probe: feature 18 is rejected outright -- the driver does not route "
                 "it and the forwarder is required");
    else
        LOG_INFO("DLSS-NR proxy probe: feature 18 answers differently from a nonexistent one, so the "
                 "driver knows it -- the forwarder and the per-game model copy could both go");

    if (destroy != nullptr)
        destroy(params);
}

// Everything the model is reached through. The snippet refuses callers whose module path does not
// contain "nvngx.dll", so the calls are made from a small library named for exactly that reason and
// shipped beside OptiScaler; see nvngx.dll_dlssnr.dll.
using PFN_NrCreate = void*(__cdecl*) (const wchar_t*, const wchar_t*, ID3D12Device*,
                                      ID3D12GraphicsCommandList*, void*, unsigned int, unsigned int, int,
                                      float, int, float, float, float, int, int);
using PFN_NrEvaluate = int(__cdecl*) (ID3D12GraphicsCommandList*, void*, void*, ID3D12Resource*,
                                      ID3D12Resource*, ID3D12Resource*, ID3D12Resource*, unsigned int,
                                      unsigned int, unsigned int, unsigned int, unsigned int, unsigned int,
                                      unsigned int, unsigned int, unsigned int, unsigned int, int, int, float,
                                      int, float, float, float, int, float, float);
using PFN_NrRelease = void(__cdecl*) (void*);
using PFN_NrSetExtras = void(__cdecl*) (void*, float, ID3D12Resource*, ID3D12Resource*, ID3D12Resource*,
                                        unsigned int, unsigned int, unsigned int, unsigned int);
using PFN_NrSetFloatSlot = void(__cdecl*) (int);
using PFN_NrProbeFloat = void(__cdecl*) (void*, const char*, float, int);

// One per back buffer, so an allocator is never reset while its frame is still in flight.

struct NrPassTuning
{
    float intensity = 1.0f;
    float structure = 1.0f;
    float tone = 0.0f;
    float skin = -1.0f;
    bool autoMask = true;
    bool operator==(const NrPassTuning&) const = default;
};

struct NrState
{
    unsigned long long successfulDispatches = 0;
    HMODULE forwarder = nullptr;
    PFN_NrCreate create = nullptr;
    PFN_NrEvaluate evaluate = nullptr;
    PFN_NrRelease release = nullptr;
    PFN_NrSetExtras setExtras = nullptr;
    PFN_NrSetFloatSlot setFloatSlot = nullptr;
    PFN_NrProbeFloat probeFloat = nullptr;
    bool floatSlotKnown = false;

    // The scaling-ratio probe, resolved alongside the other forwarder entry points.
    int (*queryRatio)(const wchar_t*, void*, unsigned int, float*) = nullptr;
    const int* lastRatioStage = nullptr;
    int* lastInit = nullptr;
    int* lastCreate = nullptr;
    const char* (*lastModelError)() = nullptr;
    std::string modelError;

    NVSDK_NGX_Parameter* capabilityParams = nullptr;
    void* feature = nullptr;
    bool featurePendingSubmission = false;
    unsigned long long featureCreateEpoch = 0;

    // A feature per extra pass, each with its own temporal history.
    //
    // One feature run three times in a frame is told three frames passed with nothing moving between
    // them, so its history fights every pass after the first -- which is what "loses detail on later
    // passes" was. Separate features each see one frame per frame, which is the contract they were
    // built for.
    //
    // It is also the only reading that fits the one clue we have about how this is done elsewhere:
    // that implementation's memory grows with the pass count, and reusing a single feature cannot do
    // that. A feature apiece can, because each carries its own history.
    //
    // Indexed by pass, so [0] is unused and the first extra pass is [1]. Wasting one pointer keeps
    // every index here equal to the pass number it belongs to. Extra features are created on a
    // build-only invocation and first evaluated on a later command list.
    void* passFeature[DlssNr::MaxPassCount] = {};
    bool passNeedsReset[DlssNr::MaxPassCount] = {};
    bool passCreateFailed[DlssNr::MaxPassCount] = {};
    bool passPendingSubmission[DlssNr::MaxPassCount] = {};
    unsigned long long passCreateEpoch[DlssNr::MaxPassCount] = {};

    // The model cannot read and write one resource, so the frame is staged through these.
    ID3D12Resource* colorCopy = nullptr;
    ID3D12Resource* output = nullptr;

    // The second half of the model-output ping-pong. The base proxy stays immutable: pass 0 writes
    // output (A), pass 1 writes this (B), and pass 2 writes A again. Only the final answer is composed.
    ID3D12Resource* passScratch = nullptr;
    bool passScratchFailed = false;

    // The frame as the upscaler wrote it. The resolve adds the model's edit to this rather than
    // reconstructing it by inverting the tone curve, which is what turned every light in the frame into
    // a string of coloured cells.
    ID3D12Resource* hdrCopy = nullptr;

    // Compact origin-zero pre-SR image, only needed when Color has allocation padding. All codec,
    // hold and capture paths then see the real raster. UAV at rest, retired with the scratch set.
    ID3D12Resource* activeColor = nullptr;

    // The pre-SR result is kept off the game's Color resource. Native DLSS and the API bridges can
    // temporarily point their parameter block at this surface, so the game's original Color is still
    // available to anything else that records work around the upscaler call.
    ID3D12Resource* preOut = nullptr;
    unsigned int preWidth = 0;
    unsigned int preHeight = 0;
    DXGI_FORMAT preFormat = DXGI_FORMAT_UNKNOWN;
    bool wroteTarget = false;
    // When the provider keeps presenting its last frame while the game is in a menu, do not keep
    // feeding that frozen picture through NR. The upscaler/FG seam can still be called, but the
    // model must wait until a real FG frame resumes or its temporal history will flash on every tick.
    bool frameGenerationPaused = false;
    DlssNrStartupGuard startupGuard;
    DlssNrTemporalContext temporalContext {};
    DlssNrSubmissionView lastSubmissionView {};
    unsigned long long alternateViewSkips = 0;

    // The in-place compatibility path can overwrite Color when that allocation has no UAV flag. Keep
    // a compact copy of the untouched active rectangle until the caller has consumed preOut, so the
    // game's resource is restored in both UAV and non-UAV cases.
    ID3D12Resource* preOriginal = nullptr;
    unsigned int preOriginalWidth = 0;
    unsigned int preOriginalHeight = 0;
    DXGI_FORMAT preOriginalFormat = DXGI_FORMAT_UNKNOWN;
    bool preOriginalReady = false;

    // The frame shrunk for the model, when it is working below full resolution.
    ID3D12Resource* colorSmall = nullptr;

    // Supersampling (working scale > 1): the Output Scaling upsampler used to enlarge the proxy to the
    // model's larger-than-native working size with a real filter instead of the box minifier. Created
    // lazily on the first super-native frame, released in Shutdown; sizes from the resources each call,
    // so a resolution change needs no rebuild.
    OS_Dx12* superUp = nullptr;

    // Supersampling down-leg: the native-sized buffer the Nx model answer is averaged into, and the
    // downscaler that does it. With superUp this lands the super-native answer at native for a 1:1
    // composite (no aliased minify). nrScaler is the filter both were built with, so a changed
    // DlssNrScalingDownscaler rebuilds them.
    ID3D12Resource* outputNative = nullptr;
    OS_Dx12* superDown = nullptr;
    Scaler nrScaler = Scaler::Count;

    // ResidualAcrossRR v2 (design/pre-sr-multipass.md "Across-RR residual"). With RunBeforeSR + the
    // game's Ray Reconstruction both on, the pre-SR seam runs the model but leaves Color untouched:
    // the resolve writes residualEdited instead of the game buffer
    // and dlssnr_residual.hlsl's Accumulate samples the game's active motion-vector rectangle
    // layer by those MVs and blends (residualEdited - hdrCopy) in at ResidualBlend -> the new
    // residualHistory. The per-frame ray-trace noise term of that delta averages to zero; the
    // enhancement persists. The post-SR shader samples the signed history at output resolution.
    // residualPair binds the result to its command list, parameters and output; every new pre
    // seam invalidates the old result. residualHistoryIndex ping-pongs the two history textures.
    ID3D12Resource* residualEdited = nullptr;      // resolve output on the pre-SR seam (render size)
    ID3D12Resource* residualHistory[2] = {};       // accumulated enhancement layer, ping-pong (render size)
    ID3D12Resource* residualComposed = nullptr;    // Apply output = RR frame + delta (output size)
    unsigned int residualHistoryIndex = 0;         // which residualHistory holds the latest layer
    bool residualHistoryPrimed = false;            // false -> take the current delta whole (post-reset)
    bool residualStoreValid = false;
    bool residualModeActive = false;
    unsigned residualOutputWidth = 0, residualOutputHeight = 0;
    DXGI_FORMAT residualOutputFormat = DXGI_FORMAT_UNKNOWN;
    DlssNrResidualPair residualPair;

    // Frame hold (design/frame-hold.md): a persistent copy of the output taken on hold-on and restored
    // over the live output before the encode reads it while held, so a setting change re-renders the
    // same frame. heldWhitePoint is the snapshot used while held -- measurement is suspended.
    ID3D12Resource* heldColor = nullptr;
    bool heldActive = false;
    unsigned int heldWidth = 0;
    unsigned int heldHeight = 0;
    DXGI_FORMAT heldFormat = DXGI_FORMAT_UNKNOWN;
    float heldWhitePoint = 1.0f;

    unsigned int workWidth = 0;
    unsigned int workHeight = 0;

    // The white point meter.
    //
    // A 64x64 grid of tile luminances, copied to a readback buffer and looked at a few frames later.
    // Four buffers deep rather than one: the copy is recorded into the game's own command list and
    // there is no fence here to wait on, so the only thing making a read safe is that the frame it
    // came from is long retired. Three frames of distance is what the meter this replaces used.
    //
    // A stale read costs a slightly wrong float that the average below absorbs. A read of a buffer
    // still being written would cost the same, which is why the value is smoothed rather than used
    // raw.
    ID3D12Resource* meter = nullptr;
    ID3D12Resource* meterReadback[4] = {};

    // GPU automatic exposure: the 64x64 meter is reduced into this 1x1 R32_FLOAT texture and is
    // consumed directly by the encode/resolve in the same command list. The readback ring is only
    // for diagnostics and menu readouts; it never drives the rendered frame.
    ID3D12Resource* autoExposure = nullptr;
    bool autoExposureReadable = false;
    float autoExposureValue = 0.0f;
    float autoExposurePreExposure = 1.0f;
    unsigned long long autoExposureFrames = 0;
    uint32_t exposureReadbackSource = 0;

    // The calibration grid: what scale the game's buffer is on, measured from the untouched copy.
    // Its own surface and ring rather than sharing the meter's, because the two run at different
    // sizes -- the meter fetches one texel and this reads the whole frame.
    ID3D12Resource* calib = nullptr;
    ID3D12Resource* calibReadback[4] = {};
    unsigned long long calibFrames = 0;

    // The last few answers, so the menu can say how settled the number is. A suggestion taken during
    // a fade or a loading screen is worth less than one taken while standing still, and the spread
    // across recent frames is what tells them apart.
    static constexpr unsigned int kCalibHistory = 32;
    float calibHistory[kCalibHistory] = {};
    unsigned int calibCount = 0;
    float calibSuggestion = 0.0f;
    float calibSteadiness = 0.0f;
    bool calibUsable = false;
    const char* calibWhy = "measuring...";
    bool calibPassthrough = false;

    // Whether the frame that filled each readback slot actually had an exposure texture bound.
    //
    // The meter writes tile 0 from whatever sits in the exposure slot, and DispatchPass substitutes
    // the source picture when nothing is bound -- so without this the "exposure" read back is the red
    // channel of the frame's top-left pixel. In Cyberpunk, which supplies no exposure texture, that
    // pixel is scene content: it moved by up to 272x between consecutive frames and drove the white
    // point from 0.18 to 74. That is the whole frame flashing in luminance.
    //
    // The grid is read three frames after it is written, so the flag has to travel with the slot
    // rather than being asked of the current frame.
    // 0 = no value, 1 = game's ExposureTexture, 2 = OptiScaler automatic exposure.
    uint32_t meterExposureKind[4] = {};
    float meterExposurePreExposure[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    unsigned int meterSlot = 0;
    unsigned long long meterFrames = 0;

    // Whether the setting was on last frame, so the off->on edge can be caught.
    //
    // Deliberately the SETTING and not `wantExposure`: the texture itself comes and goes between
    // frames and holding the last good value across those gaps is the whole point of the field below.
    // Only the user turning the option back on means "anything held is from an unknown time ago".
    bool exposureSettingWasOn = false;

    // The game's exposure, as last read back, and the pre-exposure that goes with it. Held rather
    // than defaulted: the texture comes and goes between frames and a fallback to 1.0 on the gaps
    // would be a flicker source.
    float gameExposure = 0.0f;
    float gamePreExposure = 1.0f;

    // What the game OFFERS, as opposed to what has been read. Recorded from the parameter block every
    // frame whether or not the setting is on, and deliberately so: the menu has to be able to answer
    // "would this do anything here?" before the user turns it on, and reading a pointer for null costs
    // nothing. Whether it was ever offered is kept separately from whether it was offered this frame,
    // because games drop it on transitions -- GTA V dropped it three times in one session -- and one
    // absent frame is not the same answer as never.
    bool exposureOfferedNow = false;
    bool exposureEverOffered = false;
    unsigned long long exposureFrames = 0;

    // Cloned unconditionally when running at present, and only for typeless formats otherwise.
    ID3D12Resource* depthClone = nullptr;
    ID3D12Resource* motionClone = nullptr;

    // Strategy B outputs. They are kept in NON_PIXEL_SHADER_RESOURCE between frames and are retired
    // through the same fence-backed path as the other scratch surfaces when their shape changes.
    ID3D12Resource* depthUpscaled = nullptr;
    ID3D12Resource* motionUpscaled = nullptr;
    // 亚原生工作尺寸下与输入颜色像素对齐的引导图缓存（MatchGuides）
    ID3D12Resource* depthSmall = nullptr;
    ID3D12Resource* motionSmall = nullptr;
    unsigned int guideUpscaleWidth = 0;
    unsigned int guideUpscaleHeight = 0;
    bool guideUpscaleDepthFailed = false;
    bool guideUpscaleMotionFailed = false;
    DlssNrPostSrGuideMode guideStrategy = DlssNrPostSrGuideMode::Native;

    // The constant-depth probe's surface. Separate from depthClone on purpose: it is defined by
    // never having been written, and sharing a surface with a mode that writes would destroy that.
    ID3D12Resource* depthConstant = nullptr;

    unsigned int width = 0;
    unsigned int height = 0;
    bool beforeUpscale = false;
    bool afterRayReconstruction = false;
    bool reset = true;
    bool pendingDlssReset = false;

    // Dimensions of the guides as the upscaler handed them over, kept for the present path, which runs
    // long after that call has returned.
    unsigned int guideWidth = 0;
    unsigned int guideHeight = 0;

    // How the game encodes its guides, as the game itself reports it. Captured with the guides, since
    // the finished-frame path runs long after the upscaler's call has returned.
    bool guideDepthInverted = false;
    float guideMvScaleX = 1.0f;
    float guideMvScaleY = 1.0f;

    // The values each live feature was created with. Preset and style may differ per layer; the
    // remaining strengths are intentionally shared by the stack.
    unsigned int builtPreset[DlssNr::MaxPassCount] = {};
    float builtIntensity = 0.0f;
    NrPassTuning builtPassTuning[DlssNr::MaxPassCount] {};
    unsigned int builtStyle[DlssNr::MaxPassCount] = {};
    float builtLocalStructure = 0.0f;
    float builtLocalTone = 0.0f;
    float builtSkinStructure = 0.0f;
    bool builtAutoMask = false;
    unsigned long long settledAt = 0;
    DlssNr::NrTuningTransition tuningTransition;

    // Once something fails there is no recovering it mid-session, and retrying every frame turns a
    // failure into a crash. It stays off and says why.
    bool failed = false;
    // Some pipeline seams can be safely skipped when the game's resource contract is incompatible
    // with the model. Unlike a model failure, that must not block another isolated context forever.
    bool unavailable = false;
    const char* reason = "";
};

// ResidualAcrossRR crosses the Ray Reconstruction seam. It must not live in an isolated NR
// context: NR1 records the residual in BeforeSr while NR2 consumes it in BetweenSrFg. Keeping the
// pair and its resources in one bridge state makes that hand-off explicit and prevents a stage switch
// from silently losing the residual.
struct NrResidualState
{
    ID3D12Resource* residualEdited = nullptr;
    ID3D12Resource* residualHistory[2] = {};
    ID3D12Resource* residualComposed = nullptr;
    unsigned int residualHistoryIndex = 0;
    bool residualHistoryPrimed = false;
    bool residualStoreValid = false;
    bool residualModeActive = false;
    unsigned residualOutputWidth = 0;
    unsigned residualOutputHeight = 0;
    DXGI_FORMAT residualOutputFormat = DXGI_FORMAT_UNKNOWN;
    DlssNrResidualPair residualPair;
};

NrState g_nrDefault;
std::array<NrState, 3> g_nrIsolated;
NrResidualState g_nrResidual;
NrState* g_activeNr = &g_nrDefault;
NrState* g_lastNr = &g_nrDefault;
DlssNr::NrFeatureCreateClaim g_nrFeatureCreateClaim;
DlssNr::NrEpochSchedule g_nrEpochSchedule;

NrState& NrContextState(DlssNr::PipelineRuntimeContext context)
{
    switch (context)
    {
    case DlssNr::PipelineRuntimeContext::BeforeSr:
        return g_nrIsolated[0];
    case DlssNr::PipelineRuntimeContext::BetweenSrFg:
        return g_nrIsolated[1];
    case DlssNr::PipelineRuntimeContext::AfterFg:
        return g_nrIsolated[2];
    case DlssNr::PipelineRuntimeContext::Shared:
    default:
        return g_nrDefault;
    }
}

NrState& ActiveNrState() { return *g_activeNr; }

DlssNr::PipelineRuntimeContext ActiveNrContext()
{
    if (g_activeNr == &g_nrIsolated[0])
        return DlssNr::PipelineRuntimeContext::BeforeSr;
    if (g_activeNr == &g_nrIsolated[1])
        return DlssNr::PipelineRuntimeContext::BetweenSrFg;
    if (g_activeNr == &g_nrIsolated[2])
        return DlssNr::PipelineRuntimeContext::AfterFg;
    return DlssNr::PipelineRuntimeContext::Shared;
}

bool PipelineUsesNrContext(const DlssNr::PipelineLayout& layout,
                           DlssNr::PipelineRuntimeContext context)
{
    switch (context)
    {
    case DlssNr::PipelineRuntimeContext::BeforeSr:
        return layout.beforeSr > 0;
    case DlssNr::PipelineRuntimeContext::BetweenSrFg:
        return layout.betweenSrFg > 0;
    case DlssNr::PipelineRuntimeContext::AfterFg:
        return layout.afterFg > 0;
    case DlssNr::PipelineRuntimeContext::Shared:
    default:
        return false;
    }
}

bool ContextBlocksEvaluation(const NrState& state, unsigned long long epoch)
{
    // A context with no feature has not had its first CreateFeature recorded yet. A feature created
    // in this same submission is just as unsafe to run alongside another context's evaluate: the
    // bridge records creation work on the game's command list and the list must be submitted before
    // any other NR work is appended. A seam marked unavailable is a deliberate safe skip, not a
    // feature creation that another context needs to wait for.
    return DlssNr::ShouldBlockNrContextEvaluation(
        state.failed, state.unavailable, state.feature != nullptr, state.featurePendingSubmission,
        state.featureCreateEpoch, epoch);
}

bool AnotherNrContextBlocksEvaluation(const DlssNr::PipelineLayout& layout,
                                      DlssNr::PipelineRuntimeContext activeContext,
                                      unsigned long long epoch)
{
    if (!layout.requiresStageIsolation || activeContext == DlssNr::PipelineRuntimeContext::Shared)
        return false;

    for (const auto context : { DlssNr::PipelineRuntimeContext::BeforeSr,
                                DlssNr::PipelineRuntimeContext::BetweenSrFg,
                                DlssNr::PipelineRuntimeContext::AfterFg })
    {
        if (context == activeContext || !PipelineUsesNrContext(layout, context))
            continue;

        if (ContextBlocksEvaluation(NrContextState(context), epoch))
            return true;
    }

    return false;
}

struct NrContextScope
{
    NrState* previous = nullptr;

    explicit NrContextScope(DlssNr::PipelineRuntimeContext context) : previous(g_activeNr)
    {
        g_activeNr = &NrContextState(context);
        g_lastNr = g_activeNr;
    }

    ~NrContextScope() { g_activeNr = previous; }
};

#define g_nr (ActiveNrState())

std::unique_ptr<DlssNr_Dx12> g_compose;

// What the pass costs on the GPU, for the breakdown in the overlay.
std::unique_ptr<DlssNrGpuTime> g_gpuTime;

// A second timer, around the model's evaluate and nothing else.
//
// The first one brackets the whole pass, which is the number the menu shows and the right one for
// "what does this feature cost". It is the wrong number for deciding what to optimise: the 4.10 ms at
// full model resolution and 2.24 ms at half were both whole-pass, and both included this pass's own
// encode and resolve at DISPLAY resolution plus the guide copies, none of which move when the model's
// resolution does. Fitting a fixed term to those two points therefore attributes our own unchanging
// work to NGX overhead.
//
// Splitting them says how much of the pass is the model and how much is ours -- and ours is the half
// we can actually do something about.
std::unique_ptr<DlssNrGpuTime> g_ngxTime;
std::optional<double> g_lastNgxTime;
std::optional<double> g_lastGpuTime;

// Writes matched before/after frames on request, so comparisons stop depending on video.
capture::FrameCapture g_capture;

// One capture happens on its own each session, so there is always a fresh sample without anyone having
// to remember to ask. Started after the scene has had a moment to settle: the first frames after a
// feature is built carry its reset, and are not representative of anything.
constexpr unsigned long long kAutoCaptureAfterFrames = 180;
bool g_autoCaptureDone = false;

// Cleared once per run, so a session's captures are its own and nothing accumulates across launches.
void ClearCaptureDirectory()
{
    static bool cleared = false;

    if (cleared)
        return;

    cleared = true;

    std::error_code ec;
    const auto dir = Util::DllPath().remove_filename() / "dlssnr-capture";

    if (std::filesystem::exists(dir, ec))
    {
        std::filesystem::remove_all(dir, ec);

        if (ec)
            LOG_WARN("DLSS-NR could not clear {}: {}", dir.string(), ec.message());
    }
}

unsigned long long g_frames = 0;

// The epoch the deferred NR seams key their per-frame bookkeeping on.
//
// The obvious source, State::Instance().frameCount, counts *presented* frames: wrapped_swapchain
// skips its increment on a DXGI_PRESENT_TEST -- an occlusion probe that flip-model games issue
// between real frames, and that DXGI asks for after DXGI_STATUS_OCCLUDED. When it stalls, two
// consecutively rendered frames hand DeferredSr::Before the same epoch; the Before guard reads that
// as a duplicate upscale, resets NR history and skips the contribution for that frame -- a visible
// flash, alternating with the frames where it does run. (The DX11/Vulkan bridges pass their own
// submitted-frame counter and do not have this. The in-place NR path below is left on the raw
// counter -- it does not bracket a private SR and has no history-continuity gate.)
//
// So: follow the real epoch whenever it moves, and on a Before seam synthesise a +1 tick when it
// does not. Strictly monotonic, advances by exactly one per rendered frame in the common case --
// which is also what the "epoch == last + 1" history-continuity checks want.
unsigned long long g_nrRawEpoch = ~0ull;
unsigned long long g_nrSeamEpoch = 0;

unsigned long long NrSeamEpoch(bool beginSeam, ID3D12CommandQueue* timingQueue, unsigned long long submissionEpoch)
{
    const unsigned long long raw = timingQueue != nullptr ? submissionEpoch : State::Instance().frameCount;

    if (raw != g_nrRawEpoch)
    {
        // Follow a forward jump (real frames genuinely elapsed -- e.g. the menu was open); never
        // repeat or rewind.
        g_nrSeamEpoch = raw > g_nrSeamEpoch ? raw : g_nrSeamEpoch + 1;
        g_nrRawEpoch = raw;
    }
    else if (beginSeam)
    {
        // Raw epoch stalled between two rendered frames (a test-present) -- synthesise the tick so
        // the NR seam is not misread as a duplicate.
        ++g_nrSeamEpoch;
    }

    return g_nrSeamEpoch;
}

// A capture requested from outside the game: when the render path has no fence of its own, the write
// waits until this frame count, by which point the GPU is certainly past the copies.
unsigned long long g_captureWriteAtFrame = 0;

// Dropping a file named dlssnr-capture.trigger beside OptiScaler requests a capture, so a session can
// be asked for one from outside the game -- no alt-tab, no menu. Checked once a second, effectively.
void CheckCaptureTrigger()
{
    if ((g_frames % 60) != 0)
        return;

    std::error_code ec;
    const auto trigger = Util::DllPath().remove_filename() / "dlssnr-capture.trigger";

    if (std::filesystem::exists(trigger, ec))
    {
        std::filesystem::remove(trigger, ec);
        DlssNr::RequestCapture(capture::kMaxFrames);
        LOG_INFO("DLSS-NR capture requested by trigger file");
    }
}

// The encoded mean is aimed here. Mid-grey rather than anything brighter: the model has to see both the
// shadow detail it might lift and the highlights it must not blow out.
constexpr float kTargetEncodedMean = 0.45f;

// How fast the derived value follows the scene. Readings arrive a few times a second, and an exposure
// that lunges at every cut is worse than one that arrives a moment late.
constexpr float kWhitePointBlend = 0.25f;

// Recomputes the white point from a measured mean. Inverting the encode for the white point that puts
// that mean at the target gives wp = mean * (1 - t^g) / t^g.
float WhitePointForMean(float meanLuma)
{
    const float encoded = powf(kTargetEncodedMean, 2.2f);
    const float ratio = encoded / (1.0f - encoded);
    const float wp = meanLuma / ratio;
    // A black frame between scenes would otherwise drive this to zero and divide the next frame by it.
    return wp < 0.01f ? 0.01f : (wp > 10000.0f ? 10000.0f : wp);
}

std::filesystem::path g_dllDir;

void AdoptNrApi(NrState& destination, const NrState& source)
{
    destination.forwarder = source.forwarder;
    destination.create = source.create;
    destination.evaluate = source.evaluate;
    destination.release = source.release;
    destination.setExtras = source.setExtras;
    destination.setFloatSlot = source.setFloatSlot;
    destination.probeFloat = source.probeFloat;
    destination.floatSlotKnown = source.floatSlotKnown;
    destination.queryRatio = source.queryRatio;
    destination.lastRatioStage = source.lastRatioStage;
    destination.lastInit = source.lastInit;
    destination.lastCreate = source.lastCreate;
    destination.lastModelError = source.lastModelError;
    destination.capabilityParams = source.capabilityParams;
}

NrState* FindNrApiState()
{
    for (NrState* candidate : { &g_nrDefault, &g_nrIsolated[0], &g_nrIsolated[1], &g_nrIsolated[2] })
        if (candidate->forwarder != nullptr && candidate->create != nullptr && candidate->evaluate != nullptr)
            return candidate;

    return nullptr;
}

const char* SelectedModelFile()
{
    return "nvngx_dlssnr.dll";
}

std::optional<std::filesystem::path> FindSelectedModel()
{
    auto path = Util::FindFilePath(g_dllDir, SelectedModelFile());
    if (!path.has_value())
        path = Util::FindFilePath(Util::ExePath().remove_filename(), SelectedModelFile());
    return path;
}

// Loads the forwarder that owns the calls into the snippet.
bool EnsureForwarder()
{
    if (g_nr.forwarder != nullptr)
        return g_nr.create != nullptr;

    // The DLL entry points and capability block are process-wide. Isolated contexts only own the
    // feature, temporal history and GPU resources, so they borrow this API surface instead of loading
    // another logical session for every seam.
    if (g_activeNr != &g_nrDefault)
    {
        if (auto* shared = FindNrApiState(); shared != nullptr)
        {
            AdoptNrApi(g_nr, *shared);
            return true;
        }
    }

    if (g_dllDir.empty())
        g_dllDir = Util::DllPath().remove_filename();

    // Beside OptiScaler first, then beside the executable: someone dropping this into a game folder may
    // reasonably put it in either place.
    auto found = Util::FindFilePath(g_dllDir, "nvngx.dll_dlssnr.dll");

    if (!found.has_value())
        found = Util::FindFilePath(Util::ExePath().remove_filename(), "nvngx.dll_dlssnr.dll");

    if (!found.has_value())
    {
        LOG_ERROR("nvngx.dll_dlssnr.dll not found beside OptiScaler ({}) or the game executable",
                  g_dllDir.string());
        g_nr.reason = "nvngx.dll_dlssnr.dll is missing";
        return false;
    }

    // FindFilePath hands back the file itself, not the directory holding it.
    const auto path = found.value();
    g_nr.forwarder = LoadLibraryW(path.wstring().c_str());

    if (g_nr.forwarder == nullptr)
    {
        LOG_ERROR("nvngx.dll_dlssnr.dll found at {} but would not load, error {}", path.string(),
                  GetLastError());
        g_nr.reason = "nvngx.dll_dlssnr.dll would not load";
        return false;
    }

    g_nr.queryRatio = (int (*)(const wchar_t*, void*, unsigned int, float*)) GetProcAddress(
        g_nr.forwarder, "dlssnr_query_scaling_ratio");
    g_nr.lastRatioStage = (const int*) GetProcAddress(g_nr.forwarder, "dlssnr_last_ratio_stage");

    g_nr.create = (PFN_NrCreate) GetProcAddress(g_nr.forwarder, "dlssnr_call_create");
    g_nr.evaluate = (PFN_NrEvaluate) GetProcAddress(g_nr.forwarder, "dlssnr_call_evaluate_v2");
    g_nr.release = (PFN_NrRelease) GetProcAddress(g_nr.forwarder, "dlssnr_call_release");
    // Optional: an older forwarder simply lacks it, and the model runs as before.
    g_nr.setExtras = (PFN_NrSetExtras) GetProcAddress(g_nr.forwarder, "dlssnr_call_set_extras");
    g_nr.setFloatSlot = (PFN_NrSetFloatSlot) GetProcAddress(g_nr.forwarder, "dlssnr_call_set_float_slot");
    g_nr.probeFloat = (PFN_NrProbeFloat) GetProcAddress(g_nr.forwarder, "dlssnr_call_probe_float");
    g_nr.lastInit = (int*) GetProcAddress(g_nr.forwarder, "dlssnr_call_last_init");
    g_nr.lastCreate = (int*) GetProcAddress(g_nr.forwarder, "dlssnr_call_last_create");
    g_nr.lastModelError = (const char*(*)()) GetProcAddress(g_nr.forwarder, "dlssnr_call_error");

    if (g_nr.create == nullptr || g_nr.evaluate == nullptr)
    {
        g_nr.reason = "the forwarder is missing its exports";
        return false;
    }

    LOG_INFO("DLSS-NR forwarder loaded from {}", path.string());
    return true;
}

// The model needs the driver core's own capability block: it carries the snippet and preset callbacks a
// feature expects at create time, which a freshly allocated block does not have.
void DiscoverFloatSlot(NVSDK_NGX_Parameter* params);
void ReportScalingRatios();

bool EnsureCapabilityParams(ID3D12Device* device)
{
    if (g_nr.capabilityParams != nullptr)
        return true;

    if (auto* shared = FindNrApiState(); shared != nullptr && shared->capabilityParams != nullptr)
    {
        AdoptNrApi(g_nr, *shared);
        return true;
    }

    if (!NVNGXProxy::IsDx12Inited() && !NVNGXProxy::InitDx12(device))
    {
        g_nr.reason = "the NGX core would not initialise";
        return false;
    }

    if (NVNGXProxy::D3D12_GetCapabilityParameters() == nullptr)
    {
        g_nr.reason = "the NGX core has no capability parameters";
        return false;
    }

    if (NVNGXProxy::D3D12_GetCapabilityParameters()(&g_nr.capabilityParams) != NVSDK_NGX_Result_Success ||
        g_nr.capabilityParams == nullptr)
    {
        g_nr.capabilityParams = nullptr;
        g_nr.reason = "the NGX core refused its capability parameters";
        return false;
    }

    // Before anything is written to it, work out where this block keeps floats.
    DiscoverFloatSlot(g_nr.capabilityParams);

    // Ask the model what scaling ratio it wants, once, for every quality level it might accept.
    //
    // Read-only and answered before any feature exists. The point is to find out whether NVIDIA's own
    // performance mode for this model is reachable: the snippet has ComputeScalingRatioCommon and the
    // kernel table has _ds, _upsample and _upsample_tilesync variants of every fused Swin block, which
    // together suggest the model can run its interior below display resolution natively -- rather than
    // being handed a picture we shrank ourselves, which costs an extra resample of the edit on the way
    // back and quantises the Swin grid to a lattice we chose rather than the one it was trained on.
    ReportScalingRatios();
    return true;
}

// What the model says it wants to run at, per quality level. Logged once, used for nothing yet.
//
// Answered by the snippet's own callback rather than chosen by us. If it answers, NVIDIA ships a
// performance mode for Neural Rendering and the resolution slider is a worse hand-rolled version of
// it. If it does not, the slider is all there is and that is worth knowing too.
void ReportScalingRatios()
{
    if (g_nr.queryRatio == nullptr || g_nr.capabilityParams == nullptr)
        return;

    auto snippet = Util::FindFilePath(g_dllDir, "nvngx_dlssnr.dll");

    if (!snippet.has_value())
        snippet = Util::FindFilePath(Util::ExePath().remove_filename(), "nvngx_dlssnr.dll");

    if (!snippet.has_value())
        return;

    static const char* kNames[] = { "MaxPerf",         "Balanced",    "MaxQuality",
                                    "UltraPerformance", "UltraQuality", "DLAA" };

    char line[512] = {};
    size_t used = 0;
    bool any = false;

    for (unsigned int q = 0; q < 6; ++q)
    {
        float ratio = -1.0f;
        const int rc = g_nr.queryRatio(snippet->wstring().c_str(), g_nr.capabilityParams, q, &ratio);
        int written = 0;

        if (rc == 1)
        {
            any = true;
            written = snprintf(line + used, sizeof(line) - used, "%s=%.4f ", kNames[q], ratio);
        }
        else if (rc == -1)
        {
            written = snprintf(line + used, sizeof(line) - used, "%s=refused ", kNames[q]);
        }

        if (written > 0)
            used += (size_t) written;
    }

    if (any)
        LOG_INFO("DLSS-NR the model's own scaling ratios: {}", line);
    else
        LOG_INFO("DLSS-NR scaling ratio callback not published by this snippet (stage {})",
                 g_nr.lastRatioStage != nullptr ? *g_nr.lastRatioStage : -1);
}

// Works out which vtable slot this parameter block keeps floats in, by writing a known value through
// each candidate and asking for it back through the header's typed getter. Only a slot that returns the
// value it was given is accepted.
//
// Slot 1 is where the public header declares the float overload, so it is tried first and wins wherever
// that assumption holds. It does not hold for the driver's own block: every float written there reads
// back as FAIL_UnsupportedParameter while every uint lands, which is why intensity, local structure,
// local tone and skin structure never did anything.
void DiscoverFloatSlot(NVSDK_NGX_Parameter* params)
{
    if (g_nr.floatSlotKnown || params == nullptr || g_nr.probeFloat == nullptr ||
        g_nr.setFloatSlot == nullptr)
        return;

    g_nr.floatSlotKnown = true;

    static const char* kProbeKey = "DLSSNR.OptiScalerFloatProbe";
    static const int kCandidates[] = { 1, 2, 5, 6, 7, 4, 3, 0 };
    const float expected = 0.375f; // exact in binary, so the round trip is exact or it is wrong

    for (int slot : kCandidates)
    {
        float readBack = 0.0f;
        g_nr.probeFloat(params, kProbeKey, expected, slot);

        if (params->Get(kProbeKey, &readBack) == NVSDK_NGX_Result_Success && readBack == expected)
        {
            g_nr.setFloatSlot(slot);
            LOG_INFO("DLSS-NR float parameters go through vtable slot {}", slot);
            return;
        }
    }

    LOG_ERROR("DLSS-NR could not find the float setter: intensity, local structure, local tone and skin "
              "structure will have no effect. The uint parameters still apply.");
}

// Switching inject points changes the surface format underneath the scratch set: the finished frame
// works in the swapchain's format, the pre-frame-generation path in the upscaler's. A stale set either
// clamps linear HDR into an 8-bit texture -- wrong brightness until something forces a rebuild -- or
// hands CopyResource mismatched formats, which fails silently and makes the whole pass appear to do
// nothing. So the set is torn down whenever the format it was built for is not the format needed now.
// Retired model features and surfaces are parked and freed a comfortable number of evaluates later.
// Releasing them immediately was the device hang: with frame generation the GPU runs several frames
// behind, this work rides the game's own queue that no module fence covers, and an NGX feature or
// scratch texture freed under in-flight work kills the device.
struct NrRetired
{
    void* feature = nullptr;
    PFN_NrRelease release = nullptr;
    ID3D12Resource* resource = nullptr;
    ID3D12CommandList* producer = nullptr; // identity only; never dereferenced
    Microsoft::WRL::ComPtr<ID3D12CommandList> producerReference;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    bool submitted = false;
    bool quarantined = false;
    bool discarded = false;
};

std::array<std::vector<NrRetired>, 4> g_nrRetired;
Microsoft::WRL::ComPtr<ID3D12Device> g_nrRetirementDevice;
ID3D12CommandList* g_nrRetirementProducer = nullptr;
Microsoft::WRL::ComPtr<ID3D12CommandList> g_nrRetirementProducerReference;

void PrepareNrRetirement(ID3D12CommandList* producer)
{
    g_nrRetirementProducerReference.Reset();
    g_nrRetirementProducer = nullptr;
    if (producer == nullptr)
        return;

    g_nrRetirementProducerReference = producer;
    g_nrRetirementProducer = DlssNrCommandListIdentity(producer);

    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(producer->GetDevice(IID_PPV_ARGS(&device))) || device == nullptr)
        return;

    g_nrRetirementDevice = device;
}

Microsoft::WRL::ComPtr<ID3D12Fence> CreateNrRetirementFence(ID3D12Resource* resource = nullptr)
{
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (resource != nullptr)
    {
        resource->GetDevice(IID_PPV_ARGS(&device));
    }
    if (device == nullptr)
        device = g_nrRetirementDevice;

    if (device == nullptr)
        return {};

    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
    {
        LOG_WARN("DLSS-NR could not create a retirement fence; quarantining the retired object");
        return {};
    }

    return fence;
}

std::vector<NrRetired>& ActiveNrRetired()
{
    if (g_activeNr == &g_nrIsolated[0])
        return g_nrRetired[1];
    if (g_activeNr == &g_nrIsolated[1])
        return g_nrRetired[2];
    if (g_activeNr == &g_nrIsolated[2])
        return g_nrRetired[3];
    return g_nrRetired[0];
}

void ParkNrFeature(void*& feature)
{
    if (feature == nullptr)
        return;

    NrRetired r;
    r.feature = feature;
    r.release = g_nr.release;
    r.producer = g_nrRetirementProducer;
    r.producerReference = g_nrRetirementProducerReference;
    r.fence = CreateNrRetirementFence();
    r.quarantined = r.fence == nullptr;
    feature = nullptr;
    ActiveNrRetired().push_back(r);
}

void ParkNrResource(ID3D12Resource*& res)
{
    if (res == nullptr)
        return;

    NrRetired r;
    r.resource = res;
    r.producer = g_nrRetirementProducer;
    r.producerReference = g_nrRetirementProducerReference;
    r.fence = CreateNrRetirementFence(res);
    r.quarantined = r.fence == nullptr;
    res = nullptr;
    ActiveNrRetired().push_back(r);
}

void TickNrRetired()
{
    for (auto& retired : g_nrRetired)
    {
        for (size_t i = 0; i < retired.size();)
        {
            auto& item = retired[i];
            const bool fenceComplete = item.submitted && !item.quarantined && item.fence != nullptr &&
                                        item.fence->GetCompletedValue() != UINT64_MAX &&
                                        item.fence->GetCompletedValue() >= 1;
            // A frame-count fallback is not a GPU lifetime guarantee. If submission identity or
            // fence signaling fails, keep the object quarantined instead of freeing a resource
            // that the GPU may still reference. A reset hook marks never-submitted recordings as
            // discarded, which is the only safe early-release path.
            if (!item.discarded && !fenceComplete)
            {
                ++i;
                continue;
            }

            if (item.feature != nullptr && item.release != nullptr)
                item.release(item.feature);

            if (item.resource != nullptr)
                item.resource->Release();

            retired.erase(retired.begin() + i);
        }
    }
}

void RetiredNrReset(ID3D12CommandList* commandList)
{
    if (commandList == nullptr)
        return;

    for (auto& retired : g_nrRetired)
        for (auto& item : retired)
            if (!item.submitted && !item.discarded &&
                DlssNrCommandListsMatch(item.producer, commandList))
            {
                // The command list was reset before submission, so its recorded GPU work was
                // discarded. It is safe to release the retired object on the next tick.
                item.discarded = true;
                item.producer = nullptr;
                item.producerReference.Reset();
            }
}

void RetiredNrSubmitted(ID3D12CommandQueue* queue, UINT count,
                        ID3D12CommandList* const* lists)
{
    if (queue == nullptr || count == 0 || lists == nullptr)
        return;

    for (auto& retired : g_nrRetired)
    {
        for (auto& item : retired)
        {
            if (item.submitted || item.producer == nullptr || item.fence == nullptr)
                continue;

            bool found = false;
            for (UINT i = 0; i < count; ++i)
            {
                if (DlssNrCommandListsMatch(lists[i], item.producer))
                {
                    found = true;
                    break;
                }
            }

            if (!found)
                continue;

            // ExecuteCommandLists has already returned at this hook. Signal a private fence for each
            // retired object so queues cannot make a shared fence look complete out of order.
            item.submitted = true;
            if (FAILED(queue->Signal(item.fence.Get(), 1)))
            {
                // The command list did execute, but without a fence it is never safe to release the
                // object. Keep it quarantined rather than falling back to a time-based release.
                item.quarantined = true;
                item.fence.Reset();
                LOG_ERROR("DLSS-NR retirement fence signal failed; quarantining the retired object");
            }
        }
    }
}

// The inject point decides which buffer is being measured -- the upscaler's linear output or the
// finished frame in swapchain format -- so a reading taken before a change describes a different
// picture to one taken after. Everything else that depends on the format is invalidated here.
void ForgetCalibration()
{
    g_nr.calibCount = 0;
    g_nr.calibSuggestion = 0.0f;
    g_nr.calibSteadiness = 0.0f;
    g_nr.calibUsable = false;
    g_nr.calibWhy = "measuring...";
}

void ReleaseSurfacesIfFormatChanged(DXGI_FORMAT needed)
{
    if (g_nr.output == nullptr || g_nr.output->GetDesc().Format == needed)
        return;

    LOG_INFO("DLSS-NR rebuilding surfaces: format {} -> {} (inject point changed)",
             (int) g_nr.output->GetDesc().Format, (int) needed);

    ForgetCalibration();

    ParkNrFeature(g_nr.feature);
    g_nr.featurePendingSubmission = false;

    // The extras go with it: they were built for this raster and this tuning too.
    for (unsigned int i = 1; i < DlssNr::MaxPassCount; ++i)
    {
        ParkNrFeature(g_nr.passFeature[i]);
        g_nr.passNeedsReset[i] = false;
        g_nr.passCreateFailed[i] = false;
        g_nr.passPendingSubmission[i] = false;
    }

    for (ID3D12Resource** r :
         { &g_nr.output, &g_nr.passScratch, &g_nr.colorCopy, &g_nr.hdrCopy, &g_nr.colorSmall,
           &g_nr.depthSmall, &g_nr.motionSmall,
           &g_nr.outputNative, &g_nr.activeColor, &g_nrResidual.residualEdited,
           &g_nr.preOut, &g_nr.preOriginal,
           &g_nrResidual.residualHistory[0], &g_nrResidual.residualHistory[1],
           &g_nrResidual.residualComposed })
        ParkNrResource(*r);
    g_nrResidual.residualStoreValid = false;
    g_nrResidual.residualHistoryPrimed = false;
    g_nrResidual.residualHistoryIndex = 0;
    g_nr.preWidth = 0;
    g_nr.preHeight = 0;
    g_nr.preFormat = DXGI_FORMAT_UNKNOWN;
    g_nr.wroteTarget = false;
    g_nr.preOriginalWidth = 0;
    g_nr.preOriginalHeight = 0;
    g_nr.preOriginalFormat = DXGI_FORMAT_UNKNOWN;
    g_nr.preOriginalReady = false;
    g_nr.guideUpscaleWidth = 0;
    g_nr.guideUpscaleHeight = 0;
    g_nr.guideUpscaleDepthFailed = false;
    g_nr.guideUpscaleMotionFailed = false;

    g_nr.passScratchFailed = false;

    g_nr.reset = true;
}

bool Barrier(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* res, D3D12_RESOURCE_STATES from,
             D3D12_RESOURCE_STATES to);

// The meter's grid is R32_FLOAT, which makes a row exactly 64 * 4 = 256 bytes -- the alignment a
// texture-to-buffer copy demands, met without padding, so the readback is a flat array of floats.
constexpr unsigned int kMeterRowBytes = kDlssNrMeterGrid * sizeof(float);
constexpr unsigned int kMeterBytes = kMeterRowBytes * kDlssNrMeterGrid;

// Records the copy of this frame's grid into whichever readback buffer is furthest from being read.
// Same shape as the meter's copy, against the calibration surface and its own ring.
bool CopyCalibrationToReadback(ID3D12GraphicsCommandList* cmdList)
{
    const unsigned int slot = (unsigned int) (g_nr.calibFrames % 4);

    if (g_nr.calibReadback[slot] == nullptr || g_nr.calib == nullptr)
        return false;

    D3D12_TEXTURE_COPY_LOCATION srcLoc {};
    srcLoc.pResource = g_nr.calib;
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    srcLoc.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dst {};
    dst.pResource = g_nr.calibReadback[slot];
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = 0;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32_FLOAT;
    dst.PlacedFootprint.Footprint.Width = kDlssNrMeterGrid;
    dst.PlacedFootprint.Footprint.Height = kDlssNrMeterGrid;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = kMeterRowBytes;

    if (!Barrier(cmdList, g_nr.calib, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                 D3D12_RESOURCE_STATE_COPY_SOURCE))
        return false;
    cmdList->CopyTextureRegion(&dst, 0, 0, 0, &srcLoc, nullptr);
    if (!Barrier(cmdList, g_nr.calib, D3D12_RESOURCE_STATE_COPY_SOURCE,
                 D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
        return false;

    g_nr.calibFrames++;
    return true;
}

bool CopyMeterToReadback(ID3D12GraphicsCommandList* cmdList, ID3D12Device* device,
                         bool exposureBound)
{
    const unsigned int slot = (unsigned int) (g_nr.meterFrames % 4);

    if (g_nr.meterReadback[slot] == nullptr)
        return false;

    // Travels with the grid: read back three frames from now, alongside the tiles it describes.
    g_nr.meterExposureKind[slot] = exposureBound ? 1u : 0u;

    D3D12_TEXTURE_COPY_LOCATION src {};
    src.pResource = g_nr.meter;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dst {};
    dst.pResource = g_nr.meterReadback[slot];
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = 0;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32_FLOAT;
    dst.PlacedFootprint.Footprint.Width = kDlssNrMeterGrid;
    dst.PlacedFootprint.Footprint.Height = kDlssNrMeterGrid;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = kMeterRowBytes;

    if (!Barrier(cmdList, g_nr.meter, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                 D3D12_RESOURCE_STATE_COPY_SOURCE))
        return false;
    cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    if (!Barrier(cmdList, g_nr.meter, D3D12_RESOURCE_STATE_COPY_SOURCE,
                 D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
        return false;

    g_nr.meterFrames++;
    return true;
}

bool CopyAutoExposureToReadback(ID3D12GraphicsCommandList* cmdList, float preExposure)
{
    if (g_nr.autoExposure == nullptr)
        return false;

    const unsigned int slot = (unsigned int) (g_nr.meterFrames % 4);
    ID3D12Resource* buffer = g_nr.meterReadback[slot];
    if (buffer == nullptr)
        return false;

    g_nr.meterExposureKind[slot] = 2u;
    g_nr.meterExposurePreExposure[slot] =
        std::isfinite(preExposure) && preExposure > 1e-6f ? preExposure : 1.0f;

    D3D12_TEXTURE_COPY_LOCATION src {};
    src.pResource = g_nr.autoExposure;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION dst {};
    dst.pResource = buffer;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = 0;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32_FLOAT;
    dst.PlacedFootprint.Footprint.Width = 1;
    dst.PlacedFootprint.Footprint.Height = 1;
    dst.PlacedFootprint.Footprint.Depth = 1;
    // The readback allocation is kMeterBytes and the first row is all that is copied.
    dst.PlacedFootprint.Footprint.RowPitch = kMeterRowBytes;

    if (!Barrier(cmdList, g_nr.autoExposure, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                 D3D12_RESOURCE_STATE_COPY_SOURCE))
        return false;
    cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    if (!Barrier(cmdList, g_nr.autoExposure, D3D12_RESOURCE_STATE_COPY_SOURCE,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
        return false;

    g_nr.meterFrames++;
    g_nr.autoExposureFrames++;
    return true;
}

// Takes the game's exposure out of tile 0 of the grid recorded three frames ago.
//
// Only tile 0 is written now. The frame-statistics meter this served was removed: a divisor measured
// off a frame this pass writes is a feedback loop rather than a measurement. What is left is a
// courier -- the game's exposure is a 1x1 texture in a resource state this pass did not set and must
// not transition, so the shader reads it as an SRV and it rides home on a readback that exists.
// Reads the calibration grid written four frames ago and turns it into one number.
//
// A high percentile of tile peaks, not the maximum: the maximum is a sun or a specular hit and would
// normalise the whole picture into the dark. The 90th percentile is high enough to sit at the top of
// the real range and common enough that no single highlight decides it.
void ConsumeCalibrationReadback()
{
    if (g_nr.calibFrames < 4)
        return;

    const unsigned int slot = (unsigned int) (g_nr.calibFrames % 4);
    ID3D12Resource* buffer = g_nr.calibReadback[slot];

    if (buffer == nullptr)
        return;

    void* mapped = nullptr;
    D3D12_RANGE range { 0, kMeterBytes };

    if (FAILED(buffer->Map(0, &range, &mapped)) || mapped == nullptr)
        return;

    const float* src = (const float*) mapped;

    std::vector<float> tiles;
    tiles.reserve(kDlssNrMeterGrid * kDlssNrMeterGrid);

    for (unsigned int i = 0; i < kDlssNrMeterGrid * kDlssNrMeterGrid; ++i)
    {
        if (std::isfinite(src[i]) && src[i] > 1e-6f)
            tiles.push_back(src[i]);
    }

    D3D12_RANGE nothingWritten { 0, 0 };
    buffer->Unmap(0, &nothingWritten);

    if (tiles.size() < 16)
        return;

    const size_t nth = (size_t) ((float) (tiles.size() - 1) * 0.90f);
    std::nth_element(tiles.begin(), tiles.begin() + nth, tiles.end());

    // How much of the frame carries light, measured against its own brightest tile rather than an
    // absolute threshold -- the units here are the game's and there is no absolute scale.
    //
    // This is what separates "the buffer is scaled by 240" from "I am standing in a dark cave". A
    // percentile of tile peaks is a statement about scene content; it only describes the buffer when
    // enough of the picture is lit for the top of the range to actually appear in it.
    float brightest = 0.0f;

    for (float v : tiles)
        brightest = std::max(brightest, v);

    unsigned int lit = 0;

    for (float v : tiles)
    {
        if (v > brightest * 0.10f)
            ++lit;
    }

    const float litFraction = tiles.empty() ? 0.0f : (float) lit / (float) tiles.size();

    // A torn readback survives isfinite and would clamp to exactly the ceiling, which since the
    // ceiling became 2000 is a value the slider can hold -- so a garbage frame could be offered as a
    // real answer. Reject rather than clamp.
    if (!(tiles[nth] > 0.0f) || tiles[nth] >= 1999.0f)
        return;

    const float suggestion = std::clamp(tiles[nth], 0.25f, 1990.0f);

    g_nr.calibUsable = !g_nr.calibPassthrough && litFraction > 0.20f;
    g_nr.calibWhy = g_nr.calibPassthrough  ? "this game hands over a frame it already tone mapped, so there is nothing to normalise"
                    : litFraction <= 0.20f ? "too little of this scene is lit to say where the top of the range is"
                                           : "";

    g_nr.calibHistory[g_nr.calibCount % NrState::kCalibHistory] = suggestion;
    g_nr.calibCount++;
    g_nr.calibSuggestion = suggestion;

    // Confidence is the spread of recent answers, not their absolute size. A number that has held
    // still for a second is one worth taking; one that is swinging means the scene is changing under
    // the measurement, and no single value would serve anyway.
    const unsigned int have = std::min<unsigned int>(g_nr.calibCount, NrState::kCalibHistory);

    if (have >= 8)
    {
        float lo = g_nr.calibHistory[0];
        float hi = g_nr.calibHistory[0];

        for (unsigned int i = 0; i < have; ++i)
        {
            lo = std::min(lo, g_nr.calibHistory[i]);
            hi = std::max(hi, g_nr.calibHistory[i]);
        }

        // A spread of 1.0x is perfect agreement and 2x or worse is none.
        const float spread = hi / lo;
        g_nr.calibSteadiness = std::clamp(1.0f - (spread - 1.0f), 0.0f, 1.0f);
    }
}

void ConsumeMeterReadback()
{
    if (g_nr.meterFrames < 4)
        return;

    const unsigned int slot = (unsigned int) (g_nr.meterFrames % 4);
    ID3D12Resource* buffer = g_nr.meterReadback[slot];

    if (buffer == nullptr)
        return;

    void* mapped = nullptr;
    D3D12_RANGE range { 0, sizeof(float) };

    if (FAILED(buffer->Map(0, &range, &mapped)) || mapped == nullptr)
        return;

    const float* src = (const float*) mapped;

    // Only believed when the frame that wrote this grid actually had an exposure texture bound. With
    // nothing bound DispatchPass substitutes the source picture, and tile 0 is then a scene pixel
    // rather than an exposure -- believing it made the white point follow the top-left corner of the
    // screen, which in Cyberpunk moved by up to 272x between frames and flashed the whole picture.
    //
    // When it is not believed gameExposure keeps its last good value, or stays 0 and lets
    // ResolveWhitePoint fall back to the slider, which is what a game supplying none should get.
    if (g_nr.meterExposureKind[slot] == 1u && std::isfinite(src[0]) && src[0] > 0.0f)
        g_nr.gameExposure = src[0];
    else if (g_nr.meterExposureKind[slot] == 2u && std::isfinite(src[0]) && src[0] > 0.0f)
    {
        g_nr.autoExposureValue = src[0];
        g_nr.autoExposurePreExposure = g_nr.meterExposurePreExposure[slot];
    }

    D3D12_RANGE nothingWritten { 0, 0 };
    buffer->Unmap(0, &nothingWritten);
}

// Forget everything the meter knows, so nothing read before this moment can be believed after it.
//
// The exposure is written only inside the block that dispatches the meter, and that block does not
// run while the option is off. Nothing used to clear any of this when it stopped, so the reading
// simply froze: switching the option back on returned the value from whenever it was switched off,
// and ResolveWhitePoint took it as current because a held value is exactly what it expects to see.
// GTA V's exposure spans 0.127 to 0.511 in one session, so re-enabling in different light handed the
// encode a white point up to 4x wrong -- which trips the soft knee, scales the model's answer away
// and leaves its hue behind. That is the colour cast, and it looked random because it depends on the
// light at the moment of the PREVIOUS switch-off, which nothing on screen shows.
//
// The readback ring made it worse. `meterFrames` also only advances inside that block, so the four
// slots kept their contents and their valid flags across the gap, and the first frames after
// re-enabling consumed buffers written before it as though they had just arrived.
//
// Zero is not a fallback value here, it is the absence of one: ResolveWhitePoint's `> 1e-6f` guard
// fails and the manual slider is used, which is what a game supplying no exposure already gets.
void InvalidateExposureMeter()
{
    g_nr.gameExposure = 0.0f;
    g_nr.autoExposureValue = 0.0f;
    g_nr.autoExposurePreExposure = 1.0f;

    for (uint32_t& kind : g_nr.meterExposureKind)
        kind = 0u;

    // Re-arms the `< 4` guard in ConsumeMeterReadback, so nothing is read back until four frames
    // have genuinely been queued since this point.
    g_nr.meterFrames = 0;
}

struct ExposureTrimAnchorRuntime
{
    float exposure = 0.0f;
    float trim = 1.0f;
};

std::vector<ExposureTrimAnchorRuntime> ParseExposureTrimAnchorsRuntime(const std::string& text)
{
    std::vector<ExposureTrimAnchorRuntime> out;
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
            const float exposure = std::stof(token.substr(0, colon));
            const float trim = std::stof(token.substr(colon + 1));
            if (std::isfinite(exposure) && exposure > 1e-8f && std::isfinite(trim) && trim > 0.0f)
                out.push_back({ exposure, std::clamp(trim, 0.25f, 50.0f) });
        }
        catch (...)
        {
        }
    }

    std::sort(out.begin(), out.end(),
              [](const ExposureTrimAnchorRuntime& a, const ExposureTrimAnchorRuntime& b)
              { return a.exposure < b.exposure; });
    return out;
}

float ExposureTrimForRuntime(float exposure, float fallback,
                             const std::vector<ExposureTrimAnchorRuntime>& anchors, bool preview)
{
    fallback = std::clamp(fallback, 0.25f, 50.0f);
    if (preview || anchors.empty() || !(std::isfinite(exposure) && exposure > 1e-8f))
        return fallback;

    if (anchors.size() == 1)
        return anchors[0].trim;
    if (exposure <= anchors.front().exposure)
        return anchors.front().trim;
    if (exposure >= anchors.back().exposure)
        return anchors.back().trim;

    for (size_t i = 0; i + 1 < anchors.size(); ++i)
    {
        const auto& a = anchors[i];
        const auto& b = anchors[i + 1];
        if (exposure >= a.exposure && exposure <= b.exposure && b.exposure > a.exposure * 1.000001f)
        {
            const float t = (std::log(exposure) - std::log(a.exposure)) /
                            (std::log(b.exposure) - std::log(a.exposure));
            return std::clamp(std::exp(std::log(a.trim) + t * (std::log(b.trim) - std::log(a.trim))),
                              0.25f, 50.0f);
        }
    }

    return anchors.back().trim;
}

void FillAutoExposureTrimConstants(DlssNrConstants& params, const Config& cfg)
{
    params.ExposureTrim = std::clamp(cfg.DlssNrAutoExposureTrim.value_or_default(), 0.25f, 50.0f);
    params.ExposureTrimPreview = cfg.DlssNrAutoExposureTrimPreview.value_or_default() ? 1u : 0u;

    const auto anchors =
        ParseExposureTrimAnchorsRuntime(cfg.DlssNrAutoExposureTrimAnchors.value_or_default());
    params.ExposureTrimAnchorCount = (uint32_t) std::min<size_t>(anchors.size(), 8);
    float* pairs = &params.ExposureTrimAnchorExposure0;
    for (size_t i = 0; i < params.ExposureTrimAnchorCount; ++i)
    {
        pairs[i * 2 + 0] = anchors[i].exposure;
        pairs[i * 2 + 1] = anchors[i].trim;
    }
}

// Turns what the meter saw into the divisor the encode uses, or falls back to the slider.
//
// `cut` says the exposure may jump rather than drift, and it is the difference between this working
// and not. GTA V's character switch pulls the camera up through the sky: a linear HDR buffer's sky is
// tens of times brighter than the ground, the proxy clips to flat white, and the frame blows out until
// the camera comes back down. Easing across that at two percent a frame takes three and a half
// seconds, which is longer than the transition -- so a meter that only eases would lag through the
// whole thing and fix nothing.
//
// So a cut snaps and a drift eases. Walking out of a cave is a drift; a camera cut is not, and
// pretending otherwise to avoid pumping just moves the failure somewhere more visible.
float ResolveWhitePoint(const Config& cfg, bool isHdrBuffer, uint32_t source)
{
    const float slider = cfg.DlssNrWhitePointScale.value_or_default();

    // A frame the game already tone mapped is display-referred: white is at 1 by definition and there
    // is nothing to measure. The slider stays available as a manual exposure on that path.
    if (!isHdrBuffer)
        return slider;

    // The game's own exposure, where it supplies one.
    //
    // Exposure is the step that makes a cave and a field comparable: the renderer works in arbitrary
    // scene-referred units and multiplies by this before tone mapping, which is precisely why one
    // fixed paper white cannot serve both. FSR spells the relationship out -- frame / preExposure *
    // exposure -- so undoing it gives the divisor this pass wants, and paper white becomes a constant
    // on top rather than a value chasing the scene.
    //
    // Unlike anything measured off the frame this cannot be moved by what the pass writes, which is
    // what killed the statistical meter. It is the game's number, decided upstream.
    //
    // Held across the frames where the texture is absent -- GTA V dropped it three times in one
    // session -- because falling back to a default on those frames is a flicker, not a fallback.
    // The scan's anchor, where the game supplies no exposure of its own.
    //
    // Only ratios are used, so the units of the buffer never have to be known -- which is the whole
    // reason this is anchored rather than absolute. The anchor is the user's own white point at the
    // moment they pressed the button; everything after that is the scan moving it.
    //
    // Deliberately below the exposure texture in priority and mutually exclusive with it in the
    // menu. A game that hands over a real exposure has no business being driven by a buffer found by
    // its shape, and two sources fighting over one number is the class of bug worth making
    // unreachable rather than merely unlikely.
    if (source == 3)
    {
        // Multi-point: one or more calibration points the user placed, interpolated in log space by
        // the current scan value. One point is the original ratio law; more fit the buffer's actual
        // relationship so the white point holds across the whole range, not only near one anchor.
        const float w = DlssNr::ExposureScan::AnchoredWhitePoint(
            DlssNr::ExposureScan::BestValue(), cfg.DlssNrScanInverted.value_or_default(),
            cfg.DlssNrScanTrim.value_or_default());

        if (w > 0.0f)
            return w;
    }

    if (source == 1 && g_nr.gameExposure > 1e-6f)
    {
        // Its own setting, not the manual divisor. See Config: they are different quantities with
        // different units and different sensible ranges, and sharing one value meant adjusting the
        // trim destroyed the divisor somebody had found by hand.
        //
        // Still bounded at the point of use rather than only in the menu that draws it.
        //
        // Bounding it at the slider would have been cosmetic: someone who found 64 by hand on the
        // manual path and then switched the exposure source on keeps that 64 in their ini, and the
        // composition would go on reading it until they happened to touch the control. The picture
        // would be wrong for a reason the menu was no longer showing.
        //
        // Their value is left in the config untouched, so switching back to manual restores the
        // number they arrived at. It is only what this path consumes that is limited.
        const float baseWhitePoint = g_nr.gamePreExposure / g_nr.gameExposure;
        const auto anchors =
            ParseExposureTrimAnchorsRuntime(cfg.DlssNrGameExposureTrimAnchors.value_or_default());
        const float trim = ExposureTrimForRuntime(
            baseWhitePoint, cfg.DlssNrWhitePointTrim.value_or_default(), anchors,
            cfg.DlssNrGameExposureTrimPreview.value_or_default());
        return std::clamp(baseWhitePoint * trim, 0.01f, 4096.0f);
    }

    if (source == 2 && g_nr.autoExposureValue > 1e-6f)
    {
        const float baseWhitePoint = g_nr.autoExposurePreExposure / g_nr.autoExposureValue;
        const auto anchors =
            ParseExposureTrimAnchorsRuntime(cfg.DlssNrAutoExposureTrimAnchors.value_or_default());
        const float trim = ExposureTrimForRuntime(
            baseWhitePoint, cfg.DlssNrAutoExposureTrim.value_or_default(), anchors,
            cfg.DlssNrAutoExposureTrimPreview.value_or_default());
        return std::clamp(baseWhitePoint * trim, 0.01f, 4096.0f);
    }

    // Otherwise the slider, and only the slider.
    //
    // Measuring white from the frame was tried and removed. It could not be made to work because the
    // pass writes the frame it measures: in Enshrouded one session walked the divisor from 0.010 to
    // 97.910, and toggling NR at a fixed spot read 41.31 off and 0.46 on. Two attempts to damp it --
    // a relative lit threshold, then a rate limit with a cut snap -- both treated a coupled system as
    // a noisy one and neither held. A constant cannot do that, which is the whole argument for it,
    // and is what RenoDX has always done.
    return slider;
}

ID3D12Resource* CreateScratch(ID3D12Device* device, DXGI_FORMAT format, unsigned int width,
                              unsigned int height)
{
    if (device == nullptr || width == 0 || height == 0)
    {
        LOG_ERROR("DLSS-NR could not create a scratch texture: invalid device or dimensions");
        return nullptr;
    }

    D3D12_HEAP_PROPERTIES heap {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    // The model writes its result, so the destination has to be a UAV.
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    ID3D12Resource* res = nullptr;
    const HRESULT result = device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
        IID_PPV_ARGS(&res));
    if (FAILED(result) || res == nullptr)
    {
        LOG_ERROR("DLSS-NR scratch texture allocation failed: format {}, {}x{}, result {:X}",
                  (int) format, width, height, (unsigned int) result);
        return nullptr;
    }

    return res;
}

// Strategy B keeps a typed, output-sized guide between frames. The resource is created in UAV state;
// once it has been used, callers must transition it from NON_PIXEL_SHADER_RESOURCE back to UAV before
// writing it again. Returning whether it was newly created keeps that state transition explicit.
bool EnsureGuideUpscaleResource(ID3D12Device* device, ID3D12Resource*& resource, unsigned int width,
                               unsigned int height, DXGI_FORMAT format, bool& created)
{
    created = false;
    if (device == nullptr || width == 0 || height == 0)
        return false;

    if (resource != nullptr)
    {
        const auto desc = resource->GetDesc();
        if (desc.Width != width || desc.Height != height || desc.Format != format ||
            desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count != 1 ||
            desc.DepthOrArraySize != 1 || desc.MipLevels != 1)
        {
            ParkNrResource(resource);
        }
    }

    if (resource == nullptr)
    {
        resource = CreateScratch(device, format, width, height);
        if (resource == nullptr)
            return false;
        created = true;
    }

    return true;
}

bool IsValidResourceState(D3D12_RESOURCE_STATES state)
{
    constexpr UINT knownStates =
        static_cast<UINT>(D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_INDEX_BUFFER) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_RENDER_TARGET) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_UNORDERED_ACCESS) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_DEPTH_WRITE) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_DEPTH_READ) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_STREAM_OUT) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_COPY_DEST) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_COPY_SOURCE) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_RESOLVE_DEST) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_RESOLVE_SOURCE) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE);
    const UINT stateBits = static_cast<UINT>(state);

    if ((stateBits & ~knownStates) != 0)
        return false;

    constexpr UINT writeStates =
        static_cast<UINT>(D3D12_RESOURCE_STATE_RENDER_TARGET) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_UNORDERED_ACCESS) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_DEPTH_WRITE) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_STREAM_OUT) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_COPY_DEST) |
        static_cast<UINT>(D3D12_RESOURCE_STATE_RESOLVE_DEST);

    const UINT writes = stateBits & writeStates;
    if (writes != 0 && (writes & (writes - 1)) != 0)
        return false;

    if (writes != 0 && (stateBits & ~writeStates) != 0)
        return false;

    if ((stateBits & static_cast<UINT>(D3D12_RESOURCE_STATE_DEPTH_WRITE)) != 0 &&
        (stateBits & static_cast<UINT>(D3D12_RESOURCE_STATE_DEPTH_READ)) != 0)
        return false;

    return true;
}

D3D12_RESOURCE_STATES SanitizedConfiguredState(const char* name, bool configured, int32_t rawValue,
                                               D3D12_RESOURCE_STATES fallback)
{
    if (!configured)
        return fallback;

    const auto state = static_cast<D3D12_RESOURCE_STATES>(rawValue);
    if (IsValidResourceState(state))
        return state;

    LOG_WARN("DLSS-NR ignored invalid {} resource state {:X}; using {:X}", name,
             static_cast<unsigned int>(rawValue), static_cast<unsigned int>(fallback));
    return fallback;
}

// Unreal leaves the Color texture in RENDER_TARGET when it reaches an injected upscaler. The
// generic DLSS-NR path used to assume NON_PIXEL_SHADER_RESOURCE whenever ColorResourceBarrier was
// set to auto, which made the pre-SR copy seam record a transition with the wrong StateBefore.
// Keep explicit values authoritative, and mirror the barrier fallback used by the other DX12
// upscalers for Unreal games.
D3D12_RESOURCE_STATES ColorArrivalState(const Config& cfg)
{
    const auto& state = State::Instance();
    const bool unreal = state.NVNGX_Engine == NVSDK_NGX_ENGINE_TYPE_UNREAL ||
                        state.gameEngine == GameEngineType::Unreal ||
                        state.gameQuirks & GameQuirk::ForceUnrealEngine;
    const bool configured = cfg.ColorResourceBarrier.has_value();
    const auto fallback = unreal ? D3D12_RESOURCE_STATE_RENDER_TARGET
                                 : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const auto arrival = SanitizedConfiguredState(
        "Color", configured, configured ? cfg.ColorResourceBarrier.value() : 0, fallback);

    static bool announced = false;
    if (!announced)
    {
        announced = true;
        LOG_INFO("DLSS-NR Color arrival state: {:X} (configured={}, Unreal={}, fallback={:X})",
                 static_cast<unsigned int>(arrival), configured, unreal,
                 static_cast<unsigned int>(fallback));
    }

    return arrival;
}

bool Barrier(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* res, D3D12_RESOURCE_STATES from,
             D3D12_RESOURCE_STATES to)
{
    if (from == to)
        return true;

    if (cmdList == nullptr || res == nullptr)
    {
        LOG_ERROR("DLSS-NR ignored an invalid resource barrier: command list or resource is null");
        return false;
    }

    if (!IsValidResourceState(from) || !IsValidResourceState(to))
    {
        LOG_WARN("DLSS-NR ignored an invalid resource barrier state: {:X} -> {:X}",
                 (unsigned int) from, (unsigned int) to);
        return false;
    }

    D3D12_RESOURCE_BARRIER b {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    cmdList->ResourceBarrier(1, &b);
    return true;
}

// The surface the pre-SR result is handed to. It deliberately matches the game's full Color
// allocation, while the active rectangle is copied below. This lets native DLSS and both D3D12
// bridges consume the same edited image without requiring the game's Color resource to be UAV-capable.
ID3D12Resource* EnsurePreUpscaleSurface(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                                         ID3D12Resource* colour)
{
    if (device == nullptr || cmdList == nullptr || colour == nullptr)
        return nullptr;

    const D3D12_RESOURCE_DESC desc = colour->GetDesc();
    const unsigned int width = (unsigned int) desc.Width;
    const unsigned int height = desc.Height;

    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count != 1 ||
        desc.DepthOrArraySize != 1 || desc.MipLevels != 1 || width == 0 || height == 0)
        return nullptr;

    if (g_nr.preOut != nullptr && g_nr.preWidth == width && g_nr.preHeight == height &&
        g_nr.preFormat == desc.Format)
        return g_nr.preOut;

    ParkNrResource(g_nr.preOut);
    g_nr.preOut = CreateScratch(device, desc.Format, width, height);
    g_nr.preWidth = width;
    g_nr.preHeight = height;
    g_nr.preFormat = desc.Format;

    if (g_nr.preOut != nullptr)
    {
        // CreateScratch starts in UAV. The upscaler reads its Color input as a shader resource.
        if (!Barrier(cmdList, g_nr.preOut, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
        {
            LOG_ERROR("DLSS-NR could not transition the pre-SR result surface to readable state");
            ParkNrResource(g_nr.preOut);
            g_nr.preWidth = 0;
            g_nr.preHeight = 0;
            g_nr.preFormat = DXGI_FORMAT_UNKNOWN;
            return nullptr;
        }
        LOG_INFO("DLSS-NR pre-SR surface ready: {}x{} format {}", width, height, (int) desc.Format);
    }

    return g_nr.preOut;
}

ID3D12Resource* EnsurePreUpscaleOriginal(ID3D12Device* device, ID3D12Resource* colour)
{
    if (device == nullptr || colour == nullptr)
        return nullptr;

    const D3D12_RESOURCE_DESC desc = colour->GetDesc();
    const unsigned int width = (unsigned int) desc.Width;
    const unsigned int height = desc.Height;

    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count != 1 ||
        desc.DepthOrArraySize != 1 || desc.MipLevels != 1 || width == 0 || height == 0)
        return nullptr;

    if (g_nr.preOriginal != nullptr && g_nr.preOriginalWidth == width &&
        g_nr.preOriginalHeight == height && g_nr.preOriginalFormat == desc.Format)
        return g_nr.preOriginal;

    ParkNrResource(g_nr.preOriginal);
    g_nr.preOriginal = CreateScratch(device, desc.Format, width, height);
    g_nr.preOriginalWidth = width;
    g_nr.preOriginalHeight = height;
    g_nr.preOriginalFormat = desc.Format;
    g_nr.preOriginalReady = false;
    return g_nr.preOriginal;
}

// A typeless resource cannot be viewed, and NGX builds its own views with nothing to tell it which
// format to use. Depth is very often declared typeless, so the typed member of the same family is
// substituted; CopyResource accepts that as a destination for the typeless original.
DXGI_FORMAT TypedGuideFormat(DXGI_FORMAT f)
{
    switch (f)
    {
    case DXGI_FORMAT_R32_TYPELESS:
        return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R16_TYPELESS:
        return DXGI_FORMAT_R16_UNORM;
    case DXGI_FORMAT_R24G8_TYPELESS:
        return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32G8X24_TYPELESS:
        return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R32G32_TYPELESS:
        return DXGI_FORMAT_R32G32_FLOAT;
    case DXGI_FORMAT_R16G16_TYPELESS:
        return DXGI_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default:
        return f;
    }
}

// The game's depth resource may be R24/R32G8X24 and its motion resource may be R16G16. Those
// formats are valid SRV inputs, but the depth-plane formats in particular are not valid typed UAV
// outputs. Strategy B therefore writes into canonical single-/two-channel float surfaces instead of
// mirroring the source format. Feature support is checked before allocation so a driver cannot be
// handed an illegal UAV view and a recoverable strategy failure cannot become a device removal.
DXGI_FORMAT GuideUpscaleUavFormat(ID3D12Device* device, DXGI_FORMAT sourceFormat, bool motion,
                                  const char* guideName)
{
    if (device == nullptr)
        return DXGI_FORMAT_UNKNOWN;

    const DXGI_FORMAT outputFormat = motion ? DXGI_FORMAT_R32G32_FLOAT : DXGI_FORMAT_R32_FLOAT;
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support { outputFormat };
    const HRESULT result = device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support,
                                                       sizeof(support));
    if (FAILED(result) ||
        (support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) == 0)
    {
        static bool warnedDepth = false;
        static bool warnedMotion = false;
        bool& warned = motion ? warnedMotion : warnedDepth;
        if (!warned)
        {
            warned = true;
            LOG_WARN("DLSS-NR post-SR {} guide upscale requires typed UAV format {} but the device "
                     "does not support it (source format {}, CheckFeatureSupport {:X})",
                     guideName != nullptr ? guideName : (motion ? "motion" : "depth"),
                     static_cast<int>(outputFormat), static_cast<int>(sourceFormat),
                     static_cast<unsigned int>(result));
        }
        return DXGI_FORMAT_UNKNOWN;
    }

    return outputFormat;
}

bool IsTypeless(DXGI_FORMAT f) { return TypedGuideFormat(f) != f; }

// Creates a typed twin of a guide buffer, matching everything but the format.
ID3D12Resource* CreateGuideClone(ID3D12Device* device, ID3D12Resource* source)
{
    if (device == nullptr || source == nullptr)
        return nullptr;

    D3D12_RESOURCE_DESC desc = source->GetDesc();
    desc.Format = TypedGuideFormat(desc.Format);
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    D3D12_HEAP_PROPERTIES heap {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;

    ID3D12Resource* res = nullptr;
    const HRESULT result = device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
        IID_PPV_ARGS(&res));
    if (FAILED(result) || res == nullptr)
    {
        LOG_ERROR("DLSS-NR guide clone allocation failed: format {}, {}x{}, result {:X}",
                  (int) desc.Format, (unsigned long long) desc.Width, desc.Height,
                  (unsigned int) result);
        return nullptr;
    }

    return res;
}

// Hands back something the model can actually read: the guide itself when it is typed, or a typed copy
// of it when it is not. NGX requires its inputs in NON_PIXEL_SHADER_RESOURCE at evaluate time, which is
// a documented contract rather than a guess about any one game's frame graph, so that is the state
// transitioned away from and back to here.
// Freezing is a diagnostic, and it reuses this function because the clone it already keeps is
// exactly the thing a frozen guide is: a private copy the model reads instead of the live resource.
// Freezing is then not a new mechanism but the absence of one -- stop refreshing the copy.
//
// A frozen guide is valid data that is wrong for this frame, which is a far better probe than a
// constant would be. A constant is degenerate and a model may special-case it; stale depth is
// ordinary depth that simply disagrees with the picture, and anything reading it has to notice.
// Hands back something the model can actually read: the guide itself when it is typed, or a typed
// copy of it when it is not. NGX requires its inputs in NON_PIXEL_SHADER_RESOURCE at evaluate time,
// which is a documented contract rather than a guess about any one game's frame graph, so that is
// the state transitioned away from and back to here.
//
// arrival is the state the game actually left the guide in, from DepthResourceBarrier /
// MVResourceBarrier. Unset means the NGX contract holds and arrival is
// NON_PIXEL_SHADER_RESOURCE; using the configured state matters for vkd3d-proton, where a wrong old
// layout in the translated barrier is undefined rather than ignored.
ID3D12Resource* ReadableGuide(ID3D12Device* device, ID3D12GraphicsCommandList* cmdList,
                              ID3D12Resource* source, ID3D12Resource** clone,
                              D3D12_RESOURCE_STATES arrival)
{
    if (source == nullptr || !IsTypeless(source->GetDesc().Format))
        return source;

    // A dynamic-resolution game reallocates its depth and motion vectors as the render size moves, so
    // the clone made for the old size no longer matches -- and CopyResource demands identical
    // dimensions. Copying a 1970x1108 source into a 984x554 clone is undefined and removes the device,
    // which is the DRS crash. Rebuild the clone whenever the source's shape has changed under it.
    if (*clone != nullptr)
    {
        const D3D12_RESOURCE_DESC have = (*clone)->GetDesc();
        const D3D12_RESOURCE_DESC want = source->GetDesc();

        if (have.Width != want.Width || have.Height != want.Height ||
            have.Format != TypedGuideFormat(want.Format))
        {
            // Retired, not released: the previous copy may still be in flight on the game's queue.
            ParkNrResource(*clone);
        }
    }

    if (*clone == nullptr)
    {
        *clone = CreateGuideClone(device, source);

        if (*clone == nullptr)
            return nullptr;

        LOG_DEBUG("DLSS-NR cloned a typeless guide as format {}",
                  (int) TypedGuideFormat(source->GetDesc().Format));
    }

    if (!Barrier(cmdList, source, arrival, D3D12_RESOURCE_STATE_COPY_SOURCE))
        return nullptr;
    cmdList->CopyResource(*clone, source);
    if (!Barrier(cmdList, source, D3D12_RESOURCE_STATE_COPY_SOURCE, arrival) ||
        !Barrier(cmdList, *clone, D3D12_RESOURCE_STATE_COPY_DEST,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
        return nullptr;
    return *clone;
}

// The upscaler's own names differ between super resolution and ray reconstruction, and only one set is
// present on any given block.
// Whether a surface can physically hold linear HDR.
//
// Only a float format can: linear light is open-ended and runs far past 1.0, which a normalised
// integer surface cannot represent. An 8-bit UNORM frame is finished, display-referred output, and
// so is a 10-bit one -- HDR10 is PQ-encoded, which is display-referred too.
//
// The game's IsHDR flag is a statement of intent that is not always true, and believing it over a
// format that cannot hold linear light means encoding an already-encoded frame a second time.
bool FormatCanHoldLinearHdr(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
    case DXGI_FORMAT_R32G32B32_FLOAT:
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return true;
    default:
        return false;
    }
}

ID3D12Resource* GetResource(NVSDK_NGX_Parameter* params, const char* a, const char* b)
{
    ID3D12Resource* res = nullptr;

    if (params->Get(a, &res) == NVSDK_NGX_Result_Success && res != nullptr)
        return res;

    res = nullptr;

    if (params->Get(b, &res) == NVSDK_NGX_Result_Success && res != nullptr)
        return res;

    // The same key again, as a plain pointer.
    //
    // NVSDK_NGX_Parameter has a typed setter per resource kind and an untyped one, and on a real NGX
    // parameter block those are separate slots: what goes in through Set(name, void*) does not come
    // back out of Get(name, ID3D12Resource**). A game running its own D3D12 upscaler sets these
    // typed, so the typed read above is enough and always was.
    //
    // Both of OptiScaler's bridges write them untyped. IFeature_Dx11wDx12 and IFeature_VkwDx12 turn
    // the game's D3D11 textures or Vulkan images into D3D12 resources and hand them over with
    // Set(name, (void*) resource) -- so the typed read came back null a few lines after the resource
    // had been written, and the pass quietly did nothing. That is the whole reason this never ran in
    // a DirectX 11 or Vulkan game.
    void* untyped = nullptr;

    if (params->Get(a, &untyped) == NVSDK_NGX_Result_Success && untyped != nullptr)
        return static_cast<ID3D12Resource*>(untyped);

    untyped = nullptr;

    if (params->Get(b, &untyped) == NVSDK_NGX_Result_Success && untyped != nullptr)
        return static_cast<ID3D12Resource*>(untyped);

    return nullptr;
}

// A change has to hold still before it is acted on: a slider being dragged reports a new value every
// frame, and each one would otherwise mean a new model.
constexpr unsigned long long kSettleFrames = 30;

// The extras the official integration sets: global tone (read at create) and the interface inputs.
// Written before every create and evaluate, nulls included, so nothing stale ever sits in the block.
void SetExtras(const Config& cfg, ID3D12Resource* ui, ID3D12Resource* backbuffer, unsigned int uiWidth,
               unsigned int uiHeight, unsigned int bbWidth, unsigned int bbHeight)
{
    if (g_nr.setExtras == nullptr || g_nr.capabilityParams == nullptr)
        return;

    // Global tone is written at the model's own default: the control that exposed it changed nothing
    // that could be seen, and the block persists, so a value still has to be put there.
    g_nr.setExtras(g_nr.capabilityParams, 1.0f, ui, ui, backbuffer,
                   uiWidth, uiHeight, bbWidth, bbHeight);
}

unsigned int PassPreset(const Config& cfg, unsigned int pass)
{
    const unsigned int source = DlssNr::PassSourceIndex(cfg, pass);
    const unsigned int base = std::min(cfg.DlssNrPreset.value_or_default(), 3u);

    if (source == 1 && cfg.DlssNrPass2Preset.has_value())
        return std::min(cfg.DlssNrPass2Preset.value(), 3u);

    if (source == 2 && cfg.DlssNrPass3Preset.has_value())
        return std::min(cfg.DlssNrPass3Preset.value(), 3u);

    return base;
}

unsigned int PassStyle(const Config& cfg, unsigned int pass)
{
    const unsigned int source = DlssNr::PassSourceIndex(cfg, pass);
    const unsigned int base = std::min(cfg.DlssNrStyle.value_or_default(), 2u);

    if (source == 1 && cfg.DlssNrPass2Style.has_value())
        return std::min(cfg.DlssNrPass2Style.value(), 2u);

    if (source == 2 && cfg.DlssNrPass3Style.has_value())
        return std::min(cfg.DlssNrPass3Style.value(), 2u);

    return base;
}

NrPassTuning PassTuning(const Config& cfg, unsigned int pass)
{
    const unsigned int source = DlssNr::PassSourceIndex(cfg, pass);
    NrPassTuning result { cfg.DlssNrIntensity.value_or_default(),
                          cfg.DlssNrLocalStructure.value_or_default(),
                          source == 0 ? cfg.DlssNrLocalTone.value_or_default() : 0.0f,
                          cfg.DlssNrSkinStructure.value_or_default(),
                          cfg.DlssNrAutoMask.value_or_default() };
    if (source == 1)
    {
        if (cfg.DlssNrPass2Intensity.has_value())
            result.intensity = cfg.DlssNrPass2Intensity.value();
        if (cfg.DlssNrPass2LocalStructure.has_value())
            result.structure = cfg.DlssNrPass2LocalStructure.value();
        if (cfg.DlssNrPass2LocalTone.has_value())
            result.tone = cfg.DlssNrPass2LocalTone.value();
        if (cfg.DlssNrPass2SkinStructure.has_value())
            result.skin = cfg.DlssNrPass2SkinStructure.value();
        if (cfg.DlssNrPass2AutoMask.has_value())
            result.autoMask = cfg.DlssNrPass2AutoMask.value();
    }
    if (source == 2)
    {
        if (cfg.DlssNrPass3Intensity.has_value())
            result.intensity = cfg.DlssNrPass3Intensity.value();
        if (cfg.DlssNrPass3LocalStructure.has_value())
            result.structure = cfg.DlssNrPass3LocalStructure.value();
        if (cfg.DlssNrPass3LocalTone.has_value())
            result.tone = cfg.DlssNrPass3LocalTone.value();
        if (cfg.DlssNrPass3SkinStructure.has_value())
            result.skin = cfg.DlssNrPass3SkinStructure.value();
        if (cfg.DlssNrPass3AutoMask.has_value())
            result.autoMask = cfg.DlssNrPass3AutoMask.value();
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

bool TuningMatchesFeature(const Config& cfg, unsigned int passOffset, unsigned int requestedPasses)
{
    for (unsigned int localPass = 0; localPass < requestedPasses; ++localPass)
    {
        const unsigned int pass = passOffset + localPass;
        // A profile cannot be stale until its feature exists. This lets a user prepare pass 2 or 3
        // while running fewer layers without needlessly rebuilding pass 1.
        if (pass > 0 && g_nr.passFeature[pass] == nullptr)
            continue;

        if (g_nr.builtPassTuning[pass] != PassTuning(cfg, pass) ||
            g_nr.builtPreset[pass] != PassPreset(cfg, pass) ||
            g_nr.builtStyle[pass] != PassStyle(cfg, pass))
            return false;
    }

    return true;
}

void RecordBuiltPrimaryTuning(const Config& cfg)
{
    g_nr.builtPassTuning[0] = PassTuning(cfg, 0);
    g_nr.builtPreset[0] = PassPreset(cfg, 0);
    g_nr.builtIntensity = cfg.DlssNrIntensity.value_or_default();
    g_nr.builtStyle[0] = PassStyle(cfg, 0);
    g_nr.builtLocalStructure = cfg.DlssNrLocalStructure.value_or_default();
    g_nr.builtLocalTone = cfg.DlssNrLocalTone.value_or_default();
    g_nr.builtSkinStructure = cfg.DlssNrSkinStructure.value_or_default();
    g_nr.builtAutoMask = cfg.DlssNrAutoMask.value_or_default();
}

// Guards the module's state. Every caller is now on the game's render thread, so this is no longer
// holding two threads apart -- but the D3D11-on-D3D12 bridge enters from its own call site, and the
// cost is a CPU-side lock on a path that already records command lists.
std::recursive_mutex g_nrMutex;

// Runs the pass inside the same state envelope every other OptiScaler compute pass runs in.
//
// The upscaler's own evaluate is wrapped like this by TryEvaluateOptiFeature: root-signature tracking
// off so the hooks do not record the pass's binds as the game's, heap capture skipped, and RestoreRoot
// afterwards to put the game's compute state back. Neural Rendering ran outside that envelope -- after
// the upscaler had already restored and re-armed -- so it left its own root signature and descriptor
// heaps bound and captured. On an ordinary engine the game rebinds and never notices. On a bindless
// engine (007 First Light, Monster Hunter Wilds, and the rest of the RestoreComputeSig* quirks) the
// game resumes off the pass's bindings and the device is removed.
//
// As RAII so every early return from the pass is covered. RestoreRoot is gated internally on the
// RestoreComputeSignature / RestoreGraphicSignature config, so this is a no-op on games that do not
// ask for it and only acts where it is needed.
struct ScopedNrStateEnvelope
{
    ID3D12GraphicsCommandList* cmd;
    ScopedSkipHeapCapture skipHeap;

    explicit ScopedNrStateEnvelope(ID3D12GraphicsCommandList* c) : cmd(c)
    {
        D3D12Hooks::SetRootSignatureTracking(false);
    }

    ~ScopedNrStateEnvelope()
    {
        D3D12Hooks::RestoreRoot(cmd);
        D3D12Hooks::SetRootSignatureTracking(true);
    }
};

// Every way out of the pass before it does anything is silent on purpose -- an evaluate that carries
// no depth is normal and would otherwise print every frame forever. That silence is fine until the
// pass does nothing at all and the log has no opinion about why.
//
// So each distinct reason is reported once. Once, not once per frame.
void ReportSkipOnce(const char* reason)
{
    // The same literal arrives every frame while a skip persists (most often "it is switched off").
    // Compare the pointer first so the steady state costs no string construction or set lookup.
    static const char* lastReason = nullptr;

    if (reason == lastReason)
        return;

    lastReason = reason;

    static std::set<std::string> seen;

    if (seen.insert(reason).second)
        LOG_INFO("DLSS-NR did not run: {}", reason);
}

// A guide-strategy skip repeats every frame for as long as the strategy and the resource sizes stay
// the same. Its warning carries the sizes, so it is worth printing again when they change -- and only
// then; an unconditional warning here wrote one log line per frame for the whole session.
bool GuideSkipChanged(unsigned int kind, uint64_t depthWidth, uint64_t depthHeight, uint64_t motionWidth,
                      uint64_t motionHeight, uint64_t targetWidth, uint64_t targetHeight)
{
    static bool valid = false;
    static unsigned int lastKind = 0;
    static uint64_t last[6] = {};
    const uint64_t now[6] = { depthWidth, depthHeight, motionWidth, motionHeight, targetWidth, targetHeight };

    if (valid && lastKind == kind && std::memcmp(last, now, sizeof(now)) == 0)
        return false;

    valid = true;
    lastKind = kind;
    std::memcpy(last, now, sizeof(now));
    return true;
}

// The composition pass currently edits Color in place because that is also the safe fallback for
// callers that do not have a substitution seam. Before SR, however, y4's implementation gives the
// upscaler an owned surface and restores the game's parameter resource immediately. Do the bridge
// here after the existing, heavily guarded composition path has completed: the model result is copied
// into the private surface and the untouched encode copy restores the active Color rectangle.
bool StagePreUpscaleResult(ID3D12GraphicsCommandList* cmdList, NVSDK_NGX_Parameter* params)
{
    if (!g_nr.wroteTarget || cmdList == nullptr || params == nullptr)
        return false;

    const auto discardOriginal = [&]() -> bool
    {
        if (!g_nr.preOriginalReady || g_nr.preOriginal == nullptr)
            return true;

        if (Barrier(cmdList, g_nr.preOriginal, D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
        {
            g_nr.preOriginalReady = false;
            return true;
        }

        // The state is no longer trustworthy. Retire the scratch resource instead of carrying a
        // COPY_SOURCE resource into the next frame and later pretending it is UAV.
        ParkNrResource(g_nr.preOriginal);
        g_nr.preOriginalWidth = 0;
        g_nr.preOriginalHeight = 0;
        g_nr.preOriginalFormat = DXGI_FORMAT_UNKNOWN;
        g_nr.preOriginalReady = false;
        return false;
    };

    if (g_nr.preOriginal == nullptr || !g_nr.preOriginalReady)
        return false;

    ID3D12Resource* colour = GetResource(params, NVSDK_NGX_Parameter_Color, "DLSSD.Color");
    if (colour == nullptr)
    {
        ReportSkipOnce("the pre-SR result could not find the Color resource to stage");
        discardOriginal();
        return false;
    }

    unsigned int renderWidth = 0;
    unsigned int renderHeight = 0;
    unsigned int colorBaseX = 0;
    unsigned int colorBaseY = 0;
    params->Get(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, &renderWidth);
    params->Get(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, &renderHeight);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_Color_Subrect_Base_X, &colorBaseX);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_Color_Subrect_Base_Y, &colorBaseY);

    const auto active = DlssNr::PreSrColorExtent(colour->GetDesc(), renderWidth, renderHeight,
                                                 colorBaseX, colorBaseY);
    const auto colourDesc = colour->GetDesc();
    const auto originalDesc = g_nr.preOriginal->GetDesc();
    if (!active || originalDesc.Width != colourDesc.Width || originalDesc.Height != colourDesc.Height ||
        originalDesc.Format != colourDesc.Format)
    {
        ReportSkipOnce("the pre-SR result and the original Color rectangle do not match");
        discardOriginal();
        return false;
    }

    ID3D12Device* device = nullptr;
    if (FAILED(colour->GetDevice(IID_PPV_ARGS(&device))) || device == nullptr)
    {
        ReportSkipOnce("the pre-SR Color texture belongs to no D3D12 device");
        discardOriginal();
        return false;
    }

    ID3D12Resource* preOut = EnsurePreUpscaleSurface(device, cmdList, colour);
    device->Release();

    if (preOut == nullptr)
    {
        ReportSkipOnce("the pre-SR result surface could not be created");
        discardOriginal();
        return false;
    }

    const Config& cfg = *Config::Instance();
    const D3D12_RESOURCE_STATES colourArrival = ColorArrivalState(cfg);

    D3D12_RESOURCE_STATES colourState = colourArrival;
    D3D12_RESOURCE_STATES preOutState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const auto restoreStageStates = [&]() -> bool
    {
        bool ok = true;
        if (preOutState != D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE && preOut != nullptr)
        {
            if (Barrier(cmdList, preOut, preOutState,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                preOutState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            else
                ok = false;
        }
        if (colourState != colourArrival)
        {
            if (Barrier(cmdList, colour, colourState, colourArrival))
                colourState = colourArrival;
            else
                ok = false;
        }
        if (!discardOriginal())
            ok = false;

        if (!ok && preOut != nullptr && preOutState != D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)
        {
            // A private staging surface can be retired when its state cannot be repaired. This is
            // preferable to reusing it next frame with a guessed state.
            ParkNrResource(g_nr.preOut);
            g_nr.preWidth = 0;
            g_nr.preHeight = 0;
            g_nr.preFormat = DXGI_FORMAT_UNKNOWN;
        }
        return ok;
    };

    // EvaluateInternal restores Color to this state and leaves hdrCopy in UAV. preOut rests in NPSR
    // between frames, which is exactly the state the native and bridge upscalers expect for Color.
    if (!Barrier(cmdList, colour, colourState, D3D12_RESOURCE_STATE_COPY_SOURCE))
    {
        restoreStageStates();
        return false;
    }
    colourState = D3D12_RESOURCE_STATE_COPY_SOURCE;
    if (!Barrier(cmdList, preOut, preOutState, D3D12_RESOURCE_STATE_COPY_DEST))
    {
        restoreStageStates();
        return false;
    }
    preOutState = D3D12_RESOURCE_STATE_COPY_DEST;
    DlssNr::CopyActiveColor(cmdList, preOut, colour, *active);
    if (!Barrier(cmdList, preOut, preOutState, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
    {
        restoreStageStates();
        return false;
    }
    preOutState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    if (!Barrier(cmdList, colour, colourState, D3D12_RESOURCE_STATE_COPY_DEST))
    {
        restoreStageStates();
        return false;
    }
    colourState = D3D12_RESOURCE_STATE_COPY_DEST;

    // Restore only the active rectangle. A dynamic-resolution Color allocation may contain stale
    // padding, and CopyResource would either reject the size or overwrite data the game did not render.
    DlssNr::CopyActiveColor(cmdList, colour, g_nr.preOriginal, *active);
    if (!Barrier(cmdList, colour, colourState, colourArrival))
    {
        restoreStageStates();
        return false;
    }
    colourState = colourArrival;
    if (!discardOriginal())
    {
        restoreStageStates();
        return false;
    }
    g_nr.preOriginalReady = false;

    static bool announced = false;
    if (!announced)
    {
        announced = true;
        LOG_INFO("DLSS-NR before SR: result staged into a private Color surface; original Color restored");
    }

    return true;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// The pass itself. Everything above is what it is made of; everything below is the shape the rest
// of OptiScaler sees.
// ---------------------------------------------------------------------------------------------

DlssNr_Dx12::DlssNr_Dx12(std::string InName, ID3D12Device* InDevice)
    : Shader_Dx12(InName, InDevice)
{
    if (InDevice == nullptr)
    {
        LOG_ERROR("InDevice is nullptr!");
        return;
    }

    LOG_DEBUG("{0} start!", _name);

    // Five inputs, two outputs, one constant buffer, and a clamped linear sampler.
    //
    // The sampler exists because the model may be run below full resolution, in which case its answer
    // has to be read back at a different size from the frame it is being transferred onto.
    D3D12_STATIC_SAMPLER_DESC sampler {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    if (!SetupRootSignature(InDevice, kSrvCount, kUavCount, 1, 0, 0, 1, &sampler))
    {
        LOG_ERROR("[{0}] Failed to setup root signature", _name);
        return;
    }

    const UINT constantBufferSize = (static_cast<UINT>(sizeof(DlssNrConstants)) + 255u) & ~255u;
    D3D12_RESOURCE_DESC desc = CD3DX12_RESOURCE_DESC::Buffer(constantBufferSize);
    auto heapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);

    for (uint32_t i = 0; i < DLSSNR_NUM_OF_HEAPS; ++i)
    {
        auto result = InDevice->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                        IID_PPV_ARGS(&_constantBuffers[i]));

        if (result != S_OK)
        {
            LOG_ERROR("[{0}] CreateCommittedResource error {1:x}", _name, (unsigned int) result);
            return;
        }
    }

    // Precompiled, with no source fallback. The shader used to be compiled at runtime from a string,
    // which would have meant no shader at all for anyone leaving UsePrecompiledShaders at its
    // default.
    if (!CreateComputePipeline(InDevice, &_pipelineState, DlssNr_cso, sizeof(DlssNr_cso), nullptr))
    {
        LOG_ERROR("[{0}] Failed to create the compute pipeline", _name);
        return;
    }

    // Second PSO for the ResidualAcrossRR v2 accumulator (its own blob, same root signature).
    // A failure here is not fatal to the class -- only that experimental mode goes unavailable.
    if (!CreateComputePipeline(InDevice, &_residualPipelineState, dlssnr_residual_cso,
                               sizeof(dlssnr_residual_cso), nullptr))
    {
        _residualPipelineState = nullptr;
        LOG_WARN("[{0}] ResidualAcrossRR compute pipeline unavailable", _name);
    }

    if (!CreateComputePipeline(InDevice, &_guideDepthPipelineState, dlssnr_guide_depth_cso,
                               sizeof(dlssnr_guide_depth_cso), nullptr))
    {
        _guideDepthPipelineState = nullptr;
        LOG_WARN("[{0}] post-SR depth guide upscale pipeline unavailable", _name);
    }

    if (!CreateComputePipeline(InDevice, &_guideMotionPipelineState, dlssnr_guide_motion_cso,
                               sizeof(dlssnr_guide_motion_cso), nullptr))
    {
        _guideMotionPipelineState = nullptr;
        LOG_WARN("[{0}] post-SR motion guide upscale pipeline unavailable", _name);
    }

    _init = InitHeaps(InDevice, _frameHeaps, DLSSNR_NUM_OF_HEAPS);
}

bool DlssNr_Dx12::AcquireDescriptorSlot(ID3D12CommandList* producer, uint32_t& slot)
{
    slot = 0;
    if (!_init || _device == nullptr || producer == nullptr)
        return false;

    // Streamline can wrap command lists. Submission/reset hooks see the real object, so store the
    // same identity here rather than leaving a recording permanently pinned to the proxy pointer.
    const auto producerIdentity = DlssNrCommandListIdentity(producer);

    for (uint32_t offset = 0; offset < DLSSNR_NUM_OF_HEAPS; ++offset)
    {
        const uint32_t candidate = (_heapIndex + offset) % DLSSNR_NUM_OF_HEAPS;
        auto& state = _descriptorSlots[candidate];

        if (state.recorded && state.submitted)
        {
            const UINT64 completed = state.fence != nullptr ? state.fence->GetCompletedValue() : 0;
            if (!state.quarantined && state.fence != nullptr && state.pendingSignalValue != 0 &&
                completed != UINT64_MAX && completed >= state.pendingSignalValue)
            {
                state.producer = nullptr;
                state.producerReference.Reset();
                state.pendingSignalValue = 0;
                state.recorded = false;
                state.submitted = false;
                state.quarantined = false;
            }
        }

        // A recorded-but-not-submitted slot belongs to a command list that may still be reset or
        // submitted by the game. It is not safe to overwrite it just because it is old on the CPU.
        if (state.recorded)
            continue;

        if (state.fence == nullptr &&
            FAILED(_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&state.fence))))
        {
            LOG_ERROR("[{0}] Could not create a fence for DLSS-NR descriptor slot {1}", _name, candidate);
            continue;
        }

        state.producerReference = producer;
        state.producer = producerIdentity;
        state.pendingSignalValue = 0;
        state.recorded = true;
        state.submitted = false;
        state.quarantined = false;
        slot = candidate;
        _heapIndex = (candidate + 1) % DLSSNR_NUM_OF_HEAPS;
        return true;
    }

    ++_descriptorStarved;
    if (_descriptorStarved == 1 || (_descriptorStarved & (_descriptorStarved - 1)) == 0)
        LOG_WARN("[{0}] DLSS-NR descriptor ring is still in use; skipping this pass ({1} times)",
                 _name, _descriptorStarved);
    return false;
}

void DlssNr_Dx12::ReleaseDescriptorSlot(uint32_t slot)
{
    if (slot >= DLSSNR_NUM_OF_HEAPS)
        return;

    auto& state = _descriptorSlots[slot];
    if (!state.recorded || state.submitted)
        return;

    state.producer = nullptr;
    state.producerReference.Reset();
    state.pendingSignalValue = 0;
    state.recorded = false;
    state.quarantined = false;
}

void DlssNr_Dx12::DescriptorSlotsSubmitted(ID3D12CommandQueue* queue, UINT count,
                                           ID3D12CommandList* const* lists)
{
    if (queue == nullptr || count == 0 || lists == nullptr)
        return;

    for (auto& state : _descriptorSlots)
    {
        if (!state.recorded || state.submitted || state.producer == nullptr)
            continue;

        bool found = false;
        for (UINT i = 0; i < count; ++i)
        {
            if (DlssNrCommandListsMatch(lists[i], state.producer))
            {
                found = true;
                break;
            }
        }

        if (!found)
            continue;

        // The ExecuteCommandLists hook calls this after the command list was accepted by the queue.
        // A failed signal is deliberately quarantined: reusing the descriptors or upload constants
        // would be worse than losing this one pass, and could reproduce the device hang.
        state.submitted = true;
        if (state.fence == nullptr)
        {
            state.quarantined = true;
            LOG_ERROR("[{0}] DLSS-NR descriptor slot has no retirement fence; quarantining slot",
                      _name);
            continue;
        }

        const UINT64 signalValue = ++state.nextSignalValue;
        state.pendingSignalValue = signalValue;
        if (FAILED(queue->Signal(state.fence.Get(), signalValue)))
        {
            state.quarantined = true;
            LOG_ERROR("[{0}] DLSS-NR descriptor slot fence signal failed; quarantining slot",
                      _name);
        }
    }
}

void DlssNr_Dx12::DescriptorSlotsReset(ID3D12CommandList* commandList)
{
    if (commandList == nullptr)
        return;

    for (auto& state : _descriptorSlots)
    {
        if (!state.recorded || state.submitted || !DlssNrCommandListsMatch(commandList, state.producer))
            continue;

        state.producer = nullptr;
        state.producerReference.Reset();
        state.pendingSignalValue = 0;
        state.recorded = false;
        state.quarantined = false;
    }
}

bool DlssNr_Dx12::DispatchPass(ID3D12GraphicsCommandList* InCmdList, const DlssNrConstants& InConstants,
                                  ID3D12Resource* InSource, ID3D12Resource* InModel,
                                  ID3D12Resource* InOriginal, ID3D12Resource* InMotion,
                                  ID3D12Resource* InPrevEdit, ID3D12Resource* OutTarget,
                                  ID3D12Resource* OutKeep)
{
    if (!_init || InCmdList == nullptr || _device == nullptr || InSource == nullptr || OutTarget == nullptr)
        return false;

    uint32_t slot = 0;
    if (!AcquireDescriptorSlot(InCmdList, slot))
        return false;

    FrameDescriptorHeap& currentHeap = _frameHeaps[slot];
    if (!currentHeap.IsValid() || currentHeap.GetHeapCSU() == nullptr || _rootSignature == nullptr ||
        _pipelineState == nullptr)
    {
        LOG_ERROR("[{0}] DLSS-NR descriptor heap or pipeline is unavailable", _name);
        ReleaseDescriptorSlot(slot);
        return false;
    }

    // Every slot in the table gets a view, whether the mode reads it or not. An unbound descriptor is
    // not an empty read; it is a read from nothing, and the source stands in wherever a mode has
    // nothing of its own to put there.
    ID3D12Resource* const srvs[kSrvCount] = {
        InSource,
        InModel != nullptr ? InModel : InSource,
        InOriginal != nullptr ? InOriginal : InSource,
        InMotion != nullptr ? InMotion : InSource,
        InPrevEdit != nullptr ? InPrevEdit : InSource,
    };

    for (uint32_t i = 0; i < kSrvCount; ++i)
    {
        if (!CreateShaderResourceView(_device, srvs[i], currentHeap.GetSrvCPU(i)))
        {
            LOG_ERROR("[{0}] Failed to create DLSS-NR SRV {1}", _name, i);
            ReleaseDescriptorSlot(slot);
            return false;
        }
    }

    ID3D12Resource* const uavs[kUavCount] = {
        OutTarget,
        OutKeep != nullptr ? OutKeep : OutTarget,
    };

    for (uint32_t i = 0; i < kUavCount; ++i)
    {
        if (!CreateUnorderedAccessView(_device, uavs[i], currentHeap.GetUavCPU(i), 0))
        {
            LOG_ERROR("[{0}] Failed to create DLSS-NR UAV {1}", _name, i);
            ReleaseDescriptorSlot(slot);
            return false;
        }
    }

    if (!CreateConstantsBuffer(_device, _constantBuffers[slot], InConstants, currentHeap.GetCbvCPU(0)))
    {
        LOG_ERROR("[{0}] Failed to create a constants buffer", _name);
        ReleaseDescriptorSlot(slot);
        return false;
    }

    ID3D12DescriptorHeap* heaps[] = { currentHeap.GetHeapCSU() };
    InCmdList->SetDescriptorHeaps(_countof(heaps), heaps);
    InCmdList->SetComputeRootSignature(_rootSignature);
    InCmdList->SetPipelineState(_pipelineState);
    InCmdList->SetComputeRootDescriptorTable(0, currentHeap.GetTableGPUStart());

    // Sized from the constants rather than from a resource, because the pass that shrinks the proxy
    // writes fewer pixels than its source has.
    const UINT dispatchWidth = (InConstants.Width + _numThreadsX - 1) / _numThreadsX;
    const UINT dispatchHeight = (InConstants.Height + _numThreadsY - 1) / _numThreadsY;
    if (dispatchWidth == 0 || dispatchHeight == 0)
    {
        ReleaseDescriptorSlot(slot);
        return false;
    }
    InCmdList->Dispatch(dispatchWidth, dispatchHeight, 1);

    return true;
}

bool DlssNr_Dx12::DispatchGuidePass(ID3D12GraphicsCommandList* InCmdList,
                                    const DlssNrGuideUpscaleConstants& InConstants,
                                    ID3D12Resource* InSource, ID3D12Resource* OutTarget,
                                    ID3D12PipelineState* pipeline)
{
    if (!_init || InCmdList == nullptr || _device == nullptr || InSource == nullptr ||
        OutTarget == nullptr || pipeline == nullptr)
        return false;

    uint32_t slot = 0;
    if (!AcquireDescriptorSlot(InCmdList, slot))
        return false;

    FrameDescriptorHeap& currentHeap = _frameHeaps[slot];
    if (!currentHeap.IsValid() || currentHeap.GetHeapCSU() == nullptr || _rootSignature == nullptr)
    {
        LOG_ERROR("[{0}] DLSS-NR guide upscale descriptor heap or root signature is unavailable", _name);
        ReleaseDescriptorSlot(slot);
        return false;
    }

    // Keep the descriptor table fully populated. The guide shaders consume t0/u0; the remaining
    // entries are harmless stand-ins because the shared root signature has the composition shape.
    ID3D12Resource* const srvs[kSrvCount] = { InSource, InSource, InSource, InSource, InSource };
    for (uint32_t i = 0; i < kSrvCount; ++i)
    {
        if (!CreateShaderResourceView(_device, srvs[i], currentHeap.GetSrvCPU(i)))
        {
            LOG_ERROR("[{0}] Failed to create DLSS-NR guide upscale SRV {1}", _name, i);
            ReleaseDescriptorSlot(slot);
            return false;
        }
    }

    ID3D12Resource* const uavs[kUavCount] = { OutTarget, OutTarget };
    for (uint32_t i = 0; i < kUavCount; ++i)
    {
        if (!CreateUnorderedAccessView(_device, uavs[i], currentHeap.GetUavCPU(i), 0))
        {
            LOG_ERROR("[{0}] Failed to create DLSS-NR guide upscale UAV {1}", _name, i);
            ReleaseDescriptorSlot(slot);
            return false;
        }
    }

    if (!CreateConstantsBuffer(_device, _constantBuffers[slot], InConstants, currentHeap.GetCbvCPU(0)))
    {
        LOG_ERROR("[{0}] Failed to create DLSS-NR guide upscale constants", _name);
        ReleaseDescriptorSlot(slot);
        return false;
    }

    ID3D12DescriptorHeap* heaps[] = { currentHeap.GetHeapCSU() };
    InCmdList->SetDescriptorHeaps(_countof(heaps), heaps);
    InCmdList->SetComputeRootSignature(_rootSignature);
    InCmdList->SetPipelineState(pipeline);
    InCmdList->SetComputeRootDescriptorTable(0, currentHeap.GetTableGPUStart());

    const UINT dispatchWidth = (InConstants.TargetWidth + _numThreadsX - 1) / _numThreadsX;
    const UINT dispatchHeight = (InConstants.TargetHeight + _numThreadsY - 1) / _numThreadsY;
    if (dispatchWidth == 0 || dispatchHeight == 0)
    {
        ReleaseDescriptorSlot(slot);
        return false;
    }
    InCmdList->Dispatch(dispatchWidth, dispatchHeight, 1);
    return true;
}

DlssNr_Dx12::~DlssNr_Dx12()
{
    if (_finishedColorPipelineState)
        _finishedColorPipelineState->Release();
    for (auto& buffer : _constantBuffers)
    {
        if (buffer != nullptr)
        {
            buffer->Release();
            buffer = nullptr;
        }
    }

    if (_residualPipelineState != nullptr)
    {
        _residualPipelineState->Release();
        _residualPipelineState = nullptr;
    }

    if (_guideDepthPipelineState != nullptr)
    {
        _guideDepthPipelineState->Release();
        _guideDepthPipelineState = nullptr;
    }

    if (_guideMotionPipelineState != nullptr)
    {
        _guideMotionPipelineState->Release();
        _guideMotionPipelineState = nullptr;
    }
}

bool DlssNr_Dx12::DispatchResidualPass(ID3D12GraphicsCommandList* InCmdList,
                                       const DlssNrConstants& InConstants, ID3D12Resource* InSource,
                                       ID3D12Resource* InModel, ID3D12Resource* InOriginal,
                                       ID3D12Resource* InMotion, ID3D12Resource* OutTarget, bool finishedColor)
{
    if (finishedColor && !_finishedColorPipelineState && _init)
        CreateComputePipeline(_device, &_finishedColorPipelineState, dlssnr_finished_color_cso,
                              sizeof(dlssnr_finished_color_cso), nullptr);
    auto* pipeline = finishedColor ? _finishedColorPipelineState : _residualPipelineState;
    if (!_init || pipeline == nullptr || InCmdList == nullptr || _device == nullptr ||
        InSource == nullptr || OutTarget == nullptr)
        return false;

    uint32_t slot = 0;
    if (!AcquireDescriptorSlot(InCmdList, slot))
        return false;

    FrameDescriptorHeap& currentHeap = _frameHeaps[slot];
    if (!currentHeap.IsValid() || currentHeap.GetHeapCSU() == nullptr || _rootSignature == nullptr ||
        pipeline == nullptr)
    {
        LOG_ERROR("[{0}] DLSS-NR residual descriptor heap or pipeline is unavailable", _name);
        ReleaseDescriptorSlot(slot);
        return false;
    }

    // Same table shape as DispatchPass: the residual shader reads t0..t3 + u0, and t4/u1 get the
    // source as a stand-in so no descriptor in the table is left unbound.
    ID3D12Resource* const srvs[kSrvCount] = {
        InSource,
        InModel != nullptr ? InModel : InSource,
        InOriginal != nullptr ? InOriginal : InSource,
        InMotion != nullptr ? InMotion : InSource,
        InSource,
    };

    for (uint32_t i = 0; i < kSrvCount; ++i)
    {
        if (!CreateShaderResourceView(_device, srvs[i], currentHeap.GetSrvCPU(i)))
        {
            LOG_ERROR("[{0}] Failed to create DLSS-NR residual SRV {1}", _name, i);
            ReleaseDescriptorSlot(slot);
            return false;
        }
    }

    ID3D12Resource* const uavs[kUavCount] = { OutTarget, OutTarget };

    for (uint32_t i = 0; i < kUavCount; ++i)
    {
        if (!CreateUnorderedAccessView(_device, uavs[i], currentHeap.GetUavCPU(i), 0))
        {
            LOG_ERROR("[{0}] Failed to create DLSS-NR residual UAV {1}", _name, i);
            ReleaseDescriptorSlot(slot);
            return false;
        }
    }

    if (!CreateConstantsBuffer(_device, _constantBuffers[slot], InConstants, currentHeap.GetCbvCPU(0)))
    {
        LOG_ERROR("[{0}] Failed to create a constants buffer", _name);
        ReleaseDescriptorSlot(slot);
        return false;
    }

    ID3D12DescriptorHeap* heaps[] = { currentHeap.GetHeapCSU() };
    InCmdList->SetDescriptorHeaps(_countof(heaps), heaps);
    InCmdList->SetComputeRootSignature(_rootSignature);
    InCmdList->SetPipelineState(pipeline);
    InCmdList->SetComputeRootDescriptorTable(0, currentHeap.GetTableGPUStart());

    const UINT dispatchWidth = (InConstants.Width + _numThreadsX - 1) / _numThreadsX;
    const UINT dispatchHeight = (InConstants.Height + _numThreadsY - 1) / _numThreadsY;
    if (dispatchWidth == 0 || dispatchHeight == 0)
    {
        ReleaseDescriptorSlot(slot);
        return false;
    }
    InCmdList->Dispatch(dispatchWidth, dispatchHeight, 1);

    return true;
}



void DlssNr_Dx12::Dispatch(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* colour,
                           ID3D12Resource* depth, ID3D12Resource* motion, ID3D12Resource* output,
                           const DlssNrFrameInfo& frame, ID3D12CommandQueue* timingQueue)
{
    std::lock_guard<std::recursive_mutex> nrLock(g_nrMutex);
    const Config& cfg = *Config::Instance();

    if (g_nr.failed || cmdList == nullptr || colour == nullptr || depth == nullptr ||
        motion == nullptr || output == nullptr)
    {
        ReportSkipOnce(g_nr.failed ? "it already failed this session" : "a resource was missing");
        return;
    }

    ID3D12Resource* target = output;
    const D3D12_RESOURCE_DESC desc = target->GetDesc();
    const auto active = frame.BeforeUpscale
        ? DlssNr::PreSrColorExtent(desc, frame.RenderSubrectWidth, frame.RenderSubrectHeight)
        : std::optional<DlssNr::ColorExtent> { DlssNr::ColorExtent { (unsigned int) desc.Width, desc.Height } };
    if (!active)
    {
        ReportSkipOnce("the pre-SR active colour size is invalid");
        return;
    }
    const auto width = active->width;
    const auto height = active->height;

    // A single NR feature cannot safely service two different views in one submitted frame. In
    // particular, rebuilding here would park the current feature and all of its surfaces before the
    // first view has finished on the GPU. Keep the first view for this submission and leave the
    // alternate one untouched; the next submission can switch normally if the new view is stable.
    const bool sameSubmission = frame.SubmissionEpoch != 0 && g_nr.lastSubmissionView.valid &&
                                g_nr.lastSubmissionView.epoch == frame.SubmissionEpoch;
    const bool alternateView = sameSubmission &&
        !g_nr.lastSubmissionView.Matches(
            frame.SubmissionEpoch, frame.HistoryKey, colour, depth, motion, target, output, width, height,
            frame.BeforeUpscale, frame.AfterRayReconstruction, frame.FinishedPicture,
            frame.ResidualAcrossRr);
    if (alternateView)
    {
        ++g_nr.alternateViewSkips;
        if (g_nr.alternateViewSkips <= 3 || g_nr.alternateViewSkips % 300 == 0)
        {
            LOG_WARN("DLSS-NR: skipping alternate view in submission epoch {} ({}x{} -> {}x{}); "
                     "one temporal feature cannot be rebuilt twice in the same frame",
                     frame.SubmissionEpoch, g_nr.lastSubmissionView.width,
                     g_nr.lastSubmissionView.height, width, height);
        }
        return;
    }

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
                LOG_INFO("DLSS-NR: legacy frame startup guard is holding NR for {} host frames", startupSkip);
            }
            return;
        }
    }
    else if (startupMode == DlssNrStartupGuardMode::Auto)
    {
        DlssNrStartupContract contract {};
        contract.submissionEpoch = frame.SubmissionEpoch;
        contract.historyKey = frame.HistoryKey;
        contract.renderWidth = frame.RenderSubrectWidth != 0 ? frame.RenderSubrectWidth : frame.OutputWidth;
        contract.renderHeight = frame.RenderSubrectHeight != 0 ? frame.RenderSubrectHeight : frame.OutputHeight;
        contract.outputWidth = frame.OutputWidth;
        contract.outputHeight = frame.OutputHeight;
        contract.depthBaseX = frame.DepthSubrectBaseX;
        contract.depthBaseY = frame.DepthSubrectBaseY;
        contract.motionBaseX = frame.MotionSubrectBaseX;
        contract.motionBaseY = frame.MotionSubrectBaseY;
        contract.beforeUpscale = frame.BeforeUpscale;
        contract.afterRayReconstruction = frame.AfterRayReconstruction;
        contract.motionVectorsLowResolution = frame.MotionVectorsLowResolution;
        const bool valid = contract.renderWidth != 0 && contract.renderHeight != 0 &&
                           contract.outputWidth != 0 && contract.outputHeight != 0;
        if (!g_nr.startupGuard.Observe(contract, valid, frame.Reset))
        {
            static bool loggedStartupGuard = false;
            if (!loggedStartupGuard)
            {
                loggedStartupGuard = true;
                LOG_INFO("DLSS-NR: auto startup guard is observing the first stable resource contract");
            }
            return;
        }
    }

    PrepareNrRetirement(cmdList);

    // Feature creation records GPU work too, and may return before the first evaluate.
    // Guard the entire dispatch, not just the colour passes at the bottom. Otherwise
    // creation/resize during an RE Engine loading screen captures NR's bindings as
    // the game's state, or returns with those bindings still active.
    const bool restoreRequired = cfg.RestoreComputeSignature.value_or_default() ||
                                 cfg.RestoreGraphicSignature.value_or_default();
    if (restoreRequired && !frame.IndependentCommands && !D3D12Hooks::CanRestoreRootSignature(cmdList))
    {
        ReportSkipOnce("the upscaler could not restore state this frame");
        return;
    }
    // A completed upscaler output normally arrives as a UAV. The pre-SR colour input instead arrives
    // readable. Track every transition so both paths return the resource exactly as their caller gave
    // it to us; a pre-SR resource without UAV support is written through a scratch-and-copy fallback.
    const D3D12_RESOURCE_STATES colourArrival = ColorArrivalState(cfg);
    const D3D12_RESOURCE_STATES outputArrival = frame.FinishedPicture
        ? SanitizedConfiguredState("FinishedPicture", true, static_cast<int32_t>(frame.OutputArrivalState),
                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
        : frame.BeforeUpscale
            ? (!frame.PrivateColorCopy ? colourArrival : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)
            : SanitizedConfiguredState("Output", cfg.OutputResourceBarrier.has_value(),
                                       cfg.OutputResourceBarrier.has_value()
                                           ? cfg.OutputResourceBarrier.value() : 0,
                                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    D3D12_RESOURCE_STATES targetState = outputArrival;
    const auto TransitionTarget = [&](D3D12_RESOURCE_STATES to) -> bool
    {
        if (Barrier(cmdList, target, targetState, to))
        {
            targetState = to;
            return true;
        }

        LOG_WARN("DLSS-NR could not transition its output resource from {:X} to {:X}",
                 static_cast<unsigned int>(targetState), static_cast<unsigned int>(to));
        return false;
    };

    ID3D12Device* device = nullptr;

    if (FAILED(target->GetDevice(IID_PPV_ARGS(&device))) || device == nullptr)
    {
        ReportSkipOnce("the output texture belongs to no D3D12 device");
        return;
    }

    const bool cropColor = frame.BeforeUpscale && (width != desc.Width || height != desc.Height);
    const bool targetSupportsUav =
        cropColor || (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0;

    // Resolve depth and motion-vector regions independently. In particular, motion vectors may be
    // output-resolution even when depth is render-resolution; conflating them feeds stale pixels to
    // the model and is a common source of temporal instability on RR paths.

    // ResidualAcrossRR: only ever set on the before-upscale seam. Downgraded below if its scratch set
    // cannot be allocated -- then this frame runs as an ordinary pre-SR pass and the after-SR seam
    // finds no fresh carrier, so the clean RR output stands.
    bool residualAcrossRr = frame.ResidualAcrossRr && frame.BeforeUpscale;
    const auto guideDesc = depth->GetDesc();
    const auto motionDesc = motion->GetDesc();
    const auto guides = DlssNr::ResolveGuideRegions(
        { (unsigned int) guideDesc.Width, (unsigned int) guideDesc.Height },
        { (unsigned int) motionDesc.Width, (unsigned int) motionDesc.Height },
        { frame.RenderSubrectWidth, frame.RenderSubrectHeight },
        { frame.OutputWidth, frame.OutputHeight }, frame.MotionVectorsLowResolution,
        frame.DepthSubrectBaseX, frame.DepthSubrectBaseY,
        frame.MotionSubrectBaseX, frame.MotionSubrectBaseY);
    if (!guides.depth.valid() || !guides.motion.valid())
    {
        ReportSkipOnce("depth or motion-vector subrect is empty");
        device->Release();
        return;
    }
    const DlssNrPostSrGuideMode configuredGuideMode = ConfiguredDlssNrGuideMode(cfg);
    const unsigned int sourceGuideWidth = guides.depth.width;
    const unsigned int sourceGuideHeight = guides.depth.height;
    const unsigned int sourceMotionWidth = guides.motion.width;
    const unsigned int sourceMotionHeight = guides.motion.height;
    unsigned int guideWidth = sourceGuideWidth;
    unsigned int guideHeight = sourceGuideHeight;
    unsigned int motionWidth = sourceMotionWidth;
    unsigned int motionHeight = sourceMotionHeight;
    unsigned int depthBaseX = guides.depth.x;
    unsigned int depthBaseY = guides.depth.y;
    unsigned int motionBaseX = guides.motion.x;
    unsigned int motionBaseY = guides.motion.y;

    const bool postSr = !frame.BeforeUpscale;
    const bool guideMismatch = postSr &&
        (guideWidth != width || guideHeight != height || motionWidth != width || motionHeight != height);
    // Auto starts with B only when the post-SR guide allocation is mismatched. If B cannot be
    // recorded, the dispatch below can continue with C when the API advertises MVLowRes; otherwise
    // it falls through to the strict A check instead of silently feeding an invalid guide contract.
    DlssNrPostSrGuideMode activeGuideMode = configuredGuideMode;
    if (postSr && configuredGuideMode == DlssNrPostSrGuideMode::Auto)
        activeGuideMode = guideMismatch ? DlssNrPostSrGuideMode::Upscale : DlssNrPostSrGuideMode::Native;

    const auto commitGuideStrategy = [&](DlssNrPostSrGuideMode strategy)
    {
        if (g_nr.guideStrategy == strategy)
            return;

        g_nr.guideStrategy = strategy;
        g_nr.reset = true;
        g_nr.pendingDlssReset = true;
        g_nrResidual.residualHistoryPrimed = false;
        g_nrResidual.residualStoreValid = false;
        for (unsigned int pass = 1; pass < DlssNr::MaxPassCount; ++pass)
            g_nr.passNeedsReset[pass] = true;
        LOG_INFO("DLSS-NR post-SR active guide strategy changed to {}", DlssNrGuideModeName(strategy));
    };

    commitGuideStrategy(activeGuideMode);

    if (postSr && activeGuideMode == DlssNrPostSrGuideMode::Native && guideMismatch)
    {
        ReportSkipOnce("post-SR native guides do not match the target resolution");
        if (GuideSkipChanged(1, guideWidth, guideHeight, motionWidth, motionHeight, width, height))
            LOG_WARN("DLSS-NR after-SR skipped: strategy=native, depth guide={}x{}, "
                     "motion guide={}x{}, target={}x{}",
                     guideWidth, guideHeight, motionWidth, motionHeight, width, height);
        device->Release();
        return;
    }

    if (postSr && activeGuideMode == DlssNrPostSrGuideMode::LowResolution &&
        !frame.MotionVectorsLowResolution)
    {
        ReportSkipOnce("post-SR low-resolution guides require the MVLowRes contract");
        if (GuideSkipChanged(2, guideWidth, guideHeight, motionWidth, motionHeight, width, height))
            LOG_WARN("DLSS-NR after-SR skipped: strategy=low-resolution, MVLowRes contract missing, "
                     "depth guide={}x{}, motion guide={}x{}, target={}x{}",
                     guideWidth, guideHeight, motionWidth, motionHeight, width, height);
        device->Release();
        return;
    }

    g_nr.guideWidth = guideWidth;
    g_nr.guideHeight = guideHeight;
    g_nr.guideDepthInverted = frame.DepthInverted;

    // The game's own encoding, passed through. Strategy B changes only the spatial representation of
    // the guides; the motion-vector values remain in the game's units and are converted exactly once
    // in the model call below.
    g_nr.guideMvScaleX = frame.MvScaleX;
    g_nr.guideMvScaleY = frame.MvScaleY;

    const bool viewChanged = g_nr.temporalContext.Observe(
        frame.HistoryKey, frame.BeforeUpscale, frame.AfterRayReconstruction, frame.FinishedPicture);
    if (viewChanged)
        LOG_DEBUG("DLSS-NR: temporal view changed to {}; resetting history", frame.HistoryKey);
    if (frame.Reset || viewChanged)
    {
        g_nr.reset = true;
        // Drop the accumulated enhancement layer: a cut invalidates the reprojection history.
        g_nrResidual.residualHistoryPrimed = false;
        g_nrResidual.residualStoreValid = false;

        static unsigned long long resets = 0;
        ++resets;

        if (resets <= 3 || resets % 100 == 0)
            LOG_INFO("DLSS-NR: history reset (game {}, view changed {}, {} so far)",
                     frame.Reset, viewChanged, resets);
    }

    // Logged whenever it changes, not once per session.
    //
    // A guide size change does not rebuild the feature -- the guides are handed over as subrects and
    // the output size is what the model is built for -- so a once-only line goes stale the moment the
    // player moves the quality slider, and every later line in the log is then read against numbers
    // that stopped being true. In Nioh 3 the session opened at DLAA, moved to 66% and ended at 33%,
    // and the log claimed 1920x1080 guides throughout.
    struct GuideReport
    {
        bool valid;
        DlssNrPostSrGuideMode strategy;
        bool depthInverted;
        float mvScaleX;
        float mvScaleY;
        unsigned int guideW;
        unsigned int guideH;
        unsigned int motionW;
        unsigned int motionH;
        unsigned int frameW;
        unsigned int frameH;
    };

    // One record per stage. A split pipeline runs NR before and after SR in the same frame with
    // different guide sizes, so a single shared record saw a "change" on every call and logged two
    // lines per frame for the whole session.
    static GuideReport loggedGuidesByStage[2] {};
    GuideReport& loggedGuides = loggedGuidesByStage[frame.BeforeUpscale ? 0 : 1];

    const GuideReport guidesNow { true,       activeGuideMode, g_nr.guideDepthInverted,
                                  g_nr.guideMvScaleX, g_nr.guideMvScaleY, guideWidth, guideHeight,
                                  motionWidth, motionHeight, width, (unsigned int) height };

    if (!loggedGuides.valid || loggedGuides.strategy != guidesNow.strategy ||
        loggedGuides.depthInverted != guidesNow.depthInverted ||
        loggedGuides.mvScaleX != guidesNow.mvScaleX || loggedGuides.mvScaleY != guidesNow.mvScaleY ||
        loggedGuides.guideW != guidesNow.guideW || loggedGuides.guideH != guidesNow.guideH ||
        loggedGuides.motionW != guidesNow.motionW || loggedGuides.motionH != guidesNow.motionH ||
        loggedGuides.frameW != guidesNow.frameW || loggedGuides.frameH != guidesNow.frameH)
    {
        loggedGuides = guidesNow;
        LOG_INFO("DLSS-NR guides: strategy={}, depth {}, motion guide {}x{}, MV scale {} x {}, "
                 "guides {}x{} -> target {}x{}",
                 DlssNrGuideModeName(activeGuideMode),
                 g_nr.guideDepthInverted ? "inverted" : "not inverted", motionWidth, motionHeight,
                 g_nr.guideMvScaleX, g_nr.guideMvScaleY, guideWidth, guideHeight, width, height);
    }

    if (cfg.DlssNrProxyProbe.value_or_default())
    {
        // The probe calls CreateFeature twice on the caller's command list. That is safe only on a
        // command list owned exclusively by the probe; this path is normally the game's active list,
        // where even a diagnostic probe can poison CommandList::Close with E_INVALIDARG. Keep the
        // production path side-effect free and make the reason visible instead of risking startup.
        static bool warnedProxyProbe = false;
        if (!warnedProxyProbe)
        {
            warnedProxyProbe = true;
            LOG_WARN("DLSS-NR proxy probe disabled on an active game command list; "
                     "it would record extra CreateFeature calls before the real model");
        }
    }

    if (!EnsureForwarder() || !EnsureCapabilityParams(device))
    {
        g_nr.failed = true;
        LOG_ERROR("DLSS-NR unavailable: {}", g_nr.reason);
        device->Release();
        return;
    }

    if (sameSubmission && !g_nr.lastSubmissionView.ResourcesMatch(colour, depth, motion, target, output))
    {
        static unsigned long long resourceRotations = 0;
        ++resourceRotations;
        if (resourceRotations <= 3 || resourceRotations % 300 == 0)
            LOG_INFO("DLSS-NR: continuing the same temporal view across rotated resources in epoch {} "
                     "({} rotations so far)", frame.SubmissionEpoch, resourceRotations);
    }

    g_nr.lastSubmissionView.Remember(
        frame.SubmissionEpoch, frame.HistoryKey, colour, depth, motion, target, output, width, height,
        frame.BeforeUpscale, frame.AfterRayReconstruction, frame.FinishedPicture,
        frame.ResidualAcrossRr);

    // What the model works at. The frame and its edit stay full resolution; only the model's input and
    // answer change size, and the resolve enlarges (or minifies) the answer while compositing. Below 1
    // the model runs reduced and cheaper; above 1 it SUPERSAMPLES -- the proxy is upscaled to a larger
    // working size so the model denoises a super-native input, which the resolve then samples back down.
    // Capped at 2x: cost grows with the area and NGX acceptance above native is what this probe tests.
    // The active frame extent is the base for every seam. In particular, after SR/RR `width` and
    // `height` are the upscaled output dimensions, so automatic NR2 must not be silently reduced.
    // An explicit WorkingScale remains authoritative for users who want a cheaper model pass.
    const float workScale = DlssNr::EffectiveWorkingScale(cfg);
    const auto workWidth = DlssNr::WorkingExtent(width, workScale);
    const auto workHeight = DlssNr::WorkingExtent(height, workScale);
    const bool reduced = workWidth != width || workHeight != height;
    const auto passRange = DlssNr::PipelinePassesForStage(cfg, frame.BeforeUpscale, frame.FinishedPicture,
                                                          frame.PreSrRunsAfterRR);
    const unsigned int configuredPasses = passRange.count;
    const unsigned int passOffset = passRange.offset;
    const unsigned int configuredTotalPasses =
        std::min(DlssNr::PipelinePassCount(cfg), DlssNr::MaxPassCount);
    const bool proxyBackend = cfg.DlssNrUseProxy.value_or_default();
    const unsigned int requestedPasses = proxyBackend ? 1u : configuredPasses;
    const unsigned int requestedPassEnd = std::min(passOffset + requestedPasses, DlssNr::MaxPassCount);

    if (requestedPasses == 0 || passOffset >= DlssNr::MaxPassCount || requestedPassEnd <= passOffset)
    {
        device->Release();
        return;
    }

    if (proxyBackend && configuredPasses > 1)
    {
        static bool warnedProxyPasses = false;
        if (!warnedProxyPasses)
        {
            warnedProxyPasses = true;
            LOG_WARN("DLSS-NR: the driver-proxy backend supports one pass; Passes={} is using 1",
                     configuredPasses);
        }
    }

    const bool formatChanged = g_nr.output != nullptr && g_nr.output->GetDesc().Format != desc.Format;
    const bool resolutionChanged = g_nr.width != width || g_nr.height != height ||
                                   g_nr.workWidth != workWidth || g_nr.workHeight != workHeight;
    const bool placementChanged = g_nr.feature != nullptr &&
        (g_nr.beforeUpscale != frame.BeforeUpscale ||
         g_nr.afterRayReconstruction != frame.AfterRayReconstruction);
    // The model reads its tuning once, while the feature is built, so a changed setting only takes
    // effect when the feature is rebuilt. TuningMatchesFeature was written to notice that and then
    // never called, which is why every one of these controls appeared to do nothing until something
    // else -- a resolution change -- happened to force a rebuild by accident.
    const bool rawTuningChanged = !TuningMatchesFeature(cfg, passOffset, requestedPasses);
    const bool tuningOnlyChanged = g_nr.feature != nullptr && rawTuningChanged && !formatChanged &&
                                   !resolutionChanged && !placementChanged && !proxyBackend;
    if (tuningOnlyChanged)
        g_nr.tuningTransition.StartOrReverse(true);
    else if (!rawTuningChanged)
        g_nr.tuningTransition.CancelIfSettingReverted(false, g_nr.feature != nullptr);
    const bool tuningTransitionRebuild =
        tuningOnlyChanged && g_nr.tuningTransition.phase == DlssNr::NrTuningTransition::Phase::AwaitingCreate;
    const bool tuningChanged = rawTuningChanged &&
                               (!tuningOnlyChanged || tuningTransitionRebuild);

    // Two isolated contexts may legitimately own separate features, but NGX feature creation is not
    // safe twice on one D3D12 command list in one submission epoch. Claim before any barrier,
    // scratch-resource setup, or proxy probe can record work. A rejected stage stays untouched so
    // its pending/ready state can retry on the next epoch rather than becoming permanently failed.
    const bool primaryNeedsCreate = g_nr.feature == nullptr || formatChanged || resolutionChanged ||
                                    placementChanged || tuningChanged;
    const bool extraCreationEligible = !proxyBackend && (passOffset > 0 || requestedPasses > 1);
    bool extraNeedsCreate = false;
    if (extraCreationEligible)
    {
        for (unsigned int pass = std::max(1u, passOffset); pass < requestedPassEnd; ++pass)
        {
            if (g_nr.passFeature[pass] == nullptr && !g_nr.passCreateFailed[pass])
            {
                extraNeedsCreate = true;
                break;
            }
        }
    }

    const auto activeContext = ActiveNrContext();
    const auto activePipeline = DlssNr::RuntimePipeline(cfg);
    const bool creationRequired = primaryNeedsCreate || extraNeedsCreate;
    DlssNr::ObserveNrEpoch(g_nrEpochSchedule, frame.SubmissionEpoch);

    // A previous invocation may have discovered that this context needed a rebuild only after another
    // context had already evaluated in the same epoch. Its rebuild now has priority in the next epoch;
    // let no other context record work before that deferred CreateFeature has happened.
    if (g_nrEpochSchedule.deferredCreate &&
        !PipelineUsesNrContext(activePipeline, g_nrEpochSchedule.deferredCreateContext) &&
        g_nrEpochSchedule.deferredCreateContext != DlssNr::PipelineRuntimeContext::Shared)
    {
        DlssNr::ClearDeferredNrFeatureCreate(g_nrEpochSchedule);
    }

    const bool deferredCreateOwner =
        DlssNr::NrEpochAllowsDeferredCreate(g_nrEpochSchedule, frame.SubmissionEpoch, activeContext);
    if (DlssNr::NrEpochBlocksWork(g_nrEpochSchedule, frame.SubmissionEpoch, activeContext))
    {
        // The owner is allowed through only on the epoch after the deferral. Every other context,
        // including the owner during the deferring epoch, must wait. If the request became stale,
        // release the latch rather than freezing all isolated contexts forever.
        if (!deferredCreateOwner)
        {
            static unsigned long long warnedEpoch = 0;
            static DlssNr::PipelineRuntimeContext warnedContext =
                DlssNr::PipelineRuntimeContext::Shared;
            if (warnedEpoch != frame.SubmissionEpoch || warnedContext != activeContext)
            {
                warnedEpoch = frame.SubmissionEpoch;
                warnedContext = activeContext;
                LOG_WARN("DLSS-NR: deferring context {} in submission epoch {}; "
                         "a previous epoch deferred feature creation for context {}",
                         static_cast<unsigned int>(activeContext), frame.SubmissionEpoch,
                         static_cast<unsigned int>(g_nrEpochSchedule.deferredCreateContext));
            }
            device->Release();
            return;
        }

        // The deferred owner gets the creation slot even when creationRequired is true. If the
        // requirement disappeared while waiting, there is no work to prioritize and the latch can be
        // released immediately.
        if (!creationRequired)
            DlssNr::ClearDeferredNrFeatureCreate(g_nrEpochSchedule);
    }

    // If any context has already evaluated in this epoch, a later context must not rebuild. The create
    // is retried in the next epoch, before any context is allowed to evaluate there.
    if (creationRequired &&
        DlssNr::NrEpochEvaluationStarted(g_nrEpochSchedule, frame.SubmissionEpoch))
    {
        DlssNr::DeferNrFeatureCreate(g_nrEpochSchedule, frame.SubmissionEpoch, activeContext);
        LOG_WARN("DLSS-NR: deferring feature creation for context {} until the next submission epoch; "
                 "another context already evaluated in epoch {}",
                 static_cast<unsigned int>(activeContext), frame.SubmissionEpoch);
        device->Release();
        return;
    }

    // In a split pipeline the first context is normally called before the second one. If the second
    // context still needs its first feature, letting the first context evaluate now would put
    // EvaluateFeature before the other context's CreateFeature in the same submission. The NGX/DX12
    // bridge does not reliably close a command list containing that ordering. Hold the ready context
    // for this epoch; the missing context gets the one creation slot, and both contexts can evaluate
    // after the next submission. The same check also covers a feature that another context created
    // earlier in this epoch, regardless of command-list wrapper rotation.
    if (!creationRequired &&
        AnotherNrContextBlocksEvaluation(activePipeline, activeContext, frame.SubmissionEpoch))
    {
        static unsigned long long warnedEpoch = 0;
        static DlssNr::PipelineRuntimeContext warnedContext = DlssNr::PipelineRuntimeContext::Shared;
        if (warnedEpoch != frame.SubmissionEpoch || warnedContext != activeContext)
        {
            warnedEpoch = frame.SubmissionEpoch;
            warnedContext = activeContext;
            LOG_WARN("DLSS-NR: deferring evaluation for context {} in submission epoch {}; "
                     "another isolated context still owns feature creation",
                     static_cast<unsigned int>(activeContext), frame.SubmissionEpoch);
        }
        device->Release();
        return;
    }

    if ((primaryNeedsCreate || extraNeedsCreate) &&
        !DlssNr::CanClaimNrFeatureCreate(g_nrFeatureCreateClaim,
                                          reinterpret_cast<uintptr_t>(cmdList),
                                          frame.SubmissionEpoch, ActiveNrContext()))
    {
        static uintptr_t warnedCommandList = 0;
        static unsigned long long warnedEpoch = 0;
        static DlssNr::PipelineRuntimeContext warnedOwner =
            DlssNr::PipelineRuntimeContext::Shared;
        if (warnedCommandList != g_nrFeatureCreateClaim.commandList ||
            warnedEpoch != g_nrFeatureCreateClaim.epoch || warnedOwner != g_nrFeatureCreateClaim.context)
        {
            warnedCommandList = g_nrFeatureCreateClaim.commandList;
            warnedEpoch = g_nrFeatureCreateClaim.epoch;
            warnedOwner = g_nrFeatureCreateClaim.context;
            LOG_WARN("DLSS-NR: skipping feature creation for context {} in submission epoch {}; "
                     "command list is already claimed by context {}",
                     static_cast<unsigned int>(ActiveNrContext()), frame.SubmissionEpoch,
                     static_cast<unsigned int>(g_nrFeatureCreateClaim.context));
        }
        device->Release();
        return;
    }

    // Do not create the state envelope until all feature-create/evaluate ordering gates have passed.
    // Its destructor restores the game's root signature by recording D3D12 commands; doing that on a
    // deferred call turns a logical no-op into extra command-list work and can reproduce E_INVALIDARG.
    ScopedNrStateEnvelope stateEnvelope(cmdList);

    ReleaseSurfacesIfFormatChanged(desc.Format);
    if (tuningChanged)
    {
        g_nrResidual.residualHistoryPrimed = false;
    }

    if (g_nr.feature != nullptr && (resolutionChanged || tuningChanged || placementChanged))
    {
        // Parked rather than released: with frame generation the GPU can still be several frames
        // deep in work that references all of it.
        ParkNrFeature(g_nr.feature);
        g_nr.featurePendingSubmission = false;

        for (unsigned int i = 1; i < DlssNr::MaxPassCount; ++i)
        {
            ParkNrFeature(g_nr.passFeature[i]);
            g_nr.passNeedsReset[i] = false;
            g_nr.passCreateFailed[i] = false;
            g_nr.passPendingSubmission[i] = false;
        }

        // Resolution and seam changes invalidate the scratch state. Tuning does not, and throwing
        // resources away for it would mean a reallocation every time a slider moves.
        if (resolutionChanged || placementChanged)
        {
            ParkNrResource(g_nr.output);
            ParkNrResource(g_nr.passScratch);
            ParkNrResource(g_nr.colorCopy);
            ParkNrResource(g_nr.hdrCopy);
            ParkNrResource(g_nr.colorSmall);
            ParkNrResource(g_nr.depthSmall);
            ParkNrResource(g_nr.motionSmall);
            ParkNrResource(g_nr.outputNative);
            ParkNrResource(g_nr.activeColor);
            ParkNrResource(g_nrResidual.residualEdited);
            ParkNrResource(g_nr.preOut);
            ParkNrResource(g_nr.preOriginal);
            ParkNrResource(g_nr.depthUpscaled);
            ParkNrResource(g_nr.motionUpscaled);
            ParkNrResource(g_nrResidual.residualHistory[0]);
            ParkNrResource(g_nrResidual.residualHistory[1]);
            ParkNrResource(g_nrResidual.residualComposed);
            g_nrResidual.residualStoreValid = false;
            g_nrResidual.residualHistoryIndex = 0;
            g_nrResidual.residualHistoryPrimed = false;
            g_nr.passScratchFailed = false;
            g_nr.preWidth = 0;
            g_nr.preHeight = 0;
            g_nr.preFormat = DXGI_FORMAT_UNKNOWN;
            g_nr.preOriginalWidth = 0;
            g_nr.preOriginalHeight = 0;
            g_nr.preOriginalFormat = DXGI_FORMAT_UNKNOWN;
            g_nr.preOriginalReady = false;
            g_nr.guideUpscaleWidth = 0;
            g_nr.guideUpscaleHeight = 0;
            g_nr.guideUpscaleDepthFailed = false;
            g_nr.guideUpscaleMotionFailed = false;
        }
    }

    if (g_nr.output == nullptr)
    {
        // A partial allocation must never be allowed to reach the encode barriers below. Park any
        // stale half of the set first, then build all three surfaces as one transaction.
        ParkNrResource(g_nr.colorCopy);
        ParkNrResource(g_nr.hdrCopy);
        g_nr.output = CreateScratch(device, desc.Format, workWidth, workHeight);
        g_nr.colorCopy = CreateScratch(device, desc.Format, width, height);
        g_nr.hdrCopy = CreateScratch(device, desc.Format, width, height);
        g_nr.workWidth = workWidth;
        g_nr.workHeight = workHeight;
    }

    if (g_nr.output == nullptr || g_nr.colorCopy == nullptr || g_nr.hdrCopy == nullptr)
    {
        g_nr.failed = true;
        g_nr.reason = "the DLSS-NR scratch textures could not be allocated";
        LOG_ERROR("DLSS-NR unavailable: {}", g_nr.reason);
        ParkNrResource(g_nr.output);
        ParkNrResource(g_nr.colorCopy);
        ParkNrResource(g_nr.hdrCopy);
        device->Release();
        return;
    }

    if (cropColor && g_nr.activeColor == nullptr)
        g_nr.activeColor = CreateScratch(device, desc.Format, width, height);
    if (cropColor && g_nr.activeColor == nullptr)
    {
        g_nr.failed = true;
        g_nr.reason = "the pre-SR active colour staging texture could not be allocated";
        LOG_ERROR("DLSS-NR unavailable: {}", g_nr.reason);
        device->Release();
        return;
    }

    // All carriers rest in NPSR, including their first use. CreateScratch starts
    // in UAV, so transition only newly allocated resources here.
    if (residualAcrossRr)
    {
        auto ensureReadable = [&](ID3D12Resource*& resource, DXGI_FORMAT format, unsigned w, unsigned h)
        {
            if (resource == nullptr)
            {
                resource = CreateScratch(device, format, w, h);
                if (resource == nullptr)
                    return false;

                if (!Barrier(cmdList, resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                             D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                {
                    ParkNrResource(resource);
                    return false;
                }
            }
            return resource != nullptr;
        };
        if (_residualPipelineState == nullptr ||
            !ensureReadable(g_nrResidual.residualEdited, desc.Format, width, height) ||
            !ensureReadable(g_nrResidual.residualHistory[0], DXGI_FORMAT_R16G16B16A16_FLOAT, width, height) ||
            !ensureReadable(g_nrResidual.residualHistory[1], DXGI_FORMAT_R16G16B16A16_FLOAT, width, height) ||
            !ensureReadable(g_nrResidual.residualComposed, g_nrResidual.residualOutputFormat,
                            g_nrResidual.residualOutputWidth, g_nrResidual.residualOutputHeight))
        {
            ReportSkipOnce("RR residual resources unavailable; preserving the game's colour");
            g_nrResidual.residualStoreValid = false;
            g_nrResidual.residualHistoryPrimed = false;
            device->Release();
            return;
        }
    }

    if (requestedPasses == 1)
    {
        // Reclaim the extra raster and clear its failure latch. Raising the count later gets one fresh
        // allocation attempt; holding a failing allocation at two must not retry it every frame.
        ParkNrResource(g_nr.passScratch);
        g_nr.passScratchFailed = false;
    }
    else if (g_nr.passScratch == nullptr && !g_nr.passScratchFailed)
    {
        g_nr.passScratch = CreateScratch(device, desc.Format, workWidth, workHeight);
        g_nr.passScratchFailed = g_nr.passScratch == nullptr;

        if (g_nr.passScratchFailed)
            LOG_ERROR("DLSS-NR: could not allocate the model-output ping-pong; extra passes are disabled");
    }

    if (reduced && g_nr.colorSmall == nullptr)
        g_nr.colorSmall = CreateScratch(device, desc.Format, workWidth, workHeight);

    // The down-leg target is native (the answer is brought back to frame size before the resolve).
    if (workScale > 1.0f && g_nr.outputNative == nullptr)
        g_nr.outputNative = CreateScratch(device, desc.Format, width, height);

    if (g_nr.meter == nullptr)
    {
        g_nr.meter = CreateScratch(device, DXGI_FORMAT_R32_FLOAT, kDlssNrMeterGrid, kDlssNrMeterGrid);

        D3D12_HEAP_PROPERTIES readback {};
        readback.Type = D3D12_HEAP_TYPE_READBACK;

        D3D12_RESOURCE_DESC bufferDesc {};
        bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bufferDesc.Width = kMeterBytes;
        bufferDesc.Height = 1;
        bufferDesc.DepthOrArraySize = 1;
        bufferDesc.MipLevels = 1;
        bufferDesc.Format = DXGI_FORMAT_UNKNOWN;
        bufferDesc.SampleDesc.Count = 1;
        bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        for (auto& rb : g_nr.meterReadback)
        {
            if (FAILED(device->CreateCommittedResource(&readback, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                       D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       IID_PPV_ARGS(&rb))))
            {
                rb = nullptr;
                LOG_WARN("DLSS-NR: the white point meter could not allocate its readback; falling back "
                         "to the paper white slider");
            }
        }

        if (g_nr.meter != nullptr)
            LOG_INFO("DLSS-NR: white point meter up, {}x{} tiles", kDlssNrMeterGrid, kDlssNrMeterGrid);
    }

    if (g_nr.autoExposure == nullptr)
    {
        g_nr.autoExposure = CreateScratch(device, DXGI_FORMAT_R32_FLOAT, 1, 1);
        g_nr.autoExposureReadable = false;

        if (g_nr.autoExposure == nullptr)
            LOG_WARN("DLSS-NR: could not allocate the 1x1 auto-exposure texture");
        else
            LOG_INFO("DLSS-NR: GPU auto exposure is available");
    }

    if (g_nr.feature == nullptr && g_nr.output != nullptr && g_nr.colorCopy != nullptr &&
        g_nr.hdrCopy != nullptr)
    {
        auto snippet = FindSelectedModel();

        if (!snippet.has_value())
        {
            g_nr.failed = true;
            g_nr.reason = "nvngx_dlssnr.dll was not found beside OptiScaler or the game";
            LOG_ERROR("DLSS-NR unavailable: {}", g_nr.reason);
            device->Release();
            return;
        }

        SetExtras(cfg, nullptr, nullptr, 0, 0, 0, 0);
        const auto tuning = PassTuning(cfg, 0);
        g_nr.feature =
            g_nr.create(snippet->wstring().c_str(), State::Instance().NVNGX_ApplicationDataPath.c_str(),
                        device, cmdList, g_nr.capabilityParams, workWidth, workHeight,
                        (int) PassPreset(cfg, 0),
                        tuning.intensity, (int) PassStyle(cfg, 0),
                        tuning.structure, tuning.tone, tuning.skin,
                        tuning.autoMask ? 1 : 0,
                        // UI correction at the model's own default: with no UI layer fed to it there
                        // is nothing for it to correct.
                        1);

        if (g_nr.feature == nullptr)
        {
            g_nr.featurePendingSubmission = false;
            g_nr.failed = true;
            g_nr.reason = "the model would not initialise";
            if (g_nr.lastModelError && *g_nr.lastModelError())
            {
                g_nr.modelError = g_nr.lastModelError();
                g_nr.reason = g_nr.modelError.c_str();
            }
            const auto initResult = (unsigned int) (g_nr.lastInit != nullptr ? *g_nr.lastInit : 0);
            const auto createResult = (unsigned int) (g_nr.lastCreate != nullptr ? *g_nr.lastCreate : 0);

            // Cast before formatting. These are ints, and "0x{:X}" on a negative int prints
            // 0x-452FFFFF, which no one can decode back to 0xBAD00001.
            LOG_ERROR("DLSS-NR create failed: init 0x{:X} ({}), create 0x{:X} ({})", initResult,
                      NgxResultName(initResult), createResult, NgxResultName(createResult));
            if (deferredCreateOwner)
                DlssNr::ClearDeferredNrFeatureCreate(g_nrEpochSchedule);
            device->Release();
            return;
        }

        g_nr.width = width;
        g_nr.height = height;
        g_nr.beforeUpscale = frame.BeforeUpscale;
        g_nr.afterRayReconstruction = frame.AfterRayReconstruction;
        g_nr.reset = true;
        g_nr.featurePendingSubmission = true;
        g_nr.featureCreateEpoch = frame.SubmissionEpoch;
        RecordBuiltPrimaryTuning(cfg);
        g_nr.tuningTransition.FeatureCreated(tuningTransitionRebuild);
        LOG_INFO("DLSS-NR model feature created from {}", snippet->string());
        LOG_INFO("DLSS-NR running {}: target {}x{}, model {}x{} (scale {:.2f}), guides {}x{} "
                 "(preset {}, intensity {}, style {}, build epoch {})",
                  frame.AfterRayReconstruction ? "after Ray Reconstruction" :
                      (frame.BeforeUpscale ? "before SR" : "after SR"),
                  width, height, workWidth, workHeight, workScale,
                  guideWidth, guideHeight, g_nr.builtPreset[0], g_nr.builtIntensity, g_nr.builtStyle[0],
                  frame.SubmissionEpoch);

        if (deferredCreateOwner)
            DlssNr::ClearDeferredNrFeatureCreate(g_nrEpochSchedule);

        // Creating and evaluating a feature in the same command list is the dice-roll that hung the
        // GPU (every crash died on a creation frame). The creation goes through the game's own submit
        // first; the first evaluate happens next frame. One frame without the model is invisible.
        device->Release();
        return;
    }

    if (g_nr.feature == nullptr)
    {
        device->Release();
        return;
    }

    // A later function call is not proof that the command list containing CreateFeature was
    // submitted: some engines record more than one upscale on the same list. Native DX12 supplies
    // the wrapped Present count and the bridges supply their post-Execute frame counter, so an epoch
    // change is the first point at which evaluating the feature is safe.
    if (g_nr.featurePendingSubmission)
    {
        if (frame.SubmissionEpoch == g_nr.featureCreateEpoch)
        {
            device->Release();
            return;
        }

        g_nr.featurePendingSubmission = false;
        LOG_INFO("DLSS-NR: primary feature ready after submitted epoch {}", g_nr.featureCreateEpoch);
    }

    // Park no-longer-requested feature histories immediately (their actual release remains deferred),
    // and clear their failure latch so a later 1 -> N change is a deliberate retry.
    for (unsigned int pass = 1; pass < DlssNr::MaxPassCount; ++pass)
    {
        if (pass >= configuredTotalPasses)
        {
            ParkNrFeature(g_nr.passFeature[pass]);
            g_nr.passNeedsReset[pass] = false;
            g_nr.passCreateFailed[pass] = false;
            g_nr.passPendingSubmission[pass] = false;
        }
    }

    // Do not create another feature, and do not evaluate any feature, while a requested layer still
    // belongs to the current submission epoch. This keeps multiple upscaler evaluations recorded on
    // one command list from recreating the historical create/evaluate GPU hang.
    for (unsigned int pass = std::max(1u, passOffset); pass < requestedPassEnd; ++pass)
    {
        if (!g_nr.passPendingSubmission[pass])
            continue;

        if (frame.SubmissionEpoch == g_nr.passCreateEpoch[pass])
        {
            device->Release();
            return;
        }

        g_nr.passPendingSubmission[pass] = false;
        LOG_INFO("DLSS-NR: feature for pass {} ready after submitted epoch {}", pass + 1,
                 g_nr.passCreateEpoch[pass]);
    }

    // Build at most one missing extra feature on this invocation and evaluate nothing afterwards.
    // NGX feature creation records work on the supplied command list; evaluating that feature before
    // the list has been submitted is the creation-frame GPU hang that caused the old multi-pass path
    // to be removed. A new feature therefore gets an entire build-only frame and starts next time.
    if (passOffset > 0 || g_nr.passScratch != nullptr)
    {
        for (unsigned int pass = std::max(1u, passOffset); pass < requestedPassEnd; ++pass)
        {
            if (g_nr.passFeature[pass] != nullptr)
                continue;

            if (g_nr.passCreateFailed[pass])
                break;

            auto snippet = FindSelectedModel();

            if (!snippet.has_value())
            {
                g_nr.passCreateFailed[pass] = true;
                LOG_ERROR("DLSS-NR: pass {} feature not built because {} disappeared",
                          pass + 1, SelectedModelFile());
            }
            else
            {
                SetExtras(cfg, nullptr, nullptr, 0, 0, 0, 0);
                const auto tuning = PassTuning(cfg, pass);
                g_nr.passFeature[pass] = g_nr.create(
                    snippet->wstring().c_str(), State::Instance().NVNGX_ApplicationDataPath.c_str(),
                    device, cmdList, g_nr.capabilityParams, workWidth, workHeight,
                    (int) PassPreset(cfg, pass), tuning.intensity,
                    (int) PassStyle(cfg, pass),
                    tuning.structure, tuning.tone, tuning.skin,
                    tuning.autoMask ? 1 : 0, 1);

                if (g_nr.passFeature[pass] != nullptr)
                {
                    g_nr.builtPreset[pass] = PassPreset(cfg, pass);
                    g_nr.builtPassTuning[pass] = tuning;
                    g_nr.builtStyle[pass] = PassStyle(cfg, pass);
                    g_nr.passNeedsReset[pass] = true;
                    g_nr.passPendingSubmission[pass] = true;
                    g_nr.passCreateEpoch[pass] = frame.SubmissionEpoch;
                    LOG_INFO("DLSS-NR: feature for pass {} built with preset {}, style {} at epoch {}; "
                             "waiting for submission",
                             pass + 1, g_nr.builtPreset[pass], g_nr.builtStyle[pass],
                             frame.SubmissionEpoch);
                }
                else
                {
                    g_nr.passPendingSubmission[pass] = false;
                    g_nr.passCreateFailed[pass] = true;
                    LOG_ERROR("DLSS-NR: feature for pass {} failed to build; using {} ready pass(es)",
                              pass + 1, pass);
                }
            }

            if (deferredCreateOwner)
                DlssNr::ClearDeferredNrFeatureCreate(g_nrEpochSchedule);
            device->Release();
            return;
        }
    }

    // A deferred owner that had no creatable feature left (for example, because the ping-pong
    // allocation failed) must not leave the other isolated context latched forever.
    if (deferredCreateOwner)
        DlssNr::ClearDeferredNrFeatureCreate(g_nrEpochSchedule);

    // The upscaler has just written this, so it is a UAV. The model needs it readable.
    // Whether the buffer the upscaler just wrote is linear HDR or an already tone-mapped picture is not
    // something to assume: the game says so, in the flags it created its own DLSS feature with. Running
    // the colour transform over a frame that has already been through a tonemapper is pure damage, and
    // skipping it on one that has not leaves the model reading ordinary values as enormously bright.
    // EvaluateInternal has already combined the game's HDR flag with the authoritative output format.
    // That authority matters before SR: Color and Output may use different surface formats while still
    // representing the same frame colour space.
    const bool isHdrBuffer = frame.ColourIsLinearHdr;

    // Per stage, for the same reason as the guide report: NR1 and NR2 alternate every frame.
    static bool reportedHdrByStage[2] = {};
    static bool reportedHdrValueByStage[2] = {};
    const int hdrStage = frame.BeforeUpscale ? 0 : 1;

    if (!reportedHdrByStage[hdrStage] || reportedHdrValueByStage[hdrStage] != isHdrBuffer)
    {
        reportedHdrByStage[hdrStage] = true;
        reportedHdrValueByStage[hdrStage] = isHdrBuffer;
        LOG_INFO("DLSS-NR {} SR: the game's DLSS colour space is {} so the colour transform is {}",
                 frame.BeforeUpscale ? "before" : "after",
                 isHdrBuffer ? "linear HDR" : "already tone-mapped",
                 isHdrBuffer ? "on" : "off");
    }

    const bool haveCodec = IsInit();

    if (!haveCodec)
    {
        g_nr.failed = true;
        g_nr.reason = "the colour codec would not compile";
        LOG_ERROR("DLSS-NR unavailable: {}", g_nr.reason);
        device->Release();
        return;
    }

    // What the upscaler produces is linear HDR with an open-ended range; the model was trained on
    // finished, sRGB-encoded frames. The white point is what maps one to the other, and it is a property
    // of the game's exposure rather than a number worth asking anyone to guess: measured means of 0.065,
    // 1.8 and 185 have all been seen in this one game.
    ++g_frames;
    TickNrRetired();

    if (cfg.DlssNrAutoCapture.value_or_default() && !g_autoCaptureDone &&
        g_frames >= kAutoCaptureAfterFrames)
    {
        g_autoCaptureDone = true;

        // Capture records readback copies and resource barriers on the game's command list.  The
        // runtime layout may fall back to the legacy execution path for a stage, but the configured
        // layout still describes the resource topology that caused the split.  Guard on both so a
        // configured NR -> SR/RR -> NR pipeline can never enable capture merely because one runtime
        // context reports the legacy layout.
        const auto configuredPipeline = DlssNr::PipelineFromConfig(cfg);
        const bool captureRequiresIsolation = configuredPipeline.requiresStageIsolation ||
                                              activePipeline.requiresStageIsolation;
        static bool reportedCaptureTopology = false;
        if (!reportedCaptureTopology)
        {
            reportedCaptureTopology = true;
            const auto configuredText = cfg.DlssNrPipeline.has_value()
                ? cfg.DlssNrPipeline.value() : std::string { "<unset>" };
            LOG_INFO(
                "DLSS-NR capture topology: config='{}'; configured='{}' valid={} supported={} isolated={} "
                "before={} between={} after={}; active='{}' valid={} supported={} isolated={} before={} between={} after={}",
                configuredText, DlssNr::PipelineDescription(configuredPipeline), configuredPipeline.valid,
                configuredPipeline.runtimeSupported, configuredPipeline.requiresStageIsolation,
                configuredPipeline.beforeSr, configuredPipeline.betweenSrFg, configuredPipeline.afterFg,
                DlssNr::PipelineDescription(activePipeline), activePipeline.valid,
                activePipeline.runtimeSupported, activePipeline.requiresStageIsolation,
                activePipeline.beforeSr, activePipeline.betweenSrFg, activePipeline.afterFg);
        }
        if (captureRequiresIsolation)
        {
            LOG_WARN(
                "DLSS-NR automatic capture skipped for stage-isolated pipeline; configured='{}' active='{}'; "
                "capture is disabled on this command-list topology to avoid unsafe D3D12 copy/barrier commands",
                DlssNr::PipelineDescription(configuredPipeline),
                DlssNr::PipelineDescription(activePipeline));
        }
        else
        {
            DlssNr::RequestCapture(capture::kMaxFrames);
            LOG_INFO("DLSS-NR automatic capture requested after {} settled frames", kAutoCaptureAfterFrames);
        }
    }

    CheckCaptureTrigger();

    if (g_captureWriteAtFrame != 0 && g_frames >= g_captureWriteAtFrame)
    {
        g_captureWriteAtFrame = 0;
        const auto captureDir = Util::DllPath().remove_filename() / "dlssnr-capture";
        const auto written = g_capture.write(captureDir);

        if (!written.empty())
            LOG_INFO("DLSS-NR wrote matched before/after frames to {}", written);
    }

    // Paper white, and nothing else. The frame is divided by this and encoded, and the soft knee
    // above 0.75 takes whatever is left over.
    //
    // It used to be divided by a white point measured from the frame -- around 3 in Cyberpunk -- which
    // was right for the old composition, where the encode had to be inverted and highlights therefore
    // had to survive it. Under the composition this now uses it is actively wrong twice over: the
    // model is handed a picture three times darker than it should see, and the highlight branch is
    // defeated. That branch hands back `originalLuma - proxyLuma`, the headroom the proxy could not
    // represent -- it exists precisely because the proxy is meant to clip. Normalising the highlights
    // away first leaves it nothing to give back.

    ResTrack_Dx12::HookLateNrQueue(device);
    if (g_gpuTime == nullptr)
        g_gpuTime = std::make_unique<DlssNrGpuTime>(device, "total");

    if (g_ngxTime == nullptr)
        g_ngxTime = std::make_unique<DlssNrGpuTime>(device, "model");

    if (g_gpuTime != nullptr)
        g_gpuTime->Start(cmdList);

    // Copy just the live image, not the stale right/bottom margins. Do this only after model
    // creation/pending-submission early returns, and inside the measured GPU interval. The compact
    // texture lets every existing codec/compare/hold/capture path use unmodified pixel coordinates.
    ID3D12Resource* const gameColor = target;
    D3D12_RESOURCE_STATES preOriginalState = g_nr.preOriginalReady
        ? D3D12_RESOURCE_STATE_COPY_SOURCE
        : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const auto RestorePreOriginal = [&]()
    {
        if (preOriginalState != D3D12_RESOURCE_STATE_UNORDERED_ACCESS && g_nr.preOriginal != nullptr)
        {
            if (Barrier(cmdList, g_nr.preOriginal, preOriginalState,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                preOriginalState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
        if (preOriginalState == D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
            g_nr.preOriginalReady = false;
    };
    const auto FinishColor = [&](bool copyBack) -> bool
    {
        bool ok = true;
        if (cropColor)
        {
            if (copyBack)
            {
                ok = TransitionTarget(D3D12_RESOURCE_STATE_COPY_SOURCE);
                if (ok)
                    ok = Barrier(cmdList, gameColor, outputArrival, D3D12_RESOURCE_STATE_COPY_DEST);
                if (ok)
                {
                    DlssNr::CopyActiveColor(cmdList, gameColor, target, *active);
                    ok = Barrier(cmdList, gameColor, D3D12_RESOURCE_STATE_COPY_DEST, outputArrival);
                }
            }

            if (!TransitionTarget(D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                ok = false;
        }
        else if (!TransitionTarget(outputArrival))
        {
            ok = false;
        }
        return ok;
    };

    if (frame.BeforeUpscale)
    {
        // The resolve fallback for a Color texture without UAV support uses hdrCopy as its output and
        // then copies that result back. Preserve the original separately; hdrCopy is no longer an
        // untouched backup after that copy and cannot restore the game's input by itself.
        if (auto* original = EnsurePreUpscaleOriginal(device, gameColor); original != nullptr)
        {
            bool backupOk = TransitionTarget(D3D12_RESOURCE_STATE_COPY_SOURCE);
            if (backupOk)
                backupOk = Barrier(cmdList, original, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                   D3D12_RESOURCE_STATE_COPY_DEST);
            if (backupOk)
            {
                preOriginalState = D3D12_RESOURCE_STATE_COPY_DEST;
                DlssNr::CopyActiveColor(cmdList, original, gameColor, *active);
                backupOk = Barrier(cmdList, original, D3D12_RESOURCE_STATE_COPY_DEST,
                                   D3D12_RESOURCE_STATE_COPY_SOURCE);
                if (backupOk)
                    preOriginalState = D3D12_RESOURCE_STATE_COPY_SOURCE;
            }
            if (backupOk)
                backupOk = TransitionTarget(outputArrival);

            if (backupOk)
            {
                g_nr.preOriginalReady = true;
            }
            else
            {
                RestorePreOriginal();
                TransitionTarget(outputArrival);
                ReportSkipOnce("the pre-SR original Color backup could not be recorded");
                device->Release();
                return;
            }
        }
        else
        {
            ReportSkipOnce("the pre-SR original Color backup could not be created");
            device->Release();
            return;
        }
    }

    if (cropColor)
    {
        bool cropOk = TransitionTarget(D3D12_RESOURCE_STATE_COPY_SOURCE);
        bool activeCopyDest = false;
        if (cropOk)
            cropOk = Barrier(cmdList, g_nr.activeColor, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                             D3D12_RESOURCE_STATE_COPY_DEST);
        if (cropOk)
        {
            activeCopyDest = true;
            DlssNr::CopyActiveColor(cmdList, g_nr.activeColor, gameColor, *active);
            cropOk = TransitionTarget(outputArrival);
        }
        if (cropOk)
            cropOk = Barrier(cmdList, g_nr.activeColor, D3D12_RESOURCE_STATE_COPY_DEST,
                             D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        if (!cropOk)
        {
            if (targetState == D3D12_RESOURCE_STATE_COPY_SOURCE)
            {
                if (!TransitionTarget(outputArrival))
                    LOG_ERROR("DLSS-NR could not restore the target after the pre-SR crop failed");
            }
            if (activeCopyDest)
            {
                if (!Barrier(cmdList, g_nr.activeColor, D3D12_RESOURCE_STATE_COPY_DEST,
                             D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                {
                    LOG_ERROR("DLSS-NR could not restore the active Color scratch after the crop failed");
                    ParkNrResource(g_nr.activeColor);
                }
            }
            RestorePreOriginal();
            ReportSkipOnce("the pre-SR active Color crop could not be recorded");
            device->Release();
            return;
        }

        target = g_nr.activeColor;
        targetState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }

    // Fetch the game's exposure, where the game supplies one and the user asked for it.
    //
    // This used to measure the white point off the frame as well, over a 64x64 grid of tile
    // luminances. That is gone: the pass writes the frame it was measuring, so the divisor chased its
    // own output -- one Enshrouded session walked it from 0.010 to 97.910, and toggling NR at a fixed
    // spot read 41.31 off against 0.46 on. What remains dispatches a single thread to copy the game's
    // 1x1 exposure texture into tile 0. That is a courier, not a measurement, and cannot feed back.
    // Gated on the source the menu actually writes. This read the retired WhitePointFromExposure
    // flag while consumption keyed on WhitePointSource == 1, so choosing "the game's own exposure"
    // never dispatched the meter and the white point silently fell back to the slider.
    const uint32_t whitePointSource = cfg.DlssNrWhitePointSource.value_or_default();
    const bool automaticSelection = whitePointSource == 4;
    const bool exposureSettingOn = whitePointSource == 1 || whitePointSource == 2 || automaticSelection;

    // The readback ring carries values from either automatic source. A source switch must discard
    // entries queued for the previous source, otherwise the first frames of the new mode can consume
    // an old game-exposure or auto-exposure sample as if it belonged to the current mode.
    if (whitePointSource != g_nr.exposureReadbackSource)
    {
        g_nr.exposureReadbackSource = whitePointSource;
        InvalidateExposureMeter();
    }

    // Nothing held from before the option was switched off may survive switching it back on. See
    // InvalidateExposureMeter for what froze and why it read as a colour cast.
    if (exposureSettingOn && !g_nr.exposureSettingWasOn)
    {
        InvalidateExposureMeter();
        LOG_INFO("DLSS-NR exposure: option switched on, held reading discarded");
    }

    g_nr.exposureSettingWasOn = exposureSettingOn;

    const bool wantExposure = exposureSettingOn && frame.ExposureTexture != nullptr;

    if (g_nr.meter != nullptr && wantExposure)
    {
        DlssNrConstants meterParams {};
        meterParams.Mode = DlssNrMode_Meter;

        // One pixel. Only tile (0,0) is read back, and the tile-mean branch below it in the shader is
        // dead code the dispatch simply never reaches.
        meterParams.Width = 1;
        meterParams.Height = 1;

        // The exposure texture is an SRV. D3D12 is permissive about the equivalent layout, but
        // vkd3d-proton still translates these barriers into Vulkan image-layout transitions.
        ID3D12Resource* const exposure = (ID3D12Resource*) frame.ExposureTexture;
        const D3D12_RESOURCE_STATES exposureArrival = SanitizedConfiguredState(
            "Exposure", cfg.ExposureResourceBarrier.has_value(),
            cfg.ExposureResourceBarrier.has_value() ? cfg.ExposureResourceBarrier.value() : 0,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        const D3D12_RESOURCE_STATES priorTargetState = targetState;
        D3D12_RESOURCE_STATES exposureState = exposureArrival;
        bool meterOk = TransitionTarget(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (meterOk)
            meterOk = Barrier(cmdList, exposure, exposureArrival,
                              D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (meterOk)
            exposureState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if (meterOk)
            meterOk = DispatchPass(cmdList, meterParams, target, nullptr, nullptr, exposure, nullptr,
                                   g_nr.meter, nullptr);

        if (exposureState != exposureArrival)
        {
            if (Barrier(cmdList, exposure, exposureState, exposureArrival))
                exposureState = exposureArrival;
            else
                meterOk = false;
        }
        if (!TransitionTarget(priorTargetState))
            meterOk = false;

        if (meterOk && CopyMeterToReadback(cmdList, device, true))
            ConsumeMeterReadback();
    }

    g_nr.gamePreExposure = frame.PreExposure;

    // Automatic selection must not silently turn into a full-frame GPU meter when the game offers no
    // exposure texture. That meter adds two compute passes and several barriers every frame, and its
    // units are not guaranteed to match the game's HDR buffer. Source 2 remains an explicit opt-in.
    const bool automaticExposureSelected = whitePointSource == 2;
    bool usingAutoExposure = false;

    // Same-frame automatic exposure: raw linear HDR -> 64x64 exact tile means -> 1x1 exposure.
    // The CPU readback below is diagnostic only; Encode/Resolve consume the GPU texture directly.
    if (automaticExposureSelected && isHdrBuffer && g_nr.meter != nullptr &&
        g_nr.autoExposure != nullptr)
    {
        DlssNrConstants meterParams {};
        meterParams.Mode = DlssNrMode_AutoExposure;
        meterParams.Width = kDlssNrMeterGrid;
        meterParams.Height = kDlssNrMeterGrid;
        meterParams.ExposureSourceWidth = width;
        meterParams.ExposureSourceHeight = height;
        meterParams.PreExposure = frame.PreExposure;
        meterParams.AutoExposureShadowProtection =
            std::clamp(cfg.DlssNrAutoExposureShadowProtection.value_or_default(), 0.0f, 100.0f);

        const D3D12_RESOURCE_STATES priorTargetState = targetState;
        bool autoExposureOk = TransitionTarget(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        bool meterReadable = false;
        bool meterRestored = false;
        bool autoExposureRestored = false;
        if (autoExposureOk)
            autoExposureOk = DispatchPass(cmdList, meterParams, target, nullptr, nullptr, nullptr,
                                           nullptr, g_nr.meter, nullptr);
        if (autoExposureOk)
        {
            autoExposureOk = Barrier(cmdList, g_nr.meter, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            meterReadable = autoExposureOk;

            if (autoExposureOk && g_nr.autoExposureReadable)
            {
                autoExposureOk = Barrier(cmdList, g_nr.autoExposure,
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                         D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                if (autoExposureOk)
                    g_nr.autoExposureReadable = false;
            }

            DlssNrConstants exposureParams = meterParams;
            exposureParams.Width = 1;
            exposureParams.Height = 1;
            if (autoExposureOk)
                autoExposureOk = DispatchPass(cmdList, exposureParams, g_nr.meter, nullptr, nullptr,
                                               nullptr, nullptr, g_nr.autoExposure, nullptr);

            if (meterReadable)
            {
                if (Barrier(cmdList, g_nr.meter, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                            D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                {
                    meterReadable = false;
                    meterRestored = true;
                }
                else
                    autoExposureOk = false;
            }

            if (autoExposureOk)
            {
                if (Barrier(cmdList, g_nr.autoExposure, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                {
                    g_nr.autoExposureReadable = true;
                    autoExposureRestored = true;
                }
                else
                {
                    autoExposureOk = false;
                    g_nr.autoExposureReadable = false;
                }
            }

            if (!autoExposureOk)
            {
                // Stage 2 may have transitioned the result to UAV before failing. Keep the software
                // state conservative: a failed result is not readable and the next attempt must write it.
                g_nr.autoExposureReadable = false;
            }
        }

        if (meterReadable)
        {
            if (Barrier(cmdList, g_nr.meter, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                meterRestored = true;
            else
                autoExposureOk = false;
        }
        const bool targetRestored = TransitionTarget(priorTargetState);
        if (!targetRestored)
            autoExposureOk = false;

        usingAutoExposure = autoExposureOk && meterRestored && autoExposureRestored;
        if (usingAutoExposure && CopyAutoExposureToReadback(cmdList, frame.PreExposure))
            ConsumeMeterReadback();
    }

    uint32_t effectiveWhitePointSource = whitePointSource;
    bool automaticWhitePointFallback = false;
    if (automaticSelection)
    {
        if (frame.ExposureTexture != nullptr)
            effectiveWhitePointSource = 1;
        else if (usingAutoExposure || g_nr.autoExposureValue > 1e-6f)
            effectiveWhitePointSource = 2;
        else if (DlssNr::ExposureScan::AnchoredWhitePoint(
                     DlssNr::ExposureScan::BestValue(), cfg.DlssNrScanInverted.value_or_default(),
                     cfg.DlssNrScanTrim.value_or_default()) > 0.0f)
            effectiveWhitePointSource = 3;
        else
        {
            effectiveWhitePointSource = 0;
            automaticWhitePointFallback = true;
        }
    }

    static bool reportedAutomaticWhitePointFallback = false;
    if (automaticWhitePointFallback != reportedAutomaticWhitePointFallback)
    {
        reportedAutomaticWhitePointFallback = automaticWhitePointFallback;
        if (automaticWhitePointFallback)
            LOG_INFO("DLSS-NR auto white point unavailable; using manual paper white without a GPU meter");
    }

    float whitePoint = frame.WhitePointOverride > 0.0f
                           ? frame.WhitePointOverride
                           : ResolveWhitePoint(cfg, isHdrBuffer, effectiveWhitePointSource);

    // Zero-latency exposure (D3D12, source 1): when the game hands us a live exposure texture, the
    // white point is recomputed in-shader every frame from it (ExposurePreMul / exposure) instead of
    // the 3-4 frame CPU meter readback. whitePoint above still rides along in gWhitePoint as the
    // fallback the shader uses if the live sample is missing or absurd. Bound at t4 (InPrevEdit) below.
    ID3D12Resource* exposureTex = nullptr;
    uint32_t useGameExposure = 0;
    uint32_t useExposureWhitePoint = usingAutoExposure ? 1u : 0u;
    float exposurePreMul = 0.0f;

    if (effectiveWhitePointSource == 1 && frame.ExposureTexture != nullptr)
    {
        exposureTex = (ID3D12Resource*) frame.ExposureTexture;
        useGameExposure = 1;
        const float trim = std::clamp(cfg.DlssNrWhitePointTrim.value_or_default(), 0.25f, 4.0f);
        exposurePreMul = g_nr.gamePreExposure * trim;
    }

    if (usingAutoExposure)
        exposureTex = g_nr.autoExposure;

    // Frame hold. Freeze the encode's input so a live setting change re-renders the same frame. This
    // is self-contained on purpose: it copies the output aside on hold-on and copies it BACK over the
    // live output before the encode reads it while held, so the encode's own path and barriers below
    // are untouched and the default (hold off) is byte-identical. See design/frame-hold.md.
    //
    // `target` is UAV here (normalised at entry, restored by the meter block above). The held copy is
    // left in COPY_SOURCE after capture and stays there for every restore.
    {
        const bool hold = cfg.DlssNrHoldFrame.value_or_default();

        if (hold)
        {
            const D3D12_RESOURCE_DESC td = target->GetDesc();
            const bool needCapture = !g_nr.heldActive || g_nr.heldColor == nullptr ||
                                     (unsigned int) td.Width != g_nr.heldWidth ||
                                     td.Height != g_nr.heldHeight || td.Format != g_nr.heldFormat;

            if (needCapture)
            {
                // Hold-on (or the output changed shape under a hold): capture THIS frame, do not
                // restore -- target already holds the frame to freeze, and the pass runs on it.
                if (g_nr.heldColor != nullptr)
                    ParkNrResource(g_nr.heldColor);

                g_nr.heldColor = CreateScratch(device, td.Format, (unsigned int) td.Width, td.Height);

                if (g_nr.heldColor != nullptr)
                {
                    const D3D12_RESOURCE_STATES priorTargetState = targetState;
                    bool captureOk = TransitionTarget(D3D12_RESOURCE_STATE_COPY_SOURCE);
                    D3D12_RESOURCE_STATES heldState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                    if (captureOk)
                        captureOk = Barrier(cmdList, g_nr.heldColor,
                                            D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                            D3D12_RESOURCE_STATE_COPY_DEST);
                    if (captureOk)
                    {
                        heldState = D3D12_RESOURCE_STATE_COPY_DEST;
                        cmdList->CopyResource(g_nr.heldColor, target);
                        captureOk = Barrier(cmdList, g_nr.heldColor,
                                            D3D12_RESOURCE_STATE_COPY_DEST,
                                            D3D12_RESOURCE_STATE_COPY_SOURCE);
                        if (captureOk)
                            heldState = D3D12_RESOURCE_STATE_COPY_SOURCE;
                    }
                    if (!TransitionTarget(priorTargetState))
                        captureOk = false;

                    if (captureOk)
                    {
                        g_nr.heldActive = true;
                        g_nr.heldWidth = (unsigned int) td.Width;
                        g_nr.heldHeight = td.Height;
                        g_nr.heldFormat = td.Format;
                        g_nr.heldWhitePoint = whitePoint;
                    }
                    else
                    {
                        if (targetState == D3D12_RESOURCE_STATE_COPY_SOURCE)
                            TransitionTarget(priorTargetState);
                        if (heldState != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
                            Barrier(cmdList, g_nr.heldColor, heldState,
                                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                        ParkNrResource(g_nr.heldColor);
                        g_nr.heldActive = false;
                        RestorePreOriginal();
                        ReportSkipOnce("the held-frame capture could not be recorded");
                        device->Release();
                        return;
                    }
                }
            }
            else
            {
                // Held: restore the frozen frame onto the live output before the encode reads it.
                const D3D12_RESOURCE_STATES priorTargetState = targetState;
                bool restoreOk = TransitionTarget(D3D12_RESOURCE_STATE_COPY_DEST);
                if (restoreOk)
                    cmdList->CopyResource(target, g_nr.heldColor);
                if (!TransitionTarget(priorTargetState))
                    restoreOk = false;
                if (!restoreOk)
                {
                    RestorePreOriginal();
                    ReportSkipOnce("the held-frame restore could not be recorded");
                    device->Release();
                    return;
                }
            }

            // Suspend white-point measurement while held: use the snapshot so it cannot drift and
            // confound the comparison. (No-op on the capture frame, where the snapshot IS whitePoint.)
            if (g_nr.heldActive)
                whitePoint = g_nr.heldWhitePoint;
        }
        else if (g_nr.heldActive)
        {
            // Released: let go of the frozen frame and resume live input next frame.
            if (g_nr.heldColor != nullptr)
                ParkNrResource(g_nr.heldColor);
            g_nr.heldActive = false;
        }
    }

    DlssNrConstants encodeParams {};
    encodeParams.Mode = DlssNrMode_Encode;
    // A frame that is already display-referred is handed over untouched: the encode becomes a copy and
    // the resolve adds the model's edit back at full scale.
    encodeParams.Passthrough = isHdrBuffer ? 0u : 1u;
    encodeParams.WhitePoint = whitePoint;
    encodeParams.UseGameExposure = useGameExposure;
    encodeParams.ExposurePreMul = exposurePreMul;
    encodeParams.PreExposure = frame.PreExposure;
    encodeParams.AutoExposureShadowProtection =
        std::clamp(cfg.DlssNrAutoExposureShadowProtection.value_or_default(), 0.0f, 100.0f);
    FillAutoExposureTrimConstants(encodeParams, cfg);
    encodeParams.UseExposureWhitePoint = useExposureWhitePoint;
    encodeParams.ReversibleMode = cfg.DlssNrReversibleMode.value_or_default();
    // Match only takes effect once a fit exists; until then the table is empty and the shader would
    // read a curve of zeros, so it falls back to the plain proxy.
    encodeParams.Width = width;
    encodeParams.Height = height;

    // Below full resolution the model is shown a filtered shrink of the proxy; the edit it returns is
    // enlarged during the resolve while the frame underneath stays full size and untouched.
    ID3D12Resource* modelInput = g_nr.colorCopy;
    bool colorCopyReadable = false;
    bool hdrCopyReadable = false;
    bool colorSmallReadable = false;

    const auto restoreEncodedSurfaces = [&]() -> bool
    {
        bool ok = true;
        if (colorSmallReadable)
        {
            if (Barrier(cmdList, g_nr.colorSmall, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                colorSmallReadable = false;
            else
                ok = false;
        }
        if (colorCopyReadable)
        {
            if (Barrier(cmdList, g_nr.colorCopy, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                colorCopyReadable = false;
            else
                ok = false;
        }
        if (hdrCopyReadable)
        {
            if (Barrier(cmdList, g_nr.hdrCopy, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                hdrCopyReadable = false;
            else
                ok = false;
        }
        return ok;
    };

    const auto AbortEncodedFrame = [&](const char* reason)
    {
        restoreEncodedSurfaces();
        FinishColor(false);
        RestorePreOriginal();
        ReportSkipOnce(reason);
        device->Release();
    };

    bool encodeOk = TransitionTarget(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    if (encodeOk)
        encodeOk = DispatchPass(cmdList, encodeParams, target, nullptr, nullptr, nullptr, exposureTex,
                                 g_nr.colorCopy, g_nr.hdrCopy);

    if (encodeOk && targetSupportsUav && !TransitionTarget(D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
        encodeOk = false;
    if (!encodeOk)
    {
        AbortEncodedFrame("the DLSS-NR encode command could not be recorded");
        return;
    }

    // The transitions double as the wait for the encode's writes.
    if (!Barrier(cmdList, g_nr.colorCopy, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
    {
        AbortEncodedFrame("the DLSS-NR colour carrier could not become readable");
        return;
    }
    colorCopyReadable = true;
    // Measure the buffer's scale from the copy the encode just kept -- untouched, so there is no path
    // (Calibration pass removed: it produced only a menu suggestion nothing consumed, at the cost
    // of a 4096-thread dispatch, a readback and an nth_element every frame.)

    if (!Barrier(cmdList, g_nr.hdrCopy, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
    {
        AbortEncodedFrame("the DLSS-NR HDR carrier could not become readable");
        return;
    }
    hdrCopyReadable = true;

    if (reduced && g_nr.colorSmall != nullptr)
    {
        bool built = false;

        if (workScale > 1.0f)
        {
            // Supersample: enlarge the proxy to the larger working size with a real upscaling filter
            // (the Output Scaling upsampler) so the model sees a clean super-native input, rather than
            // the box minifier which only makes sense going down. colorCopy is NON_PIXEL_SHADER_RESOURCE
            // from the encode (SRV-ready); colorSmall is UNORDERED_ACCESS from last frame's resolve.
            // (Re)build the supersample scalers when missing or when the NR downscaler changed (the
            // filter is baked at construction). Both use NR's own DlssNrScalingDownscaler, independent
            // of Output Scaling, so the two can run different filters at once. superDown is built here
            // and used after the model (the down-leg below).
            const Scaler nrScaler = cfg.DlssNrScalingDownscaler.value_or_default();
            if (g_nr.nrScaler != nrScaler)
            {
                if (g_nr.superUp != nullptr)   { delete g_nr.superUp;   g_nr.superUp = nullptr; }
                if (g_nr.superDown != nullptr) { delete g_nr.superDown; g_nr.superDown = nullptr; }
                g_nr.nrScaler = nrScaler;
            }
            if (g_nr.superUp == nullptr)
                g_nr.superUp = new OS_Dx12("DLSS-NR supersample up", device, true, nrScaler);
            if (g_nr.superDown == nullptr)
                g_nr.superDown = new OS_Dx12("DLSS-NR supersample down", device, false, nrScaler);

            if (g_nr.superUp != nullptr &&
                g_nr.superUp->Dispatch(cmdList, g_nr.colorCopy, g_nr.colorSmall))
            {
                if (Barrier(cmdList, g_nr.colorSmall, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                {
                    colorSmallReadable = true;
                    built = true;
                }
                else
                {
                    AbortEncodedFrame("the DLSS-NR supersample output could not become readable");
                    return;
                }
            }
        }

        if (!built)
        {
            if (workScale > 1.0f)
            {
                // Wanted to supersample but the upscaler was not available -- warn once; the box path
                // below can only enlarge blockily, so the user should know the clean path is off.
                static bool warnedSuper = false;
                if (!warnedSuper)
                {
                    warnedSuper = true;
                    LOG_WARN("DLSS-NR supersample: upscaler unavailable, falling back to a blocky enlarge.");
                }
            }

            // Sub-native (or the upsampler could not be built): box-resample the proxy to the work size.
            DlssNrConstants down {};
            down.Mode = DlssNrMode_Downsample;
            down.Width = workWidth;
            down.Height = workHeight;
            if (!DispatchPass(cmdList, down, modelInput, nullptr, nullptr, nullptr, nullptr,
                              g_nr.colorSmall, nullptr) ||
                !Barrier(cmdList, g_nr.colorSmall, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
            {
                AbortEncodedFrame("the DLSS-NR working-size resample could not be recorded");
                return;
            }
            colorSmallReadable = true;
        }

        modelInput = g_nr.colorSmall;
    }

    // Read the exposure scan's candidates on the pass's own command list, once a frame.
    DlssNr::ExposureScan::Tick(device, cmdList);

    const D3D12_RESOURCE_STATES depthArrival = SanitizedConfiguredState(
        "Depth", cfg.DepthResourceBarrier.has_value(),
        cfg.DepthResourceBarrier.has_value() ? cfg.DepthResourceBarrier.value() : 0,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    const D3D12_RESOURCE_STATES motionArrival = SanitizedConfiguredState(
        "MotionVector", cfg.MVResourceBarrier.has_value(),
        cfg.MVResourceBarrier.has_value() ? cfg.MVResourceBarrier.value() : 0,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    ID3D12Resource* depthIn = ReadableGuide(device, cmdList, depth, &g_nr.depthClone, depthArrival);
    ID3D12Resource* motionIn = ReadableGuide(device, cmdList, motion, &g_nr.motionClone, motionArrival);

    bool depthCloneReadable = depthIn != nullptr && depthIn != depth;
    bool motionCloneReadable = motionIn != nullptr && motionIn != motion;

    // Typed guides are read directly, so the clone helper did not transition them. Restore the
    // actual resources touched by this frame, including a clone created before the other guide failed.
    const bool depthPassedThrough = depthIn == depth;
    const bool motionPassedThrough = motionIn == motion;
    bool depthModelReadable = false;
    bool motionModelReadable = false;
    const auto restoreGuideClones = [&]() -> bool
    {
        bool ok = true;
        if (depthCloneReadable)
        {
            if (!Barrier(cmdList, depthIn, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                         D3D12_RESOURCE_STATE_COPY_DEST))
                ok = false;
            else
                depthCloneReadable = false;
        }
        if (motionCloneReadable)
        {
            if (!Barrier(cmdList, motionIn, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                         D3D12_RESOURCE_STATE_COPY_DEST))
                ok = false;
            else
                motionCloneReadable = false;
        }
        return ok;
    };
    const auto restoreGuides = [&]() -> bool
    {
        bool ok = restoreGuideClones();
        if (depthModelReadable)
        {
            if (Barrier(cmdList, depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, depthArrival))
                depthModelReadable = false;
            else
                ok = false;
        }
        if (motionModelReadable)
        {
            if (Barrier(cmdList, motion, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, motionArrival))
                motionModelReadable = false;
            else
                ok = false;
        }
        return ok;
    };

    if (depthIn == nullptr || motionIn == nullptr)
    {
        g_nr.failed = true;
        g_nr.reason = "the game's depth or motion vectors could not be made readable";
        LOG_ERROR("DLSS-NR unavailable: {}", g_nr.reason);
        FinishColor(false);
        RestorePreOriginal();
        restoreEncodedSurfaces();
        restoreGuides();
        device->Release();
        return;
    }

    if (depthPassedThrough)
    {
        if (Barrier(cmdList, depth, depthArrival, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
            depthModelReadable = true;
    }
    if (motionPassedThrough)
    {
        if (Barrier(cmdList, motion, motionArrival, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
            motionModelReadable = true;
    }

    if ((depthPassedThrough && !depthModelReadable) || (motionPassedThrough && !motionModelReadable))
    {
        g_nr.failed = true;
        g_nr.reason = "the game's depth or motion vectors could not be transitioned for DLSS-NR";
        LOG_ERROR("DLSS-NR unavailable: {}", g_nr.reason);
        FinishColor(false);
        RestorePreOriginal();
        restoreEncodedSurfaces();
        restoreGuides();
        device->Release();
        return;
    }

    bool guideUpscaleDepthUav = false;
    bool guideUpscaleMotionUav = false;
    bool guideUpscaleDepthReadable = false;
    bool guideUpscaleMotionReadable = false;

    const auto restoreGuideUpscaleOutputs = [&]() -> bool
    {
        bool ok = true;
        if (guideUpscaleDepthUav && g_nr.depthUpscaled != nullptr)
        {
            if (Barrier(cmdList, g_nr.depthUpscaled, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
            {
                guideUpscaleDepthUav = false;
                guideUpscaleDepthReadable = true;
            }
            else
            {
                ok = false;
            }
        }
        if (guideUpscaleMotionUav && g_nr.motionUpscaled != nullptr)
        {
            if (Barrier(cmdList, g_nr.motionUpscaled, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
            {
                guideUpscaleMotionUav = false;
                guideUpscaleMotionReadable = true;
            }
            else
            {
                ok = false;
            }
        }
        return ok;
    };

    const auto runGuideUpscale = [&](ID3D12Resource*& outputResource, ID3D12Resource* sourceResource,
                                     DXGI_FORMAT outputFormat,
                                     const DlssNrGuideUpscaleConstants& constants,
                                     ID3D12PipelineState* pipeline, bool& outputUav,
                                     bool& outputReadable, unsigned int targetWidth,
                                     unsigned int targetHeight) -> bool
    {
        bool created = false;
        if (!EnsureGuideUpscaleResource(device, outputResource, targetWidth, targetHeight, outputFormat, created))
            return false;

        if (!created &&
            !Barrier(cmdList, outputResource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
        {
            // The resource state is no longer trustworthy after a failed transition. Do not let a
            // later Auto retry reuse it as if it were still readable.
            ParkNrResource(outputResource);
            outputUav = false;
            outputReadable = false;
            return false;
        }

        outputUav = true;
        outputReadable = false;
        if (!DispatchGuidePass(cmdList, constants, sourceResource, outputResource, pipeline))
        {
            if (!Barrier(cmdList, outputResource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                ParkNrResource(outputResource);
            outputUav = false;
            return false;
        }

        if (!Barrier(cmdList, outputResource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
        {
            // Do not carry a resource whose state is no longer known into the next frame.
            ParkNrResource(outputResource);
            outputUav = false;
            return false;
        }

        outputUav = false;
        outputReadable = true;
        return true;
    };

    if (postSr && activeGuideMode == DlssNrPostSrGuideMode::Upscale && guideMismatch)
    {
        // The source guides are already readable here. B creates output-sized typed UAVs, samples the
        // active source subrect explicitly, then leaves both private outputs in the model's readable
        // state. The source MV values are not changed in the shader; the host adjusts MV_Scale once.
        const auto depthSourceDesc = depthIn->GetDesc();
        const auto motionSourceDesc = motionIn->GetDesc();
        const DXGI_FORMAT depthFormat = GuideUpscaleUavFormat(device, depthSourceDesc.Format, false, "depth");
        const DXGI_FORMAT motionFormat = GuideUpscaleUavFormat(device, motionSourceDesc.Format, true, "motion");
        if (depthFormat == DXGI_FORMAT_UNKNOWN || motionFormat == DXGI_FORMAT_UNKNOWN)
        {
            // Auto can recover from an unavailable B pass without poisoning the session. C is valid
            // only when MVLowRes is advertised; otherwise A is the strict and safe result (which will
            // skip this mismatched frame below).
            if (configuredGuideMode == DlssNrPostSrGuideMode::Auto && frame.MotionVectorsLowResolution)
            {
                activeGuideMode = DlssNrPostSrGuideMode::LowResolution;
                commitGuideStrategy(activeGuideMode);
                LOG_WARN("DLSS-NR Auto: guide upscale unavailable; falling back to low-resolution guide mapping");
            }
            else
            {
                activeGuideMode = DlssNrPostSrGuideMode::Native;
                commitGuideStrategy(activeGuideMode);
                if (!restoreGuides())
                    LOG_WARN("DLSS-NR guide upscale format check could not restore all guide resource states");
                FinishColor(false);
                RestorePreOriginal();
                restoreEncodedSurfaces();
                LOG_WARN("DLSS-NR post-SR guide upscale skipped: canonical typed UAV format unavailable");
                device->Release();
                return;
            }
        }

        if (depthFormat != DXGI_FORMAT_UNKNOWN && motionFormat != DXGI_FORMAT_UNKNOWN)
        {
        DlssNrGuideUpscaleConstants depthConstants {};
        depthConstants.SourceWidth = static_cast<uint32_t>(depthSourceDesc.Width);
        depthConstants.SourceHeight = static_cast<uint32_t>(depthSourceDesc.Height);
        depthConstants.SourceBaseX = depthBaseX;
        depthConstants.SourceBaseY = depthBaseY;
        depthConstants.SourceActiveWidth = guideWidth;
        depthConstants.SourceActiveHeight = guideHeight;
        depthConstants.TargetWidth = width;
        depthConstants.TargetHeight = height;
        depthConstants.DepthInverted = g_nr.guideDepthInverted ? 1u : 0u;

        DlssNrGuideUpscaleConstants motionConstants = depthConstants;
        motionConstants.SourceWidth = static_cast<uint32_t>(motionSourceDesc.Width);
        motionConstants.SourceHeight = static_cast<uint32_t>(motionSourceDesc.Height);
        motionConstants.SourceBaseX = motionBaseX;
        motionConstants.SourceBaseY = motionBaseY;
        motionConstants.SourceActiveWidth = motionWidth;
        motionConstants.SourceActiveHeight = motionHeight;

        const bool depthOk = runGuideUpscale(g_nr.depthUpscaled, depthIn, depthFormat, depthConstants,
                                             _guideDepthPipelineState,
                                             guideUpscaleDepthUav, guideUpscaleDepthReadable, width, height);
        const bool motionOk = depthOk &&
            runGuideUpscale(g_nr.motionUpscaled, motionIn, motionFormat, motionConstants,
                            _guideMotionPipelineState, guideUpscaleMotionUav,
                            guideUpscaleMotionReadable, width, height);

        g_nr.guideUpscaleDepthFailed = !depthOk;
        g_nr.guideUpscaleMotionFailed = !motionOk;
        if (!depthOk || !motionOk)
        {
            restoreGuideUpscaleOutputs();
            if (configuredGuideMode == DlssNrPostSrGuideMode::Auto && frame.MotionVectorsLowResolution)
            {
                // B failed after recording only private work. Keep the original readable guides and
                // continue this same dispatch through C rather than dropping NR2 for the frame.
                activeGuideMode = DlssNrPostSrGuideMode::LowResolution;
                commitGuideStrategy(activeGuideMode);
                g_nr.guideUpscaleDepthFailed = false;
                g_nr.guideUpscaleMotionFailed = false;
                LOG_WARN("DLSS-NR Auto: guide upscale failed (depth {}, motion {}); "
                         "falling back to low-resolution guide mapping",
                         depthOk ? "ok" : "failed", motionOk ? "ok" : "failed");
            }
            else
            {
                // Explicit B remains a safe skip. Auto reaches this branch only when C is not
                // contractually available, so A is represented by the strict mismatch skip below.
                activeGuideMode = DlssNrPostSrGuideMode::Native;
                commitGuideStrategy(activeGuideMode);
                if (!restoreGuides())
                    LOG_WARN("DLSS-NR guide upscale failure could not restore all guide resource states");
                FinishColor(false);
                RestorePreOriginal();
                restoreEncodedSurfaces();
                LOG_WARN("DLSS-NR post-SR guide upscale skipped: depth pass {}, motion pass {}",
                         depthOk ? "ok" : "failed", motionOk ? "ok" : "failed");
                device->Release();
                return;
            }
        }

        if (activeGuideMode == DlssNrPostSrGuideMode::Upscale)
        {
        depthIn = g_nr.depthUpscaled;
        motionIn = g_nr.motionUpscaled;
        guideWidth = width;
        guideHeight = height;
        motionWidth = width;
        motionHeight = height;
        depthBaseX = 0;
        depthBaseY = 0;
        motionBaseX = 0;
        motionBaseY = 0;
        g_nr.guideUpscaleWidth = width;
        g_nr.guideUpscaleHeight = height;
        g_nr.guideWidth = width;
        g_nr.guideHeight = height;
        // Vectors keep the game's values on the upscaled grid, where the same motion spans
        // target/source times as many pixels -- so the scale grows by that ratio. This used
        // source/target, leaving vectors 2.25x short at a 66% render scale.
        g_nr.guideMvScaleX = frame.MvScaleX *
            (sourceMotionWidth != 0 ? static_cast<float>(motionWidth) / static_cast<float>(sourceMotionWidth) : 1.0f);
        g_nr.guideMvScaleY = frame.MvScaleY *
            (sourceMotionHeight != 0 ? static_cast<float>(motionHeight) / static_cast<float>(sourceMotionHeight) : 1.0f);

        // Once per geometry change, not once per frame.
        static unsigned int loggedUpscale[8] = {};
        const unsigned int upscaleNow[8] = { sourceGuideWidth, sourceGuideHeight, guideWidth, guideHeight,
                                             sourceMotionWidth, sourceMotionHeight, motionWidth, motionHeight };
        if (std::memcmp(loggedUpscale, upscaleNow, sizeof(upscaleNow)) != 0)
        {
            std::memcpy(loggedUpscale, upscaleNow, sizeof(upscaleNow));
            LOG_INFO("DLSS-NR post-SR guide upscale: depth {}x{} -> {}x{}, motion {}x{} -> {}x{}, "
                     "MV scale {:.6f} x {:.6f}",
                     sourceGuideWidth, sourceGuideHeight, guideWidth, guideHeight, sourceMotionWidth,
                     sourceMotionHeight, motionWidth, motionHeight, g_nr.guideMvScaleX,
                     g_nr.guideMvScaleY);
        }
        }
        }
    }

    // 亚原生工作尺寸（MatchGuides）：将深度和运动引导图重采样至模型工作尺寸，保持与输入颜色像素级对齐
    bool matchedGuides = false;
    const bool needMatchGuides = reduced && workWidth < width && cfg.DlssNrMatchGuides.value_or_default() &&
                                 (guideWidth != workWidth || guideHeight != workHeight ||
                                  motionWidth != workWidth || motionHeight != workHeight ||
                                  depthBaseX != 0 || depthBaseY != 0 || motionBaseX != 0 || motionBaseY != 0);
    if (needMatchGuides && _guideDepthPipelineState != nullptr && _guideMotionPipelineState != nullptr)
    {
        const auto depthSourceDesc = depthIn->GetDesc();
        const auto motionSourceDesc = motionIn->GetDesc();
        const DXGI_FORMAT depthFormat = GuideUpscaleUavFormat(device, depthSourceDesc.Format, false, "depth");
        const DXGI_FORMAT motionFormat = GuideUpscaleUavFormat(device, motionSourceDesc.Format, true, "motion");
        if (depthFormat != DXGI_FORMAT_UNKNOWN && motionFormat != DXGI_FORMAT_UNKNOWN)
        {
            DlssNrGuideUpscaleConstants depthConstants {};
            depthConstants.SourceWidth = static_cast<uint32_t>(depthSourceDesc.Width);
            depthConstants.SourceHeight = static_cast<uint32_t>(depthSourceDesc.Height);
            depthConstants.SourceBaseX = depthBaseX;
            depthConstants.SourceBaseY = depthBaseY;
            depthConstants.SourceActiveWidth = guideWidth;
            depthConstants.SourceActiveHeight = guideHeight;
            depthConstants.TargetWidth = workWidth;
            depthConstants.TargetHeight = workHeight;
            depthConstants.DepthInverted = g_nr.guideDepthInverted ? 1u : 0u;

            DlssNrGuideUpscaleConstants motionConstants = depthConstants;
            motionConstants.SourceWidth = static_cast<uint32_t>(motionSourceDesc.Width);
            motionConstants.SourceHeight = static_cast<uint32_t>(motionSourceDesc.Height);
            motionConstants.SourceBaseX = motionBaseX;
            motionConstants.SourceBaseY = motionBaseY;
            motionConstants.SourceActiveWidth = motionWidth;
            motionConstants.SourceActiveHeight = motionHeight;

            bool smallDepthUav = false;
            bool smallMotionUav = false;
            bool smallDepthReadable = false;
            bool smallMotionReadable = false;
            const bool depthOk = runGuideUpscale(g_nr.depthSmall, depthIn, depthFormat, depthConstants,
                                                 _guideDepthPipelineState, smallDepthUav, smallDepthReadable,
                                                 workWidth, workHeight);
            const bool motionOk = depthOk &&
                runGuideUpscale(g_nr.motionSmall, motionIn, motionFormat, motionConstants,
                                _guideMotionPipelineState, smallMotionUav, smallMotionReadable,
                                workWidth, workHeight);
            if (depthOk && motionOk)
            {
                depthIn = g_nr.depthSmall;
                motionIn = g_nr.motionSmall;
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

        static unsigned int loggedMatchW = 0, loggedMatchH = 0, loggedSrcW = 0;
        if (matchedGuides && (loggedMatchW != workWidth || loggedMatchH != workHeight || loggedSrcW != width))
        {
            loggedMatchW = workWidth;
            loggedMatchH = workHeight;
            loggedSrcW = width;
            LOG_INFO("DLSS-NR guides matched to working size: depth and motion {}x{} for {}x{} model (frame {}x{})",
                     workWidth, workHeight, workWidth, workHeight, width, height);
        }
    }

    // 依据模型实际读取的运动纹理尺寸与游戏原始测量基准尺寸计算 MV 缩放（RenderMotionScale）
    const bool renderMotionScale = cfg.DlssNrRenderMotionScale.value_or_default();
    float effectiveMvScaleX = 1.0f;
    float effectiveMvScaleY = 1.0f;
    if (!renderMotionScale)
    {
        const float mvToWorkX = width != 0 ? (float) workWidth / (float) width : 1.0f;
        const float mvToWorkY = height != 0 ? (float) workHeight / (float) height : 1.0f;
        effectiveMvScaleX = g_nr.guideMvScaleX * mvToWorkX;
        effectiveMvScaleY = g_nr.guideMvScaleY * mvToWorkY;
    }
    else
    {
        const unsigned int mvRefW = frame.MotionVectorsLowResolution
                                        ? (frame.RenderSubrectWidth != 0 ? frame.RenderSubrectWidth : width)
                                        : (frame.OutputWidth != 0 ? frame.OutputWidth : width);
        const unsigned int mvRefH = frame.MotionVectorsLowResolution
                                        ? (frame.RenderSubrectHeight != 0 ? frame.RenderSubrectHeight : height)
                                        : (frame.OutputHeight != 0 ? frame.OutputHeight : height);
        const float ratioX = mvRefW != 0 ? static_cast<float>(motionWidth) / static_cast<float>(mvRefW) : 1.0f;
        const float ratioY = mvRefH != 0 ? static_cast<float>(motionHeight) / static_cast<float>(mvRefH) : 1.0f;
        effectiveMvScaleX = frame.MvScaleX * ratioX;
        effectiveMvScaleY = frame.MvScaleY * ratioY;

        static unsigned int loggedRefW = 0, loggedGuideW = 0, loggedWorkW = 0;
        if (loggedRefW != mvRefW || loggedGuideW != motionWidth || loggedWorkW != workWidth)
        {
            loggedRefW = mvRefW;
            loggedGuideW = motionWidth;
            loggedWorkW = workWidth;
            LOG_INFO("DLSS-NR model motion scale {:.1f} x {:.1f}: game scale {} x {} measured against {}x{} ({}), "
                     "motion texture {}x{} ({}), model {}x{}",
                     effectiveMvScaleX, effectiveMvScaleY, frame.MvScaleX, frame.MvScaleY, mvRefW, mvRefH,
                     frame.MotionVectorsLowResolution ? "render size, low-res vectors" : "output size",
                     motionWidth, motionHeight, matchedGuides ? "matched to working size" : "active region",
                     workWidth, workHeight);
        }
    }

    SetExtras(cfg, nullptr, nullptr, 0, 0, 0, 0);

    // The proxy path, when asked for. Same inputs, same model -- the difference is who calls it.
    //
    // Nothing falls back automatically. A silent fallback would mean never finding out the proxy
    // path was broken: the picture would look right either way, because the forwarder would be
    // quietly doing the work.
    if (cfg.DlssNrUseProxy.value_or_default())
    {
        const unsigned int proxyResult = DlssNr::Proxy::Run(
            cmdList, device, modelInput, depthIn, motionIn, g_nr.output, workWidth, workHeight,
            guideWidth, guideHeight, motionWidth, motionHeight, depthBaseX, depthBaseY,
            motionBaseX, motionBaseY, g_nr.guideDepthInverted, g_nr.reset,
            effectiveMvScaleX, effectiveMvScaleY);

        g_nr.reset = false;

        if (proxyResult != 1)
        {
            g_nr.failed = true;
            g_nr.reason = "the proxy path could not run the model";
            LOG_ERROR("DLSS-NR (proxy): evaluate returned 0x{:X} ({}), disabling for this session",
                      proxyResult, NgxResultName(proxyResult));
        }

        if (!restoreGuides())
            LOG_WARN("DLSS-NR proxy path could not restore all guide resource states");
        FinishColor(false);
        RestorePreOriginal();
        restoreEncodedSurfaces();
        device->Release();
        return;
    }

    if (g_ngxTime != nullptr)
        g_ngxTime->Start(cmdList);

    // Count only a contiguous set of ready, separate feature histories. A failed extra creation never
    // falls back to reusing the main feature: that tells one temporal model several frames elapsed in
    // one game frame and makes its history fight the later layers.
    unsigned int effectivePasses = 0;
    for (unsigned int localPass = 0; localPass < requestedPasses; ++localPass)
    {
        const unsigned int pass = passOffset + localPass;
        const bool missing = pass == 0 ? g_nr.feature == nullptr : g_nr.passFeature[pass] == nullptr;
        const bool pending = pass > 0 && g_nr.passPendingSubmission[pass];
        if (missing || pending)
            break;
        ++effectivePasses;
    }

    {
        static unsigned int loggedConfigured = 0;
        static unsigned int loggedEffective = 0;
        if (loggedConfigured != configuredPasses || loggedEffective != effectivePasses)
        {
            loggedConfigured = configuredPasses;
            loggedEffective = effectivePasses;
            LOG_INFO("DLSS-NR model passes: configured {}, effective {}", configuredPasses,
                     effectivePasses);
        }
    }

    // Encode happened once above. Keep that base proxy immutable and ping-pong only model answers:
    //   pass 0: base -> A, pass 1: A -> B, pass 2: B -> A.
    // The final answer is resolved once against the original base, so matched-residual transfer is the
    // cumulative final-minus-base edit and colour/transfer controls are not compounded.
    ID3D12Resource* passInput = modelInput;
    ID3D12Resource* passOutput = g_nr.output;
    ID3D12Resource* finalAnswer = nullptr;
    bool outputReadable = false;
    bool scratchReadable = false;

    const auto MakeModelReadable = [&](ID3D12Resource* resource) -> bool
    {
        bool& readable = resource == g_nr.output ? outputReadable : scratchReadable;
        if (!readable)
        {
            if (!Barrier(cmdList, resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                return false;
            readable = true;
        }
        return true;
    };

    const auto MakeModelWritable = [&](ID3D12Resource* resource) -> bool
    {
        bool& readable = resource == g_nr.output ? outputReadable : scratchReadable;
        if (readable)
        {
            if (!Barrier(cmdList, resource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                         D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                return false;
            readable = false;
        }
        return true;
    };

    int result = NVSDK_NGX_Result_Success;
    if (effectivePasses > 0)
    {
        // Record the barrier before the first real EvaluateFeature call. A later isolated context
        // that discovers a rebuild in this submission epoch must defer its CreateFeature to the next
        // epoch rather than append creation after an already-evaluated context.
        DlssNr::MarkNrEvaluationStarted(g_nrEpochSchedule, frame.SubmissionEpoch);
    }

    for (unsigned int localPass = 0; localPass < effectivePasses && result == NVSDK_NGX_Result_Success;
         ++localPass)
    {
        const unsigned int pass = passOffset + localPass;
        void* const passFeature = pass == 0 ? g_nr.feature : g_nr.passFeature[pass];
        const bool passReset = g_nr.reset || (pass > 0 && g_nr.passNeedsReset[pass]);
        const auto& tuning = g_nr.builtPassTuning[pass];

        if (!MakeModelWritable(passOutput))
        {
            LOG_ERROR("DLSS-NR could not make model pass output writable");
            result = NVSDK_NGX_Result_Fail;
            break;
        }
        result = g_nr.evaluate(
            cmdList, passFeature, g_nr.capabilityParams, passInput, depthIn, motionIn, passOutput,
            workWidth, workHeight, guideWidth, guideHeight, motionWidth, motionHeight,
            depthBaseX, depthBaseY, motionBaseX, motionBaseY, g_nr.guideDepthInverted ? 1 : 0,
            passReset ? 1 : 0, tuning.intensity,
            (int) g_nr.builtStyle[pass], tuning.structure,
            tuning.tone, tuning.skin,
            tuning.autoMask ? 1 : 0, effectiveMvScaleX,
            effectiveMvScaleY);

        if (result != NVSDK_NGX_Result_Success)
            break;

        if (pass > 0)
            g_nr.passNeedsReset[pass] = false;

        finalAnswer = passOutput;
        if (!MakeModelReadable(finalAnswer))
        {
            LOG_ERROR("DLSS-NR could not make model pass output readable");
            result = NVSDK_NGX_Result_Fail;
            break;
        }

        if (localPass + 1 < effectivePasses)
        {
            passInput = finalAnswer;
            passOutput = passOutput == g_nr.output ? g_nr.passScratch : g_nr.output;
        }
    }

    if (g_ngxTime != nullptr)
        g_ngxTime->End(cmdList);

    g_nr.reset = false;

    g_nr.tuningTransition.Advance(frame.SubmissionEpoch);

    // Supersampling probe: report the model working ABOVE native so a test log tells us whether NGX even
    // accepts a super-native evaluate and what it returns. Once per working-size change, or on any error.
    if (workWidth > width || workHeight > height)
    {
        static unsigned int lastSuper = 0;
        if (lastSuper != workWidth || result != 1)
        {
            lastSuper = workWidth;
            LOG_INFO("DLSS-NR SUPERSAMPLE: model at {}x{} = {:.2f}x native {}x{}, evaluate result {} ({})",
                     workWidth, workHeight, (float) workWidth / (float) width, width, height, result,
                     NgxResultName((unsigned int) result));
        }
    }

    // Once, a few seconds in, so it lands after the values have been written at least once.
    static bool tuningReported = false;

    if (!tuningReported && g_frames > 240)
    {
        tuningReported = true;

        // This checks the parameter table, not whether the neural network uses a
        // setting. Multipass leaves the final pass's values in this shared table.
        auto report = [](const char* name, float wrote)
        {
            float value = 0.0f;
            const NVSDK_NGX_Result r = g_nr.capabilityParams->Get(name, &value);
            LOG_INFO("DLSS-NR readback {} -> {} (we wrote {}, result 0x{:X})", name, value, wrote,
                     (uint32_t) r);
        };

        const auto lastTuning = PassTuning(cfg, effectivePasses - 1);
        LOG_INFO("DLSS-NR parameter-table readback for pass {} (not proof of visual effect)", effectivePasses);
        report("DLSSNR.Intensity", lastTuning.intensity);
        report("DLSSNR.LocalStructureStrength", lastTuning.structure);
        report("DLSSNR.LocalToneStrength", lastTuning.tone);
        report("DLSSNR.SkinStructureStrength", lastTuning.skin);
        unsigned int autoMask = 0;
        const auto maskResult = g_nr.capabilityParams->Get("DLSSNR.UseAutoMask", &autoMask);
        LOG_INFO("DLSS-NR AutoMask readback: {} (wrote {}, result 0x{:X})", autoMask,
                 lastTuning.autoMask, (uint32_t) maskResult);

        unsigned int style = 0;
        const NVSDK_NGX_Result styleResult = g_nr.capabilityParams->Get("DLSSNR.Style", &style);
        LOG_DEBUG("DLSS-NR readback DLSSNR.Style -> {} (result 0x{:X})", style, (uint32_t) styleResult);

        // The preset is the last control whose arrival has never been checked, and three of them look
        // identical in play. Either it is not landing or the presets really are alike.
        unsigned int preset = 0;
        const NVSDK_NGX_Result presetResult =
            g_nr.capabilityParams->Get("DLSSNR.Hint.Render.Preset", &preset);
        LOG_DEBUG("DLSS-NR readback DLSSNR.Hint.Render.Preset -> {} (result 0x{:X}, we wrote {})", preset,
                 (uint32_t) presetResult, PassPreset(cfg, 0));

        LOG_DEBUG("DLSS-NR wrote intensity {}, local structure {}, local tone {}, skin {}, style {}",
                 cfg.DlssNrIntensity.value_or_default(), cfg.DlssNrLocalStructure.value_or_default(),
                 cfg.DlssNrLocalTone.value_or_default(), cfg.DlssNrSkinStructure.value_or_default(),
                 PassStyle(cfg, 0));
    }

    bool residualEditedUav = false;
    bool residualHistoryCurUav = false;
    unsigned residualHistoryCur = 0;
    bool hdrCopyUav = false;
    bool outputNativeReadable = false;
    const auto RestoreResolveScratch = [&]() -> bool
    {
        bool ok = true;
        if (hdrCopyUav)
        {
            if (Barrier(cmdList, g_nr.hdrCopy, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
            {
                hdrCopyUav = false;
                hdrCopyReadable = true;
            }
            else
                ok = false;
        }
        if (residualHistoryCurUav)
        {
            if (Barrier(cmdList, g_nrResidual.residualHistory[residualHistoryCur],
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                residualHistoryCurUav = false;
            else
                ok = false;
        }
        if (residualEditedUav)
        {
            if (Barrier(cmdList, g_nrResidual.residualEdited, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                residualEditedUav = false;
            else
                ok = false;
        }
        if (outputNativeReadable)
        {
            if (Barrier(cmdList, g_nr.outputNative, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                outputNativeReadable = false;
            else
                ok = false;
        }
        return ok;
    };

    if (result == NVSDK_NGX_Result_Success)
    {
        // Resolve takes the difference between what the model returned and what it was shown, and adds
        // that back to the frame. At strength zero the result is what the upscaler produced, exactly, and
        // anything the model left alone is untouched rather than round-tripped through the curve.
        DlssNrConstants resolveParams {};
        resolveParams.Mode = DlssNrMode_Resolve;
        resolveParams.WhitePoint = whitePoint;
        resolveParams.UseGameExposure = useGameExposure;
        resolveParams.ExposurePreMul = exposurePreMul;
        resolveParams.PreExposure = frame.PreExposure;
        resolveParams.AutoExposureShadowProtection =
            std::clamp(cfg.DlssNrAutoExposureShadowProtection.value_or_default(), 0.0f, 100.0f);
        FillAutoExposureTrimConstants(resolveParams, cfg);
        resolveParams.UseExposureWhitePoint = useExposureWhitePoint;
        resolveParams.Width = width;
        resolveParams.Height = height;
        const float transitionWeight = std::clamp(g_nr.tuningTransition.weight, 0.0f, 1.0f);
        resolveParams.TransferStrength = cfg.DlssNrTransferStrength.value_or_default() * transitionWeight;
        const auto strength = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 1.0f; };
        resolveParams.SkinProtection = cfg.DlssNrSkinProtection.value_or_default();
        resolveParams.ShowSkinMask = cfg.DlssNrShowSkinMask.value_or_default();
        resolveParams.SkinDetail = strength(cfg.DlssNrSkinDetail.value_or_default());
        resolveParams.SkinColour = cfg.DlssNrSkinToneEnabled.value_or_default() ? strength(cfg.DlssNrSkinColour.value_or_default()) : 0.0f;
        resolveParams.EnvironmentDetail = strength(cfg.DlssNrEnvironmentDetail.value_or_default());
        resolveParams.EnvironmentColour = strength(cfg.DlssNrEnvironmentColour.value_or_default());
        resolveParams.ColourStrength = cfg.DlssNrColourStrength.value_or_default() * transitionWeight;
        resolveParams.ChromaGuard = std::isfinite(cfg.DlssNrChromaGuard.value_or_default())
                                        ? std::clamp(cfg.DlssNrChromaGuard.value_or_default(), 0.0f, 4.0f)
                                        : 0.0f;
        resolveParams.DebugView = cfg.DlssNrDebugView.value_or_default();
        resolveParams.MaxRatio = cfg.DlssNrMaxRatio.value_or_default();
        resolveParams.Transfer = cfg.DlssNrTransfer.value_or_default();
        resolveParams.DebugScale = cfg.DlssNrWhitePointScale.value_or_default();
        resolveParams.Passthrough = isHdrBuffer ? 0u : 1u;
        resolveParams.ReversibleMode = cfg.DlssNrReversibleMode.value_or_default();
        resolveParams.ApplyModel = cfg.DlssNrApplyModel.value_or_default() ? 1u : 0u;
        resolveParams.CompareMode = cfg.DlssNrCompare.value_or_default();
        resolveParams.CompareSplit = cfg.DlssNrCompareSplit.value_or_default();
        resolveParams.CompareZoom = std::max(1.0f, cfg.DlssNrCompareZoom.value_or_default());
        resolveParams.CompareSwap = cfg.DlssNrCompareSwap.value_or_default() ? 1u : 0u;

        // The numbers the composition actually ran with, logged when any of them changes.
        //
        // A colour report without these cannot be read. Paper white alone decides whether the model
        // was shown a sensible picture or a blown one, and it was absent from every log in the first
        // round of reports -- one tester's "much better at 16" had to be taken on trust because
        // nothing in the file said what the value was. Debug view and compare mode are here for the
        // same reason from the other direction: both change what is on screen, and a screenshot with
        // one left on is indistinguishable from a bug.
        struct ComposeReport
        {
            bool valid;
            float whitePoint;
            float transfer;
            float colour;
            float maxRatio;
            float chromaGuard;
            unsigned int passthrough;
            unsigned int debugView;
            unsigned int compareMode;
            unsigned int residual;
            unsigned int workW;
            unsigned int workH;
            unsigned int passes;
        };

        // Per stage: NR1 and NR2 run at different model sizes in the same frame.
        static ComposeReport loggedComposeByStage[2] {};
        ComposeReport& loggedCompose = loggedComposeByStage[frame.BeforeUpscale ? 0 : 1];

        // Quantised to the precision it is printed at. Comparing raw floats logged 2376 lines in one
        // Enshrouded session, because a measured white point drifts continuously and every drift was a
        // change. A line per meaningful change is the point; a line per frame is a different problem.
        const ComposeReport composeNow { true,
                                         std::round(resolveParams.WhitePoint * 100.0f) / 100.0f,
                                         resolveParams.TransferStrength,
                                         resolveParams.ColourStrength,
                                         resolveParams.MaxRatio,
                                         resolveParams.ChromaGuard,
                                         resolveParams.Passthrough,
                                         resolveParams.DebugView,
                                         resolveParams.CompareMode,
                                         resolveParams.Transfer,
                                         g_nr.workWidth,
                                         g_nr.workHeight,
                                         effectivePasses };

        if (!loggedCompose.valid || loggedCompose.whitePoint != composeNow.whitePoint ||
            loggedCompose.transfer != composeNow.transfer || loggedCompose.colour != composeNow.colour ||
            loggedCompose.maxRatio != composeNow.maxRatio ||
            loggedCompose.chromaGuard != composeNow.chromaGuard ||
            loggedCompose.passthrough != composeNow.passthrough ||
            loggedCompose.debugView != composeNow.debugView ||
            loggedCompose.compareMode != composeNow.compareMode ||
            loggedCompose.residual != composeNow.residual || loggedCompose.workW != composeNow.workW ||
            loggedCompose.workH != composeNow.workH || loggedCompose.passes != composeNow.passes)
        {
            loggedCompose = composeNow;
            LOG_INFO("DLSS-NR composition: paper white {:.2f}x, detail {:.2f}, colour {:.2f}, light guard "
                     "{:.1f}x, chroma guard {:.2f}x, colour transform {}, transfer {}, model {}x{}, passes {}, "
                     "debug view {}, compare {}",
                     composeNow.whitePoint, composeNow.transfer, composeNow.colour, composeNow.maxRatio,
                     composeNow.chromaGuard,
                     composeNow.passthrough != 0 ? "off (frame already tone mapped)" : "on (linear HDR)",
                     composeNow.residual == 1 ? "matched residual" : "classic", composeNow.workW,
                     composeNow.workH, composeNow.passes, composeNow.debugView, composeNow.compareMode);
        }

        // Supersampling down-leg. Average the Nx model answer back to native with the chosen filter, so
        // the resolve composites a native answer against the native proxy 1:1 -- a real area resample,
        // not the single bilinear tap the Nx answer would otherwise get in the resolve (which aliases
        // the model's detail into noise, the "noisier above 100%" the probe showed). On success the
        // resolve reads the native proxy (colorCopy) and native answer (outputNative); on failure it
        // falls back to the Nx pair. finalAnswer is NPSR here; outputNative is UAV from last frame.
        bool superDownOk = false;
        if (workScale > 1.0f && g_nr.superDown != nullptr && g_nr.outputNative != nullptr &&
            g_nr.superDown->Dispatch(cmdList, finalAnswer, g_nr.outputNative) &&
            Barrier(cmdList, g_nr.outputNative, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
        {
            superDownOk = true;
            outputNativeReadable = true;
        }

        ID3D12Resource* resolveProxy = superDownOk ? g_nr.colorCopy : modelInput;
        ID3D12Resource* resolveAnswer = superDownOk ? g_nr.outputNative : finalAnswer;

        // Pre-SR Color is not guaranteed to have UAV support. Write directly when legal; otherwise
        // resolve into hdrCopy while the original Color remains readable, then copy the result back.
        // ResidualAcrossRR overrides both: the resolve goes to an owned scratch and nothing is
        // written back to Color -- the edit is carried to the after-SR seam as a residual instead.
        ID3D12Resource* resolveOriginal =
            residualAcrossRr ? g_nr.hdrCopy : (targetSupportsUav ? g_nr.hdrCopy : target);
        ID3D12Resource* resolveTarget =
            residualAcrossRr ? g_nrResidual.residualEdited : (targetSupportsUav ? target : g_nr.hdrCopy);

        bool resolveReady = true;
        if (residualAcrossRr)
        {
            resolveReady = Barrier(cmdList, g_nrResidual.residualEdited,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if (resolveReady)
                residualEditedUav = true;
        }
        else if (targetSupportsUav)
        {
            resolveReady = TransitionTarget(D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        else
        {
            resolveReady = Barrier(cmdList, g_nr.hdrCopy,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if (resolveReady)
            {
                hdrCopyReadable = false;
                hdrCopyUav = true;
            }
        }

        if (!resolveReady)
        {
            result = NVSDK_NGX_Result_Fail;
            LOG_ERROR("DLSS-NR resolve target could not be transitioned to UAV");
        }
        else
        {
            // Apply the shared strength once, at the post-RR seam.
            if (residualAcrossRr)
                resolveParams.TransferStrength = 1.0f;
            const bool resolved = DispatchPass(cmdList, resolveParams, resolveProxy, resolveAnswer,
                                               resolveOriginal, motionIn, exposureTex, resolveTarget, nullptr);
            if (!resolved)
            {
                result = NVSDK_NGX_Result_Fail;
                LOG_ERROR("DLSS-NR resolve dispatch could not be recorded");
            }

            if (residualAcrossRr)
            {
                if (residualEditedUav)
                {
                    if (Barrier(cmdList, g_nrResidual.residualEdited, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                        residualEditedUav = false;
                    else
                        result = NVSDK_NGX_Result_Fail;
                }

                const unsigned prev = g_nrResidual.residualHistoryIndex & 1u;
                const unsigned cur = prev ^ 1u;
                residualHistoryCur = cur;
                bool accumulated = false;
                if (resolved && result == NVSDK_NGX_Result_Success)
                {
                    bool historyReady = Barrier(
                        cmdList, g_nrResidual.residualHistory[cur],
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    if (historyReady)
                        residualHistoryCurUav = true;

                    DlssNrConstants accum {};
                    accum.Mode = DlssNrResidualMode_Accumulate;
                    accum.Width = width;
                    accum.Height = height;
                    accum.ResidualBlend = std::clamp(
                        cfg.DlssNrResidualAcrossRrBlend.value_or_default(), 0.01f, 1.0f);
                    accum.ResidualHistoryValid = g_nrResidual.residualHistoryPrimed ? 1u : 0u;
                    accum.GuideWidth = motionWidth;
                    accum.GuideHeight = motionHeight;
                    accum.ResidualMotionBaseX = motionBaseX;
                    accum.ResidualMotionBaseY = motionBaseY;
                    accum.MvScaleX = frame.MvScaleX / (float) width;
                    accum.MvScaleY = frame.MvScaleY / (float) height;
                    if (historyReady)
                    {
                        accumulated = DispatchResidualPass(
                            cmdList, accum, g_nr.hdrCopy, g_nrResidual.residualEdited,
                            g_nrResidual.residualHistory[prev], motionIn, g_nrResidual.residualHistory[cur]);
                        if (!accumulated)
                        {
                            result = NVSDK_NGX_Result_Fail;
                            LOG_ERROR("DLSS-NR residual accumulation could not be recorded");
                        }
                    }
                    else
                    {
                        result = NVSDK_NGX_Result_Fail;
                        LOG_ERROR("DLSS-NR residual history could not be transitioned to UAV");
                    }

                    if (residualHistoryCurUav)
                    {
                        if (Barrier(cmdList, g_nrResidual.residualHistory[cur],
                                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                            residualHistoryCurUav = false;
                        else
                            result = NVSDK_NGX_Result_Fail;
                    }
                }

                if (result == NVSDK_NGX_Result_Success && accumulated)
                {
                    g_nrResidual.residualHistoryPrimed = true;
                    g_nrResidual.residualStoreValid = true;
                    g_nrResidual.residualHistoryIndex = cur;
                }
                else
                {
                    g_nrResidual.residualHistoryPrimed = false;
                    g_nrResidual.residualStoreValid = false;
                }
            }
            else if (!targetSupportsUav && resolved && result == NVSDK_NGX_Result_Success)
            {
                bool copyOk = Barrier(cmdList, g_nr.hdrCopy,
                                      D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                      D3D12_RESOURCE_STATE_COPY_SOURCE);
                if (copyOk)
                    hdrCopyUav = false;

                const D3D12_RESOURCE_STATES priorTargetState = targetState;
                if (copyOk)
                    copyOk = TransitionTarget(D3D12_RESOURCE_STATE_COPY_DEST);
                if (copyOk)
                {
                    cmdList->CopyResource(target, g_nr.hdrCopy);
                    copyOk = TransitionTarget(priorTargetState);
                }
                if (!Barrier(cmdList, g_nr.hdrCopy, D3D12_RESOURCE_STATE_COPY_SOURCE,
                             D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                    copyOk = false;
                else
                    hdrCopyReadable = true;

                if (!copyOk)
                {
                    result = NVSDK_NGX_Result_Fail;
                    LOG_ERROR("DLSS-NR resolve copy-back could not be recorded");
                }
            }
        }

        if (!MakeModelWritable(g_nr.output))
        {
            result = NVSDK_NGX_Result_Fail;
            LOG_ERROR("DLSS-NR could not restore the model output state");
        }
        if (g_nr.passScratch != nullptr)
        {
            if (!MakeModelWritable(g_nr.passScratch))
            {
                result = NVSDK_NGX_Result_Fail;
                LOG_ERROR("DLSS-NR could not restore the model scratch state");
            }
        }

        if (outputNativeReadable)
        {
            if (Barrier(cmdList, g_nr.outputNative, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
                outputNativeReadable = false;
            else
            {
                result = NVSDK_NGX_Result_Fail;
                LOG_ERROR("DLSS-NR could not restore the supersample output state");
            }
        }

        if (!RestoreResolveScratch())
        {
            result = NVSDK_NGX_Result_Fail;
            LOG_ERROR("DLSS-NR could not restore resolve scratch states");
        }

        // On-demand capture works in this path too: the staging copy still holds the frame as the
        // upscaler produced it, and the edited frame is the output itself. The write happens a few
        // frames later, once the GPU is certainly past these copies -- this path has no fence of its
        // own.
        if (result == NVSDK_NGX_Result_Success && g_capture.isActive())
        {
            const auto captureResult =
                g_capture.record(cmdList, device, g_nr.colorCopy,
                                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, target, targetState);

            if (captureResult == capture::RecordResult::DescriptorMismatch &&
                g_nr.colorCopy != nullptr && target != nullptr)
            {
                const auto currentBefore = g_nr.colorCopy->GetDesc();
                const auto currentAfter = target->GetDesc();
                LOG_WARN(
                    "DLSS-NR capture skipped a pass with a different resource shape; retaining the existing "
                    "footprint (before {}x{} fmt {}, after {}x{} fmt {}) while current is (before {}x{} fmt {}, "
                    "after {}x{} fmt {})",
                    (unsigned long long) g_capture.capturedBeforeDesc().Width,
                    g_capture.capturedBeforeDesc().Height, (int) g_capture.capturedBeforeDesc().Format,
                    (unsigned long long) g_capture.capturedAfterDesc().Width,
                    g_capture.capturedAfterDesc().Height, (int) g_capture.capturedAfterDesc().Format,
                    (unsigned long long) currentBefore.Width, currentBefore.Height, (int) currentBefore.Format,
                    (unsigned long long) currentAfter.Width, currentAfter.Height, (int) currentAfter.Format);
            }
            else if (captureResult == capture::RecordResult::InvalidCandidate)
            {
                LOG_WARN("DLSS-NR capture disabled after rejecting an unsafe resource candidate: {}",
                         g_capture.failureReason());
            }

            if (g_capture.readyToWrite() && g_captureWriteAtFrame == 0)
                g_captureWriteAtFrame = g_frames + 8;
        }
    }
    else
    {
        g_nr.failed = true;
        g_nr.reason = "the model refused to run";
        if (g_nr.lastModelError && *g_nr.lastModelError())
        {
            g_nr.modelError = g_nr.lastModelError();
            g_nr.reason = g_nr.modelError.c_str();
        }
        LOG_ERROR("DLSS-NR evaluate returned 0x{:X} ({}), disabling for this session", (uint32_t) result,
                  NgxResultName((unsigned int) result));
    }

    // On an evaluation failure, intermediate A/B inputs may still be readable. Restore both persistent
    // ping-pong surfaces to the UAV state the next frame starts from.
    if (!MakeModelWritable(g_nr.output))
    {
        result = NVSDK_NGX_Result_Fail;
        LOG_ERROR("DLSS-NR could not restore the model output state after evaluation");
    }
    if (g_nr.passScratch != nullptr)
    {
        if (!MakeModelWritable(g_nr.passScratch))
        {
            result = NVSDK_NGX_Result_Fail;
            LOG_ERROR("DLSS-NR could not restore the model scratch state after evaluation");
        }
    }

    if (!RestoreResolveScratch())
        result = NVSDK_NGX_Result_Fail;

    if (!restoreEncodedSurfaces())
    {
        result = NVSDK_NGX_Result_Fail;
        LOG_ERROR("DLSS-NR could not restore encoded carrier states");
    }

    // Failed evaluations leave the game's original image intact. A successful copy-back writes
    // only the active rectangle and restores both resources before DLSS consumes the image.
    // ResidualAcrossRR never copies back -- Color must reach RR untouched.
    if (!FinishColor(result == NVSDK_NGX_Result_Success && !residualAcrossRr))
    {
        result = NVSDK_NGX_Result_Fail;
        LOG_ERROR("DLSS-NR could not restore the target Color resource state");
    }
    if (!restoreGuides())
    {
        result = NVSDK_NGX_Result_Fail;
        LOG_ERROR("DLSS-NR could not restore depth/motion guide states");
    }
    if (result == NVSDK_NGX_Result_Success)
    {
        ++g_nr.successfulDispatches;
    }
    else
    {
        RestorePreOriginal();
    }

    if (g_gpuTime != nullptr)
    {
        g_gpuTime->End(cmdList);

        // This path records into the game's own list, so there is no queue of ours to read from.
        // A caller that knows which queue the list goes to says so; otherwise the one the upscaler was
        // invoked on serves. The bridges have to say, because they run on a queue of their own that
        // State never learns about -- a Vulkan game creates no D3D12 swapchain, so nothing ever sets
        // currentCommandQueue and the cost went unreported.
        auto* queue = timingQueue != nullptr ? timingQueue
                                             : (ID3D12CommandQueue*) State::Instance().currentCommandQueue;

        if (queue != nullptr)
        {
            if (auto ms = g_gpuTime->ReadGpuTime(queue); ms.has_value())
                g_lastGpuTime = ms;

            if (g_ngxTime != nullptr)
            {
                if (auto ngx = g_ngxTime->ReadGpuTime(queue); ngx.has_value())
                    g_lastNgxTime = ngx;
            }

            // The split, once every few hundred frames. What is worth reading is not the total but the
            // remainder: the model's cost is NVIDIA's to set, and everything else is ours.
            static unsigned long long lastSplitLog = 0;

            if (g_lastGpuTime.has_value() && g_lastNgxTime.has_value() && g_frames - lastSplitLog > 600)
            {
                lastSplitLog = g_frames;
                const double total = g_lastGpuTime.value();
                const double ngx = g_lastNgxTime.value();
                LOG_INFO("DLSS-NR elapsed: {:.2f} ms total, {:.2f} ms model, {:.2f} ms surrounding work ({:.0f}%; intervals may include other GPU work)",
                         total, ngx, total - ngx, total > 0.0 ? 100.0 * (total - ngx) / total : 0.0);
            }
        }
    }

    device->Release();
}

namespace DlssNr
{
namespace Late { bool CaptureResidual(ID3D12GraphicsCommandList*, ID3D12Resource*, ID3D12Resource*, float, bool); }
#include "DlssNr_DeferredSr.inl"

namespace
{
PipelineLayout ConfiguredPipeline()
{
    return PipelineFromConfig(*Config::Instance());
}

PipelineLayout ActivePipeline()
{
    return RuntimePipeline(*Config::Instance());
}
} // namespace

bool ShouldRunBeforeSR() { return ActivePipeline().beforeSr > 0; }

bool IsAfterFGConfigured() { return ConfiguredPipeline().afterFg > 0; }

bool HasFrameGenerationPipeline()
{
    const auto& state = State::Instance();
    // Keep placement stable while a provider pauses in menus. Its Present callback does not expose
    // every interpolated image, so a late edit cannot be applied consistently to all displayed frames.
    return state.externalFrameGeneration || state.currentFG != nullptr ||
           state.activeFgOutput != FGOutput::NoFG || state.dlssgDetectedInterpolationCount > 0;
}

bool ShouldRunAfterFG()
{
    const auto pipeline = ActivePipeline();
    if (pipeline.afterFg == 0 || HasFrameGenerationPipeline())
        return false;

    // Running one NR pass before SR/RR and another after FG is unsafe. Some games
    // keep the generated image or its synchronization resources alive across the
    // late pass, which can deadlock the present path or overwrite the frame.
    if (ShouldRunBeforeSR())
        return false;

    // The late pass runs on the native DX12 graphics queue. A D3D11/Vulkan bridge or a native
    // Vulkan upscaler cannot expose the generated swapchain image at this common Present seam, so
    // the configured request safely falls back to the normal pre-FG placement once the API is known.
    const auto& state = State::Instance();
    return (state.api == API::NotSelected || state.api == API::DX12) &&
           state.swapchainInteropApi == SwapchainInteropApi::None;
}

bool IsFrameGenerationPaused()
{
    auto* fg = State::Instance().currentFG;
    const auto& state = State::Instance();

    // Streamline deliberately deactivates FG while the game reports
    // `notRenderingGameFrames` (menus, loading screens and similar UI).  In that
    // state IsActive() is false, but UpdateTarget() leaves IsPaused() true so the
    // feature can be reactivated after the UI frame ends.  Requiring IsActive()
    // here missed exactly that path and allowed the temporal NR pass to keep
    // rewriting the held picture every present.
    if (fg == nullptr || !Config::Instance()->FGEnabled.value_or_default() ||
        state.activeFgInput == FGInput::NoFG || state.activeFgOutput == FGOutput::NoFG)
        return false;

    return fg->IsPauseRequested();
}

bool ShouldRunAfterSRBeforeFG()
{
    const auto pipeline = ActivePipeline();
    return pipeline.betweenSrFg > 0 && !ShouldRunAfterFG();
}

bool UsesTwoNrPasses()
{
    const auto pipeline = ActivePipeline();
    return pipeline.beforeSr + pipeline.betweenSrFg + pipeline.afterFg > 1;
}

const char* PipelineOrderDescription()
{
    static std::string description;
    description = "Original -> " + PipelineDescription(ActivePipeline());
    return description.c_str();
}

std::string DeferredDlssStatus() { return SynchronousDeferredDlssStatus(); }

void RetryAfterFailure()
{
    // ResidualAcrossRR is a frame-to-frame bridge, not a per-NR-context resource. Clear it once
    // before resetting the isolated NR contexts so no pre-SR result can be paired with a later RR
    // call after a setting change or recovery.
    g_nrResidual.residualPair.Cancel();
    g_nrResidual.residualHistoryPrimed = false;
    g_nrResidual.residualStoreValid = false;
    g_nrResidual.residualModeActive = false;
    g_nrResidual.residualHistoryIndex = 0;

    for (NrState* state : { &g_nrDefault, &g_nrIsolated[0], &g_nrIsolated[1], &g_nrIsolated[2] })
    {
        state->failed = false;
        state->unavailable = false;
        state->reason = "";
        state->reset = true;
        state->wroteTarget = false;
        state->preOriginalReady = false;
        state->frameGenerationPaused = false;
        state->guideUpscaleDepthFailed = false;
        state->guideUpscaleMotionFailed = false;
        state->guideStrategy = ConfiguredDlssNrGuideMode(*Config::Instance());
        state->guideUpscaleWidth = 0;
        state->guideUpscaleHeight = 0;
        state->temporalContext.valid = false;
        state->lastSubmissionView.valid = false;
        state->alternateViewSkips = 0;
        state->pendingDlssReset = true;
    }

}

bool ConsumePendingDlssReset()
{
    bool result = false;
    for (NrState* state : { &g_nrDefault, &g_nrIsolated[0], &g_nrIsolated[1], &g_nrIsolated[2] })
    {
        result = result || state->pendingDlssReset;
        state->pendingDlssReset = false;
    }
    return result;
}

// Consume only the residual produced by this exact CPU evaluate. Dispatch failures
// leave the RR output untouched, and every exit restores the caller's bindings.
void ApplyResidualAcrossRr(ID3D12GraphicsCommandList* cmdList, NVSDK_NGX_Parameter* params)
{
    auto* output = GetResource(params, NVSDK_NGX_Parameter_Output, "DLSSD.Output");
    const bool paired = g_nrResidual.residualPair.Take(cmdList, params, output);
    const bool ready = g_nrResidual.residualStoreValid;
    g_nrResidual.residualStoreValid = false;
    if (!paired || !ready || !g_compose || !output || !g_nrResidual.residualComposed)
    {
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    const auto& cfg = *Config::Instance();
    const float strength = cfg.DlssNrTransferStrength.value_or_default();
    if (!cfg.DlssNrApplyModel.value_or_default() || !std::isfinite(strength) || strength <= 0.0f)
    {
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    if ((cfg.RestoreComputeSignature.value_or_default() || cfg.RestoreGraphicSignature.value_or_default()) &&
        !D3D12Hooks::CanRestoreRootSignature(cmdList))
    {
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    ScopedNrStateEnvelope stateEnvelope(cmdList);
    const auto desc = output->GetDesc();
    const auto carrier = g_nrResidual.residualComposed->GetDesc();
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count != 1 ||
        desc.Width != carrier.Width || desc.Height != carrier.Height || desc.Format != carrier.Format ||
        desc.DepthOrArraySize != 1 || desc.MipLevels != 1)
    {
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    const auto arrival = SanitizedConfiguredState(
        "Output", cfg.OutputResourceBarrier.has_value(),
        cfg.OutputResourceBarrier.has_value() ? cfg.OutputResourceBarrier.value() : 0,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    bool outputReadable = false;
    bool composedUav = false;
    bool composedCopySource = false;
    bool outputCopyDest = false;
    const auto restoreApplyStates = [&]() -> bool
    {
        bool ok = true;
        if (outputCopyDest)
        {
            if (Barrier(cmdList, output, D3D12_RESOURCE_STATE_COPY_DEST, arrival))
                outputCopyDest = false;
            else
                ok = false;
        }
        else if (outputReadable)
        {
            if (Barrier(cmdList, output, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, arrival))
                outputReadable = false;
            else
                ok = false;
        }
        if (composedCopySource)
        {
            if (Barrier(cmdList, g_nrResidual.residualComposed, D3D12_RESOURCE_STATE_COPY_SOURCE,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                composedCopySource = false;
            else
                ok = false;
        }
        else if (composedUav)
        {
            if (Barrier(cmdList, g_nrResidual.residualComposed, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
                composedUav = false;
            else
                ok = false;
        }
        return ok;
    };

    if (!Barrier(cmdList, output, arrival, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
    {
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    outputReadable = true;
    if (!Barrier(cmdList, g_nrResidual.residualComposed, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                 D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
    {
        restoreApplyStates();
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    composedUav = true;
    DlssNrConstants apply {};
    apply.Mode = DlssNrResidualMode_Apply;
    apply.Width = (unsigned) desc.Width;
    apply.Height = desc.Height;
    apply.TransferStrength = std::clamp(strength * std::clamp(g_nr.tuningTransition.weight, 0.0f, 1.0f), 0.0f, 1.0f);
    const bool composed = g_compose->DispatchResidualPass(cmdList, apply, output,
        g_nrResidual.residualHistory[g_nrResidual.residualHistoryIndex & 1u], nullptr, nullptr, g_nrResidual.residualComposed);
    if (!composed)
    {
        restoreApplyStates();
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }

    if (!Barrier(cmdList, g_nrResidual.residualComposed, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                 D3D12_RESOURCE_STATE_COPY_SOURCE))
    {
        restoreApplyStates();
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    composedUav = false;
    composedCopySource = true;

    if (!Barrier(cmdList, output, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                 D3D12_RESOURCE_STATE_COPY_DEST))
    {
        restoreApplyStates();
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    outputReadable = false;
    outputCopyDest = true;
    cmdList->CopyResource(output, g_nrResidual.residualComposed);

    if (!Barrier(cmdList, output, D3D12_RESOURCE_STATE_COPY_DEST, arrival))
    {
        restoreApplyStates();
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    outputCopyDest = false;

    if (!Barrier(cmdList, g_nrResidual.residualComposed, D3D12_RESOURCE_STATE_COPY_SOURCE,
                 D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE))
    {
        restoreApplyStates();
        g_nrResidual.residualHistoryPrimed = false;
        return;
    }
    composedCopySource = false;

    if (!restoreApplyStates())
    {
        g_nrResidual.residualHistoryPrimed = false;
    }
}

#include "DlssNr_Late.inl"

// Reads the game's parameter block and runs the pass on what it finds.
//
// This is the call site's job, not the pass's. A caller that has the resources in hand -- a
// reprojection stage, a frame generation path, anything that is not the upscaler seam -- calls
// RunPass directly and never touches an NGX parameter block.
void EvaluateInternal(ID3D12GraphicsCommandList* cmdList, NVSDK_NGX_Parameter* params,
                      bool beforeUpscale, ID3D12CommandQueue* timingQueue, bool rayReconstruction,
                      bool afterRayReconstruction, unsigned long long submissionEpoch,
                      unsigned long long historyKey)
{
    std::lock_guard<std::recursive_mutex> nrLock(g_nrMutex);
    PrepareNrRetirement(cmdList);
    const Config& cfg = *Config::Instance();
    const auto requestedPipeline = PipelineFromConfig(cfg);
    const auto activePipeline = RuntimePipeline(cfg);
    const bool carryResidualAcrossRr =
        DlssNr::ShouldCarryResidualAcrossRR(
            activePipeline,
            cfg.DlssNrResidualAcrossRr.has_value()
                ? std::optional<bool>(cfg.DlssNrResidualAcrossRr.value())
                : std::nullopt);
    const NrContextScope contextScope(
        PipelineContextFor(activePipeline, beforeUpscale, false, DlssNr::PreSrLayersRunAfterRR(cfg, rayReconstruction)));
    // Finished-picture mode is handled before the ordinary same-command-list path so the
    // game's final image is not modified until the late queue has a complete frame.
    static unsigned lastPrecision = 0;
    const unsigned precision = cfg.DlssNrPrecision.value_or_default();
    if (lastPrecision != precision)
    {
        RetryAfterFailure();
        DeferredSr::Cancel();
        lastPrecision = precision;
    }
    DlssNrNative::SetPrecision(precision);
    const bool runBeforeSr = ShouldRunBeforeSR();
    const bool runAfterFg = ShouldRunAfterFG();
    const bool runAfterSrBeforeFg = ShouldRunAfterSRBeforeFG();
    const bool deferredPipeline = cfg.DlssNrDeferredDlss.value_or_default() &&
                                  !requestedPipeline.requiresStageIsolation;

    // A paused FG provider can leave the game presenting a menu or a held backbuffer while the
    // upscaler seam continues to receive callbacks. NR is a temporal model, so repeatedly editing
    // that stale image produces the exact flashing overlay seen when opening an in-game menu.
    // Freeze the whole NR path for the pause and invalidate its histories before resuming.
    const bool frameGenerationPaused = IsFrameGenerationPaused();
    if (frameGenerationPaused)
    {
        if (!g_nr.frameGenerationPaused)
        {
            g_nr.frameGenerationPaused = true;
            LOG_INFO("DLSS-NR: frame generation paused; holding the clean upscaler frame");
        }

        g_nr.reset = true;
        g_nr.wroteTarget = false;
        g_nr.preOriginalReady = false;
        g_nrResidual.residualPair.Cancel();
        g_nrResidual.residualStoreValid = false;
        g_nrResidual.residualHistoryPrimed = false;
        g_nr.temporalContext.valid = false;
        Late::Cancel();
        DeferredSr::Cancel();
        return;
    }

    if (g_nr.frameGenerationPaused)
    {
        g_nr.frameGenerationPaused = false;
        g_nr.reset = true;
        g_nrResidual.residualPair.Cancel();
        g_nrResidual.residualStoreValid = false;
        g_nrResidual.residualHistoryPrimed = false;
        Late::Cancel();
        DeferredSr::Cancel();
        g_nr.temporalContext.valid = false;
        LOG_INFO("DLSS-NR: frame generation resumed; resetting NR temporal history");
    }

    // After-FG placement owns the late queue itself. Do not let the older FinishedPicture switch
    // arm a second, pre-FG late pass when both settings happen to be enabled in an existing profile.
    const bool legacyFinishedPicture = cfg.DlssNrFinishedPicture.value_or_default() &&
                                       !IsAfterFGConfigured() && !HasFrameGenerationPipeline();
    const unsigned finishedMode = !legacyFinishedPicture ? 0u :
        (runBeforeSr || deferredPipeline) ? 2u : 1u;
    const unsigned effectiveLateMode = runAfterFg ? 4u : finishedMode;
    static unsigned lastFinishedMode = 0;
    if (lastFinishedMode != effectiveLateMode)
    {
        g_nr.reset = true;
        if (g_gpuTime) g_gpuTime->ClearLast();
        if (g_ngxTime) g_ngxTime->ClearLast();
        g_lastGpuTime.reset();
        g_lastNgxTime.reset();
        Late::Cancel();
        DeferredSr::Cancel();
        lastFinishedMode = effectiveLateMode;
    }
    if (finishedMode)
    {
        g_nrResidual.residualPair.Cancel();
        g_nrResidual.residualStoreValid = false;
        g_nrResidual.residualHistoryPrimed = false;
        if (!cfg.DlssNrEnabled.value_or_default())
        { DeferredSr::Cancel(); Late::Cancel(); return; }
        if (timingQueue || State::Instance().swapchainInteropApi != SwapchainInteropApi::None)
        { DeferredSr::Cancel(); Late::Cancel(); Late::Say("This option needs a native DirectX 12 game."); return; }
        if (finishedMode == 2)
        {
            if (rayReconstruction)
            { DeferredSr::Cancel(); Late::Cancel(); Late::Say("Running the model before SR with this option does not support Ray Reconstruction."); return; }
            if (cmdList && params)
            {
                const auto submitted = State::Instance().frameCount;
                const auto epoch = NrSeamEpoch(beforeUpscale, nullptr, submitted);
                if (beforeUpscale) DeferredSr::Before(cmdList, params, epoch, nullptr);
                else DeferredSr::After(cmdList, params, epoch);
            }
        }
        else
        {
            DeferredSr::Cancel();
            if (beforeUpscale) Late::Capture(cmdList, params, rayReconstruction, historyKey);
        }
        return;
    }

    if (runAfterFg)
    {
        if (cfg.DlssNrFinishedPicture.value_or_default())
        {
            static bool warnedFinishedPictureConflict = false;
            if (!warnedFinishedPictureConflict)
            {
                warnedFinishedPictureConflict = true;
                LOG_WARN("DLSS-NR: FG placement is after FG; FinishedPicture is ignored so the late pass is not duplicated");
            }
        }

        if (!cfg.DlssNrEnabled.value_or_default())
        {
            Late::Cancel();
            return;
        }

        if (timingQueue || State::Instance().swapchainInteropApi != SwapchainInteropApi::None)
        {
            Late::Cancel();
            Late::Say("NR after FG needs a native DirectX 12 game.");
            return;
        }

        if (!beforeUpscale)
        {
            // Capture the final SR/RR guides and consume them from the Present hook after the FG
            // provider has queued its work. This is the only common seam shared by DLSSG, FSR-FG,
            // XeFG and the MFG variants without guessing at provider-private output resources.
            DeferredSr::Cancel();
            if (cmdList != nullptr && params != nullptr)
                Late::Capture(cmdList, params, rayReconstruction, historyKey);
            return;
        }

        // A pre-SR + after-FG selection is intentionally a two-pass chain. When pre-SR is off there
        // is no work at this seam and the after-FG capture above is the only NR pass.
        if (!runBeforeSr)
        {
            DeferredSr::Cancel();
            return;
        }
    }

    Late::Cancel();
    if (beforeUpscale)
    {
        // Even a disabled/skipped pre pass must invalidate the previous result.
        if (g_nrResidual.residualStoreValid)
            g_nrResidual.residualHistoryPrimed = false;
        g_nrResidual.residualPair.Cancel();
        g_nrResidual.residualStoreValid = false;
    }
    const bool residualMode = cfg.DlssNrEnabled.value_or_default() &&
        runBeforeSr && carryResidualAcrossRr && rayReconstruction;
    if (residualMode != g_nrResidual.residualModeActive)
    {
        const bool wasActive = g_nrResidual.residualModeActive;
        g_nrResidual.residualPair.Cancel();
        g_nrResidual.residualHistoryPrimed = false;
        g_nrResidual.residualStoreValid = false;
        g_nrResidual.residualHistoryIndex = 0;
        g_nrResidual.residualModeActive = residualMode;

        // Switching between ordinary NR and the residual bridge changes which frame is the temporal
        // source. Reset every isolated model context, not just the context of this seam, otherwise
        // NR1/NR2 can reproject history produced under the other topology and leave a persistent RR
        // trail until the user toggles the option again.
        for (NrState* state : { &g_nrDefault, &g_nrIsolated[0], &g_nrIsolated[1], &g_nrIsolated[2] })
        {
            state->reset = true;
            state->wroteTarget = false;
            state->preOriginalReady = false;
            state->temporalContext.valid = false;
            state->lastSubmissionView.valid = false;
            state->alternateViewSkips = 0;
            state->pendingDlssReset = true;
            for (unsigned int pass = 1; pass < DlssNr::MaxPassCount; ++pass)
                state->passNeedsReset[pass] = true;
        }
        LOG_INFO("DLSS-NR: RR residual mode changed {} -> {}; resetting temporal contexts",
                 wasActive, residualMode);
    }
    if (!cfg.DlssNrEnabled.value_or_default() || !deferredPipeline || rayReconstruction || runAfterFg)
    {
        DeferredSr::Cancel();
        if (rayReconstruction && cfg.DlssNrEnabled.value_or_default() && deferredPipeline)
            DeferredSr::Say("inactive: Ray Reconstruction; using ordinary before/after NR placement");
    }
    else
    {
        if (cmdList != nullptr && params != nullptr)
        {
            const auto epoch = NrSeamEpoch(beforeUpscale, timingQueue, submissionEpoch);
            if (beforeUpscale)
                DeferredSr::Before(cmdList, params, epoch, timingQueue);
            else
                DeferredSr::After(cmdList, params, epoch);
        }
        return;
    }

    if (!cfg.DlssNrEnabled.value_or_default())
    {
        ReportSkipOnce("it is switched off");
        return;
    }

    if (cmdList == nullptr || params == nullptr)
    {
        ReportSkipOnce("no command list or no parameter block");
        return;
    }
    // RR already reconstructs and upscales; never edit its noisy input. ApplyAfterRR controls
    // the post-RR pass, while the pre-RR NR1 seam remains available for residual transfer.
    if (afterRayReconstruction && !cfg.DlssNrApplyAfterRR.value_or_default())
    {
        ReportSkipOnce("Ray Reconstruction is active; enable ApplyAfterRR to process its output");
        return;
    }

    // Ray Reconstruction is explicitly forced post: PR #6 reports that pre-SR placement does not work
    // with DLSSD's input contract. Origin-zero padded inputs are staged at their active size; offset,
    // malformed or unsupported allocations still stay post. Rechecking on the post call makes this
    // a real fallback rather than dropping NR.
    bool preSrCompatible = true;
    if (runBeforeSr && beforeUpscale)
    {
        ID3D12Resource* preColor = GetResource(params, NVSDK_NGX_Parameter_Color, "DLSSD.Color");
        unsigned int renderWidth = 0, renderHeight = 0, colorBaseX = 0, colorBaseY = 0;
        params->Get(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, &renderWidth);
        params->Get(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, &renderHeight);
        params->Get(NVSDK_NGX_Parameter_DLSS_Input_Color_Subrect_Base_X, &colorBaseX);
        params->Get(NVSDK_NGX_Parameter_DLSS_Input_Color_Subrect_Base_Y, &colorBaseY);

        if (preColor == nullptr)
        {
            preSrCompatible = false;
        }
        else
        {
            const D3D12_RESOURCE_DESC colorDesc = preColor->GetDesc();
            const unsigned int allocationWidth = (unsigned int) colorDesc.Width;
            const unsigned int allocationHeight = colorDesc.Height;
            const auto active = PreSrColorExtent(colorDesc, renderWidth, renderHeight, colorBaseX, colorBaseY);
            preSrCompatible = active.has_value();

            if (active && (active->width != allocationWidth || active->height != allocationHeight))
            {
                static bool reportedPadding = false;
                if (!reportedPadding)
                {
                    reportedPadding = true;
                    LOG_INFO("DLSS-NR before SR: staging active {}x{} from padded Color allocation {}x{}; "
                             "only the active rectangle is copied back. Model size follows active size and WorkingScale.",
                             active->width, active->height, allocationWidth, allocationHeight);
                }
            }

            if (!preSrCompatible)
            {
                static bool warnedSubrect = false;
                if (!warnedSubrect)
                {
                    warnedSubrect = true;
                    LOG_WARN("DLSS-NR before SR requires a valid origin-zero active rectangle inside a "
                             "single-sample 2D Color texture; got allocation {}x{}, active {}x{} at {},{}. "
                             "Falling back after SR.",
                             allocationWidth, allocationHeight, renderWidth, renderHeight, colorBaseX,
                             colorBaseY);
                }
            }
        }
    }

    // The evaluate stage, rather than the presence of the pre-SR seam, decides whether this
    // invocation should dispatch.  In particular, an NR1 -> SR/RR -> NR2 -> FG pipeline reaches
    // this function again after SR/RR with beforeUpscale=false; comparing that flag with
    // configuredBefore incorrectly returned before NR2 could run.
    const bool preSrAfterRR = DlssNr::PreSrLayersRunAfterRR(cfg, rayReconstruction);
    if (preSrAfterRR)
    {
        static bool announcedPreSrAfterRR = false;
        if (!announcedPreSrAfterRR)
        {
            announcedPreSrAfterRR = true;
            LOG_INFO("DLSS-NR: Ray Reconstruction keeps the game's Color, so the pre-SR NR layer(s) run "
                     "after RR instead (enable ResidualAcrossRR to keep a pre-RR edit)");
        }
    }
    const bool stageConfigured = beforeUpscale ? (runBeforeSr && preSrCompatible && !preSrAfterRR)
                                               : (runAfterSrBeforeFg || preSrAfterRR);
    const bool residualAcrossRr = carryResidualAcrossRr && runBeforeSr && rayReconstruction;
    // This needs both seams of one evaluate: the before-upscale seam captures the signed residual and
    // leaves Color untouched; the after-upscale seam applies it to the RR+SR result.
    if (residualAcrossRr && beforeUpscale &&
        (cfg.DlssNrHoldFrame.value_or_default() || cfg.DlssNrDebugView.value_or_default() != 0 ||
         cfg.DlssNrCompare.value_or_default() != 0 || cfg.DlssNrShowSkinMask.value_or_default()))
    {
        g_nrResidual.residualHistoryPrimed = false;
        ReportSkipOnce("disable Hold frame, Compare and Debug view for residual-across-RR");
        return;
    }
    const auto residualAction = DlssNr::DecideResidualAcrossRrAction(
        residualAcrossRr, afterRayReconstruction, stageConfigured);
    if (residualAction != DlssNr::ResidualAcrossRrAction::None)
    {
        ApplyResidualAcrossRr(cmdList, params);

        static bool announcedResidualAcrossRr = false;
        if (!announcedResidualAcrossRr)
        {
            announcedResidualAcrossRr = true;
            LOG_INFO("DLSS-NR: residual-across-RR active -- MV-reprojected accumulator, blend {:.2f}",
                     std::clamp(cfg.DlssNrResidualAcrossRrBlend.value_or_default(), 0.01f, 1.0f));
        }

        // A residual-only topology (NR -> RR) is complete here. When an explicit post-RR NR stage
        // exists (NR -> RR -> NR -> FG), the residual is only the bridge and must not suppress NR2.
        if (residualAction == DlssNr::ResidualAcrossRrAction::ApplyOnly)
            return;
    }
    if (!stageConfigured)
        return;

    // Which of the game's APIs this evaluate arrived through.
    //
    // Says out loud what was previously only reasoned about: an FSR or XeSS title reaches this pass
    // transitively, because those shims call OptiScaler's own NVSDK_NGX_D3D12_EvaluateFeature and
    // this pass hangs off that. Nothing needed adding to the shims -- a call there would run the
    // model twice -- but "nothing needed adding" is a claim, and this is the line that checks it.
    {
        static ApiUpscalerInput saidApi = (ApiUpscalerInput) -1;
        const ApiUpscalerInput api = State::Instance().currentInputApiName;

        if (saidApi != api)
        {
            saidApi = api;
            LOG_INFO("DLSS-NR reached through the game's {} input", ApiUpscalerInputName(api));
        }
    }

    ID3D12Resource* output = GetResource(params, NVSDK_NGX_Parameter_Output, "DLSSD.Output");
    ID3D12Resource* target = beforeUpscale
                                 ? GetResource(params, NVSDK_NGX_Parameter_Color, "DLSSD.Color")
                                 : output;
    ID3D12Resource* depth = GetResource(params, NVSDK_NGX_Parameter_Depth, "DLSSD.Depth");
    ID3D12Resource* motion = GetResource(params, NVSDK_NGX_Parameter_MotionVectors, "DLSSD.MotionVectors");

    // Without all three there is nothing to run on. This is not a failure -- some evaluates legitimately
    // carry none of it -- so it stays quiet and tries again next frame.
    if (target == nullptr || depth == nullptr || motion == nullptr)
    {
        ReportSkipOnce(target == nullptr    ? (beforeUpscale ? "the parameters carried no color texture"
                                                              : "the parameters carried no output texture")
                       : depth == nullptr   ? "the parameters carried no depth"
                                            : "the parameters carried no motion vectors");
        return;
    }

    unsigned int createFlags = 0;
    params->Get(NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags, &createFlags);
    const auto configuredGuideMode = ConfiguredDlssNrGuideMode(cfg);

    if (!beforeUpscale)
    {
        // A is deliberately strict. B repairs the spatial contract with an explicit compute pass, and
        // C is allowed to keep a low-resolution guide only when the feature-create flags advertise the
        // model's low-resolution motion-vector mapping contract. Do not turn a strategy choice into a
        // permanent session failure: the user can switch strategies from the menu and retry.
        const auto targetDesc = target->GetDesc();
        const auto depthDesc = depth->GetDesc();
        const auto motionDesc = motion->GetDesc();
        const bool allocationMismatch =
            targetDesc.Width != depthDesc.Width || targetDesc.Height != depthDesc.Height ||
            targetDesc.Width != motionDesc.Width || targetDesc.Height != motionDesc.Height;
        const bool mvLowRes = (createFlags & NVSDK_NGX_DLSS_Feature_Flags_MVLowRes) != 0;

        if (configuredGuideMode == DlssNrPostSrGuideMode::LowResolution && !mvLowRes)
        {
            ReportSkipOnce("post-SR low-resolution guides require the MVLowRes contract");
            if (GuideSkipChanged(2, depthDesc.Width, depthDesc.Height, motionDesc.Width, motionDesc.Height,
                                 targetDesc.Width, targetDesc.Height))
                LOG_WARN("DLSS-NR after-SR skipped: strategy=low-resolution, MVLowRes contract missing, "
                         "depth guide={}x{}, motion guide={}x{}, target={}x{}",
                         depthDesc.Width, depthDesc.Height, motionDesc.Width, motionDesc.Height,
                         targetDesc.Width, targetDesc.Height);
            return;
        }

        if (configuredGuideMode == DlssNrPostSrGuideMode::Native && allocationMismatch)
        {
            ReportSkipOnce("post-SR native guides do not match the target resolution");
            if (GuideSkipChanged(1, depthDesc.Width, depthDesc.Height, motionDesc.Width, motionDesc.Height,
                                 targetDesc.Width, targetDesc.Height))
                LOG_WARN("DLSS-NR after-SR skipped: strategy=native, depth guide={}x{}, "
                         "motion guide={}x{}, target={}x{}",
                         depthDesc.Width, depthDesc.Height, motionDesc.Width, motionDesc.Height,
                         targetDesc.Width, targetDesc.Height);
            return;
        }
    }

    DlssNrFrameInfo frame {};
    frame.DepthInverted = (createFlags & NVSDK_NGX_DLSS_Feature_Flags_DepthInverted) != 0;
    frame.MotionVectorsLowResolution = (createFlags & NVSDK_NGX_DLSS_Feature_Flags_MVLowRes) != 0;
    if (output != nullptr)
    {
        frame.OutputWidth = (unsigned int) output->GetDesc().Width;
        frame.OutputHeight = (unsigned int) output->GetDesc().Height;
    }
    unsigned int outputWidth = 0, outputHeight = 0;
    params->Get(NVSDK_NGX_Parameter_OutWidth, &outputWidth);
    params->Get(NVSDK_NGX_Parameter_OutHeight, &outputHeight);
    if (outputWidth && outputHeight)
    {
        frame.OutputWidth = outputWidth;
        frame.OutputHeight = outputHeight;
    }
    frame.BeforeUpscale = beforeUpscale;
    frame.AfterRayReconstruction = afterRayReconstruction;
    frame.ResidualAcrossRr = residualAcrossRr;
    frame.PreSrRunsAfterRR = preSrAfterRR && !beforeUpscale;
    if (residualAcrossRr)
    {
        if (!output)
            return;
        const auto outDesc = output->GetDesc();
        if (outDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || outDesc.SampleDesc.Count != 1 ||
            outDesc.DepthOrArraySize != 1 || outDesc.MipLevels != 1)
            return;
        if (g_nrResidual.residualOutputWidth != outDesc.Width || g_nrResidual.residualOutputHeight != outDesc.Height ||
            g_nrResidual.residualOutputFormat != outDesc.Format)
        {
            ParkNrResource(g_nrResidual.residualComposed);
            g_nrResidual.residualHistoryPrimed = false;
            g_nrResidual.residualOutputWidth = (unsigned) outDesc.Width;
             g_nrResidual.residualOutputHeight = outDesc.Height;
             g_nrResidual.residualOutputFormat = outDesc.Format;
         }
    }
    frame.SubmissionEpoch = timingQueue != nullptr ? submissionEpoch : State::Instance().frameCount;
    frame.HistoryKey = historyKey != 0 ? historyKey : reinterpret_cast<uintptr_t>(params);

    // Color and Output may use different formats even though DLSS treats them as the same frame colour
    // space. Output is the stable authority across injection points; target is only a fallback for a
    // malformed parameter block.
    ID3D12Resource* colourAuthority = output != nullptr ? output : target;
    frame.ColourIsLinearHdr =
        (createFlags & NVSDK_NGX_DLSS_Feature_Flags_IsHDR) != 0 &&
        colourAuthority != nullptr && FormatCanHoldLinearHdr(colourAuthority->GetDesc().Format);

    // The game telling the upscaler to forget everything it has accumulated: a cut, a teleport, a
    // load. Every upscaler in this tree reads it and this pass did not, so the model's history was
    // only ever reset by things that happened to us -- a resize, a rebuild, a recovery from failure
    // -- and never by anything that happened in the game. Across a cut the model was reprojecting
    // the previous scene onto the new one and being asked to reconcile them.
    //
    // Read the same way FFXFeature_Dx12 reads it, including leaving it alone when the parameter is
    // absent: a game that never sets it is not asking for a reset every frame.
    {
        unsigned int gameReset = 0;

        if (params->Get(NVSDK_NGX_Parameter_Reset, &gameReset) == NVSDK_NGX_Result_Success)
            frame.Reset = gameReset != 0;
    }

    // How much of the guides is real. See DlssNrFrameInfo -- zero means the game did not say.
    params->Get(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, &frame.RenderSubrectWidth);
    params->Get(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, &frame.RenderSubrectHeight);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_Depth_Subrect_Base_X, &frame.DepthSubrectBaseX);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_Depth_Subrect_Base_Y, &frame.DepthSubrectBaseY);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_X, &frame.MotionSubrectBaseX);
    params->Get(NVSDK_NGX_Parameter_DLSS_Input_MV_SubrectBase_Y, &frame.MotionSubrectBaseY);

    if (params->Get(NVSDK_NGX_Parameter_MV_Scale_X, &frame.MvScaleX) != NVSDK_NGX_Result_Success)
        frame.MvScaleX = 1.0f;

    if (params->Get(NVSDK_NGX_Parameter_MV_Scale_Y, &frame.MvScaleY) != NVSDK_NGX_Result_Success)
        frame.MvScaleY = 1.0f;

    // What the game says about its own exposure. Logged, used for nothing yet.
    //
    // The white point measured from the frame turned out to be a control loop rather than a
    // measurement: the pass writes into the buffer it reads, most games adapt their exposure to the
    // finished frame, and the two chase each other -- 0.01 to 97.9 in one Enshrouded session. Any
    // statistic taken from a frame we modify has that problem.
    //
    // These do not. DLSS.Pre.Exposure is the scale the game applied before handing the buffer over,
    // and ExposureTexture is a 1x1 the game fills with the exposure it is using; both are the game's
    // own numbers, decided upstream of anything here. Whether either is close to the divisor the model
    // actually wants is unknown, which is why this only prints them.
    //
    // The auto-exposure flag decides whether the texture means anything: with it set the game is
    // telling DLSS to work exposure out for itself and may supply nothing. OptiScaler forces that flag
    // on for eighteen games, so it is logged too -- reading a value whose flag has been overridden is
    // how the debug views lied earlier tonight.
    {
        float preExposure = 0.0f;
        const bool havePre =
            params->Get(NVSDK_NGX_Parameter_DLSS_Pre_Exposure, &preExposure) == NVSDK_NGX_Result_Success;

        void* exposureTex = nullptr;
        params->Get(NVSDK_NGX_Parameter_ExposureTexture, &exposureTex);

        frame.ExposureTexture = exposureTex;
        frame.PreExposure = havePre && preExposure > 1e-6f ? preExposure : 1.0f;

        g_nr.exposureOfferedNow = exposureTex != nullptr;
        g_nr.exposureEverOffered = g_nr.exposureEverOffered || g_nr.exposureOfferedNow;
        g_nr.exposureFrames++;

        const bool autoExposureFlag = (createFlags & NVSDK_NGX_DLSS_Feature_Flags_AutoExposure) != 0;

        struct ExposureReport
        {
            bool valid;
            float pre;
            bool havePre;
            bool haveTexture;
            bool autoFlag;
        };

        static ExposureReport logged {};
        const ExposureReport now { true, havePre ? preExposure : 0.0f, havePre, exposureTex != nullptr,
                                   autoExposureFlag };

        if (!logged.valid || logged.havePre != now.havePre || logged.haveTexture != now.haveTexture ||
            logged.autoFlag != now.autoFlag ||
            std::abs(logged.pre - now.pre) > std::max(0.01f * std::abs(now.pre), 1e-4f))
        {
            logged = now;
            LOG_INFO("DLSS-NR exposure from the game: DLSS.Pre.Exposure {}, ExposureTexture {}, "
                     "auto-exposure flag {}",
                     now.havePre ? std::to_string(now.pre) : std::string("not supplied"),
                     now.haveTexture ? "supplied" : "not supplied", now.autoFlag ? "set" : "clear");
        }

        // The value itself, once it has come back off the GPU. Separate from the line above because
        // that one says what the game offers and this one says what it actually reads -- and because
        // the reading arrives three frames after the offer.
        static float loggedExposure = -1.0f;

        if (g_nr.gameExposure > 1e-6f &&
            std::abs(loggedExposure - g_nr.gameExposure) > std::max(0.02f * g_nr.gameExposure, 1e-5f))
        {
            loggedExposure = g_nr.gameExposure;
            LOG_INFO("DLSS-NR game exposure {:.5f} (pre-exposure {:.3f}) -> white point would be {:.2f}",
                     g_nr.gameExposure, g_nr.gamePreExposure, g_nr.gamePreExposure / g_nr.gameExposure);
        }

        // The scan's number, on the same cadence, so one log carries both.
        //
        // This is the whole validation. In a game that hands over an exposure texture there is a
        // known-correct value; if the scan's candidate tracks it, the scan found the right buffer
        // rather than merely a moving one, and can be trusted where a game hands over nothing.
        // Comparing two numbers after the fact needs both written down, and until now the scan's
        // value existed only in a menu nobody can read while playing.
        {
            int which = 0;
            float low = 0.0f, high = 0.0f;
            const float scanned = DlssNr::ExposureScan::BestValue(&which, &low, &high);

            static float loggedScan = -1.0f;

            if (scanned > 0.0f && std::abs(loggedScan - scanned) > std::max(0.02f * scanned, 1e-6f))
            {
                loggedScan = scanned;

                if (g_nr.gameExposure > 1e-6f)
                    LOG_INFO("DLSS-NR exposure scan: candidate {} = {:.5f} ({:.5f}..{:.5f})  |  the "
                             "game's own exposure is {:.5f}  |  ratio {:.4f}",
                             which, scanned, low, high, g_nr.gameExposure, scanned / g_nr.gameExposure);
                else
                    LOG_INFO("DLSS-NR exposure scan: candidate {} = {:.5f} ({:.5f}..{:.5f})  |  this "
                             "game supplies no exposure to compare against",
                             which, scanned, low, high);
            }
        }
    }

    // The upscaler's inputs are at render resolution while colour and output are at display
    // resolution; the model takes that as a subrect per resource, which the pass reads from the
    // resources themselves.
    ID3D12Device* device = nullptr;

    if (FAILED(target->GetDevice(IID_PPV_ARGS(&device))) || device == nullptr)
    {
        ReportSkipOnce("the output texture belongs to no D3D12 device");
        return;
    }

    // The pass is the object, so the caller holds it. Built once, on the device the frame is on.
    if (g_compose == nullptr)
        g_compose = std::make_unique<DlssNr_Dx12>("Neural Rendering", device);

    device->Release();

    if (g_compose == nullptr)
    {
        ReportSkipOnce("the pass could not be created");
        return;
    }

    g_compose->Dispatch(cmdList, target, depth, motion, target, frame, timingQueue);
    if (residualAcrossRr && g_nrResidual.residualStoreValid)
        g_nrResidual.residualPair.Arm(cmdList, params, output);
}

void EvaluateAfterUpscale(ID3D12GraphicsCommandList* cmdList, NVSDK_NGX_Parameter* params,
                          ID3D12CommandQueue* timingQueue, bool rayReconstruction,
                          bool afterRayReconstruction, unsigned long long submissionEpoch,
                          unsigned long long historyKey)
{
    try
    {
        std::lock_guard<std::recursive_mutex> nrLock(g_nrMutex);
        EvaluateInternal(cmdList, params, false, timingQueue, rayReconstruction, afterRayReconstruction,
                         submissionEpoch, historyKey);
    }
    catch (const std::exception& e)
    {
        LOG_ERROR("DLSS-NR EvaluateAfterUpscale exception: {}", e.what());
    }
    catch (...)
    {
        LOG_ERROR("DLSS-NR EvaluateAfterUpscale unknown exception caught");
    }
}

void EvaluateBeforeUpscale(ID3D12GraphicsCommandList* cmdList, NVSDK_NGX_Parameter* params,
                           ID3D12CommandQueue* timingQueue, bool rayReconstruction,
                           unsigned long long submissionEpoch, unsigned long long historyKey)
{
    try
    {
        std::lock_guard<std::recursive_mutex> nrLock(g_nrMutex);
        const auto pipeline = RuntimePipeline(*Config::Instance());
        const NrContextScope contextScope(PipelineContextFor(pipeline, true));
        g_nr.wroteTarget = false;
        g_nr.preOriginalReady = false;
        const auto dispatchesBefore = g_nr.successfulDispatches;
        EvaluateInternal(cmdList, params, true, timingQueue, rayReconstruction, false, submissionEpoch, historyKey);

        // EvaluateInternal's success counter is incremented only after the full model/resolve path has
        // completed. That lets this wrapper distinguish a build-only or missing-input call from a result
        // that is safe to hand to the game's upscaler.
        g_nr.wroteTarget = g_nr.successfulDispatches != dispatchesBefore;
        if (g_nr.wroteTarget)
            g_nr.wroteTarget = StagePreUpscaleResult(cmdList, params);
    }
    catch (const std::exception& e)
    {
        LOG_ERROR("DLSS-NR EvaluateBeforeUpscale exception: {}", e.what());
    }
    catch (...)
    {
        LOG_ERROR("DLSS-NR EvaluateBeforeUpscale unknown exception caught");
    }
}

ID3D12Resource* PreUpscaleResult()
{
    const auto pipeline = RuntimePipeline(*Config::Instance());
    auto& preContext = NrContextState(PipelineContextFor(pipeline, true));
    return preContext.wroteTarget ? preContext.preOut : nullptr;
}

// The pass. Resources in, nothing read from anywhere the caller cannot see.

void ProbeD3D11(void* d3d11Device)
{
    static bool done = false;

    if (done || d3d11Device == nullptr)
        return;

    // Every other entry point in this file takes the lock before touching g_nr; this one was reaching
    // EnsureForwarder without it.
    std::lock_guard<std::recursive_mutex> nrLock(g_nrMutex);

    // Opt in only. See the note on DlssNrProbeD3D11: this is the one call in the pass that reaches
    // into a subsystem on the game's own device rather than reading something we already hold.
    if (!Config::Instance()->DlssNrProbeD3D11.value_or_default())
        return;

    done = true;

    if (!EnsureForwarder())
        return;

    auto probe = (int (*)(const wchar_t*)) GetProcAddress(g_nr.forwarder, "dlssnr_d3d11_probe");
    auto init = (int (*)(const wchar_t*, const wchar_t*, void*, int, int*, int*)) GetProcAddress(
        g_nr.forwarder, "dlssnr_d3d11_init");

    if (probe == nullptr || init == nullptr)
    {
        LOG_INFO("DLSS-NR D3D11: this forwarder has no D3D11 probe");
        return;
    }

    auto snippet = Util::FindFilePath(g_dllDir, "nvngx_dlssnr.dll");

    if (!snippet.has_value())
        snippet = Util::FindFilePath(Util::ExePath().remove_filename(), "nvngx_dlssnr.dll");

    if (!snippet.has_value())
        return;

    // Four bits, one per entry point: init 1, create 2, evaluate 4, release 8.
    const int bits = probe(snippet->wstring().c_str());

    // And the question NGX has an API for. Asked first because it creates nothing: if the feature
    // declines D3D11 here, that is the feature's own answer rather than our reading of a failed init.
    auto requirements = (int (*)(const wchar_t*, void*, unsigned int*, unsigned int*, unsigned int*))
        GetProcAddress(g_nr.forwarder, "dlssnr_d3d11_requirements");

    if (requirements != nullptr)
    {
        // The adapter the game is actually running on. Without it the query answers
        // AdapterUnsupported, which looks like a verdict on the hardware and is really a verdict on
        // the question -- that is what the first attempt got, on a 5080.
        IDXGIAdapter* adapter = nullptr;
        IDXGIFactory1* factory = nullptr;

        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && factory != nullptr)
            factory->EnumAdapters(0, &adapter);

        unsigned int supported = 0xFFFFFFFFu;
        unsigned int minArch = 0;
        unsigned int minOs = 0;
        const int rc = requirements(snippet->wstring().c_str(), adapter, &supported, &minArch, &minOs);

        const char* meaning = supported == 0        ? "SUPPORTED"
                              : (supported & 16)    ? "NotImplemented -- the feature has no D3D11 path"
                              : (supported & 4)     ? "AdapterUnsupported"
                              : (supported & 2)     ? "DriverVersionUnsupported"
                              : (supported & 8)     ? "OSVersionBelowMinimum"
                              : (supported & 1)     ? "CheckNotPresent"
                                                    : "unknown";

        LOG_WARN("DLSS-NR D3D11: GetFeatureRequirements {} ({}), FeatureSupported 0x{:X} -- {}. "
                 "minimum architecture 0x{:X}, minimum OS 0x{:X}",
                 rc, NgxResultName((unsigned int) rc), supported, meaning, minArch, minOs);

        if (adapter != nullptr)
            adapter->Release();

        if (factory != nullptr)
            factory->Release();
    }

    LOG_INFO("DLSS-NR D3D11: entry points resolved {}/15 (init {}, create {}, evaluate {}, release {})",
             bits, (bits & 1) ? "yes" : "no", (bits & 2) ? "yes" : "no", (bits & 4) ? "yes" : "no",
             (bits & 8) ? "yes" : "no");

    if (bits != 15)
    {
        LOG_INFO("DLSS-NR D3D11: incomplete surface, the bridge stays the only route");
        return;
    }

    // Four ways of asking, since the feature has already said it supports this platform.
    int attempt = 0;
    int results[4] = { -9, -9, -9, -9 };

    const int result = init(snippet->wstring().c_str(), State::Instance().NVNGX_ApplicationDataPath.c_str(),
                            d3d11Device, 0x0000015, &attempt, results);

    static const char* kNames[4] = { "Init_Ext on our own copy", "Init on our own copy",
                                     "Init_Ext on the shared module", "Init on the shared module" };

    for (int i = 0; i < 4; ++i)
    {
        LOG_INFO("DLSS-NR D3D11:   {} -> {} ({})", kNames[i], results[i],
                 results[i] == -2   ? "module not loaded"
                 : results[i] == -3 ? "export missing"
                 : results[i] == -9 ? "not reached"
                                    : NgxResultName((unsigned int) results[i]));
    }

    if (result == 1)
        LOG_WARN("DLSS-NR D3D11: initialised, via {}. The feature already said this platform is "
                 "supported; now the call works too. Next is a feature create on a device context.",
                 attempt > 0 ? kNames[attempt - 1] : "?");
    else
        // Deliberately not "so the bridge is required". GetFeatureRequirements answers 0x0 SUPPORTED
        // with a minimum architecture this card meets, so the platform is not the obstacle and saying
        // otherwise here would be printing a conclusion the evidence does not carry.
        LOG_WARN("DLSS-NR D3D11: every init variant refused, last {} ({}) -- though the feature itself "
                 "reports this platform as supported, so the obstacle is in how it is being called",
                 result, NgxResultName((unsigned int) result));
}

CalibrationReading Calibration()
{
    const NrState& state = *g_lastNr;
    CalibrationReading r {};
    r.suggestion = state.calibSuggestion;
    r.steadiness = state.calibSteadiness;
    r.samples = state.calibCount;
    r.usable = state.calibUsable;
    r.why = state.calibWhy;
    return r;
}

bool IsRunning()
{
    for (const NrState* state : { &g_nrDefault, &g_nrIsolated[0], &g_nrIsolated[1], &g_nrIsolated[2] })
        if (state->feature != nullptr && !state->failed)
            return true;

    return false;
}

const char* FailureReason()
{
    if (g_lastNr->failed)
        return g_lastNr->reason;

    for (const NrState* state : { &g_nrDefault, &g_nrIsolated[0], &g_nrIsolated[1], &g_nrIsolated[2] })
        if (state->failed)
            return state->reason;

    return "";
}

// What the game offers by way of exposure, and what has been read from it. For the menu, so a user
// can see whether this game supplies one at all without having to read a log.
ExposureStatus GameExposureStatus()
{
    const NrState& state = *g_lastNr;
    ExposureStatus s {};
    s.seenFrames = state.exposureFrames;
    s.offeredNow = state.exposureOfferedNow;
    s.everOffered = state.exposureEverOffered;
    s.exposure = state.gameExposure;
    s.preExposure = state.gamePreExposure;
    return s;
}

AutoExposureStatus GetAutoExposureStatus()
{
    const NrState& state = *g_lastNr;
    AutoExposureStatus s {};
    s.seenFrames = state.autoExposureFrames;
    s.active = state.autoExposureReadable;
    s.exposure = state.autoExposureValue;
    s.preExposure = state.autoExposurePreExposure;
    return s;
}

std::optional<double> LastGpuTime() { return g_lastGpuTime; }



void RequestCapture(unsigned int frames)
{
    const auto configuredPipeline = PipelineFromConfig(*Config::Instance());
    const auto activePipeline = ActivePipeline();
    if (configuredPipeline.requiresStageIsolation || activePipeline.requiresStageIsolation)
    {
        static bool warned = false;
        if (!warned)
        {
            warned = true;
            LOG_WARN("DLSS-NR capture skipped for stage-isolated pipeline; configured='{}' active='{}'; "
                     "capture is disabled on this command-list topology",
                     PipelineDescription(configuredPipeline),
                     PipelineDescription(activePipeline));
        }
        return;
    }

    ClearCaptureDirectory();
    g_capture.request(frames);
}

bool CaptureInProgress() { return g_capture.isActive(); }

void ShutdownNrContext()
{
    auto& retired = ActiveNrRetired();
    for (auto& r : retired)
    {
        if (r.feature != nullptr && r.release != nullptr)
            r.release(r.feature);

        if (r.resource != nullptr)
            r.resource->Release();
    }

    retired.clear();

    if (g_nr.feature != nullptr && g_nr.release != nullptr)
        g_nr.release(g_nr.feature);

    g_nr.feature = nullptr;
    g_nr.featurePendingSubmission = false;

    for (unsigned int pass = 1; pass < DlssNr::MaxPassCount; ++pass)
    {
        void*& f = g_nr.passFeature[pass];
        if (f != nullptr && g_nr.release != nullptr)
            g_nr.release(f);

        f = nullptr;
        g_nr.passNeedsReset[pass] = false;
        g_nr.passCreateFailed[pass] = false;
        g_nr.passPendingSubmission[pass] = false;
    }

    if (g_nr.output != nullptr)
    {
        g_nr.output->Release();
        g_nr.output = nullptr;
    }

    if (g_nr.passScratch != nullptr)
    {
        g_nr.passScratch->Release();
        g_nr.passScratch = nullptr;
    }
    g_nr.passScratchFailed = false;

    if (g_nr.colorCopy != nullptr)
    {
        g_nr.colorCopy->Release();
        g_nr.colorCopy = nullptr;
    }

    if (g_nr.hdrCopy != nullptr)
    {
        g_nr.hdrCopy->Release();
        g_nr.hdrCopy = nullptr;
    }

    if (g_nr.activeColor != nullptr)
    {
        g_nr.activeColor->Release();
        g_nr.activeColor = nullptr;
    }

    if (g_nr.preOut != nullptr)
    {
        g_nr.preOut->Release();
        g_nr.preOut = nullptr;
    }
    g_nr.preWidth = 0;
    g_nr.preHeight = 0;
    g_nr.preFormat = DXGI_FORMAT_UNKNOWN;
    g_nr.wroteTarget = false;
    g_nr.frameGenerationPaused = false;
    g_nr.lastSubmissionView.valid = false;
    g_nr.alternateViewSkips = 0;

    if (g_nr.preOriginal != nullptr)
    {
        g_nr.preOriginal->Release();
        g_nr.preOriginal = nullptr;
    }

    if (g_nr.depthUpscaled != nullptr)
    {
        g_nr.depthUpscaled->Release();
        g_nr.depthUpscaled = nullptr;
    }
    if (g_nr.motionUpscaled != nullptr)
    {
        g_nr.motionUpscaled->Release();
        g_nr.motionUpscaled = nullptr;
    }
    g_nr.guideUpscaleWidth = 0;
    g_nr.guideUpscaleHeight = 0;
    g_nr.guideUpscaleDepthFailed = false;
    g_nr.guideUpscaleMotionFailed = false;

    g_nr.preOriginalWidth = 0;
    g_nr.preOriginalHeight = 0;
    g_nr.preOriginalFormat = DXGI_FORMAT_UNKNOWN;
    g_nr.preOriginalReady = false;

    if (g_nr.colorSmall != nullptr)
    {
        g_nr.colorSmall->Release();
        g_nr.colorSmall = nullptr;
    }
    if (g_nr.depthSmall != nullptr)
    {
        g_nr.depthSmall->Release();
        g_nr.depthSmall = nullptr;
    }
    if (g_nr.motionSmall != nullptr)
    {
        g_nr.motionSmall->Release();
        g_nr.motionSmall = nullptr;
    }

    if (g_nr.superUp != nullptr)
    {
        delete g_nr.superUp;
        g_nr.superUp = nullptr;
    }

    if (g_nr.superDown != nullptr)
    {
        delete g_nr.superDown;
        g_nr.superDown = nullptr;
    }

    for (ID3D12Resource** r : { &g_nrResidual.residualEdited, &g_nrResidual.residualHistory[0],
                               &g_nrResidual.residualHistory[1], &g_nrResidual.residualComposed })
        if (*r != nullptr)
        {
            (*r)->Release();
            *r = nullptr;
        }
    g_nrResidual.residualPair.Cancel();
    g_nrResidual.residualStoreValid = false;
    g_nrResidual.residualHistoryPrimed = false;
    g_nrResidual.residualHistoryIndex = 0;

    if (g_nr.outputNative != nullptr)
    {
        g_nr.outputNative->Release();
        g_nr.outputNative = nullptr;
    }

    if (g_nr.heldColor != nullptr)
    {
        g_nr.heldColor->Release();
        g_nr.heldColor = nullptr;
    }
    g_nr.heldActive = false;

    if (g_nr.meter != nullptr)
    {
        g_nr.meter->Release();
        g_nr.meter = nullptr;
    }

    if (g_nr.autoExposure != nullptr)
    {
        g_nr.autoExposure->Release();
        g_nr.autoExposure = nullptr;
    }
    g_nr.autoExposureReadable = false;
    g_nr.autoExposureValue = 0.0f;
    g_nr.autoExposurePreExposure = 1.0f;
    g_nr.autoExposureFrames = 0;
    g_nr.exposureReadbackSource = 0;
    g_nr.exposureSettingWasOn = false;

    if (g_nr.calib != nullptr)
    {
        g_nr.calib->Release();
        g_nr.calib = nullptr;
    }

    for (auto& r : g_nr.calibReadback)
    {
        if (r != nullptr)
        {
            r->Release();
            r = nullptr;
        }
    }

    g_nr.calibFrames = 0;
    g_nr.calibCount = 0;
    g_nr.calibSuggestion = 0.0f;
    g_nr.calibSteadiness = 0.0f;
    g_nr.calibUsable = false;
    g_nr.calibWhy = "measuring...";

    for (auto& rb : g_nr.meterReadback)
    {
        if (rb != nullptr)
        {
            rb->Release();
            rb = nullptr;
        }
    }

    // The slots these flags describe have just been released, so nothing may vouch for what the next
    // buffers happen to contain. gameExposure is deliberately NOT cleared here: a recreate is a
    // transition within the same scene, and dropping to the slider for a few frames would be the
    // flicker the held value exists to prevent. The user switching the option off is the case where
    // the held value has to go, and that is handled at the edge in Dispatch.
    for (uint32_t& kind : g_nr.meterExposureKind)
        kind = 0u;

    g_nr.meterFrames = 0;


    if (g_nr.depthClone != nullptr)
    {
        g_nr.depthClone->Release();
        g_nr.depthClone = nullptr;
    }



    if (g_nr.motionClone != nullptr)
    {
        g_nr.motionClone->Release();
        g_nr.motionClone = nullptr;
    }

    g_capture.release();
    g_gpuTime.reset();
    g_ngxTime.reset();
    g_lastNgxTime.reset();
    g_lastGpuTime.reset();

    g_compose.reset();
}

void Shutdown()
{
    std::lock_guard<std::recursive_mutex> nrLock(g_nrMutex);
    DeferredSr::Shutdown();

    for (const auto context : { PipelineRuntimeContext::Shared,
                                PipelineRuntimeContext::BeforeSr,
                                PipelineRuntimeContext::BetweenSrFg,
                                PipelineRuntimeContext::AfterFg })
    {
        const NrContextScope contextScope(context);
        ShutdownNrContext();
    }

    g_nrFeatureCreateClaim = {};
}
} // namespace DlssNr
