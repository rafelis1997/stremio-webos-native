#pragma once

#include "core/image_cache.hpp"
#include "ui/theme.hpp"

#include <algorithm>
#include <borealis.hpp>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace stremio {

// Ultra-lightweight 60fps cinema shimmer wave (single NanoVG linear gradient, ~0.04ms on PowerVR!)
inline float skeletonShimmerPhase() {
    static const auto kT0 = std::chrono::steady_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - kT0)
                  .count();
    return static_cast<float>(ms % 1400) / 1400.0f; // 0.0 -> 1.0 smooth sweep every 1.4s
}

inline void drawSkeletonShimmerRect(NVGcontext* vg, float x, float y, float w, float h, float radius,
                                    float phaseOffset = 0.0f) {
    // Seamless silky wave-staggered cinema pulse (single rounded rect, 0 seams, 1 GPU fill!)
    float p    = std::fmod(skeletonShimmerPhase() + phaseOffset, 1.0f);
    float wave = 0.5f + 0.5f * std::sin(p * 2.0f * NVG_PI);
    float soft = wave * wave * (3.0f - 2.0f * wave); // smoothstep easing
    unsigned char aL = static_cast<unsigned char>(16.0f + 16.0f * soft);
    unsigned char aR = static_cast<unsigned char>(16.0f + 16.0f * (1.0f - soft * 0.65f));

    nvgSave(vg);
    nvgShapeAntiAlias(vg, 1);
    NVGpaint grad = nvgLinearGradient(vg, x, y, x + w, y + h * 0.35f,
                                      nvgRGBA(255, 255, 255, aL),
                                      nvgRGBA(255, 255, 255, aR));
    nvgBeginPath(vg);
    nvgRoundedRect(vg, x, y, w, h, radius);
    nvgFillPaint(vg, grad);
    nvgFill(vg);
    nvgRestore(vg);
}

// Reusable non-focusable Skeleton placeholder View (exact size match -> ZERO layout shift!)
class SkeletonRectView : public brls::View {
public:
    SkeletonRectView(float w, float h, float radius = 6.0f, float phaseOffset = 0.0f)
        : radius_(radius), phaseOffset_(phaseOffset) {
        setFocusable(false);
        if (w > 0.0f) setWidth(w);
        else setWidthPercentage(100);
        setHeight(h);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style, brls::FrameContext*) override {
        if (x + width < -40.0f || x > brls::Application::contentWidth + 40.0f) return;
        drawSkeletonShimmerRect(vg, x, y, width, height, radius_, phaseOffset_);
    }

private:
    float radius_      = 6.0f;
    float phaseOffset_ = 0.0f;
};

// Full 284px-tall Skeleton Poster Carousel matching buildPosterCarousel() pixel-for-pixel (0px shift!)
inline brls::Box* buildSkeletonCarouselRow(int cardCount = 7, float basePhase = 0.0f) {
    auto* section = new brls::Box(brls::Axis::COLUMN);
    section->setWidthPercentage(100);
    section->setHeight(284);
    section->setMargins(0, 0, 10, 0);

    auto* titlePill = new SkeletonRectView(210.0f, 20.0f, 6.0f, basePhase);
    titlePill->setMargins(4, 0, 8, 14);
    section->addView(titlePill);

    auto* row = new brls::Box(brls::Axis::ROW);
    row->setWidthPercentage(100);
    row->setHeight(252);
    row->setPadding(10, 16, 10, 14);
    row->setAlignItems(brls::AlignItems::CENTER);

    for (int i = 0; i < cardCount; ++i) {
        auto* card = new SkeletonRectView(148.0f, 219.0f, 6.0f, basePhase + static_cast<float>(i) * 0.06f);
        card->setMargins(10, 18, 10, 0);
        row->addView(card);
    }
    section->addView(row);
    return section;
}

