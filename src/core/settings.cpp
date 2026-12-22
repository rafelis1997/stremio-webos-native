#include "core/settings.hpp"
#include "core/i18n.hpp"

#include <borealis/core/logger.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

using json = nlohmann::json;

namespace stremio {

AppSettings& AppSettings::instance() {
    static AppSettings inst;
    return inst;
}

void AppSettings::initStorage(const std::string& storageDir) {
    std::lock_guard<std::mutex> lock(mutex_);
    storageDir_ = storageDir.empty() ? "." : storageDir;
}

bool AppSettings::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::ifstream ifs(storageDir_ + "/settings.json");
    if (!ifs.is_open()) return false;
    try {
        auto j = json::parse(ifs);
        if (!j.is_object()) return false;
        auto getStr = [&](const char* k, std::string& dst) {
            if (j.contains(k) && j[k].is_string()) dst = j[k].get<std::string>();
        };
        auto getBool = [&](const char* k, bool& dst) {
            if (j.contains(k) && j[k].is_boolean()) dst = j[k].get<bool>();
        };
        auto getInt = [&](const char* k, int& dst) {
            if (j.contains(k) && j[k].is_number_integer()) dst = j[k].get<int>();
        };

        getStr("uiLanguage", data_.uiLanguage);
        getStr("theme", data_.theme);
        getBool("showTitlesUnderPosters", data_.showTitlesUnderPosters);
        getBool("showSpotlight", data_.showSpotlight);
        getBool("blurUnwatchedThumbs", data_.blurUnwatchedThumbs);
        getBool("showPlayerClock", data_.showPlayerClock);
        getBool("showFpsHud", data_.showFpsHud);

        getStr("subDefaultLang", data_.subDefaultLang);
        getStr("subSecondaryLang", data_.subSecondaryLang);
        getInt("subFontSize", data_.subFontSize);
        getInt("subVerticalPos", data_.subVerticalPos);
        getStr("subTextColor", data_.subTextColor);
        getStr("subOutlineColor", data_.subOutlineColor);
        getStr("subBgColor", data_.subBgColor);
        getInt("subBgOpacity", data_.subBgOpacity);
        getBool("subOnlyPreferred", data_.subOnlyPreferred);

        getStr("audioDefaultLang", data_.audioDefaultLang);
        getStr("audioSecondaryLang", data_.audioSecondaryLang);
        getInt("seekDurationSec", data_.seekDurationSec);
        getBool("autoPlayNext", data_.autoPlayNext);
        getInt("nextVideoPopupSec", data_.nextVideoPopupSec);
        getStr("videoScaleMode", data_.videoScaleMode);
        getBool("skipIntroEnabled", data_.skipIntroEnabled);
        getStr("streamingServerUrl", data_.streamingServerUrl);

        if (j.contains("searchHistory") && j["searchHistory"].is_array()) {
            data_.searchHistory.clear();
            for (const auto& s : j["searchHistory"]) {
                if (s.is_string() && !s.get<std::string>().empty()) {
                    data_.searchHistory.push_back(s.get<std::string>());
                    if (data_.searchHistory.size() >= 12) break;
                }
            }
        }
        syncFastFlagsLocked();
        brls::Logger::info("settings: loaded uiLang={} theme={} subLang={} audioLang={} scale={}",
                           data_.uiLanguage, data_.theme, data_.subDefaultLang,
                           data_.audioDefaultLang, data_.videoScaleMode);
        return true;
    } catch (...) {
        return false;
    }
}

bool AppSettings::save() {
    std::lock_guard<std::mutex> lock(mutex_);
    json j = {
        {"uiLanguage", data_.uiLanguage},
        {"theme", data_.theme},
        {"showTitlesUnderPosters", data_.showTitlesUnderPosters},
        {"showSpotlight", data_.showSpotlight},
        {"blurUnwatchedThumbs", data_.blurUnwatchedThumbs},
        {"showPlayerClock", data_.showPlayerClock},
        {"showFpsHud", data_.showFpsHud},
        {"subDefaultLang", data_.subDefaultLang},
        {"subSecondaryLang", data_.subSecondaryLang},
        {"subFontSize", data_.subFontSize},
        {"subVerticalPos", data_.subVerticalPos},
        {"subTextColor", data_.subTextColor},
        {"subOutlineColor", data_.subOutlineColor},
        {"subBgColor", data_.subBgColor},
        {"subBgOpacity", data_.subBgOpacity},
        {"subOnlyPreferred", data_.subOnlyPreferred},
        {"audioDefaultLang", data_.audioDefaultLang},
        {"audioSecondaryLang", data_.audioSecondaryLang},
        {"seekDurationSec", data_.seekDurationSec},
        {"autoPlayNext", data_.autoPlayNext},
        {"nextVideoPopupSec", data_.nextVideoPopupSec},
        {"videoScaleMode", data_.videoScaleMode},
        {"skipIntroEnabled", data_.skipIntroEnabled},
        {"streamingServerUrl", data_.streamingServerUrl},
        {"searchHistory", data_.searchHistory},
    };
    std::ofstream ofs(storageDir_ + "/settings.json", std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << j.dump(2);
    ofs.flush();
    return true;
}

void AppSettings::syncFastFlagsLocked() {
    fastShowTitles_.store(data_.showTitlesUnderPosters, std::memory_order_relaxed);
    fastShowSpotlight_.store(data_.showSpotlight, std::memory_order_relaxed);
    fastShowFpsHud_.store(data_.showFpsHud, std::memory_order_relaxed);
    fastBlurUnwatched_.store(data_.blurUnwatchedThumbs, std::memory_order_relaxed);
}

void AppSettings::resetToDefaults() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        data_ = SettingsData{};
        syncFastFlagsLocked();
    }
    save();
}

