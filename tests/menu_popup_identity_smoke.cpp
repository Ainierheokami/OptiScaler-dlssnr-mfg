#include "../OptiScaler/include/imgui/imgui_internal.h"
#include <cstdio>
#include <cstdlib>

int main()
{
    constexpr ImGuiID seed = 1234;
    const auto oldOpen = ImHashStr("ResetAllSettingsPopup", 0, seed);
    const auto oldDraw = ImHashStr("Reset all settings##ResetAllSettingsPopup", 0, seed);
    const auto english = ImHashStr("Reset all settings###ResetAllSettingsPopup", 0, seed);
    const auto chinese = ImHashStr(
        u8"\u91CD\u7F6E\u5168\u90E8\u8BBE\u7F6E###ResetAllSettingsPopup", 0, seed);
    if (oldOpen == oldDraw || english != chinese)
    {
        std::fputs("FAIL: reset popup identity regression\n", stderr);
        return EXIT_FAILURE;
    }
    std::puts("PASS: old popup mismatch reproduced; English/Chinese reset titles share a stable ImGui ID");
}