// Extracts all 2-letter ISO country codes from UTF-8 Regional Indicator flag emojis (e.g. 🇧🇷 -> "BR")
inline std::vector<std::string> extractStreamFlags(const std::string& input) {
    std::vector<std::string> flags;
    size_t i = 0;
    while (i + 7 < input.size()) {
        auto b0 = static_cast<unsigned char>(input[i]);
        auto b1 = static_cast<unsigned char>(input[i + 1]);
        auto b2 = static_cast<unsigned char>(input[i + 2]);
        auto b3 = static_cast<unsigned char>(input[i + 3]);
        auto b4 = static_cast<unsigned char>(input[i + 4]);
        auto b5 = static_cast<unsigned char>(input[i + 5]);
        auto b6 = static_cast<unsigned char>(input[i + 6]);
        auto b7 = static_cast<unsigned char>(input[i + 7]);
        if (b0 == 0xF0 && b1 == 0x9F && b2 == 0x87 && b3 >= 0xA6 && b3 <= 0xBF &&
            b4 == 0xF0 && b5 == 0x9F && b6 == 0x87 && b7 >= 0xA6 && b7 <= 0xBF) {
            std::string cc;
            cc.push_back(static_cast<char>('A' + (b3 - 0xA6)));
            cc.push_back(static_cast<char>('A' + (b7 - 0xA6)));
            if (std::find(flags.begin(), flags.end(), cc) == flags.end()) {
                flags.push_back(std::move(cc));
            }
            i += 8;
        } else {
            i += 1;
        }
    }
    return flags;
}

