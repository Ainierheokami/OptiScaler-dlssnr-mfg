#include "../OptiScaler/dlssnr/DlssNrTransition.h"
#include <cassert>
#include <cstdio>

int main()
{
    using T = DlssNr::NrTuningTransition;
    T t;
    t.StartOrReverse(true);
    assert(t.phase == T::Phase::FadeOut);
    assert(!t.AllowsRebuild(true, true));
    t.Advance(1); assert(t.weight == 0.75f);
    t.Advance(2); t.Advance(3); t.Advance(4);
    assert(t.phase == T::Phase::AwaitingCreate && t.weight == 0.0f);
    assert(t.AllowsRebuild(true, true));
    t.FeatureCreated(true);
    assert(t.phase == T::Phase::FadeIn && t.weight == 0.0f);
    t.Advance(5); assert(t.weight == 0.25f);
    t.Advance(6); t.Advance(7); t.Advance(8);
    assert(t.phase == T::Phase::Stable && t.weight == 1.0f);
    std::puts("DLSS-NR tuning transition: PASS");
}
