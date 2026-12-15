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
#include <atomic>
#include <cctype>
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
std::atomic<bool> s_setupAttempted = false;
std::recursive_mutex s_mutex;

// sdli1995 0.4.x loaders (the release's version.dll, deployed as dlssg_sm86.dll). Builds that are
// not listed here are accepted when DLSS5Manager recorded their hash in dlssg_sm86.manifest.
struct LoaderSource
{
    std::string_view sha256;
    std::string_view version;
};

constexpr LoaderSource kLoaderSources[] = {
    { "898190fe1521027cd6b3a2a881a2558a993be7dbf9c94ec90c6128e36f634a56", "0.4.3-bugfix2" },
    { "8363e97250f1f4345cbf3e75344a5508262c9bbafea5ad7a7f0e2ed97742369a", "0.4.2" },
};

std::atomic<int> s_maxGeneratedFrames = 1;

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

std::string ReadTextFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    std::ostringstream content;
    content << file.rdbuf();
    return content.str();
}

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return text;
}

bool EqualsNoCase(std::string_view a, std::string_view b)
{
    return std::ranges::equal(a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

// Byte range of the value of section/key inside an INI, so one value can be replaced in place.
// An empty section matches keys placed before the first section header.
std::optional<std::pair<size_t, size_t>> FindIniValue(std::string_view text, std::string_view section,
                                                      std::string_view key)
{
    size_t position = text.starts_with("\xEF\xBB\xBF") ? 3 : 0;
    std::string_view current;

    while (position < text.size())
    {
        const size_t end = std::min(text.find('\n', position), text.size());
        const auto line = Trim(text.substr(position, end - position));

        if (!line.empty() && line.front() == '[' && line.back() == ']')
        {
            current = Trim(line.substr(1, line.size() - 2));
        }
        else if (!line.empty() && line.front() != ';' && line.front() != '#' && EqualsNoCase(current, section))
        {
            const size_t equals = line.find('=');
            if (equals != std::string_view::npos && EqualsNoCase(Trim(line.substr(0, equals)), key))
            {
                const auto value = Trim(line.substr(equals + 1));
                const size_t start = value.empty() ? static_cast<size_t>(line.data() - text.data()) + equals + 1
                                                   : static_cast<size_t>(value.data() - text.data());
                return std::pair { start, value.size() };
            }
        }
        position = end + 1;
    }
    return std::nullopt;
}

std::string ReadIniValue(const std::string& text, std::string_view section, std::string_view key)
{
    const auto range = FindIniValue(text, section, key);
    return range.has_value() ? text.substr(range->first, range->second) : std::string {};
}

// 0.4.x keeps its parts in a dlssg_sm86 folder beside the loader.
bool HasLayeredParts(const std::filesystem::path& loaderDirectory)
{
    std::error_code error;
    return std::filesystem::exists(loaderDirectory / L"dlssg_sm86" / L"backend" / L"sm86_backend.dll", error);
}

std::vector<std::filesystem::path> SidecarDirectories()
{
    const auto basePath = Util::DllPath().parent_path();
    return { std::filesystem::path(Config::Instance()->MainDllPath.value_or(basePath.wstring())) / L"dlssg_sm86",
             basePath / L"OptiScaler" / L"dlssg_sm86", basePath / L"dlssg_sm86" };
}

// Cheap enough for the menu: no hashing.
std::optional<std::filesystem::path> FindLoader()
{
    std::error_code error;
    for (const auto& dir : SidecarDirectories())
    {
        const auto loader = dir / L"dlssg_sm86.dll";
        if (HasLayeredParts(dir) && std::filesystem::exists(loader, error))
            return loader;
    }
    return std::nullopt;
}

// A 0.2.x/0.3.x sidecar left over from an earlier release.
bool HasUnsupportedLoader()
{
    std::error_code error;
    return std::ranges::any_of(SidecarDirectories(), [&](const auto& dir)
                               { return std::filesystem::exists(dir / L"dlssg_sm86.dll", error); });
}

std::string LoaderVersion(const std::filesystem::path& loader)
{
    const auto hash = Sha256File(loader);
    if (hash.empty())
        return {};

    for (const auto& source : kLoaderSources)
        if (hash == source.sha256)
            return std::string(source.version);

    const auto manifest = ReadTextFile(loader.parent_path() / L"dlssg_sm86.manifest");
    if (EqualsNoCase(ReadIniValue(manifest, "", "sha256"), hash))
        return ReadIniValue(manifest, "", "version");
    return {};
}

} // namespace

int MaxGeneratedFrames() { return s_maxGeneratedFrames.load(std::memory_order_acquire); }

std::optional<Install> FindInstall()
{
    const auto loader = FindLoader();
    if (!loader.has_value())
        return std::nullopt;

    // The loader cannot change while the game runs, hashing it once is enough.
    static std::mutex versionMutex;
    static std::filesystem::path versionPath;
    static std::string version;

    Install install;
    {
        std::lock_guard lock(versionMutex);
        if (versionPath != *loader)
        {
            version = LoaderVersion(*loader);
            versionPath = *loader;
        }
        install.Version = version;
    }

    install.Loader = *loader;
    install.Ini = loader->parent_path() / L"dlssg_sm86.ini";
    install.Runtime = loader->parent_path() / L"dlssg_sm86" / L"runtime" / L"nvngx_dlssg.dll";

    const auto ini = ReadTextFile(install.Ini);
    install.XeSSEngine = EqualsNoCase(ReadIniValue(ini, "FrameGeneration", "Engine"), "XeSS");
    const auto frames = ReadIniValue(ini, "FrameGeneration", "MaxGeneratedFrames");
    if (frames.size() == 1 && frames[0] >= '1' && frames[0] <= '5')
        install.MaxGeneratedFrames = frames[0] - '0';
    if (install.XeSSEngine)
        install.MaxGeneratedFrames = std::min(install.MaxGeneratedFrames, 3);
    return install;
}

bool SetMaxGeneratedFrames(int frames)
{
    const auto loader = FindLoader();
    if (!loader.has_value() || frames < 1 || frames > 5)
        return false;

    const auto ini = loader->parent_path() / L"dlssg_sm86.ini";
    auto text = ReadTextFile(ini);
    const auto range = FindIniValue(text, "FrameGeneration", "MaxGeneratedFrames");
    if (!range.has_value())
    {
        LOG_WARN("AmpereMfgLoader: MaxGeneratedFrames not found in the 0.4.x INI, file left unchanged");
        return false;
    }
    text.replace(range->first, range->second, std::to_string(frames));

    // Written beside the original and swapped in, an interrupted write cannot lose the user's settings.
    auto temporary = ini;
    temporary += L".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        file.close();
        if (!file)
        {
            LOG_ERROR("AmpereMfgLoader: could not write the 0.4.x INI");
            DeleteFileW(temporary.c_str());
            return false;
        }
    }
    if (!MoveFileExW(temporary.c_str(), ini.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        LOG_ERROR("AmpereMfgLoader: could not replace the 0.4.x INI, error {}", GetLastError());
        DeleteFileW(temporary.c_str());
        return false;
    }
    LOG_INFO("AmpereMfgLoader: 0.4.x MaxGeneratedFrames set to {}", frames);
    return true;
}

Status LastStatus()
{
    std::lock_guard lock(s_mutex);
    return s_status;
}

bool WantsStreamlineInit()
{
    return !s_setupAttempted.load(std::memory_order_acquire) &&
           Config::Instance()->FGDLSSGAmpereMfgUnlock.value_for_config_or(false);
}

void TrySetup(bool vulkan)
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

    // Loading the provider in a Vulkan process can terminate the game before it reports a
    // capability (Endfield on an RTX 3080 Ti). Keep the setting, skip it for this session.
    const auto& state = State::Instance();
    if (vulkan || state.api == API::Vulkan || state.swapchainApi == API::Vulkan)
    {
        s_status.ApiSuppressed = true;
        s_status.ErrorMessage = "SM86 / SM75 MFG is disabled on Vulkan; using native 1X frame generation.";
        LOG_WARN("AmpereMfgLoader: {}", s_status.ErrorMessage);
        return;
    }

    const auto install = FindInstall();
    std::error_code error;
    if (!install.has_value())
        s_status.ErrorMessage = HasUnsupportedLoader()
                                    ? "This SM86 version is no longer supported. Deploy 0.4.x with DLSS5Manager."
                                    : "SM86 0.4.x was not found in OptiScaler/dlssg_sm86. Deploy it with DLSS5Manager.";
    else if (install->Version.empty())
        s_status.ErrorMessage = "This SM86 0.4.x build is not verified. Deploy it with DLSS5Manager.";
    else if (!std::filesystem::exists(install->Runtime, error))
        s_status.ErrorMessage = "SM86 0.4.x is incomplete: dlssg_sm86/runtime/nvngx_dlssg.dll is missing.";
    else if (!std::filesystem::exists(install->Ini, error))
        s_status.ErrorMessage = "SM86 0.4.x is incomplete: dlssg_sm86.ini is missing.";
    if (!s_status.ErrorMessage.empty())
    {
        LOG_ERROR("AmpereMfgLoader: {}", s_status.ErrorMessage);
        return;
    }
    s_status.Version = install->Version;

    NtdllProxy::Init();
    LOG_INFO("AmpereMfgLoader: Loading {}", wstring_to_string(install->Loader.wstring()));
    HMODULE hMod = NtdllProxy::LoadLibraryExW_Ldr(install->Loader.c_str(), NULL, 0);
    if (!hMod)
        hMod = LoadLibraryW(install->Loader.c_str());

    if (!hMod)
    {
        const DWORD err = GetLastError();
        s_status.ErrorMessage = std::format("Failed to load dlssg_sm86.dll (error code {}).", err);
        LOG_ERROR("AmpereMfgLoader: {}", s_status.ErrorMessage);
        return;
    }

    s_status.DllLoaded = true;
    s_status.MaxGeneratedFrames = install->MaxGeneratedFrames;
    s_maxGeneratedFrames.store(install->MaxGeneratedFrames, std::memory_order_release);
    LOG_INFO("AmpereMfgLoader: SM86 {} is in charge of nvngx_dlssg.dll, up to {}X", install->Version,
             install->MaxGeneratedFrames + 1);
}

} // namespace AmpereMfgLoader
