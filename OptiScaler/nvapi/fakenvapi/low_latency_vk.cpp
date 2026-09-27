#include "pch.h"
#include "low_latency.h"

#include "low_latency/low_latency_tech/ll_antilag_vk.h"
#include "low_latency/low_latency_tech/ll_latencyflex.h"

#include "log.h"
#include "config.h"
#include "low_latency/input/input_common.h"

#include <algorithm>

// private
bool LowLatency::update_low_latency_tech(HANDLE vkDevice)
{
    if (!currently_active_tech.load())
    {
        if (!Config::Instance()->FN_ForceLatencyFlex.value_or_default())
        {
            auto new_tech = std::make_shared<AntiLagVk>();
            if (new_tech->init(nullptr))
            {
                LOG_INFO("LowLatency algo: AntiLag Vulkan");
                currently_active_tech.store(std::move(new_tech));
                return true;
            }
        }

        auto new_tech = std::make_shared<LatencyFlex>();
        if (new_tech->init(nullptr))
        {
            LOG_INFO("LowLatency algo: LatencyFlex");
            currently_active_tech.store(std::move(new_tech));
            return true;
        }
    }

    static bool last_force_latencyflex = Config::Instance()->FN_ForceLatencyFlex.value_or_default();
    bool force_latencyflex = Config::Instance()->FN_ForceLatencyFlex.value_or_default();
    bool change_detected = last_force_latencyflex != force_latencyflex;
    last_force_latencyflex = force_latencyflex;

    if (State::Instance().fakenvapiReloadLowLatency)
    {
        change_detected = true;
        State::Instance().fakenvapiReloadLowLatency = false;
    }

    if (change_detected)
    {
        if (deinit_current_tech())
        {
            return update_low_latency_tech((HANDLE) nullptr); // call again to reinit
        }
        else
        {
            LOG_ERROR("Couldn't deinitialize low latency tech");
            return false;
        }
    }

    return true;
}

void LowLatency::get_latency_result(NV_VULKAN_LATENCY_RESULT_PARAMS* pGetLatencyParams)
{
    if (pGetLatencyParams->version != NV_VULKAN_LATENCY_RESULT_PARAMS_VER1)
    {
        LOG_ERROR("GetLatency: Unsupported version {}", pGetLatencyParams->version);
        return;
    }

    std::lock_guard reportLock(frame_reports_mutex);

    std::memset(pGetLatencyParams->frameReport, 0, sizeof(pGetLatencyParams->frameReport));

    // The ring can contain holes while it is filling, so collect only valid reports
    // and order them by frame ID before exposing the newest report at slot 63.
    FrameReport orderedReports[FRAME_REPORTS_BUFFER_SIZE] {};
    size_t reportCount = 0;
    for (size_t i = 0; i < FRAME_REPORTS_BUFFER_SIZE; i++)
    {
        if (frame_reports[i].frameID != 0)
            orderedReports[reportCount++] = frame_reports[i];
    }

    std::sort(orderedReports, orderedReports + reportCount, [](const FrameReport& lhs, const FrameReport& rhs)
              { return lhs.frameID < rhs.frameID; });

    const size_t firstReport = reportCount > NVAPI_BUFFER_SIZE ? reportCount - NVAPI_BUFFER_SIZE : 0;
    const size_t outputCount = reportCount - firstReport;
    for (size_t i = 0; i < outputCount; i++)
    {
        const size_t outputIndex = NVAPI_BUFFER_SIZE - outputCount + i;
        std::memcpy(&pGetLatencyParams->frameReport[outputIndex], &orderedReports[firstReport + i],
                    sizeof(FrameReport));

        // The Vulkan report does not expose the D3D-only duration fields or any
        // of the remaining FrameReport payload. Keep its reserved bytes zeroed.
        std::memset(pGetLatencyParams->frameReport[outputIndex].rsvd, 0,
                    sizeof(pGetLatencyParams->frameReport[outputIndex].rsvd));
    }
}

