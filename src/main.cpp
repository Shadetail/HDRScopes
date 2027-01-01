// HDRScopes — real-time scopes for the live Windows HDR signal.
//
// Single-window UI: the scope(s) fill the client area. Floating on top: a scope
// picker per panel (top-left), a toolbar (zoom, 1/2/4-up layout, Settings;
// top-right), the pixel/peak readout (top-center) and FPS (bottom-right). The
// settings sidebar docks on the right. Capture -> per-panel scope
// (compute+render) -> overlay.

#include "util/Common.h"
#include "util/Settings.h"
#include "util/SdrWhite.h"
#include "util/Format.h"
#include "util/UiReset.h"
#include "util/UiKit.h"
#include "util/UiFonts.h"
#include "util/UpdateCheck.h"
#include "util/ShaderCompiler.h"
#include "app/D3DContext.h"
#include "capture/CaptureSource.h"
#include "capture/Region.h"
#include "capture/RegionPicker.h"
#include "capture/PixelProbe.h"
#include "compute/TestPattern.h"
#include "compute/Blur.h"
#include "compute/PeakMeter.h"
#include "scope/ScopePanel.h"
#include "scope/ScopeFactory.h"
#include "resource.h"

#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <timeapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <climits>

// Widen the narrow HDRSCOPES_VERSION macro from CMake for the window title.
#define HS_WIDEN2(x) L##x
#define HS_WIDEN(x) HS_WIDEN2(x)
#include <cmath>
#include <cstring>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

// Scope-type picker (the four implemented scopes).
static const ScopeType kScopeOrder[4] = { ScopeType::Waveform, ScopeType::Histogram, ScopeType::Vectorscope, ScopeType::CIE };
static const char*     kScopeNames[4] = { "Waveform", "Histogram", "Vectorscope", "CIE Chromaticity" };

static int ScopeIndex(ScopeType st) {
    for (int i = 0; i < 4; ++i) if (kScopeOrder[i] == st) return i;
    return 0;
}

// Height of the floating chips (scope pickers, zoom) in 1x px.
static const float kChipH = 26.0f;

// Width of a panel's floating chip: the scope's name with a chevron (the
// picker) plus a small settings segment, so it only covers as much of the
// scope as it needs. The open menu still auto-sizes to the longest entry.
static const float kChipSetW = 28.0f;  // settings segment, 1x px
static float ScopeChipWidth(ScopeType st) {
    return ImGui::CalcTextSize(kScopeNames[ScopeIndex(st)]).x + (37.0f + kChipSetW) * UiScale();
}

namespace {
D3DContext    g_d3d;
CaptureSource g_capture;
TestPattern   g_test;
Blur          g_blur;
PixelProbe    g_probe;
PeakMeter     g_peaks;
Settings      g_set;
ScopePanel    g_panels[4];
HWND          g_hwnd = nullptr;
int           g_lastCropW = 0, g_lastCropH = 0; // for the quality readout
bool          g_displayChanged = false;         // WM_DISPLAYCHANGE since the last capture
// Why nothing is being scoped, when nothing is: drawn in place of the scopes.
// An unavailable region or display is never replaced by something else to
// scope, which would pass for a measurement of what was asked for.
const char*   g_emptyTitle = nullptr;           // what is wrong (null: scoping normally)
const char*   g_emptyHint = nullptr;            // what to do about it
bool          g_emptyIsRegion = false;          // the region is the reason, not the capture
bool          g_resize = false; UINT g_resizeW = 0, g_resizeH = 0;
bool          g_wasMaximized = false;
bool          g_sessionLocked = false, g_sessionNotifications = false;
bool          g_showControls = false;
float         g_sdrWhiteNits = 200.0f;    // captured monitor (scope math)
float         g_uiSdrWhiteNits = 200.0f;  // window's monitor (UI brightness)
ULONGLONG     g_lastSdrQuery = 0;
HWND          g_pickedWindow = nullptr;
DWORD         g_pickedWindowPid = 0;     // owner at pick time; detects HWND recycling
ULONGLONG     g_pickArmUntil = 0;
float         g_uiScaleOverride = -1.0f;  // HDRSCOPES_UISCALE env (testing)
float         g_pendingUiScale = -1.0f;   // from WM_DPICHANGED; applied between frames
int           g_settingsTab = 0;          // settings sidebar: Source / Scopes / View / App
int           g_settingsPanel = 0;        // Scopes tab: which panel is being set up
float         g_ctrlAlpha = 1.0f;         // floating-controls fade (1 = fully visible)
}

// The primaries a choice of Settings::rgbPrimaries stands for on the current
// source. "Auto" follows what is scoped: an HDR display's signal is Rec.2020,
// an SDR display's Rec.709, and the test pattern's colour bars are Rec.709
// primaries.
static primaries::Space RgbPrimaries(int choice) {
    const bool usingTest = g_set.debugShowTestPattern && g_set.useTestPattern;
    return primaries::Resolve(choice, !usingTest && g_capture.IsHDR());
}

// A stored HWND is not a permanent identity: after the target closes, Windows
// can hand the same handle to an unrelated window, and IsWindow would pass.
// Requiring the owning process to still match catches that recycling.
static bool PickedWindowAlive() {
    if (!g_pickedWindow || !IsWindow(g_pickedWindow)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(g_pickedWindow, &pid);
    return pid == g_pickedWindowPid;
}

// Resolve the timer even if the user closed the sidebar or changed tabs.
static void FinishWindowPick(ULONGLONG now) {
    if (!g_pickArmUntil) return;
    if (g_set.regionMode == 1 && now < g_pickArmUntil) return;
    if (g_set.regionMode == 1) {
        POINT pt;
        if (GetCursorPos(&pt)) {
            if (HWND w = WindowFromPoint(pt)) {
                g_pickedWindow = GetAncestor(w, GA_ROOT);
                GetWindowThreadProcessId(g_pickedWindow, &g_pickedWindowPid);
            }
        }
    }
    g_pickArmUntil = 0;
}

// Title of the window picked for Window-mode scoping, truncated for display.
// Empty when there is no live picked window. GetWindowText on another
// process's window reads the cached caption rather than messaging it, so
// per-frame calls are cheap and can't block on a hung target.
static std::wstring PickedWindowTitle() {
    if (!PickedWindowAlive()) return L"";
    wchar_t buf[128] = {};
    int n = GetWindowTextW(g_pickedWindow, buf, 128);
    if (n <= 0) return L"(untitled window)";
    std::wstring t(buf, n);
    if (t.size() > 60) { t.resize(60); t += L"..."; }
    return t;
}

// True only when Window mode is actually cropping the captured output to the
// picked window, going by the crop the frame loop resolved: a second query
// could disagree with it while the window moves across the display's edge.
static bool PickedWindowCropActive() {
    return g_set.regionMode == 1 && g_lastCropW > 0 &&
           !(g_set.debugShowTestPattern && g_set.useTestPattern);
}

// Suffix the native title bar with the scoped window so what's being monitored
// stays visible without opening the controls. Skips the suffix when HDRScopes
// itself is picked (it would feed back into the very title it reads).
static void UpdateTitleBar() {
    static std::wstring last;
    std::wstring title = L"HDRScopes " HS_WIDEN(HDRSCOPES_VERSION);
    if (PickedWindowCropActive() && g_pickedWindow != g_hwnd) {
        std::wstring t = PickedWindowTitle();
        // Em dash as an escape: this file is BOM-less UTF-8 and the build has
        // no /utf-8 flag, so a literal one would be misdecoded in a wide
        // string (narrow "—" literals elsewhere pass through as raw bytes,
        // which wide literals don't).
        if (!t.empty()) { title += L" \u2014 "; title += t; }
    }
    if (title != last) { last = title; SetWindowTextW(g_hwnd, title.c_str()); }
}

// Rebuild fonts and style for the given UI scale (window DPI / 96). Fonts come
// from the shared BuildUiFonts (the region picker uses it too). Never call
// mid-frame.
static void ApplyUiScale(float s) {
    UiScale() = s;
    BuildUiFonts(ImGui::GetIO(), s);
    ImGui_ImplDX11_InvalidateDeviceObjects();  // font atlas re-uploads next frame

    // Fresh style then scale: ScaleAllSizes compounds, so never rescale in place.
    ImGuiStyle st;
    ImGui::StyleColorsDark(&st);
    ui::ApplyTheme(st);
    // Tooltips only appear once the mouse has been parked on a control for a
    // moment, so they never flash by during ordinary use.
    st.HoverFlagsForTooltipMouse = ImGuiHoveredFlags_Stationary | ImGuiHoveredFlags_DelayNormal;
    st.HoverStationaryDelay = 0.25f;
    st.ScaleAllSizes(s);
    ImGui::GetStyle() = st;
}

// Record the window's placement in g_set. Must run while the window exists:
// by the time the message loop sees WM_QUIT it is destroyed, and
// GetWindowPlacement fails.
static void CaptureWindowPlacement(HWND hwnd) {
    WINDOWPLACEMENT wpl = { sizeof(wpl) };
    if (!GetWindowPlacement(hwnd, &wpl)) return;
    // rcNormalPosition is in workspace coordinates (relative to the monitor's
    // work area); the restore goes through CreateWindowEx, which takes screen
    // coordinates. They differ when a taskbar is docked at the top or left.
    RECT r = wpl.rcNormalPosition;
    MONITORINFO mi = { sizeof(mi) };
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi))
        OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    g_set.wndL = r.left; g_set.wndT = r.top; g_set.wndR = r.right; g_set.wndB = r.bottom;
    // A window closed while minimized comes back the way it would have been restored.
    const bool maximized = wpl.showCmd == SW_SHOWMAXIMIZED ||
                           (wpl.showCmd == SW_SHOWMINIMIZED &&
                            (g_wasMaximized || (wpl.flags & WPF_RESTORETOMAXIMIZED)));
    g_set.wndShow = maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
}

// settings.ini holds the captured display's connector and device name as
// plain bytes: both are ASCII.
static std::wstring WideName(const std::string& s) { return std::wstring(s.begin(), s.end()); }
static std::string NarrowName(const std::wstring& s) {
    std::string out;
    for (const wchar_t c : s) out += c < 128 ? (char)c : '?';
    return out;
}

static void SaveSettings() {
    // A display that was picked is saved as the capture knows it by now: with
    // its connector, which an older settings file lacks, and its current
    // name. (Neither is set while the choice is automatic; that one is made
    // afresh at every start. And nothing is known yet if the session ends
    // while the app is starting up.)
    const bool picked = !g_set.outputConnector.empty() || !g_set.outputName.empty();
    if (picked && !g_capture.Wanted().empty()) {
        g_set.outputConnector = NarrowName(g_capture.Wanted().connector);
        g_set.outputName = NarrowName(g_capture.Wanted().name);
    }
    g_set.Save();
}

static LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg) {
    case WM_DISPLAYCHANGE:
        g_displayChanged = true;
        break;
    case WM_SIZE:
        if (wp == SIZE_MAXIMIZED || wp == SIZE_RESTORED) g_wasMaximized = wp == SIZE_MAXIMIZED;
        if (wp != SIZE_MINIMIZED) { g_resize = true; g_resizeW = (UINT)LOWORD(lp); g_resizeH = (UINT)HIWORD(lp); }
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK || wp == WTS_SESSION_UNLOCK) g_sessionLocked = wp == WTS_SESSION_LOCK;
        return 0;
    case WM_SYSCOMMAND:
        // A bare Alt or F10 tap would put the window into keyboard menu mode,
        // a modal loop inside DefWindowProc that stops the scopes until the
        // next key or click. Alt+Space (lp = ' ') still opens the window menu.
        if ((wp & 0xFFF0) == SC_KEYMENU && lp == 0) return 0;
        break;
    case WM_ENDSESSION:
        // Shutdown, restart or sign-out ends the process without WM_CLOSE or
        // WM_QUIT, so the save after the message loop never runs.
        if (wp) { CaptureWindowPlacement(hwnd); SaveSettings(); }
        return 0;
    case WM_DPICHANGED: {
        // Per-monitor-v2 windows must rescale themselves; adopt the suggested
        // rect and rebuild the UI at the new scale between frames.
        if (g_uiScaleOverride <= 0.0f) g_pendingUiScale = (float)LOWORD(wp) / 96.0f;
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DESTROY:
        if (g_sessionNotifications) WTSUnRegisterSessionNotification(hwnd);
        CaptureWindowPlacement(hwnd); PostQuitMessage(0); return 0;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

// A display's Windows number: the digits that end its device name. -1 when
// the name has none.
static int DisplayNumber(const std::wstring& deviceName) {
    const size_t d = deviceName.find_last_not_of(L"0123456789");
    if (d == std::wstring::npos || d + 1 >= deviceName.size()) return -1;
    return _wtoi(deviceName.c_str() + d + 1);
}

static POINT DefaultCapturePoint() {
    auto outs = CaptureSource::EnumerateOutputs();
    for (auto& o : outs) if (o.hdr) return POINT{ (o.rect.left + o.rect.right) / 2, (o.rect.top + o.rect.bottom) / 2 };
    if (!outs.empty()) return POINT{ (outs[0].rect.left + outs[0].rect.right) / 2, (outs[0].rect.top + outs[0].rect.bottom) / 2 };
    return POINT{ 0, 0 };
}

// Floating chip for panel i: the scope's name opens a menu of the scope types,
// and the segment after it opens the settings sidebar on this panel's scope.
// selected: this is the panel the sidebar is currently editing.
static void ScopePickerChip(int i, ImVec2 pos, bool selected) {
    const float u = UiScale();
    ScopeType& st = g_set.panelScope[i];
    const int cur = ScopeIndex(st);
    const ImVec2 size(ScopeChipWidth(st), kChipH * u), q(pos.x + size.x, pos.y + size.y);
    const float setW = kChipSetW * u, splitX = floorf(q.x - setW);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushID(2000 + i);
    ImGui::SetCursorScreenPos(pos);
    const bool pressed = ui::HitButton("##scope", ImVec2(splitX - pos.x, size.y));
    const bool pickLit = ImGui::IsItemHovered() || ImGui::IsPopupOpen("##scopemenu");
    ImGui::SetCursorScreenPos(ImVec2(splitX, pos.y));
    const bool openSettings = ui::HitButton("##scopesettings", ImVec2(q.x - splitX, size.y));
    const bool setLit = ImGui::IsItemHovered();
    UiTip("This scope's settings.");

    const float r = 7.0f * u;
    dl->AddRectFilled(pos, q, ui::U(ui::col::Panel), r);
    if (pickLit) dl->AddRectFilled(pos, ImVec2(splitX, q.y), ui::U(ui::col::ControlHov), r, ImDrawFlags_RoundCornersLeft);
    // The panel being edited carries the accent on its settings segment.
    if (selected) dl->AddRectFilled(ImVec2(splitX, pos.y), q, ui::U(ui::col::Accent), r, ImDrawFlags_RoundCornersRight);
    else if (setLit) dl->AddRectFilled(ImVec2(splitX, pos.y), q, ui::U(ui::col::ControlHov), r, ImDrawFlags_RoundCornersRight);
    dl->AddRect(pos, q, ui::U(selected ? 0xb4b4b4 : (pickLit || setLit) ? ui::col::BorderHi : ui::col::Border), r);
    if (!selected) dl->AddLine(ImVec2(splitX, pos.y + 5.0f * u), ImVec2(splitX, q.y - 5.0f * u), ui::U(ui::col::Border));
    dl->AddText(ImVec2(pos.x + 11.0f * u, floorf(pos.y + (size.y - ImGui::GetFontSize()) * 0.5f)), ui::U(ui::col::Text), kScopeNames[cur]);
    ui::DrawIcon(dl, ui::Icon::Chevron, ImVec2(splitX - 13.0f * u, pos.y + size.y * 0.5f), 8.0f * u, ui::U(pickLit ? ui::col::Text : ui::col::TextFaint));
    ui::DrawIcon(dl, ui::Icon::Sliders, ImVec2(splitX + setW * 0.5f, pos.y + size.y * 0.5f), 11.0f * u,
                 ui::U(selected ? ui::col::OnAccent : setLit ? ui::col::Text : ui::col::TextDim));

    if (openSettings) {
        // A second click on the panel already being edited closes the sidebar.
        if (selected) g_showControls = false;
        else { g_showControls = true; g_settingsTab = 1; g_settingsPanel = i; }
    }
    if (pressed) ImGui::OpenPopup("##scopemenu");
    // Under the chip, or above it when the window is too short for that.
    const float menuH = 4.0f * (ImGui::GetTextLineHeight() + 11.0f * u) + 10.0f * u;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    float menuW = 0.0f;
    for (const char* name : kScopeNames) menuW = std::max(menuW, ImGui::CalcTextSize(name).x + 54.0f * u);
    ImVec2 mp(std::clamp(pos.x, vp->WorkPos.x, std::max(vp->WorkPos.x, vp->WorkPos.x + vp->WorkSize.x - menuW)), q.y + 4.0f * u);
    if (mp.y + menuH > vp->WorkPos.y + vp->WorkSize.y) mp.y = std::max(vp->WorkPos.y, pos.y - 4.0f * u - menuH);
    if (ui::BeginMenu("##scopemenu", mp)) {
        for (int k = 0; k < 4; ++k)
            if (ui::ComboItem(kScopeNames[k], k == cur)) st = kScopeOrder[k];
        ui::EndMenu();
    }
    ImGui::PopID();
}

// ---- settings sidebar --------------------------------------------------------
// One panel on the window's right edge: Source / Scopes / View / App tabs over
// a shared label-left, control-right grid (util/UiKit). Docked beside the
// scopes when the window has room for both, otherwise laid over their right
// edge (see the main loop).
static const float kSidebarW = 348.0f;  // 1x px

static bool AcquireCaptureFrame(UINT timeoutMs = 8) {
    // A change elsewhere in the display layout can move this output's desktop
    // origin without invalidating its duplication, and regions and the probe
    // are mapped through that origin: look the output up again.
    if (g_displayChanged) {
        g_displayChanged = false;
        g_capture.InvalidateOutput();
    }
    return g_capture.AcquireFrame(timeoutMs);
}

static void SettingsSourceTab() {
    const float u = UiScale();
    ui::Section("Capture");
    auto outs = CaptureSource::EnumerateOutputs();
    const std::wstring wanted = CaptureSource::CurrentName(g_capture.Wanted());
    const bool usingTest = g_set.debugShowTestPattern && g_set.useTestPattern;
    // Named by Windows' own display number (the digits of the DISPLAYn device
    // name), so it matches Settings > Display; the output index is the fallback.
    auto outLabel = [](const CaptureSource::OutputInfo& o, char* b, size_t n) {
        int num = DisplayNumber(o.name);
        if (num < 0) num = o.index;
        snprintf(b, n, "%d  \xC2\xB7  %d \xC3\x97 %d  \xC2\xB7  %s", num, o.rect.right - o.rect.left, o.rect.bottom - o.rect.top, o.hdr ? "HDR" : "SDR");
    };
    char preview[128] = "None";
    const auto current = std::find_if(outs.begin(), outs.end(), [&](const auto& o) { return o.name == wanted; });
    // The list just read is the latest word on whether that display is
    // attached: the capture's own is from its last attempt at a frame, and
    // the test pattern makes none. A display that is not there is the one
    // HDRScopes waits for; nothing else is captured in its place (see
    // g_emptyTitle).
    const bool attached = current != outs.end();
    const bool wantedMissing = !g_capture.Wanted().empty() && !attached;
    if (current != outs.end()) outLabel(*current, preview, sizeof(preview));
    // (without a number: the one it had can be another display's by now)
    if (wantedMissing) snprintf(preview, sizeof(preview), "Not connected");
    ui::BeginRow("Display");
    if (ui::BeginCombo("##monitor", preview)) {
        for (auto& o : outs) {
            char b[128]; outLabel(o, b, sizeof(b));
            if (ui::ComboItem(b, o.name == wanted)) {
                // (Picking the current one again keeps its connector: a
                // display duplicated on several monitors has more than one.)
                if (o.name != wanted) g_capture.RetargetTo({ o.connector, o.name });
                g_set.outputConnector = NarrowName(g_capture.Wanted().connector);
                g_set.outputName = NarrowName(g_capture.Wanted().name);
            }
        }
        ui::EndCombo();
    }
    ui::EndRow();
    UiTip("The monitor whose signal is scoped, listed by its Windows display number. "
          "It is remembered by the port it is plugged into, as Windows can change "
          "the numbers at a restart. No other display stands in for it while it is "
          "not connected.");
    if (usingTest) {
        ui::Hint("Test pattern active - scoping the full source");
    } else if (wantedMissing) {
        ui::Hint("This display is not connected, so nothing is scoped. Scoping starts by "
                 "itself when it is back. If it is on another port now, pick it again.");
    } else {
        char info[160];
        snprintf(info, sizeof(info), "Captured: %u \xC3\x97 %u %s  \xC2\xB7  SDR white: %.0f nits",
                 g_capture.Width(), g_capture.Height(), g_capture.IsHDR() ? "HDR scRGB" : "SDR", g_sdrWhiteNits);
        ui::Hint(info);
        if (!g_capture.IsLive())
            ui::Hint("Capture of this display is unavailable right now. A display connected "
                     "to a different GPU than the one HDRScopes runs on can't be captured.");
    }

    static const char* kRegion[] = { "Full", "Window", "Rect" };
    static const char* kRegionTips[] = {
        "Scope the whole monitor.",
        "Scope a single window: arm the picker below, then hover the target window.",
        "Scope a fixed screen rectangle: drag one with the button below, or type desktop coordinates." };
    ui::SegmentedRow("Region", &g_set.regionMode, kRegion, 3, kRegionTips);

    // The picker covers the captured display; with none there is nothing to pick on.
    ImGui::BeginDisabled(!attached);
    if (ui::Button("Select region on screen\xE2\x80\xA6", ImVec2(-FLT_MIN, 0.0f))) {
        g_pickArmUntil = 0;  // the modal rectangle picker takes over the cursor
        ShowWindow(g_hwnd, SW_HIDE);
        // The picker freezes the live capture, so wait for DWM to compose
        // the desktop without our window: the first fresh frame after the
        // hide can still predate it, the second cannot. Capped so a static
        // desktop (no second update) doesn't stall.
        const UINT64 serial0 = g_capture.FrameSerial();
        const ULONGLONG t0 = GetTickCount64();
        while (GetTickCount64() - t0 < 200 && g_capture.FrameSerial() < serial0 + 2) {
            AcquireCaptureFrame(8);
            Sleep(4);
        }
        const RECT outRect = g_capture.DesktopRect();
        regionpicker::Source src;
        src.device = g_d3d.Device();
        src.appWindow = g_hwnd;
        // Only a live capture's frame belongs to this output: after a
        // failed retarget the previous output's texture is still held.
        if (g_capture.HasFrame() && g_capture.IsLive()) src.srv = g_capture.SRV();
        // The picker covers the captured monitor, so that monitor's SDR
        // white sets its UI brightness (honouring the follow preference).
        src.uiBrightness = (g_capture.IsHDR() && g_set.uiFollowSdrWhite) ? g_sdrWhiteNits / 80.0f : 1.0f;
        RECT picked;
        // The display can disappear or move during the wait, even while
        // capture retries are throttled. Cancel if its rectangle is stale.
        bool got = false;
        const std::wstring nameNow = CaptureSource::CurrentName(g_capture.Wanted());
        for (const auto& o : CaptureSource::EnumerateOutputs()) {
            if (o.name == nameNow && EqualRect(&o.rect, &outRect)) {
                got = regionpicker::PickScreenRegion(src, outRect, picked);
                break;
            }
        }
        ShowWindow(g_hwnd, SW_SHOW); SetForegroundWindow(g_hwnd);
        if (got) {
            g_set.dragRect[0] = picked.left; g_set.dragRect[1] = picked.top;
            g_set.dragRect[2] = picked.right - picked.left; g_set.dragRect[3] = picked.bottom - picked.top;
            g_set.regionMode = 2;
        }
    }
    ImGui::EndDisabled();
    UiTip("Drag a rectangle on the captured monitor to scope just that area (switches Region to Rect).");
    if (g_set.regionMode == 1) {
        if (ui::Button("Pick window under cursor (2 s)", ImVec2(-FLT_MIN, 0.0f))) g_pickArmUntil = GetTickCount64() + 2000;
        UiTip("Click, then move the mouse over the window to scope; it is picked after two seconds.");
        if (g_pickArmUntil) {
            const auto left = (long long)g_pickArmUntil - (long long)GetTickCount64();
            ImGui::Text("Hover the target window\xE2\x80\xA6 %.1f s", std::max(0LL, left) / 1000.0);
        }
        // Confirm what the pick grabbed. Without a window on the captured
        // display nothing is scoped (the scopes say so too).
        std::wstring wt = PickedWindowTitle();
        if (!wt.empty() && PickedWindowCropActive()) {
            char u8[256];
            WideCharToMultiByte(CP_UTF8, 0, wt.c_str(), -1, u8, sizeof(u8), nullptr, nullptr);
            ImGui::TextWrapped("Scoping: %s", u8);
        } else if (g_emptyIsRegion) {
            char why[160]; snprintf(why, sizeof(why), "%s - nothing is scoped", g_emptyTitle);
            ui::Hint(why);
        }
    } else if (g_set.regionMode == 2) {
        ui::Hint("Left, top, width, height (desktop pixels)");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputInt4("##rect", g_set.dragRect);
        UiTip("The captured rectangle in desktop coordinates: left, top, width, height.");
        if (g_emptyIsRegion) {
            char why[160]; snprintf(why, sizeof(why), "%s - nothing is scoped", g_emptyTitle);
            ui::Hint(why);
        }
    }

    ui::Section("Color");
    {
        // "Auto" names what it stands for on this source.
        char autoItem[32];
        snprintf(autoItem, sizeof(autoItem), "Auto (%s)", primaries::Name(RgbPrimaries(primaries::kAuto)));
        const char* items[primaries::kChoices] = { autoItem, primaries::Name(primaries::Rec709),
                                                   primaries::Name(primaries::P3), primaries::Name(primaries::Rec2020) };
        ui::ComboRow("RGB primaries", &g_set.rgbPrimaries, items, primaries::kChoices);
        UiResetRow(g_set.rgbPrimaries, UiDefaults().rgbPrimaries);
        UiTip("The primaries R, G and B are measured in, on the RGB waveform, the "
              "histogram and the readout. Auto follows the captured display: Rec.2020 "
              "for an HDR one (what an HDR10 display is sent, and what DaVinci Resolve's "
              "scopes show on a Rec.2020 timeline), Rec.709 for an SDR one. A color outside "
              "the chosen gamut has a channel below zero, which reads as 0. Luminance, "
              "the CIE diagram and the vectorscope don't depend on this.");
    }

    ui::Section("Sampling");
    // Continuous quality: 1 = per pixel (default), higher = downsample the
    // source sampling by that factor (for weaker GPUs).
    char qdisp[32];
    if (g_set.perPixelQuality()) snprintf(qdisp, sizeof(qdisp), "Per pixel");
    else snprintf(qdisp, sizeof(qdisp), "1/%.2f", g_set.qualityDownsample);
    if (ui::SliderRow("Quality", &g_set.qualityDownsample, 1.0f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic, qdisp))
        g_set.qualityDownsample = std::clamp(g_set.qualityDownsample, 1.0f, 8.0f);
    UiResetRow(g_set.qualityDownsample, UiDefaults().qualityDownsample);
    UiTip("How densely the source is sampled. Per pixel reads every captured pixel; "
          "lower quality samples a coarser grid - much cheaper on weak GPUs, at the "
          "cost of missing isolated single-pixel values.");
    if (!g_set.perPixelQuality()) { // sampling is 1:1 at per-pixel, filter is a no-op
        ui::BeginSub();
        if (g_lastCropW > 0) {
            char res[64];
            snprintf(res, sizeof(res), "Sampling %d \xC3\x97 %d",
                     std::max(1, (int)std::lround(g_lastCropW / g_set.qualityDownsample)),
                     std::max(1, (int)std::lround(g_lastCropH / g_set.qualityDownsample)));
            ui::Hint(res);
        }
        ui::ToggleRow("Bilinear downsample", &g_set.bilinearDownsample);
        UiResetRow(g_set.bilinearDownsample, UiDefaults().bilinearDownsample);
        UiTip("Average neighboring pixels when sampling below per-pixel quality, "
              "instead of picking one. Suppresses sampling noise, but blends values "
              "so outliers read slightly softer.");
        ui::EndSub();
    }
    ui::SliderRow("Source blur", &g_set.sourceBlur, 0.0f, 8.0f, "%.1f px");
    UiResetRow(g_set.sourceBlur, UiDefaults().sourceBlur);
    UiTip("Gaussian-blur the capture before it reaches the scopes, so dither and "
          "single-pixel noise stop registering and the traces show the underlying "
          "levels. Radius in source pixels.");
    if (g_set.sourceBlur > 0.05f) {
        ui::BeginSub();
        ui::ToggleRow("Blur waveform extents", &g_set.blurExtents);
        UiResetRow(g_set.blurExtents, UiDefaults().blurExtents);
        UiTip("Feed the blurred image to the waveform extents trace too. Off = "
              "extents keep reading the sharp source, so true single-pixel peaks "
              "stay visible while the main trace is smoothed.");
        ui::EndSub();
    }

    ui::Section("Test source");
    ui::ToggleRow("Test pattern source", &g_set.debugShowTestPattern);
    UiTip("Expose a built-in synthetic test source (color sweeps and level steps) "
          "as a capture input - for checking the scopes themselves.");
    if (g_set.debugShowTestPattern) {
        ui::BeginSub();
        ui::ToggleRow("Use test pattern", &g_set.useTestPattern);
        ui::EndSub();
    } else g_set.useTestPattern = false;
}

static void SettingsScopesTab(int count) {
    g_settingsPanel = std::clamp(g_settingsPanel, 0, count - 1);
    if (count > 1) {
        // A miniature of the layout picks the panel; its place is spelled out beside it.
        ui::BeginRow("Panel");
        ui::PanelMap("##panelmap", &g_settingsPanel, count, g_set.layoutStacked);
        ImGui::SameLine(0.0f, 12.0f * UiScale());
        ImGui::BeginGroup();
        ImGui::Text("Panel %d of %d", g_settingsPanel + 1, count);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::C(ui::col::TextFaint));
        static const char* kWhere2[2][2] = { { "left", "right" }, { "top", "bottom" } };
        static const char* kWhere4[4] = { "top left", "top right", "bottom left", "bottom right" };
        const int sel = g_settingsPanel;
        // The stacked quad runs column by column: 1 over 2 on the left, 3 over 4 on the right.
        ImGui::TextUnformatted(count == 2 ? kWhere2[g_set.layoutStacked ? 1 : 0][sel]
                                          : kWhere4[g_set.layoutStacked ? ((sel % 2) * 2 + sel / 2) : sel]);
        ImGui::PopStyleColor();
        ImGui::EndGroup();
        ui::EndRow();
        UiTip("Which panel's scope to set up below. The chosen panel is outlined in the scope area.");
    }
    const int i = g_settingsPanel;
    ImGui::PushID(1000 + i);
    int idx = ScopeIndex(g_set.panelScope[i]);
    if (ui::ComboRow("Scope", &idx, kScopeNames, 4)) g_set.panelScope[i] = kScopeOrder[idx];
    if (g_panels[i].Scope()) g_panels[i].Scope()->DrawControls(g_set);
    ImGui::PopID();
}

