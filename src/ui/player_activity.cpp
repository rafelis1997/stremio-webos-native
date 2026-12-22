#include "ui/player_activity.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"
#include "core/image_cache.hpp"
#include "core/settings.hpp"
#include "stremio/client.hpp"
#include "ui/home_activity.hpp"
#include "ui/streams_activity.hpp"
#include "ui/theater_widgets.hpp"
#include "ui/theme.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <sstream>
#include <thread>

namespace stremio {

namespace {

std::string formatTimeMs(int64_t ms) {
    if (ms < 0) ms = 0;
    int64_t totalSec = ms / 1000;
    int64_t h        = totalSec / 3600;
    int64_t m        = (totalSec % 3600) / 60;
    int64_t s        = totalSec % 60;
    char buf[32];
    if (h > 0) {
        std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld",
                      static_cast<long long>(h), static_cast<long long>(m), static_cast<long long>(s));
    } else {
        std::snprintf(buf, sizeof(buf), "%02lld:%02lld",
                      static_cast<long long>(m), static_cast<long long>(s));
    }
    return buf;
}

std::string buildQualityBadge(const PlayerSnapshot& snap) {
    std::string out;
    if (snap.videoWidth >= 3000 || snap.videoHeight >= 1500) out = "4K";
    else if (snap.videoWidth >= 1800 || snap.videoHeight >= 900) out = "1080p";
    else if (snap.videoHeight >= 600) out = "720p";

    if (!snap.hdrType.empty()) {
        if (!out.empty()) out += "  •  ";
        out += snap.hdrType;
    }
    if (!snap.videoCodec.empty()) {
        if (!out.empty()) out += "  •  ";
        out += snap.videoCodec;
    }
    if (!snap.audioCodec.empty()) {
        if (!out.empty()) out += "  •  ";
        out += snap.audioCodec;
    }
    return out;
}

enum class PlayerIcon {
    PLAY,
    PAUSE,
    REWIND,
    FORWARD,
    SUBTITLES,
    AUDIO,
    EPISODES,
    SETTINGS,
};

void drawPlayerIcon(NVGcontext* vg, PlayerIcon icon, float cx, float cy, float size, NVGcolor col) {
    nvgSave(vg);
    nvgFillColor(vg, col);
    nvgStrokeColor(vg, col);
    nvgStrokeWidth(vg, 2.2f);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);
    float r = size * 0.5f;

    switch (icon) {
        case PlayerIcon::PLAY: {
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - r * 0.55f, cy - r * 0.78f);
            nvgLineTo(vg, cx + r * 0.80f, cy);
            nvgLineTo(vg, cx - r * 0.55f, cy + r * 0.78f);
            nvgClosePath(vg);
            nvgFill(vg);
            break;
        }
        case PlayerIcon::PAUSE: {
            float bw = r * 0.38f;
            float bh = r * 1.45f;
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx - r * 0.58f, cy - bh * 0.5f, bw, bh, 2.0f);
            nvgRoundedRect(vg, cx + r * 0.20f, cy - bh * 0.5f, bw, bh, 2.0f);
            nvgFill(vg);
            break;
        }
        case PlayerIcon::REWIND: {
            // Double left chevron <<
            for (int k = 0; k < 2; ++k) {
                float ox = (k == 0) ? (-r * 0.08f) : (r * 0.62f);
                nvgBeginPath(vg);
                nvgMoveTo(vg, cx + ox, cy - r * 0.62f);
                nvgLineTo(vg, cx + ox - r * 0.62f, cy);
                nvgLineTo(vg, cx + ox, cy + r * 0.62f);
                nvgClosePath(vg);
                nvgFill(vg);
            }
            break;
        }
        case PlayerIcon::FORWARD: {
            // Double right chevron >>
            for (int k = 0; k < 2; ++k) {
                float ox = (k == 0) ? (-r * 0.62f) : (r * 0.08f);
                nvgBeginPath(vg);
                nvgMoveTo(vg, cx + ox, cy - r * 0.62f);
                nvgLineTo(vg, cx + ox + r * 0.62f, cy);
                nvgLineTo(vg, cx + ox, cy + r * 0.62f);
                nvgClosePath(vg);
                nvgFill(vg);
            }
            break;
        }
        case PlayerIcon::SUBTITLES: {
            // Exact Stremio CC rounded speech/caption frame + two subtitle lines
            nvgBeginPath(vg);
            nvgRoundedRect(vg, cx - r * 0.92f, cy - r * 0.68f, r * 1.84f, r * 1.36f, 3.5f);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - r * 0.52f, cy + r * 0.05f);
            nvgLineTo(vg, cx + r * 0.52f, cy + r * 0.05f);
            nvgMoveTo(vg, cx - r * 0.52f, cy + r * 0.36f);
            nvgLineTo(vg, cx + r * 0.22f, cy + r * 0.36f);
            nvgStroke(vg);
            break;
        }
        case PlayerIcon::AUDIO: {
            // Clean minimalist speaker + sound waves
            nvgBeginPath(vg);
            nvgMoveTo(vg, cx - r * 0.78f, cy - r * 0.28f);
            nvgLineTo(vg, cx - r * 0.38f, cy - r * 0.28f);
            nvgLineTo(vg, cx + r * 0.08f, cy - r * 0.68f);
            nvgLineTo(vg, cx + r * 0.08f, cy + r * 0.68f);
            nvgLineTo(vg, cx - r * 0.38f, cy + r * 0.28f);
            nvgLineTo(vg, cx - r * 0.78f, cy + r * 0.28f);
            nvgClosePath(vg);
            nvgFill(vg);

            nvgBeginPath(vg);
            nvgArc(vg, cx + r * 0.16f, cy, r * 0.42f, -NVG_PI * 0.30f, NVG_PI * 0.30f, NVG_CW);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgArc(vg, cx + r * 0.16f, cy, r * 0.74f, -NVG_PI * 0.34f, NVG_PI * 0.34f, NVG_CW);
            nvgStroke(vg);
            break;
        }
        case PlayerIcon::EPISODES: {
            // 3 stacked horizontal bars (Episode List)
            for (int k = -1; k <= 1; ++k) {
                float ly = cy + k * (r * 0.56f);
                nvgBeginPath(vg);
                nvgMoveTo(vg, cx - r * 0.72f, ly);
                nvgLineTo(vg, cx + r * 0.72f, ly);
                nvgStroke(vg);
            }
            break;
        }
        case PlayerIcon::SETTINGS: {
            // Crisp gear icon (Video Scale / Playback Speed / Stats)
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, r * 0.34f);
            nvgStroke(vg);
            nvgBeginPath(vg);
            nvgCircle(vg, cx, cy, r * 0.68f);
            nvgStroke(vg);
            for (int k = 0; k < 6; ++k) {
                float ang = static_cast<float>(k) * (NVG_PI / 3.0f);
                nvgBeginPath(vg);
                nvgMoveTo(vg, cx + std::cos(ang) * r * 0.68f, cy + std::sin(ang) * r * 0.68f);
                nvgLineTo(vg, cx + std::cos(ang) * r * 0.94f, cy + std::sin(ang) * r * 0.94f);
                nvgStroke(vg);
            }
            break;
        }
    }
    nvgRestore(vg);
}

std::string formatClockTime(std::time_t t) {
    std::tm localTm{};
    localtime_r(&t, &localTm);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", localTm.tm_hour, localTm.tm_min);
    return buf;
}

bool parseSeasonEpFromVideoId(const std::string& videoId, int& outS, int& outE) {
    auto c1 = videoId.find(':');
    if (c1 == std::string::npos) return false;
    auto c2 = videoId.find(':', c1 + 1);
    if (c2 == std::string::npos) return false;
    try {
        outS = std::stoi(videoId.substr(c1 + 1, c2 - c1 - 1));
        outE = std::stoi(videoId.substr(c2 + 1));
        return outS > 0 && outE > 0;
    } catch (...) {
        return false;
    }
}

} // namespace

// Cinema glass button for Skip Intro / Up Next overlays (1:1 Stremio Theater / Netflix style!)
class PlayerActivity::FloatingPillBtn : public brls::Box {
public:
    FloatingPillBtn(std::string label, float widthPx, bool showSkipIcon, std::function<void()> onClick)
        : brls::Box(brls::Axis::ROW),
          label_(std::move(label)),
          showSkipIcon_(showSkipIcon),
          onClick_(std::move(onClick)) {
        setFocusable(true);
        setHideHighlight(true);
        setWidth(widthPx);
        setHeight(48);
        setMargins(0, 12, 0, 0);
        registerClickAction([this](brls::View*) {
            if (onClick_) onClick_();
            return true;
        });
    }

    void setLabel(std::string l) { label_ = std::move(l); }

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

        // Soft drop shadow for legibility over bright video scenes
        NVGpaint shadow = nvgBoxGradient(vg, x, y + 3.0f, width, height, 8.0f, 14.0f,
                                         nvgRGBA(0, 0, 0, 140), nvgRGBA(0, 0, 0, 0));
        nvgBeginPath(vg);
        nvgRect(vg, x - 12.0f, y - 8.0f, width + 24.0f, height + 24.0f);
        nvgFillPaint(vg, shadow);
        nvgFill(vg);

        // Crisp Stremio Theater focus: dark frosted glass -> pure white highlight when focused!
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, width, height, 8.0f);
        nvgFillColor(vg, focused_ ? colors::kWhite : nvgRGBA(18, 17, 30, 215));
        nvgFill(vg);

        if (!focused_) {
            nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 115));
            nvgStrokeWidth(vg, 1.5f);
            nvgStroke(vg);
        }

        NVGcolor fg = focused_ ? nvgRGB(0x14, 0x13, 0x20) : colors::kWhite;
        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, 16.0f);

        float cy = y + height * 0.5f;
        if (showSkipIcon_) {
            // Measure text to center [⏭ icon + gap + label] cleanly inside the button
            float tb[4] = {0};
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgTextBounds(vg, 0, 0, label_.c_str(), nullptr, tb);
            float textW  = tb[2] - tb[0];
            float iconW  = 16.0f;
            float gap    = 10.0f;
            float startX = x + (width - (iconW + gap + textW)) * 0.5f;

            // Crisp vector ⏭ (skip forward triangle + bar)
            nvgFillColor(vg, fg);
            nvgBeginPath(vg);
            nvgMoveTo(vg, startX, cy - 6.5f);
            nvgLineTo(vg, startX + 10.5f, cy);
            nvgLineTo(vg, startX, cy + 6.5f);
            nvgClosePath(vg);
            nvgFill(vg);

            nvgBeginPath(vg);
            nvgRoundedRect(vg, startX + 12.0f, cy - 6.5f, 2.8f, 13.0f, 1.0f);
            nvgFill(vg);

            nvgText(vg, startX + iconW + gap, cy + 0.5f, label_.c_str(), nullptr);
        } else {
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, fg);
            nvgText(vg, x + width * 0.5f, cy + 0.5f, label_.c_str(), nullptr);
        }
        nvgRestore(vg);
    }

private:
    std::string label_;
    bool showSkipIcon_ = false;
    bool focused_      = false;
    std::function<void()> onClick_;
};

// Exact stremio-theater .seek-bar-container-JGGTa + .slider-container-aRzVq (player.css & app.css line 24):
// Focusable full-width timeline bar: LEFT/RIGHT scrubs -15s/+15s, OK toggles Play/Pause!
class PlayerActivity::SeekSliderView : public brls::Box {
public:
    SeekSliderView(std::function<void()> onFocusFn,
                   std::function<void(int64_t)> onSeekDelta,
                   std::function<void()> onTogglePlay,
                   std::function<void(int64_t)> onSeekAbsolute = nullptr)
        : brls::Box(brls::Axis::ROW),
          onFocusFn_(std::move(onFocusFn)),
          onSeekDelta_(std::move(onSeekDelta)),
          onTogglePlay_(std::move(onTogglePlay)),
          onSeekAbsolute_(std::move(onSeekAbsolute)) {
        setId("seek_slider");
        setFocusable(true);
        setHideHighlight(true);
        setWidthPercentage(100);
        setHeight(30);
        setMargins(0, 0, 8, 0);

        registerAction("ScrubLeft", brls::BUTTON_NAV_LEFT, [this](brls::View*) {
            int64_t step = static_cast<int64_t>(AppSettings::instance().get().seekDurationSec) * 1000;
            if (onSeekDelta_) onSeekDelta_(-step);
            return true;
        }, false, true);
        registerAction("ScrubRight", brls::BUTTON_NAV_RIGHT, [this](brls::View*) {
            int64_t step = static_cast<int64_t>(AppSettings::instance().get().seekDurationSec) * 1000;
            if (onSeekDelta_) onSeekDelta_(step);
            return true;
        }, false, true);
        registerClickAction([this](brls::View*) {
            if (onTogglePlay_) onTogglePlay_();
            return true;
        });
        // Magic Remote click anywhere on timeline bar -> jump straight to that timestamp!
        addGestureRecognizer(new brls::TapGestureRecognizer([this](brls::TapGestureStatus status, brls::Sound* sound) {
            if (status.state == brls::GestureState::END && durMs_ > 0 && getWidth() > 1.0f && onSeekAbsolute_) {
                float frac = (status.position.x - getX()) / getWidth();
                frac = std::max(0.0f, std::min(1.0f, frac));
                onSeekAbsolute_(static_cast<int64_t>(frac * static_cast<float>(durMs_)));
                *sound = brls::SOUND_CLICK;
            }
        }));
    }

