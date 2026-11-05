#pragma once

struct ID3D12Resource;

// A single NR feature owns one temporal history and one scratch set. Some engines submit more than
// one RR view while recording one frame (for example a render-resolution view and the output view).
// Do not let the second view tear down the first feature in the same submission: the rebuild is both
// expensive and unsafe while the first view's GPU work is still in flight.
struct DlssNrSubmissionView
{
    bool valid = false;
    unsigned long long epoch = 0;
    unsigned long long historyKey = 0;
    ID3D12Resource* colour = nullptr;
    ID3D12Resource* depth = nullptr;
    ID3D12Resource* motion = nullptr;
    ID3D12Resource* target = nullptr;
    ID3D12Resource* output = nullptr;
    unsigned int width = 0;
    unsigned int height = 0;
    bool beforeUpscale = false;
    bool afterRayReconstruction = false;
    bool finishedPicture = false;
    bool residualAcrossRr = false;

    // Texture rings are storage, not temporal-view identity. A stable NGX history and
    // shape can rotate any of these resources while the Present epoch has not advanced.
    bool Matches(unsigned long long candidateEpoch, unsigned long long candidateHistoryKey,
                 [[maybe_unused]] ID3D12Resource* candidateColour, [[maybe_unused]] ID3D12Resource* candidateDepth,
                 [[maybe_unused]] ID3D12Resource* candidateMotion, [[maybe_unused]] ID3D12Resource* candidateTarget,
                 [[maybe_unused]] ID3D12Resource* candidateOutput, unsigned int candidateWidth,
                 unsigned int candidateHeight, bool candidateBeforeUpscale,
                 bool candidateAfterRayReconstruction, bool candidateFinishedPicture,
                 bool candidateResidualAcrossRr) const
    {
        return valid && epoch == candidateEpoch && historyKey == candidateHistoryKey &&
               width == candidateWidth &&
               height == candidateHeight && beforeUpscale == candidateBeforeUpscale &&
               afterRayReconstruction == candidateAfterRayReconstruction &&
               finishedPicture == candidateFinishedPicture &&
               residualAcrossRr == candidateResidualAcrossRr;
    }

    bool ResourcesMatch(ID3D12Resource* candidateColour, ID3D12Resource* candidateDepth,
                        ID3D12Resource* candidateMotion, ID3D12Resource* candidateTarget,
                        ID3D12Resource* candidateOutput) const
    {
        return colour == candidateColour && depth == candidateDepth && motion == candidateMotion &&
               target == candidateTarget && output == candidateOutput;
    }

    void Remember(unsigned long long newEpoch, unsigned long long newHistoryKey,
                  ID3D12Resource* newColour, ID3D12Resource* newDepth, ID3D12Resource* newMotion,
                  ID3D12Resource* newTarget, ID3D12Resource* newOutput, unsigned int newWidth,
                  unsigned int newHeight, bool newBeforeUpscale, bool newAfterRayReconstruction,
                  bool newFinishedPicture, bool newResidualAcrossRr)
    {
        valid = true;
        epoch = newEpoch;
        historyKey = newHistoryKey;
        colour = newColour;
        depth = newDepth;
        motion = newMotion;
        target = newTarget;
        output = newOutput;
        width = newWidth;
        height = newHeight;
        beforeUpscale = newBeforeUpscale;
        afterRayReconstruction = newAfterRayReconstruction;
        finishedPicture = newFinishedPicture;
        residualAcrossRr = newResidualAcrossRr;
    }
};
