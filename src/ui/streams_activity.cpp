#include "ui/streams_activity.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"
#include "core/image_cache.hpp"
#include "core/settings.hpp"
#include "stremio/client.hpp"
#include "ui/home_activity.hpp"
#include "ui/player_activity.hpp"
#include "ui/qr_view.hpp"
#include "ui/theme.hpp"

#include <algorithm>
#include <cstdio>
#include <thread>

namespace stremio {

// Exact stremio-theater .details-QvG6q header (Logo PNG + Episode/Meta title + 2-line description)
class StreamsActivity::MetaHeaderBanner : public brls::View {
public:
    MetaHeaderBanner(const MetaItem& meta, std::string heading, std::string desc)
        : meta_(meta), heading_(std::move(heading)), desc_(std::move(desc)) {
        setGrow(1.0f);
        setShrink(1.0f);
        setHeight(184);
    }

    void setMeta(const MetaItem& m) { meta_ = m; }
    void setLoading(bool l) { loading_ = l; }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)height;
        (void)style;
        (void)ctx;
        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);

        // 1. Crisp HD Logo PNG (.logo-COnRq):
        //    Never prematurely fetch Metahub while addon fetchMeta() is loading, and NEVER flash plain text while PNG downloads!
        std::string wantLogo = (loading_ && meta_.logo.empty()) ? std::string() : meta_.bestLogo();
        int logoTex = 0;
        if (!wantLogo.empty()) {
            logoTex = ImageCache::instance().getOrRequest(wantLogo, 960, 400);
            if (logoTex > 0) stableLogoUrl_ = wantLogo;
        }
        if (logoTex <= 0 && !stableLogoUrl_.empty()) {
            logoTex = ImageCache::instance().getOrRequest(stableLogoUrl_, 960, 400);
        }
        if (logoTex > 0) {
            int lw = 0, lh = 0;
            nvgImageSize(vg, logoTex, &lw, &lh);
            float sc = std::min(std::min(width * 0.45f, 420.0f) / std::max(1, lw),
                                92.0f / std::max(1, lh));
            float dw = lw * sc;
            float dh = lh * sc;
            float ly = y + (92.0f - dh) * 0.5f;
            NVGpaint lp = nvgImagePattern(vg, x, ly, dw, dh, 0.0f, logoTex, 1.0f);
            nvgBeginPath(vg);
            nvgRect(vg, x, ly, dw, dh);
            nvgFillPaint(vg, lp);
            nvgFill(vg);
        } else if (loading_ || (!wantLogo.empty() && !ImageCache::instance().isFailed(wantLogo))) {
            drawSkeletonShimmerRect(vg, x, y + 16.0f, 300.0f, 60.0f, 8.0f, 0.00f);
        } else {
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 38.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, colors::kWhite90);
            nvgText(vg, x, y + 48.0f, meta_.name.c_str(), nullptr);
        }

        // 2. Subtitle / Episode heading (.title-_ecys)
        float rowY = y + 108.0f;
        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        if (!heading_.empty()) {
            nvgFontSize(vg, 21.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, colors::kWhite90);
            nvgText(vg, x, rowY, heading_.c_str(), nullptr);
        } else {
            const bool hasMeta = (!meta_.imdbRating.empty() || !meta_.releaseInfo.empty() ||
                                  !meta_.runtime.empty() || !meta_.genres.empty());
            if (!hasMeta && loading_) {
                drawSkeletonShimmerRect(vg, x, rowY + 2.0f, 76.0f, 19.0f, 4.0f, 0.00f);
                drawSkeletonShimmerRect(vg, x + 90.0f, rowY + 2.0f, 56.0f, 19.0f, 4.0f, 0.08f);
                drawSkeletonShimmerRect(vg, x + 160.0f, rowY + 2.0f, 190.0f, 19.0f, 4.0f, 0.16f);
            } else {
                float curX = x;
                curX += drawImdbBadge(vg, curX, rowY + 2.0f, meta_.imdbRating);
                nvgFontSize(vg, 16.0f);
                nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, colors::kWhite90);
                std::string info;
                if (!meta_.releaseInfo.empty()) info += meta_.releaseInfo;
                if (!meta_.runtime.empty()) {
                    if (!info.empty()) info += "   •   ";
                    info += meta_.runtime;
                }
                for (size_t i = 0; i < meta_.genres.size() && i < 3; ++i) {
                    if (!info.empty()) info += (i == 0 ? "   •   " : ", ");
                    info += tr(meta_.genres[i], meta_.genres[i]);
                }
                if (!info.empty()) {
                    nvgText(vg, curX, rowY + 11.5f, info.c_str(), nullptr);
                }
            }
        }

        // 3. Clean 2-line description (.description-wVGVU) or smooth shimmer lines while loading!
        std::string d = !desc_.empty() ? desc_ : meta_.description;
        if (d.empty() && loading_) {
            drawSkeletonShimmerRect(vg, x, y + 142.0f, std::min(width - 40.0f, 580.0f), 14.0f, 5.0f, 0.10f);
            drawSkeletonShimmerRect(vg, x, y + 164.0f, std::min(width - 40.0f, 410.0f), 14.0f, 5.0f, 0.18f);
        } else if (!d.empty()) {
            if (d.size() > 210) d = d.substr(0, 207) + "...";
            nvgFontSize(vg, 15.5f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, colors::kTextSecondary);
            nvgTextLineHeight(vg, 1.35f);
            nvgTextBox(vg, x, y + 140.0f, std::min(width - 40.0f, 820.0f), d.c_str(), nullptr);
        }

        nvgRestore(vg);
    }

