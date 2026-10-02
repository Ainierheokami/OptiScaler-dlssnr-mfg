# OptiScaler-dlssnr-mfg heokami-024 (Private Test Build)

## heokami-024

- Confirmed the DLSS-NR startup crash fix for Unreal Engine login/loading before game content is entered.
- Added resource-contract and submission-epoch startup gating (`StartupGuard=auto`) so NR no longer relies on a hard frame timer by default; `StartupGuard=frames` remains as an explicit compatibility fallback.
- Hardened NR resource retirement, descriptor-slot fencing and reset/option-change lifecycle handling across isolated contexts.
- Release package rebuilt from the verified x64 Release output; MFG was not changed as part of this crash fix.

## heokami-023

- Restored native Ada MFG as the default for RTX 40 while keeping explicit `false` values as reliable disable switches.
- Treats missing/`auto` Ada MFG settings as enabled without removing GPU checks, signature validation, patch rollback, or Ampere/Turing fallback ownership.
- The supplied diagnostic bundle did not show evidence that MFG caused the reported startup crash.


Welcome to **OptiScaler-dlssnr-mfg (heokami-024)**! 🚀 🎮

### 🧩 Historical heokami-014 changes:
- **Optional FX final filter**: adds a DX12-only post-processing pass after FG or finished-picture NR and before the overlay, with brightness, exposure, contrast, color, tone, detail, denoise, blur, bloom, vignette, chromatic aberration and film-grain controls.
- **Safe default**: `FX.Enabled=auto` resolves to disabled, so existing profiles and the default startup path do not record any additional command lists. Unsupported formats, interop/DXVK paths and non-direct queues are skipped.
- **Scope**: curves, HSL and LUT resources are intentionally not implemented in this build; the new effects are lightweight display-space approximations and use no new third-party code.
- **Temporal FX smoothing**: the final filter can blend each filtered frame with the previous filtered output to reduce color pumping from camera movement and FG/NR frame-to-frame changes. Configure `FX.TemporalSmoothing=0.10-0.25` for light smoothing; `0` preserves the old per-frame behavior and higher values may cause motion ghosting.

- **Evaluation-aware rebuild barrier**: in `NR1 -> SR/RR -> NR2 -> FG`, a context that discovers a resolution, placement or tuning rebuild after another isolated context has already evaluated now defers `CreateFeature` to the next submission epoch. The deferred context gets creation priority first; the other context cannot evaluate until that create has safely crossed a submission boundary.
- **Command-list early-exit hardening**: ordering gates now return before creating the root-state envelope, so a skipped call cannot append restore commands to the game's D3D12 list. The active-list proxy probe is also disabled because its diagnostic extra `CreateFeature` calls could trigger the same Unreal RHI `CommandList->Close()` `E_INVALIDARG` failure.
- **Regression coverage**: the NR pipeline smoke test now covers same-epoch evaluation deferral, owner-first retry, release of the latch, and rebuilds discovered after evaluation.

### 🧩 What's New in heokami-011:
- **D3D12 feature-create serialization**: isolated DLSS-NR contexts now coordinate
  feature creation by command list and submission epoch. In `NR1 -> SR/RR -> NR2 -> FG`,
  the second context skips only its unsafe create attempt when the list is already owned,
  leaving its state retryable for the next submission instead of recording work that can
  make Unreal Engine RHI fail at `CommandList->Close()` with `E_INVALIDARG`.
- **Previous working-size fix retained**: automatic `NR1 -> SR/RR -> NR2 -> FG`
  still evaluates NR1 at the active pre-SR render size and NR2 at the active post-SR/RR
  output size. An explicit `WorkingScale` remains a per-stage fraction.
- **Documentation alignment**: the INI template and installation guide describe the
  actual automatic behavior instead of the old implicit 0.67x post-SR policy.

### 🧩 What's New in heokami-008:
- **D3D12 command-list crash hardening**: DLSS-NR now tracks the active Color and private pre-SR result states while recording recovery copies, removes a duplicate NPSR-to-UAV transition, and retires private scratch resources when a repair barrier cannot be recorded.
- **Failure propagation**: guide, resolve-scratch and residual-history recovery failures no longer get reported as a successful frame, preventing later dispatches from reusing an untrusted resource state.
- **Package identity**: this build is versioned separately from heokami-007 so the fix can be tested without replacing the previous package.