static void SettingsViewTab() {
    const float u = UiScale();
    ui::Section("Layout");
    static const char* kLayouts[] = { "1", "2", "4" };
    int li = g_set.layout == LayoutMode::Single ? 0 : (g_set.layout == LayoutMode::SideBySide ? 1 : 2);
    if (ui::SegmentedRow("Panels", &li, kLayouts, 3))
        g_set.layout = li == 0 ? LayoutMode::Single : (li == 1 ? LayoutMode::SideBySide : LayoutMode::Quad);
    UiTip("How many scopes to show (the toolbar buttons do the same).");
    ui::ToggleRow("Stack vertically", &g_set.layoutStacked);
    UiResetRow(g_set.layoutStacked, UiDefaults().layoutStacked);
    UiTip("Arrange multi-panel layouts top-to-bottom instead of left-to-right - "
          "for a portrait monitor or a tall, narrow window. 2 panels stack; the "
          "4-panel grid keeps panel 2 under panel 1. Right-clicking the 2- and "
          "4-panel buttons in the toolbar flips this too.");

    ui::Section("Graticule");
    // (no right-click reset on the swatch: ColorEdit owns that gesture)
    ui::BeginRow("Color");
    ui::AlignRowRight(ImGui::GetFrameHeight());
    ImGui::ColorEdit3("##gratcolor", &g_set.graticuleColor.x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
    ui::EndRow();
    UiTip("The graticule is the measurement scale drawn over the scopes - axis "
          "lines, ticks and labels.");
    ui::PercentRow("Opacity", &g_set.graticuleOpacity);
    UiResetRow(g_set.graticuleOpacity, UiDefaults().graticuleOpacity);

    ui::Section("Readout");
    ui::ToggleRow("Pixel / peak readout", &g_set.showHoverReadout);
    UiResetRow(g_set.showHoverReadout, UiDefaults().showHoverReadout);
    UiTip("The numbers top-center: luminance and R/G/B in nits, of the hovered "
          "pixel or of the scoped region's peaks (see Show below). R, G and B "
          "are in the primaries set under Source > RGB primaries.");
    if (g_set.showHoverReadout) {
        ui::BeginSub();
        static const char* kSource[] = { "Hovered pixel", "Peaks" };
        static const char* kSourceTips[] = {
            "The pixel under the mouse while it is over the scoped region, and the "
            "region's peak values when it is not.",
            "Always the scoped region's peak values, wherever the mouse is. Useful in a "
            "full-screen game, where the hidden cursor still rests on a pixel of the screen." };
        ui::SegmentedRow("Show", &g_set.readoutSource, kSource, 2, kSourceTips);
        UiResetRow(g_set.readoutSource, UiDefaults().readoutSource);
        ui::ToggleRow("8-bit SDR values", &g_set.showSdr8bit);
        UiResetRow(g_set.showSdr8bit, UiDefaults().showSdr8bit);
        UiTip("Also show the readout values as 8-bit SDR code levels (0-255) relative "
              "to the current SDR white; anything brighter reads 255+. These are sRGB "
              "values (Rec.709 primaries), whatever the RGB primaries setting.");
        ui::ToggleRow("Average luminance", &g_set.showAvgLuminance);
        UiResetRow(g_set.showAvgLuminance, UiDefaults().showAvgLuminance);
        UiTip("Also show the average luminance of the scoped region: the mean "
              "Rec.709 luminance of every pixel, in nits - the frame's overall "
              "light level (SKIV calls this Avg Luminance).");
        ui::ToggleRow("Background", &g_set.readoutBg);
        UiResetRow(g_set.readoutBg, UiDefaults().readoutBg);
        UiTip("Draw a translucent dark plate behind the top readout so it stays "
              "legible over bright scope content.");
        ui::EndSub();
    }

    ui::Section("Cursor");
    ui::ToggleRow("Hover probe markers", &g_set.showHoverProbe);
    UiResetRow(g_set.showHoverProbe, UiDefaults().showHoverProbe);
    UiTip("Mark where the pixel under your mouse lands on each scope: a white "
          "circle for luminance and R/G/B circles for the channels. Works while "
          "hovering anywhere on the captured screen area.");
    if (g_set.showHoverProbe) {
        ui::BeginSub();
        ui::SliderRow("Marker size", &g_set.hoverCircleRadius, 3.0f, 24.0f, "%.0f px");
        UiResetRow(g_set.hoverCircleRadius, UiDefaults().hoverCircleRadius);
        UiTip("Radius of the probe circles. Small panels draw them a little smaller.");
        ui::EndSub();
    }
    ui::ToggleRow("Nit value at cursor", &g_set.showCursorNits);
    UiResetRow(g_set.showCursorNits, UiDefaults().showCursorNits);
    UiTip("Attach a small nit label to the mouse cursor while hovering the "
          "waveform or histogram, reading the axis value at that position.");

    ui::Section("Floating controls");
    ui::PercentRow("Opacity when idle", &g_set.controlsFadeOpacity);
    UiResetRow(g_set.controlsFadeOpacity, UiDefaults().controlsFadeOpacity);
    UiTip("How visible the floating controls (scope chips, toolbar, reference-line "
          "tags) stay while the mouse is outside the HDRScopes window, so they "
          "don't block the scopes when you're just watching. 100% = never fade.");
}

static void SettingsAppTab() {
    ui::Section("Performance");
    static const char* kAA[] = { "Off", "2\xC3\x97", "4\xC3\x97" };
    int ssi = g_set.renderSupersample <= 1 ? 0 : (g_set.renderSupersample >= 4 ? 2 : 1);
    if (ui::SegmentedRow("Anti-aliasing", &ssi, kAA, 3)) g_set.renderSupersample = ssi == 0 ? 1 : (ssi == 1 ? 2 : 4);
    UiResetRow(g_set.renderSupersample, UiDefaults().renderSupersample);
    UiTip("Render the scope graphics at 2x/4x resolution and downscale - smoother "
          "traces and graticule lines for a bit more GPU work.");
    char fdisp[24];
    if (g_set.fpsLimit < 0) snprintf(fdisp, sizeof(fdisp), "Uncapped");
    else if (g_set.fpsLimit == 0) snprintf(fdisp, sizeof(fdisp), "VSync");
    else snprintf(fdisp, sizeof(fdisp), "%d fps", g_set.fpsLimit);
    ui::SliderIntRow("FPS limit", &g_set.fpsLimit, 0, 240, "%d", fdisp);
    UiResetRow(g_set.fpsLimit, UiDefaults().fpsLimit);
    UiTip("Cap how often the scopes update, to spend less GPU. 0 = sync to the "
          "monitor's refresh rate.");
    ui::ToggleRow("Show FPS", &g_set.showFps);
    UiResetRow(g_set.showFps, UiDefaults().showFps);

    ui::Section("Interface");
    ui::ToggleRow("Show tooltips", &g_set.showTooltips);
    UiResetRow(g_set.showTooltips, UiDefaults().showTooltips);
    ui::ToggleRow("UI follows Windows SDR white", &g_set.uiFollowSdrWhite);
    UiResetRow(g_set.uiFollowSdrWhite, UiDefaults().uiFollowSdrWhite);
    UiTip("Draw the interface at the brightness set by the Windows SDR-white "
          "slider, matching other desktop apps. The scope traces are unaffected - "
          "they always keep their true HDR brightness.");

    ui::Section("Updates");
    // Turning the check on mid-session runs it right away (it normally
    // fires once at startup; StartAsync ignores repeat calls).
    bool updateSettingChanged = ui::ToggleRow("Check for updates at startup", &g_set.checkForUpdates);
    updateSettingChanged |= UiResetRow(g_set.checkForUpdates, UiDefaults().checkForUpdates);
    if (updateSettingChanged && g_set.checkForUpdates)
        updatecheck::StartAsync();
    UiTip("Once per launch, ask github.com for the newest HDRScopes release "
          "and show a notice if it's newer than this build. Only the version "
          "number is fetched; nothing is installed automatically.");

    ui::Section("Reset");
    if (ui::DangerButton("Reset all settings to default", ImVec2(-FLT_MIN, 0.0f))) {
        // Keep the window placement; reset everything else to defaults.
        Settings def;
        def.wndL = g_set.wndL; def.wndT = g_set.wndT; def.wndR = g_set.wndR; def.wndB = g_set.wndB;
        def.wndShow = g_set.wndShow;
        def.outputConnector = g_set.outputConnector; def.outputName = g_set.outputName;
        g_set = def;
        if (g_set.checkForUpdates) updatecheck::StartAsync();
    }
    UiTip("Put every setting back to its default (the window position and the chosen monitor are kept).");

    ImGui::Dummy(ImVec2(0.0f, 6.0f * UiScale()));
    ui::Hint("HDRScopes " HDRSCOPES_VERSION);
}

static void DrawSettingsPanel(ImVec2 pos, ImVec2 size, int panelCount) {
    if (!g_showControls) return;
    const float u = UiScale();
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool visible = ImGui::Begin("##settings", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    if (!visible) { ImGui::End(); return; }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 18.0f * u;
    const ImU32 line = ui::U(ui::col::Line);
    dl->AddLine(pos, ImVec2(pos.x, pos.y + size.y), line);

    // Header: title + close.
    ImGui::SetCursorScreenPos(ImVec2(pos.x + padX, pos.y + 14.0f * u));
    ImGui::PushFont(ui::Font(UiFont::Bold));
    ImGui::TextUnformatted("Settings");
    ImGui::PopFont();
    const float closeSz = 26.0f * u;
    ImGui::SetCursorScreenPos(ImVec2(pos.x + size.x - padX - closeSz + 6.0f * u, pos.y + 10.0f * u));
    if (ui::ToolButton("##close", ui::Icon::Close, true, nullptr, false, ImVec2(closeSz, closeSz), ui::col::TextFaint))
        g_showControls = false;
    UiTip("Close settings.");

    static const char* kTabs[] = { "Source", "Scopes", "View", "App" };
    ImGui::SetCursorScreenPos(ImVec2(pos.x + padX, pos.y + 46.0f * u));
    ui::Tabs("##tabs", &g_settingsTab, kTabs, 4);
    const float tabsBottom = ImGui::GetItemRectMax().y;
    dl->AddLine(ImVec2(pos.x, tabsBottom), ImVec2(pos.x + size.x, tabsBottom), line);

    // Scrolling content; each tab keeps its own scroll position.
    const float footerH = 34.0f * u;
    ImGui::SetCursorScreenPos(ImVec2(pos.x + 1.0f, tabsBottom + 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padX, 14.0f * u));
    char childId[24]; snprintf(childId, sizeof(childId), "##tab%d", g_settingsTab);
    const bool contentVisible = ImGui::BeginChild(childId,
        ImVec2(size.x - 1.0f, std::max(1.0f, pos.y + size.y - footerH - tabsBottom - 1.0f)),
        ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    if (contentVisible) {
        UiTipDockX() = pos.x;
        switch (g_settingsTab) {
        case 0:  SettingsSourceTab(); break;
        case 1:  SettingsScopesTab(panelCount); break;
        case 2:  SettingsViewTab(); break;
        default: SettingsAppTab(); break;
        }
        UiTipDockX() = -1.0f;
    }
    ImGui::EndChild();

    // Footer: how to reset, and what the gutter dot means.
    const float fy = pos.y + size.y - footerH;
    dl->AddLine(ImVec2(pos.x, fy), ImVec2(pos.x + size.x, fy), line);
    ImFont* smallF = ui::Font(UiFont::Small);
    const float ty = fy + (footerH - smallF->FontSize) * 0.5f;
    dl->AddCircleFilled(ImVec2(pos.x + padX + 3.0f * u, floorf(fy + footerH * 0.5f) + 0.5f), 3.0f * u, ui::U(ui::col::Modified));
    dl->AddText(smallF, smallF->FontSize, ImVec2(pos.x + padX + 13.0f * u, ty), ui::U(ui::col::TextFaint),
                "= changed from default.  Right-click a setting to reset it.");
    ImGui::End();
}

// ---- update notice -----------------------------------------------------------
// Shown once per session when the startup check found a newer GitHub release
// (unless the user chose to skip that version). A card under the toolbar,
// centered over the scopes.
static void DrawUpdateNotice(float centerX) {
    static bool dismissed = false;
    std::string tag, url;
    if (dismissed || !updatecheck::NewerAvailable(&tag, &url)) return;
    if (tag == g_set.skipUpdateVersion) return;
    const float u = UiScale();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(centerX, vp->WorkPos.y + 56 * u), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f * u);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * u, 14.0f * u));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ui::C(ui::col::Raised));
    if (ImGui::Begin("##update", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
        ImGui::PushFont(ui::Font(UiFont::Bold));
        ImGui::TextUnformatted("Update available");
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, ui::C(ui::col::TextDim));
        ImGui::Text("HDRScopes %s is out. You are running v%s.", tag.c_str(), HDRSCOPES_VERSION);
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0.0f, 3.0f * u));
        if (ui::Button("View release", ImVec2(0, 0), true)) {
            // >32 = success; keep the notice up if the browser didn't launch.
            if ((INT_PTR)ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr,
                                       SW_SHOWNORMAL) > 32)
                dismissed = true;
        }
        UiTip("Open the release page in your browser to see what's new and "
              "download the update.");
        ImGui::SameLine();
        if (ui::Button("Skip this version")) { g_set.skipUpdateVersion = tag; dismissed = true; }
        UiTip("Don't notify about this version again. The next release after "
              "it will show a notice as usual.");
        ImGui::SameLine();
        if (ui::Button("Later")) dismissed = true;
        UiTip("Hide the notice for this session; it returns on the next launch.");
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

