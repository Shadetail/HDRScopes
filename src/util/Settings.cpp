#include "util/Settings.h"
#include "util/Primaries.h"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#pragma comment(lib, "shell32.lib")

// Local-first storage: settings.ini lives next to the exe, so an unzipped
// copy is fully portable (and each copy can keep its own setup). When the
// exe's folder isn't writable (e.g. Program Files), %LOCALAPPDATA%\HDRScopes
// is the fallback; pre-1.0.1 files there still load and migrate on first save.
namespace {
std::wstring ExeDirIni() {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return L"";
    std::wstring p(exe);
    size_t slash = p.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"";
    p.resize(slash + 1);
    return p + L"settings.ini";
}

// create: make the folder too (for saving; a load must not leave an empty
// folder behind on a portable copy's first run).
std::wstring AppDataIni(bool create) {
    PWSTR path = nullptr;
    std::wstring dir = L".";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path))) {
        dir = path;
        CoTaskMemFree(path);
    }
    dir += L"\\HDRScopes";
    if (create) CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.ini";
}
}

namespace {
bool FileExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// Whether Save could write this existing file (opened for writing without
// touching its contents).
bool FileWritable(const std::wstring& p) {
    // The CRT truncates with CREATE_ALWAYS and normal attributes. Windows
    // rejects that for hidden/system files even when OPEN_EXISTING succeeds.
    const DWORD attrs = GetFileAttributesW(p.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) return false;
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}
}

// ---- tiny key=value writer/reader -------------------------------------------
namespace {
void W(std::ostream& o, const char* k, bool v)   { o << k << "=" << (v ? 1 : 0) << "\n"; }
void W(std::ostream& o, const char* k, int v)    { o << k << "=" << v << "\n"; }
void W(std::ostream& o, const char* k, float v)  { o << k << "=" << v << "\n"; }
void W(std::ostream& o, const char* k, double v) { o << k << "=" << v << "\n"; }
void W(std::ostream& o, const char* k, const std::string& v) { o << k << "=" << v << "\n"; }

struct KV {
    std::map<std::string, std::string> m;
    bool getb(const char* k, bool d) const { auto i = m.find(k); return i == m.end() ? d : i->second != "0"; }
    int  geti(const char* k, int d) const { auto i = m.find(k); return i == m.end() ? d : atoi(i->second.c_str()); }
    // ("nan" and "inf" parse as numbers; neither is a usable setting)
    float getf(const char* k, float d) const { const float v = (float)getd(k, d); return std::isfinite(v) ? v : d; }
    double getd(const char* k, double d) const {
        auto i = m.find(k);
        const double v = i == m.end() ? d : atof(i->second.c_str());
        return std::isfinite(v) ? v : d;
    }
    std::string gets(const char* k, const std::string& d) const { auto i = m.find(k); return i == m.end() ? d : i->second; }
    bool has(const char* k) const { return m.find(k) != m.end(); }
};
}

