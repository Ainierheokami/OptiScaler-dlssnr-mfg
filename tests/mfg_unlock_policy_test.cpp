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

    Check(IsAdaMfgEnabled(std::nullopt, std::nullopt, std::nullopt),
          "missing settings enable Ada MFG by default");
    Check(IsAdaMfgEnabled(std::nullopt, std::nullopt, true),
          "auto unlock with an explicit enabled gate stays enabled");
    Check(IsAdaMfgEnabled(true, false, std::nullopt),
          "explicit primary unlock uses the default-enabled gate");
    Check(!IsAdaMfgEnabled(false, false, std::nullopt),
          "explicit primary false disables the default");
    Check(!IsAdaMfgEnabled(std::nullopt, false, std::nullopt),
          "explicit alias false disables the default");
    Check(!IsAdaMfgEnabled(true, false, false),
          "explicit opt-in false disables the primary setting");
    Check(IsAdaMfgEnabled(false, true, true), "explicit opt-in enables the legacy alias");
    Check(!IsAdaMfgEnabled(false, false, true), "opt-in alone does not enable the patch");

    std::puts("MFG unlock policy: PASS");
    return EXIT_SUCCESS;
}
