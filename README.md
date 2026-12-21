# HDRScopes

<img align="right" width="110" src="docs/img/icon.png" alt="HDRScopes icon">
**Real-time video scopes for the live Windows HDR signal.**
Waveform · Histogram · Vectorscope · CIE Chromaticity — reading the actual
scRGB FP16 pixels Windows composites to your display.

[![Release](https://img.shields.io/github/v/release/Shadetail/HDRScopes)](https://github.com/Shadetail/HDRScopes/releases/latest)
[![License: GPLv3](https://img.shields.io/badge/license-GPLv3-blue)](LICENSE)
[![Build](https://github.com/Shadetail/HDRScopes/actions/workflows/build.yml/badge.svg)](https://github.com/Shadetail/HDRScopes/actions/workflows/build.yml)

Traditional scopes live inside an NLE and only see that app's own timeline.
HDRScopes instead captures the Windows desktop itself (DXGI Desktop
Duplication, scRGB FP16 — the real composited HDR signal), so it can measure
what nothing else can: games, video players, YouTube in a browser, your own
code, another grading app such as Unreal Engine or Lightroom / Adobe Camera
Raw, or simply the desktop as a whole. If Windows draws it in HDR, HDRScopes
can put it on a scope — live, at ~110 FPS for a 4K capture.

<p align="center">
  <img src="docs/img/hero.png" alt="HDRScopes waveform of a live 4K HDR feed">
  <br>
  <sub><i>Colorized RGB waveform of a live 4K HDR feed on the 0–10,000-nit log
  axis. Circles: the hover probe marking the pixel under the cursor.</i></sub>
</p>

## Scopes

- **Waveform** — per-column PQ-nit histogram over a fixed 0–10,000 nit log
  axis. Luminance or RGB mode, optional colorize (the source's own colors,
  or a nit-level heatmap of the luminance trace), extents display (colored
  points or a supersampled 1-px envelope line), draggable custom reference
  lines, and an SDR-white vertical-zoom mode that pins the axis top to the
  current Windows SDR-white level.
- **Histogram** — pixel count per nit bin: stacked L/R/G/B bands, overlaid
  RGB, or luma only.
- **Vectorscope** — Y′CbCr chroma in your choice of PQ (HDR, absolute-nits)
  or Rec.709 (SDR) encoding, with 75%/100% primary/secondary targets and a
  skin-tone line.
- **CIE Chromaticity** — 1931 xy or 1976 u′v′, with the spectral locus,
  Rec.709 / P3 / Rec.2020 gamut triangles, and the D65 white point.

Layouts: single scope, 2-up, or 4-up, each panel with its own scope choice and
settings; the multi-panel layouts can be stacked top-to-bottom for a portrait
monitor. Hover any pixel of the captured screen and each scope marks where
that pixel lands (white = luminance, R/G/B circles), with a nit readout at the
cursor. The top-center readout lists that pixel's L/R/G/B nits, or the scoped
region's peaks when nothing is hovered: L is the luminance of the brightest
pixel, while R, G and B are four independent per-channel maxima (the largest
of the three is the MaxCLL-style figure other tools report). In a full-screen
game the hidden cursor usually rests at the center of the screen, so the
readout follows the crosshair: aim it at a highlight to read its nits. To keep
the readout on the peaks instead, wherever the mouse is, set Settings > View >
Readout > "Show" to "Peaks". Next to the channels, AVG is the region's average
luminance — the frame's overall light level, the mean luminance of every pixel
in the region, in nits (Settings > View > Readout > "Average luminance" turns
it off).

<p align="center">
  <img src="docs/img/quad.png" alt="4-up layout: waveform, CIE chromaticity, histogram, and vectorscope">
  <br>
  <sub><i>The 4-up layout reading one live frame — waveform, CIE chromaticity,
  histogram, and vectorscope, with the hover probe marking the same screen
  pixel in every panel.</i></sub>
</p>

## Download

Grab the latest zip from **[Releases](https://github.com/Shadetail/HDRScopes/releases/latest)**,
unzip anywhere, run `HDRScopes.exe`. No installer, no dependencies, no
telemetry. Fully portable: settings persist to a plain-text `settings.ini`
next to the exe, so deleting the folder removes every trace, and separate
copies of the app can keep separate setups. (If the folder isn't writable —
e.g. Program Files — settings fall back to `%LOCALAPPDATA%\HDRScopes`.)

On startup the app asks github.com whether a newer release exists and shows a
small notice if so — nothing is sent beyond the request itself, nothing is
installed automatically, and the check can be turned off under Settings >
App > Updates.

**Requirements:** Windows 10 (1809+) or Windows 11 · any DX11-capable GPU ·
HDR or SDR output. SDR signals (an SDR desktop, or SDR content on an HDR
desktop — same thing to the capture) are read the HDR-compatible way, as the
0–80-nit reference range, and the scopes fully support working there: the
waveform supports an SDR-white zoom, the hover readout shows 8-bit SDR
values, and the vectorscope supports Rec.709 (SDR) encoding. The one thing
missing is SDR-relative nit labels on the graticules — ask in Issues if you
need that.

## Usage

<img align="right" width="260" src="docs/img/controls.png" alt="Settings sidebar">

- **Settings** (top-right toolbar) opens the settings sidebar, which docks
  beside the scopes. Its tabs: *Source* (monitor / window / dragged screen
  region — the drag picker previews the frozen screen in true HDR — and
  sampling quality), *Scopes* (each panel's scope and its options), *View*
  (layout, graticule, readout, cursor aids) and *App*. Rest the mouse on any
  setting for an explanation (tooltips can be turned off under App);
  right-click any setting to reset just it — a dot marks the ones you changed.
- **Layouts** — the three layout buttons in the toolbar switch between 1, 2
  and 4 panels. Each panel has a chip at its top-left: the scope's name opens
  the scope picker, and the button beside it opens that scope's settings.
  Click the active 2- or 4-panel button again, or right-click it (or toggle
  Settings > View > "Stack vertically"), to flip the multi-panel layouts
  between side-by-side and stacked top-to-bottom — for a portrait monitor; in
  the stacked 4-panel grid, panel 2 goes under panel 1.
- **Navigate** — mouse-wheel zoom (to cursor), middle-drag pan. A zoomed
  panel shows its zoom next to its chip (click to reset that panel); the
  toolbar's zoom button resets every panel.
- **Reference lines** — add draggable horizontal nit markers on the waveform
  (log-scaled drag, `Shift` = finer).
- **Heatmap** — in the waveform's Luminance mode, Settings > Scopes >
  Colorize > "Colors" > "Heatmap" colors the trace by its nit level instead
  of by the source's colors, on the scale of the luminance heatmap in
  [Lilium's HDR analysis](https://github.com/EndlesslyFlowering/ReShade_HDR_shaders):
  cyan at 100 nits, green at 203, yellow at 400, red at 1,000, magenta at
  4,000 and blue at 10,000. The trace stays white up to the level set under
  "Color above", so only the highlights are in color: 100 nits by default,
  and yours to set to whatever counts as SDR white for what you are measuring
  (80, 203, a game's paper white). The colors keep their nit levels wherever
  that level is.
- **RGB primaries** — R, G and B (RGB waveform, histogram, readout) are
  measured in Rec.709, P3-D65 or Rec.2020 primaries: Settings > Source >
  "RGB primaries". Auto, the default, follows the captured display: Rec.2020
  for an HDR display — the signal an HDR10 display receives, and what DaVinci
  Resolve's scopes show on a Rec.2020 timeline — and Rec.709 for an SDR one.
  Luminance, the CIE diagram and the vectorscope don't depend on it, and
  the readout's 8-bit SDR values are always sRGB.
- **Low-pass filter** — some sources draw thin, evenly spaced horizontal
  bands across the RGB waveform, video players especially, and most visibly
  with Rec.2020 primaries. Settings > Scopes > "Low-pass filter" hides them
  by averaging each column with its neighbors. It is off by default, because
  it changes what the trace shows, and it starts at its lightest: strength 1,
  with the extents left unfiltered ("Apply to extents" off) so a
  single-column peak keeps its full height.
- **Quality** — presets from Low to Per-pixel trade bin-grid and sample
  density for speed; optional bilinear source downsample suppresses
  nearest-sampling noise; optional FPS limiter.
- The UI is drawn at the Windows SDR-white brightness on HDR outputs, while
  the scope traces keep their true HDR nit values.

## Known limitations

- No parade scope yet, as I never personally found it useful — but I can add
  it if someone wants it.
- The vectorscope skin-tone line follows the classic "I-line" convention, for
  which no exact standard exists — tools disagree slightly on its angle, so
  ours is configurable (skin tones of all complexions naturally cluster along
  this line, varying in saturation far more than in hue).
- A color outside the chosen RGB primaries has a channel below 0 nits, which
  clamps to the bottom of the waveform rather than rendering below the
  0-line.
- DRM-protected content (Netflix and friends) captures as black — that's
  Windows working as intended, not a bug.

## Building from source

Visual Studio 2022 (or Build Tools) + CMake:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output: `build/Release/HDRScopes.exe` (static CRT, fully self-contained).
Shaders compile at runtime, so `.hlsl` edits apply on relaunch with no
rebuild. Architecture notes live in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## License & credits

GPLv3 — see [LICENSE](LICENSE). Third-party components are MIT-licensed; see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

- Color-space conversion HLSL adapted from
  [SKIV](https://github.com/SpecialKO/SKIV) by Andon "Kaldaien" Coleman and
  Aemony (MIT) — thank you.
- UI built on [Dear ImGui](https://github.com/ocornut/imgui) (MIT).
- Scope behavior is modeled on the industry-standard scopes in DaVinci
  Resolve and validated against them where possible.
- Developed in close AI pair-programming with Anthropic's Claude — the scope
  design, color-science decisions, and validation are human.

## Support

Bug reports and feature requests are welcome in
[Issues](https://github.com/Shadetail/HDRScopes/issues) — this is a hobby
project, so support is best-effort. If HDRScopes is useful to you, a star
helps others find it, and a donation via
[Ko-fi](https://ko-fi.com/shadetaileagleshadow) or the Sponsor button up top
is appreciated but never expected.

---

<p align="center">
  <picture>
    <source srcset="docs/img/cyberpunk.avif" type="image/avif">
    <img src="docs/img/cyberpunk.jpg" alt="HDRScopes on a secondary display analyzing a Cyberpunk 2077 RenoDX HDR setup">
  </picture>
  <br>
  <sub><i>Real-world use: HDRScopes on a secondary display, analyzing a
  Cyberpunk 2077 RenoDX HDR setup. This screenshot is an HDR AVIF with gain
  map — in a supporting browser on an HDR display, it displays in true
  HDR.</i></sub>
</p>
