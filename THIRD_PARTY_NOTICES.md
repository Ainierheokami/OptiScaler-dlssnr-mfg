# Third-party notices

## dlssg_sm86 runtime (RTX 20/30 MFG)

本项目提供 [SM86 加载器源码](https://github.com/Ainierheokami/OptiScaler-dlssnr-mfg/tree/main/OptiScaler/framegen/dlssg)和配置。
可选的 `dlssg_sm86.dll`、模型与内核资源需要另行获取。历史版本的来源记录见
`OptiScaler/dlssg_sm86/THIRD_PARTY_NOTICES.txt`。该记录仅用于归属说明。
有关外部依赖和授权，请查阅[来源清单](https://github.com/Ainierheokami/OptiScaler-dlssnr-mfg/blob/main/docs/EXTERNAL-STEAM-PACKAGE.md)。

The runtime embeds model and kernel assets extracted from NVIDIA's
`nvngx_dlssg.dll` (reference: version 310.1.0.0). Those NVIDIA assets are
separate third-party material from this user's local installation; they are
not relicensed by this project or by the GPL.

## DLSS-NR integration

The DLSS-NR module and forwarder were integrated from
[Dagherbou/OptiScaler_DLSSNR](https://github.com/Dagherbou/OptiScaler_DLSSNR).
Its model, `nvngx_dlssnr.dll`, is supplied by the user from a compatible NVIDIA
driver package and is not redistributed here. The colour-composition
attribution and license text are included in
`Licenses/RenoDX_ATTRIBUTION.txt` and the DLSS-NR module documentation.

## MFGAdaUnlock-RenoDx

The NVIDIA Ada multi-frame-generation compatibility implementation includes
work derived from [MFGAdaUnlock-RenoDx](https://github.com/mavismmg/MFGAdaUnlock-RenoDx),
copyright (c) 2026 ImDreamt, under the MIT License.

MIT License

Copyright (c) 2026 ImDreamt

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## FFX 版本选择与 DirectX、Vulkan、Streamline、AMD 兼容修复

FFX 版本选择逻辑与回归测试改编自 [OptiScaler-F5 #485](https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass/pull/485)
（kedaitinh12、janblade 等贡献者，GPL-3.0）。GPU 计时、XeFG 交换链释放顺序、Streamline 同名模块处理、
Vulkan 交换链线程状态和 AMD 着色器扩展对象释放
移植自 [OptiScaler](https://github.com/optiscaler/OptiScaler)（GPL-3.0）。各项提交及本地适配见 [README.md](README.md) 的移植台账。

## OptiScaler plugin API

`OptiScaler/plugins/PluginApi.cpp` and `PluginApi.h` are ported from
[OptiScaler](https://github.com/optiscaler/OptiScaler) source snapshot `4b87faaa` under
the GNU GPL v3.0, the license of this repository. The public header
`plugin_sdk/optiscaler_plugin.h` comes from the same commit and is licensed
under the MIT License, see `plugin_sdk/LICENSE`.

## MFG-Unlocker (optional, not bundled)

OptiScaler can load the user's own copy of
[MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker), copyright (c) 2026
Michael Robles, MIT License. No code or binary of that project is included in
this repository or its packages; DLSS5Manager only records its download
address, size and SHA-256.
