#include "../OptiScaler/MfgUnlockPolicy.h"

#include <cstdio>
#include <cstdlib>
#include <optional>

static void Check(bool condition, const char* message)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

int main()
{
    using MfgUnlockPolicy::IsAdaMfgEnabled;

    Check(!IsAdaMfgEnabled(std::nullopt, std::nullopt, std::nullopt), "missing settings stay disabled");
    Check(!IsAdaMfgEnabled(true, false, false), "legacy true without opt-in stays disabled");
    Check(!IsAdaMfgEnabled(false, true, false), "alias true without opt-in stays disabled");
    Check(!IsAdaMfgEnabled(true, true, std::nullopt), "auto opt-in stays disabled");
    Check(IsAdaMfgEnabled(true, false, true), "explicit opt-in enables primary setting");
    Check(IsAdaMfgEnabled(false, true, true), "explicit opt-in enables legacy alias");
    Check(!IsAdaMfgEnabled(false, false, true), "opt-in alone does not enable the patch");

    std::puts("MFG unlock policy: PASS");
    return EXIT_SUCCESS;
}
