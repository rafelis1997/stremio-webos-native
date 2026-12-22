#include "core/i18n.hpp"

#include <borealis/core/logger.hpp>
#include <nlohmann/json.hpp>

#include <fstream>

namespace stremio {

I18n& I18n::instance() {
    static I18n inst;
    return inst;
}

const std::vector<LocaleOption>& I18n::supportedLocales() {
    static const std::vector<LocaleOption> kLocales = {
        {"pt-BR", "Português (Brasil)"},
        {"en-US", "English (US)"},
        {"pt-PT", "Português (Portugal)"},
        {"es-ES", "Español (España)"},
        {"es-MX", "Español (Latinoamérica)"},
        {"fr-FR", "Français"},
        {"de-DE", "Deutsch"},
        {"it-IT", "Italiano"},
        {"nl-NL", "Nederlands"},
        {"pl-PL", "Polski"},
        {"tr-TR", "Türkçe"},
    };
    return kLocales;
}

bool I18n::loadJsonLocked(const std::string& path, std::unordered_map<std::string, std::string>& target) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;
    try {
        auto j = nlohmann::json::parse(ifs);
        if (!j.is_object()) return false;
        target.clear();
        target.reserve(j.size());
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (it.value().is_string()) {
                target[it.key()] = it.value().get<std::string>();
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

void I18n::init(const std::string& resourcesDir, const std::string& localeCode) {
    std::lock_guard<std::mutex> lock(mutex_);
    resourcesDir_ = resourcesDir.empty() ? "./resources" : resourcesDir;
    loadJsonLocked(resourcesDir_ + "/stremio_i18n/en-US.json", fallbackEn_);
    locale_ = localeCode.empty() ? "pt-BR" : localeCode;
    bool ok = loadJsonLocked(resourcesDir_ + "/stremio_i18n/" + locale_ + ".json", strings_);
    brls::Logger::info("i18n: loaded locale={} ({} keys, ok={})", locale_, strings_.size(), ok ? "true" : "false");
}

bool I18n::setLocale(const std::string& localeCode) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_map<std::string, std::string> next;
    if (!loadJsonLocked(resourcesDir_ + "/stremio_i18n/" + localeCode + ".json", next)) {
        return false;
    }
    locale_  = localeCode;
    strings_ = std::move(next);
    brls::Logger::info("i18n: switched locale={} ({} keys)", locale_, strings_.size());
    return true;
}

std::string I18n::locale() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return locale_;
}

std::string I18n::localeDisplayName() const {
    std::string cur = locale();
    for (const auto& l : supportedLocales()) {
        if (l.code == cur) return l.label;
    }
    return cur;
}

std::string I18n::tr(const std::string& key, const std::string& fallback) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = strings_.find(key);
    if (it != strings_.end() && !it->second.empty()) return it->second;
    auto en = fallbackEn_.find(key);
    if (en != fallbackEn_.end() && !en->second.empty()) return en->second;
    return fallback;
}

} // namespace stremio
