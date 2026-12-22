#include "core/control_api.hpp"
#include "core/settings.hpp"
#include "stremio/client.hpp"
#include "ui/home_activity.hpp"
#include "ui/player_activity.hpp"

#include <borealis/core/application.hpp>
#include <borealis/core/logger.hpp>
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <sstream>
#include <thread>
#include <vector>

using json = nlohmann::json;

namespace stremio {

namespace {

std::string toLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string urlDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size()) {
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
                if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
                return -1;
            };
            int hi = hexVal(in[i + 1]);
            int lo = hexVal(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(in[i]);
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

std::map<std::string, std::string> parseQueryString(const std::string& qs) {
    std::map<std::string, std::string> params;
    size_t start = 0;
    while (start < qs.size()) {
        size_t amp = qs.find('&', start);
        std::string pair = (amp == std::string::npos) ? qs.substr(start) : qs.substr(start, amp - start);
        if (!pair.empty()) {
            size_t eq = pair.find('=');
            if (eq == std::string::npos) {
                params[urlDecode(pair)] = "";
            } else {
                params[urlDecode(pair.substr(0, eq))] = urlDecode(pair.substr(eq + 1));
            }
        }
        if (amp == std::string::npos) break;
        start = amp + 1;
    }
    return params;
}

std::vector<std::string> splitPath(const std::string& path) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start < path.size()) {
        while (start < path.size() && path[start] == '/') start++;
        if (start >= path.size()) break;
        size_t slash = path.find('/', start);
        std::string seg = (slash == std::string::npos) ? path.substr(start) : path.substr(start, slash - start);
        if (!seg.empty()) parts.push_back(urlDecode(seg));
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return parts;
}

std::string playbackStateStr(PlaybackState st) {
    switch (st) {
        case PlaybackState::IDLE:    return "idle";
        case PlaybackState::LOADING: return "loading";
        case PlaybackState::PLAYING: return "playing";
        case PlaybackState::PAUSED:  return "paused";
        case PlaybackState::ENDED:   return "ended";
        case PlaybackState::ERROR:   return "error";
    }
    return "idle";
}

// Pick the best playable stream matching optional quality / audio preferences (or index)
bool pickBestStream(const std::vector<StreamItem>& streams,
                    const std::string& qualityPref,
                    const std::string& audioPref,
                    int explicitIndex,
                    StreamItem& outStream) {
    if (streams.empty()) return false;

    if (explicitIndex >= 0 && explicitIndex < static_cast<int>(streams.size())) {
        StreamItem s = streams[static_cast<size_t>(explicitIndex)];
        if (s.url.empty() && !s.infoHash.empty()) {
            std::string srv = AppSettings::instance().get().streamingServerUrl;
            if (!srv.empty()) s.url = StremioClient::instance().resolveP2pStreamUrl(srv, s);
        }
        if (!s.url.empty()) {
            outStream = std::move(s);
            return true;
        }
    }

    std::string qLow = toLower(qualityPref);
    std::string aLow = toLower(audioPref);

    auto scoreStream = [&](const StreamItem& s) -> int {
        if (s.url.empty()) return -1000;
        std::string hay = toLower(s.name + " " + s.title + " " + s.filename);
        int score = 100;
        // Prefer instant/cached direct HTTPS streams
        if (hay.find("tb+") != std::string::npos || hay.find("rd+") != std::string::npos ||
            hay.find("ad+") != std::string::npos || hay.find("cached") != std::string::npos ||
            hay.find("\xE2\x9A\xA1") != std::string::npos) {
            score += 40;
        }
        // Quality preference
        if (!qLow.empty()) {
            if ((qLow == "4k" || qLow == "2160p" || qLow == "uhd") &&
                (hay.find("4k") != std::string::npos || hay.find("2160") != std::string::npos)) {
                score += 60;
            } else if (qLow == "1080p" && hay.find("1080") != std::string::npos) {
                score += 60;
            } else if (qLow == "720p" && hay.find("720") != std::string::npos) {
                score += 60;
            } else if (qLow == "hdr" &&
                       (hay.find("hdr") != std::string::npos || hay.find("dolby") != std::string::npos)) {
                score += 50;
            }
        } else {
            // Default balanced preference: 4K or 1080p
            if (hay.find("4k") != std::string::npos || hay.find("2160") != std::string::npos) score += 20;
            else if (hay.find("1080") != std::string::npos) score += 18;
        }
        // Audio preference (e.g. "por" / "pt" / "dublado" / "dual")
        if (!aLow.empty()) {
            if ((aLow == "por" || aLow == "pt" || aLow == "pob" || aLow == "pt-br" || aLow == "dublado") &&
                (hay.find("dublado") != std::string::npos || hay.find("dual") != std::string::npos ||
                 hay.find("pt-br") != std::string::npos || hay.find("portug") != std::string::npos ||
                 hay.find("\xF0\x9F\x87\xA7\xF0\x9F\x87\xB7") != std::string::npos)) {
                score += 80;
            } else if (hay.find(aLow) != std::string::npos) {
                score += 50;
            }
        }
        return score;
    };

    int bestScore = -999;
    int bestIdx   = -1;
    for (size_t i = 0; i < streams.size(); ++i) {
        int sc = scoreStream(streams[i]);
        if (sc > bestScore) {
            bestScore = sc;
            bestIdx   = static_cast<int>(i);
        }
    }
    if (bestIdx >= 0) {
        outStream = streams[static_cast<size_t>(bestIdx)];
        return true;
    }

    // Fallback: LAN Streaming Server P2P resolution if configured
    std::string srv = AppSettings::instance().get().streamingServerUrl;
    if (!srv.empty()) {
        for (const auto& s : streams) {
            if (!s.infoHash.empty()) {
                StreamItem resolved = s;
                resolved.url = StremioClient::instance().resolveP2pStreamUrl(srv, s);
                if (!resolved.url.empty()) {
                    outStream = std::move(resolved);
                    return true;
                }
            }
        }
    }
    return false;
}

void launchPlayAsync(std::string type,
                     std::string idOrVideoId,
                     std::string query,
                     int season,
                     int episode,
                     std::string quality,
                     std::string audioPref,
                     std::string subPref,
                     int streamIndex) {
    // Optionally temporarily update preferred audio/sub language if explicitly requested by AI
    if (!audioPref.empty() || !subPref.empty()) {
        auto cfg = AppSettings::instance().get();
        bool changed = false;
        if (!audioPref.empty()) {
            std::string a = toLower(audioPref);
            if (a == "pt" || a == "pt-br" || a == "pob" || a == "dublado") a = "por";
            else if (a == "en" || a == "original") a = (a == "original") ? "orig" : "eng";
            cfg.audioDefaultLang = a;
            changed = true;
        }
        if (!subPref.empty()) {
            std::string s = toLower(subPref);
            if (s == "pt" || s == "pt-br" || s == "portugues") s = "pob";
            else if (s == "en" || s == "english") s = "eng";
            else if (s == "none") s = "off";
            cfg.subDefaultLang = s;
            changed = true;
        }
        if (changed) AppSettings::instance().update(cfg);
    }

    std::thread([type, idOrVideoId, query, season, episode, quality, audioPref, streamIndex]() mutable {
        brls::sync([]() { brls::Application::notify("AI: Preparing playback..."); });

        MetaItem meta;
        std::string videoId = idOrVideoId;

        // 1. Resolve by search query if no direct IMDb/TMDB ID was given
        if (videoId.empty() && !query.empty()) {
            auto rows = StremioClient::instance().searchAll(query);
            for (const auto& r : rows) {
                if (!type.empty() && r.type != type) continue;
                if (!r.items.empty()) {
                    meta = r.items[0];
                    break;
                }
            }
            if (meta.id.empty()) {
                for (const auto& r : rows) {
                    if (!r.items.empty()) {
                        meta = r.items[0];
                        break;
                    }
                }
            }
            if (meta.id.empty()) {
                brls::sync([query]() { brls::Application::notify("AI: Title not found: " + query); });
                return;
            }
            type    = meta.type;
            videoId = meta.id;
        }

        // Split base meta ID vs episode videoId (e.g. "tt12324366:2:7" -> metaId="tt12324366")
        std::string baseId = videoId;
        auto colon = baseId.find(':');
        if (colon != std::string::npos) {
            baseId = baseId.substr(0, colon);
            if (type.empty()) type = "series";
        }
        if (type.empty()) type = (season > 0 || episode > 0) ? "series" : "movie";

        // 2. Fetch full metadata (populates episodes list, logo, backdrop, PT-BR title)
        meta = StremioClient::instance().fetchMeta(type, baseId, meta.id.empty() ? nullptr : &meta);
        if (meta.id.empty()) meta.id = baseId;
        if (meta.type.empty()) meta.type = type;

        // 3. Resolve target episode for series if caller passed season/episode or omitted them
        if (meta.type == "series" && videoId.find(':') == std::string::npos) {
            if (season > 0 && episode > 0) {
                videoId = meta.id + ":" + std::to_string(season) + ":" + std::to_string(episode);
            } else {
                // Check Continue Watching first so "play Percy Jackson" resumes where user left off!
                for (const auto& cw : StremioClient::instance().continueWatching()) {
                    if (cw.id == meta.id && !cw.lastVideoId.empty()) {
                        videoId          = cw.lastVideoId;
                        meta.lastVideoId = cw.lastVideoId;
                        meta.timeOffsetMs = cw.timeOffsetMs;
                        break;
                    }
                }
                if (videoId.find(':') == std::string::npos && !meta.videos.empty()) {
                    for (const auto& v : meta.videos) {
                        if (v.season > 0) { videoId = v.id; break; }
                    }
                    if (videoId.find(':') == std::string::npos) videoId = meta.videos[0].id;
                }
            }
        }

        // 4. Fetch streams and auto-pick the best direct HTTPS stream
        auto streams = StremioClient::instance().fetchStreams(meta.type, videoId);
        StreamItem picked;
        if (!pickBestStream(streams, quality, audioPref, streamIndex, picked)) {
            // Fallback: open Streams screen so user can see available sources
            HomeActivity::openMetaDirect(meta, true, videoId);
            brls::sync([]() { brls::Application::notify("AI: Opened streams list (no direct stream matched)"); });
            return;
        }

        HomeActivity::playStreamDirect(meta, videoId, picked);
    }).detach();
}

void sendHttpResponse(int fd, int statusCode, const std::string& statusText, const std::string& body) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n"
        << "Content-Type: application/json; charset=utf-8\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Access-Control-Allow-Origin: *\r\n"
        << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
        << "Access-Control-Allow-Headers: Content-Type\r\n"
        << "Connection: close\r\n\r\n"
        << body;
    std::string resp = oss.str();
    size_t sent = 0;
    while (sent < resp.size()) {
        ssize_t n = send(fd, resp.data() + sent, resp.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

json metaToJson(const MetaItem& m) {
    json j = {
        {"id", m.id},
        {"type", m.type},
        {"name", m.name},
        {"releaseInfo", m.releaseInfo},
        {"imdbRating", m.imdbRating},
        {"runtime", m.runtime},
        {"description", m.description},
        {"genres", m.genres},
        {"cast", m.cast},
        {"director", m.director},
        {"poster", m.bestPosterSmall()},
        {"backdrop", m.bestBackdrop()},
        {"watched", (m.flaggedWatched > 0 || m.timesWatched > 0 || StremioClient::instance().isItemWatched(m.id))},
    };
    if (!m.lastVideoId.empty()) j["lastVideoId"] = m.lastVideoId;
    if (m.timeOffsetMs > 0)     j["timeOffsetMs"] = m.timeOffsetMs;
    if (m.durationMs > 0)       j["durationMs"] = m.durationMs;
    if (m.durationMs > m.timeOffsetMs && m.timeOffsetMs > 0) {
        j["minutesLeft"] = (m.durationMs - m.timeOffsetMs) / 60000;
        j["progress"]    = m.watchProgress;
    }
    return j;
}

} // namespace

ControlApi& ControlApi::instance() {
    static ControlApi inst;
    return inst;
}

ControlApi::~ControlApi() {
    stop();
}

bool ControlApi::start(uint16_t port) {
    if (running_.load()) return true;
    port_ = port;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        brls::Logger::error("control_api: socket() failed");
        return false;
    }

    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // Strictly 127.0.0.1 (local TV services only!)
    addr.sin_port        = htons(port_);

    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        brls::Logger::error("control_api: bind(127.0.0.1:{}) failed", port_);
        close(fd);
        return false;
    }
    if (listen(fd, 8) < 0) {
        brls::Logger::error("control_api: listen() failed");
        close(fd);
        return false;
    }

