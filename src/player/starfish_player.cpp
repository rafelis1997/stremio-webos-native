#include "player/starfish_player.hpp"
#include "core/settings.hpp"

#include <SDL.h>
#include <SDL_system.h>
#include <borealis/core/logger.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

using json = nlohmann::json;

namespace stremio {

namespace {

// Exact PF_EVENT_T values from LG libpf-1.0.so.1 / StarfishMediaAPIs (machine-code verified on webOS 25!)
// 0x00 = notifyPositionUpdate (gst_element_query_position in ms -> EXACT 0ms stream time!)
// 0x21 = notifyRunningtime (clock - base_time in ms -> resets to 0 after every seek!)
constexpr int kPfCurrentTime     = 0x00;
constexpr int kPfBufferPercent   = 0x01;
constexpr int kPfBufferRange     = 0x02;
constexpr int kPfDuration        = 0x03;
constexpr int kPfVideoInfo       = 0x04;
constexpr int kPfVideoTrackInfo  = 0x05;
constexpr int kPfAudioInfo       = 0x07;
constexpr int kPfAudioTrackInfo  = 0x08;
constexpr int kPfSubtTrackInfo   = 0x09;
constexpr int kPfBuffEvent       = 0x0a;
constexpr int kPfSourceInfo      = 0x0b;
constexpr int kPfIntError        = 0x12;
constexpr int kPfStrError        = 0x13;
constexpr int kPfLoadCompleted   = 0x16;
constexpr int kPfUnloadCompleted = 0x17;
constexpr int kPfTrackSelected   = 0x18;
constexpr int kPfSeekDone        = 0x19;
constexpr int kPfPlaying         = 0x1a;
constexpr int kPfPaused          = 0x1b;
constexpr int kPfEndOfStream     = 0x1c;
constexpr int kPfSubtitleData    = 0x20;
constexpr int kPfRunningTime     = 0x21;

using StarfishCbFn = void (*)(int type, int64_t numValue, const char* strValue, void* data);

struct StarfishApiTable {
    void* lib = nullptr;

    using CtorFn       = void (*)(void*, const char*);
    using DtorFn       = void (*)(void*);
    using LoadFn       = bool (*)(void*, const char*, StarfishCbFn, void*);
    using BoolVoidFn   = bool (*)(void*);
    using BoolStrFn    = bool (*)(void*, const char*);
    using PlaytimeFn   = int64_t (*)(void*);
    using MediaIdFn    = const char* (*)(void*);

    CtorFn ctor              = nullptr;
    DtorFn dtor              = nullptr;
    LoadFn load              = nullptr;
    BoolVoidFn play          = nullptr;
    BoolVoidFn pause         = nullptr;
    BoolStrFn seek           = nullptr;
    BoolVoidFn unload        = nullptr;
    BoolStrFn selectTrack    = nullptr;
    BoolStrFn setPlayRate    = nullptr;
    PlaytimeFn getPlaytime   = nullptr;
    MediaIdFn getMediaId     = nullptr;
    BoolStrFn setWindowId    = nullptr;
    BoolStrFn setSubEnable   = nullptr;
    BoolVoidFn notifyFg      = nullptr;
    BoolVoidFn notifyBg      = nullptr;

    bool loaded = false;

