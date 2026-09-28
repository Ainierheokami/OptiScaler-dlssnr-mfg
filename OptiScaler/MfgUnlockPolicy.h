#pragma once

#include <optional>

namespace MfgUnlockPolicy
{
// Ada MFG changes the game's native DLSS-G module in memory. Keep it disabled unless
// the user explicitly opted in through both the legacy unlock setting and the safety gate.
constexpr bool IsAdaMfgEnabled(bool adaUnlock, bool legacyAlias, bool optIn) noexcept
{
    return optIn && (adaUnlock || legacyAlias);
}

constexpr bool IsAdaMfgEnabled(std::optional<bool> adaUnlock,
                               std::optional<bool> legacyAlias,
                               std::optional<bool> optIn) noexcept
{
    return IsAdaMfgEnabled(adaUnlock.value_or(false), legacyAlias.value_or(false), optIn.value_or(false));
}
} // namespace MfgUnlockPolicy
