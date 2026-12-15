# DLSS 5 Manager

本管理器源码按 [GNU GPL v3.0](https://github.com/Ainierheokami/OptiScaler-dlssnr-mfg/blob/main/LICENSE) 发布。第三方依赖和用户导入的运行库保留各自许可。
请参阅[运行库来源及放置路径](https://github.com/Ainierheokami/OptiScaler-dlssnr-mfg/blob/main/docs/EXTERNAL-STEAM-PACKAGE.md)。

这是一个 Windows x64 桌面管理器，用来集中维护多个游戏的 OptiScaler / DLSS 5 Neural Rendering 安装。界面使用 Element Plus 构建，并通过 Microsoft Edge WebView2 在桌面窗口中运行。

## 功能

- 添加多个游戏主程序，记录每个游戏的安装目录和代理 DLL。
- 选择本地 OptiScaler ZIP 或已解压目录。
- 从配置的 GitHub Release API 下载最新 ZIP，并自动检查包内的 `OptiScaler.dll`。
- 单个安装/更新和批量更新。
- 更新前把将要覆盖的 DLL、运行库和脚本备份到 `%LOCALAPPDATA%\DLSS5Manager\backups`。
- 更新时保留游戏已有的 `OptiScaler.ini`，避免覆盖每个游戏的独立配置。
- 使用“恢复 / 卸载”回滚最近一次由管理器执行的安装。
- 下载、导入、校验并按游戏部署 Streamline、DLSS、XeSS、FidelityFX、SM86 和 MFG-Unlocker 等外部运行库。
- 一键收集日志、配置、系统事件和崩溃转储，生成用于反馈问题的诊断包。

## 运行要求

- Windows 10 / 11 x64。
- .NET 桌面运行时 x64，8.0 或更高版本均可，建议安装 [.NET 10](https://dotnet.microsoft.com/zh-cn/download/dotnet/10.0)。下载页上请选“.NET 桌面运行时”，不是“.NET 运行时”或“ASP.NET Core 运行时”。管理器安装包不自带 .NET。
- Microsoft Edge WebView2 Runtime，Windows 11 和多数 Windows 10 已自带。

## 使用方式

1. 运行 `Install-DLSS5Manager.bat`，或直接执行 `Install-DLSS5Manager.ps1`。
2. 界面按 1 → 2 → 3 排列，高亮的卡片是下一步。在“1 更新包”中点击“选择 ZIP”或“选择目录”；如 Release 已发布，也可点击“下载最新”。
3. 点击左侧“添加”，选择游戏实际加载的 `.exe`。“2 当前游戏”会显示已安装版本、更新包版本、代理 DLL 和上次更新时间。
4. 在“3 操作 → 安装与更新”中安装或更新当前游戏，或者使用“更新全部游戏”。左侧列表会给比更新包旧的游戏标上“可更新”。
5. 如果游戏使用 Vulkan、Microsoft Store 或与其他 Loader 冲突，可在安装前通过“维护 → 修改代理 DLL”切换 `dxgi.dll`、`winmm.dll`、`version.dll` 等代理名。
6. “撤销与移除”中的恢复备份、卸载和移除记录都会先确认；操作日志默认折叠，点击标题展开。

管理器不会自动覆盖已有的 `OptiScaler.ini`。它也不会删除没有被本次安装触碰的游戏文件。

## 外部运行库

“1 Core 核心与运行库”底部的“其他运行库”默认折叠。运行库不随管理器分发，由用户按需从原提供方获取：

- 可选版本来自程序内置的 `RuntimeCatalog.json`，每个文件都登记了来源地址、大小和 SHA-256。哈希一致只说明文件与登记时相同，不代表管理器为其安全性或兼容性担保。
- “下载”默认只访问清单中的 GitHub 地址，每次重定向都会重新核对主机；开启下载加速后会先通过所选镜像取得同一文件，仍按清单核对。“导入”用于已自行下载的原始 ZIP 或 DLL，按内容匹配，与文件名无关。
- 校验通过的文件缓存在 `%LOCALAPPDATA%\DLSS5Manager\runtimes\组\版本`，可多版本并存、重新校验或删除。
- 可以连续点击多个“下载”，或用“批量下载”一次勾选多项。最多同时下载 3 个，其余排队；可单独取消，某个失败不影响其他，下载期间管理器的其他操作照常可用。关闭管理器会中断下载，未完成的需要重新下载。
- “部署”先列出将写入、移除和保留的文件，确认后才写入当前游戏，并使用与 Core 相同的备份，可用“恢复备份”或“卸载”撤销。部署不会改变 Core 版本和代理 DLL 名。
- 游戏正在运行时文件会被占用，部署会失败并回滚，请先退出游戏。

SM86 / SM75 有以下入口，同一个游戏只能用一种：

| 入口 | 版本 | 说明 |
| --- | --- | --- |
| Core 扩展 | 0.4.2、0.4.3-bugfix2 | 由 OptiScaler Core 在 Streamline 初始化前加载，写入 `OptiScaler/dlssg_sm86/`，不占用代理名。需要 heokami-054 或更新的 Core，并自行设置 `AmpereMfgUnlock=true`。会保留用户改过的 INI，更新 Core 时也不会覆盖它。 |
| 独立代理 | 0.4.2、0.4.3-bugfix2 | 自带 `version.dll`，不经过 Core，与 Core 双向互斥。切换版本时会清理新版本不含的旧文件，并保留用户改过的 `dlssg_sm86.ini`。 |

部署 0.4.x 的 Core 扩展时，会同时写入记录版本和 SHA-256 的 `dlssg_sm86.manifest`。Core 凭它识别新版本，更新 SM86 时只需更新清单，不必重新编译 Core。

SM86 0.2.4 / 0.3.x 已不再支持，新版 Core 不会加载它们。已安装的旧版可直接部署 0.4.x 替换，原文件会先备份。

[MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker) 是另一套第三方方案，部署到 `OptiScaler/plugins/MFGUnlocker.asi`，在游戏内菜单的“MFG 解锁方案”中选择后重启生效。它与 SM86 二选一，同时启用时 Core 只加载 SM86。

SM86 的文件由第三方自签名，管理器未验证它与具体游戏的兼容性。`nvngx_dlssnr.dll` 没有公开直链，仍需扫描本机驱动或手动导入。

## 网络设置

点击窗口右上角的齿轮打开，可先“测试连接”再保存。

- **代理**：跟随系统、不使用或自定义，支持 HTTP 和 SOCKS 代理（例如 `http://127.0.0.1:7890`、`socks5://127.0.0.1:1080`），用于检查更新和所有下载。暂不支持需要账号密码的代理。
- **GitHub 下载加速**：默认关闭。镜像均为第三方服务，可能随时失效；文件的大小和 SHA-256 通过校验后才会使用，失败时自动改回 GitHub 直连。没有可核对 SHA-256 的文件不走加速。
- 检查更新始终直接访问 `api.github.com`，因为安装包的 SHA-256 来自这里。无法访问时请设置代理，或改用本地导入。

## 故障诊断

“故障诊断”卡片针对左侧选中的游戏，把以下内容打包成一个 ZIP：OptiScaler 及游戏目录附近的近期日志、`OptiScaler.ini`、
显卡与系统信息、Windows 应用/系统事件、`dxdiag` 报告，以及（勾选时）已有的崩溃转储。

- 诊断包保存在 `%LOCALAPPDATA%\DLSS5Manager\diagnostics`，生成后会在资源管理器中选中，不会写入游戏目录，也不会上传。
- 用户名、电脑名和游戏路径默认脱敏。
- “开启崩溃转储记录”会为该游戏的可执行文件写入当前用户的 WER LocalDumps 注册表项（完整转储，最多保留 5 个），
  这是唯一会改动系统设置的选项，执行前会确认。开启后复现一次崩溃，再收集一次即可带上转储。
- 管理器内置的收集脚本就是 Core 包中的 `Collect-OptiScalerDiagnostics.ps1`（构建时嵌入），两处生成的诊断包结构一致。


## 包来源

默认更新源是：

`https://api.github.com/repos/Ainierheokami/OptiScaler-dlssnr-mfg/releases/latest`

管理器会优先选择名称为 `OptiScaler-core-<version>.zip` 的 Core 包；同一个 Release 中的
`OptiScaler-steam-<version>.*` 是外部运行库伴侣包，不会被管理器误当成更新包。如果 Release
没有 Core ZIP，请使用本地 Core ZIP/目录。

Core 包只包含本项目高频迭代的 DLL、安装脚本、文档和许可证。Steam、NVIDIA DLSS、Streamline
等体积较大的第三方运行库不再由本项目默认提供，也不会被自动并入 Core 包。外部包的来源和
打包方式见 [`docs/EXTERNAL-STEAM-PACKAGE.md`](../docs/EXTERNAL-STEAM-PACKAGE.md)。

## 构建

构建界面需要 Node.js/npm。首次构建会在 `DLSS5Manager\WebUi` 下安装前端依赖，之后由构建脚本自动生成 Element Plus 静态资源；发布包会把这些资源放到管理器旁边的 `web` 目录。运行管理器的电脑需要可用的 Microsoft Edge WebView2 Runtime。

在仓库根目录执行：

```powershell
.\DLSS5Manager\Build-DLSS5Manager.ps1
```

生成的轻量安装包在 `artifacts\DLSS5Manager-heokami-XXX.zip`。如果需要把当前构建的 Core 包
放入离线管理器包，先生成 Core 包：

```powershell
.\package_release.ps1 -Force
.\DLSS5Manager\Build-DLSS5Manager.ps1 -IncludeOfflinePackage
```

默认离线路径是 `release\core\heokami-XXX`。也可以显式指定 Core 目录或 Core ZIP：

```powershell
.\DLSS5Manager\Build-DLSS5Manager.ps1 `
    -IncludeOfflinePackage `
    -OfflinePackagePath '.\release\core\heokami-XXX'
```

离线管理器包只会携带 Core 内容，不会把 Steam/NVIDIA/Streamline 运行库复制进去。普通分发
建议使用轻量管理器包，让管理器按需下载 Core，或选择本地 Core 包；外部 Steam 包继续单独
获取和发布。
