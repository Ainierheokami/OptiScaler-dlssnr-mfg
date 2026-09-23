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

    const auto pre = ParsePipeline("NR1 -> NR2 -> SR/RR -> FG");
    Check(pre.valid && pre.beforeSr == 2 && !pre.requiresStageIsolation,
          "single pre-SR block remains supported");

    const auto late = ParsePipeline("SR/RR -> FG -> NR1");
    Check(late.valid && late.afterFg == 1 && !late.requiresStageIsolation,
          "single after-FG block remains supported");

    Check(!ParsePipeline("NR1 -> SR/RR -> NR1 -> FG").valid, "duplicate profiles are rejected");
    std::puts("DLSS-NR pipeline isolation: PASS");
}
