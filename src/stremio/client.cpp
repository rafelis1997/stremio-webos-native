#include "stremio/client.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"

#include <borealis/core/logger.hpp>
#include <nlohmann/json.hpp>
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <future>
#include <set>
#include <sstream>
#include <thread>

using json = nlohmann::json;

namespace stremio {

namespace {

constexpr const char* kCinemetaBase = "https://v3-cinemeta.strem.io";
constexpr const char* kStremioApi   = "https://api.strem.io/api";
constexpr const char* kLinkApi      = "https://link.strem.com/api/v2";

std::string stripManifestSuffix(const std::string& transportUrl) {
    const std::string suffix = "/manifest.json";
    if (transportUrl.size() > suffix.size() &&
        transportUrl.compare(transportUrl.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return transportUrl.substr(0, transportUrl.size() - suffix.size());
    }
    if (!transportUrl.empty() && transportUrl.back() == '/') {
        return transportUrl.substr(0, transportUrl.size() - 1);
    }
    return transportUrl;
}

std::string jsonStr(const json& j, const char* key, const std::string& def = "") {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<int64_t>());
    if (it->is_number_float()) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", it->get<double>());
        return buf;
    }
    return def;
}

bool jsonBool(const json& j, const char* key, bool def = false) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_number_integer()) return it->get<int64_t>() != 0;
    return def;
}

int64_t jsonInt64(const json& j, const char* key, int64_t def = 0) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_number_integer()) return it->get<int64_t>();
    if (it->is_number_float()) return static_cast<int64_t>(it->get<double>());
    return def;
}

std::string isoNowUtc() {
    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmUtc{};
    gmtime_r(&t, &tmUtc);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S.000Z", &tmUtc);
    return buf;
}

// ── Base64 + Zlib Stremio Watched Bitfield Codec ─────────────────────────────
// Format: "<anchorVideoId>:<anchorPos>:<base64(zlib(bitfieldBytes))>"
// Matches official `stremio-watched-bitfield` npm package!
static const char kB64Chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64Encode(const std::vector<uint8_t>& in) {
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    int val = 0, valb = -6;
    for (uint8_t c : in) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            out.push_back(kB64Chars[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }
    if (valb > -6) out.push_back(kB64Chars[((val << 8) >> (valb + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

std::vector<uint8_t> base64Decode(const std::string& in) {
    static int T[256];
    static bool init = false;
    if (!init) {
        std::fill(std::begin(T), std::end(T), -1);
        for (int i = 0; i < 64; ++i) T[static_cast<unsigned char>(kB64Chars[i])] = i;
        init = true;
    }
    std::vector<uint8_t> out;
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (T[c] == -1) {
            if (c == '=') break;
            continue;
        }
        val = (val << 6) + T[c];
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

struct DecodedWatchedBits {
    std::string anchorId;
    int anchorPos = 0;
    std::vector<uint8_t> bytes;
    bool valid = false;
};

DecodedWatchedBits decodeWatchedBitfield(const std::string& encoded) {
    DecodedWatchedBits res;
    if (encoded.empty()) return res;
    size_t lastColon = encoded.rfind(':');
    if (lastColon == std::string::npos || lastColon == 0) return res;
    size_t prevColon = encoded.rfind(':', lastColon - 1);
    if (prevColon == std::string::npos) return res;

    res.anchorId = encoded.substr(0, prevColon);
    try {
        res.anchorPos = std::stoi(encoded.substr(prevColon + 1, lastColon - prevColon - 1));
    } catch (...) {
        return res;
    }
    std::string b64 = encoded.substr(lastColon + 1);
    auto compressed = base64Decode(b64);
    if (compressed.empty()) return res;

    // Inflate with zlib (bitfields are tiny: a 1000-episode series is 125 bytes!)
    uLongf dstLen = 4096;
    std::vector<uint8_t> dst(dstLen);
    int zrc = uncompress(dst.data(), &dstLen, compressed.data(), static_cast<uLong>(compressed.size()));
    if (zrc == Z_OK) {
        dst.resize(dstLen);
        res.bytes = std::move(dst);
        res.valid = true;
    }
    return res;
}

std::string encodeWatchedBitfield(const std::string& anchorId, int anchorPos, const std::vector<uint8_t>& bytes) {
    if (anchorId.empty() || bytes.empty()) return "";
    uLongf bound = compressBound(static_cast<uLong>(bytes.size()));
    std::vector<uint8_t> comp(bound);
    if (compress2(comp.data(), &bound, bytes.data(), static_cast<uLong>(bytes.size()), Z_BEST_COMPRESSION) != Z_OK) {
        return "";
    }
    comp.resize(bound);
    return anchorId + ":" + std::to_string(anchorPos) + ":" + base64Encode(comp);
}

int findVideoIndex(const std::vector<VideoEpisode>& videos, const std::string& videoId) {
    for (size_t i = 0; i < videos.size(); ++i) {
        if (videos[i].id == videoId) return static_cast<int>(i);
    }
    return -1;
}

bool getBit(const std::vector<uint8_t>& bytes, int idx) {
    if (idx < 0) return false;
    size_t byteIdx = static_cast<size_t>(idx) / 8;
    if (byteIdx >= bytes.size()) return false;
    return (bytes[byteIdx] & (1u << (idx % 8))) != 0;
}

void setBit(std::vector<uint8_t>& bytes, int idx, bool val) {
    if (idx < 0) return;
    size_t byteIdx = static_cast<size_t>(idx) / 8;
    if (byteIdx >= bytes.size()) bytes.resize(byteIdx + 1, 0);
    if (val) bytes[byteIdx] |= static_cast<uint8_t>(1u << (idx % 8));
    else     bytes[byteIdx] &= static_cast<uint8_t>(~(1u << (idx % 8)));
}

std::vector<StreamItem> parseStreamsResponse(const AddonManifest& addon, const std::string& body) {
    std::vector<StreamItem> list;
    try {
        auto j = json::parse(body);
        if (!j.contains("streams") || !j["streams"].is_array()) return list;
        for (const auto& s : j["streams"]) {
            if (!s.is_object()) continue;
            StreamItem item;
            item.addonName = addon.name;
            item.name      = jsonStr(s, "name", addon.name);
            item.title     = jsonStr(s, "title", jsonStr(s, "description"));
            item.url       = jsonStr(s, "url");
            item.infoHash  = jsonStr(s, "infoHash");
            item.fileIdx   = static_cast<int>(jsonInt64(s, "fileIdx", -1));

            if (s.contains("behaviorHints") && s["behaviorHints"].is_object()) {
                const auto& bh = s["behaviorHints"];
                item.bingeGroup = jsonStr(bh, "bingeGroup");
                item.filename   = jsonStr(bh, "filename");
                item.videoSize  = jsonInt64(bh, "videoSize", 0);
                if (bh.contains("proxyHeaders") && bh["proxyHeaders"].is_object() &&
                    bh["proxyHeaders"].contains("request") &&
                    bh["proxyHeaders"]["request"].is_object()) {
                    for (auto it = bh["proxyHeaders"]["request"].begin();
                         it != bh["proxyHeaders"]["request"].end(); ++it) {
                        if (it.value().is_string()) {
                            item.requestHeaders[it.key()] = it.value().get<std::string>();
                        }
                    }
                }
            }

            if (!item.url.empty() || !item.infoHash.empty()) {
                list.push_back(std::move(item));
            }
        }
    } catch (const std::exception& e) {
        brls::Logger::warning("stremio: stream parse error for {}: {}", addon.name, e.what());
    }
    return list;
}

} // namespace

StremioClient& StremioClient::instance() {
    static StremioClient inst;
    return inst;
}

StremioClient::StremioClient() {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureDefaultAddonsLocked();
}

void StremioClient::initStorage(const std::string& storageDir) {
    std::lock_guard<std::mutex> lock(mutex_);
    storageDir_ = storageDir;
}

void StremioClient::ensureDefaultAddonsLocked() {
    if (!addons_.empty()) return;
    AddonManifest cinemeta;
    cinemeta.id              = "com.linvo.cinemeta";
    cinemeta.name            = "Cinemeta";
    cinemeta.version         = "3.0.13";
    cinemeta.description     = "Official Stremio Movie & Series Metadata";
    cinemeta.transportUrl    = std::string(kCinemetaBase) + "/manifest.json";
    cinemeta.baseUrl         = kCinemetaBase;
    cinemeta.supportsCatalog = true;
    cinemeta.supportsMeta    = true;
    cinemeta.types           = {"movie", "series"};
    cinemeta.idPrefixes      = {"tt"};
    cinemeta.catalogs        = {
        {"movie",  "top",         "Popular Movies",  false, true, {"Action","Adventure","Animation","Comedy","Crime","Drama","Fantasy","Horror","Mystery","Romance","Sci-Fi","Thriller"}},
        {"series", "top",         "Popular Series",  false, true, {"Action","Adventure","Animation","Comedy","Crime","Drama","Fantasy","Horror","Mystery","Romance","Sci-Fi","Thriller"}},
        {"movie",  "imdbRating",  "Featured Movies", false, false, {}},
        {"series", "imdbRating",  "Featured Series", false, false, {}},
    };
    addons_.push_back(std::move(cinemeta));
}

bool StremioClient::loadSession() {
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = storageDir_ + "/stremio_session.json";
    }
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;

    try {
        json j;
        ifs >> j;
        std::lock_guard<std::mutex> lock(mutex_);
        session_.authKey = jsonStr(j, "authKey");
        session_.email   = jsonStr(j, "email");
        session_.userId  = jsonStr(j, "userId");
        return session_.isLoggedIn();
    } catch (...) {
        return false;
    }
}

bool StremioClient::saveSession() {
    std::string path;
    json j;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path         = storageDir_ + "/stremio_session.json";
        j["authKey"] = session_.authKey;
        j["email"]   = session_.email;
        j["userId"]  = session_.userId;
    }
    std::ofstream ofs(path);
    if (!ofs.is_open()) return false;
    ofs << j.dump(2);
    return ofs.good();
}

void StremioClient::logout() {
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        session_ = AuthSession{};
        addons_.clear();
        rawAddonEntriesJson_.clear();
        continueWatching_.clear();
        library_.clear();
        watchedBitfields_.clear();
        watchedFlags_.clear();
        ensureDefaultAddonsLocked();
        path = storageDir_ + "/stremio_session.json";
    }
    std::remove(path.c_str());
}

AuthSession StremioClient::session() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return session_;
}

bool StremioClient::isLoggedIn() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return session_.isLoggedIn();
}

std::vector<AddonManifest> StremioClient::addons() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return addons_;
}

