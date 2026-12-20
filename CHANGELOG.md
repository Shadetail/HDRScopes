# Changelog

User-facing changes per release. When a `vX.Y.Z` tag is pushed, the release
workflow copies the matching `## vX.Y.Z` section into the GitHub Release body,
so every release ships with a readable summary.

## Unreleased

- New interface. The scopes fill the window; all settings live in a sidebar
  that docks beside them (Source / Scopes / View / App). Each panel has a
  chip for picking its scope and opening that scope's settings, and the
  floating controls fade while the mouse is elsewhere. Right-click any
  setting to reset it — a dot marks the ones you changed.
- RGB primaries: R, G and B on the RGB waveform, the histogram and the
  readout can be measured in Rec.709, P3-D65 or Rec.2020 (Settings >
  Source > "RGB primaries"). The default, Auto, uses Rec.2020 when the
  captured display is HDR (the signal an HDR10 display is sent, and what
  DaVinci Resolve's scopes show on a Rec.2020 timeline) and Rec.709 when it
  is SDR. Until now they were always Rec.709, where a color outside Rec.709
  has a channel below zero that reads as 0: saturated colors read
  differently than on such a timeline in Resolve (a green leaf: R 26, G 68,
  B 0 nits instead of R 38, G 64, B 0.5), and those zeros collected along
  the bottom of the waveform. So on an HDR display the R, G and B readings
  of colored pixels change with this version; choose Rec.709 to get the old
  ones. Luminance, the CIE diagram and the vectorscope are the same as
  before, and the readout's 8-bit SDR row stays sRGB.
- Waveform low-pass, reworked. "Strength" is a stepped slider from 1 to 6,
  the number of columns averaged on each side: the old percentage only
  changed the filter at a few points along the slider, and at its low end
  did nothing at all. A new "Apply to extents" switch decides whether the
  extents are smoothed with the trace; off, they are taken before the
  filter, so a single-column peak keeps its full height. With source blur
  active as well, each of the two extents switches governs its own filter.
  The filter stays off by default, and it now starts at its lightest:
  strength 1, extents unfiltered. Settings saved by an earlier version keep
  what they had: the nearest strength step (on displays wider than 3840
  pixels that can filter slightly more than before) and smoothed extents.
- The readout shows the region's average luminance (AVG) by default. It
  was off unless you enabled it; a setting you saved in an earlier version
  is kept, so after an update turn it on under Settings > View > Readout >
  "Average luminance".
- Tooltips get out of the way: pressing a mouse button hides them, and once
  you have clicked or dragged a control its tooltip stays away until the
  pointer has left that control and come back, so it no longer covers what
  the change does.
- SDR monitors measure correctly now. Their 8-bit signal was read as if it
  were linear light: mid-grey showed 40 nits instead of 17, and the 8-bit
  readout showed 188 for code 128.
- Rotated (portrait) monitors are supported: scopes, regions, the hover
  probe and the region picker all follow the desktop's orientation.
- Thin traces no longer drop out in small panels (quad layout, small
  windows, AA off or 4×): a flat patch could vanish from the waveform or
  histogram entirely. That includes the side-by-side and quad layouts, where
  a plot could land between screen pixels and lose one-pixel traces even at
  the default 2× AA, and wide panels at 4×.
- Pure black shows in the waveform: the plot's last row and column, flush
  against the window edge, were never drawn, so pixels at exactly 0 nits
  had no trace in the single and side-by-side layouts.
  That zero row is drawn dimmed: it also collects the negative values of
  colors outside the RGB primaries in use, and under content that leaves
  them it would otherwise be a solid line along the bottom of the plot.
- "Zoom to SDR white" always shows the trace of plain white. At about four
  in ten Windows SDR-brightness settings (200 nits among them) content at
  exactly SDR white was missing from the waveform and histogram.
- Graticule lines, reference lines, vectorscope targets and the histogram's
  probe markers sit exactly on their values (they were drawn half a pixel
  low and to the right of the trace).
- Average luminance keeps its precision near black: it could read up to
  0.00002 nits low, several percent on a near-black frame.
- If the captured display is unplugged, or can no longer be captured, the
  scopes go blank instead of freezing on its last image; the peak / average
  readout can no longer get stuck on an old value while a game saturates
  the GPU.
- A Window or Rect region that isn't on the captured display (the window
  was closed or minimized, the rectangle is on another monitor) no longer
  falls back to scoping the whole monitor, which looked like a measurement
  of the region. The scopes are blank and say why, as they do when the
  display can't be captured.
- The display you picked is remembered by its Windows display number
  instead of its position in the graphics driver's list, which could change
  when a monitor was added, unplugged or moved to another port. If that
  display isn't connected when HDRScopes starts, nothing is scoped and the
  scopes say so; it used to quietly scope another display instead. Scoping
  starts by itself when the display is back.
- The pixel / peak readout fits itself to narrow panels (quad layout, small
  windows): it drops its row names, then the PEAK / PIXEL badge, then closes
  up its columns, and finally uses smaller type, instead of covering the
  waveform's nit labels and spilling into the next panel. It also keeps
  clear of reference-line tags where it can.
- "Per pixel" quality really reads every pixel of regions taller than 4320
  px (a 5K monitor in portrait) in the histogram, vectorscope and CIE scope.
- Vectorscope, Rec.709 (SDR) encoding: 75% bars now land on the 75% targets
  (they fell about 4% short), and 100% blue and cyan are no longer dropped
  at the plot edge.
- "Supersample" extents really read every source pixel; low-pass and source
  blur no longer pull in pixels from outside the scoped region; Window mode
  no longer includes the strip around a window's invisible resize borders.
- The 8-bit readout no longer shows "255+" for plain SDR white.
- The window's position, size and maximized state are remembered (they
  never were), and settings survive a Windows shutdown or sign-out.
- Tapping Alt no longer freezes the scopes; the app idles while minimized
  or locked instead of running flat out.
- Switching HDR on or off, or changing resolution, while the app runs is
  picked up; a display that can't be captured says so instead of showing
  the previous monitor's frozen image.
- Region picker: Alt+F4 cancels it (it used to leave a hidden, stuck
  process).
- Running the exe without its `shaders` folder (straight out of the zip)
  now explains what is wrong instead of showing empty scopes.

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
