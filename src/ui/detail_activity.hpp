#pragma once

#include "stremio/models.hpp"
#include "ui/theater_widgets.hpp"

#include <atomic>
#include <borealis.hpp>
#include <memory>
#include <string>
#include <vector>

namespace stremio {

// Exact 1:1 Stremio Theater (videos.css + app.css .meta-details-vrWVu) Series Episodes Activity:
// - Full-bleed darkened backdrop (#161523 at 86% wash)
// - Top: Large crisp Logo PNG + Live Focused Episode Title ("S2 E7 - Title") + 3-line Overview
// - Middle: Clean transparent Season Segments + Lush 312x176 (16:9) Episode Cards (no text overlap!)
// - Bottom: Stremio Theater action pills (Add to Library)
// - Clicking an Episode pushes StreamsActivity (exact 2-step official Stremio TV flow!)
class DetailActivity : public brls::Activity {
public:
    explicit DetailActivity(const MetaItem& initialItem);
    ~DetailActivity() override;

    brls::View* createContentView() override;

private:
    class SeriesHeaderBanner;

    void loadFullMetaAsync();
    void populateSeasonEpisodes(int season, const std::string& focusVideoId = "");
    void onEpisodeFocused(const VideoEpisode& ep);
    void onEpisodeSelected(const VideoEpisode& ep);

    MetaItem meta_;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);

    TheaterBackdropBox* root_        = nullptr;
    SeriesHeaderBanner* headerBanner_ = nullptr;
    brls::Box* seasonBar_            = nullptr;
    brls::Box* episodesRow_          = nullptr;
    brls::Box* actionsRow_           = nullptr;
    brls::Box* creditsScroll_        = nullptr;
    brls::Box* creditsRow_           = nullptr;
    TheaterButton* libBtn_           = nullptr;
    VideoEpisode focusedEp_{};
    bool hasFocusedEp_               = false;
    bool metaLoading_                = true;

    int selectedSeason_ = 1;
    std::vector<std::pair<int, TheaterSegmentTab*>> seasonTabs_;
    void rebuildActionButtons();
    void rebuildCreditsBar();
};

} // namespace stremio