bool StremioClient::hasCustomMetaAddon() const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& a : addons_) {
        if (a.supportsMeta && !a.baseUrl.empty() &&
            a.baseUrl.find("v3-cinemeta.strem.io") == std::string::npos &&
            a.baseUrl.find("127.0.0.1") == std::string::npos &&
            a.baseUrl.find("localhost") == std::string::npos) {
            return true;
        }
    }
    return false;
}

std::pair<std::string, std::string> StremioClient::resolveDiscoverCatalog(const std::string& type,
                                                                          const std::string& kind) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& a : addons_) {
        if (!a.supportsCatalog || a.baseUrl.empty()) continue;
        if (a.baseUrl.find("v3-cinemeta.strem.io") != std::string::npos) continue;
        std::string want1 = (kind == "top") ? "tmdb.top" : "tmdb.trending";
        std::string want2 = (kind == "top") ? "tmdb.trending" : "tmdb.latest";
        for (const auto& c : a.catalogs) {
            if (c.type == type && !c.requiresSearch && c.id == want1) {
                return {a.baseUrl, c.id};
            }
        }
        for (const auto& c : a.catalogs) {
            if (c.type == type && !c.requiresSearch && c.id == want2) {
                return {a.baseUrl, c.id};
            }
        }
    }
    return {kCinemetaBase, kind};
}

std::vector<MetaItem> StremioClient::continueWatching() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return continueWatching_;
}

std::vector<MetaItem> StremioClient::libraryItems() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return library_;
}

bool StremioClient::isInLibrary(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& it : library_) {
        if (it.id == id) return true;
    }
    return false;
}

std::string StremioClient::getWatchedBitfield(const std::string& itemId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = watchedBitfields_.find(itemId);
    return (it != watchedBitfields_.end()) ? it->second : "";
}

bool StremioClient::isItemWatched(const std::string& itemId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = watchedFlags_.find(itemId);
    return (it != watchedFlags_.end()) && it->second;
}

bool StremioClient::isEpisodeWatched(const MetaItem& meta, const std::string& videoId) const {
    std::string bf = meta.watchedBitfield;
    if (bf.empty()) bf = getWatchedBitfield(meta.id);
    if (bf.empty() || meta.videos.empty()) return false;

    auto dec = decodeWatchedBitfield(bf);
    if (!dec.valid) return false;
    int anchorIdx = findVideoIndex(meta.videos, dec.anchorId);
    int targetIdx = findVideoIndex(meta.videos, videoId);
    if (targetIdx < 0) return false;
    if (anchorIdx < 0) {
        // Fallback: direct index match when anchor matches length/index
        return getBit(dec.bytes, targetIdx);
    }
    int bitPos = targetIdx - anchorIdx + dec.anchorPos;
    return getBit(dec.bytes, bitPos);
}

QrLinkCode StremioClient::createQrLink() {
    QrLinkCode out;
    auto res = HttpClient::get(std::string(kLinkApi) + "/create?type=Create", 10);
    if (!res.ok()) {
        out.error = !res.error.empty() ? res.error : ("HTTP " + std::to_string(res.statusCode));
        return out;
    }
    try {
        auto j = json::parse(res.body);
        if (j.contains("result") && j["result"].is_object()) {
            const auto& r = j["result"];
            out.code      = jsonStr(r, "code");
            out.link      = jsonStr(r, "link");
            out.qrcodeUrl = jsonStr(r, "qrcode");
        } else if (j.contains("error") && j["error"].is_object()) {
            out.error = jsonStr(j["error"], "message", "Link API error");
        }
    } catch (const std::exception& e) {
        out.error = e.what();
    }
    return out;
}

bool StremioClient::pollQrLink(const std::string& code, std::string* outError) {
    if (code.empty()) return false;
    auto res = HttpClient::get(
        std::string(kLinkApi) + "/read?type=Read&code=" + HttpClient::urlEncode(code), 8);
    if (!res.ok()) {
        if (outError) *outError = res.error;
        return false;
    }
    try {
        auto j = json::parse(res.body);
        if (j.contains("result") && j["result"].is_object()) {
            const auto& r = j["result"];
            std::string authKey = jsonStr(r, "authKey");
            if (!authKey.empty()) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    session_.authKey = authKey;
                    if (r.contains("user") && r["user"].is_object()) {
                        session_.email  = jsonStr(r["user"], "email");
                        session_.userId = jsonStr(r["user"], "_id");
                    }
                }
                saveSession();
                syncCloudAccount(outError);
                return true;
            }
        }
    } catch (...) {
    }
    return false;
}

bool StremioClient::loginWithPassword(const std::string& email, const std::string& password, std::string* outError) {
    if (email.empty() || password.empty()) {
        if (outError) *outError = "Email and password required";
        return false;
    }
    json req = {{"type", "Login"}, {"email", email}, {"password", password}, {"facebook", false}};
    auto res = HttpClient::postJson(std::string(kStremioApi) + "/login", req.dump(), 12);
    if (!res.ok()) {
        if (outError) *outError = !res.error.empty() ? res.error : ("HTTP " + std::to_string(res.statusCode));
        return false;
    }
    try {
        auto j = json::parse(res.body);
        if (j.contains("error") && j["error"].is_object()) {
            if (outError) *outError = jsonStr(j["error"], "message", "Login failed");
            return false;
        }
        if (j.contains("result") && j["result"].is_object()) {
            const auto& r = j["result"];
            std::string authKey = jsonStr(r, "authKey");
            if (!authKey.empty()) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    session_.authKey = authKey;
                    session_.email   = email;
                    if (r.contains("user") && r["user"].is_object()) {
                        session_.email  = jsonStr(r["user"], "email", email);
                        session_.userId = jsonStr(r["user"], "_id");
                    }
                }
                saveSession();
                syncCloudAccount(outError);
                return true;
            }
        }
    } catch (const std::exception& e) {
        if (outError) *outError = e.what();
    }
    if (outError && outError->empty()) *outError = "Invalid login response";
    return false;
}

