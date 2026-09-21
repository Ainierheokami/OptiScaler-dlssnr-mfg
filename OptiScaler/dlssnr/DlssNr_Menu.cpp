#include "pch.h"
#include "DlssNrFeature_Vk.h"

#include "DlssNr.h"
#include "DlssNr_ExposureScan.h"
#include "DlssNrNative.h"
#include <inputs/NgxFeatureRegistry.h>
#include <proxies/NVNGX_Proxy.h>


#include <Config.h>
#include <menu/menu_common.h>
#include <menu/Localization.h>

#include <imgui/imgui.h>
#include <imgui/ImGuiNotify.hpp>

#include <string>
#include <array>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "DlssNrPassOrder.h"
#include "DlssNrPipeline.h"

namespace DlssNr
{

// The "(?)" marker every control carries, matching the rest of the menu.
static void HelpMarker(const char* tip)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");

    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
        ImGui::TextUnformatted(MenuText::Translate(tip));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

struct ExposureTrimAnchorUi
{
    float exposure = 0.0f;
    float trim = 1.0f;
};

static std::vector<ExposureTrimAnchorUi> ParseExposureTrimAnchorsUi(const std::string& text)
{
    std::vector<ExposureTrimAnchorUi> out;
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
              [](const ExposureTrimAnchorUi& a, const ExposureTrimAnchorUi& b)
              { return a.exposure < b.exposure; });
    return out;
}

static std::string SerializeExposureTrimAnchorsUi(const std::vector<ExposureTrimAnchorUi>& anchors)
{
    std::string out;
    char buf[64];

    for (const auto& anchor : anchors)
    {
        snprintf(buf, sizeof(buf), "%.7g:%.7g;", anchor.exposure, anchor.trim);
        out += buf;
    }

    return out;
}

static bool UpsertExposureTrimAnchorUi(std::vector<ExposureTrimAnchorUi>& anchors, float exposure,
                                       float trim)
{
    if (!(std::isfinite(exposure) && exposure > 1e-8f))
        return false;

    trim = std::clamp(trim, 0.25f, 50.0f);

    for (auto& anchor : anchors)
    {
        if (exposure > anchor.exposure * 0.98f && exposure < anchor.exposure * 1.02f)
        {
            anchor.exposure = exposure;
            anchor.trim = trim;
            std::sort(anchors.begin(), anchors.end(),
                      [](const ExposureTrimAnchorUi& a, const ExposureTrimAnchorUi& b)
                      { return a.exposure < b.exposure; });
            return true;
        }
    }

    if (anchors.size() >= 8)
        return false;

    anchors.push_back({ exposure, trim });
    std::sort(anchors.begin(), anchors.end(),
              [](const ExposureTrimAnchorUi& a, const ExposureTrimAnchorUi& b)
              { return a.exposure < b.exposure; });
    return true;
}

static float ExposureTrimForUi(float exposure, float fallback,
                               const std::vector<ExposureTrimAnchorUi>& anchors, bool preview)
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

        if (exposure >= a.exposure && exposure <= b.exposure &&
            b.exposure > a.exposure * 1.000001f)
        {
            const float t = (std::log(exposure) - std::log(a.exposure)) /
                            (std::log(b.exposure) - std::log(a.exposure));
            return std::clamp(std::exp(std::log(a.trim) + t * (std::log(b.trim) - std::log(a.trim))),
                              0.25f, 50.0f);
        }
    }

    return anchors.back().trim;
}

static void RenderExposureTrimAnchorControls(CustomOptional<std::string>& storedAnchors,
                                             CustomOptional<bool>& previewSetting, float exposure,
                                             float sliderTrim, const char* idSuffix)
{
    auto anchors = ParseExposureTrimAnchorsUi(storedAnchors.value_or_default());
    const bool haveExposure = std::isfinite(exposure) && exposure > 1e-8f;

    const std::string addLabel =
        std::string(MENU_TEXT("Add trim anchor", u8"\u6DFB\u52A0\u4FEE\u6B63\u951A\u70B9")) + "##" + idSuffix;
    ImGui::BeginDisabled(!haveExposure);
    if (ImGui::Button(addLabel.c_str()))
    {
        if (UpsertExposureTrimAnchorUi(anchors, exposure, sliderTrim))
            storedAnchors = SerializeExposureTrimAnchorsUi(anchors);
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    bool preview = previewSetting.value_or_default();
    const std::string previewLabel =
        std::string(MENU_TEXT("Preview trim for current scene", u8"\u9884\u89C8\u5F53\u524D\u573A\u666F\u4FEE\u6B63")) +
        "##" + idSuffix;
    if (ImGui::Checkbox(previewLabel.c_str(), &preview))
        previewSetting = preview;

    HelpMarker(MENU_TEXT(
        "Preview temporarily ignores anchor points and applies the Trim slider to the current scene."
        "\nUse it to find the right Trim for this base white point, then add an anchor."
        "\nThe preview switch is runtime-only and is not saved across restarts.",
        u8"\u9884\u89C8\u4F1A\u6682\u65F6\u5FFD\u7565\u951A\u70B9\uFF0C\u5C06\u4FEE\u6B63\u6ED1\u5757\u76F4\u63A5\u5E94\u7528\u4E8E\u5F53\u524D\u573A\u666F\u3002"
        u8"\n\u7528\u5B83\u627E\u5230\u8FD9\u4E2A\u57FA\u7840\u767D\u70B9\u7684\u5408\u9002\u4FEE\u6B63\uFF0C\u7136\u540E\u6DFB\u52A0\u951A\u70B9\u3002"
        u8"\n\u9884\u89C8\u5F00\u5173\u4EC5\u5728\u672C\u6B21\u8FD0\u884C\u4E2D\u6709\u6548\uFF0C\u91CD\u542F\u540E\u4E0D\u4F1A\u4FDD\u7559\u3002"));

    if (!haveExposure)
    {
        ImGui::TextDisabled("%s", MENU_TEXT(
            "Waiting for a valid base white point before an anchor can be added.",
            u8"\u7B49\u5F85\u6709\u6548\u57FA\u7840\u767D\u70B9\u540E\u624D\u80FD\u6DFB\u52A0\u951A\u70B9\u3002"));
    }
    else
    {
        const float effective = ExposureTrimForUi(exposure, sliderTrim, anchors, preview);
        ImGui::TextDisabled(MENU_TEXT("Current base white point %.5f -> effective trim %.2fx%s",
                                      u8"\u5F53\u524D\u57FA\u7840\u767D\u70B9 %.5f -> \u751F\u6548\u4FEE\u6B63 %.2fx%s"),
                            exposure, effective,
                            preview ? MENU_TEXT(" (preview)", u8"\uFF08\u9884\u89C8\uFF09") : "");
    }

    if (anchors.empty())
    {
        ImGui::TextDisabled("%s", MENU_TEXT(
            "No trim anchors: the Trim slider is used for every base white point.",
            u8"\u6CA1\u6709\u4FEE\u6B63\u951A\u70B9\uFF1A\u6240\u6709\u57FA\u7840\u767D\u70B9\u90FD\u4F7F\u7528\u4FEE\u6B63\u6ED1\u5757\u3002"));
        return;
    }

    if (anchors.size() == 1)
        ImGui::TextDisabled("%s", MENU_TEXT(
            "1 trim anchor: its Trim is used for every base white point.",
            u8"1 \u4E2A\u4FEE\u6B63\u951A\u70B9\uFF1A\u6240\u6709\u57FA\u7840\u767D\u70B9\u90FD\u4F7F\u7528\u8BE5\u4FEE\u6B63\u3002"));
    else
        ImGui::TextDisabled(MENU_TEXT(
            "%u trim anchors: Trim is interpolated between base white-point values.",
            u8"%u \u4E2A\u4FEE\u6B63\u951A\u70B9\uFF1A\u4FEE\u6B63\u503C\u4F1A\u5728\u57FA\u7840\u767D\u70B9\u4E4B\u95F4\u63D2\u503C\u3002"),
                            (unsigned int) anchors.size());

    ImGui::PushID(idSuffix);
    for (size_t i = 0; i < anchors.size();)
    {
        ImGui::PushID((int) i);
        if (ImGui::SmallButton("x"))
        {
            anchors.erase(anchors.begin() + i);
            storedAnchors = SerializeExposureTrimAnchorsUi(anchors);
            ImGui::PopID();
            continue;
        }

        ImGui::SameLine();
        ImGui::Text(MENU_TEXT("Base white point %.5f -> Trim %.2fx",
                             u8"\u57FA\u7840\u767D\u70B9 %.5f -> \u4FEE\u6B63 %.2fx"),
                    anchors[i].exposure, anchors[i].trim);
        ImGui::PopID();
        ++i;
    }
    ImGui::PopID();
}

// A slider that only writes its value when the handle is released.
//
// Some controls -- intensity, the structure and tone strengths -- are read by the model once, when
// the feature is built, so changing one rebuilds the whole feature. Writing on every pixel of a drag
// meant a rebuild per frame, felt as the picture hitching while you scrub. The slider still tracks
// live under the cursor; only the commit that triggers the rebuild waits for release. Cheap controls
// that are just shader constants (detail, colour, paper white) do not use this -- they can afford to
// apply live.
template <typename Option>
static bool DeferredSlider(const char* label, Option* opt, float mn, float mx,
                           float def, const char* fmt = "%.2f", bool inheritReset = false)
{
    static std::unordered_map<ImGuiID, float> pending;
    const ImGuiID id = ImGui::GetID(label);

    auto it = pending.find(id);
    float value = it != pending.end() ? it->second : (opt->has_value() ? opt->value() : def);
    bool changed = false;

    if (ImGui::SliderFloat(label, &value, mn, mx, fmt))
        pending[id] = value;

    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        auto committed = pending.find(id);

        if (committed != pending.end())
        {
            *opt = std::clamp(committed->second, mn, mx);
            pending.erase(committed);
            changed = true;
        }
    }

    ImGui::SameLine();

    const std::string resetId = std::string(MENU_TEXT("Reset", u8"\u91CD\u7F6E")) + "##" + label;
    if (ImGui::SmallButton(resetId.c_str()))
    {
        if (inheritReset)
            *opt = std::optional<float> {};
        else
            *opt = def;
        pending.erase(id);
        DlssNr::RetryAfterFailure();
        DlssNr::RetryAfterFailureVk();
        changed = true;
    }

    return changed;
}

// An absent later-pass setting inherits pass 1. The first combo item represents that absence; the
// remaining items map directly to the model's zero-based profile values.
static bool InheritedProfileCombo(const char* label, CustomOptional<uint32_t, NoDefault>* opt,
                                  const char* const* names, int nameCount)
{
    int selected = 0;

    if (opt->has_value())
        selected = std::clamp((int) opt->value(), 0, nameCount - 2) + 1;

    if (!ImGui::Combo(label, &selected, names, nameCount))
        return false;

    if (selected == 0)
        *opt = std::optional<uint32_t> {};
    else
        *opt = (uint32_t) (selected - 1);

    DlssNr::RetryAfterFailure();
    DlssNr::RetryAfterFailureVk();
    return true;
}

template <typename T, HasDefaultValue defaultState>
static bool ResetOptionButton(const char* id, CustomOptional<T, defaultState>* option, const T& defaultValue)
{
    ImGui::SameLine();
    if (!ImGui::SmallButton(id))
        return false;

    *option = defaultValue;
    DlssNr::RetryAfterFailure();
    DlssNr::RetryAfterFailureVk();
    return true;
}

template <typename T>
static bool ResetInheritedOptionButton(const char* id, CustomOptional<T, NoDefault>* option)
{
    ImGui::SameLine();
    if (!ImGui::SmallButton(id))
        return false;

    *option = std::optional<T> {};
    DlssNr::RetryAfterFailure();
    DlssNr::RetryAfterFailureVk();
    return true;
}

// Keep this alongside Config's global reset rather than relying on a partial set of UI defaults.
// DLSS-NR has many experimental controls, several with inherited pass values; this gives players a
// known, stable baseline without disturbing their upscaler, frame-generation, or game-specific setup.
static void ResetDlssNrSettings(Config* config)
{
    config->DlssNrEnabled = false;
    config->DlssNrPipeline = "SR,NR1,FG";
    config->DlssNrSrPlacement = DlssNrStagePlacement::After;
    config->DlssNrFgPlacement = DlssNrStagePlacement::Before;
    config->DlssNrRunBeforeSr = false;
    config->DlssNrFinishedPicture = false;
    config->DlssNrDeferredDlss = false;
    config->DlssNrResidualAcrossRr = false;
    config->DlssNrResidualAcrossRrBlend = 0.08f;
    config->DlssNrResidualFg = false;
    config->DlssNrPrecision = 0u;
    config->DlssNrResidualFgApproxCamera = false;
    config->DlssNrApplyAfterRR = true;
    config->DlssNrToggleKey = UnboundKey;
    config->DlssNrPreset = 0u;
    config->DlssNrIntensity = 1.0f;
    config->DlssNrStyle = 0u;
    config->DlssNrLocalStructure = 1.0f;
    config->DlssNrLocalTone = 1.0f;
    config->DlssNrSkinStructure = -1.0f;
    config->DlssNrAutoMask = true;
    config->DlssNrSkinProtection = false;
    config->DlssNrSkinToneEnabled = true;
    config->DlssNrSkinDetail = 1.0f;
    config->DlssNrSkinColour = 1.0f;
    config->DlssNrEnvironmentDetail = 1.0f;
    config->DlssNrEnvironmentColour = 1.0f;
    config->DlssNrShowSkinMask = false;
    config->DlssNrTransferStrength = 1.0f;
    config->DlssNrColourStrength = 1.0f;
    config->DlssNrChromaGuard = 0.0f;
    config->DlssNrReversibleMode = 3u;
    config->DlssNrApplyModel = true;
    config->DlssNrHoldFrame = false;
    config->DlssNrMaxRatio = 2.0f;
    config->DlssNrTransfer = 1u;
    config->DlssNrWhitePointFromExposure = true;
    config->DlssNrProbeD3D11 = false;
    config->DlssNrDebugView = 0u;
    config->DlssNrCompare = 0u;
    config->DlssNrCompareSplit = 0.5f;
    config->DlssNrCompareZoom = 1.0f;
    config->DlssNrCompareSwap = false;
    config->DlssNrCompareTags = false;
    config->DlssNrTagScale = 1.5f;
    config->DlssNrWorkingScale = 1.0f;
    config->DlssNrScalingDownscaler = Scaler::Lanczos3;
    config->DlssNrProxyProbe = false;
    config->DlssNrUseProxy = false;
    config->DlssNrScanExposure = false;
    config->DlssNrWhitePointSource = 1u;
    config->DlssNrAutoExposureTrim = 5.0f;
    config->DlssNrAutoExposureShadowProtection = 100.0f;
    config->DlssNrGameExposureTrimAnchors = std::string {};
    config->DlssNrAutoExposureTrimAnchors = std::string {};
    config->DlssNrGameExposureTrimPreview = false;
    config->DlssNrAutoExposureTrimPreview = false;
    config->DlssNrScanMeter = false;
    config->DlssNrScanAnchorValue = 0.0f;
    config->DlssNrScanAnchorWhitePoint = 0.0f;
    config->DlssNrScanAnchors = std::string {};
    config->DlssNrScanInverted = false;
    config->DlssNrWhitePointTrim = 1.0f;
    config->DlssNrScanTrim = 1.0f;
    config->DlssNrPasses = 1u;
    config->DlssNrPassOrder = "1,2,3";
    config->DlssNrAutoCapture = true;
    config->DlssNrWhitePointScale = 1.0f;

    config->DlssNrPass2Preset = std::optional<uint32_t> {};
    config->DlssNrPass2Style = std::optional<uint32_t> {};
    config->DlssNrPass3Preset = std::optional<uint32_t> {};
    config->DlssNrPass3Style = std::optional<uint32_t> {};
    config->DlssNrPass2Intensity = std::optional<float> {};
    config->DlssNrPass2LocalStructure = std::optional<float> {};
    config->DlssNrPass2LocalTone = std::optional<float> {};
    config->DlssNrPass2SkinStructure = std::optional<float> {};
    config->DlssNrPass2AutoMask = std::optional<bool> {};
    config->DlssNrPass3Intensity = std::optional<float> {};
    config->DlssNrPass3LocalStructure = std::optional<float> {};
    config->DlssNrPass3LocalTone = std::optional<float> {};
    config->DlssNrPass3SkinStructure = std::optional<float> {};
    config->DlssNrPass3AutoMask = std::optional<bool> {};

    DlssNr::RetryAfterFailure();
    DlssNr::RetryAfterFailureVk();
}

static PipelineLayout PipelineOrderFromConfig(const Config* config)
{
    return PipelineFromConfig(*config);
}

static bool ApplyPipelineOrder(Config* config, const PipelineLayout& layout)
{
    if (!layout.valid || !layout.runtimeSupported)
        return false;

    config->DlssNrPipeline = SerializePipeline(layout.nodes);
    const bool beforeSr = layout.beforeSr > 0;
    const bool afterFg = layout.afterFg > 0;
    config->DlssNrSrPlacement = beforeSr ? DlssNrStagePlacement::Before : DlssNrStagePlacement::After;
    config->DlssNrRunBeforeSr = beforeSr;
    config->DlssNrFgPlacement = afterFg ? DlssNrStagePlacement::After : DlssNrStagePlacement::Before;

    std::array<unsigned int, MaxPassCount> order { 0u, 1u, 2u };
    unsigned int next = 0;
    for (const auto& node : layout.nodes)
    {
        if (node.stage == PipelineStage::Nr && next < MaxPassCount)
            order[next++] = node.profile;
    }
    while (next < MaxPassCount)
    {
        for (unsigned int candidate = 0; candidate < MaxPassCount; ++candidate)
        {
            if (std::find(order.begin(), order.begin() + next, candidate) == order.begin() + next)
            {
                order[next++] = candidate;
                break;
            }
        }
    }
    config->DlssNrPassOrder = SerializePassOrder(order);
    // Keep the legacy Passes key in sync with every NR node, including nodes on both sides of SR/RR.
    config->DlssNrPasses = std::max(DlssNr::PipelineNrCount(layout), 1u);
    DlssNr::RetryAfterFailure();
    DlssNr::RetryAfterFailureVk();
    return true;
}

static bool ApplyLegacyPlacements(Config* config, DlssNrStagePlacement srPlacement,
                                  DlssNrStagePlacement fgPlacement)
{
    config->DlssNrSrPlacement = srPlacement;
    config->DlssNrRunBeforeSr = srPlacement == DlssNrStagePlacement::Before;
    config->DlssNrFgPlacement = fgPlacement;

    const auto legacy = LegacyPipeline(*config);
    if (!legacy.valid || !legacy.runtimeSupported)
        return false;
    return ApplyPipelineOrder(config, legacy);
}

static bool ApplyPipelinePassCount(Config* config, unsigned int requested)
{
    auto layout = PipelineFromConfig(*config);
    if (!layout.valid)
        return false;

    requested = std::clamp(requested, 1u, MaxPassCount);
    auto count = layout.beforeSr + layout.betweenSrFg + layout.afterFg;
    while (count < requested)
    {
        unsigned int profile = 0;
        while (profile < MaxPassCount && std::find_if(layout.nodes.begin(), layout.nodes.end(),
                   [profile](const PipelineNode& node) { return IsNrNode(node) && node.profile == profile; }) !=
                   layout.nodes.end())
            ++profile;
        if (profile >= MaxPassCount)
            return false;
        layout.nodes.insert(layout.nodes.begin() + layout.fgIndex, { PipelineStage::Nr, profile });
        layout = AnalysePipeline(std::move(layout.nodes));
        if (!layout.valid)
            return false;
        count = layout.beforeSr + layout.betweenSrFg + layout.afterFg;
    }
    while (count > requested)
    {
        const auto last = std::find_if(layout.nodes.rbegin(), layout.nodes.rend(),
            [](const PipelineNode& node) { return IsNrNode(node); });
        if (last == layout.nodes.rend())
            return false;
        layout.nodes.erase(std::next(last).base());
        layout = AnalysePipeline(std::move(layout.nodes));
        if (!layout.valid)
            return false;
        count = layout.beforeSr + layout.betweenSrFg + layout.afterFg;
    }
    return ApplyPipelineOrder(config, layout);
}

static bool ApplyPipelineProfileOrder(Config* config, const std::array<unsigned int, MaxPassCount>& order)
{
    auto layout = PipelineFromConfig(*config);
    if (!layout.valid || !DlssNr::IsValidPassOrder(order))
        return false;

    unsigned int next = 0;
    for (auto& node : layout.nodes)
    {
        if (node.stage == PipelineStage::Nr && next < MaxPassCount)
            node.profile = order[next++];
    }
    if (next == 0)
        return false;
    layout = AnalysePipeline(std::move(layout.nodes));
    return ApplyPipelineOrder(config, layout);
}

static std::string PipelineOrderChinese(const PipelineLayout& layout)
{
    std::string result = "\xE5\x8E\x9F\xE5\xA7\x8B";
    for (const auto& node : layout.nodes)
    {
        result += " \xE2\x86\x92 ";
        result += PipelineNodeLabel(node);
    }
    return result;
}

