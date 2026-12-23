# Agent 交接

更新时间 `2026-12-24T00:26:28+08:00`（Asia/Shanghai）

## 当前状态

- 主仓库 `OptiScaler-dlssnr-mfg`，分支 `main`。本文件提交后领先 `origin/main` 15 个提交，工作区干净，尚未推送。
- Core 版本为 `heokami-055`（`heokami-054` 已于 2026-12-15 发布）。六项修复和台账已提交，来源见 [README](../README.md) 与 [第三方声明](../THIRD_PARTY_NOTICES.md)。
- 管理器版本为 `1.3.0`（未发布），新增游戏外修改 `OptiScaler.ini`：`DLSS5Manager/ConfigService.cs`、`DLSS5Manager/WebUi/src/ConfigEditor.vue`、`DLSS5Manager/WebUi/src/configCatalog.js`。
- 只读上游对照仓位于 `../upstream/`，后续移植在主仓库完成。

## 本次提交

| 提交 | 内容与主要文件 |
| --- | --- |
| `e9f0e309b` | FFX 菜单版本校验，`OptiScaler/menu/FfxVersionCombo.h`、`OptiScaler/menu/menu_common.cpp`、`tests/ffx_version_combo_smoke.cpp`、`OptiScaler/OptiScaler.vcxproj`、`OptiScaler/OptiScaler.vcxproj.filters` |
| `4a7767871` | GPU 计时接口修复，`OptiScaler/upscalers/IFeature.cpp`、`OptiScaler/upscalers/IFeature.h`、`OptiScaler/upscalers/IFeature_Dx11.h`、`OptiScaler/hooks/FG_Hooks.cpp`、`OptiScaler/wrapped/wrapped_swapchain.cpp` |
| `ddcf22a03` | XeFG 交换链释放顺序，`OptiScaler/with_dx12/dx11_with_dx12_sc.cpp` |
| `7bb5decab` | Streamline 同名模块加载，`OptiScaler/hooks/LibraryLoad_Hooks.cpp`、`OptiScaler/Util.cpp` |
| `674cac192` | 按线程记录 Vulkan 交换链创建状态，`OptiScaler/State.h` |
| `453ae28a4` | 返回 AMD 驱动的着色器扩展对象，`OptiScaler/hooks/Amdxc64_Hooks.cpp`、`OptiScaler/hooks/Amdxc64_Hooks.h`、`OptiScaler/fsr4/FSR4Upgrade.cpp` |
| `748650d09` | 集成版本升至 `heokami-055`，`OptiScaler/resource.h` |
| `140eb59d6`、`9eabb8dc7` | 台账与许可来源，`README.md`、`THIRD_PARTY_NOTICES.md` |

## 验证与待办

- Release x64 Core 和 DLSS-NR 转发器编译、Core 打包、ZIP 完整性和转发器导出检查通过。13 项 C++ 回归测试、菜单本地化和安装菜单脚本检查通过。构建有一处原有类型转换警告（`menu_ui.cpp` C4244）。
- Vulkan 与 AMD 两项用从源码抽出的代码加模拟驱动对象做了新旧对比，旧代码能复现误判、泄漏和空指针访问，新代码均正常。没有在 AMD 显卡或真实 Vulkan 游戏上运行。
- 管理器 1.3.0 构建通过；配置读写用随附模板和一份真实用户配置实测了 18 项（只改目标行、改回后逐字节一致、冲突不写、重复键、缺键缺段、BOM、只读、非 UTF-8 等），界面在浏览器中用模拟消息走通打开、修改、搜索、放弃确认和保存。没有在桌面窗口里点过。
- 已知问题：另一台 RTX 4090 机器（驱动 621.01）上，终末地 Vulkan 建好交换链后菜单不出现，054 与 055 都一样；RTX 3080 Ti（驱动 616.92）上用同版游戏、055、Streamline 2.14.16 和同一份配置（`LogLevel` 为 0 和 3 各一轮），菜单和 DLSS 5 都正常。最可疑的是驱动，待那台机器的详细日志确认。
- 同一次复现中，`VulkanUpscaler=dlss` 加 `Pipeline=NR1,SR,NR2,FG` 时 DLSS 首帧返回 `BAD00005`，随后退回 FSR 2.2.1，两轮都出现，尚未修。
- 测试包位于 `release/local-heokami-055/OptiScaler-core-heokami-055.zip`。实际游戏尚未验证，优先检查 FFX 菜单、D3D11 桥接 XeFG 退出、Streamline 同名加载、Vulkan 游戏启动，以及 AMD 显卡反复切换 FSR 4 时的内存占用。
