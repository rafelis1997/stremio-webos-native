#include "ui/detail_activity.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"
#include "core/image_cache.hpp"
#include "core/settings.hpp"
#include "stremio/client.hpp"
#include "ui/home_activity.hpp"
#include "ui/streams_activity.hpp"
#include "ui/theme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <set>
#include <thread>

namespace stremio {

// Exact stremio-theater .details-QvG6q (Logo PNG + Live Episode Title & Number + 3-line Synopsis)
class DetailActivity::SeriesHeaderBanner : public brls::View {
public:
    explicit SeriesHeaderBanner(const MetaItem& meta) : meta_(meta) {
        setWidthPercentage(100);
        setHeight(216);
    }

    void setMeta(const MetaItem& m) { meta_ = m; }
    void setLoading(bool l) { loading_ = l; }

    void setFocusedEpisode(const VideoEpisode& ep, bool watched) {
        hasEp_    = true;
        epNumStr_ = "S" + std::to_string(ep.season) + " E" + std::to_string(ep.episode);
        epTitle_  = ep.title.empty() ? (tr("EPISODE", "Episode") + " " + std::to_string(ep.episode)) : ep.title;
        epDate_   = (ep.released.size() >= 10) ? ep.released.substr(0, 10) : "";
        bool hideSpoilers = AppSettings::instance().get().blurUnwatchedThumbs && !watched;
        epDesc_   = hideSpoilers ? tr("SETTINGS_HIDE_SPOILERS", "Spoiler hidden (unwatched episode)")
                                 : (!ep.overview.empty() ? ep.overview : meta_.description);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)height;
        (void)style;
        (void)ctx;
        nvgSave(vg);
        nvgShapeAntiAlias(vg, 1);

        // 1. Large crisp HD Logo PNG (.logo-COnRq):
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
            float sc = std::min(std::min(width * 0.48f, 440.0f) / std::max(1, lw),
                                100.0f / std::max(1, lh));
            float dw = lw * sc;
            float dh = lh * sc;
            float ly = y + (100.0f - dh) * 0.5f;
            NVGpaint lp = nvgImagePattern(vg, x, ly, dw, dh, 0.0f, logoTex, 1.0f);
            nvgBeginPath(vg);
            nvgRect(vg, x, ly, dw, dh);
            nvgFillPaint(vg, lp);
            nvgFill(vg);
        } else if (loading_ || (!wantLogo.empty() && !ImageCache::instance().isFailed(wantLogo))) {
            drawSkeletonShimmerRect(vg, x, y + 18.0f, 320.0f, 64.0f, 8.0f, 0.00f);
        } else {
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 40.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, colors::kWhite90);
            nvgText(vg, x, y + 50.0f, meta_.name.c_str(), nullptr);
        }

        // 2. Focused Episode Title ("S2 E7  -  I Go Down With the Ship") or Show Metadata
        float titleY = y + 122.0f;
        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        if (hasEp_) {
            nvgFontSize(vg, 22.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, colors::kWhite90);
            std::string heading = epNumStr_ + "   -   " + epTitle_;
            if (!epDate_.empty()) heading += "   (" + epDate_ + ")";
            nvgText(vg, x, titleY, heading.c_str(), nullptr);
        } else {
            const bool hasMeta = (!meta_.imdbRating.empty() || !meta_.releaseInfo.empty() ||
                                  !meta_.runtime.empty() || !meta_.genres.empty());
            if (!hasMeta && loading_) {
                drawSkeletonShimmerRect(vg, x, titleY + 2.0f, 76.0f, 19.0f, 4.0f, 0.00f);
                drawSkeletonShimmerRect(vg, x + 90.0f, titleY + 2.0f, 56.0f, 19.0f, 4.0f, 0.08f);
                drawSkeletonShimmerRect(vg, x + 160.0f, titleY + 2.0f, 190.0f, 19.0f, 4.0f, 0.16f);
            } else {
                float curX = x;
                curX += drawImdbBadge(vg, curX, titleY + 2.0f, meta_.imdbRating);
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
                    nvgText(vg, curX, titleY + 11.5f, info.c_str(), nullptr);
                }
            }
        }

        // 3. Clean 3-line Episode Overview (.description-wVGVU) or smooth shimmer lines while loading!
        std::string desc = hasEp_ ? epDesc_ : meta_.description;
        if (desc.empty() && loading_) {
            drawSkeletonShimmerRect(vg, x, y + 160.0f, std::min(width - 40.0f, 640.0f), 15.0f, 5.0f, 0.05f);
            drawSkeletonShimmerRect(vg, x, y + 184.0f, std::min(width - 40.0f, 440.0f), 15.0f, 5.0f, 0.14f);
        } else if (!desc.empty()) {
            if (desc.size() > 280) desc = desc.substr(0, 277) + "...";
            nvgFontSize(vg, 16.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFillColor(vg, colors::kTextSecondary);
            nvgTextLineHeight(vg, 1.38f);
            nvgTextBox(vg, x, y + 158.0f, std::min(width - 40.0f, 820.0f), desc.c_str(), nullptr);
        }

        nvgRestore(vg);
    }