// Draws a crisp, colorful, rounded-corner vector country flag in NanoVG (zero emoji font needed!)
inline void drawVectorFlag(NVGcontext* vg, const std::string& cc, float x, float y, float w, float h) {
    nvgSave(vg);
    nvgShapeAntiAlias(vg, 1);
    nvgIntersectScissor(vg, x, y, w, h);

    auto rect = [&](float rx, float ry, float rw, float rh, NVGcolor c) {
        nvgBeginPath(vg);
        nvgRect(vg, rx, ry, rw, rh);
        nvgFillColor(vg, c);
        nvgFill(vg);
    };
    auto h3 = [&](NVGcolor c1, NVGcolor c2, NVGcolor c3) {
        rect(x, y, w, h / 3.0f + 0.5f, c1);
        rect(x, y + h / 3.0f, w, h / 3.0f + 0.5f, c2);
        rect(x, y + 2.0f * h / 3.0f, w, h / 3.0f + 0.5f, c3);
    };
    auto v3 = [&](NVGcolor c1, NVGcolor c2, NVGcolor c3) {
        rect(x, y, w / 3.0f + 0.5f, h, c1);
        rect(x + w / 3.0f, y, w / 3.0f + 0.5f, h, c2);
        rect(x + 2.0f * w / 3.0f, y, w / 3.0f + 0.5f, h, c3);
    };
    auto nordic = [&](NVGcolor bg, NVGcolor cross, NVGcolor inner = nvgRGBA(0, 0, 0, 0)) {
        rect(x, y, w, h, bg);
        rect(x + w * 0.28f, y, w * 0.16f, h, cross);
        rect(x, y + h * 0.40f, w, h * 0.20f, cross);
        if (inner.a > 0.01f) {
            rect(x + w * 0.32f, y, w * 0.08f, h, inner);
            rect(x, y + h * 0.45f, w, h * 0.10f, inner);
        }
    };

    const NVGcolor kRed   = nvgRGB(0xD9, 0x2B, 0x2B);
    const NVGcolor kBlue  = nvgRGB(0x1E, 0x4F, 0xA8);
    const NVGcolor kNavy  = nvgRGB(0x0B, 0x2A, 0x6F);
    const NVGcolor kGreen = nvgRGB(0x18, 0x8F, 0x45);
    const NVGcolor kYel   = nvgRGB(0xF6, 0xC8, 0x22);
    const NVGcolor kWht   = nvgRGB(0xF5, 0xF5, 0xF7);
    const NVGcolor kBlk   = nvgRGB(0x18, 0x18, 0x1E);

    if (cc == "BR") {
        rect(x, y, w, h, nvgRGB(0x00, 0x9C, 0x3B));
        nvgBeginPath(vg);
        nvgMoveTo(vg, x + w * 0.5f, y + h * 0.12f);
        nvgLineTo(vg, x + w * 0.88f, y + h * 0.5f);
        nvgLineTo(vg, x + w * 0.5f, y + h * 0.88f);
        nvgLineTo(vg, x + w * 0.12f, y + h * 0.5f);
        nvgClosePath(vg);
        nvgFillColor(vg, nvgRGB(0xFF, 0xDF, 0x00));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.5f, y + h * 0.5f, h * 0.23f);
        nvgFillColor(vg, nvgRGB(0x00, 0x27, 0x76));
        nvgFill(vg);
    } else if (cc == "PT") {
        rect(x, y, w * 0.40f, h, nvgRGB(0x00, 0x66, 0x00));
        rect(x + w * 0.40f, y, w * 0.60f, h, nvgRGB(0xD8, 0x1E, 0x05));
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.40f, y + h * 0.5f, h * 0.22f);
        nvgFillColor(vg, kYel);
        nvgFill(vg);
    } else if (cc == "GB") {
        rect(x, y, w, h, kNavy);
        nvgStrokeColor(vg, kWht);
        nvgStrokeWidth(vg, h * 0.20f);
        nvgBeginPath(vg);
        nvgMoveTo(vg, x, y); nvgLineTo(vg, x + w, y + h);
        nvgMoveTo(vg, x + w, y); nvgLineTo(vg, x, y + h);
        nvgStroke(vg);
        nvgStrokeColor(vg, kRed);
        nvgStrokeWidth(vg, h * 0.09f);
        nvgBeginPath(vg);
        nvgMoveTo(vg, x, y); nvgLineTo(vg, x + w, y + h);
        nvgMoveTo(vg, x + w, y); nvgLineTo(vg, x, y + h);
        nvgStroke(vg);
        rect(x + w * 0.40f, y, w * 0.20f, h, kWht);
        rect(x, y + h * 0.36f, w, h * 0.28f, kWht);
        rect(x + w * 0.44f, y, w * 0.12f, h, kRed);
        rect(x, y + h * 0.42f, w, h * 0.16f, kRed);
    } else if (cc == "US") {
        rect(x, y, w, h, kWht);
        for (int s = 0; s < 7; ++s) {
            rect(x, y + (s * 2) * (h / 13.0f), w, h / 13.0f + 0.3f, kRed);
        }
        rect(x, y, w * 0.44f, h * 0.54f, kNavy);
    } else if (cc == "ES") {
        rect(x, y, w, h * 0.25f, kRed);
        rect(x, y + h * 0.25f, w, h * 0.50f, kYel);
        rect(x, y + h * 0.75f, w, h * 0.25f, kRed);
        rect(x + w * 0.22f, y + h * 0.36f, w * 0.12f, h * 0.28f, kRed);
    } else if (cc == "MX") {
        v3(kGreen, kWht, kRed);
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.5f, y + h * 0.5f, h * 0.15f);
        nvgFillColor(vg, nvgRGB(0x7A, 0x4E, 0x24));
        nvgFill(vg);
    } else if (cc == "FR") { v3(kNavy, kWht, kRed); }
    else if (cc == "IT") { v3(kGreen, kWht, kRed); }
    else if (cc == "DE") { h3(kBlk, kRed, kYel); }
    else if (cc == "NL") { h3(kRed, kWht, kBlue); }
    else if (cc == "RU") { h3(kWht, kBlue, kRed); }
    else if (cc == "HU") { h3(kRed, kWht, kGreen); }
    else if (cc == "BG") { h3(kWht, kGreen, kRed); }
    else if (cc == "RO") { v3(kNavy, kYel, kRed); }
    else if (cc == "BE") { v3(kBlk, kYel, kRed); }
    else if (cc == "IE") { v3(kGreen, kWht, nvgRGB(0xF5, 0x82, 0x20)); }
    else if (cc == "EE") { h3(kBlue, kBlk, kWht); }
    else if (cc == "LT") { h3(kYel, kGreen, kRed); }
    else if (cc == "LV") {
        rect(x, y, w, h, nvgRGB(0x9E, 0x20, 0x35));
        rect(x, y + h * 0.40f, w, h * 0.20f, kWht);
    } else if (cc == "PL") {
        rect(x, y, w, h * 0.5f, kWht);
        rect(x, y + h * 0.5f, w, h * 0.5f, kRed);
    } else if (cc == "ID") {
        rect(x, y, w, h * 0.5f, kRed);
        rect(x, y + h * 0.5f, w, h * 0.5f, kWht);
    } else if (cc == "UA") {
        rect(x, y, w, h * 0.5f, nvgRGB(0x00, 0x5B, 0xBB));
        rect(x, y + h * 0.5f, w, h * 0.5f, kYel);
    } else if (cc == "JP") {
        rect(x, y, w, h, kWht);
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.5f, y + h * 0.5f, h * 0.29f);
        nvgFillColor(vg, nvgRGB(0xBC, 0x00, 0x2D));
        nvgFill(vg);
    } else if (cc == "KR") {
        rect(x, y, w, h, kWht);
        nvgBeginPath(vg);
        nvgArc(vg, x + w * 0.5f, y + h * 0.5f, h * 0.26f, NVG_PI, 0.0f, NVG_CW);
        nvgFillColor(vg, kRed);
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgArc(vg, x + w * 0.5f, y + h * 0.5f, h * 0.26f, 0.0f, NVG_PI, NVG_CW);
        nvgFillColor(vg, kBlue);
        nvgFill(vg);
    } else if (cc == "CN") {
        rect(x, y, w, h, nvgRGB(0xDE, 0x29, 0x10));
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.24f, y + h * 0.30f, h * 0.14f);
        nvgFillColor(vg, kYel);
        nvgFill(vg);
    } else if (cc == "TW") {
        rect(x, y, w, h, kRed);
        rect(x, y, w * 0.5f, h * 0.5f, kNavy);
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.25f, y + h * 0.25f, h * 0.12f);
        nvgFillColor(vg, kWht);
        nvgFill(vg);
    } else if (cc == "TR") {
        rect(x, y, w, h, nvgRGB(0xE3, 0x0A, 0x17));
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.42f, y + h * 0.5f, h * 0.25f);
        nvgFillColor(vg, kWht);
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.47f, y + h * 0.5f, h * 0.20f);
        nvgFillColor(vg, nvgRGB(0xE3, 0x0A, 0x17));
        nvgFill(vg);
    } else if (cc == "SE") { nordic(nvgRGB(0x00, 0x6A, 0xA7), kYel); }
    else if (cc == "DK") { nordic(kRed, kWht); }
    else if (cc == "FI") { nordic(kWht, kBlue); }
    else if (cc == "NO") { nordic(kRed, kWht, kNavy); }
    else if (cc == "IS") { nordic(kBlue, kWht, kRed); }
    else if (cc == "CZ") {
        rect(x, y, w, h * 0.5f, kWht);
        rect(x, y + h * 0.5f, w, h * 0.5f, kRed);
        nvgBeginPath(vg);
        nvgMoveTo(vg, x, y); nvgLineTo(vg, x + w * 0.48f, y + h * 0.5f); nvgLineTo(vg, x, y + h);
        nvgClosePath(vg);
        nvgFillColor(vg, kNavy);
        nvgFill(vg);
    } else if (cc == "GR") {
        rect(x, y, w, h, kWht);
        for (int s = 0; s < 5; ++s) rect(x, y + (s * 2) * (h / 9.0f), w, h / 9.0f + 0.3f, kBlue);
        rect(x, y, w * 0.42f, h * 0.56f, kBlue);
        rect(x + w * 0.17f, y, w * 0.08f, h * 0.56f, kWht);
        rect(x, y + h * 0.23f, w * 0.42f, h * 0.10f, kWht);
    } else if (cc == "IN") {
        h3(nvgRGB(0xFF, 0x99, 0x33), kWht, kGreen);
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.5f, y + h * 0.5f, h * 0.12f);
        nvgStrokeColor(vg, kNavy);
        nvgStrokeWidth(vg, 1.0f);
        nvgStroke(vg);
    } else if (cc == "IL") {
        rect(x, y, w, h, kWht);
        rect(x, y + h * 0.14f, w, h * 0.14f, kBlue);
        rect(x, y + h * 0.72f, w, h * 0.14f, kBlue);
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.5f, y + h * 0.5f, h * 0.14f);
        nvgStrokeColor(vg, kBlue);
        nvgStrokeWidth(vg, 1.2f);
        nvgStroke(vg);
    } else if (cc == "SA") {
        rect(x, y, w, h, nvgRGB(0x00, 0x6C, 0x35));
        rect(x + w * 0.22f, y + h * 0.44f, w * 0.56f, h * 0.12f, kWht);
    } else if (cc == "TH") {
        rect(x, y, w, h, kRed);
        rect(x, y + h * 0.18f, w, h * 0.64f, kWht);
        rect(x, y + h * 0.34f, w, h * 0.32f, kNavy);
    } else if (cc == "VN") {
        rect(x, y, w, h, kRed);
        nvgBeginPath(vg);
        nvgCircle(vg, x + w * 0.5f, y + h * 0.5f, h * 0.20f);
        nvgFillColor(vg, kYel);
        nvgFill(vg);
    } else if (cc == "HR" || cc == "SK" || cc == "SI") {
        h3(cc == "HR" ? kRed : kWht, cc == "HR" ? kWht : kBlue, cc == "HR" ? kBlue : kRed);
        rect(x + w * 0.24f, y + h * 0.28f, w * 0.16f, h * 0.32f, kRed);
    } else {
        // Fallback crisp miniature badge with 2-letter code
        rect(x, y, w, h, colors::kBgSurfaceHi);
        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, h * 0.62f);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, colors::kWhite90);
        nvgText(vg, x + w * 0.5f, y + h * 0.54f, cc.c_str(), nullptr);
    }

    // Subtle crisp 1px border so dark flags stand out cleanly over glass panel
    nvgBeginPath(vg);
    nvgRect(vg, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f);
    nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 55));
    nvgStrokeWidth(vg, 1.0f);
    nvgStroke(vg);
    nvgRestore(vg);
}

