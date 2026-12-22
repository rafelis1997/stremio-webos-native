#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace stremio {

struct VideoEpisode {
    std::string id;        // e.g. "tt0944947:1:1"
    std::string title;
    std::string thumbnail;
    std::string overview;
    std::string released;  // ISO date e.g. "2024-01-17T00:00:00.000Z"
    int season  = 0;
    int episode = 0;
};

struct SkipSegment {
    std::string type;  // "intro", "outro", "recap"
    int64_t startMs = 0;
    int64_t endMs   = 0;
};

struct MetaItem {
    std::string id;          // e.g. "tt15239678"
    std::string type;        // "movie" | "series" | "tv" | "channel"
    std::string name;
    std::string poster;
    std::string background;
    std::string logo;
    std::string description;
    std::string releaseInfo;
    std::string runtime;
    std::string imdbRating;
    std::string trailerYtId; // YouTube ID from meta.trailers / trailerStreams
    std::vector<std::string> genres;
    std::vector<std::string> cast;
    std::vector<std::string> director;
    std::vector<VideoEpisode> videos;

    // Cloud Library & Continue Watching progress state
    float watchProgress = 0.0f;
    std::string lastVideoId;
    std::string lastWatchedIso;
    std::string watchedBitfield; // Stremio "<lastId>:<len>:<base64(zlib(bits))>"
    int timesWatched     = 0;
    int flaggedWatched   = 0;
    int64_t timeOffsetMs = 0;
    int64_t durationMs   = 0;
    bool fromCustomAddon = false;

    std::string bestPosterSmall() const {
        if (!poster.empty()) return poster;
        if (id.rfind("tt", 0) == 0)
            return "https://images.metahub.space/poster/small/" + id + "/img";
        return "";
    }

    std::string bestBackdrop() const {
        if (!background.empty()) return background;
        if (id.rfind("tt", 0) == 0)
            return "https://images.metahub.space/background/medium/" + id + "/img";
        return bestPosterSmall();
    }

    std::string bestLogo() const {
        if (!logo.empty()) return logo;
        if (id.rfind("tt", 0) == 0)
            return "https://images.metahub.space/logo/medium/" + id + "/img";
        return "";
    }
};

struct StreamItem {
    std::string addonName;
    std::string name;        // e.g. "Addon Name\n4K DV | HDR"
    std::string title;       // full stream description line(s)
    std::string url;         // direct HTTPS/HTTP playback URL returned by user's addon
    std::string infoHash;    // P2P torrent infoHash (playable via Remote Streaming Server!)
    int fileIdx = -1;        // P2P torrent file index
    std::string bingeGroup;
    std::string filename;
    int64_t videoSize = 0;
    std::map<std::string, std::string> requestHeaders;
};

struct SubtitleItem {
    std::string id;
    std::string url;
    std::string lang;
    std::string addonName;
};

struct AddonCatalogRef {
    std::string type;  // "movie" | "series" | "tv" | "channel"
    std::string id;    // "top" | "tmdb.trending" | etc.
    std::string name;
    bool requiresSearch = false;
    bool supportsSearch = false;
    std::vector<std::string> genres; // manifest extra[name=="genre"].options
};

struct AddonManifest {
    std::string id;
    std::string name;
    std::string version;
    std::string description;
    std::string transportUrl; // full manifest.json URL
    std::string baseUrl;      // transportUrl stripped of /manifest.json
    bool configurable      = false;
    bool supportsStream    = false;
    bool supportsMeta      = false;
    bool supportsCatalog   = false;
    bool supportsSubtitles = false;
    std::vector<std::string> types;
    std::vector<std::string> idPrefixes;
    std::vector<AddonCatalogRef> catalogs;
};

struct CatalogRow {
    std::string id;
    std::string title;
    std::string type;
    std::vector<MetaItem> items;
    std::string addonBaseUrl; // non-empty when paginated via skip=N
    std::string catalogId;
};

struct AuthSession {
    std::string authKey;
    std::string email;
    std::string userId;

    bool isLoggedIn() const { return !authKey.empty(); }
};

struct QrLinkCode {
    std::string code;
    std::string link;
    std::string qrcodeUrl;
    std::string error;
};

} // namespace stremio