static void RenderPipelineEditor(Config* config)
{
    ImGui::SeparatorText(MENU_TEXT("Pipeline editor", u8"\u6D41\u6C34\u7EBF\u7F16\u8F91\u5668"));
    ImGui::TextWrapped("%s", MENU_TEXT(
        "Drag SR/RR, FG, or any NR layer to build the live path. NR layers keep their identity, so repeated NR nodes can have different profiles.",
        u8"\u62D6\u52A8 SR/RR\u3001FG \u6216\u4EFB\u610F NR \u5C42\u5373\u53EF\u7EC4\u5408\u5B9E\u65F6\u8DEF\u5F84\u3002NR \u5C42\u4FDD\u7559\u81EA\u8EAB\u6807\u8BC6\uFF0C\u56E0\u6B64\u53EF\u4EE5\u521B\u5EFA\u5E26\u4E0D\u540C\u914D\u7F6E\u7684\u91CD\u590D NR \u8282\u70B9\u3002"));

    const auto current = PipelineOrderFromConfig(config);
    auto order = current.nodes;
    const unsigned int nrCount = current.beforeSr + current.betweenSrFg + current.afterFg;
    bool changed = false;
    bool rejected = false;

    if (nrCount < MaxPassCount && ImGui::SmallButton(MENU_TEXT("+ NR layer##pipeline-add", u8"+ \u6DFB\u52A0 NR \u5C42##pipeline-add")))
    {
        unsigned int profile = 0;
        while (profile < MaxPassCount && std::find_if(order.begin(), order.end(),
                   [profile](const PipelineNode& node) { return IsNrNode(node) && node.profile == profile; }) != order.end())
            ++profile;
        if (profile < MaxPassCount)
        {
            const auto fg = std::find_if(order.begin(), order.end(),
                [](const PipelineNode& node) { return node.stage == PipelineStage::Fg; });
            order.insert(fg, { PipelineStage::Nr, profile });
            const auto candidate = AnalysePipeline(order);
            changed = ApplyPipelineOrder(config, candidate);
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(nrCount <= 1);
    if (ImGui::SmallButton(MENU_TEXT("- NR layer##pipeline-remove", u8"- \u5220\u9664 NR \u5C42##pipeline-remove")))
    {
        const auto last = std::find_if(order.rbegin(), order.rend(),
            [](const PipelineNode& node) { return IsNrNode(node); });
        if (last != order.rend())
        {
            order.erase(std::next(last).base());
            const auto candidate = AnalysePipeline(order);
            changed = ApplyPipelineOrder(config, candidate);
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled(MENU_TEXT("%u / %u NR layers", u8"%u / %u \u4E2A NR \u5C42"), nrCount, MaxPassCount);

    const float cardWidth = std::max(108.0f,
        (ImGui::GetContentRegionAvail().x - 24.0f * std::max(1u, static_cast<unsigned int>(order.size()) - 1u)) /
        std::max(1u, static_cast<unsigned int>(order.size())));
    bool isDragging = false;
    for (int index = 0; index < static_cast<int>(order.size()); ++index)
    {
        ImGui::PushID(index);
        const std::string label = PipelineNodeLabel(order[index]) + "##pipeline-stage";

        // BUG FIX 4: 增强UI视觉反馈 - 高亮显示正在拖动的节点
        isDragging = ImGui::GetDragDropPayload() != nullptr &&
                     ImGui::GetDragDropPayload()->IsDataType("DLSS_NR_PIPELINE_STAGE");
        if (isDragging)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.3f, 0.5f, 0.8f, 0.8f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.4f, 0.6f, 0.9f, 0.9f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.5f, 0.7f, 1.0f, 1.0f));
        }

        ImGui::Button(label.c_str(), ImVec2(cardWidth, 0.0f));

        if (isDragging)
        {
            ImGui::PopStyleColor(3);
        }

        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
        {
            ImGui::SetDragDropPayload("DLSS_NR_PIPELINE_STAGE", &index, sizeof(index));
            ImGui::TextUnformatted(PipelineNodeLabel(order[index]).c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DLSS_NR_PIPELINE_STAGE"))
            {
                if (payload->DataSize == sizeof(int))
                {
                    const int source = *static_cast<const int*>(payload->Data);
                    if (source >= 0 && source < static_cast<int>(order.size()) && source != index)
                    {
                        auto candidateNodes = order;
                        const auto moved = candidateNodes[source];
                        candidateNodes.erase(candidateNodes.begin() + source);
                        candidateNodes.insert(candidateNodes.begin() + index, moved);
                        const auto candidate = AnalysePipeline(std::move(candidateNodes));

                        // BUG FIX 2: 验证SR/RR过渡 - 确保SR节点前后的数据流正确
                        bool validTransition = true;
                        if (candidate.valid)
                        {
                            // 检查SR/RR节点位置，确保数据传输正确
                            if (candidate.srIndex > 0 && candidate.srIndex < candidate.nodes.size())
                            {
                                // SR前后必须有有效的数据流
                                validTransition = candidate.runtimeSupported;
                            }

                            if (validTransition && ApplyPipelineOrder(config, candidate))
                                changed = true;
                            else
                                rejected = true;
                        }
                        else
                        {
                            rejected = true;
                        }
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::PopID();
        if (index + 1 < static_cast<int>(order.size()))
        {
            ImGui::SameLine();
            ImGui::TextDisabled("\xE2\x86\x92");
            ImGui::SameLine();
        }
    }

    if (changed)
        ImGui::TextDisabled("%s", MENU_TEXT("Pipeline order applied; the next frame rebuilds the affected stage.",
                                             u8"\u6D41\u6C34\u7EBF\u987A\u5E8F\u5DF2\u5E94\u7528\uFF1B\u4E0B\u4E00\u5E27\u4F1A\u91CD\u5EFA\u53D7\u5F71\u54CD\u7684\u9636\u6BB5\u3002"));
    if (rejected || (current.valid && !current.runtimeSupported))
        ImGui::TextWrapped("%s", MENU_TEXT(
            "This order is not accepted by the pipeline parser. Keep SR/RR and FG unique and place NR layers in one contiguous block.",
            u8"\u8BE5\u987A\u5E8F\u672A\u901A\u8FC7\u6D41\u6C34\u7EBF\u89E3\u6790\u3002\u8BF7\u4FDD\u6301 SR/RR \u548C FG \u5404\u4E00\u4E2A\uFF0C\u5E76\u5C06 NR \u5C42\u653E\u5728\u540C\u4E00\u4E2A\u8FDE\u7EED\u5757\u4E2D\u3002"));
    else if (current.valid && current.requiresStageIsolation)
        ImGui::TextWrapped("%s", MENU_TEXT(
            "This layout crosses two resolution boundaries. The current runtime keeps the first NR block and skips the unsafe second boundary; it will not rebuild one temporal feature twice in a submission.",
            u8"\u8BE5\u5E03\u5C40\u8DE8\u8D8A\u4E24\u4E2A\u5206\u8FA8\u7387\u8FB9\u754C\u3002\u5F53\u524D\u8FD0\u884C\u65F6\u4FDD\u7559\u7B2C\u4E00\u4E2A NR \u5757\uFF0C\u8DF3\u8FC7\u4E0D\u5B89\u5168\u7684\u7B2C\u4E8C\u4E2A\u8FB9\u754C\uFF1B\u4E0D\u4F1A\u5728\u540C\u4E00\u6B21\u63D0\u4EA4\u4E2D\u91CD\u5EFA\u540C\u4E00\u4E2A\u65F6\u57DF\u7279\u6027\u3002"));
    else
        ImGui::TextDisabled("%s", MENU_TEXT(
            "Supported examples keep all NR layers on one side of SR/RR: NR -> NR -> SR/RR -> FG, or SR/RR -> NR -> NR -> FG.",
            u8"\u652F\u6301\u793A\u4F8B\u4F1A\u5C06 NR \u5C42\u653E\u5728 SR/RR \u7684\u540C\u4E00\u4FA7\uFF1ANR \u2192 NR \u2192 SR/RR \u2192 FG\uFF0C\u6216 SR/RR \u2192 NR \u2192 NR \u2192 FG\u3002"));
}

static void RenderNrLayerBody(Config* config, unsigned int source)
{
    static const char* styles[] = {
        MENU_TEXT("Standard", u8"\u6807\u51C6"),
        MENU_TEXT("Natural", u8"\u81EA\u7136"),
        MENU_TEXT("Cinematic", u8"\u7535\u5F71")
    };
    static const char* inheritedStyles[] = {
        MENU_TEXT("Auto (inherit pass 1)", u8"\u81EA\u52A8\uFF08\u7EE7\u627F\u7B2C 1 \u5C42\uFF09"),
        MENU_TEXT("Standard", u8"\u6807\u51C6"),
        MENU_TEXT("Natural", u8"\u81EA\u7136"),
        MENU_TEXT("Cinematic", u8"\u7535\u5F71")
    };

    if (source == 0)
    {
        int style = static_cast<int>(std::min(config->DlssNrStyle.value_or_default(), 2u));
        if (ImGui::Combo(MENU_TEXT("Style##nr-dynamic", u8"\u98CE\u683C##nr-dynamic"), &style, styles,
                         IM_ARRAYSIZE(styles)))
            config->DlssNrStyle = static_cast<uint32_t>(style);
        ResetOptionButton(MENU_TEXT("Reset##nr-dynamic-style", u8"\u91CD\u7F6E##nr-dynamic-style"),
                          &config->DlssNrStyle, 0u);
        DeferredSlider(MENU_TEXT("Intensity##nr-dynamic", u8"\u5F3A\u5EA6##nr-dynamic"), &config->DlssNrIntensity,
                       0.0f, 2.0f, 1.0f);
        DeferredSlider(MENU_TEXT("Local structure##nr-dynamic", u8"\u5C40\u90E8\u7ED3\u6784##nr-dynamic"),
                       &config->DlssNrLocalStructure, 0.0f, 2.0f, 1.0f);
        DeferredSlider(MENU_TEXT("Local tone##nr-dynamic", u8"\u5C40\u90E8\u8272\u8C03##nr-dynamic"), &config->DlssNrLocalTone,
                       0.0f, 2.0f, 1.0f);
        DeferredSlider(MENU_TEXT("Skin structure##nr-dynamic", u8"\u76AE\u80A4\u7ED3\u6784##nr-dynamic"),
                       &config->DlssNrSkinStructure, -1.0f, 2.0f, -1.0f);
        bool mask = config->DlssNrAutoMask.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Auto skin mask##nr-dynamic", u8"\u81EA\u52A8\u76AE\u80A4\u8499\u7248##nr-dynamic"), &mask))
            config->DlssNrAutoMask = mask;
        ResetOptionButton(MENU_TEXT("Reset##nr-dynamic-mask", u8"\u91CD\u7F6E##nr-dynamic-mask"),
                          &config->DlssNrAutoMask, true);
        return;
    }

    if (source == 1)
    {
        InheritedProfileCombo(MENU_TEXT("Style##nr-dynamic", u8"\u98CE\u683C##nr-dynamic"), &config->DlssNrPass2Style,
                              inheritedStyles, IM_ARRAYSIZE(inheritedStyles));
        ResetInheritedOptionButton(MENU_TEXT("Reset##nr-dynamic-style", u8"\u91CD\u7F6E##nr-dynamic-style"),
                                   &config->DlssNrPass2Style);
        DeferredSlider(MENU_TEXT("Intensity##nr-dynamic", u8"\u5F3A\u5EA6##nr-dynamic"), &config->DlssNrPass2Intensity,
                       0.0f, 2.0f, config->DlssNrIntensity.value_or_default(), "%.2f", true);
        DeferredSlider(MENU_TEXT("Local structure##nr-dynamic", u8"\u5C40\u90E8\u7ED3\u6784##nr-dynamic"),
                       &config->DlssNrPass2LocalStructure, 0.0f, 2.0f,
                       config->DlssNrLocalStructure.value_or_default(), "%.2f", true);
        DeferredSlider(MENU_TEXT("Local tone##nr-dynamic", u8"\u5C40\u90E8\u8272\u8C03##nr-dynamic"), &config->DlssNrPass2LocalTone,
                       0.0f, 2.0f, 0.0f, "%.2f", true);
        DeferredSlider(MENU_TEXT("Skin structure##nr-dynamic", u8"\u76AE\u80A4\u7ED3\u6784##nr-dynamic"),
                       &config->DlssNrPass2SkinStructure, -1.0f, 2.0f,
                       config->DlssNrSkinStructure.value_or_default(), "%.2f", true);
        bool mask = config->DlssNrPass2AutoMask.has_value() ? config->DlssNrPass2AutoMask.value()
                                                              : config->DlssNrAutoMask.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Auto skin mask##nr-dynamic", u8"\u81EA\u52A8\u76AE\u80A4\u8499\u7248##nr-dynamic"), &mask))
            config->DlssNrPass2AutoMask = mask;
        ResetInheritedOptionButton(MENU_TEXT("Reset##nr-dynamic-mask", u8"\u91CD\u7F6E##nr-dynamic-mask"),
                                   &config->DlssNrPass2AutoMask);
        return;
    }

    InheritedProfileCombo(MENU_TEXT("Style##nr-dynamic", u8"\u98CE\u683C##nr-dynamic"), &config->DlssNrPass3Style,
                          inheritedStyles, IM_ARRAYSIZE(inheritedStyles));
    ResetInheritedOptionButton(MENU_TEXT("Reset##nr-dynamic-style", u8"\u91CD\u7F6E##nr-dynamic-style"),
                               &config->DlssNrPass3Style);
    DeferredSlider(MENU_TEXT("Intensity##nr-dynamic", u8"\u5F3A\u5EA6##nr-dynamic"), &config->DlssNrPass3Intensity,
                   0.0f, 2.0f, config->DlssNrIntensity.value_or_default(), "%.2f", true);
    DeferredSlider(MENU_TEXT("Local structure##nr-dynamic", u8"\u5C40\u90E8\u7ED3\u6784##nr-dynamic"),
                   &config->DlssNrPass3LocalStructure, 0.0f, 2.0f,
                   config->DlssNrLocalStructure.value_or_default(), "%.2f", true);
    DeferredSlider(MENU_TEXT("Local tone##nr-dynamic", u8"\u5C40\u90E8\u8272\u8C03##nr-dynamic"), &config->DlssNrPass3LocalTone,
                   0.0f, 2.0f, 0.0f, "%.2f", true);
    DeferredSlider(MENU_TEXT("Skin structure##nr-dynamic", u8"\u76AE\u80A4\u7ED3\u6784##nr-dynamic"),
                   &config->DlssNrPass3SkinStructure, -1.0f, 2.0f,
                   config->DlssNrSkinStructure.value_or_default(), "%.2f", true);
    bool mask = config->DlssNrPass3AutoMask.has_value() ? config->DlssNrPass3AutoMask.value()
                                                          : config->DlssNrAutoMask.value_or_default();
    if (ImGui::Checkbox(MENU_TEXT("Auto skin mask##nr-dynamic", u8"\u81EA\u52A8\u76AE\u80A4\u8499\u7248##nr-dynamic"), &mask))
        config->DlssNrPass3AutoMask = mask;
    ResetInheritedOptionButton(MENU_TEXT("Reset##nr-dynamic-mask", u8"\u91CD\u7F6E##nr-dynamic-mask"),
                               &config->DlssNrPass3AutoMask);
}

static void RenderNrLayerEditor(Config* config)
{
    const auto pipeline = DlssNr::PipelineFromConfig(*config);
    const unsigned int pipelinePasses = pipeline.valid ? DlssNr::PipelineNrCount(pipeline) : 0u;
    const unsigned int configuredPasses = pipelinePasses > 0 ? pipelinePasses
                                                             : config->DlssNrPasses.value_or_default();
    if (pipelinePasses > 0 && config->DlssNrPasses.value_or_default() != pipelinePasses)
        config->DlssNrPasses = pipelinePasses;
    int activePasses = static_cast<int>(std::clamp(configuredPasses, 1u, DlssNr::MaxPassCount));
    auto order = DlssNr::PassOrder(*config);

    ImGui::SeparatorText(MENU_TEXT("NR layer stack", u8"NR \u5C42\u53E0"));
    ImGui::TextWrapped("%s", MENU_TEXT(
        "Insert up to three sequential NR layers. Drag a layer to change the order used by DX12 and native Vulkan; each layer keeps its own effect and mask settings.",
        u8"\u6700\u591A\u63D2\u5165\u4E09\u5C42\u8FDE\u7EED NR\u3002\u62D6\u52A8\u5C42\u5373\u53EF\u6539\u53D8 DX12 \u4E0E\u539F\u751F Vulkan \u7684\u5B9E\u9645\u987A\u5E8F\uFF1B\u6BCF\u5C42\u4FDD\u7559\u72EC\u7ACB\u7684\u6548\u679C\u4E0E\u8499\u7248\u8BBE\u7F6E\u3002"));

    if (ImGui::SmallButton(MENU_TEXT("+ NR layer##nr-stack-add", u8"+ \u6DFB\u52A0 NR \u5C42##nr-stack-add")))
    {
        ApplyPipelinePassCount(config, static_cast<unsigned int>(activePasses + 1));
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(MENU_TEXT("- Remove last layer##nr-stack-remove", u8"- \u79FB\u9664\u672B\u5C42##nr-stack-remove")))
    {
        ApplyPipelinePassCount(config, static_cast<unsigned int>(std::max(activePasses - 1, 1)));
    }
    ImGui::SameLine();
    ImGui::TextDisabled(MENU_TEXT("%d / %u active", u8"%d / %u \u5C42\u5DF2\u542F\u7528"), activePasses,
                        DlssNr::MaxPassCount);

    bool reordered = false;

    // BUG FIX 4: \u6DFB\u52A0\u62D6\u62FD\u63D0\u793A\u548C\u89C6\u89C9\u589E\u5F3A
    static int hoveredLayer = -1;
    const ImGuiPayload* dragPayload = ImGui::GetDragDropPayload();
    const bool isDraggingLayer = dragPayload && dragPayload->IsDataType("DLSS_NR_LAYER");

    for (int logical = 0; logical < activePasses; ++logical)
    {
        const unsigned int source = order[logical];
        ImGui::PushID("nr-dynamic-layer");
        ImGui::PushID(static_cast<int>(source));
        const char* stored = source == 0 ? MENU_TEXT("Pass 1", u8"\u7B2C 1 \u5C42")
                                         : (source == 1 ? MENU_TEXT("Pass 2", u8"\u7B2C 2 \u5C42")
                                                        : MENU_TEXT("Pass 3", u8"\u7B2C 3 \u5C42"));

        // BUG FIX 4: \u9AD8\u4EAE\u663E\u793A\u62D6\u62FD\u76EE\u6807\u533A\u57DF
        if (isDraggingLayer && hoveredLayer == logical)
        {
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.3f, 0.6f, 0.9f, 0.5f));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.4f, 0.7f, 1.0f, 0.6f));
        }

        const bool open = ImGui::TreeNodeEx("nr-layer-card", ImGuiTreeNodeFlags_DefaultOpen,
                                            MENU_TEXT("NR layer %d  (%s)", u8"NR \u7B2C %d \u5C42\uFF08%s\uFF09"), logical + 1,
                                            stored);

        if (isDraggingLayer && hoveredLayer == logical)
        {
            ImGui::PopStyleColor(2);
        }

        // \u68C0\u6D4B\u9F20\u6807\u60AC\u505C
        if (ImGui::IsItemHovered() && isDraggingLayer)
            hoveredLayer = logical;

        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
        {
            const int sourceIndex = logical;
            ImGui::SetDragDropPayload("DLSS_NR_LAYER", &sourceIndex, sizeof(sourceIndex));
            ImGui::Text(MENU_TEXT("NR layer %d", u8"NR \u7B2C %d \u5C42"), logical + 1);
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DLSS_NR_LAYER"))
            {
                if (payload->DataSize == sizeof(int))
                {
                    const int sourceIndex = *static_cast<const int*>(payload->Data);
                    if (sourceIndex >= 0 && sourceIndex < activePasses && sourceIndex != logical)
                    {
                        // BUG FIX 3: 修复配置映射问题 - 使用std::swap确保正确交换
                        auto candidate = order;

                        // 使用临时变量存储要移动的profile ID
                        const unsigned int movedProfile = candidate[sourceIndex];

                        // 根据拖动方向进行移位操作
                        int i;
                        if (sourceIndex < logical)
                        {
                            // 从前往后拖：将中间的元素前移
                            for (i = sourceIndex; i < logical; ++i)
                                candidate[i] = candidate[i + 1];
                        }
                        else
                        {
                            // 从后往前拖：将中间的元素后移
                            for (i = sourceIndex; i > logical; --i)
                                candidate[i] = candidate[i - 1];
                        }

                        // 将拖动的profile放到目标位置
                        candidate[logical] = movedProfile;

                        // 验证新顺序的有效性并应用
                        if (DlssNr::IsValidPassOrder(candidate))
                        {
                            // 应用新的profile顺序到pipeline
                            reordered = ApplyPipelineProfileOrder(config, candidate);

                            // BUG FIX 1: 确保pipeline重建时同步更新passes计数
                            if (reordered)
                            {
                                DlssNr::RetryAfterFailure();
                                DlssNr::RetryAfterFailureVk();
                            }
                        }
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (open)
        {
            ImGui::TextDisabled(MENU_TEXT("Stored profile: %s", u8"\u5B58\u50A8\u914D\u7F6E\uFF1A%s"), stored);
            RenderNrLayerBody(config, source);
            ImGui::TreePop();
        }
        ImGui::PopID();
        ImGui::PopID();
        if (reordered)
            break;
    }

    // BUG FIX 4: \u62D6\u62FD\u7ED3\u675F\u540E\u91CD\u7F6E\u60AC\u505C\u72B6\u6001
    if (!isDraggingLayer)
        hoveredLayer = -1;

    if (reordered)
        ImGui::TextDisabled("%s", MENU_TEXT("NR layer order applied; the next frame rebuilds the stack.",
                                             u8"NR \u5C42\u987A\u5E8F\u5DF2\u5E94\u7528\uFF1B\u4E0B\u4E00\u5E27\u4F1A\u91CD\u5EFA\u5C42\u53E0\u3002"));
}

void RenderMenu(Config* config, float menuResScale)
{

    // DLSS Neural Rendering -----------------------------
    ImGui::Spacing();
    if (auto ch = ScopedCollapsingHeader(MENU_TEXT("DLSS Neural Rendering", u8"DLSS \u795E\u7ECF\u6E32\u67D3"));
        ch.IsHeaderOpen())
    {
        ScopedIndent indent {};
        ImGui::Spacing();

        bool enabled = config->DlssNrEnabled.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Enable Neural Rendering", u8"\u542F\u7528\u795E\u7ECF\u6E32\u67D3"), &enabled))
            config->DlssNrEnabled = enabled;
        ResetOptionButton(MENU_TEXT("Reset##nr-enabled", u8"\u91CD\u7F6E##nr-enabled"), &config->DlssNrEnabled, false);

        ImGui::SameLine();
        if (ImGui::SmallButton(MENU_TEXT("Restore DLSS-NR defaults##nr-all", u8"\u6062\u590D DLSS-NR \u9ED8\u8BA4##nr-all")))
        {
            ResetDlssNrSettings(config);
            ImGuiToast resetNotice { ImGuiToastType::Info, 4000 };
            resetNotice.setTitle(MENU_TEXT("DLSS-NR", u8"DLSS-NR"));
            resetNotice.setContent(MENU_TEXT("DLSS-NR settings restored to stable defaults.",
                                             u8"DLSS-NR \u8BBE\u7F6E\u5DF2\u6062\u590D\u4E3A\u7A33\u5B9A\u9ED8\u8BA4\u503C\u3002"));
            ImGui::InsertNotification(resetNotice);
        }

        HelpMarker(MENU_TEXT("Synthesises detail in the upscaler's frame, before frame generation sees it."
                             "\n\nNeeds two similarly named files beside OptiScaler, one character apart:"
                             "\n  nvngx_dlssnr.dll       NVIDIA's model (~165 MB) -- you supply it"
                             "\n  nvngx.dll_dlssnr.dll   the forwarder (~13 KB) -- ships in this package"
                             "\nUndocumented and driven directly, so none of this is officially supported.",
                             u8"\u5728\u8d85\u5206\u8fa8\u7387\u5668\u8f93\u51fa\u7684\u753b\u9762\u4e2d\u5408\u6210\u7ec6\u8282\uff0c\u4f7f\u5e27\u751f\u6210\u4f7f\u7528\u5904\u7406\u540e\u7684\u753b\u9762\u3002"
                             u8"\n\nOptiScaler \u76ee\u5f55\u4e2d\u9700\u8981\u4e24\u4e2a\u540d\u79f0\u76f8\u4f3c\u3001\u4ec5\u5dee\u4e00\u4e2a\u5b57\u7b26\u7684\u6587\u4ef6\uff1a"
                             u8"\n  nvngx_dlssnr.dll       NVIDIA \u6a21\u578b\uff08\u7ea6 165 MB\uff0c\u9700\u81ea\u884c\u63d0\u4f9b\uff09"
                             u8"\n  nvngx.dll_dlssnr.dll   \u8f6c\u53d1\u5668\uff08\u7ea6 13 KB\uff0c\u968f\u5305\u63d0\u4f9b\uff09"
                             u8"\n\u8be5\u63a5\u53e3\u672a\u516c\u5f00\u6587\u6863\uff0c\u529f\u80fd\u901a\u8fc7\u76f4\u63a5\u8c03\u7528\u5b9e\u73b0\uff0c\u56e0\u6b64\u4e0d\u5c5e\u4e8e\u5b98\u65b9\u652f\u6301\u3002"));

        RenderPipelineEditor(config);

        const auto activeFeature = State::Instance().currentFeature;
        const bool nativeDx12 = activeFeature == nullptr ||
                                (activeFeature->Api() == API::DX12 && !activeFeature->IsWithDx12());
        const bool nativeVulkan = State::Instance().api == API::Vulkan &&
                                  (activeFeature == nullptr || !activeFeature->IsWithDx12());
        const bool beforeSrConfigured = ShouldRunBeforeSR();
        // The pre-SR + after-FG combination is intentionally not exposed: it can deadlock
        // the present path or overwrite the generated image in affected games.
        const bool afterFgConfigured = IsAfterFGConfigured();

        bool finishedPicture = config->DlssNrFinishedPicture.value_or_default();
        ImGui::BeginDisabled(afterFgConfigured);
        if (ImGui::Checkbox(MENU_TEXT("Apply NR to the finished picture", u8"\u5E94\u7528\u5230\u6700\u7EC8\u753B\u9762"),
                            &finishedPicture))
        {
            config->DlssNrFinishedPicture = finishedPicture;
            DlssNr::RetryAfterFailure();
            DlssNr::RetryAfterFailureVk();
        }
        ResetOptionButton(MENU_TEXT("Reset##nr-finished", u8"\u91CD\u7F6E##nr-finished"),
                          &config->DlssNrFinishedPicture, false);
        ImGui::EndDisabled();
        HelpMarker(MENU_TEXT(
            "Apply NR after the game has finished its lighting and effects. This may help with green noise.\n"
            "Works with frame generation on or off in native DirectX 12 games, including SDR, HDR10 and scRGB.\n"
            "It can also change the HUD and menus. Enable Run the model before Super Resolution to generate the changes earlier.",
            u8"\u5728\u6e38\u620f\u5b8c\u6210\u5149\u7167\u548c\u7279\u6548\u540e\u5e94\u7528 NR\uff0c\u53ef\u80fd\u6709\u52a9\u4e8e\u51cf\u8f7b\u7eff\u8272\u566a\u70b9\u3002\n"
            u8"\u9002\u7528\u4e8e\u539f\u751f DirectX 12 \u6e38\u620f\uff0c\u53ef\u5728\u542f\u7528\u6216\u5173\u95ed\u5e27\u751f\u6210\u65f6\u4f7f\u7528\uff08\u5305\u62ec SDR\u3001HDR10 \u548c scRGB\uff09\u3002\n"
            u8"\u8fd9\u4e5f\u53ef\u80fd\u6539\u53d8 HUD \u548c\u83dc\u5355\u3002\u82e5\u8981\u66f4\u65e9\u751f\u6210\u4fee\u6539\uff0c\u8bf7\u542f\u7528\u201c\u5728\u8d85\u5206\u8fa8\u7387\u524d\u8fd0\u884c\u6a21\u578b\u201d\u3002"));
        if (finishedPicture && enabled)
        {
            if (!nativeDx12)
                ImGui::TextWrapped("%s", MENU_TEXT("This option needs a native DirectX 12 game.",
                                                   u8"\u6B64\u9009\u9879\u9700\u8981\u539F\u751F DirectX 12 \u6E38\u620F\u3002"));
            else
            {
                const auto status = DlssNr::FinishedPictureStatus();
                ImGui::TextWrapped("%s", MenuText::Translate(status.c_str()));
            }
        }

        if (ImGui::TreeNode(MENU_TEXT("Compatibility inspector (legacy placement)",
                                      u8"\u517c\u5bb9\u6027\u68c0\u67e5\u5668\uff08\u65e7\u7248\u4f4d\u7f6e\u63a7\u5236\uff09")))
        {
        ImGui::TextWrapped("%s", MENU_TEXT(
            "The drag editor above is the primary control. This inspector keeps the older INI-style controls for keyboard users and compatibility checks.",
            u8"\u4e0a\u65b9\u7684\u62d6\u653e\u7f16\u8f91\u5668\u662f\u4e3b\u8981\u5165\u53e3\u3002\u6b64\u68c0\u67e5\u5668\u4fdd\u7559\u65e7\u7248 INI \u98ce\u683c\u63a7\u5236\uff0c\u65b9\u4fbf\u952e\u76d8\u7528\u6237\u548c\u517c\u5bb9\u6027\u68c0\u67e5\u3002"));
        int pipelineChoice = beforeSrConfigured ? 0 : (afterFgConfigured ? 2 : 1);
        const char* pipelineChoices[] = {
            MENU_TEXT("NR -> SR/RR -> FG", u8"NR \u2192 SR/RR \u2192 FG"),
            MENU_TEXT("SR/RR -> NR -> FG", u8"SR/RR \u2192 NR \u2192 FG"),
            MENU_TEXT("SR/RR -> FG -> NR (DX12)", u8"SR/RR \u2192 FG \u2192 NR\uff08DX12\uff09")
        };
        if (ImGui::Combo(MENU_TEXT("NR processing order", u8"NR \u5904\u7406\u987A\u5E8F"), &pipelineChoice,
                         pipelineChoices, IM_ARRAYSIZE(pipelineChoices)))
        {
            const bool beforeSr = pipelineChoice == 0;
            const bool afterFg = pipelineChoice == 2;
            ApplyLegacyPlacements(config,
                                  beforeSr ? DlssNrStagePlacement::Before : DlssNrStagePlacement::After,
                                  afterFg ? DlssNrStagePlacement::After : DlssNrStagePlacement::Before);
        }
        if (ResetOptionButton(MENU_TEXT("Reset##nr-pipeline", u8"\u91CD\u7F6E##nr-pipeline"),
                              &config->DlssNrSrPlacement, DlssNrStagePlacement::After))
        {
            ApplyLegacyPlacements(config, DlssNrStagePlacement::After, DlssNrStagePlacement::Before);
        }
        HelpMarker(MENU_TEXT("Choose the complete order in one place. Native Vulkan pre-SR/RR requires FP16 input; other formats fall back to post-SR/RR NR. After-FG NR is supported only on native DX12 and cannot be combined with pre-SR NR for stability.",
                             u8"\u5728\u6B64\u4E00\u6B21\u8BBE\u7F6E\u5B8C\u6574\u987A\u5E8F\u3002Vulkan SR/RR \u524D NR \u9700\u8981 FP16 \u8F93\u5165\uFF0C\u5176\u4ED6\u683C\u5F0F\u4F1A\u56DE\u9000\u5230 SR/RR \u540E NR\u3002FG \u540E NR \u4EC5\u652F\u6301\u539F\u751F DX12\uFF0C\u4E14\u4E3A\u4E86\u7A33\u5B9A\u6027\u4E0D\u80FD\u4E0E SR \u524D NR \u540C\u65F6\u542F\u7528\u3002"));

        if (ImGui::TreeNode(MENU_TEXT("Advanced per-stage overrides", u8"\u9ad8\u7ea7\u5206\u9636\u6bb5\u8986\u76d6")))
        {
        int srPlacement = ShouldRunBeforeSR() ? 0 : 1;
        const char* srPlacements[] = {
            MENU_TEXT("Before SR/RR (Original -> NR -> SR/RR)",
                      u8"\u0053\u0052\u002F\u0052\u0052\u524D\uFF08\u539F\u59CB\u0020\u2192\u0020\u004E\u0052\u0020\u2192\u0020\u0053\u0052\u002F\u0052\u0052\uFF09"),
            MENU_TEXT("After SR/RR (Original -> SR/RR -> NR)",
                      u8"\u0053\u0052\u002F\u0052\u0052\u540E\uFF08\u539F\u59CB\u0020\u2192\u0020\u0053\u0052\u002F\u0052\u0052\u0020\u2192\u0020\u004E\u0052\uFF09")
        };
        if (ImGui::Combo(MENU_TEXT("NR placement relative to SR/RR", u8"\u76F8\u5BF9\u4E8E\u0020\u0053\u0052\u002F\u0052\u0052\u7684\u0020\u004E\u0052\u0020\u4F4D\u7F6E"),
                         &srPlacement, srPlacements, IM_ARRAYSIZE(srPlacements)))
        {
            const auto placement = srPlacement == 0 ? DlssNrStagePlacement::Before : DlssNrStagePlacement::After;
            ApplyLegacyPlacements(config, placement,
                                  placement == DlssNrStagePlacement::Before
                                      ? DlssNrStagePlacement::Before
                                      : config->DlssNrFgPlacement.value_or_default());
        }
        if (ResetOptionButton(MENU_TEXT("Reset##nr-sr-placement", u8"\u91CD\u7F6E##nr-sr-placement"),
                              &config->DlssNrSrPlacement, DlssNrStagePlacement::After))
        {
            ApplyLegacyPlacements(config, DlssNrStagePlacement::After,
                                  DlssNrStagePlacement::Before);
        }
        HelpMarker(MENU_TEXT("Before SR/RR lets the temporal upscaler accumulate the NR result. After SR/RR is the stable default and fallback for unsupported Vulkan input formats.",
                             u8"SR/RR \u524d\u5904\u7406\u53ef\u8ba9\u65f6\u57df\u653e\u5927\u5668\u7d2f\u79ef NR \u7ed3\u679c\u3002SR/RR \u540e\u662f\u7a33\u5b9a\u9ed8\u8ba4\u503c\uff0c\u4e5f\u662f Vulkan \u4e0d\u652f\u6301\u7684\u8f93\u5165\u683c\u5f0f\u7684\u56de\u9000\u4f4d\u7f6e\u3002"));

        if (beforeSrConfigured)
        {
            ImGui::TextDisabled("%s", MENU_TEXT("After-FG NR is hidden while pre-SR NR is enabled.",
                                                  u8"\u542F\u7528 SR \u524D NR \u65F6\u5DF2\u9690\u85CF FG \u540E NR\u3002"));
        }
        else
        {
            int fgPlacement = afterFgConfigured ? 1 : 0;
            const char* fgPlacements[] = {
                MENU_TEXT("Before FG (Original -> SR/RR -> NR -> FG)",
                          u8"\u0046\u0047\u524D\uFF08\u539F\u59CB\u0020\u2192\u0020\u0053\u0052\u002F\u0052\u0052\u0020\u2192\u0020\u004E\u0052\u0020\u2192\u0046\u0047\uFF09"),
                MENU_TEXT("After FG (Original -> SR/RR -> FG -> NR)",
                          u8"\u0046\u0047\u540E\uFF08\u539F\u59CB\u0020\u2192\u0053\u0052\u002F\u0052\u0052\u0020\u2192\u0046\u0047\u0020\u2192\u004E\u0052\uFF09")
            };
            if (ImGui::Combo(MENU_TEXT("NR placement relative to Frame Generation", u8"\u76F8\u5BF9\u4E8E\u5E27\u751F\u6210\u7684\u0020\u004E\u0052\u0020\u4F4D\u7F6E"),
                             &fgPlacement, fgPlacements, IM_ARRAYSIZE(fgPlacements)))
            {
                ApplyLegacyPlacements(config, DlssNrStagePlacement::After,
                                      fgPlacement == 1 ? DlssNrStagePlacement::After
                                                       : DlssNrStagePlacement::Before);
            }
            if (ResetOptionButton(MENU_TEXT("Reset##nr-fg-placement", u8"\u91CD\u7F6E##nr-fg-placement"),
                                  &config->DlssNrFgPlacement, DlssNrStagePlacement::Before))
                ApplyLegacyPlacements(config, DlssNrStagePlacement::After,
                                      DlssNrStagePlacement::Before);
            HelpMarker(MENU_TEXT("After FG is a late pass immediately before the real Present and is supported only on native DirectX 12. Other APIs use the before-FG fallback.",
                                 u8"FG \u540E\u5904\u7406\u662F\u771F\u6B63 Present \u524D\u7684\u6700\u540E\u4E00\u6B65\uFF0C\u4EC5\u652F\u6301\u539F\u751F DX12\u3002\u5176\u4ED6 API \u4F1A\u56DE\u9000\u5230 FG \u524D\u5904\u7406\u3002"));
        }
        ImGui::TreePop();
        }
        ImGui::TreePop();
        }

        const bool afterFgActive = ShouldRunAfterFG();
        const char* order = PipelineOrderDescription();
        const auto orderChinese = PipelineOrderChinese(PipelineFromConfig(*config));
        ImGui::TextWrapped("%s %s", MENU_TEXT("Current pipeline:", u8"\u5F53\u524D\u5904\u7406\u987A\u5E8F\uFF1A"),
                           MenuText::Get(order, orderChinese.c_str()));
        if (afterFgConfigured && !afterFgActive)
            ImGui::TextWrapped("%s", MENU_TEXT(
                "NR runs before FG: late output requires native DX12 without an FG presentation pipeline. Generated frames cannot safely share the real frame's guides.",
                u8"NR \u5DF2\u56DE\u9000\u5230 FG \u524D\uFF1A\u6700\u7EC8\u8F93\u51FA\u9700\u8981\u539F\u751F DX12 \u4E14\u65E0 FG \u5448\u73B0\u7BA1\u7EBF\u3002\u63D2\u5E27\u4E0D\u80FD\u76F4\u63A5\u590D\u7528\u771F\u5B9E\u5E27\u7684\u6DF1\u5EA6\u548C\u8FD0\u52A8\u6570\u636E\u3002"));
        if (finishedPicture && HasFrameGenerationPipeline())
            ImGui::TextWrapped("%s", MENU_TEXT(
                "Finished-picture mode is bypassed while FG owns presentation; NR stays at the upscaler.",
                u8"FG \u63A5\u7BA1\u5448\u73B0\u65F6\u8DF3\u8FC7\u6700\u7EC8\u753B\u9762\u6A21\u5F0F\uFF1BNR \u4ECD\u5728\u8D85\u5206\u9636\u6BB5\u8FD0\u884C\u3002"));
        if (afterFgConfigured)
            ImGui::TextWrapped("%s", MENU_TEXT("FinishedPicture is ignored while After FG is selected.",
                                                u8"\u9009\u62E9\u0046\u0047\u540E\u0020\u004E\u0052\u65F6\uFF0C\u0046\u0069\u006E\u0069\u0073\u0068\u0065\u0064\u0050\u0069\u0063\u0074\u0075\u0072\u0065\u4F1A\u88AB\u5FFD\u7565\u3002"));

        bool beforeSr = ShouldRunBeforeSR();
        const bool rayReconstruction = activeFeature && activeFeature->GetUpscalerType() == Upscaler::DLSSD;
        const bool deferredActive = !finishedPicture && config->DlssNrDeferredDlss.value_or_default() && !rayReconstruction && !afterFgConfigured;

        if (!finishedPicture)
        {
            bool residualAcrossRr = config->DlssNrResidualAcrossRr.value_or_default();
            ImGui::BeginDisabled(deferredActive || !beforeSr);
            if (ImGui::Checkbox(MENU_TEXT("Carry the pre-SR edit across RR (experimental)",
                                           u8"\u5C06 SR \u524D\u7F16\u8F91\u8DE8\u8D8A RR\uFF08\u5B9E\u9A8C\u6027\uFF09"),
                                &residualAcrossRr))
                config->DlssNrResidualAcrossRr = residualAcrossRr;
            ResetOptionButton(MENU_TEXT("Reset##nr-residual-across-rr", u8"\u91CD\u7F6E##nr-residual-across-rr"),
                              &config->DlssNrResidualAcrossRr, false);
            ImGui::EndDisabled();
            HelpMarker(MENU_TEXT(
                "Only with Apply before Super Resolution on and the game's Ray Reconstruction active.\n"
                "Runs the model before SR but leaves the colour input untouched, then adds its edit back onto the RR+SR output so it survives RR's denoise.\n"
                "The edit is carried as a motion-vector-reprojected temporal accumulator: the per-frame ray-trace noise averages out, the enhancement stays. Inert otherwise.",
                u8"\u4ec5\u5728\u542f\u7528\u201c\u8d85\u5206\u8fa8\u7387\u524d\u5e94\u7528\u201d\u4e14\u6e38\u620f\u542f\u7528 Ray Reconstruction \u65f6\u6709\u6548\u3002\n"
                u8"\u6a21\u578b\u5728 SR \u524d\u8fd0\u884c\uff0c\u4f46\u4e0d\u4fee\u6539\u989c\u8272\u8f93\u5165\uff1b\u968f\u540e\u5c06\u4fee\u6539\u52a0\u56de RR+SR \u8f93\u51fa\uff0c\u4f7f\u5176\u4e0d\u88ab RR \u964d\u566a\u6d88\u9664\u3002\n"
                u8"\u4fee\u6539\u4f1a\u901a\u8fc7\u8fd0\u52a8\u77e2\u91cf\u91cd\u6295\u5f71\u7684\u65f6\u95f4\u7d2f\u79ef\u5668\u8de8\u5e27\u4fdd\u7559\uff1a\u9010\u5e27\u5149\u7ebf\u8ffd\u8e2a\u566a\u70b9\u4f1a\u88ab\u5e73\u5747\uff0c\u589e\u5f3a\u7ec6\u8282\u5219\u4fdd\u6301\u7a33\u5b9a\u3002\u5176\u4ed6\u60c5\u51b5\u4e0b\u6b64\u9009\u9879\u4e0d\u751f\u6548\u3002"));

            ImGui::BeginDisabled(deferredActive || !beforeSr || !residualAcrossRr);
            float residualBlend = config->DlssNrResidualAcrossRrBlend.value_or_default();
            if (ImGui::SliderFloat(MENU_TEXT("Detail accumulation rate", u8"\u7EC6\u8282\u7D2F\u79EF\u901F\u7387"),
                                   &residualBlend, 0.01f, 1.0f, "%.2f"))
                config->DlssNrResidualAcrossRrBlend = std::clamp(residualBlend, 0.01f, 1.0f);
            ResetOptionButton(MENU_TEXT("Reset##nr-residual-blend", u8"\u91CD\u7F6E##nr-residual-blend"),
                              &config->DlssNrResidualAcrossRrBlend, 0.08f);
            ImGui::EndDisabled();
            HelpMarker(MENU_TEXT(
                "How fast the carried edit builds up. Lower = stabler but slower to appear; 1.0 = no accumulation (each frame's raw residual, which flickers). Default 0.08.",
                u8"\u63a7\u5236\u7d2f\u79ef\u4fee\u6539\u7684\u5efa\u7acb\u901f\u5ea6\u3002\u6570\u503c\u8d8a\u4f4e\u8d8a\u7a33\u5b9a\uff0c\u4f46\u6548\u679c\u663e\u73b0\u8d8a\u6162\uff1b1.0 \u8868\u793a\u4e0d\u8fdb\u884c\u7d2f\u79ef\uff08\u6bcf\u5e27\u76f4\u63a5\u4f7f\u7528\u539f\u59cb\u6b8b\u5dee\uff0c\u53ef\u80fd\u95ea\u70c1\uff09\u3002\u9ed8\u8ba4\u503c\u4e3a 0.08\u3002"));

        }
        bool deferredDlss = config->DlssNrDeferredDlss.value_or_default();
        int precisionChoice = config->DlssNrPrecision.value_or_default() == 2 ? 1 : 0;
        const char* precisions[] = { MENU_TEXT("FP8 (NVIDIA DLL)", u8"FP8\uFF08NVIDIA DLL\uFF09"),
                                     MENU_TEXT("attempt at NVFP4 hybrid", u8"\u5C1D\u8BD5 NVFP4 \u6DF7\u5408\u7CBE\u5EA6") };
        if (ImGui::Combo(MENU_TEXT("Model precision", u8"\u6A21\u578B\u7CBE\u5EA6"), &precisionChoice, precisions,
                         IM_ARRAYSIZE(precisions)))
            config->DlssNrPrecision = precisionChoice == 1 ? 2u : 0u;
        ResetOptionButton(MENU_TEXT("Reset##nr-precision", u8"\u91CD\u7F6E##nr-precision"),
                          &config->DlssNrPrecision, 0u);
        if (precisionChoice == 1)
            HelpMarker(MENU_TEXT("VERY minor improvements on Blackwell.",
                                 u8"Blackwell\uff08RTX 50 \u7cfb\u5217\uff09\u4e0a\u4ec5\u6709\u6781\u5c0f\u6539\u8fdb\u3002"));
        const auto hybridStatus = DlssNrNative::Status();
        if (hybridStatus.rfind("Restart required:", 0) == 0 ||
            (precisionChoice == 1 && hybridStatus.find("fallback") != std::string::npos))
            ImGui::TextWrapped("%s", MenuText::Translate(hybridStatus.c_str()));

        ImGui::Spacing();
        ImGui::SeparatorText(MENU_TEXT("Model resolution and passes", u8"\u6a21\u578b\u5206\u8fa8\u7387\u4e0e\u6b21\u6570"));
        static int pendingScale = -1;
        int scalePercent = pendingScale >= 0
                               ? pendingScale
                               : (int) lroundf(config->DlssNrWorkingScale.value_or_default() * 100.0f);
        if (ImGui::SliderInt(MENU_TEXT("NR render scale", u8"NR \u6e32\u67d3\u6bd4\u4f8b"), &scalePercent,
                             25, 200, "%d%%"))
            pendingScale = scalePercent;
        if (ImGui::IsItemDeactivatedAfterEdit() && pendingScale >= 0)
        {
            config->DlssNrWorkingScale = std::clamp(pendingScale, 25, 200) / 100.0f;
            pendingScale = -1;
        }
        if (ResetOptionButton(MENU_TEXT("Reset##nr-scale", u8"\u91CD\u7F6E##nr-scale"),
                              &config->DlssNrWorkingScale, 1.0f))
            pendingScale = -1;
        HelpMarker(MENU_TEXT("100% runs at native resolution. Lower values reduce model cost; values above 100% supersample. Only the model's contribution is resized; the game's frame remains full size.",
                             u8"100% \u4e3a\u539f\u751f\u5206\u8fa8\u7387\u3002\u4f4e\u4e8e 100% \u53ef\u964d\u4f4e\u6a21\u578b\u5f00\u9500\uff0c\u9ad8\u4e8e 100% \u4f1a\u8d85\u91c7\u6837\u3002\u53ea\u7f29\u653e\u6a21\u578b\u8f93\u5165\uff0c\u6e38\u620f\u753b\u9762\u4fdd\u6301\u539f\u5c3a\u5bf8\u3002"));

        const auto visiblePipeline = DlssNr::PipelineFromConfig(*config);
        const unsigned int visiblePipelinePasses = visiblePipeline.valid
                                                       ? DlssNr::PipelineNrCount(visiblePipeline)
                                                       : 0u;
        const unsigned int effectivePipelinePasses = visiblePipelinePasses > 0
                                                         ? visiblePipelinePasses
                                                         : config->DlssNrPasses.value_or_default();
        if (visiblePipelinePasses > 0 && config->DlssNrPasses.value_or_default() != visiblePipelinePasses)
            config->DlssNrPasses = visiblePipelinePasses;
        int passes = (int) std::clamp(effectivePipelinePasses, 1u, DlssNr::MaxPassCount);
        if (ImGui::SliderInt(MENU_TEXT("NR model passes", u8"NR \u6a21\u578b\u6b21\u6570"), &passes, 1,
                             (int) DlssNr::MaxPassCount, passes == 1 ? "%d" :
                             MENU_TEXT("%dx model cost", u8"%d\u500D\u6A21\u578B\u5F00\u9500")))
            ApplyPipelinePassCount(config, static_cast<unsigned int>(std::clamp(
                passes, 1, (int) DlssNr::MaxPassCount)));
        if (ResetOptionButton(MENU_TEXT("Reset##nr-passes", u8"\u91CD\u7F6E##nr-passes"),
                              &config->DlssNrPasses, 1u))
        {
            ApplyPipelinePassCount(config, 1u);
            passes = 1;
        }
        const auto syncedPipeline = DlssNr::PipelineFromConfig(*config);
        if (syncedPipeline.valid)
            passes = (int) std::clamp(DlssNr::PipelineNrCount(syncedPipeline), 1u,
                                      DlssNr::MaxPassCount);
        const bool showPass2 = passes >= 2;
        const bool showPass3 = passes >= 3;
        if (nativeVulkan)
            ImGui::TextWrapped(MENU_TEXT("Vulkan (experimental): last evaluated %u / requested %u passes.",
                u8"Vulkan\uff08\u5b9e\u9a8c\u6027\uff09\uff1a\u6700\u8fd1\u6267\u884c %u / \u8bf7\u6c42 %u \u6b21\u3002"),
                DlssNr::ActivePassesVk(), config->DlssNrPasses.value_or_default());
        else
            HelpMarker(MENU_TEXT("Each additional pass is a separate model layer and costs roughly another model evaluation.",
                                 u8"\u6bcf\u589e\u52a0\u4e00\u6b21\u90fd\u4f1a\u8fd0\u884c\u72ec\u7acb\u6a21\u578b\u5c42\uff0c\u4ee3\u4ef7\u7ea6\u4e3a\u518d\u6267\u884c\u4e00\u6b21\u6a21\u578b\u63a8\u7406\u3002"));

        RenderNrLayerEditor(config);

        if (!showPass2)
            ImGui::TextDisabled("%s", MENU_AUTO("Pass 2/3 controls are hidden in 1-pass mode."));
        else if (!showPass3)
            ImGui::TextDisabled("%s", MENU_AUTO("Pass 3 controls appear when 3-pass mode is selected."));

        if (!finishedPicture)
        {
            ImGui::BeginDisabled(afterFgConfigured);
            if (ImGui::Checkbox(MENU_TEXT("Generate before SR, apply after SR (DLSS)",
                                           u8"SR \u524D\u751F\u6210\uFF0CSR \u540E\u5E94\u7528\uFF08DLSS\uFF09"),
                                &deferredDlss))
                config->DlssNrDeferredDlss = deferredDlss;
            ResetOptionButton(MENU_TEXT("Reset##nr-deferred", u8"\u91CD\u7F6E##nr-deferred"),
                              &config->DlssNrDeferredDlss, false);
            ImGui::EndDisabled();
            HelpMarker(MENU_TEXT("Experimental: the game raster stays clean. NR runs on a render-size copy, then"
                                 "\na private DLSS SR feature upscales its signed contribution for application after SR."
                                 "\nThe contribution is encoded around neutral grey; DLSS may distort it or flicker."
                                 "\nRequires an NVIDIA DLSS SR runtime. No spatial/FSR fallback is used on failure."
                                 "\nOverrides the pre-SR checkbox, not RR. Native Vulkan is not supported."
                                 "\nNR's displayed GPU time excludes the additional DLSS/composition cost."
                                 "\nDisable frame hold, debug views and comparison modes for this experiment.",
                                 u8"\u5b9e\u9a8c\u529f\u80fd\uff1a\u6e38\u620f\u539f\u59cb\u753b\u9762\u4fdd\u6301\u4e0d\u53d8\u3002NR \u5728\u6e32\u67d3\u5206\u8fa8\u7387\u526f\u672c\u4e0a\u8fd0\u884c\uff0c\u518d\u7531\u79c1\u6709 DLSS SR \u7279\u6027\u653e\u5927\u5176\u6709\u7b26\u53f7\u7684\u8d21\u732e\uff0c\u4ee5\u4fbf\u5728 SR \u540e\u53e0\u52a0\u3002"
                                 u8"\n\u8d21\u732e\u56f4\u7ed5\u4e2d\u6027\u7070\u8272\u7f16\u7801\uff1bDLSS \u53ef\u80fd\u4f7f\u5176\u5931\u771f\u6216\u4ea7\u751f\u95ea\u70c1\u3002"
                                 u8"\n\u9700\u8981 NVIDIA DLSS SR runtime\u3002\u5931\u8d25\u65f6\u4e0d\u4f1a\u56de\u9000\u5230\u7a7a\u95f4\u6216 FSR \u5904\u7406\u3002"
                                 u8"\n\u6b64\u9879\u8986\u76d6 SR \u524d\u590d\u9009\u6846\uff0c\u4f46\u4e0d\u8986\u76d6 RR\u3002\u539f\u751f Vulkan \u4e0d\u652f\u6301\u3002"
                                 u8"\n\u663e\u793a\u7684 NR GPU \u8017\u65f6\u4e0d\u5305\u542b\u989d\u5916 DLSS/\u5408\u6210\u5f00\u9500\u3002"
                                 u8"\n\u5b9e\u9a8c\u65f6\u8bf7\u5173\u95ed\u753b\u9762\u4fdd\u6301\u3001\u8c03\u8bd5\u89c6\u56fe\u548c\u5bf9\u6bd4\u6a21\u5f0f\u3002"));
            if (deferredDlss)
                ImGui::TextWrapped("%s %s", MENU_TEXT("Residual DLSS:", u8"\u6B8B\u5DEE DLSS\uFF1A"),
                                   MENU_AUTO(DlssNr::DeferredDlssStatus().c_str()));
            ImGui::BeginDisabled(!deferredDlss || rayReconstruction);
            bool residualFg = config->DlssNrResidualFg.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("NR every second frame (NVIDIA FG, experimental)",
                                           u8"\u6BCF\u9694\u4E00\u5E27\u8FDB\u884C NR\uFF08NVIDIA FG\uFF0C\u5B9E\u9A8C\u6027\uFF09"),
                                &residualFg))
                config->DlssNrResidualFg = residualFg;
            ResetOptionButton(MENU_TEXT("Reset##nr-residual-fg", u8"\u91CD\u7F6E##nr-residual-fg"),
                              &config->DlssNrResidualFg, false);
            HelpMarker(MENU_TEXT("Uses NVIDIA interpolation on the DLSS-upscaled residual, not full game frames."
                                 "\nBuffers the matching clean SR image and residual by one rendered frame."
                                 "\nWARNING: later game effects may still use newer-frame data; motion blur,"
                                 "\nlighting effects and UI may not align. Adds latency and GPU/VRAM cost."
                                 "\nRequires a working NVIDIA FG runtime, low-resolution non-jittered motion vectors."
                                 "\nWith no motion texture: sample-and-hold applies each residual to two CURRENT"
                                 "\nframes, with no residual FG or raster delay. Fresh private NR/SR samples use"
                                 "\nzero guides with history reset; the game's own upscaler still needs valid inputs."
                                 "\nCuts and failed evaluations reset history; rejected FG output retains clean colour.",
                                 u8"\u6b64\u9009\u9879\u5bf9 DLSS \u653e\u5927\u540e\u7684\u6b8b\u5dee\u4f7f\u7528 NVIDIA \u5e27\u63d2\u503c\uff0c\u800c\u4e0d\u662f\u5bf9\u5b8c\u6574\u6e38\u620f\u5e27\u63d2\u503c\u3002"
                                 u8"\n\u5339\u914d\u7684\u5e72\u51c0 SR \u753b\u9762\u548c\u6b8b\u5dee\u4f1a\u7f13\u5b58\u4e00\u4e2a\u6e32\u67d3\u5e27\u3002"
                                 u8"\n\u8b66\u544a\uff1a\u540e\u7eed\u6e38\u620f\u7279\u6548\u4ecd\u53ef\u80fd\u4f7f\u7528\u66f4\u65b0\u5e27\u7684\u6570\u636e\uff1b\u8fd0\u52a8\u6a21\u7cca\u3001\u5149\u7167\u7279\u6548\u548c UI \u53ef\u80fd\u4e0d\u540c\u6b65\u3002\u6b64\u9009\u9879\u4f1a\u589e\u52a0\u5ef6\u8fdf\u4ee5\u53ca GPU/\u663e\u5b58\u5f00\u9500\u3002"
                                 u8"\n\u9700\u8981\u53ef\u7528\u7684 NVIDIA FG runtime \u548c\u4f4e\u5206\u8fa8\u7387\u3001\u975e\u6296\u52a8\u8fd0\u52a8\u77e2\u91cf\u3002"
                                 u8"\n\u6ca1\u6709\u8fd0\u52a8\u7eb9\u7406\u65f6\uff1a\u91c7\u6837\u4fdd\u6301\u4f1a\u5c06\u6bcf\u4e2a\u6b8b\u5dee\u5e94\u7528\u5230\u5f53\u524d\u7684\u4e24\u5e27\uff0c\u4e0d\u6267\u884c\u6b8b\u5dee FG \u6216\u5149\u6805\u5ef6\u8fdf\u3002\u65b0\u7684\u79c1\u6709 NR/SR \u6837\u672c\u4f7f\u7528\u96f6\u5f15\u5bfc\u5e76\u91cd\u7f6e\u5386\u53f2\uff1b\u6e38\u620f\u81ea\u8eab\u7684\u653e\u5927\u5668\u4ecd\u9700\u8981\u6709\u6548\u8f93\u5165\u3002"
                                 u8"\n\u955c\u5934\u5207\u6362\u548c\u8bc4\u4f30\u5931\u8d25\u4f1a\u91cd\u7f6e\u5386\u53f2\uff1b\u88ab\u62d2\u7edd\u7684 FG \u8f93\u51fa\u4f1a\u4fdd\u7559\u5e72\u51c0\u989c\u8272\u3002"));
            bool approxCamera = config->DlssNrResidualFgApproxCamera.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Allow approximate FG camera guides (experimental)",
                                           u8"\u5141\u8BB8\u8FD1\u4F3C FG \u76F8\u673A\u5F15\u5BFC\uFF08\u5B9E\u9A8C\u6027\uFF09"),
                                &approxCamera))
                config->DlssNrResidualFgApproxCamera = approxCamera;
            ResetOptionButton(MENU_TEXT("Reset##nr-approx-camera", u8"\u91CD\u7F6E##nr-approx-camera"),
                              &config->DlssNrResidualFgApproxCamera, false);
            HelpMarker(MENU_TEXT("Explicit fallback for games/bridges without full camera transforms."
                                 "\nUses real motion vectors, but approximate projection and camera transforms."
                                 "\nCamera movement and disocclusions may produce artifacts. Not reference-quality guides.",
                                 u8"\u4e3a\u672a\u63d0\u4f9b\u5b8c\u6574\u76f8\u673a\u53d8\u6362\u7684\u6e38\u620f\u6216\u6865\u63a5\u5c42\u63d0\u4f9b\u663e\u5f0f\u56de\u9000\u65b9\u6848\u3002"
                                 u8"\n\u4ecd\u4f7f\u7528\u771f\u5b9e\u8fd0\u52a8\u77e2\u91cf\uff0c\u4f46\u6295\u5f71\u548c\u76f8\u673a\u53d8\u6362\u4e3a\u8fd1\u4f3c\u503c\u3002"
                                 u8"\n\u76f8\u673a\u79fb\u52a8\u548c\u906e\u6321\u533a\u53d8\u5316\u53ef\u80fd\u4ea7\u751f\u4f2a\u5f71\uff1b\u8fd9\u4e0d\u662f\u53c2\u8003\u7ea7\u5f15\u5bfc\u6570\u636e\u3002"));
            ImGui::EndDisabled();
        }
        else if (beforeSr)
            ImGui::TextWrapped("%s %s", MENU_TEXT("Pre-SR changes:", u8"SR \u524D\u53D8\u66F4\uFF1A"),
                               MENU_AUTO(DlssNr::DeferredDlssStatus().c_str()));

        bool afterRR = config->DlssNrApplyAfterRR.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Apply after Ray Reconstruction (DX12)",
                                       u8"\u5728\u5149\u7EBF\u91CD\u5EFA\u540E\u5E94\u7528\uFF08DX12\uFF09"),
                            &afterRR))
            config->DlssNrApplyAfterRR = afterRR;
        ResetOptionButton(MENU_TEXT("Reset##nr-after-rr", u8"\u91CD\u7F6E##nr-after-rr"),
                          &config->DlssNrApplyAfterRR, true);
        ImGui::TextDisabled("%s", MENU_TEXT(
            "RR reuses the NR pass count and render scale above.",
            u8"RR \u4F1A\u590D\u7528\u4E0A\u65B9\u7684 NR \u6B21\u6570\u548C\u6E32\u67D3\u6BD4\u4F8B\u3002"));
        HelpMarker(MENU_TEXT("Requires the game's native Ray Reconstruction option. RR denoises and upscales"
                             "\nfirst; NR then processes its output before frame generation."
                             "\nThis does not add RR to games without the required rendering buffers."
                             "\nThe NR pass count and render scale above are shared with the RR path, so one set of controls"
                             "\ncontinues to describe the actual cost."
                             "\nNative Vulkan does not use these DX12 controls.",
                             u8"\u9700\u8981\u6e38\u620f\u542f\u7528\u539f\u751f Ray Reconstruction\u3002RR \u4f1a\u5148\u8fdb\u884c\u964d\u566a\u548c\u653e\u5927\uff0c\u7136\u540e NR \u5728\u5e27\u751f\u6210\u524d\u5904\u7406 RR \u7684\u8f93\u51fa\u3002"
                             u8"\n\u82e5\u6e38\u620f\u7f3a\u5c11\u6240\u9700\u6e32\u67d3\u7f13\u51b2\u533a\uff0c\u6b64\u9009\u9879\u4e0d\u4f1a\u4e3a\u5176\u589e\u52a0 RR\u3002"
                              u8"\n\u4e0a\u65b9\u7684 NR \u6b21\u6570\u548c\u6e32\u67d3\u6bd4\u4f8b\u4e0e RR \u5171\u7528\uff0c\u4fee\u6539\u540e\u4f1a\u540c\u65f6\u5f71\u54cd\u4e24\u6761\u8def\u5f84\u3002"
                             u8"\n\u539f\u751f Vulkan \u4e0d\u4f7f\u7528\u8fd9\u4e9b DX12 \u63a7\u4ef6\u3002"));
        HelpMarker(MENU_TEXT(
            "NR uses the same pass count, render scale and per-pass profiles after RR as it does after SR.",
            u8"RR \u540E NR \u4F7F\u7528\u4E0E SR \u8DEF\u5F84\u76F8\u540C\u7684\u6B21\u6570\u3001\u6E32\u67D3\u6BD4\u4F8B\u548C\u6BCF\u6B21\u6A21\u578B\u914D\u7F6E."));

        // The toggle can be bound to a key, and nobody would think to look for it under Keybinds
        // unless told. Dimmed, because it is a note rather than a setting.
        ImGui::TextDisabled(MENU_TEXT("Can be toggled with a key -- bind it under Keybinds, \"Neural Rendering\".",
                                      u8"\u53EF\u901A\u8FC7\u6309\u952E\u5207\u6362\u2014\u2014\u8BF7\u5728\u201C\u6309\u952E\u7ED1\u5B9A\u201D\u7684\u201C\u795E\u7ECF\u6E32\u67D3\u201D\u4E2D\u8BBE\u7F6E\u3002"));

        bool applyModel = config->DlssNrApplyModel.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Apply the model", u8"\u5E94\u7528\u6A21\u578B"), &applyModel))
            config->DlssNrApplyModel = applyModel;
        ResetOptionButton(MENU_TEXT("Reset##nr-apply-model", u8"\u91CD\u7F6E##nr-apply-model"),
                          &config->DlssNrApplyModel, true);

        HelpMarker(MENU_TEXT(
            "Whether the model's edit is applied. Off shows the clean upscaler frame while the"
            "\npass keeps running -- so with Hold frame (under Compare) you can freeze a"
            "\nframe and toggle this to see the same frozen frame with and without Neural"
            "\nRendering. Leave it on for normal use.",
            u8"\u662F\u5426\u5E94\u7528\u6A21\u578B\u7684\u4FEE\u6539\u3002\u5173\u95ED\u65F6\u663E\u793A\u5E72\u51C0\u7684\u653E\u5927\u5668\u753B\u9762\uFF0C\u4F46\u6A21\u578B\u4ECD\u4F1A\u8FD0\u884C\u3002"
            u8"\n\u4F7F\u7528\u201C\u51BB\u7ED3\u5E27\u201D\u53EF\u51BB\u7ED3\u540C\u4E00\u753B\u9762\uFF0C\u5207\u6362\u6B64\u9879\u5BF9\u6BD4\u5F00\u5173\u795E\u7ECF\u6E32\u67D3\u524D\u540E\u6548\u679C\u3002"
            u8"\n\u6B63\u5E38\u4F7F\u7528\u65F6\u8BF7\u4FDD\u6301\u5F00\u542F."));

        if (ImGui::TreeNode(MENU_TEXT("Diagnostics and capture", u8"\u8BCA\u65AD\u4E0E\u6355\u83B7")))
        {
            bool autoCapture = config->DlssNrAutoCapture.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Automatic sample capture", u8"\u81EA\u52A8\u6355\u83B7\u6837\u672C"), &autoCapture))
                config->DlssNrAutoCapture = autoCapture;
            ResetOptionButton(MENU_TEXT("Reset##nr-auto-capture", u8"\u91CD\u7F6E##nr-auto-capture"),
                              &config->DlssNrAutoCapture, true);
            HelpMarker(MENU_TEXT(
                "After the pass has settled, write one bounded before/after sample set to the dlssnr-capture folder. The folder is beside OptiScaler and is replaced once per session.",
                u8"NR \u7A33\u5B9A\u540E\uFF0C\u5C06\u4E00\u7EC4\u6709\u9650\u5927\u5C0F\u7684\u5904\u7406\u524D\u540E\u6837\u672C\u5199\u5165 dlssnr-capture \u6587\u4EF6\u5939\u3002\u6587\u4EF6\u5939\u4F4D\u4E8E OptiScaler \u65C1\u8FB9\uFF0C\u6BCF\u6B21\u8FD0\u884C\u4F1A\u66FF\u6362\u3002"));

            if (ImGui::Button(MENU_TEXT("Capture 8 frames now", u8"\u7ACB\u5373\u6355\u83B7\u0038\u5E27")))
                RequestCapture(8);
            if (CaptureInProgress())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", MENU_TEXT("capturing...", u8"\u6B63\u5728\u6355\u83B7\u2026"));
            }

            bool scanExposure = config->DlssNrScanExposure.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Scan for exposure buffers", u8"\u626B\u63CF\u66DD\u5149\u7F13\u51B2\u533A"), &scanExposure))
                config->DlssNrScanExposure = scanExposure;
            ResetOptionButton(MENU_TEXT("Reset##nr-scan", u8"\u91CD\u7F6E##nr-scan"),
                              &config->DlssNrScanExposure, false);
            HelpMarker(MENU_TEXT(
                "Watch candidate GPU buffers that look like exposure values. It is a diagnostic scan; choose the scan as the white-point source only after anchoring and checking the result.",
                u8"\u76D1\u89C6\u53EF\u80FD\u662F\u66DD\u5149\u503C\u7684 GPU \u7F13\u51B2\u533A\u3002\u8FD9\u662F\u8BCA\u65AD\u626B\u63CF\uFF1B\u8BF7\u5148\u6821\u51C6\u5E76\u68C0\u67E5\u7ED3\u679C\uFF0C\u518D\u5C06\u626B\u63CF\u7ED3\u679C\u9009\u4E3A\u767D\u70B9\u6765\u6E90."));

            bool useProxy = config->DlssNrUseProxy.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Use driver DLSS-NR proxy", u8"\u4F7F\u7528\u9A71\u52A8\u7684\u0020DLSS-NR\u4EE3\u7406"), &useProxy))
                config->DlssNrUseProxy = useProxy;
            ResetOptionButton(MENU_TEXT("Reset##nr-proxy", u8"\u91CD\u7F6E##nr-proxy"),
                              &config->DlssNrUseProxy, false);
            bool proxyProbe = config->DlssNrProxyProbe.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Probe driver proxy first", u8"\u5148\u6D4B\u8BD5\u9A71\u52A8\u4EE3\u7406"), &proxyProbe))
                config->DlssNrProxyProbe = proxyProbe;
            ResetOptionButton(MENU_TEXT("Reset##nr-proxy-probe", u8"\u91CD\u7F6E##nr-proxy-probe"),
                              &config->DlssNrProxyProbe, false);

            bool probeD3D11 = config->DlssNrProbeD3D11.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Probe native D3D11 support", u8"\u6D4B\u8BD5\u539F\u751F\u0020D3D11\u0020\u652F\u6301"), &probeD3D11))
                config->DlssNrProbeD3D11 = probeD3D11;
            ResetOptionButton(MENU_TEXT("Reset##nr-d3d11-probe", u8"\u91CD\u7F6E##nr-d3d11-probe"),
                              &config->DlssNrProbeD3D11, false);
            ImGui::TextDisabled("%s", MENU_TEXT("Restart required for proxy and D3D11 probes.",
                                                u8"\u4EE3\u7406\u548C D3D11 \u6D4B\u8BD5\u9700\u8981\u91CD\u542F\u3002"));
            ImGui::TreePop();
        }

        // The two backends keep separate state. Vulkan also reports a transient "waiting" reason:
        // the native hook can be called during loading with an incomplete parameter block, most
        // importantly one without motion vectors. That is not a fatal model failure, but it should
        // not look like the hook was never reached.
        const bool vulkan = DlssNr::IsRunningVk();
        const char* vulkanFailure = DlssNr::FailureReasonVk();
        const char* vulkanWaiting = DlssNr::WaitingReasonVk();
        const bool vulkanFailed = vulkanFailure[0] != 0;
        const bool vulkanObserved = DlssNr::HasSeenUpscalerVk();
        const auto dx11Activity = NgxFeatureRegistry::Dx11().ReadActivity();
        const auto dx12Activity = NgxFeatureRegistry::Dx12().ReadActivity();
        const auto ngxHooks = NVNGXProxy::GetApiHookStatus();

        // Turning the pass off does not release the model, so the feature handle stays alive and
        // IsRunning keeps answering yes. Reporting a cost from that was wrong in the way that matters
        // most: the toggle is how anyone A/Bs this, so the one moment the number is read is the one
        // moment it describes the frame before last.
        if (!enabled)
        {
            ImGui::TextDisabled("%s", MENU_TEXT("Off. The model stays loaded, so turning this back on is immediate.",
                                                u8"\u5DF2\u5173\u95ED\u3002\u6A21\u578B\u4ECD\u5728\u5185\u5B58\u4E2D\uFF0C\u91CD\u65B0\u5F00\u542F\u4F1A\u7ACB\u5373\u751F\u6548\u3002"));
        }
        else if (DlssNr::IsFrameGenerationPaused())
        {
            ImGui::TextWrapped("%s", MENU_TEXT(
                "Frame generation is paused; NR is holding the clean upscaler frame and will reset its history when it resumes.",
                u8"\u5E27\u751F\u6210\u5DF2\u6682\u505C\uFF1BNR \u6B63\u5728\u4FDD\u7559\u5E72\u51C0\u7684\u653E\u5927\u5668\u753B\u9762\uFF0C\u6062\u590D\u540E\u4F1A\u91CD\u7F6E\u65F6\u95F4\u5386\u53F2\u3002"));
        }
        else if (!DlssNr::IsRunning() && !vulkan)
        {
            const bool showVulkan = vulkanFailed || vulkanObserved;
            const char* reason = vulkanFailed ? vulkanFailure : DlssNr::FailureReason();

            if (reason[0] != 0)
            {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), MENU_AUTO("Off for this session (%s): %s."),
                                   vulkanFailed ? "Vulkan" : "DX12", MENU_AUTO(reason));
                ImGui::SameLine();

                if (ImGui::SmallButton(MENU_TEXT("Retry", u8"\u91CD\u8BD5")))
                {
                    if (vulkanFailed)
                        DlssNr::RetryAfterFailureVk();
                    else
                        DlssNr::RetryAfterFailure();
                }
            }
            else if (showVulkan && vulkanWaiting[0] != 0)
                ImGui::TextWrapped(MENU_AUTO("Waiting for Vulkan inputs: %s."), MENU_AUTO(vulkanWaiting));
            else if (showVulkan)
                ImGui::TextUnformatted(MENU_AUTO("Vulkan upscaler call seen; waiting for a valid input block."));
            else if (enabled)
            {
                const auto totalCreates = dx11Activity.createCalls + dx12Activity.createCalls;
                const auto totalEvaluates = dx11Activity.evaluateCalls + dx12Activity.evaluateCalls;
                const auto totalUpscalerEvaluates = dx11Activity.upscalerEvaluateCalls +
                                                    dx12Activity.upscalerEvaluateCalls;

                if (totalCreates == 0 && totalEvaluates == 0)
                    ImGui::TextWrapped("%s", MENU_TEXT(
                        "No DX11/DX12 NGX calls have reached OptiScaler yet. Enter gameplay; if this is a DX11 game, set Dx11Upscaler=dlss_12.",
                        u8"\u76ee\u524d\u6ca1\u6709 DX11/DX12 NGX \u8c03\u7528\u8fdb\u5165 OptiScaler\u3002\u8bf7\u5148\u8fdb\u5165\u5b9e\u9645\u6e38\u620f\u753b\u9762\uff1b\u5982\u679c\u662f DX11 \u6e38\u620f\uff0c\u8bf7\u5c06 Dx11Upscaler \u8bbe\u4e3a dlss_12\u3002"));
                else if (totalCreates > 0 && totalEvaluates == 0)
                    ImGui::TextWrapped("%s", MENU_TEXT(
                        "NGX feature creation was intercepted, but Evaluate has not run yet. Enter gameplay and wait for an upscaler frame.",
                        u8"\u5df2\u62e6\u622a\u5230 NGX \u7279\u6027\u521b\u5efa\uff0c\u4f46\u5c1a\u672a\u53d1\u751f Evaluate \u8c03\u7528\u3002\u8bf7\u8fdb\u5165\u5b9e\u9645\u6e38\u620f\u753b\u9762\uff0c\u5e76\u7b49\u5f85\u653e\u5927\u5668\u5f00\u59cb\u5904\u7406\u5e27\u3002"));
                else if (totalEvaluates > 0 && totalUpscalerEvaluates == 0)
                    ImGui::TextWrapped("%s", MENU_TEXT(
                        "NGX Evaluate calls were intercepted, but none matched a tracked Super Resolution/Ray Reconstruction handle. Check the log for an NGX module or handle mismatch.",
                        u8"\u5df2\u62e6\u622a\u5230 NGX Evaluate \u8c03\u7528\uff0c\u4f46\u6ca1\u6709\u5339\u914d\u5230\u5df2\u8ffd\u8e2a\u7684\u8d85\u5206\u8fa8\u7387/\u5149\u7ebf\u91cd\u5efa\u53e5\u67c4\u3002\u8bf7\u68c0\u67e5\u65e5\u5fd7\u4e2d\u7684 NGX \u6a21\u5757\u6216\u53e5\u67c4\u4e0d\u5339\u914d\u4fe1\u606f\u3002"));
                else
                    ImGui::TextWrapped("%s", MENU_TEXT(
                        "An upscaler Evaluate call was intercepted; Neural Rendering is waiting for a usable input block or model initialization.",
                        u8"\u5df2\u62e6\u622a\u5230\u653e\u5927\u5668 Evaluate \u8c03\u7528\uff1bNeural Rendering \u6b63\u5728\u7b49\u5f85\u53ef\u7528\u8f93\u5165\uff0c\u6216\u7b49\u5f85\u6a21\u578b\u521d\u59cb\u5316\u5b8c\u6210\u3002"));

                ImGui::TextDisabled(MENU_TEXT(
                    "NGX calls: DX11 create %llu / evaluate %llu; DX12 create %llu / evaluate %llu.",
                    u8"NGX \u8c03\u7528\uff1aDX11 \u521b\u5efa %llu / \u8bc4\u4f30 %llu\uff1bDX12 \u521b\u5efa %llu / \u8bc4\u4f30 %llu\u3002"),
                    static_cast<unsigned long long>(dx11Activity.createCalls),
                    static_cast<unsigned long long>(dx11Activity.evaluateCalls),
                    static_cast<unsigned long long>(dx12Activity.createCalls),
                    static_cast<unsigned long long>(dx12Activity.evaluateCalls));

                if (ngxHooks.moduleLoaded)
                    ImGui::TextDisabled(MENU_TEXT(
                        "Native NGX hooks (routing %s): DX11 Create %s, Evaluate %s/%s; DX12 Create %s, Evaluate %s/%s.",
                        u8"\u539f\u751f NGX \u94a9\u5b50\uff08\u8def\u7531 %s\uff09\uff1aDX11 \u521b\u5efa %s\u3001\u8bc4\u4f30 %s/%s\uff1bDX12 \u521b\u5efa %s\u3001\u8bc4\u4f30 %s/%s\u3002"),
                        ngxHooks.routingHooksInstalled ? MENU_TEXT("active", u8"\u5df2\u542f\u7528")
                                                      : MENU_TEXT("inactive", u8"\u672a\u542f\u7528"),
                        ngxHooks.d3d11Create ? MENU_TEXT("on", u8"\u5df2\u63a5\u7ba1") : MENU_TEXT("off", u8"\u672a\u63a5\u7ba1"),
                        ngxHooks.d3d11Evaluate ? MENU_TEXT("on", u8"\u5df2\u63a5\u7ba1") : MENU_TEXT("off", u8"\u672a\u63a5\u7ba1"),
                        ngxHooks.d3d11EvaluateC ? MENU_TEXT("C on", u8"C \u7248\u5df2\u63a5\u7ba1") : MENU_TEXT("C off", u8"C \u7248\u672a\u63a5\u7ba1"),
                        ngxHooks.d3d12Create ? MENU_TEXT("on", u8"\u5df2\u63a5\u7ba1") : MENU_TEXT("off", u8"\u672a\u63a5\u7ba1"),
                        ngxHooks.d3d12Evaluate ? MENU_TEXT("on", u8"\u5df2\u63a5\u7ba1") : MENU_TEXT("off", u8"\u672a\u63a5\u7ba1"),
                        ngxHooks.d3d12EvaluateC ? MENU_TEXT("C on", u8"C \u7248\u5df2\u63a5\u7ba1") : MENU_TEXT("C off", u8"C \u7248\u672a\u63a5\u7ba1"));
                else
                    ImGui::TextDisabled("%s", MENU_TEXT("Native NGX module has not been loaded.",
                                                         u8"\u539f\u751f NGX \u6a21\u5757\u5c1a\u672a\u52a0\u8f7d\u3002"));

                if (dx11Activity.createCalls > 0 &&
                    config->Dx11Upscaler.value_or_default() != Upscaler::DLSS_on12)
                    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "%s", MENU_TEXT(
                        "This DX11 path is not using dlss_12. DLSS-NR requires the D3D11-on-12 DLSS backend.",
                        u8"\u5f53\u524d DX11 \u8def\u5f84\u672a\u4f7f\u7528 dlss_12\u3002DLSS-NR \u9700\u8981 D3D11-on-12 DLSS \u540e\u7aef\u3002"));
            }
        }
        else
        {
            // The elapsed time belongs here rather than only in the upscaler's breakdown: that tooltip needs
            // OptiScaler's own upscaler to have run, and with native DLSS passing through there is
            // nothing in it to hang this off.
            // Either backend's timer. They measure the same thing by different means, and only one
            // of them is running.
            const auto ms = vulkan ? DlssNr::LastGpuTimeVk() : DlssNr::LastGpuTime();

            // With "Apply the model" off the pass STILL RUNS (so Hold-frame A/B can toggle its edit on
            // a frozen frame) -- it only outputs the clean frame.
            // Enable Neural Rendering off stops the work.
            const char* runSuffix = !config->DlssNrApplyModel.value_or_default()
                                        ? MENU_TEXT("  (model running, edit hidden)",
                                                    u8"\uFF08\u6A21\u578B\u8FD0\u884C\u4E2D\uFF0C\u6548\u679C\u5DF2\u9690\u85CF\uFF09")
                                        : "";

            if (ms.has_value())
            {
                if (vulkan)
                    ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f),
                                       MENU_AUTO("Running natively on Vulkan - %.2f ms elapsed%s"), ms.value(),
                                       runSuffix);
                else
                    ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), MENU_AUTO("Running - %.2f ms elapsed%s"),
                                       ms.value(), runSuffix);
            }
            else if (vulkan)
                // Measured but not yet read: the first few frames are still in the query ring.
                ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f),
                                   MENU_AUTO("Running natively on Vulkan - %llu frames%s"), DlssNr::FramesVk(),
                                   runSuffix);
            else
                ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1.0f), MENU_AUTO("Running.%s"), runSuffix);

            ImGui::SameLine();
            ImGui::TextDisabled("(?)");
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            {
                ImGui::SetTooltip(
                    "%s", MENU_TEXT("The whole pass: the staging copies and the resolve as well as the"
                                     "\nmodel. Timing only the model would flatter the number."
                                     "\n\nCompare it against the frame time at the bottom of this window to"
                                     "\nsee what it is costing you.",
                                     u8"\u6B64\u5904\u663E\u793A\u6574\u4E2A\u5904\u7406\u6D41\u7A0B\u7684\u8017\u65F6\uFF0C\u5305\u62EC\u6682\u5B58\u590D\u5236\u548C\u7ED3\u679C\u5408\u6210\uFF0C\u800C\u4E0D\u53EA\u662F\u6A21\u578B\u63A8\u7406\u3002"
                                     "\n\n\u53EF\u4E0E\u672C\u7A97\u53E3\u5E95\u90E8\u7684\u5E27\u8017\u65F6\u5BF9\u6BD4\uFF0C\u4E86\u89E3\u5176\u6027\u80FD\u5F00\u9500\u3002"));
                if (finishedPicture)
                    ImGui::TextDisabled(MENU_TEXT("Includes time shared with other GPU work.",
                                                   u8"\u5305\u542B\u4E0E\u5176\u4ED6 GPU \u4EFB\u52A1\u5171\u4EAB\u7684\u8017\u65F6\u3002"));
            }
        }

        ImGui::Spacing();
        ImGui::PushItemWidth(220.0f * menuResScale);

        ImGui::SeparatorText(MENU_TEXT("Output and appearance", u8"\u8f93\u51fa\u4e0e\u753b\u9762\u6548\u679c"));

        if (scalePercent > 100)
            ImGui::TextDisabled(MENU_TEXT(
                "Supersampling %.2fx: the model runs ABOVE native, then\n"
                "is sampled back down. Experimental, and costly -- time grows with the area.",
                u8"\u8D85\u91C7\u6837 %.2fx\uFF1A\u6A21\u578B\u5728\u539F\u751F\u5206\u8FA8\u7387\u4EE5\u4E0A\u8FD0\u884C\uFF0C\u7136\u540E\u518D\u7F29\u56DE\u3002\n"
                u8"\u8FD9\u662F\u5B9E\u9A8C\u529F\u80FD\uFF0C\u5F00\u9500\u8F83\u9AD8\uFF1B\u8017\u65F6\u4F1A\u968F\u5904\u7406\u9762\u79EF\u589E\u52A0\u3002"),
                scalePercent / 100.0f);

        if (scalePercent > 100)
        {
            static const char* dsNames[] = { "FSR1", "Bicubic", "Catmull-Rom", "Lanczos2",
                                             "Lanczos3", "Kaiser2", "Kaiser3", "MAGIC" };
            int ds = (int) config->DlssNrScalingDownscaler.value_or_default();
            if (ds < 0 || ds >= IM_ARRAYSIZE(dsNames))
                ds = (int) Scaler::Lanczos3;

            if (ImGui::Combo(MENU_TEXT("Downscaler (NR)", u8"NR \u4E0B\u91C7\u6837\u5668"), &ds, dsNames,
                             IM_ARRAYSIZE(dsNames)))
                config->DlssNrScalingDownscaler = (Scaler) ds;
            ResetOptionButton(MENU_TEXT("Reset##nr-downscaler", u8"\u91CD\u7F6E##nr-downscaler"),
                              &config->DlssNrScalingDownscaler, Scaler::Lanczos3);

            HelpMarker(MENU_TEXT(
                "The filter that averages the model's above-native answer back to display size --"
                "\nthis is what turns supersampling into LESS noise rather than more. Sharper"
                "\nfilters (Lanczos3, Kaiser3) keep the most detail; softer ones (Bicubic,"
                "\nCatmull-Rom) are gentler on ringing. Independent of the Output Scaling"
                "\ndownscaler, so the two can differ and run at the same time.",
                u8"\u5C06\u6A21\u578B\u7684\u8D85\u91C7\u6837\u7ED3\u679C\u5E73\u5747\u7F29\u56DE\u663E\u793A\u5C3A\u5BF8\u7684\u6EE4\u955C\u2014\u2014\u5B83\u80FD\u8BA9\u8D85\u91C7\u6837\u51CF\u5C11\u566A\u58F0\uFF0C\u800C\u4E0D\u662F\u589E\u52A0\u566A\u58F0\u3002"
                u8"\nLanczos3\u3001Kaiser3 \u7B49\u9510\u5229\u6EE4\u955C\u4FDD\u7559\u66F4\u591A\u7EC6\u8282\uFF1BBicubic\u3001Catmull-Rom \u66F4\u67D4\u548C\uFF0C\u80FD\u51CF\u8F7B\u632F\u94C3\u3002"
                u8"\n\u5B83\u72EC\u7ACB\u4E8E\u8F93\u51FA\u7F29\u653E\u6EE4\u955C\uFF0C\u4E24\u8005\u53EF\u4EE5\u540C\u65F6\u4F7F\u7528\u4E0D\u540C\u8BBE\u7F6E\u3002"));
        }

        HelpMarker(MENU_TEXT(
            "What fraction of the frame the model works at. Cost falls with the square of"
            "\nthis, so half resolution is roughly a quarter of the time."
            "\n\nThe frame is never reduced. Only the model's contribution is computed small"
            "\nand enlarged, so the picture underneath is untouched whatever this says."
            "\n\nWhat it trades: the shading the model adds is broad and survives enlargement;"
            "\nthe fine structure it synthesises does not, and softens. Worth having when the"
            "\npass costs more than you want to pay for the detail it returns."
            "\n\nThe frame itself stays at full detail whatever this says -- only the"
            "\nmodel's own work is done small.",
            u8"\u6A21\u578B\u5B9E\u9645\u5904\u7406\u7684\u753B\u9762\u6BD4\u4F8B\u3002\u5F00\u9500\u5927\u81F4\u968F\u6BD4\u4F8B\u7684\u5E73\u65B9\u4E0B\u964D\uFF0C\u56E0\u6B64\u534A\u5206\u8FA8\u7387\u7EA6\u4E3A\u56DB\u5206\u4E4B\u4E00\u8017\u65F6\u3002"
            u8"\n\n\u6E38\u620F\u753B\u9762\u672C\u8EAB\u4E0D\u4F1A\u7F29\u5C0F\uFF0C\u53EA\u6709\u6A21\u578B\u7684\u8D21\u732E\u4EE5\u8F83\u5C0F\u5C3A\u5BF8\u8BA1\u7B97\u540E\u518D\u653E\u5927\uFF0C\u5E95\u5C42\u753B\u9762\u59CB\u7EC8\u4FDD\u6301\u5B8C\u6574\u3002"
            u8"\n\n\u4EE3\u4EF7\u662F\uFF1A\u6A21\u578B\u6DFB\u52A0\u7684\u5BBD\u8303\u56F4\u5149\u7167\u4ECD\u80FD\u4FDD\u7559\uFF0C\u800C\u5B83\u751F\u6210\u7684\u7EC6\u5C0F\u7ED3\u6784\u4F1A\u5728\u653E\u5927\u65F6\u53D8\u8F6F\u3002"
            u8"\n\u753B\u9762\u59CB\u7EC8\u662F\u5168\u5C3A\u5BF8\uFF0C\u53EA\u6709\u6A21\u578B\u81EA\u8EAB\u7684\u5DE5\u4F5C\u5C3A\u5BF8\u4F1A\u6539\u53D8\u3002"));

        // Meaningful only when the model runs BELOW the frame's size. At 100% -- and above, where
        // supersampling composites its down-legged answer at native -- the residual collapses to the
        // model's own picture and the two modes are identical. Keep the combo selectable so the
        // saved choice is explicit; explain the no-op instead of making the control look broken.
        {
            const bool reduced = config->DlssNrWorkingScale.value_or_default() < 0.999f;

            static const char* enlargeNames[] = {
                MENU_TEXT("Classic", u8"\u7ECF\u5178"),
                MENU_TEXT("Matched residual", u8"\u5339\u914D\u6B8B\u5DEE")
            };
            int enlarge = config->DlssNrTransfer.value_or_default() == 1 ? 1 : 0;

            // Keep both modes visible. A combo only showed the current value, which made the
            // Classic path look as if it had disappeared when the default was Matched residual.
            ImGui::TextUnformatted(MENU_TEXT("Enlargement", u8"\u653E\u5927\u65B9\u5F0F"));
            ImGui::SameLine();
            if (ImGui::RadioButton(enlargeNames[0], enlarge == 0))
            {
                enlarge = 0;
                config->DlssNrTransfer = 0u;
                DlssNr::RetryAfterFailure();
                DlssNr::RetryAfterFailureVk();
            }
            ImGui::SameLine();
            if (ImGui::RadioButton(enlargeNames[1], enlarge == 1))
            {
                enlarge = 1;
                config->DlssNrTransfer = 1u;
                DlssNr::RetryAfterFailure();
                DlssNr::RetryAfterFailureVk();
            }
            ResetOptionButton(MENU_TEXT("Reset##nr-enlargement", u8"\u91CD\u7F6E##nr-enlargement"),
                              &config->DlssNrTransfer, 1u);

            if (!reduced)
                ImGui::TextDisabled("%s", MENU_TEXT(
                    "At 100% or above, both enlargement modes are equivalent; lower NR render scale to compare them.",
                    u8"NR \u6E32\u67D3\u6BD4\u4F8B\u4E3A 100% \u6216\u66F4\u9AD8\u65F6\uFF0C\u4E24\u79CD\u653E\u5927\u65B9\u5F0F\u7ED3\u679C\u76F8\u540C\uFF1B\u964D\u4F4E NR \u6E32\u67D3\u6BD4\u4F8B\u540E\u624D\u80FD\u8FDB\u884C\u5BF9\u6BD4\u3002"));

            HelpMarker(MENU_TEXT(
                "How the model's work is brought back up when it ran below the frame's size."
                "\n\nClassic composes the model's small picture directly against the full-size"
                "\nframe. Those two disagree by the shrink's blur as well as by the model's edit,"
                "\nand the composition cannot tell them apart -- it reads the blur as brightness"
                "\nthe frame has and the model never saw. The lower the model resolution the"
                "\nlarger that error, and it is the colour shift that shows up at 50%."
                "\n\nMatched residual carries up only the model's difference and lays it on the"
                "\nframe's own proxy, so both pictures being compared are full size and the only"
                "\nthing that came from the small raster is the edit itself."
                "\n\nNo effect at 100% or above: there is no residual to carry and the two are"
                "\nidentical (supersampling brings its answer down to frame size before this)."
                "\n\nFrom hhkbble's multi-pass work on this fork.",
                u8"\u6A21\u578B\u4EE5\u4F4E\u4E8E\u753B\u9762\u5C3A\u5BF8\u8FD0\u884C\u65F6\uFF0C\u5982\u4F55\u628A\u7ED3\u679C\u653E\u5927\u56DE\u6765\u3002"
                u8"\n\nClassic \u4F1A\u628A\u5C0F\u5C3A\u5BF8\u6A21\u578B\u753B\u9762\u76F4\u63A5\u4E0E\u5168\u5C3A\u5BF8\u753B\u9762\u5408\u6210\uFF1B\u7F29\u5C0F\u9020\u6210\u7684\u6A21\u7CCA\u4F1A\u88AB\u8BEF\u8BA4\u4E3A\u6A21\u578B\u5E26\u6765\u7684\u4EAE\u5EA6\u53D8\u5316\uFF0C"
                u8"\u6BD4\u4F8B\u8D8A\u4F4E\uFF0C\u8272\u504F\u8D8A\u660E\u663E\u3002"
                u8"\n\nMatched residual \u53EA\u653E\u5927\u6A21\u578B\u4EA7\u751F\u7684\u5DEE\u5F02\uFF0C\u518D\u53E0\u52A0\u5230\u753B\u9762\u81EA\u8EAB\u7684\u4EE3\u7406\u56FE\u50CF\u4E0A\uFF0C\u56E0\u6B64\u4E0D\u4F1A\u628A\u7F29\u5C0F\u6A21\u7CCA\u5E26\u56DE\u53BB\u3002"
                u8"\n\n100% \u6216\u66F4\u9AD8\u65F6\u4E24\u8005\u7B49\u4EF7\uFF1B\u8D85\u91C7\u6837\u7ED3\u679C\u4F1A\u5148\u56DE\u5230\u753B\u9762\u5C3A\u5BF8\u3002"));
        }

        ImGui::SeparatorText(MENU_TEXT("How much of it lands", u8"\u5E94\u7528\u5F3A\u5EA6"));

        float transfer = config->DlssNrTransferStrength.value_or_default();
        if (ImGui::SliderFloat(MENU_TEXT("Detail strength", u8"\u7EC6\u8282\u5F3A\u5EA6"), &transfer, 0.0f, 2.0f,
                               "%.2f"))
            config->DlssNrTransferStrength = transfer;

        ResetOptionButton(MENU_TEXT("Reset##detail", u8"\u91CD\u7F6E##detail"),
                          &config->DlssNrTransferStrength, 1.0f);

        HelpMarker(MENU_TEXT(
            "How far the frame moves toward the model's picture, and how strongly its local detail lands."
            "\n\nThe model's answer is not added to the frame -- it is a complete picture of its"
            "\nown, rescaled so its luminance sits where the original says it should. This"
            "\nblends between the two, so both ends are real pictures and everything between"
            "\nthem is one too."
            "\n\n0 gives back exactly what the upscaler produced. 1 is the model's picture."
            "\n\nAbove 1 also boosts only the model-vs-proxy high-frequency residual, so edges and"
            "\ntexture become more visible without multiplying the broad colour grade. The residual"
            "\nis capped per pixel to avoid turning unstable model samples into flashing specks."
            "\n\nStart at 1.25; 1.5 is a stronger comparison. Intensity still controls the model itself.",
            u8"\u63A7\u5236\u753B\u9762\u5411\u6A21\u578B\u7ED3\u679C\u9760\u62E2\u591A\u5C11\uFF0C\u4EE5\u53CA\u6A21\u578B\u7EC6\u8282\u7684\u5E94\u7528\u5F3A\u5EA6\u3002"
            u8"\n\n0 \u5B8C\u5168\u8FD4\u56DE\u653E\u5927\u5668\u8F93\u51FA\uFF0C1 \u662F\u6A21\u578B\u7ED3\u679C\u3002"
            u8"\n\n\u5927\u4E8E 1 \u65F6\u8FD8\u4F1A\u589E\u5F3A\u6A21\u578B\u4E0E\u4EE3\u7406\u56FE\u4E4B\u95F4\u7684\u9AD8\u9891\u6B8B\u5DEE\uFF0C\u8BA9\u8FB9\u7F18\u548C\u7EB9\u7406\u66F4\u660E\u663E\uFF0C\u4F46\u4F1A\u6309\u50CF\u7D20\u9650\u5236\u4E0D\u7A33\u5B9A\u7684\u95EA\u70C1\u3002"
            u8"\n\n\u5EFA\u8BAE\u4ECE 1.25 \u5F00\u59CB\uFF1B1.5 \u9002\u5408\u5BF9\u6BD4\u3002\u5F3A\u5EA6\u4ECD\u63A7\u5236\u6A21\u578B\u672C\u8EAB\u3002"));

        float colour = config->DlssNrColourStrength.value_or_default();
        if (ImGui::SliderFloat(MENU_TEXT("Colour strength", u8"\u989C\u8272\u5F3A\u5EA6"), &colour, 0.0f, 4.0f,
                               "%.2f"))
            config->DlssNrColourStrength = colour;

        ResetOptionButton(MENU_TEXT("Reset##colour", u8"\u91CD\u7F6E##colour"),
                          &config->DlssNrColourStrength, 1.0f);

        HelpMarker(MENU_TEXT(
            "Whether the model's colour arrives with its light."
            "\n\n0 keeps the game's own hue exactly -- every pixel is the original colour with"
            "\nonly its brightness carrying the model's verdict. Game-accurate colour, with"
            "\nthe detail. 1 brings the model's colour as well, in its own hue, clamped into"
            "\nAP1 so nothing unreachable is asked for."
            "\n\nThis cannot shift hue on its own: it interpolates between two finished"
            "\npictures rather than adding a colour difference to one, which is what used to"
            "\nlet a warm subject come back green."
            "\n\nAbove 1 it OVER-SATURATES: the colour keeps its hue but grows more vivid,"
            "\nand rolls off at the edge of what the display can show rather than clipping"
            "\ninto a flat blown patch. 1 is the model's own colour; push past it for punch.",
            u8"\u63A7\u5236\u6A21\u578B\u7684\u989C\u8272\u662F\u5426\u968F\u4EAE\u5EA6\u4E00\u8D77\u5E94\u7528\u3002"
            u8"\n\n0 \u5B8C\u5168\u4FDD\u7559\u6E38\u620F\u539F\u8272\uFF0C\u53EA\u5C06\u6A21\u578B\u7684\u4EAE\u5EA6\u548C\u7EC6\u8282\u7ED3\u679C\u52A0\u5165\uFF1B1 \u540C\u65F6\u91C7\u7528\u6A21\u578B\u7684\u989C\u8272\uFF0C\u5E76\u9650\u5236\u5728 AP1 \u8303\u56F4\u5185\u3002"
            u8"\n\n\u6B64\u9879\u4E0D\u4F1A\u5355\u72EC\u6539\u53D8\u8272\u76F8\uFF0C\u800C\u662F\u5728\u4E24\u5F20\u5B8C\u6210\u753B\u9762\u4E4B\u95F4\u63D2\u503C\u3002"
            u8"\n\n\u5927\u4E8E 1 \u4F1A\u589E\u52A0\u9971\u548C\u5EA6\uFF0C\u4F46\u4ECD\u4FDD\u6301\u8272\u76F8\uFF1B1 \u662F\u6A21\u578B\u81EA\u8EAB\u989C\u8272\u3002"));

        float chroma = config->DlssNrChromaGuard.value_or_default();
        if (ImGui::SliderFloat(MENU_TEXT("Colour guard", u8"\u989C\u8272\u4FDD\u62A4"), &chroma, 0.0f, 4.0f,
                               chroma < 1.0f ? MENU_TEXT("off", u8"\u5173\u95ED") : "%.2f x"))
            config->DlssNrChromaGuard = std::clamp(chroma, 0.0f, 4.0f);

        ResetOptionButton(MENU_TEXT("Reset##chroma", u8"\u91CD\u7F6E##chroma"),
                          &config->DlssNrChromaGuard, 0.0f);

        HelpMarker(MENU_TEXT(
            "Bounds how far the model's hue and saturation may travel from the game's own frame."
            "\n\n1.00 keeps the frame's chroma exactly and lets only the model's luminance/detail land."
            "\n1.01 is a subtle stabiliser; 1.50 allows 50% travel. The model's luminance is"
            "\nleft intact, so this targets colour drift and magenta/shimmer in multi-pass output."
            "\n\nBelow 1.00 it is off. Start around 1.01 and increase only if colour drift remains.",
            u8"\u9650\u5236\u6A21\u578B\u8272\u76F8\u548C\u9971\u548C\u5EA6\u76F8\u5BF9\u6E38\u620F\u539F\u753B\u9762\u7684\u504F\u79FB\u8303\u56F4\u3002"
            u8"\n\n1.00 \u5B8C\u5168\u4FDD\u7559\u539F\u753B\u9762\u8272\u5EA6\uFF0C\u53EA\u5E94\u7528\u6A21\u578B\u7684\u4EAE\u5EA6\u548C\u7EC6\u8282\u3002"
            u8"\n1.01 \u662F\u8F7B\u5FAE\u9650\u5236\uFF1B1.50 \u5141\u8BB8 50% \u7684\u989C\u8272\u504F\u79FB\u3002\u8FD9\u53EF\u51CF\u5C11\u591A pass \u8F93\u51FA\u7684\u8272\u504F\u3001\u54C1\u7EA2\u548C\u95EA\u70C1\u3002"
            u8"\n\n\u4F4E\u4E8E 1.00 \u65F6\u5173\u95ED\u3002\u5EFA\u8BAE\u4ECE 1.01 \u5F00\u59CB\uFF0C\u4EC5\u5728\u4ECD\u6709\u8272\u504F\u65F6\u9010\u6B65\u589E\u52A0."));

        // Experimental. 0 off (soft knee), 1 Neutwo + our composition, 2 Neutwo + pure-inverse replace,
        // 3 hybrid+composed, 4 hybrid+replace (identity midtones + unclipped highlights). Always shown.
        static const char* reversibleNames[] = {
            MENU_TEXT("Off (soft knee)", u8"\u5173\u95ED\uFF08\u8F6F\u819D\uFF09"),
            MENU_TEXT("Neutwo proxy + composed", u8"Neutwo \u4EE3\u7406 + \u5408\u6210"),
            MENU_TEXT("Neutwo proxy + replace", u8"Neutwo \u4EE3\u7406 + \u66FF\u6362"),
            MENU_TEXT("Hybrid proxy + composed", u8"\u6DF7\u5408\u4EE3\u7406 + \u5408\u6210"),
            MENU_TEXT("Hybrid proxy + replace", u8"\u6DF7\u5408\u4EE3\u7406 + \u66FF\u6362")
        };
        int reversible = (int) config->DlssNrReversibleMode.value_or_default();
        if (reversible < 0 || reversible > 4)
            reversible = 0;
        if (ImGui::Combo(MENU_TEXT("Reversible proxy (experimental)", u8"\u53EF\u9006\u4EE3\u7406\uFF08\u5B9E\u9A8C\u6027\uFF09"),
                         &reversible, reversibleNames, IM_ARRAYSIZE(reversibleNames)))
            config->DlssNrReversibleMode = (uint32_t) reversible;
        ResetOptionButton(MENU_TEXT("Reset##nr-reversible", u8"\u91CD\u7F6E##nr-reversible"),
                          &config->DlssNrReversibleMode, 3u);

        HelpMarker(MENU_TEXT(
            "What the model is shown, and how its answer comes back."
            "\n\nOff (soft knee): the conservative legacy path. It rolls highlights off so hard the model"
            "\ncannot resolve detail in them -- fine in soft-lit scenes, weak in bright ones."
            "\n\nNeutwo composed: an unclipped curve so the model sees highlight detail, then"
            "\neverything above (Detail/Colour strength, highlight guard, palette). It wins in"
            "\nbright scenes, but the curve compresses MIDTONES too, so in soft-lit content it"
            "\ncan be worse than Off. It also shifts paper white -- re-check it when you switch."
            "\n\nHybrid composed: the recommended stable detail path. Identity in the"
            "\nmidtones -- as good as Off there -- and the unclipped roll only in the"
            "\nhighlights, so it recovers the detail Off crushes without giving up the"
            "\nmidtones Neutwo does. It barely shifts paper white."
            "\n\nReplace: the raw model straight back through the exact inverse, none of the"
            "\ncomposition -- no guard, no palette, no strengths. Gorgeous where there are no"
            "\nbright lights, but they FLASH in motion. A reference, not a daily setting."
            "\n\nHybrid replace: the raw model like Replace, but on the hybrid curve -- the"
            "\ndecode is identity in the midtones, so the flashing is confined to genuine"
            "\nbright highlights instead of everywhere. Most of Replace's detail, far more"
            "\nstable. If you love the Replace look but the flicker bothers you, use this."
            "\n\nOff is byte-identical to before.",
            u8"\u8BF4\u660E\u6A21\u578B\u770B\u5230\u7684\u8F93\u5165\u66F2\u7EBF\uFF0C\u4EE5\u53CA\u6A21\u578B\u7ED3\u679C\u5982\u4F55\u8FD8\u539F\u3002"
            u8"\n\n\u5173\u95ED\uFF08\u8F6F\u819D\uFF09\u662F\u4FDD\u5B88\u65E7\u8DEF\u5F84\uFF1BNeutwo \u80FD\u770B\u5230\u9AD8\u5149\u7EC6\u8282\uFF0C\u4F46\u53EF\u80FD\u538B\u7F29\u4E2D\u95F4\u8C03\u3002"
            u8"\n\n\u6DF7\u5408\u5408\u6210\u662F\u63A8\u8350\u7684\u7A33\u5B9A\u8DEF\u5F84\uFF1A\u4E2D\u95F4\u8C03\u4FDD\u6301\u8FD1\u4F3C\u539F\u6837\uFF0C\u4EC5\u5728\u9AD8\u5149\u6062\u590D\u88AB\u538B\u6389\u7684\u7EC6\u8282\u3002"
            u8"\n\n\u66FF\u6362\u6A21\u5F0F\u4F1A\u7ECF\u8FC7\u7CBE\u786E\u9006\u53D8\u76F4\u63A5\u8F93\u51FA\u6A21\u578B\uFF0C\u8FD0\u52A8\u4E2D\u53EF\u80FD\u95EA\u70C1\uFF0C\u66F4\u9002\u5408\u53C2\u8003\u3002"
            u8"\n\n\u6DF7\u5408\u66FF\u6362\u5728\u4E2D\u95F4\u8C03\u4FDD\u6301\u7A33\u5B9A\uFF0C\u95EA\u70C1\u4E3B\u8981\u9650\u5236\u5728\u771F\u6B63\u7684\u9AD8\u5149\u533A\u3002"));

        if (ImGui::TreeNode(MENU_TEXT("Compatibility inspector (legacy model profiles)",
                                      u8"\u517c\u5bb9\u6027\u68c0\u67e5\u5668\uff08\u65e7\u7248\u6a21\u578b\u914d\u7f6e\uff09")))
        {
        ImGui::TextWrapped("%s", MENU_TEXT(
            "The draggable NR layer cards above are the primary editor. Expand this inspector only when you need to audit legacy per-pass values or preset hints kept for INI compatibility.",
            u8"\u4e0a\u65b9\u53ef\u62d6\u52a8\u7684 NR \u5c42\u5361\u7247\u662f\u4e3b\u8981\u7f16\u8f91\u5668\u3002\u4ec5\u5728\u9700\u8981\u68c0\u67e5\u65e7\u7248\u6bcf\u5c42\u503c\u6216\u4e3a INI \u517c\u5bb9\u4fdd\u7559\u7684\u9884\u8bbe\u63d0\u793a\u65f6\u5c55\u5f00\u6b64\u68c0\u67e5\u5668\u3002"));
        ImGui::SeparatorText(MENU_TEXT("Model passes", u8"\u6A21\u578B\u6B21\u6570"));
        ImGui::TextWrapped("%s", MENU_TEXT("Each pass has its own style and model strengths. Changes apply when you release a slider.",
                                           u8"\u6BCF\u4E2A\u6B21\u6570\u90FD\u6709\u81EA\u5DF1\u7684\u98CE\u683C\u548C\u6A21\u578B\u5F3A\u5EA6\u3002\u677E\u5F00\u6ED1\u5757\u540E\u624D\u5E94\u7528\u53D8\u66F4\u3002"));
        static const char* styles[] = {
            MENU_TEXT("Standard", u8"\u6807\u51C6"),
            MENU_TEXT("Natural", u8"\u81EA\u7136"),
            MENU_TEXT("Cinematic", u8"\u7535\u5F71")
        };
        static const char* inheritedStyles[] = {
            MENU_TEXT("Auto (inherit pass 1)", u8"\u81EA\u52A8\uFF08\u7EE7\u627F\u7B2C 1 \u6B21\uFF09"),
            MENU_TEXT("Standard", u8"\u6807\u51C6"),
            MENU_TEXT("Natural", u8"\u81EA\u7136"),
            MENU_TEXT("Cinematic", u8"\u7535\u5F71")
        };

        if (ImGui::TreeNodeEx(MENU_TEXT("Pass 1", u8"\u7B2C 1 \u6B21"), ImGuiTreeNodeFlags_DefaultOpen))
        {
            int style = (int) std::min(config->DlssNrStyle.value_or_default(), 2u);
            if (ImGui::Combo(MENU_TEXT("Style", u8"\u98CE\u683C"), &style, styles, IM_ARRAYSIZE(styles)))
                config->DlssNrStyle = (uint32_t) style;
            ResetOptionButton(MENU_TEXT("Reset##nr-pass1-style", u8"\u91CD\u7F6E##nr-pass1-style"),
                              &config->DlssNrStyle, 0u);
            DeferredSlider(MENU_TEXT("Intensity", u8"\u5F3A\u5EA6"), &config->DlssNrIntensity, 0.0f, 2.0f, 1.0f);
            DeferredSlider(MENU_TEXT("Local structure", u8"\u5C40\u90E8\u7ED3\u6784"), &config->DlssNrLocalStructure, 0.0f, 2.0f, 1.0f);
            DeferredSlider(MENU_TEXT("Local tone", u8"\u5C40\u90E8\u8272\u8C03"), &config->DlssNrLocalTone, 0.0f, 2.0f, 1.0f);
            DeferredSlider(MENU_TEXT("Skin structure", u8"\u76AE\u80A4\u7ED3\u6784"), &config->DlssNrSkinStructure, -1.0f, 2.0f, -1.0f);
            HelpMarker(MENU_TEXT(
                "-1 follows local structure; 0 reduces skin structure independently."
                "\nThis is not a skin-colour/tone off switch. Use the final skin/scene controls below for that.",
                u8"-1 \u8DDF\u968F\u5C40\u90E8\u7ED3\u6784\uFF1B0 \u5355\u72EC\u964D\u4F4E\u76AE\u80A4\u7ED3\u6784\u3002"
                u8"\n\u8FD9\u4E0D\u662F\u5173\u95ED\u76AE\u80A4\u8272\u8C03\u7684\u5F00\u5173\uFF0C\u8BF7\u4F7F\u7528\u4E0B\u65B9\u6700\u7EC8\u76AE\u80A4\u4E0E\u573A\u666F\u63A7\u5236\u3002"));
            bool mask = config->DlssNrAutoMask.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Auto skin mask", u8"\u81EA\u52A8\u76AE\u80A4\u8499\u7248"), &mask))
                config->DlssNrAutoMask = mask;
            ResetOptionButton(MENU_TEXT("Reset##nr-pass1-mask", u8"\u91CD\u7F6E##nr-pass1-mask"),
                              &config->DlssNrAutoMask, true);
            HelpMarker(MENU_TEXT(
                "NVIDIA's internal automatic mask, not the colour-based preview below."
                "\nWith Skin structure=-1 it follows general structure, so the difference may be subtle."
                "\nTry Skin structure=0 versus Local structure=1 to compare. Mask accuracy is model-dependent.",
                u8"NVIDIA \u5185\u90E8\u81EA\u52A8\u8499\u7248\uFF0C\u4E0D\u662F\u4E0B\u65B9\u57FA\u4E8E\u989C\u8272\u7684\u9884\u89C8\u8499\u7248\u3002"
                u8"\n\u76AE\u80A4\u7ED3\u6784\u4E3A -1 \u65F6\u4F1A\u8DDF\u968F\u6574\u4F53\u7ED3\u6784\uFF0C\u56E0\u6B64\u5DEE\u5F02\u53EF\u80FD\u4E0D\u660E\u663E\u3002"
                u8"\n\u53EF\u5C06\u76AE\u80A4\u7ED3\u6784\u8BBE\u4E3A 0\u3001\u5C40\u90E8\u7ED3\u6784\u8BBE\u4E3A 1 \u8FDB\u884C\u5BF9\u6BD4\uFF1B\u8499\u7248\u51C6\u786E\u5EA6\u53D6\u51B3\u4E8E\u6A21\u578B\u3002"));
            ImGui::TreePop();
        }

        if (showPass2 && ImGui::TreeNodeEx(MENU_TEXT("Pass 2", u8"\u7B2C 2 \u6B21"), ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::TextWrapped("%s", MENU_TEXT("Unset controls inherit pass 1, except local tone which defaults to 0. Reset restores this behavior. Only active passes run.",
                                               u8"\u672A\u8BBE\u7F6E\u7684\u9879\u76EE\u7EE7\u627F\u7B2C 1 \u6B21\uFF0C\u4F46\u5C40\u90E8\u8272\u8C03\u9ED8\u8BA4\u4E3A 0\u3002\u91CD\u7F6E\u53EF\u6062\u590D\u6B64\u884C\u4E3A\u3002\u4EC5\u8FD0\u884C\u5DF2\u542F\u7528\u7684\u6B21\u6570\u3002"));
            InheritedProfileCombo(MENU_TEXT("Style", u8"\u98CE\u683C"), &config->DlssNrPass2Style, inheritedStyles, IM_ARRAYSIZE(inheritedStyles));
            ResetInheritedOptionButton(MENU_TEXT("Reset##nr-pass2-style", u8"\u91CD\u7F6E##nr-pass2-style"),
                                       &config->DlssNrPass2Style);
            DeferredSlider(MENU_TEXT("Intensity", u8"\u5F3A\u5EA6"), &config->DlssNrPass2Intensity, 0.0f, 2.0f, config->DlssNrIntensity.value_or_default(), "%.2f", true);
            DeferredSlider(MENU_TEXT("Local structure", u8"\u5C40\u90E8\u7ED3\u6784"), &config->DlssNrPass2LocalStructure, 0.0f, 2.0f, config->DlssNrLocalStructure.value_or_default(), "%.2f", true);
            DeferredSlider(MENU_TEXT("Local tone", u8"\u5C40\u90E8\u8272\u8C03"), &config->DlssNrPass2LocalTone, 0.0f, 2.0f, 0.0f, "%.2f", true);
            DeferredSlider(MENU_TEXT("Skin structure", u8"\u76AE\u80A4\u7ED3\u6784"), &config->DlssNrPass2SkinStructure, -1.0f, 2.0f, config->DlssNrSkinStructure.value_or_default(), "%.2f", true);
            bool mask = config->DlssNrPass2AutoMask.has_value() ? config->DlssNrPass2AutoMask.value() : config->DlssNrAutoMask.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Auto skin mask", u8"\u81EA\u52A8\u76AE\u80A4\u8499\u7248"), &mask))
                config->DlssNrPass2AutoMask = mask;
            ResetInheritedOptionButton(MENU_TEXT("Reset##nr-pass2-mask", u8"\u91CD\u7F6E##nr-pass2-mask"),
                                       &config->DlssNrPass2AutoMask);
            ImGui::TreePop();
        }

        if (showPass3 && ImGui::TreeNodeEx(MENU_TEXT("Pass 3", u8"\u7B2C 3 \u6B21"), ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::TextWrapped("%s", MENU_TEXT("Unset controls inherit pass 1, except local tone which defaults to 0. Reset restores this behavior. Only active passes run.",
                                               u8"\u672A\u8BBE\u7F6E\u7684\u9879\u76EE\u7EE7\u627F\u7B2C 1 \u6B21\uFF0C\u4F46\u5C40\u90E8\u8272\u8C03\u9ED8\u8BA4\u4E3A 0\u3002\u91CD\u7F6E\u53EF\u6062\u590D\u6B64\u884C\u4E3A\u3002\u4EC5\u8FD0\u884C\u5DF2\u542F\u7528\u7684\u6B21\u6570\u3002"));
            InheritedProfileCombo(MENU_TEXT("Style", u8"\u98CE\u683C"), &config->DlssNrPass3Style, inheritedStyles, IM_ARRAYSIZE(inheritedStyles));
            ResetInheritedOptionButton(MENU_TEXT("Reset##nr-pass3-style", u8"\u91CD\u7F6E##nr-pass3-style"),
                                       &config->DlssNrPass3Style);
            DeferredSlider(MENU_TEXT("Intensity", u8"\u5F3A\u5EA6"), &config->DlssNrPass3Intensity, 0.0f, 2.0f, config->DlssNrIntensity.value_or_default(), "%.2f", true);
            DeferredSlider(MENU_TEXT("Local structure", u8"\u5C40\u90E8\u7ED3\u6784"), &config->DlssNrPass3LocalStructure, 0.0f, 2.0f, config->DlssNrLocalStructure.value_or_default(), "%.2f", true);
            DeferredSlider(MENU_TEXT("Local tone", u8"\u5C40\u90E8\u8272\u8C03"), &config->DlssNrPass3LocalTone, 0.0f, 2.0f, 0.0f, "%.2f", true);
            DeferredSlider(MENU_TEXT("Skin structure", u8"\u76AE\u80A4\u7ED3\u6784"), &config->DlssNrPass3SkinStructure, -1.0f, 2.0f, config->DlssNrSkinStructure.value_or_default(), "%.2f", true);
            bool mask = config->DlssNrPass3AutoMask.has_value() ? config->DlssNrPass3AutoMask.value() : config->DlssNrAutoMask.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Auto skin mask", u8"\u81EA\u52A8\u76AE\u80A4\u8499\u7248"), &mask))
                config->DlssNrPass3AutoMask = mask;
            ResetInheritedOptionButton(MENU_TEXT("Reset##nr-pass3-mask", u8"\u91CD\u7F6E##nr-pass3-mask"),
                                       &config->DlssNrPass3AutoMask);
            ImGui::TreePop();
        }

        if (ImGui::TreeNode(MENU_TEXT("Advanced preset hints (effect unverified)",
                                      u8"\u9AD8\u7EA7\u9884\u8BBE\u63D0\u793A\uFF08\u6548\u679C\u672A\u9A8C\u8BC1\uFF09")))
        {
            ImGui::TextWrapped("%s", MENU_TEXT("These hints are passed to NVIDIA at creation, but their visual effect is unverified. Use Style for model profile selection. Existing INI hints are preserved.",
                                               u8"\u8FD9\u4E9B\u63D0\u793A\u4F1A\u5728\u521B\u5EFA\u65F6\u4F20\u7ED9 NVIDIA\uFF0C\u4F46\u89C6\u89C9\u6548\u679C\u5C1A\u672A\u9A8C\u8BC1\u3002\u8BF7\u4F7F\u7528\u98CE\u683C\u9009\u62E9\u6A21\u578B\u914D\u7F6E\u3002\u73B0\u6709 INI \u63D0\u793A\u4F1A\u4FDD\u7559\u3002"));
            static const char* presets[] = {
                MENU_TEXT("Default", u8"\u9ED8\u8BA4"), MENU_TEXT("Preset 1", u8"\u9884\u8BBE 1"),
                MENU_TEXT("Preset 2", u8"\u9884\u8BBE 2"), MENU_TEXT("Preset 3", u8"\u9884\u8BBE 3")
            };
            static const char* inheritedPresets[] = {
                MENU_TEXT("Auto (inherit pass 1)", u8"\u81EA\u52A8\uFF08\u7EE7\u627F\u7B2C 1 \u6B21\uFF09"),
                MENU_TEXT("Default", u8"\u9ED8\u8BA4"), MENU_TEXT("Preset 1", u8"\u9884\u8BBE 1"),
                MENU_TEXT("Preset 2", u8"\u9884\u8BBE 2"), MENU_TEXT("Preset 3", u8"\u9884\u8BBE 3")
            };
            int preset = (int) std::min(config->DlssNrPreset.value_or_default(), 3u);
            if (ImGui::Combo(MENU_TEXT("Pass 1 preset hint", u8"\u7B2C 1 \u6B21\u9884\u8BBE\u63D0\u793A"), &preset, presets, IM_ARRAYSIZE(presets)))
                config->DlssNrPreset = (uint32_t) preset;
            ResetOptionButton(MENU_TEXT("Reset##nr-pass1-preset", u8"\u91CD\u7F6E##nr-pass1-preset"),
                              &config->DlssNrPreset, 0u);
            if (showPass2)
            {
                InheritedProfileCombo(MENU_TEXT("Pass 2 preset hint", u8"\u7B2C 2 \u6B21\u9884\u8BBE\u63D0\u793A"),
                                      &config->DlssNrPass2Preset, inheritedPresets, IM_ARRAYSIZE(inheritedPresets));
                ResetInheritedOptionButton(MENU_TEXT("Reset##nr-pass2-preset", u8"\u91CD\u7F6E##nr-pass2-preset"),
                                           &config->DlssNrPass2Preset);
            }
            if (showPass3)
            {
                InheritedProfileCombo(MENU_TEXT("Pass 3 preset hint", u8"\u7B2C 3 \u6B21\u9884\u8BBE\u63D0\u793A"),
                                      &config->DlssNrPass3Preset, inheritedPresets, IM_ARRAYSIZE(inheritedPresets));
                ResetInheritedOptionButton(MENU_TEXT("Reset##nr-pass3-preset", u8"\u91CD\u7F6E##nr-pass3-preset"),
                                           &config->DlssNrPass3Preset);
            }
            ImGui::TreePop();
        }
        ImGui::TextWrapped("%s", MENU_TEXT("Per-pass overrides apply to DX12 and native Vulkan. Vulkan creates independent temporal histories and waits for GPU creation completion. The driver-proxy backend remains single-pass.",
            u8"\u6bcf\u6b21\u8986\u76d6\u9002\u7528\u4e8e DX12 \u548c\u539f\u751f Vulkan\u3002Vulkan \u4f7f\u7528\u72ec\u7acb\u65f6\u5e8f\u5386\u53f2\uff0c\u7b49\u5f85 GPU \u5b8c\u6210\u521b\u5efa\u540e\u542f\u7528\u3002\u9a71\u52a8\u4ee3\u7406\u540e\u7aef\u4ecd\u4e3a\u5355\u6b21\u6570\u3002"));
        ImGui::TreePop();
        }

        ImGui::SeparatorText(MENU_TEXT("Colour", u8"\u989C\u8272"));

        if (ImGui::TreeNode(MENU_TEXT("Skin and environment (final edit)",
                                      u8"\u76AE\u80A4\u4E0E\u73AF\u5883\uFF08\u6700\u7EC8\u7F16\u8F91\uFF09")))
        {
            ImGui::TextWrapped("%s", MENU_TEXT("Optional colour-based selection, NOT NVIDIA's automatic skin mask. Warm scenery can be selected and coloured lighting can hide skin. Check the preview. These controls affect the combined result of all passes.",
                                               u8"\u53EF\u9009\u7684\u989C\u8272\u533A\u57DF\u9009\u62E9\uFF0C\u4E0D\u662F NVIDIA \u7684\u81EA\u52A8\u76AE\u80A4\u8499\u7248\u3002\u6E29\u6696\u98CE\u666F\u53EF\u80FD\u88AB\u9009\u4E2D\uFF0C\u5F69\u8272\u5149\u7167\u4E5F\u53EF\u80FD\u906E\u4F4F\u76AE\u80A4\u3002\u8BF7\u68C0\u67E5\u9884\u89C8\u3002\u8FD9\u4E9B\u8BBE\u7F6E\u4F1A\u5F71\u54CD\u6240\u6709\u6B21\u6570\u7684\u5408\u5E76\u7ED3\u679C\u3002"));
            bool filter = config->DlssNrSkinProtection.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Separate skin / environment controls",
                                           u8"\u5206\u79BB\u76AE\u80A4\u002F\u73AF\u5883\u63A7\u5236"), &filter))
                config->DlssNrSkinProtection = filter;
            ResetOptionButton(MENU_TEXT("Reset##nr-skin-protection", u8"\u91CD\u7F6E##nr-skin-protection"),
                              &config->DlssNrSkinProtection, false);
            ImGui::BeginDisabled(!filter);
            bool tone = config->DlssNrSkinToneEnabled.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Allow skin tone / colour changes",
                                           u8"\u5141\u8BB8\u6539\u53D8\u76AE\u80A4\u8272\u8C03\u002F\u989C\u8272"), &tone))
                config->DlssNrSkinToneEnabled = tone;
            ResetOptionButton(MENU_TEXT("Reset##nr-skin-tone", u8"\u91CD\u7F6E##nr-skin-tone"),
                              &config->DlssNrSkinToneEnabled, true);
            HelpMarker(MENU_TEXT(
                "Off preserves colour in selected pixels; lighting/detail can still change."
                "\nAlso set Skin detail / lighting to 0 to suppress both.",
                u8"\u5173\u95ED\u540E\u4F1A\u4FDD\u7559\u9009\u4E2D\u50CF\u7D20\u7684\u989C\u8272\uFF0C\u4F46\u5149\u7167\u548C\u7EC6\u8282\u4ECD\u53EF\u4EE5\u53D8\u5316\u3002"
                u8"\n\u5982\u9700\u540C\u65F6\u6291\u5236\u4E24\u8005\uFF0C\u8BF7\u5C06\u201C\u76AE\u80A4\u7EC6\u8282 / \u5149\u7167\u201D\u4E5F\u8BBE\u4E3A 0."));
            const auto slider = [](const char* label, const char* resetId, auto& option, float defaultValue) {
                float v = option.value_or_default();
                if (ImGui::SliderFloat(label, &v, 0.0f, 1.0f, "%.2f"))
                    option = v;
                ResetOptionButton(resetId, &option, defaultValue);
            };
            slider(MENU_TEXT("Skin detail / lighting", u8"\u76AE\u80A4\u7EC6\u8282\u002F\u5149\u7167"),
                   MENU_TEXT("Reset##nr-skin-detail", u8"\u91CD\u7F6E##nr-skin-detail"),
                   config->DlssNrSkinDetail, 1.0f);
            ImGui::BeginDisabled(!tone);
            slider(MENU_TEXT("Skin colour", u8"\u76AE\u80A4\u989C\u8272"),
                   MENU_TEXT("Reset##nr-skin-colour", u8"\u91CD\u7F6E##nr-skin-colour"),
                   config->DlssNrSkinColour, 1.0f);
            ImGui::EndDisabled();
            slider(MENU_TEXT("Environment detail / lighting", u8"\u73AF\u5883\u7EC6\u8282\u002F\u5149\u7167"),
                   MENU_TEXT("Reset##nr-environment-detail", u8"\u91CD\u7F6E##nr-environment-detail"),
                   config->DlssNrEnvironmentDetail, 1.0f);
            slider(MENU_TEXT("Environment colour", u8"\u73AF\u5883\u989C\u8272"),
                   MENU_TEXT("Reset##nr-environment-colour", u8"\u91CD\u7F6E##nr-environment-colour"),
                   config->DlssNrEnvironmentColour, 1.0f);
            bool preview = config->DlssNrShowSkinMask.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Preview colour-based mask", u8"\u9884\u89C8\u989C\u8272\u8499\u7248"), &preview))
                config->DlssNrShowSkinMask = preview;
            ResetOptionButton(MENU_TEXT("Reset##nr-skin-preview", u8"\u91CD\u7F6E##nr-skin-preview"),
                              &config->DlssNrShowSkinMask, false);
            ImGui::EndDisabled();
            ImGui::TreePop();
        }

        ImGui::TextDisabled(MENU_TEXT(
            "The model was trained on finished, sRGB-encoded frames. The upscaler's\n"
            "output is not one: it is linear and open-ended. These decide how it is\n"
            "mapped into something the model recognises. A frame the game reports as\n"
            "already tone-mapped is passed over untouched and none of this applies.",
            u8"\u6A21\u578B\u8BAD\u7EC3\u4F7F\u7528\u7684\u662F\u5B8C\u6210\u6E32\u67D3\u3001sRGB \u7F16\u7801\u7684\u753B\u9762\uFF0C\u800C\u653E\u5927\u5668\u8F93\u51FA\u5E76\u975E\u5982\u6B64\uFF1A\u5B83\u662F\u7EBF\u6027\u4E14\u65E0\u4E0A\u9650\u7684\u3002\n"
            u8"\u4E0B\u9762\u7684\u9009\u9879\u51B3\u5B9A\u5982\u4F55\u5C06\u5176\u6620\u5C04\u5230\u6A21\u578B\u80FD\u8BC6\u522B\u7684\u8303\u56F4\u3002\u82E5\u6E38\u620F\u62A5\u544A\u753B\u9762\u5DF2\u7ECF\u5B8C\u6210\u8272\u8C03\u6620\u5C04\uFF0C\n"
            u8"\u8BE5\u753B\u9762\u4F1A\u539F\u6837\u8DF3\u8FC7\uFF0C\u4EE5\u4E0B\u8BBE\u7F6E\u5747\u4E0D\u4F1A\u751F\u6548\u3002"));

        {
        // Logarithmic, because the useful range is not linear. A quarter to 240: the low end because
        // a frame the game already tone mapped wants roughly 1, the high end because there is no
        // principled ceiling -- this is a divisor on an open-ended linear buffer, and how far up a
        // given game needs to go is a property of that game's exposure, not of anything we can bound.
        // One tester was still improving at 100. A linear slider over that span would spend nine
        // tenths of its travel on values nobody needs and never reach the ones they do.
        // One dropdown, because there is one answer.
        //
        // This was two checkboxes that could both be on, and every attempt to stop that was a patch
        // on a shape that should not have existed. Greying deadlocked -- each disabled the other, so
        // once both were set the only way out was a button the notice never mentioned. Clearing
        // worked but silently undid a setting somebody had made. Both were ways to stop an illegal
        // state being REACHED; a single choice cannot reach it, because there is only one value to
        // be in.
        //
        // Each option also says whether it can actually do anything in THIS game, in colour, so the
        // choice is made on what is available rather than on what sounds best.
        {
            const bool vk = DlssNr::IsRunningVk();
            const auto ex = vk ? DlssNr::GameExposureStatusVk() : DlssNr::GameExposureStatus();
            const auto autoEx = vk ? DlssNr::GetAutoExposureStatusVk() : DlssNr::GetAutoExposureStatus();
            const bool haveExposure = ex.everOffered;

            const float anchorNow = DlssNr::ExposureScan::BestValue();
            const bool haveAnchor = !DlssNr::ExposureScan::Anchors().empty();

            static const char* sourceNames[] = {
                MENU_TEXT("Paper white only", u8"\u4EC5\u4F7F\u7528\u7EB8\u767D"),
                MENU_TEXT("The game's own exposure", u8"\u6E38\u620F\u81EA\u8EAB\u7684\u66DD\u5149"),
                MENU_TEXT("OptiScaler automatic exposure", u8"OptiScaler \u81EA\u52A8\u66DD\u5149"),
                MENU_TEXT("A buffer the scan found", u8"\u626B\u63CF\u627E\u5230\u7684\u7F13\u51B2\u533A")
            };

            int source = (int) config->DlssNrWhitePointSource.value_or_default();

            if (source < 0 || source > 3)
                source = 0;

            if (ImGui::Combo(MENU_TEXT("White point from", u8"\u767D\u70B9\u6765\u6E90"), &source, sourceNames,
                             IM_ARRAYSIZE(sourceNames)))
            {
                config->DlssNrWhitePointSource = (uint32_t) source;

                // Nothing else to set. The scan asks the source whether it is wanted, so choosing
                // it here is the whole of switching it on -- there is no second flag to keep in
                // step, and so no way for the two to disagree.
            }
            ResetOptionButton(MENU_TEXT("Reset##nr-white-point-source", u8"\u91CD\u7F6E##nr-white-point-source"),
                              &config->DlssNrWhitePointSource, 1u);

            HelpMarker(MENU_TEXT(
                "Where the number that divides the frame comes from."
                "\n\nPaper white only -- the slider below and nothing else. Right for a"
                "\ngame whose exposure never moves, wrong the moment it does: one"
                "\nconstant cannot serve a cave and a field."
                "\n\nThe game's own exposure -- read from the texture the game hands"
                "\nthe upscaler. The best source there is, because it is decided"
                "\nupstream and nothing this pass does can move it. Not every game"
                "\nsupplies one."
                 "\n\nOptiScaler automatic exposure -- a GPU reduction of the original"
                 "\nlinear-HDR frame. It is independent of the game's exposure texture"
                 "\nand uses the resulting 1x1 value in the same frame."
                 "\n\nA buffer the scan found -- for games that compute an exposure and"
                "\nnever pass it on. A GUESS: candidates are matched by shape, and in"
                "\nGTA V the best one tracks the real exposure but at its own scale,"
                "\nwhich the anchor's ratio cancels. Needs anchoring once, and checking"
                "\nafterwards.",
                u8"\u8BF4\u660E\u7528\u4E8E\u9664\u6570\u7684\u767D\u70B9\u6570\u503C\u6765\u81EA\u54EA\u91CC\u3002"
                u8"\n\n\u4EC5\u4F7F\u7528\u7EB8\u767D\u53EA\u8BFB\u53D6\u4E0B\u65B9\u6ED1\u5757\uFF0C\u9002\u5408\u66DD\u5149\u4E0D\u53D8\u7684\u6E38\u620F\u3002"
                u8"\n\n\u6E38\u620F\u81EA\u8EAB\u7684\u66DD\u5149\u4F7F\u7528\u6E38\u620F\u4EA4\u7ED9\u653E\u5927\u5668\u7684\u66DD\u5149\u7EB9\u7406\uFF0C\u5982\u679C\u6E38\u620F\u63D0\u4F9B\uFF0C\u8FD9\u901A\u5E38\u662F\u6700\u597D\u7684\u6765\u6E90\u3002"
                u8"\n\nOptiScaler \u81EA\u52A8\u66DD\u5149\u4F1A\u4ECE\u539F\u59CB\u7EBF\u6027 HDR \u5E27\u8FDB\u884C GPU \u8BA1\u7B97\uFF0C\u4E0D\u4F7F\u7528\u6E38\u620F\u7684\u66DD\u5149\u7EB9\u7406\uFF0C\u5E76\u5728\u540C\u4E00\u5E27\u4F7F\u7528\u7ED3\u679C\u3002"
                u8"\n\n\u626B\u63CF\u627E\u5230\u7684\u7F13\u51B2\u533A\u7528\u4E8E\u6E38\u620F\u5185\u90E8\u8BA1\u7B97\u4E86\u66DD\u5149\u5374\u6CA1\u6709\u4F20\u7ED9\u653E\u5927\u5668\u7684\u60C5\u51B5\u3002\u5B83\u662F\u731C\u6D4B\uFF1A\u9700\u5148\u6821\u51C6\uFF0C\u518D\u68C0\u67E5\u968F\u5149\u7167\u53D8\u5316\u7684\u7ED3\u679C."));

            // Availability, in colour, for the option currently chosen.
            if (source == 1)
            {
                if (!vk && ex.seenFrames == 0)
                    ImGui::TextDisabled("%s", MENU_TEXT("Waiting for a frame...", u8"\u7B49\u5F85\u5E27\u6570\u636E\u2026"));
                else if (!haveExposure)
                    ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f), "%s", MENU_TEXT(
                        "This game supplies no exposure -- paper white is in use. Try the scan instead.",
                        u8"\u6E38\u620F\u6CA1\u6709\u63D0\u4F9B\u66DD\u5149\u503C\uFF0C\u5F53\u524D\u4F7F\u7528\u7EB8\u767D\u3002\u53EF\u6539\u7528\u626B\u63CF\u65B9\u5F0F\u3002"));
                else if (ex.exposure > 1e-6f)
                {
                    const auto trimAnchors =
                        ParseExposureTrimAnchorsUi(config->DlssNrGameExposureTrimAnchors.value_or_default());
                    const float baseWhitePoint = ex.preExposure / ex.exposure;
                    const float trim = ExposureTrimForUi(
                        baseWhitePoint, config->DlssNrWhitePointTrim.value_or_default(), trimAnchors,
                        config->DlssNrGameExposureTrimPreview.value_or_default());
                    ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                                       MENU_TEXT("Game exposure %.4f  ->  white point %.2f%s",
                                                 u8"\u6E38\u620F\u66DD\u5149 %.4f  ->  \u767D\u70B9 %.2f%s"),
                                       ex.exposure, baseWhitePoint * trim,
                                       ex.offeredNow ? "" : MENU_TEXT("  (held: absent this frame)",
                                                                       u8"  \uFF08\u6682\u505C\uFF1A\u672C\u5E27\u7F3A\u5931\uFF09"));
                }
                else if (vk)
                    ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f), "%s", MENU_TEXT(
                        "This game supplies an exposure and it is being read.",
                        u8"\u6E38\u620F\u63D0\u4F9B\u4E86\u66DD\u5149\u503C\uFF0C\u5F53\u524D\u6B63\u5728\u8BFB\u53D6\u3002"));
                else
                    ImGui::TextDisabled("%s", MENU_TEXT("Reading the exposure...", u8"\u6B63\u5728\u8BFB\u53D6\u66DD\u5149\u2026"));
            }
            else if (source == 2)
            {
                if (!autoEx.active)
                    ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f), "%s", MENU_TEXT(
                        "GPU automatic exposure is waiting for a linear-HDR frame.",
                        u8"GPU \u81EA\u52A8\u66DD\u5149\u6B63\u5728\u7B49\u5F85\u7EBF\u6027 HDR \u5E27\u3002"));
                else if (autoEx.exposure > 1e-6f)
                {
                    const float baseWhitePoint = autoEx.preExposure / autoEx.exposure;
                    const auto trimAnchors =
                        ParseExposureTrimAnchorsUi(config->DlssNrAutoExposureTrimAnchors.value_or_default());
                    const float trim = ExposureTrimForUi(
                        baseWhitePoint, config->DlssNrAutoExposureTrim.value_or_default(), trimAnchors,
                        config->DlssNrAutoExposureTrimPreview.value_or_default());
                    ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                                       MENU_TEXT("Automatic exposure %.5f -> white point %.2f",
                                                 u8"\u81EA\u52A8\u66DD\u5149 %.5f -> \u767D\u70B9 %.2f"),
                                       autoEx.exposure, baseWhitePoint * trim);
                }
                else
                    ImGui::TextDisabled("%s", MENU_TEXT("Metering the frame...",
                                                         u8"\u6B63\u5728\u6D4B\u91CF\u5E27\u6570\u636E\u2026"));
            }
            else if (source == 3)
            {
                // "Nothing found" and "found several, none of them moving" are different states,
                // and this said the first for both. In GTA V the log carried eight candidates while
                // the panel claimed there were none, which reads as the scan being broken when what
                // it actually needs is for the light to change.
                if (anchorNow <= 0.0f)
                {
                    const unsigned int watching = (unsigned int) DlssNr::ExposureScan::Report().size();

                    if (watching == 0)
                        ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f), "%s", MENU_TEXT(
                            "Nothing in this game is shaped like an exposure.",
                            u8"\u6E38\u620F\u4E2D\u6CA1\u6709\u5F62\u72B6\u50CF\u66DD\u5149\u503C\u7684\u7F13\u51B2\u533A\u3002"));
                    else
                        ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f),
                                           MENU_TEXT("Watching %u, none moving yet -- go between light and shade.",
                                                     u8"\u6B63\u5728\u89C2\u5BDF %u \u4E2A\u5019\u9009\u7F13\u51B2\u533A\uFF0C\u6682\u65E0\u53D8\u5316\uFF1B\u8BF7\u5728\u660E\u6697\u73AF\u5883\u4E4B\u95F4\u79FB\u52A8\u3002"),
                                           watching);
                }
                else if (!haveAnchor)
                    ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f), "%s", MENU_TEXT(
                        "Found one. Set paper white below until the picture looks right, then press Anchor here.",
                        u8"\u627E\u5230\u4E00\u4E2A\u5019\u9009\u3002\u5148\u8C03\u6574\u4E0B\u65B9\u7EB8\u767D\uFF0C\u76F4\u5230\u753B\u9762\u6B63\u786E\uFF0C\u7136\u540E\u70B9\u51FB\u201C\u5728\u6B64\u6821\u51C6\u201D\u3002"));
                // Once anchored, the scan -> white point readout sits above the sliders below; it is
                // not repeated up here.
            }
            else if (haveExposure)
            {
                ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f), "%s", MENU_TEXT(
                    "This game supplies an exposure -- the option above would use it.",
                    u8"\u6E38\u620F\u63D0\u4F9B\u4E86\u66DD\u5149\u503C\uFF0C\u4E0A\u65B9\u9009\u9879\u4F1A\u4F7F\u7528\u5B83\u3002"));
            }
        }






        // A measured suggestion for paper white used to sit here and has been withdrawn.
        //
        // It took the 90th percentile of per-tile peak luminance from the untouched frame, which is a
        // statement about scene content rather than about the buffer's scale. In Nioh 3, where the
        // right answer is about 240, it offered 8 -- because most tiles are shadow and the percentile
        // sits wherever most tiles are. The guard meant to catch that compared each tile against the
        // frame's own brightest, which is scale-free and therefore passes on a black screen: the same
        // relative-threshold mistake the white point meter was removed for, made a second time.
        //
        // A wrong number offered confidently is worse than no number, so nothing is offered. What
        // replaces it has to be a measurement of the game's own exposure rather than of its scenery:
        // the exposure texture where a game supplies one, and otherwise the ratio between the
        // scene-referred buffer and the finished frame, which is that exposure by definition.

        // Two controls, not one control with two meanings.
        //
        // These are different quantities. The manual path wants an absolute divisor on an open-ended
        // linear buffer -- Nioh 3 needs about 240 -- and the exposure path wants a multiplier on a
        // number the game already supplied, where 1 is correct and anything far from it says the read
        // is wrong rather than that somebody prefers it.
        //
        // They used to share one stored value, narrowed to 0.25..4 when the toggle was on. That kept
        // a ruinous value unreachable but left two worse problems: moving the slider in one mode
        // silently destroyed the number found in the other, and there was no way back to "just take
        // the game's answer" short of knowing that the number for it was 1. Separate values fix both.
        // Switching modes is now non-destructive in both directions.
        // The trim belongs to both automatic sources, since both end in "the game's number times a
        // little". Only the manual source gets the absolute slider.
        // One slider per source, each remembering its own number.
        //
        // A trim on the game's exposure and a trim on a buffer the scan found are trims on different
        // things, and a value found against one means nothing against the other. Sharing them meant
        // changing source silently carried a number across, so a picture that had been tuned came
        // back wrong for a reason nothing on screen explained.
        //
        // The scan before it is anchored is the exception, and it has to be: anchoring captures an
        // absolute white point, so there must be an absolute slider to set. Showing a trim there
        // asked people to "set paper white below" next to a control that was not paper white.
        const int wpSource = (int) config->DlssNrWhitePointSource.value_or_default();

        // Which anchor row the paper-white slider edits, or -1 for the live unanchored point. Menu-
        // local and not persisted; the anchor block below sets it when a row is clicked. Declared
        // here because both the slider (this block) and the table (below) read it in the same frame.
        static int selectedAnchor = -1;
        auto anchors = DlssNr::ExposureScan::Anchors();
        if (selectedAnchor >= (int) anchors.size())
            selectedAnchor = -1;

        if (wpSource == 3)
        {
            const bool editingRow = selectedAnchor >= 0 && selectedAnchor < (int) anchors.size();

            // The single scan -> white point readout, above the sliders it explains.
            if (!anchors.empty())
            {
                const float liveScan = DlssNr::ExposureScan::BestValue();

                if (liveScan > 0.0f)
                {
                    const float w = DlssNr::ExposureScan::AnchoredWhitePoint(
                        liveScan, config->DlssNrScanInverted.value_or_default(),
                        config->DlssNrScanTrim.value_or_default());

                    ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                                       MENU_TEXT("Scan %.5f  ->  white point %.2f   (%u point%s)",
                                                 u8"\u626B\u63CF %.5f  ->  \u767D\u70B9 %.2f   (%u \u4E2A\u6821\u51C6\u70B9%s)"),
                                       liveScan, w, (unsigned) anchors.size(),
                                       anchors.size() == 1 ? "" : MENU_TEXT("s", u8""));
                }
            }

            // Paper white shows only when there is a point to set: before the first anchor, or when a
            // row is selected to edit. Once points exist and none is selected, the white point is fixed
            // by the anchors and only the trim adjusts the live picture -- so the trim takes the
            // slider's place, the same shape as the game-exposure source.
            const bool showPaperWhite = anchors.empty() || editingRow;

            if (showPaperWhite)
            {
                float pw = editingRow ? anchors[selectedAnchor].white
                                      : config->DlssNrWhitePointScale.value_or_default();

                char lbl[96];
                if (editingRow)
                    snprintf(lbl, sizeof(lbl), MENU_TEXT("Paper white (editing point %d)",
                                                         u8"\u7EB8\u767D\uFF08\u7F16\u8F91\u7B2C %d \u4E2A\u6821\u51C6\u70B9\uFF09"),
                             selectedAnchor + 1);
                else
                    snprintf(lbl, sizeof(lbl), "%s", MENU_TEXT("Paper white", u8"\u7EB8\u767D"));

                if (ImGui::SliderFloat(lbl, &pw, 0.25f, 2000.0f, "%.2fx", ImGuiSliderFlags_Logarithmic))
                {
                    if (editingRow)
                    {
                        DlssNr::ExposureScan::AnchorSetWhite(selectedAnchor, pw);
                        config->DlssNrScanAnchors = DlssNr::ExposureScan::SerializeAnchors();
                    }
                    else
                        config->DlssNrWhitePointScale = pw;
                }

                ImGui::SameLine();
                if (ImGui::SmallButton(MENU_TEXT("Reset##paper-white", u8"\u91CD\u7F6E##paper-white")))
                {
                    if (editingRow)
                    {
                        DlssNr::ExposureScan::AnchorSetWhite(selectedAnchor, 1.0f);
                        config->DlssNrScanAnchors = DlssNr::ExposureScan::SerializeAnchors();
                    }
                    else
                        config->DlssNrWhitePointScale = 1.0f;
                    DlssNr::RetryAfterFailure();
                    DlssNr::RetryAfterFailureVk();
                }

                HelpMarker(MENU_TEXT(
                    "The white point for the selected calibration point, or -- with no row"
                    "\nselected -- the value the next Anchor press captures."
                    "\n\nSet it until the picture looks right here, then Anchor. Move to very"
                    "\ndifferent light and do it again: two points fix the buffer's real"
                    "\nrelationship and the white point holds between them. Click a row below"
                    "\nto come back and adjust that point; click it again to let go.",
                    u8"\u5F53\u524D\u9009\u4E2D\u6821\u51C6\u70B9\u7684\u767D\u70B9\uFF1B\u672A\u9009\u884C\u65F6\u8868\u793A\u4E0B\u6B21\u70B9\u51FB\u201C\u5728\u6B64\u6821\u51C6\u201D\u65F6\u8981\u4FDD\u5B58\u7684\u503C\u3002"
                    u8"\n\n\u5148\u8C03\u6574\u5230\u753B\u9762\u6B63\u786E\uFF0C\u518D\u6821\u51C6\u3002\u6362\u5230\u660E\u6697\u4E0D\u540C\u7684\u5149\u7167\u540E\u518D\u6B21\u64CD\u4F5C\uFF0C\u4E24\u4E2A\u70B9\u4F1A\u56FA\u5B9A\u7F13\u51B2\u533A\u7684\u771F\u5B9E\u5173\u7CFB\u3002\u70B9\u51FB\u4E0B\u65B9\u884C\u53EF\u56DE\u6765\u8C03\u6574\uFF0C\u518D\u6B21\u70B9\u51FB\u53EF\u91CA\u653E\u7F16\u8F91\u3002"));
            }

            // The trim multiplies the interpolated result, and in the steady state it is the control
            // that stands in for paper white: adjust it until the picture looks right in the current
            // light, then Anchor bakes that trimmed value into a new point and resets the trim to 1.
            if (!anchors.empty())
            {
                float trim = config->DlssNrScanTrim.value_or_default();

                if (ImGui::SliderFloat(MENU_TEXT("Trim (x the scan)", u8"\u626B\u63CF\u4FEE\u6B63\uFF08\u500D\u6570\uFF09"), &trim,
                                       0.25f, 4.0f, "%.2fx",
                                       ImGuiSliderFlags_Logarithmic))
                    config->DlssNrScanTrim = std::clamp(trim, 0.25f, 4.0f);

                ResetOptionButton(MENU_TEXT("Reset##scantrim", u8"\u91CD\u7F6E##scantrim"),
                                  &config->DlssNrScanTrim, 1.0f);

                HelpMarker(MENU_TEXT(
                    "A multiplier on the scan's white point, and the control you adjust between"
                    "\nanchor points: dial it until the picture looks right in the current"
                    "\nlight, then press Anchor here -- it captures the trimmed value as a new"
                    "\npoint and resets the trim to 1.",
                    u8"\u5BF9\u626B\u63CF\u767D\u70B9\u7684\u500D\u6570\u4FEE\u6B63\uFF0C\u7528\u4E8E\u4E24\u4E2A\u6821\u51C6\u70B9\u4E4B\u95F4\u7684\u5149\u7167\u8C03\u6574\u3002\u5148\u8C03\u5230\u753B\u9762\u6B63\u786E\uFF0C\u518D\u70B9\u51FB\u201C\u5728\u6B64\u6821\u51C6\u201D\u4FDD\u5B58\u4E3A\u65B0\u70B9\uFF0C\u5E76\u5C06\u4FEE\u6B63\u6062\u590D\u4E3A 1."));
            }
        }
        else if (wpSource == 2)
        {
            const auto ae = DlssNr::IsRunningVk() ? DlssNr::GetAutoExposureStatusVk()
                                                    : DlssNr::GetAutoExposureStatus();
            if (!ae.active)
            {
                ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.25f, 1.0f), "%s", MENU_TEXT(
                    "GPU automatic exposure is waiting for a linear-HDR frame.",
                    u8"GPU \u81EA\u52A8\u66DD\u5149\u6B63\u5728\u7B49\u5F85\u7EBF\u6027 HDR \u5E27\u3002"));
            }
            else if (ae.exposure > 1e-6f)
            {
                const float baseWhitePoint = ae.preExposure / ae.exposure;
                const float trim = std::clamp(config->DlssNrAutoExposureTrim.value_or_default(), 0.25f, 50.0f);
                ImGui::TextColored(ImVec4(0.45f, 0.8f, 0.45f, 1.0f),
                                   MENU_TEXT("Auto exposure %.5f  ->  white point %.2f",
                                             u8"\u81EA\u52A8\u66DD\u5149 %.5f  ->  \u767D\u70B9 %.2f"),
                                   ae.exposure, baseWhitePoint * trim);
            }
            else
            {
                ImGui::TextDisabled("%s", MENU_TEXT("Metering the frame...", u8"\u6B63\u5728\u6D4B\u91CF\u5E27\u6570\u636E\u2026"));
            }

            float trim = config->DlssNrAutoExposureTrim.value_or_default();
            if (ImGui::SliderFloat(MENU_TEXT("Auto exposure trim", u8"\u81EA\u52A8\u66DD\u5149\u4FEE\u6B63"),
                                   &trim, 0.25f, 50.0f, "%.2fx", ImGuiSliderFlags_Logarithmic))
                config->DlssNrAutoExposureTrim = std::clamp(trim, 0.25f, 50.0f);
            ResetOptionButton(MENU_TEXT("Reset##auto-exposure-trim", u8"\u91CD\u7F6E##auto-exposure-trim"),
                              &config->DlssNrAutoExposureTrim, 5.0f);

            float protection = config->DlssNrAutoExposureShadowProtection.value_or_default();
            if (ImGui::SliderFloat(MENU_TEXT("Highlight protection", u8"\u9AD8\u5149\u4FDD\u62A4"),
                                   &protection, 0.0f, 100.0f, "%.0f%%"))
                config->DlssNrAutoExposureShadowProtection = std::clamp(protection, 0.0f, 100.0f);
            ResetOptionButton(MENU_TEXT("Reset##auto-exposure-protection", u8"\u91CD\u7F6E##auto-exposure-protection"),
                              &config->DlssNrAutoExposureShadowProtection, 100.0f);

            HelpMarker(MENU_TEXT(
                "The GPU meter averages the original linear-HDR frame, then writes a 1x1 exposure"
                "\ntexture that Encode and Resolve read immediately. Trim is a multiplier on that"
                "\nbase white point; highlight protection compresses bright outliers before the"
                "\nmean is converted to exposure.",
                u8"GPU \u6D4B\u91CF\u539F\u59CB\u7EBF\u6027 HDR \u5E27\u540E\u5199\u5165 1x1 \u66DD\u5149\u7EB9\u7406\uFF0CEncode \u548C Resolve \u5728\u540C\u4E00\u5E27\u76F4\u63A5\u8BFB\u53D6\u3002\n"
                u8"\u4FEE\u6B63\u662F\u767D\u70B9\u500D\u6570\uFF0C\u9AD8\u5149\u4FDD\u62A4\u4F1A\u5728\u8BA1\u7B97\u524D\u538B\u7F29\u9AD8\u4EAE\u5F02\u5E38\u503C\u3002"));

            const float baseWhitePoint = ae.exposure > 1e-6f ? ae.preExposure / ae.exposure : 0.0f;
            RenderExposureTrimAnchorControls(
                config->DlssNrAutoExposureTrimAnchors, config->DlssNrAutoExposureTrimPreview,
                baseWhitePoint, trim, "automaticExposureTrim");
        }
        else if (wpSource == 1)
        {
            const bool ofScan = false;

            float trim = ofScan ? config->DlssNrScanTrim.value_or_default()
                                : config->DlssNrWhitePointTrim.value_or_default();

            if (ImGui::SliderFloat(ofScan ? MENU_TEXT("Trim (x the scan)", u8"\u626B\u63CF\u4FEE\u6B63\uFF08\u500D\u6570\uFF09")
                                          : MENU_TEXT("Trim (x the game's exposure)", u8"\u6E38\u620F\u66DD\u5149\u4FEE\u6B63\uFF08\u500D\u6570\uFF09"),
                                   &trim,
                                   0.25f, 50.0f, "%.2fx", ImGuiSliderFlags_Logarithmic))
            {
                if (ofScan)
                    config->DlssNrScanTrim = std::clamp(trim, 0.25f, 4.0f);
                else
                    config->DlssNrWhitePointTrim = std::clamp(trim, 0.25f, 50.0f);
            }

            ImGui::SameLine();

            // Deliberately always present rather than greyed at 1. The point of it is that the safe
            // value is one click away without having to know what the safe value is.
            if (ImGui::SmallButton(MENU_TEXT("Reset##wptrim", u8"\u91CD\u7F6E##wptrim")))
            {
                if (ofScan)
                    config->DlssNrScanTrim = 1.0f;
                else
                    config->DlssNrWhitePointTrim = 1.0f;
                DlssNr::RetryAfterFailure();
                DlssNr::RetryAfterFailureVk();
            }

            HelpMarker(MENU_TEXT(
                "A multiplier on the exposure the game supplied. 1.00x takes its number"
                "\nexactly, and that is the right answer here."
                "\n\nThis is not a fudge factor. If a game needs the trim far from 1 to look"
                "\nright, that is evidence the exposure being read is wrong for that game,"
                "\nnot that the game wants trimming. Somewhere around 0.8 to 1.25 is honest"
                "\ntuning; reaching for 4 means something upstream is broken and the trim is"
                "\nhiding it."
                "\n\nYour manual paper white is kept separately and comes back untouched if"
                "\nyou switch the option above off.",
                u8"\u5BF9\u6E38\u620F\u63D0\u4F9B\u7684\u66DD\u5149\u503C\u8FDB\u884C\u500D\u6570\u4FEE\u6B63\u30021.00x \u8868\u793A\u5B8C\u5168\u4F7F\u7528\u539F\u503C\uFF0C\u901A\u5E38\u662F\u6B63\u786E\u9009\u62E9\u3002"
                u8"\n\n\u5B83\u4E0D\u662F\u7528\u6765\u63A9\u76D6\u9519\u8BEF\u8BFB\u53D6\u7684\u6A21\u7CCA\u56E0\u5B50\uFF1B\u5982\u679C\u5FC5\u987B\u8FDC\u79BB 1 \u624D\u6B63\u786E\uFF0C\u8BF4\u660E\u6E38\u620F\u7684\u66DD\u5149\u7F13\u51B2\u533A\u53EF\u80FD\u4E0D\u6B63\u786E\u3002\u5EFA\u8BAE\u4FDD\u6301\u5728 0.8\uFF5E1.25 \u3002"
                u8"\n\n\u624B\u52A8\u7EB8\u767D\u4F1A\u5355\u72EC\u4FDD\u5B58\uFF0C\u5207\u56DE\u624B\u52A8\u6A21\u5F0F\u65F6\u4ECD\u4FDD\u7559."));

            const auto gameStatus = DlssNr::IsRunningVk() ? DlssNr::GameExposureStatusVk()
                                                            : DlssNr::GameExposureStatus();
            const float baseWhitePoint = gameStatus.exposure > 1e-6f
                                             ? gameStatus.preExposure / gameStatus.exposure
                                             : 0.0f;
            RenderExposureTrimAnchorControls(config->DlssNrGameExposureTrimAnchors,
                                             config->DlssNrGameExposureTrimPreview,
                                             baseWhitePoint, trim, "gameExposureTrim");
        }
        else
        {
            // Logarithmic, because the useful range is not linear. A quarter to 2000: the low end
            // because a frame the game already tone mapped wants roughly 1, the high end because
            // there is no principled ceiling -- this is a divisor on an open-ended linear buffer, and
            // how far up a given game needs to go is a property of that game's exposure rather than
            // of anything that can be bounded here. One tester was still improving at 100.
            float wpScale = config->DlssNrWhitePointScale.value_or_default();

            if (ImGui::SliderFloat(MENU_TEXT("Paper white", u8"\u7EB8\u767D"), &wpScale, 0.25f, 2000.0f, "%.2fx",
                                   ImGuiSliderFlags_Logarithmic))
                config->DlssNrWhitePointScale = wpScale;

            ResetOptionButton(MENU_TEXT("Reset##paper-white", u8"\u91CD\u7F6E##paper-white"),
                              &config->DlssNrWhitePointScale, 1.0f);

        HelpMarker(MENU_TEXT(
            "What the frame is divided by before the model sees it. There is no other white"
            "\npoint; this is the whole of it."
            "\n\nThe model was trained on finished frames where white sits at 1. The"
            "\nupscaler's output is linear and open-ended, so something has to say where"
            "\nwhite is -- and where the game's DLSS buffer is linear HDR, that number is"
            "\nrarely anywhere near 1. Measured in Monster Hunter Wilds it takes 16 or more"
            "\nbefore the model's detail reaches the frame at all, and the value that suits"
            "\na shaded camp is still too small for the same game out in daylight."
            "\n\nToo low and almost every pixel trips the soft knee: the model is shown a"
            "\nflat near-white picture, its answer is scaled away, and only its hue"
            "\nsurvives -- which reads as a colour cast rather than as lost detail. Too"
            "\nhigh and it is shown an underexposed one, its answer degrades, and this same"
            "\nnumber multiplies that error on the way out."
            "\n\nRaise it until the picture stops improving. Past that point it does not"
            "\nplateau, it gets worse in the other direction."
            "\n\nThis was once a multiplier on a measured white point. The measurement is"
            "\ngone: it read scene brightness rather than where white belongs, handed the"
            "\nmodel a picture three times too dark, and left the highlight path nothing to"
            "\ngive back."
            "\n\nAt strength zero the frame is still bit-identical whatever this says.",
            u8"\u6A21\u578B\u8F93\u5165\u524D\u7528\u6765\u9664\u4EE5\u753B\u9762\u7684\u767D\u70B9\uFF0C\u6CA1\u6709\u5176\u4ED6\u767D\u70B9\u53C2\u6570\u3002\u6A21\u578B\u8BAD\u7EC3\u65F6\u767D\u8272\u7EA6\u4E3A 1\uFF0C\u800C DLSS \u8F93\u51FA\u5E38\u662F\u7EBF\u6027 HDR\uFF0C\u6240\u4EE5\u503C\u53EF\u80FD\u8FDC\u9AD8\u4E8E 1\u3002"
            u8"\n\n\u592A\u4F4E\u4F1A\u8BA9\u6A21\u578B\u770B\u5230\u63A5\u8FD1\u7EAF\u767D\u7684\u753B\u9762\uFF0C\u4EC5\u5269\u8272\u76F8\uFF0C\u770B\u8D77\u6765\u50CF\u8C03\u8272\u6EE4\u955C\uFF1B\u592A\u9AD8\u5219\u4F1A\u8BA9\u8F93\u5165\u504F\u6697\u3002"
            u8"\n\n\u4E00\u76F4\u63D0\u9AD8\uFF0C\u76F4\u5230\u753B\u9762\u4E0D\u518D\u6539\u5584\uFF1B\u8D85\u8FC7\u540E\u53CD\u800C\u4F1A\u53D8\u5DEE\u3002\u5F53\u5F3A\u5EA6\u4E3A 0 \u65F6\uFF0C\u753B\u9762\u4ECD\u4FDD\u6301\u9010\u50CF\u7D20\u4E00\u81F4."));
        }

        // Highlight guard, directly under the white point / trim -- it bounds the model's edit and
        // belongs with the exposure controls it works alongside.
        float maxRatio = config->DlssNrMaxRatio.value_or_default();
        if (ImGui::SliderFloat(MENU_TEXT("Highlight guard", u8"\u9AD8\u5149\u4FDD\u62A4"), &maxRatio, 1.0f, 8.0f,
                               "%.1fx"))
            config->DlssNrMaxRatio = maxRatio;

        ResetOptionButton(MENU_TEXT("Reset##guard", u8"\u91CD\u7F6E##guard"),
                          &config->DlssNrMaxRatio, 2.0f);

        HelpMarker(MENU_TEXT(
            "The most the pass may move any pixel, as a multiple of what it already was, in"
            "\nboth directions -- a pixel may not be brightened past this nor darkened past"
            "\nits reciprocal. Lights are where the model has least to say and rescaling its"
            "\nanswer does the most damage; 2x leaves detail intact while stopping a strip"
            "\nlight turning into a string of coloured cells. Raise it only if bright areas"
            "\nlook clipped.",
            u8"\u9650\u5236\u6BCF\u4E2A\u50CF\u7D20\u7684\u6700\u5927\u6539\u53D8\u500D\u6570\uFF0C\u540C\u65F6\u9650\u5236\u53D8\u4EAE\u548C\u53D8\u6697\u3002\u4F8B\u5982 2x \u8868\u793A\u4E0D\u8D85\u8FC7\u539F\u503C\u7684\u4E24\u500D\uFF0C\u4E5F\u4E0D\u4F4E\u4E8E\u5176\u4E00\u534A\u3002"
            u8"\n\u9AD8\u5149\u533A\u6700\u5BB9\u6613\u53D7\u4FEE\u6539\u635F\u4F24\uFF1B2x \u53EF\u4EE5\u4FDD\u7559\u7EC6\u8282\u5E76\u9632\u6B62\u9AD8\u5149\u53D8\u6210\u5F69\u8272\u65B9\u5757\u3002\u4EC5\u5728\u9AD8\u5149\u88AB\u88C1\u5207\u65F6\u63D0\u9AD8."));

        // Directly under the white point, because that is the number it moves and the number the
        // anchor captures. It used to sit under Inspect, a whole section away from the slider it
        // reads, which left "Anchor here" looking like a control for something else entirely.
        {
            // No checkbox here any more.
            //
            // The dropdown above says whether the scan is the white point's source, and that is
            // the only reason anybody using this would want it running. A second control could
            // only agree with the dropdown or contradict it, and both were on offer: it began as
            // a redundant question and became a way to switch off the thing the chosen source
            // depended on.
            //
            // The ini key survives as a developer override for the one case a user has no reason
            // to want -- running the scan in a game that supplies a REAL exposure, so the log can
            // compare the two. That is validation, and validation does not need a widget.
            //
            // Worth keeping written down, since the panel no longer says it: the scan matches
            // buffers by SHAPE, and shape is a weak filter. In GTA V -- a game that supplies a
            // real exposure, so the right answer sat visible beside it -- the best candidate was
            // a 1x1 R32_FLOAT that climbed in a straight line for seventeen minutes while the
            // true exposure held still. Their ratio moved 14x. That is an accumulator, not an
            // eye adaptation.

                // Only where it means something. The lamp reads the scan, so offering it beside a
                // white point that comes from the game's own exposure is offering a control that
                // cannot light up.
                bool meter = config->DlssNrScanMeter.value_or_default();

                if (config->DlssNrWhitePointSource.value_or_default() == 3)
                {
                    if (ImGui::Checkbox(MENU_TEXT("Show the light meter on screen", u8"\u5728\u5C4F\u5E55\u4E0A\u663E\u793A\u5149\u5EA6\u8BA1"),
                                        &meter))
                        config->DlssNrScanMeter = meter;
                    ResetOptionButton(MENU_TEXT("Reset##scan-meter", u8"\u91CD\u7F6E##scan-meter"),
                                      &config->DlssNrScanMeter, false);
                }

                HelpMarker(MENU_TEXT(
                    "A lamp in the corner: red for dark, green for full light, and the"
                    "\nshades between, with the reading beside it."
                    "\n\nIt is how you see at a glance that the scan is TRACKING rather"
                    "\nthan merely running. Walk into shade and it should slide toward"
                    "\nred; step out and it should go green. If it moves the wrong way,"
                    "\nthat is what the setting above is for."
                    "\n\nPurely a readout. It changes nothing.",
                    u8"\u89D2\u843D\u4E2D\u7684\u5149\u5EA6\u6307\u793A\uFF1A\u7EA2\u8272\u8868\u793A\u6697\uFF0C\u7EFF\u8272\u8868\u793A\u4EAE\uFF0C\u4E2D\u95F4\u4E3A\u8FC7\u6E21\u8272\u3002"
                    u8"\n\n\u5B83\u53EF\u4EE5\u5E2E\u52A9\u5224\u65AD\u626B\u63CF\u662F\u5426\u5728\u8DDF\u968F\u66DD\u5149\uFF0C\u800C\u4E0D\u662F\u53EA\u6709\u8F93\u51FA\u3002\u8D70\u8FDB\u9634\u5F71\u5E94\u8BE5\u9760\u8FD1\u7EA2\u8272\uFF0C\u8D70\u5230\u9633\u5149\u5E94\u8BE5\u9760\u8FD1\u7EFF\u8272\uFF1B\u65B9\u5411\u9519\u65F6\u8BF7\u68C0\u67E5\u4E0A\u65B9\u9009\u9879\u3002"
                    u8"\n\n\u4EC5\u7528\u4E8E\u663E\u793A\uFF0C\u4E0D\u4F1A\u4FEE\u6539\u8F93\u51FA."));

            // Shown when the scan is actually running, whichever way it got switched on.
            if (DlssNr::ExposureScan::Scanning())
            {
                // Anchoring: one press, then it never needs touching again.
                //
                // The absolute white point cannot come out of a buffer whose units are unknown.
                // Every value AFTER the first can: only the ratio against the anchor is used, so
                // whatever the number means, it cancels. That is why this is a button and not a
                // measurement -- the one thing a person can supply that no amount of cleverness
                // can is "this looks right to me".
                int which = 0;
                float low = 0.0f, high = 0.0f;
                const float live = DlssNr::ExposureScan::BestValue(&which, &low, &high);

                const bool isSource = config->DlssNrWhitePointSource.value_or_default() == 3;

                // Anchor captures (currentScan, currentPaperWhite) and ADDS a row -- it does not
                // replace. One row is the old single-anchor ratio law; add a second in different
                // light and the white point is interpolated between the points, so it holds across
                // the whole range instead of only near one anchor. Greyed unless the scan is the
                // chosen source and it currently has a value to capture.
                ImGui::BeginDisabled(live <= 0.0f || !isSource);

                if (ImGui::Button(MENU_TEXT("Anchor here", u8"\u5728\u6B64\u6821\u51C6")))
                {
                    // What to capture. Before the first point, the paper white above (an absolute value
                    // with the wide range a fresh game needs). After that, the EFFECTIVE white point the
                    // picture is showing right now -- the interpolated value times the Trim the user just
                    // dialed in -- so a second point in different light captures the trimmed look, not a
                    // frozen paper white (which would make two equal whites and a flat, non-tracking
                    // curve). The trim is reset afterwards: the new point, which the picture now passes
                    // through exactly, must not be multiplied by it a second time.
                    const float captureWhite =
                        anchors.empty()
                            ? std::max(0.01f, config->DlssNrWhitePointScale.value_or_default())
                            : std::max(0.01f, DlssNr::ExposureScan::AnchoredWhitePoint(
                                                  live, config->DlssNrScanInverted.value_or_default(),
                                                  config->DlssNrScanTrim.value_or_default()));

                    if (DlssNr::ExposureScan::AnchorAdd(live, captureWhite))
                    {
                        config->DlssNrScanAnchors = DlssNr::ExposureScan::SerializeAnchors();
                        config->DlssNrScanTrim = 1.0f;
                        selectedAnchor = -1;
                    }
                }

                ImGui::EndDisabled();

                HelpMarker(MENU_TEXT(
                    "Make the picture look right, then press this -- it captures the current look"
                    "\nas a point. For the first point use the Paper white slider above; for"
                    "\nevery point after, move to different light and use the Trim, which the"
                    "\nAnchor then bakes into a new point."
                    "\n\nThe first press calibrates one point -- the white point then"
                    "\nfollows the scan by ratio from there, as before. Walk into very"
                    "\ndifferent light, set paper white again, and press it again: the"
                    "\nsecond point pins down the buffer's real curve and everything"
                    "\nbetween the two is right, not just near one anchor. Up to eight."
                    "\n\nThe table is per game and shareable: one person calibrates a game"
                    "\nand the numbers are the same for everyone who takes the profile.",
                    u8"\u5148\u8C03\u6574\u753B\u9762\uFF0C\u7136\u540E\u70B9\u51FB\u6B64\u6309\u94AE\u5C06\u5F53\u524D\u6548\u679C\u4FDD\u5B58\u4E3A\u4E00\u4E2A\u6821\u51C6\u70B9\u3002\u7B2C\u4E00\u4E2A\u70B9\u4F7F\u7528\u4E0A\u65B9\u7EB8\u767D\uFF0C\u540E\u7EED\u70B9\u5728\u4E0D\u540C\u5149\u7167\u4E0B\u7528\u626B\u63CF\u4FEE\u6B63\u3002"
                    u8"\n\n\u7B2C\u4E00\u4E2A\u70B9\u4F1A\u8BA9\u767D\u70B9\u968F\u626B\u63CF\u6BD4\u4F8B\u53D8\u5316\uFF1B\u518D\u5728\u5DEE\u5F02\u5149\u7167\u4E0B\u6DFB\u52A0\u7B2C\u4E8C\u4E2A\u70B9\uFF0C\u4E24\u70B9\u4E4B\u95F4\u4F1A\u63D2\u503C\uFF0C\u6700\u591A\u652F\u6301 8 \u4E2A\u70B9\u3002"
                    u8"\n\n\u6821\u51C6\u8868\u6309\u6E38\u620F\u4FDD\u5B58\u5E76\u53EF\u5206\u4EAB\uFF0C\u540C\u4E00\u6E38\u620F\u4F7F\u7528\u540C\u4E00\u914D\u7F6E\u5373\u53EF."));

                if (!isSource)
                    ImGui::TextDisabled("%s", MENU_TEXT(
                        "(the scan is only watching -- the white point above comes from somewhere else)",
                        u8"\uFF08\u626B\u63CF\u4EC5\u7528\u4E8E\u89C2\u5BDF\u2014\u2014\u4E0A\u65B9\u767D\u70B9\u6765\u81EA\u5176\u4ED6\u6765\u6E90\uFF09"));

                if (!anchors.empty())
                {
                    // The row nearest the live scan value (in log space) is the one driving the
                    // picture right now; mark it so the user can see which calibration is in effect.
                    int active = 0;
                    float bestDist = 1e30f;
                    const float liveLog = std::log(std::max(live, 1e-6f));

                    for (size_t i = 0; i < anchors.size(); ++i)
                    {
                        const float d =
                            std::fabs(std::log(std::max(anchors[i].scan, 1e-6f)) - liveLog);
                        if (d < bestDist)
                        {
                            bestDist = d;
                            active = (int) i;
                        }
                    }

                    for (size_t i = 0; i < anchors.size(); ++i)
                    {
                        ImGui::PushID((int) i);

                        // Delete first, so its click is never swallowed by the row-wide Selectable.
                        if (ImGui::SmallButton("x"))
                        {
                            DlssNr::ExposureScan::AnchorRemove((int) i);
                            config->DlssNrScanAnchors = DlssNr::ExposureScan::SerializeAnchors();
                            if (selectedAnchor == (int) i)
                                selectedAnchor = -1;
                            else if (selectedAnchor > (int) i)
                                --selectedAnchor;
                            ImGui::PopID();
                            continue;
                        }

                        ImGui::SameLine();

                        const bool sel = (int) i == selectedAnchor;
                        char row[96];
                        snprintf(row, sizeof(row), MENU_TEXT("%s scan %.4f  ->  white %.2f%s",
                                                             u8"%s \u626B\u63CF %.4f  ->  \u767D\u70B9 %.2f%s"),
                                 ((int) i == active && isSource) ? ">" : "  ", anchors[i].scan,
                                 anchors[i].white,
                                 sel ? MENU_TEXT("   [editing]", u8"   [\u7F16\u8F91\u4E2D]") : "");

                        // Click selects the row (slider edits it); click again deselects (slider
                        // returns to the live unanchored point).
                        if (ImGui::Selectable(row, sel))
                            selectedAnchor = sel ? -1 : (int) i;

                        ImGui::PopID();
                    }

                    ImGui::TextDisabled("%s", MENU_TEXT(
                        "Click a row to edit it with the slider above; click it again to control the live point. > is the point in use now.",
                        u8"\u70B9\u51FB\u67D0\u4E00\u884C\u540E\u53EF\u7528\u4E0A\u65B9\u6ED1\u5757\u7F16\u8F91\uFF1B\u518D\u6B21\u70B9\u51FB\u53EF\u6062\u590D\u63A7\u5236\u5B9E\u65F6\u6570\u503C\u3002> \u8868\u793A\u5F53\u524D\u6B63\u5728\u4F7F\u7528\u7684\u6821\u51C6\u70B9\u3002"));
                }

                // The direction flag only means anything with a single point; with two or more the
                // direction the white point moves is already fixed by the data.
                if (anchors.size() == 1)
                {
                    bool inverted = config->DlssNrScanInverted.value_or_default();
                    if (ImGui::Checkbox(MENU_TEXT("The number runs the other way",
                                                   u8"\u6570\u503C\u65B9\u5411\u76F8\u53CD"), &inverted))
                        config->DlssNrScanInverted = inverted;
                    ResetOptionButton(MENU_TEXT("Reset##scan-inverted", u8"\u91CD\u7F6E##scan-inverted"),
                                      &config->DlssNrScanInverted, false);

                    HelpMarker(MENU_TEXT(
                        "Flip this if the picture gets worse in the direction it should be"
                        "\ngetting better. Most engines store an exposure that falls as"
                        "\nthe scene brightens; some store its reciprocal, and a buffer"
                        "\nfound by shape does not say which. Add a second anchor point in"
                        "\ndifferent light and this is decided for you, so it disappears.",
                        u8"\u5982\u753B\u9762\u5728\u5E94\u8BE5\u53D8\u597D\u7684\u65B9\u5411\u53CD\u800C\u53D8\u5DEE\uFF0C\u8BF7\u5207\u6362\u6B64\u9879\u3002\u5927\u591A\u6570\u5F15\u64CE\u5728\u573A\u666F\u53D8\u4EAE\u65F6\u5B58\u50A8\u4F1A\u4E0B\u964D\u7684\u66DD\u5149\u503C\uFF0C\u4F46\u4E5F\u6709\u5F15\u64CE\u5B58\u50A8\u5176\u5012\u6570\u3002"
                        u8"\n\u5728\u4E0D\u540C\u5149\u7167\u4E0B\u6DFB\u52A0\u7B2C\u4E8C\u4E2A\u6821\u51C6\u70B9\u540E\uFF0C\u7A0B\u5E8F\u53EF\u4EE5\u81EA\u52A8\u5224\u65AD\u65B9\u5411\uFF0C\u6B64\u9009\u9879\u4F1A\u9690\u85CF."));
                }

                // The scan -> white point readout is shown above the sliders now, not here.

                // Everything below is read-out rather than control: what the scan is looking at and
                // how to tell whether it found the right thing. Folded away because the two decisions
                // that matter -- anchor, and which way the number runs -- are above it.
                    if (ImGui::TreeNode(MENU_TEXT("Advanced", u8"\u9AD8\u7EA7")))
                {

                    const auto found = DlssNr::ExposureScan::Report();
                    const char* why = DlssNr::ExposureScan::Status();

                    if (found.empty())
                    {
                        const char* statusText = why != nullptr && why[0] != 0
                                                      ? why
                                                      : MENU_TEXT("nothing matched yet.", u8"\u6682\u65E0\u5339\u914D\u7ED3\u679C\u3002");
                        ImGui::TextDisabled("%s", MENU_AUTO(statusText));
                    }
                    else
                    {
                        for (size_t i = 0; i < found.size(); ++i)
                        {
                            const auto& c = found[i];

                            if (c.reads == 0)
                            {
                                ImGui::TextDisabled(MENU_TEXT("%zu. %s -- not read yet",
                                                               u8"%zu. %s -- \u5C1A\u672A\u8BFB\u53D6"),
                                                     i + 1, c.shape.c_str());
                                continue;
                            }

                            // Moving is the whole signal, so it is the thing that is coloured.
                            const char* motionStatus = c.moves ? MENU_TEXT("MOVES", u8"\u53D8\u5316\u4E2D")
                                                               : MENU_TEXT("flat so far", u8"\u6682\u65E0\u53D8\u5316");
                            ImGui::TextColored(c.moves ? ImVec4(0.45f, 0.8f, 0.45f, 1.0f)
                                                       : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                                               "%zu. %s = %.5f  (seen %.5f..%.5f) %s", i + 1,
                                               c.shape.c_str(), c.latest, c.lowest, c.highest,
                                               motionStatus);
                        }

                        ImGui::TextDisabled("%s", MENU_TEXT(
                            "Walk from shade into daylight. A real exposure moves.",
                            u8"\u4ECE\u9634\u5F71\u8D70\u5411\u9633\u5149\uFF0C\u771F\u5B9E\u66DD\u5149\u503C\u5E94\u5F53\u53D8\u5316\u3002"));
                        ImGui::TextDisabled("%s", MENU_TEXT(
                            "One that only ever climbs is a counter, not an exposure.",
                            u8"\u53EA\u4F1A\u5355\u5411\u589E\u957F\u7684\u6570\u503C\u66F4\u50CF\u8BA1\u6570\u5668\uFF0C\u800C\u4E0D\u662F\u66DD\u5149\u503C\u3002"));
                    }

                    ImGui::TreePop();
                }
            }
        }


        }

        ImGui::SeparatorText(MENU_TEXT("Compare", u8"\u5BF9\u6BD4"));

        // Freeze the frame the model works on, so a setting change re-renders it in place -- the only
        // clean way to A/B our own settings (a moving scene confounds every other comparison). See
        // design/frame-hold.md.
        bool held = config->DlssNrHoldFrame.value_or_default();
        if (ImGui::Checkbox(MENU_TEXT("Hold frame", u8"\u51BB\u7ED3\u5E27"), &held))
            config->DlssNrHoldFrame = held;
        ResetOptionButton(MENU_TEXT("Reset##compare-hold", u8"\u91CD\u7F6E##compare-hold"),
                          &config->DlssNrHoldFrame, false);

        HelpMarker(MENU_TEXT(
            "Freezes the frame the model works on. While held, change paper white, the"
            "\nstrengths, the reversible mode, the model preset -- anything below the"
            "\nupscaler -- and only that setting moves; the scene does not."
            "\n\nWhat it CANNOT show: DLSS/FSR/XeSS upscaler presets or anything upstream"
            "\n(the upscaler is not re-run on a held frame), and the game's own HUD and"
            "\npost-processing, which run after this pass and keep updating. The white"
            "\npoint stops being measured and holds its value while frozen, so it cannot"
            "\ndrift and confound the comparison."
            "\n\nHide the menu and it stays held. Untoggle to resume.",
            u8"\u51BB\u7ED3\u6A21\u578B\u5904\u7406\u7684\u753B\u9762\u3002\u51BB\u7ED3\u65F6\u53EF\u8C03\u6574\u7EB8\u767D\u3001\u5F3A\u5EA6\u3001\u53EF\u9006\u4EE3\u7406\u548C\u6A21\u578B\u9884\u8BBE\uFF0C\u53EA\u8FD9\u4E9B\u8BBE\u7F6E\u6539\u53D8\uFF0C\u573A\u666F\u4E0D\u52A8\u3002"
            u8"\n\n\u5B83\u4E0D\u4F1A\u91CD\u65B0\u8FD0\u884C\u6E38\u620F\u7684 DLSS/FSR/XeSS \u653E\u5927\u5668\uFF0C\u4E5F\u4E0D\u4F1A\u51BB\u7ED3\u6E38\u620F\u81EA\u8EAB\u7684 HUD \u548C\u540E\u5904\u7406\u3002\u51BB\u7ED3\u65F6\u767D\u70B9\u4E5F\u4F1A\u4FDD\u6301\u4E0D\u53D8\u3002\u5173\u95ED\u83DC\u5355\u4ECD\u4F1A\u4FDD\u6301\uFF0C\u53D6\u6D88\u52FE\u9009\u540E\u6062\u590D."));

        static const char* compareNames[] = {
            MENU_TEXT("Off", u8"\u5173\u95ED"),
            MENU_TEXT("Side by side", u8"\u5E76\u6392"),
            MENU_TEXT("Wipe", u8"\u64E6\u9664")
        };
        int compare = (int) config->DlssNrCompare.value_or_default();
        if (ImGui::Combo(MENU_TEXT("Compare", u8"\u5BF9\u6BD4\u6A21\u5F0F"), &compare, compareNames,
                         IM_ARRAYSIZE(compareNames)))
            config->DlssNrCompare = (uint32_t) compare;
        ResetOptionButton(MENU_TEXT("Reset##compare-mode", u8"\u91CD\u7F6E##compare-mode"),
                          &config->DlssNrCompare, 0u);

        HelpMarker(MENU_TEXT(
            "Shows the pass against itself, so the two can be seen at once rather than"
            "\ntoggled and remembered."
            "\n\nSide by side puts the whole frame in each half, untouched on the left and"
            "\nedited on the right. Both halves are squeezed horizontally to fit, so it is"
            "\nfor looking at rather than playing in."
            "\n\nWipe cuts a single frame at the split and resamples nothing, so the picture"
            "\nis the right shape and can be played normally. Drag the split below; it is a"
            "\nstored setting and stays put once the menu is closed."
            "\n\nNeither needs the menu open to keep working. A hairline marks the join.",
            u8"\u5C06\u6A21\u578B\u5904\u7406\u4E0E\u672A\u5904\u7406\u753B\u9762\u540C\u65F6\u663E\u793A\uFF0C\u65B9\u4FBF\u5BF9\u6BD4\u3002"
            u8"\n\n\u5E76\u6392\u4F1A\u5C06\u539F\u59CB\u753B\u9762\u653E\u5728\u5DE6\u534A\u3001\u4FEE\u6539\u540E\u753B\u9762\u653E\u5728\u53F3\u534A\uFF0C\u9002\u5408\u89C2\u5BDF\u800C\u4E0D\u9002\u5408\u6B63\u5E38\u6E38\u620F\u3002"
            u8"\n\n\u64E6\u9664\u6A21\u5F0F\u5728\u5206\u754C\u5904\u663E\u793A\u539F\u59CB\u548C\u4FEE\u6539\u540E\u753B\u9762\uFF0C\u4E0D\u6539\u53D8\u6BD4\u4F8B\uFF0C\u53EF\u62D6\u52A8\u4E0B\u65B9\u5206\u754C\u3002\u9690\u85CF\u83DC\u5355\u540E\u4ECD\u7136\u751F\u6548."));

        if (compare != 0)
        {
            bool swap = config->DlssNrCompareSwap.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Swap sides", u8"\u4EA4\u6362\u4E24\u4FA7"), &swap))
                config->DlssNrCompareSwap = swap;
            ResetOptionButton(MENU_TEXT("Reset##compare-swap", u8"\u91CD\u7F6E##compare-swap"),
                              &config->DlssNrCompareSwap, false);

            bool tags = config->DlssNrCompareTags.value_or_default();
            if (ImGui::Checkbox(MENU_TEXT("Label the sides", u8"\u6807\u8BB0\u4E24\u4FA7"), &tags))
                config->DlssNrCompareTags = tags;
            ResetOptionButton(MENU_TEXT("Reset##compare-tags", u8"\u91CD\u7F6E##compare-tags"),
                              &config->DlssNrCompareTags, false);

            HelpMarker(MENU_TEXT(
                "Writes which side is which onto the frame itself, so a screenshot still"
                "\nsays so after it has left this machine. Drawn into the picture's own"
                "\nplane: in the wipe the split reveals and hides the label exactly as it"
                "\ndoes the images, and there is nothing to drag. Swap sides moves the"
                "\nlabels with their pictures.",
                u8"\u5C06\u5DE6\u53F3\u4FA7\u6807\u8BB0\u76F4\u63A5\u5199\u5165\u753B\u9762\uFF0C\u622A\u56FE\u65F6\u4ECD\u80FD\u770B\u51FA\u54EA\u4E00\u4FA7\u662F\u539F\u59CB\u3001\u54EA\u4E00\u4FA7\u662F\u4FEE\u6539\u540E\u3002\u6362\u4FA7\u65F6\u6807\u7B7E\u4F1A\u4E0E\u56FE\u50CF\u4E00\u8D77\u79FB\u52A8."));

            if (tags)
            {
                float tagScale = config->DlssNrTagScale.value_or_default();
                if (ImGui::SliderFloat(MENU_TEXT("Label size", u8"\u6807\u7B7E\u5927\u5C0F"), &tagScale, 0.5f, 5.0f,
                                       "%.1fx"))
                    config->DlssNrTagScale = std::clamp(tagScale, 0.5f, 5.0f);
                ResetOptionButton(MENU_TEXT("Reset##compare-tag-scale", u8"\u91CD\u7F6E##compare-tag-scale"),
                                  &config->DlssNrTagScale, 1.5f);
            }

            HelpMarker(MENU_TEXT(
                "Puts the edited frame on the other side."
                "\n\nWorth doing once you have decided which you prefer: the eye is not"
                "\neven-handed about left and right, and a difference can read as an"
                "\nimprovement purely from where it sits. If the same side still wins after"
                "\nswapping, it is the pass you are seeing and not the placement.",
                u8"\u5C06\u4FEE\u6539\u540E\u7684\u753B\u9762\u653E\u5230\u53E6\u4E00\u4FA7\u3002\u5DE6\u53F3\u4F4D\u7F6E\u4F1A\u5F71\u54CD\u4E3B\u89C2\u5224\u65AD\uFF0C\u5EFA\u8BAE\u786E\u5B9A\u6548\u679C\u540E\u518D\u6362\u4FA7\u9A8C\u8BC1\u3002\u82E5\u6362\u4FA7\u540E\u540C\u4E00\u4FA7\u4ECD\u66F4\u597D\uFF0C\u8BF4\u660E\u662F\u5904\u7406\u6548\u679C\u800C\u4E0D\u662F\u4F4D\u7F6E\u9020\u6210\u7684\u9519\u89C9."));
        }

        if (compare == 1)
        {
            float zoom = config->DlssNrCompareZoom.value_or_default();
            if (ImGui::SliderFloat(MENU_TEXT("Zoom", u8"\u7F29\u653E"), &zoom, 1.0f, 2.0f, "%.2f"))
                config->DlssNrCompareZoom = std::clamp(zoom, 1.0f, 2.0f);
            ResetOptionButton(MENU_TEXT("Reset##compare-zoom", u8"\u91CD\u7F6E##compare-zoom"),
                              &config->DlssNrCompareZoom, 1.0f);

            HelpMarker(MENU_TEXT(
                "How much of the frame each half shows."
                "\n\nA half is half as wide as the frame and just as tall, so the frame"
                "\ncannot fill it and keep its shape."
                "\n\nAt 1 the whole frame is there at its right proportions, with bars above"
                "\nand below. At 2 the half is filled and the sides are cropped away"
                "\ninstead. Anything between trades one for the other.",
                u8"\u8C03\u6574\u5E76\u6392\u6A21\u5F0F\u4E2D\u6BCF\u4E00\u534A\u663E\u793A\u7684\u753B\u9762\u8303\u56F4\u3002\u7F29\u653E\u4E3A 1 \u663E\u793A\u5B8C\u6574\u753B\u9762\uFF0C\u4FDD\u6301\u6BD4\u4F8B\u5E76\u7559\u9ED1\u8FB9\uFF1B2 \u4F1A\u586B\u6EE1\u534A\u5C4F\u4F46\u88C1\u6389\u4E24\u4FA7\u3002"));
        }

        if (compare == 2)
        {
            float split = config->DlssNrCompareSplit.value_or_default();
            if (ImGui::SliderFloat(MENU_TEXT("Split", u8"\u5206\u5272\u4F4D\u7F6E"), &split, 0.0f, 1.0f, "%.2f"))
                config->DlssNrCompareSplit = std::clamp(split, 0.0f, 1.0f);
            ResetOptionButton(MENU_TEXT("Reset##compare-split", u8"\u91CD\u7F6E##compare-split"),
                              &config->DlssNrCompareSplit, 0.5f);

            HelpMarker(MENU_TEXT(
                "Where the wipe cuts. Left of it is the frame as the upscaler produced it,"
                "\nright of it is the frame the model edited.",
                u8"\u8BBE\u7F6E\u64E6\u9664\u5206\u754C\u4F4D\u7F6E\u3002\u5DE6\u4FA7\u662F\u653E\u5927\u5668\u8F93\u51FA\uFF0C\u53F3\u4FA7\u662F\u6A21\u578B\u4FEE\u6539\u540E\u7684\u753B\u9762."));
        }

        static const char* debugNames[] = {
            MENU_TEXT("Off", u8"\u5173\u95ED"),
            MENU_TEXT("Proxy (what the model sees)", u8"\u4EE3\u7406\u56FE\uFF08\u6A21\u578B\u770B\u5230\u7684\u5185\u5BB9\uFF09"),
            MENU_TEXT("Model output (raw)", u8"\u6A21\u578B\u8F93\u51FA\uFF08\u539F\u59CB\u503C\uFF09"),
            MENU_TEXT("Difference (amplified)", u8"\u5DEE\u5F02\uFF08\u653E\u5927\uFF09")
        };
        int debugView = (int) config->DlssNrDebugView.value_or_default();
        if (ImGui::Combo(MENU_TEXT("Debug view", u8"\u8C03\u8BD5\u89C6\u56FE"), &debugView, debugNames,
                         IM_ARRAYSIZE(debugNames)))
            config->DlssNrDebugView = (uint32_t) debugView;
        ResetOptionButton(MENU_TEXT("Reset##debug-view", u8"\u91CD\u7F6E##debug-view"),
                          &config->DlssNrDebugView, 0u);

        HelpMarker(MENU_TEXT(
            "Proxy is the picture handed to the model -- if that looks wrong, the white point"
            "\nis wrong and nothing downstream can be judged."
            "\n\nDifference shows what the model actually changed, amplified twenty times and"
            "\ncentred on grey. A flat grey frame there means it is doing nothing.",
            u8"Proxy \u662F\u4F20\u7ED9\u6A21\u578B\u7684\u56FE\u50CF\uFF1B\u5982\u679C\u5B83\u4E0D\u6B63\u786E\uFF0C\u5E94\u5148\u68C0\u67E5\u767D\u70B9\uFF0C\u4E4B\u540E\u7684\u7ED3\u679C\u90FD\u65E0\u6CD5\u5224\u65AD\u3002"
            u8"\n\n\u5DEE\u5F02\u89C6\u56FE\u5C55\u793A\u6A21\u578B\u5B9E\u9645\u6539\u53D8\u7684\u5185\u5BB9\uFF0C\u5DF2\u653E\u5927 20 \u500D\u5E76\u4EE5\u7070\u8272\u4E3A\u4E2D\u5FC3\u3002\u5982\u679C\u662F\u5E73\u5747\u7070\u8272\uFF0C\u8BF4\u660E\u6A21\u578B\u51E0\u4E4E\u6CA1\u6709\u4FEE\u6539."));

        ImGui::PopItemWidth();
    }
}

} // namespace DlssNr