### 🧩 What's New in heokami-007:
- **DX12 startup crash hardening**: invalid descriptor/resource-state inputs are rejected before command recording, barrier failures no longer continue into unsafe copies, and extended root-state restoration skips unvalidated descriptor tables.
- **Descriptor heap safety**: descriptor-heap tracking is bounded to the D3D12 limit and ignores malformed heap lists instead of writing past the tracking buffer.
- **Diagnostics preserved**: the release package keeps the DLSS-NR smoke-test and logging improvements from the previous integration milestones.

### 🧩 What's New in heokami-004:
- **Vulkan MFG safety**: RTX 20/30 Vulkan sessions suppress the Windows SM75/SM86
  sidecar and expose a safe 1X capability instead of entering the incompatible path.
- **Dynamic DLSS-NR runtime alignment**: the supported `NR`, `SR/RR`, and `FG`
  arrangements are now driven consistently by DX12 and native Vulkan runtime boundaries,
  including split NR chains, with safe fallback for unsupported crossings.
- **Scoped temporal reset**: pipeline changes reset DLSS/DLSSD history for the requested
  evaluate only, so reused game parameter tables do not retain `Reset=1` on later frames.

### 🧩 What's New in heokami-003:
- **Primary dynamic UI**: the draggable `SR/RR`, `NR`, and `FG` pipeline editor is now the default control surface.
- **Compatibility inspectors**: legacy placement and per-pass controls are collapsed by default, while INI preset hints remain available for audits and keyboard-driven workflows.
- **Documentation**: installation guidance now points to the live NR layer cards and records the compatibility path.

### 🧩 What's New in heokami-002:
- **Dynamic DLSS-NR pipeline editor**: drag the supported `NR -> SR/RR -> FG`,
  `SR/RR -> NR -> FG`, or native-DX12 `SR/RR -> FG -> NR` stages in the in-game menu.
  Unsupported permutations remain rejected by the editor.
- **Dynamic NR layer stack**: add or remove up to three layers, drag active layers
  into a new execution order, and tune each layer's style, intensity, local structure,
  local tone, skin structure, and automatic skin mask independently.
- **Runtime synchronization**: the saved `DlssNr.PassOrder` is interpreted by both
  the DX12 and native Vulkan backends; the UI order is the actual model order.

This build combines the DLSS-NR integration from Dagherbou/OptiScaler_DLSSNR
with the experimental Multi Frame Generation work from evairx/OptiScaler-MFG.

### 🧱 Baseline carried forward from heokami-001:
- **DLSS-NR integration**:
  - Adds the optional DLSS 5 Neural Rendering module, forwarder, DX12/Vulkan
    composition path, exposure tools, and in-game configuration panel.
- **OptiFG $\to$ Real NVIDIA DLSS-G Hardware MFG Bridge**:
  - Restored Streamline swapchain hooks (`hooks` and `exclusive_hooks` in `sl.dlss_g.json`) when DLSS-G is the active frame generation output (`activeFgOutput == FGOutput::DLSSG`). Allows `sl.dlss_g.dll` to intercept `IDXGISwapChain::Present` and execute real hardware frame interpolation on NVIDIA Tensor Cores.
  - Preserves `sl::kFeatureDLSS_G` and `sl::kFeatureReflex` feature loading in OptiFG mode so Streamline properly initializes the NVIDIA DLSS-G interposer and plugin pipeline.
  - Enables architecture spoofing for DLSS-G output on Ampere and Turing GPUs so RTX 30 and RTX 20 series can run real Tensor Core MFG through OptiFG.
- **Direct Color/HUDLess Buffer Feeding to DLSS-G**:
  - Automatically feeds the upscaled output buffer directly as `FG_ResourceType::HudlessColor` with `UntilPresentFromDispatch` validity if HUD fix did not capture a separate buffer, satisfying DLSS-G's color buffer requirements in games like *Running Train*.
