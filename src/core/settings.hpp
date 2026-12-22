#pragma once

#include <nanovg.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace stremio {

struct SettingsData {
    // Interface
    std::string uiLanguage      = "pt-BR";
    std::string theme           = "default"; // "default", "oled_black", "midnight", "aurora", "ember", "plum", "graphite"
    bool showTitlesUnderPosters = false;
    bool showSpotlight          = true;  // Rotating Hero Spotlight on Home
    bool blurUnwatchedThumbs    = false; // Hide spoilers on unwatched episodes
    bool showPlayerClock        = true;  // Clock & "Ends at HH:MM" in player OSD
    bool showFpsHud             = false;

    // Playback -> Subtitles
    std::string subDefaultLang   = "pob";   // "pob", "por", "eng", "spa", "fre", "ger", "ita", "off"
    std::string subSecondaryLang = "eng";   // fallback if primary unavailable
    int subFontSize              = 30;      // 24, 30, 36, 42
    int subVerticalPos           = 10;      // 0..30 (% from bottom; default 10 -> ~72px)
    std::string subTextColor     = "white"; // white, yellow, cyan, green, blue, red, magenta, black
    std::string subOutlineColor  = "black"; // black, gray, white, none
    std::string subBgColor       = "none";  // none, black, dark_gray, white
    int subBgOpacity             = 50;      // 0, 25, 50, 75, 100
    bool subOnlyPreferred        = false;   // Filter subtitle languages to preferred

    // Playback -> Audio & Controls
    std::string audioDefaultLang   = "orig"; // "orig", "por", "eng", "spa", "fre", "ger", "ita", "jpn"
    std::string audioSecondaryLang = "eng";
    int seekDurationSec            = 15;     // 10, 15, 30
    bool autoPlayNext              = true;
    int nextVideoPopupSec          = 30;     // 15, 30, 45, 60, 0 (Off)
    std::string videoScaleMode     = "fit";  // "fit", "crop", "stretch", "original"
    bool skipIntroEnabled          = true;

    // Streaming -> Remote Stremio Server (unlocks P2P torrents on LG webOS via PC/NAS server!)
    std::string streamingServerUrl;

    // Persisted Search History (most recent first, max 12)
    std::vector<std::string> searchHistory;
};

class AppSettings {
public:
    static AppSettings& instance();

    void initStorage(const std::string& storageDir);
    bool load();
    bool save();
    void resetToDefaults();

    SettingsData get() const;
    void update(const SettingsData& next);

    // Lock-free, zero-allocation fast paths for 60 FPS draw() / run-loop hot paths!
    bool showTitlesUnderPostersFast() const { return fastShowTitles_.load(std::memory_order_relaxed); }
    bool showSpotlightFast() const          { return fastShowSpotlight_.load(std::memory_order_relaxed); }
    bool showFpsHudFast() const             { return fastShowFpsHud_.load(std::memory_order_relaxed); }
    bool blurUnwatchedThumbsFast() const    { return fastBlurUnwatched_.load(std::memory_order_relaxed); }

    void addSearchHistory(const std::string& query);
    void clearSearchHistory();

    // Visual helpers for PlayerActivity cinema subtitle rendering & Settings
    static NVGcolor textColorValue(const std::string& name);
    static NVGcolor outlineColorValue(const std::string& name);
    static NVGcolor bgColorValue(const std::string& name, int opacityPct);
    static int bgAlphaValue(const std::string& name);
    static std::string langCodeLabel(const std::string& code);
    static std::string themeLabel(const std::string& code);
    static std::string videoScaleLabel(const std::string& code);

private:
    AppSettings() = default;

    void syncFastFlagsLocked();

    mutable std::mutex mutex_;
    std::string storageDir_ = ".";
    SettingsData data_;
    std::atomic<bool> fastShowTitles_{false};
    std::atomic<bool> fastShowSpotlight_{true};
    std::atomic<bool> fastShowFpsHud_{false};
    std::atomic<bool> fastBlurUnwatched_{false};
};

} // namespace stremio