private:
    MetaItem meta_;
    std::string stableLogoUrl_;
    bool hasEp_   = false;
    bool loading_ = true;
    std::string epNumStr_;
    std::string epTitle_;
    std::string epDate_;
    std::string epDesc_;
};

namespace {

bool isEpisodeUnreleased(const std::string& isoDate) {
    if (isoDate.size() < 10) return false;
    std::time_t now = std::time(nullptr);
    std::tm tmUtc{};
    gmtime_r(&now, &tmUtc);
    char today[16];
    std::snprintf(today, sizeof(today), "%04d-%02d-%02d",
                  tmUtc.tm_year + 1900, tmUtc.tm_mon + 1, tmUtc.tm_mday);
    return isoDate.substr(0, 10) > std::string(today);
}

// Exact stremio-theater .video-item-b5X43 with Watched checkmark, Unreleased dimming, and Hide Spoilers!
class TheaterEpisodeCard : public brls::Box {
public:
    TheaterEpisodeCard(const VideoEpisode& ep,
                       bool watched,
                       bool unreleased,
                       std::function<void(const VideoEpisode&)> onFocus,
                       std::function<void(const VideoEpisode&)> onSelect,
                       std::function<void(const VideoEpisode&)> onToggleWatched)
        : brls::Box(brls::Axis::COLUMN),
          ep_(ep),
          watched_(watched),
          unreleased_(unreleased),
          onFocus_(std::move(onFocus)),
          onSelect_(std::move(onSelect)),
          onToggleWatched_(std::move(onToggleWatched)) {
        setFocusable(true);
        setHideHighlight(true);
        setWidth(312);
        setHeight(176);
        setMargins(12, 24, 12, 0);

        registerClickAction([this](brls::View*) {
            if (onSelect_) onSelect_(ep_);
            return true;
        });
        registerAction("ToggleWatched", brls::BUTTON_Y, [this](brls::View*) {
            if (onToggleWatched_) onToggleWatched_(ep_);
            return true;
        });
        registerAction("ToggleWatchedRed", brls::BUTTON_X, [this](brls::View*) {
            if (onToggleWatched_) onToggleWatched_(ep_);
            return true;
        });
    }

    void setWatched(bool w) { watched_ = w; }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        focused_ = true;
        if (onFocus_) onFocus_(ep_);
    }

    void onFocusLost() override {
        brls::Box::onFocusLost();
        focused_ = false;
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)style;
        (void)ctx;
        if (x + width < -360.0f || x > brls::Application::contentWidth + 360.0f) return;
        if (x + width < -40.0f || x > brls::Application::contentWidth + 40.0f) {
            if (!ep_.thumbnail.empty()) ImageCache::instance().getOrRequest(ep_.thumbnail, 480, 270);
            return;
        }

