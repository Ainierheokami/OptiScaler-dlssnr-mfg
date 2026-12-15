# OptiScaler-dlssnr-mfg Agent 维护与开发指南

本仓库是 **Heokami 集成版**（结合上游 `OptiScaler`、`DLSS-NR` 与实验性 `RTX 20/30/40 MFG` 解锁，以及配套管理端 `DLSS5Manager`）。任何 Agent 在修改代码、移植上游修复、编译打包或排查故障前，必须先阅读本文件。

---

## 1. 工作区与上下游仓库定位

- **主仓库（唯一需要修改、提交、推送的仓库）**：`OptiScaler-dlssnr-mfg`（`origin`: `https://github.com/Ainierheokami/OptiScaler-dlssnr-mfg.git`）。
- **只读上游对照仓（位于上级目录 `..\upstream\`，仅用于检索对照与移植，严禁直接修改或推送）**：
  - `..\upstream\OptiScaler_DLSSNR`（remote: `dlssnr`）
  - `..\upstream\OptiScaler-DLSSNR-PreSR-Multipass`（remote: `presr`）
  - `..\upstream\OptiScaler-MFG`（remote: `upstream`）
  - `..\upstream\OptiScaler_DLSSNR_Multipass_MFG`（remote: `y4`）
  - `..\upstream\OptiScaler_DLSSNR_THERMOTRON`
- **工作区外挂/运行库原则**：第三方驱动文件（如 `nvngx_dlssnr.dll`）与 Steam / Streamline / XeSS 运行库（`nvngx_dlss*.dll`、`sl.*.dll`、`amd_*`、`libxess*`）**不由本仓库提供**，也不打入 Core 与 Manager 安装包；它们由用户在 `DLSS5Manager` 中通过本机扫描或手动导入自行管理。

---

## 2. 双线独立版本与发布架构（禁止重新耦合）

本仓库采用 **Core 与 Manager 彻底解耦** 的双线版本与发布体系：

| 组件 | 版本定义位置 | 当前规范格式 | Tag / Release 命名 | 独立打包脚本 | 手动 CI 工作流 |
| --- | --- | --- | --- | --- | --- |
| **OptiScaler Core** | `OptiScaler/resource.h` 的 `HEOKAMI_VERSION_STR` | `heokami-NNN`（仅集成里程碑递增） | Tag: `heokami-NNN`<br/>产物: `OptiScaler-core-heokami-NNN.zip` | `package_release.ps1 -PackageSet Core -IncludeConfig -IncludeCoreModules -Force` | `.github/workflows/release-core.yml` |
| **DLSS5Manager** | `DLSS5Manager/DLSS5Manager.csproj` 的 `<Version>` | SemVer `X.Y.Z`（如 `1.1.0`） | Tag: `manager-vX.Y.Z`<br/>产物: `DLSS5Manager-vX.Y.Z.zip` | `DLSS5Manager\Build-DLSS5Manager.ps1 -Configuration Release -OutputRoot release` | `.github/workflows/release-manager.yml` |

### 强制约束
1. **保持 `OPTI_VERSION` 纯数值语义**：`OptiScaler/resource.h` 中 `OPTI_VERSION`（例如 `10.0.2-pre3`）用于 NGX 兼容 API 与上游检查，不得改为非标准格式；面向用户的集成版本号统一用 `HEOKAMI_VERSION_STR`。
2. **禁止自动触发 GitHub Actions**：两个 `.github/workflows/release-*.yml` 均已设置为 **仅 `workflow_dispatch` 手动触发**。严禁添加 `on: push` 自动构建，避免每次推送浪费大量 CI 空间与配额。
3. **默认只留压缩包、不留重复展开目录**：`package_release.ps1` 与 `DLSS5Manager\Build-DLSS5Manager.ps1` 在生成 `.zip` 后默认会自动删除中间 `stage` 目录（仅调试排障时才传 `-KeepStage`）。`DLSS5Manager` 默认构建纯管理器包，不绑 Core 后缀名、不捆绑离线 Core（除非显式传 `-IncludeOfflinePackage`）。
4. **更新检测必须兼容独立多 Release**：`DLSS5Manager/PackageService.cs` 会将 `/releases/latest` 自动转换为 `/releases?per_page=20` 并各自扫描最新含 `OptiScaler-core-*.zip` 与最新含 `DLSS5Manager-*.zip` 的非草稿 Release。修改更新检查逻辑时不得退回到只解析单个 `/releases/latest` 对象，也不得把 `manager-v*` tag 误认作 Core 版本。

---

## 3. 核心工程与高危防坑规范

### 3.1 OptiScaler C++ 核心关键防线
- **Hook 重入与死锁防线**：
  - `OptiScaler/framegen/dlssg/MfgUnlock.cpp` 中的 `MfgUnlock::TryApply` 持有 `std::mutex g_mutex`，且内部会调用 `ModuleVersion(module)` -> `Util::GetFileVersion` -> `GetFileVersionInfoSizeExW`。Windows 查询版本资源时会以 `LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE` 调用 `LoadLibraryExW`。
  - **必须保持以下双重保护**：
    1. `MfgUnlock::TryApply` 入口处的 `thread_local` 重入哨兵（`g_inTryApply` + `ReentrancyGuard`），防止同线程经 Hook 重入二次加锁抛出 `std::system_error`（错误码 5）。
    2. `OptiScaler/hooks/Kernel_Hooks.cpp` 的 `hk_K32_LoadLibraryExW`、`hk_K32_LoadLibraryExA`、`hk_KB_LoadLibraryExW` 必须在调用 `CheckLoad(name)` **之前**过滤 `kDataOnly`（`LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE`），直接透传系统原函数。
- **核心默认配置安全**：打包随附的 `OptiScaler.ini` 中，实验性功能默认必须关闭（`Enabled`、`FinishedPicture`、`DeferredDLSS`、`ResidualFG`、`ResidualFGApproxCamera` 不得默认为 `true`）。`package_release.ps1` 内置校验，违规会直接中止打包。
- **DLSS-NR 转发器导出检查**：`OptiScaler\dlssnr\forwarder\dlssnr_forwarder.vcxproj` 产出的 `nvngx.dll_dlssnr.dll` 必须包含导出 `dlssnr_call_create`、`dlssnr_call_evaluate`、`dlssnr_call_set_extras`、`dlssnr_vk_evaluate_v2`（打包脚本会自动检查）。

### 3.2 DLSS5Manager (.NET 8 WinForms + WebView2 + Vue 3 / Element Plus)
- **禁止开启 Invariant Globalization**：`DLSS5Manager/DLSS5Manager.csproj` 必须保留 `<InvariantGlobalization>false</InvariantGlobalization>`。若设为 `true`，在中文系统切换输入法（`WM_INPUTLANGCHANGE`，LCID `2052` / `0x0804`）时，`WebView2.WndProc` 触发 `CultureInfo.GetCultureInfo(2052)` 会直接抛出 `CultureNotFoundException` 弹窗崩溃。
- **前端构建与单文件打包约束**：
  - 前端源码在 `DLSS5Manager/WebUi/src/`，打包产物在 `DLSS5Manager/WebUi/dist/`。修改 UI 后必须运行 `npm run build`（或直接运行 `Build-DLSS5Manager.ps1`）更新 `dist/`，并随源码一起提交。
  - `.csproj` 中 `WebUi\dist\**\*` 的 `<ExcludeFromSingleFile>true</ExcludeFromSingleFile>` 不可删除，确保运行期宿主能从旁边的 `web/` 目录读取页面，否则窗口会白屏。
- **本地存储与 SHA-256 去重结构（`%LOCALAPPDATA%\DLSS5Manager`）**：
  - `cores/`：按核心版本与 `OptiScaler.dll` SHA-256 去重托管的 Core 版本库。
  - `dlssnr/`：按文件版本与 SHA-256 去重托管的 `nvngx_dlssnr.dll` 库（支持本机驱动/游戏目录扫描与手动导入）。
  - `backup-blobs/` + `backups/`：CAS 内容寻址去重备份；`GameProfile.DeployedFiles` 记录管理器写入的相对路径与 SHA-256，更新覆盖时跳过托管旧文件、仅备份未记录过的原版或用户改动文件。修改 `InstallerService.cs` / `LibraryService.cs` 时需维持该契约与备份裁剪（`PruneBackups`）一致性。

---

## 4. 开源归属与移植台账规范

- 每次从上游（如 `OptiScaler`、`OptiScaler_DLSSNR`、`OptiScaler-DLSSNR-PreSR-Multipass`、`OptiScaler-MFG` 等）移植 PR、commit、算法或补丁时：
  1. 必须在 `README.md` 的集成台账中补充记录：来源 URL、上游 commit/PR 或版本号、本仓库对应的 adopt commit、以及遵循的许可证。
  2. 若新增第三方代码、着色器、模型或二进制文件，必须同步核查并更新 `NOTICE.md`、`THIRD_PARTY_NOTICES.md` 或对应组件下的声明文件。
  3. 严禁将借鉴的上游实现描述为本仓库原创，也严禁暗示上游项目背书本集成版本。

---

## 5. 标准构建、测试与验证清单

在修改对应模块后，交接前必须实测通过并给出实际结果（编译与临时测试产物放入 `$env:TEMP` 并在测试后立即清理，严禁污染 Git 工作区）：

### 5.1 Core 编译与打包
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\package_release.ps1 -PackageSet Core -IncludeConfig -IncludeCoreModules -Force
```
（如仅编 Core 不打包，可用 VS / BuildTools `MSBuild.exe` 分别编译 `OptiScaler\dlssnr\forwarder\dlssnr_forwarder.vcxproj` 和 `OptiScaler.sln`，配置为 `Release|x64`。）