    StarfishApiTable() {
        const char* names[] = {"libplayerAPIs.so.1", "/usr/lib/libplayerAPIs.so.1", "libplayerAPIs.so"};
        for (const char* n : names) {
            lib = dlopen(n, RTLD_LAZY | RTLD_LOCAL);
            if (lib) {
                brls::Logger::info("starfish: loaded {}", n);
                break;
            }
        }
        if (!lib) {
            brls::Logger::error("starfish: dlopen(libplayerAPIs.so.1) failed: {}",
                                dlerror() ? dlerror() : "unknown");
            return;
        }

        ctor = reinterpret_cast<CtorFn>(dlsym(lib, "_ZN17StarfishMediaAPIsC1EPKc"));
        dtor = reinterpret_cast<DtorFn>(dlsym(lib, "_ZN17StarfishMediaAPIsD1Ev"));
        // 32-bit ARMv7 (int64_t = long long -> x) or 64-bit (int64_t = long -> l)
        load = reinterpret_cast<LoadFn>(dlsym(lib, "_ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_PvES2_"));
        if (!load) {
            load = reinterpret_cast<LoadFn>(dlsym(lib, "_ZN17StarfishMediaAPIs4LoadEPKcPFvilS1_PvES2_"));
        }
        play        = reinterpret_cast<BoolVoidFn>(dlsym(lib, "_ZN17StarfishMediaAPIs4PlayEv"));
        pause       = reinterpret_cast<BoolVoidFn>(dlsym(lib, "_ZN17StarfishMediaAPIs5PauseEv"));
        seek        = reinterpret_cast<BoolStrFn>(dlsym(lib, "_ZN17StarfishMediaAPIs4SeekEPKc"));
        unload      = reinterpret_cast<BoolVoidFn>(dlsym(lib, "_ZN17StarfishMediaAPIs6UnloadEv"));
        selectTrack = reinterpret_cast<BoolStrFn>(dlsym(lib, "_ZN17StarfishMediaAPIs11SelectTrackEPKc"));
        setPlayRate = reinterpret_cast<BoolStrFn>(dlsym(lib, "_ZN17StarfishMediaAPIs11SetPlayRateEPKc"));
        getPlaytime = reinterpret_cast<PlaytimeFn>(dlsym(lib, "_ZN17StarfishMediaAPIs18getCurrentPlaytimeEv"));
        getMediaId  = reinterpret_cast<MediaIdFn>(dlsym(lib, "_ZN17StarfishMediaAPIs10getMediaIDEv"));
        setWindowId = reinterpret_cast<BoolStrFn>(dlsym(lib, "_ZN17StarfishMediaAPIs11setWindowIdEPKc"));
        setSubEnable = reinterpret_cast<BoolStrFn>(dlsym(lib, "_ZN17StarfishMediaAPIs17setSubtitleEnableEPKc"));
        notifyFg    = reinterpret_cast<BoolVoidFn>(dlsym(lib, "_ZN17StarfishMediaAPIs16notifyForegroundEv"));
        notifyBg    = reinterpret_cast<BoolVoidFn>(dlsym(lib, "_ZN17StarfishMediaAPIs16notifyBackgroundEv"));

        loaded = (ctor && dtor && load && play && pause && seek && unload);
        brls::Logger::info("starfish: symbols ready={} (selectTrack={}, playtime={})",
                           loaded ? "yes" : "no",
                           selectTrack ? "yes" : "no",
                           getPlaytime ? "yes" : "no");
    }
};

StarfishApiTable& starfishApi() {
    static StarfishApiTable api;
    return api;
}

std::string toLowerCopy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string detectTransportType(const std::string& url) {
    std::string lo = toLowerCopy(url);
    if (lo.find(".m3u8") != std::string::npos || lo.find("/hls/") != std::string::npos) {
        return "HLS";
    }
    if (lo.find(".mpd") != std::string::npos) {
        return "MPEG-DASH";
    }
    return "URI";
}

std::string formatAudioLabel(const AudioTrackInfo& tr) {
    std::string out;
    if (!tr.language.empty() && tr.language != "und") {
        std::string lang = tr.language;
        for (char& c : lang) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        out += lang;
    } else {
        out += "Track " + std::to_string(tr.index + 1);
    }
    if (!tr.codec.empty()) {
        out += "  •  " + tr.codec;
    }
    if (tr.channels >= 6) {
        out += (tr.channels >= 8) ? " 7.1" : " 5.1";
    } else if (tr.channels == 2) {
        out += " Stereo";
    }
    return out;
}

std::string jsonStr(const json& j, const char* key, const std::string& def = "") {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<int64_t>());
    return def;
}

int64_t jsonInt64Safe(const json& j, const char* key, int64_t def = 0) {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_number_integer()) return it->get<int64_t>();
    if (it->is_number_unsigned()) return static_cast<int64_t>(it->get<uint64_t>());
    if (it->is_string()) {
        try {
            return std::stoll(it->get<std::string>());
        } catch (...) {
            return def;
        }
    }
    return def;
}

std::string cleanEmbeddedSubText(const std::string& raw) {
    if (raw.empty()) return "";
    std::string s = raw;

    // Strip Matroska S_TEXT/ASS header ("ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,Effect,Text")
    if (s.rfind("Dialogue:", 0) == 0) {
        int commas = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == ',' && ++commas == 9) {
                s = s.substr(i + 1);
                break;
            }
        }
    } else if (!s.empty() && std::isdigit(static_cast<unsigned char>(s[0]))) {
        size_t firstComma = s.find(',');
        if (firstComma != std::string::npos && firstComma <= 6) {
            int commas = 0;
            size_t cut = std::string::npos;
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == ',' && ++commas == 8) {
                    cut = i + 1;
                    break;
                }
            }
            if (cut != std::string::npos) {
                s = s.substr(cut);
            }
        }
    }

    std::string out;
    out.reserve(s.size());
    bool inHtml = false;
    bool inAss  = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '<') { inHtml = true; continue; }
        if (c == '>') { inHtml = false; continue; }
        if (c == '{') { inAss = true; continue; }
        if (c == '}') { inAss = false; continue; }
        if (inHtml || inAss) continue;
        if (c == '\r') continue;
        if (c == '\\' && i + 1 < s.size()) {
            char nx = s[i + 1];
            if (nx == 'N' || nx == 'n') {
                out.push_back('\n');
                ++i;
                continue;
            }
            if (nx == 'h') {
                out.push_back(' ');
                ++i;
                continue;
            }
        }
        out.push_back(c);
    }

    size_t start = out.find_first_not_of(" \t\n");
    if (start == std::string::npos) return "";
    size_t end = out.find_last_not_of(" \t\n");
    return out.substr(start, end - start + 1);
}

} // namespace

StarfishPlayer::StarfishPlayer() = default;

StarfishPlayer::~StarfishPlayer() {
    close();
}

bool StarfishPlayer::open(const std::string& url,
                          const std::map<std::string, std::string>& requestHeaders,
                          int64_t startPositionMs) {
    close();

    auto& api = starfishApi();
    if (!api.loaded) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_        = PlaybackState::ERROR;
        errorMessage_ = "StarfishMediaAPIs (libplayerAPIs.so.1) unavailable on this device";
        return false;
    }

