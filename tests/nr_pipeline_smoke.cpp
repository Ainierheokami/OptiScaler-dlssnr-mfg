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

    const auto safe = CollapseToSafeStage(split);
    Check(safe.valid && safe.runtimeFallback, "dynamic split has an explicit safe fallback");
    Check(safe.beforeSr == 1 && safe.betweenSrFg == 0 && safe.afterFg == 0,
          "safe fallback keeps the first pre-SR block");
    Check(PipelineDescription(safe) == "NR1 -> SR/RR -> FG", "safe fallback preserves stage order");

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
    std::puts("DLSS-NR pipeline isolation/fallback: PASS");
}