// Converts addon stream badge emojis into clean text; when stripFlags=true, removes flag lines
// so they can be rendered as crisp colorful vector flags right underneath!
inline std::string sanitizeStreamText(const std::string& input, bool stripFlags = false) {
    struct Repl {
        const char* from;
        const char* to;
    };
    static const Repl kIcons[] = {
        {"\xF0\x9F\x91\xA4", "Peers "},        // 👤
        {"\xF0\x9F\x92\xBE", "  •  "},         // 💾
        {"\xE2\x9A\x99\xEF\xB8\x8F", "  •  "}, // ⚙️
        {"\xE2\x9A\x99", "  •  "},             // ⚙
        {"\xF0\x9F\x8C\x90", "Multi"},         // 🌐
        {"\xE2\x9A\xA1", "[Cached] "},         // ⚡
        {"\xF0\x9F\x94\xA5", ""},              // 🔥
        {"\xF0\x9F\x8E\xAC", ""},              // 🎬
        {"\xF0\x9F\x94\x8A", "Audio "},        // 🔊
    };

    std::string s = input;
    for (const auto& r : kIcons) {
        size_t pos  = 0;
        size_t flen = std::strlen(r.from);
        size_t tlen = std::strlen(r.to);
        while ((pos = s.find(r.from, pos)) != std::string::npos) {
            s.replace(pos, flen, r.to);
            pos += tlen;
        }
    }

    // Strip all 4-byte emojis (including flag pairs) & misc symbol emojis
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            out.append(s, i, 2);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            uint32_t cp = ((c & 0x0F) << 12) |
                          ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                          (static_cast<unsigned char>(s[i + 2]) & 0x3F);
            if (cp != 0xFE0F && !(cp >= 0x2600 && cp <= 0x27BF)) {
                out.append(s, i, 3);
            }
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            // If flag pair and !stripFlags, convert to ISO code; else strip cleanly
            if (!stripFlags && i + 7 < s.size() &&
                static_cast<unsigned char>(s[i + 1]) == 0x9F &&
                static_cast<unsigned char>(s[i + 2]) == 0x87 &&
                static_cast<unsigned char>(s[i + 3]) >= 0xA6 &&
                static_cast<unsigned char>(s[i + 3]) <= 0xBF &&
                static_cast<unsigned char>(s[i + 4]) == 0xF0 &&
                static_cast<unsigned char>(s[i + 5]) == 0x9F &&
                static_cast<unsigned char>(s[i + 6]) == 0x87 &&
                static_cast<unsigned char>(s[i + 7]) >= 0xA6 &&
                static_cast<unsigned char>(s[i + 7]) <= 0xBF) {
                out.push_back(static_cast<char>('A' + (static_cast<unsigned char>(s[i + 3]) - 0xA6)));
                out.push_back(static_cast<char>('A' + (static_cast<unsigned char>(s[i + 7]) - 0xA6)));
                i += 8;
            } else {
                i += 4;
            }
        } else {
            i += 1;
        }
    }

    // When flags were stripped, remove leftover empty " /  /  / " lines!
    if (stripFlags) {
        std::string cleaned;
        size_t pos = 0;
        while (pos < out.size()) {
            size_t nl   = out.find('\n', pos);
            std::string ln = (nl == std::string::npos) ? out.substr(pos) : out.substr(pos, nl - pos);
            bool hasAlphaNum = false;
            for (char ch : ln) {
                if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
                    hasAlphaNum = true;
                    break;
                }
            }
            if (hasAlphaNum) {
                if (!cleaned.empty()) cleaned.push_back('\n');
                cleaned += ln;
            }
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
        return cleaned;
    }
    return out;
}