private:
    MetaItem meta_;
    std::string stableLogoUrl_;
    std::string heading_;
    std::string desc_;
    bool loading_ = false;
};

// Exact .stream-description-content-KPM05 translucent glass details box + REAL colorful vector country flags!
class StreamsActivity::StreamDetailsPanel : public brls::View {
public:
    StreamDetailsPanel() {
        setWidthPercentage(100);
        setGrow(1.0f);
    }

    void setContent(std::string title, std::string desc, std::vector<std::string> flags) {
        loading_ = false;
        title_   = std::move(title);
        desc_    = std::move(desc);
        flags_   = std::move(flags);
    }

    void setLoading(bool l) { loading_ = l; }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style, brls::FrameContext*) override {
        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);

        // Exact hsla(0,0%,75%,0.1) glass background
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, width, height, 14.0f);
        nvgFillColor(vg, colors::kBgGlass);
        nvgFill(vg);

        float px = x + 30.0f;
        float py = y + 24.0f;
        float tw = width - 60.0f;

        if (loading_) {
            drawSkeletonShimmerRect(vg, px, py, std::min(tw, 340.0f), 22.0f, 6.0f, 0.00f);
            drawSkeletonShimmerRect(vg, px, py + 40.0f, std::min(tw, 620.0f), 15.0f, 5.0f, 0.08f);
            drawSkeletonShimmerRect(vg, px, py + 64.0f, std::min(tw, 460.0f), 15.0f, 5.0f, 0.16f);
            for (int i = 0; i < 4; ++i) {
                drawSkeletonShimmerRect(vg, px + static_cast<float>(i) * 36.0f, py + 98.0f, 27.0f, 18.0f, 3.0f, 0.22f + i * 0.05f);
            }
            nvgRestore(vg);
            return;
        }

        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, 20.0f);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgFillColor(vg, colors::kWhite);
        nvgText(vg, px, py, title_.c_str(), nullptr);

        float curY = py + 34.0f;
        if (!desc_.empty()) {
            nvgFontSize(vg, 15.5f);
            nvgFillColor(vg, colors::kTextSecondary);
            nvgTextLineHeight(vg, 1.42f);
            float bounds[4] = {0};
            nvgTextBoxBounds(vg, px, curY, tw, desc_.c_str(), nullptr, bounds);
            nvgTextBox(vg, px, curY, tw, desc_.c_str(), nullptr);
            curY = bounds[3] + 16.0f;
        }

        // Render REAL crisp colorful vector country flags inline!
        if (!flags_.empty() && curY + 20.0f < y + height - 10.0f) {
            float fx = px;
            float fy = curY;
            const float fw  = 27.0f;
            const float fh  = 18.0f;
            const float gap = 9.0f;
            for (const auto& cc : flags_) {
                if (fx + fw > x + width - 30.0f) {
                    fx = px;
                    fy += fh + 8.0f;
                    if (fy + fh > y + height - 10.0f) break;
                }
                drawVectorFlag(vg, cc, fx, fy, fw, fh);
                fx += fw + gap;
            }
        }

        nvgRestore(vg);
    }

