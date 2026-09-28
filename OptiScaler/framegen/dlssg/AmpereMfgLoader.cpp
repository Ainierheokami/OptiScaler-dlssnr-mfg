#include "pch.h"

#include "AmpereMfgLoader.h"

#include <Config.h>
#include <MfgUnlockPolicy.h>
#include <State.h>
#include <Util.h>
#include <misc/IdentifyGpu.h>
#include <proxies/Ntdll_Proxy.h>

#include <fstream>
#include <sstream>
#include <algorithm>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>
#include <array>
#include <cstring>
#include <bcrypt.h>

#pragma comment(lib, "bcrypt.lib")

#ifndef NV_GPU_ARCHITECTURE_GA100
#define NV_GPU_ARCHITECTURE_GA100 0x00000170
#endif

namespace AmpereMfgLoader
{
namespace
{
Status s_status;
bool s_setupAttempted = false;
std::recursive_mutex s_mutex;

struct NativeRuntimeSource
{
    std::string_view sha256;
    std::string_view label;
    bool supports6x;
};

constexpr NativeRuntimeSource kNativeRuntimeSources[] = {
    { "3d4c7d537a6e71e3a9d41ffc6487e054b26c56d27b7c0825d39eaa7ef0c7e86d", "0.3.1", true },
    { "a22d2453f25d7df3fdc0d6d683c21f01769a115439d58f1341183a75faaf8c7d", "0.3.0", false },
};

constexpr std::wstring_view kNativeRuntimeNames[] = {
    L"version.dll",
    L"dlssg_sm86.dll",
    L"dlssg_native_031.dll",
};

struct NativeRuntime
{
    std::filesystem::path path;
    std::string label;
    bool supports6x = false;
};

std::optional<NativeRuntime> s_nativeRuntime;

std::string Sha256File(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return {};

    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string hex;
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0)
    {
        bool ok = true;
        std::vector<uint8_t> buffer(1 << 16);
        while (file && ok)
        {
            file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            const auto read = file.gcount();
            if (read > 0 && BCryptHashData(hash, buffer.data(), static_cast<ULONG>(read), 0) < 0)
                ok = false;
        }

        std::array<uint8_t, 32> digest {};
        if (ok && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0)
        {
            hex.reserve(digest.size() * 2);
            for (const auto byte : digest)
                hex += std::format("{:02x}", byte);
        }
        BCryptDestroyHash(hash);
    }

    BCryptCloseAlgorithmProvider(algorithm, 0);
    return hex;
}

std::optional<NativeRuntime> FindNativeRuntime(const std::vector<std::filesystem::path>& dirs, std::string& detail)
{
    std::error_code error;
    std::vector<std::wstring> visited;

    for (const auto& dir : dirs)
    {
        const auto normalized = dir.lexically_normal().wstring();
        if (std::find(visited.begin(), visited.end(), normalized) != visited.end())
            continue;
        visited.push_back(normalized);

        for (const auto& name : kNativeRuntimeNames)
        {
            const auto candidate = dir / name;
            if (!std::filesystem::exists(candidate, error))
                continue;

            const auto hash = Sha256File(candidate);
            for (const auto& source : kNativeRuntimeSources)
            {
                if (hash != source.sha256)
                    continue;

                detail = std::format("sdli1995 {} runtime detected at {} ({})", source.label,
                                     wstring_to_string(candidate.filename().wstring()),
                                     source.supports6x ? "6X" : "4X ceiling");
                return NativeRuntime { candidate, std::string(source.label), source.supports6x };
            }
        }
    }

    detail = "no hash-pinned sdli1995 0.3.x runtime found in the sidecar folder";
    return std::nullopt;
}
} // namespace

Status LastStatus()
{
    std::lock_guard lock(s_mutex);
    return s_status;
}

std::string ResolveAutoKernelImage()
{
    const auto& gpu = IdentifyGpu::getPrimaryGpu();
    const bool onLinux = State::Instance().isRunningOnLinux || gpu.usesVkd3dProton;
    return ResolveAutoKernelImage(static_cast<uint32_t>(gpu.nvidiaArchInfo.architecture_id), gpu.name, onLinux);
}

std::string ResolveRouter()
{
    const auto& gpu = IdentifyGpu::getPrimaryGpu();
    return ResolveRouter(static_cast<uint32_t>(gpu.nvidiaArchInfo.architecture_id), gpu.name);
}