// Exact stremio-theater .segment-gQf4g (app.css line 17):
// Transparent tab (opacity 0.45 -> 1.0 selected, subtle bottom bar when selected,
// hsla(0,0%,100%,0.12) glass pill on focus — ZERO purple boxes!)
class TheaterSegmentTab : public brls::Box {
public:
    TheaterSegmentTab(std::string label, bool selected, std::function<void()> onClick)
        : brls::Box(brls::Axis::ROW),
          label_(std::move(label)),
          selected_(selected),
          onClick_(std::move(onClick)) {
        setFocusable(true);
        setHideHighlight(true);
        float estW = std::max(78.0f, static_cast<float>(label_.size()) * 9.8f + 32.0f);
        setWidth(estW);
        setHeight(40);
        setMargins(0, 10, 0, 0);

        registerClickAction([this](brls::View*) {
            if (onClick_) onClick_();
            return true;
        });
    }

    void setSelected(bool s) { selected_ = s; }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        focused_ = true;
    }

    void onFocusLost() override {
        brls::Box::onFocusLost();
        focused_ = false;
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)style;
        (void)ctx;
        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);

        if (focused_) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, width, height, 6.0f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 34));
            nvgFill(vg);
        }

        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, 16.5f);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        if (focused_ || selected_) {
            nvgFillColor(vg, colors::kWhite90);
        } else {
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 108));
        }
        nvgText(vg, x + width * 0.5f, y + height * 0.5f, label_.c_str(), nullptr);

        // Exact .segment-gQf4g.selected:not([focused]):after underline bar
        if (selected_ && !focused_) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x + 8.0f, y + height - 4.0f, width - 16.0f, 3.5f, 2.0f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 56));
            nvgFill(vg);
        }

        nvgRestore(vg);
    }