### 5.2 C++ 无头冒烟测试（可在 `$env:TEMP` 下输出 `.exe` 后删除）
- `tests\nr_guides_smoke.cpp`
- `tests\mfg_unlock_policy_test.cpp`
- `tests\nr_guide_spirv_bindings_smoke.cpp`
- 另可按需要覆盖其它 `tests\*_smoke.cpp`

### 5.3 本地脚本与编码校验
- `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\Test-MenuLocalization.ps1`
- `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\Test-InstallerMenus.ps1`

### 5.4 DLSS5Manager 构建与验证
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\DLSS5Manager\Build-DLSS5Manager.ps1 -Configuration Release -OutputRoot release
```
- 检查 `DLSS5Manager\bin\Release\net8.0-windows\win-x64\DLSS5Manager.runtimeconfig.json` 中 `"System.Globalization.Invariant": false`。
- 修改 `PackageService.cs` 更新检测或 `LibraryService.cs` / `InstallerService.cs` 逻辑后，应在 `$env:TEMP` 建立临时测试工程引用 `DLSS5Manager.dll` 实测关键路径后删除临时目录。

---

## 6. 工作区卫生、Git 规范与交接要求

1. **禁止提交大体积中间产物**：`OptiScaler/x64/`、`x64/`、`release/`、`artifacts/`、`DLSS5Manager/bin/`、`DLSS5Manager/obj/`、`DLSS5Manager/WebUi/node_modules/` 等均应保留在 `.gitignore` 忽略范围内，不要强制提交；本地空间不足时可清理上述目录与旧测试包。
2. **代码与文档语言规范**：
   - 注释、文档、Commit Message 与对话回复使用简体中文；代码标识符（变量、函数、类、文件名）严格使用英文。
   - Commit 格式：`<type>: <description>`（例如 `fix: ...`、`feat: ...`、`refactor: ...`、`chore: ...`、`docs: ...`）。
   - 多步骤排查/重构应将无关模块拆分在独立 commit，不要把未定稿的管理端改动与紧急内核修复混在同一笔提交中。
3. **交接汇报强制要素**：
   - 附上 `Asia/Shanghai` 时区的 ISO 8601 时间戳；
   - 列出本次涉及的 commit ID 与精确文件路径；
   - 如实汇报实际运行过的编译、测试、打包结果（未执行的测试不得声明通过），并说明当前工作区是否干净、是否已推送远程。