SettingsData AppSettings::get() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return data_;
}

void AppSettings::update(const SettingsData& next) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        data_ = next;
        syncFastFlagsLocked();
    }
    save();
}

void AppSettings::addSearchHistory(const std::string& query) {
    if (query.size() < 2) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& h = data_.searchHistory;
        h.erase(std::remove(h.begin(), h.end(), query), h.end());
        h.insert(h.begin(), query);
        if (h.size() > 12) h.resize(12);
    }
    save();
}

void AppSettings::clearSearchHistory() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        data_.searchHistory.clear();
    }
    save();
}

NVGcolor AppSettings::textColorValue(const std::string& name) {
    if (name == "yellow")  return nvgRGB(255, 232, 82);
    if (name == "cyan")    return nvgRGB(120, 238, 255);
    if (name == "green")   return nvgRGB(110, 240, 140);
    if (name == "blue")    return nvgRGB(120, 175, 255);
    if (name == "red")     return nvgRGB(255, 110, 110);
    if (name == "magenta") return nvgRGB(245, 130, 255);
    if (name == "black")   return nvgRGB(20, 20, 24);
    return nvgRGB(255, 255, 255);
}

NVGcolor AppSettings::outlineColorValue(const std::string& name) {
    if (name == "none")  return nvgRGBA(0, 0, 0, 0);
    if (name == "gray")  return nvgRGBA(58, 58, 68, 235);
    if (name == "white") return nvgRGBA(245, 245, 250, 235);
    return nvgRGBA(0, 0, 0, 235);
}

NVGcolor AppSettings::bgColorValue(const std::string& name, int opacityPct) {
    if (name == "none" || opacityPct <= 0) return nvgRGBA(0, 0, 0, 0);
    int a = std::max(0, std::min(255, (opacityPct * 255) / 100));
    // Backward compat with legacy "semi" setting
    if (name == "semi")      return nvgRGBA(0, 0, 0, std::max(125, a));
    if (name == "dark_gray") return nvgRGBA(28, 28, 38, a);
    if (name == "white")     return nvgRGBA(245, 245, 248, a);
    return nvgRGBA(0, 0, 0, a);
}

int AppSettings::bgAlphaValue(const std::string& name) {
    if (name == "black")     return 220;
    if (name == "dark_gray") return 180;
    if (name == "white")     return 210;
    if (name == "semi")      return 125;
    return 0;
}

std::string AppSettings::langCodeLabel(const std::string& code) {
    if (code == "pob")  return "Português (Brasil)";
    if (code == "por")  return "Português";
    if (code == "eng")  return "English";
    if (code == "spa")  return "Español";
    if (code == "fre")  return "Français";
    if (code == "ger")  return "Deutsch";
    if (code == "ita")  return "Italiano";
    if (code == "jpn")  return "日本語";
    if (code == "orig") return "Original";
    if (code == "off")  return tr("OFF", "Off");
    return code;
}

std::string AppSettings::themeLabel(const std::string& code) {
    if (code == "oled_black") return tr("THEME_BLACK", "Black") + " (OLED)";
    if (code == "midnight")   return tr("THEME_MIDNIGHT", "Midnight");
    if (code == "aurora")     return tr("THEME_AURORA", "Aurora");
    if (code == "ember")      return tr("THEME_EMBER", "Ember");
    if (code == "plum")       return tr("THEME_PLUM", "Plum");
    if (code == "graphite")   return tr("THEME_GRAPHITE", "Graphite");
    return tr("THEME_DEFAULT", "Default");
}

std::string AppSettings::videoScaleLabel(const std::string& code) {
    if (code == "crop")     return tr("PLAYER_SCALE_CROP", "Crop");
    if (code == "stretch")  return tr("PLAYER_SCALE_STRETCH", "Stretch");
    if (code == "original") return tr("PLAYER_SCALE_ORIGINAL", "Original");
    return tr("PLAYER_SCALE_FIT", "Fit");
}

} // namespace stremio