    void setProgress(int64_t posMs, int64_t durMs) {
        posMs_ = posMs;
        durMs_ = durMs;
    }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        focused_ = true;
        if (onFocusFn_) onFocusFn_();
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

        float barH = focused_ ? 8.0f : 6.0f;
        float barY = y + (height - barH) * 0.5f;

        float frac = 0.0f;
        if (durMs_ > 0) {
            frac = std::max(0.0f, std::min(1.0f,
                static_cast<float>(posMs_) / static_cast<float>(durMs_)));
        }

        // Exact .track-jWhBI: hsla(0,0%,100%,0.2)
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, barY, width, barH, barH * 0.5f);
        nvgFillColor(vg, nvgRGBA(255, 255, 255, 52));
        nvgFill(vg);

        // Exact .track-before-FwOXh: hsla(0,0%,100%,0.5 -> 0.9 when focused)
        if (frac > 0.0005f) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, barY, width * frac, barH, barH * 0.5f);
            nvgFillColor(vg, focused_ ? colors::kWhite90 : nvgRGBA(255, 255, 255, 145));
            nvgFill(vg);
        }

        // Exact .thumb-tfDk6: pure white circle, prominent when focused!
        float thumbR = focused_ ? 9.5f : 5.5f;
        float thumbX = x + width * frac;
        if (focused_) {
            nvgBeginPath(vg);
            nvgCircle(vg, thumbX, y + height * 0.5f, 15.0f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 45));
            nvgFill(vg);
        }
        nvgBeginPath(vg);
        nvgCircle(vg, thumbX, y + height * 0.5f, thumbR);
        nvgFillColor(vg, colors::kWhite);
        nvgFill(vg);

        nvgRestore(vg);
    }

private:
    int64_t posMs_ = 0;
    int64_t durMs_ = 0;
    bool focused_  = false;
    std::function<void()> onFocusFn_;
    std::function<void(int64_t)> onSeekDelta_;
    std::function<void()> onTogglePlay_;
    std::function<void(int64_t)> onSeekAbsolute_;
};

// Exact stremio-theater .control-bar-button-FQUsj (player.css line 3):
// Pure icon button (48x48), NO border, NO box background until focused (hsla(0,0%,100%,0.2) glass highlight)!
class PlayerActivity::IconControlBtn : public brls::Box {
public:
    IconControlBtn(PlayerIcon icon, std::function<void()> onClick, std::function<void()> onFocusFn)
        : brls::Box(brls::Axis::ROW),
          icon_(icon),
          onClick_(std::move(onClick)),
          onFocusFn_(std::move(onFocusFn)) {
        setFocusable(true);
        setHideHighlight(true);
        setWidth(50);
        setHeight(50);
        setMargins(0, 8, 0, 0);

        registerClickAction([this](brls::View*) {
            if (onClick_) onClick_();
            return true;
        });
    }

    void setIcon(PlayerIcon icon) { icon_ = icon; }
    void setActiveDot(bool a) { activeDot_ = a; }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        focused_ = true;
        if (onFocusFn_) onFocusFn_();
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

        // Exact .control-bar-button-FQUsj[focused] { background-color: hsla(0,0%,100%,0.2) }
        if (focused_) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, width, height, 8.0f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 52));
            nvgFill(vg);
        }

        NVGcolor col = focused_ ? colors::kWhite : nvgRGBA(255, 255, 255, 215);
        drawPlayerIcon(vg, icon_, x + width * 0.5f, y + height * 0.5f, 24.0f, col);

        if (activeDot_) {
            nvgBeginPath(vg);
            nvgCircle(vg, x + width - 9.0f, y + 10.0f, 3.5f);
            nvgFillColor(vg, colors::kGreen);
            nvgFill(vg);
        }
        nvgRestore(vg);
    }

private:
    PlayerIcon icon_;
    bool focused_   = false;
    bool activeDot_ = false;
    std::function<void()> onClick_;
    std::function<void()> onFocusFn_;
};

// Exact stremio-theater .option-rbcKf inside .menu-layer-HZFG9 (app.css line 22):
// Borderless centered row, hsla(0,0%,100%,0.1) highlight on focus, green #47DA8A dot on active!
class PlayerActivity::DrawerOptionRow : public brls::Box {
public:
    DrawerOptionRow(std::string label, bool active,
                    std::function<void()> onClick, std::function<void()> onFocusFn)
        : brls::Box(brls::Axis::ROW),
          label_(std::move(label)),
          active_(active),
          onClick_(std::move(onClick)),
          onFocusFn_(std::move(onFocusFn)) {
        setFocusable(true);
        setHideHighlight(true);
        setWidthPercentage(100);
        setHeight(44);
        setMargins(0, 0, 2, 0);

        registerClickAction([this](brls::View*) {
            if (onClick_) onClick_();
            return true;
        });
    }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        focused_ = true;
        if (onFocusFn_) onFocusFn_();
    }

    void onFocusLost() override {
        brls::Box::onFocusLost();
        focused_ = false;
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style, brls::FrameContext*) override {
        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);
        if (focused_) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, width, height, 6.0f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 28));
            nvgFill(vg);
        }

        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, 15.5f);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, focused_ ? colors::kWhite : colors::kWhite90);
        nvgIntersectScissor(vg, x + 16.0f, y, width - 44.0f, height);
        nvgText(vg, x + 16.0f, y + height * 0.5f, label_.c_str(), nullptr);
        nvgRestore(vg);

        if (active_) {
            nvgSave(vg);
            nvgShapeAntiAlias(vg, 1);
            nvgBeginPath(vg);
            nvgCircle(vg, x + width - 18.0f, y + height * 0.5f, 4.5f);
            nvgFillColor(vg, colors::kGreen);
            nvgFill(vg);
            nvgRestore(vg);
        }
    }

private:
    std::string label_;
    bool active_  = false;
    bool focused_ = false;
    std::function<void()> onClick_;
    std::function<void()> onFocusFn_;
};

// Transparent full-screen 1080p overlay canvas over LG 4K Starfish hardware video plane!
class PlayerActivity::PlayerCanvas : public brls::Box {
public:
    explicit PlayerCanvas(PlayerActivity* owner)
        : brls::Box(brls::Axis::COLUMN), owner_(owner) {
        setWidthPercentage(100);
        setHeightPercentage(100);
        setJustifyContent(brls::JustifyContent::FLEX_END);
    }

    void updateSnapshot(const PlayerSnapshot& snap, const std::string& subText,
                        float subFontSize, bool osdVis) {
        snap_        = snap;
        subText_     = subText;
        subFontSize_ = subFontSize;
        osdVisible_  = osdVis;
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        ImageCache::instance().pumpUploads(vg, 2);

        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);

        // 1. Official Stremio Theater Logo Left-to-Right Filling Loader tied to REAL Starfish load/buffer progress!
        bool isLoadingNow = (snap_.state == PlaybackState::LOADING || snap_.buffering || snap_.seeking);
        if (isLoadingNow) {
            loaderFade_ = 1.0f;
            float target = std::max(0.08f, std::min(0.98f, snap_.loadProgress));
            if (target < displayedFill_ - 0.35f) {
                // New buffering stall / seek started -> smoothly reset bar to current stage
                displayedFill_ = target;
            } else {
                // Smooth lerp toward real Starfish stage + subtle gentle creep toward next milestone
                float nextCap = std::min(0.97f, target + 0.14f);
                if (displayedFill_ < target) {
                    displayedFill_ += (target - displayedFill_) * 0.14f;
                } else if (displayedFill_ < nextCap) {
                    displayedFill_ += 0.0016f;
                }
            }
        } else if (loaderFade_ > 0.01f) {
            // Playback just started -> glide smoothly to 100% filled and fade cleanly into 4K video!
            displayedFill_ += (1.0f - displayedFill_) * 0.28f;
            if (displayedFill_ > 0.96f) {
                loaderFade_ = std::max(0.0f, loaderFade_ - 0.08f);
            }
        }
        if ((isLoadingNow || loaderFade_ > 0.01f) && snap_.state != PlaybackState::ERROR) {
            drawLogoLoader(vg, x, y, width, height, displayedFill_, loaderFade_);
        }

        // 2. Error Layer (.error-layer-RCEZC)
        if (snap_.state == PlaybackState::ERROR) {
            nvgBeginPath(vg);
            nvgRect(vg, x, y, width, height);
            nvgFillColor(vg, nvgRGBA(0, 0, 0, 235));
            nvgFill(vg);

            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 26.0f);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, colors::kWhite90);
            std::string errHdr = tr("PLAYER_PLAYBACK_ERROR_UNKNOWN", "Playback Error");
            nvgText(vg, x + width * 0.5f, y + height * 0.45f, errHdr.c_str(), nullptr);

            nvgFontSize(vg, 16.0f);
            nvgFillColor(vg, colors::kTextSecondary);
            std::string err = snap_.errorMessage.empty() ? "Could not load stream" : snap_.errorMessage;
            nvgTextBox(vg, x + width * 0.15f, y + height * 0.52f, width * 0.70f, err.c_str(), nullptr);
        }

        // 3. Cinema Subtitles — respects user Settings (font size, text color, outline color, background)
        if (!subText_.empty() && snap_.state != PlaybackState::ERROR) {
            drawSubtitles(vg, x, y, width, height);
        }

        // 4. Exact stremio-theater OSD Chrome (.stream-info-layer + soft vignette shadows + time labels)
        if (osdVisible_ && snap_.state != PlaybackState::ERROR) {
            drawOsdChrome(vg, x, y, width, height);
        }

        // 5. Technical Statistics Overlay (toggleable via Blue key or Player Settings -> Statistics!)
        if (owner_->showStatsHud_ && snap_.state != PlaybackState::ERROR) {
            drawStatsHud(vg, x, y);
        }

        nvgRestore(vg);

        if (owner_->osdContainer_) {
            owner_->osdContainer_->setVisibility(osdVisible_ ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
        }
        brls::Box::draw(vg, x, y, width, height, style, ctx);
    }

