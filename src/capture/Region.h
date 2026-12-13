// The sub-rect of the captured output to scope. Given to the compute pass as a
// constant buffer; cropping happens in-shader so changing region never touches
// the capture path.
#pragma once

#include "util/Common.h"
#include <dwmapi.h>
#include <algorithm>

enum class RegionMode { FullOutput, Window, DragRect };

struct Region {
    RegionMode mode = RegionMode::FullOutput;
    // Rect in DESKTOP coordinates (matches GetWindowRect / drag selection).
    RECT desktopRect = {};
    HWND targetWindow = nullptr; // for Window mode, re-queried each frame

    // Resolve to pixel coordinates within the capture texture given the output's
    // desktop origin. Clamps to the texture bounds. Returns false if empty.
    bool ResolveToTexel(const RECT& outputDesktopRect, UINT texW, UINT texH,
                        int& outX, int& outY, int& outW, int& outH) const {
        RECT r = desktopRect;
        if (mode == RegionMode::Window) {
            // A hidden window can retain its bounds. On another virtual
            // desktop it can even have WS_VISIBLE while the shell cloaks it.
            DWORD cloaked = 0;
            if (!targetWindow || !IsWindowVisible(targetWindow) || IsIconic(targetWindow) ||
                (SUCCEEDED(DwmGetWindowAttribute(targetWindow, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)) {
                outX = outY = outW = outH = 0;
                return false;
            }
            // The visible frame. GetWindowRect also covers the invisible
            // resize borders of a Windows 10/11 window, several pixels of
            // whatever lies behind it on the left, right and bottom.
            if (FAILED(DwmGetWindowAttribute(targetWindow, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) &&
                !GetWindowRect(targetWindow, &r))
                r = {};
        }
        if (mode == RegionMode::FullOutput) {
            outX = 0; outY = 0; outW = (int)texW; outH = (int)texH;
            return texW > 0 && texH > 0;
        }
        // Translate the desktop-space rect into capture-texture space and
        // intersect it with the texture (64-bit: a typed rect can be anything).
        const long long x0 = std::max(0LL, (long long)r.left - outputDesktopRect.left);
        const long long y0 = std::max(0LL, (long long)r.top  - outputDesktopRect.top);
        const long long x1 = std::min((long long)texW, (long long)r.right  - outputDesktopRect.left);
        const long long y1 = std::min((long long)texH, (long long)r.bottom - outputDesktopRect.top);
        if (x1 <= x0 || y1 <= y0) { outX = outY = outW = outH = 0; return false; }
        outX = (int)x0; outY = (int)y0; outW = (int)(x1 - x0); outH = (int)(y1 - y0);
        return true;
    }
};
