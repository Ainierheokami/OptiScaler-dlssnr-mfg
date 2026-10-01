#pragma once

#include <cstdint>

// Startup protection for DLSS-NR. "Auto" waits for a stable resource contract instead of
// assuming that a fixed number of host frames means the engine has finished bootstrapping.
enum class DlssNrStartupGuardMode : uint32_t
{
    Off = 0,
    Auto = 1,
    Frames = 2,
    Count
};

struct DlssNrStartupContract
{
    uint64_t submissionEpoch = 0;
    uint64_t historyKey = 0;
    uint32_t renderWidth = 0;
    uint32_t renderHeight = 0;
    uint32_t outputWidth = 0;
    uint32_t outputHeight = 0;
    uint32_t depthBaseX = 0;
    uint32_t depthBaseY = 0;
    uint32_t motionBaseX = 0;
    uint32_t motionBaseY = 0;
    bool beforeUpscale = false;
    bool afterRayReconstruction = false;
    bool motionVectorsLowResolution = false;

    bool operator==(const DlssNrStartupContract& other) const
    {
        return renderWidth == other.renderWidth && renderHeight == other.renderHeight &&
               outputWidth == other.outputWidth &&
               outputHeight == other.outputHeight && depthBaseX == other.depthBaseX &&
               depthBaseY == other.depthBaseY && motionBaseX == other.motionBaseX &&
               motionBaseY == other.motionBaseY &&
               motionVectorsLowResolution == other.motionVectorsLowResolution;
    }
};

class DlssNrStartupGuard
{
  public:
    enum class State : uint8_t
    {
        Unarmed,
        Observing,
        Ready
    };

    static constexpr uint32_t RequiredStableSamples = 3;

    void Reset()
    {
        _state = State::Unarmed;
        _stableSamples = 0;
        _hasContract = false;
        _lastEpoch = 0;
    }

    State state() const { return _state; }
    uint32_t stableSamples() const { return _stableSamples; }

    // A resource contract is ready only after three identical, valid observations from distinct submitted
    // epochs. Stage/feature identity is intentionally not part of the key: pre/post seams may share
    // the same frame dimensions while using different NGX parameter blocks. A repeated callback in one host frame therefore cannot arm NR by itself.
    bool Observe(const DlssNrStartupContract& contract, bool valid, bool reset)
    {
        if (reset || !valid || contract.submissionEpoch == 0)
        {
            Reset();
            return false;
        }

        if (!_hasContract || !(contract == _contract))
        {
            _contract = contract;
            _hasContract = true;
            _stableSamples = 1;
            _lastEpoch = contract.submissionEpoch;
            _state = State::Observing;
            return false;
        }

        if (_state == State::Ready)
            return true;

        if (contract.submissionEpoch <= _lastEpoch)
            return false;

        _lastEpoch = contract.submissionEpoch;
        if (_stableSamples < RequiredStableSamples)
            ++_stableSamples;
        if (_stableSamples >= RequiredStableSamples)
            _state = State::Ready;
        return _state == State::Ready;
    }

  private:
    State _state = State::Unarmed;
    DlssNrStartupContract _contract {};
    uint32_t _stableSamples = 0;
    uint64_t _lastEpoch = 0;
    bool _hasContract = false;
};
