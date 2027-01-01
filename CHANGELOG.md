# Changelog

User-facing changes per release. When a `vX.Y.Z` tag is pushed, the release
workflow copies the matching `## vX.Y.Z` section into the GitHub Release body,
so every release ships with a readable summary.

## Unreleased

- Fixed: after a restart, HDRScopes could open on a different monitor than the
  one you picked, or stay blank with "The selected rectangle is not on the
  captured display". The monitor was remembered by its Windows display
  number, and Windows can hand those numbers out differently each time it
  starts. It is now remembered by the port it is plugged into. If HDRScopes
  opens on the wrong monitor right after this update, pick yours once more.

## v2.0.2 — 2026-12-22

- New heatmap coloring for the waveform: in Luminance mode, Settings >
  Scopes > Colorize > "Colors" > "Heatmap" colors the trace by its nit level
  instead of by the source's colors. The colors are those of the luminance
  heatmap in
  [Lilium's HDR analysis](https://github.com/EndlesslyFlowering/ReShade_HDR_shaders):
  cyan at 100 nits, green at 203, yellow at 400, red at 1,000, magenta at
  4,000 and blue at 10,000.
- The trace stays white up to the level under "Color above", so only the
  highlights are in color. It is 100 nits by default; set it to whatever
  counts as SDR white for what you are measuring (80, 203, a game's paper
  white). The colors keep their nit levels wherever it is set.

## v2.0.1 — 2026-12-21

- The readout can now stay on the peak values: Settings > View > Readout >
  "Show" > "Peaks". By default it shows the pixel under the mouse whenever
  the cursor is over the scoped region. In a full-screen game that is all
  the time, as the hidden cursor usually rests at the center of the screen:
  aim the crosshair at a highlight to read its nits, or switch to "Peaks"
  to see the frame's peaks instead.

## v2.0.0 — 2026-12-20

A completely redesigned interface, R, G and B measured in the display's own
primaries, and a long list of measurement and capture fixes.

### Highlights

- A completely redesigned interface, rebuilt from the ground up. The scopes
  now fill the whole window, and every setting lives in a tabbed sidebar
  that docks beside them, replacing the old Controls window. Each panel has
  a chip for picking its scope and opening that scope's settings, and the
  floating controls fade away while the mouse is elsewhere. New controls,
  icons and type throughout, with the interface's colors finally shown at
  their correct gamma. Right-click any setting to reset it — a dot marks the
  ones you changed.
- R, G and B on the RGB waveform, the histogram and the readout are now
  measured in the display's own primaries, so on an HDR display these
  readings change. They used to be measured in scRGB, the linear format
  Windows uses for the HDR desktop (it shares its primaries with sRGB /
  Rec.709 and reaches wider colors with negative values). Those negative
  values read as 0, so saturated colors read differently than in tools that
  measure in Rec.2020, such as DaVinci Resolve on a Rec.2020 timeline. The
  new "RGB primaries" setting (Settings > Source) offers Rec.709, P3-D65 and
  Rec.2020; Auto, the default, uses Rec.2020 on an HDR display and Rec.709
  on an SDR one. Choose Rec.709 for the old readings. Luminance, the CIE
  diagram and the vectorscope are unchanged.
- SDR monitors measure correctly. Their 8-bit signal was read as linear
  light: mid-grey showed 40 nits instead of 17.

### Also new

- Rotated (portrait) monitors are supported.
- Waveform low-pass: "Strength" is now a stepped slider, 1 to 6 columns
  averaged on each side. A new "Apply to extents" switch, off by default,
  leaves the extents unfiltered so a single-column peak keeps its full
  height. The filter itself is still off by default.
- Average luminance readout is now enabled by default for new users.
- The readout shrinks to fit narrow panels instead of covering the
  waveform's nit labels or spilling into the next panel.
- Tooltips hide when you press a mouse button, and stay away until the
  pointer leaves the control and comes back.
- The window's position, size and maximized state are remembered, and
  settings survive a Windows shutdown or sign-out.

### Fixed: scopes and readings

- Vectorscope, Rec.709 (SDR) encoding: 75% bars land on the 75% targets
  (they fell about 4% short), and 100% blue and cyan are no longer dropped
  at the plot edge.
- Average luminance no longer reads low near black (by several percent on a
  near-black frame).
- The 8-bit readout no longer shows "255+" for plain SDR white.
- Thin traces no longer drop out in small panels (quad or side-by-side
  layout, small windows): a flat patch could vanish from the waveform or
  histogram.
- Pure black shows in the waveform: the plot's last row and column were
  never drawn, so pixels at exactly 0 nits had no trace. That row is drawn
  dimmed, because it also collects colors outside the RGB primaries in use.
- "Zoom to SDR white" always shows plain white. At about four in ten Windows
  SDR-brightness settings (200 nits among them) content at exactly SDR white
  was missing.
- Graticule lines, reference lines, vectorscope targets and the histogram's
  probe markers sit exactly on their values (they were half a pixel off).
- "Per pixel" quality reads every pixel of regions taller than 4320 px.
- "Supersample" extents read every source pixel; low-pass and source blur no
  longer pull in pixels from outside the scoped region; Window mode no
  longer includes the strip around a window's invisible resize borders.

### Fixed: capture and regions

- If the captured display is unplugged or can no longer be captured, the
  scopes go blank and say why instead of freezing on its last image.
- A Window or Rect region that isn't on the captured display (window closed
  or minimized, rectangle on another monitor) no longer falls back to
  scoping the whole monitor; the scopes go blank and say why.