- **DLSS-G Runtime Diagnostic Logging**:
  - Added real-time status inspection of `slDLSSGGetState` after dispatch, actively logging warnings for any flag failures (`eFailCommonConstantsInvalid`, `eFailReflexNotDetectedAtRuntime`, `eFailGetCurrentBackBufferIndexNotCalled`, etc.).
- **Fallback Outputs Intact**:
  - Preserves full fallback support for FSR 3.1 FG and XeFG when user selects them.

---

### 🌟 Major Highlights & New Features

#### 🧠 Intelligent Unified Multi-Frame Engine (RTX 20 / RTX 30 / RTX 40)
- **Automatic Architecture Detection**:
  - Detects your GPU model and architecture ID automatically on startup.
  - The menu shows your detected GPU architecture: `Ada (RTX 40)`, `Ampere (RTX 30)`, or `Turing (RTX 20)`.
  - Toggling **Unlock MFG** automatically engages the correct unlock path without requiring manual configuration or conflicting settings.
- **Ampere & Turing Native Sideloading (SM86 / SM75)**:
  - Sideloads `OptiScaler/dlssg_sm86/dlssg_sm86.dll` in a safe background worker outside `DllMain`.
  - **Elimination of 2X Lock on RTX 30 / RTX 20**:
    - Previously, Streamline queries reported `numFramesToGenerateMax = 1`, causing games like *Crimson Desert* to lock to 2X and report MFG as disabled.
    - OptiScaler now reports `numFramesToGenerateMax = 3` and `DLSSG.MultiFrameCountMax = 3` across Streamline hooks and NGX parameters.
    - Added **Multi-Frame Ratio** dropdown (`2X`, `3X`, `4X`) directly into the OptiScaler menu for RTX 30 / RTX 20, allowing players to force 3X or 4X in real time without restarting the game.
  - **Fluidity & Stutter Elimination**:
    - Companion `dlssg_sm86.ini` is now synchronized and written to the game root, DLL folder, and OptiScaler directory.
    - Defaults `KernelImage=PTX` to ensure driver JIT compilation matches the physical SM architecture, eliminating shader compile stalls and erratic FPS drops.
    - Added **Hardware Bilinear (Fast Sampling)** toggle in the menu for RTX 30 (SM86), written to `dlssg_sm86.ini` and consumed by the runtime.
    - **Not implemented in this build**: the **Quality Guard (Anti-Flicker)** checkbox is read from the INI and shown in the menu, but no consumer applies `FGDLSSGQualityGuard`.
- **Ada Lovelace Native In-Memory Retargeting (RTX 40)**:
  - Preserves the proven zero-allocation Blackwell `sm_120` -> `sm_89` in-place kernel retargeting for ratios up to 6X.
  - Retains in-memory redirection of older game-bundled DLSS-G to OptiScaler's modern v310.7.129 package.
- **Definitive Multi-Frame Architecture (2X, 3X, 4X, 5X, 6X)**:
  - Fully incorporates and ports the ReShade `MFGAdaUnlock-RenoDx` engine directly into OptiScaler's native binary (`dxgi.dll`) without needing ReShade, external hooks, or sidecar add-ons.
  - **In-Memory Dynamic Redirection of DLSS-G & Streamline**:
    - When a game attempts to load an older bundled DLSS-G (such as v3.7.0 in *Silent Hill 2*), OptiScaler intercepts the `LoadLibrary` call in memory and automatically redirects it to OptiScaler's modern `nvngx_dlssg.dll` v310.7.129.0 package.
    - Redirection resolves the `partial match (Adv:0 Val:0 Kernels:0)` case and lets the retargeting step process the embedded interpolation kernel containers of the modern module (31/31 on DLSSG 310.7).
  - **In-Place Dynamic Kernel Retargeting (`sm_120` -> `sm_89`)**:
    - Rewrites Blackwell interpolation kernels to Ada Lovelace architecture directly in memory upon DLL loading.
    - Addresses the previously observed crashes when switching between 2X, 3X, 4X, and 6X in the tested titles.
  - **Kernel retargeting scope (as implemented)**:
    - Rewrites the `.target sm_120` directive to `.target sm_89` inside the embedded PTX container of every detected FATBIN and parks the Ada cubin images (see `MfgUnlock.cpp`). Measured at 31/31 containers on DLSSG 310.7 and 33/33 on 310.1.
    - **Not implemented in this build**: the midpoint temporal reconstruction (`%f134`/`%f136`) and the automatic software RSYNC / flip-metering pacer claimed by earlier revisions of these notes. `DLSSG.ForceFlipMeteringOff` is parsed from the INI but is not applied anywhere.
  - **Resource & Struct Flow (Anti-Crash)**:
    - Preserves game scene buffers and the original Streamline struct versions without artificial overrides or tag zeroing.
    - Known risk: HUD/UI composition mismatches can still produce black lines or black screens in some titles; see `MFG_IMPLEMENTATION.md` for the pending guard work.
