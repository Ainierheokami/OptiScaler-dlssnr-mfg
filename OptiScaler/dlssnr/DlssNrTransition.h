#pragma once

#include <algorithm>

namespace DlssNr
{

// A model rebuild is deliberately delayed until the old feature has faded out. The helper is
// API-independent so DX12 and Vulkan keep the same cadence without sharing runtime state.
struct NrTuningTransition
{
    enum class Phase
    {
        Stable,
        FadeOut,
        AwaitingCreate,
        FadeIn,
    };

    static constexpr float Step = 0.25f;

    Phase phase = Phase::Stable;
    float weight = 1.0f;
    unsigned long long lastAdvancedEpoch = ~0ull;

    void StartOrReverse(bool featureExists)
    {
        if (!featureExists)
            return;

        if (phase == Phase::Stable || phase == Phase::FadeIn)
            phase = Phase::FadeOut;
    }

    // Returns true only when a parameter-only rebuild may be performed. Structural changes must
    // continue to use the existing immediate rebuild path and its GPU-safety guards.
    bool AllowsRebuild(bool rawTuningChanged, bool featureExists) const
    {
        if (!rawTuningChanged || !featureExists)
            return rawTuningChanged;
        return phase == Phase::AwaitingCreate;
    }

    void Advance(unsigned long long submissionEpoch)
    {
        if (lastAdvancedEpoch == submissionEpoch)
            return;
        lastAdvancedEpoch = submissionEpoch;

        if (phase == Phase::FadeOut)
        {
            weight = std::max(0.0f, weight - Step);
            if (weight <= 0.0f)
            {
                weight = 0.0f;
                phase = Phase::AwaitingCreate;
            }
        }
        else if (phase == Phase::FadeIn)
        {
            weight = std::min(1.0f, weight + Step);
            if (weight >= 1.0f)
            {
                weight = 1.0f;
                phase = Phase::Stable;
            }
        }
    }

    void FeatureCreated(bool replaced)
    {
        if (replaced && phase == Phase::AwaitingCreate)
        {
            phase = Phase::FadeIn;
            weight = 0.0f;
            lastAdvancedEpoch = ~0ull;
        }
    }

    void CancelIfSettingReverted(bool rawTuningChanged, bool featureExists)
    {
        if (!rawTuningChanged && featureExists &&
            (phase == Phase::FadeOut || phase == Phase::AwaitingCreate))
        {
            phase = Phase::FadeIn;
        }
    }
};

} // namespace DlssNr
