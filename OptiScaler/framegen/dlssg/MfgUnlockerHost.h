#pragma once

#include <Windows.h>

#include <filesystem>
#include <optional>
#include <string>

// 可选的第三方方案：以 ASI 插件方式加载 dashdogy/MFG-Unlocker。
// OptiScaler 只查找并加载用户自备的文件，不随包分发。
namespace MfgUnlockerHost
{
struct Status
{
    bool Loaded = false;
    std::string Version;
};

// 启动时确定一次方案，必须早于任何内置解锁的初始化。
// [DLSSG] MfgUnlocker：true 选用，false 不加载，auto 跟随 LoadAsiPlugins。
void ResolveSelection();

// 当前设置所要求的方案，重启游戏前可能与 Selected() 不同。
bool Requested();
bool Installed();

// 无锁，可在加载器锁内调用。
bool Selected();

bool IsPluginFile(const std::filesystem::path& path);
std::optional<std::filesystem::path> FindPlugin();
void NoteLoaded(const std::filesystem::path& path);

Status LastStatus();
} // namespace MfgUnlockerHost