#ifdef __WEBOS__
    const char* winId = SDL_webOSCreateExportedWindow(SDL_WEBOS_EXPORTED_WINDOW_TYPE_VIDEO);
    if (!winId || winId[0] == '\0') {
        std::lock_guard<std::mutex> lock(mutex_);
        state_        = PlaybackState::ERROR;
        errorMessage_ = std::string("SDL_webOSCreateExportedWindow failed: ") + SDL_GetError();
        brls::Logger::error("starfish: {}", errorMessage_);
        return false;
    }
    windowId_ = winId;
    SDL_webOSSetExportedWindow(windowId_.c_str(), nullptr, nullptr);
    brls::Logger::info("starfish: exported video windowId={}", windowId_);
#endif

    // Allocate generous opaque buffer for StarfishMediaAPIs C++ object (ABI-safe with dlopen)
    starfishObj_ = std::calloc(1, 8192);
    if (!starfishObj_) {
        close();
        return false;
    }
    api.ctor(starfishObj_, nullptr);
    if (api.notifyFg) {
        api.notifyFg(starfishObj_);
    }

    const char* envAppId = std::getenv("APPID");
    std::string appId    = (envAppId && envAppId[0]) ? envAppId : "com.github.rafelis1997.stremionative";

    json transmission = json::object();
    json httpHeader   = json::object();
    json extraHeader = json::object();
    for (const auto& kv : requestHeaders) {
        std::string k = toLowerCopy(kv.first);
        if (k == "user-agent") {
            httpHeader["userAgent"] = kv.second;
        } else if (k == "referer" || k == "referrer") {
            httpHeader["referer"] = kv.second;
        } else if (k == "cookie") {
            httpHeader["cookies"] = kv.second;
        } else if (k == "authorization") {
            extraHeader["authorization"] = kv.second;
        }
    }
    if (!httpHeader.contains("userAgent")) {
        httpHeader["userAgent"] = "StremioNative-webOS/0.4 (SmartTV; LG webOS)";
    }
    transmission["httpHeader"] = httpHeader;
    if (!extraHeader.empty()) {
        transmission["extraHttpHeader"] = extraHeader;
    }

    json option = {
        {"appId", appId},
        {"windowId", windowId_},
        {"queryPosition", true},
        {"transmission", transmission},
        {"adaptiveStreaming", {{"audioOnly", false}}},
    };

    // Machine-code verified LG StarfishMediaAPIs::parseLoadMessage format:
    // Top-level "args" array: args[0] = URI string (parsed via get_optional("")),
    // args[1] = options object containing mediaTransportType + option!
    json argObj = {
        {"mediaTransportType", detectTransportType(url)},
        {"option", option},
    };
    json payload = {
        {"args", json::array({url, argObj})},
    };

    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_                = PlaybackState::LOADING;
        buffering_            = true;
        loadCompleted_        = false;
        seeking_              = (startPositionMs > 5000);
        hasRedirectedSubs_    = false;
        loadProgress_         = 0.12f; // Connecting to stream URL
        subLogCount_          = 0;
        timeLogCount_         = 0;
        pendingSeekMs_        = (startPositionMs > 5000) ? startPositionMs : 0;
        lastPositionMs_       = startPositionMs;
        durationMs_           = 0;
        videoWidth_        = 0;
        videoHeight_       = 0;
        playRate_          = 1.0f;
        videoScaleMode_    = AppSettings::instance().get().videoScaleMode;
        autoAudioApplied_  = false;
        videoCodec_.clear();
        hdrType_.clear();
        audioCodec_.clear();
        audioTracks_.clear();
        activeAudioTrack_  = 0;
        embeddedSubs_.clear();
        embeddedCues_.clear();
        activeEmbeddedSub_ = -1;
        errorMessage_.clear();
    }

    active_.store(true);
    std::string payloadStr = payload.dump();
    brls::Logger::info("starfish: Load({})", payloadStr);

    bool ok = api.load(starfishObj_, payloadStr.c_str(), &StarfishPlayer::staticCallback, this);
    if (!ok) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_        = PlaybackState::ERROR;
        buffering_    = false;
        errorMessage_ = "StarfishMediaAPIs::Load() returned false";
        brls::Logger::error("starfish: Load failed");
        return false;
    }

    if (api.setWindowId && !windowId_.empty()) {
        api.setWindowId(starfishObj_, windowId_.c_str());
    }

    return true;
}

void StarfishPlayer::close() {
    active_.store(false);

    auto& api = starfishApi();
    if (starfishObj_) {
        if (api.unload) {
            api.unload(starfishObj_);
        }
        if (api.notifyBg) {
            api.notifyBg(starfishObj_);
        }
        if (api.dtor) {
            api.dtor(starfishObj_);
        }
        std::free(starfishObj_);
        starfishObj_ = nullptr;
    }

#ifdef __WEBOS__
    if (!windowId_.empty()) {
        SDL_webOSDestroyExportedWindow(windowId_.c_str());
        windowId_.clear();
    }
#endif

    std::lock_guard<std::mutex> lock(mutex_);
    state_     = PlaybackState::IDLE;
    buffering_ = false;
}

void StarfishPlayer::play() {
    if (!active_.load() || !starfishObj_) return;
    auto& api = starfishApi();
    if (api.play) {
        api.play(starfishObj_);
    }
}

