# Architecture

Developer notes for HDRScopes. For user-facing docs see the [README](../README.md).

## Stack

C++20 / DX11 / Dear ImGui (1.90.6, vendored clean in `third_party/imgui`).
Captures the desktop via DXGI Desktop Duplication as **scRGB FP16** (linear
Rec.709, 1.0 = 80 nits). An SDR output is captured as 8-bit sRGB and read
through an `_SRGB` view, so it reaches the scopes linear too, with SDR white
at 1.0 (80 nits). A rotated output's surface arrives in the panel's native
orientation; `CaptureSource` redraws it upright (`shaders/rotate_ps.hlsl`), so
the capture texture is always in desktop orientation. Color-conversion HLSL
adapted from SKIV's
`colorspaces.hlsli` (MIT, notice retained in the file).

## Pipeline

`CaptureSource` (DDA) → `IScope::Compute` (compute pass into a uint bin
texture) → `IScope::Render` (render-side resolve into an offscreen RT) →
`ScopePanel` (HDR-preserving image draw + `DrawOverlay` graticule/labels/
probe). `ScopeFactory` + `ScopePanel` host the 1/2/4-up layout.

- R, G and B are measured in the primaries of `Settings::rgbPrimaries`
  (`util/Primaries.h`, mirrored by `shaders/rgb_primaries.hlsli`): Rec.709
  (the capture's own), P3-D65 or Rec.2020. Auto is resolved every frame in
  `main.cpp` (`RgbPrimaries`): Rec.2020 for an HDR output, Rec.709 for an SDR
  one and for the test pattern. The waveform's RGB mode, the histogram's
  channel rows and the peak meter convert in their compute shaders, before
  binning or taking a maximum (per-channel peaks come from different pixels,
  so they cannot be converted afterwards); the hovered pixel is converted on
  the CPU (`ScopeFrame::probeChannels`). Luminance, the luminance trace's
  tint, the CIE scope, the vectorscope and the readout's 8-bit SDR row (sRGB
  code values) read the capture's scRGB as it is.
- A region or display that isn't available is never replaced by something
  else to scope. When the chosen region has no pixels on the captured output
  (window closed, hidden or minimized, rectangle on another monitor), or the
  output can't be captured, the main loop passes the scopes no source and
  draws the reason where they would be (`g_emptyTitle` / `DrawEmptyState` in
  `main.cpp`).
- The captured display is remembered by the graphics card's connector it is on
  (`CaptureSource::DisplayId`; `outputConnector` in `settings.ini`: the card's
  device path and the DisplayConfig target id). Its Windows device name
  (`\\.\DISPLAY2`) is not an identity: it numbers the card's image sources, and
  Windows can pair sources and connectors differently after a restart or when
  monitors come and go, so two monitors can trade names. DXGI knows displays
  only by that name, so `CaptureSource` looks the current one up from the
  connector each time it selects the output. The connector follows the port,
  not the monitor: swapping two cables swaps the displays, and a monitor moved
  to another port has to be picked again. (Also one that goes from DisplayPort
  to HDMI on the same socket through an adapter: each kind of connection there
  is a target of its own.) In return, a TV that reports another model code in
  another HDMI mode is still the same display.
