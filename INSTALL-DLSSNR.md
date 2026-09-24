# Install DLSS Neural Rendering

This fork is experimental. Do not use injection mods in anti-cheat-protected multiplayer games.

## Requirements

- A 64-bit game whose temporal upscaler reaches an OptiScaler D3D12 path. Native D3D12 is preferred;
  supported D3D11 and Vulkan games can use OptiScaler's D3D12 bridges.
- NVIDIA driver 616.56 or newer.
- The complete release archive from this repository. It includes `setup_windows.bat`, the
  `OptiScaler` backend folder, `OptiScaler.dll`, `OptiScaler.ini`, and `nvngx.dll_dlssnr.dll`.
- A separately obtained `nvngx_dlssnr.dll` 310.8 runtime appropriate for the GPU.

The two similarly named files are different and both are required:

| File | Purpose |
|---|---|
| `nvngx.dll_dlssnr.dll` | Open-source forwarder supplied by this project |
| `nvngx_dlssnr.dll` | NVIDIA-derived Neural Rendering runtime supplied separately by the user |

## Choose the correct runtime

| GPU | Runtime | SHA-256 |
|---|---|---|
| RTX 50 | Original NVIDIA-signed 310.8 | `E16BCF15E16E13F527491CDF7845B2FE6521A738D8F7C9C721866A8496E1FC8E` |
| RTX 20 / 30 / 40 | ShortFuse cross-generation 310.8 | `E67DEE209320CDAFE0E93E45675D7AA34323A53ACC57A72B2E40A181581C989A` |

