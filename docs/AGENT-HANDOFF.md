# Agent 交接

更新时间 `2026-12-24T02:20:00+08:00`（Asia/Shanghai）

## 当前状态

- 主仓库 `OptiScaler-dlssnr-mfg`，分支 `main`。058 已于 2026-12-24 推送，工作区干净。
- Core 版本为 `heokami-058`（已发布 Release）。`heokami-056`、`heokami-057` 的 Release 因菜单问题已转为草稿，不再对外提供。管理器 `1.3.0` 已于 2026-12-24 推送并发布，包为本地构建后上传。
- 管理器版本为 `1.3.0`（已发布），新增游戏外修改 `OptiScaler.ini`：`DLSS5Manager/ConfigService.cs`、`DLSS5Manager/WebUi/src/ConfigEditor.vue`、`DLSS5Manager/WebUi/src/configCatalog.js`。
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
| `a1bb508a8` | 渲染尺寸超出范围时重建 DLSS，版本升至 `heokami-056`，`OptiScaler/upscalers/DlssSizeRecovery.h`、`OptiScaler/upscalers/dlss/DLSSFeature_Vk.cpp`、`OptiScaler/upscalers/IFeature_Vk.cpp`、`OptiScaler/inputs/NVNGX_DLSS_Vk.cpp`、`tests/dlss_size_recovery_smoke.cpp` |
| `5ce2f33c0` | Vulkan 呈现改为多层接管，版本升至 `heokami-057`，`OptiScaler/hooks/Vulkan_Hooks.cpp`、`OptiScaler/hooks/Vulkan_Hooks.h`、`OptiScaler/inputs/NVNGX_DLSS_Vk.cpp` |
| `e0dc6efd3` | 交换链创建多层接管、菜单画不出时自动关闭，版本升至 `heokami-058`，`OptiScaler/hooks/Vulkan_Hooks.cpp`、`OptiScaler/menu/menu_overlay_vk.cpp` |
| `140eb59d6`、`9eabb8dc7` | 台账与许可来源，`README.md`、`THIRD_PARTY_NOTICES.md` |

## 验证与待办

- Release x64 Core 和 DLSS-NR 转发器编译、Core 打包、ZIP 完整性和转发器导出检查通过。13 项 C++ 回归测试、菜单本地化和安装菜单脚本检查通过。构建有一处原有类型转换警告（`menu_ui.cpp` C4244）。
- Vulkan 与 AMD 两项用从源码抽出的代码加模拟驱动对象做了新旧对比，旧代码能复现误判、泄漏和空指针访问，新代码均正常。没有在 AMD 显卡或真实 Vulkan 游戏上运行。
- 管理器 1.3.0 构建通过；配置读写用随附模板和一份真实用户配置实测了 18 项（只改目标行、改回后逐字节一致、冲突不写、重复键、缺键缺段、BOM、只读、非 UTF-8 等），界面在浏览器中用模拟消息走通打开、修改、搜索、放弃确认和保存。没有在桌面窗口里点过。
- 已修（058）：RTX 4090 机器上终末地 Vulkan 菜单时有时无、游戏收不到输入。日志显示驱动入口实际位于 `graphics-hook64.dll`（游戏捕获挂钩，来自哪个程序未查明），因此此前“621.01 驱动改掉入口”的推断不成立。057 补接呈现后 DLSS 5 已启动，但交换链创建只记录到一次，菜单按旧交换链的图像数量绘制，编号超出即跳过，菜单可见时又拦截输入。058 从加载器导出和设备函数指针两层接管创建，并在菜单连续 0.5 秒画不出来时自动关闭。RTX 3080 Ti 实测：启动时 5 次、切换场景时 1 次重建都被接住，菜单两次开关正常，关闭后按键到达游戏；自动关闭用临时开关强制触发，验证通过，开关已移除。该机没有 `graphics-hook64.dll` 和帧生成；4090 机器由用户实测，确认已修复。仍失效时搜索 `presenting swapchain`、`cannot be drawn`、`no present seen`。
- 058 只重跑了 Release x64 编译打包和上述实机测试，C++ 回归测试没有重跑。
- 已修（056）：终末地用超级性能档按 640x360 创建 DLSS，实际提交 840x472，超出该档允许范围，DLSS 每次都返回 `BAD00005`。RTX 3080 Ti 上用同一份用户配置实测，两次创建都自动重建成功，大世界里菜单显示 DLSS 与 DLSS 5 同时运行，共执行 1010 帧，没有调用 FSR 2.2.1。每次创建仍会先记一条 `BAD00005` 再重建。同一处理没有加到光线重建（DLSSD）和 D3D11/D3D12。
- 未查明：056 实测时有一次终末地停在启动画面无响应，日志停在菜单输入处理（主线程刚装完鼠标钩子，渲染线程正在画菜单），此时 DLSS 尚未创建；重开后正常。可能是输入模块与游戏主线程互相等待，没有调用栈，未证实。
- 056 本次运行了 Release x64 编译打包、`dlss_size_recovery_smoke` 和 `nr_reset_guard_smoke`，其余回归测试沿用 055 的结果，没有重跑。
- 测试包位于 `release/OptiScaler-core-heokami-058.zip`（含 055 的六项修复）。除终末地 Vulkan 外尚未在实际游戏验证，优先检查 FFX 菜单、D3D11 桥接 XeFG 退出、Streamline 同名加载、Vulkan 游戏启动，以及 AMD 显卡反复切换 FSR 4 时的内存占用。