void StarfishPlayer::pause() {
    if (!active_.load() || !starfishObj_) return;
    auto& api = starfishApi();
    if (api.pause) {
        api.pause(starfishObj_);
    }
}

void StarfishPlayer::togglePlayPause() {
    PlaybackState st;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        st = state_;
    }
    if (st == PlaybackState::PLAYING) {
        pause();
    } else if (st == PlaybackState::PAUSED || st == PlaybackState::ENDED) {
        play();
    }
}

void StarfishPlayer::seekTo(int64_t positionMs) {
    if (!active_.load() || !starfishObj_) return;
    int64_t dur = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        dur = durationMs_;
    }
    if (positionMs < 0) positionMs = 0;
    if (dur > 0 && positionMs > dur - 1000) positionMs = std::max<int64_t>(0, dur - 1000);

    auto& api = starfishApi();
    if (api.seek) {
        std::string msStr = std::to_string(positionMs);
        brls::Logger::info("starfish: Seek({})", msStr);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            buffering_      = true;
            seeking_        = true;
            loadProgress_   = 0.25f;
            timeLogCount_   = 0;
            lastPositionMs_ = positionMs;
            embeddedCues_.clear();
        }
        api.seek(starfishObj_, msStr.c_str());
    }
}

void StarfishPlayer::seekRelative(int64_t deltaMs) {
    auto snap = snapshot();
    seekTo(snap.positionMs + deltaMs);
}

bool StarfishPlayer::selectAudioTrack(int index) {
    if (!active_.load() || !starfishObj_) return false;
    auto& api = starfishApi();
    if (!api.selectTrack) return false;

    json j = {{"type", "audio"}, {"index", index}};
    std::string msg = j.dump();
    brls::Logger::info("starfish: SelectTrack({})", msg);
    bool ok = api.selectTrack(starfishObj_, msg.c_str());
    if (ok) {
        std::lock_guard<std::mutex> lock(mutex_);
        activeAudioTrack_ = index;
    }
    return ok;
}

bool StarfishPlayer::selectEmbeddedSubtitle(int index) {
    if (!active_.load() || !starfishObj_) return false;
    auto& api = starfishApi();

    if (index < 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        activeEmbeddedSub_ = -1;
        embeddedCues_.clear();
        return true;
    }

    // NEVER call api.setSubEnable({"enable":true}) here!
    // On webOS 25, setSubtitleEnable starts libstarfish-subtitle-task -> GM_CreateWindow(),
    // which immediately aborts (SIGABRT) inside an SDL2 Wayland process.
    // With option.subtitle.subtitleRedirect=true, SelectTrack("text") routes cues to event 0x20!
    bool ok = false;
    if (api.selectTrack) {
        json j          = {{"type", "text"}, {"index", index}};
        std::string msg = j.dump();
        brls::Logger::info("starfish: SelectTrack({})", msg);
        ok = api.selectTrack(starfishObj_, msg.c_str());
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        activeEmbeddedSub_ = index;
        embeddedCues_.clear();
    }
    return ok;
}

std::string StarfishPlayer::embeddedSubTextAt(int64_t posMs) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (activeEmbeddedSub_ < 0 || embeddedCues_.empty()) return "";
    for (auto it = embeddedCues_.rbegin(); it != embeddedCues_.rend(); ++it) {
        if (it->trackIndex >= 0 && it->trackIndex != activeEmbeddedSub_) continue;
        if (posMs >= it->startMs - 250 && posMs <= it->endMs) {
            return it->text;
        }
    }
    return "";
}

PlayerSnapshot StarfishPlayer::snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    PlayerSnapshot s;
    s.state             = state_;
    s.buffering         = buffering_;
    s.seeking           = seeking_;
    s.hasRedirectedSubs = hasRedirectedSubs_;
    s.loadProgress      = loadProgress_;
    s.positionMs        = lastPositionMs_;
    s.durationMs        = durationMs_;
    s.videoWidth        = videoWidth_;
    s.videoHeight       = videoHeight_;
    s.videoCodec        = videoCodec_;
    s.hdrType           = hdrType_;
    s.audioCodec        = audioCodec_;
    s.audioTracks       = audioTracks_;
    s.activeAudioTrack  = activeAudioTrack_;
    s.embeddedSubs      = embeddedSubs_;
    s.activeEmbeddedSub = activeEmbeddedSub_;
    s.playRate          = playRate_;
    s.videoScaleMode    = videoScaleMode_;
    s.errorMessage      = errorMessage_;
    return s;
}

bool StarfishPlayer::setPlayRate(float rate) {
    if (rate < 0.25f) rate = 0.25f;
    if (rate > 2.0f)  rate = 2.0f;
    auto& api = starfishApi();
    void* obj = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        obj = starfishObj_;
    }
    if (!obj || !api.setPlayRate) return false;
    json payload = {{"playRate", rate}, {"audioOutput", true}};
    std::string pstr = payload.dump();
    bool ok = api.setPlayRate(obj, pstr.c_str());
    if (ok) {
        std::lock_guard<std::mutex> lock(mutex_);
        playRate_ = rate;
        brls::Logger::info("starfish: SetPlayRate({}) ok", rate);
    } else {
        brls::Logger::warning("starfish: SetPlayRate({}) failed", rate);
    }
    return ok;
}

