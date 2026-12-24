<div align="center">

# OptiScaler-dlssnr-mfg

**[GNU GPL v3.0](LICENSE)** · [第三方声明](THIRD_PARTY_NOTICES.md) · [运行库来源与构建说明](docs/EXTERNAL-STEAM-PACKAGE.md)

本仓库的 OptiScaler Core 集成代码和 DLSS5Manager 源码按 GNU GPL v3.0 发布，另有许可声明的文件遵循各自条款。
Streamline、DLSS、DLSS-NR 和可选的 SM86 运行库请从原提供方获取。

**Unofficial integration fork of [OptiScaler](https://github.com/optiscaler/OptiScaler) combining DLSS Neural Rendering (DLSS-NR) support with experimental NVIDIA Multi Frame Generation support for RTX 20/30/40.**

This project is **not** affiliated with, endorsed by, or supported by the upstream OptiScaler team,
cdozdil, or NVIDIA. For the official project, releases, and support, go to
[optiscaler/OptiScaler](https://github.com/optiscaler/OptiScaler).

The integration combines work from [Dagherbou/OptiScaler_DLSSNR](https://github.com/Dagherbou/OptiScaler_DLSSNR)
and [evairx/OptiScaler-MFG](https://github.com/evairx/OptiScaler-MFG).

</div>
<hr />
<br />

## Table of Contents

**1.** [**About**](#about)<br />
**2.** [**How it works?**](#how-it-works)<br />
**3.** [**Heokami versioning and integration ledger**](#heokami-versioning-and-integration-ledger)<br />
**4.** [**Supported APIs and Upscalers**](#which-apis-and-upscalers-are-supported)<br />
**5.** [**Installation**](#installation)<br />
**6.** [**Known Issues**](#known-issues)<br />
**7.** [**Compilation and Credits**](#compilation)<br />
**8.** [**Wiki**](https://github.com/optiscaler/OptiScaler/wiki)

<br />


## About

**OptiScaler** is a tool that lets you replace upscalers in games that ***already support DLSS2+ / FSR2+ / XeSS*** ($`^1`$), as well as manage ***frame generation*** in already mentioned games _(either by replacing existing FG options or enabling it in DX12 games through experimental ***OptiFG***)_. It also offers extensive customization options for all users, including those with Nvidia GPUs using DLSS.

> [!CAUTION]
> * We've been informed about some **FAKE websites** presenting themselves as OptiScaler team, so we would like to strongly highlight that we **DO NOT HAVE an official website!**  
> * We **DON'T have an official manager app**, so please be careful when downloading or using them! And please don't bother us to provide support for something which isn't even ours!
> * Only **LEGIT places** are this Github, our Discord server and Nitec's NexusMods page.  
> * OptiScaler is **FREE**, any kind of monetary requirements are scams!  

> [!TIP]
> _For example, if a game has DLSS only, OptiScaler can be used to replace DLSS with XeSS or FSR 3.1 (also works for FSR2-only games, like The Outer Worlds Spacer's Choice, albeit requires manually providing nvngx_dlss.dll)._

**Key aspects of OptiScaler:**
- Enables usage of XeSS, FSR2, FSR3, **FSR4**$`^2`$ (_officially, RDNA4 and RDNA3 dGPUs only_) and DLSS in (temporal) upscaler-enabled games
- Allows users to fine-tune their upscaling experience with a wide range of tweaks and enhancements (RCAS & MAS, Output Scaling, DLSS Presets, Ratio & DRS Overrides etc.)
- Since v0.7.0+, added ***experimental DX12*** frame generation support with possible HUDfix solution ([**OptiFG**](#optifg--hudfix-experimental-hud-ghosting-fix))
- Supports [**Fakenvapi**](#installation) integration - enables Reflex hooking and injecting _Anti-Lag 2_ (RDNA1+ only), _LatencyFlex_ (LFX) or _XeLL_ - _bundled since 0.9_  
- Adds optional **DLSS 5 Neural Rendering (DLSS-NR)** support through NVIDIA's NGX model, with a dedicated forwarder, DX12/Vulkan composition path, exposure tools, and in-game controls. See the [DLSS-NR notes](OptiScaler/dlssnr/README.md) for setup and design details.
- Adds an **optional, experimental NVIDIA Multi Frame Generation unlock**. Native Ada MFG is enabled by default on RTX 40 and can be disabled with the Ada MFG settings. On RTX 30/20 it loads the user-supplied SM86 0.4.x runtime only when explicitly enabled. It never substitutes FSR when compatibility validation fails.
- Since v0.7.8, added **ASI plugin loading** support (_disabled_ by default (`LoadAsiPlugins=` in INI), loads from customisable folder, default `plugins`)
- New project - [**OptiPatcher**](https://github.com/optiscaler/OptiPatcher) - an ASI Plugin for OptiScaler for enabling DLSS and DLSSG inputs without spoofing in ***supported games***.
- Since v0.7.8, OptiScaler is now automatically applying certain game patches for a better out-of-the-box experience
- This integration keeps Intel XeFG and standalone FSR Frame Generation as explicit outputs.
- A repository-maintained **DLSS 5 Manager** is included under [`DLSS5Manager/`](DLSS5Manager/). It can keep multiple game folders, install or update the same OptiScaler package in batches, preserve per-game `OptiScaler.ini`, and restore the last managed backup. This manager is an experimental companion to this fork, not an official OptiScaler application.

## DLSS 5 Manager

The Windows x64 manager is built as a framework-dependent single-file application and requires the .NET Desktop Runtime x64 (8.0 or later). It accepts a local OptiScaler ZIP or extracted package directory and can also query the configured GitHub Release API. Each game entry stores its executable path, installation directory and proxy DLL name. Before an update, the manager backs up the files it will touch under `%LOCALAPPDATA%\DLSS5Manager\backups` and keeps an existing game-specific `OptiScaler.ini`.

Build a lightweight manager package with:

```powershell
.\DLSS5Manager\Build-DLSS5Manager.ps1
```

Add the current Core package for offline installation with `-IncludeOfflinePackage`. See [`DLSS5Manager/README.md`](DLSS5Manager/README.md) for the install flow and recovery behavior.

## Release packaging

The release workflow separates files that change frequently from large external runtime files:

- `OptiScaler-core-<version>.zip` contains the project DLLs, installer scripts, documentation and licenses.
- `OptiScaler-steam-<version>.*` is an optional companion artifact made from a separately obtained Steam or third-party runtime package.
- The Core package never copies the Steam/NVIDIA/Streamline runtime bundle from a local build directory.

Build the frequently updated Core package with:

```powershell
.\package_release.ps1 -Force
```

Use `-SkipBuild` when the current `x64\Release\a` output already contains the build you want to package.

从 [NVIDIA Streamline Releases](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16) 获取 x64 SDK，
从 [NVIDIA DLSS](https://github.com/NVIDIA/DLSS/tree/main/lib/Windows_x86_64/rel) 获取 DLSS 运行库。
详见[外部依赖说明](docs/EXTERNAL-STEAM-PACKAGE.md)。本地整理的第三方附件包不随项目发布。

## Heokami versioning and integration ledger

The current integration package is **`heokami-059`**. Future delivered integration
milestones increment this namespace (`heokami-015`, `heokami-016`, `heokami-017`, ...); upstream
OptiScaler release numbers are not reused as this project's package version.

- `heokami-051` (local integration work, 2026-11-10T04:18:47+08:00): stopped the post-SR guide strategies A/C from writing a warning to the log on every frame while they skip NR2 (it is now logged when the strategy or the resource sizes change), and made the repeated skip reporter allocation-free. The in-game DLSS-NR header badge now reports ACTIVE / WAITING / FAILED from the pass itself instead of the checkbox, quick profiles show which one is in effect and what they change, the pipeline editor tints only the dragged node, and combo labels follow a language switch. DLSS5 Manager's page was reorganised into package, game, grouped actions and a folded log; ZIP and folder selection are separate, the download no longer extracts a file it still holds open, and games show when they are older than the loaded package. The manager also gained a diagnostics card that runs the Core package's `Collect-OptiScalerDiagnostics.ps1` (embedded at build time) for the selected game and writes the bundle to `%LOCALAPPDATA%\DLSS5Manager\diagnostics`, plus an application icon (`DLSS5Manager/Assets/app-icon.svg`, original artwork). Not built or run in a game on the authoring machine (no MSVC/.NET there); the manager page was rendered in headless Chrome with mock data. Original integration work; no upstream code adopted.
- `heokami-050` (local integration work, 2026-11-06T04:22:00+08:00): fixed intermittent DLSS-NR dropouts when an engine rotates same-size colour/depth/motion/output resources while the Present epoch remains unchanged. The same-submission guard now identifies a view by its NGX history, dimensions and pipeline placement, and rejects genuinely different views before changing startup or temporal state. Added a headless regression reproducing the PBZ log contract. Original integration work; no upstream code adopted.
- `heokami-049` (`cbca3a5e`, 2026-10-29T11:02:28+08:00): ported the DX11-to-DX12 interop performance design from [thx114/OptiScaler-MFG-Ada commit 63ec828f](https://github.com/thx114/OptiScaler-MFG-Ada/commit/63ec828fc422545e8640a3631884d3079f10be57) and [commit d48b7f1f](https://github.com/thx114/OptiScaler-MFG-Ada/commit/d48b7f1f9cbfb0847882d7d9fe494cece2f27a96). The bridge now uses a doubled, minimum-four-slot resource ring and a dedicated D3D12 COMPUTE queue for interop copies, with the existing fence handoff preserved. Adapted integration code under GPLv3; no endorsement is implied.
- `heokami-048` (local integration work, 2026-10-06): ResidualAcrossRR on Vulkan, ported from this project's D3D12 bridge (`fd6bd23e`). The pre-SR seam accumulates NR's edit as an MV-reprojected residual with the existing `dlssnr_residual` shader, and the post-RR seam adds it onto Ray Reconstruction's output. Original integration work; no upstream code adopted.
- `heokami-047` (local integration work, 2026-10-06): ResidualAcrossRR is D3D12-only; Vulkan's RR relocation no longer depends on it, and the menu disables it on Vulkan. Original integration work; no upstream code adopted.
- `heokami-046` (local integration work, 2026-10-05): with Ray Reconstruction active, pre-SR NR layers were evaluated and discarded because DLSSD keeps the game's original Color, so their settings had no visible effect. Unless ResidualAcrossRR is enabled, those layers now run after RR (ahead of any post-SR layers) on D3D12 and Vulkan, and the pre-RR evaluate is skipped. Original integration work; no upstream code adopted.
- `heokami-045` (local integration work, 2026-10-05): with strategy B confirmed working on Vulkan after the heokami-044 binding fix, Vulkan Auto is B -> C -> A again; the heokami-037 prefer-C workaround is reverted. Original integration work; no upstream code adopted.
- `heokami-044` (local integration work, 2026-10-05): root cause of the Vulkan strategy-B device loss: the guide-upscale SPIR-V had every resource at binding 0 (no `[[vk::binding]]`), so its texture read and image write used the uniform buffer's descriptor. The HLSL now declares bindings 0/1/2, the shipped SPIR-V decorations were patched to match, and a smoke test checks the guide and main pass bindings. Original integration work; no upstream code adopted.
- `heokami-043` (local integration work, 2026-10-05): Endfield testing localised the strategy-B device loss to reading the game's guide images (diagnostic 1 fails, 2 runs). Diagnostic modes 3 and 4 read only depth or only motion, and B now logs each guide source's NGX description. Original integration work; no upstream code adopted.
- `heokami-042` (local integration work, 2026-10-05): the Vulkan strategy-B diagnostic (`GuideUpscaleDiag`) is also available in the DLSS-NR menu under the post-SR guide strategy, so it can be switched without a restart. Original integration work; no upstream code adopted.
- `heokami-041` (local integration work, 2026-10-05): Vulkan DLSS-NR preset, style and strength changes take effect again. The tuning cross-fade added in `dcfa12a0` was advanced per frame only on D3D12, so on Vulkan it stayed in its fade-out phase and never rebuilt the feature. Original integration work; no upstream code adopted.
- `heokami-040` (local integration work, 2026-10-05): the performance overlay, dashboard and timing table now show the Vulkan DLSS-NR GPU time when Vulkan NR is running; they previously read only the D3D12 timer. Original integration work; no upstream code adopted.
- `heokami-039` (local integration work, 2026-10-05): strategy B still lost the Vulkan device in Arknights: Endfield after heokami-038. The guide upscale now samples the game's depth through its own depth-aspect-only view, and `[DlssNr] GuideUpscaleDiag` (1 = upscale with the game's guides fed to the model, 2 = zeroed upscaled guides without reading the game's) splits B for testing. Original integration work; no upstream code adopted.
- `heokami-038` (local integration work, 2026-10-05): post-SR guide upscale (strategy B) corrections. Vulkan samples the game's depth in SHADER_READ_ONLY_OPTIMAL, matching the NGX input layout OptiScaler's Vulkan-to-D3D12 bridge already uses, instead of DEPTH_STENCIL_READ_ONLY_OPTIMAL. On both Vulkan and D3D12 the motion-vector scale for upscaled guides now grows by output/source rather than shrinking by source/output. Vulkan Auto still prefers strategy C; B requires PostSrGuideMode=1 until verified. Original integration work; no upstream code adopted.
- `heokami-037` (local integration work, 2026-10-05): Vulkan DLSS-NR Auto guide mode now uses low-resolution guides (strategy C) whenever the game declares MVLowRes. User testing in Arknights: Endfield isolated the repeatable Vulkan device loss to the post-SR guide upscale (strategy B), which samples the game's depth/motion in an assumed layout; B remains available on explicit request and for games without MVLowRes. The heokami-036 ring-depth change did not fix that loss and is kept only as a margin. Original integration work; no upstream code adopted.
- `heokami-036` (local integration work, 2026-10-05): after a Vulkan device loss about one second into DLSS-NR in Arknights: Endfield, the Vulkan NR descriptor-set rings (main and guide passes) and the timestamp query ring were sized for eight frames in flight instead of three or four, since rewriting a descriptor set or resetting a query still used by a pending command buffer is undefined. Strategy-B guide logging now happens once per change. Original integration work; no upstream code adopted.
- `heokami-035` (local integration work, 2026-10-05): the wrapped DXGI swap chain's pre-resize GPU idle wait (upstream OptiScaler `53a63c6a`, MIT) never ran because its fence was only created inside the branch that required it; it now creates the fence on the queue's device and holds the queue for the wait. Streamline's per-resource VRAM logging is demoted to debug without a per-line allocation, and the spoofed Vulkan device name copy is bounded. Original integration work; the resize fix modifies upstream code and adopts nothing new.
- `heokami-034` (local integration work, 2026-10-05): stability review of the Vulkan menu overlay, Streamline DLSS-G hook and interop bridges. The Vulkan overlay no longer uses fixed-size stack arrays for swap chain images and queue families, frees and zeroes its per-image arrays, destroys framebuffers on rebuild, bounds its fence wait and recovers from a failed submit, presents without the menu instead of dropping the present, and sets a stage mask for every wait semaphore. A stale sl.dlssg hook is dropped when Streamline has unloaded the module. Interop bridge fence waits log while stalled. Original integration work; no upstream code adopted.
- `heokami-033` (local integration work, 2026-10-04): fixed Vulkan DLSS-NR never leaving "waiting for a stable Vulkan resource contract". The presented-frame counter now advances on native Vulkan presents, the startup guard receives the game's per-frame reset instead of NR's own history flag (which it could never clear), and the contract sizes are identical for pre-SR and post-SR seams. Original integration work; no upstream code adopted.
- `heokami-032` (local integration work, 2026-10-04): stopped the DLSS-NR exposure scan from running by default. The automatic white point (the default) had been treated as wanting the scan, so it pinned and copied up to 64 foreign UAV buffers every frame with a guessed barrier state -- in the supplied Wuthering Waves diagnostic (heokami-030 build, native Streamline DLSS-G passthrough) these included DLSS-G's own buffers, and the device hang followed a DLSS-G resource release. The scan now runs only when selected, explicitly enabled, or anchored under automatic mode; it ignores resources named by Streamline/NGX/FFX/XeSS runtimes. DLSS-NR per-stage logging no longer repeats five lines per frame in split NR1/NR2 pipelines. The diagnostics collector (2.3) now includes game crash-reporter dumps inside the installation, skips unrelated applications' dumps and earlier bundles, and de-duplicates copies. Original integration work; no upstream code adopted.
- `heokami-031` (local integration work, 2026-10-04): suppressed transient game-side DLSS-G disable requests while the standalone OptiScaler DLSS-G output is active, preventing repeated provider teardown/reinitialization between Dispatch calls. Other FG outputs continue forcing native DLSS-G off with retained resources.
- `heokami-030` (local integration work, 2026-10-04): retained Streamline DLSS-G provider resources across OptiScaler-controlled disable transitions, including forced native-DLSSG-off and DX12 deactivation paths. This targets the supplied log's hanging Streamline tags followed by same-frame `sl.dlss_g` resource release before `DXGI_ERROR_DEVICE_HUNG`; it does not claim to prevent an underlying driver TDR.

`OPTI_VERSION` in `OptiScaler/resource.h` remains the numeric **NGX compatibility
identifier** used when initializing the upstream API and by the upstream release
checker. It is deliberately separate from the user-facing Heokami version. The
window title, log banner, Windows product string, CI artifacts and release archive
names use `HEOKAMI_VERSION_STR` instead.

2026-12-15 公开整理时已从历史移除第三方运行库、编译工具和调试产物。以下台账已更新可核对的本仓提交编号。上游项目和早期集成记录保留原编号。第三方许可见 [NOTICE.md](NOTICE.md) 和 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

| Source | Adopted work | Trace kept in this repository |
| --- | --- | --- |
| Local integration work | DLSS-NR startup guard and lifecycle hardening: retired-generation/fence safeguards plus resource-contract/submission-epoch startup gating; replaces timer-only startup skipping in the default path | `17e4dbad`, `b908873d`; no new third-party source or algorithm is claimed. |
| [OptiScaler](https://github.com/optiscaler/OptiScaler) | Core middleware, NGX/Streamline/FFX interfaces, menu and compatibility baseline | Upstream compatibility ports `bd6407d`, `f6bba06`, `1ec11b8`, `7168655`, `42dc02a`, `b0dd6b0`, `04bf0b0`, `d817d5b`; local ports `6c455193`, `68d39e23`, `fafefa39`, `e4fd0f48`, `df699ee5` |
| [OptiScaler](https://github.com/optiscaler/OptiScaler) | Phase 1 compatibility and startup hardening for XeFG cleanup, Agility SDK availability, fakenvapi contracts and concurrency, Reflex cap restoration, delayed ASI loading, ResizeBuffers1 null handling and DX12 pipeline allocation | Upstream commits `b7b07d2d19ba1b19fab07f6189d239dd49ea4552`, `80a79665f07ae0f42ce2f34107f68247a835442a`, `9da75d8c8a2277874f74163895c10b7eaf51c6a2`, `95519efccd0b0c2a6692db56e3669c433ebe11c7`, `0b848a822e3b4460c55a2e70eb0e8b7422893e66`; local Phase 1 adoption pending milestone commit |
| [Dagherbou/OptiScaler_DLSSNR](https://github.com/Dagherbou/OptiScaler_DLSSNR) and [wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass](https://github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass) | DLSS Neural Rendering forwarder, DX12/Vulkan/D3D11 bridge architecture, multipass routing, exposure tools and precompiled shaders | Integration merge `2e8f8b72`; full architecture merge `fd3023ad`; exposure and Vulkan follow-ups `e67e2dfb`, `59855487`, `498b276a`, `bccb0e96`, `d420f8ca`. The source project's reviewed PR trail is retained in history, including PRs [#2](https://github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass/pull/2), [#8](https://github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass/pull/8), [#11](https://github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass/pull/11), [#13](https://github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass/pull/13), [#17](https://github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass/pull/17) and [#26](https://github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass/pull/26). |
| [evairx/OptiScaler-MFG](https://github.com/evairx/OptiScaler-MFG) | Ada/Turing/Ampere MFG unlock flow, Streamline presentation path, kernel loader and unified menu | Combined at `2e8f8b72` and `fd3023ad`; the verified-kernel and hybrid-status work is traceable to [PR #23](https://github.com/evairx/OptiScaler-MFG/pull/23) and [PR #28](https://github.com/evairx/OptiScaler-MFG/pull/28). |
| [y4my4my4m/OptiScaler_DLSSNR_Multipass_MFG](https://github.com/y4my4my4m/OptiScaler_DLSSNR_Multipass_MFG) | GPLv3 MFG kernel scanning, in-place retargeting and conservative provider flow used as the native unlock foundation | `OptiScaler/framegen/dlssg/MfgUnlock.cpp` and `.h` record the source tag `v4` / `7b7220bb`; the integration merge is `fd3023ad`. |
| [MFGAdaUnlock-RenoDx](https://github.com/mavismmg/MFGAdaUnlock-RenoDx) | MIT-licensed Ada midpoint fallback and 1.0 boundary-artifact mitigation technique | Ported and guarded in `31ff8869`, with Blackwell retargeting and payload hardening in `243ff63c` and `720ecc8d`; full MIT text is in `THIRD_PARTY_NOTICES.md`. |
| [Coldwood1026/dlssg_for_sm75](https://github.com/Coldwood1026/dlssg_for_sm75) | SM75/SM86 CUDA re-host assets for the RTX 20/30 fallback runtime | Pinned source commit `c60c2aa363c7e66a523122aa5cec9c884658ad5f` and the corresponding license/source note are in `OptiScaler/dlssg_sm86/THIRD_PARTY_NOTICES.txt`. |
| [sdli1995/dlssg_for_sm86](https://github.com/sdli1995/dlssg_for_sm86) 0.4.x | RTX 20/30 可选 MFG 运行库 | 未引入其代码或二进制文件。Core 只加载哈希已登记的用户自备文件。0.2.4 / 0.3.x 支持已于 2026-12-15 移除。 |
| [RenoDX](https://github.com/clshortfuse/renodx) | DLSS-NR colour composition: luminance-ratio upgrade, OkLab hue correction, neutral-axis gamut compression and blend model | Reimplemented in `OptiScaler/shaders/dlssnr/precompile/dlssnr.hlsl`; attribution and MIT text are in `Licenses/RenoDX_ATTRIBUTION.txt`. |
| NVIDIA [DLSS](https://developer.nvidia.com/rtx/dlss) and [Streamline](https://github.com/NVIDIA-RTX/Streamline) | NGX、DLSS 与 Streamline 接口 | 运行库由用户从[原提供方](docs/EXTERNAL-STEAM-PACKAGE.md)获取，遵循各自的许可条款。 |
| AMD [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) and Intel [XeSS SDK](https://github.com/intel/xess) | FSR/FSR-FG and XeSS/XeFG provider implementations | Vendored SDK notices remain with `external/`; integration-specific changes are recorded in Git history. |
| NVIDIA [Streamline](https://github.com/NVIDIA-RTX/Streamline) / [DLSS](https://github.com/NVIDIA/DLSS), [sdli1995/dlssg_for_sm86](https://github.com/sdli1995/dlssg_for_sm86), Intel [XeSS](https://github.com/intel/xess), AMD [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) | DLSS5Manager 外部运行库清单（仅登记版本、下载地址、大小和 SHA-256） | `60b3beb10` 新增 [RuntimeCatalog.json](DLSS5Manager/RuntimeCatalog.json)。未引入上述项目的代码或二进制文件，运行库由用户按需从原提供方下载，遵循各自许可条款。 |
| [OptiScaler-F5 #485](https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass/pull/485) · [ef3ddc1e](https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass/commit/ef3ddc1e66f6064c99c90e63354df3cda1d9c271) | FFX 超分和帧生成菜单校验版本列表，失效索引按后端规则回退 | 本仓 `e9f0e309b`，GPL-3.0 |
| [OptiScaler b9192ee2](https://github.com/optiscaler/OptiScaler/commit/b9192ee241165da8f728269ced7ead78f64f8787) | 按超分实例选择 D3D11 上下文或 D3D12 队列，覆盖帧生成和普通 Present | 本仓 `4a7767871`，GPL-3.0 |
| [OptiScaler d8fdb436](https://github.com/optiscaler/OptiScaler/commit/d8fdb4361a7e23b9f8303ef067463c0f984854c6) | 在 XeFG 销毁上下文前等待复制并释放桥接交换链引用 | 本仓 `ddcf22a03`，GPL-3.0 |
| [OptiScaler 4b87faaa](https://github.com/optiscaler/OptiScaler/commit/4b87faaa6871022a376359df9b698a77822651a7) | 以文件名加载 Streamline interposer 命中 OptiScaler 自用模块时，尝试游戏目录的副本 | 本仓 `7bb5decab`，GPL-3.0 |
| [OptiScaler badcda70](https://github.com/optiscaler/OptiScaler/commit/badcda70a11422fbfdfb67febd44600f3f643c82) | 按线程记录 Vulkan 交换链创建状态，避免误判其他线程的 D3D12 交换链 | 本仓 `674cac192`，GPL-3.0 |
| [OptiScaler 8e62fa9d](https://github.com/optiscaler/OptiScaler/commit/8e62fa9dab163ffb9bb0143533f2502e4b29b5bf) | 返回 AMD 驱动的着色器扩展对象并由调用方释放，修复切换 FSR 4 时的内存泄漏 | 本仓 `453ae28a4`，GPL-3.0 |
| [OptiScaler 插件 API 源码快照](https://github.com/optiscaler/OptiScaler/tree/4b87faaa6871022a376359df9b698a77822651a7/OptiScaler/plugins) | 插件 C API（v3）与插件菜单页 | 移植到 `OptiScaler/plugins/PluginApi.*`（GPL-3.0），公开头文件 `plugin_sdk/optiscaler_plugin.h`（MIT）。 |
| [dashdogy/MFG-Unlocker](https://github.com/dashdogy/MFG-Unlocker) | 可选的 MFG 解锁插件（MIT） | 未引入其代码或二进制文件。Core 只加载用户自备的 `OptiScaler/plugins/MFGUnlocker.asi`，管理器清单登记 v1.7.3 的地址、大小和 SHA-256。 |

### Recent Heokami milestones

- `heokami-059`（本地集成更新，2026-12-25，提交 `741fa0819`）：修复游戏偶发启动失败、进程残留在后台的问题（在《鸣潮》上复现并确认）。原因是 OptiScaler 启动阶段的多线程问题：显卡探测与 DLL 加载互相等待；钩子生效时原函数地址还没写好；DLL 加载检查的记录表没有加锁，可能损坏内存。
- `heokami-058`（本地集成更新，2026-12-24，提交 `e0dc6efd3`）：修复 Vulkan 游戏重建交换链后菜单时有时无、画面上看不到菜单却仍拦截鼠标键盘的问题。交换链创建也改为多层接管；菜单打开后若连续 0.5 秒画不出来，会自动关闭并把输入还给游戏。
- `heokami-057`（本地集成更新，2026-12-24，提交 `5ce2f33c0`）：修复部分机器上 Vulkan 游戏只有第一帧经过 OptiScaler（当时误认为由 NVIDIA 621.01 驱动引起，后续日志显示该入口位于 `graphics-hook64.dll`），导致菜单不出现、DLSS 5 不启动的问题。现在从 Vulkan 加载器和设备函数两层接管呈现；呈现再次失联时会在日志里写明驱动入口的状态。
- `heokami-056`（本地集成更新，2026-12-24，提交 `a1bb508a8`）：修复 Vulkan 游戏实际渲染尺寸超出 DLSS 创建时的范围后，DLSS 首帧报错并一直停留在 FSR 2.2.1 的问题。现在会按实际尺寸重建 DLSS，重建后仍失败才退回 FSR。
- `heokami-055`（本地集成更新，2026-12-23，提交 `e9f0e309b`、`4a7767871`、`ddcf22a03`、`7bb5decab`、`674cac192`、`453ae28a4`）：移植六项修复，包括 FFX 菜单版本列表校验、按图形接口读取 GPU 计时、XeFG 桥接交换链释放顺序、Streamline 同名模块加载、按线程记录 Vulkan 交换链创建状态，以及切换 FSR 4 时的 AMD 驱动对象泄漏。
- `heokami-054`（本地集成更新，2026-12-15，提交 `c1569db9d`、`e8dab13a4`、`e12385546`）：重新设计游戏内菜单的布局与配色；Core 可在 Streamline 初始化前从 `OptiScaler/dlssg_sm86/` 加载 SM86 0.4.2 / 0.4.3-bugfix2，默认关闭，同时移除 0.2.4 / 0.3.x 侧载及其四个配置项；游戏内菜单新增“MFG 解锁方案”，可切换内置方案与 MFG-Unlocker 插件；管理器支持部署两者，更新 Core 时保留 0.4.x 的 INI。

- `DLSS5Manager 1.3.0`（2026-12-24）：新增“修改配置”，不进游戏就能查看和修改 `OptiScaler.ini`。常用项有中文说明，其余项附带 Core 自带的说明并可搜索；只改动过的行会变，同一项被游戏内菜单改过时不会覆盖。
- `DLSS5Manager 1.2.3`（2026-12-15）：新增一键安装，按显卡推荐运行库，自动下载并与 Core 一次装好；批量更新可选择游戏并同时更新运行库，没装过的游戏不再默认安装；游戏目录需要管理员权限时可直接提权重启；安装前提示反作弊风险；更新窗口分开显示管理器与 Core 的更新日志；运行库可单独检查更新，新收录的版本不必升级管理器就能看到。
- `DLSS5Manager 1.2.2`（2026-12-15）：运行库改为后台队列下载，可连续点击或批量勾选，最多同时下载 3 个，可单独取消，下载期间不再占用其他操作；修复窄窗口下运行库列表按钮溢出卡片。
- `DLSS5Manager 1.2.1`（2026-12-15，提交 `e8dab13a4`、`172f1967b`）：支持部署 SM86 0.4.x Core 扩展与 MFG-Unlocker；修复卸载后重新安装、再卸载时误删用户自行放入的同名 DLL；新增网络设置，支持代理与 GitHub 下载加速；安装包不再自带 .NET，需自行安装 .NET 桌面运行时 x64（8.0 或更高）。
- `DLSS5Manager 1.2.0`（本地集成更新，2026-12-15，提交 `60b3beb10`，尚未发布）：新增外部运行库的下载、离线导入、SHA-256 校验、多版本缓存和按游戏部署，支持 SM86 0.4.x 独立代理并与 Core 双向互斥；修复整理备份丢失原始基线、恢复后部署记录不同步和文件占用时回滚失败。

- `heokami-053`（本地集成更新，2026-12-14）：移植上游 `DisableOTA`、Unicode 长路径与接口所有权/菜单越界修复、RTX40 MFG 多 Provider 恢复、退出死锁防护及 `MatchGuides` / `RenderMotionScale` 亚原生 NR 修复；同步升级 `DLSS5Manager v1.1.0`（无边框重构、SHA-256 去重备份池、Core 与 `nvngx_dlssnr.dll` 版本库管理及 GitHub 自动发布/自更新支持）。

- `heokami-052` (local integration work, 2026-12-02): hardened the OptiScaler core startup paths and DLSS5 Manager deployment flow. The manager now resolves launcher directories to UE/Unity/WinGDK executables, validates package manifests and INI files, stages deployments before replacement, records rollback failures, blocks success on settings persistence failure, and reports third-party proxy conflicts. No new third-party source or algorithm was added.

- `heokami-029` (local integration work, 2026-10-04): extended the existing device-loss latch to the normal wrapped swapchain Present path, including DXVK and `DEVICE_HUNG`/`DEVICE_RESET`, and bypassed later injected NR/FG/FX work after a failed Present. This is a defensive recovery guard based on the supplied RTX 4090 `LiveKernelEvent 141` / `DXGI_ERROR_DEVICE_HUNG` log; it does not claim to prevent the underlying NVIDIA TDR.
- `heokami-027` (local integration work, 2026-10-03): hardened dump collection by enabling per-user LocalDumps from the shipped batch collector, scanning additional standard dump locations, correlating generic WER dump names with report metadata, and recording scan failures and evidence timestamps.
- `heokami-028` (local integration work, 2026-10-03): added guarded DLSS-NR tuning transitions that fade model composition out before a create-time parameter rebuild and fade it back in after the replacement feature is ready; DX12/Vulkan keep their existing GPU ordering and wait guards, and no third-party algorithm is claimed.
- `heokami-026` (local integration work, 2026-10-03): restored the DLSS-NR model preset controls in the live NR layer editor, including per-pass inheritance and overrides for model preset indices 0..3.
- `heokami-025` (local integration work, 2026-10-04): latched DXGI device-loss after a failed Present and bypassed further injected FG/NR/FX submissions, reducing cascading command-list work after the reported RTX 4090 `DXGI_ERROR_DEVICE_HUNG` TDR. No new third-party source or algorithm is claimed.
- `heokami-022` (`d7407cc5`, follow-up `dd02f5d8`, 2026-09-28): made the native Ada MFG in-memory patch an explicit opt-in with safe-off defaults, migrated legacy unlock-only configurations to disabled values on load/save, and kept the Ada gate disabled when an Ampere/Turing fallback path is selected. This targets the restart instability reported with persisted settings; no new third-party source or algorithm is claimed.
- `heokami-023` (local integration work, 2026-09-29): restored native Ada MFG as the default while preserving explicit false kill switches, compatibility with `auto`/missing settings, GPU/architecture guards and all-or-nothing signature/patch fallbacks. The supplied diagnostics did not implicate MFG in the reported startup crash; no new third-party source or algorithm is claimed.
- `heokami-021` (local integration work, 2026-09-27): added Vulkan post-SR guide upscale resources and synchronization, made `Auto` select B → C → A across DX12/Vulkan, and repaired Vulkan latency-report import so the menu can display timing data. No new third-party source or algorithm is claimed.
- `heokami-020` (local integration work, 2026-09-27): made explicit post-SR guide upscaling the recommended default so NR2 remains active for render-resolution guides; retained native strict matching as an explicit compatibility fallback after manual validation showed it correctly skips NR2 on mismatched guides. No new third-party source or algorithm is claimed.

- `heokami-018` (local integration work, 2026-09-27): added selectable post-SR guide strategies A (native game guide), B (explicit DX12 depth/motion upscale before NR2 with subrect, reversed-depth, MV-unit, barrier and temporal-reset handling), and C (low-resolution guide/model mapping). Strategy B uses canonical typed UAV formats with feature-support gating; Vulkan B remains a safe skip until its explicit compute path is implemented. No new third-party source or algorithm is claimed.
- `heokami-017` (local integration work, 2026-09-27): marked a DLSS-NR seam that is deliberately skipped because its post-SR guide contract is incompatible as unavailable, so it no longer blocks the peer NR context forever. Verified with a fresh Wuthering Waves run: the model feature was created and DLSS-NR evaluated before SR without the prior repeated feature-creation deferral. No new third-party source or algorithm is claimed.
- `heokami-016` (local integration work, 2026-09-27): fixed DLSS-NR startup on systems where DXGI and NVAPI enumerate multiple logical NVIDIA adapters in different orders; the first matching DLSS-capable adapter is promoted to primary so NGX initialization and DLSS-NR feature creation use the real capable adapter. No new third-party source or algorithm is claimed.
- `heokami-014` (`e2d81818`, 2026-09-25): added optional temporal smoothing to the DX12 FX final pass. It keeps a dedicated history texture, blends the prior filtered output after FG/finished-picture NR, resets stale history when FX is disabled, and remains off by default (`TemporalSmoothing=auto` resolves to 0). Higher values can ghost during camera movement; no new third-party code or algorithm is claimed.
- `heokami-013` (local integration work, 2026-09-25): added the optional DX12-only FX final filter after FG/finished-picture NR and before the overlay. FX is disabled by default, skips unsupported backbuffer formats and non-native/DXVK paths, and exposes lightweight display-space controls for light, color, detail and lens effects. Curves, HSL and LUT resources are not implemented; no new third-party code or algorithm is claimed.
- `heokami-012` (`f1ac0120`, 2026-09-24): closed the remaining split-pipeline ordering hole behind Unreal Engine's D3D12 RHI `CommandList->Close()` `E_INVALIDARG`. Once one isolated NR context evaluates in a submission epoch, a later context that needs a rebuild is deferred; that context receives creation priority in the next epoch while the other context waits. Early-return paths no longer record root-state restoration commands, and the active-command-list proxy probe is disabled because its diagnostic `CreateFeature` calls could poison the game's list. No new third-party source or algorithm is claimed.
- `heokami-011` (`b3f2a1d2`, 2026-09-24): serialized DLSS-NR feature creation across isolated runtime contexts when they share a D3D12 command list and submission epoch. In `NR1 -> SR/RR -> NR2 -> FG`, a stage that would create a feature now yields without recording new work when another context already owns that command-list slot; its state remains retryable on the next submission. This targets the Unreal Engine D3D12 RHI `CommandList->Close()` `E_INVALIDARG` failure seen after enabling the split NR pipeline. No new third-party source or algorithm is claimed.
- `heokami-010` (2026-09-24T15:53:45+08:00): corrected automatic DLSS-NR working-size selection across the SR/RR seam. In `NR1 -> SR/RR -> NR2 -> FG`, NR1 now uses the active pre-SR render size and NR2 uses the active post-SR/RR output size; an explicit `WorkingScale` remains a per-stage fraction. Updated the installation and INI documentation so the automatic behavior is no longer described as an implicit 0.67x post-SR reduction. No new third-party source or algorithm is claimed.
- `heokami-009` (`7c049bdc`, 2026-09-24T14:46:48+08:00): reduced the DX12 DLSS-NR cost for automatic after-SR/RR operation by selecting an approximately 0.67x model work scale while keeping explicit `WorkingScale` values authoritative. Automatic white-point selection no longer silently starts the per-frame GPU meter when a game supplies no exposure texture; it falls back to calibrated or manual values, while explicit GPU metering remains available. The menu now exposes the placement-aware automatic scale and resets it back to auto. No new third-party source or algorithm is claimed.
- `heokami-008` (local integration work, 2026-09-24): hardened DLSS-NR DX12 state restoration around pre-SR copies, encoded surfaces, guides, resolve scratch and residual history. Duplicate NPSR-to-UAV recording was removed, failed repairs now retire untrusted private resources, and failed guide/resolve restoration propagates instead of counting a broken frame as successful. No new third-party source or algorithm is claimed.
- `heokami-007` (`b73de1f6`, 2026-09-23): hardened the DLSS-NR DX12 startup path against invalid descriptor creation, malformed resource states, unsafe barrier/copy continuation, and unsafe extended root-state restoration. This milestone is local integration work; no additional upstream source is claimed.
- `heokami-005` (`75c6f18f`, 2026-09-23T03:26:21+08:00): fixed DLSS-NR's D3D12 early-exit resource-state leaks and added submission-fence retirement for rebuilt features and scratch surfaces, preventing invalid command-list closure and premature GPU resource destruction during startup and dynamic pipeline changes. This milestone is local integration work; no additional upstream source is claimed.
- `heokami-006` (local integration work, 2026-09-23): made the DLSS-NR pipeline editor responsive for split NR stages, removed the obsolete placement inspector from the menu while retaining config migration/runtime compatibility, clarified user-facing control names, and added automatic white-point source selection with game-exposure, GPU-metering, calibrated-scan and manual fallback paths. No new third-party algorithm or code was added, so the existing notices remain unchanged.
- `heokami-004` (`030cec2c`, 2026-09-21T13:44:44+08:00): fixed the RTX 20/30 Vulkan crash path by suppressing the Windows SM75/SM86 MFG sidecar for Vulkan sessions and clamping the exposed capability to 1X. The dynamic DLSS-NR pipeline now drives the DX12 and native Vulkan runtime boundaries, accepts the supported NR/SR-RR/FG arrangements (including `NR -> SR/RR -> NR -> FG`), and falls back safely for unsupported crossings. This milestone is local integration work; no additional upstream source is claimed.
- `heokami-003` (`17fed38f`, 2026-09-21T01:47:38+08:00): made the drag-and-drop Pipeline editor the primary UI, moved duplicate fixed placement/pass controls into collapsed compatibility inspectors, and kept legacy INI preset hints available without crowding the live layer editor.
- `heokami-002` (`1e05943b`, 2026-09-21): added a drag-and-drop pipeline editor for the supported NR/SR-RR/FG chains and a synchronized three-layer NR stack editor. The persisted `DlssNr.PassOrder` mapping is consumed by both DX12 and native Vulkan, so layer reordering changes execution rather than only the display order.

- `heokami-025` (local integration work, 2026-10-03): improved the OptiScaler crash collector so it copies relevant `.dmp`, `.mdmp` and `.hdmp` files, reports WER LocalDumps configuration and skip reasons, scans custom dump folders, and can optionally configure per-user full dumps before reproduction. No new third-party source or algorithm is claimed.

The ledger covers integration-specific reuse. Ordinary vendored libraries such as
Dear ImGui, FreeType, Detours and JSON for Modern C++ retain their own upstream
notices; see the repository's license files before redistributing a build.


> [!IMPORTANT]
> _**Always check the [Wiki Compatibility list](https://github.com/optiscaler/OptiScaler/wiki) for known game issues and workarounds.**_  
> Also please check the  [***OptiScaler known issues***](#known-issues) at the end regarding **RTSS** compatibility.  
> A separate [***FSR4 Compatibility list***](https://github.com/optiscaler/OptiScaler/wiki/FSR4-Compatibility-List) is available for community-sourced tested games.  
> ***[3]** For **not bundled** items, please check [Installation](#installation).*  

> [!NOTE]
> ### Upscaler notes
> <details>
>  <summary><b>Click for [1], [2] </b></summary>  
>  
> **[1]** For **Unreal Engine** games, only UE XeSS -> Opti XeSS/FSR4 work  
>  
> *Regarding **XeSS** inputs, since **Unreal Engine plugin** does not provide depth, replacing in-game XeSS breaks other upscalers (e.g. Redout 2 as a XeSS-only game), but you can still apply RCAS sharpening to XeSS to reduce blurry visuals.* 
>
> *Regarding **FSR inputs**, FSR 3.1 is the first version with a fully standardised, forward-looking API and should be fully supported. Since FSR2 and FSR3 support custom interfaces, game support will depend on the developers' implementation. With Unreal Engine games, you might need [ini tweaks](https://github.com/optiscaler/OptiScaler/wiki/Unreal-Engine-Tweaks) for FSR inputs.*  
>
> **[2]** *Regarding **FSR4**, please check [FSR4 Compatibility list](https://github.com/optiscaler/OptiScaler/wiki/FSR4-Compatibility-List) for known supported games and general info.*
> 
> </details>


## Upstream community: [OptiScaler Discord](https://discord.gg/wEyd9w4hG5)

*Upstream support channels are not this integration's support channels. Report integration-specific issues in this repository.*

*This project is based on [PotatoOfDoom](https://github.com/PotatoOfDoom)'s excellent [CyberFSR2](https://github.com/PotatoOfDoom/CyberFSR2).*

## How it works?
* OptiScaler acts as a middleware, it intercepts upscaler calls from the game (_**Inputs**_) and redirects them to the chosen upscaling backend (_**Output**_), allowing user to replace one technology with another one. **Inputs -> OptiScaler -> Outputs**  
* _Or put more bluntly, **Input** is the upscaler used in game settings, and **Output** the one selected in Opti Overlay._
* _Same goes for FG options which are separated into **FG Input** and **FG Output**._

> [!NOTE]
> * Pressing **`Insert`** should open the Optiscaler **Overlay** in-game with all of the options (_`ShortcutKey=` can be changed in the INI file, or under **Keybinds** in the overlay_). 
> * Pressing **`Page Up`** shows the performance stats overlay in the top left, and can be cycled between different modes with **`Page Down`** (_keybinds customisable in the overlay_).  
> * If Opti overlay is instantly disappearing after trying Insert a few times, maybe try **`Alt + Insert`** ([reported workaround](https://github.com/optiscaler/OptiScaler/issues/484) for alternate keyboard layouts).

![inputs_and_outputs](https://github.com/user-attachments/assets/7ff37fd7-515f-488d-99ff-faa586e206fc)

## Which APIs and Upscalers are Supported?
Currently **OptiScaler** can be used with DirectX 11, DirectX 12 and Vulkan, but each API has different sets of supported upscalers.  
[**OptiFG**](#optifg--hudfix-experimental-hud-ghosting-fix) currently **only supports DX12** and is explained in a separate paragraph.

#### For DirectX 12
- XeSS (Default)
- FSR 2.1.2, 2.2.1
- FSR 3.X (and FSR 2.3.X)
- FSR 4.X (via FSR 3.X/4, _officially RDNA4 and RDNA3 dGPUs only_)
- DLSS

#### For DirectX 11
- FSR 2.2.1 (Default, native DX11)
- FSR 3.1.2 (unofficial port to native DX11)
- DLSS (native DX11)
- XeSS 2.X (native DX11, _Intel ARC only_)
- XeSS, FSR 2.1.2, 2.2.1, FSR 3.X w/Dx12 (_via D3D11on12_)$`^1`$
- FSR 4.X (via FSR 3.X/4 w/Dx12 interop, _officially RDNA4 and RDNA3 dGPUs only_)

> [!NOTE]
> <details>
>  <summary><b>Expand for [1]</b></summary>
>
> _**[1]** These implementations use a background DirectX12 device to be able to use DX12-only upscalers. There's a performance penalty up to 10-ish % for this method, but allows many more upscaler options. Also native DX11 implementation of FSR 2.2.1 is a backport from Unity renderer and has its own problems of which some were fixed by OptiScaler._
> </details>

#### For Vulkan
- FSR 4.X (via FSR 3.X/4 w/Dx12 interop, _officially RDNA4 and RDNA3 dGPUs only_)
- FSR2 2.1.2 (Default), 2.2.1
- FSR3 3.1 (and FSR2 2.3.2)
- DLSS
- XeSS 2.x

#### OptiFG + HUDfix (experimental HUD ghosting fix) 
**OptiFG** was added with **v0.7** and is **only supported in DX12**. 
It's an **experimental** way of adding FG to games without native Frame Generation, or can also be used as a last case scenario if the native FG is not working properly.  
* Currently supports FSR3-FG (requires HUDfix to avoid HUD ghosting), XeFG and FSR4-FG (ML model deals with the HUD, so may or may not require HUDfix).

> [!NOTE]
> This integration additionally exposes an experimental **NVIDIA DLSS-G / MFG output**. It relies on Streamline's presentation pipeline and is currently only expected to actually present extra frames in games that already integrate DLSS-G. In games without native frame generation, use **XeFG** or **FSR FG** as the output.

For more information on OptiFG and how to use it, please check the Wiki page - [OptiFG](https://github.com/optiscaler/OptiScaler/wiki/OptiFG).


## Installation
> [!CAUTION]
> _**Warning**: **Do not use this mod with online games.** It may trigger anti-cheat software and cause bans!_

> [!IMPORTANT]
> **For installation steps, please check the [**Wiki**](https://github.com/optiscaler/OptiScaler/wiki)**  

## Configuration
Please check [this](Config.md) document for configuration parameters and explanations. If your GPU is not an Nvidia one, check [GPU spoofing options](Spoofing.md) *(Will be updated)*

## Known Issues

> [!NOTE]
> **For a list of known issues, please check the [**Wiki**](https://github.com/optiscaler/OptiScaler/wiki)**.
> 
> Also worth checking the [Compatibility List](https://github.com/optiscaler/OptiScaler/wiki/Compatibility-List) for possible game issues and their fixes.

## Compilation

### Requirements
* Visual Studio 2022

### Instructions
* [编译依赖、子模块和可选运行库](docs/EXTERNAL-STEAM-PACKAGE.md)
* Clone this repo with **all of its submodules**.
* Open the OptiScaler.sln with Visual Studio 2022.
* Build the project

## Thanks
* @PotatoOfDoom for CyberFSR2
* @ImDreamt and MFGAdaUnlock-RenoDx contributors for the Ada MFG compatibility work
* @FakeMichau for continous support, testing and feature creep
* @QM for continous testing efforts and helping me to reach games
* @TheRazerMD for continous testing and support
* @Cryio, @krispy, @krisshietala, @Lordubuntu, @scz, @Veeqo for their hard work on (now outdated) [compatibility matrix](https://docs.google.com/spreadsheets/d/1qsvM0uRW-RgAYsOVprDWK2sjCqHnd_1teYAx00_TwUY)
* And the whole DLSS2FSR community for all their support

## Credit
This project uses [FreeType](https://gitlab.freedesktop.org/freetype/freetype) licensed under the [FTL](https://gitlab.freedesktop.org/freetype/freetype/-/blob/master/docs/FTL.TXT)

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the MFG compatibility attribution and license.

## License
Licensed under the **GNU General Public License v3.0**, same as upstream OptiScaler. See [LICENSE](LICENSE).

This is an unofficial integration fork: modifications are documented by this repository's history and in [NOTICE.md](NOTICE.md). Third-party components (including the GPLv3-derived `dlssg_sm86` runtime, the MIT-licensed MFGAdaUnlock-RenoDx work, and the DLSS-NR colour-composition attribution) are covered in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