private:
    void drawStatsHud(NVGcontext* vg, float x, float y) {
        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);
        float px = x + 44.0f;
        float py = y + 32.0f;
        float pw = 420.0f;
        float ph = 204.0f;

        nvgBeginPath(vg);
        nvgRoundedRect(vg, px, py, pw, ph, 10.0f);
        nvgFillColor(vg, nvgRGBA(16, 15, 28, 215));
        nvgFill(vg);
        nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 48));
        nvgStrokeWidth(vg, 1.0f);
        nvgStroke(vg);

        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgFontSize(vg, 14.5f);
        nvgFillColor(vg, colors::kGreen);
        nvgText(vg, px + 16.0f, py + 12.0f, tr("PLAYER_STATISTICS", "Statistics").c_str(), nullptr);

        std::string subInfo, hashInfo;
        {
            std::lock_guard<std::mutex> lk(owner_->subMutex_);
            char sb[96];
            std::snprintf(sb, sizeof(sb), "%s (%+.2fs)", owner_->activeSubLabel_.c_str(), owner_->subOffsetMs_ / 1000.0);
            subInfo  = sb;
            hashInfo = owner_->computedVideoHash_;
        }
        std::string audioInfo = snap_.audioCodec.empty() ? "-" : snap_.audioCodec;
        if (snap_.activeAudioTrack >= 0 && snap_.activeAudioTrack < static_cast<int>(snap_.audioTracks.size())) {
            audioInfo = snap_.audioTracks[snap_.activeAudioTrack].label;
        }
        char speedBuf[16];
        std::snprintf(speedBuf, sizeof(speedBuf), "%.2gx", snap_.playRate);
        char resBuf[64];
        std::snprintf(resBuf, sizeof(resBuf), "%dx%d  %s  %s",
                      snap_.videoWidth, snap_.videoHeight,
                      snap_.videoCodec.c_str(), snap_.hdrType.c_str());

        const std::vector<std::pair<std::string, std::string>> rows = {
            {"Video",      resBuf},
            {"Audio",      audioInfo},
            {"Scale/Rate", AppSettings::videoScaleLabel(snap_.videoScaleMode) + "  •  " + speedBuf},
            {"Subtitles",  subInfo},
            {"Source",     owner_->stream_.addonName.empty() ? "Direct" : owner_->stream_.addonName},
            {"VideoHash",  hashInfo.empty() ? "-" : hashInfo},
        };

        float ry = py + 38.0f;
        for (const auto& kv : rows) {
            nvgFontSize(vg, 13.0f);
            nvgFillColor(vg, colors::kTextMuted);
            nvgText(vg, px + 16.0f, ry, kv.first.c_str(), nullptr);
            nvgFillColor(vg, colors::kWhite90);
            nvgText(vg, px + 112.0f, ry, kv.second.c_str(), nullptr);
            ry += 25.0f;
        }
        nvgRestore(vg);
    }
    // Iconic Stremio Theater loading effect tied directly to Starfish's REAL load & buffer progress:
    // Title logo starts semi-transparent (22% ghost) and fills LEFT -> RIGHT as the video loads/buffers!
    void drawLogoLoader(NVGcontext* vg, float x, float y, float width, float height,
                        float fillFrac, float masterAlpha) {
        nvgSave(vg);

        // On initial LOADING (before video frames appear), show subtle dimmed show artwork over deep canvas
        if (snap_.state == PlaybackState::LOADING) {
            nvgBeginPath(vg);
            nvgRect(vg, x, y, width, height);
            nvgFillColor(vg, nvgRGBA(0x16, 0x15, 0x23, static_cast<unsigned char>(255 * masterAlpha)));
            nvgFill(vg);

            std::string bgUrl = owner_->meta_.bestBackdrop();
            if (!bgUrl.empty()) {
                int bgTex = ImageCache::instance().getOrRequest(bgUrl, 1248, 594, false);
                if (bgTex > 0) {
                    NVGpaint bp = nvgImagePattern(vg, x, y, width, height, 0.0f, bgTex, 0.20f * masterAlpha);
                    nvgBeginPath(vg);
                    nvgRect(vg, x, y, width, height);
                    nvgFillPaint(vg, bp);
                    nvgFill(vg);
                }
            }
        }

        fillFrac = std::max(0.0f, std::min(1.0f, fillFrac));

        float cx = x + width * 0.5f;
        float cy = y + height * 0.45f;

        std::string logoUrl = owner_->meta_.bestLogo();
        int logoTex = logoUrl.empty() ? 0 : ImageCache::instance().getOrRequest(logoUrl, 960, 400);

        if (logoTex > 0) {
            int lw = 0, lh = 0;
            nvgImageSize(vg, logoTex, &lw, &lh);
            float maxW = 460.0f;
            float maxH = 155.0f;
            float sc   = std::min(maxW / std::max(1, lw), maxH / std::max(1, lh));
            float dw   = lw * sc;
            float dh   = lh * sc;
            float lx   = cx - dw * 0.5f;
            float ly   = cy - dh * 0.5f;

            // Pass 1: Ghost semi-transparent base logo (22% opacity)
            NVGpaint ghostP = nvgImagePattern(vg, lx, ly, dw, dh, 0.0f, logoTex, 0.22f * masterAlpha);
            nvgBeginPath(vg);
            nvgRect(vg, lx, ly, dw, dh);
            nvgFillPaint(vg, ghostP);
            nvgFill(vg);

            // Pass 2: Full-brightness logo clipped smoothly from LEFT -> RIGHT by real buffering progress!
            if (fillFrac > 0.005f) {
                nvgSave(vg);
                nvgIntersectScissor(vg, lx, ly, dw * fillFrac, dh);
                NVGpaint fullP = nvgImagePattern(vg, lx, ly, dw, dh, 0.0f, logoTex, masterAlpha);
                nvgBeginPath(vg);
                nvgRect(vg, lx, ly, dw, dh);
                nvgFillPaint(vg, fullP);
                nvgFill(vg);
                nvgRestore(vg);
            }
        } else if (!owner_->meta_.name.empty()) {
            // Fallback when title has no PNG logo: exact same ghost -> bright left-to-right fill on title text!
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 44.0f);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            float bounds[4] = {0};
            nvgTextBounds(vg, cx, cy, owner_->meta_.name.c_str(), nullptr, bounds);
            float tw = std::max(10.0f, bounds[2] - bounds[0]);

            nvgFillColor(vg, nvgRGBA(255, 255, 255, static_cast<unsigned char>(58 * masterAlpha)));
            nvgText(vg, cx, cy, owner_->meta_.name.c_str(), nullptr);

            if (fillFrac > 0.005f) {
                nvgSave(vg);
                nvgIntersectScissor(vg, bounds[0], bounds[1] - 8.0f, tw * fillFrac, (bounds[3] - bounds[1]) + 16.0f);
                nvgFillColor(vg, nvgRGBA(255, 255, 255, static_cast<unsigned char>(255 * masterAlpha)));
                nvgText(vg, cx, cy, owner_->meta_.name.c_str(), nullptr);
                nvgRestore(vg);
            }
        } else {
            nvgGlobalAlpha(vg, (0.25f + 0.75f * fillFrac) * masterAlpha);
            drawStremioLogoMark(vg, cx, cy, 68.0f);
            nvgGlobalAlpha(vg, 1.0f);
        }

        nvgRestore(vg);
    }

    void drawSubtitles(NVGcontext* vg, float x, float y, float width, float height) {
        auto cfg      = AppSettings::instance().get();
        NVGcolor txtC = AppSettings::textColorValue(cfg.subTextColor);
        NVGcolor outC = AppSettings::outlineColorValue(cfg.subOutlineColor);
        NVGcolor bgC  = AppSettings::bgColorValue(cfg.subBgColor, cfg.subBgOpacity);

        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, subFontSize_);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);

        std::vector<std::string> lines;
        std::istringstream iss(subText_);
        std::string ln;
        while (std::getline(iss, ln)) {
            if (!ln.empty()) lines.push_back(ln);
        }
        if (lines.empty()) return;

        float lineH   = subFontSize_ * 1.24f;
        float posPx   = std::max(20.0f, std::min(220.0f, height * (static_cast<float>(cfg.subVerticalPos) / 100.0f)));
        float baseY   = y + height - (osdVisible_ ? std::max(215.0f, posPx + 140.0f) : posPx);
        float centerX = x + width * 0.5f;

        static const float kOffsets[8][2] = {
            {-1.8f, 0.0f}, {1.8f, 0.0f}, {0.0f, -1.8f}, {0.0f, 1.8f},
            {-1.4f, -1.4f}, {1.4f, -1.4f}, {-1.4f, 1.4f}, {1.4f, 1.4f}
        };

        for (int i = static_cast<int>(lines.size()) - 1; i >= 0; --i) {
            float ly        = baseY - static_cast<float>(static_cast<int>(lines.size()) - 1 - i) * lineH;
            const char* txt = lines[i].c_str();

            if (bgC.a > 0.01f) {
                float tb[4] = {0};
                nvgTextBounds(vg, centerX, ly, txt, nullptr, tb);
                nvgBeginPath(vg);
                nvgRoundedRect(vg, tb[0] - 12.0f, tb[1] - 4.0f,
                               (tb[2] - tb[0]) + 24.0f, (tb[3] - tb[1]) + 8.0f, 6.0f);
                nvgFillColor(vg, bgC);
                nvgFill(vg);
            }

            // Soft cinema drop shadow + configurable outline
            if (outC.a > 0.01f) {
                nvgFillColor(vg, nvgRGBA(0, 0, 0, 185));
                nvgText(vg, centerX, ly + 2.8f, txt, nullptr);

                nvgFillColor(vg, outC);
                for (const auto& off : kOffsets) {
                    nvgText(vg, centerX + off[0], ly + off[1], txt, nullptr);
                }
            }

            // Subtitle text in configured color
            nvgFillColor(vg, txtC);
            nvgText(vg, centerX, ly, txt, nullptr);
        }
    }

    void drawOsdChrome(NVGcontext* vg, float x, float y, float width, float height) {
        // Soft bottom theater shadow (.control-bar-layer-m2jto:before)
        float botH = 270.0f;
        NVGpaint botGrad = nvgLinearGradient(
            vg, x, y + height - botH, x, y + height,
            nvgRGBA(0, 0, 0, 0), nvgRGBA(0, 0, 0, 225));
        nvgBeginPath(vg);
        nvgRect(vg, x, y + height - botH, width, botH);
        nvgFillPaint(vg, botGrad);
        nvgFill(vg);

        // Exact .stream-info-layer-w3VZN (above seek bar, left aligned at x + 48!)
        float infoX = x + 48.0f;
        float infoY = y + height - 188.0f;

        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, 26.0f);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgFillColor(vg, colors::kWhite90);
        nvgText(vg, infoX, infoY, owner_->meta_.name.c_str(), nullptr);

        // Year inline right next to title (.stream-year-GWt9a)
        if (!owner_->meta_.releaseInfo.empty()) {
            float tb[4] = {0};
            nvgTextBounds(vg, infoX, infoY, owner_->meta_.name.c_str(), nullptr, tb);
            nvgFontSize(vg, 21.0f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 165));
            nvgText(vg, tb[2] + 12.0f, infoY + 4.0f, owner_->meta_.releaseInfo.c_str(), nullptr);
        }

        // Episode subtitle (.stream-video-title-Rkodl: hsla(0,0%,100%,0.5))
        std::string epLine;
        if (owner_->videoId_ != owner_->meta_.id && !owner_->videoId_.empty()) {
            auto c1 = owner_->videoId_.find(':');
            if (c1 != std::string::npos) {
                auto c2 = owner_->videoId_.find(':', c1 + 1);
                if (c2 != std::string::npos) {
                    epLine = "S" + owner_->videoId_.substr(c1 + 1, c2 - c1 - 1) +
                             " E" + owner_->videoId_.substr(c2 + 1);
                }
            }
            for (const auto& ep : owner_->meta_.videos) {
                if (ep.id == owner_->videoId_ && !ep.title.empty()) {
                    epLine += "   -   " + ep.title;
                    break;
                }
            }
        }
        if (!epLine.empty()) {
            nvgFontSize(vg, 17.5f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 130));
            nvgText(vg, infoX, infoY + 34.0f, epLine.c_str(), nullptr);
        }

        // Top-right Wall Clock & "Ends at HH:MM" when showPlayerClock is enabled
        if (AppSettings::instance().get().showPlayerClock) {
            std::time_t nowT = std::time(nullptr);
            std::string clockStr = formatClockTime(nowT);
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 22.0f);
            nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
            nvgFillColor(vg, colors::kWhite90);
            nvgText(vg, x + width - 48.0f, y + 30.0f, clockStr.c_str(), nullptr);

            if (snap_.durationMs > snap_.positionMs && snap_.durationMs > 0) {
                double rate = std::max(0.25, static_cast<double>(snap_.playRate));
                int64_t remSec = static_cast<int64_t>(((snap_.durationMs - snap_.positionMs) / 1000.0) / rate);
                std::string endsStr = tr("PLAYER_CLOCK_ENDS_AT", "Ends at %s");
                auto pos = endsStr.find("%s");
                if (pos != std::string::npos) endsStr.replace(pos, 2, formatClockTime(nowT + remSec));
                else endsStr += " " + formatClockTime(nowT + remSec);
                nvgFontSize(vg, 13.5f);
                nvgFillColor(vg, nvgRGBA(255, 255, 255, 160));
                nvgText(vg, x + width - 48.0f, y + 58.0f, endsStr.c_str(), nullptr);
            }
        }

        // Subtle right-side hardware badge ("4K • HDR10 • HEVC • AAC • 1.25x") aligned with title
        std::string badge = buildQualityBadge(snap_);
        if (std::fabs(snap_.playRate - 1.0f) > 0.02f) {
            char rbuf[16];
            std::snprintf(rbuf, sizeof(rbuf), "%.2gx", snap_.playRate);
            if (!badge.empty()) badge += "  •  ";
            badge += rbuf;
        }
        if (!badge.empty()) {
            nvgFontSize(vg, 13.5f);
            nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 145));
            nvgText(vg, x + width - 48.0f, infoY + 10.0f, badge.c_str(), nullptr);
        }

        // Time labels (.time-labels-container-ZA1Ho: pure white elapsed / duration right above seek bar!)
        float timeY = y + height - 118.0f;
        nvgFontSize(vg, 15.0f);
        nvgFillColor(vg, colors::kWhite);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM);
        nvgText(vg, infoX, timeY, formatTimeMs(snap_.positionMs).c_str(), nullptr);

        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BOTTOM);
        std::string totalStr = (snap_.durationMs > 0) ? formatTimeMs(snap_.durationMs) : "--:--";
        nvgText(vg, x + width - 48.0f, timeY, totalStr.c_str(), nullptr);
    }

    PlayerActivity* owner_ = nullptr;
    PlayerSnapshot snap_;
    std::string subText_;
    float subFontSize_   = 30.0f;
    bool osdVisible_     = true;
    float displayedFill_ = 0.08f;
    float loaderFade_    = 1.0f;
};

static std::mutex gActivePlayerMtx;
static PlayerActivity* gActivePlayer = nullptr;

PlayerActivity::PlayerActivity(const MetaItem& meta, std::string videoId, const StreamItem& stream)
    : meta_(meta), videoId_(std::move(videoId)), stream_(stream) {}

PlayerActivity::~PlayerActivity() {
    alive_->store(false);
    {
        std::lock_guard<std::mutex> lk(gActivePlayerMtx);
        if (gActivePlayer == this) gActivePlayer = nullptr;
    }
    if (!closed_) {
        closed_ = true;
        syncProgressAsync(true);
        player_.close();
        brls::Theme::getDarkTheme().addColor("brls/clear", colors::kBgDeep);
    }
    brls::Application::getRunLoopEvent()->unsubscribe(loopSub_);
}