void StarfishPlayer::setVideoScaleMode(const std::string& mode) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        videoScaleMode_ = mode;
    }
    applyVideoWindowGeometry();
}

void StarfishPlayer::applyVideoWindowGeometry() {
#ifdef __WEBOS__
    int vw = 0, vh = 0;
    std::string winIdCopy, modeCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        vw        = videoWidth_;
        vh        = videoHeight_;
        winIdCopy = windowId_;
        modeCopy  = videoScaleMode_;
    }
    if (vw <= 0 || vh <= 0 || winIdCopy.empty()) return;

    constexpr int kScreenW = 1920;
    constexpr int kScreenH = 1080;
    SDL_Rect src = {0, 0, vw, vh};
    SDL_Rect dst = {0, 0, kScreenW, kScreenH};

    double srcAspect = static_cast<double>(vw) / static_cast<double>(vh);
    double dstAspect = static_cast<double>(kScreenW) / static_cast<double>(kScreenH);

    if (modeCopy == "stretch") {
        src = {0, 0, vw, vh};
        dst = {0, 0, kScreenW, kScreenH};
    } else if (modeCopy == "crop") {
        if (srcAspect > dstAspect + 0.01) {
            int cropW = static_cast<int>(vh * dstAspect + 0.5);
            src = {(vw - cropW) / 2, 0, cropW, vh};
        } else if (srcAspect < dstAspect - 0.01) {
            int cropH = static_cast<int>(vw / dstAspect + 0.5);
            src = {0, (vh - cropH) / 2, vw, cropH};
        }
        dst = {0, 0, kScreenW, kScreenH};
    } else if (modeCopy == "original") {
        int dw = std::min(kScreenW, vw);
        int dh = std::min(kScreenH, vh);
        dst = {(kScreenW - dw) / 2, (kScreenH - dh) / 2, dw, dh};
    } else {
        // "fit" (default): preserve exact aspect ratio inside 1920x1080
        if (srcAspect > dstAspect + 0.01) {
            int dh = static_cast<int>(kScreenW / srcAspect + 0.5);
            dst = {0, (kScreenH - dh) / 2, kScreenW, dh};
        } else if (srcAspect < dstAspect - 0.01) {
            int dw = static_cast<int>(kScreenH * srcAspect + 0.5);
            dst = {(kScreenW - dw) / 2, 0, dw, kScreenH};
        }
    }
    SDL_webOSSetExportedWindow(winIdCopy.c_str(), &src, &dst);
    brls::Logger::info("starfish: scale={} src=({},{},{}x{}) dst=({},{},{}x{})",
                       modeCopy, src.x, src.y, src.w, src.h, dst.x, dst.y, dst.w, dst.h);
#endif
}

void StarfishPlayer::tryAutoSelectPreferredAudio() {
    auto cfg = AppSettings::instance().get();
    if (cfg.audioDefaultLang == "orig" || cfg.audioDefaultLang.empty()) return;

    int chosenIdx = -1;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (autoAudioApplied_ || audioTracks_.size() <= 1) return;

        auto matchAudio = [](const std::string& raw, const std::string& pref) -> bool {
            if (pref.empty() || pref == "orig" || pref == "off") return false;
            std::string lo = toLowerCopy(raw);
            if (pref == "por") return (lo == "por" || lo == "pt" || lo == "pt-br" || lo == "pob" || lo == "pt-pt");
            if (pref == "eng") return (lo == "eng" || lo == "en" || lo == "en-us" || lo == "en-gb");
            if (pref == "spa") return (lo == "spa" || lo == "es" || lo == "es-la" || lo == "es-es");
            if (pref == "fre") return (lo == "fre" || lo == "fra" || lo == "fr");
            if (pref == "ger") return (lo == "ger" || lo == "deu" || lo == "de");
            if (pref == "ita") return (lo == "ita" || lo == "it");
            if (pref == "jpn") return (lo == "jpn" || lo == "ja" || lo == "jp");
            return lo == pref;
        };

        for (const auto& t : audioTracks_) {
            if (matchAudio(t.language, cfg.audioDefaultLang)) {
                chosenIdx = t.index;
                break;
            }
        }
        if (chosenIdx < 0 && !cfg.audioSecondaryLang.empty()) {
            for (const auto& t : audioTracks_) {
                if (matchAudio(t.language, cfg.audioSecondaryLang)) {
                    chosenIdx = t.index;
                    break;
                }
            }
        }
        if (chosenIdx >= 0) autoAudioApplied_ = true;
    }
    if (chosenIdx >= 0) {
        brls::Logger::info("starfish: auto-selecting preferred audio track #{} (pref={})",
                           chosenIdx, cfg.audioDefaultLang);
        selectAudioTrack(chosenIdx);
    }
}

void StarfishPlayer::staticCallback(int type, int64_t numValue, const char* strValue, void* data) {
    if (!data) return;
    auto* self = static_cast<StarfishPlayer*>(data);
    if (!self->active_.load()) return;
    self->handleEvent(type, numValue, strValue);
}