private:
    bool loading_ = true;
    std::string title_ = "Loading streams...";
    std::string desc_  = "Querying your synced Stremio addons...";
    std::vector<std::string> flags_;
};

namespace {

// Exact stremio-theater .stream-item-e8LAl (streams.css line 1):
// 336x90 translucent glass card -> 0.25 alpha on focus, circular Play button turns #22B365 GREEN on focus!
// Uses nvgIntersectScissor so text NEVER bleeds outside HScrollingFrame!
class StreamItemCard : public brls::Box {
public:
    StreamItemCard(const StreamItem& stream,
                   std::function<void(const StreamItem&)> onFocus,
                   std::function<void(const StreamItem&)> onSelect)
        : brls::Box(brls::Axis::ROW),
          stream_(stream),
          onFocus_(std::move(onFocus)),
          onSelect_(std::move(onSelect)) {
        setFocusable(true);
        setHideHighlight(true);
        setWidth(336);
        setHeight(90);
        setMargins(8, 22, 8, 0);

        flatName_ = sanitizeStreamText(stream_.name);
        std::replace(flatName_.begin(), flatName_.end(), '\n', ' ');

        std::string rawDesc = !stream_.title.empty() ? stream_.title : stream_.filename;
        flatDesc_ = sanitizeStreamText(rawDesc);
        std::replace(flatDesc_.begin(), flatDesc_.end(), '\n', ' ');

        registerClickAction([this](brls::View*) {
            if (onSelect_) onSelect_(stream_);
            return true;
        });
    }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        focused_ = true;
        if (onFocus_) onFocus_(stream_);
    }

    void onFocusLost() override {
        brls::Box::onFocusLost();
        focused_ = false;
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)style;
        (void)ctx;
        if (x + width < -40.0f || x > brls::Application::contentWidth + 40.0f) return;

        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);

        // .stream-item-e8LAl.adaptative .overlay-rUDsE: hsl(0,0%,80%) at 0.125 -> 0.25 on focus
        nvgBeginPath(vg);
        nvgRoundedRect(vg, x, y, width, height, 8.0f);
        nvgFillColor(vg, focused_ ? nvgRGBA(0xCC, 0xCC, 0xCC, 64) : nvgRGBA(0xCC, 0xCC, 0xCC, 30));
        nvgFill(vg);

        if (focused_) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, width, height, 8.0f);
            nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 210));
            nvgStrokeWidth(vg, 2.0f);
            nvgStroke(vg);
        }

        // .play-WSukY circular button: transparent -> Stremio GREEN hsl(147.7,68%,41.7%) on focus!
        float cx = x + 42.0f;
        float cy = y + height * 0.5f;
        nvgBeginPath(vg);
        nvgCircle(vg, cx, cy, 24.0f);
        if (focused_) {
            nvgFillColor(vg, stream_.url.empty() ? colors::kBgSurfaceHi : colors::kGreen);
            nvgFill(vg);
        } else {
            nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 45));
            nvgStrokeWidth(vg, 1.5f);
            nvgStroke(vg);
        }

        // Crisp Play triangle
        nvgBeginPath(vg);
        nvgMoveTo(vg, cx - 5.5f, cy - 9.5f);
        nvgLineTo(vg, cx + 11.0f, cy);
        nvgLineTo(vg, cx - 5.5f, cy + 9.5f);
        nvgClosePath(vg);
        nvgFillColor(vg, colors::kWhite90);
        nvgFill(vg);

        // Text strictly intersected with HScrollingFrame scissor (zero overflow leak!)
        float tx = x + 80.0f;
        float tw = width - 94.0f;
        nvgIntersectScissor(vg, tx, y + 10.0f, tw, height - 20.0f);
        nvgFontFaceId(vg, brls::Application::getDefaultFont());

        nvgFontSize(vg, 15.5f);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgFillColor(vg, colors::kWhite);
        nvgText(vg, tx, y + 20.0f, flatName_.c_str(), nullptr);

        nvgFontSize(vg, 13.5f);
        nvgFillColor(vg, colors::kTextSecondary);
        nvgText(vg, tx, y + 48.0f, flatDesc_.c_str(), nullptr);

        nvgRestore(vg);
    }