private:
    std::string label_;
    bool selected_ = false;
    bool focused_  = false;
    std::function<void()> onClick_;
};

// Exact stremio-theater .button-container-HNufV / .option-XIrJQ (app.css lines 1 & 19):
// Surface #201F33 -> #343252 on focus (or clear/adaptative glass), muted blue text -> white on focus!
class TheaterButton : public brls::Box {
public:
    enum class Variant { SURFACE, CLEAR, GLASS };

    TheaterButton(std::string label, float width, float height, Variant variant,
                  std::function<void()> onClick, bool activeDot = false)
        : brls::Box(brls::Axis::ROW),
          label_(std::move(label)),
          variant_(variant),
          activeDot_(activeDot),
          onClick_(std::move(onClick)) {
        setFocusable(true);
        setHideHighlight(true);
        if (width > 0.0f) {
            setWidth(width);
        } else {
            float estW = std::max(108.0f, static_cast<float>(label_.size()) * 9.5f + 42.0f);
            setWidth(estW);
        }
        setHeight(height);
        setMargins(0, 12, 0, 0);

        registerClickAction([this](brls::View*) {
            if (onClick_) onClick_();
            return true;
        });
    }

    void setLabel(const std::string& l) { label_ = l; }
    void setActiveDot(bool a) { activeDot_ = a; }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        focused_ = true;
    }

    void onFocusLost() override {
        brls::Box::onFocusLost();
        focused_ = false;
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)style;
        (void)ctx;
        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);

        NVGcolor bg = nvgRGBA(0, 0, 0, 0);
        if (variant_ == Variant::SURFACE) {
            bg = focused_ ? colors::kBgSurfaceHi : colors::kBgSurface;
        } else if (variant_ == Variant::GLASS) {
            bg = focused_ ? nvgRGBA(0xCC, 0xCC, 0xCC, 64) : nvgRGBA(0xCC, 0xCC, 0xCC, 30);
        } else {
            bg = focused_ ? nvgRGBA(255, 255, 255, 32) : nvgRGBA(0, 0, 0, 0);
        }

        if (bg.a > 0.001f) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, width, height, 8.0f);
            nvgFillColor(vg, bg);
            nvgFill(vg);
        }

        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, height <= 42.0f ? 15.0f : 16.5f);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        NVGcolor fg = focused_ ? colors::kWhite90
                               : (variant_ == Variant::SURFACE ? colors::kBlueMuted : colors::kWhite90);
        nvgFillColor(vg, fg);
        nvgText(vg, x + width * 0.5f, y + height * 0.5f + 0.5f, label_.c_str(), nullptr);

        if (activeDot_) {
            nvgBeginPath(vg);
            nvgCircle(vg, x + width - 18.0f, y + height * 0.5f, 4.5f);
            nvgFillColor(vg, colors::kGreen);
            nvgFill(vg);
        }

        nvgRestore(vg);
    }

