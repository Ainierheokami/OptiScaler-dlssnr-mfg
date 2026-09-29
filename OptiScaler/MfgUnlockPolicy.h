#pragma once

#include <optional>

namespace MfgUnlockPolicy
{
// Ada MFG changes the game's native DLSS-G module in memory. The shipped default is enabled.
// Missing/auto unlock keys use that default; explicit unlock values act as aliases, and the
// opt-in compatibility gate remains an independent kill switch.
constexpr bool IsAdaMfgEnabled(bool adaUnlock, bool legacyAlias, bool optIn) noexcept
{
    return optIn && (adaUnlock || legacyAlias);
}

constexpr bool IsAdaMfgEnabled(std::optional<bool> adaUnlock,
                               std::optional<bool> legacyAlias,
                               std::optional<bool> optIn) noexcept
{
    // "auto"/missing means enabled only when neither unlock key explicitly chose a value. This
    // preserves the default-on behavior without letting a lone AdaMfgUnlock=false be overridden by
    // the missing legacy alias. The opt-in key is retained as a compatibility kill switch.
    const bool hasExplicitUnlockSetting = adaUnlock.has_value() || legacyAlias.has_value();
    const bool unlock = hasExplicitUnlockSetting
                            ? (adaUnlock.value_or(false) || legacyAlias.value_or(false))
                            : true;
    return optIn.value_or(true) && unlock;
}
} // namespace MfgUnlockPolicy