void Settings::Save() const {
    std::ofstream o;
    const std::wstring local = ExeDirIni();
    if (!local.empty()) o.open(local);
    if (!o.is_open()) o.open(AppDataIni(true));
    if (!o.is_open()) return;
    W(o, "showFps", showFps);
    W(o, "fpsLimit", fpsLimit);
    W(o, "uiFollowSdrWhite", uiFollowSdrWhite);
    W(o, "showTooltips", showTooltips);
    W(o, "controlsFadeOpacity", controlsFadeOpacity);
    W(o, "debugShowTestPattern", debugShowTestPattern);
    W(o, "useTestPattern", useTestPattern);
    W(o, "checkForUpdates", checkForUpdates);
    W(o, "skipUpdateVersion", skipUpdateVersion);
    W(o, "outputConnector", outputConnector);
    W(o, "outputName", outputName);
    W(o, "regionMode", regionMode);
    for (int i = 0; i < 4; ++i) { char k[32]; snprintf(k, 32, "dragRect%d", i); W(o, k, dragRect[i]); }
    W(o, "layout", (int)layout);
    W(o, "layoutStacked", layoutStacked);
    for (int i = 0; i < 4; ++i) { char k[32]; snprintf(k, 32, "panelScope%d", i); W(o, k, (int)panelScope[i]); }
    W(o, "qualityDownsample", qualityDownsample);
    W(o, "bilinearDownsample", bilinearDownsample);
    W(o, "renderSupersample", renderSupersample);
    W(o, "sourceBlur", sourceBlur);
    W(o, "blurExtents", blurExtents);
    W(o, "gratR", graticuleColor.x); W(o, "gratG", graticuleColor.y); W(o, "gratB", graticuleColor.z);
    W(o, "graticuleOpacity", graticuleOpacity);
    W(o, "showHoverProbe", showHoverProbe);
    W(o, "hoverCircleRadius", hoverCircleRadius);
    W(o, "showHoverReadout", showHoverReadout);
    W(o, "readoutSource", readoutSource);
    W(o, "readoutBg", readoutBg);
    W(o, "showSdr8bit", showSdr8bit);
    W(o, "showAvgLuminance", showAvgLuminance);
    W(o, "showCursorNits", showCursorNits);
    W(o, "rgbPrimaries", rgbPrimaries);
    W(o, "waveMode", waveMode);
    for (int i = 0; i < 3; ++i) { char k[32]; snprintf(k, 32, "chan%d", i); W(o, k, channelEnabled[i]); }
    W(o, "waveColorize", waveColorize);
    W(o, "waveLumaColors", waveLumaColors);
    W(o, "waveHeatmapStart", waveHeatmapStart);
    W(o, "waveExtents", waveExtents);
    W(o, "waveExtentsStyle", waveExtentsStyle);
    W(o, "waveExtentsSupersample", waveExtentsSupersample);
    W(o, "waveExtentsOpacity", waveExtentsOpacity);
    W(o, "gain", gain);
    W(o, "sdrWhiteZoom", sdrWhiteZoom);
    W(o, "lowPass", lowPass);
    W(o, "lowPassStrength", lowPassStrength);
    W(o, "lowPassExtents", lowPassExtents);
    W(o, "refCount", (int)refLines.size());
    for (size_t i = 0; i < refLines.size(); ++i) {
        char k[32];
        snprintf(k, 32, "refNits%zu", i);    W(o, k, refLines[i].nits);
        snprintf(k, 32, "refEnabled%zu", i); W(o, k, refLines[i].enabled);
    }
    W(o, "refLineThickness", refLineThickness);
    W(o, "refLineOpacity", refLineOpacity);
    W(o, "histoMode", histoMode);
    W(o, "histoGain", histoGain);
    for (int i = 0; i < 3; ++i) { char k[32]; snprintf(k, 32, "histoChan%d", i); W(o, k, histoChannelEnabled[i]); }
    W(o, "histoSdrWhiteZoom", histoSdrWhiteZoom);
    W(o, "histoColorize", histoColorize);
    W(o, "vectorGain", vectorGain);
    W(o, "vectorShowSkin", vectorShowSkin);
    W(o, "vectorScale", vectorScale);
    W(o, "vectorSkinAngleDeg", vectorSkinAngleDeg);
    W(o, "vectorColorize", vectorColorize);
    W(o, "vectorExtents", vectorExtents);
    W(o, "vectorExtentsOpacity", vectorExtentsOpacity);
    W(o, "vectorPQ", vectorPQ);
    W(o, "vectorSdrMarkers", vectorSdrMarkers);
    W(o, "cieDiagram", cieDiagram);
    W(o, "cieGain", cieGain);
    W(o, "cieShowRec2020", cieShowRec2020);
    W(o, "cieShowP3", cieShowP3);
    W(o, "cieShowRec709", cieShowRec709);
    W(o, "chromaDotRadius", chromaDotRadius);
    W(o, "cieColorize", cieColorize);
    W(o, "cieExtents", cieExtents);
    W(o, "cieExtentsOpacity", cieExtentsOpacity);
    for (int i = 0; i < 4; ++i) {
        char k[32];
        snprintf(k, 32, "zoom%d", i); W(o, k, zoom[i]);
        snprintf(k, 32, "panX%d", i); W(o, k, panX[i]);
        snprintf(k, 32, "panY%d", i); W(o, k, panY[i]);
    }
    W(o, "wndL", wndL); W(o, "wndT", wndT); W(o, "wndR", wndR); W(o, "wndB", wndB);
    W(o, "wndShow", wndShow);
}