private:
    StreamItem stream_;
    std::string flatName_;
    std::string flatDesc_;
    std::function<void(const StreamItem&)> onFocus_;
    std::function<void(const StreamItem&)> onSelect_;
    bool focused_ = false;
};

} // namespace

StreamsActivity::StreamsActivity(const MetaItem& meta,
                                 std::string videoId,
                                 std::string subHeading,
                                 std::string subDescription)
    : meta_(meta),
      videoId_(std::move(videoId)),
      subHeading_(std::move(subHeading)),
      subDescription_(std::move(subDescription)) {}

StreamsActivity::~StreamsActivity() {
    alive_->store(false);
}

brls::View* StreamsActivity::createContentView() {
    creditsLoading_ = (!meta_.id.empty() &&
                       ((meta_.cast.empty() && meta_.director.empty()) ||
                        meta_.description.empty() || meta_.imdbRating.empty() || meta_.releaseInfo.empty() ||
                        (!meta_.fromCustomAddon && StremioClient::instance().hasCustomMetaAddon())));
    root_ = new TheaterBackdropBox((creditsLoading_ && meta_.background.empty()) ? std::string() : meta_.bestBackdrop());
    root_->setPadding(24, 56, 24, 56);

    // ── Top Meta Details Header (.details-QvG6q) ─────────────────────────
    auto* topRow = new brls::Box(brls::Axis::ROW);
    topRow->setWidthPercentage(100);
    topRow->setAlignItems(brls::AlignItems::FLEX_START);

    headerBanner_ = new MetaHeaderBanner(meta_, subHeading_, subDescription_);
    headerBanner_->setGrow(1.0f);
    topRow->addView(headerBanner_);

    bool inLib = StremioClient::instance().isInLibrary(meta_.id);
    libBtn_ = new TheaterButton(
        inLib ? tr("REMOVE_FROM_LIB", "In Library") : tr("ADD_TO_LIB", "+ Library"), 200.0f, 42.0f, TheaterButton::Variant::GLASS,
        [this]() {
            auto alive    = alive_;
            MetaItem copy = meta_;
            std::thread([this, alive, copy]() {
                std::string err;
                bool ok = StremioClient::instance().toggleLibrary(copy, &err);
                brls::sync([this, alive, ok, err]() {
                    if (!alive->load()) return;
                    if (ok) {
                        bool nowIn = StremioClient::instance().isInLibrary(meta_.id);
                        if (libBtn_) {
                            libBtn_->setLabel(nowIn ? tr("REMOVE_FROM_LIB", "In Library") : tr("ADD_TO_LIB", "+ Library"));
                            libBtn_->setActiveDot(nowIn);
                        }
                        brls::Application::notify(nowIn ? tr("ADD_TO_LIB", "Added to Library") : tr("REMOVE_FROM_LIB", "Removed from Library"));
                    } else {
                        brls::Application::notify(err.empty() ? tr("LOG_IN", "Sign in via Settings QR first") : err);
                    }
                });
            }).detach();
        },
        inLib);
    libBtn_->setMargins(8, 0, 0, 16);
    topRow->addView(libBtn_);
    root_->addView(topRow);

    // ── Clickable Director & Cast Credits Row (ALWAYS fixed 40px height -> ZERO layout shift!) ──
    if (headerBanner_) headerBanner_->setLoading(creditsLoading_);
    creditsScroll_  = new brls::Box(brls::Axis::ROW);
    creditsScroll_->setWidthPercentage(100);
    creditsScroll_->setHeight(40);
    creditsScroll_->setMargins(2, 0, 4, 0);
    creditsScroll_->setAlignItems(brls::AlignItems::CENTER);

    auto* credHScroll = new brls::HScrollingFrame();
    credHScroll->setGrow(1.0f);
    credHScroll->setHeight(40);
    credHScroll->setScrollingIndicatorVisible(false);
    creditsRow_ = new brls::Box(brls::Axis::ROW);
    creditsRow_->setHeight(40);
    creditsRow_->setAlignItems(brls::AlignItems::CENTER);
    credHScroll->setContentView(creditsRow_);
    creditsScroll_->addView(credHScroll);
    root_->addView(creditsScroll_);
    rebuildCreditsBar();

    // ── Exact .addons-segments-ahYMT (Scrollable Addon + Quality Filter Tabs + Progressive Counter!) ──
    auto* filterHeader = new brls::Box(brls::Axis::ROW);
    filterHeader->setWidthPercentage(100);
    filterHeader->setHeight(44);
    filterHeader->setMargins(8, 0, 10, 0);
    filterHeader->setAlignItems(brls::AlignItems::CENTER);

    auto* filterScroll = new brls::HScrollingFrame();
    filterScroll->setGrow(1.0f);
    filterScroll->setHeight(44);
    filterScroll->setScrollingIndicatorVisible(false);
    addonFilterBar_ = new brls::Box(brls::Axis::ROW);
    addonFilterBar_->setHeight(44);
    addonFilterBar_->setAlignItems(brls::AlignItems::CENTER);
    // Skeleton filter pills while addons respond -> ZERO empty-bar jump!
    for (int i = 0; i < 4; ++i) {
        auto* fp = new SkeletonRectView(82.0f, 28.0f, 6.0f, static_cast<float>(i) * 0.08f);
        fp->setMargins(0, 12, 0, 0);
        addonFilterBar_->addView(fp);
    }
    filterScroll->setContentView(addonFilterBar_);
    filterHeader->addView(filterScroll);

    progressLbl_ = new brls::Label();
    progressLbl_->setText(tr("LOADING", "Loading streams..."));
    progressLbl_->setFontSize(13.5f);
    progressLbl_->setTextColor(colors::kTextMuted);
    progressLbl_->setMargins(0, 0, 0, 16);
    filterHeader->addView(progressLbl_);
    root_->addView(filterHeader);

    // ── Exact .streams-list-kxRrq horizontal scroller + Magic Remote < > arrows! ──
    auto* streamsWrap = new brls::Box(brls::Axis::ROW);
    streamsWrap->setWidthPercentage(100);
    streamsWrap->setHeight(108);
    streamsWrap->setMargins(0, 0, 14, 0);

    auto* streamsHScroll = new brls::HScrollingFrame();
    streamsHScroll->setWidthPercentage(100);
    streamsHScroll->setHeight(108);
    streamsHScroll->setScrollingIndicatorVisible(false);
    streamsHScroll->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);

    streamsRow_ = new brls::Box(brls::Axis::ROW);
    streamsRow_->setPadding(4, 60, 4, 4);
    streamsRow_->setAlignItems(brls::AlignItems::CENTER);
    // Skeleton stream cards while addons fetch -> ZERO blank-bar jump!
    for (int i = 0; i < 4; ++i) {
        auto* sc = new SkeletonRectView(336.0f, 90.0f, 8.0f, static_cast<float>(i) * 0.09f);
        sc->setMargins(8, 22, 8, 0);
        streamsRow_->addView(sc);
    }
    streamsHScroll->setContentView(streamsRow_);
    streamsWrap->addView(streamsHScroll);
    streamsWrap->addView(new CarouselNavArrow(streamsHScroll, streamsRow_, false, 640.0f));
    streamsWrap->addView(new CarouselNavArrow(streamsHScroll, streamsRow_, true, 640.0f));
    root_->addView(streamsWrap);

    // ── Exact .stream-description-content-KPM05 glass details box + real vector flags ──
    detailsPanel_ = new StreamDetailsPanel();
    root_->addView(detailsPanel_);

    // ── Share Stream QR Modal Overlay (press Red/X on any stream!) ──
    qrOverlay_ = new brls::Box(brls::Axis::COLUMN);
    qrOverlay_->setPositionType(brls::PositionType::ABSOLUTE);
    qrOverlay_->setPositionTop(0);
    qrOverlay_->setPositionLeft(0);
    qrOverlay_->setWidthPercentage(100);
    qrOverlay_->setHeightPercentage(100);
    qrOverlay_->setJustifyContent(brls::JustifyContent::CENTER);
    qrOverlay_->setAlignItems(brls::AlignItems::CENTER);
    qrOverlay_->setBackgroundColor(nvgRGBA(10, 10, 18, 225));
    qrOverlay_->setVisibility(brls::Visibility::GONE);
    root_->addView(qrOverlay_);

    root_->registerAction("ShareQR", brls::BUTTON_X, [this](brls::View*) {
        if (!qrOverlayOpen_ && !focusedStream_.url.empty()) {
            openShareQrModal(focusedStream_);
            return true;
        }
        return false;
    });

    root_->registerAction("Back", brls::BUTTON_B, [this](brls::View*) {
        if (qrOverlayOpen_ && qrOverlay_) {
            qrOverlayOpen_ = false;
            if (libBtn_) brls::Application::giveFocus(libBtn_);
            qrOverlay_->clearViews();
            qrOverlay_->setVisibility(brls::Visibility::GONE);
            return true;
        }
        brls::Application::popActivity();
        return true;
    });

    loadStreamsAsync();
    enrichCreditsIfNeeded();
    return root_;
}