void StarfishPlayer::handleEvent(int type, int64_t numValue, const char* strValue) {
    const char* safeStr = strValue ? strValue : "";
    if (type != kPfCurrentTime && type != 0x01 && type != 0x02 &&
        type != kPfRunningTime && type != kPfSubtitleData) {
        brls::Logger::info("starfish: event 0x{:02x} num={} str={}", type, numValue, safeStr);
    }

    switch (type) {
        case kPfSubtitleData:
            if (strValue) parseSubtitleData(strValue);
            break;
        case kPfCurrentTime: {
            // Exact GStreamer gst_element_query_position (ms) from libpf-1.0.so.1 notifyPositionUpdate!
            if (numValue >= 0) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (seeking_) break;
                if (timeLogCount_ < 3) {
                    ++timeLogCount_;
                    brls::Logger::info("starfish: exact stream position 0x00={}ms", numValue);
                }
                lastPositionMs_ = numValue;
            }
            break;
        }
        case kPfBufferPercent:
        case kPfBufferRange: {
            // Real Starfish buffer fill (0..100) during buffering/loading!
            if (numValue > 0 && numValue <= 100) {
                std::lock_guard<std::mutex> lock(mutex_);
                if (buffering_ || state_ == PlaybackState::LOADING) {
                    float pct = static_cast<float>(numValue) / 100.0f;
                    loadProgress_ = std::max(loadProgress_, std::min(0.98f, 0.20f + pct * 0.78f));
                }
            }
            break;
        }
        case kPfRunningTime:
            // Event 0x21 is GStreamer running_time (clock - base_time), NOT stream position!
            break;
        case kPfDuration: {
            if (numValue > 0) {
                std::lock_guard<std::mutex> lock(mutex_);
                durationMs_   = numValue;
                loadProgress_ = std::max(loadProgress_, 0.30f);
            }
            break;
        }
        case kPfVideoInfo:
            if (strValue) parseVideoInfo(strValue);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                loadProgress_ = std::max(loadProgress_, 0.68f);
            }
            break;
        case kPfVideoTrackInfo: {
            // Space-separated format verified on webOS 25: "0 media-info main-10 5 3840 1636 ... HEVC ..."
            std::string s = safeStr;
            std::lock_guard<std::mutex> lock(mutex_);
            loadProgress_ = std::max(loadProgress_, 0.52f);
            if (videoCodec_.empty()) {
                if (s.find("HEVC") != std::string::npos || s.find("H265") != std::string::npos) videoCodec_ = "HEVC";
                else if (s.find("AV1") != std::string::npos) videoCodec_ = "AV1";
                else if (s.find("H264") != std::string::npos || s.find("AVC") != std::string::npos) videoCodec_ = "H.264";
                else if (s.find("VP9") != std::string::npos) videoCodec_ = "VP9";
            }
            break;
        }
        case kPfAudioInfo:
            if (strValue) parseAudioInfo(strValue);
            break;
        case kPfAudioTrackInfo:
            if (strValue) parseAudioTrackInfo(strValue);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                loadProgress_ = std::max(loadProgress_, 0.45f);
            }
            break;
        case kPfSubtTrackInfo:
            if (strValue) parseSubTrackInfo(strValue);
            break;
        case kPfSourceInfo:
            if (strValue) parseSourceInfo(strValue);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                loadProgress_ = std::max(loadProgress_, 0.60f);
            }
            break;
        case kPfBuffEvent: {
            std::string lo = toLowerCopy(safeStr);
            std::lock_guard<std::mutex> lock(mutex_);
            // Check stop/end/complete FIRST ("stop buffering" contains "buffering"!)
            if (lo.find("stop") != std::string::npos ||
                lo.find("end") != std::string::npos ||
                lo.find("complete") != std::string::npos) {
                buffering_    = false;
                loadProgress_ = 1.0f;
            } else if (lo.find("start") != std::string::npos || lo.find("buffering") != std::string::npos) {
                buffering_    = true;
                if (loadProgress_ >= 0.99f) loadProgress_ = 0.25f;
            }
            break;
        }
        case kPfLoadCompleted: {
            int64_t seekTarget = 0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                loadCompleted_ = true;
                buffering_     = false;
                seekTarget     = pendingSeekMs_;
                pendingSeekMs_ = 0;
                if (seekTarget > 5000) {
                    seeking_        = true;
                    timeLogCount_   = 0;
                    lastPositionMs_ = seekTarget;
                    loadProgress_   = std::max(loadProgress_, 0.78f);
                } else {
                    loadProgress_   = std::max(loadProgress_, 0.90f);
                }
            }
            auto& api = starfishApi();
            if (starfishObj_ && api.play) {
                api.play(starfishObj_);
            }
            if (seekTarget > 5000 && starfishObj_ && api.seek) {
                std::string msStr = std::to_string(seekTarget);
                brls::Logger::info("starfish: initial resume Seek({})", msStr);
                api.seek(starfishObj_, msStr.c_str());
            }
            tryAutoSelectPreferredAudio();
            break;
        }
        case kPfPlaying: {
            std::lock_guard<std::mutex> lock(mutex_);
            state_     = PlaybackState::PLAYING;
            buffering_ = false;
            if (!seeking_) loadProgress_ = 1.0f;
            break;
        }
        case kPfPaused: {
            std::lock_guard<std::mutex> lock(mutex_);
            state_     = PlaybackState::PAUSED;
            buffering_ = false;
            break;
        }
        case kPfSeekDone: {
            std::lock_guard<std::mutex> lock(mutex_);
            seeking_      = false;
            buffering_    = false;
            loadProgress_ = std::max(loadProgress_, 0.95f);
            break;
        }
        case kPfEndOfStream: {
            std::lock_guard<std::mutex> lock(mutex_);
            state_     = PlaybackState::ENDED;
            buffering_ = false;
            break;
        }
        case kPfIntError:
        case kPfStrError: {
            std::lock_guard<std::mutex> lock(mutex_);
            state_     = PlaybackState::ERROR;
            buffering_ = false;
            if (safeStr[0]) {
                errorMessage_ = safeStr;
            } else {
                errorMessage_ = "Playback error code " + std::to_string(numValue);
            }
            break;
        }
        case kPfUnloadCompleted:
        case kPfTrackSelected:
        default:
            break;
    }
}