// sRGB-encode an SDR-normalized linear value to an 8-bit string ("255+" if HDR).
static void Sdr8(float scrgb, float sdrNorm, char* out, size_t n) {
    float v = scrgb / (sdrNorm > 1e-4f ? sdrNorm : 1.0f);
    if (!(v < 2.0f)) { snprintf(out, n, "255+"); return; }  // far above white (or not a number)
    if (v < 0.0f) v = 0.0f;
    float e = (v <= 0.0031308f) ? 12.92f * v : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
    // "Above SDR white" is decided on the rounded code value: most SDR-white
    // levels are not exactly representable in the capture's half floats, so
    // plain white can sit a hair over 1.0 and must still read 255.
    const int code = (int)(e * 255.0f + 0.5f);
    if (code > 255) { snprintf(out, n, "255+"); return; }
    snprintf(out, n, "%d", code);
}

static ControlRect PlacePanelChips(ImVec2 pos, ImVec2 size, float left, float right,
                                   const ControlRect& toolbar, const ControlRect placed[], int count) {
    pos.x = std::clamp(pos.x, left, std::max(left, right - size.x));
    const float gap = 6.0f * UiScale();
    float oldY;
    do {
        oldY = pos.y;
        auto avoid = [&](const ControlRect& r) {
            if (pos.x < r.max.x + gap && pos.x + size.x + gap > r.min.x &&
                pos.y < r.max.y + gap && pos.y + size.y + gap > r.min.y)
                pos.y = r.max.y + gap;
        };
        avoid(toolbar);
        for (int i = 0; i < count; ++i) avoid(placed[i]);
    } while (pos.y != oldY);
    return { pos, ImVec2(pos.x + size.x, pos.y + size.y) };
}

// Text word-wrapped to `wrap` (a '\n' also breaks) and centred on cx line by
// line. Returns its height; only measures when dl is null.
static float CenteredText(ImDrawList* dl, ImFont* f, float cx, float y, float wrap, ImU32 col, const char* text) {
    const char* s = text;
    const char* const end = text + strlen(text);
    float h = 0.0f;
    while (s < end) {
        const char* e = f->CalcWordWrapPositionA(1.0f, s, end, wrap);
        if (const char* nl = (const char*)memchr(s, '\n', (size_t)(e - s))) e = nl;
        else if (e == s) ++e;  // a word wider than the wrap: keep moving
        if (dl) {
            const ImVec2 sz = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, s, e);
            dl->AddText(f, f->FontSize, ImVec2(floorf(cx - sz.x * 0.5f), floorf(y + h)), col, s, e);
        }
        h += f->FontSize;
        s = e;
        if (s < end && *s == '\n') ++s;
        while (s < end && *s == ' ') ++s;
    }
    return h;
}

// Shown in place of the scopes while nothing is being scoped: what is wrong,
// and under it what to do, centred in the given panel.
static void DrawEmptyState(ImDrawList* dl, ImVec2 p0, ImVec2 p1, const char* title, const char* hint) {
    const float u = UiScale();
    ImFont* tf = ui::Font(UiFont::Large);
    ImFont* hf = ui::Font(UiFont::Body);
    const float wrap = std::clamp((p1.x - p0.x) - 48.0f * u, 120.0f * u, 620.0f * u);
    const float gap = 8.0f * u;
    const float th = CenteredText(nullptr, tf, 0.0f, 0.0f, wrap, 0, title);
    const float hh = hint ? gap + CenteredText(nullptr, hf, 0.0f, 0.0f, wrap, 0, hint) : 0.0f;
    const float cx = (p0.x + p1.x) * 0.5f;
    const float y = (p0.y + p1.y) * 0.5f - (th + hh) * 0.5f;
    dl->PushClipRect(p0, p1, true);
    CenteredText(dl, tf, cx, y, wrap, ui::U(ui::col::Text), title);
    if (hint) CenteredText(dl, hf, cx, y + th + gap, wrap, ui::U(ui::col::TextFaint), hint);
    dl->PopClipRect();
}

// A font at a draw size. The readout shrinks through sizes the atlas has no
// cut for (and a fallback atlas holds a single font for every role); those
// are drawn scaled.
struct Face {
    ImFont* f = nullptr;
    float px = 0.0f;
    float Scale() const { return px / f->FontSize; }
    float W(const char* t, const char* end = nullptr) const { return f->CalcTextSizeA(px, FLT_MAX, 0.0f, t, end).x; }
    float Advance(char c) const { return f->GetCharAdvance((ImWchar)(unsigned char)c) * Scale(); }
    float Ascent() const { return f->Ascent * Scale(); }
    Face Scaled(float k) const { return Face{ f, px * k }; }
};
static Face FaceOf(UiFont role) { ImFont* f = ui::Font(role); return Face{ f, f->FontSize }; }
// The role's own cut, or where the atlas has none, `base` at `ratio` of its size.
static Face FaceOf(UiFont role, UiFont base, float ratio) {
    ImFont* f = ui::Font(role); ImFont* b = ui::Font(base);
    return f != b ? Face{ f, f->FontSize } : Face{ b, b->FontSize * ratio };
}