void StreamsActivity::enrichCreditsIfNeeded() {
    if (!creditsLoading_ || meta_.id.empty()) return;
    auto alive    = alive_;
    MetaItem copy = meta_;
    HttpClient::postTask([this, alive, copy]() {
        MetaItem full = StremioClient::instance().fetchMeta(copy.type, copy.id, &copy);
        brls::sync([this, alive, full]() {
            if (!alive->load()) return;
            creditsLoading_ = false;
            meta_ = full;
            if (root_) root_->setBackdropUrl(meta_.bestBackdrop());
            if (headerBanner_) {
                headerBanner_->setLoading(false);
                headerBanner_->setMeta(meta_);
            }
            rebuildCreditsBar();
        });
    });
}

void StreamsActivity::rebuildCreditsBar() {
    if (!creditsRow_ || !creditsScroll_) return;
    creditsRow_->clearViews();

    std::vector<std::pair<std::string, std::string>> chips;
    auto addPerson = [&chips](const std::string& name, const std::string& prefix) {
        if (name.empty()) return;
        for (const auto& c : chips) {
            if (c.second == name) return;
        }
        chips.push_back({prefix.empty() ? name : (prefix + name), name});
    };
    for (size_t i = 0; i < meta_.director.size() && i < 2; ++i) addPerson(meta_.director[i], "Dir. ");
    for (size_t i = 0; i < meta_.cast.size() && chips.size() < 9; ++i) addPerson(meta_.cast[i], "");

    if (chips.empty()) {
        if (creditsLoading_) {
            for (int i = 0; i < 5; ++i) {
                auto* sk = new SkeletonRectView(92.0f, 26.0f, 6.0f, static_cast<float>(i) * 0.08f);
                sk->setMargins(0, 10, 0, 0);
                creditsRow_->addView(sk);
            }
        }
        return;
    }

    auto* lbl = new brls::Label();
    lbl->setText(tr("CAST", "Cast") + ":");
    lbl->setFontSize(13.5f);
    lbl->setTextColor(colors::kTextMuted);
    lbl->setMargins(0, 12, 0, 0);
    creditsRow_->addView(lbl);

    for (const auto& c : chips) {
        std::string query = c.second;
        creditsRow_->addView(new TheaterSegmentTab(c.first, false, [query]() {
            HomeActivity::openSearchForQuery(query);
        }));
    }
}

