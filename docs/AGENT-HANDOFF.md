# Agent 交接

更新时间 `2026-12-23T18:29:13+08:00`（Asia/Shanghai）

## 当前状态

- 主仓库 `OptiScaler-dlssnr-mfg`，分支 `main`。交接前领先 `origin/main` 5 个提交，工作区干净，尚未推送。
- Core 版本为 `heokami-054`。四项修复和台账已提交，来源见 [README](../README.md) 与 [第三方声明](../THIRD_PARTY_NOTICES.md)。
- 只读上游对照仓位于 `../upstream/`，后续移植在主仓库完成。

## 本次提交

| 提交 | 内容与主要文件 |
| --- | --- |
| `e9f0e309b` | FFX 菜单版本校验，`OptiScaler/menu/FfxVersionCombo.h`、`OptiScaler/menu/menu_common.cpp`、`tests/ffx_version_combo_smoke.cpp`、`OptiScaler/OptiScaler.vcxproj`、`OptiScaler/OptiScaler.vcxproj.filters` |
| `4a7767871` | GPU 计时接口修复，`OptiScaler/upscalers/IFeature.cpp`、`OptiScaler/upscalers/IFeature.h`、`OptiScaler/upscalers/IFeature_Dx11.h`、`OptiScaler/hooks/FG_Hooks.cpp`、`OptiScaler/wrapped/wrapped_swapchain.cpp` |
| `ddcf22a03` | XeFG 交换链释放顺序，`OptiScaler/with_dx12/dx11_with_dx12_sc.cpp` |
| `7bb5decab` | Streamline 同名模块加载，`OptiScaler/hooks/LibraryLoad_Hooks.cpp`、`OptiScaler/Util.cpp` |
| `140eb59d6` | 台账与许可来源，`README.md`、`THIRD_PARTY_NOTICES.md` |

## 验证与待办

- Release x64 Core 和 DLSS-NR 转发器编译、Core 打包及 ZIP 完整性检查通过。9 项 C++ 回归测试、计时/释放顺序/同名 DLL 专项测试及菜单脚本检查通过。构建有一处原有类型转换警告。
- 测试包位于 `release/local-140eb59d6/OptiScaler-core-heokami-054.zip`。实际游戏尚未验证，优先检查 FFX 菜单、D3D11 桥接 XeFG 退出和 Streamline 同名加载。
- 后续可评估官方 Vulkan 交换链线程状态修复 `badcda70`、AMD FSR 4 驱动对象泄漏修复 `8e62fa9d`。先核对本地实现和依赖，按项提交并补台账。
