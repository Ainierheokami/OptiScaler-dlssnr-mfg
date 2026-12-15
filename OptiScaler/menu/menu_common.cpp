#include "pch.h"
#include <framegen/dlssg/MfgUnlockerHost.h>
#include <plugins/PluginApi.h>
#include "menu_common.h"
#include "Localization.h"
#include <dlssnr/DlssNr_ExposureScan.h>

#include <algorithm>
#include <cfloat>

#include <dlssnr/DlssNr.h>
#include <dlssnr/DlssNrFeature_Vk.h>

#include "input/input_system.h"

#include "font/Hack_Compressed.h"

#include <proxies/XeSS_Proxy.h>
#include <proxies/XeFG_Proxy.h>
#include <proxies/FfxApi_Proxy.h>
#include <proxies/Streamline_Proxy.h>

#include <framegen/dlssg/MfgUnlock.h>
#include <framegen/dlssg/AmpereMfgLoader.h>
#include <MfgUnlockPolicy.h>

#include <nvapi/fakenvapi.h>
#include <hooks/Reflex_Hooks.h>

#include <version_check.h>

#include <upscaler_time/UpscalerTime_Vk.h>

#include <imgui/imgui_internal.h>
#include <imgui/ImGuiNotify.hpp>
#include <imgui/imgui_impl_win32.h>
#include <imgui/imgui_impl_uwp.h>

#include <mutex>
#include <cstdarg>

#include <array>
#include <chrono>
#include <memory>
#include <type_traits>
#include <misc/IdentifyGpu.h>
#include <hooks/Xell_Hooks.h>
#include <low_latency/input/input_common.h>

enum class UiTargetMode
{
    SDR,
    LinearHDR,
    ScRGB,
    PQ,
    HLG
};

#define MARK_ALL_BACKENDS_CHANGED()                                                                                    \
    for (auto& singleChangeBackend : State::Instance().changeBackend)                                                  \
        singleChangeBackend.second = true;

static float fontSize = 14.0f; // just changing this doesn't make other elements scale ideally
// NR's GPU time from whichever backend is running it. The overlay and the dashboard read only the
// D3D12 timer, so a Vulkan game never showed an NR time there (the NR panel already chose per API).
static std::optional<double> ActiveNrGpuTime()
{
    return DlssNr::IsRunningVk() ? DlssNr::LastGpuTimeVk() : DlssNr::LastGpuTime();
}

static ImVec2 overlaySize(0.0f, 0.0f);
static ImVec2 overlayPosition(-1000.0f, -1000.0f);
static bool _hdrTonemapApplied = false;
static ImVec4 SdrColors[ImGuiCol_COUNT];

// This ImGui build disables the obsolete convenience range helpers. Keep the CJK range local and
// explicit so the Chinese menu does not depend on the compiler's active code page or on an ImGui
// API that is intentionally unavailable in this project.
static const ImWchar* ChineseGlyphRanges()
{
    static constexpr ImWchar ranges[] = { 0x2000, 0x206F, 0x2190, 0x21FF, 0x3000, 0x303F,
                                          0x4E00, 0x9FFF, 0xFF00, 0xFFEF, 0 };
    return ranges;
}

static bool inputMenu = false;
static bool inputFG = false;
static bool inputFps = false;
static bool inputFpsCycle = false;
static uint64_t lastInputTick = 0;
constexpr uint64_t debounceThreshold = 1000;

static bool hasGamepad = false;
static bool ffxInitTried = false;
static bool xefgInitTried = false;
static std::string windowTitle;
static std::string selectedUpscalerName = "";
static Upscaler currentBackend = Upscaler::Reset;
static std::string currentBackendName = "";
static int refreshRate = 0;
static ImVec2 lastPosition(-1000.0f, -1000.0f);

static ImVec2 splashPosition(-1000.0f, -1000.0f);
static ImVec2 splashSize(0.0f, 0.0f);
static double splashStart = 0.0;
static double splashLimit = 0.0;
static std::vector<std::string> splashText = { "Cope smarter, not harder",
                                               "Coping is strong with this one...",
                                               "This is where the fun begins...",
                                               "Got any more of them scalers?...",
                                               "Fake pixels and even faker frames...",
                                               "Fake frames, get your fake frames...",
                                               "I'm here to kick pixels and chew frames...",
                                               "I find your lack of supersampling disturbing...",
                                               "Frame by frame, I scale-up!",
                                               "Resistance is futile. Your pixels will be upscaled.",
                                               "I've got 99 problems, but low-res ain't one.",
                                               "It's over, DLSS, I have the higher ground!",
                                               "This isn't the resolution you're looking for",
                                               "To infinity and beyond... with ray tracing off",
                                               "I have a bad feeling about this frame pacing",
                                               "It's Dangerous to Go Alone-Take This Upscaler",
                                               "Upscaled beyond recognition.",
                                               "Trust the process. Ignore the shimmer.",
                                               "Real fake frames. Certified.",
                                               "The illusion of performance",
                                               "This upscaler belongs in a museum!",
                                               "Because native rendering is overrated.",
                                               "The more you upscaler, the more you save",
                                               "It's never too late to buy a better GPU",
                                               "We don't need real pixels where we're going",
                                               "Did you know that Intel released XeFG for everyone?",
                                               "MFG only enables after provider validation",
                                               "Some of those pixels might even be real!",
                                               "Just don't look too closely at the image",
                                               "Even supports \"software\" XeSS!",
                                               "It's too blurry to go alone, take RCAS with you",
                                               "Thanks nitec, back to you nitec",
                                               "Tested and approved by By-U",
                                               "0.8 was an inside job",
                                               "FSR4 DP4a wenETA, AMD plz",
                                               "OptiCopers, assemble!",
                                               "The Way It's Meant To Be Upscaled",
                                               "Your game may not even crash today",
                                               "Expanded and Enhanced",
                                               "It's only my 5th crash today",
                                               "Latency with FG? But I have good internet",
                                               "Console peasants can't do that",
                                               "Hope you don't have a good eyesight",
                                               "Such an aggressive upscaling? A bold move",
                                               "I almost don't feel the input lag",
                                               "And that's how you get to 60 FPS",
                                               "Together We Upscale",
                                               "For upscalers, by upscalers",
                                               "Opti Sports, it's in the sampling",
                                               "Render in your world. Upscale in ours",
                                               "All your pixels are belong to us",
                                               "Upscaling for the masses, not the classes",
                                               "Generating discord since 2023",
                                               "Enabling DLSS since 2023",
                                               "[REDACTED] never looked better",
                                               "Free and always free",
                                               "Getting unshackled from green chains in progress...",
                                               "Verified MFG beats imaginary frame counts",
                                               "Compiling shaders... ETA: 05h:49m",
                                               "Did you really just pay 70 EUR for this game?!",
                                               "Guess who forgot about a nullptr check again",
                                               "AI can't outslop this",
                                               "Guess we're pre-alpha build demos now",
                                               "New app on the block - TH",
                                               "One more stutter and I might lose it",
                                               "Mostly stable, unlike the driver",
                                               "Vul... what? ~AMD",
                                               "My 8 points are floating",
                                               "No floating here - I'm strictly between -128 and 127",
                                               "Fake it til you bake it",
                                               "Worst case just turn it off and on",
                                               "*On a generative damage control mode at geometry level*",
                                               "Deep Learning Slop Sampling 5",
                                               "2D AI filters, now powered by just 2x 5090s",
                                               "Neural Slop Sampling with DLSS5",
                                               "DLSS 5 - the way it's meant to be slopped",
                                               "Just when I think I'm out, they scale me back in",
                                               "Like going in the first gear on the highway",
                                               "Nitec's Bizarre Upscaling",
                                               "\"Framegen really attracts some strange clientelle\"",
                                               "How to remove those corny messages?!",
                                               "<Your funny text goes here>" };

static std::string updateNoticeTag;
static std::string updateNoticeUrl;
static float lastMenuScale = 0.0f;
static CustomOptional<uint32_t> comboPreset { 0 };
static int lastKey = 0;
static bool inputDlssNr = false;
static bool capturingKey = false;

template <typename T, size_t N> struct RingBuffer
{
    std::array<T, N> data {};
    size_t head { 0 };
    size_t count { N };
    double sum { 0.0 };

    RingBuffer() { data.fill(static_cast<T>(0)); }

    void Push(T v)
    {
        if (count == N)
        {
            sum -= data[head];
        }
        else
        {
            ++count;
        }
        data[head] = v;
        sum += v;
        head = (head + 1) % N;
    }

    size_t Size() const { return N; }

    T At(size_t i) const
    {
        size_t start = head;
        return data[(start + i) % N];
    }

    float Average() const { return static_cast<float>(sum / static_cast<double>(N)); }
};

const int plotWidth = 360;
static RingBuffer<float, plotWidth> gFrameTimes;
static RingBuffer<float, plotWidth> gUpscalerTimes;

inline std::string StrFmt(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int len = std::vsnprintf(nullptr, 0, fmt, args);
    va_end(args);
    std::string out(len, '\0');
    va_start(args, fmt);
    std::vsnprintf(out.data(), len + 1, fmt, args);
    va_end(args);
    return out;
}

void MenuCommon::UpdateManualInput(HWND targetHwnd)
{
    OptiInput::BeginFrame(targetHwnd);

    const auto config = Config::Instance();

    auto CheckShortcut = [&](int vk, bool& inputFlag, const char* logMessage)
    {
        if (inputFlag)
            return;

        if (vk <= 0 || vk >= 256)
            return;

        if (OptiInput::IsKeyReleased(vk))
        {
            lastKey = vk;
            // receivingWmInputs = false;
            inputFlag = true;
            LOG_DEBUG("{}", logMessage);
        }
    };

    const auto currentTick = GetTickCount64();
    const bool canAcceptInputs = lastInputTick + debounceThreshold < currentTick;

    if (!capturingKey && canAcceptInputs)
    {
        CheckShortcut(config->ShortcutKey.value_or_default(), inputMenu, "Menu key pressed, will be switching menu");
        CheckShortcut(config->FpsShortcutKey.value_or_default(), inputFps, "Menu key pressed, will be switching FPS");
        CheckShortcut(config->FGShortcutKey.value_or_default(), inputFG, "Menu key pressed, will be switching FG mode");
        CheckShortcut(config->FpsCycleShortcutKey.value_or_default(), inputFpsCycle,
                      "Menu key pressed, will be switching FPS mode");
        CheckShortcut(config->DlssNrToggleKey.value_or_default(), inputDlssNr,
                      "Neural Rendering key pressed, will be toggling the pass");
    }
    else if (capturingKey)
    {
        lastInputTick = currentTick;
    }

    lastKey = OptiInput::GetLastPressedKey();
}

void MenuCommon::ShowTooltip(const char* tip)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(MenuText::Translate(tip));
        ImGui::EndTooltip();
    }
}

void MenuCommon::ShowHelpMarker(const char* tip)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    ShowTooltip(tip);
}

void MenuCommon::ShowResetButton(CustomOptional<bool, NoDefault>* initFlag, std::string buttonName)
{
    ImGui::SameLine();

    ImGui::BeginDisabled(!initFlag->has_value());

    ImGui::PushID(buttonName.c_str());
    if (ImGui::Button(MENU_AUTO("Reset")))
    {
        initFlag->reset();
        ReInitUpscaler();
    }
    ImGui::PopID();

    ImGui::EndDisabled();
}

inline void MenuCommon::ReInitUpscaler()
{
    if (!State::Instance().currentFeature)
        return;

    if (State::Instance().currentFeature->GetUpscalerType() == Upscaler::DLSSD)
        State::Instance().newBackend = Upscaler::DLSSD;
    else
        State::Instance().newBackend = currentBackend;

    MARK_ALL_BACKENDS_CHANGED();
}

void MenuCommon::SeparatorWithHelpMarker(const char* label, const char* tip)
{
    auto marker = "(?) ";
    const char* translatedLabel = MenuText::Translate(label);
    ImGui::SeparatorTextEx(0, translatedLabel, ImGui::FindRenderedTextEnd(translatedLabel),
                           ImGui::CalcTextSize(marker, ImGui::FindRenderedTextEnd(marker)).x);
    ShowHelpMarker(tip);
}

class Keybind
{
    std::string name;
    int id;
    bool waitingForKey = false;

  public:
    Keybind(std::string name, int id) : name(name), id(id) {}

    static std::string KeyNameFromVirtualKeyCode(USHORT virtualKey)
    {
        if (virtualKey == (USHORT) UnboundKey)
            return "Unbound";

        UINT scanCode = MapVirtualKeyW(virtualKey, MAPVK_VK_TO_VSC);

        // Keys like Home would display as Num 0 without this fix
        switch (virtualKey)
        {
        case VK_INSERT:
        case VK_DELETE:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_NUMLOCK:
        case VK_DIVIDE:
        case VK_RCONTROL:
        case VK_RMENU:
            scanCode |= 0xE000;
            break;
        }

        LONG lParam = (scanCode & 0xFF) << 16;
        if (scanCode & 0xE000)
            lParam |= 1 << 24;

        wchar_t buf[64] = {};
        if (GetKeyNameTextW(lParam, buf, static_cast<int>(std::size(buf))) != 0)
            return wstring_to_string(buf);

        return "Unknown";
    }

    void Render(CustomOptional<int>& configKey)
    {
        ImGui::PushID(id);
        if (ImGui::Button(MENU_AUTO(name.c_str())))
        {
            waitingForKey = true;
            capturingKey = true;
            lastKey = 0;
        }
        ImGui::PopID();

        if (waitingForKey)
        {
            ImGui::SameLine();
            ImGui::Text(MENU_AUTO("Press any key..."));

            if (lastKey == 0 || lastKey == VK_LBUTTON || lastKey == VK_RBUTTON || lastKey == VK_MBUTTON)
                return;

            if (lastKey == VK_ESCAPE)
            {
                waitingForKey = false;
                capturingKey = false;
                return;
            }

            if (lastKey == VK_BACK)
                lastKey = UnboundKey;

            configKey = lastKey;
            waitingForKey = false;
            capturingKey = false;
            return;
        }

        ImGui::SameLine();
        ImGui::Text(KeyNameFromVirtualKeyCode(configKey.value_or_default()).c_str());

        ImGui::SameLine();
        ImGui::PushID(id);
        if (ImGui::Button(MENU_AUTO("R")))
        {
            configKey.reset();
        }
        ImGui::PopID();
    }
};

Upscaler MenuCommon::GetBackendCode(const API api)
{
    if (auto feature = State::Instance().currentFeature)
        return feature->GetUpscalerType();

    Upscaler upscaler;

    if (api == DX11)
        upscaler = Config::Instance()->Dx11Upscaler.value_or_default();
    else if (api == DX12)
        upscaler = Config::Instance()->Dx12Upscaler.value_or_default();
    else
        upscaler = Config::Instance()->VulkanUpscaler.value_or_default();

    return upscaler;
}

void MenuCommon::GetCurrentBackendInfo(const API api, Upscaler& upscaler, std::string* name)
{
    upscaler = GetBackendCode(api);
    *name = UpscalerDisplayName(upscaler, api);
}

void MenuCommon::RenderUpscalerCombo(const API api, Upscaler currentUpscaler, const std::vector<Upscaler>& options)
{
    auto primaryGpu = IdentifyGpu::getPrimaryGpu();

    // Determine display name
    Upscaler targetBackend = State::Instance().newBackend;
    if (targetBackend == Upscaler::Reset)
        targetBackend = currentUpscaler;

    std::string selectedName = UpscalerDisplayName(targetBackend, api);

    if (ImGui::BeginCombo("##UpscalerCombo", selectedName.c_str()))
    {
        for (auto opt : options)
        {
            // Check if GPU is capable of a given backend
            if (opt == Upscaler::DLSS && !primaryGpu.dlssCapable)
                continue;

            // Not all Intel GPUs support native DX11 XeSS but don't think we have a good way to check exactly
            if (opt == Upscaler::XeSS && api == API::DX11 && primaryGpu.vendorId != VendorId::Intel)
                continue;

            bool isSelected = (currentUpscaler == opt);
            if (ImGui::Selectable(UpscalerDisplayName(opt, api).c_str(), isSelected))
            {
                State::Instance().newBackend = opt;
            }
        }
        ImGui::EndCombo();
    }
}

void MenuCommon::AddDx11Backends(Upscaler upscaler)
{
    RenderUpscalerCombo(API::DX11, upscaler,
                        { Upscaler::XeSS, Upscaler::FSR22, Upscaler::FSR31, Upscaler::XeSS_on12, Upscaler::FSR21_on12,
                          Upscaler::FSR22_on12, Upscaler::FFX_on12, Upscaler::DLSS, Upscaler::DLSS_on12 });
}

void MenuCommon::AddDx12Backends(Upscaler upscaler)
{
    RenderUpscalerCombo(API::DX12, upscaler,
                        { Upscaler::XeSS, Upscaler::FSR21, Upscaler::FSR22, Upscaler::FFX, Upscaler::DLSS });
}

void MenuCommon::AddVulkanBackends(Upscaler upscaler)
{
    RenderUpscalerCombo(API::Vulkan, upscaler,
                        { Upscaler::XeSS, Upscaler::FSR21, Upscaler::FSR22, Upscaler::FFX, Upscaler::FSR21_on12,
                          Upscaler::FFX_on12, Upscaler::DLSS });
}

template <HasDefaultValue B> void MenuCommon::AddResourceBarrier(std::string name, CustomOptional<int32_t, B>* value)
{
    const char* states[] = { "AUTO",
                             "COMMON",
                             "VERTEX_AND_CONSTANT_BUFFER",
                             "INDEX_BUFFER",
                             "RENDER_TARGET",
                             "UNORDERED_ACCESS",
                             "DEPTH_WRITE",
                             "DEPTH_READ",
                             "NON_PIXEL_SHADER_RESOURCE",
                             "PIXEL_SHADER_RESOURCE",
                             "STREAM_OUT",
                             "INDIRECT_ARGUMENT",
                             "COPY_DEST",
                             "COPY_SOURCE",
                             "RESOLVE_DEST",
                             "RESOLVE_SOURCE",
                             "RAYTRACING_ACCELERATION_STRUCTURE",
                             "SHADING_RATE_SOURCE",
                             "GENERIC_READ",
                             "ALL_SHADER_RESOURCE",
                             "PRESENT",
                             "PREDICATION",
                             "VIDEO_DECODE_READ",
                             "VIDEO_DECODE_WRITE",
                             "VIDEO_PROCESS_READ",
                             "VIDEO_PROCESS_WRITE",
                             "VIDEO_ENCODE_READ",
                             "VIDEO_ENCODE_WRITE" };
    const int values[] = { -1,  0,   1,     2,      4,      8,      16,      32,       64,   128,
                           256, 512, 1024,  2048,   4096,   8192,   4194304, 16777216, 2755, 192,
                           0,   310, 65536, 131072, 262144, 524288, 2097152, 8388608 };

    int selected = value->value_or(-1);

    const char* selectedName = "";

    for (int n = 0; n < 28; n++)
    {
        if (values[n] == selected)
        {
            selectedName = states[n];
            break;
        }
    }

    if (ImGui::BeginCombo(MENU_AUTO(name.c_str()), MENU_AUTO(selectedName)))
    {
        if (ImGui::Selectable(MENU_AUTO(states[0]), !value->has_value()))
            value->reset();

        for (int n = 1; n < 28; n++)
        {
            if (ImGui::Selectable(MENU_AUTO(states[n]), selected == values[n]))
                *value = values[n];
        }

        ImGui::EndCombo();
    }
}

static uint32_t GetPresetIndex(IFeature* feature, bool dlssd = false)
{
    auto ratio = (float) feature->TargetWidth() / (float) feature->RenderWidth();

    if (!dlssd)
    {
        if (State::Instance().dlssPresetsOverridenByOpti)
        {
            LOG_DEBUG("DLSS Presets overridden by Opti, using Opti preset indices with ratio: {}", ratio);

            if (ratio <= (Config::Instance()->QualityRatio_UltraPerformance.value_or_default() + 0.01f))
            {
                return Config::Instance()->RenderPresetForAll.value_or(
                    Config::Instance()->RenderPresetUltraPerformance.value_or_default());
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Performance.value_or_default() + 0.01f))
            {
                return Config::Instance()->RenderPresetForAll.value_or(
                    Config::Instance()->RenderPresetPerformance.value_or_default());
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Balanced.value_or_default() + 0.01f))
            {
                return Config::Instance()->RenderPresetForAll.value_or(
                    Config::Instance()->RenderPresetBalanced.value_or_default());
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Quality.value_or_default() + 0.01f))
            {
                return Config::Instance()->RenderPresetForAll.value_or(
                    Config::Instance()->RenderPresetQuality.value_or_default());
            }
            else if (ratio <= (Config::Instance()->QualityRatio_UltraQuality.value_or_default() + 0.01f))
            {
                return Config::Instance()->RenderPresetForAll.value_or(
                    Config::Instance()->RenderPresetUltraQuality.value_or_default());
            }
            else
            {
                return Config::Instance()->RenderPresetForAll.value_or(
                    Config::Instance()->RenderPresetDLAA.value_or_default());
            }
        }
        else if (State::Instance().dlssPresetsOverriddenExternally)
        {
            LOG_DEBUG("DLSS Presets overridden externally, using external preset index: {}",
                      State::Instance().dlssRenderPresetExternal);

            return State::Instance().dlssRenderPresetExternal;
        }
        else
        {
            if (ratio <= (Config::Instance()->QualityRatio_UltraPerformance.value_or_default() + 0.01f))
            {
                return State::Instance().dlssRenderPresetUltraPerformance;
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Performance.value_or_default() + 0.01f))
            {
                return State::Instance().dlssRenderPresetPerformance;
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Balanced.value_or_default() + 0.01f))
            {
                return State::Instance().dlssRenderPresetBalanced;
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Quality.value_or_default() + 0.01f))
            {
                return State::Instance().dlssRenderPresetQuality;
            }
            else if (ratio <= (Config::Instance()->QualityRatio_UltraQuality.value_or_default() + 0.01f))
            {
                return State::Instance().dlssRenderPresetUltraQuality;
            }
            else
            {
                return State::Instance().dlssRenderPresetDLAA;
            }
        }
    }
    else
    {
        if (State::Instance().dlssdPresetsOverridenByOpti)
        {
            if (ratio <= (Config::Instance()->QualityRatio_UltraPerformance.value_or_default() + 0.01f))
            {
                return Config::Instance()->DLSSDRenderPresetForAll.value_or(
                    Config::Instance()->DLSSDRenderPresetUltraPerformance.value_or_default());
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Performance.value_or_default() + 0.01f))
            {
                return Config::Instance()->DLSSDRenderPresetForAll.value_or(
                    Config::Instance()->DLSSDRenderPresetPerformance.value_or_default());
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Balanced.value_or_default() + 0.01f))
            {
                return Config::Instance()->DLSSDRenderPresetForAll.value_or(
                    Config::Instance()->DLSSDRenderPresetBalanced.value_or_default());
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Quality.value_or_default() + 0.01f))
            {
                return Config::Instance()->DLSSDRenderPresetForAll.value_or(
                    Config::Instance()->DLSSDRenderPresetQuality.value_or_default());
            }
            else if (ratio <= (Config::Instance()->QualityRatio_UltraQuality.value_or_default() + 0.01f))
            {
                return Config::Instance()->DLSSDRenderPresetForAll.value_or(
                    Config::Instance()->DLSSDRenderPresetUltraQuality.value_or_default());
            }
            else
            {
                return Config::Instance()->DLSSDRenderPresetForAll.value_or(
                    Config::Instance()->DLSSDRenderPresetDLAA.value_or_default());
            }
        }
        else if (State::Instance().dlssdPresetsOverriddenExternally)
        {
            return State::Instance().dlssdRenderPresetExternal;
        }
        else
        {
            if (ratio <= (Config::Instance()->QualityRatio_UltraPerformance.value_or_default() + 0.01f))
            {
                return State::Instance().dlssdRenderPresetUltraPerformance;
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Performance.value_or_default() + 0.01f))
            {
                return State::Instance().dlssdRenderPresetPerformance;
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Balanced.value_or_default() + 0.01f))
            {
                return State::Instance().dlssdRenderPresetBalanced;
            }
            else if (ratio <= (Config::Instance()->QualityRatio_Quality.value_or_default() + 0.01f))
            {
                return State::Instance().dlssdRenderPresetQuality;
            }
            else if (ratio <= (Config::Instance()->QualityRatio_UltraQuality.value_or_default() + 0.01f))
            {
                return State::Instance().dlssdRenderPresetUltraQuality;
            }
            else
            {
                return State::Instance().dlssdRenderPresetDLAA;
            }
        }
    }

    return 0;
}

// TODO: disable presets based on the detected DLSS version
template <HasDefaultValue B> void MenuCommon::AddDLSSRenderPreset(std::string name, CustomOptional<uint32_t, B>* value)
{
    // clang-format off
    static const std::vector<MenuOption<uint32_t>> presets = {
        { NVSDK_NGX_DLSS_Hint_Render_Preset_Default, "DEFAULT", 
            "Whatever the game uses" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_A, "PRESET A",
            "Intended for Performance/Balanced/Quality modes.\nAn older variant best suited to combat ghosting...\nRemoved on recent versions!" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_B, "PRESET B",
            "Intended for Ultra Performance mode.\nSimilar to Preset A...\nRemoved on recent versions!" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_C, "PRESET C",
            "Intended for Performance/Balanced/Quality modes.\nGenerally favors current frame information...\nRemoved on recent versions!" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_D, "PRESET D",
            "Default preset for Performance/Balanced/Quality modes;\ngenerally favors image stability.\nRemoved on recent versions!" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_E, "PRESET E",
            "DLSS 3.7+, a better D preset\nRemoved on recent versions!" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_F, "PRESET F",
            "Default preset for Ultra Performance and DLAA modes\nRemoved on recent versions!" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_G, "PRESET G",
            "Unused" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_H_Reserved, "PRESET H",
            "Unused" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_I_Reserved, "PRESET I",
            "Unused" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_J, "PRESET J",
            "Similar to preset K. Preset J might exhibit slightly\nless ghosting...\n1st Gen Transformer" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_K, "PRESET K",
            "Default preset for DLAA/Balanced/Quality modes...\n1st Gen Transformer" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_L, "PRESET L",
            "Default for Ultra Perf mode\n2nd Gen Transformers" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_M, "PRESET M",
            "Default for Perf mode\n2nd Gen Transformer" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_N, "PRESET N",
            "Unused" },
        { NVSDK_NGX_DLSS_Hint_Render_Preset_O, "PRESET O",
            "Unused" },
        { NV_PRESET_LATEST, "Latest",
            "Latest supported by the dll" }
    };
    // clang-format on

    PopulateCombo(name, *value, presets);
}

template <HasDefaultValue B> void MenuCommon::AddDLSSDRenderPreset(std::string name, CustomOptional<uint32_t, B>* value)
{
    // We don't have DLSSD definitions so using raw values
    static const std::vector<MenuOption<uint32_t>> presets = {
        { 0, "DEFAULT", "Whatever the game uses" },
        { 1, "PRESET A", "Preset A\nRemoved on recent versions!" },
        { 2, "PRESET B", "Preset B\nRemoved on recent versions!" },
        { 3, "PRESET C", "Preset C\nRemoved on recent versions!" },
        { 4, "PRESET D", "Default model, Transformer" },
        { 5, "PRESET E", "Latest Transformer model\nMust use if DoF guide is needed" },
        { 6, "PRESET F", "Latest Transformer model\nMust use if DoF guide is needed" },
        { NV_PRESET_LATEST, "Latest", "Latest supported by the dll" }
    };

    PopulateCombo(name, *value, presets);
}

template <typename TStorage, typename T>
void MenuCommon::PopulateCombo(const std::string& name, TStorage& currentValue,
                               const std::vector<MenuOption<T>>& options)
{
    if (options.empty())
        return;

    // Assumes that different types mean that TStorage is std::optional
    T currentVal;
    if constexpr (std::is_same_v<TStorage, T>)
        currentVal = currentValue;
    else
        currentVal = currentValue.value_or(options[0].value);

    // Find the label for the currently selected item
    std::string preview = MENU_AUTO("Unknown");
    for (const auto& opt : options)
    {
        if (opt.value == currentVal)
        {
            preview = MENU_AUTO(opt.label.c_str());
            break;
        }
    }

    if (ImGui::BeginCombo(MENU_AUTO(name.c_str()), preview.c_str()))
    {
        for (const auto& opt : options)
        {
            if (opt.hidden)
                continue;

            if (opt.disabled)
                ImGui::BeginDisabled();

            bool isSelected = (currentVal == opt.value);
            if (ImGui::Selectable(MENU_AUTO(opt.label.c_str()), isSelected))
                currentValue = opt.value;

            // Show tooltip for the individual item if it exists
            if (!opt.tooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", MENU_AUTO(opt.tooltip.c_str()));

            if (opt.disabled)
                ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
}

static UiTargetMode getUiTargetMode()
{
    const auto& state = State::Instance();

    const bool fallback = !Config::Instance()->OverlayMenu.value_or_default();

    if (fallback)
    {
        // We have no reliable swapchain/output color-space information here.
        // Only classify the upscaled working image.
        if (state.currentFeature && state.currentFeature->IsHdr())
            return UiTargetMode::LinearHDR;

        return UiTargetMode::SDR;
    }

    const auto& output = state.outputColorSpace;

    // If SetColorSpace1 has not provided a known/valid color space,
    // fall back conservatively.
    if (!output.valid)
        return UiTargetMode::SDR;

    switch (output.transfer)
    {
    case ColorTransfer::Linear:
        // scRGB: linear Rec.709 RGB.
        //
        // hdrOutputActive is intentionally NOT required here.
        // A scRGB swapchain is still linear even when the physical output
        // is currently SDR. hdrOutputActive only affects the desired
        // reference-white scaling in toneMapColor().
        if (output.model == ColorModel::RGB && output.primaries == ColorPrimaries::Rec709)
        {
            return UiTargetMode::ScRGB;
        }

        break;

    case ColorTransfer::PQ:
        // Direct PQ UI rendering currently assumes RGB PQ / Rec.2020.
        //
        // Do not treat YCbCr PQ as an RGB render target.
        if (output.model == ColorModel::RGB && output.primaries == ColorPrimaries::Rec2020)
        {
            return UiTargetMode::PQ;
        }

        break;

    case ColorTransfer::HLG:
        // Current HLG UI path assumes an RGB render target.
        //
        // DXGI HLG modes are commonly YCbCr, so reject unsupported
        // combinations rather than applying an RGB HLG transform blindly.
        if (output.model == ColorModel::RGB && output.primaries == ColorPrimaries::Rec2020)
        {
            return UiTargetMode::HLG;
        }

        break;

    case ColorTransfer::SRGB:
        return UiTargetMode::SDR;

    case ColorTransfer::Unknown:
    default:
        break;
    }

    // Unsupported model / primaries / transfer combination.
    return UiTargetMode::SDR;
}

static float srgbToLinear(float x)
{
    x = std::clamp(x, 0.0f, 1.0f);

    if (x <= 0.04045f)
        return x / 12.92f;

    return std::pow((x + 0.055f) / 1.055f, 2.4f);
}

static float linearToPQ(float nits)
{
    // SMPTE ST.2084
    constexpr float m1 = 2610.0f / 16384.0f;
    constexpr float m2 = 2523.0f / 32.0f;
    constexpr float c1 = 3424.0f / 4096.0f;
    constexpr float c2 = 2413.0f / 128.0f;
    constexpr float c3 = 2392.0f / 128.0f;

    const float y = std::clamp(nits / 10000.0f, 0.0f, 1.0f);
    const float ym1 = std::pow(y, m1);

    return std::pow((c1 + c2 * ym1) / (1.0f + c3 * ym1), m2);
}

static float linearToHLG(float x)
{
    // BT.2100 HLG OETF
    constexpr float a = 0.17883277f;
    constexpr float b = 0.28466892f;
    constexpr float c = 0.55991073f;

    x = std::max(x, 0.0f);

    if (x <= (1.0f / 12.0f))
        return std::sqrt(3.0f * x);

    return a * std::log(12.0f * x - b) + c;
}

static ImVec4 linear709To2020(float r, float g, float b)
{
    return ImVec4(0.6274040f * r + 0.3292820f * g + 0.0433136f * b, 0.0690970f * r + 0.9195400f * g + 0.0113612f * b,
                  0.0163916f * r + 0.0880132f * g + 0.8955950f * b, 0.0f);
}

static ImVec4 legacyHdrToneMap(const ImVec4& color)
{
    constexpr float exposure = 1.0f;
    constexpr float strength = 1.0f;

    const float peak = std::max(color.x, std::max(color.y, color.z));

    if (peak <= 0.0f)
        return color;

    const float exposedPeak = peak * exposure;
    const float mappedPeak = exposedPeak / (1.0f + exposedPeak);

    const float reinhardScale = mappedPeak / peak;
    const float scale = 1.0f + (reinhardScale - 1.0f) * strength;

    return ImVec4(color.x * scale, color.y * scale, color.z * scale, color.w);
}

static ImVec4 toneMapColor(const ImVec4& color)
{
    const auto mode = getUiTargetMode();

    switch (mode)
    {
    case UiTargetMode::SDR:
        return color;

    case UiTargetMode::LinearHDR:
        return ImVec4(srgbToLinear(color.x), srgbToLinear(color.y), srgbToLinear(color.z), color.w);

    case UiTargetMode::ScRGB:
    {
        constexpr float scRgbReferenceWhiteNits = 80.0f;
        constexpr float hdrUiWhiteNits = 203.0f;

        const float uiWhiteNits = State::Instance().hdrOutputActive ? hdrUiWhiteNits : scRgbReferenceWhiteNits;

        const float scale = uiWhiteNits / scRgbReferenceWhiteNits;

        return ImVec4(srgbToLinear(color.x) * scale, srgbToLinear(color.y) * scale, srgbToLinear(color.z) * scale,
                      color.w);
    }

    case UiTargetMode::PQ:
        // Direct ImGui rendering into a nonlinear PQ target.
        //
        // Proper PQ encoding of vertex colors produces incorrect results
        // with the standard ImGui alpha blend state because blending then
        // happens in PQ space.
        //
        // Keep the known-good legacy compression until PQ rendering is
        // moved to a linear intermediate/composite pass.
        return legacyHdrToneMap(color);

    case UiTargetMode::HLG:
        // Same fundamental nonlinear-blending problem as PQ.
        // Conservative compatibility behavior for now.
        return legacyHdrToneMap(color);

    default:
        return color;
    }
}

static void MenuHdrCheck(ImGuiIO io)
{
    if (!_hdrTonemapApplied)
    {
        ImGuiStyle& style = ImGui::GetStyle();
        const auto mode = getUiTargetMode();

        LOG_INFO("Output HDR: {}, UI Mode: {}", State::Instance().hdrOutputActive, magic_enum::enum_name(mode));

        CopyMemory(SdrColors, style.Colors, sizeof(style.Colors));

        // Apply tone mapping to the ImGui style
        for (int i = 0; i < ImGuiCol_COUNT; ++i)
        {
            ImVec4 color = style.Colors[i];
            style.Colors[i] = toneMapColor(color);
        }

        _hdrTonemapApplied = true;
    }
}

static float MenuResolutionScale(ImGuiIO io)
{
    if (Config::Instance()->MenuScale.has_value())
        return Config::Instance()->MenuScale.value();

    // Calculate menu scale according to display resolution
    float y = State::Instance().screenHeight;

    if (io.DisplaySize.y != 0)
        y = (float) io.DisplaySize.y;

    // 1000p is minimum for 1.0 menu ratio
    float result = (float) ((int) (y / 108.0f)) / 10.0f;

    result = std::round(result * 10.0f) / 10.0f;

    if (result < 0.5f)
        result = 0.5f;

    if (result > 2.0f)
        result = 2.0f;

    return result;
}

inline static std::string GetSourceString(UINT source)
{
    switch (source)
    {
    case 1:
        return "RTV";
    case 2:
        return "SRV";
    case 4:
        return "UAV";
    case 8:
        return "OM";
    case 16:
        return "Ups";
    case 32:
        return "SCR";
    case 64:
        return "SGR";
    default:
        return std::format("{}", source);
    }
}

inline static std::string GetDispatchString(UINT source)
{
    switch (source)
    {
    case 512:
        return "DI";
    case 1024:
        return "DII";
    case 256:
        return "Disp";
    default:
        return std::format("{}", source);
    }
}

void MenuCommon::ApplyThemeStyle()
{
    if (ImGui::GetCurrentContext() == nullptr)
        return;

    ImGuiStyle& style = ImGui::GetStyle();

    auto conf = Config::Instance();
    bool lightTheme = conf->LightTheme.value_or_default();

    style.WindowRounding = 8.0f;
    style.ChildRounding = 6.0f;
    style.FrameRounding = 5.0f;
    style.PopupRounding = 6.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 5.0f;

    style.WindowBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;

    style.FrameBorderSize = 0.5f;
    style.TabBorderSize = 0.0f;

    style.ScrollbarSize = 10.0f;
    style.GrabMinSize = 10.0f;
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    style.FramePadding = ImVec2(7.0f, 4.0f);

    auto Clamp01 = [](float v) { return std::max(0.0f, std::min(v, 1.0f)); };

    auto Mix = [](const ImVec4& a, const ImVec4& b, float t, float alpha = 1.0f)
    { return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, alpha); };

    auto Luminance = [](const ImVec4& c) { return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f; };

    auto Saturate = [&](const ImVec4& color, float amount)
    {
        float lum = Luminance(color);

        return ImVec4(Clamp01(lum + (color.x - lum) * amount), Clamp01(lum + (color.y - lum) * amount),
                      Clamp01(lum + (color.z - lum) * amount), color.w);
    };

    ImVec4 accent = ImVec4(conf->MenuAccentColorR.value_or_default(), conf->MenuAccentColorG.value_or_default(),
                           conf->MenuAccentColorB.value_or_default(), 1.0f);

    // 如果检测到老版本的默认土味深蓝，自动升级为现代未来极光青 (Electric Cyber Cyan)
    if (std::abs(accent.x - 0.00f) < 0.02f && std::abs(accent.y - 0.40f) < 0.02f && std::abs(accent.z - 0.77f) < 0.02f)
    {
        accent = ImVec4(0.00f, 0.88f, 0.96f, 1.0f);
    }

    ImVec4 bgAccent = ImVec4(conf->MenuBGColorR.value_or_default(), conf->MenuBGColorG.value_or_default(),
                             conf->MenuBGColorB.value_or_default(), 1.0f);

    float luminance = Luminance(accent);

    const ImVec4 bgDark = lightTheme ? ImVec4(0.84f, 0.87f, 0.91f, 1.00f) : ImVec4(0.06f, 0.08f, 0.11f, 1.00f);
    const ImVec4 bgMid = lightTheme ? ImVec4(0.91f, 0.93f, 0.96f, 1.00f) : ImVec4(0.09f, 0.12f, 0.16f, 1.00f);
    const ImVec4 bgLight = lightTheme ? ImVec4(0.96f, 0.97f, 0.99f, 1.00f) : ImVec4(0.13f, 0.17f, 0.23f, 1.00f);

    const ImVec4 textPrimary = lightTheme ? ImVec4(0.05f, 0.06f, 0.08f, 1.00f) : ImVec4(0.95f, 0.97f, 1.00f, 1.00f);
    const ImVec4 textDim = lightTheme ? ImVec4(0.24f, 0.28f, 0.35f, 1.00f) : ImVec4(0.58f, 0.65f, 0.75f, 1.00f);

    const ImVec4 borderCol = lightTheme ? ImVec4(0.40f, 0.46f, 0.56f, 0.80f) : ImVec4(0.20f, 0.27f, 0.38f, 0.70f);
    const ImVec4 dimBg = lightTheme ? ImVec4(0.30f, 0.33f, 0.38f, 0.25f) : ImVec4(0.05f, 0.07f, 0.10f, 0.40f);
    const ImVec4 modalDimBg = lightTheme ? ImVec4(0.22f, 0.24f, 0.28f, 0.60f) : ImVec4(0.03f, 0.04f, 0.06f, 0.65f);

    // MenuBGColor: only background/surface tint.
    auto BgTint = [&](const ImVec4& base, float strength = 1.0f, float alpha = 1.0f)
    {
        float t = lightTheme ? (0.180f * strength) : (0.120f * strength);
        return Mix(base, bgAccent, t, alpha);
    };

    // MenuAccentColor: all visible interactive accent colors.
    auto AccentSoft = [&](float alpha = 1.0f)
    { return lightTheme ? Mix(bgLight, accent, 0.14f, alpha) : Mix(bgDark, accent, 0.32f, alpha); };

    auto AccentMed = [&](float alpha = 1.0f)
    { return lightTheme ? Mix(bgLight, accent, 0.42f, alpha) : Mix(bgDark, accent, 0.55f, alpha); };

    auto AccentStrong = [&](float alpha = 1.0f) { return ImVec4(accent.x, accent.y, accent.z, alpha); };

    const ImVec4 bgTitle = AccentSoft();

    auto SurfaceHover = [&](float alpha = 1.0f)
    { return lightTheme ? Mix(bgLight, accent, 0.12f, alpha) : Mix(bgLight, accent, 0.18f, alpha); };

    auto SurfaceActive = [&](float alpha = 1.0f)
    { return lightTheme ? Mix(bgLight, accent, 0.20f, alpha) : Mix(bgLight, accent, 0.28f, alpha); };

    auto TitleActive = [&](float alpha = 1.0f)
    { return lightTheme ? Mix(bgTitle, accent, 0.18f, alpha) : Mix(bgTitle, accent, 0.16f, alpha); };

    auto PlotAccent = [&](float alpha = 1.0f)
    {
        if (lightTheme)
        {
            // Darken slightly for contrast on light bg - no channel floors
            return Mix(accent, ImVec4(0.00f, 0.00f, 0.00f, 1.00f), 0.20f, alpha);
        }

        // Brighten slightly for visibility on dark bg - no channel floors
        return Mix(accent, ImVec4(1.00f, 1.00f, 1.00f, 1.00f), 0.35f, alpha);
    };

    auto PlotAccentHovered = [&](float alpha = 1.0f)
    {
        if (lightTheme)
        {
            return Mix(PlotAccent(alpha), ImVec4(0.00f, 0.00f, 0.00f, 1.00f), 0.15f, alpha);
        }

        return Mix(PlotAccent(alpha), ImVec4(1.00f, 1.00f, 1.00f, 1.00f), 0.25f, alpha);
    };

    auto AccentReadable = [&](float alpha = 1.0f)
    {
        // Apply saturation boost and luminance correction only here,
        // so AccentStrong / AccentMed / AccentSoft stay true to the user's pick.
        ImVec4 a = Saturate(accent, lightTheme ? 1.35f : 1.25f);
        float lum = Luminance(a);

        if (lightTheme && lum > 0.72f)
            a = Mix(a, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.35f, 1.0f);

        if (!lightTheme && lum < 0.25f)
            a = Mix(a, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.30f, 1.0f);

        return ImVec4(a.x, a.y, a.z, alpha);
    };

    ImVec4* c = ImGui::GetStyle().Colors;

    float minAlpha = Config::Instance()->MenuBGColorA.value_or_default() >= 0.5f
                         ? Config::Instance()->MenuBGColorA.value_or_default()
                         : 0.5f;

    c[ImGuiCol_Text] = textPrimary;
    c[ImGuiCol_TextDisabled] = textDim;
    c[ImGuiCol_TextLink] = AccentReadable();

    // MenuBGColor only.
    c[ImGuiCol_WindowBg] = BgTint(bgDark, 1.00f, Config::Instance()->MenuBGColorA.value_or_default());
    c[ImGuiCol_ChildBg] = BgTint(bgMid, 1.10f, minAlpha + 0.1f);
    c[ImGuiCol_PopupBg] =
        lightTheme ? BgTint(bgLight, 0.90f) : BgTint(ImVec4(0.08f, 0.10f, 0.14f, 0.98f), 0.90f, 0.98f);
    c[ImGuiCol_MenuBarBg] = BgTint(bgDark, 0.85f);
    c[ImGuiCol_DockingEmptyBg] = BgTint(bgDark, 0.75f);

    c[ImGuiCol_Border] = borderCol;
    c[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);

    // 控件背景 (输入框、滑块导轨): 暗黑科技微透底色
    c[ImGuiCol_FrameBg] = lightTheme ? ImVec4(0.92f, 0.94f, 0.97f, 0.85f) : ImVec4(0.09f, 0.12f, 0.17f, 0.85f);
    c[ImGuiCol_FrameBgHovered] = lightTheme ? Mix(c[ImGuiCol_FrameBg], accent, 0.15f) : Mix(c[ImGuiCol_FrameBg], accent, 0.18f);
    c[ImGuiCol_FrameBgActive] = lightTheme ? Mix(c[ImGuiCol_FrameBg], accent, 0.25f) : Mix(c[ImGuiCol_FrameBg], accent, 0.30f);

    c[ImGuiCol_TitleBg] = BgTint(bgDark, 0.95f);
    c[ImGuiCol_TitleBgActive] = Mix(BgTint(bgDark, 0.95f), accent, 0.15f);
    c[ImGuiCol_TitleBgCollapsed] = ImVec4(bgDark.x, bgDark.y, bgDark.z, 0.75f);

    c[ImGuiCol_ScrollbarBg] = BgTint(bgDark, 0.60f, minAlpha + 0.2f);
    c[ImGuiCol_ScrollbarGrab] = AccentSoft(0.70f);
    c[ImGuiCol_ScrollbarGrabHovered] = AccentMed(0.85f);
    c[ImGuiCol_ScrollbarGrabActive] = AccentStrong();

    c[ImGuiCol_CheckMark] = AccentReadable();
    c[ImGuiCol_SliderGrab] = AccentMed(0.85f);
    c[ImGuiCol_SliderGrabActive] = AccentReadable();
    c[ImGuiCol_InputTextCursor] = AccentReadable();

    // Button: 柔和半透发光按钮，拒绝原版土味实心蓝
    c[ImGuiCol_Button] = lightTheme ? Mix(bgLight, accent, 0.15f, 0.85f) : Mix(bgLight, accent, 0.14f, 0.78f);
    c[ImGuiCol_ButtonHovered] = lightTheme ? Mix(bgLight, accent, 0.32f, 0.95f) : Mix(bgLight, accent, 0.28f, 0.90f);
    c[ImGuiCol_ButtonActive] = AccentStrong(0.90f);

    // Header: 现代暗黑卡片面板折叠条，杜绝大色块
    c[ImGuiCol_Header] = lightTheme ? Mix(bgLight, accent, 0.14f, 0.85f) : Mix(bgMid, accent, 0.12f, 0.75f);
    c[ImGuiCol_HeaderHovered] = lightTheme ? Mix(bgLight, accent, 0.28f, 0.92f) : Mix(bgLight, accent, 0.22f, 0.88f);
    c[ImGuiCol_HeaderActive] = lightTheme ? Mix(bgLight, accent, 0.42f, 1.00f) : Mix(bgLight, accent, 0.35f, 0.95f);

    c[ImGuiCol_Separator] = borderCol;
    c[ImGuiCol_SeparatorHovered] = AccentMed(0.85f);
    c[ImGuiCol_SeparatorActive] = AccentStrong();

    c[ImGuiCol_ResizeGrip] = AccentSoft(0.30f);
    c[ImGuiCol_ResizeGripHovered] = AccentStrong(0.70f);
    c[ImGuiCol_ResizeGripActive] = AccentStrong(0.95f);

    c[ImGuiCol_Tab] = AccentSoft();
    c[ImGuiCol_TabHovered] = AccentMed();
    c[ImGuiCol_TabSelected] = AccentSoft();
    c[ImGuiCol_TabSelectedOverline] = AccentStrong();
    c[ImGuiCol_TabDimmed] = BgTint(bgDark, 0.60f);
    c[ImGuiCol_TabDimmedSelected] = AccentSoft(0.75f);
    c[ImGuiCol_TabDimmedSelectedOverline] = borderCol;

    c[ImGuiCol_DockingPreview] = AccentStrong(0.70f);

    c[ImGuiCol_PlotLines] = PlotAccent();
    c[ImGuiCol_PlotLinesHovered] = PlotAccentHovered();
    c[ImGuiCol_PlotHistogram] = PlotAccent(0.85f);
    c[ImGuiCol_PlotHistogramHovered] = PlotAccentHovered();

    c[ImGuiCol_TableHeaderBg] = BgTint(bgMid, 0.80f, minAlpha + 0.25f);
    c[ImGuiCol_TableBorderStrong] = borderCol;
    c[ImGuiCol_TableBorderLight] = lightTheme ? ImVec4(0.68f, 0.72f, 0.80f, 1.00f) : AccentSoft();
    c[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = lightTheme ? ImVec4(0.00f, 0.00f, 0.00f, 0.045f) : ImVec4(1.00f, 1.00f, 1.00f, 0.03f);

    c[ImGuiCol_TreeLines] = borderCol;
    c[ImGuiCol_TextSelectedBg] = AccentMed(0.38f);
    c[ImGuiCol_DragDropTarget] = AccentStrong(0.90f);
    c[ImGuiCol_NavCursor] = AccentReadable();
    c[ImGuiCol_NavWindowingHighlight] = AccentStrong(0.70f);
    c[ImGuiCol_NavWindowingDimBg] = dimBg;
    c[ImGuiCol_ModalWindowDimBg] = modalDimBg;

    _hdrTonemapApplied = false;
    MenuHdrCheck(ImGui::GetIO());
}

static double lastTime = 0.0;
static double lastFrameTime = 0.0;
static UINT64 uwpTargetFrame = 0;

void MenuCommon::Present()
{
    _frameCount++;

    auto now = Util::MillisecondsNow();

    if (lastTime > 0.0)
        lastFrameTime = now - lastTime;

    lastTime = now;

    if (_handle != nullptr)
        UpdateManualInput(_handle);
}

struct VersionCheckStatus
{
    bool completed = false;
    bool updateAvailable = false;
    std::string latestTag;
    std::string latestUrl;
    std::string error;
};

struct MenuCommon::RenderMenuContext
{
    State& state;
    decltype(Config::Instance()) config;
    ImGuiIO& io;
    IFeature* currentFeature = nullptr;

    double now = 0.0;
    double frameTime = 0.0;
    double frameRate = 0.0;
    float menuResScale = 1.0f;
    float fpsScale = 1.0f;
    float averageFrameTime = 0.0f;
    float averageUpscalerFT = 0.0f;

    bool frameTimesCalculated = false;
    bool newFrame = false;

    VersionCheckStatus versionStatus;
    std::string currentVersionText;

    // Cached when the menu is visible and shared by RenderMainMenuWindow section helpers.
    std::unique_ptr<std::decay_t<decltype(IdentifyGpu::getPrimaryGpu())>> primaryGpu;
};

static std::string splashMessage;

void MenuCommon::UpdateRenderTiming(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& now = ctx.now;
    auto& frameTime = ctx.frameTime;
    auto& frameRate = ctx.frameRate;

    if (config->OverlayMenu.value_or_default())
    {
        _frameCount++;

        // FPS & frame time calculation
        if (lastTime > 0.0)
        {
            frameTime = now - lastTime;
            frameRate = 1000.0 / frameTime;
        }

        lastTime = now;

        if (_handle != nullptr)
            UpdateManualInput(_handle);
    }
    else
    {
        if (state.activeFgInput == FGInput::NoFG || state.activeFgOutput == FGOutput::NoFG)
            MenuCommon::Present();

        frameTime = lastFrameTime;
        frameRate = 1000.0 / frameTime;
    }

    state.frameTimes.pop_front();
    state.frameTimes.push_back(frameTime);
}

void MenuCommon::UpdateMenuInputMode(RenderMenuContext& ctx)
{
    auto& io = ctx.io;

    // Moved here to prevent gamepad key replay
    if (_isVisible)
    {
        if (hasGamepad)
            io.BackendFlags |= ImGuiBackendFlags_HasGamepad;

        io.ConfigFlags = ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    }
    else
    {
        capturingKey = false;
        hasGamepad = (io.BackendFlags & ImGuiBackendFlags_HasGamepad) != 0;
        io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
        io.ConfigFlags = ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoKeyboard;
    }
}

void MenuCommon::HandleMenuShortcuts(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& io = ctx.io;

    // Handle Inputs
    {
        if (inputFG)
        {
            inputFG = false;

            if (state.activeFgInput != FGInput::NoFG && state.activeFgOutput != FGOutput::NoFG &&
                state.currentFGSwapchain != nullptr)
            {
                config->FGEnabled = !config->FGEnabled.value_or_default();
                LOG_DEBUG("FG toggle key pressed, setting FGEnabled to {}", config->FGEnabled.value_or_default());

                if (config->FGEnabled.value_or_default())
                    state.fgChanged = true;
            }
        }

        if (inputFps)
        {
            inputFps = false;
            config->ShowFps = !config->ShowFps.value_or_default();
        }

        if (inputDlssNr)
        {
            inputDlssNr = false;
            config->DlssNrEnabled = !config->DlssNrEnabled.value_or_default();
            LOG_DEBUG("Neural Rendering toggle key pressed, setting DlssNrEnabled to {}",
                      config->DlssNrEnabled.value_or_default());

            ImGuiToast toast { ImGuiToastType::Info, 2000 };
            toast.setTitle("DLSS Neural Rendering");
            toast.setContent(config->DlssNrEnabled.value_or_default() ? "On" : "Off");
            ImGui::InsertNotification(toast);
        }

        if (inputFpsCycle && config->ShowFps.value_or_default())
            config->FpsOverlayType = (FpsOverlay) ((config->FpsOverlayType.value_or_default() + 1) % FpsOverlay_COUNT);

        if (inputMenu)
        {
            inputMenu = false;
            _isVisible = !_isVisible;

            LOG_DEBUG("Menu key pressed, {0}", _isVisible ? "opening ImGui" : "closing ImGui");

            if (_isVisible)
            {
                io.ClearEventsQueue();
                io.ClearInputKeys();
                io.ClearInputMouse();

                OptiInput::ResetMenuInputTransientState();

                ApplyThemeStyle();

                refreshRate = Util::GetActiveRefreshRate(_handle);

                if (State::Instance().currentFeature != nullptr)
                {
                    if (State::Instance().currentFeature->GetUpscalerType() == Upscaler::DLSSD)
                        comboPreset = config->DLSSDRenderPresetForAll.value_or_default();
                    else if (State::Instance().currentFeature->GetUpscalerType() == Upscaler::DLSS)
                        comboPreset = config->RenderPresetForAll.value_or_default();
                }
            }
            else
            {
                ImGui::CloseCurrentPopup();

                _showMipmapCalcWindow = false;
                _showHudlessWindow = false;
            }

            io.MouseDrawCursor = _isVisible;
            io.WantCaptureKeyboard = _isVisible;
            io.WantCaptureMouse = _isVisible;
        }

        inputFpsCycle = false;
    }
}

void MenuCommon::UpdateVersionAndStartupNotifications(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& now = ctx.now;
    auto& versionStatus = ctx.versionStatus;

    constexpr double splashTime = 7000.0;
    constexpr int updateNoticeTime = 10000;

    // Version check state is copied while locked, then consumed by the UI render pass.
    {
        std::scoped_lock lock(state.versionCheckMutex);
        versionStatus.completed = state.versionCheckCompleted;
        versionStatus.updateAvailable = state.updateAvailable;
        versionStatus.latestTag = state.latestVersionTag;
        versionStatus.latestUrl = state.latestVersionUrl;
        versionStatus.error = state.versionCheckError;
    }

    ctx.currentVersionText = VersionCheck::CurrentVersionString();

    if (versionStatus.completed && versionStatus.updateAvailable && !versionStatus.latestTag.empty())
    {
        if (updateNoticeTag != versionStatus.latestTag)
        {
            updateNoticeTag = versionStatus.latestTag;
            updateNoticeUrl = versionStatus.latestUrl;
            const auto notice = [&]()
            {
                ImGuiToast updateNotification { ImGuiToastType::Error, updateNoticeTime };
                updateNotification.setTitle("OptiScaler Update available");
                updateNotification.setContent(
                    "Press %s for more info",
                    Keybind::KeyNameFromVirtualKeyCode(config->ShortcutKey.value_or_default()).c_str());
                ImGui::InsertNotification(updateNotification);
                return true;
            };
            static auto res = notice();
        }
    }

    // One-shot startup warning notifications.
    if (!state.postDone)
    {
        if (state.postCodes & PostCode::SlPluginsAlreadyInMemory)
        {
            auto filename = Util::DllPath().filename().string();
            to_lower_in_place(filename);

            ImGuiToast notification { ImGuiToastType::Warning, 10000 };
            notification.setTitle("Streamline hook failed");
            notification.setContent(
                "A Streamline plugin was loaded before OptiScaler and could not be hooked.\n"
                "Try loading OptiScaler earlier or use the supported DLL name: %s.",
                filename.c_str());
            ImGui::InsertNotification(notification);
        }

        if (state.postCodes & PostCode::TryingFsr4Fp8OnUnsupported)
        {
            ImGuiToast notification { ImGuiToastType::Warning, 10000 };
            notification.setTitle("Silly goose detected");
            notification.setContent("FSR 4 FP8 only works on AMD");
            ImGui::InsertNotification(notification);
        }

        state.postDone = true;
    }

    if (state.reframeworkMissing && !state.reframeworkNoticeShown)
    {
        ImGuiToast notification { ImGuiToastType::Warning, 15000 };
        notification.setTitle(MENU_TEXT("RE Engine: REFramework not detected", u8"RE Engine\uFF1A\u672A\u68C0\u6D4B\u5230 REFramework"));
        notification.setContent("%s", MENU_TEXT(
            "This game may require REFramework (dinput8.dll) to avoid crashes while OptiScaler loads. Download it from github.com/praydog/REFramework.",
            u8"\u6B64\u6E38\u620F\u53EF\u80FD\u9700\u8981 REFramework\uFF08dinput8.dll\uFF09\uFF0C\u5426\u5219 OptiScaler \u52A0\u8F7D\u65F6\u53EF\u80FD\u5D29\u6E83\u3002 \u8BF7\u4ECE github.com/praydog/REFramework \u4E0B\u8F7D\u3002"));
        ImGui::InsertNotification(notification);
        state.reframeworkNoticeShown = true;
    }

    // Initialize splash timing and select the splash text once per process.
    if (splashLimit < 1.0f)
    {
        splashStart = now + 100.0;
        splashLimit = splashStart + splashTime;

        std::srand(static_cast<unsigned>(std::time(nullptr)));
        splashMessage = splashText[std::rand() % splashText.size()];
    }
}

void MenuCommon::BeginMenuFrameIfNeeded(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& io = ctx.io;
    auto& now = ctx.now;
    auto& newFrame = ctx.newFrame;

    // New frame check
    // The lamp is drawn while the menu is closed, which is the whole point of it. Tied to its own
    // setting and nothing else: an overlay that appears because a scan is running, rather than
    // because someone asked for it, is an overlay nobody asked for.
    const bool scanIndicator = config->DlssNrScanMeter.value_or_default() &&
                               DlssNr::ExposureScan::Where() != DlssNr::ExposureScan::Verdict::Off;

    if ((!config->DisableSplash.value_or_default() && now > splashStart && now < splashLimit) ||
        config->ShowFps.value_or_default() || _isVisible || ImGui::notifications.size() > 0 || scanIndicator ||
        (config->DlssNrCompare.value_or_default() != 0 && config->DlssNrCompareTags.value_or_default()))
    {
        if (!_isUWP)
        {
            ImGui_ImplWin32_NewFrame();
        }
        else
        {
            ImVec2 displaySize { state.screenWidth, state.screenHeight };
            ImGui_ImplUwp_NewFrame(displaySize);
        }

        OptiInput::FeedImGui(_isVisible);

        MenuHdrCheck(io);
        ImGui::NewFrame();

        newFrame = true;
    }
}

void MenuCommon::RenderSplashWindow(RenderMenuContext& ctx)
{
    auto config = ctx.config;
    auto& io = ctx.io;
    auto& now = ctx.now;

    constexpr double fadeTime = 1000.0;

    // Splash screen
    if (!config->DisableSplash.value_or_default())
    {
        if (now > splashStart && now < splashLimit)
        {

            ImGui::SetNextWindowSize({ 0.0f, 0.0f });
            ImGui::SetNextWindowBgAlpha(config->FpsOverlayAlpha.value_or_default());
            ImGui::SetNextWindowPos(splashPosition, ImGuiCond_Always);

            float windowAlpha = 1.0f;
            if (auto diff = now - splashStart; diff < fadeTime)
                windowAlpha = static_cast<float>(diff / fadeTime);
            else if (auto diff = splashLimit - now; diff < fadeTime)
                windowAlpha = static_cast<float>(diff / fadeTime);

            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, windowAlpha);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 8));
            ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));

            if (!config->OverlaysUseTheme.value_or_default())
            {
                ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, toneMapColor(ImVec4(1.0f, 1.0f, 1.0f, 1.0f)));
            }

            if (ImGui::Begin("Splash", nullptr,
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration |
                                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                                 ImGuiWindowFlags_NoNav))
            {
                float splashScale = 1.0f;
                float baseScaleHeight = 720.0f;

                if (io.DisplaySize.y > baseScaleHeight)
                    splashScale = io.DisplaySize.y / baseScaleHeight;

                if (config->UseHQFont.value_or_default())
                    ImGui::PushFontSize(std::round(splashScale * fontSize));
                else
                    ImGui::SetWindowFontScale(splashScale);

                ImGui::Text(MENU_AUTO("OptiScaler - %s for menu"),
                            Keybind::KeyNameFromVirtualKeyCode(config->ShortcutKey.value_or_default()).c_str());
                ImGui::TextColored(toneMapColor(ImVec4(1.0f, 1.0f, 1.0f, 0.7f)), splashMessage.c_str());

                splashSize = ImGui::GetWindowSize();

                if (config->UseHQFont.value_or_default())
                    ImGui::PopFontSize();

                ImGui::End();

                splashPosition.x = 0.0f; // io.DisplaySize.x - splashWinSize.x;
                splashPosition.y = io.DisplaySize.y - splashSize.y;
            }

            if (!config->OverlaysUseTheme.value_or_default())
                ImGui::PopStyleColor(4);
            else
                ImGui::PopStyleColor(2);

            ImGui::PopStyleVar(2);
        }
    }
}

void MenuCommon::RenderNotifications(RenderMenuContext& ctx)
{
    auto config = ctx.config;
    auto& io = ctx.io;

    // Notifications
    const UiTargetMode uiTargetMode = getUiTargetMode();
    const bool tonemapRequired = uiTargetMode != UiTargetMode::SDR;

    float screenHeight = State::Instance().screenHeight;
    if (io.DisplaySize.y != 0)
        screenHeight = io.DisplaySize.y;

    // Map resolution height to scale, 0.5 for 480p, 2.0 for 1440p
    constexpr float slope = (2.0f - 0.5f) / (1440.f - 480.f);
    float notificationScale = 0.5f + slope * (screenHeight - 480.f);
    notificationScale = std::clamp(notificationScale, 0.5f, 2.0f);

    if (config->UseHQFont.value_or_default())
        ImGui::PushFontSize(std::round(notificationScale * fontSize));

    // No fallback font, SetWindowFontScale needs to be called after Begin()

    ImGui::RenderNotifications(ImGuiToastPos::TopCenter, notificationScale, tonemapRequired);

    if (config->UseHQFont.value_or_default())
        ImGui::PopFontSize();
}

void MenuCommon::UpdateFrameTimeAverages(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& frameTime = ctx.frameTime;
    auto& frameRate = ctx.frameRate;
    auto& frameTimesCalculated = ctx.frameTimesCalculated;
    auto& menuResScale = ctx.menuResScale;
    auto& fpsScale = ctx.fpsScale;
    auto& averageFrameTime = ctx.averageFrameTime;
    auto& averageUpscalerFT = ctx.averageUpscalerFT;

    // FPS Overlay font
    fpsScale = config->FpsScale.value_or(menuResScale);

    // Update frame time & upscaler time averages
    averageFrameTime = 0.0f;
    averageUpscalerFT = 0.0f;

    if (config->ShowFps.value_or_default() || _isVisible)
    {
        float frameCnt = 0;
        frameTime = 0;
        for (size_t i = 299; i > 199; i--)
        {
            if (state.frameTimes[i] > 0.0)
            {
                frameTime += state.frameTimes[i];
                frameCnt++;
            }
        }

        frameTime /= frameCnt;
        frameRate = 1000.0 / frameTime;
        frameTimesCalculated = true;

        float lastFT = static_cast<float>(state.frameTimes.empty() ? 0.0f : state.frameTimes.back());
        float lastUT = static_cast<float>(state.upscaleTimes.empty() ? 0.0f : state.upscaleTimes.back());
        gFrameTimes.Push(lastFT);
        gUpscalerTimes.Push(lastUT);

        averageFrameTime = gFrameTimes.Average();
        averageUpscalerFT = gUpscalerTimes.Average();
    }
}

// Labels for the comparison views.
//
// Drawn straight onto the foreground draw list, not as ImGui windows -- the last attempt made them
// draggable windows and the clamping fought the split. Here each label is clipped to its own side of
// the comparison, so in the wipe the moving split reveals and hides it exactly as it does the
// pictures, and there is nothing to drag. Both wipe labels sit in the same top-left corner, each
// clipped to its side, so whichever picture currently owns that corner is the one whose label shows.
void MenuCommon::RenderNrCompareTags()
{
    auto* config = Config::Instance();

    const uint32_t mode = config->DlssNrCompare.value_or_default();

    if (mode == 0 || !config->DlssNrCompareTags.value_or_default())
        return;

    const ImVec2 screen = ImGui::GetIO().DisplaySize;

    if (screen.x < 1.0f || screen.y < 1.0f)
        return;

    const bool swap = config->DlssNrCompareSwap.value_or_default();
    const float split = mode == 1 ? 0.5f
                                  : std::clamp(config->DlssNrCompareSplit.value_or_default(), 0.0f, 1.0f);
    const float splitX = split * screen.x;

    const float scale = std::clamp(config->DlssNrTagScale.value_or_default(), 0.5f, 5.0f);

    // The left side is the untouched frame unless swapped -- matching the shader's
    // showOriginal = (uv.x < split) != swap.
    const char* leftText = swap ? "DLSS NR : ON" : "DLSS NR : OFF";
    const char* rightText = swap ? "DLSS NR : OFF" : "DLSS NR : ON";

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* font = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize() * scale;
    const float margin = 10.0f * scale;

    // Both labels flank the divider along the top: the left picture's label is right-aligned just
    // left of the split, the right picture's is left-aligned just right of it. Each is clipped to its
    // own side, so in the wipe the split reveals and hides them along with the images.
    auto drawTag = [&](const char* text, float x, ImVec2 clipMin, ImVec2 clipMax)
    {
        const ImVec2 size = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);

        // Never let a label run off the visible frame as it grows.
        x = std::min(std::max(x, 0.0f), screen.x - size.x);
        float y = std::min(margin, screen.y - size.y - margin);
        y = std::max(y, 0.0f);

        dl->PushClipRect(clipMin, clipMax, true);
        dl->AddText(font, fontSize, ImVec2(x + 2.0f, y + 2.0f), IM_COL32(0, 0, 0, 210), text);
        dl->AddText(font, fontSize, ImVec2(x, y), IM_COL32(255, 255, 255, 255), text);
        dl->PopClipRect();
    };

    const ImVec2 leftSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, leftText);

    // Left picture's label: right edge a margin in from the split. Right picture's: left edge a margin
    // out from the split.
    drawTag(leftText, splitX - margin - leftSize.x, ImVec2(0.0f, 0.0f), ImVec2(splitX, screen.y));
    drawTag(rightText, splitX + margin, ImVec2(splitX, 0.0f), ImVec2(screen.x, screen.y));
}

void MenuCommon::RenderPerformanceOverlay(RenderMenuContext& ctx)
{
    if (ctx.newFrame)
        RenderNrCompareTags();


    auto& state = ctx.state;
    auto config = ctx.config;
    auto& io = ctx.io;
    auto& currentFeature = ctx.currentFeature;
    auto& now = ctx.now;
    auto& frameTime = ctx.frameTime;
    auto& frameRate = ctx.frameRate;
    auto& menuResScale = ctx.menuResScale;
    auto& fpsScale = ctx.fpsScale;
    auto& averageFrameTime = ctx.averageFrameTime;
    auto& averageUpscalerFT = ctx.averageUpscalerFT;

    // If Fps overlay is visible
    if (config->ShowFps.value_or_default())
    {
        bool stylePushed = false;

        const static auto defaultStyle = ImGuiStyle();

        // Rescale the fps overlay every frame because it shares style with the main menu
        if (config->FpsScale.has_value() && config->FpsScale.value() != menuResScale)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, defaultStyle.WindowPadding * fpsScale);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, defaultStyle.FramePadding * fpsScale);
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, defaultStyle.CellPadding * fpsScale);
            ImGui::PushStyleVar(ImGuiStyleVar_SeparatorTextPadding, defaultStyle.SeparatorTextPadding * fpsScale);

            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, defaultStyle.ItemSpacing * fpsScale);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, defaultStyle.ItemInnerSpacing * fpsScale);
            ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, defaultStyle.IndentSpacing * fpsScale);

            stylePushed = true;
        }

        // Set overlay position
        ImGui::SetNextWindowPos(overlayPosition, ImGuiCond_Always);

        // Set overlay window properties
        ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(0, 0, 0, 0));  // Transparent border
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0)); // Transparent frame background

        if (!config->OverlaysUseTheme.value_or_default())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, toneMapColor(ImVec4(1.0f, 1.0f, 1.0f, 1.0f)));
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
        }

        ImGui::SetNextWindowBgAlpha(config->FpsOverlayAlpha.value_or_default()); // Transparent background

        if (!config->OverlaysUseTheme.value_or_default())
        {
            ImVec4 green(0.0f, 1.0f, 0.0f, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_PlotLines, toneMapColor(green));
        }

        if (ImGui::Begin("Performance Overlay", nullptr,
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav))
        {
            std::string api;
            if (IdentifyGpu::getPrimaryGpu().usesDxvk && state.api == DX11)
            {
                if (state.swapchainInteropApi == SwapchainInteropApi::None)
                    api = "DXVK";
                else
                    api = "DXVK w/Dx12";
            }
            else if (IdentifyGpu::getPrimaryGpu().usesVkd3dProton && state.api == DX12)
            {
                api = "VKD3D";
            }
            else
            {
                switch (state.swapchainApi)
                {
                case Vulkan:
                    api = "VLK";
                    break;

                case DX11:
                    api = "D3D11";
                    break;

                case DX12:
                    if (state.swapchainInteropApi == SwapchainInteropApi::Dx11wDx12)
                        api = "D3D11 w/DX12";
                    else
                        api = "D3D12";

                    break;

                default:
                    switch (state.api)
                    {
                    case Vulkan:
                        api = "VLK";
                        break;

                    case DX11:
                        api = "D3D11";
                        break;

                    case DX12:
                        api = "D3D12";
                        break;

                    default:
                        api = "???";
                        break;
                    }

                    break;
                }
            }

            if (config->UseHQFont.value_or_default())
                ImGui::PushFontSize(std::round(fpsScale * fontSize));
            else
                ImGui::SetWindowFontScale(fpsScale);

            std::string firstLine = "";
            std::string secondLine = "";
            std::string thirdLine = "";

            auto fg = state.currentFG;
            auto fgText = (fg != nullptr && fg->IsActive() && !fg->IsPaused()) ? (" (" + std::string(fg->Name()) + ")")
                                                                               : std::string();

            if (state.activeFgOutput == FGOutput::DLSSG && fg)
            {
                const int interpolationCount = state.dlssgDetectedInterpolationCount;
                fgText = interpolationCount > 0 ? std::format(" (NVIDIA DLSS MFG x{})", interpolationCount + 1)
                                                 : std::string(" (NVIDIA DLSS MFG off)");
            }

            const auto overlayType = config->FpsOverlayType.value_or_default();
            const bool hasFeature = currentFeature && !currentFeature->IsFrozen();

            // Prepare Line 1
            std::string featurePart;
            std::string fpsPart;

            if (hasFeature)
            {
                const bool usesDx12CompatLayer = currentFeature->IsWithDx12();

                featurePart = StrFmt(" | %s -> %s %u.%u.%u%s", ApiUpscalerInputName(state.currentInputApiName).c_str(),
                                     currentFeature->ShortName().c_str(), currentFeature->Version().major,
                                     currentFeature->Version().minor, currentFeature->Version().patch,
                                     usesDx12CompatLayer ? " w/Dx12" : "");
            }

            if (fg != nullptr && fg->IsActive() && !fg->IsPaused())
            {
                const double mult = (double) (fg->GetInterpolatedFrameCount() + 1);
                const double totalFps = frameRate;
                const double baseFps = mult > 0.0 ? (frameRate / mult) : frameRate;
                const double displayFrameTime = frameTime;

                switch (overlayType)
                {
                case FpsOverlay_JustFPS:
                    fpsPart = StrFmt("%6.1f/%5.1f ", totalFps, baseFps);
                    break;

                case FpsOverlay_Simple:
                    fpsPart = StrFmt("FPS: %6.1f/%5.1f, %7.2f ms", totalFps, baseFps, displayFrameTime);
                    break;

                default:
                    fpsPart = StrFmt("FPS: %6.1f/%5.1f, Avg: %6.1f", totalFps, baseFps,
                                     averageFrameTime > 0.0f ? (1000.0f / averageFrameTime) : 0.0f);
                    break;
                }
            }
            else
            {
                switch (overlayType)
                {
                case FpsOverlay_JustFPS:
                    fpsPart = StrFmt("%6.1f ", frameRate);
                    break;

                case FpsOverlay_Simple:
                    fpsPart = StrFmt("FPS: %6.1f, %7.2f ms", frameRate, frameTime);
                    break;

                default:
                    fpsPart = StrFmt("FPS: %6.1f, Avg: %6.1f", frameRate, 1000.0f / averageFrameTime);
                    break;
                }
            }

            if (overlayType == FpsOverlay_JustFPS)
                firstLine = StrFmt("%s", fpsPart.c_str());
            else
                firstLine = StrFmt("%s | %s%s%s", api.c_str(), fpsPart.c_str(), fgText.c_str(), featurePart.c_str());

            // Prepare Line 2
            if (config->FpsOverlayType.value_or_default() >= FpsOverlay_Detailed)
            {
                if (config->FpsOverlayHorizontal.value_or_default())
                {
                    ImGui::SameLine(0.0f, 0.0f);
                    ImGui::Text(" | ");
                    ImGui::SameLine(0.0f, 0.0f);
                }
                else
                {
                    ImGui::Spacing();
                }

                secondLine = StrFmt("Frame Time: %7.2f ms, Avg: %7.2f ms", state.frameTimes.back(), averageFrameTime);
            }

            // Prepare Line 3
            if (config->FpsOverlayType.value_or_default() >= FpsOverlay_Full)
            {
                thirdLine =
                    StrFmt("Upscaler Time: %7.2f ms, Avg: %7.2f ms", state.upscaleTimes.back(), averageUpscalerFT);
            }

            ImVec2 plotSize;
            if (config->FpsOverlayHorizontal.value_or_default())
            {
                plotSize = { fpsScale * 150, fpsScale * 16 };
            }
            else
            {
                // Find the widest text width
                auto firstSize = ImGui::CalcTextSize(firstLine.c_str());
                auto secondSize = ImGui::CalcTextSize(secondLine.c_str());
                auto thirdSize = ImGui::CalcTextSize(thirdLine.c_str());
                auto textWidth = 0.0f;

                if (firstSize.x > secondSize.x)
                    textWidth = firstSize.x > thirdSize.x ? firstSize.x : thirdSize.x;
                else
                    textWidth = secondSize.x > thirdSize.x ? secondSize.x : thirdSize.x;

                auto minWidth = fpsScale * 300.0f;
                auto plotWidth = textWidth < minWidth ? minWidth : textWidth;

                plotSize = { plotWidth, fpsScale * 30 };
            }

            // Draw the overlay
            ImGui::Text(firstLine.c_str());

            if (config->FpsOverlayType.value_or_default() >= FpsOverlay_Detailed)
            {
                if (config->FpsOverlayHorizontal.value_or_default())
                {
                    ImGui::SameLine(0.0f, 0.0f);
                    ImGui::Text(" | ");
                    ImGui::SameLine(0.0f, 0.0f);
                }
                else
                {
                    ImGui::Spacing();
                }

                ImGui::Text(secondLine.c_str());
            }

            if (config->FpsOverlayType.value_or_default() >= FpsOverlay_DetailedGraph)
            {
                if (config->FpsOverlayHorizontal.value_or_default())
                    ImGui::SameLine(0.0f, 0.0f);

                // Graph of frame times
                ImGui::PlotLines(
                    "##FrameTimeGraph",
                    [](void* rb, int idx) -> float { return static_cast<RingBuffer<float, plotWidth>*>(rb)->At(idx); },
                    &gFrameTimes, plotWidth, 0, nullptr, 0.0f, 66.6f, plotSize);
            }

            if (config->FpsOverlayType.value_or_default() >= FpsOverlay_Full)
            {
                if (config->FpsOverlayHorizontal.value_or_default())
                {
                    ImGui::SameLine(0.0f, 0.0f);
                    ImGui::Text(" | ");
                    ImGui::SameLine(0.0f, 0.0f);
                }
                else
                {
                    ImGui::Spacing();
                }

                ImGui::Text(thirdLine.c_str());
            }

            if (config->FpsOverlayType.value_or_default() >= FpsOverlay_FullGraph)
            {
                if (config->FpsOverlayHorizontal.value_or_default())
                    ImGui::SameLine(0.0f, 0.0f);

                // Graph of upscaler times
                ImGui::PlotLines(
                    "##UpscalerFrameTimeGraph",
                    [](void* rb, int idx) -> float { return static_cast<RingBuffer<float, plotWidth>*>(rb)->At(idx); },
                    &gUpscalerTimes, plotWidth, 0, nullptr, 0.0f, 20.0f, plotSize);
            }

            if (config->FpsOverlayType.value_or_default() >= FpsOverlay_ReflexTimings)
            {
                constexpr auto delayBetweenPollsMs = 500;
                static auto previousPoll = 0.0;
                static bool gotData = false;

#ifdef LOW_LATENCY_INPUTS
                static TimingData timingData {};

                if (previousPoll <= 0.001 || previousPoll + delayBetweenPollsMs < now)
                {
                    gotData = InputCommon::get_timing_data(timingData);
                    previousPoll = now;
                }

                if (gotData && timingData.timeRange.has_value())
                {
                    ImDrawList* drawList = ImGui::GetWindowDrawList();
                    constexpr float offsetForText = 155;

                    const auto& rangeInNs = timingData.timeRange.value().length;

                    UINT64 localFrameCount = 0;

                    if (fg != nullptr)
                        localFrameCount = fg->FrameCount();

                    ImGui::Text(MENU_AUTO("FGId: %llu, RfxId: %llu"), localFrameCount, state.reflexFrameId);
                    ImGui::Text(MENU_AUTO("Low latency timings, whole frame: %.1fms"), rangeInNs / 1000.0);

                    const auto maxWidth =
                        config->FpsOverlayHorizontal.value_or_default() ? ImGui::GetWindowWidth() : plotSize.x;

                    const auto drawTiming = [&](const auto& timingOpt, const char* desc, ImVec4 color)
                    {
                        if (!timingOpt.has_value())
                            return;

                        auto toneMappedColor = toneMapColor(color);

                        const auto& timing = timingOpt.value();
                        float duration = static_cast<float>(timing.length * rangeInNs / 1000.0);

                        ImGui::TextColored(toneMappedColor, "%-12s %4.1fms", desc, duration);

                        auto leftLimit = ImGui::GetItemRectMin().x + offsetForText * fpsScale;

                        auto start = static_cast<float>(leftLimit + (ImGui::GetItemRectMin().x + maxWidth - leftLimit) *
                                                                        timing.position);

                        auto end = static_cast<float>(start + (ImGui::GetItemRectMin().x + maxWidth - leftLimit) *
                                                                  timing.length);

                        auto pos = ImVec2(start, ImGui::GetItemRectMin().y);
                        auto size = ImVec2(end, ImGui::GetItemRectMax().y);

                        drawList->AddRectFilled(pos, size, ImGui::ColorConvertFloat4ToU32(toneMappedColor));
                    };

                    drawTiming(timingData.simulation, "Simulation", ImVec4(0.768f, 0.169f, 0.169f, 1.0f));
                    drawTiming(timingData.renderSubmit, "RenderSubmit", ImVec4(0.235f, 0.705f, 0.294f, 1.0f));
                    drawTiming(timingData.present, "Present", ImVec4(1.0f, 0.88f, 0.098f, 1.0f));
                    drawTiming(timingData.driver, "Driver", ImVec4(0.263f, 0.388f, 0.847f, 1.0f));
                    drawTiming(timingData.osRenderQueue, "RenderQueue", ImVec4(0.76f, 0.51f, 0.188f, 1.0f));
                    drawTiming(timingData.gpuRender, "GpuRender", ImVec4(0.569f, 0.117f, 0.705f, 1.0f));
                }
#else
                if (previousPoll <= 0.001 || previousPoll + delayBetweenPollsMs < now)
                {
                    gotData = ReflexHooks::updateTimingData();
                    previousPoll = now;
                }

                auto& timingData = ReflexHooks::timingData;

                if (gotData && timingData[TimingType::TimeRange].has_value())
                {
                    ImDrawList* drawList = ImGui::GetWindowDrawList();
                    constexpr float offsetForText = 155;

                    const auto& rangeInNs = timingData[TimingType::TimeRange].value().length;

                    UINT64 localFrameCount = 0;

                    if (fg != nullptr)
                        localFrameCount = fg->FrameCount();

                    ImGui::Text(MENU_AUTO("FGId: %llu, RfxId: %llu"), localFrameCount, state.reflexFrameId);
                    ImGui::Text(MENU_AUTO("Reflex timings, whole frame: %.1fms"), rangeInNs / 1000.0);

                    const auto maxWidth =
                        config->FpsOverlayHorizontal.value_or_default() ? ImGui::GetWindowWidth() : plotSize.x;

                    const auto drawTiming = [&](TimingType type, const char* desc, ImVec4 color)
                    {
                        if (!timingData[type].has_value())
                            return;

                        auto toneMappedColor = toneMapColor(color);

                        auto& timing = timingData[type].value();
                        float duration = static_cast<float>(timing.length * rangeInNs / 1000.0);
                        ImGui::TextColored(toneMappedColor, "%-12s %4.1fms", desc, duration);
                        auto leftLimit = ImGui::GetItemRectMin().x + offsetForText * fpsScale;
                        auto start = static_cast<float>(leftLimit + (ImGui::GetItemRectMin().x + maxWidth - leftLimit) *
                                                                        timing.position);
                        auto end = static_cast<float>(start + (ImGui::GetItemRectMin().x + maxWidth - leftLimit) *
                                                                  timing.length);
                        auto pos = ImVec2(start, ImGui::GetItemRectMin().y);
                        auto size = ImVec2(end, ImGui::GetItemRectMax().y);
                        drawList->AddRectFilled(pos, size, ImGui::ColorConvertFloat4ToU32(toneMappedColor));
                    };

                    drawTiming(TimingType::Simulation, "Simulation", ImVec4(0.768f, 0.169f, 0.169f, 1.0f));
                    drawTiming(TimingType::RenderSubmit, "RenderSubmit", ImVec4(0.235f, 0.705f, 0.294f, 1.0f));
                    drawTiming(TimingType::Present, "Present", ImVec4(1.0f, 0.88f, 0.098f, 1.0f));
                    drawTiming(TimingType::Driver, "Driver", ImVec4(0.263f, 0.388f, 0.847f, 1.0f));
                    drawTiming(TimingType::OsRenderQueue, "RenderQueue", ImVec4(0.76f, 0.51f, 0.188f, 1.0f));
                    drawTiming(TimingType::GpuRender, "GpuRender", ImVec4(0.569f, 0.117f, 0.705f, 1.0f));
                }
#endif
            }
        }

        // Restore the style
        if (!config->OverlaysUseTheme.value_or_default())
            ImGui::PopStyleColor(5);
        else
            ImGui::PopStyleColor(2);

        // Get size for postioning
        overlaySize = ImGui::GetWindowSize();

        if (config->UseHQFont.value_or_default())
            ImGui::PopFontSize();

        ImGui::End();

        if (stylePushed)
            ImGui::PopStyleVar(7);

        // Left / Right
        if (config->FpsOverlayPosition.value_or_default() == FpsOverlayPos_TopLeft ||
            config->FpsOverlayPosition.value_or_default() == FpsOverlayPos_BottomLeft)
        {
            overlayPosition.x = 0;
        }
        else
        {
            overlayPosition.x = io.DisplaySize.x - overlaySize.x;
        }

        // Top / Bottom
        if (config->FpsOverlayPosition.value_or_default() == FpsOverlayPos_TopLeft ||
            config->FpsOverlayPosition.value_or_default() == FpsOverlayPos_TopRight)
        {
            overlayPosition.y = 0;
        }
        else
        {
            // Prevent overlapping with splash message
            if (!config->DisableSplash.value_or_default() && now > splashStart && now < splashLimit)
                overlayPosition.y = io.DisplaySize.y - overlaySize.y - splashSize.y;
            else
                overlayPosition.y = io.DisplaySize.y - overlaySize.y;
        }
    }
}

void MenuCommon::RenderMainMenuHeaderMessages(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& currentFeature = ctx.currentFeature;
    auto& menuResScale = ctx.menuResScale;
    auto& versionStatus = ctx.versionStatus;
    auto& currentVersionText = ctx.currentVersionText;
    auto& primaryGpu = *ctx.primaryGpu;

    if (!_showMipmapCalcWindow && !_showHudlessWindow && !ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow))
        ImGui::SetWindowFocus();

    if (config->MenuScale.has_value())
    {
        _selectedScale = ((int) (menuResScale * 10.0f)) - 4;
    }
    else
    {
        _selectedScale = 0;
    }

    if (versionStatus.completed)
    {
        if (versionStatus.updateAvailable && !versionStatus.latestTag.empty())
        {
            ImGui::Spacing();
            ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.8f, 0.f, 1.f)), "Update available: %s (current %s)",
                               versionStatus.latestTag.c_str(), currentVersionText.c_str());

            if (!versionStatus.latestUrl.empty())
            {
                ImGui::SameLine();
                ImGui::TextLinkOpenURL(MENU_AUTO("Open release page"), versionStatus.latestUrl.c_str());
            }

            ImGui::Spacing();
        }
        else if (!versionStatus.error.empty())
        {
            LOG_ERROR("Version check failed: {0}", versionStatus.error);
            versionStatus.error.clear();
        }
        // Disabled error message
        // else if (!versionStatus.error.empty())
        //{
        //    ImGui::Spacing();
        //    ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.4f, 0.f, 1.f)), "%s", versionStatus.error.c_str());
        //    ImGui::Spacing();
        //}
    }

    if (state.reframeworkMissing)
    {
        ImGui::Spacing();
        ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.8f, 0.f, 1.f)), "%s",
                           MENU_TEXT("RE Engine: REFramework not detected (dinput8.dll missing)",
                                     u8"RE Engine\uFF1A\u672A\u68C0\u6D4B\u5230 REFramework\uFF08\u7F3A\u5C11 dinput8.dll\uFF09"));
        ImGui::Spacing();
    }

    // No active upscaler message
    if (currentFeature == nullptr || !currentFeature->IsInited())
    {
        ImGui::Spacing();

        if (config->UseHQFont.value_or_default())
            ImGui::PushFontSize(std::round(fontSize * menuResScale * 2.5f));
        else
            ImGui::SetWindowFontScale(menuResScale * 2.5f);

        if (state.nvngxExists || state.nvngxReplacement.has_value() ||
            (state.libxessExists || XeSSProxy::Module() != nullptr))
        {
            ImGui::Spacing();

            std::vector<std::string> upscalers;

            if (state.fsrHooks)
                upscalers.push_back("FSR");

            if (state.nvngxExists || state.nvngxReplacement.has_value() || primaryGpu.dlssCapable)
                upscalers.push_back("DLSS");

            if (state.libxessExists || XeSSProxy::Module() != nullptr)
                upscalers.push_back("XeSS");

            auto joined = upscalers | std::views::join_with(std::string { " or " });

            std::string joinedUpscalers(joined.begin(), joined.end());

            ImGui::Text(MENU_TEXT("Please select %s as upscaler from game\noptions and load a save game "
                                  "to enable Opti settings.\nUpscalers don't always work in menus.",
                                  u8"\u8BF7\u5728\u6E38\u620F\u4E2D\u9009\u62E9 %s \u4F5C\u4E3A\u8D85\u5206\u65B9\u6848\uFF0C\n\u52A0\u8F7D\u5B58\u6863\u540E\u624D\u80FD\u542F\u7528 Opti \u8BBE\u7F6E\u3002\n\u8D85\u5206\u529F\u80FD\u4E0D\u4E00\u5B9A\u80FD\u5728\u83DC\u5355\u4E2D\u5DE5\u4F5C\u3002"),
                        joinedUpscalers.c_str());

            if (config->UseHQFont.value_or_default())
                ImGui::PopFontSize();
            else
                ImGui::SetWindowFontScale(menuResScale);

            ImGui::Spacing();

            if (primaryGpu.dlssCapable)
            {
                ImGui::Text(MENU_AUTO("nvngx_dlss : %s"), state.NVNGX_DLSS_Path.has_value() ? MENU_TEXT("Exists", u8"\u5B58\u5728")
                                                                                   : MENU_TEXT("Doesn't Exist", u8"\u4E0D\u5B58\u5728"));
                ImGui::SameLine(0.0f, 16.0f);
                ImGui::Text(MENU_AUTO("nvngx_dlssd : %s"), state.NVNGX_DLSSD_Path.has_value() ? MENU_TEXT("Exists", u8"\u5B58\u5728")
                                                                                     : MENU_TEXT("Doesn't Exist", u8"\u4E0D\u5B58\u5728"));
            }
            else
            {
                ImGui::Text(MENU_AUTO("nvngx.dll: %s"), state.nvngxExists ? MENU_TEXT("Exists", u8"\u5B58\u5728")
                                                                : MENU_TEXT("Doesn't Exist", u8"\u4E0D\u5B58\u5728"));
                ImGui::SameLine(0.0f, 16.0f);
                ImGui::Text(MENU_AUTO("nvngx replacement: %s"), state.nvngxReplacement.has_value() ? MENU_TEXT("Exists", u8"\u5B58\u5728")
                                                                                         : MENU_TEXT("Doesn't Exist", u8"\u4E0D\u5B58\u5728"));
            }

            ImGui::Text(MENU_AUTO("libxess: %s"),
                        (state.libxessExists || XeSSProxy::Module() != nullptr) ? MENU_TEXT("Exists", u8"\u5B58\u5728")
                                                                                : MENU_TEXT("Doesn't Exist", u8"\u4E0D\u5B58\u5728"));

            ImGui::Text(MENU_AUTO("FSR Hooks: %s"), state.fsrHooks ? MENU_TEXT("Exist", u8"\u5B58\u5728")
                                                         : MENU_TEXT("Don't Exist", u8"\u4E0D\u5B58\u5728"));
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::Text(MENU_AUTO("FSR 3.1: %s"), FfxApiProxy::Dx12Module() != nullptr ? MENU_TEXT("Exists", u8"\u5B58\u5728")
                                                                             : MENU_TEXT("Doesn't Exist", u8"\u4E0D\u5B58\u5728"));
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::Text(MENU_AUTO("FSR 3.1 SR: %s"), FfxApiProxy::Dx12Module_SR() != nullptr ? MENU_TEXT("Exists", u8"\u5B58\u5728")
                                                                                : MENU_TEXT("Doesn't Exist", u8"\u4E0D\u5B58\u5728"));
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::Text(MENU_AUTO("FSR 3.1 FG: %s"), FfxApiProxy::Dx12Module_FG() != nullptr ? MENU_TEXT("Exists", u8"\u5B58\u5728")
                                                                                : MENU_TEXT("Doesn't Exist", u8"\u4E0D\u5B58\u5728"));

            ImGui::Spacing();
        }
        else
        {
            ImGui::Spacing();
            ImGui::TextUnformatted(MENU_TEXT("Can't find nvngx.dll and libxess.dll and FSR inputs\nUpscaling support will NOT work.",
                                             u8"\u627E\u4E0D\u5230 nvngx.dll\u3001libxess.dll \u6216 FSR \u8F93\u5165\n\u8D85\u5206\u529F\u80FD\u5C06\u65E0\u6CD5\u5DE5\u4F5C\u3002"));
            ImGui::Spacing();

            if (config->UseHQFont.value_or_default())
                ImGui::PopFont();
            else
                ImGui::SetWindowFontScale(menuResScale);
        }
    }
    else if (currentFeature->IsFrozen())
    {
        ImGui::Spacing();

        if (config->UseHQFont.value_or_default())
            ImGui::PushFontSize(std::round(fontSize * menuResScale * 3.0f));
        else
            ImGui::SetWindowFontScale(menuResScale * 3.0f);

        ImGui::Text(MENU_TEXT("%s is active, but not currently used by the game\nPlease enter the game",
                              u8"%s \u5DF2\u6FC0\u6D3B\uFF0C\u4F46\u5F53\u524D\u672A\u88AB\u6E38\u620F\u4F7F\u7528\n\u8BF7\u8FDB\u5165\u6E38\u620F\u573A\u666F"),
                    currentFeature->Name().c_str());

        if (config->UseHQFont.value_or_default())
            ImGui::PopFont();
        else
            ImGui::SetWindowFontScale(menuResScale);
    }
}

void MenuCommon::RenderActiveUpscalerSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& currentFeature = ctx.currentFeature;
    auto& menuResScale = ctx.menuResScale;
    auto& primaryGpu = *ctx.primaryGpu;

    if (currentFeature != nullptr && !currentFeature->IsFrozen())
    {
        // UPSCALERS -----------------------------
        ImGui::SeparatorText(MENU_TEXT("Upscalers", u8"\u8D85\u5206\u9009\u9879"));
        ShowTooltip(MENU_TEXT("Which copium do you choose?", u8"\u9009\u62E9\u54EA\u4E2A\u8D85\u5206\u65B9\u6848\uFF1F"));

        GetCurrentBackendInfo(state.api, currentBackend, &currentBackendName);

        std::string spoofingText;

        ImGui::PushItemWidth(180.0f * menuResScale);

        const bool usesDlssd = currentFeature->GetUpscalerType() == Upscaler::DLSSD;
        const bool usesDx12CompatLayer = currentFeature->IsWithDx12();

        switch (state.api)
        {
        case DX11:
            ImGui::Text(primaryGpu.name.c_str());

            ImGui::Text(MENU_AUTO("D3D11 %s| %s %d.%d.%d%s"), primaryGpu.usesDxvk ? "(DXVK) " : "",
                        currentFeature->ShortName().c_str(), currentFeature->Version().major,
                        currentFeature->Version().minor, currentFeature->Version().patch,
                        usesDx12CompatLayer ? " w/Dx12" : "");
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::Text("%s %s", MENU_TEXT("| Input:", u8"| \u8F93\u5165\uFF1A"),
                        ApiUpscalerInputName(state.currentInputApiName).c_str());

            ImGui::SameLine(0.0f, 6.0f);
            spoofingText = config->DxgiSpoofing.value_or_default() ? MENU_TEXT("On", u8"\u5F00\u542F")
                                                                    : MENU_TEXT("Off", u8"\u5173\u95ED");
            ImGui::Text("%s %s", MENU_TEXT("| Spoof:", u8"| \u6B3A\u9A97\uFF1A"), spoofingText.c_str());

            if (!usesDlssd)
                AddDx11Backends(currentBackend);

            break;

        case DX12:
            ImGui::Text(primaryGpu.name.c_str());

            ImGui::Text(MENU_AUTO("D3D12 %s| %s %d.%d.%d"), primaryGpu.usesDxvk ? "(DXVK) " : "",
                        currentFeature->ShortName().c_str(), currentFeature->Version().major,
                        currentFeature->Version().minor, currentFeature->Version().patch);
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::Text("%s %s", MENU_TEXT("| Input:", u8"| \u8F93\u5165\uFF1A"),
                        ApiUpscalerInputName(state.currentInputApiName).c_str());

            ImGui::SameLine(0.0f, 6.0f);
            spoofingText = config->DxgiSpoofing.value_or_default() ? MENU_TEXT("On", u8"\u5F00\u542F")
                                                                    : MENU_TEXT("Off", u8"\u5173\u95ED");
            ImGui::Text("%s %s", MENU_TEXT("| Spoof:", u8"| \u6B3A\u9A97\uFF1A"), spoofingText.c_str());

            if (!usesDlssd)
                AddDx12Backends(currentBackend);

            break;

        default:
            ImGui::Text(primaryGpu.name.c_str());

            ImGui::Text(MENU_AUTO("Vulkan %s| %s %d.%d.%d%s"), primaryGpu.usesDxvk ? "(DXVK) " : "",
                        currentFeature->ShortName().c_str(), currentFeature->Version().major,
                        currentFeature->Version().minor, currentFeature->Version().patch,
                        usesDx12CompatLayer ? " w/Dx12" : "");
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::Text("%s %s", MENU_TEXT("| Input:", u8"| \u8F93\u5165\uFF1A"),
                        ApiUpscalerInputName(state.currentInputApiName).c_str());

            auto vlkSpoof = config->VulkanSpoofing.value_or_default();
            auto vlkExtSpoof = config->VulkanExtensionSpoofing.value_or_default();

            if (vlkSpoof && vlkExtSpoof)
                spoofingText = MENU_TEXT("On + Ext", u8"\u5F00\u542F + \u6269\u5C55");
            else if (vlkSpoof)
                spoofingText = MENU_TEXT("On", u8"\u5F00\u542F");
            else if (vlkExtSpoof)
                spoofingText = MENU_TEXT("Just Ext", u8"\u4EC5\u6269\u5C55");
            else
                spoofingText = MENU_TEXT("Off", u8"\u5173\u95ED");

            ImGui::SameLine(0.0f, 6.0f);
            ImGui::Text("%s %s", MENU_TEXT("| Spoof:", u8"| \u6B3A\u9A97\uFF1A"), spoofingText.c_str());

            if (!usesDlssd)
                AddVulkanBackends(currentBackend);
        }

        ImGui::PopItemWidth();

        if (!usesDlssd)
        {
            ImGui::SameLine(0.0f, 6.0f);

            if (ImGui::Button(MENU_TEXT("Change Upscaler##2", u8"\u66F4\u6362\u8D85\u5206##2")) && state.newBackend != Upscaler::Reset &&
                state.newBackend != currentBackend)
            {
                if (state.newBackend == Upscaler::XeSS)
                {
                    // Reseting them for xess
                    config->DisableReactiveMask.reset();
                    config->DlssReactiveMaskBias.reset();
                }

                MARK_ALL_BACKENDS_CHANGED();
            }
        }

        if (currentFeature->AccessToReactiveMask())
        {
            ImGui::BeginDisabled(config->DisableReactiveMask.value_or(false));

            auto useAsTransparency = config->FsrUseMaskForTransparency.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Use Reactive Mask as Transparency Mask",
                                           u8"\u5C06\u53CD\u5E94\u8499\u7248\u7528\u4F5C\u900F\u660E\u5EA6\u8499\u7248"),
                                &useAsTransparency))
                config->FsrUseMaskForTransparency = useAsTransparency;

            ImGui::EndDisabled();
        }

        if (primaryGpu.dlssCapable && !state.NVNGX_DLSS_Path.has_value())
        {
            ImGui::Spacing();
            ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.8f, 0.f, 1.f)), "%s",
                               MENU_TEXT("nvngx_dlss.dll not found, DLSS disabled!",
                                         u8"\u672A\u627E\u5230 nvngx_dlss.dll\uFF0CDLSS \u5DF2\u7981\u7528\uFF01"));
        }
    }

    if (currentFeature != nullptr && !currentFeature->IsFrozen())
    {
        const bool usesDlssd = currentFeature->GetUpscalerType() == Upscaler::DLSSD;

        // Dx11 with Dx12
        if (state.api == DX11 && currentFeature->IsWithDx12())
        {
            ImGui::Spacing();
            if (auto ch = ScopedCollapsingHeader(MENU_TEXT("Dx11 with Dx12 Settings",
                                                             u8"DX11 \u2192 DX12 \u8BBE\u7F6E"));
                ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                if (bool delayedInit = config->Dx11DelayedInit.value_or_default();
                    ImGui::Checkbox(MENU_TEXT("Use delayed initialization", u8"\u4F7F\u7528\u5EF6\u8FDF\u521D\u59CB\u5316"), &delayedInit))
                    config->Dx11DelayedInit = delayedInit;
                ShowHelpMarker(MENU_TEXT(
                    "Delay some DX11-on-DX12 operations during feature creation. Startup-only; save and restart the game after changing it.",
                    u8"\u5EF6\u540E\u90E8\u5206 DX11-on-DX12 \u64CD\u4F5C\u7684\u521B\u5EFA\u3002\u4EC5\u542F\u52A8\u65F6\u751F\u6548\uFF1B\u66F4\u6539\u540E\u8BF7\u4FDD\u5B58\u5E76\u91CD\u542F\u6E38\u620F\u3002"));

                if (bool dontUseNTShared = config->DontUseNTShared.value_or_default();
                    ImGui::Checkbox(MENU_TEXT("Don't Use NTShared", u8"\u4E0D\u4F7F\u7528 NTShared"), &dontUseNTShared))
                    config->DontUseNTShared = dontUseNTShared;

                ImGui::Spacing();
                ImGui::Spacing();
            }
        }

        if (state.api == Vulkan && currentFeature->IsWithDx12())
        {
            ImGui::Spacing();
            if (auto ch = ScopedCollapsingHeader(MENU_TEXT("Vulkan with Dx12 Settings",
                                                             u8"Vulkan \u2192 DX12 \u8BBE\u7F6E"));
                ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                if (bool inputsUseCopy = config->VulkanUseCopyForInputs.value_or_default();
                    ImGui::Checkbox(MENU_TEXT("Use CopyResource for Inputs",
                                               u8"\u5BF9\u8F93\u5165\u4F7F\u7528 CopyResource"),
                                    &inputsUseCopy))
                    config->VulkanUseCopyForInputs = inputsUseCopy;

                if (bool outputUseCopy = config->VulkanUseCopyForOutput.value_or_default();
                    ImGui::Checkbox(MENU_TEXT("Use CopyResource for Output",
                                               u8"\u5BF9\u8F93\u51FA\u4F7F\u7528 CopyResource"),
                                    &outputUseCopy))
                    config->VulkanUseCopyForOutput = outputUseCopy;

                ImGui::Spacing();
                ImGui::Spacing();
            }
        }

        // UPSCALER SPECIFIC -----------------------------

        // XeSS -----------------------------
        if (currentBackend == Upscaler::XeSS && !usesDlssd)
        {
            ImGui::Spacing();
            if (auto ch = ScopedCollapsingHeader(MENU_TEXT("XeSS Settings", u8"XeSS \u8BBE\u7F6E")); ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                bool buildPipelines = config->BuildPipelines.value_or_default();
                if (ImGui::Checkbox(MENU_TEXT("Build pipelines at startup",
                                               u8"\u542F\u52A8\u65F6\u6784\u5EFA\u7BA1\u7EBF"),
                                    &buildPipelines))
                    config->BuildPipelines = buildPipelines;
                ShowHelpMarker(MENU_TEXT(
                    "Build XeSS pipelines while the context is created. This can reduce the first-use hitch, at the cost of startup time.",
                    u8"\u521B\u5EFA XeSS \u4E0A\u4E0B\u6587\u65F6\u540C\u65F6\u6784\u5EFA\u7BA1\u7EBF\u3002\u53EF\u51CF\u5C11\u7B2C\u4E00\u6B21\u4F7F\u7528\u65F6\u7684\u5361\u987F\uFF0C\u4F46\u4F1A\u589E\u52A0\u542F\u52A8\u8017\u65F6\u3002"));

                bool createHeaps = config->CreateHeaps.value_or_default();
                if (ImGui::Checkbox(MENU_TEXT("Create heaps at startup", u8"\u542F\u52A8\u65F6\u521B\u5EFA\u5806"), &createHeaps))
                    config->CreateHeaps = createHeaps;
                ShowHelpMarker(MENU_TEXT(
                    "Create XeSS resource heaps during initialization. This is a startup-only compatibility/performance option.",
                    u8"\u521D\u59CB\u5316\u65F6\u521B\u5EFA XeSS \u8D44\u6E90\u5806\u3002\u8FD9\u662F\u4EC5\u5728\u542F\u52A8\u65F6\u751F\u6548\u7684\u517C\u5BB9\u6027\uFF0F\u6027\u80FD\u9009\u9879\u3002"));
                ImGui::TextDisabled("%s", MENU_TEXT("Save and restart after changing startup options.",
                                                     u8"\u4FEE\u6539\u542F\u52A8\u9009\u9879\u540E\u8BF7\u4FDD\u5B58\u5E76\u91CD\u542F\u3002"));

                const char* models[] = { "KPSS", "SPLAT", "MODEL_3", "MODEL_4", "MODEL_5", "MODEL_6" };
                auto configModes = config->NetworkModel.value_or_default();

                if (configModes < 0 || configModes > 5)
                    configModes = 0;

                const char* selectedModel = models[configModes];

                if (ImGui::BeginCombo(MENU_TEXT("Network Models", u8"\u7F51\u7EDC\u6A21\u578B"), selectedModel))
                {
                    for (int n = 0; n < 6; n++)
                    {
                        if (ImGui::Selectable(models[n], (config->NetworkModel.value_or_default() == n)))
                        {
                            config->NetworkModel = n;
                            state.newBackend = currentBackend;
                            MARK_ALL_BACKENDS_CHANGED();
                        }
                    }

                    ImGui::EndCombo();
                }
                ShowHelpMarker(MENU_TEXT("Likely doesn't do much", u8"\u901A\u5E38\u4E0D\u4F1A\u4EA7\u751F\u660E\u663E\u5F71\u54CD"));

                if (bool dbg = state.xessDebug;
                    ImGui::Checkbox(MENU_TEXT("Dump (Shift+Del)", u8"\u5BFC\u51FA (Shift+Del)"), &dbg))
                    state.xessDebug = dbg;

                ImGui::SameLine(0.0f, 6.0f);
                int dbgCount = state.xessDebugFrames;

                ImGui::PushItemWidth(95.0f * menuResScale);
                if (ImGui::InputInt(MENU_TEXT("frames", u8"\u5E27\u6570"), &dbgCount))
                {
                    if (dbgCount < 4)
                        dbgCount = 4;
                    else if (dbgCount > 999)
                        dbgCount = 999;

                    state.xessDebugFrames = dbgCount;
                }

                ImGui::PopItemWidth();

                ImGui::Spacing();
                ImGui::Spacing();
            }
        }

        // FFX -----------------
        if (!usesDlssd && (currentBackend == Upscaler::FFX || currentBackend == Upscaler::FFX_on12))
        {
            ImGui::SeparatorText(MENU_TEXT("FFX Settings", u8"FFX \u8BBE\u7F6E"));

            if (_ffxUpscalerIndex < 0)
                _ffxUpscalerIndex = config->FfxUpscalerIndex.value_or_default();

            if (currentBackend == Upscaler::FFX ||
                currentBackend == Upscaler::FFX_on12 && state.ffxUpscalerVersionNames.size() > 0)
            {
                ImGui::PushItemWidth(135.0f * menuResScale);

                auto currentName = StrFmt("FSR %s", state.ffxUpscalerVersionNames[_ffxUpscalerIndex]);
                if (ImGui::BeginCombo(MENU_TEXT("FFX Upscaler", u8"FFX \u8D85\u5206"), currentName.c_str()))
                {
                    for (int n = 0; n < state.ffxUpscalerVersionIds.size(); n++)
                    {
                        auto name = StrFmt("FSR %s##%d", state.ffxUpscalerVersionNames[n], n);
                        if (ImGui::Selectable(name.c_str(), config->FfxUpscalerIndex.value_or_default() == n))
                            _ffxUpscalerIndex = n;
                    }

                    ImGui::EndCombo();
                }
                ImGui::PopItemWidth();

                ShowHelpMarker(MENU_TEXT("List of upscalers reported by FFX SDK",
                                         u8"FFX SDK \u62A5\u544A\u7684\u8D85\u5206\u5B9E\u73B0\u5217\u8868"));

                ImGui::SameLine(0.0f, 6.0f);

                if (ImGui::Button(MENU_TEXT("Change Upscaler", u8"\u66F4\u6362\u8D85\u5206")) &&
                    _ffxUpscalerIndex != config->FfxUpscalerIndex.value_or_default())
                {
                    config->FfxUpscalerIndex = _ffxUpscalerIndex;
                    state.newBackend = currentBackend;
                    MARK_ALL_BACKENDS_CHANGED();
                }

                auto majorFsrVersion = currentFeature->Version().major;

                if (majorFsrVersion >= 4)
                {
                    ImGui::Spacing();

                    // Colorspaces
                    const char* colorSpaces[] = { MENU_TEXT("Linear (Default)", u8"\u7EBF\u6027\uFF08\u9ED8\u8BA4\uFF09"),
                                                  MENU_TEXT("Non-Linear", u8"\u975E\u7EBF\u6027"),
                                                  MENU_TEXT("Non-Linear sRGB", u8"\u975E\u7EBF\u6027 sRGB"),
                                                  MENU_TEXT("Non-Linear PQ", u8"\u975E\u7EBF\u6027 PQ") };
                    int currentColorSpace = 0;
                    if (config->FsrNonLinearPQ.value_or_default())
                        currentColorSpace = 3;
                    else if (config->FsrNonLinearSRGB.value_or_default())
                        currentColorSpace = 2;
                    else if (config->FsrNonLinearColorSpace.value_or_default())
                        currentColorSpace = 1;

                    ImGui::SetNextItemWidth(150.0f * menuResScale);
                    if (ImGui::Combo(MENU_TEXT("Input Color Space", u8"\u8F93\u5165\u8272\u5F69\u7A7A\u95F4"),
                                     &currentColorSpace, colorSpaces, IM_ARRAYSIZE(colorSpaces)))
                    {
                        bool isSrgb = (currentColorSpace == 2);
                        bool isPq = (currentColorSpace == 3);

                        config->FsrNonLinearSRGB = isSrgb;
                        config->FsrNonLinearPQ = isPq;

                        if (isSrgb || isPq)
                        {
                            config->FsrNonLinearColorSpace.set_volatile_value(true);
                        }
                        else if (currentColorSpace == 1) // Just non-Linear
                        {
                            config->FsrNonLinearColorSpace = true;
                        }
                        else // Linear
                        {
                            config->FsrNonLinearColorSpace = false;
                        }

                        state.newBackend = currentBackend;
                        MARK_ALL_BACKENDS_CHANGED();
                    }
                    ShowHelpMarker(MENU_TEXT(
                        "Select the input color space that the game uses.\n"
                        "Non-Linear / sRGB: Might improve FSR4 upscaling quality, might increase ghosting.\n"
                        "PQ: Rarest, might increase ghosting and break lights.",
                        u8"\u9009\u62E9\u6E38\u620F\u4F7F\u7528\u7684\u8F93\u5165\u8272\u5F69\u7A7A\u95F4\u3002\n"
                        u8"\u975E\u7EBF\u6027 / sRGB\uFF1A\u53EF\u80FD\u6539\u5584 FSR4 \u8D85\u5206\u8D28\u91CF\uFF0C\u4F46\u53EF\u80FD\u589E\u52A0\u62D6\u5F71\u3002\n"
                        u8"PQ\uFF1A\u6781\u5C11\u4F7F\u7528\uFF0C\u53EF\u80FD\u589E\u52A0\u62D6\u5F71\u6216\u4F7F\u706F\u5149\u5F02\u5E38\u3002"));

                    // FSR 4 Presets
                    const char* presets[] = { MENU_TEXT("Default", u8"\u9ED8\u8BA4"),
                                              MENU_TEXT("Preset 0", u8"\u9884\u8BBE 0"),
                                              MENU_TEXT("Preset 1", u8"\u9884\u8BBE 1"),
                                              MENU_TEXT("Preset 2", u8"\u9884\u8BBE 2"),
                                              MENU_TEXT("Preset 3", u8"\u9884\u8BBE 3"),
                                              MENU_TEXT("Preset 4", u8"\u9884\u8BBE 4"),
                                              MENU_TEXT("Preset 5", u8"\u9884\u8BBE 5") };
                    int currentPresetIdx = config->Fsr4Preset.has_value() ? config->Fsr4Preset.value() + 1 : 0;

                    if (currentPresetIdx < 0 || currentPresetIdx >= IM_ARRAYSIZE(presets))
                        currentPresetIdx = 0;

                    ImGui::SetNextItemWidth(150.0f * menuResScale);
                    if (ImGui::Combo(MENU_TEXT("FSR4 Preset", u8"FSR4 \u9884\u8BBE"), &currentPresetIdx, presets,
                                     IM_ARRAYSIZE(presets)))
                    {
                        if (currentPresetIdx == 0)
                            config->Fsr4Preset.reset();
                        else
                            config->Fsr4Preset = currentPresetIdx - 1;

                        state.newBackend = currentBackend;
                        MARK_ALL_BACKENDS_CHANGED();
                    }
                    ShowHelpMarker(MENU_TEXT(
                        "Each internal FSR4 preset is tuned for a specific resolution.\n"
                        "Selecting an FSR4 preset won't change the in-game\nupscaler preset!!!\n\n"
                        "Preset 0 is meant for FSR Native AA\n"
                        "Preset 1 is meant for Quality/Ultra Quality\n"
                        "Preset 2 is meant for Balanced\n"
                        "Preset 3 is meant for Performance\n"
                        "Preset 4 is meant for DRS\n"
                        "Preset 5 is meant for Ultra Performance",
                        u8"\u6BCF\u4E2A FSR4 \u5185\u90E8\u9884\u8BBE\u9488\u5BF9\u7279\u5B9A\u5206\u8FA8\u7387\u8C03\u4F18\u3002\n"
                        u8"\u9009\u62E9 FSR4 \u9884\u8BBE\u4E0D\u4F1A\u6539\u53D8\u6E38\u620F\u5185\u7684\u8D85\u5206\u9884\u8BBE\uFF01\uFF01\uFF01\n\n"
                        u8"\u9884\u8BBE 0\uFF1AFSR \u539F\u751F AA\n"
                        u8"\u9884\u8BBE 1\uFF1A\u8D28\u91CF\uFF0F\u8D85\u9AD8\u8D28\u91CF\n"
                        u8"\u9884\u8BBE 2\uFF1A\u5747\u8861\n"
                        u8"\u9884\u8BBE 3\uFF1A\u6027\u80FD\n"
                        u8"\u9884\u8BBE 4\uFF1ADRS\n"
                        u8"\u9884\u8BBE 5\uFF1A\u8D85\u9AD8\u6027\u80FD"));

                    // Display the active preset right next to the combo box instead of using a table
                    ImGui::SameLine();
                    if (state.currentFsr4Preset.has_value())
                        ImGui::TextDisabled(MENU_AUTO("(Active: %d)"), state.currentFsr4Preset.value());
                    else if (FSR4ModelSelection::IsInt8FsrHooked())
                        ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.8f, 0.f, 1.f)), "(Potential FSR3 fallback)");
                    else
                        ImGui::TextDisabled(MENU_AUTO("(Failed to hook)"));
                }

                if (majorFsrVersion >= 3)
                {
                    ImGui::Spacing();

                    bool debugView = config->FsrDebugView.value_or_default();
                    if (ImGui::Checkbox(MENU_TEXT("Upscaler Debug View", u8"\u8D85\u5206\u8C03\u8BD5\u89C6\u56FE"), &debugView))
                    {
                        config->FsrDebugView = debugView;

                        // FSR 4's debug view requires backend reinit
                        if (majorFsrVersion > 3)
                        {
                            state.newBackend = currentBackend;
                            MARK_ALL_BACKENDS_CHANGED();
                        }
                    }

                    if (majorFsrVersion > 3)
                    {
                        ShowHelpMarker(MENU_TEXT("Top left: Dilated Motion Vectors\n"
                                                 "Top right: Predicted Blend Factor",
                                                 u8"\u5DE6\u4E0A\uFF1A\u81A8\u80C0\u8FD0\u52A8\u77E2\u91CF\n"
                                                 u8"\u53F3\u4E0A\uFF1A\u9884\u6D4B\u6DF7\u5408\u56E0\u5B50"));
                    }
                    else
                    {
                        ShowHelpMarker(MENU_TEXT("Top left: Dilated Motion Vectors\n"
                                       "Top middle: Protected Areas\n"
                                       "Top right: Dilated Depth\n"
                                       "Middle: Upscaled frame\n"
                                       "Bottom left: Disocclusion mask\n"
                                       "Bottom middle: Reactiveness\n"
                                       "Bottom right: Detail Protection Takedown",
                                       u8"\u5DE6\u4E0A\uFF1A\u81A8\u80C0\u8FD0\u52A8\u77E2\u91CF\n"
                                       u8"\u4E0A\u4E2D\uFF1A\u4FDD\u62A4\u533A\u57DF\n"
                                       u8"\u53F3\u4E0A\uFF1A\u81A8\u80C0\u6DF1\u5EA6\n"
                                       u8"\u4E2D\u95F4\uFF1A\u653E\u5927\u540E\u753B\u9762\n"
                                       u8"\u5DE6\u4E0B\uFF1A\u906E\u6321\u89E3\u9664\u8499\u7248\n"
                                       u8"\u4E0B\u4E2D\uFF1A\u53CD\u5E94\u6027\n"
                                       u8"\u53F3\u4E0B\uFF1A\u7EC6\u8282\u4FDD\u62A4\u51CF\u5F31"));
                    }

                    if (majorFsrVersion > 3)
                    {
                        ImGui::SameLine(0.0f, 20.0f * menuResScale);
                        bool fsr4wm = config->Fsr4EnableWatermark.value_or_default();
                        if (ImGui::Checkbox(MENU_TEXT("Watermark", u8"\u6C34\u5370"), &fsr4wm))
                        {
                            LOG_DEBUG("FSR4 Watermark set to {}", fsr4wm);
                            config->Fsr4EnableWatermark = fsr4wm;
                        }

                        ShowHelpMarker(MENU_TEXT("After changing this option, please Save Settings.\n"
                                                 "It will be applied on next launch.",
                                                 u8"\u66F4\u6539\u6B64\u9009\u9879\u540E\u8BF7\u4FDD\u5B58\u8BBE\u7F6E\u3002\n"
                                                 u8"\u4E0B\u6B21\u542F\u52A8\u65F6\u751F\u6548\u3002"));
                    }
                }

                if (currentFeature->Version() >= feature_version { 3, 1, 1 } &&
                    currentFeature->Version() < feature_version { 4, 0, 0 })
                {
                    ImGui::Spacing();

                    if (currentFeature != nullptr)
                    {
                        ImGui::TextUnformatted(MENU_TEXT("FSR 3.1 Presets:", u8"FSR 3.1 \u9884\u8BBE\uFF1A"));

                        ImGui::SameLine(0.0f, 6.0f);

                        // This will be applied by default
                        if (ImGui::Button(MENU_TEXT("Stability", u8"\u7A33\u5B9A")))
                        {
                            auto const scaleRatioX =
                                (float) currentFeature->TargetWidth() / (float) currentFeature->RenderWidth();
                            auto const scaleRatioY =
                                (float) currentFeature->TargetHeight() / (float) currentFeature->RenderHeight();
                            auto const scaleRatio = std::max(scaleRatioX, scaleRatioY);

                            config->FsrVelocity = 0.5f;
                            config->FsrReactiveScale = 0.25f;

                            config->FsrShadingScale.reset();
                            config->FsrAccAddPerFrame.reset();
                            config->FsrMinDisOccAcc.reset();
                            config->FsrShadingScale.set_volatile_value(0.5f / scaleRatio);
                            config->FsrAccAddPerFrame.set_volatile_value(scaleRatio / 10.0f);
                            config->FsrMinDisOccAcc.set_volatile_value(scaleRatio / 20.0f);
                        }

                        ImGui::SameLine(0.0f, 6.0f);

                        if (ImGui::Button(MENU_TEXT("Motion", u8"\u52A8\u6001")))
                        {
                            auto const scaleRatioX =
                                (float) currentFeature->TargetWidth() / (float) currentFeature->RenderWidth();
                            auto const scaleRatioY =
                                (float) currentFeature->TargetHeight() / (float) currentFeature->RenderHeight();
                            auto const scaleRatio = std::max(scaleRatioX, scaleRatioY);

                            config->FsrVelocity = 1.0f;
                            config->FsrReactiveScale = 0.5f;

                            config->FsrShadingScale.reset();
                            config->FsrAccAddPerFrame.reset();
                            config->FsrMinDisOccAcc.reset();
                            config->FsrShadingScale.set_volatile_value(1.0f / scaleRatio);
                            config->FsrAccAddPerFrame.set_volatile_value(scaleRatio / 10.0f);
                            config->FsrMinDisOccAcc.set_volatile_value(scaleRatio / 20.0f);
                        }

                        ImGui::SameLine(0.0f, 6.0f);

                        if (ImGui::Button(MENU_TEXT("Default", u8"\u9ED8\u8BA4")))
                        {
                            config->FsrVelocity = 1.0f;
                            config->FsrReactiveScale = 1.0f;
                            config->FsrShadingScale = 1.0f;
                            config->FsrAccAddPerFrame = 0.333f;
                            config->FsrMinDisOccAcc = -0.333f;
                        }
                    }

                    ImGui::Spacing();

                    if (auto ch = ScopedCollapsingHeader(MENU_TEXT("FSR 3 Upscaler Manual Tuning",
                                                                   u8"FSR 3 \u8D85\u5206\u624B\u52A8\u8C03\u53C2"));
                        ch.IsHeaderOpen())
                    {
                        ScopedIndent indent {};
                        ImGui::Spacing();
                        ImGui::Spacing();

                        ImGui::PushItemWidth(220.0f * menuResScale);

                        float velocity = config->FsrVelocity.value_or_default();
                        if (ImGui::SliderFloat(MENU_TEXT("Velocity Factor", u8"\u901F\u5EA6\u56E0\u5B50"), &velocity,
                                               0.00f, 1.0f, "%.2f"))
                            config->FsrVelocity = velocity;

                        ShowHelpMarker("Value of 0.0f can improve temporal stability of bright pixels\n"
                                       "Lower values are more stable with ghosting\n"
                                       "Higher values are more pixelly, but less ghosting");

                        if (currentFeature->Version() >= feature_version { 3, 1, 4 })
                        {
                            // Reactive Scale
                            float reactiveScale = config->FsrReactiveScale.value_or_default();
                            if (ImGui::SliderFloat(MENU_TEXT("Reactive Scale", u8"\u53CD\u5E94\u7F29\u653E"), &reactiveScale,
                                                   0.0f, 1.0f, "%.3f"))
                                config->FsrReactiveScale = reactiveScale;

                            ShowHelpMarker("Meant for development purpose to test if\n"
                                           "writing a larger value to reactive mask, reduces ghosting.");

                            // Shading Scale
                            float shadingScale = config->FsrShadingScale.value_or_default();
                            if (ImGui::SliderFloat(MENU_TEXT("Shading Scale", u8"\u7740\u8272\u7F29\u653E"), &shadingScale,
                                                   0.0f, 1.0f, "%.3f"))
                                config->FsrShadingScale = shadingScale;

                            ShowHelpMarker("Increasing this scales FSR3.1 computed shading\n"
                                           "change value at read to have higher reactiveness.");

                            // Accumulation Added Per Frame
                            float accAddPerFrame = config->FsrAccAddPerFrame.value_or_default();
                            if (ImGui::SliderFloat(MENU_TEXT("Acc. Added Per Frame", u8"\u6BCF\u5E27\u589E\u52A0\u7D2F\u79EF"),
                                                   &accAddPerFrame, 0.0f, 1.0f, "%.3f"))
                                config->FsrAccAddPerFrame = accAddPerFrame;

                            ShowHelpMarker("Corresponds to amount of accumulation added per frame\n"
                                           "at pixel coordinate where disocclusion occured or when\n"
                                           "reactive mask value is > 0.0f. Decreasing this and \n"
                                           "drawing the ghosting object (IE no mv) to reactive mask \n"
                                           "with value close to 1.0f can decrease temporal ghosting.\n"
                                           "Decreasing this could result in more thin feature pixels flickering.");

                            // Min Disocclusion Accumulation
                            float minDisOccAcc = config->FsrMinDisOccAcc.value_or_default();
                            if (ImGui::SliderFloat(MENU_TEXT("Min. Disocclusion Acc.", u8"\u6700\u5C0F\u906E\u6321\u89E3\u9664\u7D2F\u79EF"),
                                                   &minDisOccAcc, -1.0f, 1.0f, "%.3f"))
                                config->FsrMinDisOccAcc = minDisOccAcc;

                            ShowHelpMarker("Increasing this value may reduce white pixel temporal\n"
                                           "flickering around swaying thin objects that are disoccluding \n"
                                           "one another often. Too high value may increase ghosting.");
                        }

                        ImGui::PopItemWidth();

                        ImGui::Spacing();
                        ImGui::Spacing();
                    }
                }
            }
        }

        // DLSS -----------------
        if ((config->DLSSEnabled.value_or_default() && currentBackend == Upscaler::DLSS &&
             currentFeature->Version().major > 2) ||
            usesDlssd)
        {

            if (usesDlssd)
                ImGui::SeparatorText(MENU_TEXT("DLSSD Settings", u8"DLSSD \u8BBE\u7F6E"));
            else
                ImGui::SeparatorText(MENU_TEXT("DLSS Settings", u8"DLSS \u8BBE\u7F6E"));

            auto overridden =
                usesDlssd ? state.dlssdPresetsOverriddenExternally : state.dlssPresetsOverriddenExternally;

            if (overridden)
            {
                ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.8f, 0.f, 1.f)), "%s",
                                   MENU_TEXT("Presets are overridden externally",
                                             u8"\u9884\u8BBE\u5DF2\u88AB\u5916\u90E8\u5DE5\u5177\u8986\u76D6"));
                ShowHelpMarker("This usually happens due to using tools\n"
                               "such as Nvidia App or Nvidia Inspector");
                // ImGui::Text("Selecting setting below will disable that external override\n"
                //             "but you need to Save Settings and restart the game");

                ImGui::Spacing();
            }

            if (usesDlssd)
            {
                if (bool pOverride = config->DLSSDRenderPresetOverride.value_or_default();
                    ImGui::Checkbox(MENU_TEXT("Render Presets Override", u8"\u8986\u76D6\u6E32\u67D3\u9884\u8BBE"), &pOverride))
                    config->DLSSDRenderPresetOverride = pOverride;

                ShowHelpMarker("Each render preset has it strengths and weaknesses\n"
                               "Override to potentially improve image quality\n"
                               "Press apply after enable/disable");

                /*
                auto currentPresetIndex = GetPresetIndex(currentFeature, true);

                if (currentPresetIndex == 0)
                    ImGui::Text(MENU_AUTO("Current Preset: Default"));
                else
                    ImGui::Text(MENU_AUTO("Current Preset: %c"), 64 + currentPresetIndex);
                */

                ImGui::BeginDisabled(!config->DLSSDRenderPresetOverride.value_or_default() /*|| overridden*/);
                ImGui::PushItemWidth(135.0f * menuResScale);

                AddDLSSDRenderPreset("Override Preset", &comboPreset);

                ImGui::PopItemWidth();
                ImGui::EndDisabled();
            }
            else
            {
                if (bool pOverride = config->RenderPresetOverride.value_or_default();
                    ImGui::Checkbox(MENU_TEXT("Render Presets Override", u8"\u8986\u76D6\u6E32\u67D3\u9884\u8BBE"), &pOverride))
                    config->RenderPresetOverride = pOverride;

                ShowHelpMarker("Each render preset has it strengths and weaknesses\n"
                               "Override to potentially improve image quality\n"
                               "Press Apply after enable/disable");

                /*
                auto currentPresetIndex = GetPresetIndex(currentFeature, false);

                if (currentPresetIndex == 0)
                    ImGui::Text(MENU_AUTO("Current Preset: Default"));
                else
                    ImGui::Text(MENU_AUTO("Current Preset: %c"), 64 + currentPresetIndex);
                */

                ImGui::BeginDisabled(!config->RenderPresetOverride.value_or_default() /*|| overridden*/);

                ImGui::PushItemWidth(135.0f * menuResScale);

                AddDLSSRenderPreset("Override Preset", &comboPreset);

                ImGui::PopItemWidth();
                ImGui::EndDisabled();
            }

            ImGui::SameLine(0.0f, 6.0f);

            if (ImGui::Button(MENU_TEXT("Apply Changes", u8"\u5E94\u7528\u66F4\u6539")))
            {
                LOG_DEBUG("Applying DLSS/DLSSD preset override changes, preset index: {}",
                          comboPreset.value_or_default());

                if (usesDlssd)
                {
                    config->DLSSDRenderPresetForAll = comboPreset.value_or_default();
                    state.newBackend = Upscaler::DLSSD;
                }
                else
                {
                    config->RenderPresetForAll = comboPreset.value_or_default();
                    state.newBackend = currentBackend;
                }

                MARK_ALL_BACKENDS_CHANGED();
            }

            ImGui::Spacing();

            if (auto ch = ScopedCollapsingHeader(usesDlssd ? MENU_TEXT("Advanced DLSSD Settings", u8"\u9AD8\u7EA7 DLSSD \u8BBE\u7F6E")
                                                           : MENU_TEXT("Advanced DLSS Settings", u8"\u9AD8\u7EA7 DLSS \u8BBE\u7F6E"));
                ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                bool appIdOverride = config->UseGenericAppIdWithDlss.value_or_default();
                if (ImGui::Checkbox(MENU_TEXT("Use Generic App Id with DLSS", u8"\u4F7F\u7528 DLSS \u901A\u7528\u5E94\u7528 ID"),
                                    &appIdOverride))
                    config->UseGenericAppIdWithDlss = appIdOverride;

                ShowHelpMarker("Use generic appid with NGX\n"
                               "Fixes OptiScaler preset override not working with certain games\n"
                               "Requires a game restart");

                const bool overrideActive = usesDlssd ? config->DLSSDRenderPresetOverride.value_or_default()
                                                      : config->RenderPresetOverride.value_or_default();

                if (!overrideActive)
                {
                    ImGui::Spacing();
                    ImGui::TextDisabled("%s", MENU_TEXT("Enable 'Render Presets Override' above to configure per-mode presets.",
                                                        u8"\u8BF7\u5148\u5728\u4E0A\u65B9\u52FE\u9009\u3010\u8986\u76D6\u6E32\u67D3\u9884\u8BBE\u3011\u4EE5\u5B9A\u5236\u5404\u6863\u4F4D\u9884\u8BBE\u3002"));
                }

                ImGui::BeginDisabled(!overrideActive);
                ImGui::Spacing();
                ImGui::PushItemWidth(135.0f * menuResScale);

                if (usesDlssd)
                {
                    AddDLSSDRenderPreset("DLAA Preset", &config->DLSSDRenderPresetDLAA);
                    AddDLSSDRenderPreset("UltraQ Preset", &config->DLSSDRenderPresetUltraQuality);
                    AddDLSSDRenderPreset("Quality Preset", &config->DLSSDRenderPresetQuality);
                    AddDLSSDRenderPreset("Balanced Preset", &config->DLSSDRenderPresetBalanced);
                    AddDLSSDRenderPreset("Perf Preset", &config->DLSSDRenderPresetPerformance);
                    AddDLSSDRenderPreset("UltraP Preset", &config->DLSSDRenderPresetUltraPerformance);
                }
                else
                {
                    AddDLSSRenderPreset("DLAA Preset", &config->RenderPresetDLAA);
                    AddDLSSRenderPreset("UltraQ Preset", &config->RenderPresetUltraQuality);
                    AddDLSSRenderPreset("Quality Preset", &config->RenderPresetQuality);
                    AddDLSSRenderPreset("Balanced Preset", &config->RenderPresetBalanced);
                    AddDLSSRenderPreset("Perf Preset", &config->RenderPresetPerformance);
                    AddDLSSRenderPreset("UltraP Preset", &config->RenderPresetUltraPerformance);
                }
                ImGui::PopItemWidth();
                ImGui::EndDisabled();

                ImGui::Spacing();
                ImGui::Spacing();
            }
        }
    }
}

// Tabs registered through the plugin API, either those of MFG-Unlocker or those of every other plugin.
static bool IsMfgUnlockerTab(const PluginApi::TabInfo& tab)
{
    return MfgUnlockerHost::IsPluginFile(std::filesystem::path(string_to_wstring(tab.plugin) + L".asi"));
}

static void RenderPluginTabs(bool mfgUnlocker, float menuResScale)
{
    const auto tabs = PluginApi::GetTabs();
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        if (IsMfgUnlockerTab(tabs[i]) != mfgUnlocker)
            continue;

        ImGui::Spacing();
        const std::string label = tabs[i].name + "##plugin-tab-" + std::to_string(i);
        if (auto ch = ScopedCollapsingHeader(label.c_str()); ch.IsHeaderOpen())
        {
            ScopedIndent indent {};
            if (!tabs[i].description.empty())
                ImGui::TextDisabled("%s", tabs[i].description.c_str());
            PluginApi::DrawTab(i, menuResScale, toneMapColor);
        }
    }
}

// One place to choose who unlocks MFG: the built-in unlock, MFG-Unlocker, or nobody.
// Reading order: choice, what is happening now, settings of that choice.
void MenuCommon::RenderMfgProviderSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    const auto& gpu = *ctx.primaryGpu;
    if (gpu.vendorId != VendorId::Nvidia)
        return;

    const uint32_t archId = static_cast<uint32_t>(gpu.nvidiaArchInfo.architecture_id);
    const bool usesSidecar = AmpereMfgLoader::IsAmpereArch(archId) || AmpereMfgLoader::IsTuringArch(archId) ||
                             gpu.name.find("RTX 30") != std::string::npos ||
                             gpu.name.find("RTX 20") != std::string::npos ||
                             gpu.name.find("GTX 16") != std::string::npos;
    const ImVec4 good = toneMapColor(ImVec4(0.0f, 1.0f, 0.25f, 1.0f));
    const ImVec4 info = toneMapColor(ImVec4(0.2f, 0.8f, 1.0f, 1.0f));
    const ImVec4 bad = toneMapColor(ImVec4(1.0f, 0.4f, 0.2f, 1.0f));

    enum Provider { BuiltIn, Unlocker, Off };
    const bool ampereWanted = config->FGDLSSGAmpereMfgUnlock.value_for_config_or(false);
    const bool adaWanted = MfgUnlockPolicy::IsAdaMfgEnabled(config->FGDLSSGAdaMfgUnlock.value_or_default(),
                                                            config->FGDLSSGUnlockAdaMFG.value_or_default(),
                                                            config->FGDLSSGAdaMfgOptIn.value_or_default());
    const bool installed = MfgUnlockerHost::Installed();

    const Provider wanted = !ampereWanted && MfgUnlockerHost::Requested() ? Unlocker
                            : (usesSidecar ? ampereWanted : adaWanted)    ? BuiltIn
                                                                          : Off;
    const Provider active = MfgUnlockerHost::Selected() ? Unlocker
                            : (usesSidecar ? state.activeUnlockAmpereMFG : state.activeUnlockAdaMFG) ? BuiltIn
                                                                                                     : Off;

    const char* names[] = {
        usesSidecar ? MENU_TEXT("Built-in: SM86 / SM75 sidecar", u8"\u5185\u7F6E\uFF1ASM86 / SM75 \u4FA7\u8F7D") : MENU_TEXT("Built-in: RTX 40 in-memory unlock", u8"\u5185\u7F6E\uFF1ARTX 40 \u5185\u5B58\u89E3\u9501"),
        MENU_TEXT("MFG-Unlocker plugin", u8"MFG-Unlocker \u63D2\u4EF6"),
        MENU_TEXT("Off", u8"\u5173\u95ED"),
    };

    ImGui::PushItemWidth(240.0f * ctx.menuResScale);
    if (ImGui::BeginCombo(MENU_TEXT("MFG unlock provider", u8"MFG \u89E3\u9501\u65B9\u6848"), names[wanted]))
    {
        for (int i = BuiltIn; i <= Off; ++i)
        {
            const bool unavailable = i == Unlocker && !installed;
            if (ImGui::Selectable(names[i], wanted == i, unavailable ? ImGuiSelectableFlags_Disabled : 0) &&
                i != wanted)
            {
                config->FGDLSSGMfgUnlocker = i == Unlocker;
                if (usesSidecar)
                {
                    config->FGDLSSGAmpereMfgUnlock = i == BuiltIn;
                    if (i == BuiltIn)
                        config->ExternalFrameGeneration = true;
                }
                else if (i != Unlocker)
                {
                    config->FGDLSSGAdaMfgUnlock = i == BuiltIn;
                    config->FGDLSSGAdaMfgOptIn = i == BuiltIn;
                    config->FGDLSSGUnlockAdaMFG = i == BuiltIn;
                }
            }
        }
        ImGui::EndCombo();
    }
    ImGui::PopItemWidth();
    ShowHelpMarker(MENU_TEXT("Only one provider can unlock MFG at a time. Save Settings and restart after changing it.\nSM86 / SM75 needs its files in OptiScaler/dlssg_sm86.\nMFG-Unlocker needs MFGUnlocker.asi in OptiScaler/plugins. Neither is included.", u8"\u540C\u4E00\u65F6\u95F4\u53EA\u80FD\u6709\u4E00\u4E2A\u65B9\u6848\u89E3\u9501 MFG\uFF0C\u5207\u6362\u540E\u8BF7\u4FDD\u5B58\u8BBE\u7F6E\u5E76\u91CD\u542F\u6E38\u620F\u3002\nSM86 / SM75 \u7684\u6587\u4EF6\u653E\u5728 OptiScaler/dlssg_sm86\u3002\nMFG-Unlocker \u7684 MFGUnlocker.asi \u653E\u5728 OptiScaler/plugins\u3002\u4E24\u8005\u90FD\u4E0D\u968F\u5305\u9644\u5E26\u3002"));

    if (wanted != active)
        ImGui::TextColored(bad, "%s", MENU_TEXT("Save Settings and restart the game to switch the provider.", u8"\u4FDD\u5B58\u8BBE\u7F6E\u5E76\u91CD\u542F\u6E38\u620F\u540E\u5207\u6362\u751F\u6548\u3002"));

    if (wanted == Unlocker)
    {
        const auto status = MfgUnlockerHost::LastStatus();
        const auto tabs = PluginApi::GetTabs();
        const bool accepted = std::ranges::any_of(tabs, IsMfgUnlockerTab);

        if (!installed)
            ImGui::TextColored(bad, "%s", MENU_TEXT("MFGUnlocker.asi is not in the plugins folder.", u8"plugins \u6587\u4EF6\u5939\u4E2D\u6CA1\u6709 MFGUnlocker.asi\u3002"));
        else if (active == Unlocker && !status.Loaded)
            ImGui::TextColored(bad, "%s", MENU_TEXT("MFGUnlocker.asi could not be loaded, see the log.", u8"MFGUnlocker.asi \u52A0\u8F7D\u5931\u8D25\uFF0C\u8BF7\u67E5\u770B\u65E5\u5FD7\u3002"));
        else if (status.Loaded && !accepted)
            ImGui::TextColored(bad, MENU_TEXT("MFG-Unlocker %s is loaded but did not connect to this menu.", u8"MFG-Unlocker %s \u5DF2\u52A0\u8F7D\uFF0C\u4F46\u6CA1\u6709\u63A5\u5165\u672C\u83DC\u5355\u3002"), status.Version.c_str());
        else if (status.Loaded)
            ImGui::TextColored(good, MENU_TEXT("MFG-Unlocker %s is loaded.", u8"MFG-Unlocker %s \u5DF2\u52A0\u8F7D\u3002"), status.Version.c_str());

        // The plugin only raises the ceiling, the game or this override picks the multiplier.
        const int maximum = std::min(state.dlssgMfgMax.value_or(0), 5);
        if (status.Loaded && StreamlineHooks::isNativeDlssgAvailable() && maximum > 1)
        {
            const char* ratios[] = { MENU_AUTO("Default (Game)"), "2X", "3X", "4X", "5X", "6X" };
            const int current = std::clamp(config->FGDLSSGOverrideInterpolationCount.has_value()
                                               ? config->FGDLSSGOverrideInterpolationCount.value()
                                               : 0,
                                           0, maximum);
            ImGui::PushItemWidth(175.0f * ctx.menuResScale);
            if (ImGui::BeginCombo(MENU_AUTO("Multi-Frame Ratio"), ratios[current]))
            {
                for (int i = 0; i <= maximum; ++i)
                {
                    if (!ImGui::Selectable(ratios[i], current == i))
                        continue;
                    if (i == 0)
                        config->FGDLSSGOverrideInterpolationCount.reset();
                    else
                        config->FGDLSSGOverrideInterpolationCount = i;
                    StreamlineHooks::updateDlssgOptions();
                }
                ImGui::EndCombo();
            }
            ImGui::PopItemWidth();
        }

        if (status.Loaded && accepted)
        {
            ImGui::TextWrapped("%s", MENU_TEXT("Do not turn on DLSS 5 in the plugin together with the DLSS 5 (NR) section of this menu.", u8"\u8BF7\u52FF\u540C\u65F6\u5F00\u542F\u63D2\u4EF6\u91CC\u7684 DLSS 5 \u548C\u672C\u83DC\u5355\u7684 DLSS 5\uFF08NR\uFF09\u3002"));
            RenderPluginTabs(true, ctx.menuResScale);
        }
    }
    else if (wanted == BuiltIn && usesSidecar)
    {
        const auto status = AmpereMfgLoader::LastStatus();
        static std::optional<AmpereMfgLoader::Install> layered;
        static uint64_t layeredReadAt = 0;
        if (const uint64_t now = GetTickCount64(); layeredReadAt == 0 || now - layeredReadAt > 2000)
        {
            layered = AmpereMfgLoader::FindInstall();
            layeredReadAt = now;
        }

        if (!status.ErrorMessage.empty())
            ImGui::TextColored(bad, MENU_AUTO("MFG Error: %s"), status.ErrorMessage.c_str());
        else if (status.DllLoaded)
            ImGui::TextColored(good, MENU_TEXT("SM86 %s is loaded, up to %dX. Choose the multiplier in the game.", u8"SM86 %s \u5DF2\u52A0\u8F7D\uFF0C\u6700\u9AD8 %dX\u3002\u8BF7\u5728\u6E38\u620F\u5185\u9009\u62E9\u500D\u7387\u3002"), status.Version.c_str(), status.MaxGeneratedFrames + 1);
        else if (active == BuiltIn)
            ImGui::TextColored(info, "%s", layered.has_value() ? MENU_TEXT("SM86 0.4.x was found and loads when the game starts Streamline.", u8"\u5DF2\u627E\u5230 SM86 0.4.x\uFF0C\u5C06\u5728\u6E38\u620F\u542F\u52A8 Streamline \u65F6\u52A0\u8F7D\u3002") : MENU_TEXT("The sidecar has not been loaded in this session.", u8"\u672C\u6B21\u8FD0\u884C\u5C1A\u672A\u52A0\u8F7D\u4FA7\u8F7D\u6587\u4EF6\u3002"));

        if (layered.has_value())
        {
            const char* ratios[] = { "2X", "3X", "4X", "5X", "6X" };
            const int limit = layered->XeSSEngine ? 3 : 5;
            ImGui::PushItemWidth(120.0f * ctx.menuResScale);
            if (ImGui::BeginCombo(MENU_TEXT("Maximum multiplier", u8"\u6700\u9AD8\u500D\u7387"), ratios[layered->MaxGeneratedFrames - 1]))
            {
                for (int i = 1; i <= limit; ++i)
                {
                    if (ImGui::Selectable(ratios[i - 1], layered->MaxGeneratedFrames == i) &&
                        layered->MaxGeneratedFrames != i)
                    {
                        AmpereMfgLoader::SetMaxGeneratedFrames(i);
                        layeredReadAt = 0;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopItemWidth();
            ShowHelpMarker(MENU_TEXT("Writes only MaxGeneratedFrames in OptiScaler/dlssg_sm86/dlssg_sm86.ini, the other settings in that file are kept. Applies after restart. The XeSS engine tops out at 4X.", u8"\u53EA\u6539 OptiScaler/dlssg_sm86/dlssg_sm86.ini \u91CC\u7684 MaxGeneratedFrames\uFF0C\u6587\u4EF6\u4E2D\u7684\u5176\u4ED6\u8BBE\u7F6E\u4FDD\u6301\u4E0D\u53D8\uFF0C\u91CD\u542F\u6E38\u620F\u540E\u751F\u6548\u3002XeSS \u5F15\u64CE\u6700\u9AD8 4X\u3002"));
            if (status.DllLoaded && status.MaxGeneratedFrames != layered->MaxGeneratedFrames)
                ImGui::TextColored(bad, "%s", MENU_TEXT("Restart the game to apply the new maximum.", u8"\u91CD\u542F\u6E38\u620F\u540E\u65B0\u7684\u6700\u9AD8\u500D\u7387\u751F\u6548\u3002"));
        }
    }
    ImGui::Separator();
}

void MenuCommon::RenderFrameGenerationSelection(RenderMenuContext& ctx)
{
    RenderMfgProviderSettings(ctx);

    auto& state = ctx.state;
    auto config = ctx.config;
    const bool ampereActive = config->FGDLSSGAmpereMfgUnlock.value_for_config_or(false);
    bool external = config->ExternalFrameGeneration.value_or_default() || ampereActive;
    if (ampereActive)
    {
        ImGui::BeginDisabled();
        ImGui::Checkbox(MENU_AUTO("External frame generation / MFG unlocker"), &external);
        ImGui::EndDisabled();
        ShowHelpMarker("Automatically locked to enabled because Ampere/Turing MFG (SM86/SM75) is active.\n"
                       "To disable External FG, disable Ampere/Turing MFG first.");
    }
    else
    {
        if (ImGui::Checkbox(MENU_AUTO("External frame generation / MFG unlocker"), &external))
            config->ExternalFrameGeneration = external;
        ShowHelpMarker("Leaves Streamline, Reflex and FG control to the game/external mod."
                       "\nNR and NGX upscaling remain available. Save Settings and restart."
                       "\nDoes not install an unlocker or enable FG in unsupported games.");
    }
    if (external != state.externalFrameGeneration)
        ImGui::TextWrapped(MENU_AUTO("Save Settings and restart to change frame-generation ownership."));
    if (state.externalFrameGeneration)
    {
        ImGui::TextWrapped(MENU_AUTO("External FG is active. Set the multiplier in the game or unlocker, not OptiScaler."));
        return;
    }
    auto& menuResScale = ctx.menuResScale;
    auto& primaryGpu = *ctx.primaryGpu;

    /// FG INPUTS

    static std::vector<MenuOption<FGInput>> inputOptions;
    inputOptions.clear();

    // clang-format off

    inputOptions = {
        { FGInput::NoFG, "None" },
        { FGInput::Upscaler, "OptiFG (Upscaler)",
            "Upscaler must be enabled\n\nCan be used with any FG Output, but might be imperfect with some\nTo prevent UI glitching, HUDfix required" },
        { FGInput::DLSSG, "DLSSG via Streamline",
            "Can be used with any FG Output\n\nRequires enabling DLSS-FG in game settings\nSupports HUDless out of the box\n\nLimited to games that use Streamline" },
        { FGInput::FSRFG, "FSR 3.1 FG",
            "Can be used with any FG Output\n\nRequires enabling FSR-FG in game settings\nSupports HUDless out of the box" },
        { FGInput::FSRFG30, "FSR 3.0 FG",
            "Can be used with any FG Output\n\nRequires enabling FSR-FG in game settings\nSupports HUDless out of the box" },
        { FGInput::XeFG, "XeFG" }
    };

    // clang-format on

    // XeFG input requirements
    auto constexpr xefgInputIndex = (uint32_t) FGInput::XeFG;
    inputOptions[xefgInputIndex].set_disabled(true, "Support not implemented, they meant FG Output");

    // OptiFG requirements
    auto constexpr optiFgIndex = (uint32_t) FGInput::Upscaler;
    inputOptions[optiFgIndex].set_disabled(state.swapchainApi == API::Vulkan, "Unsupported API");

    if (!inputOptions[optiFgIndex].disabled && state.activeFgOutput == FGOutput::FSRFG && !FfxApiProxy::IsFGReady() &&
        !ffxInitTried)
    {
        ffxInitTried = true;
        FfxApiProxy::InitFfxDx12();
        inputOptions[optiFgIndex].set_disabled(!FfxApiProxy::IsFGReady(), "amd_fidelityfx_dx12.dll is missing");
    }
    else if (!inputOptions[optiFgIndex].disabled && state.activeFgOutput == FGOutput::XeFG && !xefgInitTried &&
             XeFGProxy::Module() == nullptr)
    {
        xefgInitTried = true;
        XeFGProxy::InitXeFG();
        inputOptions[optiFgIndex].set_disabled(XeFGProxy::Module() == nullptr, "libxess_fg.dll is missing");
    }

    // DLSSG inputs requirements
    auto constexpr dlssgInputIndex = (uint32_t) FGInput::DLSSG;
    // inputOptions[dlssgInputIndex].set_disabled(state.streamlineVersion.major == 0, "Game doesn't use streamline");
    inputOptions[dlssgInputIndex].set_disabled(state.swapchainApi == API::DX11, "Unsupported API");

    // FSRFG inputs requirements
    auto constexpr fsrfgInputIndex = (uint32_t) FGInput::FSRFG;
    inputOptions[fsrfgInputIndex].set_disabled(state.swapchainApi != API::DX12, "Unsupported API");

    // FSRFG30 inputs requirements
    auto constexpr fsrfg30InputIndex = (uint32_t) FGInput::FSRFG30;
    inputOptions[fsrfg30InputIndex].set_disabled(state.swapchainApi != API::DX12, "Unsupported API");

    if (!config->FGInput.has_value())
        config->FGInput = config->FGInput.value_or_default(); // need to have a value before combo

    /// FG OUTPUTS

    static std::vector<MenuOption<FGOutput>> outputOptions;
    outputOptions.clear();

    // clang-format off

    outputOptions = {
        { FGOutput::NoFG, "None" },
        { FGOutput::FSRFG, "AMD FSR FG", "FSR3/4-FG, RDNA4 autoupgrades to FSR4-FG\n\nFSR4-FG sometimes better/worse than XeFG" },
        { FGOutput::DLSSG, "NVIDIA DLSS MFG", "Real NVIDIA DLSS Multi-Frame Generation for RTX 20/30/40. Ada MFG is enabled by default; Ampere/Turing sidecar MFG remains opt-in and never falls back to FSR." },
        { FGOutput::XeFG, "Intel XeFG", "XeFG - heaviest, but best universal FG\n\nXeFG 3 overall deals best with HUD\n\nEnable UI Composition if HUD ghosting" },
    };

    // clang-format on

    const uint32_t archId = static_cast<uint32_t>(primaryGpu.nvidiaArchInfo.architecture_id);
    const bool isAda = (archId >= 0x00000190) || (primaryGpu.name.find("RTX 40") != std::string::npos);
    const bool isAmpere = AmpereMfgLoader::IsAmpereArch(archId) || (primaryGpu.name.find("RTX 30") != std::string::npos);
    const bool isTuring = AmpereMfgLoader::IsTuringArch(archId) || (primaryGpu.name.find("RTX 20") != std::string::npos || primaryGpu.name.find("GTX 16") != std::string::npos);
    const bool supportsDlssg = (primaryGpu.vendorId == VendorId::Nvidia) && (isAda || isAmpere || isTuring);

    // DLSSG output requirements
    auto constexpr dlssgOutputIndex = (uint32_t) FGOutput::DLSSG;

    outputOptions[dlssgOutputIndex].set_disabled(state.swapchainApi == API::Vulkan, "Unsupported API");
    outputOptions[dlssgOutputIndex].set_disabled(!supportsDlssg, "Real MFG output requires an NVIDIA RTX GPU (20, 30, or 40 series)");

    // FSR FG output requirements
    auto constexpr fsrfgOutputIndex = (uint32_t) FGOutput::FSRFG;
    outputOptions[fsrfgOutputIndex].set_disabled(state.swapchainApi == API::Vulkan, "Unsupported API");

    // XeFG output requirements
    auto constexpr xefgOutputIndex = (uint32_t) FGOutput::XeFG;
    outputOptions[xefgOutputIndex].set_disabled(state.swapchainApi == API::Vulkan, "Unsupported API");
    // Unsupported FG input selected
    const auto currentInputIndex = (uint32_t) state.activeFgInput;
    if (config->FGInput != FGInput::NoFG && inputOptions.size() > currentInputIndex &&
        inputOptions[currentInputIndex].disabled && state.activeFgInput == config->FGInput)
    {
        LOG_WARN("Resetting FGInput to NoFG: {}", inputOptions[currentInputIndex].label);
        config->FGInput = FGInput::NoFG;

        // Changing active can be dangerous but we are talking about an unsupported mode
        // which shouldn't even actually have taken affect
        state.activeFgInput = FGInput::NoFG;
    }

    // Unsupported FG output selected
    const auto currentOutputIndex = (uint32_t) state.activeFgOutput;
    if (config->FGOutput != FGOutput::NoFG && outputOptions.size() > currentOutputIndex &&
        outputOptions[currentOutputIndex].disabled && state.activeFgOutput == config->FGOutput)
    {
        LOG_WARN("Resetting FGOutput to NoFG: {}", outputOptions[currentOutputIndex].label);
        config->FGOutput = FGOutput::NoFG;
        state.activeFgOutput = FGOutput::NoFG;
    }

    if (!config->FGOutput.has_value())
        config->FGOutput = config->FGOutput.value_or_default(); // need to have a value before combo

    if (state.activeFgInput != FGInput::ForceXeLL)
    {
        const bool isNativeDlssgPresent = StreamlineHooks::isNativeDlssgAvailable();
        const bool mfgAdaVal = MfgUnlockPolicy::IsAdaMfgEnabled(
            config->FGDLSSGAdaMfgUnlock.value_or_default(),
            config->FGDLSSGUnlockAdaMFG.value_or_default(),
            config->FGDLSSGAdaMfgOptIn.value_or_default());
        const bool mfgAmpereVal = config->FGDLSSGAmpereMfgUnlock.value_for_config_or(false);
        const bool mfgUnlockVal = isAda ? mfgAdaVal : mfgAmpereVal;
        const bool activeMfgVal = isAda ? state.activeUnlockAdaMFG : state.activeUnlockAmpereMFG;

        const bool mfgUnlockChanged = activeMfgVal != mfgUnlockVal;
        state.fgSettingsChanged = state.activeFgOutput != config->FGOutput.value_or_default() ||
                                  state.activeFgInput != config->FGInput.value_or_default() ||
                                  mfgUnlockChanged;

        if (state.fgSettingsChanged)
        {
            ImGui::Spacing();
            ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.0f, 1.f)),MENU_AUTO("Save Settings and restart to apply the changes"));
            ImGui::Spacing();
        }

        auto renderOptiFgTable = [&]() {
            if (ImGui::BeginTable("fgSelection", 2, ImGuiTableFlags_SizingStretchSame))
            {
                ImGui::TableNextColumn();

                // Auto switch from FSR FG to DLSSG if user is selecting Ada MFG or on RTX with DLSSG
                if (config->FGOutput == FGOutput::DLSSG &&
                    (config->FGInput == FGInput::FSRFG || config->FGInput == FGInput::FSRFG30))
                {
                    if (state.streamlineVersion.major > 0)
                        config->FGInput = FGInput::DLSSG;
                    else
                        config->FGInput = FGInput::Upscaler;
                }

                PopulateCombo("FG Input", config->FGInput, inputOptions);
                ShowTooltip("The data source to be used for FG\n"
                            "The native FG which the game supports");

                ImGui::TableNextColumn();

                auto oldOutput = config->FGOutput.value_or_default();
                PopulateCombo("FG Output", config->FGOutput, outputOptions);
                ShowTooltip("The frame-generation backend that will actually be used");

                // If user just switched to DLSSG Output, automatically ensure input is not FSRFG or NoFG
                if (config->FGOutput == FGOutput::DLSSG && oldOutput != FGOutput::DLSSG)
                {
                    if (config->FGInput == FGInput::FSRFG || config->FGInput == FGInput::FSRFG30)
                    {
                        if (state.streamlineVersion.major > 0)
                            config->FGInput = FGInput::DLSSG;
                        else
                            config->FGInput = FGInput::Upscaler;
                    }
                    else if (config->FGInput == FGInput::NoFG)
                    {
                        if (state.streamlineVersion.major > 0)
                            config->FGInput = FGInput::DLSSG;
                        else
                            config->FGInput = FGInput::Upscaler;
                    }
                }

                ImGui::EndTable();
            }
        };

        if (isNativeDlssgPresent)
        {
            ImGui::Spacing();
            ImGui::SeparatorText(MENU_AUTO("游戏原生 DLSS-G 插帧方案 (Native Game DLSS-G)"));

            if (MfgUnlockerHost::Selected())
            {
                // 此时内置的 Ada / SM86 引擎不工作，只显示显卡名
                ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)), MENU_AUTO("Architecture: NVIDIA GPU (%s)"),
                                   primaryGpu.name.c_str());
            }
            else if (isAda)
            {
                ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Architecture: Ada Lovelace (RTX 40) - Native Ada Engine"));
            }
            else if (isAmpere)
            {
                ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Architecture: Ampere (RTX 30) - SM86 MFG Engine"));
            }
            else if (isTuring)
            {
                ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Architecture: Turing (RTX 20) - SM75 MFG Engine"));
            }
            else
            {
                ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Architecture: NVIDIA GPU (%s)"), primaryGpu.name.c_str());
            }

            const bool isNativeDlssgActive = StreamlineHooks::isNativeDlssgActive();

            if (isNativeDlssgActive)
            {
                ImGui::TextColored(toneMapColor(ImVec4(0.f, 1.f, 0.25f, 1.f)),MENU_AUTO("Mode: Native Game DLSS-G (Active)"));
            }
            else
            {
                ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Mode: Native Game DLSS-G (Standby - Toggle in Game Settings)"));
            }

            bool unlockMfg = isAda ? mfgAdaVal : mfgAmpereVal;
            ImGui::BeginDisabled(MfgUnlockerHost::Selected());
            const bool unlockMfgClicked = ImGui::Checkbox(MENU_AUTO("Unlock MFG"), &unlockMfg);
            ImGui::EndDisabled();
            if (unlockMfgClicked)
            {
                if (unlockMfg)
                    config->FGDLSSGMfgUnlocker = false;
                if (isAda)
                {
                    config->FGDLSSGAdaMfgUnlock = unlockMfg;
                    config->FGDLSSGAdaMfgOptIn = unlockMfg;
                    config->FGDLSSGUnlockAdaMFG = unlockMfg;
                    config->FGDLSSGAmpereMfgUnlock = false;
                }
                else
                {
                    config->FGDLSSGAmpereMfgUnlock = unlockMfg;
                    config->FGDLSSGAdaMfgUnlock = false;
                    config->FGDLSSGAdaMfgOptIn = false;
                    config->FGDLSSGUnlockAdaMFG = false;
                    if (unlockMfg)
                        config->ExternalFrameGeneration = true;
                }
                state.fgSettingsChanged = true;
            }
            ShowHelpMarker("Intelligent MFG unlock: automatically detects your GPU architecture.\n"
                           "- RTX 40 (Ada): Unlocks up to 6X on native Tensor Cores with Blackwell kernel retargeting.\n"
                           "- RTX 30 / 20 (Ampere/Turing): Uses SM86 0.4.x from OptiScaler/dlssg_sm86, its maximum multiplier is set above.");

            // Status / Restart message
            if (activeMfgVal != unlockMfg)
            {
                ImGui::Spacing();
                ImGui::TextColored(toneMapColor(ImVec4(1.0f, 0.2f, 0.2f, 1.0f)),MENU_AUTO("Save Settings and restart the game for MFG to take effect."));
                ImGui::Spacing();
            }
            else if (unlockMfg)
            {
                ImGui::Spacing();
                if (isAda)
                {
                    const auto& mfgStatus = MfgUnlock::LastStatus();
                    if (mfgStatus.AdvertiseMatched && mfgStatus.ValidateMatched && MfgUnlock::UnlockedMax() > 0)
                    {
                        std::string ver = mfgStatus.SnippetVersion.empty() ? "" : (" (" + mfgStatus.SnippetVersion + ")");
                        ImGui::TextColored(toneMapColor(ImVec4(0.0f, 1.0f, 0.25f, 1.0f)),MENU_AUTO("MFG Active: nvngx_dlssg.dll%s unlocked (up to %dX, %u kernels retargeted)."),
                                           ver.c_str(),
                                           MfgUnlock::UnlockedMax() + 1,
                                           mfgStatus.KernelsRewritten);
                    }
                    else if (mfgStatus.ModuleFound)
                    {
                        ImGui::TextColored(toneMapColor(ImVec4(1.0f, 0.6f, 0.2f, 1.0f)),MENU_AUTO("MFG Status: nvngx_dlssg.dll (%s) partial match (Adv:%d Val:%d Kernels:%u)."),
                                           mfgStatus.SnippetVersion.c_str(),
                                           mfgStatus.AdvertiseMatched ? 1 : 0,
                                           mfgStatus.ValidateMatched ? 1 : 0,
                                           mfgStatus.KernelsRewritten);
                    }
                    else
                    {
                        ImGui::TextColored(toneMapColor(ImVec4(0.2f, 0.8f, 1.0f, 1.0f)),MENU_AUTO("MFG Ready: nvngx_dlssg.dll will be patched when Frame Generation initializes."));
                    }
                }
                ImGui::Spacing();

                if (isAda)
                {
                    // Multi-Frame Variants / Multiplier (2X to 6X)
    const char* ratioModes[] = {
        MENU_AUTO("Default (Game)"),
        MENU_AUTO("2X (1 extra frame)"),
        MENU_AUTO("3X (2 extra frames)"),
        MENU_AUTO("4X (3 extra frames)"),
        MENU_AUTO("5X (4 extra frames)"),
        MENU_AUTO("6X (5 extra frames)")
                    };

                    int currentRatio = 0; // Default
                    if (config->FGDLSSGOverrideInterpolationCount.has_value())
                    {
                        currentRatio = config->FGDLSSGOverrideInterpolationCount.value();
                    }
                    else if (config->FGDLSSGInterpolationCount.has_value() && config->FGDLSSGInterpolationCount.value() >= 1)
                    {
                        currentRatio = config->FGDLSSGInterpolationCount.value();
                    }

                    if (currentRatio < 0 || currentRatio >= 6)
                        currentRatio = 0;

                    ImGui::PushItemWidth(175.0f * menuResScale);
                    if (ImGui::BeginCombo(MENU_AUTO("Multi-Frame Ratio"), ratioModes[currentRatio]))
                    {
                        for (int i = 0; i <= 5; i++)
                        {
                            if (ImGui::Selectable(ratioModes[i], currentRatio == i))
                            {
                                if (i == 0)
                                {
                                    config->FGDLSSGOverrideInterpolationCount.reset();
                                    config->FGDLSSGInterpolationCount = 1;
                                }
                                else
                                {
                                    int extraFrames = i; // 1 -> 2X, 2 -> 3X, 3 -> 4X, 4 -> 5X, 5 -> 6X
                                    config->FGDLSSGOverrideInterpolationCount = extraFrames;
                                    config->FGDLSSGInterpolationCount = extraFrames;
                                    LOG_DEBUG("DLSSG Interpolation Count set to: {}", extraFrames);
                                }
                                StreamlineHooks::updateDlssgOptions();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::PopItemWidth();
                    ShowHelpMarker("Select desired frame generation multiplier (2X up to 6X). Pacing and ceiling uncap apply automatically in DLSS-G.");

                    bool qGuard = config->FGDLSSGQualityGuard.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("Quality Guard (Anti-Flicker)"), &qGuard))
                    {
                        config->FGDLSSGQualityGuard = qGuard;
                    }
                    ShowHelpMarker("Prevents flickering and ghosting in 3X/4X multi-frame modes by filtering incompatible HUD separation tags");

                    int boundaryMode = config->FGDLSSGBoundaryMitigation.value_or_default();
                    if (boundaryMode < 0 || boundaryMode > 2)
                        boundaryMode = 1;
                    const char* boundaryModes[] = {
                        MENU_AUTO("Off (provider rejection)"),
                        MENU_AUTO("Balanced (recommended)"),
                        MENU_AUTO("Aggressive (experimental)")
                    };
                    ImGui::PushItemWidth(175.0f * menuResScale);
                    if (ImGui::BeginCombo(MENU_AUTO("Boundary mitigation (restart)"), boundaryModes[boundaryMode]))
                    {
                        for (int i = 0; i <= 2; ++i)
                        {
                            if (ImGui::Selectable(boundaryModes[i], boundaryMode == i))
                            {
                                config->FGDLSSGBoundaryMitigation = i;
                                state.fgChanged = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::PopItemWidth();
                    ShowHelpMarker(MENU_AUTO("Reduces Ada MFG silhouette bleeding at depth and motion boundaries. "
                                             "Requires a compatible 310.x DLSS-G runtime and applies after restart."));
                    const auto& mfgStatus = MfgUnlock::LastStatus();
                    if (mfgStatus.ModuleFound && boundaryMode != 0)
                    {
                        if (mfgStatus.BoundaryMitigationPatches > 0)
                            ImGui::TextDisabled(MENU_AUTO("Boundary mitigation applied to %u descriptor(s)."),
                                                mfgStatus.BoundaryMitigationPatches);
                        else
                            ImGui::TextDisabled(MENU_AUTO("Boundary mitigation unavailable for this runtime."));
                    }
                }

                if (config->FGOutput != FGOutput::DLSSG)
                {
                    bool dynamicMFG = config->FGDLSSGOverrideForceDMFG.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("Force Dynamic MFG"), &dynamicMFG))
                    {
                        config->FGDLSSGOverrideForceDMFG = dynamicMFG;
                        StreamlineHooks::updateDlssgOptions();
                    }

                    ImGui::SameLine();
                    if (ImGui::SmallButton(MENU_TEXT("Reset##force-dynamic-mfg", u8"\u91CD\u7F6E##force-dynamic-mfg")))
                    {
                        dynamicMFG = false;
                        config->FGDLSSGOverrideForceDMFG = false;
                        StreamlineHooks::updateDlssgOptions();
                    }

                    ImGui::BeginDisabled(!dynamicMFG);
                    float fpsTarget = std::clamp(config->FGDLSSGFramerateTargetDMFG.value_or_default(), 0.0f, 200.0f);
                    if (ImGui::SliderFloat(MENU_AUTO("DMFG FPS Target"), &fpsTarget, 0.0f, 200.0f, "%.0f"))
                    {
                        config->FGDLSSGFramerateTargetDMFG = fpsTarget;
                        StreamlineHooks::updateDlssgOptions();
                    }

                    ShowHelpMarker("An active limit of 0 means auto-detect the display refresh rate");

                    ImGui::EndDisabled();

                    if (ImGui::Button(MENU_AUTO("Reset Target")))
                    {
                        fpsTarget = 0.0f;
                        config->FGDLSSGFramerateTargetDMFG.reset();
                        StreamlineHooks::updateDlssgOptions();
                    }

                    if (!state.dlssgGameDMFGSupported)
                    {
                        ImGui::TextDisabled("%s", MENU_AUTO("Dynamic MFG support is not reported yet; the setting will be applied when DLSS-G reports it."));
                    }
                    else if (dynamicMFG && state.dlssgLastSetMode != sl::DLSSGMode::eDynamic)
                    {
                        ImGui::TextDisabled("%s", MENU_AUTO("Dynamic mode will apply when the game enables DLSS-G."));
                    }
                }
            }
            else
            {
                ImGui::Spacing();
                if (!MfgUnlockerHost::Selected())
                    ImGui::TextDisabled(MENU_AUTO("(! ) Enable Unlock MFG, save settings and restart the game."));
                ImGui::Spacing();
            }

            // 备选方案：OptiFG 替换帧生成收纳进抽屉
            ImGui::Spacing();
            if (ImGui::TreeNode(MENU_AUTO("备选方案：OptiFG 替换帧生成 (FSR FG / XeFG / 外部替换)")))
            {
                ImGui::TextDisabled("%s", MENU_AUTO("当前游戏已原生支持 DLSS-G。若需要使用 FSR 3.1 FG 或 XeFG 强制替换，请在下方配置："));
                renderOptiFgTable();
                ImGui::TreePop();
            }
        }
        else
        {
            // 游戏未检测到原生 DLSS-G，直接展现 OptiFG 方案
            ImGui::Spacing();
            ImGui::SeparatorText(MENU_AUTO("OptiFG 注入式帧生成方案 (Universal FG)"));
            ImGui::TextDisabled("%s", MENU_AUTO("当前游戏未检测到原生 DLSS-G 支持，正在使用 OptiFG 替换插帧引擎："));
            renderOptiFgTable();
        }

        auto fgOutput = reinterpret_cast<IFGFeature_Dx12*>(state.currentFG);
        if (((state.activeFgOutput == FGOutput::FSRFG || state.activeFgOutput == FGOutput::XeFG ||
              state.activeFgOutput == FGOutput::DLSSG) &&
             state.activeFgInput != FGInput::NoFG) &&
            fgOutput)
        {
            ImGui::Checkbox(MENU_AUTO("Show Detected UI"), &state.fgHudlessCompare);
            ShowHelpMarker("Needs HUDless texture to compare with final image.\n"
                           "UI elements and ONLY UI elements should have a pink tint!");

            const auto isUsingUIAny = fgOutput->IsUsingUIAny();

            ImGui::BeginDisabled(!isUsingUIAny);

            if (bool drawUIOverFG = config->FGDrawUIOverFG.value_or_default();
                ImGui::Checkbox(MENU_AUTO("Draw UI over"), &drawUIOverFG))
            {
                config->FGDrawUIOverFG = drawUIOverFG;
            }
            ShowHelpMarker("Draws UI resource over the final image\n"
                           "If no UI visible, enable this!");

            ImGui::EndDisabled();

            ImGui::SameLine(0.0f, 16.0f);

            ImGui::BeginDisabled(!isUsingUIAny || !config->FGDrawUIOverFG.value_or_default());

            if (bool uiPremultipliedAlpha = config->FGUIPremultipliedAlpha.value_or_default();
                ImGui::Checkbox(MENU_AUTO("UI Premult. alpha"), &uiPremultipliedAlpha))
            {
                config->FGUIPremultipliedAlpha = uiPremultipliedAlpha;
            }
            ShowHelpMarker("If UI is too faint, disable this option");

            ImGui::EndDisabled();
        }

        const bool showOutputSpecificFGSettings = state.activeFgInput == FGInput::DLSSG ||
                                                  state.activeFgInput == FGInput::FSRFG ||
                                                  state.activeFgInput == FGInput::FSRFG30;

        const bool showHudCutoff = state.activeFgOutput == FGOutput::FSRFG;

        if (showOutputSpecificFGSettings || showHudCutoff)
        {
            ImGui::Spacing();

            if (auto ch = ScopedCollapsingHeader(MENU_AUTO("Advanced FG Settings")); ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                if (ImGui::TreeNode(MENU_TEXT("Swapchain behavior", u8"\u4EA4\u6362\u94FE\u884C\u4E3A")))
                {
                    bool preserveSwapchain = config->FGPreserveSwapChain.value_or_default();
                    if (ImGui::Checkbox(MENU_TEXT("Preserve swapchain", u8"\u4FDD\u7559\u4EA4\u6362\u94FE"),
                                        &preserveSwapchain))
                        config->FGPreserveSwapChain = preserveSwapchain;

                    bool skipResize = config->FGSkipResizeBuffers.value_or_default();
                    if (ImGui::Checkbox(MENU_TEXT("Skip ResizeBuffers", u8"\u8DF3\u8FC7 ResizeBuffers"), &skipResize))
                        config->FGSkipResizeBuffers = skipResize;

                    bool modifyBufferState = config->FGModifyBufferState.value_or_default();
                    if (ImGui::Checkbox(MENU_TEXT("Modify buffer state", u8"\u4FEE\u6539\u7F13\u51B2\u533A\u72B6\u6001"),
                                        &modifyBufferState))
                        config->FGModifyBufferState = modifyBufferState;

                    bool modifyScIndex = config->FGModifySCIndex.value_or_default();
                    if (ImGui::Checkbox(MENU_TEXT("Modify swapchain index", u8"\u4FEE\u6539\u4EA4\u6362\u94FE\u7D22\u5F15"),
                                        &modifyScIndex))
                        config->FGModifySCIndex = modifyScIndex;

                    ImGui::TextDisabled(MENU_AUTO("Save settings and restart the game after changing these hooks."));
                    ImGui::TreePop();
                }

                if (showOutputSpecificFGSettings)
                {
                    auto fgOutput = reinterpret_cast<IFGFeature_Dx12*>(state.currentFG);
                    if (fgOutput)
                    {
                        ImGui::BeginDisabled(!fgOutput->IsActive());

                        const auto isUsingUIAny = fgOutput->IsUsingUIAny();
                        const auto isUsingHudlessAny = fgOutput->IsUsingHudlessAny();

                        bool disableUI = config->FGDisableUI.value_or_default();
                        ImGui::BeginDisabled(!isUsingUIAny && !disableUI);

                        if (ImGui::Checkbox(MENU_AUTO("Disable UI texture"), &disableUI))
                        {
                            config->FGDisableUI = disableUI;
                            fgOutput->UpdateTarget();
                        }

                        ShowHelpMarker("For when the game sends a UI texture, but you want to disable it");

                        ImGui::EndDisabled();

                        ImGui::SameLine(0.0f, 16.0f);

                        bool disableHudless = config->FGDisableHudless.value_or_default();
                        ImGui::BeginDisabled(!isUsingHudlessAny && !disableHudless);

                        if (ImGui::Checkbox(MENU_AUTO("Disable HUDless"), &disableHudless))
                        {
                            config->FGDisableHudless = disableHudless;
                        }

                        ShowHelpMarker("For when the game sends HUDless, but you want to disable it");

                        ImGui::EndDisabled();

                        bool depthValidNow = config->FGDepthValidNow.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Depth as ValidNow"), &depthValidNow))
                            config->FGDepthValidNow = depthValidNow;

                        ShowHelpMarker("Will use more VRAM, but Uniscaler needs this\n"
                                       "Maybe some other games might need too");

                        ImGui::SameLine(0.0f, 16.0f);

                        bool velocityValidNow = config->FGVelocityValidNow.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Velocity as ValidNow"), &velocityValidNow))
                            config->FGVelocityValidNow = velocityValidNow;

                        ShowHelpMarker("Will use more VRAM, but Uniscaler needs this\n"
                                       "Maybe some other games might need too");

                        bool hudlessValidNow = config->FGHudlessValidNow.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("HUDless as ValidNow"), &hudlessValidNow))
                            config->FGHudlessValidNow = hudlessValidNow;

                        ShowHelpMarker("Will use more VRAM, but some games might need this");

                        ImGui::SameLine(0.0f, 16.0f);

                        bool firstHudless = config->FGOnlyAcceptFirstHudless.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Accept First HUDless"), &firstHudless))
                            config->FGOnlyAcceptFirstHudless = firstHudless;

                        ShowHelpMarker("If source tags more than one HUDless, only use the first one");

                        if (bool skipReset = config->FGSkipReset.value_or_default();
                            ImGui::Checkbox(MENU_AUTO("Skip Reset"), &skipReset))
                        {
                            config->FGSkipReset = skipReset;
                        }

                        ShowHelpMarker("Don't use reset signals from FG Inputs");

                        ImGui::EndDisabled();

                        ImGui::PushItemWidth(80.0f * menuResScale);

                        auto frameAhead = config->FGAllowedFrameAhead.value_or_default();
                        if (ImGui::InputInt(MENU_AUTO("Frame Ahead"), &frameAhead, 1, 1) && frameAhead > 0 && frameAhead < 4)
                        {
                            config->FGAllowedFrameAhead = frameAhead;
                        }

                        ShowHelpMarker("Number of frames the FG is allowed to be ahead of the game\n"
                                       "Might prevent FG on/off switching, but also might cause issues");

                        ImGui::PopItemWidth();

                        ImGui::SameLine(0.0f, 16.0f);

                        const char* ftSources[] = {
                            MENU_TEXT("Input", u8"\u8F93\u5165"),
                            MENU_TEXT("Opti", u8"OptiScaler"),
                            MENU_TEXT("Zero", u8"\u96F6\uFF08\u7531 XeFG \u5904\u7406\u5E27\u65F6\uFF09")
                        };
                        const char* ftSourceInfos[] = {
                            MENU_TEXT("Uses frametimes provided by\nDLSSG or FSR-FG ",
                                      u8"\u4F7F\u7528 DLSSG \u6216 FSR-FG \u63D0\u4F9B\u7684\u5E27\u8017\u65F6\u3002"),
                            MENU_TEXT("Uses frametimes calculated by Opti",
                                      u8"\u4F7F\u7528 OptiScaler \u8BA1\u7B97\u7684\u5E27\u8017\u65F6\u3002"),
                            MENU_TEXT("Let XeFG to handle frametimes",
                                      u8"\u8BA9 XeFG \u5904\u7406\u5E27\u8017\u65F6\u3002")
                        };

                        auto currentSet = (int) config->FTInput.value_or_default();
                        auto currentSourceCount = state.activeFgOutput == FGOutput::XeFG ? 3 : 2;

                        ImGui::PushItemWidth(95.0f * menuResScale);

                        if (ImGui::BeginCombo(MENU_AUTO("FT Input"), ftSources[currentSet]))
                        {
                            for (size_t i = 0; i < currentSourceCount; i++)
                            {

                                if (ImGui::Selectable(ftSources[i], currentSet == i))
                                {
                                    LOG_DEBUG("FTInput has changed {} -> {}", ftSources[currentSet], ftSources[i]);
                                    config->FTInput = (FrameTimeSource) i;
                                }

                                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                    ImGui::SetTooltip("%s", ftSourceInfos[i]);
                            }

                            ImGui::EndCombo();
                        }

                        ImGui::PopItemWidth();

                        ShowHelpMarker("Select source for frametime\n"
                                       "Might help frame pacing and stutter issues");
                    }
                }

                if (showHudCutoff)
                {
                    float fgHudCutoff = config->FGHudCutoff.value_or_default();
                    if (ImGui::SliderFloat(MENU_AUTO("Hud Cutoff"), &fgHudCutoff, 0.00f, 1.0f, "%.2f"))
                        config->FGHudCutoff = fgHudCutoff;

                    ShowHelpMarker("Cutoffs transparency from UI to help with interpolation\n"
                                   "You can use Show Detected UI to see the difference\n0.0 is auto");
                }
            }
        }
    }
}

void MenuCommon::RenderFrameGenerationRuntimeSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& currentFeature = ctx.currentFeature;
    auto& menuResScale = ctx.menuResScale;
    auto& primaryGpu = *ctx.primaryGpu;
    auto fgOutput = state.currentFG;

    const UiTargetMode uiTargetMode = getUiTargetMode();
    const bool outputIsHdr = uiTargetMode != UiTargetMode::SDR;

    // FSR FG controls
    if (state.activeFgOutput == FGOutput::FSRFG && state.activeFgInput != FGInput::NoFG &&
        state.currentFGSwapchain != nullptr)
    {
        if (state.activeFgInput != FGInput::Upscaler ||
            (currentFeature != nullptr && !currentFeature->IsFrozen()) && FfxApiProxy::IsFGReady())
        {
            ImGui::SeparatorText(MENU_AUTO("Frame Generation (FSR FG)"));

            if (_ffxFGIndex < 0)
                _ffxFGIndex = config->FfxFGIndex.value_or_default();

            if (state.ffxFGVersionNames.size() > 0)
            {
                ImGui::PushItemWidth(135.0f * menuResScale);

                auto currentName = StrFmt("FSR %s", state.ffxFGVersionNames[_ffxFGIndex]);
                if (ImGui::BeginCombo(MENU_AUTO("FFX FG"), currentName.c_str()))
                {
                    for (int n = 0; n < state.ffxFGVersionIds.size(); n++)
                    {
                        auto name = StrFmt("FSR %s", state.ffxFGVersionNames[n]);
                        if (ImGui::Selectable(name.c_str(), config->FfxFGIndex.value_or_default() == n))
                            _ffxFGIndex = n;
                    }

                    ImGui::EndCombo();
                }
                ImGui::PopItemWidth();

                ShowHelpMarker("List of FGs reported by FFX SDK");

                ImGui::SameLine(0.0f, 6.0f);

                if (ImGui::Button(MENU_AUTO("Change FG")) && _ffxFGIndex != config->FfxFGIndex.value_or_default())
                {
                    config->FfxFGIndex = _ffxFGIndex;
                    state.fgChanged = true;
                    state.scChanged = true;
                }
            }

            bool fgActive = config->FGEnabled.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Active##2"), &fgActive))
            {
                config->FGEnabled = fgActive;
                LOG_DEBUG("FGEnabled set FGEnabled: {}", fgActive);

                if (config->FGEnabled.value_or_default())
                    state.fgChanged = true;
            }
            ShowHelpMarker("Enable Frame Generation");

            bool fgAsync = config->FGAsync.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Allow Async"), &fgAsync))
            {
                config->FGAsync = fgAsync;

                if (config->FGEnabled.value_or_default())
                {
                    state.fgChanged = true;
                    state.scChanged = true;
                    LOG_DEBUG("Async set FGChanged");
                }
            }
            ShowHelpMarker("Enable Async for better FG performance\nMight cause crashes, especially with HUD Fix!");

            ImGui::SameLine(0.0f, 16.0f);

            bool fgDV = config->FGDebugView.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Debug View##2"), &fgDV))
            {
                config->FGDebugView = fgDV;

                if (config->FGEnabled.value_or_default())
                {
                    state.fgChanged = true;
                    LOG_DEBUG("DebugView set FGChanged");
                }
            }
            ShowHelpMarker("Enable FSR3.1-FG Debug view\n\n"
                           "Top left: Game Motion Vectors\n"
                           "Top middle: GMV Depth\n"
                           "Top right: Optical Flow MV\n"
                           "Middle: Interpolated frame only\n"
                           "Bottom left: Disocclusion mask\n"
                           "Bottom middle: Interpolation source (w/o UI)\n"
                           "Bottom right: HUDless resource");

            ImGui::SameLine(0.0f, 16.0f);

            if (state.currentFG && state.currentFG->Version().major > 3)
            {
                if (bool fgwm = config->FSRFGEnableWatermark.value_or_default();
                    ImGui::Checkbox(MENU_AUTO("Enable Watermark"), &fgwm))
                {
                    LOG_DEBUG("FSRFGEnableWatermark set FGWatermark: {}", fgwm);
                    config->FSRFGEnableWatermark = fgwm;
                }

                ShowHelpMarker("After changing this option, please Save Settings\n"
                               "It will be applied on next launch.");
            }

            ImGui::Spacing();

            if (auto ch = ScopedCollapsingHeader(MENU_AUTO("Extended FSR FG Settings")); ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                ImGui::Checkbox(MENU_AUTO("FG Only Generated"), &state.fgOnlyGenerated);
                ShowHelpMarker("Display only FSR 3.1 Generated frames");

                ImGui::SameLine(0.0f, 16.0f);
                auto debugResetLines = config->FGDebugResetLines.value_or_default();
                if (ImGui::Checkbox(MENU_AUTO("Debug Reset Lines"), &debugResetLines))
                {
                    config->FGDebugResetLines = debugResetLines;
                    LOG_DEBUG("Enabled set FGDebugLines: {}", debugResetLines);
                }
                ShowHelpMarker("Enables drawing of Interpolation skip lines");

                auto debugTearLines = config->FGDebugTearLines.value_or_default();
                if (ImGui::Checkbox(MENU_AUTO("Debug Tear Lines"), &debugTearLines))
                {
                    config->FGDebugTearLines = debugTearLines;
                    LOG_DEBUG("Enabled set FGDebugLines: {}", debugTearLines);
                }
                ShowHelpMarker("Enables drawing of Tear and Interpolation skip lines");

                ImGui::SameLine(0.0f, 16.0f);
                auto debugPacingLines = config->FGDebugPacingLines.value_or_default();
                if (ImGui::Checkbox(MENU_AUTO("Debug Pacing Lines"), &debugPacingLines))
                {
                    config->FGDebugPacingLines = debugPacingLines;
                    LOG_DEBUG("Enabled set FGDebugLines: {}", debugPacingLines);
                }
                ShowHelpMarker("Enables drawing of Pacing lines");

                ImGui::Spacing();
                if (ImGui::TreeNode(MENU_AUTO("FG Rectangle Settings")))
                {
                    ImGui::PushItemWidth(95.0f * menuResScale);
                    int rectLeft = config->FGRectLeft.value_or(0);
                    if (ImGui::InputInt(MENU_AUTO("Rect Left"), &rectLeft))
                        config->FGRectLeft = rectLeft;

                    ImGui::SameLine(0.0f, 16.0f);
                    int rectTop = config->FGRectTop.value_or(0);
                    if (ImGui::InputInt(MENU_AUTO("Rect Top"), &rectTop))
                        config->FGRectTop = rectTop;

                    int rectWidth = config->FGRectWidth.value_or(0);
                    if (ImGui::InputInt(MENU_AUTO("Rect Width"), &rectWidth))
                        config->FGRectWidth = rectWidth;

                    ImGui::SameLine(0.0f, 16.0f);
                    int rectHeight = config->FGRectHeight.value_or(0);
                    if (ImGui::InputInt(MENU_AUTO("Rect Height"), &rectHeight))
                        config->FGRectHeight = rectHeight;

                    ImGui::PopItemWidth();
                    ShowHelpMarker("Frame generation rectangle, adjust for letterboxed content");

                    ImGui::BeginDisabled(!config->FGRectLeft.has_value() && !config->FGRectTop.has_value() &&
                                         !config->FGRectWidth.has_value() && !config->FGRectHeight.has_value());

                    if (ImGui::Button(MENU_AUTO("Reset FG Rect")))
                    {
                        config->FGRectLeft.reset();
                        config->FGRectTop.reset();
                        config->FGRectWidth.reset();
                        config->FGRectHeight.reset();
                    }

                    ShowHelpMarker("Resets Frame generation rectangle");

                    ImGui::EndDisabled();
                    ImGui::TreePop();
                }

                auto fg = state.currentFG;
                if (fg != nullptr && strcmp(fg->Name(), "FSR-FG") == 0 &&
                    FfxApiProxy::VersionDx12_FG() >= feature_version { 3, 1, 3 })
                {
                    ImGui::Spacing();

                    if (ImGui::TreeNode(MENU_AUTO("Frame Pacing Tuning")))
                    {
                        auto fptEnabled = config->FGFramePacingTuning.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Enable Tuning"), &fptEnabled))
                        {
                            config->FGFramePacingTuning = fptEnabled;
                            state.fsrfgFramePaceTuningChanged = true;
                        }

                        ImGui::BeginDisabled(!config->FGFramePacingTuning.value_or_default());

                        ImGui::PushItemWidth(115.0f * menuResScale);
                        auto fptSafetyMargin = config->FGFPTSafetyMarginInMs.value_or_default();
                        if (ImGui::InputFloat(MENU_AUTO("Safety Margins in ms"), &fptSafetyMargin, 0.01f, 0.1f, "%.2f"))
                            config->FGFPTSafetyMarginInMs = fptSafetyMargin;
                        ShowHelpMarker("Safety margins in millisecons\n"
                                       "FSR default value: 0.1ms\n"
                                       "Opti default value: 0.01ms");

                        auto fptVarianceFactor = config->FGFPTVarianceFactor.value_or_default();
                        if (ImGui::SliderFloat(MENU_AUTO("Variance Factor"), &fptVarianceFactor, 0.0f, 1.0f, "%.2f"))
                            config->FGFPTVarianceFactor = fptVarianceFactor;
                        ShowHelpMarker("Variance factor\n"
                                       "FSR default value: 0.1\n"
                                       "Opti default value: 0.3");
                        ImGui::PopItemWidth();

                        auto fpHybridSpin = config->FGFPTAllowHybridSpin.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Enable Hybrid Spin"), &fpHybridSpin))
                            config->FGFPTAllowHybridSpin = fpHybridSpin;
                        ShowHelpMarker("Allows pacing spinlock to sleep, should reduce CPU usage\n"
                                       "Might cause slow ramp up of FPS");

                        ImGui::PushItemWidth(115.0f * menuResScale);
                        auto fptHybridSpinTime = config->FGFPTHybridSpinTime.value_or_default();
                        if (ImGui::SliderInt(MENU_AUTO("Hybrid Spin Time"), &fptHybridSpinTime, 0, 100))
                            config->FGFPTHybridSpinTime = fptHybridSpinTime;
                        ShowHelpMarker("How long to spin if FPTHybridSpin is true. Measured in timer "
                                       "resolution units.\n"
                                       "Not recommended to go below 2. Will result in frequent overshoots");
                        ImGui::PopItemWidth();

                        auto fpWaitForSingleObjectOnFence =
                            config->FGFPTAllowWaitForSingleObjectOnFence.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Enable WaitForSingleObjectOnFence"), &fpWaitForSingleObjectOnFence))
                        {
                            config->FGFPTAllowWaitForSingleObjectOnFence = fpWaitForSingleObjectOnFence;
                        }
                        ShowHelpMarker("Allows WaitForSingleObject instead of spinning for fence value");

                        if (ImGui::Button(MENU_AUTO("Apply Timing Changes")))
                            state.fsrfgFramePaceTuningChanged = true;

                        ImGui::EndDisabled();
                        ImGui::TreePop();
                    }
                }

                ImGui::Spacing();
                ImGui::Spacing();
            }
        }
    }

    // XeFG controls
    if (state.activeFgOutput == FGOutput::XeFG && state.activeFgInput != FGInput::NoFG &&
        state.activeFgInput != FGInput::ForceXeLL && state.currentFGSwapchain != nullptr && XeFGProxy::InitXeFG() &&
        fgOutput)
    {
        ImGui::SeparatorText(MENU_AUTO("Frame Generation (XeFG)"));

        bool ignoreChecks = config->FGXeFGIgnoreInitChecks.value_or_default();

        bool nativeAA = false;
        if (state.activeFgInput == FGInput::Upscaler && currentFeature != nullptr)
            nativeAA = currentFeature->RenderWidth() == currentFeature->DisplayWidth();

        const bool correctMVs = fgOutput->IsLowResMV() || nativeAA ||
                                (State::Instance().gameQuirks & GameQuirk::ForceFGRenderSizeMVs) || ignoreChecks;

        if (!correctMVs || state.realExclusiveFullscreen)
        {
            config->FGEnabled.reset();
            config->FGXeFGDebugView.reset();
        }

        const bool restartNeeded = config->FGXeFGDepthInverted.value_or_default() != fgOutput->IsInvertedDepth() ||
                                   config->FGXeFGJitteredMV.value_or_default() != fgOutput->IsJitteredMVs() ||
                                   config->FGXeFGHighResMV.value_or_default() == fgOutput->IsLowResMV();

        bool cantActivate = false;
        if (restartNeeded)
        {
            ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.8f, 0.f, 1.f)),MENU_AUTO("Restart the game to apply correct XeFG settings!"));
        }
        else
        {
            if (!correctMVs)
                ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.f, 1.f)),MENU_AUTO("Requires disabling dilated motion vectors"));

            if (!ignoreChecks && state.realExclusiveFullscreen)
            {
                cantActivate = true;
                ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.f, 1.f)),MENU_AUTO("Borderless display mode required!"));
            }

            if (!ignoreChecks && outputIsHdr)
            {
                if (state.currentSwapchainDesc.BufferDesc.Format >= DXGI_FORMAT_R32G32B32A32_TYPELESS &&
                    state.currentSwapchainDesc.BufferDesc.Format <= DXGI_FORMAT_R16G16B16A16_SINT)
                {
                    cantActivate = true;
                    ImGui::TextColored(toneMapColor(ImVec4(1.0f, 0.0f, 0.0f, 1.f)),MENU_AUTO("XeFG only supports HDR10"));
                }
            }
        }

        if (!correctMVs || cantActivate || ignoreChecks)
        {
            if (ImGui::Checkbox(MENU_AUTO("Ignore Init Checks"), &ignoreChecks))
                config->FGXeFGIgnoreInitChecks = ignoreChecks;

            ShowHelpMarker("Ignores all prechecks for XeFG\n"
                           "Don't use this option to skip MV size warning for UE games!\n"
                           "It might cause crashes and bad IQ!");
        }

        ImGui::BeginDisabled(!correctMVs || cantActivate);

        bool fgActive = config->FGEnabled.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Active##3"), &fgActive))
        {
            config->FGEnabled = fgActive;
            LOG_DEBUG("Enabled set FGEnabled: {}", fgActive);

            if (config->FGEnabled.value_or_default())
                state.fgChanged = true;
        }

        ShowHelpMarker("Enable Frame Generation");

        auto maxInterpolationCount = fgOutput->GetMaxInterpolationCount();

        if (maxInterpolationCount > 1)
        {
            ImGui::SameLine(0.0f, 16.0f);

            const char* intModes[] = { "2X", "3X", "4X", "5X", "6X" };
            auto currentSet = fgOutput->GetInterpolatedFrameCount() - 1;
            auto currentIntCount = intModes[currentSet];

            ImGui::PushItemWidth(95.0f * menuResScale);

            if (ImGui::BeginCombo(MENU_AUTO("MFG"), currentIntCount))
            {
                for (int i = 0; i < maxInterpolationCount; i++)
                {
                    if (ImGui::Selectable(intModes[i], (currentSet == i)))
                    {
                        LOG_DEBUG("XeFG Interpolation Count set to: {}", i + 1);
                        state.fgChanged = true;
                        config->FGXeFGInterpolationCount = i + 1;
                    }
                }

                ImGui::EndCombo();
            }

            ImGui::PopItemWidth();

            ShowHelpMarker("Set XeFG interpolation count");
        }

        ImGui::SameLine(0.0f, 16.0f);
        ImGui::BeginDisabled(!fgOutput->IsUsingHudlessAny() || XeFGProxy::SetUiCompositionState() == nullptr);
        bool fgCompositeUI = config->FGXeFGUIComposition.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("UI Composition"), &fgCompositeUI))
            config->FGXeFGUIComposition = fgCompositeUI;

        ShowHelpMarker("Disable HUD/UI interpolation\n"
                       "Reverts back to previous XeFG 2 behaviour\n\n"
                       "Fixes artifacting transparent HUD/UI");
        ImGui::EndDisabled();

        bool fgDV = config->FGXeFGDebugView.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Debug View##2"), &fgDV))
        {
            config->FGXeFGDebugView = fgDV;

            if (config->FGXeFGDebugView.value_or_default())
            {
                state.fgChanged = true;
                LOG_DEBUG("DebugView set FGChanged");
            }
        }
        ShowHelpMarker("Enable XeFG Debug view");

        ImGui::EndDisabled();

        ImGui::SameLine(0.0f, 16.0f);
        bool fgBorderless = config->FGXeFGForceBorderless.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Force Borderless"), &fgBorderless))
            config->FGXeFGForceBorderless = fgBorderless;

        ShowHelpMarker("Forces Borderless display mode\n\n"
                       "For best results, set fullscreen \n"
                       "resolution to your display resolution\n"
                       "Might cause some instability issues.\n\n"
                       "NEEDS GAME RESTART TO BE ACTIVE!");

        // Disable this for now
        // ImGui::SameLine(0.0f, 16.0f);
        // ImGui::Checkbox(MENU_AUTO("Only Generated##2"), &state.fgOnlyGenerated);
        // ShowHelpMarker("Display only XeFG generated frames");

        ImGui::Spacing();
        if (auto ch = ScopedCollapsingHeader(MENU_AUTO("Extended XeFG Settings")); ch.IsHeaderOpen())
        {
            ImGui::Spacing();
            if (ImGui::TreeNode(MENU_AUTO("Rectangle Settings")))
            {
                ImGui::PushItemWidth(95.0f * menuResScale);
                int rectLeft = config->FGRectLeft.value_or(0);
                if (ImGui::InputInt(MENU_AUTO("Rect Left##2"), &rectLeft))
                    config->FGRectLeft = rectLeft;

                ImGui::SameLine(0.0f, 16.0f);
                int rectTop = config->FGRectTop.value_or(0);
                if (ImGui::InputInt(MENU_AUTO("Rect Top##2"), &rectTop))
                    config->FGRectTop = rectTop;

                int rectWidth = config->FGRectWidth.value_or(0);
                if (ImGui::InputInt(MENU_AUTO("Rect Width##2"), &rectWidth))
                    config->FGRectWidth = rectWidth;

                ImGui::SameLine(0.0f, 16.0f);
                int rectHeight = config->FGRectHeight.value_or(0);
                if (ImGui::InputInt(MENU_AUTO("Rect Height##2"), &rectHeight))
                    config->FGRectHeight = rectHeight;

                ImGui::PopItemWidth();
                ShowHelpMarker("Frame generation rectangle, adjust for letterboxed content##2");

                ImGui::BeginDisabled(!config->FGRectLeft.has_value() && !config->FGRectTop.has_value() &&
                                     !config->FGRectWidth.has_value() && !config->FGRectHeight.has_value());

                if (ImGui::Button(MENU_AUTO("Reset FG Rect##2")))
                {
                    config->FGRectLeft.reset();
                    config->FGRectTop.reset();
                    config->FGRectWidth.reset();
                    config->FGRectHeight.reset();
                }

                ShowHelpMarker("Resets Frame generation rectangle##2");

                ImGui::EndDisabled();
                ImGui::TreePop();
            }

            ImGui::Spacing();
            ImGui::Spacing();
        }
    }

    // DLSSG controls (OptiFG)
    if (state.activeFgOutput == FGOutput::DLSSG && state.activeFgInput != FGInput::NoFG &&
        state.currentFGSwapchain != nullptr && StreamlineProxy::LoadStreamline() && fgOutput)
    {
        ImGui::SeparatorText(MENU_AUTO("Frame Generation (NVIDIA DLSS-G / OptiFG)"));

        if (state.hdrOutputActive && outputIsHdr)
        {
            if (state.currentSwapchainDesc.BufferDesc.Format >= DXGI_FORMAT_R32G32B32A32_TYPELESS &&
                state.currentSwapchainDesc.BufferDesc.Format <= DXGI_FORMAT_R16G16B16A16_SINT)
            {
                ImGui::TextColored(toneMapColor(ImVec4(1.0f, 0.0f, 0.0f, 1.f)),MENU_AUTO("DLSSG only supports HDR10"));
            }
        }

        const uint32_t archId = static_cast<uint32_t>(primaryGpu.nvidiaArchInfo.architecture_id);
        const bool isAda = (archId >= 0x00000190) || (primaryGpu.name.find("RTX 40") != std::string::npos);
        const bool isAmpere = AmpereMfgLoader::IsAmpereArch(archId) || (primaryGpu.name.find("RTX 30") != std::string::npos);
        const bool isTuring = AmpereMfgLoader::IsTuringArch(archId) || (primaryGpu.name.find("RTX 20") != std::string::npos || primaryGpu.name.find("GTX 16") != std::string::npos);

        if (MfgUnlockerHost::Selected())
        {
            // 此时内置的 Ada / SM86 引擎不工作，只显示显卡名
            ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)), MENU_AUTO("Architecture: NVIDIA GPU (%s)"),
                               primaryGpu.name.c_str());
        }
        else if (isAda)
        {
            ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Architecture: Ada Lovelace (RTX 40) - Native Ada Engine"));
        }
        else if (isAmpere)
        {
            ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Architecture: Ampere (RTX 30) - SM86 MFG Engine"));
        }
        else if (isTuring)
        {
            ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Architecture: Turing (RTX 20) - SM75 MFG Engine"));
        }
        else
        {
            ImGui::TextColored(toneMapColor(ImVec4(0.4f, 0.8f, 1.0f, 1.f)),MENU_AUTO("Architecture: NVIDIA GPU (%s)"), primaryGpu.name.c_str());
        }

        ImGui::Text(MENU_AUTO("Current DLSSG state:"));
        ImGui::SameLine();
        if (auto count = state.dlssgDetectedInterpolationCount; count > 0)
        {
            ImGui::TextColored(toneMapColor(ImVec4(0.f, 1.f, 0.25f, 1.f)),
                               MENU_AUTO("ON %dx (Active)"), count + 1);
        }
        else if (config->FGEnabled.value_or_default())
        {
            ImGui::TextColored(toneMapColor(ImVec4(0.2f, 0.8f, 1.0f, 1.f)),MENU_AUTO("STANDBY (Rendering frames...)"));
        }
        else
        {
            ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.f, 1.f)),MENU_AUTO("OFF"));
        }

        bool fgActive = config->FGEnabled.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Active##DLSSG"), &fgActive))
        {
            config->FGEnabled = fgActive;
            LOG_DEBUG("OptiFG DLSSG set FGEnabled: {}", fgActive);

            if (config->FGEnabled.value_or_default())
                state.fgChanged = true;
        }
        ShowHelpMarker("Enable or disable OptiFG Frame Generation immediately");

        ImGui::SameLine(0.0f, 16.0f);

        const bool mfgAdaVal = MfgUnlockPolicy::IsAdaMfgEnabled(
            config->FGDLSSGAdaMfgUnlock.value_or_default(),
            config->FGDLSSGUnlockAdaMFG.value_or_default(),
            config->FGDLSSGAdaMfgOptIn.value_or_default());
        const bool mfgAmpereVal = config->FGDLSSGAmpereMfgUnlock.value_for_config_or(false);
        bool unlockMfg = isAda ? mfgAdaVal : mfgAmpereVal;
        ImGui::BeginDisabled(MfgUnlockerHost::Selected());
        const bool unlockMfgClicked = ImGui::Checkbox(MENU_AUTO("Unlock MFG##DLSSG"), &unlockMfg);
        ImGui::EndDisabled();
        if (unlockMfgClicked)
        {
            if (unlockMfg)
                config->FGDLSSGMfgUnlocker = false;
            if (isAda)
            {
                config->FGDLSSGAdaMfgUnlock = unlockMfg;
                config->FGDLSSGAdaMfgOptIn = unlockMfg;
                config->FGDLSSGUnlockAdaMFG = unlockMfg;
                config->FGDLSSGAmpereMfgUnlock = false;
            }
            else
            {
                config->FGDLSSGAmpereMfgUnlock = unlockMfg;
                config->FGDLSSGAdaMfgUnlock = false;
                config->FGDLSSGAdaMfgOptIn = false;
                config->FGDLSSGUnlockAdaMFG = false;
                if (unlockMfg)
                    config->ExternalFrameGeneration = true;
            }
            state.fgSettingsChanged = true;
        }
        ShowHelpMarker("Intelligent MFG unlock: enables Multi-Frame Generation (up to 6X on RTX 40, up to 4X on RTX 30/20)");

        const bool activeMfgVal = isAda ? state.activeUnlockAdaMFG : state.activeUnlockAmpereMFG;
        if (activeMfgVal != unlockMfg)
        {
            ImGui::Spacing();
            ImGui::TextColored(toneMapColor(ImVec4(1.0f, 0.2f, 0.2f, 1.0f)),MENU_AUTO("Save Settings and restart the game for MFG unlock to take full effect."));
        }

        auto maxInterpolationCount = fgOutput->GetMaxInterpolationCount();
        if (unlockMfg && maxInterpolationCount < (isAda ? 5 : 3))
            maxInterpolationCount = isAda ? 5 : 3;

        if (unlockMfg || maxInterpolationCount > 1)
        {
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::BeginDisabled(config->FGDLSSGForceDMFG.value_or_default());

            if (isAda)
            {
                const char* intModes[] = { "2X", "3X", "4X", "5X", "6X" };
                int currentSet = (int) fgOutput->GetInterpolatedFrameCount() - 1;
                if (config->FGDLSSGOverrideInterpolationCount.has_value())
                    currentSet = config->FGDLSSGOverrideInterpolationCount.value() - 1;
                else if (config->FGDLSSGInterpolationCount.has_value())
                    currentSet = config->FGDLSSGInterpolationCount.value() - 1;

                if (currentSet < 0 || currentSet >= 5)
                    currentSet = 0;

                ImGui::PushItemWidth(100.0f * menuResScale);
                if (ImGui::BeginCombo(MENU_AUTO("MFG Ratio##DLSSG"), intModes[currentSet]))
                {
                    for (int i = 0; i < maxInterpolationCount && i < 5; i++)
                    {
                        if (ImGui::Selectable(intModes[i], (currentSet == i)))
                        {
                            LOG_DEBUG("DLSSG Interpolation Count set to: {}", i + 1);
                            config->FGDLSSGInterpolationCount = i + 1;
                            config->FGDLSSGOverrideInterpolationCount = i + 1;
                            fgOutput->SetInterpolatedFrameCount(i + 1);
                            state.fgChanged = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopItemWidth();
                ShowHelpMarker("Select desired multi-frame multiplier (2X up to 6X). Forced in OptiFG.");
            }
            else
            {
                const char* intModes[] = { "2X", "3X", "4X" };
                int currentSet = (int) fgOutput->GetInterpolatedFrameCount() - 1;
                if (config->FGDLSSGOverrideInterpolationCount.has_value())
                    currentSet = config->FGDLSSGOverrideInterpolationCount.value() - 1;
                else if (config->FGDLSSGInterpolationCount.has_value())
                    currentSet = config->FGDLSSGInterpolationCount.value() - 1;

                if (currentSet < 0 || currentSet >= 3)
                    currentSet = 0;

                ImGui::PushItemWidth(100.0f * menuResScale);
                if (ImGui::BeginCombo(MENU_AUTO("MFG Ratio##DLSSG"), intModes[currentSet]))
                {
                    for (int i = 0; i < maxInterpolationCount && i < 3; i++)
                    {
                        if (ImGui::Selectable(intModes[i], (currentSet == i)))
                        {
                            LOG_DEBUG("DLSSG Interpolation Count set to: {}", i + 1);
                            config->FGDLSSGInterpolationCount = i + 1;
                            config->FGDLSSGOverrideInterpolationCount = i + 1;
                            fgOutput->SetInterpolatedFrameCount(i + 1);
                            state.fgChanged = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopItemWidth();
                ShowHelpMarker("Select desired multi-frame multiplier for RTX 20/30 (2X up to 4X). Forced in OptiFG.");
            }

            ImGui::EndDisabled();

            bool qGuard = config->FGDLSSGQualityGuard.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Quality Guard (Anti-Flicker)##DLSSG"), &qGuard))
            {
                config->FGDLSSGQualityGuard = qGuard;
            }
            ShowHelpMarker("Prevents flickering and ghosting in 3X/4X/6X multi-frame modes");
        }

        // Keep the controls visible as soon as OptiFG DLSS-G is selected. Capability can be
        // reported one dispatch later, and hiding the checkbox until then makes a saved setting
        // look non-interactive.
        if (state.activeFgOutput == FGOutput::DLSSG)
        {
            bool dynamicMFG = config->FGDLSSGForceDMFG.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Force Dynamic MFG"), &dynamicMFG))
            {
                config->FGDLSSGForceDMFG = dynamicMFG;
                // Re-evaluate the DLSS-G swapchain so the next dispatch sends eDynamic.
                state.fgChanged = true;
                LOG_DEBUG("DLSSG: Force Dynamic MFG {}", dynamicMFG ? "enabled" : "disabled");
            }

            ImGui::SameLine();
            if (ImGui::SmallButton(MENU_TEXT("Reset##force-dynamic-mfg-optifg", u8"\u91CD\u7F6E##force-dynamic-mfg-optifg")))
            {
                dynamicMFG = false;
                config->FGDLSSGForceDMFG = false;
                state.fgChanged = true;
            }

            ImGui::BeginDisabled(!dynamicMFG);
            float fpsTarget = std::clamp(config->FGDLSSGFramerateTargetDMFG.value_or_default(), 0.0f, 200.0f);
            if (ImGui::SliderFloat(MENU_AUTO("DMFG FPS Target"), &fpsTarget, 0.0f, 200.0f, "%.0f"))
                config->FGDLSSGFramerateTargetDMFG = fpsTarget;

            ShowHelpMarker("An active limit of 0 means auto-detect the display refresh rate");

            ImGui::EndDisabled();

            if (ImGui::Button(MENU_AUTO("Reset Target")))
            {
                fpsTarget = 0.0f;
                config->FGDLSSGFramerateTargetDMFG.reset();
                state.fgChanged = true;
            }

            if (!fgOutput->GetDMFGSupport())
            {
                ImGui::TextDisabled("%s", MENU_AUTO("Dynamic MFG support has not been reported by the active provider yet."));
            }
        }

        bool useGamesMarkers = config->FGDLSSGUseGamesReflexMarkers.value_or_default();
        ImGui::BeginDisabled(!ReflexHooks::gameIsSendingMarkers());
        if (ImGui::Checkbox(MENU_AUTO("Use Game's Reflex Markers"), &useGamesMarkers))
        {
            config->FGDLSSGUseGamesReflexMarkers = useGamesMarkers;
            LOG_DEBUG("Changed set FGDLSSGUseGamesReflexMarkers: {}", useGamesMarkers);
        }
        ImGui::EndDisabled();
    }
    else if (state.activeFgOutput == FGOutput::DLSSG && state.activeFgInput != FGInput::NoFG &&
             state.currentFGSwapchain == nullptr)
    {
        ImGui::SeparatorText(MENU_AUTO("Frame Generation (NVIDIA DLSS-G / OptiFG)"));
        ImGui::TextColored(toneMapColor(ImVec4(1.0f, 0.8f, 0.2f, 1.f)),MENU_AUTO("OptiFG swapchain initializing... Resume gameplay to activate."));
    }

    // OptiFG
    if (state.api != API::Vulkan && state.currentFGSwapchain != nullptr && state.activeFgInput == FGInput::Upscaler)
    {
        SeparatorWithHelpMarker("Frame Generation (OptiFG)", "Using upscaler data for FG");

        if (currentFeature != nullptr && !currentFeature->IsFrozen() &&
            ((state.activeFgOutput == FGOutput::FSRFG && FfxApiProxy::IsFGReady()) ||
             (state.activeFgOutput == FGOutput::XeFG && XeFGProxy::Module() != nullptr) ||
             (state.activeFgOutput == FGOutput::DLSSG && StreamlineProxy::Module() != nullptr)))
        {
            if (!Config::Instance()->FGDisableHUDFix.value_or_default() &&
                state.swapchainInteropApi == SwapchainInteropApi::None)
            {
                bool fgHudfix = config->FGHUDFix.value_or_default();

                if (ImGui::Checkbox(MENU_AUTO("HUDFix"), &fgHudfix))
                {
                    config->FGHUDFix = fgHudfix;
                    LOG_DEBUG("Enabled set FGHUDFix: {}", fgHudfix);
                    state.clearCapturedHudlesses = true;
                    state.fgChanged = true;
                }

                ShowHelpMarker("Enable HUD stability fix, might cause crashes!");

                ImGui::BeginDisabled(!config->FGHUDFix.value_or_default());

                ImGui::SameLine(0.0f, 16.0f);
                ImGui::PushItemWidth(95.0f * menuResScale);
                int hudFixLimit = config->FGHUDLimit.value_or_default();
                if (ImGui::InputInt(MENU_AUTO("Limit"), &hudFixLimit))
                {
                    if (hudFixLimit < 1)
                        hudFixLimit = 1;
                    else if (hudFixLimit > 999)
                        hudFixLimit = 999;

                    config->FGHUDLimit = hudFixLimit;
                    LOG_DEBUG("Enabled set FGHUDLimit: {}", hudFixLimit);
                }
                ShowHelpMarker("Delay HUDless capture, high values might cause crash!");

                ImGui::SameLine(0.0f, 16.0f);
                if (ImGui::Button(MENU_AUTO("Res##2")))
                    _showHudlessWindow = !_showHudlessWindow;

                ImGui::EndDisabled();

                auto hudExtended = config->FGHUDFixExtended.value_or_default();
                if (ImGui::Checkbox(MENU_AUTO("Extended"), &hudExtended))
                {
                    LOG_DEBUG("Enabled set FGHUDFixExtended: {}", hudExtended);
                    config->FGHUDFixExtended = hudExtended;
                }
                ShowHelpMarker("Extended format checks for possible HUDless\nMight cause crashes and slowdowns!");
                ImGui::SameLine(0.0f, 16.0f);

                ImGui::BeginDisabled(!config->FGHUDFix.value_or_default());

                auto immediate = config->FGImmediateCapture.value_or_default();
                if (ImGui::Checkbox(MENU_AUTO("Immediate Capture"), &immediate))
                {
                    LOG_DEBUG("Enabled set FGImmediateCapture: {}", immediate);
                    config->FGImmediateCapture = immediate;
                }
                ShowHelpMarker("Enables capturing of resources before shader execution.\nIncrease HUDless "
                               "capture chances, but might cause capturing of unnecessary resources.");

                ImGui::PopItemWidth();

                ImGui::EndDisabled();
            }

            bool depthScale = config->FGEnableDepthScale.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Scale Depth to fix DLSS RR"), &depthScale))
                config->FGEnableDepthScale = depthScale;
            ShowHelpMarker("Fix for DLSS-D wrong depth inputs");

            bool resourceFlip = config->FGResourceFlip.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Flip (Unity)"), &resourceFlip))
                config->FGResourceFlip = resourceFlip;
            ShowHelpMarker("Flip Velocity & Depth resources of Unity games");

            ImGui::SameLine(0.0f, 16.0f);

            bool resourceFlipOffset = config->FGResourceFlipOffset.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Flip Use Offset"), &resourceFlipOffset))
                config->FGResourceFlipOffset = resourceFlipOffset;
            ShowHelpMarker("Use height difference as offset");

            bool alwaysCaptureSwapchain = config->FGAlwaysCaptureFSRFGSwapchain.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Always capture FSR-FG swapchain", u8"\u59CB\u7EC8\u6355\u83B7\u0020FSR-FG\u4EA4\u6362\u94FE"),
                                &alwaysCaptureSwapchain))
                config->FGAlwaysCaptureFSRFGSwapchain = alwaysCaptureSwapchain;
            ShowHelpMarker("Always capture and swap the FSR-FG swapchain with the selected output. This can fix a double-Present path, but may reduce compatibility.");

            ImGui::Spacing();

            if (auto ch = ScopedCollapsingHeader(MENU_AUTO("Advanced OptiFG Settings")); ch.IsHeaderOpen())
            {
                ScopedIndent indent {};

                if (!Config::Instance()->FGDisableHUDFix.value_or_default() &&
                    state.swapchainInteropApi == SwapchainInteropApi::None)
                {
                    ImGui::Spacing();

                    auto rb = config->FGResourceBlocking.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("Resource Blocking"), &rb))
                    {
                        config->FGResourceBlocking = rb;
                        LOG_DEBUG("Enabled set FGResourceBlocking: {}", rb);
                    }
                    ShowHelpMarker("Block rarely used resources from using as HUDless \n"
                                   "to prevent flickers and other issues\n\n"
                                   "HUDfix enable/disable will reset the block list!");

                    ImGui::SameLine(0.0f, 16.0f);

                    auto rrc = config->FGRelaxedResolutionCheck.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("Relaxed Resource Check"), &rrc))
                    {
                        config->FGRelaxedResolutionCheck = rrc;
                        LOG_DEBUG("Enabled set FGRelaxedResolutionCheck: {}", rrc);
                    }
                    ShowHelpMarker("Relax resolution checks for HUDless by 32 pixels \n"
                                   "Helps games which use black borders for some \n"
                                   "resolutions and screen ratios (e.g. Witcher 3)");

                    ImGui::BeginDisabled(state.fgResetCapturedResources);
                    ImGui::PushItemWidth(95.0f * menuResScale);
                    if (ImGui::Checkbox(MENU_AUTO("FG Create List"), &state.fgCaptureResources))
                    {
                        if (!state.fgCaptureResources)
                            config->FGHUDLimit = 1;
                        else
                            state.fgOnlyUseCapturedResources = false;
                    }

                    ImGui::SameLine(0.0f, 16.0f);
                    if (ImGui::Checkbox(MENU_AUTO("FG Use List"), &state.fgOnlyUseCapturedResources))
                    {
                        if (state.fgCaptureResources)
                        {
                            state.fgCaptureResources = false;
                            config->FGHUDLimit = 1;
                        }
                    }

                    ImGui::SameLine(0.0f, 8.0f);
                    ImGui::Text(MENU_AUTO("(%d)"), state.fgCapturedResourceCount);

                    ImGui::PopItemWidth();

                    ImGui::SameLine(0.0f, 16.0f);

                    if (ImGui::Button(MENU_AUTO("Reset List")))
                    {
                        LOG_DEBUG("Resetting captured resource list");

                        state.fgResetCapturedResources = true;
                        state.fgOnlyUseCapturedResources = false;
                    }

                    ImGui::EndDisabled();

                    ImGui::Spacing();
                    ImGui::Spacing();
                    if (ImGui::TreeNode(MENU_AUTO("Tracking Settings")))
                    {
                        auto ath = config->FGAlwaysTrackHeaps.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Always Track Heaps"), &ath))
                        {
                            config->FGAlwaysTrackHeaps = ath;
                            LOG_DEBUG("Enabled set FGAlwaysTrackHeaps: {}", ath);
                        }
                        ShowHelpMarker("Always track resources, might cause performance issues\n, but also might "
                                       "fix HUDFix related crashes!");

                        auto disableRTV = config->FGHudfixDisableRTV.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable RTV Tracking"), &disableRTV))
                            config->FGHudfixDisableRTV = disableRTV;
                        ShowHelpMarker("Disable tracking of CreateRenderTargetView\n"
                                       "This might help filtering of wrong HUDless resources");

                        ImGui::SameLine(0.0f, 16.0f);

                        auto disableSRV = config->FGHudfixDisableSRV.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable SRV Tracking"), &disableSRV))
                            config->FGHudfixDisableSRV = disableSRV;
                        ShowHelpMarker("Disable tracking of CreateShaderResourceView\n"
                                       "This might help filtering of wrong HUDless resources");

                        auto disableUAV = config->FGHudfixDisableUAV.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable UAV Tracking"), &disableUAV))
                            config->FGHudfixDisableUAV = disableUAV;
                        ShowHelpMarker("Disable tracking of CreateUnorderedAccessView\n"
                                       "This might help filtering of wrong HUDless resources");

                        ImGui::SameLine(0.0f, 16.0f);

                        auto disableOM = config->FGHudfixDisableOM.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable OM Tracking"), &disableOM))
                            config->FGHudfixDisableOM = disableOM;
                        ShowHelpMarker("Disable tracking of OMSetRenderTargets\n"
                                       "This might help filtering of wrong HUDless resources");

                        auto disableSCR = config->FGHudfixDisableSCR.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable SCR Tracking"), &disableSCR))
                            config->FGHudfixDisableSCR = disableSCR;
                        ShowHelpMarker("Disable tracking of SetComputeRootDescriptorTable\n"
                                       "This might help filtering of wrong HUDless resources");

                        ImGui::SameLine(0.0f, 16.0f);

                        auto disableSGR = config->FGHudfixDisableSGR.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable SGR Tracking"), &disableSGR))
                            config->FGHudfixDisableSGR = disableSGR;
                        ShowHelpMarker("Disable tracking of SetGraphicsRootDescriptorTable\n"
                                       "This might help filtering of wrong HUDless resources");

                        ImGui::Spacing();

                        auto disableDI = config->FGHudfixDisableDI.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable DI Tracking"), &disableDI))
                            config->FGHudfixDisableDI = disableDI;
                        ShowHelpMarker("Disable tracking of DrawInstanced\n"
                                       "This might help filtering of wrong HUDless resources");

                        ImGui::SameLine(0.0f, 16.0f);

                        auto disableDII = config->FGHudfixDisableDII.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable DII Tracking"), &disableDII))
                            config->FGHudfixDisableDII = disableDII;
                        ShowHelpMarker("Disable tracking of DrawIndexedInstanced\n"
                                       "This might help filtering of wrong HUDless resources");

                        auto disableDispatch = config->FGHudfixDisableDispatch.value_or_default();
                        if (ImGui::Checkbox(MENU_AUTO("Disable Dispatch Tracking"), &disableDispatch))
                            config->FGHudfixDisableDispatch = disableDispatch;
                        ShowHelpMarker("Disable tracking of Dispatch\n"
                                       "This might help filtering of wrong HUDless resources");

                        ImGui::TreePop();
                    }
                }

                ImGui::Spacing();
                if (ImGui::TreeNode(MENU_AUTO("Resource Settings")))
                {
                    bool makeMVCopies = config->FGMakeMVCopy.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("FG Make MV Copies"), &makeMVCopies))
                        config->FGMakeMVCopy = makeMVCopies;
                    ShowHelpMarker("Make a copy of motion vectors to use with OptiFG\n"
                                   "For preventing corruptions that might happen");

                    bool makeDepthCopies = config->FGMakeDepthCopy.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("FG Make Depth Copies"), &makeDepthCopies))
                        config->FGMakeDepthCopy = makeDepthCopies;
                    ShowHelpMarker("Make a copy of depth to use with OptiFG\n"
                                   "For preventing corruptions that might happen");

                    ImGui::PushItemWidth(115.0f * menuResScale);
                    float depthScaleMax = config->FGDepthScaleMax.value_or_default();
                    if (ImGui::InputFloat(MENU_AUTO("FG Scale Depth Max"), &depthScaleMax, 10.0f, 100.0f, "%.1f"))
                        config->FGDepthScaleMax = depthScaleMax;
                    ShowHelpMarker("Depth values will be divided to this value");
                    ImGui::PopItemWidth();

                    ImGui::TreePop();
                }

                ImGui::Spacing();
                if (ImGui::TreeNode(MENU_AUTO("Syncing Settings")))
                {
                    bool useMutexForPresent = config->FGUseMutexForSwapchain.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("FG Use Mutex for Present"), &useMutexForPresent))
                        config->FGUseMutexForSwapchain = useMutexForPresent;
                    ShowHelpMarker("Use mutex to prevent desync of FG and crashes\n"
                                   "Disabling might improve the perf but decrease stability");

                    ImGui::TreePop();
                }

                ImGui::Spacing();
                ImGui::Spacing();
            }
        }
        else if (currentFeature == nullptr || currentFeature->IsFrozen())
        {
            ImGui::Text(MENU_AUTO("Upscaler is not active")); // Probably never will be visible
        }
        else if (state.activeFgOutput == FGOutput::FSRFG && !FfxApiProxy::IsFGReady())
        {
            ImGui::TextColored(toneMapColor({ 1.0f, 0.0f, 0.0f, 1.0f }),MENU_AUTO("amd_fidelityfx_dx12.dll is missing!")); // Probably never will be visible
        }
        else if (state.activeFgOutput == FGOutput::XeFG && XeFGProxy::Module() == nullptr)
        {
            ImGui::TextColored(toneMapColor({ 1.0f, 0.0f, 0.0f, 1.0f }),MENU_AUTO("libxess_fg.dll is missing!")); // Probably never will be visible
        }
    }

    // FSR-FG Inputs
    if (state.currentFGSwapchain != nullptr &&
        (state.activeFgInput == FGInput::FSRFG || state.activeFgInput == FGInput::FSRFG30))
    {
        SeparatorWithHelpMarker("Frame Generation (FSR-FG Inputs)", "Select FSR-FG in-game");

        auto fgOutput = reinterpret_cast<IFGFeature_Dx12*>(state.currentFG);
        if (fgOutput != nullptr)
        {
            ImGui::Text(MENU_AUTO("Current FSR-FG state:"));
            ImGui::SameLine();
            if (state.fsrfgInputActive)
            {
                if (fgOutput->IsActive())
                    ImGui::TextColored(toneMapColor(ImVec4(0.f, 1.f, 0.25f, 1.f)),MENU_AUTO("ON"));
                else
                    ImGui::TextColored(toneMapColor(ImVec4(1.0f, 0.647f, 0.0f, 1.f)),MENU_AUTO("ACTIVATE FG"));
            }
            else
            {
                ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.f, 1.f)),MENU_AUTO("OFF"));
                ImGui::Text(MENU_AUTO("Please select FSR Frame Generation in the game options\n"
                            "You might need to select FSR first"));
            }
        }

        bool skipConfig = config->FSRFGSkipConfigForHudless.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Skip Config for HUDless"), &skipConfig))
            config->FSRFGSkipConfigForHudless = skipConfig;

        ShowHelpMarker("Do not use HUDless set at ffxConfig");

        ImGui::SameLine(0.0f, 6.0f);

        bool skipDispatch = config->FSRFGSkipDispatchForHudless.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Skip Dispatch for HUDless"), &skipDispatch))
            config->FSRFGSkipDispatchForHudless = skipDispatch;

        ShowHelpMarker("Do not use HUDless set at ffxDispatch");
    }

    // Streamline FG Inputs
    if (state.currentFGSwapchain != nullptr && state.activeFgInput == FGInput::DLSSG)
    {
        SeparatorWithHelpMarker("Frame Generation (Streamline FG Inputs)", "Select DLSS-FG in-game");

        auto fgOutput = reinterpret_cast<IFGFeature_Dx12*>(state.currentFG);

        if (!ReflexHooks::isReflexHooked())
        {
            ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.f, 1.f)),MENU_AUTO("Reflex not hooked"));
            ImGui::Text(MENU_AUTO("If you are using an AMD/Intel GPU, then make sure you have fakenvapi"));
        }
        else if (fgOutput != nullptr)
        {
            ImGui::Text(MENU_AUTO("Current Streamline FG state:"));
            ImGui::SameLine();
            if (fgOutput->IsActive())
            {
                ImGui::TextColored(toneMapColor(ImVec4(0.f, 1.f, 0.25f, 1.f)),MENU_AUTO("ON"));
            }
            else
            {
                ImGui::TextColored(toneMapColor(ImVec4(1.0f, 0.647f, 0.0f, 1.f)),MENU_AUTO("ACTIVATE FG"));
            }
        }
    }
}

void MenuCommon::RenderFsrCommonSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& currentFeature = ctx.currentFeature;

    if (currentFeature != nullptr && !currentFeature->IsFrozen())
    {
        // FSR Common -----------------
        if (currentFeature != nullptr && !currentFeature->IsFrozen() &&
            (state.activeFgOutput == FGOutput::FSRFG || IsFsr(currentBackend)))
        {
            SeparatorWithHelpMarker("FSR Common Settings", "Affects both FSR-FG & Upscalers");

            bool useFsrVales = config->FsrUseFsrInputValues.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Use FSR Input Values"), &useFsrVales))
                config->FsrUseFsrInputValues = useFsrVales;

            ImGui::Spacing();
            if (auto ch = ScopedCollapsingHeader("FoV & Camera Values"); ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                bool useVFov = config->FsrVerticalFov.has_value() || !config->FsrHorizontalFov.has_value();

                float vfov = config->FsrVerticalFov.value_or_default();
                float hfov = config->FsrHorizontalFov.value_or(90.0f);

                if (useVFov && !config->FsrVerticalFov.has_value())
                    config->FsrVerticalFov = vfov;
                else if (!useVFov && !config->FsrHorizontalFov.has_value())
                    config->FsrHorizontalFov = hfov;

                if (ImGui::RadioButton(MENU_AUTO("Use Vert. Fov"), useVFov))
                {
                    config->FsrHorizontalFov.reset();
                    config->FsrVerticalFov = vfov;
                    useVFov = true;
                }

                ImGui::SameLine(0.0f, 6.0f);

                if (ImGui::RadioButton(MENU_AUTO("Use Horz. Fov"), !useVFov))
                {
                    config->FsrVerticalFov.reset();
                    config->FsrHorizontalFov = hfov;
                    useVFov = false;
                }

                if (useVFov)
                {
                    if (ImGui::SliderFloat(MENU_AUTO("Vert. FOV"), &vfov, 0.0f, 180.0f, "%.1f"))
                        config->FsrVerticalFov = vfov;

                    ShowHelpMarker("Might help achieve better image quality");
                }
                else
                {
                    if (ImGui::SliderFloat(MENU_AUTO("Horz. FOV"), &hfov, 0.0f, 180.0f, "%.1f"))
                        config->FsrHorizontalFov = hfov;

                    ShowHelpMarker("Might help achieve better image quality");
                }

                float cameraNear;
                float cameraFar;

                cameraNear = config->FsrCameraNear.value_or_default();
                cameraFar = config->FsrCameraFar.value_or_default();

                if (ImGui::SliderFloat(MENU_AUTO("Camera Near"), &cameraNear, 0.1f, 500000.0f, "%.1f"))
                    config->FsrCameraNear = cameraNear;
                ShowHelpMarker("Might help achieve better image quality\n"
                               "And potentially less ghosting");

                if (ImGui::SliderFloat(MENU_AUTO("Camera Far"), &cameraFar, 0.1f, 500000.0f, "%.1f"))
                    config->FsrCameraFar = cameraFar;
                ShowHelpMarker("Might help achieve better image quality\n"
                               "And potentially less ghosting");

                if (ImGui::Button(MENU_AUTO("Reset Camera Values")))
                {
                    config->FsrVerticalFov.reset();
                    config->FsrHorizontalFov.reset();
                    config->FsrCameraNear.reset();
                    config->FsrCameraFar.reset();
                }

                ImGui::SameLine(0.0f, 6.0f);
                ImGui::Text(MENU_AUTO("Near: %.1f Far: %.1f"),
                            state.lastFsrCameraNear < 500000.0f ? state.lastFsrCameraNear : 500000.0f,
                            state.lastFsrCameraFar < 500000.0f ? state.lastFsrCameraFar : 500000.0f);

                ImGui::Spacing();
                ImGui::Spacing();
            }
        }
    }
}

void MenuCommon::RenderFramerateSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& menuResScale = ctx.menuResScale;

    // Framerate ---------------------
    if (state.reflexLimitsFps || config->OverlayMenu.value_or_default())
    {
        SeparatorWithHelpMarker(
            "Framerate", "Uses Reflex when possible\nOn AMD/Intel cards, you can use Fakenvapi to substitute Reflex");

        static std::string currentMethod {};
        LowLatencyMode fakenvapiMode = {};
        if (state.reflexLimitsFps)
        {
            fakenvapiMode = fakenvapi::getCurrentMode();

            if (fakenvapiMode == LowLatencyMode::AntiLag2)
                currentMethod = "FSR Anti-Lag 2.0";
            else if (fakenvapiMode == LowLatencyMode::LatencyFlex)
                currentMethod = "LatencyFlex";
            else if (fakenvapiMode == LowLatencyMode::XeLL)
                currentMethod = "XeLL";
            else if (fakenvapiMode == LowLatencyMode::AntiLagVk)
                currentMethod = "Vulkan AntiLag";
            else if (fakenvapiMode == LowLatencyMode::None)
            {
                if (fakenvapi::isUsingAsMainNvapi())
                    currentMethod = "None";
                else
                    currentMethod = "Reflex";
            }

            if (state.rtssReflexInjection && fakenvapiMode == LowLatencyMode::AntiLag2 &&
                config->FGOutput.value_or_default() == FGOutput::FSRFG)
                ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.8f, 0.f, 1.f)),
                                   "Using RTSS Reflex injection with FSR Anti-Lag 2.0 and FSR FG "
                                   "might cause issues");
        }
        else
        {
            if (XellHooks::canLimit())
                currentMethod = MENU_AUTO("Game's XeLL");
            else
                currentMethod = MENU_AUTO("Fallback");
        }

        if (state.rtssReflexInjection)
            currentMethod.append(" (RTSS)");

        const bool fakenvapiInactive = (fakenvapi::isUsingAsMainNvapi() || fakenvapiMode == LowLatencyMode::XeLL) &&
                                       !fakenvapi::isLowLatencyActive() && state.reflexLimitsFps;

        if (fakenvapiInactive)
            currentMethod.append(MENU_AUTO(" (inactive)"));

        ImGui::Text(MENU_AUTO("Current method: %s"), currentMethod.c_str());

        if (fakenvapiMode == LowLatencyMode::AntiLag2)
            ShowHelpMarker("FSR Anti-Lag 2.0 is the new name for AntiLag 2\nDon't ask me why");

        if (state.reflexShowWarning)
        {
            ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.f, 1.f)),
                               "Using Reflex's limit with FSR FG has performance overhead");

            ImGui::Spacing();
        }

        // set initial value
        if (std::isinf(_limitFps))
            _limitFps = config->FramerateLimit.value_or_default();

        ImGui::SliderFloat(MENU_AUTO("FPS Limit"), &_limitFps, 0, 200, "%.0f");

        if (ImGui::Button(MENU_AUTO("Apply Limit")))
        {
            config->FramerateLimit = _limitFps;
        }

        ImGui::SameLine(0.0f, 16.0f);

        if (ImGui::Button(MENU_AUTO("Reset Limit")))
        {
            _limitFps = 0.0f;
            config->FramerateLimit = _limitFps;
        }

        ImGui::Spacing();
        if (auto ch = ScopedCollapsingHeader("VRR Frame Cap Calculator"); ch.IsHeaderOpen())
        {
            ScopedIndent indent {};
            ImGui::Spacing();

            ImGui::PushItemWidth(105.0f * menuResScale);
            ImGui::InputInt(MENU_AUTO("Refresh Rate"), &refreshRate, 1, 1, ImGuiInputTextFlags_None);
            ImGui::PopItemWidth();

            float refreshRateF = static_cast<float>(refreshRate);
            // it's fine to use with real reflex, we only care about antilag
            auto fpsLimitTech = fakenvapi::getCurrentMode();
            constexpr float margin = 0.3f; // in ms
            float frameCap = std::round(10000.f / (1000.f / refreshRateF + margin)) / 10.f;

            if (fpsLimitTech == LowLatencyMode::AntiLag2 || fpsLimitTech == LowLatencyMode::AntiLagVk)
                frameCap = std::round(frameCap);

            ImGui::Text(MENU_AUTO("Calculated Cap: %.1f"), frameCap);

            ImGui::SameLine(0.0f, 16.0f);

            if (ImGui::Button(MENU_AUTO("Set as FPS Limit")))
            {
                _limitFps = frameCap;
                config->FramerateLimit = _limitFps;
            }
        }
    }
}

void MenuCommon::RenderFakenvapiSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;

    // FAKENVAPI ---------------------------
    ImGui::SeparatorText(MENU_AUTO("fakenvapi"));

    // Using state.reflexLimitsFps as a detection for Reflex being used on Nvidia
    bool showLatencyFlex =
        fakenvapi::isUsingAsMainNvapi() || (state.activeFgOutput == FGOutput::XeFG && state.reflexLimitsFps);

    if (showLatencyFlex)
    {
        ImGui::BeginDisabled(state.activeFgOutput == FGOutput::XeFG || state.activeFgInput == FGInput::ForceXeLL);
        if (bool forceLFX = config->FN_ForceLatencyFlex.value_or_default();
            ImGui::Checkbox(MENU_AUTO("Force LatencyFlex"), &forceLFX))
        {
            config->FN_ForceLatencyFlex = forceLFX;
        }
        ShowHelpMarker("By default, FSR Anti-Lag 2.0/XeLL is used when available.\n"
                       "This setting lets you force LatencyFlex instead");
        ImGui::EndDisabled();

        // Keep Force XeLL on the same line if LatencyFlex is visible
        ImGui::SameLine(0.0f, 16.0f);
    }

    // Force XeLL is always visible
    bool forceXell = config->ForceXeLL.value_or_default();
    static bool activeForceXeLL = forceXell;

    if (ImGui::Checkbox(MENU_AUTO("Force XeLL"), &forceXell))
    {
        config->ForceXeLL = forceXell;
    }
    ShowHelpMarker("Allows XeLL to work without FG on non-Intel cards.\n\nDisables FG "
                   "options\n\nRequires a restart");

    if (activeForceXeLL != forceXell)
    {
        ImGui::Spacing();
        ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.0f, 1.f)), "Save INI and restart to apply the changes");
        ImGui::Spacing();
    }

    if (showLatencyFlex)
    {
        // clang-format off
        static const std::vector<MenuOption<LFXMode>> lfx_modes = {
            { LFXMode::Conservative, "Conservative",
                "The safest, but might not reduce latency well" },
            { LFXMode::Aggressive, "Aggressive",
                "Improves latency, but in some cases will lower FPS more than expected" },
            { LFXMode::ReflexIDs, "Reflex ID",
                "Best when can be used, some games are not compatible (e.g. Cyberpunk)\n"
                "and will fallback to Aggressive" }
        };

        bool usingLFX = fakenvapi::getCurrentMode() == LowLatencyMode::LatencyFlex;

        ImGui::BeginDisabled(!usingLFX);
        PopulateCombo("LatencyFlex mode", config->FN_LatencyFlexMode, lfx_modes);
        ImGui::EndDisabled();

        static std::vector<MenuOption<ForceReflex>> reflex_modes = { { ForceReflex::InGame, "Follow in-game" },
                                                                { ForceReflex::ForceDisable, "Force Disable" },
                                                                { ForceReflex::ForceEnable, "Force Enable" } };

        PopulateCombo("Force Reflex", config->FN_ForceReflex, reflex_modes);
        // clang-format on
    }
}

template <typename T> std::string GetMenuOptionLabel(const std::vector<MenuOption<T>>& options, T targetValue)
{
    auto it = std::find_if(options.begin(), options.end(),
                           [targetValue](const MenuOption<T>& option) { return option.value == targetValue; });

    if (it != options.end())
    {
        return MENU_AUTO(it->label.c_str());
    }

    return MENU_AUTO("Unknown");
}

void MenuCommon::RenderLowLatencySettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;

    // Low Latency ---------------------------
    ImGui::SeparatorText(MENU_AUTO("Low Latency"));

    static std::vector<MenuOption<LowLatencyInput>> lowLatencyInput = {
        { LowLatencyInput::None, "None (Off)" },    { LowLatencyInput::Auto, "Auto" },
        { LowLatencyInput::AntiLag2, "AntiLag 2" }, { LowLatencyInput::Reflex, "Reflex" },
        { LowLatencyInput::XeLL, "XeLL" },          { LowLatencyInput::UeLowLatency, "UeLowLatency" },
    };

    static std::vector<MenuOption<LowLatencyMode>> lowLatencyOutput = {
        { LowLatencyMode::None, "None (Off)" },
        { LowLatencyMode::Auto, "Auto" },
        { LowLatencyMode::LatencyFlex, "LatencyFlex" },
        { LowLatencyMode::AntiLag2, "AntiLag 2" },
        { LowLatencyMode::XeLL, "XeLL" },
        { LowLatencyMode::AntiLagVk, "AntiLag Vk" },
        { LowLatencyMode::Reflex, "Reflex" },
    };

    LowLatencyInput activeInput {};
    LowLatencyMode activeOutput {};

    if (ImGui::BeginTable("lowLatencyActive", 2, ImGuiTableFlags_SizingStretchSame))
    {
        InputCommon::get_currently_active(activeInput, activeOutput);

        ImGui::TableNextColumn();

        ImGui::Text(MENU_AUTO("Active input: %s"), GetMenuOptionLabel(lowLatencyInput, activeInput).c_str());

        ImGui::TableNextColumn();

        ImGui::Text(MENU_AUTO("Active output: %s"), GetMenuOptionLabel(lowLatencyOutput, activeOutput).c_str());

        ImGui::EndTable();
    }

    if (ImGui::BeginTable("lowLatencySelection", 2, ImGuiTableFlags_SizingStretchSame))
    {
        ImGui::TableNextColumn();

        auto avalibleInputs = InputCommon::get_avaliable_inputs();

        lowLatencyInput[(uint32_t) LowLatencyInput::AntiLag2].set_disabled(!avalibleInputs[LowLatencyInput::AntiLag2]);
        lowLatencyInput[(uint32_t) LowLatencyInput::Reflex].set_disabled(!avalibleInputs[LowLatencyInput::Reflex]);
        lowLatencyInput[(uint32_t) LowLatencyInput::XeLL].set_disabled(!avalibleInputs[LowLatencyInput::XeLL]);
        lowLatencyInput[(uint32_t) LowLatencyInput::UeLowLatency].set_disabled(
            !avalibleInputs[LowLatencyInput::UeLowLatency]);

        // need to have a value before combo
        if (!config->LowLatencyInput.has_value())
            config->LowLatencyInput = config->LowLatencyInput.value_or_default();

        PopulateCombo("Input", config->LowLatencyInput, lowLatencyInput);

        ImGui::TableNextColumn();

        lowLatencyOutput[(uint32_t) LowLatencyMode::AntiLagVk].set_disabled(true, "No support");
        lowLatencyOutput[(uint32_t) LowLatencyMode::Reflex].set_disabled(true, "No support");

        // need to have a value before combo
        if (!config->LowLatencyOutput.has_value())
            config->LowLatencyOutput = config->LowLatencyOutput.value_or_default();

        PopulateCombo("Output", config->LowLatencyOutput, lowLatencyOutput);

        ImGui::EndTable();
    }

    if (activeOutput == LowLatencyMode::LatencyFlex)
    {
        static const std::vector<MenuOption<LFXMode>> lfx_modes = {
            { LFXMode::Conservative, "Conservative", "The safest, but might not reduce latency well" },
            { LFXMode::Aggressive, "Aggressive",
              "Improves latency, but in some cases will lower FPS more than expected" },
            { LFXMode::ReflexIDs, "Reflex ID",
              "Best when can be used, some games are not compatible (e.g. Cyberpunk)\n"
              "and will fallback to Aggressive" }
        };

        PopulateCombo("LatencyFlex mode", config->FN_LatencyFlexMode, lfx_modes);
    }

    static std::vector<MenuOption<ForceReflex>> lowlatency_states = { { ForceReflex::InGame, "Follow in-game" },
                                                                      { ForceReflex::ForceDisable, "Force Disable" },
                                                                      { ForceReflex::ForceEnable, "Force Enable" } };

    ImGui::SetNextItemWidth(150.0f * ctx.menuResScale);
    PopulateCombo("Force State", config->FN_ForceReflex, lowlatency_states);
}

void MenuCommon::RenderActiveImageSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& currentFeature = ctx.currentFeature;
    auto& menuResScale = ctx.menuResScale;

    bool rcasEnabled = false;

    if (currentFeature != nullptr && !currentFeature->IsFrozen())
    {
        // SHARPNESS -----------------------------
        ImGui::SeparatorText(MENU_AUTO("Sharpness"));

        if (bool overrideSharpness = config->OverrideSharpness.value_or_default();
            ImGui::Checkbox(MENU_AUTO("Override"), &overrideSharpness))
        {
            config->OverrideSharpness = overrideSharpness;

            if (currentBackend == Upscaler::DLSS && currentFeature->Version().major < 3)
            {
                state.newBackend = currentBackend;
                MARK_ALL_BACKENDS_CHANGED();
            }
        }
        ShowHelpMarker("Ignores the value sent by the game\n"
                       "and uses the value set below");

        ImGui::SameLine(0.0f, 16.0f * menuResScale);

        float featuresCurrentSharpness = currentFeature->Sharpness();
        if (featuresCurrentSharpness > 0.0f)
            ImGui::TextDisabled(MENU_AUTO("(Current sharpness: %.3f)"), featuresCurrentSharpness);
        else
            ImGui::TextDisabled(MENU_AUTO("(Current sharpness: disabled)"));

        ImGui::BeginDisabled(!config->OverrideSharpness.value_or_default());

        float sharpness = config->Sharpness.value_or_default();

        if (ImGui::SliderFloat(MENU_AUTO("Sharpness"), &sharpness, 0.0f, 1.0f))
            config->Sharpness = sharpness;

        ImGui::EndDisabled();

        // RCAS
        // if (state.api == DX12 || state.api == DX11)
        {
            // xess or dlss version >= 2.5.1
            constexpr feature_version requiredDlssVersion = { 2, 5, 1 };
            rcasEnabled = (currentBackend == Upscaler::XeSS ||
                           (currentBackend == Upscaler::DLSS && currentFeature->Version() >= requiredDlssVersion));

            ImGui::Spacing();
            ImGui::Spacing();

            if (bool rcas = config->RcasEnabled.value_or(rcasEnabled); ImGui::Checkbox(MENU_AUTO("Enable RCAS/DA"), &rcas))
                config->RcasEnabled = rcas;

            ShowHelpMarker("Enable OptiScaler's sharpening filter\n"
                           "By default uses a sharpening value provided by the game\n"
                           "Select 'Override' under 'Sharpness' and adjust the slider\n"
                           "to change it\n\n"
                           "Some upscalers have their own sharpness filter, so this\n"
                           "option is not always needed");

            ImGui::BeginDisabled(!config->RcasEnabled.value_or(rcasEnabled));

            auto sharpnessShader = (int32_t) Config::Instance()->SharpnessShader.value_or_default();

            if (ImGui::RadioButton(MENU_AUTO("RCAS"), &sharpnessShader, (int32_t) SharpenShader::RCAS))
            {
                Config::Instance()->SharpnessShader = SharpenShader::RCAS;
            }

            ShowHelpMarker("Use AMD's RCAS\n"
                           "Modified to add Contrast parameter\n"
                           "and MAS support");

            ImGui::SameLine(0.0f, 6.0f);

            if (ImGui::RadioButton(MENU_AUTO("Depth Aware (RCAS)"), &sharpnessShader, (int32_t) SharpenShader::DepthAware))
            {
                Config::Instance()->SharpnessShader = SharpenShader::DepthAware;
            }

            ShowHelpMarker("Use Depth Aware Sharpening (RCAS)\n"
                           "Smarter sharpening with less artifacts,\n"
                           "but also heavier\n\n"
                           "The farther away is the object, the more\n"
                           "sharpening is applied");

            ImGui::SameLine(0.0f, 6.0f);

            if (ImGui::RadioButton(MENU_AUTO("Depth Aware (DAS)"), &sharpnessShader,
                                   (int32_t) SharpenShader::LocalContrastDepthAware))
            {
                Config::Instance()->SharpnessShader = SharpenShader::LocalContrastDepthAware;
            }

            ShowHelpMarker("Use Depth Aware Sharpening (DAS)\n"
                           "Depth-aware directional adaptive luma sharpener\n"
                           "Smarter sharpening with less artifacts,\n"
                           "but also heavier\n\n"
                           "The farther away is the object, the more\n"
                           "sharpening is applied");

            ImGui::Spacing();

            if (bool overrideMotionSharpness = config->MotionSharpnessEnabled.value_or_default();
                ImGui::Checkbox(MENU_AUTO("Enable Motion Adaptive Sharpness"), &overrideMotionSharpness))
                config->MotionSharpnessEnabled = overrideMotionSharpness;
            ShowHelpMarker("Enables sharpness adjustments according to the motion");

            if (Config::Instance()->SharpnessShader.value_or_default() != SharpenShader::RCAS)
            {
                if (bool overrideMSDebug = config->MotionSharpnessDebug.value_or_default();
                    ImGui::Checkbox(MENU_AUTO("DA + MAS Debug"), &overrideMSDebug))
                    config->MotionSharpnessDebug = overrideMSDebug;

                ShowHelpMarker("Enable DA + MAS debug views\n"
                               "Blue tint for DA detected edges\n\n"
                               "More red areas will have more sharpness applied\n"
                               "Green areas will get reduced sharpness");

                if (auto ch = ScopedCollapsingHeader("Advanced DA Parameters"); ch.IsHeaderOpen())
                {
                    ScopedIndent indent {};
                    ImGui::Spacing();

                    if (bool clamp = config->DAClampOutput.value_or(false); ImGui::Checkbox(MENU_AUTO("Clamp Output"), &clamp))
                    {
                        if (clamp)
                            config->DAClampOutput = true;
                        else
                            config->DAClampOutput.reset();
                    }

                    ShowHelpMarker("Clamps the final image to the [0, 1] range.\n\n"
                                   "Prevents overshoot artifacts such as bright halos or negative colors.\n"
                                   "Recommended for LDR pipelines; optional for HDR depending on tone-mapping.\n\n"
                                   "When not set OptiScaler controls it via upscalers HDR flag");

                    if (currentFeature->DepthLinear())
                    {
                        float depthBias = config->DADepthBias.value_or(0.0015f);
                        if (ImGui::SliderFloat(MENU_AUTO("Depth Bias"), &depthBias, 0.005f, 0.03f, "%.4f"))
                            config->DADepthBias = depthBias;

                        ShowHelpMarker("Ignores small depth differences before edge detection.\n\n"
                                       "Higher values reduce flickering and noise from minor depth changes, but may "
                                       "soften real geometry edges.\n"
                                       "Lower values preserve fine detail but can cause unstable or noisy edge "
                                       "detection.");

                        float depthScale = config->DADepthScale.value_or(250.0f);
                        if (ImGui::SliderFloat(MENU_AUTO("Depth Scale"), &depthScale, 100.0f, 600.0f, "%.1f"))
                            config->DADepthScale = depthScale;

                        ShowHelpMarker("Controls how strongly sharpening is reduced across depth edges.\n\n"
                                       "Higher values more aggressively prevent sharpening across object boundaries "
                                       "(reduces halos).\n"
                                       "Lower values allow more sharpening to pass across edges (sharper but "
                                       "riskier).");
                    }
                    else
                    {
                        float depthBias = config->DADepthBias.value_or(0.001f);
                        if (ImGui::SliderFloat(MENU_AUTO("Depth Bias"), &depthBias, 0.0001f, 0.003f, "%.4f"))
                            config->DADepthBias = depthBias;

                        ShowHelpMarker("Ignores small depth differences before edge detection.\n\n"
                                       "Higher values reduce flickering and noise from minor depth changes, but may "
                                       "soften real geometry edges.\n"
                                       "Lower values preserve fine detail but can cause unstable or noisy edge "
                                       "detection.");

                        float depthScale = config->DADepthScale.value_or(35.0f);
                        if (ImGui::SliderFloat(MENU_AUTO("Depth Scale"), &depthScale, 25.0f, 400.0f, "%.1f"))
                            config->DADepthScale = depthScale;

                        ShowHelpMarker("Controls how strongly sharpening is reduced across depth edges.\n\n"
                                       "Higher values more aggressively prevent sharpening across object boundaries "
                                       "(reduces halos).\n"
                                       "Lower values allow more sharpening to pass across edges (sharper but "
                                       "riskier).");
                    }

                    if (ImGui::Button(MENU_AUTO("Reset Depth Values")))
                    {
                        config->DADepthBias.reset();
                        config->DADepthScale.reset();
                    }
                }
            }
            else
            {
                if (bool contrastEnabled = config->ContrastEnabled.value_or_default();
                    ImGui::Checkbox(MENU_AUTO("Contrast Enabled"), &contrastEnabled))
                    config->ContrastEnabled = contrastEnabled;

                ShowHelpMarker("Controls sharpness at high contrast areas.");

                ImGui::BeginDisabled(!config->ContrastEnabled.value_or_default());

                float contrast = config->Contrast.value_or_default();
                if (ImGui::SliderFloat(MENU_AUTO("Contrast"), &contrast, -2.0f, 2.0f, "%.2f"))
                    config->Contrast = contrast;

                ShowHelpMarker("Positive values decrease sharpness at high contrast areas.\n"
                               "Negative values increase sharpness at high contrast areas.");

                ImGui::EndDisabled();
            }

            ImGui::Spacing();
            if (auto ch = ScopedCollapsingHeader("Motion Adaptive Sharpness##2"); ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                ImGui::BeginDisabled(!config->MotionSharpnessEnabled.value_or_default());

                if (Config::Instance()->SharpnessShader.value_or_default() == SharpenShader::RCAS)
                {
                    if (bool overrideMSDebug = config->MotionSharpnessDebug.value_or_default();
                        ImGui::Checkbox(MENU_AUTO("MAS Debug"), &overrideMSDebug))
                        config->MotionSharpnessDebug = overrideMSDebug;
                    ShowHelpMarker("Areas that are more red will have more sharpness applied\n"
                                   "Green areas will get reduced sharpness");
                }

                float motionSharpness = config->MotionSharpness.value_or_default();
                ImGui::SliderFloat(MENU_AUTO("MotionSharpness"), &motionSharpness, -1.0f, 1.0f, "%.3f");
                config->MotionSharpness = motionSharpness;

                ShowHelpMarker("Maximum amount of sharpness that motion can add or remove.\n\n"
                               "Negative values reduce sharpening in motion (recommended).\n"
                               "Positive values increase sharpening in motion.\n\n"
                               "The final adjustment scales with motion and is capped at this value.");

                float motionThreshod = config->MotionThreshold.value_or_default();
                ImGui::SliderFloat(MENU_AUTO("MotionThreshod"), &motionThreshod, 0.0f, 100.0f, "%.2f");
                config->MotionThreshold = motionThreshod;

                ShowHelpMarker("Minimum motion required before motion-based sharpening adjustment begins.\n\n"
                               "Higher values ignore small movements (more stable).\n"
                               "Lower values react to subtle motion (more sensitive).");

                float motionScale = config->MotionScaleLimit.value_or_default();
                ImGui::SliderFloat(MENU_AUTO("MotionRange"), &motionScale, 0.01f, 100.0f, "%.2f");
                config->MotionScaleLimit = motionScale;

                ShowHelpMarker("Defines the motion range over which the effect ramps from zero to full strength.\n\n"
                               "Values above the threshold are mapped into this range.\n"
                               "Larger values make the response smoother and more gradual.\n"
                               "Smaller values make the effect react more quickly and aggressively.");

                ImGui::EndDisabled();

                ImGui::Spacing();
                ImGui::Spacing();
            }

            ImGui::EndDisabled();
        }

        // UPSCALE RATIO OVERRIDE -----------------

        auto minSliderLimit = config->ExtendedLimits.value_or_default() ? 0.1f : 1.0f;
        auto maxSliderLimit = config->ExtendedLimits.value_or_default() ? 6.0f : 3.0f;

        ImGui::SeparatorText(MENU_AUTO("Upscale Ratio Override"));

        if (bool upOverride = config->UpscaleRatioOverrideEnabled.value_or_default();
            ImGui::Checkbox(MENU_AUTO("Override all"), &upOverride))
        {
            config->UpscaleRatioOverrideEnabled = upOverride;

            if (upOverride)
                config->QualityRatioOverrideEnabled = false;
        }
        ShowHelpMarker("Overrides every upscaler preset with the set value\n\n"
                       "1.5x on a 1080p screen means an internal res of 720p\n"
                       "1080 / 1.5 = 720");

        if (bool qOverride = config->QualityRatioOverrideEnabled.value_or_default();
            ImGui::Checkbox(MENU_AUTO("Override per quality preset"), &qOverride))
        {
            config->QualityRatioOverrideEnabled = qOverride;

            if (qOverride)
                config->UpscaleRatioOverrideEnabled = false;
        }

        ShowHelpMarker("Lets you override each preset's ratio individually\n"
                       "Note that not every game supports every quality preset\n\n"
                       "1.5x on a 1080p screen means internal resolution of 720p\n"
                       "1080 / 1.5 = 720");

        if (config->UpscaleRatioOverrideEnabled.value_or_default())
        {
            float urOverride = config->UpscaleRatioOverrideValue.value_or_default();
            ImGui::SliderFloat(MENU_AUTO("All Ratios"), &urOverride, minSliderLimit, maxSliderLimit, "%.3f");
            config->UpscaleRatioOverrideValue = urOverride;
        }

        if (config->QualityRatioOverrideEnabled.value_or_default())
        {
            float qDlaa = config->QualityRatio_DLAA.value_or_default();
            if (ImGui::SliderFloat(MENU_AUTO("DLAA"), &qDlaa, minSliderLimit, maxSliderLimit, "%.3f"))
                config->QualityRatio_DLAA = qDlaa;

            float qUq = config->QualityRatio_UltraQuality.value_or_default();
            if (ImGui::SliderFloat(MENU_AUTO("Ultra Quality"), &qUq, minSliderLimit, maxSliderLimit, "%.3f"))
                config->QualityRatio_UltraQuality = qUq;

            float qQ = config->QualityRatio_Quality.value_or_default();
            if (ImGui::SliderFloat(MENU_AUTO("Quality"), &qQ, minSliderLimit, maxSliderLimit, "%.3f"))
                config->QualityRatio_Quality = qQ;

            float qB = config->QualityRatio_Balanced.value_or_default();
            if (ImGui::SliderFloat(MENU_AUTO("Balanced"), &qB, minSliderLimit, maxSliderLimit, "%.3f"))
                config->QualityRatio_Balanced = qB;

            float qP = config->QualityRatio_Performance.value_or_default();
            if (ImGui::SliderFloat(MENU_AUTO("Performance"), &qP, minSliderLimit, maxSliderLimit, "%.3f"))
                config->QualityRatio_Performance = qP;

            float qUp = config->QualityRatio_UltraPerformance.value_or_default();
            if (ImGui::SliderFloat(MENU_AUTO("Ultra Performance"), &qUp, minSliderLimit, maxSliderLimit, "%.3f"))
                config->QualityRatio_UltraPerformance = qUp;
        }

        if (currentFeature != nullptr && !currentFeature->IsFrozen())
        {
            // OUTPUT SCALING -----------------------------
            // if (state.api == DX12 || state.api == DX11)
            {
                // if motion vectors are not display size
                ImGui::BeginDisabled(!currentFeature->LowResMV() &&
                                     currentFeature->RenderWidth() != currentFeature->DisplayWidth());

                ImGui::SeparatorText(MENU_AUTO("Output Scaling"));

                float defaultRatio = 1.5f;

                if (_ssRatio == 0.0f)
                {
                    _ssRatio = config->OutputScalingMultiplier.value_or(defaultRatio);
                    _ssEnabled = config->OutputScalingEnabled.value_or_default();
                    _ssDownsampler = config->OutputScalingDownscaler.value_or_default();
                }

                ImGui::BeginDisabled((currentBackend == Upscaler::XeSS || currentBackend == Upscaler::DLSS) &&
                                     currentFeature->RenderWidth() > currentFeature->DisplayWidth());
                ImGui::Checkbox(MENU_AUTO("Enable"), &_ssEnabled);
                ImGui::EndDisabled();

                ShowHelpMarker("Upscales the image internally to a higher output resolution\n"
                               "then downscales it back to your display resolution\n\n"
                               "Values <1.0 make the upscaler cheaper\n"
                               "Values >1.0 make image sharper at the cost of performance\n\n"
                               "If greyed out, please check Git Wiki - Unreal Engine tweaks\n\n"
                               "Target res and total ratio at the bottom (max. total 3.0!)");

                ImGui::SameLine(0.0f, 6.0f);

                ImGui::BeginDisabled(!_ssEnabled);
                {
                    ImGui::PushItemWidth(95.0f * menuResScale);

                    // clang-format off
                    std::vector<MenuOption<Scaler>> ds_options = {
                        { Scaler::FSR1, "FSR1",
                            "Default option.\nGood enough image quality and very fast." },
                        { Scaler::Bicubic, "Bicubic",
                            "Fastest traditional option.\nProduces a very soft/blurry image, but might be okay for downscaling." },
                        { Scaler::CatmullRom, "Catmull-Rom",
                            "Designed primarily for downscaling.\nRetains good contrast with minimal artefacts, but softer than Lanczos." },
                        { Scaler::Lanczos2, "Lanczos2",
                            "Lighter and faster than Lanczos3.\nLess prone to ringing artefacts, but slightly blurrier." },
                        { Scaler::Lanczos3, "Lanczos3",
                            "Heavier version of Lanczos2.\nOffers the sharpest image, but is the most prone to ringing.\nConsidered the best along with Kaiser3." },
                        { Scaler::Kaiser2, "Kaiser2",
                            "Similar to Lanczos2.\nSmoother and less prone to artefacts than Lanczos, but slightly blurrier." },
                        { Scaler::Kaiser3, "Kaiser3",
                            "Similar to Lanczos3.\nFar less prone to artefacting than Lanczos3, but much heavier on the GPU.\nConsidered the best along with Lanczos3." },
                        { Scaler::Magic, "MAGIC",
                            "Specialised to prevent artifacts.\nEliminates harsh halos for a natural look, but can appear slightly soft." }
                    };
                    // clang-format on

                    const bool isUpsampleRatio = _ssRatio < 1.0f;
                    const std::string disabledReason = "Only FSR1 and Bicubic are supported when Ratio is below 1.0.";

                    for (auto& opt : ds_options)
                    {
                        if (isUpsampleRatio && opt.value > Scaler::Bicubic)
                            opt.set_disabled(true, opt.tooltip + "\n\n" + disabledReason);
                    }

                    if (isUpsampleRatio && _ssDownsampler > Scaler::Bicubic)
                        _ssDownsampler = Scaler::FSR1;

                    PopulateCombo("Downscaler", _ssDownsampler, ds_options);

                    ImGui::PopItemWidth();
                }
                ImGui::EndDisabled();

                bool applyEnabled = _ssEnabled != config->OutputScalingEnabled.value_or_default() ||
                                    _ssRatio != config->OutputScalingMultiplier.value_or(defaultRatio) ||
                                    _ssDownsampler != config->OutputScalingDownscaler.value_or_default();

                ImGui::BeginDisabled(!applyEnabled);
                if (ImGui::Button(MENU_AUTO("Apply Change")))
                {
                    config->OutputScalingEnabled = _ssEnabled;
                    config->OutputScalingMultiplier = _ssRatio;

                    if (_ssRatio < 1.0f && _ssDownsampler > Scaler::Bicubic)
                        _ssDownsampler = Scaler::FSR1;

                    config->OutputScalingDownscaler = _ssDownsampler;

                    const bool usesDlssd = currentFeature->GetUpscalerType() == Upscaler::DLSSD;
                    if (usesDlssd)
                        state.newBackend = Upscaler::DLSSD;
                    else
                        state.newBackend = currentBackend;

                    MARK_ALL_BACKENDS_CHANGED();
                }
                ImGui::EndDisabled();

                ImGui::BeginDisabled(!_ssEnabled || currentFeature->RenderWidth() > currentFeature->DisplayWidth());
                ImGui::SliderFloat(MENU_AUTO("Ratio"), &_ssRatio, 0.5f, 3.0f, "%.2f");
                ImGui::EndDisabled();

                if (currentFeature != nullptr && !currentFeature->IsFrozen())
                {
                    ImGui::Text(MENU_AUTO("Output Scaling is %s, Target Res: %dx%d (%.2f)\nJitter Count: %d"),
                                config->OutputScalingEnabled.value_or_default() ? "ENABLED" : "DISABLED",
                                (uint32_t) (currentFeature->DisplayWidth() * _ssRatio),
                                (uint32_t) (currentFeature->DisplayHeight() * _ssRatio),
                                ((float) currentFeature->DisplayWidth() * _ssRatio) /
                                    (float) currentFeature->RenderWidth(),
                                currentFeature->JitterCount());
                }

                ImGui::EndDisabled();
            }
        }

        // INIT -----------------------------
        ImGui::SeparatorText(MENU_AUTO("Init Flags"));
        if (ImGui::BeginTable("init", 2, ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableNextColumn();

            // AutoExposure is always enabled for XeSS with native Dx11
            bool autoExposureDisabled = state.api == API::DX11 && currentBackend == Upscaler::XeSS;
            ImGui::BeginDisabled(autoExposureDisabled);

            if (bool autoExposure = currentFeature->AutoExposure(); ImGui::Checkbox(MENU_AUTO("Auto Exposure"), &autoExposure))
            {
                config->AutoExposure = autoExposure;
                ReInitUpscaler();
            }
            ShowResetButton(&config->AutoExposure, "R");
            ShowHelpMarker("Some Unreal Engine games need this\n\n"
                           "Try using if colours flickering or\n"
                           "objects have ghosting trails");

            ImGui::EndDisabled();

            ImGui::TableNextColumn();
            auto accessToReactiveMask = currentFeature->AccessToReactiveMask();
            ImGui::BeginDisabled(!accessToReactiveMask);

            bool canUseReactiveMask =
                accessToReactiveMask && currentBackend != Upscaler::DLSS &&
                (currentBackend != Upscaler::XeSS || currentFeature->Version() >= feature_version { 2, 0, 1 });

            bool disableReactiveMask = config->DisableReactiveMask.value_or(!canUseReactiveMask);

            if (ImGui::Checkbox(MENU_AUTO("Disable Reactive Mask"), &disableReactiveMask))
            {
                config->DisableReactiveMask = disableReactiveMask;

                if (currentBackend == Upscaler::XeSS)
                {
                    state.newBackend = currentBackend;
                    MARK_ALL_BACKENDS_CHANGED();
                }
            }

            ImGui::EndDisabled();

            if (accessToReactiveMask)
                ShowHelpMarker("Allows the use of a Reactive mask\n"
                               "Keep in mind that a Reactive mask sent to DLSS\n"
                               "will not produce a good image in combination with FSR/XeSS");
            else
                ShowHelpMarker("Option disabled because the game doesn't provide a Reactive mask");

            ImGui::EndTable();

            ImGui::Spacing();
            if (auto ch = ScopedCollapsingHeader("Advanced Init Flags"); ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                if (ImGui::BeginTable("init2", 2, ImGuiTableFlags_SizingStretchProp))
                {
                    ImGui::TableNextColumn();
                    if (bool depth = currentFeature->DepthInverted(); ImGui::Checkbox(MENU_AUTO("Depth Inverted"), &depth))
                    {
                        config->DepthInverted = depth;
                        ReInitUpscaler();
                    }
                    ShowResetButton(&config->DepthInverted, "R##2");
                    ShowHelpMarker("You shouldn't need to change it");

                    ImGui::TableNextColumn();
                    if (bool hdr = currentFeature->IsHdr(); ImGui::Checkbox(MENU_AUTO("HDR"), &hdr))
                    {
                        config->HDR = hdr;
                        ReInitUpscaler();
                    }
                    ShowResetButton(&config->HDR, "R##1");
                    ShowHelpMarker("Might help with purple hue in some games");

                    ImGui::TableNextColumn();
                    if (bool mv = !currentFeature->LowResMV(); ImGui::Checkbox(MENU_AUTO("Display Res. MV"), &mv))
                    {
                        config->DisplayResolution = mv;

                        // Disable output scaling when
                        // Display res MV is active
                        if (mv)
                        {
                            config->OutputScalingEnabled = false;
                            _ssEnabled = false;
                        }

                        ReInitUpscaler();
                    }
                    ShowResetButton(&config->DisplayResolution, "R##4");
                    ShowHelpMarker("Mostly a fix for Unreal Engine games\n"
                                   "Top left part of the screen will be blurry");

                    ImGui::TableNextColumn();

                    if (bool jitter = currentFeature->JitteredMV(); ImGui::Checkbox(MENU_AUTO("Jitter Cancellation"), &jitter))
                    {
                        config->JitterCancellation = jitter;
                        ReInitUpscaler();
                    }
                    ShowResetButton(&config->JitterCancellation, "R##3");
                    ShowHelpMarker("Fix for games that send motion data with preapplied jitter");

                    ImGui::TableNextColumn();
                    ImGui::EndTable();
                }

                if (currentFeature->AccessToReactiveMask() && currentBackend != Upscaler::DLSS)
                {
                    ImGui::BeginDisabled(config->DisableReactiveMask.value_or(currentBackend == Upscaler::XeSS));

                    bool binaryMask = state.api == Vulkan || currentBackend == Upscaler::XeSS;
                    auto defaultBias = binaryMask ? 0.0f : 0.45f;
                    auto maskBias = config->DlssReactiveMaskBias.value_or(defaultBias);

                    if (!binaryMask)
                    {
                        if (ImGui::SliderFloat(MENU_AUTO("React. Mask Bias"), &maskBias, 0.0f, 0.9f, "%.2f"))
                            config->DlssReactiveMaskBias = maskBias;

                        ShowHelpMarker("Values above 0 activate usage of Reactive mask");
                    }
                    else
                    {
                        bool useRM = maskBias > 0.0f;
                        if (ImGui::Checkbox(MENU_AUTO("Use Binary Reactive Mask"), &useRM))
                        {
                            if (useRM)
                                config->DlssReactiveMaskBias = 0.45f;
                            else
                                config->DlssReactiveMaskBias.reset();
                        }
                    }

                    ImGui::EndDisabled();
                }
            }
        }
    }
}

void MenuCommon::RenderFxSettings(RenderMenuContext& ctx)
{
    auto config = ctx.config;
    const float scale = ctx.menuResScale;

    ImGui::Spacing();

    bool enabled = config->FxEnabled.value_or_default();
    if (ImGui::Checkbox(MENU_AUTO("启用 FX 滤镜 (Enable FX Shaders)"), &enabled))
        config->FxEnabled = enabled;
    ShowHelpMarker("Runs after FG or finished-picture NR and before the overlay. Disabled by default.");

    ImGui::BeginDisabled(!enabled);

    // 1. 现代化一键风格预设卡片 (Quick Style Presets)
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.80f, 0.86f, 0.96f, 0.95f), "%s", MENU_TEXT("Style Presets:", u8"风格预设："));

    if (ImGui::Button(MENU_TEXT("Default##fx", u8"原画复位##fx")))
    {
        config->FxBrightness = 0.0f;
        config->FxExposure = 0.0f;
        config->FxContrast = 0.0f;
        config->FxShadows = 0.0f;
        config->FxMidtones = 0.0f;
        config->FxHighlights = 0.0f;
        config->FxWhites = 0.0f;
        config->FxBlacks = 0.0f;
        config->FxSaturation = 0.0f;
        config->FxHueShift = 0.0f;
        config->FxTemperature = 0.0f;
        config->FxTint = 0.0f;
        config->FxVibrance = 0.0f;
        config->FxClarity = 0.0f;
        config->FxTexture = 0.0f;
        config->FxDehaze = 0.0f;
        config->FxSharpen = 0.0f;
        config->FxDenoise = 0.0f;
        config->FxVignette = 0.0f;
        config->FxBlur = 0.0f;
        config->FxBloom = 0.0f;
        config->FxChromaticAberration = 0.0f;
        config->FxFilmGrain = 0.0f;
    }
    ImGui::SameLine();
    if (ImGui::Button(MENU_TEXT("Cinematic##fx", u8"电影质感##fx")))
    {
        config->FxContrast = 0.20f;
        config->FxTemperature = -0.15f;
        config->FxVignette = 0.25f;
        config->FxFilmGrain = 0.12f;
        config->FxShadows = -0.08f;
        config->FxHighlights = -0.05f;
    }
    ImGui::SameLine();
    if (ImGui::Button(MENU_TEXT("Vibrant##fx", u8"通透生动##fx")))
    {
        config->FxContrast = 0.15f;
        config->FxVibrance = 0.30f;
        config->FxDehaze = 0.22f;
        config->FxClarity = 0.18f;
        config->FxSharpen = 0.15f;
        config->FxVignette = 0.0f;
        config->FxFilmGrain = 0.0f;
    }
    ImGui::SameLine();
    if (ImGui::Button(MENU_TEXT("Cyberpunk##fx", u8"赛博冷调##fx")))
    {
        config->FxTemperature = -0.32f;
        config->FxTint = 0.18f;
        config->FxContrast = 0.24f;
        config->FxBloom = 0.20f;
        config->FxVignette = 0.28f;
        config->FxSharpen = 0.20f;
    }
    ImGui::SameLine();
    if (ImGui::Button(MENU_TEXT("Warm Film##fx", u8"暖调胶片##fx")))
    {
        config->FxTemperature = 0.26f;
        config->FxFilmGrain = 0.22f;
        config->FxVignette = 0.20f;
        config->FxShadows = 0.12f;
        config->FxContrast = -0.05f;
    }

    ImGui::Spacing();

    // 2. 主控调节区 (Master Sliders - 仅 4 根最高频调节条)
    auto slider = [](const char* label, CustomOptional<float>& setting, float minimum, float maximum,
                     const char* format = "%.2f") {
        float value = setting.value_or_default();
        if (ImGui::SliderFloat(MENU_AUTO(label), &value, minimum, maximum, format))
            setting = value;
    };

    slider("滤镜总强度 (Intensity)", config->FxIntensity, 0.0f, 1.0f);
    slider("画面反差 (Contrast)", config->FxContrast, -1.0f, 1.0f);
    slider("色温冷暖 (Temperature)", config->FxTemperature, -1.0f, 1.0f);
    slider("电影暗角 (Vignette)", config->FxVignette, -1.0f, 1.0f);

    ImGui::Spacing();

    // 3. 专业参数抽屉 (折叠收纳 15+ 项微调参数，默认收起，杜绝滑块轰炸)
    if (ImGui::TreeNode(MENU_AUTO("专业色彩与光学微调 (Pro Colorist Suite)")))
    {
        slider("时间平滑防闪烁 (Smoothing)", config->FxTemporalSmoothing, 0.0f, 0.90f);
        slider("胶片颗粒质感 (Film Grain)", config->FxFilmGrain, 0.0f, 1.0f);
        slider("通透去薄雾 (Dehaze)", config->FxDehaze, -1.0f, 1.0f);
        slider("自然饱和度 (Vibrance)", config->FxVibrance, -1.0f, 1.0f);
        slider("饱和度 (Saturation)", config->FxSaturation, -1.0f, 1.0f);
        slider("色调 (Tint)", config->FxTint, -1.0f, 1.0f);
        slider("曝光 (Exposure)", config->FxExposure, -4.0f, 4.0f);
        slider("亮度 (Brightness)", config->FxBrightness, -1.0f, 1.0f);
        slider("高光 (Highlights)", config->FxHighlights, -1.0f, 1.0f);
        slider("阴影 (Shadows)", config->FxShadows, -1.0f, 1.0f);
        slider("中间调 (Midtones)", config->FxMidtones, -1.0f, 1.0f);
        slider("白色阶 (Whites)", config->FxWhites, -1.0f, 1.0f);
        slider("黑色阶 (Blacks)", config->FxBlacks, -1.0f, 1.0f);
        slider("清晰度 (Clarity)", config->FxClarity, 0.0f, 1.0f);
        slider("纹理细节 (Texture)", config->FxTexture, -1.0f, 1.0f);
        slider("锐化 (Sharpen)", config->FxSharpen, 0.0f, 1.0f);
        slider("降噪 (Denoise)", config->FxDenoise, 0.0f, 1.0f);
        slider("辉光 (Bloom)", config->FxBloom, 0.0f, 1.0f);
        slider("色差弥散 (Chromatic Aberration)", config->FxChromaticAberration, 0.0f, 1.0f);
        slider("模糊 (Blur)", config->FxBlur, 0.0f, 1.0f);
        ImGui::TreePop();
    }

    ImGui::EndDisabled();
}

void MenuCommon::RenderMagnifierSettings(RenderMenuContext& ctx)
{
    auto config = ctx.config;
    const float scale = ctx.menuResScale;

    // 轻量化画质微观辅助小挂件 (Compact Inspection Widget)
    bool magnifierEnabled = config->MagnifierEnabled.value_or_default();
    if (ImGui::Checkbox(MENU_AUTO("Enable Magnifier"), &magnifierEnabled))
        config->MagnifierEnabled = magnifierEnabled;

    if (magnifierEnabled)
    {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f * scale);
        int zoomFactor = config->MagnifierZoomFactor.value_or_default();
        int magIdx = (zoomFactor >= 8) ? 2 : ((zoomFactor >= 4) ? 1 : 0);
        const char* magNames[] = { "2X 变焦", "4X 细节", "8X 微观" };
        if (ImGui::Combo("##magScale", &magIdx, magNames, 3))
        {
            config->MagnifierZoomFactor = (magIdx == 2) ? 8 : ((magIdx == 1) ? 4 : 2);
        }

        bool staticMode = config->MagnifierStaticPosX.has_value() && config->MagnifierStaticPosY.has_value();
        ImGui::SameLine();
        if (ImGui::Checkbox(MENU_AUTO("固定中心"), &staticMode))
        {
            if (staticMode)
            {
                config->MagnifierStaticPosX = 50.0f;
                config->MagnifierStaticPosY = 50.0f;
            }
            else
            {
                config->MagnifierStaticPosX.reset();
                config->MagnifierStaticPosY.reset();
            }
        }
    }
}
void MenuCommon::RenderQuirksSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;

    // QUIRKS -----------------------------
    if (state.detectedQuirks.size() > 0)
    {
        ImGui::Spacing();
        if (auto ch = ScopedCollapsingHeader("Active Quirks"); ch.IsHeaderOpen())
        {
            ScopedIndent indent {};
            ImGui::Spacing();

            for (const auto& quirk : state.detectedQuirks)
            {
                ImGui::TextWrapped("%s", quirk.c_str());
            }
        }
    }
}

void MenuCommon::RenderAdvancedSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& currentFeature = ctx.currentFeature;

    // ADVANCED SETTINGS -----------------------------
    ImGui::Spacing();
    if (auto ch = ScopedCollapsingHeader("Advanced Settings"); ch.IsHeaderOpen())
    {
        ScopedIndent indent {};
        ImGui::Spacing();

        if (currentFeature != nullptr && !currentFeature->IsFrozen())
        {
            bool extendedLimits = config->ExtendedLimits.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Enable Extended Limits"), &extendedLimits))
                config->ExtendedLimits = extendedLimits;

            ShowHelpMarker("Extended sliders limit for quality presets\n\n"
                           "Using this option changes resolution detection logic\n"
                           "and might cause issues and crashes!");
        }

        bool pcShaders = config->UsePrecompiledShaders.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Use Precompiled Shaders"), &pcShaders))
        {
            config->UsePrecompiledShaders = pcShaders;
            state.newBackend = currentBackend;
            MARK_ALL_BACKENDS_CHANGED();
        }

        ImGui::SeparatorText(MENU_TEXT("HDR overrides", u8"HDR \u8986\u76D6"));
        bool forceHdr = config->ForceHDR.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Force HDR", u8"\u5F3A\u5236 HDR"), &forceHdr))
            config->ForceHDR = forceHdr;
        ShowHelpMarker("Startup override for games that do not expose HDR correctly. Restart the game after changing it.");

        bool useHdr10 = config->UseHDR10.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Prefer HDR10", u8"\u4F18\u5148\u4F7F\u7528 HDR10"), &useHdr10))
            config->UseHDR10 = useHdr10;
        ShowHelpMarker("Prefer an HDR10 output path when the game and swapchain support it. Startup setting.");

        bool skipColorSpace = config->SkipColorSpace.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Skip color-space override", u8"\u8DF3\u8FC7\u8272\u57DF\u8986\u76D6"),
                            &skipColorSpace))
            config->SkipColorSpace = skipColorSpace;
        ShowHelpMarker("Do not override the game's color-space selection. Useful for games with their own HDR transition logic.");
        ImGui::TextDisabled(MENU_TEXT("HDR options are applied at startup; restart the game after changing them.",
                                      u8"HDR \u9009\u9879\u5728\u542F\u52A8\u65F6\u751F\u6548\uFF1B\u4FEE\u6539\u540E\u8BF7\u91CD\u542F\u6E38\u620F\u3002"));

        // DRS
        ImGui::SeparatorText(MENU_TEXT("DRS (Dynamic Resolution Scaling)", u8"DRS\uFF08\u52A8\u6001\u5206\u8FA8\u7387\u7F29\u653E\uFF09"));
        if (ImGui::BeginTable("drs", 2, ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableNextColumn();
            if (bool drsMin = config->DrsMinOverrideEnabled.value_or_default();
                ImGui::Checkbox(MENU_AUTO("Override Minimum"), &drsMin))
                config->DrsMinOverrideEnabled = drsMin;
            ShowHelpMarker("Fix for games ignoring official DRS limits");

            ImGui::TableNextColumn();
            if (bool drsMax = config->DrsMaxOverrideEnabled.value_or_default();
                ImGui::Checkbox(MENU_AUTO("Override Maximum"), &drsMax))
                config->DrsMaxOverrideEnabled = drsMax;
            ShowHelpMarker("Fix for games ignoring official DRS limits");

            ImGui::EndTable();
        }

        // Non-DLSS hotfixes -----------------------------
        if (currentFeature != nullptr && !currentFeature->IsFrozen() && currentBackend != Upscaler::DLSS)
        {
            // BARRIERS -----------------------------
            ImGui::Spacing();
            if (auto ch = ScopedCollapsingHeader("Resource Barriers"); ch.IsHeaderOpen())
            {
                ScopedIndent indent {};
                ImGui::Spacing();

                AddResourceBarrier("Color", &config->ColorResourceBarrier);
                AddResourceBarrier("Depth", &config->DepthResourceBarrier);
                AddResourceBarrier("Motion", &config->MVResourceBarrier);
                AddResourceBarrier("Exposure", &config->ExposureResourceBarrier);
                AddResourceBarrier("Mask", &config->MaskResourceBarrier);
                AddResourceBarrier("Output", &config->OutputResourceBarrier);
            }

            // HOTFIXES -----------------------------
            if (state.api == DX12)
            {
                ImGui::Spacing();
                if (auto ch = ScopedCollapsingHeader("Root Signatures"); ch.IsHeaderOpen())
                {
                    ScopedIndent indent {};
                    ImGui::Spacing();

                    if (bool crs = config->RestoreComputeSignature.value_or_default();
                        ImGui::Checkbox(MENU_AUTO("Restore Compute Root Signature"), &crs))
                        config->RestoreComputeSignature = crs;

                    if (bool grs = config->RestoreGraphicSignature.value_or_default();
                        ImGui::Checkbox(MENU_AUTO("Restore Graphic Root Signature"), &grs))
                        config->RestoreGraphicSignature = grs;
                }
            }
        }
    }
}

void MenuCommon::RenderLoggingSettings(RenderMenuContext& ctx)
{
    auto config = ctx.config;

    // LOGGING -----------------------------
    ImGui::Spacing();
    if (auto ch = ScopedCollapsingHeader(MENU_TEXT("Logging", u8"\u65E5\u5FD7")); ch.IsHeaderOpen())
    {
        ScopedIndent indent {};
        ImGui::Spacing();

        if (config->LogToConsole.value_or_default() || config->LogToFile.value_or_default() ||
            config->LogToDebug.value_or_default() || config->LogToNGX.value_or_default())
            spdlog::default_logger()->set_level(
                (spdlog::level::level_enum) std::clamp(config->LogLevel.value_or_default(), 0, 4));
        else
            spdlog::default_logger()->set_level(spdlog::level::off);

        if (bool toFile = config->LogToFile.value_or_default();
            ImGui::Checkbox(MENU_TEXT("To File", u8"\u8F93\u51FA\u5230\u6587\u4EF6"), &toFile))
        {
            config->LogToFile = toFile;
            PrepareLogger();
        }

        ImGui::SameLine(0.0f, 6.0f);
        if (bool toConsole = config->LogToConsole.value_or_default();
            ImGui::Checkbox(MENU_TEXT("To Console", u8"\u8F93\u51FA\u5230\u63A7\u5236\u53F0"), &toConsole))
        {
            config->LogToConsole = toConsole;
            PrepareLogger();
        }

        if (bool toDebug = config->LogToDebug.value_or_default();
            ImGui::Checkbox(MENU_TEXT("To Debugger", u8"\u8F93\u51FA\u5230\u8C03\u8BD5\u5668"), &toDebug))
        {
            config->LogToDebug = toDebug;
            PrepareLogger();
        }

        ImGui::SameLine(0.0f, 6.0f);
        if (bool toNgx = config->LogToNGX.value_or_default();
            ImGui::Checkbox(MENU_TEXT("To NGX", u8"\u8F93\u51FA\u5230\u0020NGX"), &toNgx))
        {
            config->LogToNGX = toNgx;
            PrepareLogger();
        }

        const char* logLevels[] = { "Trace", "Debug", "Information", "Warning", "Error" };
        const int logLevel = std::clamp(config->LogLevel.value_or_default(), 0, 4);
        const char* selectedLevel = logLevels[logLevel];

        if (ImGui::BeginCombo(MENU_TEXT("Log Level", u8"\u65E5\u5FD7\u7EA7\u522B"), selectedLevel))
        {
            for (int n = 0; n < 5; n++)
            {
                if (ImGui::Selectable(logLevels[n], (config->LogLevel.value_or_default() == n)))
                {
                    config->LogLevel = n;
                    spdlog::default_logger()->set_level(
                        (spdlog::level::level_enum) config->LogLevel.value_or_default());
                }
            }

            ImGui::EndCombo();
        }

        if (bool openConsole = config->OpenConsole.value_or_default();
            ImGui::Checkbox(MENU_TEXT("Open log console", u8"\u6253\u5F00\u65E5\u5FD7\u63A7\u5236\u53F0"), &openConsole))
        {
            config->OpenConsole = openConsole;
            PrepareLogger();
        }

        ImGui::SameLine(0.0f, 6.0f);
        if (bool singleFile = config->LogSingleFile.value_or_default();
            ImGui::Checkbox(MENU_TEXT("Single file", u8"\u5355\u6587\u4EF6\u65E5\u5FD7"), &singleFile))
        {
            config->LogSingleFile = singleFile;
            PrepareLogger();
        }

        if (bool async = config->LogAsync.value_or_default();
            ImGui::Checkbox(MENU_TEXT("Async logging", u8"\u5F02\u6B65\u65E5\u5FD7"), &async))
        {
            config->LogAsync = async;
            PrepareLogger();
        }

        ImGui::SameLine(0.0f, 6.0f);
        ImGui::BeginDisabled(!config->LogAsync.value_or_default());
        int asyncThreads = std::clamp(config->LogAsyncThreads.value_or_default(), 1, 8);
        if (ImGui::SliderInt(MENU_TEXT("Async threads", u8"\u5F02\u6B65\u7EBF\u7A0B\u6570"), &asyncThreads, 1, 8))
        {
            config->LogAsyncThreads = asyncThreads;
            PrepareLogger();
        }
        ImGui::EndDisabled();

        bool debugWait = config->DebugWait.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Wait for debugger", u8"\u7B49\u5F85\u8C03\u8BD5\u5668"), &debugWait))
            config->DebugWait = debugWait;
        ShowHelpMarker("Pause logger startup until a debugger attaches. Startup-only; restart the game after changing it.");

        ImGui::TextDisabled(MENU_AUTO("Log filename/path is controlled by LogFileName in OptiScaler.ini."));
    }
}

void MenuCommon::RenderThemeSettings(RenderMenuContext& ctx)
{
    auto config = ctx.config;

    // THEME -----------------------------
    ImGui::Spacing();
    if (auto ch = ScopedCollapsingHeader("Menu Theme and Color"); ch.IsHeaderOpen())
    {
        ScopedIndent indent {};
        ImGui::Spacing();

        bool lightTheme = config->LightTheme.value_or_default();

        const ImVec4 bgDark = lightTheme ? ImVec4(0.80f, 0.82f, 0.86f, 1.00f) : ImVec4(0.09f, 0.09f, 0.10f, 1.00f);
        const ImVec4 bgMid = lightTheme ? ImVec4(0.89f, 0.91f, 0.95f, 1.00f) : ImVec4(0.11f, 0.11f, 0.12f, 1.00f);
        const ImVec4 bgLight = lightTheme ? ImVec4(0.96f, 0.97f, 0.99f, 1.00f) : ImVec4(0.14f, 0.14f, 0.15f, 1.00f);

        auto Mix = [](const ImVec4& a, const ImVec4& b, float t, float alpha = 1.0f)
        { return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, alpha); };

        auto AccentSoft = [&](ImVec4 accent, float alpha = 1.0f)
        { return toneMapColor(lightTheme ? Mix(bgLight, accent, 0.24f, alpha) : Mix(bgDark, accent, 0.32f, alpha)); };

        auto AccentMed = [&](ImVec4 accent, float alpha = 1.0f)
        { return toneMapColor(lightTheme ? Mix(bgLight, accent, 0.42f, alpha) : Mix(bgDark, accent, 0.55f, alpha)); };

        auto AccentStrong = [&](ImVec4 accent, float alpha = 1.0f)
        { return toneMapColor(ImVec4(accent.x, accent.y, accent.z, alpha)); };

        if (ImGui::Checkbox(MENU_AUTO("Light Theme"), &lightTheme))
        {
            config->LightTheme = lightTheme;
            ApplyThemeStyle();
        }

        ImGui::SeparatorText(MENU_AUTO("Accent Colour"));

        ImGui::Text(MENU_AUTO("Presets:"));
        ImGui::SameLine(0.0f, 6.0f);

        ImVec4 colorCyan = { 0.00f, 0.88f, 0.96f, 1.0f };
        ImVec4 colorBlue = { 0.00f, 0.40f, 0.77f, 1.0f };
        ImVec4 colorTeal = { 0.00f, 1.00f, 0.91f, 1.0f };
        ImVec4 colorGray = { 0.54f, 0.54f, 0.54f, 1.0f };
        ImVec4 colorYellow = { 1.00f, 0.89f, 0.00f, 1.0f };
        ImVec4 colorGreen = { 0.00f, 0.90f, 0.50f, 1.0f };
        ImVec4 colorRed = { 1.00f, 0.00f, 0.00f, 1.0f };
        ImVec4 colorOrange = { 1.00f, 0.52f, 0.00f, 1.0f };
        ImVec4 colorPurple = { 0.576f, 0.00f, 1.00f, 1.0f };

        ImVec4 color = {};

        color = colorCyan;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Cyan")))
        {
            ImGui::PopStyleColor(3);

            config->MenuAccentColorR = color.x;
            config->MenuAccentColorG = color.y;
            config->MenuAccentColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorTeal;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Teal")))
        {
            ImGui::PopStyleColor(3);

            config->MenuAccentColorR = color.x;
            config->MenuAccentColorG = color.y;
            config->MenuAccentColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorGray;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Gray")))
        {
            ImGui::PopStyleColor(3);

            config->MenuAccentColorR = color.x;
            config->MenuAccentColorG = color.y;
            config->MenuAccentColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorYellow;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Yellow")))
        {
            ImGui::PopStyleColor(3);

            config->MenuAccentColorR = color.x;
            config->MenuAccentColorG = color.y;
            config->MenuAccentColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorGreen;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Green")))
        {
            ImGui::PopStyleColor(3);

            config->MenuAccentColorR = color.x;
            config->MenuAccentColorG = color.y;
            config->MenuAccentColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorRed;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Red")))
        {
            ImGui::PopStyleColor(3);

            config->MenuAccentColorR = color.x;
            config->MenuAccentColorG = color.y;
            config->MenuAccentColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorOrange;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Orange")))
        {
            ImGui::PopStyleColor(3);

            config->MenuAccentColorR = color.x;
            config->MenuAccentColorG = color.y;
            config->MenuAccentColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorPurple;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Purple")))
        {
            ImGui::PopStyleColor(3);

            config->MenuAccentColorR = color.x;
            config->MenuAccentColorG = color.y;
            config->MenuAccentColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        float accentColor[3] = { config->MenuAccentColorR.value_or_default(),
                                 config->MenuAccentColorG.value_or_default(),
                                 config->MenuAccentColorB.value_or_default() };

        if (ImGui::ColorEdit3(MENU_AUTO("Custom Accent Color"), accentColor))
        {
            config->MenuAccentColorR = accentColor[0];
            config->MenuAccentColorG = accentColor[1];
            config->MenuAccentColorB = accentColor[2];
            ApplyThemeStyle();
        }

        ImGui::Spacing();

        if (ImGui::Button(MENU_AUTO("Reset Accent Color")))
        {
            config->MenuAccentColorR.reset();
            config->MenuAccentColorG.reset();
            config->MenuAccentColorB.reset();
            ApplyThemeStyle();
        }

        ImGui::Spacing();

        ImGui::SeparatorText(MENU_AUTO("Background Colour"));

        ImGui::Text(MENU_AUTO("Presets:"));
        ImGui::SameLine(0.0f, 6.0f);

        color = colorBlue;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Blue##2")))
        {
            ImGui::PopStyleColor(3);

            config->MenuBGColorR = color.x;
            config->MenuBGColorG = color.y;
            config->MenuBGColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorTeal;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Teal##2")))
        {
            ImGui::PopStyleColor(3);

            config->MenuBGColorR = color.x;
            config->MenuBGColorG = color.y;
            config->MenuBGColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorGray;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Gray##2")))
        {
            ImGui::PopStyleColor(3);

            config->MenuBGColorR = color.x;
            config->MenuBGColorG = color.y;
            config->MenuBGColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorYellow;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Yellow##2")))
        {
            ImGui::PopStyleColor(3);

            config->MenuBGColorR = color.x;
            config->MenuBGColorG = color.y;
            config->MenuBGColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorGreen;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Green##2")))
        {
            ImGui::PopStyleColor(3);

            config->MenuBGColorR = color.x;
            config->MenuBGColorG = color.y;
            config->MenuBGColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorRed;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Red##2")))
        {
            ImGui::PopStyleColor(3);

            config->MenuBGColorR = color.x;
            config->MenuBGColorG = color.y;
            config->MenuBGColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorOrange;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Orange##2")))
        {
            ImGui::PopStyleColor(3);

            config->MenuBGColorR = color.x;
            config->MenuBGColorG = color.y;
            config->MenuBGColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        ImGui::SameLine(0.0f, 6.0f);

        color = colorPurple;
        ImGui::PushStyleColor(ImGuiCol_Button, AccentSoft(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, AccentMed(color));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, AccentStrong(color));

        if (ImGui::Button(MENU_AUTO("Purple##2")))
        {
            ImGui::PopStyleColor(3);

            config->MenuBGColorR = color.x;
            config->MenuBGColorG = color.y;
            config->MenuBGColorB = color.z;
            ApplyThemeStyle();
        }
        else
        {
            ImGui::PopStyleColor(3);
        }

        float bgColor[3] = { config->MenuBGColorR.value_or_default(), config->MenuBGColorG.value_or_default(),
                             config->MenuBGColorB.value_or_default() };

        if (ImGui::ColorEdit3(MENU_AUTO("Custom BG Colour"), bgColor))
        {
            config->MenuBGColorR = bgColor[0];
            config->MenuBGColorG = bgColor[1];
            config->MenuBGColorB = bgColor[2];
            ApplyThemeStyle();
        }

        ImGui::Spacing();

        auto alpha = config->MenuBGColorA.value_or_default();
        if (ImGui::SliderFloat(MENU_AUTO("Background Alpha"), &alpha, 0.0f, 1.0f))
        {
            config->MenuBGColorA = alpha;
            ApplyThemeStyle();
        }

        ImGui::Spacing();

        if (ImGui::Button(MENU_AUTO("Reset BG Colour")))
        {
            config->MenuBGColorR.reset();
            config->MenuBGColorG.reset();
            config->MenuBGColorB.reset();
            config->MenuBGColorA.reset();
            ApplyThemeStyle();
        }

        ImGui::Spacing();
    }
}

void MenuCommon::RenderFpsOverlaySettings(RenderMenuContext& ctx)
{
    auto config = ctx.config;

    // FPS OVERLAY -----------------------------
    ImGui::Spacing();
    if (auto ch = ScopedCollapsingHeader("FPS Overlay"); ch.IsHeaderOpen())
    {
        ScopedIndent indent {};
        ImGui::Spacing();

        bool fpsEnabled = config->ShowFps.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("FPS Overlay Enabled"), &fpsEnabled))
            config->ShowFps = fpsEnabled;

        ImGui::SameLine(0.0f, 6.0f);

        bool fpsHorizontal = config->FpsOverlayHorizontal.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Horizontal"), &fpsHorizontal))
            config->FpsOverlayHorizontal = fpsHorizontal;

        const char* fpsPosition[] = { "Top Left", "Top Right", "Bottom Left", "Bottom Right" };
        const char* selectedPosition = fpsPosition[config->FpsOverlayPosition.value_or_default()];

        if (ImGui::BeginCombo(MENU_AUTO("Overlay Position"), MENU_AUTO(selectedPosition)))
        {
            for (int n = 0; n < std::size(fpsPosition); n++)
            {
                if (ImGui::Selectable(MENU_AUTO(fpsPosition[n]), (config->FpsOverlayPosition.value_or_default() == n)))
                    config->FpsOverlayPosition = (FpsOverlayPos) n;
            }

            ImGui::EndCombo();
        }

        const char* fpsType[] = { "Just FPS", "Simple",       "Detailed",      "Detailed + Graph",
                                  "Full",     "Full + Graph", "Reflex timings" };
        const char* selectedType = fpsType[config->FpsOverlayType.value_or_default()];

        if (ImGui::BeginCombo(MENU_AUTO("Overlay Type"), MENU_AUTO(selectedType)))
        {
            for (int n = 0; n < std::size(fpsType); n++)
            {
                if (ImGui::Selectable(MENU_AUTO(fpsType[n]), (config->FpsOverlayType.value_or_default() == n)))
                    config->FpsOverlayType = (FpsOverlay) n;
            }

            ImGui::EndCombo();
        }

        float fpsAlpha = config->FpsOverlayAlpha.value_or_default();
        if (ImGui::SliderFloat(MENU_AUTO("Background Alpha"), &fpsAlpha, 0.0f, 1.0f, "%.2f"))
            config->FpsOverlayAlpha = fpsAlpha;

        const char* options[] = { "Same as menu", "0.5", "0.6", "0.7", "0.8", "0.9", "1.0", "1.1", "1.2",
                                  "1.3",          "1.4", "1.5", "1.6", "1.7", "1.8", "1.9", "2.0" };
        int currentIndex = std::max(((int) (config->FpsScale.value_or(0.0f) * 10.0f)) - 4, 0);
        float values[] = { 0.0f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f,
                           1.3f, 1.4f, 1.5f, 1.6f, 1.7f, 1.8f, 1.9f, 2.0f };

        if (ImGui::SliderInt(MENU_AUTO("Scale"), &currentIndex, 0, IM_ARRAYSIZE(options) - 1, MENU_AUTO(options[currentIndex]),
                             ImGuiSliderFlags_ClampOnInput))
        {
            if (currentIndex == 0)
                config->FpsScale.reset();
            else
                config->FpsScale = values[currentIndex];
        }

        bool useTheme = config->OverlaysUseTheme.value_or_default();
        if (ImGui::Checkbox(MENU_AUTO("Use Theme Colors"), &useTheme))
            config->OverlaysUseTheme = useTheme;
    }
}

void MenuCommon::RenderUpscalerInputsSettings(RenderMenuContext& ctx)
{
    auto config = ctx.config;
    auto& currentFeature = ctx.currentFeature;

    // UPSCALER INPUTS -----------------------------
    ImGui::Spacing();
    auto uiStateOpen = currentFeature == nullptr || currentFeature->IsFrozen();
    if (auto ch = ScopedCollapsingHeader("Upscaler Inputs", uiStateOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        ch.IsHeaderOpen())
    {
        ScopedIndent indent {};
        ImGui::Spacing();

        ImGui::SeparatorText(MENU_TEXT("Input providers", u8"\u8F93\u5165\u63D0\u4F9B\u5668"));

        bool enableDlss = config->EnableDlssInputs.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Enable DLSS inputs", u8"\u542F\u7528\u0020DLSS\u8F93\u5165"), &enableDlss))
            config->EnableDlssInputs = enableDlss;

        ImGui::SameLine(0.0f, 8.0f);
        bool enableXeS = config->EnableXeSSInputs.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Enable XeSS inputs", u8"\u542F\u7528\u0020XeSS\u8F93\u5165"), &enableXeS))
            config->EnableXeSSInputs = enableXeS;

        bool enableFsr2 = config->EnableFsr2Inputs.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Enable FSR2 inputs", u8"\u542F\u7528\u0020FSR2\u8F93\u5165"), &enableFsr2))
            config->EnableFsr2Inputs = enableFsr2;

        ImGui::SameLine(0.0f, 8.0f);
        bool enableFsr3 = config->EnableFsr3Inputs.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Enable FSR3 inputs", u8"\u542F\u7528\u0020FSR3\u8F93\u5165"), &enableFsr3))
            config->EnableFsr3Inputs = enableFsr3;

        bool enableFfx = config->EnableFfxInputs.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Enable FFX inputs", u8"\u542F\u7528\u0020FFX\u8F93\u5165"), &enableFfx))
            config->EnableFfxInputs = enableFfx;

        ImGui::SameLine(0.0f, 8.0f);
        bool hotSwap = config->EnableHotSwapping.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Enable hot swapping", u8"\u542F\u7528\u70ED\u5207\u6362"), &hotSwap))
            config->EnableHotSwapping = hotSwap;

        ShowTooltip("Provider enable switches and hot swapping are startup settings; save and restart the game after changing them.");

        ImGui::SeparatorText(MENU_TEXT("Bridge input sources", u8"\u6865\u63A5\u8F93\u5165\u6765\u6E90"));
        bool fsr2Dx11Inputs = config->UseFsr2Dx11Inputs.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Use FSR2 DX11 inputs", u8"\u4F7F\u7528\u0020FSR2\u0020DX11\u8F93\u5165"), &fsr2Dx11Inputs))
            config->UseFsr2Dx11Inputs = fsr2Dx11Inputs;

        ImGui::SameLine(0.0f, 8.0f);
        bool fsr2VulkanInputs = config->UseFsr2VulkanInputs.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Use FSR2 Vulkan inputs", u8"\u4F7F\u7528\u0020FSR2\u0020Vulkan\u8F93\u5165"), &fsr2VulkanInputs))
            config->UseFsr2VulkanInputs = fsr2VulkanInputs;
        ShowTooltip("These bridge-specific paths are startup settings; save and restart the game after changing them.");

        if (config->EnableFsr2Inputs.value_or_default())
        {
            bool fsr2Inputs = config->UseFsr2Inputs.value_or_default();
            bool fsr2Pattern = config->Fsr2Pattern.value_or_default();

            if (ImGui::Checkbox(MENU_AUTO("Use Fsr2 Inputs"), &fsr2Inputs))
                config->UseFsr2Inputs = fsr2Inputs;

            if (ImGui::Checkbox(MENU_AUTO("Use Fsr2 Pattern Matching"), &fsr2Pattern))
                config->Fsr2Pattern = fsr2Pattern;
            ShowTooltip("This setting will become active on next boot!");
        }

        if (config->EnableFsr3Inputs.value_or_default())
        {
            bool fsr3Inputs = config->UseFsr3Inputs.value_or_default();
            bool fsr3Pattern = config->Fsr3Pattern.value_or_default();

            if (ImGui::Checkbox(MENU_AUTO("Use Fsr3 Inputs"), &fsr3Inputs))
                config->UseFsr3Inputs = fsr3Inputs;

            if (ImGui::Checkbox(MENU_AUTO("Use Fsr3 Pattern Matching"), &fsr3Pattern))
                config->Fsr3Pattern = fsr3Pattern;
            ShowTooltip("This setting will become active on next boot!");
        }

        if (config->EnableFfxInputs.value_or_default())
        {
            bool ffxInputs = config->UseFfxInputs.value_or_default();

            if (ImGui::Checkbox(MENU_AUTO("Use Ffx Inputs"), &ffxInputs))
                config->UseFfxInputs = ffxInputs;
        }
    }
}

void MenuCommon::RenderApiAndTextureSettings(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& currentFeature = ctx.currentFeature;
    auto& menuResScale = ctx.menuResScale;

    // DX11 & DX12 -----------------------------
    if (state.swapchainApi != Vulkan)
    {
        // V-SYNC -----------------------------
        ImGui::Spacing();
        if (auto ch = ScopedCollapsingHeader("V-Sync Settings"); ch.IsHeaderOpen())
        {
            ScopedIndent indent {};
            ImGui::Spacing();

            auto forceVsyncOn = config->ForceVsync.has_value() && config->ForceVsync.value();
            auto forceVsyncOff = config->ForceVsync.has_value() && !config->ForceVsync.value();
            bool vsyncChanged = false;

            if (ImGui::Checkbox(MENU_AUTO("V-Sync On"), &forceVsyncOn))
            {
                if (forceVsyncOn)
                {
                    config->ForceVsync = true;
                    vsyncChanged = true;
                }
                else
                {
                    config->ForceVsync.reset();
                    vsyncChanged = true;
                }
            }
            ImGui::SameLine(0.0f, 16.0f);

            if (ImGui::Checkbox(MENU_AUTO("V-Sync Off"), &forceVsyncOff))
            {
                if (forceVsyncOff)
                {
                    config->ForceVsync = false;
                    vsyncChanged = true;
                }
                else
                {
                    config->ForceVsync.reset();
                    vsyncChanged = true;
                }
            }
            ImGui::SameLine(0.0f, 16.0f);

            ImGui::BeginDisabled(!forceVsyncOn);

            ImGui::PushItemWidth(50.0f * menuResScale);

            auto vsyncBuf = StrFmt("%d", config->VsyncInterval.value_or_default());
            if (ImGui::BeginCombo(MENU_AUTO("Sync Int."), vsyncBuf.c_str()))
            {
                if (ImGui::Selectable("0", config->VsyncInterval.value_or_default() == 0))
                {
                    config->VsyncInterval = 0;
                    vsyncChanged = true;
                }

                if (ImGui::Selectable("1", config->VsyncInterval.value_or_default() == 1))
                {
                    config->VsyncInterval = 1;
                    vsyncChanged = true;
                }

                if (ImGui::Selectable("2", config->VsyncInterval.value_or_default() == 2))
                {
                    config->VsyncInterval = 2;
                    vsyncChanged = true;
                }

                if (ImGui::Selectable("3", config->VsyncInterval.value_or_default() == 3))
                {
                    config->VsyncInterval = 3;
                    vsyncChanged = true;
                }

                ImGui::EndCombo();
            }
            ImGui::PopItemWidth();

            ShowHelpMarker("Controls the DXGI Present sync interval, which determines how\n"
                           "the swap chain waits for vertical refresh.\n\n"
                           "0  = Present immediately, no VSync wait.\n"
                           "1  = Sync to every refresh, normal VSync.\n"
                           "2+ = Present every N refreshes, reducing effective frame rate.\n\n"
                           "Higher values can reduce tearing but may increase latency and cap FPS.\n"
                           "For most games, use 0 for lowest latency or 1 for normal VSync.");

            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 16.0f);

            if (ImGui::Button(MENU_AUTO("Reset##10")))
            {
                config->ForceVsync.reset();
                vsyncChanged = true;
            }

            ShowHelpMarker("Force V-Sync On/Off & Sync Interval options");

            if (vsyncChanged && state.activeFgOutput == FGOutput::XeFG && state.currentFG != nullptr)
            {
                // To prevent XeLL issues
                LOG_DEBUG("V-Sync change detected, forcing XeFG reset");
                state.WAR_xefgRequestFGToggle = true;
            }
        }

        // MIPMAP BIAS & Anisotropy -----------------------------
        ImGui::Spacing();
        if (auto ch = ScopedCollapsingHeader("Mipmap Bias", (currentFeature == nullptr || currentFeature->IsFrozen())
                                                                ? ImGuiTreeNodeFlags_DefaultOpen
                                                                : 0);
            ch.IsHeaderOpen())
        {
            ScopedIndent indent {};
            ImGui::Spacing();
            if (config->MipmapBiasOverride.has_value() && _mipBias == 0.0f)
                _mipBias = config->MipmapBiasOverride.value();

            ImGui::SliderFloat(MENU_AUTO("Mipmap Bias##2"), &_mipBias, -15.0f, 15.0f, "%.6f");
            ShowHelpMarker("Can help with blurry textures in broken games\n"
                           "Negative values will make textures sharper\n"
                           "Positive values will make textures more blurry\n\n"
                           "Has a small performance impact");

            ImGui::BeginDisabled(!config->MipmapBiasOverride.has_value());
            {
                ImGui::BeginDisabled(config->MipmapBiasScaleOverride.has_value() &&
                                     config->MipmapBiasScaleOverride.value());
                {
                    bool mbFixed = config->MipmapBiasFixedOverride.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("MB Fixed Override"), &mbFixed))
                    {
                        config->MipmapBiasScaleOverride.reset();
                        config->MipmapBiasFixedOverride = mbFixed;
                    }

                    ShowHelpMarker("Apply same override value to all textures");
                }
                ImGui::EndDisabled();

                ImGui::SameLine(0.0f, 6.0f);

                ImGui::BeginDisabled(config->MipmapBiasFixedOverride.has_value() &&
                                     config->MipmapBiasFixedOverride.value());
                {
                    bool mbScale = config->MipmapBiasScaleOverride.value_or_default();
                    if (ImGui::Checkbox(MENU_AUTO("MB Scale Override"), &mbScale))
                    {
                        config->MipmapBiasFixedOverride.reset();
                        config->MipmapBiasScaleOverride = mbScale;
                    }

                    ShowHelpMarker("Apply override value as scale multiplier\n"
                                   "When using scale mode, please use positive\n"
                                   "override values to increase sharpness!");
                }
                ImGui::EndDisabled();

                bool mbAll = config->MipmapBiasOverrideAll.value_or_default();
                if (ImGui::Checkbox(MENU_AUTO("MB Override All Textures"), &mbAll))
                    config->MipmapBiasOverrideAll = mbAll;

                ShowHelpMarker("Override all textures mipmap values\n"
                               "Normally OptiScaler only overrides\n"
                               "below zero mipmap values!");
            }
            ImGui::EndDisabled();

            ImGui::BeginDisabled(config->MipmapBiasOverride.has_value() &&
                                 config->MipmapBiasOverride.value() == _mipBias);
            {
                if (ImGui::Button(MENU_AUTO("Set")))
                {
                    config->MipmapBiasOverride = _mipBias;
                    state.lastMipBias = 100.0f;
                    state.lastMipBiasMax = -100.0f;
                }
            }
            ImGui::EndDisabled();

            ImGui::SameLine(0.0f, 6.0f);

            ImGui::BeginDisabled(!config->MipmapBiasOverride.has_value());
            {
                if (ImGui::Button(MENU_AUTO("Reset")))
                {
                    config->MipmapBiasOverride.reset();
                    _mipBias = 0.0f;
                    state.lastMipBias = 100.0f;
                    state.lastMipBiasMax = -100.0f;
                }
            }
            ImGui::EndDisabled();

            if (currentFeature != nullptr && !currentFeature->IsFrozen())
            {
                ImGui::SameLine(0.0f, 6.0f);

                if (ImGui::Button(MENU_AUTO("Calculate Mipmap Bias")))
                    _showMipmapCalcWindow = true;
            }

            if (config->MipmapBiasOverride.has_value())
            {
                if (config->MipmapBiasFixedOverride.value_or_default())
                {
                    ImGui::Text(MENU_AUTO("Current : %.3f / %.3f, Target: %.3f"), state.lastMipBias, state.lastMipBiasMax,
                                config->MipmapBiasOverride.value());
                }
                else if (config->MipmapBiasScaleOverride.value_or_default())
                {
                    ImGui::Text(MENU_AUTO("Current : %.3f / %.3f, Target: Base * %.3f"), state.lastMipBias, state.lastMipBiasMax,
                                config->MipmapBiasOverride.value());
                }
                else
                {
                    ImGui::Text(MENU_AUTO("Current : %.3f / %.3f, Target: Base + %.3f"), state.lastMipBias, state.lastMipBiasMax,
                                config->MipmapBiasOverride.value());
                }
            }
            else
            {
                ImGui::Text(MENU_AUTO("Current : %.3f / %.3f"), state.lastMipBias, state.lastMipBiasMax);
            }

            ImGui::Text(MENU_AUTO("Will be applied after RESOLUTION/PRESET change !!!"));
        }

        ImGui::Spacing();
        if (auto ch = ScopedCollapsingHeader(
                "Anisotropic Filtering",
                (currentFeature == nullptr || currentFeature->IsFrozen()) ? ImGuiTreeNodeFlags_DefaultOpen : 0);
            ch.IsHeaderOpen())
        {
            ScopedIndent indent {};
            ImGui::Spacing();
            ImGui::PushItemWidth(65.0f * menuResScale);

            auto selectedAF =
                config->AnisotropyOverride.has_value() ? std::to_string(config->AnisotropyOverride.value()) : "Auto";
            if (ImGui::BeginCombo(MENU_AUTO("Force Anisotropic Filtering"), selectedAF.c_str()))
            {
                if (ImGui::Selectable(MENU_AUTO("Auto"), !config->AnisotropyOverride.has_value()))
                    config->AnisotropyOverride.reset();

                if (ImGui::Selectable("1", config->AnisotropyOverride.value_or(0) == 1))
                    config->AnisotropyOverride = 1;

                if (ImGui::Selectable("2", config->AnisotropyOverride.value_or(0) == 2))
                    config->AnisotropyOverride = 2;

                if (ImGui::Selectable("4", config->AnisotropyOverride.value_or(0) == 4))
                    config->AnisotropyOverride = 4;

                if (ImGui::Selectable("8", config->AnisotropyOverride.value_or(0) == 8))
                    config->AnisotropyOverride = 8;

                if (ImGui::Selectable("16", config->AnisotropyOverride.value_or(0) == 16))
                    config->AnisotropyOverride = 16;

                ImGui::EndCombo();
            }

            ImGui::PopItemWidth();

            bool afComp = config->AnisotropyModifyComp.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Modify Compare"), &afComp))
                config->AnisotropyModifyComp = afComp;

            ShowHelpMarker("Update comparison filters");

            ImGui::SameLine(0.0f, 6.0f);

            bool afMinMax = config->AnisotropyModifyMinMax.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Modify Min/Max"), &afMinMax))
                config->AnisotropyModifyMinMax = afMinMax;

            ShowHelpMarker("Update min/max filters");

            bool afSkipPoint = config->AnisotropySkipPointFilter.value_or_default();
            if (ImGui::Checkbox(MENU_AUTO("Skip Point Filters"), &afSkipPoint))
                config->AnisotropySkipPointFilter = afSkipPoint;

            ShowHelpMarker("Skip updating of point filters");

            ImGui::Text(MENU_AUTO("Will might be applied after RESOLUTION/PRESET change !!!"));
        }
    }
}

void MenuCommon::RenderKeybindSettings(RenderMenuContext& ctx)
{
    auto config = ctx.config;

    ImGui::Spacing();
    if (auto ch = ScopedCollapsingHeader("Keybinds"); ch.IsHeaderOpen())
    {
        ScopedIndent indent {};
        ImGui::Spacing();

        ImGui::Text(MENU_AUTO("Key combinations are currently NOT supported!"));
        ImGui::Text(MENU_AUTO("Escape to cancel, Backspace to unbind"));
        ImGui::Spacing();

        static auto menu = Keybind("Menu", 10);
        static auto fpsOverlay = Keybind("FPS Overlay", 11);
        static auto fpsOverlayCycle = Keybind("FPS Overlay Cycle", 12);
        static auto fgEnable = Keybind("Frame Generation", 13);
        static auto dlssNrToggle = Keybind("Neural Rendering", 14);

        menu.Render(config->ShortcutKey);
        fpsOverlay.Render(config->FpsShortcutKey);
        fpsOverlayCycle.Render(config->FpsCycleShortcutKey);
        fgEnable.Render(config->FGShortcutKey);
        dlssNrToggle.Render(config->DlssNrToggleKey);
    }
}

void MenuCommon::RenderTelemetryDashboard(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto currentFeature = ctx.currentFeature;
    const float menuResScale = ctx.menuResScale;

    const float fps = (ctx.frameRate > 0.0 && std::isfinite(ctx.frameRate)) ? (float) ctx.frameRate : 0.0f;
    const float frameTime = (ctx.frameTime > 0.0 && std::isfinite(ctx.frameTime)) ? (float) ctx.frameTime : 0.0f;

    float upscaleTime = 0.0f;
    if (!state.upscaleTimes.empty() && std::isfinite(state.upscaleTimes.back()))
        upscaleTime = static_cast<float>(state.upscaleTimes.back());

    float nrTime = 0.0f;
    auto nrGpuTime = ActiveNrGpuTime();
    if (nrGpuTime.has_value() && std::isfinite(nrGpuTime.value()))
        nrTime = static_cast<float>(nrGpuTime.value());

    const float totalUpscaleTime = upscaleTime + nrTime;

    float scaleRatio = 1.0f;
    uint32_t renderW = 0, renderH = 0, targetW = 0, targetH = 0;
    const bool featureValid = (currentFeature != nullptr && !currentFeature->IsFrozen());
    if (featureValid)
    {
        renderW = currentFeature->RenderWidth();
        renderH = currentFeature->RenderHeight();
        targetW = currentFeature->TargetWidth();
        targetH = currentFeature->TargetHeight();
        if (renderW > 0 && targetW > 0)
            scaleRatio = (float) targetW / (float) renderW;
    }

    ImGui::Spacing();

    const float cardHeight = 104.0f * menuResScale;
    const float dialRadius = 30.0f * menuResScale;
    const float strokeThickness = 5.0f * menuResScale;

    if (ImGui::BeginTable("telemetry_dashboard", 4, ImGuiTableFlags_SizingStretchSame))
    {
        // --- 仪表盘 1: 实时 FPS 速度计 ---
        ImGui::TableNextColumn();
        {
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            float availWidth = ImGui::GetContentRegionAvail().x;
            if (availWidth < 120.0f * menuResScale)
                availWidth = 120.0f * menuResScale;
            ImVec2 p1 = ImVec2(p0.x + availWidth, p0.y + cardHeight);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(p0, p1, IM_COL32(18, 22, 30, 230), 8.0f * menuResScale);
            drawList->AddRect(p0, p1, IM_COL32(45, 58, 78, 200), 8.0f * menuResScale, 0, 1.2f);

            const char* title = MENU_TEXT("FPS SPEEDOMETER", u8"FPS \u901F\u5EA6\u8BA1");
            drawList->AddText(ImVec2(p0.x + 8.0f * menuResScale, p0.y + 6.0f * menuResScale),
                              IM_COL32(130, 160, 200, 230), title);

            const ImVec2 center = ImVec2(p0.x + availWidth * 0.5f, p0.y + 56.0f * menuResScale);
            const float startAngle = 2.35619449f; // 135 deg
            const float endAngle = 7.06858347f;   // 405 deg
            const float totalSpan = endAngle - startAngle;

            drawList->PathArcTo(center, dialRadius, startAngle, endAngle, 32);
            drawList->PathStroke(IM_COL32(35, 45, 62, 180), 0, strokeThickness);

            for (int i = 0; i <= 4; ++i)
            {
                float tickAngle = startAngle + totalSpan * (i / 4.0f);
                ImVec2 t1 = ImVec2(center.x + cosf(tickAngle) * (dialRadius - 7.0f * menuResScale),
                                   center.y + sinf(tickAngle) * (dialRadius - 7.0f * menuResScale));
                ImVec2 t2 = ImVec2(center.x + cosf(tickAngle) * (dialRadius - 3.0f * menuResScale),
                                   center.y + sinf(tickAngle) * (dialRadius - 3.0f * menuResScale));
                drawList->AddLine(t1, t2, IM_COL32(75, 95, 125, 200), 1.0f);
            }

            const float maxFps = (fps > 165.0f) ? (fps > 240.0f ? 360.0f : 240.0f) : 165.0f;
            const float progress = std::clamp(fps / maxFps, 0.0f, 1.0f);
            const float currentAngle = startAngle + totalSpan * progress;

            ImU32 arcColor;
            if (fps >= 120.0f)
                arcColor = IM_COL32(0, 230, 255, 255);
            else if (fps >= 60.0f)
                arcColor = IM_COL32(46, 213, 115, 255);
            else if (fps >= 40.0f)
                arcColor = IM_COL32(255, 171, 0, 255);
            else
                arcColor = IM_COL32(255, 71, 87, 255);

            if (progress > 0.005f)
            {
                drawList->PathArcTo(center, dialRadius, startAngle, currentAngle, 32);
                drawList->PathStroke(arcColor, 0, strokeThickness);

                ImVec2 tip = ImVec2(center.x + cosf(currentAngle) * dialRadius,
                                    center.y + sinf(currentAngle) * dialRadius);
                drawList->AddCircleFilled(tip, 4.0f * menuResScale, (arcColor & 0x00FFFFFF) | 0x66000000);
                drawList->AddCircleFilled(tip, 2.0f * menuResScale, IM_COL32(255, 255, 255, 255));
            }

            char fpsBuf[16];
            snprintf(fpsBuf, sizeof(fpsBuf), "%d", (int) std::round(fps));
            ImVec2 fpsTextSize = ImGui::CalcTextSize(fpsBuf);
            drawList->AddText(ImVec2(center.x - fpsTextSize.x * 0.5f, center.y - fpsTextSize.y * 0.65f),
                              IM_COL32(255, 255, 255, 255), fpsBuf);

            char ftBuf[32];
            snprintf(ftBuf, sizeof(ftBuf), "%.1f ms", frameTime);
            ImVec2 ftTextSize = ImGui::CalcTextSize(ftBuf);
            drawList->AddText(ImVec2(center.x - ftTextSize.x * 0.5f, p1.y - 18.0f * menuResScale),
                              IM_COL32(160, 185, 215, 230), ftBuf);

            ImGui::Dummy(ImVec2(availWidth, cardHeight));
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s: %.2f FPS\n%s: %.2f ms\n%s: %d FPS",
                                  MENU_TEXT("Instant Framerate", u8"\u77AC\u65F6\u5E27\u7387"), fps,
                                  MENU_TEXT("Frametime", u8"\u5E27\u8017\u65F6"), frameTime,
                                  MENU_TEXT("Target Scale", u8"\u8868\u76D8\u4E0A\u9650"), (int) maxFps);
            }
        }

        // --- 仪表盘 2: 管线延迟与耗时双轨仪表 ---
        ImGui::TableNextColumn();
        {
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            float availWidth = ImGui::GetContentRegionAvail().x;
            if (availWidth < 120.0f * menuResScale)
                availWidth = 120.0f * menuResScale;
            ImVec2 p1 = ImVec2(p0.x + availWidth, p0.y + cardHeight);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(p0, p1, IM_COL32(18, 22, 30, 230), 8.0f * menuResScale);
            drawList->AddRect(p0, p1, IM_COL32(45, 58, 78, 200), 8.0f * menuResScale, 0, 1.2f);

            const char* title = MENU_TEXT("PIPELINE & LATENCY", u8"\u7BA1\u7EBF\u4E0E\u8D85\u5206\u8017\u65F6");
            drawList->AddText(ImVec2(p0.x + 8.0f * menuResScale, p0.y + 6.0f * menuResScale),
                              IM_COL32(130, 160, 200, 230), title);

            const ImVec2 center = ImVec2(p0.x + availWidth * 0.5f, p0.y + 56.0f * menuResScale);
            const float startAngle = 2.35619449f;
            const float endAngle = 7.06858347f;
            const float totalSpan = endAngle - startAngle;

            const float ftProgress = std::clamp(frameTime / 33.33f, 0.0f, 1.0f);
            drawList->PathArcTo(center, dialRadius, startAngle, endAngle, 32);
            drawList->PathStroke(IM_COL32(35, 45, 62, 180), 0, strokeThickness);

            ImU32 ftColor = frameTime <= 8.33f ? IM_COL32(0, 230, 255, 255) :
                            (frameTime <= 16.67f ? IM_COL32(46, 213, 115, 255) :
                            (frameTime <= 33.33f ? IM_COL32(255, 171, 0, 255) : IM_COL32(255, 71, 87, 255)));

            if (ftProgress > 0.005f)
            {
                drawList->PathArcTo(center, dialRadius, startAngle, startAngle + totalSpan * ftProgress, 32);
                drawList->PathStroke(ftColor, 0, strokeThickness);
            }

            const float innerRadius = dialRadius - 7.5f * menuResScale;
            drawList->PathArcTo(center, innerRadius, startAngle, endAngle, 24);
            drawList->PathStroke(IM_COL32(28, 35, 48, 160), 0, 3.0f * menuResScale);

            const float workProgress = std::clamp(totalUpscaleTime / 16.67f, 0.0f, 1.0f);
            if (workProgress > 0.005f)
            {
                drawList->PathArcTo(center, innerRadius, startAngle, startAngle + totalSpan * workProgress, 24);
                drawList->PathStroke(IM_COL32(170, 85, 255, 255), 0, 3.0f * menuResScale);
            }

            char workBuf[16];
            snprintf(workBuf, sizeof(workBuf), "%.1f", totalUpscaleTime);
            ImVec2 workTextSize = ImGui::CalcTextSize(workBuf);
            drawList->AddText(ImVec2(center.x - workTextSize.x * 0.5f, center.y - workTextSize.y * 0.65f),
                              IM_COL32(215, 160, 255, 255), workBuf);

            char detBuf[48];
            snprintf(detBuf, sizeof(detBuf), "UP:%.1f|NR:%.1fms", upscaleTime, nrTime);
            ImVec2 detTextSize = ImGui::CalcTextSize(detBuf);
            drawList->AddText(ImVec2(center.x - detTextSize.x * 0.5f, p1.y - 18.0f * menuResScale),
                              IM_COL32(160, 185, 215, 230), detBuf);

            ImGui::Dummy(ImVec2(availWidth, cardHeight));
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s: %.2f ms\n%s: %.2f ms\n%s: %.2f ms\n%s: %.1f%%",
                                  MENU_TEXT("Total FrameTime", u8"\u603B\u5E27\u8017\u65F6"), frameTime,
                                  MENU_TEXT("Upscaler Pass", u8"\u8D85\u5206\u5904\u7406"), upscaleTime,
                                  MENU_TEXT("Neural Rendering", u8"\u795E\u7ECF\u6E32\u67D3"), nrTime,
                                  MENU_TEXT("Pipeline Load", u8"\u8D85\u5206\u7BA1\u7EBF\u5360\u6BD4"),
                                  frameTime > 0.0f ? (totalUpscaleTime / frameTime) * 100.0f : 0.0f);
            }
        }

        // --- 仪表盘 3: 超分辨率放大倍率仪表 ---
        ImGui::TableNextColumn();
        {
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            float availWidth = ImGui::GetContentRegionAvail().x;
            if (availWidth < 120.0f * menuResScale)
                availWidth = 120.0f * menuResScale;
            ImVec2 p1 = ImVec2(p0.x + availWidth, p0.y + cardHeight);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(p0, p1, IM_COL32(18, 22, 30, 230), 8.0f * menuResScale);
            drawList->AddRect(p0, p1, IM_COL32(45, 58, 78, 200), 8.0f * menuResScale, 0, 1.2f);

            const char* title = MENU_TEXT("SCALE RATIO", u8"\u8D85\u5206\u500D\u7387\u4E0E\u89E3\u6790\u5EA6");
            drawList->AddText(ImVec2(p0.x + 8.0f * menuResScale, p0.y + 6.0f * menuResScale),
                              IM_COL32(130, 160, 200, 230), title);

            const ImVec2 center = ImVec2(p0.x + availWidth * 0.5f, p0.y + 56.0f * menuResScale);
            const float startAngle = 2.35619449f;
            const float endAngle = 7.06858347f;
            const float totalSpan = endAngle - startAngle;

            drawList->PathArcTo(center, dialRadius, startAngle, endAngle, 32);
            drawList->PathStroke(IM_COL32(35, 45, 62, 180), 0, strokeThickness);

            const float ratioNorm = std::clamp((scaleRatio - 1.0f) / 2.0f, 0.0f, 1.0f);
            const float currentAngle = startAngle + totalSpan * ratioNorm;

            ImU32 ratioColor;
            const char* presetName = "CUSTOM";
            if (scaleRatio <= 1.05f) {
                ratioColor = IM_COL32(185, 115, 255, 255);
                presetName = "DLAA 1.0X";
            } else if (scaleRatio <= 1.35f) {
                ratioColor = IM_COL32(65, 160, 255, 255);
                presetName = "ULTRA Q";
            } else if (scaleRatio <= 1.55f) {
                ratioColor = IM_COL32(40, 220, 160, 255);
                presetName = "QUALITY";
            } else if (scaleRatio <= 1.75f) {
                ratioColor = IM_COL32(250, 190, 45, 255);
                presetName = "BALANCED";
            } else if (scaleRatio <= 2.05f) {
                ratioColor = IM_COL32(255, 130, 45, 255);
                presetName = "PERF";
            } else {
                ratioColor = IM_COL32(255, 80, 140, 255);
                presetName = "ULTRA PERF";
            }

            drawList->PathArcTo(center, dialRadius, startAngle, currentAngle, 32);
            drawList->PathStroke(ratioColor, 0, strokeThickness);

            ImVec2 tip = ImVec2(center.x + cosf(currentAngle) * dialRadius,
                                center.y + sinf(currentAngle) * dialRadius);
            drawList->AddCircleFilled(tip, 4.0f * menuResScale, (ratioColor & 0x00FFFFFF) | 0x66000000);
            drawList->AddCircleFilled(tip, 2.0f * menuResScale, IM_COL32(255, 255, 255, 255));

            char ratioBuf[16];
            snprintf(ratioBuf, sizeof(ratioBuf), "%.2fx", scaleRatio);
            ImVec2 ratioTextSize = ImGui::CalcTextSize(ratioBuf);
            drawList->AddText(ImVec2(center.x - ratioTextSize.x * 0.5f, center.y - ratioTextSize.y * 0.65f),
                              IM_COL32(255, 255, 255, 255), ratioBuf);

            ImVec2 pNameSize = ImGui::CalcTextSize(presetName);
            drawList->AddText(ImVec2(center.x - pNameSize.x * 0.5f, p1.y - 18.0f * menuResScale),
                              ratioColor, presetName);

            ImGui::Dummy(ImVec2(availWidth, cardHeight));
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s: %.2fx (%s)\n%s: %dx%d\n%s: %dx%d",
                                  MENU_TEXT("Scale Multiplier", u8"\u653E\u5927\u500D\u7387"), scaleRatio, presetName,
                                  MENU_TEXT("Render Resolution", u8"\u6E32\u67D3\u5206\u8FA8\u7387"), renderW, renderH,
                                  MENU_TEXT("Target Resolution", u8"\u76EE\u6807\u5206\u8FA8\u7387"), targetW, targetH);
            }
        }

        // --- 仪表盘 4: 管线状态矩阵卡 ---
        ImGui::TableNextColumn();
        {
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            float availWidth = ImGui::GetContentRegionAvail().x;
            if (availWidth < 120.0f * menuResScale)
                availWidth = 120.0f * menuResScale;
            ImVec2 p1 = ImVec2(p0.x + availWidth, p0.y + cardHeight);

            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddRectFilled(p0, p1, IM_COL32(18, 22, 30, 230), 8.0f * menuResScale);
            drawList->AddRect(p0, p1, IM_COL32(45, 58, 78, 200), 8.0f * menuResScale, 0, 1.2f);

            const char* title = MENU_TEXT("PIPELINE MATRIX", u8"\u7BA1\u7EBF\u72B6\u6001\u77E9\u9635");
            drawList->AddText(ImVec2(p0.x + 8.0f * menuResScale, p0.y + 6.0f * menuResScale),
                              IM_COL32(130, 160, 200, 230), title);

            const float rowStartX = p0.x + 12.0f * menuResScale;
            float rowY = p0.y + 25.0f * menuResScale;
            const float rowSpacing = 18.0f * menuResScale;
            const float ledRadius = 3.2f * menuResScale;

            // 1. DLSS 5 (NR)
            bool nrActive = config->DlssNrEnabled.value_or_default();
            ImU32 nrLedColor = nrActive ? IM_COL32(46, 213, 115, 255) : IM_COL32(90, 100, 115, 180);
            drawList->AddCircleFilled(ImVec2(rowStartX, rowY), ledRadius, nrLedColor);
            if (nrActive)
                drawList->AddCircleFilled(ImVec2(rowStartX, rowY), ledRadius * 1.8f, (nrLedColor & 0x00FFFFFF) | 0x44000000);
            const char* nrText = nrActive ? "DLSS 5 (NR): ACTIVE" : "DLSS 5 (NR): OFF";
            drawList->AddText(ImVec2(rowStartX + 10.0f * menuResScale, rowY - 6.0f * menuResScale),
                              nrActive ? IM_COL32(230, 255, 240, 255) : IM_COL32(130, 140, 155, 200), nrText);

            // 2. SR / RR
            rowY += rowSpacing;
            ImU32 srLedColor = IM_COL32(0, 210, 255, 255);
            drawList->AddCircleFilled(ImVec2(rowStartX, rowY), ledRadius, srLedColor);
            drawList->AddCircleFilled(ImVec2(rowStartX, rowY), ledRadius * 1.8f, (srLedColor & 0x00FFFFFF) | 0x44000000);
            std::string srText = "SR: STANDBY";
            if (featureValid)
            {
                if (currentFeature->GetUpscalerType() == Upscaler::DLSSD)
                    srText = "SR/RR: DLSS-RR (RayRecon)";
                else
                    srText = "SR: " + currentFeature->ShortName();
            }
            drawList->AddText(ImVec2(rowStartX + 10.0f * menuResScale, rowY - 6.0f * menuResScale),
                              IM_COL32(220, 245, 255, 255), srText.c_str());

            // 3. MFG
            rowY += rowSpacing;
            bool isNativeDlssgRunning = StreamlineHooks::isNativeDlssgActive() ||
                                       (StreamlineHooks::isNativeDlssgAvailable() && state.dlssgDetectedInterpolationCount > 0);
            bool isOptiFgRunning = (state.activeFgInput != FGInput::NoFG && state.activeFgOutput != FGOutput::NoFG &&
                                    config->FGEnabled.value_or_default());
            bool mfgActive = isNativeDlssgRunning || isOptiFgRunning;

            ImU32 mfgLedColor = mfgActive ? IM_COL32(255, 95, 215, 255) : IM_COL32(90, 100, 115, 180);
            drawList->AddCircleFilled(ImVec2(rowStartX, rowY), ledRadius, mfgLedColor);
            if (mfgActive)
                drawList->AddCircleFilled(ImVec2(rowStartX, rowY), ledRadius * 1.8f, (mfgLedColor & 0x00FFFFFF) | 0x44000000);

            std::string mfgText = "MFG: OFF";
            if (isNativeDlssgRunning)
            {
                int count = state.dlssgDetectedInterpolationCount;
                if (count > 0)
                    mfgText = "MFG: NATIVE (" + std::to_string(count + 1) + "X)";
                else
                    mfgText = "MFG: NATIVE (Active)";
            }
            else if (isOptiFgRunning)
            {
                mfgText = "MFG: OptiFG (Active)";
            }
            else if (StreamlineHooks::isNativeDlssgAvailable())
            {
                mfgText = "MFG: NATIVE (Standby)";
            }
            drawList->AddText(ImVec2(rowStartX + 10.0f * menuResScale, rowY - 6.0f * menuResScale),
                              mfgActive ? IM_COL32(255, 230, 250, 255) : IM_COL32(130, 140, 155, 200), mfgText.c_str());

            // 4. FX
            rowY += rowSpacing;
            bool fxActive = config->FxEnabled.value_or_default();
            ImU32 fxLedColor = fxActive ? IM_COL32(255, 185, 45, 255) : IM_COL32(90, 100, 115, 180);
            drawList->AddCircleFilled(ImVec2(rowStartX, rowY), ledRadius, fxLedColor);
            if (fxActive)
                drawList->AddCircleFilled(ImVec2(rowStartX, rowY), ledRadius * 1.8f, (fxLedColor & 0x00FFFFFF) | 0x44000000);
            const char* fxText = fxActive ? "FX POST: ENHANCED" : "FX: BYPASS";
            drawList->AddText(ImVec2(rowStartX + 10.0f * menuResScale, rowY - 6.0f * menuResScale),
                              fxActive ? IM_COL32(255, 245, 220, 255) : IM_COL32(130, 140, 155, 200), fxText);

            ImGui::Dummy(ImVec2(availWidth, cardHeight));
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s\n%s\n%s\n%s",
                                  nrActive ? "● DLSS 5 Neural Rendering Online" : "○ Neural Rendering Disabled",
                                  (featureValid && currentFeature->GetUpscalerType() == Upscaler::DLSSD) ? "● DLSS Ray Reconstruction Active" : "● Super Resolution Online",
                                  mfgActive ? "● Multi-Frame Generation Active" : "○ Frame Generation Disabled",
                                  fxActive ? "● Post-Processing Effects Filter Active" : "○ Effects Bypass");
            }
        }

        ImGui::EndTable();
    }

    ImGui::Spacing();
}

class ScopedSciFiSection
{
  public:
    ScopedSciFiSection(const char* title, const char* subtitle, const char* badge, ImU32 accentCol, float menuResScale)
        : _menuResScale(menuResScale)
    {
        ImGui::Spacing();
        ImGui::PushID(title);

        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float availW = ImGui::GetContentRegionAvail().x;
        if (availW < 120.0f * menuResScale)
            availW = 120.0f * menuResScale;

        ImDrawList* drawList = ImGui::GetWindowDrawList();

        // 垂直 Accent 色标条 (发光科技柱)
        const float barWidth = 3.5f * menuResScale;
        const float barHeight = 18.0f * menuResScale;
        drawList->AddRectFilled(p0, ImVec2(p0.x + barWidth, p0.y + barHeight), accentCol, 1.5f * menuResScale);

        // 主标题
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + barWidth + 6.0f * menuResScale);
        ImGui::TextColored(ImVec4(0.96f, 0.98f, 1.00f, 1.00f), "%s", title);

        // 副标题 -- dropped when the column is too narrow for it to clear the status badge; the
        // badge is drawn at a fixed right-aligned position and would otherwise overlap the text.
        const bool hasBadge = badge != nullptr && badge[0] != '\0';
        const float badgeReserve = hasBadge ? ImGui::CalcTextSize(badge).x + 20.0f * menuResScale : 0.0f;
        if (subtitle != nullptr && subtitle[0] != '\0')
        {
            const float titleEnd = barWidth + 6.0f * menuResScale + ImGui::CalcTextSize(title).x;
            const float subtitleEnd = titleEnd + 6.0f * menuResScale + ImGui::CalcTextSize(subtitle).x;
            if (subtitleEnd <= availW - badgeReserve)
            {
                ImGui::SameLine(0.0f, 6.0f * menuResScale);
                ImGui::TextColored(ImVec4(0.55f, 0.63f, 0.74f, 0.85f), "%s", subtitle);
            }
        }

        // 右侧状态胶囊 Badge
        if (badge != nullptr && badge[0] != '\0')
        {
            ImVec2 badgeSize = ImGui::CalcTextSize(badge);
            float badgeW = badgeSize.x + 12.0f * menuResScale;
            float badgeH = 18.0f * menuResScale;
            float badgeX = p0.x + availW - badgeW;
            if (badgeX < p0.x + 60.0f * menuResScale)
                badgeX = p0.x + 60.0f * menuResScale;
            float badgeY = p0.y;

            ImU32 badgeBg = (accentCol & 0x00FFFFFF) | 0x24000000;
            drawList->AddRectFilled(ImVec2(badgeX, badgeY), ImVec2(badgeX + badgeW, badgeY + badgeH),
                                    badgeBg, 4.0f * menuResScale);
            drawList->AddRect(ImVec2(badgeX, badgeY), ImVec2(badgeX + badgeW, badgeY + badgeH),
                              accentCol, 4.0f * menuResScale, 0, 1.0f);
            drawList->AddText(ImVec2(badgeX + 6.0f * menuResScale, badgeY + (badgeH - badgeSize.y) * 0.5f),
                              accentCol, badge);
        }

        // 顶部分界光线
        ImGui::Spacing();
        ImVec2 lineP1 = ImVec2(p0.x, ImGui::GetCursorScreenPos().y);
        ImVec2 lineP2 = ImVec2(p0.x + availW, lineP1.y);
        drawList->AddLine(lineP1, lineP2, IM_COL32(45, 60, 80, 110), 1.0f);
        ImGui::Spacing();

        ImGui::Indent(4.0f * menuResScale);
    }

    ~ScopedSciFiSection()
    {
        ImGui::Unindent(4.0f * _menuResScale);
        ImGui::PopID();
        ImGui::Spacing();
    }

  private:
    float _menuResScale;
};

void MenuCommon::RenderMainMenuTable(RenderMenuContext& ctx)
{
    auto config = ctx.config;
    auto& state = ctx.state;
    auto currentFeature = ctx.currentFeature;
    const float menuResScale = ctx.menuResScale;

    if (ImGui::BeginTable("main_workstation", 2, ImGuiTableFlags_SizingStretchSame))
    {
        ImGui::TableNextColumn();

        // ◀ 左列：AI 神经算力与多帧生成中枢 (Compute & Neural Matrix)

        // [左列] 核心 1：DLSS 5 (NR) 神经渲染矩阵 (置顶旗舰)
        {
            // The badge reports what the pass is doing, not what the checkbox says: an enabled NR
            // that failed or is still waiting for inputs must not read as ACTIVE.
            const bool nrEnabled = config->DlssNrEnabled.value_or_default();
            const bool nrActive = nrEnabled && (DlssNr::IsRunning() || DlssNr::IsRunningVk());
            const bool nrFailed = nrEnabled && !nrActive &&
                                  (DlssNr::FailureReason()[0] != 0 || DlssNr::FailureReasonVk()[0] != 0);
            std::string nrBadge = nrActive ? "● ACTIVE" : (nrFailed ? "● FAILED" : (nrEnabled ? "○ WAITING" : "○ STANDBY"));
            const ImU32 nrBadgeColor = nrActive   ? IM_COL32(0, 240, 160, 255)
                                       : nrFailed ? IM_COL32(255, 105, 90, 255)
                                       : nrEnabled ? IM_COL32(255, 190, 90, 255)
                                                   : IM_COL32(110, 125, 145, 200);
            auto nrGpuTime = ActiveNrGpuTime();
            if (nrActive && nrGpuTime.has_value() && nrGpuTime.value() > 0.0)
            {
                char buf[32];
                snprintf(buf, sizeof(buf), "● NR %.2f ms", (float)nrGpuTime.value());
                nrBadge = buf;
            }

            ScopedSciFiSection sec(MENU_TEXT("DLSS 5 NEURAL MATRIX", u8"DLSS 5 \u795E\u7ECF\u6E32\u67D3\u77E9\u9635"),
                                   MENU_TEXT("[AI Denoise & Reconstruction]", u8"[AI \u964D\u566A\u91CD\u6784]"),
                                   nrBadge.c_str(), nrBadgeColor, menuResScale);

            // 直接调用真实的 DLSS 5 (NR) 控制面板（预设卡片、执行时机、核心调节、高级专家抽屉）
            DlssNr::RenderMenu(config, menuResScale);
        }

        // [左列] 核心 2：MFG 多帧生成矩阵
        {
            bool isNativeDlssgRunning = StreamlineHooks::isNativeDlssgActive() ||
                                       (StreamlineHooks::isNativeDlssgAvailable() && state.dlssgDetectedInterpolationCount > 0);
            bool isOptiFgRunning = (state.activeFgInput != FGInput::NoFG && state.activeFgOutput != FGOutput::NoFG &&
                                    config->FGEnabled.value_or_default());
            bool mfgActive = isNativeDlssgRunning || isOptiFgRunning;

            std::string mfgBadge = "○ STANDBY";
            if (isNativeDlssgRunning)
            {
                int count = state.dlssgDetectedInterpolationCount;
                if (count > 0)
                    mfgBadge = "● NATIVE " + std::to_string(count + 1) + "X";
                else
                    mfgBadge = "● NATIVE DLSS-G";
            }
            else if (isOptiFgRunning)
            {
                mfgBadge = "● OptiFG ACTIVE";
            }
            else if (StreamlineHooks::isNativeDlssgAvailable())
            {
                mfgBadge = "○ NATIVE READY";
            }

            ScopedSciFiSection sec(MENU_TEXT("MULTI-FRAME GENERATION (MFG)", u8"MFG \u591A\u5E27\u751F\u6210\u77E9\u9635"),
                                   MENU_TEXT("[Frame Interpolation]", u8"[帧生成计算]"),
                                   mfgBadge.c_str(),
                                   mfgActive ? IM_COL32(230, 60, 240, 255) : IM_COL32(110, 125, 145, 200),
                                   menuResScale);

            // 直接呈现真实的帧生成选择与运行时参数（FG Input/Output、智能 MFG 解锁、插帧调度）
            RenderFrameGenerationSelection(ctx);
            RenderFrameGenerationRuntimeSettings(ctx);
        }

        // Settings of the other ASI plugins that use the plugin API
        if (const auto tabs = PluginApi::GetTabs(); !std::ranges::all_of(tabs, IsMfgUnlockerTab))
        {
            ScopedSciFiSection sec(MENU_TEXT("PLUGINS", u8"\u63D2\u4EF6"), MENU_TEXT("[ASI plugin settings]", u8"[ASI \u63D2\u4EF6\u8BBE\u7F6E]"), "", IM_COL32(110, 125, 145, 200), menuResScale);
            RenderPluginTabs(false, menuResScale);
        }

        // [左列底层收纳抽屉] (系统底层兼容与低延迟)
        ImGui::Spacing();
        if (auto ch = ScopedCollapsingHeader(MENU_TEXT("System & Engine Vault (Reflex / Quirks / Advanced)",
                                                       u8"\u7CFB\u7EDF\u4E0E\u5E95\u5C42\u6536\u7EB3\uFF08Reflex\u4F4E\u5EF6\u8FDF / \u517C\u5BB9\u4FEE\u590D / \u9AD8\u7EA7\uFF09"));
            ch.IsHeaderOpen())
        {
            ScopedIndent indent {};
            RenderFsrCommonSettings(ctx);
            RenderFramerateSettings(ctx);
#ifdef LOW_LATENCY_INPUTS
            RenderLowLatencySettings(ctx);
#else
            RenderFakenvapiSettings(ctx);
#endif
            RenderQuirksSettings(ctx);
            RenderAdvancedSettings(ctx);
        }

        ImGui::TableNextColumn();

        // ▶ 右列：超分辨率渲染与视觉后处理流 (Render Engine & Visual Shaders)

        // [右列] 核心 3：SR / RR 超分辨率与光线重建
        {
            std::string srBadge = "SR STANDBY";
            if (currentFeature != nullptr && !currentFeature->IsFrozen())
            {
                if (currentFeature->GetUpscalerType() == Upscaler::DLSSD)
                    srBadge = "DLSS-RR (RayRecon)";
                else
                    srBadge = "SR: " + currentFeature->ShortName();
            }

            ScopedSciFiSection sec(MENU_TEXT("SUPER RESOLUTION & RAY RECON", u8"SR / RR \u8D85\u5206\u8FA8\u7387\u4E0E\u5149\u7EBF\u91CD\u5EFA"),
                                   MENU_TEXT("[Core Scaler]", u8"[核心超分引擎]"),
                                   srBadge.c_str(),
                                   IM_COL32(0, 200, 255, 255),
                                   menuResScale);

            // 直接呈现真实的超分后端选择与切换（DLSS / DLSS-RR / XeSS / FSR）
            RenderActiveUpscalerSettings(ctx);

            ImGui::Spacing();
            if (ImGui::TreeNode(MENU_AUTO("进阶图像细节与缩放参数 (Advanced Scaling & Detail)")))
            {
                RenderActiveImageSettings(ctx);
                ImGui::TreePop();
            }
        }

        // [右列] 核心 4：FX 画面特效引擎与色彩滤镜
        {
            bool fxActive = config->FxEnabled.value_or_default();
            ScopedSciFiSection sec(MENU_TEXT("FX POST-PROCESSING SHADERS", u8"FX \u753B\u9762\u7279\u6548\u4E0E\u8272\u5F69\u6EE4\u955C"),
                                   MENU_TEXT("[Visual Enhancement]", u8"[画质滤镜强化]"),
                                   fxActive ? "● FX ACTIVE" : "○ BYPASS",
                                   fxActive ? IM_COL32(255, 175, 40, 255) : IM_COL32(110, 125, 145, 200),
                                   menuResScale);

            // 现代化一键风格滤镜预设、4大主控滑块与折叠专业调色抽屉
            RenderFxSettings(ctx);
        }

        // [右列辅助] 轻量化画质微观观测挂件 (Magnifier Mini-Widget - 紧凑不占大篇幅)
        ImGui::Spacing();
        RenderMagnifierSettings(ctx);

        // [右列底层收纳抽屉] (资源拦截、按键与日志管理)
        ImGui::Spacing();
        if (auto ch = ScopedCollapsingHeader(MENU_TEXT("Interface & Resource Vault (Inputs / Keybinds / Theme / Logs)",
                                                       u8"\u8D44\u6E90\u4E0E\u754C\u9762\u6536\u7EB3\uFF08\u8F93\u5165\u540E\u7AEF / \u5FEB\u6377\u952E / \u4E3B\u9898\u914D\u8272 / \u65E5\u5FD7\uFF09"));
            ch.IsHeaderOpen())
        {
            ScopedIndent indent {};
            RenderUpscalerInputsSettings(ctx);
            RenderApiAndTextureSettings(ctx);
            RenderFpsOverlaySettings(ctx);
            RenderKeybindSettings(ctx);
            RenderThemeSettings(ctx);
            RenderLoggingSettings(ctx);
        }

        ImGui::EndTable();
    }
}

void MenuCommon::RenderMainMenuGraphs(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto& currentFeature = ctx.currentFeature;
    auto& frameTime = ctx.frameTime;
    auto& frameRate = ctx.frameRate;

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::BeginTable("plots", 2, ImGuiTableFlags_SizingStretchSame))
    {
        ImGui::TableNextColumn();
        ImGui::Text(MENU_AUTO("FrameTime"));
        auto ft = StrFmt("%7.2f ms / %6.1f fps", frameTime, frameRate);
        ImGui::PlotLines(
            ft.c_str(), [](void* rb, int idx) -> float
            { return static_cast<RingBuffer<float, plotWidth>*>(rb)->At(idx); }, &gFrameTimes, plotWidth);

        if (currentFeature != nullptr && !currentFeature->IsFrozen())
        {
            ImGui::TableNextColumn();
            ImGui::Text(MENU_AUTO("Upscaler"));

            ImGui::SameLine();
            ImGui::TextDisabled("(?)");
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !state.detailedGpuTimes.empty())
            {
                ImGui::BeginTooltip();

                ImGui::TextDisabled(MENU_AUTO("Per shader breakdown:"));
                if (ImGui::BeginTable("ShaderTimes", 2, ImGuiTableFlags_SizingStretchProp))
                {
                    bool hasExtra = false;

                    for (auto& [name, time, includedInUpscalerTime] : state.detailedGpuTimes)
                    {
                        if (!includedInUpscalerTime)
                        {
                            hasExtra = true;
                            continue;
                        }

                        auto formattedTime = StrFmt("%7.2f ms", time);

                        ImGui::TableNextColumn();
                        ImGui::Text(name.c_str());

                        ImGui::TableNextColumn();
                        ImGui::Text(formattedTime.c_str());
                    }

                    std::optional<double> nrTime {};
                    nrTime = ActiveNrGpuTime();
                    if (hasExtra || nrTime.has_value())
                    {
                        ImGui::TableNextRow();
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled(MENU_AUTO("Extra shaders:"));
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("");
                        for (auto& [name, time, includedInUpscalerTime] : state.detailedGpuTimes)
                        {
                            if (includedInUpscalerTime)
                                continue;

                            auto formattedTime = StrFmt("%7.2f ms", time);

                            ImGui::TableNextColumn();
                            ImGui::Text(name.c_str());

                            ImGui::TableNextColumn();
                            ImGui::Text(formattedTime.c_str());
                        }

                        if (nrTime.has_value())
                        {
                            ImGui::TableNextColumn();
                            ImGui::Text(MENU_AUTO("Neural Rendering (elapsed)"));
                            ImGui::TableNextColumn();
                            ImGui::Text(StrFmt("%.2f ms", nrTime.value()).c_str());
                        }
                    }

                    ImGui::EndTable();
                }

                ImGui::EndTooltip();
            }

            auto ups = StrFmt("%7.2f ms", state.upscaleTimes.back());
            ImGui::PlotLines(
                ups.c_str(), [](void* rb, int idx) -> float
                { return static_cast<RingBuffer<float, plotWidth>*>(rb)->At(idx); }, &gUpscalerTimes, plotWidth);
        }

        ImGui::EndTable();
    }
}

void MenuCommon::RenderMainMenuBottomBar(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& io = ctx.io;
    auto& currentFeature = ctx.currentFeature;
    auto& menuResScale = ctx.menuResScale;

    // BOTTOM LINE ---------------
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (currentFeature != nullptr && !currentFeature->IsFrozen())
    {
        ImGui::Text("%dx%d -> %dx%d (%.1f) [%dx%d (%.1f)]", currentFeature->RenderWidth(),
                    currentFeature->RenderHeight(), currentFeature->TargetWidth(), currentFeature->TargetHeight(),
                    (float) currentFeature->TargetWidth() / (float) currentFeature->RenderWidth(),
                    currentFeature->DisplayWidth(), currentFeature->DisplayHeight(),
                    (float) currentFeature->DisplayWidth() / (float) currentFeature->RenderWidth());

        ImGui::SameLine(0.0f, 4.0f);

        ImGui::Text("%d", currentFeature->FrameCount());

        ImGui::SameLine(0.0f, 10.0f);
    }

    ImGui::PushItemWidth(100.0f * menuResScale);

    auto autoText = config->MenuScale.has_value() ? "Auto" : StrFmt("Auto (%3.1f)", menuResScale);
    // clang-format off
    const char* uiScales[] = { autoText.c_str(), "0.5", "0.6", "0.7", "0.8", "0.9", "1.0", "1.1",
                               "1.2", "1.3", "1.4", "1.5", "1.6", "1.7", "1.8", "1.9", "2.0" };
    // clang-format on

    const char* selectedScaleName = uiScales[_selectedScale];

    if (ImGui::BeginCombo(MENU_AUTO("Menu Scale"), selectedScaleName))
    {
        for (int n = 0; n < std::size(uiScales); n++)
        {
            if (ImGui::Selectable(uiScales[n], (_selectedScale == n)))
            {
                _selectedScale = n;

                if (n == 0)
                    config->MenuScale.reset();
                else
                    config->MenuScale = 0.4f + (float) n / 10.0f;
            }
        }

        ImGui::EndCombo();
    }

    ImGui::PopItemWidth();

    int language = (int) config->MenuLanguageSetting.value_or_default();
    language = std::clamp(language, 0, (int) MenuLanguage::Count - 1);
    const char* languageNames[] = { MENU_TEXT("English", u8"\u82F1\u6587"),
                                    MENU_TEXT("Simplified Chinese", u8"\u7B80\u4F53\u4E2D\u6587") };
    if (ImGui::BeginCombo(MENU_TEXT("Language", u8"\u8BED\u8A00"), languageNames[language]))
    {
        for (int n = 0; n < IM_ARRAYSIZE(languageNames); ++n)
        {
            if (ImGui::Selectable(languageNames[n], language == n))
            {
                language = n;
                const auto selectedLanguage = static_cast<MenuLanguage>(n);
                config->MenuLanguageSetting = selectedLanguage;
                MenuText::SetActiveLanguage(selectedLanguage);

                ImGuiToast languageNotice { ImGuiToastType::Info, 5000 };
                languageNotice.setTitle(MENU_TEXT("Language", u8"\u8BED\u8A00"));
                languageNotice.setContent(MENU_TEXT(
                    "Language changed immediately. Chinese glyphs are preloaded.",
                    u8"\u8BED\u8A00\u5DF2\u7ACB\u5373\u5207\u6362\uFF0C\u4E2D\u6587\u5B57\u5F62\u5DF2\u5728\u542F\u52A8\u65F6\u9884\u52A0\u8F7D\u3002"));
                ImGui::InsertNotification(languageNotice);
            }
        }
        ImGui::EndCombo();
    }

    const char* resetPopupTitle = MENU_TEXT("Reset all settings###ResetAllSettingsPopup",
                                            u8"\u91CD\u7F6E\u5168\u90E8\u8BBE\u7F6E###ResetAllSettingsPopup");
    ImGui::SameLine(0.0f, 8.0f);
    if (ImGui::Button(MENU_TEXT("Reset all settings", u8"\u91CD\u7F6E\u5168\u90E8\u8BBE\u7F6E")))
        ImGui::OpenPopup(resetPopupTitle);

    if (ImGui::BeginPopupModal(resetPopupTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped("%s", MENU_TEXT("This removes custom values from the current configuration and restores defaults. Restart the game for startup settings to take effect.",
                                            u8"\u8FD9\u4F1A\u5220\u9664\u5F53\u524D\u914D\u7F6E\u4E2D\u7684\u81EA\u5B9A\u4E49\u503C\u5E76\u6062\u590D\u9ED8\u8BA4\u503C\u3002\u8BF7\u91CD\u542F\u6E38\u620F\u4EE5\u4F7F\u542F\u52A8\u8BBE\u7F6E\u5B8C\u5168\u751F\u6548\u3002"));

        if (ImGui::Button(MENU_TEXT("Confirm reset", u8"\u786E\u5B9A\u91CD\u7F6E")))
        {
            const bool saved = config->ResetAllSettings();
            // Most startup-only hooks still need a restart, but the neural-rendering feature can
            // discard its session failure latch immediately. Without this, Reset all appeared to
            // do nothing when the menu was still showing the previous NR failure state.
            DlssNr::RetryAfterFailure();
            DlssNr::RetryAfterFailureVk();
            _selectedScale = 0;
            _limitFps = std::numeric_limits<float>::infinity();
            _ssRatio = 0.0f; // Reload the complete pending output-scaling UI from Config next draw.
            _mipBias = 0.0f;
            MenuText::SetActiveLanguage(config->MenuLanguageSetting.value_or_default());
            ApplyThemeStyle();

            ImGuiToast resetNotice { saved ? ImGuiToastType::Info : ImGuiToastType::Error, 5000 };
            resetNotice.setTitle(MENU_TEXT("Settings", u8"\u8BBE\u7F6E"));
            resetNotice.setContent(saved ? MENU_TEXT("Settings reset. Restart the game.",
                                                       u8"\u8BBE\u7F6E\u5DF2\u91CD\u7F6E\uFF0C\u8BF7\u91CD\u542F\u6E38\u620F\u3002")
                                         : MENU_TEXT("Could not save the reset configuration.",
                                                      u8"\u65E0\u6CD5\u4FDD\u5B58\u91CD\u7F6E\u540E\u7684\u914D\u7F6E\u3002"));
            ImGui::InsertNotification(resetNotice);
            ImGui::CloseCurrentPopup();
        }

        ImGui::SameLine();
        if (ImGui::Button(MENU_TEXT("Cancel", u8"\u53D6\u6D88")))
            ImGui::CloseCurrentPopup();

        ImGui::EndPopup();
    }

    ImGui::SameLine(0.0f, 15.0f);

    if (ImGui::Button(MENU_TEXT("Save Settings", u8"\u4FDD\u5B58\u8BBE\u7F6E")))
        config->SaveIni();

    ImGui::SameLine(0.0f, 6.0f);

    if (ImGui::Button(MENU_TEXT("Close", u8"\u5173\u95ED")))
    {
        _isVisible = false;
        hasGamepad = (io.BackendFlags | ImGuiBackendFlags_HasGamepad) > 0;
        io.BackendFlags &= 30;
        io.ConfigFlags = ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoKeyboard;

        _showMipmapCalcWindow = false;
        _showHudlessWindow = false;
        io.MouseDrawCursor = false;
        io.WantCaptureKeyboard = false;
        io.WantCaptureMouse = false;
    }

    auto winSize = ImGui::GetWindowSize();
    auto winPos = ImGui::GetWindowPos();

    ImGui::SameLine();

    auto textSize = ImGui::CalcTextSize(MENU_TEXT("Open Wiki (?)", u8"\u6253\u5F00 Wiki (?)"));
    auto& style = ImGui::GetStyle();
    textSize.x += style.FramePadding.x * 2.0f;
    textSize.x += style.ItemSpacing.x;

    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - textSize.x);

    // Make button text underline
    if (ImGui::Button(MENU_TEXT("Open Wiki", u8"\u6253\u5F00 Wiki")))
    {
        auto pIO = &ImGui::GetPlatformIO();
        auto ctx = ImGui::GetCurrentContext();
        pIO->Platform_OpenInShellFn(ctx, "https://github.com/optiscaler/OptiScaler/wiki");
    }
    ShowHelpMarker("Click to open the OptiScaler Wiki page\nin your default browser\n\n"
                   "Compatibility list with known game issues\nand workarounds, FG options explained\n"
                   "and other useful info");

    ImGui::Spacing();
    ImGui::Separator();

    if (state.nvngxIniDetected)
    {
        ImGui::Spacing();
        ImGui::TextColored(toneMapColor(ImVec4(1.f, 0.f, 0.f, 1.f)),
                           "nvngx.ini detected, please move over to using OptiScaler.ini and delete the old config");
        ImGui::Spacing();
    }

    if (lastPosition.x < -900.0f || (lastPosition.x >= winPos.x - 1.0f && lastPosition.y >= winPos.y - 1.0f &&
                                     lastPosition.x <= winPos.x + 1.0f && lastPosition.y <= winPos.y + 1.0f))
    {
        float posX;
        float posY;

        posX = ((float) io.DisplaySize.x - winSize.x) / 2.0f;
        posY = ((float) io.DisplaySize.y - winSize.y) / 2.0f;

        // don't position menu outside of screen
        if (posX < 0.0 || posY < 0.0)
        {
            posX = 50;
            posY = 50;
        }

        ImGui::SetWindowPos(ImVec2 { posX, posY });
        lastPosition.x = posX;
        lastPosition.y = posY;
    }
}

void MenuCommon::RenderMipmapBiasWindow(RenderMenuContext& ctx, ImGuiWindowFlags flags)
{
    auto config = ctx.config;
    auto& io = ctx.io;
    auto& currentFeature = ctx.currentFeature;

    // Metrics window (for debug)
    // ImGui::ShowMetricsWindow();

    // Mipmap calculation window
    if (_showMipmapCalcWindow && currentFeature != nullptr && !currentFeature->IsFrozen() && currentFeature->IsInited())
    {
        auto posX = (io.DisplaySize.x - 450.0f) / 2.0f;
        auto posY = (io.DisplaySize.y - 200.0f) / 2.0f;

        ImGui::SetNextWindowPos(ImVec2 { posX, posY }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2 { 450.0f, 200.0f }, ImGuiCond_FirstUseEver);

        if (_displayWidth == 0)
        {
            if (config->OutputScalingEnabled.value_or_default())
            {
                _displayWidth = static_cast<uint32_t>(currentFeature->DisplayWidth() *
                                                      config->OutputScalingMultiplier.value_or_default());
            }
            else
            {
                _displayWidth = currentFeature->DisplayWidth();
            }

            _renderWidth = static_cast<uint32_t>(_displayWidth / 3.0f);
            _mipmapUpscalerQuality = 0;
            _mipmapUpscalerRatio = 3.0f;
            _mipBiasCalculated = log2((float) _renderWidth / (float) _displayWidth);
        }

        if (ImGui::Begin("Mipmap Bias", nullptr, flags))
        {
            if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow))
                ImGui::SetWindowFocus();

            if (ImGui::InputScalar(MENU_AUTO("Display Width"), ImGuiDataType_U32, &_displayWidth, NULL, NULL, "%u"))
            {
                if (_displayWidth <= 0)
                {
                    if (config->OutputScalingEnabled.value_or_default())
                    {
                        _displayWidth = static_cast<uint32_t>(currentFeature->DisplayWidth() *
                                                              config->OutputScalingMultiplier.value_or_default());
                    }
                    else
                    {
                        _displayWidth = currentFeature->DisplayWidth();
                    }
                }

                _renderWidth = static_cast<uint32_t>(_displayWidth / _mipmapUpscalerRatio);
                _mipBiasCalculated = log2((float) _renderWidth / (float) _displayWidth);
            }

            const char* q[] = { "Ultra Performance", "Performance", "Balanced", "Quality", "Ultra Quality", "DLAA" };
            float fr[] = { 3.0f, 2.0f, 1.7f, 1.5f, 1.3f, 1.0f };
            auto configQ = _mipmapUpscalerQuality;

            const char* selectedQ = q[configQ];

            ImGui::BeginDisabled(config->UpscaleRatioOverrideEnabled.value_or_default());

            if (ImGui::BeginCombo(MENU_AUTO("Upscaler Quality"), MENU_AUTO(selectedQ)))
            {
                for (int n = 0; n < 6; n++)
                {
                    if (ImGui::Selectable(MENU_AUTO(q[n]), (_mipmapUpscalerQuality == n)))
                    {
                        _mipmapUpscalerQuality = n;

                        float ov = -1.0f;

                        if (config->QualityRatioOverrideEnabled.value_or_default())
                        {
                            switch (n)
                            {
                            case 0:
                                ov = config->QualityRatio_UltraPerformance.value_or(-1.0f);
                                break;

                            case 1:
                                ov = config->QualityRatio_Performance.value_or(-1.0f);
                                break;

                            case 2:
                                ov = config->QualityRatio_Balanced.value_or(-1.0f);
                                break;

                            case 3:
                                ov = config->QualityRatio_Quality.value_or(-1.0f);
                                break;

                            case 4:
                                ov = config->QualityRatio_UltraQuality.value_or(-1.0f);
                                break;
                            }
                        }

                        if (ov > 0.0f)
                            _mipmapUpscalerRatio = ov;
                        else
                            _mipmapUpscalerRatio = fr[n];

                        _renderWidth = static_cast<uint32_t>(_displayWidth / _mipmapUpscalerRatio);
                        _mipBiasCalculated = log2((float) _renderWidth / (float) _displayWidth);
                    }
                }

                ImGui::EndCombo();
            }

            ImGui::EndDisabled();

            auto minLimit = config->ExtendedLimits.value_or_default() ? 0.1f : 1.0f;
            auto maxLimit = config->ExtendedLimits.value_or_default() ? 6.0f : 3.0f;
            if (ImGui::SliderFloat(MENU_AUTO("Upscaler Ratio"), &_mipmapUpscalerRatio, minLimit, maxLimit, "%.2f"))
            {
                _renderWidth = static_cast<uint32_t>(_displayWidth / _mipmapUpscalerRatio);
                _mipBiasCalculated = log2((float) _renderWidth / (float) _displayWidth);
            }

            if (ImGui::InputScalar(MENU_AUTO("Render Width"), ImGuiDataType_U32, &_renderWidth, NULL, NULL, "%u"))
                _mipBiasCalculated = log2((float) _renderWidth / (float) _displayWidth);

            ImGui::SliderFloat(MENU_AUTO("Mipmap Bias"), &_mipBiasCalculated, -15.0f, 0.0f, "%.6f");

            // BOTTOM LINE
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            ImGui::SameLine();
            ImGui::Spacing();

            constexpr float spacing = 6.0f;
            auto textSize = ImGui::CalcTextSize(MENU_AUTO("Use Value"));
            textSize += ImGui::CalcTextSize(MENU_AUTO("Close"));
            textSize.x += ImGui::GetStyle().FramePadding.x * 5.0f + spacing; // 2 sides * 2 buttons + 1

            float avail = ImGui::GetContentRegionAvail().x;
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - textSize.x);

            if (ImGui::Button(MENU_AUTO("Use Value")))
            {
                _mipBias = _mipBiasCalculated;
                _showMipmapCalcWindow = false;
            }

            ImGui::SameLine(0.0f, spacing);

            if (ImGui::Button(MENU_AUTO("Close")))
                _showMipmapCalcWindow = false;

            ImGui::Spacing();
            ImGui::Separator();

            ImGui::End();
        }
    }
}

void MenuCommon::RenderHudlessResourcesWindow(RenderMenuContext& ctx, ImGuiWindowFlags flags)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& io = ctx.io;

    auto fg = state.currentFG;
    if (_showHudlessWindow && config->FGHUDFix.value_or_default() && fg != nullptr && fg->IsActive())
    {
        auto posX = (io.DisplaySize.x - 400.0f) / 2.0f;
        auto posY = (io.DisplaySize.y - 300.0f) / 2.0f;

        ImGui::SetNextWindowPos(ImVec2 { posX, posY }, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2 { 400.0f, 300.0f });

        if (ImGui::Begin("HUDless Resources", nullptr, flags))
        {
            if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow))
                ImGui::SetWindowFocus();

            int btnCount = 100;

            if (ImGui::BeginTable("HUDlessTable", 2, ImGuiTableFlags_SizingFixedFit))
            {
                ImGui::TableSetupColumn("##1", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("##2", ImGuiTableColumnFlags_WidthFixed);

                ankerl::unordered_dense::map<void*, CapturedHudlessInfo>::iterator it;

                for (it = state.capturedHudlesses.begin(); it != state.capturedHudlesses.end(); it++)
                {
                    ImGui::TableNextRow();

                    ImGui::TableSetColumnIndex(0);

                    ImGui::Text("%08x, %s->%s, Count: %llu, %s", (size_t) it->first,
                                GetSourceString(it->second.captureInfo & 0xFF).c_str(),
                                GetDispatchString(it->second.captureInfo & 0xFF00).c_str(), it->second.usageCount,
                                it->second.enabled ? "Active" : "Passive");

                    ImGui::TableSetColumnIndex(1);

                    btnCount++;
                    std::string text;

                    if (it->second.enabled)
                        text = StrFmt("Disable##%d", btnCount);
                    else
                        text = StrFmt("Enable##%d", btnCount);

                    if (ImGui::Button(text.c_str()))
                    {
                        LOG_DEBUG("HUDless {:X}: {}", (size_t) it->first,
                                  it->second.enabled ? "Disabling" : "Enabling");
                        it->second.enabled = !it->second.enabled;
                    }
                }

                ImGui::EndTable();
            }

            if (ImGui::Button(MENU_AUTO("Clear##4")))
            {
                LOG_DEBUG("Clearing captured HUDless resources");
                state.clearCapturedHudlesses = true;
            }

            ImGui::SameLine(0.0f, 8.0f);

            if (ImGui::Button(MENU_AUTO("Close##4")))
                _showHudlessWindow = false;

            ImGui::End();
        }
    }
}

void MenuCommon::RenderMainMenuWindow(RenderMenuContext& ctx)
{
    auto& state = ctx.state;
    auto config = ctx.config;
    auto& frameTime = ctx.frameTime;
    auto& frameRate = ctx.frameRate;
    auto& frameTimesCalculated = ctx.frameTimesCalculated;
    auto& menuResScale = ctx.menuResScale;

    if (!_isVisible)
        return;

    // Check for GPU support once and reuse the result in all menu sections.
    // DXVK might call Vulkan device creation, which would destroy our objects.
    State::Instance().vulkanSkipHooks = true;
    ctx.primaryGpu =
        std::make_unique<std::decay_t<decltype(IdentifyGpu::getPrimaryGpu())>>(IdentifyGpu::getPrimaryGpu());
    State::Instance().vulkanSkipHooks = false;

    // Overlay font
    if (config->UseHQFont.value_or_default())
        ImGui::PushFontSize(std::round(menuResScale * fontSize));

    // If overlay is not visible frame needs to be inited
    if (!frameTimesCalculated)
    {
        float frameCnt = 0;
        frameTime = 0;
        for (size_t i = 299; i > 199; i--)
        {
            if (state.frameTimes[i] > 0.0)
            {
                frameTime += state.frameTimes[i];
                frameCnt++;
            }
        }

        frameTime /= frameCnt;
        frameRate = 1000.0 / frameTime;
    }

    ImGuiWindowFlags flags = 0;
    flags |= ImGuiWindowFlags_NoSavedSettings;
    flags |= ImGuiWindowFlags_NoCollapse;
    flags |= ImGuiWindowFlags_AlwaysAutoResize;

    if (lastMenuScale != menuResScale)
    {
        lastMenuScale = menuResScale;

        // if UI scale is changed rescale the style
        ImGuiStyle& style = ImGui::GetStyle();
        ImGuiStyle styleold = style; // Backup colors
        style = ImGuiStyle();        // IMPORTANT: ScaleAllSizes will change the original size,
                                     // so we should reset all style config

        ApplyThemeStyle();

        style.ScaleAllSizes(menuResScale);
        style.MouseCursorScale = 1.0f;
        CopyMemory(style.Colors, styleold.Colors, sizeof(style.Colors)); // Restore colors

        ImGui::SetNextWindowSize({ 1.0f, 1.0f });
    }

    // Main menu window
    if (windowTitle.empty())
    {
        windowTitle = StrFmt("OptiScaler-dlssnr-mfg %s - %s %s %s %s", HEOKAMI_VERSION_STR, state.gameExe.c_str(),
                             state.gameName.empty() ? "" : StrFmt("- %s", state.gameName.c_str()).c_str(),
                             (state.detectedQuirks.size() > 0) ? "(Q)" : "", state.isOptiPatcherSucceed ? "(OP)" : "");
    }

    if (ImGui::Begin(windowTitle.c_str(), NULL, flags))
    {
        // Header/status messages shown above the two-column settings table.
        RenderMainMenuHeaderMessages(ctx);

        // Telemetry Dashboard with styled gauges
        RenderTelemetryDashboard(ctx);

        // Main two-column settings content.
        RenderMainMenuTable(ctx);

        // Diagnostics and footer actions below the settings table.
        RenderMainMenuGraphs(ctx);
        RenderMainMenuBottomBar(ctx);

        ImGui::End();
    }

    // Detached utility windows owned by the main menu.
    RenderMipmapBiasWindow(ctx, flags);
    RenderHudlessResourcesWindow(ctx, flags);

    if (config->UseHQFont.value_or_default())
        ImGui::PopFontSize();
}

void KeyUp(UINT vKey)
{
    inputMenu = vKey == Config::Instance()->ShortcutKey.value_or_default();
    inputFps = vKey == Config::Instance()->FpsShortcutKey.value_or_default();
    inputFG = vKey == Config::Instance()->FGShortcutKey.value_or_default();
    inputFpsCycle = vKey == Config::Instance()->FpsCycleShortcutKey.value_or_default();
}

// The lamp, and only the lamp.
//
// Red for dark, green for full light, with its reading beside it. No status sentence: the whole
// point of a light meter is that it is read at a glance while playing, and a paragraph in the corner
// of somebody's game is not that. Everything wordy lives in the menu, which is where someone has
// already decided to stop and read.
//
// Drawn only when its own setting is on. An overlay that appears because a scan happens to be
// running is an overlay nobody asked for.
void RenderExposureScanIndicator(float alpha)
{
    using DlssNr::ExposureScan::Verdict;

    if (!Config::Instance()->DlssNrScanMeter.value_or_default())
        return;

    if (DlssNr::ExposureScan::Where() == Verdict::Off)
        return;

    int which = 0;
    float low = 0.0f, high = 0.0f;
    const float now = DlssNr::ExposureScan::BestValue(&which, &low, &high);

    // Nothing found yet, or no range to place it in: a dim lamp, which says "watching, no reading"
    // without saying it in words.
    const bool reading = now > 0.0f && high > low;

    float lit = 0.0f;

    if (reading)
    {
        // An exposure falls as the scene brightens, so the value reads backwards unless the buffer
        // holds the reciprocal -- the same question the anchor asks, answered from the same setting,
        // because a lamp contradicting the picture would be worse than no lamp.
        lit = (high - now) / (high - low);

        if (Config::Instance()->DlssNrScanInverted.value_or_default())
            lit = 1.0f - lit;

        lit = lit < 0.0f ? 0.0f : (lit > 1.0f ? 1.0f : lit);
    }

    // Red to amber to green. A straight red-to-green fade passes through a muddy brown at the
    // midpoint, and the midpoint is where most of a session is spent.
    const ImVec4 dark(0.90f, 0.22f, 0.20f, 1.0f);
    const ImVec4 mid(0.95f, 0.75f, 0.20f, 1.0f);
    const ImVec4 bright(0.35f, 0.88f, 0.38f, 1.0f);
    const ImVec4 idle(0.45f, 0.45f, 0.45f, 1.0f);

    ImVec4 lamp = idle;

    if (reading)
    {
        const float t = lit < 0.5f ? lit * 2.0f : (lit - 0.5f) * 2.0f;
        const ImVec4& a = lit < 0.5f ? dark : mid;
        const ImVec4& b = lit < 0.5f ? mid : bright;
        lamp = ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, 1.0f);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - 12.0f, vp->WorkPos.y + 12.0f),
                            ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(alpha);

    if (ImGui::Begin("DlssNrExposureScan", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration |
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove))
    {
        const float r = ImGui::GetFontSize() * 0.38f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 centre(at.x + r, at.y + ImGui::GetTextLineHeight() * 0.5f);

        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddCircleFilled(centre, r, ImGui::GetColorU32(lamp), 20);
        draw->AddCircle(centre, r, ImGui::GetColorU32(ImVec4(0.0f, 0.0f, 0.0f, 0.6f)), 20, 1.5f);

        ImGui::Dummy(ImVec2(r * 2.0f + 6.0f, ImGui::GetTextLineHeight()));
        ImGui::SameLine();

        if (reading)
            ImGui::TextColored(lamp, "%3.0f%%  %.5f", lit * 100.0f, now);
        else
            ImGui::TextColored(idle, "--");
    }

    ImGui::End();
}

bool MenuCommon::RenderMenu()
{
    if (!_isInited)
        return false;

    RenderMenuContext ctx { State::Instance(), Config::Instance(), ImGui::GetIO() };
    ctx.now = Util::MillisecondsNow();
    ctx.currentFeature = ctx.state.currentFeature;

    // Requested by a plugin, possibly from its own thread; kept until there is a feature to re-create.
    if (ctx.currentFeature != nullptr && PluginApi::TakeReInitRequest())
    {
        ctx.state.newBackend = currentBackend;
        MARK_ALL_BACKENDS_CHANGED();
    }

    // 1) Collect timing and input state before any ImGui drawing.
    UpdateRenderTiming(ctx);
    UpdateMenuInputMode(ctx);
    HandleMenuShortcuts(ctx);

    // 2) Prepare one-shot notifications and start a new ImGui frame only when needed.
    UpdateVersionAndStartupNotifications(ctx);
    BeginMenuFrameIfNeeded(ctx);
    OptiInput::EndFrame(_isVisible);

    // 3) Draw lightweight overlay windows first, preserving the original order.
    ctx.menuResScale = MenuResolutionScale(ctx.io);
    RenderSplashWindow(ctx);
    RenderNotifications(ctx);
    UpdateFrameTimeAverages(ctx);
    RenderPerformanceOverlay(ctx);
    RenderExposureScanIndicator(ctx.config->FpsOverlayAlpha.value_or_default());

    // 4) Draw the full settings menu last so popups and child windows keep their existing behavior.
    RenderMainMenuWindow(ctx);

    if (ctx.newFrame)
        ImGui::EndFrame();

    return ctx.newFrame;
}

void MenuCommon::Init(HWND InHwnd, bool isUWP)
{
    // Reset shutdown flag in case of re-init
    State::Instance().isShuttingDown = false;
    // Chinese glyphs are always merged into the atlas at startup, so the active language can change
    // immediately without rebuilding fonts or showing missing-glyph boxes.
    MenuText::SetActiveLanguage(Config::Instance()->MenuLanguageSetting.value_or_default());

    HWND oldHandle = nullptr;

    if (_handle != nullptr)
    {
        oldHandle = _handle;
        LOG_DEBUG("Old Handle: {:X}, ImGui Handle: {:X}", (size_t) oldHandle,
                  (size_t) ImGui::GetMainViewport()->PlatformHandleRaw);
    }

    _handle = InHwnd;
    _isVisible = false;
    _isUWP = isUWP;
    lastPosition = { -1000.0f, -1000.0f };

    LOG_DEBUG("Handle: {0:X}", (size_t) _handle);

    // In case d3d12 wasn't yet used up to this point, try to update GPU info late here
    IdentifyGpu::updateD3d12Capabilities();

    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    ImGuiIO& io = ImGui::GetIO();
    (void) io;

    hasGamepad = (io.BackendFlags | ImGuiBackendFlags_HasGamepad) > 0;
    io.BackendFlags &= 30;
    io.ConfigFlags = ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoKeyboard;

    io.MouseDrawCursor = _isVisible;
    io.WantCaptureKeyboard = _isVisible;
    io.WantCaptureMouse = _isVisible;
    io.WantSetMousePos = _isVisible;

    io.IniFilename = io.LogFilename = nullptr;

    bool initResult = false;

    if (io.BackendPlatformUserData == nullptr)
    {
        if (!isUWP)
        {
            initResult = ImGui_ImplWin32_Init(InHwnd);
            LOG_DEBUG("ImGui_ImplWin32_Init result: {0}", initResult);
        }
        else
        {
            initResult = ImGui_ImplUwp_Init(InHwnd);
            ImGui_BindUwpKeyUp(KeyUp);
            LOG_DEBUG("ImGui_ImplUwp_Init result: {0}", initResult);
        }
    }

    const bool useHQFont = Config::Instance()->UseHQFont.value_or_default();
    if (io.Fonts->Fonts.empty())
    {
        ImFontAtlas* atlas = io.Fonts;
        atlas->Clear();

        // This automatically becomes the next default font
        ImFontConfig fontConfig;

        if (Config::Instance()->FontSize.has_value())
            fontSize = Config::Instance()->FontSize.value();

        const ImWchar* glyphRanges = atlas->GetGlyphRangesDefault();
        bool fontLoaded = false;

        if (Config::Instance()->TTFFontPath.has_value())
        {
            io.FontDefault =
                atlas->AddFontFromFileTTF(wstring_to_string(Config::Instance()->TTFFontPath.value()).c_str(), fontSize,
                                          &fontConfig, glyphRanges);
            fontLoaded = io.FontDefault != nullptr;
        }

        if (!fontLoaded && useHQFont)
        {
            io.FontDefault = atlas->AddFontFromMemoryCompressedBase85TTF(hack_compressed_compressed_data_base85,
                                                                          fontSize, &fontConfig, glyphRanges);
            fontLoaded = io.FontDefault != nullptr;
        }

        if (!fontLoaded)
        {
            // Keep the built-in ImGui font as the primary face when HQ/custom fonts are disabled.
            io.FontDefault = atlas->AddFontDefault();
            fontLoaded = io.FontDefault != nullptr;
        }

        bool chineseFontLoaded = false;
        if (fontLoaded)
        {
            // Preload a Windows CJK fallback regardless of the selected UI language. The atlas is
            // immutable after renderer initialization, while the language selector is live.
            ImFontConfig chineseFontConfig = fontConfig;
            chineseFontConfig.MergeMode = true;
            chineseFontConfig.OversampleH = 1;
            chineseFontConfig.OversampleV = 1;
            chineseFontConfig.PixelSnapH = true;

            std::array<wchar_t, MAX_PATH> windowsDirectory {};
            const UINT windowsPathLength = GetWindowsDirectoryW(windowsDirectory.data(),
                                                                 static_cast<UINT>(windowsDirectory.size()));
            if (windowsPathLength != 0 && windowsPathLength < windowsDirectory.size())
            {
                std::filesystem::path fontsDirectory(windowsDirectory.data());
                fontsDirectory /= L"Fonts";
                const std::filesystem::path chineseFonts[] = {
                    fontsDirectory / L"msyh.ttc", fontsDirectory / L"msyh.ttf", fontsDirectory / L"simhei.ttf",
                    fontsDirectory / L"Deng.ttf", fontsDirectory / L"NotoSansSC-VF.ttf"
                };

                const float chineseFontSize = io.FontDefault->DefaultSize;
                for (const auto& fontPath : chineseFonts)
                {
                    std::error_code ec;
                    if (!std::filesystem::exists(fontPath, ec))
                        continue;

                    const auto fontPathUtf8 = wstring_to_string(fontPath.wstring());
                    ImFont* chineseFont = atlas->AddFontFromFileTTF(fontPathUtf8.c_str(), chineseFontSize,
                                                                    &chineseFontConfig, ChineseGlyphRanges());
                    if (chineseFont != nullptr)
                    {
                        chineseFontLoaded = true;
                        break;
                    }
                }
            }
        }

        if (!chineseFontLoaded)
            LOG_WARN("No supported Windows CJK font could be preloaded; Chinese menu text may lack glyphs");
    }

    if (!Config::Instance()->OverlayMenu.value_or_default())
    {
        _hdrTonemapApplied = false;
    }

    DWORD hwndPid = 0;
    DWORD hwndTid = GetWindowThreadProcessId(_handle, &hwndPid);

    LOG_DEBUG("HWND: {:X}, IsWindow: {}, HWND PID: {}, Current PID: {}, HWND TID: {}, Current TID: {}",
              (ULONG64) _handle, IsWindow(_handle), hwndPid, GetCurrentProcessId(), hwndTid, GetCurrentThreadId());

    OptiInput::Initialize(_handle, isUWP);

    ApplyThemeStyle();
    _isInited = true;
}

void MenuCommon::Shutdown()
{
    if (!MenuCommon::_isInited)
        return;

    // if (_oWndProc != nullptr)
    //{
    //     auto handle = (HWND) ImGui::GetMainViewport()->PlatformHandleRaw;
    //     SetLastError(0);
    //     auto restoreResult = SetWindowLongPtr(handle, GWLP_WNDPROC, (LONG_PTR) _oWndProc);
    //     auto error = GetLastError();

    //    if (restoreResult == 0 && error != 0)
    //    {
    //        LOG_ERROR("Failed to restore old WndProc. Error: {:X}", error);
    //    }

    //    _oWndProc = nullptr;
    //}

    if (!_isUWP)
        ImGui_ImplWin32_Shutdown();
    else
        ImGui_ImplUwp_Shutdown();

    ImGui::DestroyContext();

    _handle = nullptr;
    _isInited = false;
    _isVisible = false;
}

void MenuCommon::HideMenu()
{
    if (!_isVisible)
        return;

    _isVisible = false;

    ImGuiIO& io = ImGui::GetIO();
    (void) io;

    _showMipmapCalcWindow = false;
    _showHudlessWindow = false;

    io.MouseDrawCursor = _isVisible;
    io.WantCaptureKeyboard = _isVisible;
    io.WantCaptureMouse = _isVisible;
}