AddonManifest StremioClient::parseAddonEntry(const std::string& transportUrl, const void* manifestJsonPtr) {
    const auto& m = *static_cast<const json*>(manifestJsonPtr);
    AddonManifest a;
    a.transportUrl = transportUrl;
    a.baseUrl      = stripManifestSuffix(transportUrl);
    a.id           = jsonStr(m, "id");
    a.name         = jsonStr(m, "name", a.id);
    a.version      = jsonStr(m, "version");
    a.description  = jsonStr(m, "description");
    if (m.contains("behaviorHints") && m["behaviorHints"].is_object()) {
        a.configurable = jsonBool(m["behaviorHints"], "configurable", false);
    }

    if (m.contains("types") && m["types"].is_array()) {
        for (const auto& t : m["types"]) {
            if (t.is_string()) a.types.push_back(t.get<std::string>());
        }
    }
    if (m.contains("idPrefixes") && m["idPrefixes"].is_array()) {
        for (const auto& p : m["idPrefixes"]) {
            if (p.is_string()) a.idPrefixes.push_back(p.get<std::string>());
        }
    }
    if (m.contains("resources") && m["resources"].is_array()) {
        for (const auto& r : m["resources"]) {
            std::string rname;
            if (r.is_string()) {
                rname = r.get<std::string>();
            } else if (r.is_object()) {
                rname = jsonStr(r, "name");
                if (r.contains("types") && r["types"].is_array()) {
                    for (const auto& t : r["types"]) {
                        if (t.is_string()) {
                            std::string s = t.get<std::string>();
                            if (std::find(a.types.begin(), a.types.end(), s) == a.types.end()) {
                                a.types.push_back(std::move(s));
                            }
                        }
                    }
                }
                if (r.contains("idPrefixes") && r["idPrefixes"].is_array()) {
                    for (const auto& p : r["idPrefixes"]) {
                        if (p.is_string()) {
                            std::string s = p.get<std::string>();
                            if (std::find(a.idPrefixes.begin(), a.idPrefixes.end(), s) == a.idPrefixes.end()) {
                                a.idPrefixes.push_back(std::move(s));
                            }
                        }
                    }
                }
            }
            if (rname == "stream") a.supportsStream = true;
            else if (rname == "meta") a.supportsMeta = true;
            else if (rname == "catalog") a.supportsCatalog = true;
            else if (rname == "subtitles") a.supportsSubtitles = true;
        }
    }
    if (m.contains("catalogs") && m["catalogs"].is_array()) {
        for (const auto& c : m["catalogs"]) {
            if (!c.is_object()) continue;
            AddonCatalogRef ref;
            ref.type = jsonStr(c, "type");
            ref.id   = jsonStr(c, "id");
            ref.name = jsonStr(c, "name", ref.id);
            if (c.contains("extra") && c["extra"].is_array()) {
                for (const auto& ex : c["extra"]) {
                    if (!ex.is_object()) continue;
                    std::string ename = jsonStr(ex, "name");
                    if (ename == "search") {
                        ref.supportsSearch = true;
                        if (jsonBool(ex, "isRequired", false)) ref.requiresSearch = true;
                    } else if (ename == "genre" && ex.contains("options") && ex["options"].is_array()) {
                        for (const auto& opt : ex["options"]) {
                            if (opt.is_string() && !opt.get<std::string>().empty()) {
                                ref.genres.push_back(opt.get<std::string>());
                            }
                        }
                    }
                }
            }
            if (c.contains("extraSupported") && c["extraSupported"].is_array()) {
                for (const auto& ex : c["extraSupported"]) {
                    if (ex.is_string() && ex.get<std::string>() == "search") ref.supportsSearch = true;
                }
            }
            if (c.contains("genres") && c["genres"].is_array() && ref.genres.empty()) {
                for (const auto& opt : c["genres"]) {
                    if (opt.is_string() && !opt.get<std::string>().empty()) {
                        ref.genres.push_back(opt.get<std::string>());
                    }
                }
            }
            if (!ref.type.empty() && !ref.id.empty()) {
                a.catalogs.push_back(std::move(ref));
            }
        }
    }
    return a;
}

bool StremioClient::pushAddonCollectionLocked(const std::string& authKey, std::string* outError) {
    if (authKey.empty()) {
        if (outError) *outError = "Sign in first";
        return false;
    }
    json arr = json::array();
    for (const auto& raw : rawAddonEntriesJson_) {
        try {
            arr.push_back(json::parse(raw));
        } catch (...) {
        }
    }
    json req = {
        {"type", "AddonCollectionSet"},
        {"authKey", authKey},
        {"addons", arr}
    };
    auto res = HttpClient::postJson(std::string(kStremioApi) + "/addonCollectionSet", req.dump(), 15);
    if (!res.ok()) {
        if (outError) *outError = res.error;
        return false;
    }
    return true;
}

bool StremioClient::installAddon(const std::string& manifestUrl, std::string* outError) {
    std::string url = manifestUrl;
    if (url.empty()) {
        if (outError) *outError = "Empty URL";
        return false;
    }
    if (url.rfind("stremio://", 0) == 0) url = "https://" + url.substr(10);
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) url = "https://" + url;
    if (url.find("/manifest.json") == std::string::npos) {
        if (url.back() == '/') url += "manifest.json";
        else url += "/manifest.json";
    }

    auto res = HttpClient::get(url, 12);
    if (!res.ok()) {
        if (outError) *outError = "Failed to fetch manifest (" + std::to_string(res.statusCode) + ")";
        return false;
    }
    json manifest;
    try {
        manifest = json::parse(res.body);
        if (!manifest.is_object() || jsonStr(manifest, "id").empty()) {
            if (outError) *outError = "Invalid Stremio addon manifest";
            return false;
        }
    } catch (const std::exception& e) {
        if (outError) *outError = e.what();
        return false;
    }

    AddonManifest parsed = parseAddonEntry(url, &manifest);
    json entry = {
        {"transportUrl", url},
        {"transportName", "http"},
        {"manifest", manifest},
        {"flags", {{"official", false}, {"protected", false}}}
    };

    std::string authKey;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        authKey = session_.authKey;
        // Replace existing if same transportUrl, else append
        bool replaced = false;
        for (size_t i = 0; i < addons_.size(); ++i) {
            if (addons_[i].transportUrl == url) {
                addons_[i] = parsed;
                if (i < rawAddonEntriesJson_.size()) rawAddonEntriesJson_[i] = entry.dump();
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            addons_.push_back(parsed);
            rawAddonEntriesJson_.push_back(entry.dump());
        }
        if (!authKey.empty()) {
            return pushAddonCollectionLocked(authKey, outError);
        }
    }
    return true;
}

bool StremioClient::uninstallAddon(const std::string& transportUrl, std::string* outError) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_.authKey.empty()) {
        if (outError) *outError = "Sign in to manage cloud addons";
        return false;
    }
    size_t idx = addons_.size();
    for (size_t i = 0; i < addons_.size(); ++i) {
        if (addons_[i].transportUrl == transportUrl) {
            idx = i;
            break;
        }
    }
    if (idx >= addons_.size()) return false;
    addons_.erase(addons_.begin() + static_cast<ptrdiff_t>(idx));
    if (idx < rawAddonEntriesJson_.size()) {
        rawAddonEntriesJson_.erase(rawAddonEntriesJson_.begin() + static_cast<ptrdiff_t>(idx));
    }
    return pushAddonCollectionLocked(session_.authKey, outError);
}

bool StremioClient::reorderAddon(const std::string& transportUrl, int delta, std::string* outError) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_.authKey.empty()) {
        if (outError) *outError = "Sign in to reorder addons";
        return false;
    }
    int idx = -1;
    for (size_t i = 0; i < addons_.size(); ++i) {
        if (addons_[i].transportUrl == transportUrl) {
            idx = static_cast<int>(i);
            break;
        }
    }
    int target = idx + delta;
    if (idx < 0 || target < 0 || target >= static_cast<int>(addons_.size())) return false;
    std::swap(addons_[idx], addons_[target]);
    if (idx < static_cast<int>(rawAddonEntriesJson_.size()) &&
        target < static_cast<int>(rawAddonEntriesJson_.size())) {
        std::swap(rawAddonEntriesJson_[idx], rawAddonEntriesJson_[target]);
    }
    return pushAddonCollectionLocked(session_.authKey, outError);
}