ActivePlayerState PlayerActivity::getActiveState() {
    ActivePlayerState out;
    std::lock_guard<std::mutex> lk(gActivePlayerMtx);
    PlayerActivity* self = gActivePlayer;
    if (!self || !self->alive_->load() || self->closed_) return out;

    out.active  = true;
    out.id      = self->meta_.id;
    out.type    = self->meta_.type;
    out.videoId = self->videoId_;
    out.title   = self->meta_.name;
    out.snap    = self->player_.snapshot();
    {
        std::lock_guard<std::mutex> slk(self->subMutex_);
        out.activeSubtitle          = self->activeSubLabel_;
        out.subtitleDelayMs         = self->subOffsetMs_;
        out.availableSubtitlesCount = self->availableSubs_.size();
    }
    {
        std::lock_guard<std::mutex> klk(self->skipMutex_);
        out.hasSkipSegment  = self->hasActiveSkip_;
        out.skipSegmentType = self->activeSkipSeg_.type;
    }
    out.hasNextEpisode = self->hasNextEpisode_;
    if (self->hasNextEpisode_) out.nextEpisodeId = self->nextEpisode_.id;
    return out;
}

bool PlayerActivity::executeRemoteCommand(const std::string& action,
                                          const std::string& strArg,
                                          int64_t numArg,
                                          double dblArg,
                                          std::string* outMessage) {
    PlayerActivity* self = nullptr;
    std::shared_ptr<std::atomic<bool>> alive;
    {
        std::lock_guard<std::mutex> lk(gActivePlayerMtx);
        if (!gActivePlayer || !gActivePlayer->alive_->load() || gActivePlayer->closed_) {
            if (outMessage) *outMessage = "No active player";
            return false;
        }
        self  = gActivePlayer;
        alive = self->alive_;
    }

    auto setMsg = [&](const std::string& m) {
        if (outMessage) *outMessage = m;
    };

    if (action == "pause") {
        brls::sync([self, alive]() {
            if (!alive->load() || self->closed_) return;
            self->player_.pause();
            self->wakeOsd();
        });
        setMsg("paused");
        return true;
    }
    if (action == "resume" || action == "play") {
        brls::sync([self, alive]() {
            if (!alive->load() || self->closed_) return;
            self->player_.play();
            self->wakeOsd();
        });
        setMsg("resumed");
        return true;
    }
    if (action == "toggle_pause") {
        brls::sync([self, alive]() {
            if (!alive->load() || self->closed_) return;
            self->player_.togglePlayPause();
            self->wakeOsd();
        });
        setMsg("toggled");
        return true;
    }
    if (action == "stop" || action == "close" || action == "back") {
        brls::sync([self, alive]() {
            if (!alive->load() || self->closed_) return;
            self->syncProgressAsync(true);
            brls::Application::popActivity();
        });
        setMsg("stopped");
        return true;
    }
    if (action == "seek_delta") {
        brls::sync([self, alive, numArg]() {
            if (!alive->load() || self->closed_) return;
            self->scrubbing_ = false;
            self->player_.seekRelative(numArg);
            self->wakeOsd();
        });
        setMsg("seeked relative");
        return true;
    }
    if (action == "seek_to") {
        brls::sync([self, alive, numArg]() {
            if (!alive->load() || self->closed_) return;
            self->scrubbing_ = false;
            self->player_.seekTo(std::max<int64_t>(0, numArg));
            self->wakeOsd();
        });
        setMsg("seeked absolute");
        return true;
    }
    if (action == "skip_intro") {
        int64_t targetEnd = -1;
        {
            std::lock_guard<std::mutex> klk(self->skipMutex_);
            if (self->hasActiveSkip_) targetEnd = self->activeSkipSeg_.endMs;
            else if (!self->skipSegments_.empty()) targetEnd = self->skipSegments_[0].endMs;
        }
        if (targetEnd <= 0) {
            setMsg("No intro/outro segment available");
            return false;
        }
        brls::sync([self, alive, targetEnd]() {
            if (!alive->load() || self->closed_) return;
            self->player_.seekTo(targetEnd);
            self->skipDismissed_ = true;
            if (self->skipOverlay_) self->skipOverlay_->setVisibility(brls::Visibility::GONE);
            brls::Application::notify(tr("PLAYER_SKIP_INTRO", "Skipped Intro"));
        });
        setMsg("skipped intro");
        return true;
    }
    if (action == "next_episode") {
        if (!self->hasNextEpisode_) {
            setMsg("No next episode available");
            return false;
        }
        brls::sync([self, alive]() {
            if (!alive->load() || self->closed_) return;
            self->launchNextEpisode();
        });
        setMsg("launching next episode");
        return true;
    }
    if (action == "audio") {
        auto snap = self->player_.snapshot();
        int pickIdx = -1;
        if (!strArg.empty()) {
            std::string want = strArg;
            for (char& c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            auto matchLang = [&](const std::string& hay) {
                std::string h = hay;
                for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (h.find(want) != std::string::npos) return true;
                if ((want == "por" || want == "pt" || want == "pob" || want == "pt-br" || want == "dublado") &&
                    (h.find("por") != std::string::npos || h.find("pt") != std::string::npos || h.find("portug") != std::string::npos))
                    return true;
                if ((want == "eng" || want == "en" || want == "original") &&
                    (h.find("eng") != std::string::npos || h.find("en") != std::string::npos))
                    return true;
                return false;
            };
            for (const auto& t : snap.audioTracks) {
                if (matchLang(t.language) || matchLang(t.label)) {
                    pickIdx = t.index;
                    break;
                }
            }
        } else if (numArg >= 0 && numArg < static_cast<int64_t>(snap.audioTracks.size())) {
            pickIdx = snap.audioTracks[static_cast<size_t>(numArg)].index;
        }
        if (pickIdx < 0) {
            setMsg("Matching audio track not found");
            return false;
        }
        brls::sync([self, alive, pickIdx]() {
            if (!alive->load() || self->closed_) return;
            self->player_.selectAudioTrack(pickIdx);
            brls::Application::notify("Audio track switched");
        });
        setMsg("audio track selected");
        return true;
    }
    if (action == "subtitle") {
        if (strArg == "off" || strArg == "none") {
            brls::sync([self, alive]() {
                if (!alive->load() || self->closed_) return;
                std::lock_guard<std::mutex> slk(self->subMutex_);
                self->activeSubIdx_ = -1;
                self->activeSubTrack_.clear();
                self->activeSubLabel_ = tr("OFF", "Off");
                brls::Application::notify(tr("PLAYER_SUBTITLES_DISABLED", "Subtitles disabled"));
            });
            setMsg("subtitles disabled");
            return true;
        }
        int pickIdx = -1;
        {
            std::lock_guard<std::mutex> slk(self->subMutex_);
            if (!strArg.empty()) {
                std::string want = strArg;
                for (char& c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                for (size_t i = 0; i < self->availableSubs_.size(); ++i) {
                    std::string l = self->availableSubs_[i].lang;
                    for (char& c : l) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (l == want || l.find(want) != std::string::npos ||
                        ((want == "pob" || want == "pt" || want == "pt-br" || want == "por") &&
                         (l == "pob" || l == "por" || l == "pt-br" || l == "pt"))) {
                        pickIdx = static_cast<int>(i);
                        break;
                    }
                }
            } else if (numArg >= 0 && numArg < static_cast<int64_t>(self->availableSubs_.size())) {
                pickIdx = static_cast<int>(numArg);
            }
        }
        if (pickIdx < 0) {
            setMsg("Matching subtitle not found");
            return false;
        }
        brls::sync([self, alive, pickIdx]() {
            if (!alive->load() || self->closed_) return;
            self->loadSubtitleIndexAsync(pickIdx, true);
        });
        setMsg("subtitle loading");
        return true;
    }
    if (action == "subtitle_delay") {
        brls::sync([self, alive, strArg, numArg]() {
            if (!alive->load() || self->closed_) return;
            int64_t curOff = 0;
            {
                std::lock_guard<std::mutex> slk(self->subMutex_);
                if (strArg == "absolute") self->subOffsetMs_ = numArg;
                else self->subOffsetMs_ += numArg;
                curOff = self->subOffsetMs_;
            }
            char b[48];
            std::snprintf(b, sizeof(b), "Subtitles: %+.2fs", curOff / 1000.0);
            brls::Application::notify(b);
        });
        setMsg("subtitle delay updated");
        return true;
    }
    if (action == "speed") {
        float rate = std::max(0.5f, std::min(2.0f, static_cast<float>(dblArg)));
        brls::sync([self, alive, rate]() {
            if (!alive->load() || self->closed_) return;
            self->player_.setPlayRate(rate);
            char b[32];
            std::snprintf(b, sizeof(b), "Speed: %.2gx", rate);
            brls::Application::notify(b);
        });
        setMsg("playback speed updated");
        return true;
    }
    if (action == "scale") {
        std::string mode = (strArg == "crop" || strArg == "stretch" || strArg == "original") ? strArg : "fit";
        brls::sync([self, alive, mode]() {
            if (!alive->load() || self->closed_) return;
            self->player_.setVideoScaleMode(mode);
            auto c = AppSettings::instance().get();
            c.videoScaleMode = mode;
            AppSettings::instance().update(c);
            brls::Application::notify(AppSettings::videoScaleLabel(mode));
        });
        setMsg("video scale updated");
        return true;
    }
    if (action == "stats") {
        brls::sync([self, alive, numArg]() {
            if (!alive->load() || self->closed_) return;
            self->showStatsHud_ = (numArg >= 0) ? (numArg > 0) : !self->showStatsHud_;
        });
        setMsg("stats toggled");
        return true;
    }
    if (action == "osd") {
        brls::sync([self, alive]() {
            if (!alive->load() || self->closed_) return;
            self->wakeOsd();
        });
        setMsg("osd shown");
        return true;
    }

    setMsg("Unknown player action: " + action);
    return false;
}

void PlayerActivity::wakeOsd() {
    osdVisible_    = true;
    lastInputTime_ = std::chrono::steady_clock::now();
}

void PlayerActivity::hideOsd() {
    if (drawerOpen_) return;
    osdVisible_ = false;
}

void PlayerActivity::closeDrawer() {
    drawerOpen_    = false;
    subDrawerOpen_ = false;
    if (playBtn_) {
        brls::Application::giveFocus(playBtn_);
    }
    if (drawerHost_) {
        drawerHost_->clearViews();
        drawerHost_->setVisibility(brls::Visibility::GONE);
    }
    wakeOsd();
}

void PlayerActivity::queueScrubDelta(int64_t deltaMs) {
    wakeOsd();
    auto snap = player_.snapshot();
    if (!scrubbing_) {
        scrubTargetMs_ = snap.positionMs;
        scrubbing_     = true;
    }
    scrubTargetMs_ += deltaMs;
    if (scrubTargetMs_ < 0) scrubTargetMs_ = 0;
    if (snap.durationMs > 0 && scrubTargetMs_ > snap.durationMs - 1000) {
        scrubTargetMs_ = std::max<int64_t>(0, snap.durationMs - 1000);
    }
    lastScrubTime_ = std::chrono::steady_clock::now();
}

void PlayerActivity::commitPendingScrub() {
    if (!scrubbing_) return;
    scrubbing_ = false;
    player_.seekTo(scrubTargetMs_);
}

brls::View* PlayerActivity::createContentView() {
    canvas_ = new PlayerCanvas(this);

    // ── Exact stremio-theater .control-bar-container-xsWA7 (Seekbar + Icon-only Controls) ──
    osdContainer_ = new brls::Box(brls::Axis::COLUMN);
    osdContainer_->setWidthPercentage(100);
    osdContainer_->setPadding(0, 48, 22, 48);

    auto onFocusWake = [this]() { wakeOsd(); };

    // 1. Focusable Seek Bar (.seek-bar-I7WeY) with buttery 60fps debounced scrubbing & Magic Remote click-to-seek!
    seekSlider_ = new SeekSliderView(
        onFocusWake,
        [this](int64_t deltaMs) { queueScrubDelta(deltaMs); },
        [this]() {
            wakeOsd();
            if (scrubbing_) {
                commitPendingScrub();
            } else {
                player_.togglePlayPause();
            }
        },
        [this](int64_t targetMs) {
            wakeOsd();
            scrubbing_ = false;
            player_.seekTo(targetMs);
        });
    osdContainer_->addView(seekSlider_);

    // 2. Icon-Only Control Row (.bottom-controls-container-la2pA)
    auto* btnRow = new brls::Box(brls::Axis::ROW);
    btnRow->setWidthPercentage(100);
    btnRow->setHeight(54);
    btnRow->setAlignItems(brls::AlignItems::CENTER);

    playBtn_ = new IconControlBtn(PlayerIcon::PAUSE, [this]() {
        wakeOsd();
        player_.togglePlayPause();
    }, onFocusWake);

    auto* rwBtn = new IconControlBtn(PlayerIcon::REWIND, [this]() {
        int64_t step = static_cast<int64_t>(AppSettings::instance().get().seekDurationSec) * 1000;
        queueScrubDelta(-step);
    }, onFocusWake);

    auto* ffBtn = new IconControlBtn(PlayerIcon::FORWARD, [this]() {
        int64_t step = static_cast<int64_t>(AppSettings::instance().get().seekDurationSec) * 1000;
        queueScrubDelta(step);
    }, onFocusWake);

    auto* spacer = new brls::Box();
    spacer->setGrow(1.0f);

    subBtn_ = new IconControlBtn(PlayerIcon::SUBTITLES, [this]() {
        wakeOsd();
        openSubtitlePicker();
    }, onFocusWake);

    audioBtn_ = new IconControlBtn(PlayerIcon::AUDIO, [this]() {
        wakeOsd();
        openAudioPicker();
    }, onFocusWake);

    if (meta_.type == "series" && !meta_.videos.empty()) {
        episodesBtn_ = new IconControlBtn(PlayerIcon::EPISODES, [this]() {
            wakeOsd();
            openEpisodesDrawer();
        }, onFocusWake);
    }

    settingsBtn_ = new IconControlBtn(PlayerIcon::SETTINGS, [this]() {
        wakeOsd();
        openPlayerSettingsDrawer();
    }, onFocusWake);
    settingsBtn_->setMargins(0, 0, 0, 0);

    btnRow->addView(playBtn_);
    btnRow->addView(rwBtn);
    btnRow->addView(ffBtn);
    btnRow->addView(spacer);
    btnRow->addView(subBtn_);
    btnRow->addView(audioBtn_);
    if (episodesBtn_) btnRow->addView(episodesBtn_);
    btnRow->addView(settingsBtn_);
    osdContainer_->addView(btnRow);
    canvas_->addView(osdContainer_);

    // ── Floating Skip Intro / Outro Button (Netflix / Stremio Theater style, 100% D-pad & Magic Remote accessible!) ──
    skipOverlay_ = new brls::Box(brls::Axis::ROW);
    skipOverlay_->setPositionType(brls::PositionType::ABSOLUTE);
    skipOverlay_->setPositionRight(48);
    skipOverlay_->setPositionBottom(56);
    skipOverlay_->setVisibility(brls::Visibility::GONE);
    skipBtn_ = new FloatingPillBtn(tr("PLAYER_SKIP_INTRO", "Skip Intro"), 236.0f, true, [this]() {
        int64_t target = 0;
        {
            std::lock_guard<std::mutex> lk(skipMutex_);
            if (hasActiveSkip_) target = activeSkipSeg_.endMs;
        }
        if (target > 0) {
            player_.seekTo(target);
            skipDismissed_ = true;
            if (skipOverlay_) skipOverlay_->setVisibility(brls::Visibility::GONE);
            if (playBtn_) brls::Application::giveFocus(playBtn_);
        }
    });
    skipBtn_->setMargins(0, 0, 0, 0);
    // D-pad DOWN from Skip Intro -> wakes OSD & moves straight to seekbar!
    skipBtn_->registerAction("SkipDownToOsd", brls::BUTTON_NAV_DOWN, [this](brls::View*) {
        wakeOsd();
        if (seekSlider_) brls::Application::giveFocus(seekSlider_);
        return true;
    });
    // D-pad UP from Seekbar -> jumps straight up to Skip Intro whenever Skip Intro is visible!
    seekSlider_->registerAction("SeekUpToSkip", brls::BUTTON_NAV_UP, [this](brls::View*) {
        if (skipOverlay_ && skipOverlay_->getVisibility() == brls::Visibility::VISIBLE && skipBtn_) {
            brls::Application::giveFocus(skipBtn_);
            return true;
        }
        if (upNextOverlay_ && upNextOverlay_->getVisibility() == brls::Visibility::VISIBLE && upNextWatch_) {
            brls::Application::giveFocus(upNextWatch_);
            return true;
        }
        return false;
    });
    skipOverlay_->addView(skipBtn_);
    canvas_->addView(skipOverlay_);

    // ── Floating "Up Next / A seguir" Popup Card (bottom-right) ──
    upNextOverlay_ = new brls::Box(brls::Axis::COLUMN);
    upNextOverlay_->setPositionType(brls::PositionType::ABSOLUTE);
    upNextOverlay_->setPositionRight(48);
    upNextOverlay_->setPositionBottom(150);
    upNextOverlay_->setPadding(18, 22, 18, 22);
    upNextOverlay_->setCornerRadius(12);
    upNextOverlay_->setBackgroundColor(nvgRGBA(0x16, 0x15, 0x23, 235));
    upNextOverlay_->setVisibility(brls::Visibility::GONE);
    canvas_->addView(upNextOverlay_);

    // ── Exact .menu-layer-HZFG9 / .settings-menu-container-x3h_K (added AFTER overlays!) ──
    drawerHost_ = new brls::Box(brls::Axis::COLUMN);
    drawerHost_->setPositionType(brls::PositionType::ABSOLUTE);
    drawerHost_->setPositionTop(0);
    drawerHost_->setPositionLeft(0);
    drawerHost_->setWidthPercentage(100);
    drawerHost_->setHeightPercentage(100);
    drawerHost_->setPadding(44, 64, 44, 64);
    drawerHost_->setBackgroundColor(nvgRGBA(0x16, 0x15, 0x23, 238));
    drawerHost_->setAlignItems(brls::AlignItems::CENTER);
    drawerHost_->setVisibility(brls::Visibility::GONE);
    canvas_->addView(drawerHost_);

    // Immersed-mode remote shortcuts (when OSD is hidden)
    canvas_->registerAction("ImmersedOK", brls::BUTTON_A, [this](brls::View*) {
        if (!osdVisible_ && !drawerOpen_) {
            player_.togglePlayPause();
            wakeOsd();
            if (playBtn_) brls::Application::giveFocus(playBtn_);
            return true;
        }
        return false;
    });
    canvas_->registerAction("ImmersedLeft", brls::BUTTON_NAV_LEFT, [this](brls::View*) {
        if (!osdVisible_ && !drawerOpen_) {
            int64_t step = static_cast<int64_t>(AppSettings::instance().get().seekDurationSec) * 1000;
            queueScrubDelta(-step);
            if (seekSlider_) brls::Application::giveFocus(seekSlider_);
            return true;
        }
        return false;
    });
    canvas_->registerAction("ImmersedRight", brls::BUTTON_NAV_RIGHT, [this](brls::View*) {
        if (!osdVisible_ && !drawerOpen_) {
            int64_t step = static_cast<int64_t>(AppSettings::instance().get().seekDurationSec) * 1000;
            queueScrubDelta(step);
            if (seekSlider_) brls::Application::giveFocus(seekSlider_);
            return true;
        }
        return false;
    });
    canvas_->registerAction("ImmersedUp", brls::BUTTON_NAV_UP, [this](brls::View*) {
        if (!osdVisible_ && !drawerOpen_) {
            wakeOsd();
            if (seekSlider_) brls::Application::giveFocus(seekSlider_);
            return true;
        }
        return false;
    });
    canvas_->registerAction("ImmersedDown", brls::BUTTON_NAV_DOWN, [this](brls::View*) {
        if (!osdVisible_ && !drawerOpen_) {
            wakeOsd();
            if (playBtn_) brls::Application::giveFocus(playBtn_);
            return true;
        }
        return false;
    });

    canvas_->registerAction("Seek Back", brls::BUTTON_LB, [this](brls::View*) {
        wakeOsd();
        player_.seekRelative(-30000);
        return true;
    });
    canvas_->registerAction("Seek Fwd", brls::BUTTON_RB, [this](brls::View*) {
        wakeOsd();
        player_.seekRelative(30000);
        return true;
    });
    // LG Magic Remote hardware media keys (Play/Pause, Rewind, FastForward, Green=Skip, Blue=Stats)
    canvas_->registerAction("MediaPlayPause", brls::BUTTON_START, [this](brls::View*) {
        wakeOsd();
        player_.togglePlayPause();
        return true;
    });
    canvas_->registerAction("MediaRewind", brls::BUTTON_LT, [this](brls::View*) {
        int64_t step = static_cast<int64_t>(AppSettings::instance().get().seekDurationSec) * 1000;
        queueScrubDelta(-step);
        return true;
    });
    canvas_->registerAction("MediaFastForward", brls::BUTTON_RT, [this](brls::View*) {
        int64_t step = static_cast<int64_t>(AppSettings::instance().get().seekDurationSec) * 1000;
        queueScrubDelta(step);
        return true;
    });
    canvas_->registerAction("StatsToggle", brls::BUTTON_BACK, [this](brls::View*) {
        showStatsHud_ = !showStatsHud_;
        wakeOsd();
        return true;
    });
    canvas_->registerAction("SkipShortcut", brls::BUTTON_Y, [this](brls::View*) {
        int64_t target = 0;
        {
            std::lock_guard<std::mutex> lk(skipMutex_);
            if (hasActiveSkip_) target = activeSkipSeg_.endMs;
        }
        if (target > 0) {
            player_.seekTo(target);
            return true;
        }
        return false;
    });
    canvas_->registerAction("Play/Pause", brls::BUTTON_X, [this](brls::View*) {
        wakeOsd();
        player_.togglePlayPause();
        return true;
    });
    canvas_->registerAction("Back", brls::BUTTON_B, [this](brls::View*) {
        if (drawerOpen_) {
            closeDrawer();
            return true;
        }
        if (upNextVisible_ && !upNextDismissed_) {
            upNextDismissed_ = true;
            upNextVisible_   = false;
            if (upNextOverlay_) upNextOverlay_->setVisibility(brls::Visibility::GONE);
            if (playBtn_) brls::Application::giveFocus(playBtn_);
            return true;
        }
        if (!osdVisible_ && skipOverlay_ && skipOverlay_->getVisibility() == brls::Visibility::VISIBLE) {
            skipDismissed_ = true;
            skipOverlay_->setVisibility(brls::Visibility::GONE);
            if (playBtn_) brls::Application::giveFocus(playBtn_);
            return true;
        }
        if (osdVisible_ && player_.snapshot().state == PlaybackState::PLAYING) {
            hideOsd();
            return true;
        }
        brls::Application::popActivity();
        return true;
    });

    loopSub_ = brls::Application::getRunLoopEvent()->subscribe([this]() {
        if (!alive_->load() || closed_) return;

        auto snap = player_.snapshot();
        auto now  = std::chrono::steady_clock::now();

        // Commit debounced scrub 350ms after releasing LEFT/RIGHT -> 1 single clean hardware Seek!
        if (scrubbing_) {
            auto sinceScrub = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastScrubTime_).count();
            if (sinceScrub >= 350) {
                commitPendingScrub();
            } else {
                snap.positionMs = scrubTargetMs_;
            }
        }

        // Subtitles are rendered cleanly from hash-matched addon .srt/.vtt tracks (OpenSubtitles v3 etc.)
        // synced to Starfish's exact keyframe-locked stream clock (0ms drift, zero multi-language MKV soup!)

        if (playBtn_) {
            playBtn_->setIcon(snap.state == PlaybackState::PLAYING ? PlayerIcon::PAUSE : PlayerIcon::PLAY);
        }
        if (seekSlider_) {
            seekSlider_->setProgress(snap.positionMs, snap.durationMs);
        }

        if (osdVisible_ && !drawerOpen_ && snap.state == PlaybackState::PLAYING && !snap.buffering) {
            auto idleMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastInputTime_).count();
            if (idleMs > 4500) {
                hideOsd();
            }
        }

        std::string curSub;
        float fontSize = 30.0f;
        bool hasSub    = false;
        {
            std::lock_guard<std::mutex> lock(subMutex_);
            fontSize = subFontSize_;
            if (activeSubIdx_ >= 0 && !activeSubTrack_.empty()) {
                hasSub = true;
                curSub = activeSubTrack_.textAt(snap.positionMs + subOffsetMs_);
            }
        }
        if (subBtn_) subBtn_->setActiveDot(hasSub);

        if (canvas_) {
            canvas_->updateSnapshot(snap, curSub, fontSize, osdVisible_);
        }

        // 1. Skip Intro / Skip Outro dynamic cinema button (auto-focuses when OSD hidden -> 1-click OK!)
        if (skipOverlay_ && skipBtn_ && !drawerOpen_ && snap.state == PlaybackState::PLAYING) {
            bool found = false;
            SkipSegment match{};
            {
                std::lock_guard<std::mutex> lk(skipMutex_);
                for (const auto& seg : skipSegments_) {
                    if (snap.positionMs >= seg.startMs && snap.positionMs < seg.endMs - 1000) {
                        match = seg;
                        found = true;
                        break;
                    }
                }
                hasActiveSkip_ = found;
                if (found) activeSkipSeg_ = match;
            }
            if (!found) {
                skipDismissed_ = false; // Reset dismissal when leaving segment so outro works too!
            }
            if (found && !skipDismissed_ && !upNextVisible_) {
                std::string lbl = (match.type == "outro")
                                      ? tr("PLAYER_SKIP_OUTRO", "Skip Outro")
                                      : tr("PLAYER_SKIP_INTRO", "Skip Intro");
                skipBtn_->setLabel(lbl);
                // Cleanly float at bottom-right corner when OSD hidden, rise above OSD when visible!
                static int lastSkipBottom = -1;
                int wantBottom = osdVisible_ ? 204 : 56;
                if (wantBottom != lastSkipBottom) {
                    lastSkipBottom = wantBottom;
                    skipOverlay_->setPositionBottom(static_cast<float>(wantBottom));
                }
                bool justAppeared = (skipOverlay_->getVisibility() != brls::Visibility::VISIBLE);
                if (justAppeared) {
                    skipOverlay_->setPositionBottom(static_cast<float>(wantBottom));
                    skipOverlay_->setVisibility(brls::Visibility::VISIBLE);
                }
                // When OSD is hidden, auto-focus Skip Intro so user can press OK immediately!
                if (!osdVisible_ && brls::Application::getCurrentFocus() != skipBtn_) {
                    brls::Application::giveFocus(skipBtn_);
                }
            } else if (skipOverlay_->getVisibility() == brls::Visibility::VISIBLE) {
                skipOverlay_->setVisibility(brls::Visibility::GONE);
                if (brls::Application::getCurrentFocus() == skipBtn_ && playBtn_) {
                    brls::Application::giveFocus(playBtn_);
                }
            }
        }

        // 2. Auto-Play Next Episode + "Up Next / A seguir" Popup + BingeGroup prefetch
        auto cfg = AppSettings::instance().get();
        if (cfg.autoPlayNext && hasNextEpisode_ && !upNextLaunching_ && snap.durationMs > 60000) {
            int64_t remMs = snap.durationMs - snap.positionMs;
            int64_t popupMs = static_cast<int64_t>(cfg.nextVideoPopupSec) * 1000;
            // Prefetch next episode streams 75s before end so transition is INSTANT!
            if (!nextPrefetchDone_ && remMs <= std::max<int64_t>(75000, popupMs + 15000)) {
                nextPrefetchDone_ = true;
                prefetchNextEpisodeAsync();
            }
            if (popupMs > 0 && !upNextDismissed_ && !upNextVisible_ && !drawerOpen_ &&
                remMs <= popupMs && remMs > 1000 && snap.state == PlaybackState::PLAYING) {
                upNextVisible_ = true;
                if (upNextOverlay_) {
                    upNextOverlay_->clearViews();
                    auto* tag = new brls::Label();
                    tag->setText(tr("PLAYER_NEXT_VIDEO_TITLE", "Up Next"));
                    tag->setFontSize(13.0f);
                    tag->setTextColor(colors::kGreen);
                    tag->setMargins(0, 0, 4, 0);
                    upNextOverlay_->addView(tag);

                    auto* ttl = new brls::Label();
                    std::string epStr = "S" + std::to_string(nextEpisode_.season) +
                                        " E" + std::to_string(nextEpisode_.episode);
                    if (!nextEpisode_.title.empty()) epStr += "  •  " + nextEpisode_.title;
                    ttl->setText(epStr);
                    ttl->setFontSize(17.5f);
                    ttl->setTextColor(colors::kWhite);
                    ttl->setMaxWidth(360);
                    ttl->setMargins(0, 0, 14, 0);
                    upNextOverlay_->addView(ttl);

                    auto* row = new brls::Box(brls::Axis::ROW);
                    upNextWatch_ = new FloatingPillBtn(tr("PLAYER_NEXT_VIDEO_BUTTON_WATCH", "Watch"), 172.0f, true, [this]() {
                        launchNextEpisode();
                    });
                    auto* dismissBtn = new FloatingPillBtn(tr("PLAYER_NEXT_VIDEO_BUTTON_DISMISS", "Dismiss"), 148.0f, false, [this]() {
                        upNextDismissed_ = true;
                        upNextVisible_   = false;
                        if (upNextOverlay_) upNextOverlay_->setVisibility(brls::Visibility::GONE);
                        if (playBtn_) brls::Application::giveFocus(playBtn_);
                    });
                    dismissBtn->setMargins(0, 0, 0, 0);
                    row->addView(upNextWatch_);
                    row->addView(dismissBtn);
                    upNextOverlay_->addView(row);
                    upNextOverlay_->setPositionBottom(osdVisible_ ? 204.0f : 56.0f);
                    upNextOverlay_->setVisibility(brls::Visibility::VISIBLE);
                    brls::Application::giveFocus(upNextWatch_);
                }
            }
            if (snap.state == PlaybackState::ENDED && !upNextDismissed_) {
                launchNextEpisode();
            }
        }

        auto sinceSync = std::chrono::duration_cast<std::chrono::seconds>(now - lastSyncTime_).count();
        if (sinceSync >= 30 && snap.state == PlaybackState::PLAYING && snap.positionMs > 10000) {
            lastSyncTime_ = now;
            syncProgressAsync(false);
        }
    });

    return canvas_;
}

