#pragma once

#include "stremio/models.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace stremio {

class StremioClient {
public:
    static StremioClient& instance();

    // Persistence (loads/saves authKey + cached session in app writable dir)
    void initStorage(const std::string& storageDir);
    bool loadSession();
    bool saveSession();
    void logout();

    AuthSession session() const;
    bool isLoggedIn() const;

    // QR Code Link Authentication (https://link.stremio.com) + Email/Password fallback
    QrLinkCode createQrLink();
    bool pollQrLink(const std::string& code, std::string* outError = nullptr);
    bool loginWithPassword(const std::string& email, const std::string& password, std::string* outError = nullptr);

    // Sync user's cloud addons & library (requires logged-in authKey)
    bool syncCloudAccount(std::string* outError = nullptr);

    // Addon management via cloud addonCollectionSet
    bool installAddon(const std::string& manifestUrl, std::string* outError = nullptr);
    bool uninstallAddon(const std::string& transportUrl, std::string* outError = nullptr);
    bool reorderAddon(const std::string& transportUrl, int delta, std::string* outError = nullptr);

    std::vector<AddonManifest> addons() const;
    bool hasCustomMetaAddon() const;
    std::pair<std::string, std::string> resolveDiscoverCatalog(const std::string& type,
                                                               const std::string& kind) const;
    std::vector<MetaItem> continueWatching() const;
    std::vector<MetaItem> libraryItems() const;
    bool isInLibrary(const std::string& id) const;
    bool toggleLibrary(const MetaItem& item, std::string* outError = nullptr);

    // Cloud Continue Watching & Watched State Actions
    bool dismissContinueWatching(const MetaItem& item);
    bool clearWatchProgress(const MetaItem& item);
    bool markItemWatched(const MetaItem& item, bool watched);
    bool markEpisodeWatched(const MetaItem& meta, const std::string& videoId, bool watched);
    std::string getWatchedBitfield(const std::string& itemId) const;
    bool isEpisodeWatched(const MetaItem& meta, const std::string& videoId) const;
    bool isItemWatched(const std::string& itemId) const;

    // Stremio Addon Protocol v3 (works even before login via default Cinemeta)
    std::vector<MetaItem> fetchCatalog(const std::string& addonBaseUrl,
                                       const std::string& type,
                                       const std::string& catalogId,
                                       const std::string& extra = "");

    std::vector<CatalogRow> fetchHomeBoard();
    std::vector<CatalogRow> fetchTypeBoard(const std::string& type);
    std::vector<CatalogRow> searchAll(const std::string& query);
    MetaItem fetchMeta(const std::string& type, const std::string& id, const MetaItem* fallback = nullptr);
    std::vector<StreamItem> fetchStreams(const std::string& type, const std::string& videoId);

    // Progressive stream loader: fires callback on worker thread as EACH addon completes!
    using StreamProgressCb = std::function<void(int completed, int total,
                                                const std::string& addonName,
                                                const std::vector<StreamItem>& newChunk)>;
    void fetchStreamsProgressive(const std::string& type,
                                 const std::string& videoId,
                                 std::shared_ptr<std::atomic<bool>> alive,
                                 StreamProgressCb onProgress);

    std::vector<SubtitleItem> fetchSubtitles(const std::string& type,
                                             const std::string& videoId,
                                             int64_t videoSize = 0,
                                             const std::string& filename = "",
                                             const std::string& videoHash = "");
    bool updateWatchProgress(const MetaItem& item,
                             const std::string& videoId,
                             int64_t timeOffsetMs,
                             int64_t durationMs);

    // Skip Intro / Outro segments via IntroDB
    std::vector<SkipSegment> fetchSkipSegments(const std::string& imdbId, int season, int episode);

    // Remote Stremio Streaming Server (PC/NAS on LAN -> unlocks P2P infoHash playback!)
    bool checkStreamingServer(const std::string& serverUrl, std::string* outVersion = nullptr);
    std::string resolveP2pStreamUrl(const std::string& serverUrl, const StreamItem& stream);

private:
    StremioClient();

    void ensureDefaultAddonsLocked();
    bool pushAddonCollectionLocked(const std::string& authKey, std::string* outError);
    static AddonManifest parseAddonEntry(const std::string& transportUrl, const void* manifestJsonPtr);
    static MetaItem parseMetaJson(const void* jsonPtr);

    mutable std::mutex mutex_;
    std::string storageDir_ = ".";
    AuthSession session_;
    std::vector<AddonManifest> addons_;
    std::vector<std::string> rawAddonEntriesJson_; // Lossless JSON entries for addonCollectionSet
    std::vector<MetaItem> continueWatching_;
    std::vector<MetaItem> library_;
    std::unordered_map<std::string, std::string> watchedBitfields_;
    std::unordered_map<std::string, bool> watchedFlags_;
};

} // namespace stremio
