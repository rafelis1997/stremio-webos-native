#pragma once

#include <borealis.hpp>
#include <nanovg.h>

#include <cmath>
#include <string>
#include <unordered_map>

namespace stremio {

// EXACT Stremio Theater (https://tv.strem.io LG webOS app.css) Color Palette (Dynamic Themeable!)
namespace colors {
inline NVGcolor kBgDeep        = nvgRGB(0x16, 0x15, 0x23); // hsl(243, 24.4%, 11%) EXACT theater bg
inline NVGcolor kBgSecondary   = nvgRGB(0x1D, 0x1B, 0x2E); // subtle deeper shade
inline NVGcolor kBgCanvas      = nvgRGB(0x16, 0x15, 0x23); // hsl(243, 24.4%, 11%)
inline NVGcolor kBgRail        = nvgRGB(0x16, 0x15, 0x23); // hsl(243, 24.4%, 11%)
inline NVGcolor kBgRailCol     = nvgRGB(0x1C, 0x1B, 0x2B); // collapsed sidebar
inline NVGcolor kBgRailExp     = nvgRGB(0x13, 0x12, 0x1F); // expanded sidebar
inline NVGcolor kBgRailStrip   = nvgRGBA(0xCC, 0xCC, 0xCC, 0x1A); // hsla(0,0%,80%,0.1) collapsed nav overlay
inline NVGcolor kBgSurface     = nvgRGB(0x20, 0x1F, 0x33); // hsl(243, 24.4%, 16%) button/card bg
inline NVGcolor kBgSurfaceHi   = nvgRGB(0x34, 0x32, 0x52); // hsl(243, 24.4%, 26%) button[focused] bg
inline const NVGcolor kBgGlass       = nvgRGBA(0xBF, 0xBF, 0xBF, 0x1A); // hsla(0,0%,75%,0.1) stream desc panel
inline const NVGcolor kBgChip        = nvgRGBA(0xFF, 0xFF, 0xFF, 0x1A); // hsla(0,0%,100%,0.1) clear[focused]
inline const NVGcolor kAccent        = nvgRGB(0x7B, 0x5B, 0xF5); // Stremio brand violet
inline const NVGcolor kAccentBright  = nvgRGB(0x9E, 0x82, 0xFF);
inline const NVGcolor kAccentSoft    = nvgRGBA(0xFF, 0xFF, 0xFF, 0x18);
inline const NVGcolor kBlueMuted     = nvgRGBA(0x79, 0x8A, 0xC2, 0xE6); // hsla(226.6, 37.2%, 61.9%, 0.9) button label
inline const NVGcolor kWhite         = nvgRGB(0xFF, 0xFF, 0xFF);
inline const NVGcolor kWhite90       = nvgRGBA(0xFF, 0xFF, 0xFF, 0xE6); // hsla(0,0%,100%,0.9)
inline const NVGcolor kBlack         = nvgRGB(0x0C, 0x0B, 0x11);
inline const NVGcolor kTextPrimary   = nvgRGBA(0xFF, 0xFF, 0xFF, 0xE6); // hsla(0,0%,100%,0.9)
inline const NVGcolor kTextSecondary = nvgRGBA(0xFF, 0xFF, 0xFF, 0x99); // hsla(0,0%,100%,0.6) description
inline const NVGcolor kTextRowTitle  = nvgRGBA(0xE6, 0xE6, 0xE6, 0x80); // hsla(0,0%,90%,0.5) meta-row title
inline const NVGcolor kTextMuted     = nvgRGBA(0xD9, 0xD9, 0xD9, 0x80); // hsla(0,0%,85%,0.5) nav icon/label
inline const NVGcolor kImdbYellow    = nvgRGB(0xF5, 0xC5, 0x18);
inline const NVGcolor kGreen         = nvgRGB(0x22, 0xB3, 0x65); // hsl(147.7, 68%, 41.7%) stream play[focused]
inline const NVGcolor kDivider       = nvgRGBA(0xFF, 0xFF, 0xFF, 0x14);
} // namespace colors

enum class NavIcon {
    SEARCH,
    HOME,
    MOVIES,
    SERIES,
    DISCOVER,
    LIBRARY,
    ADDONS,
    SETTINGS,
};

inline void drawNavIcon(NVGcontext* vg, NavIcon icon, float cx, float cy, float size, NVGcolor color) {
    nvgSave(vg);
    nvgStrokeColor(vg, color);
    nvgFillColor(vg, color);
    nvgStrokeWidth(vg, 2.2f);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);
    float r = size * 0.44f;

