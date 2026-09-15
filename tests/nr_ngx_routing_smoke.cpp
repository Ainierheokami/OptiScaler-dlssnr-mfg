#include "../OptiScaler/inputs/NgxFeatureRegistry.h"
#include "../OptiScaler/upscalers/NgxOptionalDx12Inputs.h"
#include <cassert>
#include <iostream>
#include <string>
#include <thread>

struct Parameters
{
    std::unordered_map<std::string, void*> resources;
    void Set(const char* key, void* resource) { resources[key] = resource; }
};

int main()
{
    NgxFeatureRegistry registry;
    assert(!registry.Read(100).feature);
    registry.Record(100, NVSDK_NGX_Feature_RayReconstruction);
    registry.Record(200, NVSDK_NGX_Feature_FrameGeneration);
    registry.ObserveCreate();
    const auto observed = registry.ObserveEvaluate(100);
    assert(observed.feature == NVSDK_NGX_Feature_RayReconstruction);
    assert(observed.frameGenerationCreated);
    registry.ObserveEvaluate(200);
    registry.ObserveEvaluate(999); // An evaluate without a captured create is a hook-gap signal.
    assert(registry.Read(100).feature == NVSDK_NGX_Feature_RayReconstruction);
    assert(registry.Read(100).frameGenerationCreated);
    auto activity = registry.ReadActivity();
    assert(activity.createCalls == 1);
    assert(activity.evaluateCalls == 3);
    assert(activity.upscalerEvaluateCalls == 1);
    assert(activity.unknownEvaluateCalls == 1);
    registry.Forget(200);
    assert(!registry.Read(100).frameGenerationCreated);
    registry.Forget(100);
    assert(!registry.Read(100).feature);
    activity = registry.ReadActivity();
    assert(activity.evaluateCalls == 3); // Diagnostics are cumulative across handle release.
    assert(activity.upscalerEvaluateCalls == 1);
    registry.Record(100, NVSDK_NGX_Feature_SuperSampling);
    assert(registry.Read(100).feature == NVSDK_NGX_Feature_SuperSampling);

    // Vulkan's native NGX hook must classify handles just like D3D12: FG also carries depth/MV,
    // but NR may only be attached to the SR/RR evaluate.
    auto& vkRegistry = NgxFeatureRegistry::Vulkan();
    vkRegistry.Record(300, NVSDK_NGX_Feature_SuperSampling);
    vkRegistry.Record(301, NVSDK_NGX_Feature_FrameGeneration);
    vkRegistry.Record(302, NVSDK_NGX_Feature_RayReconstruction);
    const auto vkSr = vkRegistry.ObserveEvaluate(300);
    const auto vkFg = vkRegistry.ObserveEvaluate(301);
    const auto vkRr = vkRegistry.ObserveEvaluate(302);
    assert(NgxFeatureRegistry::IsUpscalerFeature(vkSr));
    assert(!NgxFeatureRegistry::IsUpscalerFeature(vkFg));
    assert(NgxFeatureRegistry::IsUpscalerFeature(vkRr));
    const auto vkActivity = vkRegistry.ReadActivity();
    assert(vkActivity.evaluateCalls == 3);
    assert(vkActivity.upscalerEvaluateCalls == 2);
    assert(vkActivity.unknownEvaluateCalls == 0);

    std::thread writer([&] {
        for (unsigned int i = 0; i < 1000; ++i)
        {
            registry.Record(200, NVSDK_NGX_Feature_FrameGeneration);
            registry.Forget(200);
        }
    });
    for (unsigned int i = 0; i < 1000; ++i)
        assert(registry.Read(100).feature == NVSDK_NGX_Feature_SuperSampling);
    writer.join();
    assert(!registry.Read(100).frameGenerationCreated);

    // Foreign-API sentinels must never survive an optional-input handoff.
    int foreignExposure, foreignReactive, dx12Exposure, dx12Reactive;
    for (bool automatic : { false, true })
        for (bool disabled : { false, true })
            for (bool available : { false, true })
            {
                Parameters parameters;
                parameters.Set(NVSDK_NGX_Parameter_ExposureTexture, &foreignExposure);
                parameters.Set(NVSDK_NGX_Parameter_DLSS_Input_Bias_Current_Color_Mask, &foreignReactive);
                SetOptionalDx12Inputs(&parameters,
                    available ? reinterpret_cast<ID3D12Resource*>(&dx12Exposure) : nullptr,
                    available ? reinterpret_cast<ID3D12Resource*>(&dx12Reactive) : nullptr,
                    automatic, disabled);
                assert(parameters.resources[NVSDK_NGX_Parameter_ExposureTexture] ==
                       (automatic || !available ? nullptr : &dx12Exposure));
                assert(parameters.resources[NVSDK_NGX_Parameter_DLSS_Input_Bias_Current_Color_Mask] ==
                       (disabled || !available ? nullptr : &dx12Reactive));
            }
    std::cout << "NGX handle lifecycle, SR/RR-versus-FG routing and 8 optional bridge input cases passed\n";
}