void StreamsActivity::openShareQrModal(const StreamItem& stream) {
    if (!qrOverlay_ || stream.url.empty()) return;
    qrOverlay_->clearViews();
    qrOverlayOpen_ = true;

    auto* card = new brls::Box(brls::Axis::COLUMN);
    card->setWidth(440);
    card->setPadding(28, 32, 24, 32);
    card->setCornerRadius(14);
    card->setBackgroundColor(colors::kBgSurface);
    card->setAlignItems(brls::AlignItems::CENTER);

    auto* lbl = new brls::Label();
    lbl->setText("Scan to Open / Copy Stream URL");
    lbl->setFontSize(18);
    lbl->setTextColor(colors::kWhite);
    lbl->setMargins(0, 0, 16, 0);
    card->addView(lbl);

    auto* qr = new QrCodeView();
    qr->setData(stream.url);
    qr->setMargins(0, 0, 14, 0);
    card->addView(qr);

    auto* closeBtn = new TheaterButton(tr("BUTTON_CLOSE", "Close"), 180.0f, 42.0f, TheaterButton::Variant::GLASS, [this]() {
        qrOverlayOpen_ = false;
        if (libBtn_) brls::Application::giveFocus(libBtn_);
        if (qrOverlay_) {
            qrOverlay_->clearViews();
            qrOverlay_->setVisibility(brls::Visibility::GONE);
        }
    });
    card->addView(closeBtn);
    qrOverlay_->addView(card);
    qrOverlay_->setVisibility(brls::Visibility::VISIBLE);
    brls::Application::giveFocus(closeBtn);
}