- The display you picked is remembered by its Windows display number, not
  its position in the driver's list, which could change when monitors were
  added or moved. If it isn't connected at startup, nothing is scoped until
  it returns; another display used to be scoped instead.
- Switching HDR on or off, or changing resolution, while the app runs is
  picked up.
- The peak / average readout can no longer get stuck on an old value while a
  game saturates the GPU.
- Region picker: Alt+F4 cancels it (it used to leave a hidden, stuck
  process).

### Fixed: app

- Tapping Alt no longer freezes the scopes; the app idles while minimized or
  locked.
- Running the exe without its `shaders` folder explains what is wrong
  instead of showing empty scopes.

## v1.0.7 — 2026-09-06

- Region picker in true HDR: "Select region on screen (drag)" now previews
  the frozen screen from the app's own HDR capture instead of an SDR GDI
  screenshot. Same gestures: drag to select, release / Enter confirms,
  Esc / right-click cancels. Thanks to Kaldaien (Special K / SKIV) for
  flagging the GDI path.
- Stacked layout for portrait monitors: Controls > Layout > "Stack panels
  vertically" (or right-click the `2` / `4` layout button) arranges the 2- and
  4-panel layouts top-to-bottom. In the 4-panel grid panel 2 goes under
  panel 1, and the automatic square/stretchy split now moves the horizontal
  divider instead of the vertical one.
- Average luminance in the top readout: the mean luminance of every pixel in
  the scoped region, in nits — the frame's overall light level. Off by
  default; turn it on under Controls > Quality & display > "Average
  luminance".
- Fixed: switching the captured monitor between an HDR and an SDR output of
  the same resolution kept showing the old monitor's last frame.
- Fixed: for saturated wide-gamut colors the peak readout's L could read
  higher than the same pixel's hovered L; all readouts now share one
  luminance formula.
- The exe now carries version metadata (file/product version, product name,
  copyright).

## v1.0.6 — 2026-08-17

- Window mode now shows which window is actually being scoped (thanks to
  DatTestBench for the request): the title bar appends the target window's
  title while it is being scoped, and the Capture section shows a
  "Scoping: ..." confirmation under the picker button. When nothing is
  cropped — no window picked yet, the window closed, or it sits wholly off
  the captured monitor — both readouts say so instead of naming a window
  that isn't being scoped.
- Fixed: after a scoped window closed, Windows could reuse its window handle
  for an unrelated window, silently switching the scopes to that window. The
  pick is now tied to the original window's process and lapses cleanly to
  the full monitor instead.

## v1.0.5 — 2026-08-16

- Update check: on startup the app now asks github.com whether a newer
  release exists and, if so, shows a small notice with View release / Skip
  this version / Later. Only the latest version number is fetched — nothing
  is sent beyond the request itself and nothing installs automatically. Can
  be turned off under Controls > Preferences > "Check for updates at
  startup".

## v1.0.4 — 2026-08-16

- The title bar is now always dark to match the app's dark theme. Previously
  it followed legacy Windows behavior and turned white whenever the window
  lost focus — which is most of the time for a scopes app you watch while
  working elsewhere.

## v1.0.3 — 2026-08-16

- CIE: the spectral-locus horseshoe is drawn as a smooth spline through the
  5 nm table instead of showing straight chords on its fast-sweeping
  cyan-green edge.
- 4-scope layout: when one column holds only the square scopes (vectorscope,
  CIE) and the other only the stretchy ones (waveform, histogram), the
  vertical split now shifts automatically so the square column is exactly as
  wide as its graphs can use — the waveform/histogram column gets all the
  reclaimed width instead of leaving dead space beside the square scopes.
- Fixed: in the 2- and 4-scope layouts, the scope-type dropdowns no longer
  overlap the waveform's nit labels — they now start right of the label column.
- Scope-type dropdowns size themselves to the selected scope's name, so a
  short name like "Waveform" no longer blocks the graph with unused width.
- The floating controls (scope pickers and the top-right button strip) fade
  out while the mouse is outside the HDRScopes window, keeping the scopes
  unobstructed when you're just watching. A new Controls > Preferences >
  "Idle controls opacity" slider sets how visible they stay (default 5%,
  100% = never fade).
- GitHub Releases now include a summarized changelog (this file) instead of
  only the commit-diff link.

## v1.0.2 — 2026-08-16

- Per-monitor DPI scaling for the whole UI: fonts, widgets, and scope label
  margins follow the window's monitor scale and rescale live when the window
  moves between monitors (loads Consolas at scaled sizes above 1x).

## v1.0.1 — 2026-08-16

- Settings are now local-first: `settings.ini` lives next to the exe, making
  an unzipped copy fully portable. `%LOCALAPPDATA%\HDRScopes` remains the
  fallback for non-writable install folders (e.g. Program Files), and a
  pre-1.0.1 file there still loads and migrates on first save.

## v1.0.0 — 2026-08-16

- First public release: waveform, histogram, vectorscope, and CIE
  chromaticity scopes for the live Windows HDR (scRGB) signal, with 1/2/4-up
  layouts, monitor/window/rect capture, hover probe markers, nit readouts,
  PQ-encoded vectorscope with SDR primary markers, and configurable
  reference lines.