    switch (icon) {
        case NavIcon::SEARCH: {
            float cr = r * 0.62f;
            nvgBeginPath(vg);
            nvgCircle(vg, cx - r * 0.18f, cy - r * 0.18f, cr);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx + r * 0.26f, cy + r * 0.26f);
            nvgLineTo(vg, cx + r * 0.90f, cy + r * 0.90f);
            nvgStroke(vg);
            break;
        }
        case NavIcon::HOME: {
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - r, cy - r * 0.05f);
            nvgLineTo(vg, cx, cy - r * 0.92f);
            nvgLineTo(vg, cx + r, cy - r * 0.05f);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - r * 0.70f, cy - r * 0.08f);
            nvgLineTo(vg, cx - r * 0.70f, cy + r * 0.85f);
            nvgLineTo(vg, cx + r * 0.70f, cy + r * 0.85f);
            nvgLineTo(vg, cx + r * 0.70f, cy - r * 0.08f);
            nvgStroke(vg);
            break;
        }
        case NavIcon::MOVIES: {
            // Crisp film clapperboard icon matching official Stremio icon weight
            float fw = r * 1.88f;
            float fh = r * 1.56f;
            float fx = cx - fw * 0.5f;
            float fy = cy - fh * 0.5f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, fx, fy, fw, fh, 3.0f);
            nvgStroke(vg);
            // Top clapper bar + diagonal slats
            float barY = fy + fh * 0.30f;
            nvgBeginPath(vg);
            nvgMoveTo(vg, fx, barY);
            nvgLineTo(vg, fx + fw, barY);
            nvgMoveTo(vg, fx + fw * 0.28f, fy);
            nvgLineTo(vg, fx + fw * 0.16f, barY);
            nvgMoveTo(vg, fx + fw * 0.56f, fy);
            nvgLineTo(vg, fx + fw * 0.44f, barY);
            nvgMoveTo(vg, fx + fw * 0.84f, fy);
            nvgLineTo(vg, fx + fw * 0.72f, barY);
            nvgStroke(vg);
            break;
        }
        case NavIcon::SERIES: {
            // Crisp TV screen icon matching official Stremio icon weight
            float tw = r * 1.92f;
            float th = r * 1.32f;
            float tx = cx - tw * 0.5f;
            float ty = cy - th * 0.38f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, tx, ty, tw, th, 3.2f);
            nvgStroke(vg);
            // Subtle top antenna V + bottom stand
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - r * 0.38f, ty - r * 0.42f);
            nvgLineTo(vg, cx, ty);
            nvgLineTo(vg, cx + r * 0.38f, ty - r * 0.42f);
            nvgMoveTo(vg, cx - r * 0.45f, ty + th + r * 0.22f);
            nvgLineTo(vg, cx + r * 0.45f, ty + th + r * 0.22f);
            nvgStroke(vg);
            break;
        }
        case NavIcon::DISCOVER: {
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, r * 0.90f);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx + r * 0.44f, cy - r * 0.44f);
            nvgLineTo(vg, cx + r * 0.11f, cy + r * 0.11f);
            nvgLineTo(vg, cx - r * 0.44f, cy + r * 0.44f);
            nvgLineTo(vg, cx - r * 0.11f, cy - r * 0.11f);
            nvgClosePath(vg);
            nvgFill(vg);
            break;
        }
        case NavIcon::LIBRARY: {
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - r * 0.60f, cy - r * 0.86f);
            nvgLineTo(vg, cx + r * 0.60f, cy - r * 0.86f);
            nvgLineTo(vg, cx + r * 0.60f, cy + r * 0.86f);
            nvgLineTo(vg, cx, cy + r * 0.38f);
            nvgLineTo(vg, cx - r * 0.60f, cy + r * 0.86f);
            nvgClosePath(vg);
            nvgStroke(vg);
            break;
        }
        case NavIcon::ADDONS: {
            float b = r * 0.74f;
            float g = r * 0.16f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx - b - g, cy - b - g, b, b, 2.5f);
            nvgRoundedRect(vg, cx + g,     cy - b - g, b, b, 2.5f);
            nvgRoundedRect(vg, cx - b - g, cy + g,     b, b, 2.5f);
            nvgRoundedRect(vg, cx + g,     cy + g,     b, b, 2.5f);
            nvgStroke(vg);
            break;
        }
        case NavIcon::SETTINGS: {
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, r * 0.34f);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, r * 0.70f);
            nvgStroke(vg);
            for (int i = 0; i < 6; ++i) {
                float a = static_cast<float>(i) * (NVG_PI / 3.0f);
                nvgBeginPath(vg);
                nvgMoveTo(vg, cx + std::cos(a) * r * 0.70f, cy + std::sin(a) * r * 0.70f);
                nvgLineTo(vg, cx + std::cos(a) * r * 0.96f, cy + std::sin(a) * r * 0.96f);
                nvgStroke(vg);
            }
            break;
        }
    }
    nvgRestore(vg);
}