        float target = focused_ ? 1.0f : 0.0f;
        focusAnim_ += (target - focusAnim_) * 0.35f;
        if (std::fabs(focusAnim_ - target) < 0.01f) focusAnim_ = target;

        float sc = 1.0f + 0.06f * focusAnim_;
        float pw = width * sc;
        float ph = height * sc;
        float px = x - (pw - width) * 0.5f;
        float py = y - (ph - height) * 0.5f;

        nvgSave(vg);
        nvgShapeAntiAlias(vg, focused_ ? 1 : 0);

        // Card base surface + aspect-correct thumbnail (respects Hide Spoilers & Unreleased dimming!)
        bool hideSpoilers = AppSettings::instance().get().blurUnwatchedThumbs && !watched_;
        nvgBeginPath(vg);
        nvgRoundedRect(vg, px, py, pw, ph, 6.0f);
        int tex = (hideSpoilers || ep_.thumbnail.empty())
                      ? 0
                      : ImageCache::instance().getOrRequest(ep_.thumbnail, 480, 270);
        if (tex > 0) {
            int iw = 0, ih = 0;
            nvgImageSize(vg, tex, &iw, &ih);
            float scale = std::max(pw / std::max(1, iw), ph / std::max(1, ih));
            float dw    = iw * scale;
            float dh    = ih * scale;
            float alpha = (unreleased_ ? 0.22f : 0.40f) + (unreleased_ ? 0.35f : 0.60f) * focusAnim_;
            NVGpaint p  = nvgImagePattern(vg, px + (pw - dw) * 0.5f, py + (ph - dh) * 0.5f,
                                          dw, dh, 0.0f, tex, alpha);
            nvgFillPaint(vg, p);
        } else {
            drawSkeletonShimmerRect(vg, px, py, pw, ph, 6.0f, static_cast<float>(static_cast<int>(px) % 400) / 1400.0f);
        }
        if (tex > 0) nvgFill(vg);

        if (hideSpoilers) {
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 13.5f);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, colors::kTextMuted);
            nvgText(vg, px + pw * 0.5f, py + ph * 0.5f, tr("SETTINGS_HIDE_SPOILERS", "Spoiler Hidden").c_str(), nullptr);
        }

        // Watched green checkmark badge (top-left!)
        if (watched_) {
            nvgShapeAntiAlias(vg, 1);
            float bx = px + 20.0f;
            float by = py + 20.0f;
            nvgBeginPath(vg);
            nvgCircle(vg, bx, by, 11.0f);
            nvgFillColor(vg, nvgRGBA(0x22, 0xB3, 0x65, 230));
            nvgFill(vg);
            nvgBeginPath(vg);
            nvgMoveTo(vg, bx - 5.0f, by + 0.5f);
            nvgLineTo(vg, bx - 1.0f, by + 4.5f);
            nvgLineTo(vg, bx + 5.5f, by - 4.0f);
            nvgStrokeColor(vg, colors::kWhite);
            nvgStrokeWidth(vg, 2.2f);
            nvgLineCap(vg, NVG_ROUND);
            nvgLineJoin(vg, NVG_ROUND);
            nvgStroke(vg);
        } else if (unreleased_ && ep_.released.size() >= 10) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px + 10.0f, py + 10.0f, 96.0f, 24.0f, 4.0f);
            nvgFillColor(vg, nvgRGBA(0, 0, 0, 175));
            nvgFill(vg);
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 11.5f);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, colors::kTextSecondary);
            nvgText(vg, px + 58.0f, py + 22.0f, ep_.released.substr(0, 10).c_str(), nullptr);
        }

        // Exact videos.css .episode-indicator-qRmnP top-right translucent pill ("S2 E7")
        char epTag[24];
        std::snprintf(epTag, sizeof(epTag), "S%d E%d", ep_.season, ep_.episode);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, px + pw - 74.0f, py + 10.0f, 64.0f, 26.0f, 4.0f);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, 145));
        nvgFill(vg);

        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, 13.0f);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, colors::kWhite);
        nvgText(vg, px + pw - 42.0f, py + 23.0f, epTag, nullptr);

        // Exact videos.css [focused] crisp white border
        if (focusAnim_ > 0.02f) {
            nvgShapeAntiAlias(vg, 1);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, px - 1.5f, py - 1.5f, pw + 3.0f, ph + 3.0f, 7.0f);
            nvgStrokeColor(vg, nvgRGBA(255, 255, 255, static_cast<unsigned char>(235 * focusAnim_)));
            nvgStrokeWidth(vg, 3.4f);
            nvgStroke(vg);
        }

        nvgRestore(vg);
    }