bool StremioClient::syncCloudAccount(std::string* outError) {
    std::string authKey;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        authKey = session_.authKey;
    }
    if (authKey.empty()) return false;

    // Fire getUser + addonCollectionGet + datastoreGet IN PARALLEL (~3x faster cold startup!)
    json userReq   = {{"type", "GetUser"}, {"authKey", authKey}};
    json addonsReq = {{"type", "AddonCollectionGet"}, {"authKey", authKey}, {"update", true}};
    json libReq    = {
        {"authKey", authKey},
        {"collection", "libraryItem"},
        {"ids", json::array()},
        {"all", true},
    };
    auto futUser = std::async(std::launch::async, [body = userReq.dump()]() {
        return HttpClient::postJson(std::string(kStremioApi) + "/getUser", body, 10);
    });
    auto futAddons = std::async(std::launch::async, [body = addonsReq.dump()]() {
        return HttpClient::postJson(std::string(kStremioApi) + "/addonCollectionGet", body, 15);
    });
    auto futLib = std::async(std::launch::async, [body = libReq.dump()]() {
        return HttpClient::postJson(std::string(kStremioApi) + "/datastoreGet", body, 15);
    });

    // 1. Parse user info (email)
    {
        auto res = futUser.get();
        if (res.ok()) {
            try {
                auto j = json::parse(res.body);
                if (j.contains("result") && j["result"].is_object()) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    session_.email  = jsonStr(j["result"], "email", session_.email);
                    session_.userId = jsonStr(j["result"], "_id", session_.userId);
                }
            } catch (...) {
            }
        }
    }

    // 2. Parse Addon Collection (pulls all user-configured addons from Stremio account)
    {
        auto res = futAddons.get();
        if (!res.ok()) {
            if (outError) *outError = "addonCollectionGet failed: " + res.error;
            // Drain remaining future cleanly before returning
            (void)futLib.get();
            return false;
        }
        try {
            auto j = json::parse(res.body);
            if (j.contains("result") && j["result"].contains("addons") && j["result"]["addons"].is_array()) {
                std::vector<AddonManifest> parsed;
                std::vector<std::string> rawEntries;
                for (const auto& entry : j["result"]["addons"]) {
                    if (!entry.is_object()) continue;
                    std::string turl = jsonStr(entry, "transportUrl");
                    if (turl.empty() || !entry.contains("manifest") || !entry["manifest"].is_object())
                        continue;
                    parsed.push_back(parseAddonEntry(turl, &entry["manifest"]));
                    rawEntries.push_back(entry.dump());
                }
                std::lock_guard<std::mutex> lock(mutex_);
                addons_              = std::move(parsed);
                rawAddonEntriesJson_ = std::move(rawEntries);
                ensureDefaultAddonsLocked();
                brls::Logger::info("stremio: synced {} cloud addons", addons_.size());
                for (const auto& a : addons_) {
                    brls::Logger::info("stremio: addon '{}' [stream={} meta={} cat={} sub={}] {}",
                                       a.name, a.supportsStream ? 1 : 0, a.supportsMeta ? 1 : 0,
                                       a.supportsCatalog ? 1 : 0, a.supportsSubtitles ? 1 : 0, a.baseUrl);
                }
            }
        } catch (const std::exception& e) {
            if (outError) *outError = e.what();
        }
    }

    // 3. Parse Library & Continue Watching via datastoreGet (with full watched bitfield & sort metadata!)
    {
        auto res = futLib.get();
        if (res.ok()) {
            try {
                auto j = json::parse(res.body);
                if (j.contains("result") && j["result"].is_array()) {
                    struct ScoredItem {
                        std::string sortKey;
                        MetaItem item;
                    };
                    std::vector<ScoredItem> cw;
                    std::vector<ScoredItem> lib;
                    std::unordered_map<std::string, std::string> bitfields;
                    std::unordered_map<std::string, bool> wflags;

                    for (const auto& it : j["result"]) {
                        if (!it.is_object()) continue;
                        bool isRemoved = jsonBool(it, "removed", false);
                        bool isTemp    = jsonBool(it, "temp", false);
                        if (isRemoved && !isTemp) continue;

                        MetaItem m;
                        m.id          = jsonStr(it, "_id");
                        m.name        = jsonStr(it, "name");
                        m.type        = jsonStr(it, "type", "movie");
                        m.poster      = jsonStr(it, "poster");
                        m.releaseInfo = jsonStr(it, "year");
                        if (m.id.empty() || m.name.empty()) continue;

                        std::string lastWatched;
                        bool hasProgress = false;
                        if (it.contains("state") && it["state"].is_object()) {
                            const auto& st   = it["state"];
                            lastWatched      = jsonStr(st, "lastWatched");
                            m.lastWatchedIso = lastWatched;
                            m.lastVideoId    = jsonStr(st, "video_id");
                            m.watchedBitfield = jsonStr(st, "watched");
                            m.timesWatched   = static_cast<int>(jsonInt64(st, "timesWatched", 0));
                            m.flaggedWatched = static_cast<int>(jsonInt64(st, "flaggedWatched", 0));
                            m.timeOffsetMs   = jsonInt64(st, "timeOffset", 0);
                            m.durationMs     = jsonInt64(st, "duration", 0);
                            if (m.durationMs > 0 && m.timeOffsetMs > 0) {
                                m.watchProgress = std::min(1.0f,
                                    static_cast<float>(m.timeOffsetMs) / static_cast<float>(m.durationMs));
                            }
                            if (!m.watchedBitfield.empty()) bitfields[m.id] = m.watchedBitfield;
                            if (m.timesWatched > 0 || m.flaggedWatched > 0) wflags[m.id] = true;

                            hasProgress = (!lastWatched.empty() && m.timeOffsetMs > 0 &&
                                           (m.durationMs == 0 || m.watchProgress <= 0.95f));
                        }

                        if (hasProgress && m.type != "other") {
                            cw.push_back({lastWatched, m});
                        }
                        if (!isRemoved && !isTemp) {
                            std::string mtime = jsonStr(it, "_mtime", lastWatched);
                            lib.push_back({mtime, m});
                        }
                    }

                    auto descSort = [](const ScoredItem& a, const ScoredItem& b) {
                        return a.sortKey > b.sortKey;
                    };
                    std::sort(cw.begin(), cw.end(), descSort);
                    std::sort(lib.begin(), lib.end(), descSort);

                    std::vector<MetaItem> cwOut, libOut;
                    for (size_t i = 0; i < cw.size() && i < 30; ++i) cwOut.push_back(std::move(cw[i].item));
                    for (size_t i = 0; i < lib.size() && i < 300; ++i) libOut.push_back(std::move(lib[i].item));

                    std::lock_guard<std::mutex> lock(mutex_);
                    continueWatching_ = std::move(cwOut);
                    library_          = std::move(libOut);
                    watchedBitfields_ = std::move(bitfields);
                    watchedFlags_     = std::move(wflags);
                    brls::Logger::info("stremio: synced {} Continue Watching, {} Library items",
                                       continueWatching_.size(), library_.size());
                }
            } catch (...) {
            }
        }
    }

    saveSession();
    return true;
}

bool StremioClient::toggleLibrary(const MetaItem& item, std::string* outError) {
    std::string authKey;
    std::string prevWatched;
    bool currentlyIn = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        authKey = session_.authKey;
        auto wit = watchedBitfields_.find(item.id);
        if (wit != watchedBitfields_.end()) prevWatched = wit->second;
        for (const auto& l : library_) {
            if (l.id == item.id) {
                currentlyIn = true;
                break;
            }
        }
    }
    if (authKey.empty()) {
        if (outError) *outError = "Sign in with Stremio QR first";
        return false;
    }

    std::string now = isoNowUtc();
    json change = {
        {"_id", item.id},
        {"name", item.name},
        {"type", item.type},
        {"poster", item.bestPosterSmall()},
        {"posterShape", "poster"},
        {"removed", currentlyIn},
        {"temp", false},
        {"_ctime", now},
        {"_mtime", now},
        {"state", {
            {"lastWatched", item.lastWatchedIso.empty() ? now : item.lastWatchedIso},
            {"timeWatched", 0},
            {"timeOffset", item.timeOffsetMs},
            {"overallTimeWatched", 0},
            {"timesWatched", item.timesWatched},
            {"flaggedWatched", item.flaggedWatched},
            {"duration", item.durationMs},
            {"video_id", item.lastVideoId},
            {"watched", prevWatched},
            {"noNotif", false}
        }}
    };

    json req = {
        {"authKey", authKey},
        {"collection", "libraryItem"},
        {"changes", json::array({change})}
    };

    auto res = HttpClient::postJson(std::string(kStremioApi) + "/datastorePut", req.dump(), 12);
    if (!res.ok()) {
        if (outError) *outError = res.error;
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (currentlyIn) {
        library_.erase(std::remove_if(library_.begin(), library_.end(),
                                      [&](const MetaItem& m) { return m.id == item.id; }),
                       library_.end());
    } else {
        library_.insert(library_.begin(), item);
    }
    return true;
}

bool StremioClient::dismissContinueWatching(const MetaItem& item) {
    return clearWatchProgress(item);
}

bool StremioClient::clearWatchProgress(const MetaItem& item) {
    std::string authKey;
    std::string prevWatched;
    bool inLib = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        authKey = session_.authKey;
        auto wit = watchedBitfields_.find(item.id);
        if (wit != watchedBitfields_.end()) prevWatched = wit->second;
        for (const auto& l : library_) {
            if (l.id == item.id) { inLib = true; break; }
        }
    }
    if (authKey.empty() || item.id.empty()) return false;

    std::string now = isoNowUtc();
    json change = {
        {"_id", item.id},
        {"name", item.name},
        {"type", item.type},
        {"poster", item.bestPosterSmall()},
        {"posterShape", "poster"},
        {"removed", !inLib},
        {"temp", !inLib},
        {"_ctime", now},
        {"_mtime", now},
        {"state", {
            {"lastWatched", ""},
            {"timeWatched", 0},
            {"timeOffset", 0},
            {"overallTimeWatched", 0},
            {"timesWatched", item.timesWatched},
            {"flaggedWatched", item.flaggedWatched},
            {"duration", 0},
            {"video_id", ""},
            {"watched", prevWatched},
            {"noNotif", false}
        }}
    };
    json req = {{"authKey", authKey}, {"collection", "libraryItem"}, {"changes", json::array({change})}};
    auto res = HttpClient::postJson(std::string(kStremioApi) + "/datastorePut", req.dump(), 10);
    if (!res.ok()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    continueWatching_.erase(
        std::remove_if(continueWatching_.begin(), continueWatching_.end(),
                       [&](const MetaItem& m) { return m.id == item.id; }),
        continueWatching_.end());
    for (auto& l : library_) {
        if (l.id == item.id) {
            l.timeOffsetMs  = 0;
            l.watchProgress = 0.0f;
            l.lastVideoId.clear();
        }
    }
    return true;
}

bool StremioClient::markItemWatched(const MetaItem& item, bool watched) {
    std::string authKey;
    std::string prevWatched;
    bool inLib = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        authKey = session_.authKey;
        auto wit = watchedBitfields_.find(item.id);
        if (wit != watchedBitfields_.end()) prevWatched = wit->second;
        for (const auto& l : library_) {
            if (l.id == item.id) { inLib = true; break; }
        }
    }
    if (authKey.empty() || item.id.empty()) return false;

    std::string now = isoNowUtc();
    json change = {
        {"_id", item.id},
        {"name", item.name},
        {"type", item.type},
        {"poster", item.bestPosterSmall()},
        {"posterShape", "poster"},
        {"removed", !inLib},
        {"temp", !inLib},
        {"_ctime", now},
        {"_mtime", now},
        {"state", {
            {"lastWatched", now},
            {"timeWatched", 0},
            {"timeOffset", 0},
            {"overallTimeWatched", 0},
            {"timesWatched", watched ? std::max(1, item.timesWatched + 1) : 0},
            {"flaggedWatched", watched ? 1 : 0},
            {"duration", item.durationMs},
            {"video_id", item.lastVideoId},
            {"watched", prevWatched},
            {"noNotif", false}
        }}
    };
    json req = {{"authKey", authKey}, {"collection", "libraryItem"}, {"changes", json::array({change})}};
    auto res = HttpClient::postJson(std::string(kStremioApi) + "/datastorePut", req.dump(), 10);
    if (!res.ok()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    watchedFlags_[item.id] = watched;
    if (watched) {
        continueWatching_.erase(
            std::remove_if(continueWatching_.begin(), continueWatching_.end(),
                           [&](const MetaItem& m) { return m.id == item.id; }),
            continueWatching_.end());
    }
    for (auto& l : library_) {
        if (l.id == item.id) {
            l.flaggedWatched = watched ? 1 : 0;
            l.timesWatched   = watched ? std::max(1, l.timesWatched) : 0;
            if (watched) { l.timeOffsetMs = 0; l.watchProgress = 0.0f; }
        }
    }
    return true;
}