void PlayerActivity::willAppear(bool resetState) {
    brls::Activity::willAppear(resetState);
    {
        std::lock_guard<std::mutex> lk(gActivePlayerMtx);
        gActivePlayer = this;
    }
    brls::Theme::getDarkTheme().addColor("brls/clear", nvgRGBA(0, 0, 0, 0));

    int64_t resumeMs = 0;
    if (meta_.timeOffsetMs > 15000 &&
        (meta_.lastVideoId.empty() || meta_.lastVideoId == videoId_)) {
        resumeMs = meta_.timeOffsetMs;
    }

    {
        std::lock_guard<std::mutex> lock(subMutex_);
        subFontSize_ = static_cast<float>(AppSettings::instance().get().subFontSize);
    }

    // Precompute next episode if watching a series
    if (const VideoEpisode* nxt = findNextEpisode()) {
        nextEpisode_    = *nxt;
        hasNextEpisode_ = true;
    }

    wakeOsd();
    player_.open(stream_.url, stream_.requestHeaders, resumeMs);
    fetchSubtitlesAsync();
    if (AppSettings::instance().get().skipIntroEnabled) {
        fetchSkipSegmentsAsync();
    }

    if (playBtn_) {
        brls::Application::giveFocus(playBtn_);
    }
}

void PlayerActivity::willDisappear(bool resetState) {
    brls::Activity::willDisappear(resetState);
    {
        std::lock_guard<std::mutex> lk(gActivePlayerMtx);
        if (gActivePlayer == this) gActivePlayer = nullptr;
    }
    if (!closed_) {
        closed_ = true;
        syncProgressAsync(true);
        player_.close();
        brls::Theme::getDarkTheme().addColor("brls/clear", colors::kBgDeep);
        HomeActivity::requestBoardRefresh();
    }
}

