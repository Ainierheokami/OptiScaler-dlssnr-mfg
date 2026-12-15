# 外部运行库与构建依赖

Core、DLSS-NR 转发器和 DLSS5Manager 均可从本仓库源码构建。普通 Release 构建使用仓库中已有的着色器头文件，不要求先安装 Streamline、DLSS 或 SM86 运行库。需要某项功能时再按下表获取相应文件。下载时请核对发布方、体系结构和许可，保留游戏原有文件的备份。

## 游戏运行库

下表的游戏路径以包含游戏主程序和 OptiScaler 代理 DLL 的目录为起点。若自行设置了插件搜索路径，应以实际配置为准。

| 组件 | 获取来源 | 用法 |
| --- | --- | --- |
| NVIDIA Streamline | [SDK 2.14.16](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16) · [Windows x64 ZIP](https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip) · [全部版本](https://github.com/NVIDIA-RTX/Streamline/releases) | 选择同一版本的 `bin/x64/sl.*.dll`，放到 `OptiScaler/streamline/`。开发时可将这些文件放入本地 `external/streamline_bin/`，Release 构建会复制到本机输出目录。 |
| NVIDIA DLSS、RR、FG | [官方 Windows x64 发行文件](https://github.com/NVIDIA/DLSS/tree/main/lib/Windows_x86_64/rel) · [各版本 SDK](https://github.com/NVIDIA/DLSS/releases) | 按需从 `rel` 获取 `nvngx_dlss.dll`、`nvngx_dlssd.dll`、`nvngx_dlssg.dll`。本机构建输入为 `external/dlss/`，游戏目录用 `OptiScaler/`，FG 插件也会从 `OptiScaler/streamline/` 查找。 |
| NVIDIA DLSS-NR | [NVIDIA 驱动](https://www.nvidia.com/Download/index.aspx) | 在 DLSS5Manager 的运行库管理中扫描本机驱动或手动导入兼容的 `nvngx_dlssnr.dll`。部分驱动没有此文件。请勿将 RR 文件改名代用。 |
| RTX 20/30 可选 SM86 运行库 | [sdli1995 上游发布页](https://github.com/sdli1995/dlssg_for_sm86/releases) | 仅支持 0.4.x（0.4.2、0.4.3-bugfix2）。把包内 `version.dll` 改名为 `dlssg_sm86.dll`，与 `dlssg_sm86.ini` 和 `dlssg_sm86/` 文件夹一起放到 `OptiScaler/dlssg_sm86/`，或直接用 DLSS5Manager 部署。哈希见 [AmpereMfgLoader.cpp](../OptiScaler/framegen/dlssg/AmpereMfgLoader.cpp)，其他版本需要管理器写入的 `dlssg_sm86.manifest`。 |
| AMD FidelityFX、Intel XeSS | [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/releases) · [XeSS SDK](https://github.com/intel/xess/releases) | 优先使用与工程子模块一致的版本。运行库来自上游 SDK，按实际启用的功能放到 `OptiScaler/`。 |

Streamline 2.14.16 的参考组件为 `sl.common.dll`、`sl.deepdvc.dll`、`sl.dlss_g.dll`、`sl.interposer.dll`、`sl.pcl.dll`、`sl.reflex.dll`。
也可使用仓库中的 [Streamlined_fetcher_windows.bat](../Streamlined_fetcher_windows.bat) 获取官方最新 x64 SDK。脚本写入本机 `external-packages/steam/streamline/`，不会部署到游戏。最新版可能与上表版本不同。

DLSS5Manager 1.2.0 起可在“其他运行库”中下载、校验和部署上表除 DLSS-NR 外的常用版本，来源地址和 SHA-256 见 [RuntimeCatalog.json](../DLSS5Manager/RuntimeCatalog.json)。SM86 0.4.x 有两种用法：由 Core 从 `OptiScaler/dlssg_sm86/` 加载，或使用自带 `version.dll` 的独立代理，后者不能与 Core 装在同一个游戏里。[MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker) 作为 Core 插件部署到 `OptiScaler/plugins/`。详见[管理器说明](../DLSS5Manager/README.md#外部运行库)。

SM86 0.4.x 包内的 `nvngx_dlssg.dll` 与 DLSS SDK 310.9.16 中的同名文件版本号相同、均带有效的 NVIDIA 签名，但内容不同，是两次不同的构建。请勿互换。

## 从源码构建

在仓库根目录用 PowerShell 运行以下命令。Core 需要 Visual Studio 的 C++ 桌面开发工具和 Windows SDK。管理器使用 .NET 8 目标框架、Node.js 和 npm。

```powershell
git submodule update --init
.\package_release.ps1 -PackageSet Core -IncludeConfig -IncludeCoreModules -Force
.\DLSS5Manager\Build-DLSS5Manager.ps1 -Configuration Release -OutputRoot release
```

两个打包脚本可分别执行。Core 包保留本项目的 `OptiScaler.dll` 和 `nvngx.dll_dlssnr.dll` 转发器。`-IncludeCoreModules` 加入带许可的 DirectX Agility 组件和 SM86 来源说明，SM86 运行库需另行提供。旧的 `-SteamPackagePath` 参数仅用于单独整理本地附件，第三方文件不进入两种标准安装包。

## 编译工具和链接库

- 重编着色器时，从 [Microsoft DirectX Shader Compiler](https://github.com/microsoft/DirectXShaderCompiler/releases) 获取同一 x64 版本的 `dxc.exe`、`dxcompiler.dll`、`dxil.dll` 和按需使用的 `dxv.exe`，从 [Windows SDK](https://developer.microsoft.com/windows/downloads/windows-sdk/) 获取 `fxc.exe`，放在本地 `OptiScaler/shaders/shader_tools/`。转换脚本使用 Python 3。
- [子模块清单](../.gitmodules) 记录 SDK 和头文件来源，具体提交由 Git 固定。SDK 和运行库的许可可查阅 [DLSS](https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt)、[Streamline](https://github.com/NVIDIA-RTX/Streamline/blob/main/license.txt)及各下载包内的声明。
- 工程保留 [OptiScaler 上游](https://github.com/optiscaler/OptiScaler) 的链接库，涉及 [FreeType](https://gitlab.freedesktop.org/freetype/freetype)、[Detours](https://github.com/microsoft/Detours)、[Vulkan Loader](https://github.com/KhronosGroup/Vulkan-Loader)、[FSR 2](https://github.com/GPUOpen-Effects/FidelityFX-FSR2)、[FidelityFX](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) 和 [D3DX](https://www.nuget.org/packages/Microsoft.DXSDK.D3DX)。这些链接库可能包含上游适配，原厂最新版本不保证可直接替换。
- 工程保留 [Microsoft DirectX Agility SDK](https://www.nuget.org/packages/Microsoft.Direct3D.D3D12) 的 `D3D12Core.dll` 和[随附许可](../external/directx_agility_sdk/LICENSE.txt)。其余外部二进制文件仍需遵循各自提供方的许可。
