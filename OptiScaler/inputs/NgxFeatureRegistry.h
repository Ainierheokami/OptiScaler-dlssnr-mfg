#pragma once

#include <nvsdk_ngx_defs.h>
#include <mutex>
#include <optional>
#include <cstdint>
#include <unordered_map>

class NgxFeatureRegistry
{
  public:
    struct Activity
    {
        std::uint64_t createCalls = 0;
        std::uint64_t evaluateCalls = 0;
        std::uint64_t upscalerEvaluateCalls = 0;
        std::uint64_t unknownEvaluateCalls = 0;
    };

    struct Snapshot
    {
        std::optional<NVSDK_NGX_Feature> feature;
        bool frameGenerationCreated = false;
    };

    static bool IsUpscalerFeature(const Snapshot& snapshot)
    {
        return snapshot.feature == NVSDK_NGX_Feature_SuperSampling ||
               snapshot.feature == NVSDK_NGX_Feature_RayReconstruction;
    }

  private:
    std::mutex mutex;
    std::unordered_map<unsigned int, NVSDK_NGX_Feature> features;
    std::uint64_t createCalls = 0;
    std::uint64_t evaluateCalls = 0;
    std::uint64_t upscalerEvaluateCalls = 0;
    std::uint64_t unknownEvaluateCalls = 0;

    Snapshot ReadLocked(unsigned int handle)
    {
        Snapshot result;
        if (auto it = features.find(handle); it != features.end())
            result.feature = it->second;
        for (const auto& [id, feature] : features)
            result.frameGenerationCreated |= feature == NVSDK_NGX_Feature_FrameGeneration;
        return result;
    }

  public:
    static NgxFeatureRegistry& Dx11()
    {
        static NgxFeatureRegistry registry;
        return registry;
    }

    static NgxFeatureRegistry& Dx12()
    {
        static NgxFeatureRegistry registry;
        return registry;
    }

    static NgxFeatureRegistry& Vulkan()
    {
        static NgxFeatureRegistry registry;
        return registry;
    }

    void ObserveCreate()
    {
        std::lock_guard lock(mutex);
        ++createCalls;
    }

    void Record(unsigned int handle, NVSDK_NGX_Feature feature)
    {
        std::lock_guard lock(mutex);
        features[handle] = feature;
    }

    Snapshot ObserveEvaluate(unsigned int handle)
    {
        std::lock_guard lock(mutex);
        ++evaluateCalls;

        auto snapshot = ReadLocked(handle);
        if (!snapshot.feature)
        {
            ++unknownEvaluateCalls;
        }
        else if (IsUpscalerFeature(snapshot))
            ++upscalerEvaluateCalls;

        return snapshot;
    }

    void Forget(unsigned int handle)
    {
        std::lock_guard lock(mutex);
        features.erase(handle);
    }

    Snapshot Read(unsigned int handle)
    {
        std::lock_guard lock(mutex);
        return ReadLocked(handle);
    }

    Activity ReadActivity()
    {
        std::lock_guard lock(mutex);
        return { createCalls, evaluateCalls, upscalerEvaluateCalls, unknownEvaluateCalls };
    }
};