private:
    VideoEpisode ep_;
    bool watched_    = false;
    bool unreleased_ = false;
    std::function<void(const VideoEpisode&)> onFocus_;
    std::function<void(const VideoEpisode&)> onSelect_;
    std::function<void(const VideoEpisode&)> onToggleWatched_;
    bool focused_    = false;
    float focusAnim_ = 0.0f;
};

int parseSeasonFromVideoId(const std::string& vid) {
    auto c1 = vid.find(':');
    if (c1 == std::string::npos) return -1;
    auto c2 = vid.find(':', c1 + 1);
    if (c2 == std::string::npos) return -1;
    try {
        return std::stoi(vid.substr(c1 + 1, c2 - c1 - 1));
    } catch (...) {
        return -1;
    }
}

} // namespace

DetailActivity::DetailActivity(const MetaItem& initialItem) : meta_(initialItem) {}

DetailActivity::~DetailActivity() {
    alive_->store(false);
}

brls::View* DetailActivity::createContentView() {
    // Don't prematurely pull Metahub backdrop if addon metadata hasn't returned yet
    root_ = new TheaterBackdropBox(meta_.background.empty() ? std::string() : meta_.bestBackdrop());
    root_->setPadding(24, 56, 22, 56);

    // ── Top Series Logo + Focused Episode Title & Overview (.details-QvG6q) ──
    headerBanner_ = new SeriesHeaderBanner(meta_);
    root_->addView(headerBanner_);

    // ── Unlimited Scrollable Season Segments (supports >9 seasons + Specials!) ──
    auto* seasonScroll = new brls::HScrollingFrame();
    seasonScroll->setWidthPercentage(100);
    seasonScroll->setHeight(46);
    seasonScroll->setMargins(6, 0, 10, 0);
    seasonScroll->setScrollingIndicatorVisible(false);
    seasonBar_ = new brls::Box(brls::Axis::ROW);
    seasonBar_->setHeight(44);
    seasonBar_->setAlignItems(brls::AlignItems::CENTER);
    // Skeleton season pills while loadFullMetaAsync() fetches episodes -> ZERO layout shift!
    for (int i = 0; i < 3; ++i) {
        auto* sp = new SkeletonRectView(98.0f, 30.0f, 6.0f, static_cast<float>(i) * 0.10f);
        sp->setMargins(0, 12, 0, 0);
        seasonBar_->addView(sp);
    }
    seasonScroll->setContentView(seasonBar_);
    root_->addView(seasonScroll);

    // ── Exact .videos-picker-mk1Y8 lush 16:9 Episode Scroller ─────────────
    auto* epWrap = new brls::Box(brls::Axis::ROW);
    epWrap->setWidthPercentage(100);
    epWrap->setHeight(212);
    epWrap->setMargins(0, 0, 14, 0);

    auto* epHScroll = new brls::HScrollingFrame();
    epHScroll->setWidthPercentage(100);
    epHScroll->setHeight(212); // 176px card + 1.06x headroom
    epHScroll->setScrollingIndicatorVisible(false);
    epHScroll->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);

    episodesRow_ = new brls::Box(brls::Axis::ROW);
    episodesRow_->setPadding(12, 80, 12, 16); // 16px left padding -> zero focus border clipping!
    episodesRow_->setAlignItems(brls::AlignItems::CENTER);
    // Skeleton 16:9 episode cards while loading -> ZERO jump when episodes arrive!
    for (int i = 0; i < 4; ++i) {
        auto* sc = new SkeletonRectView(312.0f, 176.0f, 6.0f, static_cast<float>(i) * 0.09f);
        sc->setMargins(12, 24, 12, 0);
        episodesRow_->addView(sc);
    }
    epHScroll->setContentView(episodesRow_);
    epWrap->addView(epHScroll);
    epWrap->addView(new CarouselNavArrow(epHScroll, episodesRow_, false, 672.0f));
    epWrap->addView(new CarouselNavArrow(epHScroll, episodesRow_, true, 672.0f));
    root_->addView(epWrap);

    // ── Exact .videos-actions-DUzhp bottom action pills (Library + Trailer + Rewind + Mark Watched!) ──
    actionsRow_ = new brls::Box(brls::Axis::ROW);
    actionsRow_->setHeight(44);
    actionsRow_->setAlignItems(brls::AlignItems::CENTER);
    root_->addView(actionsRow_);
    rebuildActionButtons();

    // ── Clickable Director & Cast Credits Row (ALWAYS fixed 42px height -> ZERO layout shift!) ──
    creditsScroll_ = new brls::Box(brls::Axis::ROW);
    creditsScroll_->setWidthPercentage(100);
    creditsScroll_->setHeight(42);
    creditsScroll_->setMargins(10, 0, 0, 0);
    creditsScroll_->setAlignItems(brls::AlignItems::CENTER);

    auto* credHScroll = new brls::HScrollingFrame();
    credHScroll->setGrow(1.0f);
    credHScroll->setHeight(42);
    credHScroll->setScrollingIndicatorVisible(false);
    creditsRow_ = new brls::Box(brls::Axis::ROW);
    creditsRow_->setHeight(42);
    creditsRow_->setAlignItems(brls::AlignItems::CENTER);
    credHScroll->setContentView(creditsRow_);
    creditsScroll_->addView(credHScroll);
    root_->addView(creditsScroll_);
    rebuildCreditsBar();

    root_->registerAction("Back", brls::BUTTON_B, [](brls::View*) {
        brls::Application::popActivity();
        return true;
    });

    loadFullMetaAsync();
    return root_;
}

