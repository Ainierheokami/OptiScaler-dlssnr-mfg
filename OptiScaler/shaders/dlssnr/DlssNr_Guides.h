#pragma once
#include <algorithm>

namespace DlssNr
{
struct GuideExtent { unsigned int width, height; };
struct GuideRegion
{
    unsigned int x, y, width, height;
    bool valid() const { return width != 0 && height != 0; }
};
struct GuideRegions { GuideRegion depth, motion; };

inline GuideRegion GuideSubrect(GuideExtent allocation, GuideExtent wanted, unsigned int x, unsigned int y)
{
    x = std::min(x, allocation.width);
    y = std::min(y, allocation.height);
    const auto availableW = allocation.width - x;
    const auto availableH = allocation.height - y;
    return { x, y, std::min(wanted.width ? wanted.width : availableW, availableW),
                   std::min(wanted.height ? wanted.height : availableH, availableH) };
}

// Keep depth and motion-vector valid regions independent. DLSS permits motion vectors at either
// render or output resolution; using the depth allocation for both makes the model read stale or
// out-of-range vectors on dynamic-resolution and RR paths.
inline GuideRegions ResolveGuideRegions(GuideExtent depthAllocation, GuideExtent motionAllocation,
                                       GuideExtent render, GuideExtent output, bool lowResolutionMotion,
                                       unsigned int depthX, unsigned int depthY,
                                       unsigned int motionX, unsigned int motionY)
{
    return { GuideSubrect(depthAllocation, render, depthX, depthY),
             GuideSubrect(motionAllocation, lowResolutionMotion ? render : output, motionX, motionY) };
}
}