private:
    std::string label_;
    Variant variant_;
    bool activeDot_ = false;
    bool focused_   = false;
    std::function<void()> onClick_;
};

// Reusable 1:1 stremio-theater .meta-details-vrWVu darkened backdrop (object-fit: cover, 0% stretch, 1-pass!)
class TheaterBackdropBox : public brls::Box {
public:
    explicit TheaterBackdropBox(std::string backdropUrl)
        : brls::Box(brls::Axis::COLUMN), backdropUrl_(std::move(backdropUrl)) {
        setWidthPercentage(100);
        setHeightPercentage(100);
    }

    void setBackdropUrl(const std::string& url) { backdropUrl_ = url; }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        ImageCache::instance().pumpUploads(vg, 3);

        nvgSave(vg);
        nvgShapeAntiAlias(vg, 0);
        int tex = 0;
        if (!backdropUrl_.empty()) {
            tex = ImageCache::instance().getOrRequest(backdropUrl_, 1280, 720);
            if (tex > 0) stableBackdropUrl_ = backdropUrl_;
        }
        // Sticky double-buffer: keep previously loaded backdrop visible while upgraded addon backdrop downloads!
        if (tex <= 0 && !stableBackdropUrl_.empty()) {
            tex = ImageCache::instance().getOrRequest(stableBackdropUrl_, 1280, 720);
        }
        if (tex > 0) {
            int iw = 0, ih = 0;
            nvgImageSize(vg, tex, &iw, &ih);
            float scale = std::max(width / std::max(1, iw), height / std::max(1, ih));
            float dw    = iw * scale;
            float dh    = ih * scale;
            // Exact .overlay-H8IZD opacity 0.9 over #161523 -> single-pass alpha 0.14!
            NVGpaint p = nvgImagePattern(vg, x + (width - dw) * 0.5f, y + (height - dh) * 0.20f,
                                         dw, dh, 0.0f, tex, 0.14f);
            nvgBeginPath(vg);
            nvgRect(vg, x, y, width, height);
            nvgFillPaint(vg, p);
            nvgFill(vg);
        }
        nvgRestore(vg);

        brls::Box::draw(vg, x, y, width, height, style, ctx);
    }

private:
    std::string backdropUrl_;
    std::string stableBackdropUrl_;
};