- **Turing & Ampere Support (RTX 20 & RTX 30 series)**:
  - Uses a separately distributed SM86/SM75 runtime (`OptiScaler/dlssg_sm86/`) instead of the NVIDIA-signed module: a third-party CUDA re-host of the DLSS-G model, capped at 3 generated frames (4X), with optional hardware bilinear sampling.
  - Runs on the GPU's Tensor Cores; it is not the official NVIDIA MFG pipeline and has no Blackwell hardware flip metering.

#### 🛠️ Seamless In-Game Menu & OptiFG Unification
- **OptiFG Multi-Frame Generation (2X, 3X, 4X, 5X, 6X)**:
  - The DLSS-G/MFG output is exposed for the OptiFG (upscaler) input and synchronizes `DLSSG.MultiFrameCountMax`, `DLSSG_Dx12::GetMaxInterpolationCount()`, and `SetInterpolatedFrameCount()` across Streamline.
  - Important limitation: in games without native DLSS-G/Streamline frame generation, this path is not expected to present additional frames, because the provider needs Streamline's presentation pipeline. Use **XeFG** or **FSR FG** as the output in those games.
- **Unified Menu Flow (No More Duplicate DLSS-G Sections)**:
  - Eliminated confusing redundant sections in the menu.
  - When playing games with **Native DLSS-G** (Cyberpunk, Wukong, Silent Hill 2), only the Native Game DLSS-G section is shown.
  - When playing games with **OptiFG** (`FG Output = DLSSG`), all controls (`Active`, `Unlock MFG`, and `Multi-Frame Ratio`) are consolidated into a single unified control block that applies dynamically in real time.
- **Custom Branding**:
  - OptiScaler in-game UI displays: `OptiScaler-dlssnr-mfg heokami-004 - <GameExe>`.

---

### 📦 What Comes Bundled:
- **OptiScaler-dlssnr-mfg heokami-004** (`dxgi.dll` with AdaMFGUnlock & DLSS-G Tensor Core unlockers)
- **dlssg_sm86 runtime** (`OptiScaler/dlssg_sm86/` with `dlssg_sm86.dll` & optimized PTX JIT profile)
- **NVIDIA Streamline 2.7.x binaries** (`sl.interposer.dll`, `sl.common.dll`, `sl.dlss_g.dll`, `nvngx_dlssg.dll` v310.7.129.0)
- **AMD FidelityFX SDK** (FSR 3.1 & FSR 2.2 upscalers and FG)
- **Intel XeSS SDK** (XeSS and XeFG)
- Automated installation script (`setup_windows.bat`)

---

### 🎮 Installation Instructions

1. **Extract all files**:
   - For **Unreal Engine** games (e.g., *Silent Hill 2*, *Black Myth: Wukong*, *Star Wars Jedi: Survivor*):
     Extract the archive directly into the directory where the shipping binary lives, e.g.:
     `<GameFolder>\SHProto\Binaries\Win64\` (or `<GameFolder>\<GameCode>\Binaries\Win64\`), **NOT** in the root launcher folder.
   - For standard games:
     Extract into the main folder where the game's `.exe` is located.
2. Run `setup_windows.bat` (or rename `OptiScaler.dll` to `dxgi.dll`).
3. Launch the game and press **`Insert`** to open the OptiScaler menu.
4. Check **`Unlock MFG`**, click **Save Settings**, and restart the game.
5. On the next launch, enjoy native DLSS Frame Generation running on your Tensor Cores!
