#pragma once

// DLSS only accepts render sizes inside the range its quality mode was created for. A game that
// renders outside it (Arknights: Endfield creates Ultra Performance at 640x360, then submits
// 840x472) gets FAIL_InvalidParameter on every evaluate. The feature itself is healthy, so it is
// recreated at the submitted size instead of being replaced by another upscaler.
struct DlssCreatedSize
{
    unsigned int width = 0;
    unsigned int height = 0;

    // A rejection at the created size is not about the size, and recreating cannot help.
    bool RejectedBySize(bool invalidParameter, unsigned int renderWidth, unsigned int renderHeight) const
    {
        return invalidParameter && renderWidth != 0 && renderHeight != 0 &&
               (renderWidth != width || renderHeight != height);
    }
};

// Bounds recreation so a size that keeps moving out of range cannot rebuild DLSS forever.
class SizeRecreateBudget
{
  public:
    static constexpr int MaxRecreates = 4;
    static constexpr int FramesToRefill = 600;

    bool TryUse()
    {
        _goodFrames = 0;
        if (_remaining == 0)
            return false;

        --_remaining;
        return true;
    }

    void OnSuccess()
    {
        if (_remaining == MaxRecreates)
            return;

        if (++_goodFrames >= FramesToRefill)
        {
            _remaining = MaxRecreates;
            _goodFrames = 0;
        }
    }

  private:
    int _remaining = MaxRecreates;
    int _goodFrames = 0;
};
