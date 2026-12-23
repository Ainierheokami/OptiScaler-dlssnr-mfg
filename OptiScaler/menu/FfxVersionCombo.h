#pragma once

#include <algorithm>
#include <climits>
#include <cstddef>
#include <vector>

// 移植自 OptiScaler-F5 #485。切换提供方时，名称和 ID 可能暂时不完整。
namespace ffxcombo
{
inline int PrepareVersionCombo(const std::vector<const char*>& names, size_t idCount, int configured, int& selected)
{
    if (names.empty() || names.size() != idCount || idCount > INT_MAX ||
        std::find(names.begin(), names.end(), nullptr) != names.end())
        return 0;

    // 保留有效的待应用选择。失效时沿用后端的配置回退规则。
    const int count = static_cast<int>(idCount);
    if (selected < 0 || selected >= count)
        selected = (configured >= 0 && configured < count) ? configured : 0;
    return count;
}
} // namespace ffxcombo