For RTX 20/30/40, obtain the compatibility runtime from
[ShortFuse's pinned RenoDX thread](https://discord.com/channels/1408098019194310818/1543976771920330884).
The compatibility DLL automatically selects an FP16-oriented path on RTX 20/30, an Ada-compatible
path on RTX 40, and leaves the RTX 50 path unchanged.

The compatibility runtime is modified, so Windows reports the original NVIDIA signature as invalid.
That is expected for this exact hash, but it removes the assurance provided by Authenticode. Keep
security protection enabled, use only the pinned developer attachment, and verify the SHA-256 value:

```powershell
Get-FileHash .\nvngx_dlssnr.dll -Algorithm SHA256
```

## Install

1. Close the game and its launcher.
2. Find the directory containing the real game executable, which is often below the game's root.
3. Back up any existing proxy DLL, `OptiScaler.ini`, and OptiScaler installation.
4. Extract the entire release archive into that executable directory. Do not copy only the two DLLs.
5. Put the correct `nvngx_dlssnr.dll` from the table above in the same directory.
6. Run `setup_windows.bat`. It renames `OptiScaler.dll` to a proxy filename the game will load and
   creates an uninstaller. `dxgi.dll` is the usual first choice. The validated Cyberpunk 2077 setup
   used `dbghelp.dll` to coexist with its existing loaders.
7. Enable Neural Rendering in the `Insert` overlay, or edit `OptiScaler.ini`:

```ini
[DlssNr]
Enabled=true
; 0 = NR before SR/RR, 1 = NR after SR/RR (default)
SRPlacement=1
; 0 = NR before FG (default), 1 = NR after FG (native DX12 only)
FGPlacement=0
Passes=1
; Optional stable NR layer order. The editor also writes this key when layers are dragged.
; 1,2,3 is the legacy order; values are the stored Pass 1/2/3 identities, not stage numbers.
PassOrder=1,2,3
; auto = 100% of the active frame at every pipeline stage; an explicit value overrides this.
WorkingScale=auto
; Optional: hold DLSS-NR colour close to the game's frame while keeping luminance/detail.
ChromaGuard=1.01
```

Begin with one pass. RTX 20/30 use a much heavier FP16 path, so reduced model resolution may be
necessary. With `WorkingScale=auto`, the model follows the active frame at each stage. For example,
in `NR1 -> SR/RR -> NR2 -> FG`, a 1286x724 pre-SR frame gives NR1 a 1286x724 model target, while
the 1920x1080 SR/RR output gives NR2 a 1920x1080 model target. An explicit `WorkingScale=0.5`
applies the same fraction independently to each stage, so those targets become approximately
643x362 and 960x540 respectively.

The two placement controls describe the effective temporal pipeline. Super Resolution/Ray
Reconstruction must produce the image that Frame Generation consumes, so Frame Generation cannot
run before Super Resolution. The supported chains are:

| `SRPlacement` | `FGPlacement` | Effective chain |
|---:|---:|---|
| 0 | 0 | Original -> NR -> SR/RR -> FG |
| 1 | 0 | Original -> SR/RR -> NR -> FG |
| 0 | 1 | Rejected and migrated to `FGPlacement=0` for stability |
| 1 | 1 | Original -> SR/RR -> FG -> NR |

`FGPlacement=1` is applied in the FG provider's swap-chain Present seam, after the provider has
submitted its generated frame and before the real Present call. It currently works only for native
DirectX 12. Native Vulkan and D3D11/Vulkan-to-D3D12 bridge paths automatically fall back to the
before-FG position and show that fallback in the menu. Selecting both `SRPlacement=0` and
`FGPlacement=1` is rejected and migrated to the stable pre-SR/before-FG chain.

If you are reusing an INI from the y4my4my4m build, its `PreUpscale=true` key is also accepted when
`SRPlacement` is left at `auto` or omitted. The legacy `RunBeforeSR=true` key is still accepted and
is migrated to `SRPlacement=0`; when both legacy keys are present, `RunBeforeSR` wins.

`ChromaGuard` is an optional colour-stability control ported from the multi-pass DLSS-NR work. `1.00`
keeps the game's chroma exactly and lets only NR luminance/detail land; `1.01` is a conservative
starting point, while larger values allow more hue/saturation travel. Values below `1.00` disable it.
It is applied at the final composition seam, so it also covers pre-SR output after the model edit has
been brought back to the game's frame size. It is off by default for compatibility.

For DirectX 11, choose `Dx11Upscaler=dlss_12` (D3D11-on-12) when DLSS-NR is required. The bridge
passes the game's colour, depth and motion resources to the same DX12 NR path before/after the
upscaler; native `dlss` remains a native DX11 upscaler and does not provide this DX12 NR hand-off.

For a portable setup, leave the process filter disabled:

```ini
[ProcessFilter]
TargetProcessName=auto
```

Do not copy an INI containing another game's executable name. A mismatch intentionally puts
OptiScaler into pass-through mode, which means no menu and no Neural Rendering.

## Game notes

- **Baldur's Gate 3:** install beside `bg3.exe` / `bg3_dx11.exe` in `Baldurs Gate 3\bin`.
  Use `Dx12Upscaler=dlss` for `bg3.exe`, or `Dx11Upscaler=dlss_12` for `bg3_dx11.exe`.
- **Hogwarts Legacy:** install in `Phoenix\Binaries\Win64`; `dxgi.dll` was validated.
- **Cyberpunk 2077:** install in `bin\x64`; `dbghelp.dll` was validated on the development machine.
  Existing CET/RED4ext/ReShade loaders can require a different proxy or correct chaining.

Do not install the RenoDX DLSS add-on merely to obtain its compatibility runtime. This OptiScaler
fork drives `nvngx_dlssnr.dll` itself, and two Neural Rendering injectors can conflict.

## Dynamic pipeline and layer controls

The in-game **Pipeline editor** presents `SR/RR`, `NR`, and `FG` as draggable stages. It accepts
the three execution paths listed above and rejects permutations that the renderer cannot safely
provide. The **NR layer stack** can add or remove up to three sequential model layers. Dragging a
layer updates `DlssNr.PassOrder`, and both DX12 and native Vulkan use that order when creating and
evaluating the model features. Each layer card exposes its own Style, Intensity, Local structure,
Local tone, Skin structure, and Auto skin mask controls; later stored layers inherit pass 1 until
an override is set.

## Individual pass controls

Use the **NR layer stack** cards in the Pipeline editor to expand Pass 1, Pass 2, or Pass 3. Each
card contains Style, Intensity, Local structure, Local tone, Skin structure, and Auto skin mask.
Sliders commit when released to avoid rebuilding the model on every movement. Use **+ NR layer**
to activate a second or third layer; removing a layer leaves the stored profile available for later
reuse without running it.

Later passes inherit pass 1 unless overridden, except Local tone, which defaults to 0 to preserve
the earlier build's appearance. Reset on a later-pass slider clears its override. Intensity,
local structure, and local tone range from 0 to 2; skin structure ranges from -1 to 2, with -1
following local structure. The corresponding INI keys are `Pass2Intensity`, `Pass2LocalStructure`,
`Pass2LocalTone`, `Pass2SkinStructure`, and `Pass2AutoMask`, with matching `Pass3...` keys.
Use `auto` for the default behavior. Styles retain `Pass2Style` / `Pass3Style`.

These controls apply to D3D12 multipass and its bridges, and to native Vulkan multipass where the
requested layer count can be created successfully. The driver-proxy backend remains single-pass.
Preset hints are still transmitted at model creation, but a changed hint is not proof of a changed
model. They remain available under **Compatibility inspector (legacy model profiles)** in the menu
and in the INI for compatibility. The older fixed pass controls are intentionally kept there as an
audit path; the draggable layer cards are the primary editor.

## Padded DLSS input sizes

With a build containing the padded pre-SR fix and `SRPlacement=0` (or the legacy `RunBeforeSR=true`),
an origin-zero 2558x1439 image
inside a 2560x1440 colour texture runs NR at 2558x1439 when `WorkingScale=1`. The padding is not
processed or overwritten. This does not change the game's DLSS preset ratios. Non-zero colour
offsets and invalid rectangles still fall back after SR. The older release downloads do not gain
this fix through an INI change; the loaded OptiScaler proxy DLL must be updated.
See [validation and reporting instructions](docs/PADDED-PRESR.md).

## Neural Rendering with native Ray Reconstruction

In a game that already supports RR, enable RR in the game's settings and enable
**Apply after Ray Reconstruction (DX12)** in OptiScaler's Neural Rendering menu. The master
**Enable Neural Rendering** switch must also be on. Equivalent INI settings:

```ini
[DlssNr]
Enabled=true
ApplyAfterRR=true
RRPasses=1
RRWorkingScale=0.5
```

RR reconstructs and upscales first. NR then processes that output before frame generation.
`RunBeforeSR` does not override this order. At 4K output, `RRWorkingScale=0.5` runs NR at
1920x1080 and resizes its edit for composition; it does not reduce RR's own resolution.
`RRPasses=1..3` is independent of ordinary `Passes`, while per-pass model profiles are shared.
Switching between SR and RR rebuilds NR history even when their dimensions match.
These controls apply to D3D12 and its bridges, not the upstream native Vulkan NR path.

If Cyberpunk's RR option is greyed out with this fork, avoid the `d3d12.dll` proxy: an
[upstream report](https://github.com/Dagherbou/OptiScaler_DLSSNR/issues/8) confirmed that using
`dxgi.dll` resolved a Streamline conflict. Back up existing loaders before changing the proxy.
Keep the game's genuine `nvngx_dlssd.dll` (RR) separate from `nvngx_dlssnr.dll` (NR).
For an RR-only comparison, disable the master NR switch; “Apply the model” merely hides the edit
and still incurs NR's GPU cost. Successful RR initialization alone does not prove image quality.

## Diagnose a missing menu

Set:

```ini
[Log]
LogToFile=true
LogLevel=2
```

Then launch into a rendered scene and press `Insert` (`Alt+Insert` can help on some keyboard layouts).

- No `OptiScaler.log` beside the executable: the proxy was not loaded. Check the directory, proxy
  filename, antivirus quarantine, and conflicts with another DLL using the same proxy name.
- The log says `OptiScaler ... loaded` and `working as ...`: injection succeeded. A remaining problem
  belongs to the overlay input or Neural Rendering initialization, not the loader.
- `Waiting for a supported upscaler call` means the hook has not seen a usable SR/RR evaluate yet.
  Enter a rendered scene; for DX11 set `Dx11Upscaler=dlss_12`. For Vulkan, confirm that the game is
  actually using a native DLSS/OptiScaler Vulkan path rather than a different renderer.
- `Waiting for Vulkan inputs` means the native Vulkan hook was reached but the parameter block is
  incomplete. The message identifies whether output, depth, motion vectors, or the image region is missing.
- `Off for this session (Vulkan)` is an initialization or model-load failure. Use the reason shown in
  the menu together with the matching `DLSS-NR Vulkan:` log line.
- `the model would not initialise`: on RTX 20/30/40, first check that the runtime hash is the
  compatibility `E67DEE...` build rather than the original `E16BC...` build.
- The menu toggles but does not accept input: try `[Hotfix] ManualInputPolling=true` and test without
  conflicting overlays.

## Apply NR to the finished picture

Turn on **Apply NR to the finished picture** in the Neural Rendering menu to apply the effect after the game finishes its lighting and effects. This can help with green noise. It works with frame generation on or off and is off by default.

This option currently supports native DirectX 12 games using supported SDR, HDR10 or scRGB screen formats. HDR is detected automatically; no extra HDR setting is needed. It can also change the HUD and menus. Test the look and performance in your game.

With this option on, NR runs on the finished native-DX12 picture. The SR/FG placement controls are
used by the normal upscaler path when **Apply NR to the finished picture** is off; they do not move
this explicit finished-picture pass. Model strength, colour, precision and resolution still work.
If the game does not provide usable picture/depth/movement data, NR skips that picture; the status
line explains known unsupported cases. It does not fall back to the earlier hook, which could bring
the green noise back.

The INI setting is `[DlssNr] FinishedPicture=true`. Turn it off to return to your previous placement settings. Native Vulkan and the DirectX 11/Vulkan bridges are not supported by this option.


To run the model before upscaling but apply its changes to the finished picture, enable **Apply NR to the finished picture** and select the pre-SR placement. This uses the existing private DLSS path to upscale the saved changes. The game's picture stays unchanged until the final application, and NR is not run a second time.

This combination is experimental. It converts the saved changes into bounded relative colour adjustments because the game's final tone mapping is not available to the mod. It can look different from running the model directly on the finished picture. It supports the SDR, HDR10 and scRGB output paths in native DirectX 12, with normal frame generation on or off. Ray Reconstruction and the separate NR every second frame mode are not supported in this combination. A separate DLSS pass still has a GPU cost; a smaller NR input does not guarantee a faster overall frame.

The NR timing is **elapsed GPU time**, including delays while other GPU work runs. It is not the number of milliseconds added to each game frame. Applying NR later can increase this reading without lowering FPS. Compare FPS in the same scene to judge the performance change. With the pre-SR combination, this timing covers NR itself; the separate DLSS pass and final application also take GPU time.
