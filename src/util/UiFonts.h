// Font atlas for a UI scale (window DPI / 96), shared by the main window and
// the region picker's own ImGui context so both look the same. The UI face is
// Segoe UI (ships with every supported Windows). Its regular weight has tabular
// figures, so live numbers in it don't jitter; the semibold's are proportional
// (the hover readout spaces those digits itself). One atlas entry per UiFont
// role (UiTheme.h), in that order. Never call mid-frame; the caller invalidates the renderer's
// device objects (or hasn't created them yet) so the atlas re-uploads on the
// next frame.
#pragma once

#include "util/Common.h"
#include "util/UiTheme.h"
#include "imgui.h"

inline void BuildUiFonts(ImGuiIO& io, float s) {
    io.Fonts->Clear();
    io.FontGlobalScale = 1.0f;

    char winDir[MAX_PATH];
    const UINT n = GetWindowsDirectoryA(winDir, MAX_PATH);
    // Latin-1 plus general punctuation (dashes, ellipsis, bullet).
    static const ImWchar kRanges[] = { 0x0020, 0x00FF, 0x2010, 0x2027, 0 };
    auto add = [&](const char* file, float px) -> ImFont* {
        if (n == 0 || n >= MAX_PATH - 32) return nullptr;
        char path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\Fonts\\%s", winDir, file);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return nullptr;
        return io.Fonts->AddFontFromFileTTF(path, (float)(int)(px * s + 0.5f), nullptr, kRanges);
    };
    // A role whose weight is missing falls back to the regular face so the
    // atlas order always matches the UiFont enum.
    auto addRole = [&](const char* file, float px) { if (!add(file, px)) add("segoeui.ttf", px); };

    if (add("segoeui.ttf", 17.0f)) {         // Body
        addRole("seguisb.ttf", 17.0f);       // Bold
        addRole("segoeui.ttf", 15.0f);       // Small
        addRole("seguisb.ttf", 15.0f);       // SmallBold
        addRole("seguisb.ttf", 21.0f);       // Large
        // The readout's smaller cuts, for panels too narrow for the sizes above.
        addRole("segoeui.ttf", 13.0f);       // Tiny
        addRole("seguisb.ttf", 13.0f);       // TinyBold
        addRole("segoeui.ttf", 11.0f);       // Micro
        return;
    }

    // No Segoe UI (not a stock Windows install): Consolas above 1x, else the
    // built-in bitmap font. Either way a single font serves every role.
    if (s > 1.001f && add("consola.ttf", 13.0f)) return;
    // Draw-list text uses the role's FontSize directly. Bake the scale into
    // the fallback too, so it agrees with text drawn by regular widgets.
    ImFontConfig cfg;
    cfg.SizePixels = floorf(13.0f * s + 0.5f);
    cfg.OversampleH = cfg.OversampleV = 1;
    cfg.PixelSnapH = true;
    io.Fonts->AddFontDefault(&cfg);
}