void DetailActivity::loadFullMetaAsync() {
    auto alive    = alive_;
    MetaItem copy = meta_;

    HttpClient::postTask([this, alive, copy]() {
        MetaItem full = StremioClient::instance().fetchMeta(copy.type, copy.id, &copy);
        brls::sync([this, alive, full]() {
            if (!alive->load()) return;
            metaLoading_ = false;
            meta_ = full;
            if (root_) root_->setBackdropUrl(meta_.bestBackdrop());
            if (headerBanner_) {
                headerBanner_->setLoading(false);
                headerBanner_->setMeta(meta_);
            }

            if (meta_.videos.empty()) {
                // Fallback if a "series" has no episode list -> open Streams directly
                brls::Application::pushActivity(new StreamsActivity(meta_, meta_.id));
                return;
            }

            std::set<int> seasons;
            for (const auto& v : meta_.videos) {
                seasons.insert(v.season);
            }

            // Auto-pick the user's Continue Watching season if resuming a series!
            int resumeSeason = parseSeasonFromVideoId(meta_.lastVideoId);
            if (resumeSeason > 0 && seasons.count(resumeSeason)) {
                selectedSeason_ = resumeSeason;
            } else if (seasons.count(1)) {
                selectedSeason_ = 1;
            } else {
                selectedSeason_ = *seasons.begin();
            }

            if (seasonBar_) {
                seasonBar_->clearViews();
                seasonTabs_.clear();
                for (int s : seasons) {
                    std::string sLbl = (s == 0) ? "Specials" : (tr("SEASON", "Season") + " " + std::to_string(s));
                    auto* tab = new TheaterSegmentTab(
                        sLbl, s == selectedSeason_,
                        [this, s]() {
                            selectedSeason_ = s;
                            for (auto& kv : seasonTabs_) kv.second->setSelected(kv.first == s);
                            populateSeasonEpisodes(s);
                        });
                    seasonTabs_.push_back({s, tab});
                    seasonBar_->addView(tab);
                }
            }

            rebuildActionButtons();
            rebuildCreditsBar();
            populateSeasonEpisodes(selectedSeason_, meta_.lastVideoId);
        });
    });
}