inline int getOfficialIconTexture(NVGcontext* vg, const std::string& filename) {
    static std::unordered_map<std::string, int> cache;
    auto it = cache.find(filename);
    if (it != cache.end()) return it->second;
    std::string path = "./resources/icons/" + filename;
    int tex = nvgCreateImage(vg, path.c_str(), NVG_IMAGE_GENERATE_MIPMAPS);
    cache[filename] = tex;
    return tex;
}

inline void drawOfficialStremioIcon(NVGcontext* vg, NavIcon icon, bool filled,
                                    float cx, float cy, float size, float alpha) {
    const char* name = nullptr;
    switch (icon) {
        case NavIcon::SEARCH:   name = filled ? "search.png"   : "search-outline.png";   break;
        case NavIcon::HOME:     name = filled ? "home.png"     : "home-outline.png";     break;
        case NavIcon::MOVIES:
        case NavIcon::SERIES:   name = nullptr; break;
        case NavIcon::DISCOVER: name = filled ? "discover.png" : "discover-outline.png"; break;
        case NavIcon::LIBRARY:  name = filled ? "library.png"  : "library-outline.png";  break;
        case NavIcon::ADDONS:   name = filled ? "addons.png"   : "addons-outline.png";   break;
        case NavIcon::SETTINGS: name = filled ? "settings.png" : "settings-outline.png"; break;
    }
    int tex = name ? getOfficialIconTexture(vg, name) : 0;
    if (tex > 0) {
        nvgSave(vg);
        float x = cx - size * 0.5f;
        float y = cy - size * 0.5f;
        NVGpaint p = nvgImagePattern(vg, x, y, size, size, 0.0f, tex, alpha);
        nvgBeginPath(vg);
        nvgRect(vg, x, y, size, size);
        nvgFillPaint(vg, p);
        nvgFill(vg);
        nvgRestore(vg);
        return;
    }
    NVGcolor col = nvgRGBA(255, 255, 255, static_cast<unsigned char>(255 * alpha));
    drawNavIcon(vg, icon, cx, cy, size, col);
    if (filled && (icon == NavIcon::MOVIES || icon == NavIcon::SERIES)) {
        // Subtle solid center accent when active/focused so Movies & Series match filled official PNGs
        nvgSave(vg);
        nvgFillColor(vg, col);
        float pr = size * 0.16f;
        float py = (icon == NavIcon::MOVIES) ? (cy + size * 0.09f) : (cy + size * 0.05f);
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - pr * 0.65f, py - pr * 0.90f);
        nvgLineTo(vg, cx + pr * 1.05f, py);
        nvgLineTo(vg, cx - pr * 0.65f, py + pr * 0.90f);
        nvgClosePath(vg);
        nvgFill(vg);
        nvgRestore(vg);
    }
}

