#include "pch.h"
#include "MfgUnlockerHost.h"

#include <Config.h>
#include <Util.h>

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <mutex>

namespace MfgUnlockerHost
{
namespace
{
std::atomic<bool> s_selected = false;
std::mutex s_mutex;
Status s_status;

std::filesystem::path PluginDirectory()
{
    return std::filesystem::path(Config::Instance()->PluginPath.value_or(L"plugins"));
}
} // namespace

bool IsPluginFile(const std::filesystem::path& path)
{
    std::wstring name = path.filename().wstring();
    std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return std::towlower(c); });
    return name.starts_with(L"mfgunlocker") && name.ends_with(L".asi");
}

std::optional<std::filesystem::path> FindPlugin()
{
    std::error_code error;
    for (std::filesystem::directory_iterator it(PluginDirectory(), error), end; !error && it != end;
         it.increment(error))
    {
        std::error_code fileError;
        if (it->is_regular_file(fileError) && IsPluginFile(it->path()))
            return it->path();
    }
    return std::nullopt;
}

bool Installed()
{
    // 菜单每帧都会询问，目录最多每两秒检查一次。
    static std::atomic<uint64_t> checkedAt = 0;
    static std::atomic<bool> installed = false;
    const uint64_t now = GetTickCount64();
    if (checkedAt == 0 || now - checkedAt > 2000)
    {
        installed = FindPlugin().has_value();
        checkedAt = now;
    }
    return installed;
}

bool Requested()
{
    auto* cfg = Config::Instance();
    return cfg->FGDLSSGMfgUnlocker.has_value() ? cfg->FGDLSSGMfgUnlocker.value()
                                               : (cfg->LoadAsiPlugins.value_or_default() && Installed());
}

void ResolveSelection()
{
    auto* cfg = Config::Instance();
    const bool requested = Requested();
    const bool installed = Installed();
    const bool sidecar = cfg->FGDLSSGAmpereMfgUnlock.value_for_config_or(false);

    // 文件缺失时不能连内置解锁一起停用；两套方案也不能同时修改同一个组件，
    // 因此已明确启用的 SM86 / SM75 优先。
    const bool selected = requested && installed && !sidecar;
    s_selected.store(selected, std::memory_order_release);

    if (requested && !installed)
        LOG_WARN("MFG-Unlocker was requested but MFGUnlocker.asi is not in the plugins folder");
    else if (requested && sidecar)
        LOG_WARN("MFG-Unlocker is not loaded because AmpereMfgUnlock is enabled, only one MFG provider can run");

    if (selected)
    {
        // 只在本次运行生效，不改动已保存的设置。
        cfg->FGDLSSGAdaMfgUnlock.set_volatile_value(false);
        cfg->FGDLSSGAdaMfgOptIn.set_volatile_value(false);
        cfg->FGDLSSGUnlockAdaMFG.set_volatile_value(false);
        LOG_INFO("MFG provider: MFG-Unlocker, the built-in unlock is off for this session");
    }
}

bool Selected() { return s_selected.load(std::memory_order_acquire); }

void NoteLoaded(const std::filesystem::path& path)
{
    version_t file {};
    version_t product {};
    std::string version;
    if (Util::GetFileVersion(path.wstring(), &file, &product))
        version = std::format("{}.{}.{}", product.major, product.minor, product.patch);

    std::lock_guard lock(s_mutex);
    s_status.Loaded = true;
    s_status.Version = version;
}

Status LastStatus()
{
    std::lock_guard lock(s_mutex);
    return s_status;
}
} // namespace MfgUnlockerHost