void DetailActivity::rebuildActionButtons() {
    if (!actionsRow_) return;
    actionsRow_->clearViews();
    libBtn_ = nullptr;

    bool inLib = StremioClient::instance().isInLibrary(meta_.id);
    libBtn_ = new TheaterButton(
        inLib ? tr("REMOVE_FROM_LIB", "In Library") : tr("ADD_TO_LIB", "+ Add to Library"),
        220.0f, 44.0f, TheaterButton::Variant::GLASS,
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
                            libBtn_->setLabel(nowIn ? tr("REMOVE_FROM_LIB", "In Library") : tr("ADD_TO_LIB", "+ Add to Library"));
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
    libBtn_->setMargins(0, 14, 0, 0);
    actionsRow_->addView(libBtn_);

    if (meta_.timeOffsetMs > 0) {
        auto* rewindBtn = new TheaterButton(
            tr("LIBRARY_CLEAR_PROGRESS", "Rewind / Clear Progress"), 210.0f, 44.0f, TheaterButton::Variant::SURFACE,
            [this]() {
                auto alive = alive_;
                MetaItem copy = meta_;
                std::thread([this, alive, copy]() {
                    StremioClient::instance().clearWatchProgress(copy);
                    brls::sync([this, alive]() {
                        if (!alive->load()) return;
                        meta_.timeOffsetMs  = 0;
                        meta_.watchProgress = 0.0f;
                        brls::Application::notify(tr("LIBRARY_CLEAR_PROGRESS", "Progress cleared"));
                    });
                }).detach();
            });
        rewindBtn->setMargins(0, 14, 0, 0);
        actionsRow_->addView(rewindBtn);
    }

    if (!meta_.trailerYtId.empty()) {
        std::string ytId = meta_.trailerYtId;
        auto* trBtn = new TheaterButton(
            tr("WATCH_TRAILER", "Watch Trailer"), 185.0f, 44.0f, TheaterButton::Variant::SURFACE,
            [ytId]() {
#ifdef __WEBOS__
                // Launch native LG webOS YouTube app directly to the trailer video!
                std::string cmd = "luna-send -n 1 luna://com.webos.applicationManager/launch "
                                  "'{\"id\":\"youtube.leanback.v4\",\"params\":{\"contentTarget\":\"https://www.youtube.com/watch?v=" +
                                  ytId + "\"}}' >/dev/null 2>&1 &";
                std::system(cmd.c_str());
#endif
                brls::Application::notify("Trailer: youtube.com/watch?v=" + ytId);
            });
        trBtn->setMargins(0, 14, 0, 0);
        actionsRow_->addView(trBtn);
    }

    auto* watchToggle = new TheaterButton(
        "✓ " + tr("WATCHED", "Toggle Watched"), 195.0f, 44.0f, TheaterButton::Variant::SURFACE,
        [this]() {
            if (!hasFocusedEp_) return;
            VideoEpisode ep = focusedEp_;
            bool currentlyW = StremioClient::instance().isEpisodeWatched(meta_, ep.id);
            auto alive = alive_;
            MetaItem copy = meta_;
            std::thread([this, alive, copy, ep, currentlyW]() {
                if (StremioClient::instance().markEpisodeWatched(copy, ep.id, !currentlyW)) {
                    brls::sync([this, alive, ep, currentlyW]() {
                        if (!alive->load()) return;
                        meta_.watchedBitfield = StremioClient::instance().getWatchedBitfield(meta_.id);
                        brls::Application::notify(!currentlyW ? "Marked as watched" : "Marked as unwatched");
                        populateSeasonEpisodes(selectedSeason_, ep.id);
                    });
                }
            }).detach();
        });
    actionsRow_->addView(watchToggle);
}

void DetailActivity::rebuildCreditsBar() {
    if (!creditsRow_ || !creditsScroll_) return;
    creditsRow_->clearViews();

    std::vector<std::pair<std::string, std::string>> chips; // {displayLabel, searchQuery}
    auto addPerson = [&chips](const std::string& name, const std::string& prefix) {
        if (name.empty()) return;
        for (const auto& c : chips) {
            if (c.second == name) return;
        }
        chips.push_back({prefix.empty() ? name : (prefix + name), name});
    };
    for (size_t i = 0; i < meta_.director.size() && i < 2; ++i) addPerson(meta_.director[i], "Dir. ");
    for (size_t i = 0; i < meta_.cast.size() && chips.size() < 10; ++i) addPerson(meta_.cast[i], "");

    if (chips.empty()) {
        if (metaLoading_) {
            for (int i = 0; i < 5; ++i) {
                auto* sk = new SkeletonRectView(96.0f, 26.0f, 6.0f, static_cast<float>(i) * 0.08f);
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

void DetailActivity::populateSeasonEpisodes(int season, const std::string& focusVideoId) {
    selectedSeason_ = season;
    if (!episodesRow_) return;
    if (libBtn_) brls::Application::giveFocus(libBtn_);
    episodesRow_->clearViews();

    brls::View* focusTarget     = nullptr;
    const VideoEpisode* firstEp = nullptr;

    for (const auto& v : meta_.videos) {
        if (v.season != season) continue;
        if (!firstEp) firstEp = &v;
        bool watched    = StremioClient::instance().isEpisodeWatched(meta_, v.id);
        bool unreleased = isEpisodeUnreleased(v.released);
        auto* card = new TheaterEpisodeCard(
            v, watched, unreleased,
            [this](const VideoEpisode& ep) { onEpisodeFocused(ep); },
            [this](const VideoEpisode& ep) { onEpisodeSelected(ep); },
            [this](const VideoEpisode& ep) {
                bool curW = StremioClient::instance().isEpisodeWatched(meta_, ep.id);
                auto alive = alive_;
                MetaItem copy = meta_;
                std::thread([this, alive, copy, ep, curW]() {
                    if (StremioClient::instance().markEpisodeWatched(copy, ep.id, !curW)) {
                        brls::sync([this, alive, ep, curW]() {
                            if (!alive->load()) return;
                            meta_.watchedBitfield = StremioClient::instance().getWatchedBitfield(meta_.id);
                            brls::Application::notify(!curW ? "Marked as watched" : "Marked as unwatched");
                            populateSeasonEpisodes(selectedSeason_, ep.id);
                        });
                    }
                }).detach();
            });
        if (!focusTarget || (!focusVideoId.empty() && v.id == focusVideoId)) {
            focusTarget = card;
        }
        episodesRow_->addView(card);
    }

    if (firstEp) {
        onEpisodeFocused(*firstEp);
    }

    if (focusTarget) {
        auto alive = alive_;
        brls::sync([alive, focusTarget]() {
            if (!alive->load()) return;
            brls::Application::giveFocus(focusTarget);
        });
    }
}

void DetailActivity::onEpisodeFocused(const VideoEpisode& ep) {
    focusedEp_    = ep;
    hasFocusedEp_ = true;
    bool watched  = StremioClient::instance().isEpisodeWatched(meta_, ep.id);
    if (headerBanner_) headerBanner_->setFocusedEpisode(ep, watched);
}

void DetailActivity::onEpisodeSelected(const VideoEpisode& ep) {
    std::string heading = "S" + std::to_string(ep.season) + " E" + std::to_string(ep.episode);
    if (!ep.title.empty()) heading += "   -   " + ep.title;
    brls::Application::pushActivity(new StreamsActivity(meta_, ep.id, heading, ep.overview));
}

} // namespace stremio