inline void drawStremioLogoMark(NVGcontext* vg, float cx, float cy, float size) {
    nvgSave(vg);
    float r = size * 0.5f;
    nvgTranslate(vg, cx, cy);
    nvgRotate(vg, NVG_PI * 0.25f);
    nvgBeginPath(vg);
    nvgRoundedRect(vg, -r * 0.74f, -r * 0.74f, r * 1.48f, r * 1.48f, r * 0.22f);
    NVGpaint grad = nvgLinearGradient(vg, -r, -r, r, r,
                                      nvgRGB(0x52, 0x36, 0xC8), nvgRGB(0x8E, 0x62, 0xFF));
    nvgFillPaint(vg, grad);
    nvgFill(vg);
    nvgRotate(vg, -NVG_PI * 0.25f);

    nvgBeginPath(vg);
    nvgMoveTo(vg, -r * 0.22f, -r * 0.34f);
    nvgLineTo(vg,  r * 0.40f,  0.0f);
    nvgLineTo(vg, -r * 0.22f,  r * 0.34f);
    nvgClosePath(vg);
    nvgFillColor(vg, colors::kWhite);
    nvgFill(vg);
    nvgRestore(vg);
}

inline float drawImdbBadge(NVGcontext* vg, float x, float y, const std::string& rating) {
    if (rating.empty()) return 0.0f;
    nvgSave(vg);
    float pillW = 38.0f;
    float pillH = 19.0f;
    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, pillW, pillH, 4.0f);
    nvgFillColor(vg, colors::kImdbYellow);
    nvgFill(vg);

    nvgFontFaceId(vg, brls::Application::getDefaultFont());
    nvgFontSize(vg, 11.5f);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, colors::kBlack);
    nvgText(vg, x + pillW * 0.5f, y + pillH * 0.54f, "IMDb", nullptr);

    nvgFontSize(vg, 14.5f);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, colors::kWhite90);
    nvgText(vg, x + pillW + 7.0f, y + pillH * 0.54f, rating.c_str(), nullptr);
    nvgRestore(vg);
    return pillW + 48.0f;
}

