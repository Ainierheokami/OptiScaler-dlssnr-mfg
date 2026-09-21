#pragma once

#include "DlssNrFeature_Dx12.h"
#include "DlssNrPassOrder.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace DlssNr
{

enum class PipelineStage : unsigned int
{
    SrRr,
    Nr,
    Fg,
};

struct PipelineNode
{
    PipelineStage stage = PipelineStage::SrRr;
    unsigned int profile = 0;

    bool operator==(const PipelineNode&) const = default;
};

struct PipelineLayout
{
    std::vector<PipelineNode> nodes;
    unsigned int srIndex = 0;
    unsigned int fgIndex = 0;
    unsigned int beforeSr = 0;
    unsigned int betweenSrFg = 0;
    unsigned int afterFg = 0;
    bool valid = false;
    bool runtimeSupported = false;
    bool usesDeferredBridge = false;
    bool requiresStageIsolation = false;
    bool runtimeFallback = false;
};

struct PipelinePassRange
{
    unsigned int offset = 0;
    unsigned int count = 0;
};

inline constexpr std::string_view DefaultPipeline = "SR,NR1,FG";

inline bool IsNrNode(const PipelineNode& node) { return node.stage == PipelineStage::Nr; }

inline std::string PipelineNodeLabel(const PipelineNode& node)
{
    switch (node.stage)
    {
    case PipelineStage::SrRr:
        return "SR/RR";
    case PipelineStage::Fg:
        return "FG";
    case PipelineStage::Nr:
        return "NR" + std::to_string(node.profile + 1u);
    }
    return {};
}

inline PipelineLayout AnalysePipeline(std::vector<PipelineNode> nodes)
{
    PipelineLayout result;
    result.nodes = std::move(nodes);
    result.srIndex = static_cast<unsigned int>(result.nodes.size());
    result.fgIndex = static_cast<unsigned int>(result.nodes.size());

    unsigned int nrCount = 0;
    bool seenProfiles[MaxPassCount] = {};
    for (unsigned int i = 0; i < result.nodes.size(); ++i)
    {
        const auto& node = result.nodes[i];
        if (node.stage == PipelineStage::SrRr)
        {
            if (result.srIndex != result.nodes.size())
                return result;
            result.srIndex = i;
        }
        else if (node.stage == PipelineStage::Fg)
        {
            if (result.fgIndex != result.nodes.size())
                return result;
            result.fgIndex = i;
        }
        else
        {
            if (node.profile >= MaxPassCount || seenProfiles[node.profile])
                return result;
            seenProfiles[node.profile] = true;
            ++nrCount;
        }
    }

    if (result.nodes.size() < 3 || result.nodes.size() > MaxPassCount + 2u || nrCount == 0)
        return result;

    unsigned int srCount = 0;
    unsigned int fgCount = 0;
    for (unsigned int i = 0; i < result.nodes.size(); ++i)
    {
        if (result.nodes[i].stage == PipelineStage::SrRr)
            ++srCount;
        else if (result.nodes[i].stage == PipelineStage::Fg)
            ++fgCount;
    }
    if (srCount != 1 || fgCount != 1 || result.srIndex >= result.fgIndex)
        return result;

    // BUG FIX 2: 统计各阶段的NR层数量，确保过渡转换正确
    result.beforeSr = 0;
    result.betweenSrFg = 0;
    result.afterFg = 0;

    for (unsigned int i = 0; i < result.srIndex; ++i)
        result.beforeSr += IsNrNode(result.nodes[i]) ? 1u : 0u;
    for (unsigned int i = result.srIndex + 1; i < result.fgIndex; ++i)
        result.betweenSrFg += IsNrNode(result.nodes[i]) ? 1u : 0u;
    for (unsigned int i = result.fgIndex + 1; i < result.nodes.size(); ++i)
        result.afterFg += IsNrNode(result.nodes[i]) ? 1u : 0u;

    result.valid = true;

    // A contiguous NR block maps directly to one runtime stage. A request that places NR on both
    // sides of SR/RR (or both before and after FG) needs two independent temporal/resource contexts.
    // The current DX12/Vulkan implementations intentionally keep one context, so mark this shape
    // for an explicit runtime fallback instead of pretending it is safe to rebuild that context
    // halfway through one submitted command list.
    const bool oneBlock = (result.beforeSr > 0 && result.betweenSrFg == 0 && result.afterFg == 0) ||
                          (result.beforeSr == 0 && result.betweenSrFg > 0 && result.afterFg == 0) ||
                          (result.beforeSr == 0 && result.betweenSrFg == 0 && result.afterFg > 0);

    const unsigned int nonEmptyStages = (result.beforeSr > 0 ? 1u : 0u) +
                                        (result.betweenSrFg > 0 ? 1u : 0u) +
                                        (result.afterFg > 0 ? 1u : 0u);

    // DeferredSr is a separate opt-in DLSS contribution path. A normal dynamic pipeline must never
    // select it implicitly: it does not mean "run another NR layer after SR/RR".
    result.usesDeferredBridge = false;
    result.requiresStageIsolation = nonEmptyStages > 1u;
    result.runtimeSupported = oneBlock || result.usesDeferredBridge || nonEmptyStages >= 2u;
    return result;
}

inline PipelineLayout CollapseToSafeStage(const PipelineLayout& requested)
{
    if (!requested.valid || !requested.requiresStageIsolation)
        return requested;

    std::vector<PipelineNode> nodes;
    nodes.reserve(requested.nodes.size());

    // A post-upscale stage is the stable boundary: it sees the completed SR/RR output and does not
    // replace the game's Color resource while the native upscaler still owns it. Prefer that stage
    // whenever the requested layout has one. If it does not, keep a pre-SR stage; an after-FG-only
    // request remains the last resort for the native-DX12 late path.
    const unsigned int begin = requested.betweenSrFg > 0
                                   ? requested.srIndex + 1u
                                   : (requested.beforeSr > 0 ? 0u : requested.fgIndex + 1u);
    const unsigned int end = requested.betweenSrFg > 0
                                 ? requested.fgIndex
                                 : (requested.beforeSr > 0 ? requested.srIndex
                                                            : static_cast<unsigned int>(requested.nodes.size()));

    nodes.push_back({ PipelineStage::SrRr, 0 });
    if (requested.betweenSrFg > 0)
    {
        // Collapse the selected stage to the first sequential profile. The dynamic config keeps the
        // user's PassOrder separately, so this still uses the first configured NR tuning without
        // asking the single runtime context to jump to a non-contiguous profile slot.
        unsigned int profile = 0;
        for (unsigned int i = begin; i < end; ++i)
            if (IsNrNode(requested.nodes[i]) && profile < MaxPassCount)
                nodes.push_back({ PipelineStage::Nr, profile++ });
        nodes.push_back({ PipelineStage::Fg, 0 });
    }
    else if (requested.beforeSr > 0)
    {
        unsigned int profile = 0;
        for (unsigned int i = begin; i < end; ++i)
            if (IsNrNode(requested.nodes[i]) && profile < MaxPassCount)
                nodes.insert(nodes.begin() + profile++, { PipelineStage::Nr, profile - 1u });
        // The SR marker must follow the selected pre-SR block.
        nodes.push_back({ PipelineStage::SrRr, 0 });
        nodes.push_back({ PipelineStage::Fg, 0 });
    }
    else
    {
        nodes.push_back({ PipelineStage::Fg, 0 });
        unsigned int profile = 0;
        for (unsigned int i = begin; i < end; ++i)
            if (IsNrNode(requested.nodes[i]) && profile < MaxPassCount)
                nodes.push_back({ PipelineStage::Nr, profile++ });
    }

    auto safe = AnalysePipeline(std::move(nodes));
    safe.runtimeFallback = true;
    return safe;
}

inline PipelineLayout ParsePipeline(std::string_view text)
{
    std::string normalized;
    normalized.reserve(text.size());
    for (char ch : text)
    {
        if (ch == '-' || ch == '>' || ch == ';' || ch == '|')
        {
            // Accept the human-readable `NR -> SR/RR -> NR -> FG` form as well as the persisted
            // comma form. Collapse a two-character arrow into one separator so empty tokens cannot
            // invalidate an otherwise valid pipeline.
            if (!normalized.empty() && normalized.back() != ',')
                normalized.push_back(',');
        }
        else if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
            normalized.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }

    if (!normalized.empty() && normalized.back() == ',')
        normalized.pop_back();

    std::vector<PipelineNode> nodes;
    std::size_t begin = 0;
    while (begin <= normalized.size())
    {
        const auto end = normalized.find(',', begin);
        const auto token = normalized.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
        if (token == "SR" || token == "SR/RR" || token == "SRRR" || token == "UPSCALE")
        {
            nodes.push_back({ PipelineStage::SrRr, 0 });
        }
        else if (token == "FG" || token == "FRAMEGEN" || token == "FRAMEGENERATION")
        {
            nodes.push_back({ PipelineStage::Fg, 0 });
        }
        else if (token == "NR" || token.rfind("NR", 0) == 0)
        {
            unsigned int profile = MaxPassCount;
            if (token == "NR")
            {
                for (unsigned int candidate = 0; candidate < MaxPassCount; ++candidate)
                {
                    const auto duplicate = std::find_if(nodes.begin(), nodes.end(),
                        [candidate](const PipelineNode& node) { return IsNrNode(node) && node.profile == candidate; });
                    if (duplicate == nodes.end())
                    {
                        profile = candidate;
                        break;
                    }
                }
            }
            else if (token.size() == 3 && token[2] >= '1' && token[2] <= '3')
            {
                profile = static_cast<unsigned int>(token[2] - '1');
            }
            if (profile >= MaxPassCount)
                return {};
            const auto duplicate = std::find_if(nodes.begin(), nodes.end(),
                [profile](const PipelineNode& node) { return IsNrNode(node) && node.profile == profile; });
            if (duplicate != nodes.end())
                return {};
            nodes.push_back({ PipelineStage::Nr, profile });
        }
        else
        {
            return {};
        }

        if (end == std::string::npos)
            break;
        begin = end + 1;
    }

    return AnalysePipeline(std::move(nodes));
}

inline PipelineLayout LegacyPipeline(const Config& config)
{
    const auto order = PassOrder(config);
    const unsigned int passes = std::clamp(config.DlssNrPasses.value_or_default(), 1u, MaxPassCount);
    const bool before = config.DlssNrSrPlacement.value_or_default() == DlssNrStagePlacement::Before ||
                        (!config.DlssNrSrPlacement.has_value() && config.DlssNrRunBeforeSr.value_or_default());
    const bool after = config.DlssNrFgPlacement.value_or_default() == DlssNrStagePlacement::After;

    std::vector<PipelineNode> nodes;
    const auto appendNr = [&]() {
        for (unsigned int pass = 0; pass < passes; ++pass)
            nodes.push_back({ PipelineStage::Nr, order[pass] });
    };
    if (before)
        appendNr();
    nodes.push_back({ PipelineStage::SrRr, 0 });
    if (!before && !after)
        appendNr();
    nodes.push_back({ PipelineStage::Fg, 0 });
    if (after)
        nodes.push_back({ PipelineStage::Nr, order[0] });
    return AnalysePipeline(std::move(nodes));
}

inline PipelineLayout PipelineFromConfig(const Config& config)
{
    if (config.DlssNrPipeline.has_value())
    {
        const auto parsed = ParsePipeline(config.DlssNrPipeline.value());
        if (parsed.valid)
            return parsed;
    }
    return LegacyPipeline(config);
}

inline PipelineLayout RuntimePipeline(const Config& config)
{
    const auto parsed = PipelineFromConfig(config);
    if (parsed.runtimeSupported)
        return CollapseToSafeStage(parsed);
    return LegacyPipeline(config);
}

inline unsigned int PipelinePassCount(const Config& config)
{
    const auto layout = RuntimePipeline(config);
    if (layout.usesDeferredBridge)
        return 1u;
    return layout.beforeSr + layout.betweenSrFg + layout.afterFg;
}

inline unsigned int PipelineNrCount(const PipelineLayout& layout)
{
    return layout.beforeSr + layout.betweenSrFg + layout.afterFg;
}

inline PipelinePassRange PipelinePassesForStage(const Config& config, bool beforeUpscale,
                                                bool finishedPicture = false)
{
    const auto layout = RuntimePipeline(config);
    if (beforeUpscale)
        return { 0u, layout.beforeSr };

    if (finishedPicture && layout.afterFg > 0)
        return { layout.beforeSr + layout.betweenSrFg, layout.afterFg };

    if (layout.betweenSrFg > 0)
        return { layout.beforeSr, layout.betweenSrFg };

    return { layout.beforeSr + layout.betweenSrFg, layout.afterFg };
}

inline bool PipelineUsesDeferredBridge(const Config& config)
{
    // The private DeferredSr bridge is controlled only by DlssNrDeferredDlss. It is not an
    // implementation of a general `NR -> SR/RR -> NR` pipeline and must not be inferred here.
    (void) config;
    return false;
}

inline std::string SerializePipeline(const std::vector<PipelineNode>& nodes)
{
    std::string result;
    for (const auto& node : nodes)
    {
        if (!result.empty())
            result += ',';
        result += node.stage == PipelineStage::Nr ? "NR" + std::to_string(node.profile + 1u) :
            (node.stage == PipelineStage::SrRr ? "SR" : "FG");
    }
    return result;
}

inline std::string PipelineDescription(const PipelineLayout& layout)
{
    std::string result;
    for (const auto& node : layout.nodes)
    {
        if (!result.empty())
            result += " -> ";
        result += PipelineNodeLabel(node);
    }
    return result;
}

} // namespace DlssNr
