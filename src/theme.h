#pragma once
#include "model.h"
#include <objidl.h>
#include <gdiplus.h>

namespace sr {
namespace theme {

// 固定浅色调色板；C() 按 r,g,b,a 收参（Gdiplus::Color 是 a,r,g,b），颜色都从这走。
inline Gdiplus::Color C(BYTE r, BYTE g, BYTE b, BYTE a = 255) {
    return Gdiplus::Color(a, r, g, b);
}
inline Gdiplus::Color Bg() { return C(243, 245, 249); }
inline Gdiplus::Color Card() { return C(255, 255, 255); }
inline Gdiplus::Color Border() { return C(226, 231, 240); }
inline Gdiplus::Color BorderStrong() { return C(203, 213, 225); }
inline Gdiplus::Color Text() { return C(23, 32, 51); }
inline Gdiplus::Color Muted() { return C(102, 112, 133); }
inline Gdiplus::Color Subtle() { return C(152, 162, 179); }
inline Gdiplus::Color Accent() { return C(37, 99, 235); }
inline Gdiplus::Color AccentDark() { return C(29, 78, 216); }
inline Gdiplus::Color AccentSoft() { return C(234, 241, 255); }
inline Gdiplus::Color Danger() { return C(220, 38, 38); }
inline Gdiplus::Color Success() { return C(22, 163, 74); }
inline Gdiplus::Color TreemapBg() { return C(232, 238, 246); }
inline Gdiplus::Color TooltipBg() { return C(15, 23, 42); }
inline Gdiplus::Color HoverBg() { return C(241, 245, 251); }

inline Gdiplus::Color FromU32(uint32_t rgb, BYTE a = 255) {
    return C((BYTE)((rgb >> 16) & 0xFF), (BYTE)((rgb >> 8) & 0xFF), (BYTE)(rgb & 0xFF), a);
}

inline uint32_t ToU32(const Gdiplus::Color& c) {
    return ((uint32_t)c.GetR() << 16) | ((uint32_t)c.GetG() << 8) | (uint32_t)c.GetB();
}

inline Gdiplus::Color Mix(const Gdiplus::Color& a, const Gdiplus::Color& b, float t) {
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    auto mix = [t](BYTE x, BYTE y) -> BYTE { return (BYTE)(x + (y - x) * t + 0.5f); };
    return C(mix(a.GetR(), b.GetR()), mix(a.GetG(), b.GetG()), mix(a.GetB(), b.GetB()), mix(a.GetA(), b.GetA()));
}

inline Gdiplus::Color Lighten(const Gdiplus::Color& c, float amount) {
    return Mix(c, C(255, 255, 255, c.GetA()), amount);
}
inline Gdiplus::Color Darken(const Gdiplus::Color& c, float amount) {
    return Mix(c, C(0, 0, 0, c.GetA()), amount);
}

// 块和图例的分类色；目录统一取 CAT_FOLDER，聚合项固定用 CAT_OTHER。
inline Gdiplus::Color CategoryColor(FileCategory cat) {
    switch (cat) {
        case CAT_VIDEO: return FromU32(0xD64F7A);
        case CAT_IMAGE: return FromU32(0xE5903A);
        case CAT_DOCUMENT: return FromU32(0x3B82F6);
        case CAT_ARCHIVE: return FromU32(0x8B5CF6);
        case CAT_PROGRAM: return FromU32(0x0EA5A4);
        case CAT_SYSTEM: return FromU32(0x64748B);
        case CAT_FOLDER: return FromU32(0x4B617A);
        case CAT_OTHER:
        default: return FromU32(0xB08968);
    }
}

} // namespace theme
} // namespace sr