// Sleek translucent left/right edge chevron button (< / >) for Magic Remote pointer navigation on horizontal carousels!
// Non-focusable (setFocusable(false)) so TV D-pad navigation stays 100% pure card-to-card without ever detouring onto arrows.
class CarouselNavArrow : public brls::Box {
public:
    CarouselNavArrow(brls::HScrollingFrame* scroller, brls::View* contentView, bool isRight, float stepPx,
                     std::function<void(float)> onAfterScroll = nullptr)
        : brls::Box(brls::Axis::COLUMN),
          scroller_(scroller),
          contentView_(contentView),
          isRight_(isRight),
          stepPx_(stepPx),
          onAfterScroll_(std::move(onAfterScroll)) {
        setId("carousel_arrow");
        setFocusable(false);
        setPositionType(brls::PositionType::ABSOLUTE);
        setPositionTop(0);
        if (isRight_) {
            setPositionRight(0);
        } else {
            setPositionLeft(0);
        }
        setWidth(52);
        setHeightPercentage(100);

        addGestureRecognizer(new brls::TapGestureRecognizer([this](brls::TapGestureStatus status, brls::Sound* sound) {
            if (status.state == brls::GestureState::END && canScroll() && scroller_ && contentView_) {
                float maxOff = std::max(0.0f, contentView_->getWidth() - scroller_->getWidth());
                float cur    = scroller_->getContentOffsetX();
                float target = isRight_ ? std::min(maxOff, cur + stepPx_)
                                        : std::max(0.0f, cur - stepPx_);
                scroller_->setContentOffsetX(target, true);
                if (onAfterScroll_) onAfterScroll_(target);
                *sound = brls::SOUND_CLICK;
            }
        }));
    }

    bool canScroll() const {
        if (!scroller_ || !contentView_) return false;
        float maxOff = contentView_->getWidth() - scroller_->getWidth();
        if (maxOff <= 6.0f) return false;
        float cur = scroller_->getContentOffsetX();
        return isRight_ ? (cur < maxOff - 4.0f) : (cur > 4.0f);
    }

    brls::View* hitTest(brls::Point point) override {
        if (!canScroll()) return nullptr;
        return brls::Box::hitTest(point);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)style;
        (void)ctx;
        if (!canScroll()) return;
        if (y + height < 180.0f || y > brls::Application::contentHeight) return;

        bool hovered = brls::Application::isPointerActive() &&
                       getFrame().pointInside(brls::Application::getPointerPosition());

        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);

        // Subtle dark translucent vertical pill centered on the carousel edge
        float pillW = 38.0f;
        float pillH = std::min(88.0f, height * 0.44f);
        float pillX = isRight_ ? (x + width - pillW - 6.0f) : (x + 6.0f);
        float pillY = y + (height - pillH) * 0.5f;

        nvgBeginPath(vg);
        nvgRoundedRect(vg, pillX, pillY, pillW, pillH, 10.0f);
        nvgFillColor(vg, hovered ? nvgRGBA(255, 255, 255, 52) : nvgRGBA(16, 15, 28, 175));
        nvgFill(vg);

        nvgStrokeColor(vg, hovered ? nvgRGBA(255, 255, 255, 220) : nvgRGBA(255, 255, 255, 48));
        nvgStrokeWidth(vg, hovered ? 2.0f : 1.0f);
        nvgStroke(vg);

        // Crisp vector chevron (< or >)
        float cx = pillX + pillW * 0.5f;
        float cy = pillY + pillH * 0.5f;
        float dx = isRight_ ? 6.0f : -6.0f;
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - dx * 0.6f, cy - 10.0f);
        nvgLineTo(vg, cx + dx * 0.8f, cy);
        nvgLineTo(vg, cx - dx * 0.6f, cy + 10.0f);
        nvgStrokeColor(vg, hovered ? colors::kWhite : nvgRGBA(255, 255, 255, 195));
        nvgStrokeWidth(vg, hovered ? 3.0f : 2.4f);
        nvgLineCap(vg, NVG_ROUND);
        nvgLineJoin(vg, NVG_ROUND);
        nvgStroke(vg);

        nvgRestore(vg);
    }

private:
    brls::HScrollingFrame* scroller_ = nullptr;
    brls::View* contentView_         = nullptr;
    bool isRight_ = true;
    float stepPx_ = 664.0f;
    std::function<void(float)> onAfterScroll_;
};

} // namespace stremio
