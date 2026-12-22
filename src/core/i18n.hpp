#pragma once

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace stremio {

struct LocaleOption {
    std::string code;  // e.g. "pt-BR"
    std::string label; // e.g. "Português (Brasil)"
};

// Official Stremio/stremio-translations runtime loader (zero allocation lookup!)
class I18n {
public:
    static I18n& instance();

    void init(const std::string& resourcesDir, const std::string& localeCode);
    bool setLocale(const std::string& localeCode);
    std::string locale() const;
    std::string localeDisplayName() const;

    // Look up an official Stremio translation key, falling back cleanly to `fallback`
    std::string tr(const std::string& key, const std::string& fallback) const;

    static const std::vector<LocaleOption>& supportedLocales();

private:
    I18n() = default;
    bool loadJsonLocked(const std::string& path, std::unordered_map<std::string, std::string>& target);

    mutable std::mutex mutex_;
    std::string resourcesDir_ = "./resources";
    std::string locale_       = "pt-BR";
    std::unordered_map<std::string, std::string> strings_;
    std::unordered_map<std::string, std::string> fallbackEn_;
};

// Shorthand helper for crisp readable UI code
inline std::string tr(const std::string& key, const std::string& fallback) {
    return I18n::instance().tr(key, fallback);
}

} // namespace stremio
