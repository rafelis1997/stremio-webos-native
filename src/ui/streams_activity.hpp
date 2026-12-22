#pragma once

#include "stremio/models.hpp"
#include "ui/theater_widgets.hpp"

#include <atomic>
#include <borealis.hpp>
#include <memory>
#include <string>
#include <vector>

namespace stremio {

// Exact 1:1 Stremio Theater (streams.css + app.css .meta-details-vrWVu) Streams Selection Activity
// Movies open directly here; Series open here after picking an episode in DetailActivity!
class StreamsActivity : public brls::Activity {
public:
    StreamsActivity(const MetaItem& meta,
                    std::string videoId,
                    std::string subHeading = "",
                    std::string subDescription = "");
    ~StreamsActivity() override;

    brls::View* createContentView() override;

private:
    class MetaHeaderBanner;
    class StreamDetailsPanel;

    void loadStreamsAsync();
    void enrichCreditsIfNeeded();
    void rebuildCreditsBar();
    void rebuildAddonTabs();
    void renderFilteredStreams(bool preserveFocus = false);
    void updateFocusedStreamPanel(const StreamItem& stream);
    void onStreamSelected(const StreamItem& stream);
    void openShareQrModal(const StreamItem& stream);

    MetaItem meta_;
    std::string videoId_;
    std::string subHeading_;
    std::string subDescription_;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);

    TheaterBackdropBox* root_         = nullptr;
    MetaHeaderBanner* headerBanner_   = nullptr;
    brls::Box* creditsScroll_         = nullptr;
    brls::Box* creditsRow_            = nullptr;
    brls::Label* progressLbl_         = nullptr;
    brls::Box* addonFilterBar_        = nullptr;
    brls::Box* streamsRow_            = nullptr;
    StreamDetailsPanel* detailsPanel_ = nullptr;
    TheaterButton* libBtn_            = nullptr;
    brls::Box* qrOverlay_             = nullptr;
    bool qrOverlayOpen_               = false;
    bool creditsLoading_              = false;
    bool streamsLoading_              = true;
    StreamItem focusedStream_{};

    std::string activeAddonFilter_   = "All";
    std::string activeQualityFilter_ = "All"; // "All", "4K", "1080p", "HDR"
    std::vector<StreamItem> loadedStreams_;
    std::vector<std::pair<std::string, TheaterSegmentTab*>> addonTabs_;
    std::vector<std::pair<std::string, TheaterSegmentTab*>> qualityTabs_;
};

} // namespace stremio
