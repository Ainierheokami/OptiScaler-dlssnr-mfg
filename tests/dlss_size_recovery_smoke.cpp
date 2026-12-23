#include "../OptiScaler/upscalers/DlssSizeRecovery.h"

#include <cstdio>

static int failures = 0;
#define CHECK(x)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #x);                                                           \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (false)

int main()
{
    const DlssCreatedSize created { 640, 360 };
    CHECK(created.RejectedBySize(true, 840, 472));
    CHECK(created.RejectedBySize(true, 320, 180));
    CHECK(!created.RejectedBySize(true, 640, 360));
    CHECK(!created.RejectedBySize(false, 840, 472));
    CHECK(!created.RejectedBySize(true, 0, 0));

    SizeRecreateBudget budget;
    for (int i = 0; i < SizeRecreateBudget::MaxRecreates; ++i)
        CHECK(budget.TryUse());
    CHECK(!budget.TryUse());

    // An interrupted run of good frames does not refill it.
    for (int i = 0; i < SizeRecreateBudget::FramesToRefill - 1; ++i)
        budget.OnSuccess();
    CHECK(!budget.TryUse());

    for (int i = 0; i < SizeRecreateBudget::FramesToRefill; ++i)
        budget.OnSuccess();
    CHECK(budget.TryUse());

    if (failures == 0)
        std::printf("dlss_size_recovery_smoke: ok\n");
    return failures != 0;
}
