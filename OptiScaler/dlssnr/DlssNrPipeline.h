#pragma once

#include "DlssNrFeature_Dx12.h"
#include "DlssNrPassOrder.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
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
};

// A runtime context owns one NR feature and all of the temporal/resources that belong to it.  A
// pipeline with NR on both sides of SR/RR must never reuse one context while recording the frame.
enum class PipelineRuntimeContext : unsigned int
{
    Shared,
    BeforeSr,
    BetweenSrFg,
    AfterFg,
};

// NGX feature creation is submission-scoped in practice: two otherwise independent runtime
// contexts may own separate features, but recording both in one submission epoch is not safe for the
// D3D12 bridge, even when the game hands us different command-list wrappers for the same frame. Keep
// this small contract free of D3D12 types so it can be regression tested without loading the game
// runtime.
struct NrFeatureCreateClaim
{
    uintptr_t commandList = 0;
    unsigned long long epoch = 0;
    PipelineRuntimeContext context = PipelineRuntimeContext::Shared;
    bool valid = false;
};

// The D3D12 bridge also has a stricter ordering rule than CreateFeature's submission claim alone
// expresses: once any isolated context has recorded an EvaluateFeature in an epoch, a later context
// must not record a rebuild in that same epoch. Keep the scheduler state small and D3D12-free so the
// ordering contract can be regression-tested without loading the game runtime.
struct NrEpochSchedule
{
    unsigned long long epoch = 0;
    unsigned long long deferredCreateEpoch = 0;
    PipelineRuntimeContext deferredCreateContext = PipelineRuntimeContext::Shared;
    bool valid = false;
    bool evaluationStarted = false;
    bool deferredCreate = false;
};

// A context that cannot safely run on the current seam must not keep the other isolated context
// waiting for a feature that will never be created. Keep this scheduler predicate independent of
// D3D12 state so the deadlock regression is testable without loading the game runtime.
inline bool ShouldBlockNrContextEvaluation(bool failed, bool unavailable, bool hasFeature,
                                           bool featurePendingSubmission,
                                           unsigned long long featureCreateEpoch,
                                           unsigned long long epoch)
{
    if (failed || unavailable)
        return false;

    return !hasFeature || (featurePendingSubmission && featureCreateEpoch == epoch);
}

inline void ObserveNrEpoch(NrEpochSchedule& schedule, unsigned long long epoch)
{
    if (!schedule.valid || schedule.epoch != epoch)
    {
        schedule.epoch = epoch;
        schedule.valid = true;
        schedule.evaluationStarted = false;
    }
}

inline void MarkNrEvaluationStarted(NrEpochSchedule& schedule, unsigned long long epoch)
{
    ObserveNrEpoch(schedule, epoch);
    schedule.evaluationStarted = true;
}

inline bool NrEpochEvaluationStarted(const NrEpochSchedule& schedule, unsigned long long epoch)
{
    return schedule.valid && schedule.epoch == epoch && schedule.evaluationStarted;
}

inline void DeferNrFeatureCreate(NrEpochSchedule& schedule, unsigned long long epoch,
                                 PipelineRuntimeContext context)
{
    ObserveNrEpoch(schedule, epoch);
    schedule.deferredCreate = true;
    schedule.deferredCreateEpoch = epoch;
    schedule.deferredCreateContext = context;
}

// A deferred create blocks the rest of the current epoch completely. On a later epoch only the
// context that was deferred gets priority; all other contexts must wait until that feature exists.
inline bool NrEpochBlocksWork(const NrEpochSchedule& schedule, unsigned long long epoch,
                              PipelineRuntimeContext context)
{
    if (!schedule.deferredCreate)
        return false;

    if (schedule.deferredCreateEpoch == epoch)
        return true;

    return schedule.deferredCreateContext != context;
}

inline bool NrEpochAllowsDeferredCreate(const NrEpochSchedule& schedule, unsigned long long epoch,
                                        PipelineRuntimeContext context)
{
    return schedule.deferredCreate && schedule.deferredCreateEpoch != epoch &&
           schedule.deferredCreateContext == context;
}

inline void ClearDeferredNrFeatureCreate(NrEpochSchedule& schedule)
{
    schedule.deferredCreate = false;
    schedule.deferredCreateEpoch = 0;
    schedule.deferredCreateContext = PipelineRuntimeContext::Shared;
}

inline bool CanClaimNrFeatureCreate(NrFeatureCreateClaim& claim, uintptr_t commandList,
                                    unsigned long long epoch, PipelineRuntimeContext context)
{
    if (commandList == 0)
        return false;

    if (!claim.valid || claim.epoch != epoch)
    {
        claim.commandList = commandList;
        claim.epoch = epoch;
        claim.context = context;
        claim.valid = true;
        return true;
    }

    // Repeated creation checks from the same isolated context are governed by that context's own
    // pending/ready state. The bridge is submission-scoped rather than command-list-scoped: a second
    // context must wait for the next epoch even if the engine rotated to another command list while
    // recording the same frame. This is deliberately conservative; it turns a dangerous same-frame
    // CreateFeature into a one-frame retry instead of allowing CommandList::Close to fail later.
    return claim.context == context;
}

struct PipelinePassRange
{
    unsigned int offset = 0;
    unsigned int count = 0;
};

// WorkingScale is an explicit model-resolution control. Automatic mode must stay neutral across
// pipeline seams: the active frame extent is already the correct base for both pre-SR and post-SR NR.
// Keep the sanitising rule in one place so DX12 and Vulkan cannot silently disagree again.
inline float SanitizeWorkingScale(float scale)
{
    if (!std::isfinite(scale))
        scale = 1.0f;
    return std::clamp(scale, 0.25f, 2.0f);
}

