#pragma once

#include <Config.h>

#include <array>
#include <cstdio>
#include <string>
#include <string_view>

namespace DlssNr
{

// Pass settings remain stored under their legacy Pass 1/2/3 keys. This order maps those stable
// layer identities onto the sequential evaluations, so a reordered UI is also the order used by
// both the DX12 and Vulkan backends.
inline constexpr std::array<unsigned int, 3> DefaultPassOrder { 0u, 1u, 2u };

inline bool IsValidPassOrder(const std::array<unsigned int, 3>& order)
{
    return order[0] < 3u && order[1] < 3u && order[2] < 3u && order[0] != order[1] &&
           order[0] != order[2] && order[1] != order[2];
}

inline bool ParsePassOrder(std::string_view text, std::array<unsigned int, 3>& order)
{
    std::string value(text);
    unsigned int first = 0;
    unsigned int second = 0;
    unsigned int third = 0;
    char trailing = '\0';
    const int fields = std::sscanf(value.c_str(), " %u , %u , %u %c", &first, &second, &third, &trailing);
    if (fields < 3)
        return false;

    const std::array<unsigned int, 3> parsed { first - 1u, second - 1u, third - 1u };
    if (first == 0u || second == 0u || third == 0u || !IsValidPassOrder(parsed))
        return false;

    order = parsed;
    return true;
}

inline std::array<unsigned int, 3> PassOrder(const Config& config)
{
    std::array<unsigned int, 3> order = DefaultPassOrder;
    if (config.DlssNrPassOrder.has_value())
        ParsePassOrder(config.DlssNrPassOrder.value(), order);
    return order;
}

inline unsigned int PassSourceIndex(const Config& config, unsigned int sequentialPass)
{
    const auto order = PassOrder(config);
    return sequentialPass < order.size() ? order[sequentialPass] : sequentialPass;
}

inline std::string SerializePassOrder(const std::array<unsigned int, 3>& order)
{
    if (!IsValidPassOrder(order))
        return "1,2,3";

    char value[32] = {};
    std::snprintf(value, sizeof(value), "%u,%u,%u", order[0] + 1u, order[1] + 1u, order[2] + 1u);
    return value;
}

} // namespace DlssNr