// L/R/G/B nit readout (+ optional 8-bit SDR) at the top of a panel. Shows the
// hovered pixel when the cursor is over the target region; otherwise falls
// back to the per-channel PEAKS of the region (four independent maxima — the
// brightest pixel in luminance is not necessarily the brightest in any one
// channel). Settings::readoutSource can keep it on the peaks, whatever is
// hovered. A badge says which of the two it is. The optional average
// luminance is a region statistic, so it trails the channels in both modes.
// The nit figures of R, G and B are in the chosen RGB primaries; the 8-bit
// SDR row is sRGB code values, so it always comes from the Rec.709 channels.
// Values sit in fixed-width cells, so the block neither shifts nor resizes as
// they change.
//
// a0..a1 is the panel (the part of it that shows), keepL / keepR the strips
// along its sides that hold the scope's axis labels, handles the scope's own
// controls on the plot (the waveform's reference-line tags; may be null). The
// readout stays between the strips and clear of the toolbar, the chips and
// the handles: it is laid out in ever more compact forms until one fits (see
// the ladder below), so a narrow panel gets a smaller readout, not one that
// covers the labels or spills into the neighbouring panel.
static void DrawHoverReadout(const ScopeFrame& probe, const Settings& s, float sdrNits,
                             const PeakMeter::Result& peak, bool peaksValid,
                             ImVec2 a0, ImVec2 a1, float keepL, float keepR,
                             const ControlRect& toolbar, const ControlRect chips[], int count,
                             const std::vector<ControlRect>* handles) {
    if (!s.showHoverReadout) return;
    const bool peaks = !probe.probeValid || s.readoutSource == 1;
    if (peaks && !peaksValid) return;

    const float* rgb = peaks ? peak.rgb : probe.probeChannels;   // in the chosen primaries
    const float* rgb709 = peaks ? peak.rgb709 : probe.probeRGB;  // as captured
    const double lum = peaks ? peak.lum
        : 0.2126390 * probe.probeRGB[0] + 0.7151686 * probe.probeRGB[1] + 0.0721923 * probe.probeRGB[2];
    const float avgLum = peak.avgLum;

    // Cells: L, R, G, B and optionally the region average.
    struct Cell { const char* cap; ImU32 capCol; char val[32]; char sub[8]; };
    const ImU32 white = ui::U(ui::col::Text), dim = ui::U(ui::col::TextDim), faint = ui::U(ui::col::TextFaint);
    // Channel letters get channel colors (blue brightened so it reads on black).
    Cell cells[5] = {
        { "L", dim, "", "" },
        { "R", IM_COL32(255,  70,  70, 255), "", "" },
        { "G", IM_COL32( 60, 225,  60, 255), "", "" },
        { "B", IM_COL32( 40, 140, 255, 255), "", "" },
        { "AVG", faint, "", "" },
    };
    // The figures change every frame, so each gets a slot as wide as the
    // longest string the format produces, and the plate keeps its size. That
    // takes a bound on the decimals. 6 reaches the floor of what the capture
    // can carry: half-float scRGB steps by 0.0000048 nits next to black, which
    // is also about the first 12-bit PQ code value (0.0000037 nits full range).
    // kSlot is the longest string; integers up to seven digits are narrower.
    const int kDecimals = 6;
    const char* const kSlot = "0.000000";
    // Only values under 0.1 nits run that long. Everything from there up (and
    // a plain 0) fits six characters, which is the slot of the tight forms
    // for as long as no value needs more.
    const char* const kSlotShort = "0.0000";
    FormatNits(std::max(0.0, lum) * 80.0, cells[0].val, sizeof(cells[0].val), kDecimals);
    for (int c = 0; c < 3; ++c) FormatNits(std::max(0.0f, rgb[c]) * 80.0, cells[c + 1].val, sizeof(cells[c + 1].val), kDecimals);
    int ncell = 4;
    if (s.showAvgLuminance && peaksValid) {
        FormatNits(std::max(0.0f, avgLum) * 80.0, cells[4].val, sizeof(cells[4].val), kDecimals);
        ncell = 5;
    }
    if (s.showSdr8bit) {
        const float sn = sdrNits / 80.0f;
        for (int c = 0; c < 3; ++c) Sdr8(rgb709[c], sn, cells[c + 1].sub, sizeof(cells[c + 1].sub));
    }
    // A value that needs the long slot keeps it for a while after, so a
    // readout hovering around 0.1 nits does not change size with every frame.
    static double longSlotUntil = 0.0;
    for (int c = 0; c < ncell; ++c)
        if (strlen(cells[c].val) > strlen(kSlotShort)) longSlotUntil = ImGui::GetTime() + 2.0;
    const bool longSlot = ImGui::GetTime() < longSlotUntil;

    const float u = UiScale();
    const bool twoLine = s.showSdr8bit;
    const char* badge = peaks ? "PEAK" : "PIXEL";
    // Each row is named at its start: "nits" for the figures, "8-bit SDR"
    // for the code values under them.
    const char* row1 = "nits";
    const char* row2 = "8-bit SDR";

    // Segoe UI Semibold (the large figures) has proportional figures: its "1"
    // is a quarter narrower than its "4". Such a font's digits are set one by
    // one on a common whole-pixel advance, so the columns of a figure hold
    // still while its digits change. The regular face is tabular as it is.
    struct Figures { Face face; float digitW; };  // digitW 0: set as plain text
    auto figures = [](Face f) {
        float lo = FLT_MAX, hi = 0.0f;
        for (char d = '0'; d <= '9'; ++d) {
            const float adv = f.Advance(d);
            lo = std::min(lo, adv); hi = std::max(hi, adv);
        }
        return Figures{ f, hi - lo > 0.01f ? roundf(hi) : 0.0f };
    };
    auto isDigit = [](char ch) { return ch >= '0' && ch <= '9'; };
    auto figW = [&](const Figures& g, const char* t) {
        if (g.digitW <= 0.0f) return g.face.W(t);
        float w = 0.0f;
        for (; *t; ++t) w += isDigit(*t) ? g.digitW : g.face.Advance(*t);
        return w;
    };

    // One way of setting the readout, and what it measures.
    struct Look {
        Face fig, cap, sub, badge;  // figures, channel letters, 8-bit row and row names, mode badge
        float m;                    // size of the paddings and gaps next to the full form's
        bool roomy;                 // the large figures' wider gaps
        bool showBadge, showRows;
        bool tight;                 // close gaps, and the short slot while no value needs the long one
    };
    struct Layout {
        Look k; Figures fig;
        float padX, padY, capGap, cellGap, avgGap, lead, badgeW, rowLabW, cellW[5], total, lineH, bh;
        float gapBefore(int c) const { return c == 4 ? avgGap : cellGap; }
    };
    const float floorPx = 10.0f * u;
    auto measure = [&](Look k) {
        // The 8-bit row reaches the readability limit before the main figures.
        k.sub.px = std::max(k.sub.px, floorPx);
        Layout L{}; L.k = k; L.fig = figures(k.fig);
        const float mu = u * k.m;
        L.padX = (k.tight ? 9.0f : 12.0f) * mu; L.padY = (k.tight ? 5.0f : 7.0f) * mu;
        L.capGap = (k.tight ? 5.0f : 6.0f) * mu;
        L.cellGap = (k.roomy ? 18.0f : k.tight ? 8.0f : 11.0f) * mu;
        L.avgGap = k.tight ? 14.0f * mu : L.cellGap;  // (it holds the rule that sets the average apart)
        L.lead = 12.0f * mu;
        const float slot = ceilf(figW(L.fig, k.tight && !longSlot ? kSlotShort : kSlot));
        L.badgeW = k.showBadge ? std::max(k.badge.W("PEAK"), k.badge.W("PIXEL")) + 14.0f * mu : 0.0f;
        L.rowLabW = k.showRows ? std::max(k.sub.W(row1), twoLine ? k.sub.W(row2) : 0.0f) : 0.0f;
        L.total = (k.showBadge ? L.badgeW + L.lead : 0.0f) + (k.showRows ? L.rowLabW + L.lead : 0.0f);
        for (int c = 0; c < ncell; ++c) {
            // (max: an out-of-range value of eight or more digits still must not overlap its neighbor)
            L.cellW[c] = k.cap.W(cells[c].cap) + L.capGap + std::max(slot, figW(L.fig, cells[c].val));
            L.total += L.cellW[c] + (c > 0 ? L.gapBefore(c) : 0.0f);
        }
        L.lineH = k.fig.px;
        L.bh = L.lineH + (twoLine ? k.sub.px + 1.0f * mu : 0.0f);
        return L;
    };

    // Where it can go: between the panel's axis labels, in the first of three
    // rows with room. The top row is shared with the panel's chip and the
    // toolbar; the one under the toolbar can hold a chip that was moved down;
    // the third is the first row below those that is free from side to side.
    const float left = a0.x + keepL, right = a1.x - keepR;
    const float mid = floorf((a0.x + a1.x) * 0.5f);
    const float gapX = 14.0f * u, gapY = 6.0f * u;
    auto blocks = [&](const ControlRect& r, float top, float h, float x0, float x1) {
        return r.max.y > top && r.min.y < top + h && r.max.x > x0 && r.min.x < x1;
    };
    auto freeRow = [&](float top, float h, float x0, float x1) {  // first row at or below top with x0..x1 clear of chips
        float old;
        do {
            old = top;
            for (int i = 0; i < count; ++i) if (blocks(chips[i], top, h, x0, x1)) top = chips[i].max.y + gapY;
        } while (old != top);
        return top;
    };
    Layout L{};
    float cx = 0.0f, y = 0.0f;
    auto place = [&](const Layout& candidate, bool dodgeHandles) {
        const float half = candidate.total * 0.5f + candidate.padX, h = candidate.bh + candidate.padY * 2.0f;
        float top = a0.y + 10.0f * u;
        for (int row = 0; row < 3; ++row) {
            if (row == 1) top = toolbar.max.y + gapY;
            if (row == 2) top = freeRow(top, h, left, right);
            // What the controls in this row leave free: each takes the side of the panel it is on.
            float lo = left, hi = right;
            auto cut = [&](const ControlRect& r, float gap) {
                if (!blocks(r, top, h, left, right)) return;
                if ((r.min.x + r.max.x) * 0.5f < mid) lo = std::max(lo, r.max.x + gap);
                else hi = std::min(hi, r.min.x - gap);
            };
            cut(toolbar, gapX);
            for (int i = 0; i < count; ++i) cut(chips[i], gapX);
            if (handles && dodgeHandles) for (const ControlRect& r : *handles) cut(r, 8.0f * u);
            // (and it has to end inside the panel: a short one sends a
            // two-line form in a lower row across the divider)
            if (hi - lo < half * 2.0f || top + h > a1.y) continue;
            L = candidate;
            cx = std::clamp(mid, lo + half, hi - half);
            y = top + L.padY;
            return true;
        }
        return false;
    };

    // The ladder, most complete form first; the first that fits is drawn.
    // Words go before figures, and space before size: the row names, then the
    // mode badge, then the roomy fixed-width cells (tight), and only then the
    // type gets smaller, which costs legibility. The tight forms keep every
    // decimal a value has; when one needs the long slot, a narrow panel takes
    // the next smaller form instead.
    const Face bodyF = FaceOf(UiFont::Body), boldF = FaceOf(UiFont::Bold);
    const Face smallF = FaceOf(UiFont::Small), smallBoldF = FaceOf(UiFont::SmallBold);
    const float kSmall = 15.0f / 17.0f, kTiny = 13.0f / 17.0f;  // the cuts' sizes next to Body
    Look smallest{ FaceOf(UiFont::Tiny, UiFont::Body, kTiny), FaceOf(UiFont::TinyBold, UiFont::Bold, kTiny),
                   FaceOf(UiFont::Micro, UiFont::Small, 11.0f / 15.0f), smallBoldF, kTiny, false, false, false, true };
    // The single-font fallback starts at 13 px instead of 17 px.
    smallest.fig.px = std::max(smallest.fig.px, floorPx);
    smallest.cap.px = std::max(smallest.cap.px, floorPx);
    const Look ladder[] = {
        { bodyF, boldF, smallF, smallBoldF, 1.0f, false, true,  true,  false },
        { bodyF, boldF, smallF, smallBoldF, 1.0f, false, true,  false, false },
        { bodyF, boldF, smallF, smallBoldF, 1.0f, false, false, false, false },
        { bodyF, boldF, smallF, smallBoldF, 1.0f, false, false, false, true },
        { FaceOf(UiFont::Small, UiFont::Body, kSmall), FaceOf(UiFont::SmallBold, UiFont::Bold, kSmall),
          FaceOf(UiFont::Tiny, UiFont::Small, 13.0f / 15.0f), smallBoldF, kSmall, false, false, false, true },
        smallest,
    };
    const int kSizeEnd[] = { 4, 5, 6 };  // one past the last form of each type size in the ladder
    // Large figures while they take no more than 0.6 of the panel.
    const Layout large = measure(Look{ FaceOf(UiFont::Large), boldF, smallF, smallBoldF, 1.0f, true, true, true, false });
    bool placed = large.total + large.padX * 2.0f <= (a1.x - a0.x) * 0.6f && (place(large, true) || place(large, false));
    // To stay off the plot's handles the readout gives up words and spacing,
    // but not type size: when no form of a size fits beside them, the forms
    // of that size are tried again over them.
    for (int size = 0, first = 0; !placed && size < 3; first = kSizeEnd[size++])
        for (int dodge = 1; !placed && dodge >= 0; --dodge)
            for (int i = first; !placed && i < kSizeEnd[size]; ++i)
                placed = place(measure(ladder[i]), dodge != 0);
    // Below the smallest cut the type is drawn scaled, a pixel of height at a
    // time, down to where it stops being readable.
    auto scaled = [&](float px) {
        Look k = smallest;
        const float t = px / smallest.fig.px;
        k.fig.px = k.cap.px = px;
        k.sub = k.sub.Scaled(t); k.m *= t;
        return k;
    };
    // At fractional DPI the last step can be less than a pixel.
    for (float px = smallest.fig.px; !placed && px > floorPx; ) {
        px = std::max(floorPx, px - 1.0f);
        const Layout candidate = measure(scaled(px));
        placed = place(candidate, true) || place(candidate, false);
    }
    if (!placed) {
        // No room even so. It still must not cover the axis labels: start at
        // their edge and run on to the right, below the chips there.
        L = measure(scaled(floorPx));
        const float w = L.total + L.padX * 2.0f, h = L.bh + L.padY * 2.0f;
        cx = left + w * 0.5f;
        y = freeRow(toolbar.max.y + gapY, h, left, left + w) + L.padY;
    }

    const Look& k = L.k;
    const float mu = u * k.m;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float x = floorf(cx - L.total * 0.5f);
    y = floorf(y);
    // Optional dark plate behind the readout for legibility. About 70%
    // opaque: it dims a trace enough for the text to read on it, and the
    // trace still shows through. The outline lies on the plate's edge, so
    // whatever it covers is dimmed twice: a light, mostly clear line shows as
    // a faint rim on black without cutting a dark line through a trace.
    if (s.readoutBg) {
        const ImVec2 p0(x - L.padX, y - L.padY), p1(x + L.total + L.padX, y + L.bh + L.padY);
        dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 182), 9.0f * mu);
        dl->AddRect(p0, p1, ui::U(ui::col::BorderHi, 0.15f), 9.0f * mu);
    }

    // Baselines: captions and row names share the figures' baseline.
    const float capY = y + (k.fig.Ascent() - k.cap.Ascent());
    const float row1Y = y + (k.fig.Ascent() - k.sub.Ascent()), row2Y = y + L.lineH + 1.0f * mu;

    // Mode badge: filled for the live pixel sample, quiet for frame peaks.
    if (k.showBadge) {
        const ImVec2 b0(x, floorf(y + (L.lineH - k.badge.px) * 0.5f - 2.0f * mu)), b1(x + L.badgeW, b0.y + k.badge.px + 6.0f * mu);
        dl->AddRectFilled(b0, b1, ui::U(peaks ? 0x373737 : ui::col::Accent), 4.0f * mu);
        const float tw = k.badge.W(badge);
        dl->AddText(k.badge.f, k.badge.px, ImVec2(floorf(x + (L.badgeW - tw) * 0.5f), b0.y + 3.0f * mu),
                    ui::U(peaks ? ui::col::Text : ui::col::OnAccent), badge);
        x += L.badgeW + L.lead;
    }
    if (k.showRows) {
        dl->AddText(k.sub.f, k.sub.px, ImVec2(x, row1Y), dim, row1);
        if (twoLine) dl->AddText(k.sub.f, k.sub.px, ImVec2(x, row2Y), dim, row2);
        x += L.rowLabW + L.lead;
    }
    for (int c = 0; c < ncell; ++c) {
        if (c > 0) x += L.gapBefore(c);
        if (c == 4) {  // the average is a different kind of number: set it apart
            const float rx = floorf(x - L.avgGap * 0.5f) + 0.5f;
            dl->AddLine(ImVec2(rx, y + 2.0f * mu), ImVec2(rx, y + L.lineH - 1.0f * mu), ui::U(0x454545));
        }
        const float capW = k.cap.W(cells[c].cap) + L.capGap;
        dl->AddText(k.cap.f, k.cap.px, ImVec2(x, capY), cells[c].capCol, cells[c].cap);
        if (L.fig.digitW <= 0.0f) {
            dl->AddText(k.fig.f, k.fig.px, ImVec2(x + capW, y), white, cells[c].val);
        } else {
            // Each digit centered in the common advance (see Figures above).
            float fx = x + capW;
            for (const char* t = cells[c].val; *t; ++t) {
                const float adv = k.fig.Advance(*t);
                const bool digit = isDigit(*t);
                dl->AddText(k.fig.f, k.fig.px, ImVec2(fx + (digit ? (L.fig.digitW - adv) * 0.5f : 0.0f), y), white, t, t + 1);
                fx += digit ? L.fig.digitW : adv;
            }
        }
        if (twoLine && cells[c].sub[0])
            dl->AddText(k.sub.f, k.sub.px, ImVec2(x + capW, row2Y), white, cells[c].sub);
        x += L.cellW[c];
    }
}

// Quad-cell width that panel i's fixed-aspect scope (vectorscope/CIE) can
// actually use at the given cell height — its graph plus label margins. 0 for
// stretchy scopes that take whatever width they get (and if the scope failed
// to create, which keeps the split centered).
static float IdealCellW(int i, float cellH, const Settings& s) {
    IScope* sc = g_panels[i].Scope();
    float aspect = sc ? sc->AspectRatio() : 0.0f;
    if (aspect <= 0.0f) return 0.0f;
    Margins m = sc->GetMargins(s);
    const float u = UiScale();
    return (cellH - (m.t + m.b) * u) * aspect + (m.l + m.r) * u;
}