void LowLatency::add_marker_to_report(NV_VULKAN_LATENCY_MARKER_PARAMS* pSetLatencyMarkerParams)
{
    auto current_timestamp = get_timestamp() / 1000;
    FrameReport reportForMenu {};
    {
        std::lock_guard reportLock(frame_reports_mutex);
        static auto last_sim_start = current_timestamp;
        static auto _2nd_last_sim_start = current_timestamp;
        auto current_report = &frame_reports[pSetLatencyMarkerParams->frameID % FRAME_REPORTS_BUFFER_SIZE];

        if (current_report->frameID != pSetLatencyMarkerParams->frameID)
        {
            *current_report = FrameReport {};
        }

        current_report->frameID = pSetLatencyMarkerParams->frameID;
        current_report->gpuFrameTimeUs = (uint32_t) (last_sim_start - _2nd_last_sim_start);
        current_report->gpuActiveRenderTimeUs = 100;
        current_report->driverStartTime = current_timestamp;
        current_report->driverEndTime = current_timestamp + 100;
        current_report->gpuRenderStartTime = current_timestamp;
        current_report->gpuRenderEndTime = current_timestamp + 100;
        current_report->osRenderQueueStartTime = current_timestamp;
        current_report->osRenderQueueEndTime = current_timestamp + 100;
        switch (pSetLatencyMarkerParams->markerType)
        {
        case VULKAN_SIMULATION_START:
            _2nd_last_sim_start = last_sim_start;
            last_sim_start = get_timestamp() / 1000;
            current_report->simStartTime = last_sim_start;
            break;
        case VULKAN_SIMULATION_END:
            current_report->simEndTime = get_timestamp() / 1000;
            break;
        case VULKAN_RENDERSUBMIT_START:
            current_report->renderSubmitStartTime = get_timestamp() / 1000;
            break;
        case VULKAN_RENDERSUBMIT_END:
            current_report->renderSubmitEndTime = get_timestamp() / 1000;
            break;
        case VULKAN_PRESENT_START:
            current_report->presentStartTime = get_timestamp() / 1000;
            break;
        case VULKAN_PRESENT_END:
            current_report->presentEndTime = get_timestamp() / 1000;
            break;
        case VULKAN_INPUT_SAMPLE:
            current_report->inputSampleTime = get_timestamp() / 1000;
            break;
        default:
            break;
        }

        reportForMenu = *current_report;
    }

    InputCommon::import_vulkan_frame_report(reportForMenu);
}

// public
NvAPI_Status LowLatency::Sleep(HANDLE vkDevice)
{
    if (!update_low_latency_tech(vkDevice))
        return ERROR();

    if (auto current_tech = currently_active_tech.load())
        current_tech->sleep();

    return OK();
}

NvAPI_Status LowLatency::SetSleepMode(HANDLE vkDevice, NV_VULKAN_SET_SLEEP_MODE_PARAMS* pSetSleepModeParams)
{
    if (!update_low_latency_tech(vkDevice))
        return ERROR();

    SleepMode sleep_mode {};

    sleep_mode.low_latency_enabled = pSetSleepModeParams->bLowLatencyMode;
    sleep_mode.low_latency_boost = pSetSleepModeParams->bLowLatencyBoost;
    sleep_mode.minimum_interval_us = pSetSleepModeParams->minimumIntervalUs;
    sleep_mode.use_markers_to_optimize = true;

    if (auto current_tech = currently_active_tech.load())
        current_tech->set_sleep_mode(&sleep_mode);

    return OK();
}

NvAPI_Status LowLatency::GetSleepStatus(HANDLE vkDevice, NV_VULKAN_GET_SLEEP_STATUS_PARAMS* pGetSleepStatusParams)
{
    if (!update_low_latency_tech(vkDevice))
        return ERROR();

    SleepParams sleep_params {};

    if (auto current_tech = currently_active_tech.load())
        current_tech->get_sleep_status(&sleep_params);

    pGetSleepStatusParams->bLowLatencyMode = sleep_params.low_latency_enabled;

    return OK();
}

NvAPI_Status LowLatency::SetLatencyMarker(HANDLE vkDevice, NV_VULKAN_LATENCY_MARKER_PARAMS* pSetLatencyMarkerParams)
{
    if (!update_low_latency_tech(vkDevice))
        return ERROR();

    update_effective_fg_state();

    update_enabled_override();

    add_marker_to_report(pSetLatencyMarkerParams);

    MarkerParams marker_params {};

    marker_params.frame_id = pSetLatencyMarkerParams->frameID;
    marker_params.marker_type = (MarkerType) pSetLatencyMarkerParams->markerType; // requires enums to match

    // This cast is not ideal as it needs to be cast to VkDevice while knowing it's vulkan
    if (auto current_tech = currently_active_tech.load())
        current_tech->set_marker((IUnknown*) vkDevice, marker_params);

    LOG_TRACE_FAKENVAPI("{}: {}", magic_enum::enum_name(marker_params.marker_type), marker_params.frame_id);

    return NVAPI_OK;
}

NvAPI_Status LowLatency::GetLatency(HANDLE vkDevice, NV_VULKAN_LATENCY_RESULT_PARAMS* pGetLatencyParams)
{
    if (!update_low_latency_tech(vkDevice))
        return ERROR();

    get_latency_result(pGetLatencyParams);

    return OK();
}
