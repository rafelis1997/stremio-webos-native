#pragma once

#include "stremio/models.hpp"
#include "ui/theme.hpp"

#include <borealis.hpp>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace stremio {

class QrCodeView;

struct HomeStateSnapshot {
    std::string tab = "home";
    MetaItem hero;
    bool modalOpen  = false;
};

class HomeActivity : public brls::Activity {
public:
    HomeActivity();
    ~HomeActivity() override;

    brls::View* createContentView() override;
    void willAppear(bool resetState) override;
    void onResume() override;

    // Called by PlayerActivity on exit so Continue Watching refreshes immediately!
    static void requestBoardRefresh();
    // Called by DetailActivity / StreamsActivity or ControlApi deeplinks!
    static void openSearchForQuery(const std::string& query);
    static void navigateToTab(const std::string& tabName);
    static void openMetaDirect(const MetaItem& item, bool forceStreams,
                               const std::string& videoId = "",
                               const std::string& heading = "",
                               const std::string& desc = "");
    static void playStreamDirect(const MetaItem& item, const std::string& videoId, const StreamItem& stream);
    static void navigateBack();
    static HomeStateSnapshot getStateSnapshot();

private:
    enum class Tab { SEARCH, HOME, MOVIES, SERIES, DISCOVER, LIBRARY, ADDONS, SETTINGS };

    class HeroCanvas;
    class RailButton;
    class SidebarOverlay;
    class SplashIntroOverlay;

    void handleResumeUpdates();
    void switchTab(Tab tab);
    void setSidebarExpanded(bool expanded);
    void clearContentHostSafely();
    void loadBoardAsync(bool syncAccountFirst);
    void renderBoardRows(const std::vector<CatalogRow>& rows, bool enableSpotlight = true);
    void loadTypeBoardAsync(const std::string& type);
    void renderTypeBoardView(const std::string& type);
    void renderDiscoverView();
    void loadDiscoverAsync();
    void renderSearchView();
    void runSearchAsync(const std::string& query);
    void renderLibraryView();
    void renderAddonsView();
    void openAddonDetailModal(const AddonManifest& addon);
    void openItemContextModal(const MetaItem& item, bool isContinueWatching);
    void openTextPromptModal(const std::string& title, const std::string& initial,
                             const std::string& hint, std::function<void(const std::string&)> onSubmit);
    void closeOverlayModal();
    void renderSettingsView(int sectionIdx = -1, int focusOptionIdx = -1);
    void refreshRailLabels();
    void startQrLoginFlow();
    void updateHeroItem(const MetaItem& item);
    void prefetchHeroItems(const std::vector<MetaItem>& items, size_t maxCount, bool warmArt);
    void openDetail(const MetaItem& item);

    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    std::atomic<bool> qrPolling_{false};

    Tab activeTab_          = Tab::HOME;
    bool railExpanded_      = false;
    bool suppressRailFocus_ = false;

    HeroCanvas* canvas_            = nullptr;
    SidebarOverlay* railBox_       = nullptr;
    brls::Box* contentHost_        = nullptr;
    brls::Box* modalOverlay_       = nullptr;
    SplashIntroOverlay* splashBox_ = nullptr;
    bool modalOpen_                = false;
    std::vector<RailButton*> railBtns_;

    // Cached Home / Movies / Series Board rows
    std::vector<CatalogRow> boardRows_;
    std::vector<CatalogRow> moviesRows_;
    std::vector<CatalogRow> seriesRows_;
    bool boardLoading_  = false;
    bool moviesLoading_ = false;
    bool seriesLoading_ = false;
    uint64_t boardGen_  = 0;

    // Rotating Home Spotlight (Holofote) state
    std::vector<MetaItem> spotlightItems_;
    size_t spotlightIdx_ = 0;
    bool spotlightActive_ = false;
    std::chrono::steady_clock::time_point lastSpotlightTick_ = std::chrono::steady_clock::now();
    brls::View* spotlightDotsView_ = nullptr;
    brls::Label* spotlightTitleLbl_ = nullptr;

    // Dynamic Discover filter state
    int discAddonIdx_        = 0;
    std::string discType_    = "movie";
    std::string discCatalog_ = "";
    std::string discGenre_   = "All";
    brls::Box* discoverGridHost_ = nullptr;

    // Library sort & filter state
    std::string libTypeFilter_ = "all"; // "all", "movie", "series"
    int libSortMode_           = 0;     // 0=LastWatched, 1=NameAZ, 2=NameZA, 3=Watched, 4=NotWatched

    // Addons filter state
    std::string addonFilter_   = "all"; // "all", "catalog", "stream", "subtitles"

    // Settings email login toggle
    bool showEmailLogin_       = false;
    std::string loginEmail_;
    std::string loginPass_;

    // Hero overlay labels + async Cinemeta enrichment cache for Continue Watching / Library items
    brls::Label* heroTitle_ = nullptr;
    brls::Label* heroDesc_  = nullptr;
    brls::Label* perfLbl_   = nullptr;
    std::string activeHeroId_;
    std::unordered_map<std::string, MetaItem> heroMetaCache_;
    std::unordered_set<std::string> heroMetaInFlight_;

    // Debounced next-title predictive prefetch (fires 150ms after focus settles -> 0ms scroll hitch!)
    bool hasPendingPrefetch_ = false;
    MetaItem pendingPrefetchItem_;
    std::vector<std::string> pendingPrefetchPosters_;
    std::chrono::steady_clock::time_point pendingPrefetchAt_ = std::chrono::steady_clock::now();

    // Search state
    std::string searchQuery_;
    brls::Label* searchInputLbl_ = nullptr;
    brls::Box* searchResultsBox_ = nullptr;

    // Settings / Account QR state
    int settingsSection_      = 0; // 0=Account, 1=Interface, 2=Playback, 3=About
    QrCodeView* qrView_       = nullptr;
    brls::Label* qrCodeLbl_   = nullptr;
    brls::Label* qrStatusLbl_ = nullptr;

    // FPS telemetry
    int fpsFrames_ = 0;
    double drawMsAccum_ = 0.0;
    std::chrono::steady_clock::time_point lastFpsTick_ = std::chrono::steady_clock::now();
};

} // namespace stremio