- `CaptureSource` holds that display as a request that outlives it: while it is
  not attached nothing is selected, and the duplicator retry (every 500 ms)
  picks it up when it returns. `IsAttached()` tells "not connected" from
  "attached but can't be duplicated" (`IsLive()`). With nothing saved the
  choice is automatic: the first HDR display. `outputName` is saved as well,
  as the last known name. It decides only for a file from before
  `outputConnector`, and the capture then learns the connector. An even older
  file (`outputIndex`, a position in DXGI's output list) is converted to a name
  at start-up.
- `util/Settings` persists everything (plus window placement) to a
  `settings.ini` next to the exe — local-first/portable — falling back to
  `%LOCALAPPDATA%\HDRScopes` when the exe's folder isn't writable; a pre-1.0.1
  file there still loads and migrates on first save.
- `capture/RegionPicker` is the drag-to-select region picker: a topmost popup
  over the captured output with its own scRGB FP16 swapchain and a second
  ImGui context on the app's D3D11 device (no GDI). The frozen frame is a
  copy of `CaptureSource`'s texture, so on HDR outputs it is shown at its
  true nit values (8-bit SDR captures are viewed through an `_SRGB` SRV).
- `util/SdrWhite` queries the Windows SDR-white level.
- `util/UpdateCheck` is the startup update check: a background WinHTTP GET of
  `github.com/<repo>/releases/latest` with redirects disabled — the newest
  tag comes back in the 302 Location header, so no JSON or API quota.
- `util/PQ.h` mirrors the HLSL PQ math on the CPU for the overlays.
- The ImGui UI is drawn at the Windows SDR-white brightness on HDR outputs
  while the scope graphs keep their true HDR nit values.

## UI

`main.cpp` composes the window: the scopes fill it, with floating chrome on
top (a chip per panel for the scope type and that scope's settings, a toolbar
for zoom / layout / settings, the pixel-or-peak readout) and the settings
sidebar docked on the right (it overlays the scopes when the window is too
narrow to dock). The readout stays inside its panel, between the scope's axis
labels: `DrawHoverReadout` measures a ladder of ever more compact forms (row
names off, badge off, tight cells, then smaller type) and draws the first
that fits beside the chips, the toolbar and the waveform's reference-line
tags (`IScope::PlotHandles`). The scope chips and toolbar fade while the mouse is outside
the window. Scopes receive the same fade through `ScopeFrame::controlsAlpha`.
The waveform applies it to its reference-line tags (the number in a tag goes
only half as transparent) and shows a hot or dragged tag at full opacity. The
lines retain their own opacity setting.

Every plot runs under its panel's chip and the toolbar, since those fade
(`IScope::GetMargins` reserves room for labels only). The readout does not
fade: the panel it is over gives its plot the larger top margin a scope names
in `Margins::tReadout` (all but the waveform do). In the quad layout a column
of fixed-aspect scopes gets just the width its squares and its first row of
controls need, and the other column takes the rest.

- `util/UiTheme.h` holds the palette, style metrics and font roles. The
  backend writes ImGui vertex colors to the scRGB swapchain unconverted, i.e.
  as linear values, so theme colors are authored as sRGB hex and linearized
  there (`ui::C` / `ui::U`). Vertex colors are 8-bit, which leaves only a few
  distinct levels near black once linearized — the dark neutrals sit on those
  levels, and tinted darks are not available.
- `util/UiFonts.h` builds the atlas (Segoe UI, one entry per `UiFont` role)
  for the main window and the region picker alike.
- `util/UiKit` is the widget kit (switches, sliders, segmented controls,
  chips, line icons) on top of ImGui's item/ID machinery. Settings rows share
  one label-left / control-right grid; every `*Row` leaves a single last item
  covering the row, so `UiResetRow` (right-click reset + the changed-from-
  default dot) and `UiTip` (delayed tooltip) placed after it apply to the
  whole row.
- Each scope draws its own settings (`IScope::DrawControls`) into the
  sidebar's Scopes tab and its own graticule/labels (`DrawOverlay`).

## Shaders

Compiled at runtime via d3dcompiler. Shipped builds load from a `shaders/`
folder next to the exe; dev builds fall back to the source-tree path baked in
by CMake (`HDRSCOPES_SHADER_DIR`), so editing a `.hlsl` needs no rebuild —
just relaunch.

## Build

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output: `build/Release/HDRScopes.exe`. Static CRT, so the exe has no VC++
redistributable dependency.

## Key gotcha

`IDXGIOutput5::DuplicateOutput1` returns `DXGI_ERROR_UNSUPPORTED` unless the
process is **per-monitor DPI aware** (`SetProcessDpiAwarenessContext` at
startup).

## Known approximations / deferred work

- Parade scope is not yet implemented (the picker entry currently maps to
  Waveform).
- Vectorscope skin-tone line angle is an approximation (configurable);
  target positions are exact (75%/100% amplitudes of the Y'CbCr matrix).
  Its SDR mode re-encodes with the piecewise sRGB curve, the inverse of the
  decode ordinary SDR content goes through on the way to the capture, so it
  plots the code values the application output, whatever display gamma they
  were graded for. (Content that the application or Windows color-manages
  before composition is plotted as composited, not as authored.)
- Sub-0 RGB excursions (a colour outside the chosen RGB primaries) clamp to
  the bottom bin rather than rendering below the 0-line.
- An output on a different adapter than the app's D3D device cannot be
  duplicated (hybrid-GPU laptops); the Source tab says so, but there is no
  per-adapter device.
- No device-removed recovery (driver update / GPU reset): the app needs a
  restart.
- Protected/DRM content captures black — documented-as-acceptable.
- SDR signals (SDR desktop, or SDR content on an HDR desktop) read as the
  0–80-nit reference range; supported and documented. Graticule nit labels
  don't switch to SDR-relative values (add if requested).

## Releasing

Bump `project(HDRScopes VERSION x.y.z)` in `CMakeLists.txt`, add a
`## vx.y.z` section to `CHANGELOG.md`, commit, then tag `vx.y.z` and push the
tag — the `release` workflow builds, packages exe + shaders + licenses into a
zip, and publishes a GitHub Release with that changelog section as its body.
The exe carries a VERSIONINFO block (product name/version from the CMake
project version); releases are not Authenticode-signed.