void PlayerActivity::fetchSubtitlesAsync() {
    {
        std::lock_guard<std::mutex> lk(subMutex_);
        subsFetching_ = true;
    }
    auto alive       = alive_;
    std::string type = meta_.type;
    std::string vid  = videoId_;
    int64_t sz       = stream_.videoSize;
    std::string fn   = stream_.filename;
    std::string url  = stream_.url;
    auto hdrs        = stream_.requestHeaders;

    std::thread([this, alive, type, vid, sz, fn, url, hdrs]() mutable {
        // Compute exact 64-bit OpenSubtitles videoHash (~150ms via 2x 64KB Range requests)
        // so OpenSubtitles v3 returns the exact release-matched 0ms-synced .srt at #1!
        int64_t detectedSize = sz;
        std::string vhash    = HttpClient::computeOpenSubtitlesHash(url, hdrs, &detectedSize);
        if (!vhash.empty()) {
            {
                std::lock_guard<std::mutex> lk(subMutex_);
                computedVideoHash_ = vhash;
            }
            brls::Logger::info("subtitles: computed OpenSubtitles videoHash={} size={}", vhash, detectedSize);
        }
        auto subs = StremioClient::instance().fetchSubtitles(type, vid, detectedSize, fn, vhash);
        // Auto-pick using user's Settings (Primary Language -> Secondary Language; respects "off"!)
        auto cfg = AppSettings::instance().get();
        auto matchLang = [](const std::string& raw, const std::string& pref) -> bool {
            if (pref.empty() || pref == "off") return false;
            std::string lo = raw;
            for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (pref == "pob") return (lo == "pob" || lo == "pt-br" || lo == "pt_br" || lo == "pb");
            if (pref == "por") return (lo == "por" || lo == "pt" || lo == "pt-pt" || lo == "pob" || lo == "pt-br");
            if (pref == "eng") return (lo == "eng" || lo == "en" || lo == "en-us" || lo == "en-gb");
            if (pref == "spa") return (lo == "spa" || lo == "es" || lo == "es-es" || lo == "es-mx" || lo == "spl");
            if (pref == "fre") return (lo == "fre" || lo == "fra" || lo == "fr");
            if (pref == "ger") return (lo == "ger" || lo == "deu" || lo == "de");
            if (pref == "ita") return (lo == "ita" || lo == "it");
            return lo == pref;
        };

        int autoPick = -1;
        if (cfg.subDefaultLang != "off") {
            for (size_t i = 0; i < subs.size(); ++i) {
                if (matchLang(subs[i].lang, cfg.subDefaultLang)) {
                    autoPick = static_cast<int>(i);
                    break;
                }
            }
            // If primary was pob and not found, also accept generic por/pt before falling back to secondary
            if (autoPick < 0 && cfg.subDefaultLang == "pob") {
                for (size_t i = 0; i < subs.size(); ++i) {
                    if (matchLang(subs[i].lang, "por")) {
                        autoPick = static_cast<int>(i);
                        break;
                    }
                }
            }
            if (autoPick < 0 && cfg.subSecondaryLang != "off") {
                for (size_t i = 0; i < subs.size(); ++i) {
                    if (matchLang(subs[i].lang, cfg.subSecondaryLang)) {
                        autoPick = static_cast<int>(i);
                        break;
                    }
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(subMutex_);
            if (!alive->load()) return;
            subsFetching_  = false;
            availableSubs_ = std::move(subs);
            if (availableSubs_.empty()) activeSubLabel_ = "None";
            else if (autoPick < 0) activeSubLabel_ = "Off";
        }
        if (autoPick >= 0 && alive->load()) {
            loadSubtitleIndexAsync(autoPick, false);
        }
        // If user already opened Subtitles drawer while fetching, refresh it seamlessly from skeleton -> real list!
        brls::sync([this, alive]() {
            if (!alive->load() || closed_) return;
            if (drawerOpen_ && subDrawerOpen_) {
                openSubtitlePicker();
            }
        });
    }).detach();
}

void PlayerActivity::loadSubtitleIndexAsync(int index, bool disableEmbedded) {
    SubtitleItem chosen;
    {
        std::lock_guard<std::mutex> lock(subMutex_);
        if (index < 0 || index >= static_cast<int>(availableSubs_.size())) {
            activeSubIdx_ = -1;
            activeSubTrack_.clear();
            activeSubLabel_ = "Off";
            return;
        }
        chosen          = availableSubs_[index];
        activeSubLabel_ = "Loading...";
    }
    if (disableEmbedded) {
        // Disable embedded MKV subtitles when user explicitly chooses an external addon .srt track
        player_.selectEmbeddedSubtitle(-1);
    }

    auto alive = alive_;
    std::thread([this, alive, index, chosen]() {
        auto res = HttpClient::get(chosen.url, 12);
        SubtitleTrack parsed;
        bool ok = res.ok() && parsed.parse(res.body);

        std::lock_guard<std::mutex> lock(subMutex_);
        if (!alive->load()) return;
        if (ok) {
            activeSubIdx_   = index;
            activeSubTrack_ = std::move(parsed);
            activeSubLabel_ = prettySubtitleLang(chosen.lang);
            brls::Logger::info("subtitles: loaded {} cues ({} via {})",
                               activeSubTrack_.size(), activeSubLabel_, chosen.addonName);
        } else {
            activeSubIdx_   = -1;
            activeSubLabel_ = "Failed";
            brls::Logger::warning("subtitles: failed loading {} ({})", chosen.url, res.statusCode);
        }
    }).detach();
}

// Exact 1:1 stremio-theater .settings-menu-container-x3h_K 3-column Subtitles menu!
// Column 1: Language  |  Column 2: Embedded + Addon Subtitles  |  Column 3: Delay & Size
void PlayerActivity::openSubtitlePicker(const std::string& filterLang) {
    if (!drawerHost_) return;
    if (playBtn_) brls::Application::giveFocus(playBtn_);
    drawerHost_->clearViews();
    drawerOpen_    = true;
    subDrawerOpen_ = true;
    wakeOsd();

    auto snap = player_.snapshot();
    int activeAddonIdx = -1;
    std::vector<SubtitleItem> subsCopy;
    int64_t offMs    = 0;
    float fsz        = 30.0f;
    bool stillLoading = false;
    {
        std::lock_guard<std::mutex> lock(subMutex_);
        activeAddonIdx = activeSubIdx_;
        subsCopy       = availableSubs_;
        offMs          = subOffsetMs_;
        fsz            = subFontSize_;
        stillLoading   = subsFetching_;
    }

    // Collect ordered unique display languages across addon subtitles (respect subOnlyPreferred!)
    auto cfg = AppSettings::instance().get();
    std::vector<std::string> langs;
    auto addLang = [&](const std::string& pretty) {
        if (!pretty.empty() && std::find(langs.begin(), langs.end(), pretty) == langs.end()) {
            langs.push_back(pretty);
        }
    };
    std::string pref1Pretty = prettySubtitleLang(cfg.subDefaultLang);
    std::string pref2Pretty = prettySubtitleLang(cfg.subSecondaryLang);
    for (const auto& s : subsCopy) {
        std::string p = prettySubtitleLang(s.lang);
        if (cfg.subOnlyPreferred && p != pref1Pretty && p != pref2Pretty &&
            !(cfg.subDefaultLang == "pob" && p == prettySubtitleLang("por"))) {
            continue;
        }
        addLang(p);
    }
    if (langs.empty()) {
        for (const auto& s : subsCopy) addLang(prettySubtitleLang(s.lang));
    }

    std::string chosenLang = filterLang;
    if (chosenLang.empty()) {
        if (activeAddonIdx >= 0 && activeAddonIdx < static_cast<int>(subsCopy.size())) {
            chosenLang = prettySubtitleLang(subsCopy[activeAddonIdx].lang);
        }
        if (chosenLang.empty() && !langs.empty()) chosenLang = langs[0];
    }

    // Centered Header (.settings-menu-heading-h9PJl)
    auto* hdrTitle = new brls::Label();
    hdrTitle->setText(tr("SUBTITLES", "Subtitles"));
    hdrTitle->setFontSize(26);
    hdrTitle->setTextColor(colors::kWhite90);
    hdrTitle->setMargins(0, 0, 4, 0);
    drawerHost_->addView(hdrTitle);

    auto* hdrSub = new brls::Label();
    hdrSub->setText(stillLoading && subsCopy.empty()
                        ? tr("SUBTITLES_LOADING", "Loading subtitles...")
                        : (std::to_string(subsCopy.size()) + " " + tr("SUBTITLES", "Subtitles")));
    hdrSub->setFontSize(14.5f);
    hdrSub->setTextColor(colors::kTextSecondary);
    hdrSub->setMargins(0, 0, 26, 0);
    drawerHost_->addView(hdrSub);

    // 3-Column Row (.settings-menu-content-oUpfY)
    auto* cols = new brls::Box(brls::Axis::ROW);
    cols->setWidthPercentage(100);
    cols->setGrow(1.0f);
    cols->setJustifyContent(brls::JustifyContent::CENTER);

    auto makeColumn = [&](const std::string& colTitle, float colW) -> std::pair<brls::Box*, brls::Box*> {
        auto* col = new brls::Box(brls::Axis::COLUMN);
        col->setWidth(colW);
        col->setHeight(520);
        col->setMargins(0, 18, 0, 18);

        auto* lbl = new brls::Label();
        lbl->setText(colTitle);
        lbl->setFontSize(14.5f);
        lbl->setTextColor(colors::kTextMuted);
        lbl->setMargins(0, 0, 10, 14);
        col->addView(lbl);

        auto* sc = new brls::ScrollingFrame();
        sc->setWidthPercentage(100);
        sc->setGrow(1.0f);
        sc->setScrollingIndicatorVisible(false);
        auto* list = new brls::Box(brls::Axis::COLUMN);
        list->setWidthPercentage(100);
        sc->setContentView(list);
        col->addView(sc);
        cols->addView(col);
        return {col, list};
    };

    auto colLang  = makeColumn(tr("PLAYER_SUBTITLES_LANGUAGES_SHORT", "LANGUAGE"), 270.0f);
    auto colTrack = makeColumn(tr("SUBTITLES", "SUBTITLES"), 420.0f);
    auto colStyle = makeColumn(tr("PLAYER_SUBTITLES_STYLING_SHORT", "SYNC & STYLE"), 280.0f);

    brls::View* firstFocus = nullptr;

    // Column 1: Off + Languages
    bool isOff = (activeAddonIdx < 0);
    auto* offRow = new DrawerOptionRow(tr("OFF", "Off"), isOff, [this]() {
        loadSubtitleIndexAsync(-1);
        brls::sync([this]() { closeDrawer(); });
    }, [this]() { wakeOsd(); });
    colLang.second->addView(offRow);
    if (stillLoading && subsCopy.empty()) {
        for (int i = 0; i < 5; ++i) {
            auto* sk1 = new SkeletonRectView(220.0f, 38.0f, 6.0f, static_cast<float>(i) * 0.08f);
            sk1->setMargins(4, 0, 6, 8);
            colLang.second->addView(sk1);

            auto* sk2 = new SkeletonRectView(360.0f, 38.0f, 6.0f, 0.12f + static_cast<float>(i) * 0.08f);
            sk2->setMargins(4, 0, 6, 8);
            colTrack.second->addView(sk2);
        }
    }
    if (isOff) firstFocus = offRow;

    for (const auto& lg : langs) {
        bool sel = (lg == chosenLang);
        auto* r  = new DrawerOptionRow(lg, sel, [this, lg]() {
            brls::sync([this, lg]() { openSubtitlePicker(lg); });
        }, [this]() { wakeOsd(); });
        if (sel && !firstFocus) firstFocus = r;
        colLang.second->addView(r);
    }

    // Column 2: Hash-Matched Addon tracks for chosenLang
    int addonShown = 0;
    for (size_t i = 0; i < subsCopy.size(); ++i) {
        if (!chosenLang.empty() && prettySubtitleLang(subsCopy[i].lang) != chosenLang) continue;
        int idx           = static_cast<int>(i);
        std::string label = subsCopy[i].addonName + "  #" + std::to_string(++addonShown);
        bool active       = (idx == activeAddonIdx);
        auto* r           = new DrawerOptionRow(label, active, [this, idx]() {
            loadSubtitleIndexAsync(idx);
            brls::sync([this]() { closeDrawer(); });
        }, [this]() { wakeOsd(); });
        if (active) firstFocus = r;
        colTrack.second->addView(r);
    }

    if (addonShown == 0) {
        auto* emptyLbl = new brls::Label();
        emptyLbl->setText("No tracks for this language");
        emptyLbl->setFontSize(15);
        emptyLbl->setTextColor(colors::kTextMuted);
        emptyLbl->setMargins(10, 0, 0, 14);
        colTrack.second->addView(emptyLbl);
    }

    // Column 3: Delay & Font Size
    char delayBuf[48];
    std::snprintf(delayBuf, sizeof(delayBuf), "Delay: %+.2fs", offMs / 1000.0);
    auto* delayLbl = new brls::Label();
    delayLbl->setText(delayBuf);
    delayLbl->setFontSize(15.5f);
    delayLbl->setTextColor(colors::kWhite90);
    delayLbl->setMargins(4, 0, 10, 14);
    colStyle.second->addView(delayLbl);

    colStyle.second->addView(new DrawerOptionRow("Earlier  (-0.25s)", false, [this, chosenLang]() {
        {
            std::lock_guard<std::mutex> lock(subMutex_);
            subOffsetMs_ -= 250;
        }
        brls::sync([this, chosenLang]() { openSubtitlePicker(chosenLang); });
    }, [this]() { wakeOsd(); }));

    colStyle.second->addView(new DrawerOptionRow("Later  (+0.25s)", false, [this, chosenLang]() {
        {
            std::lock_guard<std::mutex> lock(subMutex_);
            subOffsetMs_ += 250;
        }
        brls::sync([this, chosenLang]() { openSubtitlePicker(chosenLang); });
    }, [this]() { wakeOsd(); }));

    colStyle.second->addView(new DrawerOptionRow("Reset Delay  (0.00s)", offMs == 0, [this, chosenLang]() {
        {
            std::lock_guard<std::mutex> lock(subMutex_);
            subOffsetMs_ = 0;
        }
        brls::sync([this, chosenLang]() { openSubtitlePicker(chosenLang); });
    }, [this]() { wakeOsd(); }));

    colStyle.second->addView(new DrawerOptionRow(
        tr("SUBTITLES_LIVE_SYNC_SHORT", "Live Sync"), false,
        [this]() {
            brls::sync([this]() { openSubtitleLiveSync(); });
        },
        [this]() { wakeOsd(); }));

    colStyle.second->addView(new DrawerOptionRow(
        tr("SIZE", "Font Size") + ": " + std::to_string(static_cast<int>(fsz)) + "px", false,
        [this, chosenLang]() {
            int nextSize = 30;
            {
                std::lock_guard<std::mutex> lock(subMutex_);
                subFontSize_ = (subFontSize_ < 27.0f) ? 30.0f
                               : (subFontSize_ < 33.0f ? 36.0f : (subFontSize_ < 39.0f ? 42.0f : 24.0f));
                nextSize = static_cast<int>(subFontSize_);
            }
            auto c = AppSettings::instance().get();
            c.subFontSize = nextSize;
            AppSettings::instance().update(c);
            brls::sync([this, chosenLang]() { openSubtitlePicker(chosenLang); });
        },
        [this]() { wakeOsd(); }));

    int vpos = cfg.subVerticalPos;
    colStyle.second->addView(new DrawerOptionRow(
        tr("PLAYER_SUBTITLES_VERTICAL_POSITION", "Vertical Pos") + ": " + std::to_string(vpos) + "%", false,
        [this, chosenLang]() {
            auto c = AppSettings::instance().get();
            c.subVerticalPos = (c.subVerticalPos >= 25) ? 5 : (c.subVerticalPos + 5);
            AppSettings::instance().update(c);
            brls::sync([this, chosenLang]() { openSubtitlePicker(chosenLang); });
        },
        [this]() { wakeOsd(); }));

    drawerHost_->addView(cols);
    drawerHost_->setVisibility(brls::Visibility::VISIBLE);
    if (!firstFocus) firstFocus = offRow;
    if (firstFocus) brls::Application::giveFocus(firstFocus);
}

void PlayerActivity::openSubtitleLiveSync() {
    if (!drawerHost_) return;
    int64_t nowPosMs = player_.snapshot().positionMs;
    std::vector<SubtitleCue> nearby;
    {
        std::lock_guard<std::mutex> lock(subMutex_);
        const auto& cues = activeSubTrack_.cues();
        for (const auto& c : cues) {
            if (std::llabs(c.startMs - (nowPosMs + subOffsetMs_)) <= 25000) {
                nearby.push_back(c);
            }
        }
    }
    if (nearby.empty()) {
        brls::Application::notify("No nearby subtitle cues to sync");
        return;
    }
    if (playBtn_) brls::Application::giveFocus(playBtn_);
    drawerHost_->clearViews();
    drawerOpen_ = true;
    wakeOsd();

    auto* hdr = new brls::Label();
    hdr->setText(tr("SUBTITLES_LIVE_SYNC", "Subtitles Live Sync"));
    hdr->setFontSize(26);
    hdr->setTextColor(colors::kWhite90);
    hdr->setMargins(0, 0, 6, 0);
    drawerHost_->addView(hdr);

    auto* sub = new brls::Label();
    sub->setText(tr("SUBTITLES_LIVE_SYNC_SUBTITLE", "Pick the line you just heard to sync subtitles:"));
    sub->setFontSize(14.5f);
    sub->setTextColor(colors::kTextSecondary);
    sub->setMargins(0, 0, 20, 0);
    drawerHost_->addView(sub);

    auto* scroll = new brls::ScrollingFrame();
    scroll->setWidth(760);
    scroll->setHeight(430);
    scroll->setScrollingIndicatorVisible(false);

    auto* list = new brls::Box(brls::Axis::COLUMN);
    list->setWidthPercentage(100);
    brls::View* firstBtn = nullptr;

    for (const auto& c : nearby) {
        std::string flat = c.text;
        for (char& ch : flat) if (ch == '\n' || ch == '\r') ch = ' ';
        if (flat.size() > 64) flat = flat.substr(0, 61) + "...";
        std::string lbl = "[" + formatTimeMs(c.startMs) + "]  " + flat;
        int64_t cueStart = c.startMs;
        auto* row = new DrawerOptionRow(lbl, false, [this, cueStart, nowPosMs]() {
            int64_t newOff = cueStart - nowPosMs;
            {
                std::lock_guard<std::mutex> lock(subMutex_);
                subOffsetMs_ = newOff;
            }
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Synced: %+.2fs", newOff / 1000.0);
            brls::Application::notify(buf);
            brls::sync([this]() { closeDrawer(); });
        }, [this]() { wakeOsd(); });
        if (!firstBtn) firstBtn = row;
        list->addView(row);
    }

    scroll->setContentView(list);
    drawerHost_->addView(scroll);
    drawerHost_->setVisibility(brls::Visibility::VISIBLE);
    if (firstBtn) brls::Application::giveFocus(firstBtn);
}

void PlayerActivity::openPlayerSettingsDrawer() {
    if (!drawerHost_) return;
    if (playBtn_) brls::Application::giveFocus(playBtn_);
    drawerHost_->clearViews();
    drawerOpen_    = true;
    subDrawerOpen_ = false;
    wakeOsd();

    auto snap = player_.snapshot();
    auto* hdr = new brls::Label();
    hdr->setText(tr("STREMIO_TV_PLAYER_SETTINGS", "Player Settings"));
    hdr->setFontSize(26);
    hdr->setTextColor(colors::kWhite90);
    hdr->setMargins(0, 0, 22, 0);
    drawerHost_->addView(hdr);

    auto* cols = new brls::Box(brls::Axis::ROW);
    cols->setWidthPercentage(100);
    cols->setGrow(1.0f);
    cols->setJustifyContent(brls::JustifyContent::CENTER);

    auto makeCol = [&](const std::string& title, float w) -> brls::Box* {
        auto* col = new brls::Box(brls::Axis::COLUMN);
        col->setWidth(w);
        col->setHeight(420);
        col->setMargins(0, 20, 0, 20);
        auto* l = new brls::Label();
        l->setText(title);
        l->setFontSize(14.5f);
        l->setTextColor(colors::kTextMuted);
        l->setMargins(0, 0, 10, 14);
        col->addView(l);
        cols->addView(col);
        return col;
    };

    auto* colScale = makeCol(tr("STREMIO_TV_PLAYER_VIDEO_SCALING", "VIDEO SCALING"), 290.0f);
    auto* colSpeed = makeCol(tr("PLAYER_PLAYBACK_SPEED", "PLAYBACK SPEED"), 260.0f);
    auto* colMisc  = makeCol(tr("PLAYER_STATISTICS", "TOOLS"), 300.0f);

    brls::View* firstFocus = nullptr;
    const std::vector<std::string> scales = {"fit", "crop", "stretch", "original"};
    for (const auto& sc : scales) {
        auto* r = new DrawerOptionRow(
            AppSettings::videoScaleLabel(sc), snap.videoScaleMode == sc,
            [this, sc]() {
                player_.setVideoScaleMode(sc);
                auto c = AppSettings::instance().get();
                c.videoScaleMode = sc;
                AppSettings::instance().update(c);
                brls::Application::notify(AppSettings::videoScaleLabel(sc));
                brls::sync([this]() { openPlayerSettingsDrawer(); });
            },
            [this]() { wakeOsd(); });
        if (!firstFocus) firstFocus = r;
        colScale->addView(r);
    }

    const std::vector<float> rates = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f};
    for (float rt : rates) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.2gx", rt);
        bool active = std::fabs(snap.playRate - rt) < 0.03f;
        colSpeed->addView(new DrawerOptionRow(
            buf, active,
            [this, rt, lbl = std::string(buf)]() {
                if (player_.setPlayRate(rt)) {
                    brls::Application::notify(tr("PLAYER_SPEED", "Speed") + ": " + lbl);
                } else {
                    brls::Application::notify("Speed change not supported for this stream");
                }
                brls::sync([this]() { openPlayerSettingsDrawer(); });
            },
            [this]() { wakeOsd(); }));
    }

    colMisc->addView(new DrawerOptionRow(
        tr("PLAYER_STATISTICS", "Statistics") + ": " + (showStatsHud_ ? tr("ON", "ON") : tr("OFF", "OFF")),
        showStatsHud_,
        [this]() {
            showStatsHud_ = !showStatsHud_;
            brls::sync([this]() { openPlayerSettingsDrawer(); });
        },
        [this]() { wakeOsd(); }));

    colMisc->addView(new DrawerOptionRow(
        tr("STREAMS", "Switch Stream"), false,
        [this]() {
            brls::sync([]() { brls::Application::popActivity(); });
        },
        [this]() { wakeOsd(); }));

    drawerHost_->addView(cols);
    drawerHost_->setVisibility(brls::Visibility::VISIBLE);
    if (firstFocus) brls::Application::giveFocus(firstFocus);
}