bool StremioClient::markEpisodeWatched(const MetaItem& meta, const std::string& videoId, bool watched) {
    if (meta.id.empty() || videoId.empty() || meta.videos.empty()) return false;
    int targetIdx = findVideoIndex(meta.videos, videoId);
    if (targetIdx < 0) return false;

    std::string authKey;
    std::string existingBf = meta.watchedBitfield;
    bool inLib = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        authKey = session_.authKey;
        if (existingBf.empty()) {
            auto wit = watchedBitfields_.find(meta.id);
            if (wit != watchedBitfields_.end()) existingBf = wit->second;
        }
        for (const auto& l : library_) {
            if (l.id == meta.id) { inLib = true; break; }
        }
    }
    if (authKey.empty()) return false;

    // Decode existing bitfield onto current meta.videos index space (lossless!)
    std::vector<uint8_t> bits((meta.videos.size() + 7) / 8, 0);
    if (!existingBf.empty()) {
        auto dec = decodeWatchedBitfield(existingBf);
        if (dec.valid) {
            int anchorIdx = findVideoIndex(meta.videos, dec.anchorId);
            for (size_t i = 0; i < meta.videos.size(); ++i) {
                int bitPos = (anchorIdx >= 0) ? (static_cast<int>(i) - anchorIdx + dec.anchorPos)
                                              : static_cast<int>(i);
                if (getBit(dec.bytes, bitPos)) setBit(bits, static_cast<int>(i), true);
            }
        }
    }
    setBit(bits, targetIdx, watched);
    std::string newBf = encodeWatchedBitfield(videoId, targetIdx, bits);

    std::string now = isoNowUtc();
    json change = {
        {"_id", meta.id},
        {"name", meta.name},
        {"type", meta.type},
        {"poster", meta.bestPosterSmall()},
        {"posterShape", "poster"},
        {"removed", !inLib},
        {"temp", !inLib},
        {"_ctime", now},
        {"_mtime", now},
        {"state", {
            {"lastWatched", now},
            {"timeWatched", 0},
            {"timeOffset", 0},
            {"overallTimeWatched", 0},
            {"timesWatched", meta.timesWatched},
            {"flaggedWatched", meta.flaggedWatched},
            {"duration", meta.durationMs},
            {"video_id", videoId},
            {"watched", newBf},
            {"noNotif", false}
        }}
    };
    json req = {{"authKey", authKey}, {"collection", "libraryItem"}, {"changes", json::array({change})}};
    auto res = HttpClient::postJson(std::string(kStremioApi) + "/datastorePut", req.dump(), 10);
    if (!res.ok()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    watchedBitfields_[meta.id] = newBf;
    for (auto& l : library_) {
        if (l.id == meta.id) l.watchedBitfield = newBf;
    }
    return true;
}

MetaItem StremioClient::parseMetaJson(const void* jsonPtr) {
    const auto& j = *static_cast<const json*>(jsonPtr);
    MetaItem m;
    m.id          = jsonStr(j, "id", jsonStr(j, "imdb_id"));
    m.type        = jsonStr(j, "type", "movie");
    m.name        = jsonStr(j, "name");
    m.poster      = jsonStr(j, "poster");
    m.background  = jsonStr(j, "background");
    m.logo        = jsonStr(j, "logo");
    m.description = jsonStr(j, "description");
    m.releaseInfo = jsonStr(j, "releaseInfo", jsonStr(j, "year"));
    m.runtime     = jsonStr(j, "runtime");
    m.imdbRating  = jsonStr(j, "imdbRating");

    // Extract YouTube trailer ID from meta.trailers or meta.trailerStreams
    if (j.contains("trailers") && j["trailers"].is_array() && !j["trailers"].empty()) {
        for (const auto& t : j["trailers"]) {
            if (t.is_object()) {
                std::string src = jsonStr(t, "source");
                if (!src.empty()) { m.trailerYtId = src; break; }
            }
        }
    }
    if (m.trailerYtId.empty() && j.contains("trailerStreams") && j["trailerStreams"].is_array()) {
        for (const auto& t : j["trailerStreams"]) {
            if (t.is_object()) {
                std::string yt = jsonStr(t, "ytId");
                if (!yt.empty()) { m.trailerYtId = yt; break; }
            }
        }
    }

    auto parseStrArray = [&](const char* key, std::vector<std::string>& out) {
        if (j.contains(key) && j[key].is_array()) {
            for (const auto& v : j[key]) {
                if (v.is_string()) out.push_back(v.get<std::string>());
            }
        }
    };
    parseStrArray("genres", m.genres);
    if (m.genres.empty()) parseStrArray("genre", m.genres);
    parseStrArray("cast", m.cast);
    parseStrArray("director", m.director);

    if (j.contains("videos") && j["videos"].is_array()) {
        for (const auto& v : j["videos"]) {
            if (!v.is_object()) continue;
            VideoEpisode ep;
            ep.id        = jsonStr(v, "id");
            ep.title     = jsonStr(v, "title", jsonStr(v, "name"));
            ep.thumbnail = jsonStr(v, "thumbnail");
            ep.overview  = jsonStr(v, "overview");
            ep.released  = jsonStr(v, "released");
            ep.season    = static_cast<int>(jsonInt64(v, "season", 0));
            ep.episode   = static_cast<int>(jsonInt64(v, "episode", jsonInt64(v, "number", 0)));
            if (!ep.id.empty()) m.videos.push_back(std::move(ep));
        }
    }
    return m;
}

std::vector<MetaItem> StremioClient::fetchCatalog(const std::string& addonBaseUrl,
                                                  const std::string& type,
                                                  const std::string& catalogId,
                                                  const std::string& extra) {
    std::vector<MetaItem> out;
    std::string url = addonBaseUrl + "/catalog/" + HttpClient::urlEncode(type) + "/" +
                      HttpClient::urlEncode(catalogId);
    if (!extra.empty()) {
        url += "/" + extra;
    }
    url += ".json";

    auto res = HttpClient::get(url, 12);
    if (!res.ok()) {
        brls::Logger::warning("stremio: catalog fetch failed {}: {}", url, res.error);
        return out;
    }
    const bool isCustom = (addonBaseUrl.find("v3-cinemeta.strem.io") == std::string::npos);
    try {
        auto j = json::parse(res.body);
        if (j.contains("metas") && j["metas"].is_array()) {
            size_t limit = std::min<size_t>(j["metas"].size(), 24);
            out.reserve(limit);
            for (size_t i = 0; i < limit; ++i) {
                if (!j["metas"][i].is_object()) continue;
                MetaItem m = parseMetaJson(&j["metas"][i]);
                m.fromCustomAddon = isCustom;
                if (!m.id.empty() && !m.name.empty()) {
                    out.push_back(std::move(m));
                }
            }
        }
    } catch (const std::exception& e) {
        brls::Logger::warning("stremio: catalog parse error: {}", e.what());
    }
    return out;
}

