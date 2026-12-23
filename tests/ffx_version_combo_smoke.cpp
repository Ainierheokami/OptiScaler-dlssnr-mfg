#include "../OptiScaler/menu/FfxVersionCombo.h"

#include <cassert>
#include <cstdio>

int main()
{
    using ffxcombo::PrepareVersionCombo;
    const std::vector<const char*> names { "3.1.0", "3.1.4", "4.0.2" };
    int selected = 5;
    assert(PrepareVersionCombo({}, 0, 0, selected) == 0);
    assert(PrepareVersionCombo(names, 2, 0, selected) == 0);
    assert(PrepareVersionCombo(names, 4, 0, selected) == 0);
    assert(PrepareVersionCombo({ "3.1.0", nullptr }, 2, 0, selected) == 0);
    assert(selected == 5);

    assert(PrepareVersionCombo(names, 3, 1, selected) == 3 && selected == 1);
    assert(PrepareVersionCombo(names, 3, 2, selected) == 3 && selected == 1);
    assert(PrepareVersionCombo({ "3.1.0" }, 1, 2, selected) == 1 && selected == 0);
    selected = -1;
    assert(PrepareVersionCombo(names, 3, -4, selected) == 3 && selected == 0);
    std::puts("ffx_version_combo_smoke OK");
}