void PlayerActivity::openEpisodesDrawer() {
    if (!drawerHost_ || meta_.videos.empty()) return;
    if (playBtn_) brls::Application::giveFocus(playBtn_);
    drawerHost_->clearViews();
    drawerOpen_    = true;
    subDrawerOpen_ = false;
    wakeOsd();

    auto* hdr = new brls::Label();
    hdr->setText(meta_.name + "  •  " + tr("EPISODE", "Episodes"));
    hdr->setFontSize(24);
    hdr->setTextColor(colors::kWhite90);
    hdr->setMargins(0, 0, 18, 0);
    drawerHost_->addView(hdr);

    auto* scroll = new brls::ScrollingFrame();
    scroll->setWidth(680);
    scroll->setHeight(480);
    scroll->setScrollingIndicatorVisible(false);

    auto* list = new brls::Box(brls::Axis::COLUMN);
    list->setWidthPercentage(100);

    int curS = 0, curE = 0;
    parseSeasonEpFromVideoId(videoId_, curS, curE);

    brls::View* firstFocus = nullptr;
    for (const auto& ep : meta_.videos) {
        if (curS > 0 && ep.season != curS) continue;
        bool isCur = (ep.id == videoId_);
        std::string lbl = "S" + std::to_string(ep.season) + " E" + std::to_string(ep.episode);
        if (!ep.title.empty()) lbl += "  —  " + ep.title;
        VideoEpisode epCopy = ep;
        auto* row = new DrawerOptionRow(lbl, isCur, [this, epCopy]() {
            std::string heading = "S" + std::to_string(epCopy.season) + " E" + std::to_string(epCopy.episode);
            if (!epCopy.title.empty()) heading += "   -   " + epCopy.title;
            MetaItem mCopy = meta_;
            brls::sync([mCopy, epCopy, heading]() {
                brls::Application::popActivity(brls::TransitionAnimation::NONE, [mCopy, epCopy, heading]() {
                    brls::Application::pushActivity(new StreamsActivity(mCopy, epCopy.id, heading, epCopy.overview));
                });
            });
        }, [this]() { wakeOsd(); });
        if (isCur || !firstFocus) firstFocus = row;
        list->addView(row);
    }

    scroll->setContentView(list);
    drawerHost_->addView(scroll);
    drawerHost_->setVisibility(brls::Visibility::VISIBLE);
    if (firstFocus) brls::Application::giveFocus(firstFocus);
}