std::vector<CatalogRow> StremioClient::fetchHomeBoard() {
    std::vector<CatalogRow> rows;

    // 1. Continue Watching (if logged in & non-empty)
    auto cw = continueWatching();
    if (!cw.empty()) {
        rows.push_back({"continue_watching", tr("CONTINUE_WATCHING", "Continue Watching"), "mixed", std::move(cw), "", ""});
    }

    // 2. Multi-Addon Home Board: pull top catalogs from user's installed catalog addons
    //    (TMDB first, plus any additional custom catalog addons like Streaming Catalogs / Cyberflix!),
    //    falling back seamlessly to Cinemeta!
    struct Spec {
        std::string id;
        std::string title;
        std::string type;
        std::string baseUrl;
        std::string catalogId;
    };
    std::string popWord  = tr("DISCOVER_TOP", "Popular");
    std::string featWord = tr("DISCOVER_FEATURED", "Featured");
    std::string movWord  = tr("STREMIO_TV_NAV_MOVIES", "Movies");
    std::string serWord  = tr("STREMIO_TV_NAV_SERIES", "Series");

    std::vector<Spec> specs;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // First pass: TMDB (up to 4 core rows: Trending & Popular Movies/Series)
        for (const auto& a : addons_) {
            if (!a.supportsCatalog || a.baseUrl.empty()) continue;
            if (a.baseUrl.find("v3-cinemeta.strem.io") != std::string::npos) continue;
            if (a.baseUrl.find("127.0.0.1") != std::string::npos) continue;

            auto pickCat = [&](const std::string& type, const std::string& catId) -> const AddonCatalogRef* {
                for (const auto& c : a.catalogs) {
                    if (c.type == type && !c.requiresSearch && c.id == catId) return &c;
                }
                return nullptr;
            };
            const AddonCatalogRef* trMov  = pickCat("movie", "tmdb.trending");
            const AddonCatalogRef* trSer  = pickCat("series", "tmdb.trending");
            const AddonCatalogRef* topMov = pickCat("movie", "tmdb.top");
            const AddonCatalogRef* topSer = pickCat("series", "tmdb.top");
            if (trMov || trSer || topMov || topSer) {
                if (trMov)  specs.push_back({"custom_tr_mov",  trMov->name + " — " + movWord,  "movie",  a.baseUrl, trMov->id});
                if (trSer)  specs.push_back({"custom_tr_ser",  trSer->name + " — " + serWord,  "series", a.baseUrl, trSer->id});
                if (topMov) specs.push_back({"custom_top_mov", topMov->name + " — " + movWord, "movie",  a.baseUrl, topMov->id});
                if (topSer) specs.push_back({"custom_top_ser", topSer->name + " — " + serWord, "series", a.baseUrl, topSer->id});
                continue;
            }
            // Any other custom catalog addon (up to 2 non-search rows per addon, max 8 total!)
            int addedForAddon = 0;
            for (const auto& c : a.catalogs) {
                if (c.requiresSearch || specs.size() >= 8 || addedForAddon >= 2) break;
                std::string typeLbl = (c.type == "movie") ? movWord : (c.type == "series" ? serWord : c.type);
                std::string title   = c.name.empty() ? (a.name + " — " + typeLbl) : (c.name + " — " + typeLbl);
                specs.push_back({"addon_" + a.id + "_" + c.id + "_" + c.type, title, c.type, a.baseUrl, c.id});
                addedForAddon++;
            }
        }
    }
    if (specs.empty()) {
        specs = {
            {"pop_movies",  popWord + " — " + movWord,  "movie",  kCinemetaBase, "top"},
            {"pop_series",  popWord + " — " + serWord,  "series", kCinemetaBase, "top"},
            {"feat_movies", featWord + " — " + movWord, "movie",  kCinemetaBase, "imdbRating"},
            {"feat_series", featWord + " — " + serWord, "series", kCinemetaBase, "imdbRating"},
        };
    }

    std::vector<std::future<std::vector<MetaItem>>> futs;
    futs.reserve(specs.size());
    for (const auto& s : specs) {
        futs.push_back(std::async(std::launch::async, [this, s]() {
            return fetchCatalog(s.baseUrl, s.type, s.catalogId);
        }));
    }

    for (size_t i = 0; i < specs.size(); ++i) {
        auto items = futs[i].get();
        if (!items.empty()) {
            rows.push_back({specs[i].id, specs[i].title, specs[i].type, std::move(items),
                            specs[i].baseUrl, specs[i].catalogId});
        }
    }

    // Safety fallback to Cinemeta if custom addon catalogs all timed out / returned empty
    if (rows.size() <= (cw.empty() ? 0u : 1u)) {
        auto fm = std::async(std::launch::async, [this]() { return fetchCatalog(kCinemetaBase, "movie", "top"); });
        auto fs = std::async(std::launch::async, [this]() { return fetchCatalog(kCinemetaBase, "series", "top"); });
        auto mItems = fm.get();
        auto sItems = fs.get();
        if (!mItems.empty()) rows.push_back({"pop_movies", popWord + " — " + movWord, "movie", std::move(mItems), kCinemetaBase, "top"});
        if (!sItems.empty()) rows.push_back({"pop_series", popWord + " — " + serWord, "series", std::move(sItems), kCinemetaBase, "top"});
    }

    return rows;
}

std::vector<CatalogRow> StremioClient::fetchTypeBoard(const std::string& type) {
    std::vector<CatalogRow> rows;

    // 1. Continue Watching filtered to this media type (movie or series)
    auto cwAll = continueWatching();
    std::vector<MetaItem> cwType;
    for (const auto& m : cwAll) {
        if (m.type == type) cwType.push_back(m);
    }
    if (!cwType.empty()) {
        rows.push_back({"continue_watching", tr("CONTINUE_WATCHING", "Continue Watching"), type, std::move(cwType), "", ""});
    }

    struct Spec {
        std::string id;
        std::string title;
        std::string baseUrl;
        std::string catalogId;
        std::string extra;
    };
    std::string popWord  = tr("DISCOVER_TOP", "Popular");
    std::string featWord = tr("DISCOVER_FEATURED", "Featured");
    std::string typeWord = (type == "movie") ? tr("STREMIO_TV_NAV_MOVIES", "Movies")
                                             : tr("STREMIO_TV_NAV_SERIES", "Series");

    std::vector<Spec> specs;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Pull all non-search catalogs for this type from user's custom catalog addons (TMDB first!)
        for (const auto& a : addons_) {
            if (!a.supportsCatalog || a.baseUrl.empty()) continue;
            if (a.baseUrl.find("v3-cinemeta.strem.io") != std::string::npos) continue;
            if (a.baseUrl.find("127.0.0.1") != std::string::npos) continue;
            for (const auto& c : a.catalogs) {
                if (c.type != type || c.requiresSearch) continue;
                if (specs.size() >= 6) break;
                std::string label = c.name.empty() ? (a.name + " — " + typeWord) : (c.name + " — " + typeWord);
                specs.push_back({"type_" + a.id + "_" + c.id, label, a.baseUrl, c.id, ""});
            }
        }
    }

    // Add curated genre / Cinemeta rows so Movies & Series tabs always feel rich and complete!
    if (specs.size() < 3) {
        specs.push_back({"cin_top_" + type,  popWord + " — " + typeWord,  kCinemetaBase, "top", ""});
        specs.push_back({"cin_feat_" + type, featWord + " — " + typeWord, kCinemetaBase, "imdbRating", ""});
        specs.push_back({"cin_act_" + type,  tr("Action", "Action") + " — " + typeWord, kCinemetaBase, "top", "genre=Action"});
        specs.push_back({"cin_sci_" + type,  tr("Sci-Fi", "Sci-Fi") + " — " + typeWord, kCinemetaBase, "top", "genre=Sci-Fi"});
        specs.push_back({"cin_com_" + type,  tr("Comedy", "Comedy") + " — " + typeWord, kCinemetaBase, "top", "genre=Comedy"});
    }

    std::vector<std::future<std::vector<MetaItem>>> futs;
    futs.reserve(specs.size());
    for (const auto& s : specs) {
        futs.push_back(std::async(std::launch::async, [this, s, type]() {
            return fetchCatalog(s.baseUrl, type, s.catalogId, s.extra);
        }));
    }
    for (size_t i = 0; i < specs.size(); ++i) {
        auto items = futs[i].get();
        if (!items.empty()) {
            rows.push_back({specs[i].id, specs[i].title, type, std::move(items), specs[i].baseUrl, specs[i].catalogId});
        }
    }

    // Fallback to Cinemeta if custom addons returned nothing
    if (rows.size() <= (cwType.empty() ? 0u : 1u)) {
        auto topItems = fetchCatalog(kCinemetaBase, type, "top");
        if (!topItems.empty()) {
            rows.push_back({"cin_top_" + type, popWord + " — " + typeWord, type, std::move(topItems), kCinemetaBase, "top"});
        }
    }
    return rows;
}

std::vector<CatalogRow> StremioClient::searchAll(const std::string& query) {
    std::vector<CatalogRow> rows;
    if (query.empty()) return rows;
    std::string extra = "search=" + HttpClient::urlEncode(query);

    // Multi-Addon Search: collect searchable catalogs across ALL installed addons (TMDB/custom first, then Cinemeta!)
    struct SearchTarget {
        std::string rowId;
        std::string title;
        std::string type;
        std::string baseUrl;
        std::string catalogId;
    };
    std::vector<SearchTarget> targets;
    std::string movWord = tr("STREMIO_TV_NAV_MOVIES", "Movies");
    std::string serWord = tr("STREMIO_TV_NAV_SERIES", "Series");

    auto movCat = resolveDiscoverCatalog("movie", "top");
    auto serCat = resolveDiscoverCatalog("series", "top");
    targets.push_back({"search_movies", movWord, "movie", movCat.first, movCat.second});
    targets.push_back({"search_series", serWord, "series", serCat.first, serCat.second});

    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& a : addons_) {
            if (!a.supportsCatalog || a.baseUrl.empty()) continue;
            if (a.baseUrl == movCat.first || a.baseUrl == serCat.first ||
                a.baseUrl.find("v3-cinemeta.strem.io") != std::string::npos ||
                a.baseUrl.find("127.0.0.1") != std::string::npos) continue;
            for (const auto& c : a.catalogs) {
                if (!c.supportsSearch && !c.requiresSearch) continue;
                if (targets.size() >= 6) break;
                std::string tLbl = (c.type == "movie") ? movWord : (c.type == "series" ? serWord : c.type);
                targets.push_back({"search_" + a.id + "_" + c.id, a.name + " — " + tLbl, c.type, a.baseUrl, c.id});
            }
        }
    }

    std::vector<std::future<std::vector<MetaItem>>> futs;
    for (const auto& t : targets) {
        futs.push_back(std::async(std::launch::async, [this, t, extra]() {
            auto r = fetchCatalog(t.baseUrl, t.type, t.catalogId, extra);
            if (r.empty() && t.baseUrl != kCinemetaBase && (t.type == "movie" || t.type == "series")) {
                r = fetchCatalog(kCinemetaBase, t.type, "top", extra);
            }
            return r;
        }));
    }

    for (size_t i = 0; i < targets.size(); ++i) {
        auto items = futs[i].get();
        if (!items.empty()) {
            rows.push_back({targets[i].rowId, targets[i].title, targets[i].type, std::move(items), "", ""});
        }
    }
    return rows;
}