void StreamsActivity::loadStreamsAsync() {
    auto alive      = alive_;
    std::string t   = meta_.type;
    std::string vid = videoId_.empty() ? meta_.id : videoId_;

    StremioClient::instance().fetchStreamsProgressive(
        t, vid, alive,
        [this, alive](int completed, int total, const std::string& addonName, const std::vector<StreamItem>& chunk) {
            brls::sync([this, alive, completed, total, addonName, chunk]() {
                if (!alive->load()) return;
                bool hadStreamsBefore = !loadedStreams_.empty();
                if (!chunk.empty()) {
                    loadedStreams_.insert(loadedStreams_.end(), chunk.begin(), chunk.end());
                    std::stable_partition(loadedStreams_.begin(), loadedStreams_.end(),
                                          [](const StreamItem& s) { return !s.url.empty(); });
                }
                if (total == 0 || completed >= total) {
                    streamsLoading_ = false;
                }
                if (progressLbl_) {
                    if (!streamsLoading_) {
                        progressLbl_->setText(std::to_string(loadedStreams_.size()) + " " + tr("STREAMS", "Streams"));
                    } else {
                        progressLbl_->setText(std::to_string(completed) + " / " + std::to_string(total) + " Addons...");
                    }
                }
                if (!chunk.empty() || !streamsLoading_) {
                    rebuildAddonTabs();
                    renderFilteredStreams(hadStreamsBefore);
                }
            });
        });
}

void StreamsActivity::rebuildAddonTabs() {
    if (!addonFilterBar_) return;
    addonFilterBar_->clearViews();
    addonTabs_.clear();
    qualityTabs_.clear();

    // Quality quick-filter pills (All / 4K / 1080p / HDR)
    const std::vector<std::string> quals = {"All", "4K", "1080p", "HDR"};
    for (const auto& q : quals) {
        std::string lbl = (q == "All") ? tr("TYPE_ALL", "All") : q;
        auto* tab = new TheaterSegmentTab(lbl, q == activeQualityFilter_, [this, q]() {
            activeQualityFilter_ = q;
            for (auto& kv : qualityTabs_) kv.second->setSelected(kv.first == q);
            renderFilteredStreams(false);
        });
        qualityTabs_.push_back({q, tab});
        addonFilterBar_->addView(tab);
    }

    auto* sep = new brls::Box();
    sep->setWidth(18);
    addonFilterBar_->addView(sep);

    // Addon source tabs
    std::vector<std::string> addonNames = {"All"};
    for (const auto& s : loadedStreams_) {
        if (!s.addonName.empty() &&
            std::find(addonNames.begin(), addonNames.end(), s.addonName) == addonNames.end()) {
            addonNames.push_back(s.addonName);
        }
    }
    for (const auto& name : addonNames) {
        std::string lbl = (name == "All") ? tr("ADDONS", "All Addons") : name;
        auto* tab = new TheaterSegmentTab(lbl, name == activeAddonFilter_, [this, name]() {
            activeAddonFilter_ = name;
            for (auto& kv : addonTabs_) kv.second->setSelected(kv.first == name);
            renderFilteredStreams(false);
        });
        addonTabs_.push_back({name, tab});
        addonFilterBar_->addView(tab);
    }
}

void StreamsActivity::updateFocusedStreamPanel(const StreamItem& stream) {
    focusedStream_ = stream;
    if (!detailsPanel_) return;
    std::string n = sanitizeStreamText(stream.name, true);
    std::replace(n.begin(), n.end(), '\n', ' ');
    if (stream.url.empty()) {
        bool hasServer = !AppSettings::instance().get().streamingServerUrl.empty();
        n += hasServer ? "   •   P2P via LAN Server" : "   •   P2P Torrent";
    }

    std::string raw = !stream.title.empty() ? stream.title : stream.filename;
    if (raw.empty()) raw = stream.url;
    auto flags = extractStreamFlags(stream.name + "\n" + raw);
    std::string cleanDesc = sanitizeStreamText(raw, !flags.empty());
    detailsPanel_->setContent(std::move(n), std::move(cleanDesc), std::move(flags));
}

