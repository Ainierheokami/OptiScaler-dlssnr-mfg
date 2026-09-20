# Pre-SR placement and persistent multipass

This experimental branch adds two opt-in controls to the `[DlssNr]` section:

- `RunBeforeSR=true` runs Neural Rendering on the colour input immediately before Super Resolution.
  The default is `false`, preserving the v0.2.0 post-upscale seam. Originally Ray
  Reconstruction/DLSSD was forced to stay post-upscale; the v0.7.4 unification lifted that, and
  `RunBeforeSR` now applies to combined RR+SR too — see "Across-RR residual" below for why the
  naive combination is weak and what `ResidualAcrossRR` does about it.
- `Passes=N` selects one to three sequential model layers. The default is `1`.
- `PassOrder=1,2,3` maps the stored Pass 1/2/3 identities onto those sequential evaluations. The
  default preserves the legacy order; the in-game layer editor may persist another permutation.
- `Pass2Preset`, `Pass2Style`, `Pass3Preset`, and `Pass3Style` optionally select a different built-in
  profile for later layers. `auto` inherits pass 1. These are profiles inside one model runtime, not
  separate model DLLs.

## Multipass lifetime and data flow

Every layer owns a persistent NGX feature and temporal history. A missing feature is created in one
submission and remains pending until a GPU-written Vulkan event or the matching DX12 submission
epoch confirms that creation completed; no Neural Rendering feature is evaluated on the command-list
recording that created it. Native DX12 uses the wrapped Present count, while native Vulkan uses event
completion markers. At most one extra feature is created per callback. A failed extra creation is
latched rather than reusing the main feature or retrying every frame.

Preset and style are read when a layer's feature is created. Pass 1 uses `Preset` and `Style`; later
passes inherit those values unless their override is set. Changing an active layer's profile parks the
whole generation for deferred release and rebuilds it through the same one-feature-per-submission
sequence. Changing an inactive layer does not disturb pass 1; its profile is read when that layer is
later enabled.

The order is resolved before the tuning comparison on both backends. A drag therefore changes which
stored layer is created/evaluated at each sequential position; it is not a presentation-only reorder.

The frame is encoded once. Its base proxy remains immutable while model answers ping-pong through two
same-format, same-size resources:

`base -> A -> B -> A` (as needed for one, two, or three layers)

The final answer is composed once against the immutable base. This keeps matched-residual transfer
cumulative (`final - base`) without compounding colour/transfer settings. Local tone is applied by the
first model layer only. A camera cut resets every active layer; a newly created extra layer is also
reset on its first evaluation.

Features and scratch resources are released only after the device is idle on tuning, raster, format,
placement, or working-size changes so in-flight frame-generation work cannot retain freed objects.

## Resource-state rules

Post-SR output uses the existing output-arrival state. Pre-SR colour arrives and is returned as a
non-pixel shader resource. If Color has no UAV flag, composition writes to an owned scratch texture and
copies back instead of binding an illegal UAV.

## Guardrails

- Pass count is clamped to `1..3`; historical testing found later layers converged while cost and
  artifacts continued to grow.
- The driver-proxy backend remains single-pass and logs the effective fallback.
- Origin-zero padded or max-sized Color allocations are copied to an active-sized UAV texture before
  encode/model/resolve, then only the edited active rectangle is copied back. The game's padding and
  resource state are preserved. The compact texture shares the scratch set's deferred retirement;
  changes in active resolution rebuild NR features/history as usual. No shader or guide-coordinate
  resampling is introduced by the crop. The extra copies are inside NR's GPU timing interval.
- Non-zero colour offsets, partial/out-of-bounds active sizes and unsupported texture layouts still
  fall back post-SR. Both absent active-size values retain the resource-size interpretation.
- Placement is part of the rebuild key even when pre/post surfaces happen to share dimensions and
  format (for example DLAA).
- Working scales from 25% through 200% remain supported; the ping-pong resources use model-work size.

## Across-RR residual (experimental)

See [the maintained integration notes](../../../docs/RESIDUAL-ACROSS-RR.md) for the private colour resolve, signed temporal history, guarded post-RR composition, and validation limits.