MetaItem StremioClient::fetchMeta(const std::string& type, const std::string& id, const MetaItem* fallback) {
    struct MetaCandidate {
        std::string name;
        std::string baseUrl;
        bool isCustom = false;
        int priority  = 10;
    };
    std::vector<MetaCandidate> metaBases;
    const bool isImdbId = (id.rfind("tt", 0) == 0);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& a : addons_) {
            if (!a.supportsMeta || a.baseUrl.empty()) continue;
            if (a.baseUrl.find("v3-cinemeta.strem.io") != std::string::npos) continue;
            if (a.baseUrl.find("127.0.0.1") != std::string::npos ||
                a.baseUrl.find("localhost") != std::string::npos) continue;
            if (!a.types.empty() &&
                std::find(a.types.begin(), a.types.end(), type) == a.types.end()) {
                continue;
            }
            const bool isTmdb = (a.id.find("tmdb") != std::string::npos ||
                                 a.baseUrl.find("tmdb") != std::string::npos);
            if (!a.idPrefixes.empty()) {
                bool match = false;
                for (const auto& p : a.idPrefixes) {
                    if (!p.empty() && id.rfind(p, 0) == 0) {
                        match = true;
                        break;
                    }
                    if (isImdbId && (p == "tmdb:" || isTmdb)) {
                        match = true;
                        break;
                    }
                }
                if (!match) continue;
            }
            int prio = isTmdb ? 0 : ((a.supportsCatalog && !a.supportsStream) ? 1 : 2);
            metaBases.push_back({a.name, a.baseUrl, true, prio});
        }
    }
    std::stable_sort(metaBases.begin(), metaBases.end(),
                     [](const MetaCandidate& x, const MetaCandidate& y) { return x.priority < y.priority; });
    metaBases.push_back({"Cinemeta", kCinemetaBase, false, 99});

    for (const auto& cand : metaBases) {
        std::string url = cand.baseUrl + "/meta/" +
                          HttpClient::urlEncode(type) + "/" +
                          HttpClient::urlEncode(id) + ".json";
        int timeoutSec = cand.isCustom ? 7 : 10;
        auto res = HttpClient::get(url, timeoutSec);
        if (!res.ok()) continue;
        try {
            auto j = json::parse(res.body);
            if (j.contains("meta") && j["meta"].is_object()) {
                MetaItem m = parseMetaJson(&j["meta"]);
                if (m.name.empty()) continue;
                m.fromCustomAddon = cand.isCustom;
                if (m.id.empty()) m.id = id;
                if (m.type.empty()) m.type = type;
                m.watchedBitfield = getWatchedBitfield(m.id);
                if (fallback) {
                    if (m.poster.empty()) m.poster = fallback->poster;
                    if (m.background.empty()) m.background = fallback->background;
                    if (m.logo.empty()) m.logo = fallback->logo;
                    if (m.imdbRating.empty()) m.imdbRating = fallback->imdbRating;
                    if (m.releaseInfo.empty()) m.releaseInfo = fallback->releaseInfo;
                    if (m.trailerYtId.empty()) m.trailerYtId = fallback->trailerYtId;
                    m.watchProgress = fallback->watchProgress;
                    m.lastVideoId   = fallback->lastVideoId;
                    m.timeOffsetMs  = fallback->timeOffsetMs;
                    m.durationMs    = fallback->durationMs;
                }
                brls::Logger::info("stremio: fetchMeta({}/{}) via {} -> '{}'",
                                   type, id, cand.name, m.name);
                return m;
            }
        } catch (...) {
        }
    }
    if (fallback) return *fallback;
    MetaItem empty;
    empty.id   = id;
    empty.type = type;
    return empty;
}

std::vector<StreamItem> StremioClient::fetchStreams(const std::string& type, const std::string& videoId) {
    std::vector<AddonManifest> candidates;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& a : addons_) {
            if (!a.supportsStream || a.baseUrl.empty()) continue;
            if (a.baseUrl.find("127.0.0.1") != std::string::npos ||
                a.baseUrl.find("localhost") != std::string::npos) continue;
            if (!a.types.empty() &&
                std::find(a.types.begin(), a.types.end(), type) == a.types.end()) {
                continue;
            }
            if (!a.idPrefixes.empty()) {
                bool prefixOk = false;
                for (const auto& p : a.idPrefixes) {
                    if (videoId.rfind(p, 0) == 0) { prefixOk = true; break; }
                }
                if (!prefixOk) continue;
            }
            candidates.push_back(a);
        }
    }

    std::vector<std::future<std::vector<StreamItem>>> futs;
    futs.reserve(candidates.size());
    for (const auto& addon : candidates) {
        futs.push_back(std::async(std::launch::async, [addon, type, videoId]() {
            std::string url = addon.baseUrl + "/stream/" +
                              HttpClient::urlEncode(type) + "/" +
                              HttpClient::urlEncode(videoId) + ".json";
            auto res = HttpClient::get(url, 15);
            if (!res.ok()) return std::vector<StreamItem>{};
            return parseStreamsResponse(addon, res.body);
        }));
    }

    std::vector<StreamItem> all;
    for (auto& f : futs) {
        auto chunk = f.get();
        all.insert(all.end(), std::make_move_iterator(chunk.begin()),
                   std::make_move_iterator(chunk.end()));
    }
    std::stable_partition(all.begin(), all.end(), [](const StreamItem& s) { return !s.url.empty(); });
    brls::Logger::info("stremio: fetched {} total streams from {} addons for {}",
                       all.size(), candidates.size(), videoId);
    return all;
}

void StremioClient::fetchStreamsProgressive(const std::string& type,
                                            const std::string& videoId,
                                            std::shared_ptr<std::atomic<bool>> alive,
                                            StreamProgressCb onProgress) {
    std::vector<AddonManifest> candidates;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& a : addons_) {
            if (!a.supportsStream || a.baseUrl.empty()) continue;
            if (a.baseUrl.find("127.0.0.1") != std::string::npos ||
                a.baseUrl.find("localhost") != std::string::npos) continue;
            if (!a.types.empty() &&
                std::find(a.types.begin(), a.types.end(), type) == a.types.end()) {
                continue;
            }
            if (!a.idPrefixes.empty()) {
                bool prefixOk = false;
                for (const auto& p : a.idPrefixes) {
                    if (videoId.rfind(p, 0) == 0) { prefixOk = true; break; }
                }
                if (!prefixOk) continue;
            }
            candidates.push_back(a);
        }
    }

    const int total = static_cast<int>(candidates.size());
    if (total == 0) {
        if (onProgress && (!alive || alive->load())) onProgress(0, 0, "", {});
        return;
    }

    auto completed = std::make_shared<std::atomic<int>>(0);
    auto cbMutex   = std::make_shared<std::mutex>();
    for (const auto& addon : candidates) {
        std::thread([addon, type, videoId, alive, onProgress, completed, total, cbMutex]() {
            std::vector<StreamItem> chunk;
            std::string url = addon.baseUrl + "/stream/" +
                              HttpClient::urlEncode(type) + "/" +
                              HttpClient::urlEncode(videoId) + ".json";
            auto res = HttpClient::get(url, 14);
            if (res.ok()) {
                chunk = parseStreamsResponse(addon, res.body);
            }
            int done = completed->fetch_add(1) + 1;
            if (alive && !alive->load()) return;
            std::lock_guard<std::mutex> lk(*cbMutex);
            if (onProgress) onProgress(done, total, addon.name, chunk);
        }).detach();
    }
}

