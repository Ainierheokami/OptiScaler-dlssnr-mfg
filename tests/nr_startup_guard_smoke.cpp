#include "../OptiScaler/shaders/dlssnr/DlssNr_StartupGuard.h"

#include <cassert>
#include <cstdio>

static DlssNrStartupContract Contract(uint64_t epoch, uint32_t width = 1920)
{
    DlssNrStartupContract c {};
    c.submissionEpoch = epoch;
    c.historyKey = 7;
    c.renderWidth = width;
    c.renderHeight = 1080;
    c.outputWidth = 1920;
    c.outputHeight = 1080;
    c.depthBaseX = 0;
    c.depthBaseY = 0;
    c.motionBaseX = 0;
    c.motionBaseY = 0;
    return c;
}

int main()
{
    DlssNrStartupGuard guard;
    const auto c1 = Contract(1);
    assert(!guard.Observe(c1, false, false));
    assert(guard.state() == DlssNrStartupGuard::State::Unarmed);
    assert(!guard.Observe(c1, true, false));
    assert(!guard.Observe(Contract(2), true, false));
    assert(guard.stableSamples() == 2);
    assert(guard.Observe(Contract(3), true, false));
    assert(guard.state() == DlssNrStartupGuard::State::Ready);
    assert(guard.Observe(Contract(3), true, false));
    assert(!guard.Observe(Contract(4, 1280), true, false));
    assert(guard.state() == DlssNrStartupGuard::State::Observing);

    guard.Reset();
    assert(!guard.Observe(Contract(1), true, false));
    assert(!guard.Observe(Contract(2, 1280), true, false));
    assert(guard.stableSamples() == 1);
    assert(!guard.Observe(Contract(2, 1280), true, false));
    assert(guard.stableSamples() == 1);
    assert(!guard.Observe(Contract(3, 1280), true, true));
    assert(guard.state() == DlssNrStartupGuard::State::Unarmed);

    std::puts("DLSS-NR startup guard: PASS");
}
