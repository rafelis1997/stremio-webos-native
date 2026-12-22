#pragma once

#include "player/starfish_player.hpp"
#include "player/subtitle_parser.hpp"
#include "stremio/models.hpp"

#include <atomic>
#include <borealis.hpp>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace stremio {

// Exact 1:1 Stremio Theater (player.css) Native 4K HDR / Dolby Vision Video Player Activity
// v0.9.0: Auto-Play Next + BingeGroup + Skip Intro/Outro + Subtitle Live Sync + Full Styling +
//         Hardware Video Scaling (Fit/Crop/Stretch/Original) + Playback Speed + Clock/EndsAt +
//         Stats HUD + In-Player Episodes Switcher + LG Hardware Media Keys!
struct ActivePlayerState {
    bool active = false;
    std::string id;
    std::string type;
    std::string videoId;
    std::string title;
    PlayerSnapshot snap;
    std::string activeSubtitle;
    int64_t subtitleDelayMs        = 0;
    size_t availableSubtitlesCount = 0;
    bool hasSkipSegment            = false;
    std::string skipSegmentType;
    bool hasNextEpisode            = false;
    std::string nextEpisodeId;
};

class PlayerActivity : public brls::Activity {
public:
    PlayerActivity(const MetaItem& meta, std::string videoId, const StreamItem& stream);
    ~PlayerActivity() override;

    brls::View* createContentView() override;
    void willAppear(bool resetState) override;
    void willDisappear(bool resetState) override;

    // Thread-safe live state & remote control hooks for ControlApi (127.0.0.1:19870)
    static ActivePlayerState getActiveState();
    static bool executeRemoteCommand(const std::string& action,
                                     const std::string& strArg,
                                     int64_t numArg,
                                     double dblArg,
                                     std::string* outMessage = nullptr);

private:
    class PlayerCanvas;
    class SeekSliderView;
    class IconControlBtn;
    class DrawerOptionRow;
    class FloatingPillBtn;

    void wakeOsd();
    void hideOsd();
    void closeDrawer();
    void queueScrubDelta(int64_t deltaMs);
    void commitPendingScrub();
    void openSubtitlePicker(const std::string& filterLang = "");
    void openSubtitleLiveSync();
    void openAudioPicker();
    void openPlayerSettingsDrawer();
    void openEpisodesDrawer();
    void fetchSubtitlesAsync();
    void fetchSkipSegmentsAsync();
    void prefetchNextEpisodeAsync();
    void launchNextEpisode();
    void loadSubtitleIndexAsync(int index, bool disableEmbedded = true);
    void syncProgressAsync(bool force);
    const VideoEpisode* findNextEpisode() const;

    MetaItem meta_;
    std::string videoId_;
    StreamItem stream_;

    StarfishPlayer player_;
    PlayerCanvas* canvas_         = nullptr;
    brls::Box* drawerHost_        = nullptr;
    brls::Box* osdContainer_      = nullptr;
    SeekSliderView* seekSlider_   = nullptr;
    IconControlBtn* playBtn_      = nullptr;
    IconControlBtn* subBtn_       = nullptr;
    IconControlBtn* audioBtn_     = nullptr;
    IconControlBtn* episodesBtn_  = nullptr;
    IconControlBtn* settingsBtn_  = nullptr;
    brls::Box* skipOverlay_       = nullptr;
    FloatingPillBtn* skipBtn_     = nullptr;
    brls::Box* upNextOverlay_     = nullptr;
    FloatingPillBtn* upNextWatch_ = nullptr;

    bool drawerOpen_        = false;
    bool subDrawerOpen_     = false;
    bool subsFetching_      = false;
    bool scrubbing_         = false;
    bool autoPickedSub_     = false;
    bool showStatsHud_      = false;
    bool skipDismissed_     = false;
    bool upNextDismissed_   = false;
    bool upNextVisible_     = false;
    bool upNextLaunching_   = false;
    bool nextPrefetchDone_  = false;
    int64_t scrubTargetMs_  = 0;
    std::chrono::steady_clock::time_point lastScrubTime_ = std::chrono::steady_clock::now();

    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    bool closed_          = false;
    bool osdVisible_      = true;
    std::chrono::steady_clock::time_point lastInputTime_ = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point lastSyncTime_  = std::chrono::steady_clock::now();

    mutable std::mutex subMutex_;
    std::vector<SubtitleItem> availableSubs_;
    int activeSubIdx_           = -1;
    std::string activeSubLabel_ = "Off";
    std::string computedVideoHash_;
    SubtitleTrack activeSubTrack_;
    int64_t subOffsetMs_        = 0;
    float subFontSize_          = 30.0f;

    // Skip Intro / Outro segments (IntroDB)
    mutable std::mutex skipMutex_;
    std::vector<SkipSegment> skipSegments_;
    SkipSegment activeSkipSeg_{};
    bool hasActiveSkip_ = false;

    // Prefetched Next Episode stream (matching bingeGroup!)
    mutable std::mutex nextMutex_;
    VideoEpisode nextEpisode_{};
    bool hasNextEpisode_ = false;
    StreamItem nextStream_{};
    bool hasNextStream_ = false;

    brls::VoidEvent::Subscription loopSub_;
};

} // namespace stremio