std::vector<SubtitleItem> StremioClient::fetchSubtitles(const std::string& type,
                                                        const std::string& videoId,
                                                        int64_t videoSize,
                                                        const std::string& filename,
                                                        const std::string& videoHash) {
    struct SubAddon {
        std::string name;
        std::string baseUrl;
    };
    std::vector<SubAddon> candidates;
    bool hasOpenSubs = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& a : addons_) {
            if (!a.supportsSubtitles || a.baseUrl.empty()) continue;
            if (!a.types.empty() &&
                std::find(a.types.begin(), a.types.end(), type) == a.types.end()) {
                continue;
            }
            if (a.baseUrl.find("opensubtitles") != std::string::npos) hasOpenSubs = true;
            candidates.push_back({a.name, a.baseUrl});
        }
    }
    if (!hasOpenSubs) {
        candidates.push_back({"OpenSubtitles v3", "https://opensubtitles-v3.strem.io"});
    }

    std::vector<std::future<std::vector<SubtitleItem>>> futs;
    for (const auto& addon : candidates) {
        futs.push_back(std::async(std::launch::async, [addon, type, videoId, videoSize, filename, videoHash]() {
            auto tryFetch = [&](const std::string& extraPart) -> std::vector<SubtitleItem> {
                std::vector<SubtitleItem> out;
                std::string url = addon.baseUrl + "/subtitles/" +
                                  HttpClient::urlEncode(type) + "/" +
                                  HttpClient::urlEncode(videoId);
                if (!extraPart.empty()) url += "/" + extraPart;
                url += ".json";

                auto res = HttpClient::get(url, 6);
                if (!res.ok()) return out;
                try {
                    auto j = json::parse(res.body);
                    if (!j.contains("subtitles") || !j["subtitles"].is_array()) return out;
                    for (const auto& s : j["subtitles"]) {
                        if (!s.is_object()) continue;
                        SubtitleItem item;
                        item.id        = jsonStr(s, "id");
                        item.url       = jsonStr(s, "url");
                        item.lang      = jsonStr(s, "lang");
                        item.addonName = addon.name;
                        if (!item.url.empty()) out.push_back(std::move(item));
                    }
                } catch (...) {
                }
                return out;
            };

            bool preferHint = (addon.baseUrl.find("opensubtitles-v3") != std::string::npos ||
                               addon.baseUrl.find("opensubtitles.strem.io") != std::string::npos);
            std::string ex;
            auto appendParam = [&](const std::string& k, const std::string& v) {
                if (v.empty()) return;
                if (!ex.empty()) ex += "&";
                ex += k + "=" + v;
            };
            appendParam("videoHash", videoHash);
            if (videoSize > 0) appendParam("videoSize", std::to_string(videoSize));
            if (!filename.empty()) appendParam("filename", HttpClient::urlEncode(filename));

            std::vector<SubtitleItem> out;
            if (preferHint && !ex.empty()) {
                out = tryFetch(ex);
                if (out.empty()) out = tryFetch("");
            } else {
                out = tryFetch("");
                if (out.empty() && !ex.empty()) out = tryFetch(ex);
            }
            return out;
        }));
    }

    std::vector<SubtitleItem> all;
    for (auto& f : futs) {
        auto chunk = f.get();
        all.insert(all.end(), std::make_move_iterator(chunk.begin()),
                   std::make_move_iterator(chunk.end()));
    }

    auto langRank = [](const std::string& lang) -> int {
        std::string lo = lang;
        for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lo == "pob" || lo == "pt-br" || lo == "pt_br" || lo == "pb") return 0;
        if (lo == "por" || lo == "pt" || lo == "pt-pt") return 1;
        if (lo == "eng" || lo == "en") return 2;
        if (lo == "spa" || lo == "es") return 3;
        return 10;
    };
    std::stable_sort(all.begin(), all.end(), [&](const SubtitleItem& a, const SubtitleItem& b) {
        return langRank(a.lang) < langRank(b.lang);
    });

    if (all.size() > 80) all.resize(80);
    return all;
}

bool StremioClient::updateWatchProgress(const MetaItem& item,
                                        const std::string& videoId,
                                        int64_t timeOffsetMs,
                                        int64_t durationMs) {
    std::string authKey;
    std::string watchedBf = item.watchedBitfield;
    bool inLib = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        authKey = session_.authKey;
        if (watchedBf.empty()) {
            auto wit = watchedBitfields_.find(item.id);
            if (wit != watchedBitfields_.end()) watchedBf = wit->second;
        }
        for (const auto& l : library_) {
            if (l.id == item.id) { inLib = true; break; }
        }
    }
    if (authKey.empty() || item.id.empty() || timeOffsetMs <= 0) return false;

    std::string now = isoNowUtc();
    bool finished   = (durationMs > 0 && static_cast<double>(timeOffsetMs) / durationMs > 0.92);

    // If finished watching a series episode, automatically set its bit in the Stremio watched bitfield!
    if (finished && !item.videos.empty() && !videoId.empty()) {
        int idx = findVideoIndex(item.videos, videoId);
        if (idx >= 0) {
            std::vector<uint8_t> bits((item.videos.size() + 7) / 8, 0);
            if (!watchedBf.empty()) {
                auto dec = decodeWatchedBitfield(watchedBf);
                if (dec.valid) {
                    int anchorIdx = findVideoIndex(item.videos, dec.anchorId);
                    for (size_t i = 0; i < item.videos.size(); ++i) {
                        int bp = (anchorIdx >= 0) ? (static_cast<int>(i) - anchorIdx + dec.anchorPos)
                                                  : static_cast<int>(i);
                        if (getBit(dec.bytes, bp)) setBit(bits, static_cast<int>(i), true);
                    }
                }
            }
            setBit(bits, idx, true);
            std::string updatedBf = encodeWatchedBitfield(videoId, idx, bits);
            if (!updatedBf.empty()) watchedBf = updatedBf;
        }
    }

    json change = {
        {"_id", item.id},
        {"name", item.name},
        {"type", item.type},
        {"poster", item.bestPosterSmall()},
        {"posterShape", "poster"},
        {"removed", !inLib},
        {"temp", !inLib},
        {"_ctime", now},
        {"_mtime", now},
        {"state", {
            {"lastWatched", now},
            {"timeWatched", timeOffsetMs},
            {"timeOffset", finished ? int64_t(0) : timeOffsetMs},
            {"overallTimeWatched", timeOffsetMs},
            {"timesWatched", finished ? std::max(1, item.timesWatched + 1) : item.timesWatched},
            {"flaggedWatched", finished ? 1 : item.flaggedWatched},
            {"duration", durationMs},
            {"video_id", videoId.empty() ? item.id : videoId},
            {"watched", watchedBf},
            {"noNotif", false}
        }}
    };

    json req = {
        {"authKey", authKey},
        {"collection", "libraryItem"},
        {"changes", json::array({change})}
    };

    auto res = HttpClient::postJson(std::string(kStremioApi) + "/datastorePut", req.dump(), 10);
    if (!res.ok()) return false;

    MetaItem updated        = item;
    updated.lastVideoId     = videoId.empty() ? item.id : videoId;
    updated.lastWatchedIso  = now;
    updated.watchedBitfield = watchedBf;
    updated.timeOffsetMs    = finished ? 0 : timeOffsetMs;
    updated.durationMs      = durationMs;
    updated.watchProgress   = (durationMs > 0 && !finished)
                                  ? std::min(1.0f, static_cast<float>(timeOffsetMs) / static_cast<float>(durationMs))
                                  : 0.0f;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!watchedBf.empty()) watchedBitfields_[item.id] = watchedBf;
    if (finished) watchedFlags_[item.id] = true;
    continueWatching_.erase(
        std::remove_if(continueWatching_.begin(), continueWatching_.end(),
                       [&](const MetaItem& m) { return m.id == item.id; }),
        continueWatching_.end());
    if (!finished) {
        continueWatching_.insert(continueWatching_.begin(), std::move(updated));
    }
    return true;
}

std::vector<SkipSegment> StremioClient::fetchSkipSegments(const std::string& imdbId, int season, int episode) {
    std::vector<SkipSegment> out;
    if (imdbId.rfind("tt", 0) != 0 || season <= 0 || episode <= 0) return out;
    std::string url = "https://api.introdb.app/segments?imdb_id=" + HttpClient::urlEncode(imdbId) +
                      "&season=" + std::to_string(season) + "&episode=" + std::to_string(episode);
    auto res = HttpClient::get(url, 4);
    if (!res.ok()) return out;
    try {
        auto j = json::parse(res.body);
        auto addSeg = [&](const char* key, const std::string& type) {
            if (j.contains(key) && j[key].is_object()) {
                int64_t s = jsonInt64(j[key], "start_ms", 0);
                int64_t e = jsonInt64(j[key], "end_ms", 0);
                if (e > s + 2000) out.push_back({type, s, e});
            }
        };
        addSeg("intro", "intro");
        addSeg("outro", "outro");
        addSeg("recap", "recap");
    } catch (...) {
    }
    return out;
}

bool StremioClient::checkStreamingServer(const std::string& serverUrl, std::string* outVersion) {
    if (serverUrl.empty()) return false;
    std::string base = serverUrl;
    while (!base.empty() && base.back() == '/') base.pop_back();
    auto res = HttpClient::get(base + "/settings", 3);
    if (!res.ok()) return false;
    try {
        auto j = json::parse(res.body);
        if (outVersion) *outVersion = jsonStr(j, "serverVersion", "Online");
        return true;
    } catch (...) {
        if (outVersion) *outVersion = "Online";
        return true;
    }
}

std::string StremioClient::resolveP2pStreamUrl(const std::string& serverUrl, const StreamItem& stream) {
    if (serverUrl.empty() || stream.infoHash.empty()) return "";
    std::string base = serverUrl;
    while (!base.empty() && base.back() == '/') base.pop_back();
    // Ask user's LAN Stremio Streaming Server to create/warm the torrent engine for infoHash
    json body = {{"torrent", {{"infoHash", stream.infoHash}}}};
    HttpClient::postJson(base + "/" + stream.infoHash + "/create", body.dump(), 6);
    int idx = (stream.fileIdx >= 0) ? stream.fileIdx : 0;
    return base + "/" + stream.infoHash + "/" + std::to_string(idx);
}

} // namespace stremio