    listenFd_ = fd;
    running_.store(true);
    thread_ = std::thread(&ControlApi::serverLoop, this);
    brls::Logger::info("control_api: listening on http://127.0.0.1:{}", port_);
    return true;
}

void ControlApi::stop() {
    if (!running_.exchange(false)) return;
    if (listenFd_ >= 0) {
        shutdown(listenFd_, SHUT_RDWR);
        close(listenFd_);
        listenFd_ = -1;
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool ControlApi::dispatchDeeplinkUri(const std::string& uri, std::string* outMessage) {
    auto setMsg = [&](const std::string& m) {
        if (outMessage) *outMessage = m;
    };

    std::string trimmed = uri;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.pop_back();
    if (trimmed.empty()) {
        setMsg("Empty deeplink URI");
        return false;
    }

    // Strip scheme ("stremionative://" or "stremio://")
    std::string rest = trimmed;
    auto schemePos = rest.find("://");
    if (schemePos != std::string::npos) {
        rest = rest.substr(schemePos + 3);
    }

    std::string pathPart = rest;
    std::string queryPart;
    auto qPos = rest.find('?');
    if (qPos != std::string::npos) {
        pathPart  = rest.substr(0, qPos);
        queryPart = rest.substr(qPos + 1);
    }

    auto segs   = splitPath(pathPart);
    auto params = parseQueryString(queryPart);
    if (segs.empty()) {
        HomeActivity::navigateToTab("home");
        setMsg("navigated to home");
        return true;
    }

    std::string route = toLower(segs[0]);

    // 1. Direct tab navigation: stremionative://tab/movies OR stremionative://movies
    if (route == "tab" && segs.size() >= 2) {
        std::string t = toLower(segs[1]);
        HomeActivity::navigateToTab(t);
        setMsg("switched tab to " + t);
        return true;
    }
    if (route == "home" || route == "movies" || route == "series" ||
        route == "discover" || route == "library" || route == "addons" || route == "settings") {
        HomeActivity::navigateToTab(route);
        setMsg("switched tab to " + route);
        return true;
    }

    // 2. Back navigation: stremionative://back
    if (route == "back") {
        HomeActivity::navigateBack();
        setMsg("navigated back");
        return true;
    }

    // 3. Search: stremionative://search?q=... OR stremionative://search/<query>
    if (route == "search") {
        std::string q = params.count("q") ? params["q"] : (params.count("query") ? params["query"] : "");
        if (q.empty() && segs.size() >= 2) q = segs[1];
        if (q.empty()) {
            HomeActivity::navigateToTab("search");
            setMsg("opened search tab");
        } else {
            HomeActivity::openSearchForQuery(q);
            setMsg("searching for: " + q);
        }
        return true;
    }

    // 4. Continue Watching instant resume: stremionative://continue
    if (route == "continue") {
        auto cw = StremioClient::instance().continueWatching();
        if (cw.empty()) {
            setMsg("Continue Watching is empty");
            return false;
        }
        const auto& top = cw[0];
        std::string vid = !top.lastVideoId.empty() ? top.lastVideoId : top.id;
        launchPlayAsync(top.type, vid, "", 0, 0,
                        params.count("quality") ? params["quality"] : "",
                        params.count("audio") ? params["audio"] : "",
                        params.count("sub") ? params["sub"] : "",
                        -1);
        setMsg("resuming " + top.name);
        return true;
    }

    // 5. Detail or Streams: stremionative://detail/<type>/<id> or stremionative://streams/<type>/<videoId>
    if (route == "detail" || route == "streams") {
        bool forceStreams = (route == "streams");
        std::string type  = (segs.size() >= 3) ? toLower(segs[1]) : (params.count("type") ? toLower(params["type"]) : "");
        std::string vid   = (segs.size() >= 3) ? segs[2] : (segs.size() == 2 ? segs[1] : params["id"]);
        if (vid.empty()) {
            setMsg("Missing id for " + route);
            return false;
        }
        std::string baseId = vid;
        auto col = baseId.find(':');
        if (col != std::string::npos) {
            baseId = baseId.substr(0, col);
            if (type.empty()) type = "series";
        }
        if (type.empty()) type = "movie";

        std::thread([type, baseId, vid, forceStreams]() {
            MetaItem meta = StremioClient::instance().fetchMeta(type, baseId);
            if (meta.id.empty()) { meta.id = baseId; meta.type = type; meta.name = baseId; }
            HomeActivity::openMetaDirect(meta, forceStreams, vid);
        }).detach();
        setMsg("opening " + route + " for " + vid);
        return true;
    }

    // 6. Direct Play (with smart search + best-stream auto-pick!):
    //    stremionative://play/series/tt12324366:2:7?quality=4k&audio=por&sub=pob
    //    stremionative://play?q=Percy+Jackson&type=series&s=2&e=7&audio=por
    if (route == "play") {
        std::string type;
        std::string vid;
        if (segs.size() >= 3) {
            type = toLower(segs[1]);
            vid  = segs[2];
        } else if (segs.size() == 2) {
            vid = segs[1];
        }
        if (params.count("type")) type = toLower(params["type"]);
        if (params.count("id") && vid.empty()) vid = params["id"];
        if (params.count("videoId") && vid.empty()) vid = params["videoId"];

        std::string q = params.count("q") ? params["q"] : (params.count("query") ? params["query"] : "");
        int s = 0, e = 0, idx = -1;
        try {
            if (params.count("s")) s = std::stoi(params["s"]);
            else if (params.count("season")) s = std::stoi(params["season"]);
            if (params.count("e")) e = std::stoi(params["e"]);
            else if (params.count("episode")) e = std::stoi(params["episode"]);
            if (params.count("index")) idx = std::stoi(params["index"]);
        } catch (...) {
        }

        if (vid.empty() && q.empty()) {
            setMsg("play requires either id/videoId or q=<title>");
            return false;
        }
        std::string qual  = params.count("quality") ? params["quality"] : "";
        std::string aud   = params.count("audio") ? params["audio"] : "";
        std::string sub   = params.count("sub") ? params["sub"] : (params.count("subtitle") ? params["subtitle"] : "");

        launchPlayAsync(type, vid, q, s, e, qual, aud, sub, idx);
        setMsg("starting playback");
        return true;
    }

    setMsg("Unknown deeplink route: " + route);
    return false;
}

bool ControlApi::handleLaunchPayload(const std::string& raw, std::string* outMessage) {
    if (raw.empty()) return false;
    if (raw.rfind("stremionative://", 0) == 0 || raw.rfind("stremio://", 0) == 0) {
        return dispatchDeeplinkUri(raw, outMessage);
    }

    try {
        auto j = json::parse(raw);
        if (!j.is_object()) return false;

        // Direct URI field: {"uri": "stremionative://..."} or {"target": "..."} or {"contentTarget": "..."}
        for (const char* k : {"uri", "deeplink", "target", "contentTarget"}) {
            if (j.contains(k) && j[k].is_string() && !j[k].get<std::string>().empty()) {
                return dispatchDeeplinkUri(j[k].get<std::string>(), outMessage);
            }
        }

        // Structured JSON command: {"action": "play"|"search"|"tab"|"detail"|"streams"|"continue"|"back", ...}
        std::string action = j.value("action", "");
        if (action.empty()) return false;
        action = toLower(action);

        if (action == "tab") {
            std::string tab = toLower(j.value("tab", "home"));
            return dispatchDeeplinkUri("stremionative://tab/" + tab, outMessage);
        }
        if (action == "back") {
            return dispatchDeeplinkUri("stremionative://back", outMessage);
        }
        if (action == "continue") {
            return dispatchDeeplinkUri("stremionative://continue", outMessage);
        }
        if (action == "search") {
            std::string q = j.value("query", j.value("q", ""));
            if (q.empty()) {
                HomeActivity::navigateToTab("search");
                if (outMessage) *outMessage = "opened search";
            } else {
                HomeActivity::openSearchForQuery(q);
                if (outMessage) *outMessage = "searching for: " + q;
            }
            return true;
        }
        if (action == "detail" || action == "streams") {
            std::string t   = toLower(j.value("type", "movie"));
            std::string vid = j.value("videoId", j.value("id", ""));
            return dispatchDeeplinkUri("stremionative://" + action + "/" + t + "/" + vid, outMessage);
        }
        if (action == "play") {
            std::string t   = toLower(j.value("type", ""));
            std::string vid = j.value("videoId", j.value("id", ""));
            std::string q   = j.value("query", j.value("q", ""));
            int s           = j.value("season", j.value("s", 0));
            int e           = j.value("episode", j.value("e", 0));
            int idx         = j.value("index", -1);
            std::string qual = j.value("quality", "");
            std::string aud  = j.value("audio", "");
            std::string sub  = j.value("sub", j.value("subtitle", ""));
            if (vid.empty() && q.empty()) {
                if (outMessage) *outMessage = "play requires id/videoId or query";
                return false;
            }
            launchPlayAsync(t, vid, q, s, e, qual, aud, sub, idx);
            if (outMessage) *outMessage = "starting playback";
            return true;
        }
    } catch (...) {
        return false;
    }
    return false;
}

void ControlApi::serverLoop() {
    while (running_.load() && listenFd_ >= 0) {
        pollfd pfd{};
        pfd.fd     = listenFd_;
        pfd.events = POLLIN;
        int pr = poll(&pfd, 1, 250);
        if (pr <= 0) continue;

        sockaddr_in cliAddr{};
        socklen_t cliLen = sizeof(cliAddr);
        int cfd = accept(listenFd_, reinterpret_cast<sockaddr*>(&cliAddr), &cliLen);
        if (cfd < 0) continue;

        // Handle each request in a tiny short-lived worker thread so slow /api/search or /api/streams
        // calls never block instant /api/state or /api/player commands!
        std::thread([this, cfd]() {
            handleClient(cfd);
            close(cfd);
        }).detach();
    }
}

void ControlApi::handleClient(int clientFd) {
    timeval tv{};
    tv.tv_sec  = 3;
    tv.tv_usec = 0;
    setsockopt(clientFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(clientFd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    std::string req;
    req.reserve(2048);
    char buf[2048];
    size_t headerEnd     = std::string::npos;
    size_t contentLength = 0;

    while (req.size() < 65536) {
        ssize_t n = recv(clientFd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
        if (headerEnd == std::string::npos) {
            headerEnd = req.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                std::string hdrs = toLower(req.substr(0, headerEnd));
                auto clPos = hdrs.find("content-length:");
                if (clPos != std::string::npos) {
                    size_t nl = hdrs.find('\n', clPos);
                    std::string val = hdrs.substr(clPos + 15, (nl == std::string::npos) ? std::string::npos : (nl - clPos - 15));
                    try { contentLength = static_cast<size_t>(std::stoul(val)); } catch (...) {}
                }
            }
        }
        if (headerEnd != std::string::npos && req.size() >= headerEnd + 4 + contentLength) {
            break;
        }
    }
    if (req.empty()) return;

    auto lineEnd = req.find("\r\n");
    std::string reqLine = (lineEnd == std::string::npos) ? req : req.substr(0, lineEnd);
    std::istringstream iss(reqLine);
    std::string method, target;
    iss >> method >> target;
    if (method.empty() || target.empty()) {
        sendHttpResponse(clientFd, 400, "Bad Request", R"({"ok":false,"error":"Malformed HTTP request"})");
        return;
    }
    if (method == "OPTIONS") {
        sendHttpResponse(clientFd, 200, "OK", "{}");
        return;
    }

    std::string body;
    if (headerEnd != std::string::npos && headerEnd + 4 < req.size()) {
        body = req.substr(headerEnd + 4, contentLength > 0 ? contentLength : std::string::npos);
    }

    std::string path = target;
    std::string qs;
    auto qpos = target.find('?');
    if (qpos != std::string::npos) {
        path = target.substr(0, qpos);
        qs   = target.substr(qpos + 1);
    }
    auto params = parseQueryString(qs);

    // ── GET /api/health ──
    if (path == "/api/health" || path == "/") {
        json r = {
            {"ok", true},
            {"appId", "com.github.rafelis1997.stremionative"},
            {"version", "1.0.0"},
            {"port", port_},
        };
        sendHttpResponse(clientFd, 200, "OK", r.dump());
        return;
    }

    // ── GET /api/capabilities (self-describing discovery schema for TV AI assistant!) ──
    if (path == "/api/capabilities") {
        json r = {
            {"ok", true},
            {"appId", "com.github.rafelis1997.stremionative"},
            {"version", "1.0.0"},
            {"deeplinkScheme", "stremionative://"},
            {"deeplinks", {
                "stremionative://tab/<home|movies|series|discover|library|addons|settings|search>",
                "stremionative://search?q=<title_or_person>",
                "stremionative://detail/<movie|series>/<imdbId>",
                "stremionative://streams/<movie|series>/<videoId>",
                "stremionative://play/<movie|series>/<videoId>?quality=4k&audio=por&sub=pob",
                "stremionative://play?q=<title>&type=series&s=2&e=7&quality=4k&audio=por&sub=pob",
                "stremionative://continue",
                "stremionative://back"
            }},
            {"endpoints", {
                {"GET /api/state",    "Live app screen, active tab, hero title, and full player state"},
                {"GET /api/continue", "Continue Watching list with lastVideoId and remaining minutes"},
                {"GET /api/library",  "User library items (?type=all|movie|series&limit=50)"},
                {"GET /api/search",   "Multi-addon search (?q=<query>) returning movies & series JSON"},
                {"GET /api/meta",     "Full metadata & episodes (?type=movie|series&id=<tt...>)"},
                {"GET /api/streams",  "Available streams (?type=movie|series&id=<videoId>)"},
                {"POST /api/open",    "Navigate/play via {\"uri\":\"stremionative://...\"} or {\"action\":\"play\",\"query\":...}"},
                {"POST /api/player",  "Control playback: pause, resume, toggle_pause, stop, seek, skip_intro, next_episode, audio, subtitle, subtitle_delay, speed, scale, stats, osd"}
            }}
        };
        sendHttpResponse(clientFd, 200, "OK", r.dump(2));
        return;
    }

    // ── GET /api/state ──
    if (path == "/api/state") {
        auto home   = HomeActivity::getStateSnapshot();
        auto player = PlayerActivity::getActiveState();

        json pJson = {{"active", false}};
        if (player.active) {
            json tracks = json::array();
            for (const auto& t : player.snap.audioTracks) {
                tracks.push_back({{"index", t.index}, {"language", t.language}, {"codec", t.codec}, {"label", t.label}});
            }
            pJson = {
                {"active", true},
                {"state", playbackStateStr(player.snap.state)},
                {"buffering", player.snap.buffering},
                {"id", player.id},
                {"type", player.type},
                {"videoId", player.videoId},
                {"title", player.title},
                {"positionMs", player.snap.positionMs},
                {"durationMs", player.snap.durationMs},
                {"playRate", player.snap.playRate},
                {"videoScale", player.snap.videoScaleMode},
                {"videoWidth", player.snap.videoWidth},
                {"videoHeight", player.snap.videoHeight},
                {"hdr", player.snap.hdrType},
                {"videoCodec", player.snap.videoCodec},
                {"audioCodec", player.snap.audioCodec},
                {"activeAudioTrack", player.snap.activeAudioTrack},
                {"audioTracks", tracks},
                {"activeSubtitle", player.activeSubtitle},
                {"subtitleDelayMs", player.subtitleDelayMs},
                {"availableSubtitlesCount", player.availableSubtitlesCount},
                {"hasSkipSegment", player.hasSkipSegment},
                {"skipSegmentType", player.skipSegmentType},
                {"hasNextEpisode", player.hasNextEpisode},
                {"nextEpisodeId", player.nextEpisodeId},
            };
        }

        json r = {
            {"ok", true},
            {"screen", player.active ? "player" : "home"},
            {"tab", home.tab},
            {"loggedIn", StremioClient::instance().isLoggedIn()},
            {"hero", home.hero.id.empty() ? json(nullptr) : metaToJson(home.hero)},
            {"player", pJson},
        };
        sendHttpResponse(clientFd, 200, "OK", r.dump());
        return;
    }

    // ── GET /api/continue ──
    if (path == "/api/continue") {
        auto cw = StremioClient::instance().continueWatching();
        json arr = json::array();
        for (const auto& m : cw) arr.push_back(metaToJson(m));
        sendHttpResponse(clientFd, 200, "OK", json({{"ok", true}, {"count", arr.size()}, {"items", arr}}).dump());
        return;
    }

    // ── GET /api/library ──
    if (path == "/api/library") {
        std::string tf = params.count("type") ? toLower(params["type"]) : "all";
        size_t limit   = 50;
        if (params.count("limit")) {
            try { limit = std::min<size_t>(200, std::max<size_t>(1, std::stoul(params["limit"]))); } catch (...) {}
        }
        auto lib = StremioClient::instance().libraryItems();
        json arr = json::array();
        for (const auto& m : lib) {
            if (tf != "all" && m.type != tf) continue;
            arr.push_back(metaToJson(m));
            if (arr.size() >= limit) break;
        }
        sendHttpResponse(clientFd, 200, "OK", json({{"ok", true}, {"count", arr.size()}, {"items", arr}}).dump());
        return;
    }

    // ── GET /api/search?q=... ──
    if (path == "/api/search") {
        std::string q = params.count("q") ? params["q"] : (params.count("query") ? params["query"] : "");
        if (q.empty()) {
            sendHttpResponse(clientFd, 400, "Bad Request", R"({"ok":false,"error":"Missing query param q"})");
            return;
        }
        auto rows = StremioClient::instance().searchAll(q);
        json outRows = json::array();
        for (const auto& row : rows) {
            json items = json::array();
            for (size_t i = 0; i < row.items.size() && i < 15; ++i) {
                items.push_back(metaToJson(row.items[i]));
            }
            outRows.push_back({{"title", row.title}, {"type", row.type}, {"items", items}});
        }
        sendHttpResponse(clientFd, 200, "OK", json({{"ok", true}, {"query", q}, {"rows", outRows}}).dump());
        return;
    }

    // ── GET /api/meta?type=series&id=tt12324366 ──
    if (path == "/api/meta") {
        std::string type = params.count("type") ? toLower(params["type"]) : "movie";
        std::string id   = params.count("id") ? params["id"] : "";
        if (id.empty()) {
            sendHttpResponse(clientFd, 400, "Bad Request", R"({"ok":false,"error":"Missing id param"})");
            return;
        }
        auto meta = StremioClient::instance().fetchMeta(type, id);
        json j    = metaToJson(meta);
        if (!meta.videos.empty()) {
            json eps = json::array();
            for (const auto& v : meta.videos) {
                eps.push_back({
                    {"id", v.id},
                    {"season", v.season},
                    {"episode", v.episode},
                    {"title", v.title},
                    {"released", v.released},
                    {"watched", StremioClient::instance().isEpisodeWatched(meta, v.id)},
                });
            }
            j["videos"] = eps;
        }
        sendHttpResponse(clientFd, 200, "OK", json({{"ok", true}, {"meta", j}}).dump());
        return;
    }

    // ── GET /api/streams?type=series&id=tt12324366:2:7 ──
    if (path == "/api/streams") {
        std::string type = params.count("type") ? toLower(params["type"]) : "movie";
        std::string vid  = params.count("id") ? params["id"] : (params.count("videoId") ? params["videoId"] : "");
        if (vid.empty()) {
            sendHttpResponse(clientFd, 400, "Bad Request", R"({"ok":false,"error":"Missing id param"})");
            return;
        }
        auto streams = StremioClient::instance().fetchStreams(type, vid);
        json arr     = json::array();
        for (size_t i = 0; i < streams.size() && i < 40; ++i) {
            const auto& s = streams[i];
            arr.push_back({
                {"index", static_cast<int>(i)},
                {"addon", s.addonName},
                {"name", s.name},
                {"title", s.title},
                {"filename", s.filename},
                {"directHttps", !s.url.empty()},
                {"p2p", s.url.empty() && !s.infoHash.empty()},
            });
        }
        sendHttpResponse(clientFd, 200, "OK", json({{"ok", true}, {"count", arr.size()}, {"streams", arr}}).dump());
        return;
    }

    // ── POST or GET /api/open (deeplink URI or JSON action!) ──
    if (path == "/api/open" || path == "/api/deeplink") {
        std::string msg;
        bool ok = false;
        if (params.count("uri") && !params["uri"].empty()) {
            ok = dispatchDeeplinkUri(params["uri"], &msg);
        } else if (!body.empty()) {
            ok = handleLaunchPayload(body, &msg);
        } else if (params.count("action")) {
            json j = json::object();
            for (const auto& kv : params) j[kv.first] = kv.second;
            ok = handleLaunchPayload(j.dump(), &msg);
        } else {
            msg = "Provide ?uri=stremionative://... or JSON body {\"uri\":...} / {\"action\":...}";
        }
        sendHttpResponse(clientFd, ok ? 200 : 400, ok ? "OK" : "Bad Request",
                         json({{"ok", ok}, {"message", msg}}).dump());
        return;
    }

    // ── POST or GET /api/player (surgical live playback controls!) ──
    if (path == "/api/player") {
        json j = json::object();
        if (!body.empty()) {
            try { j = json::parse(body); } catch (...) {}
        }
        for (const auto& kv : params) {
            if (!j.contains(kv.first)) j[kv.first] = kv.second;
        }

        std::string action = toLower(j.value("action", ""));
        std::string strArg;
        int64_t numArg = -1;
        double dblArg  = 1.0;

        auto getNum = [&](const char* k, int64_t def) -> int64_t {
            if (!j.contains(k)) return def;
            if (j[k].is_number()) return j[k].get<int64_t>();
            if (j[k].is_string()) {
                try { return std::stoll(j[k].get<std::string>()); } catch (...) {}
            }
            return def;
        };
        auto getDbl = [&](const char* k, double def) -> double {
            if (!j.contains(k)) return def;
            if (j[k].is_number()) return j[k].get<double>();
            if (j[k].is_string()) {
                try { return std::stod(j[k].get<std::string>()); } catch (...) {}
            }
            return def;
        };

        if (action == "seek") {
            if (j.contains("positionMs")) {
                action = "seek_to";
                numArg = getNum("positionMs", 0);
            } else if (j.contains("positionSec")) {
                action = "seek_to";
                numArg = getNum("positionSec", 0) * 1000;
            } else if (j.contains("deltaMs")) {
                action = "seek_delta";
                numArg = getNum("deltaMs", 0);
            } else {
                action = "seek_delta";
                numArg = getNum("deltaSec", 15) * 1000;
            }
        } else if (action == "audio") {
            strArg = j.value("lang", j.value("language", ""));
            numArg = getNum("index", -1);
        } else if (action == "subtitle" || action == "subtitles") {
            action = "subtitle";
            strArg = j.value("lang", j.value("language", ""));
            numArg = getNum("index", -1);
        } else if (action == "subtitle_delay") {
            if (j.contains("offsetMs")) {
                strArg = "absolute";
                numArg = getNum("offsetMs", 0);
            } else {
                strArg = "delta";
                numArg = getNum("deltaMs", 0);
            }
        } else if (action == "speed") {
            dblArg = getDbl("rate", 1.0);
        } else if (action == "scale") {
            strArg = toLower(j.value("mode", "fit"));
        } else if (action == "stats") {
            if (j.contains("show") && j["show"].is_boolean()) {
                numArg = j["show"].get<bool>() ? 1 : 0;
            }
        }

        std::string msg;
        bool ok = PlayerActivity::executeRemoteCommand(action, strArg, numArg, dblArg, &msg);
        sendHttpResponse(clientFd, ok ? 200 : 400, ok ? "OK" : "Bad Request",
                         json({{"ok", ok}, {"message", msg}}).dump());
        return;
    }

    sendHttpResponse(clientFd, 404, "Not Found", R"({"ok":false,"error":"Unknown endpoint; see GET /api/capabilities"})");
}

} // namespace stremio