void StreamsActivity::renderFilteredStreams(bool preserveFocus) {
    if (!streamsRow_) return;
    brls::View* prevFocus = brls::Application::getCurrentFocus();
    bool focusWasInStreams = (prevFocus && prevFocus->getParent() == streamsRow_);
    if (libBtn_ && focusWasInStreams) brls::Application::giveFocus(libBtn_);
    streamsRow_->clearViews();

    if (loadedStreams_.empty()) {
        if (detailsPanel_) {
            detailsPanel_->setContent(
                tr("NO_STREAMS_FROM_ADDONS", "No streams found"),
                StremioClient::instance().isLoggedIn()
                    ? "Your installed addons returned no streams for this title."
                    : "Sign in via Settings using the QR code to sync your Stremio addons.",
                {});
        }
        return;
    }

    auto matchesQuality = [&](const StreamItem& s) -> bool {
        if (activeQualityFilter_ == "All") return true;
        std::string hay = s.name + " " + s.title + " " + s.filename;
        for (char& c : hay) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (activeQualityFilter_ == "4K")    return (hay.find("4k") != std::string::npos || hay.find("2160") != std::string::npos);
        if (activeQualityFilter_ == "1080p") return (hay.find("1080") != std::string::npos);
        if (activeQualityFilter_ == "HDR")   return (hay.find("hdr") != std::string::npos || hay.find("dolby") != std::string::npos || hay.find("dv") != std::string::npos);
        return true;
    };

    brls::View* firstCard         = nullptr;
    const StreamItem* firstStream = nullptr;
    size_t shown = 0;
    for (const auto& s : loadedStreams_) {
        if (activeAddonFilter_ != "All" && s.addonName != activeAddonFilter_) continue;
        if (!matchesQuality(s)) continue;
        if (!firstStream) firstStream = &s;
        auto* card = new StreamItemCard(
            s,
            [this](const StreamItem& focused) { updateFocusedStreamPanel(focused); },
            [this](const StreamItem& chosen) { onStreamSelected(chosen); });
        if (!firstCard) firstCard = card;
        streamsRow_->addView(card);
        if (++shown >= 100) break;
    }
    // Show a trailing shimmer card while remaining addons are still streaming in!
    if (streamsLoading_) {
        auto* tailSk = new SkeletonRectView(336.0f, 90.0f, 8.0f, 0.12f);
        tailSk->setMargins(8, 22, 8, 0);
        streamsRow_->addView(tailSk);
    }

    if (firstStream && !preserveFocus) {
        updateFocusedStreamPanel(*firstStream);
    }
    if (firstCard && (!preserveFocus || focusWasInStreams)) {
        auto alive = alive_;
        brls::sync([alive, firstCard]() {
            if (!alive->load()) return;
            brls::Application::giveFocus(firstCard);
        });
    }
}

void StreamsActivity::onStreamSelected(const StreamItem& stream) {
    std::string vid = videoId_.empty() ? meta_.id : videoId_;
    if (stream.url.empty()) {
        std::string srvUrl = AppSettings::instance().get().streamingServerUrl;
        if (srvUrl.empty() || stream.infoHash.empty()) {
            brls::Application::notify("P2P torrent — configure LAN Streaming Server in Settings or pick HTTPS");
            return;
        }
        brls::Application::notify("Connecting to LAN Streaming Server...");
        auto alive      = alive_;
        MetaItem mCopy  = meta_;
        StreamItem sCopy = stream;
        std::thread([alive, mCopy, vid, sCopy, srvUrl]() mutable {
            sCopy.url = StremioClient::instance().resolveP2pStreamUrl(srvUrl, sCopy);
            brls::sync([alive, mCopy, vid, sCopy]() {
                if (!alive->load()) return;
                if (sCopy.url.empty()) {
                    brls::Application::notify("Failed to start stream on LAN Server");
                    return;
                }
                brls::Application::pushActivity(new PlayerActivity(mCopy, vid, sCopy));
            });
        }).detach();
        return;
    }
    brls::Application::pushActivity(new PlayerActivity(meta_, vid, stream));
}

} // namespace stremio