inline float EffectiveWorkingScale(const Config& config)
{
    return SanitizeWorkingScale(config.DlssNrWorkingScale.value_or_default());
}

inline unsigned int WorkingExtent(unsigned int extent, float scale)
{
    return std::max(1u, static_cast<unsigned int>(extent * scale + 0.5f));
}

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

    // A request that places NR in more than one seam needs independent temporal/resource contexts.
    // This is a property of the runtime state, not a reason to change the requested topology.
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
        return parsed;
    return LegacyPipeline(config);
}

// ResidualAcrossRR is tri-state in the INI: an explicit true/false overrides the
// topology, while an omitted value keeps the experimental cross-RR accumulator off.
// The accumulator is deliberately opt-in: its temporal reprojection can smear moving scenes,
// so the normal `auto` setting must not silently enable it for every pre-SR NR pipeline.
// Keep this decision pure so the DX12/Vulkan seams and the smoke test cannot drift apart.
inline bool ShouldCarryResidualAcrossRR(const PipelineLayout& layout,
                                        std::optional<bool> configured)
{
    return layout.valid && configured.value_or(false);
}

enum class ResidualAcrossRrAction : unsigned int
{
    None,
    ApplyOnly,
    ApplyThenRunStage,
};

inline ResidualAcrossRrAction DecideResidualAcrossRrAction(bool residualAcrossRr,
                                                           bool afterRayReconstruction,
                                                           bool stageConfigured)
{
    if (!residualAcrossRr || !afterRayReconstruction)
        return ResidualAcrossRrAction::None;

    return stageConfigured ? ResidualAcrossRrAction::ApplyThenRunStage
                           : ResidualAcrossRrAction::ApplyOnly;
}

inline PipelineRuntimeContext PipelineContextFor(const PipelineLayout& layout, bool beforeUpscale,
                                                 bool finishedPicture = false, bool preSrRunsAfterRR = false)
{
    if (!layout.requiresStageIsolation)
        return PipelineRuntimeContext::Shared;

    // Pre-SR layers relocated after RR (PreSrLayersRunAfterRR) own the post-RR seam. Keep them out of
    // the after-FG context, which the finished-picture seam uses; the pre-SR seam no longer runs.
    if (!beforeUpscale && !finishedPicture && preSrRunsAfterRR)
        return layout.betweenSrFg > 0 ? PipelineRuntimeContext::BetweenSrFg : PipelineRuntimeContext::BeforeSr;

    if (beforeUpscale && layout.beforeSr > 0)
        return PipelineRuntimeContext::BeforeSr;

    if (finishedPicture && layout.afterFg > 0)
        return PipelineRuntimeContext::AfterFg;

    if (!beforeUpscale && layout.betweenSrFg > 0)
        return PipelineRuntimeContext::BetweenSrFg;

    if (!beforeUpscale && layout.afterFg > 0)
        return PipelineRuntimeContext::AfterFg;

    return layout.beforeSr > 0 ? PipelineRuntimeContext::BeforeSr : PipelineRuntimeContext::Shared;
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

// A post-SR guide strategy is only observable when the configured topology actually
// records an NR layer after SR/RR and before frame generation. Keep this predicate
// independent of the rendering backend so the menu and smoke tests cannot drift from
// the DX12/Vulkan routing rules.
inline bool HasPostSrNr(const PipelineLayout& layout)
{
    return layout.valid && layout.betweenSrFg > 0;
}

// Ray Reconstruction consumes the game's original Color (DLSSD's input contract), so a pre-SR NR
// layer cannot feed it: its result was computed and thrown away, and with it every setting of that
// layer. Unless its edit is carried across as a residual, the pre-SR layers move after RR instead and
// run there ahead of any post-SR layers -- the "RR is forced post" intent, applied to the passes.
// Requires ApplyAfterRR, which is what allows any NR to touch RR's output. Only the D3D12 path
// implements the residual bridge; the Vulkan host passes residualBridgeAvailable = false so that
// enabling ResidualAcrossRR there cannot send the layers back to being computed and discarded.
inline bool PreSrLayersRunAfterRR(const Config& config, bool rayReconstruction, bool residualBridgeAvailable = true)
{
    if (!rayReconstruction || !config.DlssNrApplyAfterRR.value_or_default())
        return false;

    const auto layout = RuntimePipeline(config);
    const bool residual = residualBridgeAvailable && ShouldCarryResidualAcrossRR(
        layout, config.DlssNrResidualAcrossRr.has_value() ? std::optional<bool>(config.DlssNrResidualAcrossRr.value())
                                                          : std::nullopt);
    return layout.beforeSr > 0 && !residual;
}

inline PipelinePassRange PipelinePassesForStage(const Config& config, bool beforeUpscale,
                                                bool finishedPicture = false, bool preSrRunsAfterRR = false)
{
    const auto layout = RuntimePipeline(config);
    if (beforeUpscale)
        return { 0u, preSrRunsAfterRR ? 0u : layout.beforeSr };

    if (finishedPicture && layout.afterFg > 0)
        return { layout.beforeSr + layout.betweenSrFg, layout.afterFg };

    // Relocated pre-SR layers run first on the post-RR seam, followed by the post-SR layers.
    if (preSrRunsAfterRR)
        return { 0u, layout.beforeSr + layout.betweenSrFg };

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