void StarfishPlayer::parseVideoInfo(const char* str) {
    try {
        auto j = json::parse(str);
        const json& v = j.contains("video") && j["video"].is_object()
                            ? j["video"]
                            : (j.contains("videoInfo") && j["videoInfo"].is_object() ? j["videoInfo"] : j);
        int newW = 0, newH = 0;
        std::string winIdCopy;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (v.contains("width") && v["width"].is_number_integer()) videoWidth_ = v["width"].get<int>();
            if (v.contains("height") && v["height"].is_number_integer()) videoHeight_ = v["height"].get<int>();
            newW = videoWidth_;
            newH = videoHeight_;
            winIdCopy = windowId_;
            std::string codec = jsonStr(v, "codec", jsonStr(v, "videoCodec"));
            if (!codec.empty()) videoCodec_ = codec;
            std::string hdr = jsonStr(v, "hdrType", jsonStr(v, "HDRType"));
            if (!hdr.empty() && hdr != "none" && hdr != "SDR") hdrType_ = hdr;
        }
        if (newW > 0 && newH > 0 && !winIdCopy.empty()) {
            applyVideoWindowGeometry();
        }
    } catch (...) {
    }
}

void StarfishPlayer::parseAudioInfo(const char* str) {
    try {
        auto j = json::parse(str);
        const json& a = j.contains("audioInfo") && j["audioInfo"].is_object() ? j["audioInfo"] : j;
        std::lock_guard<std::mutex> lock(mutex_);
        std::string codec = jsonStr(a, "codec", jsonStr(a, "audioCodec"));
        if (!codec.empty()) audioCodec_ = codec;
        if (a.contains("track") && a["track"].is_number_integer()) {
            activeAudioTrack_ = a["track"].get<int>();
        }
    } catch (...) {
    }
}

void StarfishPlayer::parseAudioTrackInfo(const char* str) {
    // 1. Try JSON format first
    if (str && str[0] == '{') {
        try {
            auto j = json::parse(str);
            const json* arr = nullptr;
            if (j.is_array()) arr = &j;
            else if (j.contains("audioTrackInfo") && j["audioTrackInfo"].is_array()) arr = &j["audioTrackInfo"];
            else if (j.contains("tracks") && j["tracks"].is_array()) arr = &j["tracks"];
            if (arr) {
                std::vector<AudioTrackInfo> tracks;
                int idx = 0;
                for (const auto& t : *arr) {
                    if (!t.is_object()) continue;
                    AudioTrackInfo info;
                    info.index    = t.value("index", idx);
                    info.language = jsonStr(t, "language", jsonStr(t, "lang"));
                    info.codec    = jsonStr(t, "codec");
                    info.channels = t.value("channels", t.value("channel", 0));
                    info.label    = formatAudioLabel(info);
                    tracks.push_back(std::move(info));
                    idx++;
                }
                if (!tracks.empty()) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    audioTracks_ = std::move(tracks);
                }
                return;
            }
        } catch (...) {
        }
    }
    // 2. webOS 25 space-separated format:
    //    "audio/mpeg lc 4 48.000000 6 en -1 -1 0 0 aac -1 (null) -1 none 0 -1"
    if (str && str[0]) {
        std::vector<std::string> toks;
        const char* p = str;
        while (*p) {
            while (*p == ' ') p++;
            const char* s = p;
            while (*p && *p != ' ') p++;
            if (p > s) toks.emplace_back(s, p - s);
        }
        if (toks.size() >= 11) {
            AudioTrackInfo info;
            info.channels = std::atoi(toks[4].c_str());
            info.language = (toks[5] == "(null)" || toks[5] == "und") ? "" : toks[5];
            info.codec    = toks[10];
            for (char& c : info.codec) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

            std::lock_guard<std::mutex> lock(mutex_);
            if (audioCodec_.empty() && !info.codec.empty()) audioCodec_ = info.codec;
            // Avoid duplicating identical single-track updates emitted on seek/start
            info.index = static_cast<int>(audioTracks_.size());
            info.label = formatAudioLabel(info);
            bool dup   = false;
            for (const auto& existing : audioTracks_) {
                if (existing.language == info.language && existing.codec == info.codec &&
                    existing.channels == info.channels) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                audioTracks_.push_back(std::move(info));
            }
        }
    }
}