std::string GenerateIniContent()
{
    if (s_nativeRuntime.has_value())
    {
        const auto router = ResolveRouter();
        const int maxFrames = s_nativeRuntime->supports6x ? 5 : 3;
        LOG_INFO("AmpereMfgLoader: Router selected: {} for GPU: {}, native sdli1995 {} runtime, maxFrames: {}",
                 router, IdentifyGpu::getPrimaryGpu().name, s_nativeRuntime->label, maxFrames);
        return FormatNativeIniContent(maxFrames, router, 1);
    }

    auto* cfg = Config::Instance();
    int maxFrames = cfg->FGDLSSGAmpereMfgMaxFrames.value_or_default();
    if (cfg->FGDLSSGOverrideInterpolationCount.has_value() &&
        cfg->FGDLSSGOverrideInterpolationCount.value() > maxFrames)
    {
        maxFrames = std::min(3, cfg->FGDLSSGOverrideInterpolationCount.value());
    }

    if (maxFrames <= 0 || maxFrames > 3)
        maxFrames = 3;

    std::string kernelImg = cfg->FGDLSSGAmpereMfgKernelImage.value_or("Auto");
    if (kernelImg == "Auto")
    {
        std::string resolved = ResolveAutoKernelImage();
        kernelImg = (resolved != "Auto") ? resolved : "PTX";
    }
    else if (kernelImg != "PTX" && kernelImg != "Cubin")
    {
        kernelImg = "PTX";
    }

    int hwBilinear = cfg->FGDLSSGAmpereMfgHardwareBilinear.value_or_default() ? 1 : 0;
    std::string router = ResolveRouter();
    int logLevel = 1;

    LOG_INFO("AmpereMfgLoader: Router selected: {} for GPU: {}, maxFrames: {}, kernel: {}",
             router, IdentifyGpu::getPrimaryGpu().name, maxFrames, kernelImg);

    return FormatIniContent(maxFrames, kernelImg, hwBilinear, router, logLevel);
}

void WriteIniFiles()
{
    auto* cfg = Config::Instance();
    auto basePath = Util::DllPath().parent_path();
    std::string content = GenerateIniContent();

    std::vector<std::filesystem::path> targets;
    auto dllPath = std::filesystem::path(cfg->MainDllPath.value_or(basePath.wstring())) /
                   L"dlssg_sm86" / L"dlssg_sm86.dll";
    targets.push_back(dllPath.parent_path() / L"dlssg_sm86.ini");
    targets.push_back(basePath / L"dlssg_sm86.ini");
    targets.push_back(basePath / L"OptiScaler" / L"dlssg_sm86.ini");
    targets.push_back(basePath / L"OptiScaler" / L"dlssg_sm86" / L"dlssg_sm86.ini");
    if (s_nativeRuntime.has_value())
        targets.push_back(s_nativeRuntime->path.parent_path() / L"dlssg_sm86.ini");

    for (const auto& iniPath : targets)
    {
        try
        {
            std::filesystem::create_directories(iniPath.parent_path());
            std::ofstream iniFile(iniPath, std::ios::out | std::ios::trunc);
            if (iniFile.is_open())
            {
                iniFile << content;
                iniFile.close();
            }
        }
        catch (const std::exception& ex)
        {
            LOG_DEBUG("AmpereMfgLoader: Could not write companion INI {}: {}",
                      wstring_to_string(iniPath.wstring()), ex.what());
        }
    }
}

