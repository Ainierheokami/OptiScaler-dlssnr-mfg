# DLSS 5 Manager

这是一个 Windows x64 桌面管理器，用来集中维护多个游戏的 OptiScaler / DLSS 5 Neural Rendering 安装。界面使用 Element Plus 构建，并通过 Microsoft Edge WebView2 在桌面窗口中运行。

## 功能

- 添加多个游戏主程序，记录每个游戏的安装目录和代理 DLL。
- 选择本地 OptiScaler ZIP 或已解压目录。
- 从配置的 GitHub Release API 下载最新 ZIP，并自动检查包内的 `OptiScaler.dll`。
- 单个安装/更新和批量更新。
- 更新前把将要覆盖的 DLL、运行库和脚本备份到 `%LOCALAPPDATA%\DLSS5Manager\backups`。
- 更新时保留游戏已有的 `OptiScaler.ini`，避免覆盖每个游戏的独立配置。
- 使用“恢复 / 卸载”回滚最近一次由管理器执行的安装。

## 使用方式

1. 运行 `Install-DLSS5Manager.bat`，或直接执行 `Install-DLSS5Manager.ps1`。
2. 启动后点击“添加游戏”，选择游戏实际加载的 `.exe` 所在目录中的主程序。
3. 点击“选择更新包”选择 OptiScaler ZIP/目录；如 Release 已发布，也可点击“下载最新”。
4. 选中一个游戏后点击“安装 / 更新”，或者使用“更新全部”。
5. 如果游戏使用 Vulkan、Microsoft Store 或与其他 Loader 冲突，可在安装前通过“设置代理”切换 `dxgi.dll`、`winmm.dll`、`version.dll` 等代理名。

管理器不会自动覆盖已有的 `OptiScaler.ini`。它也不会删除没有被本次安装触碰的游戏文件。

## 包来源

默认更新源是：

`https://api.github.com/repos/Ainierheokami/OptiScaler-dlssnr-mfg/releases/latest`

如果 Release 没有 ZIP 资源，请使用本地 ZIP/目录。默认 Release 版本以当前集成版本为准，后续会随管理器包更新。

## 构建

构建界面需要 Node.js/npm。首次构建会在 `DLSS5Manager\WebUi` 下安装前端依赖，之后由构建脚本自动生成 Element Plus 静态资源；发布包会把这些资源放到管理器旁边的 `web` 目录。运行管理器的电脑需要可用的 Microsoft Edge WebView2 Runtime。

在仓库根目录执行：

```powershell
.\DLSS5Manager\Build-DLSS5Manager.ps1
```

生成的轻量安装包在 `artifacts\DLSS5Manager-heokami-XXX.zip`。如果需要把当前仓库的完整 OptiScaler 包一并放入离线安装包：

```powershell
.\DLSS5Manager\Build-DLSS5Manager.ps1 -IncludeOfflinePackage
```

离线包会明显变大，因为它包含 DLSS、Streamline 和 FidelityFX 运行库。建议普通分发使用轻量包，让管理器按需下载或选择本地包。
