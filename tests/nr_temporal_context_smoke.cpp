#include "../OptiScaler/shaders/dlssnr/DlssNr_TemporalContext.h"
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
    DlssNrTemporalContext context;
    Check(!context.Observe(10, false, false, false), "first view");
    Check(!context.Observe(10, false, false, false), "same view retains history");
    Check(context.Observe(20, false, false, false), "menu view resets same-size history");
    Check(context.Observe(10, false, false, false), "return to gameplay resets menu history");
    Check(context.Observe(10, true, false, false), "pre-SR placement resets history");
    Check(context.Observe(10, false, true, false), "RR placement resets history");
    Check(context.Observe(10, false, false, true), "late placement resets history");
    Check(!context.Observe(10, false, false, true), "same late view retains history");
    context.valid = false;
    Check(!context.Observe(30, false, false, false), "explicit reset clears view identity");
    std::puts("NR temporal context: PASS");
}