void TrySetup()
{
    std::lock_guard lock(s_mutex);
    if (s_setupAttempted)
        return;
    s_setupAttempted = true;

    auto* cfg = Config::Instance();
    if (!cfg->FGDLSSGAmpereMfgUnlock.value_for_config_or(false))
        return;

    s_status.Enabled = true;

    // GPU guard: verify Nvidia Turing or Ampere architecture
    const auto& gpu = IdentifyGpu::getPrimaryGpu();
    if (gpu.vendorId != VendorId::Nvidia)
    {
        s_status.ErrorMessage = "SM86/SM75 MFG requires an NVIDIA GPU.";
        LOG_ERROR("AmpereMfgLoader: {}", s_status.ErrorMessage);
        return;
    }

    const uint32_t archId = static_cast<uint32_t>(gpu.nvidiaArchInfo.architecture_id);
    const bool isAmpere = IsAmpereArch(archId) || (gpu.name.find("RTX 30") != std::string::npos);
    const bool isTuring = IsTuringArch(archId) || (gpu.name.find("RTX 20") != std::string::npos || gpu.name.find("GTX 16") != std::string::npos);

    if (!isAmpere && !isTuring)
    {
        s_status.ErrorMessage = std::format(
            "SM86/SM75 MFG requires an RTX 20 series (Turing) or RTX 30 series (Ampere) GPU. Detected arch 0x{:x} ({}).",
            archId, gpu.name);
        LOG_ERROR("AmpereMfgLoader: {}", s_status.ErrorMessage);
        return;
    }

    // If Ada MFG unlock was set, disable it cleanly for RTX 30/20 to prevent conflict
    if (MfgUnlockPolicy::IsAdaMfgEnabled(
            cfg->FGDLSSGAdaMfgUnlock.value_or_default(),
            cfg->FGDLSSGUnlockAdaMFG.value_or_default(),
            cfg->FGDLSSGAdaMfgOptIn.value_or_default()))
    {
        LOG_INFO("AmpereMfgLoader: Turing/Ampere GPU detected ({}), prioritizing SM86/SM75 MFG unlock", gpu.name);
        cfg->FGDLSSGAdaMfgUnlock.set_volatile_value(false);
        cfg->FGDLSSGAdaMfgOptIn.set_volatile_value(false);
        cfg->FGDLSSGUnlockAdaMFG.set_volatile_value(false);
        State::Instance().activeUnlockAdaMFG = false;
    }

    // Locate dlssg_sm86.dll
    auto basePath = Util::DllPath().parent_path();
    auto dllPath = std::filesystem::path(cfg->MainDllPath.value_or(basePath.wstring())) /
                   L"dlssg_sm86" / L"dlssg_sm86.dll";
    std::error_code fileError;
    if (!std::filesystem::exists(dllPath, fileError))
        dllPath = basePath / L"OptiScaler" / L"dlssg_sm86" / L"dlssg_sm86.dll";
    if (!std::filesystem::exists(dllPath, fileError))
    {
        dllPath = basePath / L"dlssg_sm86" / L"dlssg_sm86.dll";
    }
    bool dllFound = std::filesystem::exists(dllPath, fileError);
    if (!dllFound)
    {
        // Fallback: check directly beside OptiScaler DLL
        auto fallbackPath = basePath / L"dlssg_sm86.dll";
        if (std::filesystem::exists(fallbackPath, fileError))
        {
            dllPath = fallbackPath;
            dllFound = true;
        }
    }

    // The native sidecar is opt-in and hash-pinned. It is loaded exactly as
    // shipped, so a missing or unknown binary falls back to the proven 0.2.x path.
    if (cfg->FGDLSSGAmpereNative6XRuntime.value_or_default())
    {
        s_status.Native6XRequested = true;
        std::vector<std::filesystem::path> dirs;
        if (dllFound)
            dirs.push_back(dllPath.parent_path());
        dirs.push_back(std::filesystem::path(cfg->MainDllPath.value_or(basePath.wstring())) / L"dlssg_sm86");
        dirs.push_back(basePath / L"OptiScaler" / L"dlssg_sm86");
        dirs.push_back(basePath / L"dlssg_sm86");

        std::string detail;
        if (auto runtime = FindNativeRuntime(dirs, detail); runtime.has_value())
        {
            s_nativeRuntime = std::move(runtime);
            s_status.Native6XRuntimeFound = true;
            s_status.Native6XActive = true;
            s_status.Native6XMaxFrames = s_nativeRuntime->supports6x ? 5 : 3;
            s_status.Native6XDetail = std::format("sdli1995 {} native, {}", s_nativeRuntime->label,
                                                  s_nativeRuntime->supports6x ? "6X" : "4X ceiling");
            LOG_INFO("AmpereMfgLoader: {} (used as-is, no patching)", s_status.Native6XDetail);
        }
        else
        {
            s_status.Native6XDetail = detail;
            LOG_WARN("AmpereMfgLoader: native 6X requested but {}; keeping the 0.2.x path", detail);
        }
    }

    if (!dllFound && !s_nativeRuntime.has_value())
    {
        s_status.DllFound = false;
        s_status.ErrorMessage = "dlssg_sm86.dll not found in OptiScaler/dlssg_sm86/ or dlssg_sm86/ subfolders.";
        LOG_ERROR("AmpereMfgLoader: {}", s_status.ErrorMessage);
        return;
    }

    // The SM75/SM86 sidecar is a native Windows/DX12 provider. Loading it on a Vulkan
    // process can terminate the game before the provider reports a capability (Endfield
    // on an RTX 3080 Ti stopped in GenerateIniContent and crashed in u8_channel.dll).
    // Keep the user's setting intact, but suppress the provider for this session and let
    // the native Vulkan path expose its safe 1X limit.
    const auto& state = State::Instance();
    if (state.api == API::Vulkan || state.swapchainApi == API::Vulkan)
    {
        s_status.ApiSuppressed = true;
        s_status.ErrorMessage = "SM75/SM86 MFG sidecar is disabled on Vulkan; using native 1X frame generation.";
        LOG_WARN("AmpereMfgLoader: {}", s_status.ErrorMessage);
        return;
    }
    s_status.DllFound = true;

    // Generate and write companion dlssg_sm86.ini in all locations where dlssg_sm86.dll looks
    WriteIniFiles();
    s_status.IniWritten = true;

    const auto loadPath = s_nativeRuntime.has_value() ? s_nativeRuntime->path : dllPath;

    // Load the selected provider.
    NtdllProxy::Init();
    LOG_INFO("AmpereMfgLoader: Loading {}", wstring_to_string(loadPath.wstring()));
    HMODULE hMod = NtdllProxy::LoadLibraryExW_Ldr(loadPath.c_str(), NULL, 0);
    if (!hMod)
        hMod = LoadLibraryW(loadPath.c_str());

    if (!hMod)
    {
        DWORD err = GetLastError();
        s_status.DllLoaded = false;
        const auto fileName = wstring_to_string(loadPath.filename().wstring());
        s_status.ErrorMessage = "Failed to load " + fileName + " (error code " + std::to_string(err) + ").";
        LOG_ERROR("AmpereMfgLoader: Failed to load {}, error: {}", fileName, err);
        return;
    }

    s_status.DllLoaded = true;
    s_status.ErrorMessage.clear();
    LOG_INFO("AmpereMfgLoader: MFG provider loaded successfully from {}", wstring_to_string(loadPath.wstring()));
}

} // namespace AmpereMfgLoader