const VideoEpisode* PlayerActivity::findNextEpisode() const {
    if (meta_.type != "series" || meta_.videos.empty()) return nullptr;
    for (size_t i = 0; i + 1 < meta_.videos.size(); ++i) {
        if (meta_.videos[i].id == videoId_) {
            if (meta_.videos[i + 1].season > 0) return &meta_.videos[i + 1];
        }
    }
    return nullptr;
}

void PlayerActivity::fetchSkipSegmentsAsync() {
    int s = 0, e = 0;
    if (!parseSeasonEpFromVideoId(videoId_, s, e)) return;
    auto alive       = alive_;
    std::string imdb = meta_.id;
    std::thread([this, alive, imdb, s, e]() {
        auto segs = StremioClient::instance().fetchSkipSegments(imdb, s, e);
        if (!alive->load() || segs.empty()) return;
        std::lock_guard<std::mutex> lk(skipMutex_);
        skipSegments_ = std::move(segs);
        brls::Logger::info("player: loaded {} IntroDB skip segments for {} S{}E{}",
                           skipSegments_.size(), imdb, s, e);
    }).detach();
}

void PlayerActivity::prefetchNextEpisodeAsync() {
    if (!hasNextEpisode_) return;
    auto alive          = alive_;
    std::string type    = meta_.type;
    std::string nextId  = nextEpisode_.id;
    std::string binge   = stream_.bingeGroup;
    std::string srvUrl  = AppSettings::instance().get().streamingServerUrl;
    std::thread([this, alive, type, nextId, binge, srvUrl]() {
        auto streams = StremioClient::instance().fetchStreams(type, nextId);
        if (!alive->load() || streams.empty()) return;
        StreamItem picked;
        bool found = false;
        // 1. Prefer exact bingeGroup match (same release group / quality / audio!)
        if (!binge.empty()) {
            for (const auto& s : streams) {
                if (!s.url.empty() && s.bingeGroup == binge) { picked = s; found = true; break; }
            }
        }
        // 2. Fallback to first direct HTTPS stream
        if (!found) {
            for (const auto& s : streams) {
                if (!s.url.empty()) { picked = s; found = true; break; }
            }
        }
        // 3. Fallback to LAN Streaming Server for P2P torrent if configured
        if (!found && !srvUrl.empty()) {
            for (const auto& s : streams) {
                if (!s.infoHash.empty()) {
                    picked = s;
                    picked.url = StremioClient::instance().resolveP2pStreamUrl(srvUrl, s);
                    if (!picked.url.empty()) { found = true; break; }
                }
            }
        }
        if (found) {
            std::lock_guard<std::mutex> lk(nextMutex_);
            nextStream_    = std::move(picked);
            hasNextStream_ = true;
            brls::Logger::info("player: prefetched next episode stream for {} (bingeMatch={})",
                               nextId, (!binge.empty() && nextStream_.bingeGroup == binge) ? "yes" : "no");
        }
    }).detach();
}

void PlayerActivity::launchNextEpisode() {
    if (upNextLaunching_ || !hasNextEpisode_) return;
    upNextLaunching_ = true;

    StreamItem nxtStream;
    bool ready = false;
    {
        std::lock_guard<std::mutex> lk(nextMutex_);
        if (hasNextStream_) {
            nxtStream = nextStream_;
            ready     = true;
        }
    }

    MetaItem mCopy       = meta_;
    mCopy.timeOffsetMs   = 0;
    mCopy.lastVideoId    = nextEpisode_.id;
    VideoEpisode epCopy  = nextEpisode_;

    if (ready) {
        brls::sync([mCopy, epCopy, nxtStream]() {
            brls::Application::popActivity(brls::TransitionAnimation::NONE, [mCopy, epCopy, nxtStream]() {
                brls::Application::pushActivity(new PlayerActivity(mCopy, epCopy.id, nxtStream));
            });
        });
    } else {
        // Fallback: open Streams screen for next episode if binge prefetch wasn't ready
        std::string heading = "S" + std::to_string(epCopy.season) + " E" + std::to_string(epCopy.episode);
        if (!epCopy.title.empty()) heading += "   -   " + epCopy.title;
        brls::sync([mCopy, epCopy, heading]() {
            brls::Application::popActivity(brls::TransitionAnimation::NONE, [mCopy, epCopy, heading]() {
                brls::Application::pushActivity(new StreamsActivity(mCopy, epCopy.id, heading, epCopy.overview));
            });
        });
    }
}

void PlayerActivity::openAudioPicker() {
    if (!drawerHost_) return;
    auto snap = player_.snapshot();
    if (snap.audioTracks.empty()) {
        brls::Application::notify("Single audio track");
        return;
    }

    if (playBtn_) brls::Application::giveFocus(playBtn_);
    drawerHost_->clearViews();
    drawerOpen_    = true;
    subDrawerOpen_ = false;
    wakeOsd();

    auto* hdr = new brls::Label();
    hdr->setText(tr("AUDIO_TRACKS", "Audio Tracks"));
    hdr->setFontSize(26);
    hdr->setTextColor(colors::kWhite90);
    hdr->setMargins(0, 0, 22, 0);
    drawerHost_->addView(hdr);

    auto* scroll = new brls::ScrollingFrame();
    scroll->setWidth(460);
    scroll->setHeight(420);
    scroll->setScrollingIndicatorVisible(false);

    auto* list = new brls::Box(brls::Axis::COLUMN);
    list->setWidthPercentage(100);

    brls::View* firstBtn = nullptr;
    for (const auto& tr : snap.audioTracks) {
        int idx        = tr.index;
        std::string lb = tr.label;
        auto* row      = new DrawerOptionRow(
            lb, idx == snap.activeAudioTrack,
            [this, idx, lb]() {
                if (player_.selectAudioTrack(idx)) {
                    brls::Application::notify("Audio: " + lb);
                }
                brls::sync([this]() { closeDrawer(); });
            },
            [this]() { wakeOsd(); });
        if (!firstBtn) firstBtn = row;
        list->addView(row);
    }

    scroll->setContentView(list);
    drawerHost_->addView(scroll);
    drawerHost_->setVisibility(brls::Visibility::VISIBLE);
    if (firstBtn) brls::Application::giveFocus(firstBtn);
}

void PlayerActivity::syncProgressAsync(bool force) {
    if (!StremioClient::instance().isLoggedIn()) return;
    auto snap = player_.snapshot();
    if (snap.positionMs < 10000 && !force) return;
    if (snap.positionMs <= 0) return;

    MetaItem copy   = meta_;
    std::string vid = videoId_;
    int64_t pos     = snap.positionMs;
    int64_t dur     = snap.durationMs;

    std::thread([copy, vid, pos, dur]() {
        StremioClient::instance().updateWatchProgress(copy, vid, pos, dur);
    }).detach();
}

} // namespace stremio