inline void applyStremioTheme(const std::string& themeName = "default") {
    if (themeName == "oled_black") {
        colors::kBgDeep      = nvgRGB(0x00, 0x00, 0x00);
        colors::kBgSecondary = nvgRGB(0x0A, 0x0A, 0x0E);
        colors::kBgCanvas    = nvgRGB(0x00, 0x00, 0x00);
        colors::kBgRail      = nvgRGB(0x00, 0x00, 0x00);
        colors::kBgRailCol   = nvgRGB(0x08, 0x08, 0x0B);
        colors::kBgRailExp   = nvgRGB(0x04, 0x04, 0x06);
        colors::kBgSurface   = nvgRGB(0x12, 0x12, 0x18);
        colors::kBgSurfaceHi = nvgRGB(0x24, 0x24, 0x30);
    } else if (themeName == "midnight") {
        colors::kBgDeep      = nvgRGB(0x0B, 0x10, 0x20);
        colors::kBgSecondary = nvgRGB(0x11, 0x18, 0x2E);
        colors::kBgCanvas    = nvgRGB(0x0B, 0x10, 0x20);
        colors::kBgRail      = nvgRGB(0x0B, 0x10, 0x20);
        colors::kBgRailCol   = nvgRGB(0x10, 0x17, 0x2C);
        colors::kBgRailExp   = nvgRGB(0x08, 0x0D, 0x1B);
        colors::kBgSurface   = nvgRGB(0x16, 0x20, 0x3B);
        colors::kBgSurfaceHi = nvgRGB(0x26, 0x35, 0x5E);
    } else if (themeName == "aurora") {
        colors::kBgDeep      = nvgRGB(0x0D, 0x18, 0x1E);
        colors::kBgSecondary = nvgRGB(0x12, 0x22, 0x2B);
        colors::kBgCanvas    = nvgRGB(0x0D, 0x18, 0x1E);
        colors::kBgRail      = nvgRGB(0x0D, 0x18, 0x1E);
        colors::kBgRailCol   = nvgRGB(0x12, 0x20, 0x28);
        colors::kBgRailExp   = nvgRGB(0x0A, 0x14, 0x1A);
        colors::kBgSurface   = nvgRGB(0x17, 0x2A, 0x33);
        colors::kBgSurfaceHi = nvgRGB(0x25, 0x42, 0x50);
    } else if (themeName == "ember") {
        colors::kBgDeep      = nvgRGB(0x1B, 0x11, 0x14);
        colors::kBgSecondary = nvgRGB(0x26, 0x18, 0x1C);
        colors::kBgCanvas    = nvgRGB(0x1B, 0x11, 0x14);
        colors::kBgRail      = nvgRGB(0x1B, 0x11, 0x14);
        colors::kBgRailCol   = nvgRGB(0x23, 0x16, 0x1A);
        colors::kBgRailExp   = nvgRGB(0x16, 0x0E, 0x11);
        colors::kBgSurface   = nvgRGB(0x2E, 0x1D, 0x22);
        colors::kBgSurfaceHi = nvgRGB(0x47, 0x2C, 0x34);
    } else if (themeName == "plum") {
        colors::kBgDeep      = nvgRGB(0x1C, 0x11, 0x26);
        colors::kBgSecondary = nvgRGB(0x26, 0x17, 0x34);
        colors::kBgCanvas    = nvgRGB(0x1C, 0x11, 0x26);
        colors::kBgRail      = nvgRGB(0x1C, 0x11, 0x26);
        colors::kBgRailCol   = nvgRGB(0x24, 0x16, 0x31);
        colors::kBgRailExp   = nvgRGB(0x17, 0x0E, 0x20);
        colors::kBgSurface   = nvgRGB(0x2E, 0x1D, 0x3F);
        colors::kBgSurfaceHi = nvgRGB(0x48, 0x2E, 0x62);
    } else if (themeName == "graphite") {
        colors::kBgDeep      = nvgRGB(0x15, 0x16, 0x1A);
        colors::kBgSecondary = nvgRGB(0x1E, 0x20, 0x26);
        colors::kBgCanvas    = nvgRGB(0x15, 0x16, 0x1A);
        colors::kBgRail      = nvgRGB(0x15, 0x16, 0x1A);
        colors::kBgRailCol   = nvgRGB(0x1C, 0x1D, 0x22);
        colors::kBgRailExp   = nvgRGB(0x12, 0x13, 0x17);
        colors::kBgSurface   = nvgRGB(0x24, 0x26, 0x2D);
        colors::kBgSurfaceHi = nvgRGB(0x38, 0x3B, 0x46);
    } else {
        colors::kBgDeep      = nvgRGB(0x16, 0x15, 0x23);
        colors::kBgSecondary = nvgRGB(0x1D, 0x1B, 0x2E);
        colors::kBgCanvas    = nvgRGB(0x16, 0x15, 0x23);
        colors::kBgRail      = nvgRGB(0x16, 0x15, 0x23);
        colors::kBgRailCol   = nvgRGB(0x1C, 0x1B, 0x2B);
        colors::kBgRailExp   = nvgRGB(0x13, 0x12, 0x1F);
        colors::kBgSurface   = nvgRGB(0x20, 0x1F, 0x33);
        colors::kBgSurfaceHi = nvgRGB(0x34, 0x32, 0x52);
    }

    auto& dark = brls::Theme::getDarkTheme();
    dark.addColor("brls/clear", colors::kBgDeep);
    dark.addColor("brls/background", colors::kBgCanvas);
    dark.addColor("brls/text", colors::kTextPrimary);
    dark.addColor("brls/text_disabled", colors::kTextMuted);
    dark.addColor("brls/accent", colors::kGreen);
    dark.addColor("brls/click_pulse", colors::kBgChip);
    dark.addColor("brls/highlight/background", colors::kBgSurfaceHi);
    dark.addColor("brls/highlight/color1", colors::kWhite90);
    dark.addColor("brls/highlight/color2", colors::kWhite90);
    dark.addColor("brls/sidebar/background", colors::kBgRail);
    dark.addColor("brls/sidebar/active_item", colors::kWhite90);
    dark.addColor("brls/sidebar/separator", colors::kDivider);
    dark.addColor("brls/button/primary_enabled_background", colors::kBgSurfaceHi);
    dark.addColor("brls/button/primary_enabled_text", colors::kWhite90);
    dark.addColor("brls/button/default_enabled_background", colors::kBgSurface);
    dark.addColor("brls/button/default_enabled_text", colors::kBlueMuted);
}

} // namespace stremio