void StarfishPlayer::parseSubTrackInfo(const char* str) {
    if (!str || !str[0]) return;
    // webOS 25 pipe-separated format verified live on TV:
    // "17|pt|0|taglist|...|false|0|(null)|0|Portuguese"
    std::vector<std::string> parts;
    const char* p = str;
    while (*p) {
        const char* sep = std::strchr(p, '|');
        if (!sep) {
            parts.emplace_back(p);
            break;
        }
        parts.emplace_back(p, sep - p);
        p = sep + 1;
    }
    if (parts.size() >= 2) {
        EmbeddedSubTrack tr;
        tr.index = std::atoi(parts[0].c_str());
        tr.lang  = parts[1];
        std::string fullName = (parts.size() >= 18 && parts.back() != "(null)") ? parts.back() : tr.lang;
        tr.label = fullName + " (Embedded #" + std::to_string(tr.index + 1) + ")";

        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& ex : embeddedSubs_) {
            if (ex.index == tr.index) return;
        }
        embeddedSubs_.push_back(std::move(tr));
    }
}

void StarfishPlayer::parseSubtitleData(const char* str) {
    if (!str || !str[0]) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (subLogCount_ < 8) {
            ++subLogCount_;
            brls::Logger::info("starfish: event 0x20 str={}", str);
        }
    }
    try {
        auto j = json::parse(str);
        std::string rawText = jsonStr(j, "subtitleData");
        int64_t rawPts      = jsonInt64Safe(j, "presentationTime", -1);
        int trackIdx        = static_cast<int>(jsonInt64Safe(j, "subtitle_index", -1));
        int64_t rawDur      = jsonInt64Safe(j, "duration", 0);

        int64_t ptsMs = rawPts;
        if (ptsMs > 100000000LL) {
            ptsMs /= 1000000LL; // GStreamer GstClockTime (ns) -> ms
        }
        if (rawDur > 100000000LL) {
            rawDur /= 1000000LL;
        }

        std::string clean = cleanEmbeddedSubText(rawText);

        std::lock_guard<std::mutex> lock(mutex_);
        hasRedirectedSubs_ = true;
        if (ptsMs < 0) {
            ptsMs = lastPositionMs_;
        }

        // Clamp previous overlapping cue on same track
        for (auto it = embeddedCues_.rbegin(); it != embeddedCues_.rend(); ++it) {
            if (trackIdx < 0 || it->trackIndex < 0 || it->trackIndex == trackIdx) {
                if (ptsMs > it->startMs) {
                    it->endMs = std::min(it->endMs, clean.empty() ? ptsMs : (ptsMs - 30));
                }
                break;
            }
        }

        if (!clean.empty()) {
            int64_t durMs = (rawDur >= 400 && rawDur <= 15000)
                                ? rawDur
                                : std::max<int64_t>(2200, std::min<int64_t>(6500, 1600 + static_cast<int64_t>(clean.size()) * 65));
            EmbeddedSubCue cue;
            cue.trackIndex = trackIdx;
            cue.startMs    = ptsMs;
            cue.endMs      = ptsMs + durMs;
            cue.text       = std::move(clean);
            embeddedCues_.push_back(std::move(cue));
            if (embeddedCues_.size() > 80) {
                embeddedCues_.erase(embeddedCues_.begin(), embeddedCues_.begin() + 20);
            }
        }
    } catch (...) {
    }
}

void StarfishPlayer::parseSourceInfo(const char* str) {
    try {
        auto j = json::parse(str);
        const json& src = j.contains("sourceInfo") && j["sourceInfo"].is_object() ? j["sourceInfo"] : j;

        if (src.contains("programInfo") && src["programInfo"].is_array() && !src["programInfo"].empty()) {
            const auto& prog = src["programInfo"][0];
            if (prog.is_object()) {
                if (prog.contains("duration") && prog["duration"].is_number_integer()) {
                    int64_t d = prog["duration"].get<int64_t>();
                    if (d > 0) {
                        std::lock_guard<std::mutex> lock(mutex_);
                        if (durationMs_ <= 0) durationMs_ = d;
                    }
                }
                if (prog.contains("videoTrackInfo") && prog["videoTrackInfo"].is_array() &&
                    !prog["videoTrackInfo"].empty()) {
                    const auto& vt = prog["videoTrackInfo"][0];
                    if (vt.is_object()) {
                        std::lock_guard<std::mutex> lock(mutex_);
                        if (videoWidth_ <= 0) videoWidth_ = vt.value("width", 0);
                        if (videoHeight_ <= 0) videoHeight_ = vt.value("height", 0);
                        if (videoCodec_.empty()) videoCodec_ = jsonStr(vt, "codec");
                    }
                }
                if (prog.contains("audioTrackInfo") && prog["audioTrackInfo"].is_array()) {
                    std::vector<AudioTrackInfo> tracks;
                    int idx = 0;
                    for (const auto& at : prog["audioTrackInfo"]) {
                        if (!at.is_object()) continue;
                        AudioTrackInfo info;
                        info.index    = at.value("index", idx);
                        info.language = jsonStr(at, "language", jsonStr(at, "lang"));
                        info.codec    = jsonStr(at, "codec");
                        info.channels = at.value("channels", at.value("channel", 0));
                        info.label    = formatAudioLabel(info);
                        tracks.push_back(std::move(info));
                        idx++;
                    }
                    if (!tracks.empty()) {
                        std::lock_guard<std::mutex> lock(mutex_);
                        audioTracks_ = std::move(tracks);
                    }
                }
            }
        }
    } catch (...) {
    }
}

} // namespace stremio
