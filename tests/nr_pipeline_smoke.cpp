#include <optional>
#include "../OptiScaler/dlssnr/DlssNrPipeline.h"

#include <cstdio>
#include <cstdlib>

static void Check(bool condition, const char* message)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

int main()
{
    using namespace DlssNr;

    Check(SanitizeWorkingScale(1.0f) == 1.0f, "automatic working scale stays at native");
    Check(WorkingExtent(1286u, 1.0f) == 1286u && WorkingExtent(724u, 1.0f) == 724u,
          "pre-SR automatic model size follows the render extent");
    Check(WorkingExtent(1920u, 1.0f) == 1920u && WorkingExtent(1080u, 1.0f) == 1080u,
          "post-SR automatic model size follows the upscaled extent");
    Check(SanitizeWorkingScale(0.67f) == 0.67f && WorkingExtent(1920u, 0.67f) == 1286u &&
              WorkingExtent(1080u, 0.67f) == 724u,
          "explicit reduced working scale remains available");

    const auto compact = ParsePipeline("NR1,SR,NR2,FG");
    Check(compact.valid, "the persisted compact split pipeline parses");
    Check(compact.beforeSr == 1 && compact.betweenSrFg == 1 && compact.afterFg == 0,
          "the persisted compact split pipeline keeps both stage counts");
    Check(HasPostSrNr(compact),
          "the persisted compact split pipeline exposes a post-SR NR layer");
    Check(compact.requiresStageIsolation && compact.runtimeSupported,
          "the persisted compact split pipeline requires isolated runtime contexts");

    const auto preOnly = ParsePipeline("NR1,SR,FG");
    Check(preOnly.valid && preOnly.beforeSr == 1 && !HasPostSrNr(preOnly),
          "a pre-SR-only pipeline does not claim to have a post-SR NR layer");
    const auto postOnly = ParsePipeline("SR,NR1,FG");
    Check(postOnly.valid && postOnly.betweenSrFg == 1 && HasPostSrNr(postOnly),
          "a single post-SR NR layer is recognized");

    const auto split = ParsePipeline("NR -> SR/RR -> NR -> FG");
    Check(split.valid, "dynamic split pipeline parses");
    Check(split.beforeSr == 1 && split.betweenSrFg == 1 && split.afterFg == 0,
          "dynamic split stage counts");
    Check(!split.usesDeferredBridge, "dynamic split never selects DeferredSr");
    Check(split.requiresStageIsolation, "dynamic split requires stage isolation");
    Check(PipelineDescription(split) == "NR1 -> SR/RR -> NR2 -> FG",
          "dynamic split preserves both real stages");
    Check(PipelineContextFor(split, true) == PipelineRuntimeContext::BeforeSr,
          "dynamic split uses an isolated pre-SR context");
    Check(PipelineContextFor(split, false) == PipelineRuntimeContext::BetweenSrFg,
          "dynamic split uses an isolated post-SR context");

    const auto multiPost = ParsePipeline("NR1 -> SR/RR -> NR2 -> NR3 -> FG");
    Check(multiPost.valid && multiPost.beforeSr == 1 && multiPost.betweenSrFg == 2 && multiPost.afterFg == 0,
          "multi-layer split pipeline parses");
    Check(multiPost.requiresStageIsolation && multiPost.runtimeSupported,
          "multi-layer split pipeline keeps independent stage contexts");
    Check(PipelineDescription(multiPost) == "NR1 -> SR/RR -> NR2 -> NR3 -> FG",
          "multi-layer split pipeline preserves all stage labels");
    Check(PipelineContextFor(multiPost, true) == PipelineRuntimeContext::BeforeSr &&
              PipelineContextFor(multiPost, false) == PipelineRuntimeContext::BetweenSrFg,
          "multi-layer split pipeline selects the correct runtime contexts");

    const auto post = ParsePipeline("SR/RR -> NR1 -> NR2 -> FG");
    Check(post.valid && post.betweenSrFg == 2 && !post.requiresStageIsolation,
          "single post-SR block remains supported");

    Check(!ShouldCarryResidualAcrossRR(split, std::nullopt),
          "ResidualAcrossRR=auto keeps the experimental accumulator off");
    Check(!ShouldCarryResidualAcrossRR(post, std::nullopt),
          "ResidualAcrossRR=auto stays off without an explicit opt-in");
    Check(ShouldCarryResidualAcrossRR(split, true),
          "ResidualAcrossRR=true enables the pre-SR topology");
    Check(!ShouldCarryResidualAcrossRR(split, false),
          "ResidualAcrossRR=false disables the pre-SR topology");

    Check(DecideResidualAcrossRrAction(true, true, false) == ResidualAcrossRrAction::ApplyOnly,
          "NR -> RR applies the residual and stops");
    Check(DecideResidualAcrossRrAction(true, true, true) == ResidualAcrossRrAction::ApplyThenRunStage,
          "NR -> RR -> NR applies the residual and still runs post-RR NR");
    Check(DecideResidualAcrossRrAction(false, true, true) == ResidualAcrossRrAction::None,
          "without residual transport the post-RR NR stage is ordinary");

    const auto pre = ParsePipeline("NR1 -> NR2 -> SR/RR -> FG");
    Check(pre.valid && pre.beforeSr == 2 && !pre.requiresStageIsolation,
          "single pre-SR block remains supported");

    const auto late = ParsePipeline("SR/RR -> FG -> NR1");
    Check(late.valid && late.afterFg == 1 && !late.requiresStageIsolation,
          "single after-FG block remains supported");

    Check(!ParsePipeline("NR1 -> SR/RR -> NR1 -> FG").valid, "duplicate profiles are rejected");

    NrFeatureCreateClaim claim;
    Check(CanClaimNrFeatureCreate(claim, static_cast<uintptr_t>(0x1000), 41,
                                  PipelineRuntimeContext::BeforeSr),
          "the first feature-create claim is accepted");
    Check(CanClaimNrFeatureCreate(claim, static_cast<uintptr_t>(0x1000), 41,
                                  PipelineRuntimeContext::BeforeSr),
          "the owning context may recheck its feature-create claim");

    const auto claimedCommandList = claim.commandList;
    const auto claimedEpoch = claim.epoch;
    const auto claimedContext = claim.context;
    Check(!CanClaimNrFeatureCreate(claim, static_cast<uintptr_t>(0x1000), 41,
                                   PipelineRuntimeContext::BetweenSrFg),
          "a different context is rejected on the same command list and epoch");
    Check(claim.valid && claim.commandList == claimedCommandList && claim.epoch == claimedEpoch &&
              claim.context == claimedContext,
          "a rejected claim does not change the owner");
    Check(CanClaimNrFeatureCreate(claim, static_cast<uintptr_t>(0x1000), 42,
                                  PipelineRuntimeContext::BetweenSrFg),
          "a new submission epoch can claim feature creation");
    Check(!CanClaimNrFeatureCreate(claim, static_cast<uintptr_t>(0x2000), 42,
                                   PipelineRuntimeContext::AfterFg),
          "a different command list cannot bypass the same-epoch isolation");
    Check(CanClaimNrFeatureCreate(claim, static_cast<uintptr_t>(0x2000), 42,
                                  PipelineRuntimeContext::BetweenSrFg),
          "the owning context may use a different command list in the same epoch");
    Check(!CanClaimNrFeatureCreate(claim, 0, 43, PipelineRuntimeContext::Shared),
          "an invalid command-list identity is rejected");

    Check(ShouldBlockNrContextEvaluation(false, false, false, false, 0, 50),
          "a healthy context without a feature still blocks evaluation ordering");
    Check(!ShouldBlockNrContextEvaluation(false, true, false, false, 0, 50),
          "an unavailable isolated context does not block its peer forever");
    Check(!ShouldBlockNrContextEvaluation(true, false, false, false, 0, 50),
          "a failed context does not block its peer");
    Check(ShouldBlockNrContextEvaluation(false, false, true, true, 50, 50),
          "a feature created in the current epoch still blocks evaluation");
    Check(!ShouldBlockNrContextEvaluation(false, false, true, true, 49, 50),
          "a feature created in an earlier epoch is ready for evaluation");

    NrEpochSchedule schedule;
    MarkNrEvaluationStarted(schedule, 100);
    Check(NrEpochEvaluationStarted(schedule, 100),
          "an evaluation is recorded in its submission epoch");
    DeferNrFeatureCreate(schedule, 100, PipelineRuntimeContext::BetweenSrFg);
    Check(NrEpochBlocksWork(schedule, 100, PipelineRuntimeContext::BeforeSr),
          "a same-epoch context is blocked after a deferred create");
    Check(NrEpochBlocksWork(schedule, 100, PipelineRuntimeContext::BetweenSrFg),
          "the deferred owner is also blocked until the next epoch");
    Check(!NrEpochAllowsDeferredCreate(schedule, 100, PipelineRuntimeContext::BetweenSrFg),
          "the deferred owner cannot create in the deferring epoch");

    ObserveNrEpoch(schedule, 101);
    Check(NrEpochBlocksWork(schedule, 101, PipelineRuntimeContext::BeforeSr),
          "the other isolated context waits for the deferred create");
    Check(NrEpochAllowsDeferredCreate(schedule, 101, PipelineRuntimeContext::BetweenSrFg),
          "the deferred owner gets priority in the next epoch");
    ClearDeferredNrFeatureCreate(schedule);
    Check(!NrEpochBlocksWork(schedule, 101, PipelineRuntimeContext::BeforeSr) &&
              !NrEpochBlocksWork(schedule, 101, PipelineRuntimeContext::BetweenSrFg),
          "clearing the deferred create releases both isolated contexts");

    MarkNrEvaluationStarted(schedule, 102);
    DeferNrFeatureCreate(schedule, 102, PipelineRuntimeContext::BeforeSr);
    ObserveNrEpoch(schedule, 103);
    Check(NrEpochAllowsDeferredCreate(schedule, 103, PipelineRuntimeContext::BeforeSr) &&
              NrEpochBlocksWork(schedule, 103, PipelineRuntimeContext::BetweenSrFg),
          "a rebuild discovered after evaluation keeps owner-first ordering");

    std::puts("DLSS-NR pipeline isolation: PASS");
}