// Transpose of IdealCellW for the stacked quad: the cell height panel i's
// fixed-aspect scope can use at the given cell width. underReadout: with the
// top margin it gets below the pixel / peak readout.
static float IdealCellH(int i, float cellW, const Settings& s, bool underReadout) {
    IScope* sc = g_panels[i].Scope();
    float aspect = sc ? sc->AspectRatio() : 0.0f;
    if (aspect <= 0.0f) return 0.0f;
    Margins m = sc->GetMargins(s);
    const float u = UiScale();
    const float t = underReadout ? std::max(m.t, m.tReadout) : m.t;
    return (cellW - (m.l + m.r) * u) / aspect + (t + m.b) * u;
}

// Layout rects within the given content area. stacked transposes the
// multi-panel layouts for portrait monitors: 2-up becomes top/bottom, and the
// quad goes column-major (panel 2 under panel 1, panels 3/4 in the right
// column — 1-based as in the UI; indices 0..3 elsewhere). split: absolute x
// (y when stacked) of the quad's movable divider (<0 = centered).
static void LayoutRects(ImVec2 p0, ImVec2 p1, int count, bool stacked, float split, ImVec2 out0[4], ImVec2 out1[4]) {
    if (count == 1) { out0[0] = p0; out1[0] = p1; return; }
    // Lay out with the divider on the x axis; for the stacked layouts that's
    // the transposed area, so swap x/y on the way in and back out.
    auto T = [stacked](ImVec2 v) { return stacked ? ImVec2(v.y, v.x) : v; };
    ImVec2 a0 = T(p0), a1 = T(p1);
    float w = a1.x - a0.x, h = a1.y - a0.y;
    const float pad = 2.0f;
    if (count == 2) {
        out0[0] = a0;                                   out1[0] = ImVec2(a0.x + w * 0.5f - pad, a1.y);
        out0[1] = ImVec2(a0.x + w * 0.5f + pad, a0.y);  out1[1] = a1;
    } else {
        float mx = (split > 0.0f) ? split : a0.x + w * 0.5f, my = a0.y + h * 0.5f;
        out0[0] = a0;                          out1[0] = ImVec2(mx - pad, my - pad);
        out0[1] = ImVec2(mx + pad, a0.y);      out1[1] = ImVec2(a1.x, my - pad);
        out0[2] = ImVec2(a0.x, my + pad);      out1[2] = ImVec2(mx - pad, a1.y);
        out0[3] = ImVec2(mx + pad, my + pad);  out1[3] = a1;
    }
    for (int i = 0; i < count; ++i) { out0[i] = T(out0[i]); out1[i] = T(out1[i]); }
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Without its shaders the app would come up with empty scopes and no
    // explanation - typically the exe was run straight out of the zip.
    if (!shader::Available()) {
        MessageBoxW(nullptr,
                    L"HDRScopes can't find its \"shaders\" folder.\n\n"
                    L"Extract the whole zip and run HDRScopes.exe from the extracted folder.",
                    L"HDRScopes", MB_OK | MB_ICONERROR);
        return 1;
    }
    g_set.Load();
    if (g_set.checkForUpdates) updatecheck::StartAsync();

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.style = CS_HREDRAW | CS_VREDRAW; wc.lpfnWndProc = WndProc; wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.lpszClassName = L"HDRScopesWnd";
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);

    const float sysScale = (float)GetDpiForSystem() / 96.0f;
    int wx = CW_USEDEFAULT, wy = CW_USEDEFAULT;
    int ww = (int)(1440 * sysScale), wh = (int)(900 * sysScale);
    // The saved placement, while its title bar is still on an attached
    // monitor (the one it was on may have been unplugged since).
    bool restored = false;
    const long long savedW = (long long)g_set.wndR - g_set.wndL, savedH = (long long)g_set.wndB - g_set.wndT;
    if (savedW > 0 && savedW <= INT_MAX && savedH > 0 && savedH <= INT_MAX) {
        RECT saved = { g_set.wndL, g_set.wndT, g_set.wndR, g_set.wndB };
        const float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromRect(&saved, MONITOR_DEFAULTTONEAREST));
        const UINT dpi = (UINT)std::lround(96 * scale);
        const int border = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        RECT title = saved;
        title.top += (LONG)std::min<long long>(savedH, border);
        title.bottom = (LONG)std::min((long long)saved.bottom, (long long)title.top + GetSystemMetricsForDpi(SM_CYCAPTION, dpi));
        struct TitleCheck { RECT rect; LONG minWidth; bool visible; } check{ title, (LONG)(64 * scale), false };
        EnumDisplayMonitors(nullptr, &title, [](HMONITOR mon, HDC, LPRECT, LPARAM param) -> BOOL {
            auto& check = *reinterpret_cast<TitleCheck*>(param);
            MONITORINFO mi = { sizeof(mi) };
            RECT vis;
            if (GetMonitorInfoW(mon, &mi) && IntersectRect(&vis, &check.rect, &mi.rcWork) &&
                vis.right - vis.left >= check.minWidth) check.visible = true;
            return !check.visible;
        }, reinterpret_cast<LPARAM>(&check));
        if (check.visible) {
            wx = saved.left; wy = saved.top; ww = (int)savedW; wh = (int)savedH;
            restored = true;
        }
    }
    if (!restored) {
        // The default size can exceed a small or heavily scaled primary screen
        // (1920x1080 at 125% is 1800x1125): fit it to the work area.
        RECT wa;
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
            const int waW = wa.right - wa.left, waH = wa.bottom - wa.top;
            if (ww > waW || wh > waH) {
                ww = std::min(ww, waW); wh = std::min(wh, waH);
                wx = wa.left + (waW - ww) / 2; wy = wa.top + (waH - wh) / 2;
            }
        }
    }
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName,
        L"HDRScopes " HS_WIDEN(HDRSCOPES_VERSION), WS_OVERLAPPEDWINDOW,
        wx, wy, ww, wh, nullptr, nullptr, hInst, nullptr);
    g_hwnd = hwnd;

    // The app is dark-themed throughout, so force a dark title bar regardless
    // of the OS light/dark setting (without this Windows paints it light when
    // the window is unfocused — and a scopes app lives unfocused).
    BOOL darkTitle = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkTitle, sizeof(darkTitle));

    if (!g_d3d.Init(hwnd)) { HDRLog("D3D init failed"); return 1; }

    IMGUI_CHECKVERSION(); ImGui::CreateContext();
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::GetIO().IniFilename = nullptr;
    ImGui_ImplWin32_Init(hwnd); ImGui_ImplDX11_Init(g_d3d.Device(), g_d3d.Context());

    // UI scale follows the window's monitor DPI (WM_DPICHANGED tracks moves);
    // HDRSCOPES_UISCALE=1.5 overrides it for testing.
    float uiScale = (float)GetDpiForWindow(hwnd) / 96.0f;
    if (const char* e = getenv("HDRSCOPES_UISCALE")) {
        float v = (float)atof(e);
        if (v >= 0.5f && v <= 4.0f) { g_uiScaleOverride = v; uiScale = v; }
    }
    ApplyUiScale(uiScale);

    g_test.Init(g_d3d.Device());
    g_blur.Init(g_d3d.Device());
    g_probe.Init(g_d3d.Device());
    g_peaks.Init(g_d3d.Device());
    g_capture.Init(g_d3d.Device());
    // A settings file from before the display was saved by name holds its
    // position in DXGI's output list. The display at that position now is
    // taken to be the one that was picked; with none there the choice is lost,
    // and the automatic one beats adopting a display nobody picked.
    if (g_set.legacyOutputIndex >= 0) {
        for (auto& o : CaptureSource::EnumerateOutputs())
            if (o.index == g_set.legacyOutputIndex) g_set.outputName = NarrowName(o.name);
        g_set.legacyOutputIndex = -1;
    }
    const CaptureSource::DisplayId picked{ WideName(g_set.outputConnector), WideName(g_set.outputName) };
    if (picked.empty()) g_capture.RetargetToPoint(DefaultCapturePoint());
    else g_capture.RetargetTo(picked);
    for (auto& p : g_panels) p.Init(g_d3d.Device());

    // Lock/unlock arrive as WM_WTSSESSION_CHANGE. (The state at launch is not
    // queried: a wrong "locked" would leave the app idle until the next unlock.)
    g_sessionNotifications = WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION) != FALSE;
    ShowWindow(hwnd, g_set.wndShow == SW_MAXIMIZE ? SW_MAXIMIZE : SW_SHOW);
    UpdateWindow(hwnd);
    timeBeginPeriod(1);

    LARGE_INTEGER freq; QueryPerformanceFrequency(&freq);
    LARGE_INTEGER prev; QueryPerformanceCounter(&prev);

    bool occluded = false;  // the last Present reported DXGI_STATUS_OCCLUDED
    std::wstring whiteOutput;           // display the SDR white was last queried for
    bool whiteOutputHDR = false;
    ULONGLONG captureMissingSince = 0;  // when the display stopped giving frames (0: it gives them)
    CaptureSource::DisplayId captureMissingOutput;
    bool running = true;
    while (running) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) running = false;
            TranslateMessage(&msg); DispatchMessage(&msg);
        }
        if (!running) break;

        // Apply a pending DPI rescale before the resize path so a cross-monitor
        // move rebuilds ImGui device objects once, not twice (ApplyUiScale only
        // invalidates; the resize block or NewFrame recreates).
        if (g_pendingUiScale > 0.0f) {
            if (fabsf(g_pendingUiScale - UiScale()) > 0.01f) ApplyUiScale(g_pendingUiScale);
            g_pendingUiScale = -1.0f;
        }

        if (g_resize) {
            g_d3d.Resize(g_resizeW, g_resizeH);
            // ResizeBuffers can fail yet leave a usable view of the old
            // buffer. ImGui already uses the new client size, so retry.
            if (!g_d3d.BackBufferRTV() || (g_resizeW && g_resizeH &&
                (g_d3d.Width() != g_resizeW || g_d3d.Height() != g_resizeH))) {
                Sleep(50);
                continue;
            }
            ImGui_ImplDX11_InvalidateDeviceObjects(); ImGui_ImplDX11_CreateDeviceObjects();
            g_resize = false;
        }

        // SDR white level (refresh ~1/s; near-realtime for the UI + SDR-white zoom).
        // Scope math uses the *captured* monitor; UI brightness uses the monitor
        // the app window is on (they can differ on a mixed-HDR multi-monitor setup).
        ULONGLONG now = GetTickCount64();
        FinishWindowPick(now);

        // Flip-model Present does not reliably report occlusion. Minimize
        // and session lock have independent Win32 signals.
        if (IsIconic(hwnd) || g_sessionLocked) {
            captureMissingSince = 0;  // (time spent idle is not time spent failing)
            MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            QueryPerformanceCounter(&prev);
            continue;
        }
        if (occluded) {
            if (g_d3d.Present(false, true) == DXGI_STATUS_OCCLUDED) { captureMissingSince = 0; Sleep(50); continue; }
            occluded = false;
            QueryPerformanceCounter(&prev);
        }

        // ---- Source ----
        ID3D11ShaderResourceView* srcSRV = nullptr; UINT srcW = 0, srcH = 0; RECT outRect = {};
        bool usingTest = g_set.debugShowTestPattern && g_set.useTestPattern;
        if (usingTest) { g_test.Generate(); srcSRV = g_test.SRV(); srcW = g_test.Width(); srcH = g_test.Height(); outRect = { 0,0,(LONG)srcW,(LONG)srcH }; }
        else {
            if (AcquireCaptureFrame()) {
                srcSRV = g_capture.SRV();
                srcW = g_capture.Width();
                srcH = g_capture.Height();
            }
            outRect = g_capture.DesktopRect();
        }

        // A display that can't be captured (disconnected, on another GPU): the
        // scopes are blank then, and say why once it has lasted. The capture
        // also drops out for a moment around every display change, and a
        // display just switched to gets the same moment.
        const bool captureMissing = !usingTest && !srcSRV;
        if (!captureMissing) captureMissingSince = 0;
        else if (!captureMissingSince || captureMissingOutput != g_capture.Wanted()) captureMissingSince = now;
        captureMissingOutput = g_capture.Wanted();

        // AcquireFrame can rediscover an HDR mode change.
        if (now - g_lastSdrQuery > 1000 || whiteOutput != g_capture.Wanted().name || whiteOutputHDR != g_capture.IsHDR()) {
            whiteOutput = g_capture.Wanted().name;
            whiteOutputHDR = g_capture.IsHDR();
            // An SDR output is captured as 8-bit sRGB and linearized so that
            // 1.0 is its white: by the scRGB convention that is 80 nits,
            // whatever the query returns for a display with HDR off. (Nothing
            // is scoped while the display is away, so its number is idle then.)
            g_sdrWhiteNits = whiteOutput.empty() ? sdrwhite::QueryPrimaryNits(200.0f)
                           : whiteOutputHDR ? sdrwhite::QueryNits(whiteOutput.c_str(), 200.0f) : 80.0f;
            MONITORINFOEXW mi = {}; mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST), &mi))
                g_uiSdrWhiteNits = sdrwhite::QueryNits(mi.szDevice, 200.0f);
            g_lastSdrQuery = now;
        }
        float uiB = (g_d3d.IsHDR() && g_set.uiFollowSdrWhite) ? (g_uiSdrWhiteNits / 80.0f) : 1.0f;
        ImGui_ImplDX11_SetUIBrightness(uiB);

        // ---- Region crop ----
        Region region; region.mode = (RegionMode)g_set.regionMode;
        if (g_set.regionMode == 1) region.targetWindow = PickedWindowAlive() ? g_pickedWindow : nullptr;
        else if (g_set.regionMode == 2) {
            // (64-bit sum: the fields are typed freely, and left + width must not wrap)
            auto edge = [](int origin, int size) { return (LONG)std::clamp((long long)origin + size, (long long)LONG_MIN, (long long)LONG_MAX); };
            region.desktopRect = { g_set.dragRect[0], g_set.dragRect[1], edge(g_set.dragRect[0], g_set.dragRect[2]), edge(g_set.dragRect[1], g_set.dragRect[3]) };
        }
        int cx = 0, cy = 0, cw = (int)srcW, ch = (int)srcH;
        g_emptyTitle = g_emptyHint = nullptr; g_emptyIsRegion = false;
        if (captureMissing) {
            if (now - captureMissingSince < 1000) {
                // (not yet: see captureMissingSince)
            } else if (!g_capture.Wanted().empty() && !g_capture.IsAttached()) {
                // The display to capture is not there. No other display is
                // scoped in its place, not even at start-up: it would pass
                // for the one that was picked. (Not named by its number: with
                // it gone, another display can have that.)
                g_emptyTitle = "The chosen display is not connected";
                g_emptyHint = "Pick another under Settings > Source.\nScoping starts by itself when it is back.";
            } else {
                g_emptyTitle = "This display can't be captured right now";
                g_emptyHint = "It may be disconnected, or connected to a different GPU than the one "
                              "HDRScopes runs on.\nHDRScopes keeps trying.";
            }
        } else if (!usingTest && g_set.regionMode != 0 &&
                   !region.ResolveToTexel(outRect, srcW, srcH, cx, cy, cw, ch)) {
            // No part of the chosen region is on this display. Nothing is
            // scoped: the whole display in its place would look like a
            // measurement of the region.
            srcSRV = nullptr; cx = cy = cw = ch = 0;
            g_emptyIsRegion = true;
            if (g_set.regionMode == 2 && (g_set.dragRect[2] <= 0 || g_set.dragRect[3] <= 0)) {
                g_emptyTitle = "The selected rectangle has no area";
                g_emptyHint = "Enter a positive width and height under Settings > Source.";
            } else if (g_set.regionMode == 2) {
                g_emptyTitle = "The selected rectangle is not on the captured display";
                g_emptyHint = "Select a region or another display under Settings > Source, or set Region to Full.";
            } else if (!g_pickedWindow) {
                g_emptyTitle = "No window picked";
                g_emptyHint = "Pick the window to scope under Settings > Source, or set Region to Full.";
            } else if (!PickedWindowAlive()) {
                g_emptyTitle = "The picked window was closed";
                g_emptyHint = "Pick another window under Settings > Source, or set Region to Full.";
            } else {
                g_emptyTitle = "The picked window is not on the captured display";
                g_emptyHint = "It may be minimized, hidden, or on another monitor or virtual desktop.\n"
                              "Scoping resumes when it is back.";
            }
        }
        g_lastCropW = cw; g_lastCropH = ch;
        UpdateTitleBar();

        // A readback still in flight belongs to the source it was taken from:
        // drop it when the source goes away or is replaced, so the readout
        // never shows the previous source's numbers. A same-size monitor
        // switch can reuse the SRV without a blank frame in between. A new
        // selection (region mode, rectangle, picked window) starts clean as
        // well; a window that merely moves keeps its readout running.
        static const ID3D11ShaderResourceView* measuredSource = nullptr;
        static UINT64 measuredSerial = 0;
        static int measuredMode = 0, measuredRect[4] = { 0, 0, 0, 0 };
        static HWND measuredWindow = nullptr;
        const UINT64 serial = usingTest ? 0 : g_capture.SourceSerial();
        const HWND window = g_set.regionMode == 1 ? g_pickedWindow : nullptr;
        const bool reselected = g_set.regionMode != measuredMode || window != measuredWindow ||
                                (g_set.regionMode == 2 && memcmp(g_set.dragRect, measuredRect, sizeof(measuredRect)) != 0);
        if (srcSRV != measuredSource || serial != measuredSerial || reselected) {
            measuredSource = srcSRV;
            measuredSerial = serial;
            measuredMode = g_set.regionMode;
            measuredWindow = window;
            memcpy(measuredRect, g_set.dragRect, sizeof(measuredRect));
            g_peaks.Reset();
            g_probe.Reset();
        }

        // Optional source blur (scopes read the blurred texture; the probe below
        // still reads the original pixels for an accurate readout).
        ID3D11ShaderResourceView* scopeSRV = srcSRV;
        if (srcSRV && g_set.sourceBlur > 0.05f)
            scopeSRV = g_blur.Apply(srcSRV, srcW, srcH, g_set.sourceBlur, cx, cy, cw, ch);

        ScopeInput input; input.srcSRV = scopeSRV; input.rawSRV = srcSRV; input.srcW = srcW; input.srcH = srcH;
        input.cropX = cx; input.cropY = cy; input.cropW = cw; input.cropH = ch;
        input.sdrWhiteNits = g_sdrWhiteNits;
        input.rgbPrimaries = RgbPrimaries(g_set.rgbPrimaries);

        // ---- Region peaks + average (for the readout) ----
        // Peaks show when the cursor is off-region, or always (readoutSource);
        // the average is optional.
        // Reads the unblurred source, like the probe, so they reflect the true
        // signal.
        PeakMeter::Result peak;
        bool peaksValid = false;
        if (g_set.showHoverReadout && srcSRV)
            peaksValid = g_peaks.Measure(srcSRV, srcW, srcH, cx, cy, cw, ch, input.rgbPrimaries, peak);

        // ---- Hover probe (source pixel under cursor) ----
        ScopeFrame probe;
        const bool readoutProbes = g_set.showHoverReadout && g_set.readoutSource == 0;
        bool sampled = false;
        if ((g_set.showHoverProbe || readoutProbes) && !usingTest && srcSRV) {
            POINT cur; GetCursorPos(&cur);
            if (PtInRect(&outRect, cur)) {
                int tx = cur.x - outRect.left, ty = cur.y - outRect.top;
                if (tx >= cx && tx < cx + cw && ty >= cy && ty < cy + ch) {
                    float rgb[3];
                    sampled = true;
                    if (g_probe.Read(srcSRV, srcW, srcH, tx, ty, rgb)) {
                        probe.probeValid = true;
                        probe.probeRGB[0] = rgb[0]; probe.probeRGB[1] = rgb[1]; probe.probeRGB[2] = rgb[2];
                        probe.probeU = ((float)(tx - cx) + 0.5f) / (float)std::max(1, cw);
                        probe.probeV = ((float)(ty - cy) + 0.5f) / (float)std::max(1, ch);
                    }
                }
            }
        }
        // A frame without a sample (cursor off the region, nothing asking for
        // the pixel) drops the one still in flight: it would show for a frame
        // when sampling resumes, as the pixel the cursor is on by then.
        if (!sampled) g_probe.Reset();

        // (its R, G and B as the waveform, the histogram and the readout show them)
        if (probe.probeValid) primaries::FromRec709(input.rgbPrimaries, probe.probeRGB, probe.probeChannels);

        // Fade the floating controls (scope pickers + top-right strip) when the
        // cursor is outside the app window, so they stop covering the scopes
        // while HDRScopes is just being watched. WindowFromPoint (not a rect
        // test) so a foreign window overlapping ours still counts as outside.
        {
            POINT cur; GetCursorPos(&cur);
            HWND under = WindowFromPoint(cur);
            bool inside = under && GetAncestor(under, GA_ROOT) == g_hwnd;
            float target = inside ? 1.0f : std::clamp(g_set.controlsFadeOpacity, 0.0f, 1.0f);
            float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
            g_ctrlAlpha += (target - g_ctrlAlpha) * std::min(1.0f, dt * 10.0f);
        }

        // ---- ImGui frame ----
        ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
        UiTipsEnabled() = g_set.showTooltips;
        // Native widgets (including the color picker's previews) use this delay too.
        ImGui::GetStyle().HoverDelayNormal = g_set.showTooltips ? 0.55f : FLT_MAX;

        ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos); ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        // The host clip rect must include the waveform's black row and last column.
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::Begin("##host", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus);
        ImGui::PopStyleVar();

        ImVec2 area0 = ImGui::GetWindowPos();
        ImVec2 area1 = ImVec2(area0.x + ImGui::GetWindowSize().x, area0.y + ImGui::GetWindowSize().y);
        int count = (int)g_set.layout;
        const float u = UiScale();

        // Settings sidebar: docked beside the scopes (which reflow, so a plot
        // stays fully visible while it is being tuned) when the window has
        // room for both; in a small window it lies over their right edge.
        const ImVec2 full1 = area1;
        const float sidebarW = std::min(kSidebarW * u, full1.x - area0.x);
        if (g_showControls && (full1.x - area0.x) >= sidebarW + 560.0f * u) area1.x -= sidebarW;
        ImVec2 scopeArea0 = area0;

        // Quad layout: when one column holds only fixed-aspect scopes
        // (vectorscope/CIE) and the other has a stretchy one, shift the
        // vertical split so the square column gets just the width its graphs
        // can use and the stretchy column takes the reclaimed space.
        // Never below 50% for the stretchy column (narrow windows stay 50/50).
        // Stacked: the same transposed — panel indices {0,2} form the top row,
        // {1,3} the bottom, and it's the horizontal divider that moves.
        const bool stacked = g_set.layoutStacked;
        float split = -1.0f;
        // Layout uses the margins and aspect ratios of this frame's scopes.
        for (int i = 0; i < count; ++i) g_panels[i].EnsureScope(g_set.panelScope[i]);

        // Each panel's scope picker sits at its top-left, right of the scope's
        // left label margin (the waveform's nit labels) so it never covers the
        // numbers. A fixed-aspect graph is centered in its panel with nothing
        // in that margin, so its picker sits in the panel's corner. A zoomed
        // panel shows its zoom next to it.
        const float chipH = kChipH * u, chipTop = 10.0f * u;
        auto panelChipX = [&](int i) {
            IScope* sc = g_panels[i].Scope();
            if (sc && sc->AspectRatio() > 0.0f) return chipTop;
            float ml = sc ? sc->GetMargins(g_set).l : 0.0f;
            return (std::max(ml, 2.0f) + 8.0f) * u;
        };

        // Top-right toolbar geometry (the readout needs it to dodge the buttons):
        // [zoom] | [1][2][4] | [Settings]. It shares the top-right panel's
        // first row with that panel's chip; when the panel is too narrow for
        // both, Settings drops its label (setW = layW).
        const float tbH = 32.0f * u, tbPad = 3.0f * u, btnH = tbH - tbPad * 2.0f, sepW = 9.0f * u;
        const float zoomW = ImGui::CalcTextSize("00.00\xC3\x97").x + 39.0f * u;
        const float layW = 30.0f * u;
        const float setWFull = ImGui::CalcTextSize("Settings").x + 41.0f * u;
        const float tbRest = tbPad * 2.0f + zoomW + sepW + layW * 3.0f + sepW;
        // Panel width at which panel i's chip clears its right-hand neighbour,
        // or (setW > 0) the toolbar with a Settings button that wide.
        auto firstRowW = [&](int i, float setW) {
            const float chip = panelChipX(i) + ScopeChipWidth(g_set.panelScope[i]);
            return setW > 0.0f ? chip + 16.0f * u + tbRest + setW + 10.0f * u : chip + 8.0f * u;
        };

        if (count == 4) {
            const float pad = 2.0f;  // matches LayoutRects
            // Divider axis: x across columns, or y across stacked rows. cell
            // is the cell's fixed extent on the other axis.
            float lo = stacked ? scopeArea0.y : scopeArea0.x, hi = stacked ? area1.y : area1.x;
            float cell = (stacked ? area1.x - scopeArea0.x : area1.y - scopeArea0.y) * 0.5f - pad;
            // A stacked top row (panels 0 and 2) that is all fixed-aspect has
            // the readout over it, and its graphs start lower for that (see
            // the panel loop below): it is sized for them as drawn.
            auto ideal = [&](int i) {
                return stacked ? IdealCellH(i, cell, g_set, g_set.showHoverReadout && i % 2 == 0) : IdealCellW(i, cell, g_set);
            };
            auto pairIdeal = [&](int a, int b) {  // largest ideal extent; 0 = has a stretchy panel
                float ia = ideal(a), ib = ideal(b);
                return (ia > 0.0f && ib > 0.0f) ? std::max(ia, ib) : 0.0f;
            };
            float first = pairIdeal(0, 2), second = pairIdeal(1, 3);  // left/right, or top/bottom
            // In a short window the squares are narrower than the controls
            // above them: a column also keeps the width its panels' first
            // rows need (the top-right one holds the compact toolbar too), so
            // no chip has to drop below the toolbar or onto the next panel.
            // Stacked, the divider moves rows, which leaves the widths alone.
            if (!stacked) {
                if (first > 0.0f)  first = std::max({ first, firstRowW(0, 0.0f), firstRowW(2, 0.0f) });
                if (second > 0.0f) second = std::max({ second, firstRowW(1, layW), firstRowW(3, 0.0f) });
            }
            float mid = (lo + hi) * 0.5f;
            if (second > 0.0f && first <= 0.0f)      split = std::max(mid, hi - pad - second);
            else if (first > 0.0f && second <= 0.0f) split = std::min(mid, lo + pad + first);
        }
        ImVec2 r0[4], r1[4]; LayoutRects(scopeArea0, area1, count, stacked, split, r0, r1);

        // The panel the settings sidebar is editing (Scopes tab), or -1.
        const int editing = (g_showControls && g_settingsTab == 1) ? std::clamp(g_settingsPanel, 0, count - 1) : -1;

        // The panel whose first row the toolbar shares.
        int trp = 0;
        for (int i = 1; i < count; ++i)
            if (r0[i].y < r0[0].y + 1.0f && r1[i].x > r1[trp].x) trp = i;
        const bool tbCompact = (r1[trp].x - r0[trp].x) < firstRowW(trp, setWFull);
        const float setW = tbCompact ? layW : setWFull;
        const float tbW = tbRest + setW;
        const float stripX = area1.x - tbW - 10.0f * u, stripY = area0.y + chipTop - 3.0f * u;

        const ControlRect toolbar{ ImVec2(stripX, stripY), ImVec2(stripX + tbW, stripY + tbH) };
        ControlRect chips[4];
        char zoomLabel[4][24]{};
        float zoomWidth[4]{};
        bool overControls = ImGui::IsMouseHoveringRect(toolbar.min, toolbar.max);
        for (int i = 0; i < count; ++i) {
            ImVec2 cp(r0[i].x + panelChipX(i), r0[i].y + chipTop);
            // A narrow quad column can put even the settings segment outside
            // the scope area. Keep the group reachable and clear nearby chips.
            if (g_set.zoom[i] > 1.001f) {
                snprintf(zoomLabel[i], sizeof(zoomLabel[i]), "%.2f\xC3\x97", g_set.zoom[i]);
                zoomWidth[i] = ImGui::CalcTextSize(zoomLabel[i]).x + 36.0f * u;
            }
            const float chipsW = ScopeChipWidth(g_set.panelScope[i]) + (zoomWidth[i] ? zoomWidth[i] + 6.0f * u : 0.0f);
            chips[i] = PlacePanelChips(cp, ImVec2(chipsW, chipH), area0.x, area1.x, toolbar, chips, i);
            overControls |= ImGui::IsMouseHoveringRect(chips[i].min, chips[i].max);
        }
        // A sidebar too wide to dock lies over the plots. Choose a panel
        // for the message or readout by how much of it is still visible.
        const float visX = g_showControls ? full1.x - sidebarW : area1.x;
        auto visibleRight = [&](int i) { return std::clamp(visX, r0[i].x, r1[i].x); };
        auto visibleWidth = [&](int i) { return visibleRight(i) - r0[i].x; };

        // Hover readout: centered over the widest panel touching the top edge
        // (with an off-center quad split that's the stretchy scope, which has
        // room to spare), so it clears the divider and the fixed-aspect graphs.
        // Candidates (indices): 0/1 side by side, 0 alone in stacked 2-up, 0/2
        // in the stacked quad. A width tie goes to a stretchy scope over a
        // fixed-aspect one — the stacked quad's top cells always tie, and a
        // square's graph is exactly where the readout would land — else to the
        // lower index.
        auto stretchy = [&](int i) { IScope* sc = g_panels[i].Scope(); return !sc || sc->AspectRatio() <= 0.0f; };
        auto onTopEdge = [&](int i) { return r0[i].y < r0[0].y + 1.0f; };
        int rp = 0;
        for (int i = 1; i < count; ++i) {
            if (!onTopEdge(i)) continue;
            float dw = visibleWidth(i) - visibleWidth(rp);
            if (dw > 1.0f || (fabsf(dw) <= 1.0f && stretchy(i) && !stretchy(rp))) rp = i;
        }

        // Every plot runs under its panel's floating controls, which fade
        // while the cursor is away. The readout does not fade: the panel it is
        // over gives its plot the top margin the scope asks for there (the
        // waveform asks for none: its top is the rarely used 10,000-nit end).
        // Fixed-aspect graphs beside a fixed-aspect one get it too, which
        // keeps them about the same size.
        for (int i = 0; i < count; ++i) {
            ImVec2 p0 = r0[i];
            IScope* sc = g_panels[i].Scope();
            if (sc && g_set.showHoverReadout && onTopEdge(i) && (i == rp || (!stretchy(rp) && !stretchy(i)))) {
                const Margins m = sc->GetMargins(g_set);
                p0.y += std::max(0.0f, m.tReadout - m.t) * u;
            }
            g_panels[i].Draw(i, p0, r1[i], input, g_set, g_sdrWhiteNits, probe, uiB, overControls, g_ctrlAlpha);
        }
        if (g_emptyTitle) {
            // In the largest panel: its middle is clear of the dividers and of
            // every panel's chip, wherever the layout puts them.
            auto size = [&](int i) { return visibleWidth(i) * (r1[i].y - r0[i].y); };
            int big = 0;
            for (int i = 1; i < count; ++i) if (size(i) > size(big) + 1.0f) big = i;
            DrawEmptyState(ImGui::GetWindowDrawList(), r0[big], ImVec2(visibleRight(big), r1[big].y), g_emptyTitle, g_emptyHint);
        }

        // Hairline dividers in the gaps between panels (no boxes: the plots
        // run to the window edge).
        ImDrawList* dl = ImGui::GetWindowDrawList();
        {
            const ImU32 line = ui::U(ui::col::Line);
            const float gap = 2.0f;  // LayoutRects' pad: half the gap between panels
            for (int i = 0; i < count; ++i) {
                if (r1[i].x < area1.x - 1.0f)
                    dl->AddLine(ImVec2(r1[i].x + gap, r0[i].y), ImVec2(r1[i].x + gap, r1[i].y), line);
                if (r1[i].y < area1.y - 1.0f)
                    dl->AddLine(ImVec2(r0[i].x, r1[i].y + gap), ImVec2(r1[i].x, r1[i].y + gap), line);
            }
            // While the Scopes tab is open, outline the panel it is editing.
            if (editing >= 0 && count > 1)
                dl->AddRect(ImVec2(r0[editing].x + 1.0f, r0[editing].y + 1.0f), ImVec2(r1[editing].x - 1.0f, r1[editing].y - 1.0f),
                            ui::U(0x5a5a5a), 0.0f, 0, 1.0f);
        }

        // The readout, over the panel chosen above (after the panels: it keeps
        // clear of the handles they just drew).
        const Margins rm = g_panels[rp].Scope() ? g_panels[rp].Scope()->GetMargins(g_set) : Margins{};
        DrawHoverReadout(probe, g_set, g_sdrWhiteNits, peak, peaksValid,
                         r0[rp], ImVec2(visibleRight(rp), r1[rp].y - rm.b * u),
                         panelChipX(rp), (std::max(rm.r, 2.0f) + 6.0f) * u, toolbar, chips, count,
                         g_panels[rp].Scope() ? g_panels[rp].Scope()->PlotHandles() : nullptr);

        // The whole floating-controls layer (toolbar + pickers) fades while
        // the cursor is outside the window (View > Floating controls).
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, g_ctrlAlpha);
        {
            ui::Plate(dl, ImVec2(stripX, stripY), ImVec2(stripX + tbW, stripY + tbH), 9.0f * u, 1.0f);
            float x = stripX + tbPad;
            const float by = stripY + tbPad;
            auto separator = [&] {
                dl->AddLine(ImVec2(floorf(x + sepW * 0.5f), by + 5.0f * u), ImVec2(floorf(x + sepW * 0.5f), by + btnH - 5.0f * u), ui::U(ui::col::Border));
                x += sepW;
            };

            // Zoom: the largest zoom on screen; click resets every panel.
            float zmax = 1.0f;
            for (int i = 0; i < count; ++i) zmax = std::max(zmax, g_set.zoom[i]);
            char zlbl[32]; snprintf(zlbl, sizeof(zlbl), "%.2f\xC3\x97", zmax);
            ImGui::SetCursorScreenPos(ImVec2(x, by));
            if (ui::ToolButton("##zoom", ui::Icon::Zoom, true, zlbl, false, ImVec2(zoomW, btnH),
                               zmax > 1.001f ? ui::col::Text : ui::col::TextDim))
                for (int i = 0; i < 4; ++i) { g_set.zoom[i] = 1; g_set.panX[i] = g_set.panY[i] = 0; }
            UiTip("Zoom\n"
                  "Scroll over a scope to zoom in.\n"
                  "Middle-drag to pan.\n"
                  "Click here to reset every panel.");
            x += zoomW;
            separator();

            // Layout. Right-clicking 2 or 4 flips the stacked option (same as
            // View > Stack vertically), and the icons show which way it is.
            struct Lay { LayoutMode mode; ui::Icon icon; const char* tip; };
            const Lay lays[3] = {
                { LayoutMode::Single, ui::Icon::Single, "One scope." },
                { LayoutMode::SideBySide, stacked ? ui::Icon::SplitStacked : ui::Icon::Split,
                  "Two scopes. Click again, or right-click, to flip between side-by-side and stacked (applies to the 2- and 4-panel layouts)." },
                { LayoutMode::Quad, ui::Icon::Quad,
                  "Four scopes. Click again, or right-click, to flip between side-by-side and stacked (applies to the 2- and 4-panel layouts)." },
            };
            for (int k = 0; k < 3; ++k) {
                ImGui::SetCursorScreenPos(ImVec2(x, by));
                ImGui::PushID(3100 + k);
                if (ui::ToolButton("##layout", lays[k].icon, true, nullptr, g_set.layout == lays[k].mode, ImVec2(layW, btnH), ui::col::TextDim)) {
                    // Clicking the layout that is already active flips its orientation.
                    if (k > 0 && g_set.layout == lays[k].mode) g_set.layoutStacked = !g_set.layoutStacked;
                    g_set.layout = lays[k].mode;
                }
                if (k > 0 && UiResetClicked()) g_set.layoutStacked = !g_set.layoutStacked;
                UiTip(lays[k].tip);
                ImGui::PopID();
                x += layW;
            }
            separator();

            ImGui::SetCursorScreenPos(ImVec2(x, by));
            if (ui::ToolButton("##settings", ui::Icon::Gear, true, tbCompact ? nullptr : "Settings", g_showControls, ImVec2(setW, btnH), ui::col::TextDim))
                g_showControls = !g_showControls;
            UiTip("Settings for the app and every scope.");
        }

        for (int i = 0; i < count; ++i) {
            const ImVec2 cp = chips[i].min;
            ScopePickerChip(i, cp, editing == i);
            if (zoomWidth[i] > 0.0f) {
                // Zoom chip: shows this panel's zoom; click resets just this panel.
                const ImVec2 zp(chips[i].max.x - zoomWidth[i], cp.y), zs(zoomWidth[i], chipH);
                ImGui::PushID(3200 + i);
                ImGui::SetCursorScreenPos(zp);
                const bool reset = ui::HitButton("##zoomchip", zs);
                const bool hov = ImGui::IsItemHovered();
                UiTip("This panel is zoomed in. Click to reset it.");
                ImGui::PopID();
                const ImVec2 zq(zp.x + zs.x, zp.y + zs.y);
                dl->AddRectFilled(zp, zq, ui::U(hov ? ui::col::Control : ui::col::Panel), 7.0f * u);
                dl->AddRect(zp, zq, ui::U(hov ? ui::col::BorderHi : ui::col::Border), 7.0f * u);
                dl->AddText(ImVec2(zp.x + 11.0f * u, floorf(zp.y + (zs.y - ImGui::GetFontSize()) * 0.5f)), ui::U(ui::col::Text), zoomLabel[i]);
                ui::DrawIcon(dl, ui::Icon::Close, ImVec2(zq.x - 13.0f * u, zp.y + zs.y * 0.5f), 7.0f * u, ui::U(hov ? ui::col::Text : ui::col::TextFaint));
                if (reset) { g_set.zoom[i] = 1; g_set.panX[i] = g_set.panY[i] = 0; }
            }
        }
        ImGui::PopStyleVar();  // floating-controls fade alpha

        // FPS, bottom-right of the scopes, above that panel's axis labels.
        if (g_set.showFps) {
            char fps[32]; snprintf(fps, sizeof(fps), "%.0f fps", ImGui::GetIO().Framerate);
            ImFont* f = ui::Font(UiFont::Small);
            const float w = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, fps).x;
            IScope* corner = g_panels[count - 1].Scope();
            const Margins cm = corner ? corner->GetMargins(g_set) : Margins{};
            const ImVec2 fp(area1.x - w - (std::max(cm.r, 2.0f) + 10.0f) * u, area1.y - f->FontSize - (cm.b + 8.0f) * u);
            // On a plate: it sits over whatever the corner panel plots there.
            dl->AddRectFilled(ImVec2(fp.x - 6.0f * u, fp.y - 2.0f * u), ImVec2(fp.x + w + 6.0f * u, fp.y + f->FontSize + 2.0f * u),
                              IM_COL32(0, 0, 0, 240), 4.0f * u);
            dl->AddText(f, f->FontSize, fp, ui::U(ui::col::TextFaint), fps);
        }

        ImGui::End();
        ImGui::PopStyleVar();

        DrawSettingsPanel(ImVec2(full1.x - sidebarW, area0.y), ImVec2(sidebarW, full1.y - area0.y), count);
        DrawUpdateNotice((area0.x + area1.x) * 0.5f);

        ImGui::Render();
        ID3D11RenderTargetView* rtv = g_d3d.BackBufferRTV();
        const float clear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        g_d3d.Context()->OMSetRenderTargets(1, &rtv, nullptr);
        g_d3d.Context()->ClearRenderTargetView(rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        // When the sleep-based limiter is active it owns pacing, so present
        // unsynced; otherwise vsync.
        occluded = g_d3d.Present(g_set.fpsLimit == 0) == DXGI_STATUS_OCCLUDED;

        // FPS limiter. While a number is being typed it applies digit by
        // digit ("1" on the way to "144"), so a floor keeps the UI responsive
        // until the entry is finished.
        int fpsLimit = g_set.fpsLimit;
        if (fpsLimit > 0 && ImGui::GetIO().WantTextInput) fpsLimit = std::max(fpsLimit, 30);
        if (fpsLimit > 0) {
            double target = 1.0 / fpsLimit;
            for (;;) {
                LARGE_INTEGER c; QueryPerformanceCounter(&c);
                double elapsed = double(c.QuadPart - prev.QuadPart) / freq.QuadPart;
                if (elapsed >= target) { prev = c; break; }
                double remMs = (target - elapsed) * 1000.0;
                if (remMs > 2.0) Sleep((DWORD)(remMs - 1.0)); else Sleep(0);
            }
        } else {
            QueryPerformanceCounter(&prev);
        }
    }

    timeEndPeriod(1);

    // Save settings (the window placement was recorded in WM_DESTROY).
    SaveSettings();

    ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext();
    for (auto& p : g_panels) if (p.Scope()) p.Scope()->Shutdown();
    g_test.Shutdown(); g_probe.Shutdown(); g_peaks.Shutdown(); g_capture.Shutdown(); g_d3d.Shutdown();
    return 0;
}