void Settings::Load() {
    // Read the file Save writes. A local file that can be read but not
    // written (the folder was moved under Program Files, or the file is
    // read-only) makes Save fall back to AppData, so the copy there is the
    // newer one; the local file then only serves until that copy exists.
    std::ifstream in;
    const std::wstring local = ExeDirIni(), appData = AppDataIni(false);
    const bool haveLocal = !local.empty() && FileExists(local);
    const bool preferLocal = haveLocal && (FileWritable(local) || !FileExists(appData));
    if (preferLocal) in.open(local);
    if (!in.is_open()) in.open(appData);
    if (!in.is_open() && haveLocal && !preferLocal) in.open(local);
    if (!in) return;
    KV kv;
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv.m[line.substr(0, eq)] = line.substr(eq + 1);
    }

    showFps = kv.getb("showFps", showFps);
    fpsLimit = kv.geti("fpsLimit", fpsLimit);
    uiFollowSdrWhite = kv.getb("uiFollowSdrWhite", uiFollowSdrWhite);
    showTooltips = kv.getb("showTooltips", showTooltips);
    // Feeds the global ImGui alpha every frame, and a NaN would latch in the
    // fade filter — so reject NaN/out-of-range instead of trusting the file.
    float fade = kv.getf("controlsFadeOpacity", controlsFadeOpacity);
    if (fade >= 0.0f && fade <= 1.0f) controlsFadeOpacity = fade;
    debugShowTestPattern = kv.getb("debugShowTestPattern", debugShowTestPattern);
    useTestPattern = kv.getb("useTestPattern", useTestPattern);
    checkForUpdates = kv.getb("checkForUpdates", checkForUpdates);
    skipUpdateVersion = kv.gets("skipUpdateVersion", skipUpdateVersion);
    // (a file saved with other line endings leaves a CR on the value)
    auto trimmed = [](std::string v) { while (!v.empty() && (unsigned char)v.back() <= ' ') v.pop_back(); return v; };
    outputConnector = trimmed(kv.gets("outputConnector", outputConnector));
    outputName = trimmed(kv.gets("outputName", outputName));
    // The display used to be saved as its position in DXGI's output list,
    // which a display change can reorder. A file from then has neither.
    if (!kv.has("outputConnector") && !kv.has("outputName"))
        legacyOutputIndex = kv.geti("outputIndex", legacyOutputIndex);
    regionMode = kv.geti("regionMode", regionMode);
    for (int i = 0; i < 4; ++i) { char k[32]; snprintf(k, 32, "dragRect%d", i); dragRect[i] = kv.geti(k, dragRect[i]); }
    const int panels = kv.geti("layout", (int)layout);
    if (panels == 1 || panels == 2 || panels == 4) layout = (LayoutMode)panels;
    layoutStacked = kv.getb("layoutStacked", layoutStacked);
    for (int i = 0; i < 4; ++i) { char k[32]; snprintf(k, 32, "panelScope%d", i); panelScope[i] = (ScopeType)kv.geti(k, (int)panelScope[i]); }
    // Continuous quality replaced the old Low..PerPixel enum; migrate roughly.
    if (kv.has("qualityDownsample")) qualityDownsample = kv.getf("qualityDownsample", qualityDownsample);
    else if (kv.has("quality")) {
        static const float map[5] = { 4.0f, 2.5f, 2.0f, 1.0f, 1.0f };
        qualityDownsample = map[std::clamp(kv.geti("quality", 4), 0, 4)];
    }
    bilinearDownsample = kv.getb("bilinearDownsample", bilinearDownsample);
    renderSupersample = kv.geti("renderSupersample", renderSupersample);
    sourceBlur = kv.getf("sourceBlur", sourceBlur);
    blurExtents = kv.getb("blurExtents", blurExtents);
    graticuleColor.x = kv.getf("gratR", graticuleColor.x);
    graticuleColor.y = kv.getf("gratG", graticuleColor.y);
    graticuleColor.z = kv.getf("gratB", graticuleColor.z);
    graticuleOpacity = kv.getf("graticuleOpacity", graticuleOpacity);
    showHoverProbe = kv.getb("showHoverProbe", showHoverProbe);
    hoverCircleRadius = kv.getf("hoverCircleRadius", hoverCircleRadius);
    showHoverReadout = kv.getb("showHoverReadout", showHoverReadout);
    readoutSource = kv.geti("readoutSource", readoutSource) == 1 ? 1 : 0;
    readoutBg = kv.getb("readoutBg", readoutBg);
    showSdr8bit = kv.getb("showSdr8bit", showSdr8bit);
    showAvgLuminance = kv.getb("showAvgLuminance", showAvgLuminance);
    showCursorNits = kv.getb("showCursorNits", showCursorNits);
    // (a value from outside the list is not a choice: keep the default)
    const int prim = kv.geti("rgbPrimaries", rgbPrimaries);
    if (prim >= 0 && prim < primaries::kChoices) rgbPrimaries = prim;
    // (the shader treats every nonzero mode as RGB and writes three channels)
    waveMode = kv.geti("waveMode", waveMode) == 0 ? 0 : 1;
    for (int i = 0; i < 3; ++i) { char k[32]; snprintf(k, 32, "chan%d", i); channelEnabled[i] = kv.getb(k, channelEnabled[i]); }
    // Extents/colorize used to be shared across scopes; use the old keys as the
    // fallback so a pre-split settings file keeps its look.
    const bool  oldColorize = kv.getb("colorize", true);
    const bool  oldExtents  = kv.getb("extents", true);
    const float oldExtOp    = kv.getf("extentsOpacity", 1.0f);
    waveColorize = kv.getb("waveColorize", oldColorize);
    waveLumaColors = kv.geti("waveLumaColors", waveLumaColors) == 1 ? 1 : 0;
    waveHeatmapStart = std::clamp(kv.getf("waveHeatmapStart", waveHeatmapStart), 0.0f, 10000.0f);
    waveExtents = kv.getb("waveExtents", oldExtents);
    waveExtentsStyle = kv.geti("waveExtentsStyle", kv.geti("extentsStyle", waveExtentsStyle));
    waveExtentsSupersample = kv.getb("waveExtentsSupersample", kv.getb("extentsSupersample", waveExtentsSupersample));
    waveExtentsOpacity = kv.getf("waveExtentsOpacity", oldExtOp);
    gain = kv.getf("gain", gain);
    sdrWhiteZoom = kv.getb("sdrWhiteZoom", sdrWhiteZoom);
    lowPass = kv.getb("lowPass", lowPass);
    // The strength used to be a 0..1 amount of which only six values differed
    // (and the lowest twelfth filtered nothing): take the step it stood for.
    if (kv.has("lowPassStrength")) lowPassStrength = std::clamp(kv.geti("lowPassStrength", lowPassStrength), 1, 6);
    // (clamped before rounding: a damaged value must not overflow lround)
    else if (kv.has("lowPassAmount"))
        lowPassStrength = std::clamp((int)std::lround(std::clamp(kv.getf("lowPassAmount", 0.25f), 0.0f, 1.0f) * 6.0f), 1, 6);
    // A file from before the switch existed smoothed the extents with the trace:
    // keep that, so an existing setup looks the same after an update.
    lowPassExtents = kv.getb("lowPassExtents", kv.has("lowPass") ? true : lowPassExtents);
    int rc = kv.geti("refCount", -1);
    // (every saved line has at least one key of its own, so a count beyond the
    // number of keys is a damaged file, not millions of lines to create)
    if (rc >= 0 && (size_t)rc <= kv.m.size()) {
        refLines.clear();
        for (int i = 0; i < rc; ++i) {
            char k[32]; RefLine r;
            snprintf(k, 32, "refNits%d", i);    r.nits = kv.getd(k, 100.0);
            snprintf(k, 32, "refEnabled%d", i); r.enabled = kv.getb(k, true);
            refLines.push_back(r);
        }
    }
    refLineThickness = kv.getf("refLineThickness", refLineThickness);
    refLineOpacity = kv.getf("refLineOpacity", refLineOpacity);
    histoMode = kv.geti("histoMode", histoMode);
    histoGain = kv.getf("histoGain", histoGain);
    for (int i = 0; i < 3; ++i) { char k[32]; snprintf(k, 32, "histoChan%d", i); histoChannelEnabled[i] = kv.getb(k, histoChannelEnabled[i]); }
    histoSdrWhiteZoom = kv.getb("histoSdrWhiteZoom", histoSdrWhiteZoom);
    histoColorize = kv.getb("histoColorize", oldColorize);
    vectorGain = kv.getf("vectorGain", vectorGain);
    vectorShowSkin = kv.getb("vectorShowSkin", vectorShowSkin);
    vectorScale = kv.getf("vectorScale", vectorScale);
    vectorSkinAngleDeg = kv.getf("vectorSkinAngleDeg", vectorSkinAngleDeg);
    vectorColorize = kv.getb("vectorColorize", oldColorize);
    vectorExtents = kv.getb("vectorExtents", oldExtents);
    vectorExtentsOpacity = kv.getf("vectorExtentsOpacity", oldExtOp);
    vectorPQ = kv.getb("vectorPQ", vectorPQ);
    vectorSdrMarkers = kv.getb("vectorSdrMarkers", vectorSdrMarkers);
    cieDiagram = kv.geti("cieDiagram", cieDiagram);
    cieGain = kv.getf("cieGain", cieGain);
    cieShowRec2020 = kv.getb("cieShowRec2020", cieShowRec2020);
    cieShowP3 = kv.getb("cieShowP3", cieShowP3);
    cieShowRec709 = kv.getb("cieShowRec709", cieShowRec709);
    chromaDotRadius = std::clamp(kv.geti("chromaDotRadius", chromaDotRadius), 0, 6);
    cieColorize = kv.getb("cieColorize", oldColorize);
    cieExtents = kv.getb("cieExtents", oldExtents);
    cieExtentsOpacity = kv.getf("cieExtentsOpacity", oldExtOp);
    for (int i = 0; i < 4; ++i) {
        char k[32];
        snprintf(k, 32, "zoom%d", i); zoom[i] = kv.getf(k, zoom[i]);
        snprintf(k, 32, "panX%d", i); panX[i] = kv.getf(k, panX[i]);
        snprintf(k, 32, "panY%d", i); panY[i] = kv.getf(k, panY[i]);
    }
    wndL = kv.geti("wndL", wndL); wndT = kv.geti("wndT", wndT);
    wndR = kv.geti("wndR", wndR); wndB = kv.geti("wndB", wndB);
    wndShow = kv.geti("wndShow", wndShow);
}
