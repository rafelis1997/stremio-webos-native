#include "ui/home_activity.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"
#include "core/image_cache.hpp"
#include "core/settings.hpp"
#include "stremio/client.hpp"
#include "ui/detail_activity.hpp"
#include "ui/player_activity.hpp"
#include "ui/poster_card.hpp"
#include "ui/qr_view.hpp"
#include "ui/streams_activity.hpp"
#include "ui/theater_widgets.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <thread>

namespace stremio {

namespace {
constexpr float kNavCollapsedW = 84.0f;
constexpr float kNavExpandedW  = 226.0f;
} // namespace

// Exact Stremio Theater Background + 40vh Meta Preview Backdrop Canvas
class HomeActivity::HeroCanvas : public brls::Box {
public:
    HeroCanvas() : brls::Box(brls::Axis::ROW) {
        setWidthPercentage(100);
        setHeightPercentage(100);
    }

    void setHeroMeta(const MetaItem& item, bool loading = false) {
        if (item.id != heroMeta_.id) {
            stableLogoUrl_.clear();
            stableBackdropUrl_.clear();
        }
        heroMeta_        = item;
        heroMetaLoading_ = loading;
        // Never prematurely fetch Metahub English fallback art while addon fetchMeta() is in-flight!
        if (loading && item.background.empty()) {
            currentBackdrop_.clear();
        } else {
            currentBackdrop_ = item.bestBackdrop();
        }
        if (loading && item.logo.empty()) {
            logoUrl_.clear();
        } else {
            logoUrl_ = item.bestLogo();
        }
    }

    void setHeroMetaLoading(bool loading) {
        heroMetaLoading_ = loading;
        if (!loading && !heroMeta_.id.empty()) {
            if (currentBackdrop_.empty()) currentBackdrop_ = heroMeta_.bestBackdrop();
            if (logoUrl_.empty()) logoUrl_ = heroMeta_.bestLogo();
        }
    }

    void setShowHeroArt(bool show) { showHeroArt_ = show; }
    void setDimOverlay(bool dim) { dimOverlay_ = dim; }
    void setNavTargets(brls::View* contentRoot, brls::View* sidebarRoot,
                       std::function<brls::View*()> getActiveRailBtn,
                       std::function<brls::View*()> getReturnContentFocus) {
        contentRoot_           = contentRoot;
        sidebarRoot_           = sidebarRoot;
        getActiveRailBtn_      = std::move(getActiveRailBtn);
        getReturnContentFocus_ = std::move(getReturnContentFocus);
    }

    brls::View* getNextFocus(brls::FocusDirection direction, brls::View* currentView) override {
        // Explicit 100%-reliable TV D-pad routing between Content and Floating Sidebar Overlay!
        if (direction == brls::FocusDirection::LEFT && currentView == contentRoot_) {
            if (getActiveRailBtn_) return getActiveRailBtn_();
        }
        if (direction == brls::FocusDirection::RIGHT && currentView == sidebarRoot_) {
            if (getReturnContentFocus_) {
                if (auto* target = getReturnContentFocus_()) return target;
            }
            if (contentRoot_) return contentRoot_->getDefaultFocus();
        }
        return brls::Box::getNextFocus(direction, currentView);
    }

    bool hasLoadedLogo() const {
        if (logoUrl_.empty()) return false;
        return ImageCache::instance().getOrRequest(logoUrl_, 520, 140) > 0;
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        auto t0 = std::chrono::steady_clock::now();
        ImageCache::instance().pumpUploads(vg, 2);

        if (showHeroArt_) {
            nvgSave(vg);
            nvgShapeAntiAlias(vg, 0); // Axis-aligned rects need zero fringe AA -> huge PowerVR 1080p speedup!
            const float contentX = x + kNavCollapsedW;
            // Exact stremio-theater app.css: .meta-preview-background { top:0; right:0; width:65%; height:55vh }
            const float artW     = width * 0.65f;
            const float artX     = x + width - artW;
            const float artH     = height * 0.55f;

            // 1. Single-pass crisp 1080p aspect-cropped hero backdrop (960x456 = 1.75MB vs 3.0MB -> locked 60fps!)
            int bgTex = 0;
            if (!currentBackdrop_.empty()) {
                bgTex = ImageCache::instance().getOrRequest(currentBackdrop_, 960, 456, true);
                if (bgTex > 0) stableBackdropUrl_ = currentBackdrop_;
            }
            if (bgTex <= 0 && !stableBackdropUrl_.empty()) {
                bgTex = ImageCache::instance().getOrRequest(stableBackdropUrl_, 960, 456, true);
            }
            if (bgTex > 0) {
                NVGpaint p = nvgImagePattern(vg, artX, y, artW, artH, 0.0f, bgTex, 1.0f);
                nvgBeginPath(vg);
                nvgRect(vg, artX, y, artW, artH);
                nvgFillPaint(vg, p);
                nvgFill(vg);
            }

            // 3. Exact stremio-theater meta-preview-info (unified shimmer -> final art, NEVER flashes plain text!)
            float textLeft = contentX + 42.0f;
            if (heroMeta_.name.empty()) {
                drawSkeletonShimmerRect(vg, textLeft, y + 34.0f, 310.0f, 44.0f, 8.0f, 0.00f);
                drawSkeletonShimmerRect(vg, textLeft, y + 104.0f, 240.0f, 18.0f, 5.0f, 0.08f);
                drawSkeletonShimmerRect(vg, textLeft, y + 140.0f, 520.0f, 14.0f, 5.0f, 0.16f);
                drawSkeletonShimmerRect(vg, textLeft, y + 162.0f, 360.0f, 14.0f, 5.0f, 0.22f);
            } else {
                // Title or compact Logo PNG (y = 28..92):
                // - Loaded texture -> draw HD logo
                // - Still fetching metadata or downloading logo -> draw Logo Shimmer Skeleton (zero plain-text flash!)
                // - Genuinely no logo or failed 404 -> draw crisp white title text
                int logoTex = 0;
                if (!logoUrl_.empty()) {
                    logoTex = ImageCache::instance().getOrRequest(logoUrl_, 520, 140);
                    if (logoTex > 0) stableLogoUrl_ = logoUrl_;
                }
                if (logoTex <= 0 && !stableLogoUrl_.empty()) {
                    logoTex = ImageCache::instance().getOrRequest(stableLogoUrl_, 520, 140);
                }

                if (logoTex > 0) {
                    int lw = 0, lh = 0;
                    nvgImageSize(vg, logoTex, &lw, &lh);
                    float maxW = 320.0f;
                    float maxH = 64.0f;
                    float sc   = std::min(maxW / std::max(1, lw), maxH / std::max(1, lh));
                    float dw   = lw * sc;
                    float dh   = lh * sc;
                    float ly   = y + 28.0f + (maxH - dh) * 0.5f;
                    NVGpaint lp = nvgImagePattern(vg, textLeft, ly, dw, dh, 0.0f, logoTex, 1.0f);
                    nvgBeginPath(vg);
                    nvgRect(vg, textLeft, ly, dw, dh);
                    nvgFillPaint(vg, lp);
                    nvgFill(vg);
                } else if (heroMetaLoading_ || (!logoUrl_.empty() && !ImageCache::instance().isFailed(logoUrl_))) {
                    drawSkeletonShimmerRect(vg, textLeft, y + 34.0f, 300.0f, 52.0f, 8.0f, 0.00f);
                } else {
                    nvgFontFaceId(vg, brls::Application::getDefaultFont());
                    nvgFontSize(vg, 34.0f);
                    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
                    nvgFillColor(vg, colors::kWhite90);
                    nvgIntersectScissor(vg, textLeft, y + 24.0f, 560.0f, 68.0f);
                    nvgText(vg, textLeft, y + 60.0f, heroMeta_.name.c_str(), nullptr);
                }

                // Exact stremio-theater meta-preview-details: Year  [IMDb] 8.8  •  Runtime  •  Genres (y = 104)
                float rowY = y + 104.0f;
                float curX = textLeft;
                const bool hasMetaRow = (!heroMeta_.releaseInfo.empty() || !heroMeta_.imdbRating.empty() ||
                                         !heroMeta_.runtime.empty() || !heroMeta_.genres.empty());
                if (!hasMetaRow && heroMetaLoading_) {
                    // Shimmer pills for Year + IMDb + Genres while async fetchMeta() runs -> ZERO blank jump!
                    drawSkeletonShimmerRect(vg, curX, rowY, 54.0f, 18.0f, 4.0f, 0.00f);
                    drawSkeletonShimmerRect(vg, curX + 68.0f, rowY, 76.0f, 18.0f, 4.0f, 0.08f);
                    drawSkeletonShimmerRect(vg, curX + 158.0f, rowY, 170.0f, 18.0f, 4.0f, 0.16f);
                } else {
                    nvgFontFaceId(vg, brls::Application::getDefaultFont());
                    nvgFontSize(vg, 14.5f);
                    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);

                    if (!heroMeta_.releaseInfo.empty()) {
                        nvgFillColor(vg, colors::kWhite90);
                        nvgText(vg, curX, rowY + 9.5f, heroMeta_.releaseInfo.c_str(), nullptr);
                        float b[4] = {0};
                        nvgTextBounds(vg, curX, rowY + 9.5f, heroMeta_.releaseInfo.c_str(), nullptr, b);
                        curX = b[2] + 16.0f;
                    }

                    curX += drawImdbBadge(vg, curX, rowY, heroMeta_.imdbRating);

                    std::string metaRest;
                    if (!heroMeta_.runtime.empty()) metaRest += heroMeta_.runtime;
                    for (size_t i = 0; i < heroMeta_.genres.size() && i < 3; ++i) {
                        if (!metaRest.empty()) metaRest += (i == 0 ? "   •   " : "  •  ");
                        metaRest += tr(heroMeta_.genres[i], heroMeta_.genres[i]);
                    }
                    if (!metaRest.empty()) {
                        nvgFillColor(vg, colors::kTextSecondary);
                        nvgText(vg, curX, rowY + 9.5f, metaRest.c_str(), nullptr);
                    }

                    // "X min left" badge on Continue Watching items!
                    if (heroMeta_.durationMs > heroMeta_.timeOffsetMs && heroMeta_.timeOffsetMs > 0) {
                        int remMin = static_cast<int>((heroMeta_.durationMs - heroMeta_.timeOffsetMs) / 60000);
                        if (remMin > 0) {
                            std::string leftStr = tr("CONTINUE_WATCHING_TIME_LEFT", "{{minutes}}min left");
                            auto p = leftStr.find("{{minutes}}");
                            if (p != std::string::npos) leftStr.replace(p, 11, std::to_string(remMin));
                            else leftStr = std::to_string(remMin) + "min";
                            float mb[4] = {0};
                            if (!metaRest.empty()) {
                                nvgTextBounds(vg, curX, rowY + 9.5f, metaRest.c_str(), nullptr, mb);
                                curX = mb[2] + 16.0f;
                            }
                            nvgFillColor(vg, colors::kGreen);
                            nvgText(vg, curX, rowY + 9.5f, ("•  " + leftStr).c_str(), nullptr);
                        }
                    }
                }

                // Shimmer synopsis lines while async fetchMeta() loads description for focused title!
                if (heroMeta_.description.empty() && heroMetaLoading_) {
                    drawSkeletonShimmerRect(vg, textLeft, y + 140.0f, 540.0f, 14.0f, 5.0f, 0.12f);
                    drawSkeletonShimmerRect(vg, textLeft, y + 162.0f, 380.0f, 14.0f, 5.0f, 0.20f);
                }
            }
            nvgRestore(vg);
        }

        brls::Box::draw(vg, x, y, width, height, style, ctx);

        auto t1 = std::chrono::steady_clock::now();
        lastDrawMs_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
    }

    double lastDrawMs() const { return lastDrawMs_; }

private:
    MetaItem heroMeta_;
    std::string currentBackdrop_;
    std::string stableBackdropUrl_;
    std::string logoUrl_;
    std::string stableLogoUrl_;
    bool showHeroArt_     = true;
    bool dimOverlay_      = false;
    bool heroMetaLoading_ = false;
    double lastDrawMs_    = 0.0;
    brls::View* contentRoot_ = nullptr;
    brls::View* sidebarRoot_ = nullptr;
    std::function<brls::View*()> getActiveRailBtn_;
    std::function<brls::View*()> getReturnContentFocus_;
};

// Exact Stremio Theater Sidebar Overlay (.nav-bar-container: floats over content, vertically centered!)
class HomeActivity::SidebarOverlay : public brls::Box {
public:
    SidebarOverlay() : brls::Box(brls::Axis::COLUMN) {
        setPositionType(brls::PositionType::ABSOLUTE);
        setPositionTop(0);
        setPositionLeft(0);
        setWidth(kNavCollapsedW);
        setHeightPercentage(100);
        setJustifyContent(brls::JustifyContent::CENTER);
        setAlignItems(brls::AlignItems::CENTER);
    }

    void setExpanded(bool e) {
        expanded_ = e;
        setWidth(e ? kNavExpandedW : kNavCollapsedW);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        nvgSave(vg);
        nvgShapeAntiAlias(vg, 0);
        // Single solid pass for sidebar panel + crisp 1px separator edge (dynamic theme color!)
        nvgBeginPath(vg);
        nvgRect(vg, x, y, width, height);
        nvgFillColor(vg, expanded_ ? colors::kBgRailExp : colors::kBgRailCol);
        nvgFill(vg);

        nvgBeginPath(vg);
        nvgRect(vg, x + width - 1.0f, y, 1.0f, height);
        nvgFillColor(vg, nvgRGBA(255, 255, 255, expanded_ ? 36 : 18));
        nvgFill(vg);

        // Subtle Stremio diamond mark near top of sidebar
        nvgShapeAntiAlias(vg, 1);
        drawStremioLogoMark(vg, x + kNavCollapsedW * 0.5f, y + 40.0f, 30.0f);
        if (expanded_) {
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 18.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, colors::kWhite90);
            nvgText(vg, x + 70.0f, y + 41.0f, "Stremio", nullptr);
        }
        nvgRestore(vg);

        brls::Box::draw(vg, x, y, width, height, style, ctx);
    }

private:
    bool expanded_ = false;
};

// Exact Stremio Theater Sidebar Nav Button (.nav-tab-button: clear[focused] = hsla(0,0%,100%,0.1), NO purple pill!)
class HomeActivity::RailButton : public brls::Box {
public:
    RailButton(NavIcon icon, std::string label, bool active,
               std::function<void()> onClick,
               std::function<void(bool)> onFocusChanged)
        : brls::Box(brls::Axis::ROW),
          icon_(icon),
          label_(std::move(label)),
          active_(active),
          onClick_(std::move(onClick)),
          onFocusChanged_(std::move(onFocusChanged)) {
        setFocusable(true);
        setHideHighlight(true);
        setWidthPercentage(100);
        setHeight(48);
        setMargins(3, 0, 3, 0);

        registerClickAction([this](brls::View*) {
            if (onClick_) onClick_();
            return true;
        });
    }

    void setActive(bool a) { active_ = a; }
    void setExpanded(bool e) { expanded_ = e; }
    void setLabel(std::string l) { label_ = std::move(l); }
    bool isFocused() const { return focused_; }

    void onFocusGained() override {
        brls::Box::onFocusGained();
        focused_ = true;
        if (onFocusChanged_) onFocusChanged_(true);
    }

    void onFocusLost() override {
        brls::Box::onFocusLost();
        focused_ = false;
        if (onFocusChanged_) onFocusChanged_(false);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)style;
        (void)ctx;
        nvgSave(vg);

        float cy     = y + height * 0.5f;
        // Dead-center horizontally on the exact kNavCollapsedW / 2 axis (aligned 1:1 with top Stremio mark!)
        float iconCx = x + kNavCollapsedW * 0.5f;

        // Exact stremio-theater .button-container.clear[focused] { background: hsla(0,0%,100%,0.1) }
        if (focused_) {
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x + 10.0f, y + 2.0f, width - 20.0f, height - 4.0f, 8.0f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, 34));
            nvgFill(vg);
        }

        bool filled = (focused_ || active_);
        float alpha = focused_ ? 0.96f : (active_ ? 0.90f : 0.48f);
        drawOfficialStremioIcon(vg, icon_, filled, iconCx, cy, 24.0f, alpha);

        NVGcolor icColor = filled ? colors::kWhite90 : colors::kTextMuted;
        if (expanded_ && width > 110.0f) {
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 17.5f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, icColor);
            nvgText(vg, x + 70.0f, cy + 1.0f, label_.c_str(), nullptr);
        }

        nvgRestore(vg);
    }

private:
    NavIcon icon_;
    std::string label_;
    bool active_   = false;
    bool focused_  = false;
    bool expanded_ = false;
    std::function<void()> onClick_;
    std::function<void(bool)> onFocusChanged_;
};

// 60 FPS Cinema Launch Intro Overlay:
// Seamlessly picks up from the static webOS splash.png (exact centered diamond @ 640,360 size 96 on #161523),
// blooms a violet aura + pulse ring, glides the logo left while revealing the crisp "Stremio" wordmark,
// and gracefully dissolves directly into the already-loaded Home board once background fetches finish!
class HomeActivity::SplashIntroOverlay : public brls::Box {
public:
    explicit SplashIntroOverlay(std::function<bool()> isBoardReady)
        : brls::Box(brls::Axis::COLUMN),
          isBoardReady_(std::move(isBoardReady)),
          startTime_(std::chrono::steady_clock::now()) {
        setFocusable(false);
        setPositionType(brls::PositionType::ABSOLUTE);
        setPositionTop(0);
        setPositionLeft(0);
        setWidthPercentage(100);
        setHeightPercentage(100);
    }

    bool isDone() const { return done_; }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style, brls::FrameContext*) override {
        if (done_) return;

        auto now = std::chrono::steady_clock::now();
        float t  = std::chrono::duration<float>(now - startTime_).count();

        // Minimum cinematic beat = 1.65s; waits for background Home fetch up to 3.1s max so slow net still shows skeletons
        const bool ready = (isBoardReady_ && isBoardReady_());
        if (fadeStartSec_ < 0.0f && ((t >= 1.65f && ready) || t >= 3.10f)) {
            fadeStartSec_ = t;
        }

        float masterAlpha = 1.0f;
        float exitScale   = 1.0f;
        if (fadeStartSec_ >= 0.0f) {
            float fp = std::min(1.0f, std::max(0.0f, (t - fadeStartSec_) / 0.38f));
            float fe = 1.0f - std::pow(1.0f - fp, 3.0f);
            masterAlpha = 1.0f - fe;
            exitScale   = 1.0f + 0.035f * fe;
            if (fp >= 1.0f) {
                done_ = true;
                setVisibility(brls::Visibility::GONE);
                return;
            }
        }

        auto easeOutCubic = [](float p) {
            p = std::max(0.0f, std::min(1.0f, p));
            float inv = 1.0f - p;
            return 1.0f - inv * inv * inv;
        };

        const float cx0 = x + width * 0.5f;
        const float cy0 = y + height * 0.5f;

        nvgSave(vg);
        nvgGlobalAlpha(vg, masterAlpha);

        // 1. Solid Stremio Theater canvas matching webOS splash.png (#161523)
        nvgShapeAntiAlias(vg, 0);
        nvgBeginPath(vg);
        nvgRect(vg, x, y, width, height);
        nvgFillColor(vg, colors::kBgDeep);
        nvgFill(vg);

        // Apply subtle cinema zoom-out on dissolve
        if (exitScale != 1.0f) {
            nvgTranslate(vg, cx0, cy0);
            nvgScale(vg, exitScale, exitScale);
            nvgTranslate(vg, -cx0, -cy0);
        }

        nvgShapeAntiAlias(vg, 1);

        // 2. Soft breathing violet radial aura blooming behind the logo (0.05s -> 0.55s)
        float auraIn    = easeOutCubic((t - 0.04f) / 0.50f);
        float breathe   = 1.0f + 0.05f * std::sin(t * 3.2f);
        float slideP    = easeOutCubic((t - 0.38f) / 0.58f);
        float logoCx    = cx0 - 114.0f * slideP;
        float auraCx    = cx0 - 30.0f * slideP;

        if (auraIn > 0.005f) {
            NVGpaint halo = nvgRadialGradient(
                vg, auraCx, cy0, 12.0f, 260.0f * breathe,
                nvgRGBA(0x7B, 0x5B, 0xF5, static_cast<unsigned char>(62.0f * auraIn)),
                nvgRGBA(0x7B, 0x5B, 0xF5, 0));
            nvgBeginPath(vg);
            nvgCircle(vg, auraCx, cy0, 260.0f * breathe);
            nvgFillPaint(vg, halo);
            nvgFill(vg);
        }

        // 3. Expanding energy pulse ring on awakening (0.08s -> 0.65s)
        if (t >= 0.08f && t <= 0.70f) {
            float rp    = easeOutCubic((t - 0.08f) / 0.58f);
            float ringR = 46.0f + 68.0f * rp;
            float ringA = (1.0f - rp) * 0.58f;
            nvgBeginPath(vg);
            nvgCircle(vg, logoCx, cy0, ringR);
            nvgStrokeColor(vg, nvgRGBA(0x9E, 0x82, 0xFF, static_cast<unsigned char>(255.0f * ringA)));
            nvgStrokeWidth(vg, 2.6f * (1.0f - 0.5f * rp));
            nvgStroke(vg);
        }

        // 4. Crisp "Stremio" wordmark sliding & unmasking smoothly from behind the diamond (0.42s -> 0.98s)
        float textP = easeOutCubic((t - 0.42f) / 0.54f);
        if (textP > 0.005f) {
            float textLeft = logoCx + 58.0f;
            float revealW  = 290.0f * textP;
            float slideX   = (1.0f - textP) * -28.0f;
            nvgSave(vg);
            nvgIntersectScissor(vg, textLeft - 4.0f, cy0 - 52.0f, revealW, 104.0f);
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 58.0f);
            nvgTextLetterSpacing(vg, -1.2f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, static_cast<unsigned char>(245.0f * textP)));
            nvgText(vg, textLeft + slideX, cy0 + 2.0f, "Stremio", nullptr);
            nvgRestore(vg);
        }

        // 5. Animated Stremio diamond logo (starts at exact 96px @ center matching splash.png -> gentle elastic pop!)
        float popScale = 1.0f;
        if (t < 0.42f) {
            float pp = t / 0.42f;
            popScale = 1.0f + 0.10f * std::sin(pp * NVG_PI);
        }
        drawStremioLogoMark(vg, logoCx, cy0, 96.0f * popScale);

        // 6. Minimalist glowing violet loading hairline underneath while Home catalogs fetch in background
        float barIn = easeOutCubic((t - 0.65f) / 0.35f);
        if (barIn > 0.01f) {
            const float barW = 196.0f;
            const float barH = 3.0f;
            const float barX = cx0 - barW * 0.5f;
            const float barY = cy0 + 78.0f;

            nvgBeginPath(vg);
            nvgRoundedRect(vg, barX, barY, barW, barH, 1.5f);
            nvgFillColor(vg, nvgRGBA(255, 255, 255, static_cast<unsigned char>(28.0f * barIn)));
            nvgFill(vg);

            float fillFrac = ready ? 1.0f : std::min(0.86f, 0.20f + 0.66f * easeOutCubic((t - 0.65f) / 2.2f));
            float fillW    = barW * fillFrac;
            NVGpaint barGrad = nvgLinearGradient(vg, barX, barY, barX + fillW, barY,
                                                 nvgRGBA(0x52, 0x36, 0xC8, static_cast<unsigned char>(240.0f * barIn)),
                                                 nvgRGBA(0xA4, 0x8B, 0xFF, static_cast<unsigned char>(255.0f * barIn)));
            nvgBeginPath(vg);
            nvgRoundedRect(vg, barX, barY, fillW, barH, 1.5f);
            nvgFillPaint(vg, barGrad);
            nvgFill(vg);
        }

        nvgRestore(vg);
    }

private:
    std::function<bool()> isBoardReady_;
    std::chrono::steady_clock::time_point startTime_;
    float fadeStartSec_ = -1.0f;
    bool done_          = false;
};

namespace {

// Safe carousel container that invalidates its rowAlive token on destruction AND vertically culls
// completely off-screen rows (above vScroll top / below screen bottom) -> HUGE PowerVR 60fps boost!
class CarouselSectionBox : public brls::Box {
public:
    CarouselSectionBox() : brls::Box(brls::Axis::COLUMN) {}
    ~CarouselSectionBox() override { rowAlive->store(false); }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        float minY = 0.0f;
        if (auto* stack = getParent()) {
            if (auto* scroller = stack->getParent()) {
                minY = scroller->getY();
            }
        }
        // Skip entire row (label + HScrollingFrame + all 24 PosterCards + 2 CarouselNavArrows) when outside vScroll!
        if (y + height <= minY - 12.0f || y >= brls::Application::contentHeight + 12.0f) {
            return;
        }
        brls::Box::draw(vg, x, y, width, height, style, ctx);
    }

    std::shared_ptr<std::atomic<bool>> rowAlive = std::make_shared<std::atomic<bool>>(true);
};

// Exact stremio-theater .meta-row-container (muted 20.5px title + horizontal pure poster scroller)
// Left padding = 14px so the first focused card's 1.06x scale + 3.4px white outline is NEVER clipped!
// Supports React-Native FlatList style onEndReached lazy pagination (skip=N) when addonBaseUrl is set!
brls::Box* buildPosterCarousel(const std::string& title,
                               const std::vector<MetaItem>& items,
                               std::function<void(const MetaItem&)> onFocus,
                               std::function<void(const MetaItem&)> onSelect,
                               std::shared_ptr<std::atomic<bool>> alive = nullptr,
                               const std::string& addonBaseUrl = "",
                               const std::string& type = "",
                               const std::string& catalogId = "",
                               std::function<void(const MetaItem&)> onContext = nullptr,
                               const std::string& extraPrefix = "",
                               std::function<void(const std::vector<MetaItem>&)> onPrefetch = nullptr) {
    auto* section = new CarouselSectionBox();
    auto rowAlive = section->rowAlive;
    section->setWidthPercentage(100);
    section->setHeight(284);
    section->setMargins(0, 0, 10, 0);

    auto* hdr = new brls::Label();
    hdr->setText(title);
    hdr->setFontSize(20.5f);
    hdr->setTextColor(colors::kTextRowTitle); // exact hsla(0,0%,90%,0.5) from app.css!
    hdr->setMargins(0, 0, 4, 14);
    section->addView(hdr);

    auto* carouselWrap = new brls::Box(brls::Axis::ROW);
    carouselWrap->setWidthPercentage(100);
    carouselWrap->setHeight(252);

    auto* hscroll = new brls::HScrollingFrame();
    hscroll->setWidthPercentage(100);
    hscroll->setHeight(252); // 219px poster + full 1.06x vertical focus headroom
    hscroll->setScrollingIndicatorVisible(false);
    hscroll->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);

    auto* rowContent = new brls::Box(brls::Axis::ROW);
    rowContent->setPadding(10, 48, 10, 14);
    rowContent->setAlignItems(brls::AlignItems::CENTER);

    struct PagState {
        size_t loadedCount = 0;
        bool loading       = false;
        bool hasMore       = true;
        std::vector<MetaItem> allItems;
        std::vector<brls::View*> tailSkeletons;
    };
    auto pag = std::make_shared<PagState>();
    pag->loadedCount = items.size();
    pag->allItems    = items;
    pag->hasMore     = (!addonBaseUrl.empty() && !catalogId.empty() && items.size() >= 18);

    // Helper that appends items and hooks onEndReached pagination when focusing or arrow-scrolling near the tail
    auto appendCards = std::make_shared<std::function<void(const std::vector<MetaItem>&, size_t)>>();
    auto maybeLoadMore = [alive, rowAlive, rowContent, addonBaseUrl, type, catalogId, extraPrefix, pag, appendCards](size_t cardIdx) {
        if (pag->hasMore && !pag->loading && alive && alive->load() && rowAlive->load() &&
            cardIdx + 5 >= pag->loadedCount && pag->loadedCount < 120) {
            pag->loading = true;
            // Append 2 trailing shimmer cards so the user sees smooth pagination loading!
            for (int k = 0; k < 2; ++k) {
                auto* sk = new SkeletonRectView(148.0f, 219.0f, 6.0f, 0.10f * static_cast<float>(k));
                sk->setMargins(10, 18, 10, 0);
                rowContent->addView(sk);
                pag->tailSkeletons.push_back(sk);
            }
            size_t skip  = pag->loadedCount;
            HttpClient::postTask([alive, rowAlive, rowContent, addonBaseUrl, type, catalogId, extraPrefix, pag, skip, appendCards]() {
                std::string extra = extraPrefix.empty()
                                        ? ("skip=" + std::to_string(skip))
                                        : (extraPrefix + "&skip=" + std::to_string(skip));
                auto next = StremioClient::instance().fetchCatalog(addonBaseUrl, type, catalogId, extra);
                brls::sync([alive, rowAlive, rowContent, pag, next, appendCards]() {
                    if (!alive->load() || !rowAlive->load()) return;
                    for (auto* sk : pag->tailSkeletons) {
                        rowContent->removeView(sk);
                    }
                    pag->tailSkeletons.clear();
                    pag->loading = false;
                    if (next.empty()) {
                        pag->hasMore = false;
                        return;
                    }
                    size_t prevCount = pag->loadedCount;
                    pag->loadedCount += next.size();
                    pag->allItems.insert(pag->allItems.end(), next.begin(), next.end());
                    if (next.size() < 16) pag->hasMore = false;
                    (*appendCards)(next, prevCount);
                });
            });
        }
    };

    *appendCards = [rowContent, onFocus, onSelect, onContext, onPrefetch, pag, maybeLoadMore](
                       const std::vector<MetaItem>& batch, size_t startIdx) {
        for (size_t i = 0; i < batch.size(); ++i) {
            size_t cardIdx = startIdx + i;
            auto wrappedFocus = [onFocus, onPrefetch, pag, maybeLoadMore, cardIdx](const MetaItem& m) {
                if (onFocus) onFocus(m);
                // Pass next title (i+1) + next 2 poster previews (+3, +4) to HomeActivity's 150ms debounced prefetcher!
                if (onPrefetch && !pag->allItems.empty()) {
                    std::vector<MetaItem> nextItems;
                    nextItems.reserve(3);
                    if (cardIdx + 1 < pag->allItems.size()) nextItems.push_back(pag->allItems[cardIdx + 1]);
                    if (cardIdx + 3 < pag->allItems.size()) nextItems.push_back(pag->allItems[cardIdx + 3]);
                    if (cardIdx + 4 < pag->allItems.size()) nextItems.push_back(pag->allItems[cardIdx + 4]);
                    if (!nextItems.empty()) onPrefetch(nextItems);
                }
                maybeLoadMore(cardIdx);
            };
            rowContent->addView(new PosterCard(batch[i], wrappedFocus, onSelect, CardStyle::POSTER, onContext));
        }
    };

    (*appendCards)(items, 0);

    hscroll->setContentView(rowContent);
    carouselWrap->addView(hscroll);
    // Sleek Magic Remote cursor left/right arrows (non-focusable -> zero D-pad interference!)
    carouselWrap->addView(new CarouselNavArrow(hscroll, rowContent, false, 664.0f));
    carouselWrap->addView(new CarouselNavArrow(hscroll, rowContent, true, 664.0f, [maybeLoadMore](float targetX) {
        size_t approxIdx = static_cast<size_t>(std::max(0.0f, targetX) / 166.0f) + 6;
        maybeLoadMore(approxIdx);
    }));
    section->addView(carouselWrap);
    return section;
}

} // namespace

static std::atomic<bool> gNeedsBoardRefresh{false};
static std::mutex gPendingSearchMtx;
static std::string gPendingSearchQuery;
static std::mutex gHomeStateMtx;
static HomeActivity* gHomePtr = nullptr;
static HomeStateSnapshot gHomeState;

static std::string tabToName(int t) {
    switch (t) {
        case 0: return "search";
        case 1: return "home";
        case 2: return "movies";
        case 3: return "series";
        case 4: return "discover";
        case 5: return "library";
        case 6: return "addons";
        case 7: return "settings";
        default: return "home";
    }
}

void HomeActivity::requestBoardRefresh() {
    gNeedsBoardRefresh.store(true);
}

HomeStateSnapshot HomeActivity::getStateSnapshot() {
    std::lock_guard<std::mutex> lock(gHomeStateMtx);
    return gHomeState;
}

void HomeActivity::openSearchForQuery(const std::string& query) {
    if (query.empty()) return;
    brls::sync([query]() {
        bool popped = false;
        while (brls::Application::popActivity(brls::TransitionAnimation::NONE)) {
            popped = true;
        }
        HomeActivity* home = nullptr;
        {
            std::lock_guard<std::mutex> lock(gHomeStateMtx);
            home = gHomePtr;
        }
        if (home) {
            home->closeOverlayModal();
            home->searchQuery_ = query;
            home->switchTab(Tab::SEARCH);
            home->setSidebarExpanded(false);
            home->runSearchAsync(query);
        } else if (!popped) {
            std::lock_guard<std::mutex> lock(gPendingSearchMtx);
            gPendingSearchQuery = query;
        }
    });
}

void HomeActivity::navigateToTab(const std::string& tabName) {
    brls::sync([tabName]() {
        while (brls::Application::popActivity(brls::TransitionAnimation::NONE)) {
        }
        HomeActivity* home = nullptr;
        {
            std::lock_guard<std::mutex> lock(gHomeStateMtx);
            home = gHomePtr;
        }
        if (!home) return;
        home->closeOverlayModal();
        Tab target = Tab::HOME;
        if (tabName == "search")        target = Tab::SEARCH;
        else if (tabName == "movies")   target = Tab::MOVIES;
        else if (tabName == "series")   target = Tab::SERIES;
        else if (tabName == "discover") target = Tab::DISCOVER;
        else if (tabName == "library")  target = Tab::LIBRARY;
        else if (tabName == "addons")   target = Tab::ADDONS;
        else if (tabName == "settings") target = Tab::SETTINGS;
        home->switchTab(target);
        home->setSidebarExpanded(false);
    });
}

void HomeActivity::openMetaDirect(const MetaItem& item, bool forceStreams,
                                  const std::string& videoId,
                                  const std::string& heading,
                                  const std::string& desc) {
    brls::sync([item, forceStreams, videoId, heading, desc]() {
        while (brls::Application::popActivity(brls::TransitionAnimation::NONE)) {
        }
        HomeActivity* home = nullptr;
        {
            std::lock_guard<std::mutex> lock(gHomeStateMtx);
            home = gHomePtr;
        }
        if (home) home->closeOverlayModal();
        if (forceStreams || item.type == "movie") {
            std::string vid = videoId.empty() ? item.id : videoId;
            brls::Application::pushActivity(new StreamsActivity(item, vid, heading, desc));
        } else {
            brls::Application::pushActivity(new DetailActivity(item));
        }
    });
}

void HomeActivity::playStreamDirect(const MetaItem& item, const std::string& videoId, const StreamItem& stream) {
    brls::sync([item, videoId, stream]() {
        while (brls::Application::popActivity(brls::TransitionAnimation::NONE)) {
        }
        HomeActivity* home = nullptr;
        {
            std::lock_guard<std::mutex> lock(gHomeStateMtx);
            home = gHomePtr;
        }
        if (home) home->closeOverlayModal();
        brls::Application::pushActivity(new PlayerActivity(item, videoId, stream));
    });
}

void HomeActivity::navigateBack() {
    brls::sync([]() {
        if (!brls::Application::popActivity()) {
            HomeActivity* home = nullptr;
            {
                std::lock_guard<std::mutex> lock(gHomeStateMtx);
                home = gHomePtr;
            }
            if (home) {
                if (home->modalOpen_) home->closeOverlayModal();
                else if (home->activeTab_ != Tab::HOME) home->switchTab(Tab::HOME);
            }
        }
    });
}

HomeActivity::HomeActivity() {
    std::lock_guard<std::mutex> lock(gHomeStateMtx);
    gHomePtr = this;
}

HomeActivity::~HomeActivity() {
    alive_->store(false);
    qrPolling_.store(false);
    std::lock_guard<std::mutex> lock(gHomeStateMtx);
    if (gHomePtr == this) gHomePtr = nullptr;
}

void HomeActivity::willAppear(bool resetState) {
    brls::Activity::willAppear(resetState);
    handleResumeUpdates();
}

void HomeActivity::onResume() {
    brls::Activity::onResume();
    handleResumeUpdates();
}

void HomeActivity::handleResumeUpdates() {
    std::string pendingSearch;
    {
        std::lock_guard<std::mutex> lock(gPendingSearchMtx);
        if (!gPendingSearchQuery.empty()) {
            pendingSearch = std::move(gPendingSearchQuery);
            gPendingSearchQuery.clear();
        }
    }
    if (!pendingSearch.empty()) {
        searchQuery_ = pendingSearch;
        switchTab(Tab::SEARCH);
        setSidebarExpanded(false);
        runSearchAsync(searchQuery_);
        return;
    }

    if (gNeedsBoardRefresh.exchange(false)) {
        // Refresh Continue Watching row immediately from updated local cache after Player exit!
        auto cw = StremioClient::instance().continueWatching();
        if (!boardRows_.empty() && boardRows_[0].id == "continue_watching") {
            if (cw.empty()) boardRows_.erase(boardRows_.begin());
            else boardRows_[0].items = cw;
        } else if (!cw.empty()) {
            boardRows_.insert(boardRows_.begin(),
                              {"continue_watching", tr("CONTINUE_WATCHING", "Continue Watching"), "mixed", cw, "", ""});
        }
        // Keep Movies & Series Continue Watching rows fresh too
        auto refreshTypeCw = [&cw](std::vector<CatalogRow>& rows, const std::string& type) {
            if (rows.empty()) return;
            std::vector<MetaItem> filtered;
            for (const auto& m : cw) if (m.type == type) filtered.push_back(m);
            if (rows[0].id == "continue_watching") {
                if (filtered.empty()) rows.erase(rows.begin());
                else rows[0].items = std::move(filtered);
            } else if (!filtered.empty()) {
                rows.insert(rows.begin(),
                            {"continue_watching", tr("CONTINUE_WATCHING", "Continue Watching"), type, std::move(filtered), "", ""});
            }
        };
        refreshTypeCw(moviesRows_, "movie");
        refreshTypeCw(seriesRows_, "series");

        if (activeTab_ == Tab::HOME) renderBoardRows(boardRows_, true);
        else if (activeTab_ == Tab::MOVIES) renderTypeBoardView("movie");
        else if (activeTab_ == Tab::SERIES) renderTypeBoardView("series");
        else if (activeTab_ == Tab::LIBRARY) renderLibraryView();
    }
}

void HomeActivity::setSidebarExpanded(bool expanded) {
    if (railExpanded_ == expanded) return;
    railExpanded_ = expanded;
    if (railBox_) railBox_->setExpanded(expanded);
    if (canvas_) canvas_->setDimOverlay(expanded);
    for (auto* b : railBtns_) {
        b->setExpanded(expanded);
    }
}

void HomeActivity::clearContentHostSafely() {
    if (!contentHost_) return;
    // CRITICAL Borealis safety: NEVER delete a view tree that currently owns Application::currentFocus!
    // Move focus to the active sidebar RailButton first so currentFocus NEVER dangles on clearViews()!
    brls::View* cur = brls::Application::getCurrentFocus();
    bool focusOnRail = false;
    for (auto* b : railBtns_) {
        if (b == cur) {
            focusOnRail = true;
            break;
        }
    }
    if (!focusOnRail && !railBtns_.empty()) {
        size_t idx = static_cast<size_t>(activeTab_);
        brls::View* safeTarget = (idx < railBtns_.size()) ? railBtns_[idx] : railBtns_[0];
        // Suppress sidebar auto-expand during internal focus parking while rebuilding content!
        suppressRailFocus_ = true;
        brls::Application::giveFocus(safeTarget);
        suppressRailFocus_ = false;
    }
    contentHost_->clearViews();
    boardGen_++;
}

brls::View* HomeActivity::createContentView() {
    canvas_ = new HeroCanvas();

    // ── Main Content Host (starts at x = kNavCollapsedW, NEVER shifts when sidebar expands!) ──
    auto* rightWrap = new brls::Box(brls::Axis::COLUMN);
    rightWrap->setGrow(1.0f);
    rightWrap->setHeightPercentage(100);
    rightWrap->setPaddingLeft(kNavCollapsedW);

    perfLbl_ = new brls::Label();
    perfLbl_->setText("60 FPS");
    perfLbl_->setFontSize(11);
    perfLbl_->setTextColor(nvgRGBA(0xFF, 0xFF, 0xFF, 75));
    perfLbl_->setPositionType(brls::PositionType::ABSOLUTE);
    perfLbl_->setPositionTop(10);
    perfLbl_->setPositionRight(18);
    perfLbl_->setVisibility(AppSettings::instance().get().showFpsHud
                                ? brls::Visibility::VISIBLE
                                : brls::Visibility::GONE);
    rightWrap->addView(perfLbl_);

    contentHost_ = new brls::Box(brls::Axis::COLUMN);
    contentHost_->setGrow(1.0f);
    contentHost_->setWidthPercentage(100);
    contentHost_->setHeightPercentage(100);
    rightWrap->addView(contentHost_);

    canvas_->addView(rightWrap);

    // ── Floating Overlay Sidebar (added AFTER rightWrap so it draws cleanly ON TOP!) ──
    railBox_ = new SidebarOverlay();

    auto onRailFocus = [this](bool gained) {
        if (suppressRailFocus_) return;
        if (gained) {
            setSidebarExpanded(true);
        } else {
            auto alive = alive_;
            brls::sync([this, alive]() {
                if (!alive->load()) return;
                bool anyFocused = false;
                for (auto* b : railBtns_) {
                    if (b->isFocused()) {
                        anyFocused = true;
                        break;
                    }
                }
                if (!anyFocused) setSidebarExpanded(false);
            });
        }
    };

    struct RailSpec {
        NavIcon icon;
        std::string label;
        Tab tab;
    };
    const std::vector<RailSpec> specs = {
        {NavIcon::SEARCH,   tr("STREMIO_TV_NAV_SEARCH", "Search"),     Tab::SEARCH},
        {NavIcon::HOME,     tr("STREMIO_TV_NAV_HOME", "Home"),         Tab::HOME},
        {NavIcon::MOVIES,   tr("STREMIO_TV_NAV_MOVIES", "Movies"),     Tab::MOVIES},
        {NavIcon::SERIES,   tr("STREMIO_TV_NAV_SERIES", "Series"),     Tab::SERIES},
        {NavIcon::DISCOVER, tr("STREMIO_TV_NAV_DISCOVER", "Discover"), Tab::DISCOVER},
        {NavIcon::LIBRARY,  tr("STREMIO_TV_NAV_LIBRARY", "Library"),   Tab::LIBRARY},
        {NavIcon::ADDONS,   tr("STREMIO_TV_NAV_ADDONS", "Addons"),     Tab::ADDONS},
        {NavIcon::SETTINGS, tr("STREMIO_TV_NAV_SETTINGS", "Settings"), Tab::SETTINGS},
    };

    for (const auto& s : specs) {
        auto tab = s.tab;
        auto* btn = new RailButton(
            s.icon, s.label, tab == Tab::HOME,
            [this, tab]() {
                switchTab(tab);
                setSidebarExpanded(false);
                if (contentHost_) {
                    if (auto* def = contentHost_->getDefaultFocus()) {
                        brls::Application::giveFocus(def);
                    }
                }
            },
            onRailFocus);
        railBtns_.push_back(btn);
        railBox_->addView(btn);
    }

    canvas_->addView(railBox_);

    // ── Reusable Full-Screen Modal Overlay (Context Menus, Addon QR/Details, Text Prompts) ──
    modalOverlay_ = new brls::Box(brls::Axis::COLUMN);
    modalOverlay_->setPositionType(brls::PositionType::ABSOLUTE);
    modalOverlay_->setPositionTop(0);
    modalOverlay_->setPositionLeft(0);
    modalOverlay_->setWidthPercentage(100);
    modalOverlay_->setHeightPercentage(100);
    modalOverlay_->setJustifyContent(brls::JustifyContent::CENTER);
    modalOverlay_->setAlignItems(brls::AlignItems::CENTER);
    modalOverlay_->setBackgroundColor(nvgRGBA(10, 10, 18, 220));
    modalOverlay_->setVisibility(brls::Visibility::GONE);
    canvas_->addView(modalOverlay_);

    // ── Seamless 60 FPS Launch Intro Overlay (plays while syncCloudAccount + fetchHomeBoard run in bg!) ──
    splashBox_ = new SplashIntroOverlay([this]() { return !boardLoading_ && !boardRows_.empty(); });
    canvas_->addView(splashBox_);

    // Wire bulletproof D-Pad LEFT (content -> active sidebar button) and RIGHT (sidebar -> content)
    canvas_->setNavTargets(
        rightWrap,
        railBox_,
        [this]() -> brls::View* {
            size_t idx = static_cast<size_t>(activeTab_);
            if (idx < railBtns_.size()) return railBtns_[idx];
            return railBtns_.empty() ? nullptr : railBtns_[0];
        },
        [this]() -> brls::View* {
            return contentHost_ ? contentHost_->getDefaultFocus() : nullptr;
        });

    // Back button: close modal -> collapse sidebar -> return HOME -> quit
    canvas_->registerAction("Back", brls::BUTTON_B, [this](brls::View*) {
        if (modalOpen_) {
            closeOverlayModal();
            return true;
        }
        if (railExpanded_) {
            if (contentHost_) {
                if (auto* def = contentHost_->getDefaultFocus()) {
                    brls::Application::giveFocus(def);
                }
            }
            setSidebarExpanded(false);
            return true;
        }
        if (activeTab_ != Tab::HOME) {
            switchTab(Tab::HOME);
            return true;
        }
        brls::Application::quit();
        return true;
    });

    brls::Application::getRunLoopEvent()->subscribe([this]() {
        if (!alive_->load()) return;
        fpsFrames_++;
        if (canvas_) drawMsAccum_ += canvas_->lastDrawMs();
        auto now = std::chrono::steady_clock::now();
        auto ms  = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFpsTick_).count();
        if (ms >= 1000 && perfLbl_) {
            bool showHud = AppSettings::instance().showFpsHudFast();
            perfLbl_->setVisibility(showHud ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
            if (showHud) {
                int fps      = static_cast<int>(std::round((fpsFrames_ * 1000.0) / static_cast<double>(ms)));
                double avgMs = fpsFrames_ > 0 ? (drawMsAccum_ / fpsFrames_) : 0.0;
                double totMs = fpsFrames_ > 0 ? (static_cast<double>(ms) / fpsFrames_) : 0.0;
                size_t gpuMb = ImageCache::instance().currentGpuBytes() / (1024 * 1024);
                char buf[112];
                std::snprintf(buf, sizeof(buf), "%d FPS  •  %ux%u  •  CPU %.1fms  •  Frame %.1fms  •  GPU %zuMB",
                              fps, brls::Application::windowWidth, brls::Application::windowHeight, avgMs, totMs, gpuMb);
                perfLbl_->setText(buf);
            }
            fpsFrames_   = 0;
            drawMsAccum_ = 0.0;
            lastFpsTick_ = now;
        }

        if (activeTab_ == Tab::HOME && canvas_ && heroTitle_) {
            bool hasLogo = canvas_->hasLoadedLogo();
            heroTitle_->setVisibility(hasLogo ? brls::Visibility::INVISIBLE : brls::Visibility::VISIBLE);
        }

        // Fire debounced next-title prefetch 150ms after focus settles (zero wasted downloads during fast scroll!)
        if (hasPendingPrefetch_ && now >= pendingPrefetchAt_) {
            hasPendingPrefetch_ = false;
            if (!pendingPrefetchItem_.id.empty()) {
                prefetchHeroItems({pendingPrefetchItem_}, 1, true);
            }
            for (const auto& pUrl : pendingPrefetchPosters_) {
                if (!pUrl.empty()) ImageCache::instance().getOrRequest(pUrl, 236, 350);
            }
            pendingPrefetchPosters_.clear();
        }

        // Auto-rotate Home Spotlight (Holofote) every 7 seconds while Spotlight row is active!
        if (activeTab_ == Tab::HOME && spotlightActive_ && !modalOpen_ && !railExpanded_ &&
            spotlightItems_.size() > 1 && AppSettings::instance().showSpotlightFast()) {
            auto spotMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastSpotlightTick_).count();
            if (spotMs >= 7000) {
                lastSpotlightTick_ = now;
                spotlightIdx_      = (spotlightIdx_ + 1) % spotlightItems_.size();
                if (spotlightTitleLbl_) {
                    spotlightTitleLbl_->setText(spotlightItems_[spotlightIdx_].name);
                }
                updateHeroItem(spotlightItems_[spotlightIdx_]);
                size_t nextSpot = (spotlightIdx_ + 1) % spotlightItems_.size();
                prefetchHeroItems({spotlightItems_[nextSpot]}, 1, true);
            }
        }
    });

    switchTab(Tab::HOME);
    loadBoardAsync(StremioClient::instance().isLoggedIn());
    return canvas_;
}

void HomeActivity::switchTab(Tab tab) {
    activeTab_ = tab;
    {
        std::lock_guard<std::mutex> lock(gHomeStateMtx);
        gHomeState.tab = tabToName(static_cast<int>(tab));
    }
    qrPolling_.store(false);

    for (size_t i = 0; i < railBtns_.size(); ++i) {
        railBtns_[i]->setActive(static_cast<size_t>(tab) == i);
    }

    if (canvas_) {
        canvas_->setShowHeroArt(tab == Tab::HOME || tab == Tab::MOVIES || tab == Tab::SERIES ||
                                tab == Tab::DISCOVER || tab == Tab::LIBRARY || tab == Tab::SEARCH);
    }

    switch (tab) {
        case Tab::HOME:
            renderBoardRows(boardRows_, true);
            break;
        case Tab::MOVIES:
            renderTypeBoardView("movie");
            break;
        case Tab::SERIES:
            renderTypeBoardView("series");
            break;
        case Tab::SEARCH:
            renderSearchView();
            break;
        case Tab::DISCOVER:
            renderDiscoverView();
            break;
        case Tab::LIBRARY:
            renderLibraryView();
            break;
        case Tab::ADDONS:
            renderAddonsView();
            break;
        case Tab::SETTINGS:
            renderSettingsView();
            break;
    }
}

void HomeActivity::loadBoardAsync(bool syncAccountFirst) {
    if (boardLoading_) return;
    boardLoading_ = true;
    auto alive = alive_;

    std::thread([this, alive, syncAccountFirst]() {
        if (syncAccountFirst) {
            StremioClient::instance().syncCloudAccount();
        }
        auto rows = StremioClient::instance().fetchHomeBoard();
        brls::sync([this, alive, rows, syncAccountFirst]() {
            if (!alive->load()) return;
            boardLoading_ = false;
            if (syncAccountFirst) {
                heroMetaCache_.clear();
                moviesRows_.clear();
                seriesRows_.clear();
            }
            boardRows_    = rows;
            if (activeTab_ == Tab::HOME) {
                renderBoardRows(boardRows_, true);
            }
        });
    }).detach();
}

void HomeActivity::updateHeroItem(const MetaItem& item) {
    activeHeroId_ = item.id;

    // Check if we already enriched this Continue Watching / Library item with full addon metadata
    const MetaItem* display = &item;
    auto it = heroMetaCache_.find(item.id);
    if (it != heroMetaCache_.end()) {
        display = &it->second;
    }

    // Continue Watching, Library, or Cinemeta items when user has TMDB PT-BR installed -> enrich & localize once!
    const bool needsMeta = (!item.id.empty() &&
                            (item.description.empty() || item.imdbRating.empty() || item.releaseInfo.empty() ||
                             (!item.fromCustomAddon && StremioClient::instance().hasCustomMetaAddon())));
    const bool alreadyInFlight = (heroMetaInFlight_.count(item.id) > 0);
    const bool willFetch       = (display == &item && needsMeta && !alreadyInFlight);
    const bool isFetchingNow   = (willFetch || alreadyInFlight);

    if (canvas_) canvas_->setHeroMeta(*display, isFetchingNow);
    {
        std::lock_guard<std::mutex> lock(gHomeStateMtx);
        gHomeState.hero = *display;
    }
    if (heroTitle_) heroTitle_->setText(display->name);
    if (heroDesc_) {
        std::string d = display->description;
        if (d.size() > 210) d = d.substr(0, 207) + "...";
        heroDesc_->setText(d);
    }

    if (willFetch) {
        // Pre-seed cache with current item and mark in-flight so Hero shimmer stays active until fetch finishes!
        heroMetaCache_[item.id] = item;
        heroMetaInFlight_.insert(item.id);
        auto alive    = alive_;
        MetaItem copy = item;
        HttpClient::postTask([this, alive, copy]() {
            MetaItem enriched = StremioClient::instance().fetchMeta(copy.type, copy.id, &copy);
            brls::sync([this, alive, enriched]() {
                if (!alive->load()) return;
                heroMetaInFlight_.erase(enriched.id);
                heroMetaCache_[enriched.id] = enriched;
                if (activeHeroId_ == enriched.id) {
                    if (canvas_) {
                        canvas_->setHeroMeta(enriched, false);
                    }
                    if (heroTitle_) heroTitle_->setText(enriched.name);
                    if (heroDesc_) {
                        std::string d = enriched.description;
                        if (d.size() > 210) d = d.substr(0, 207) + "...";
                        heroDesc_->setText(d);
                    }
                }
            });
        });
    }
}

void HomeActivity::prefetchHeroItems(const std::vector<MetaItem>& items, size_t maxCount, bool warmArt) {
    const bool hasCustomMeta = StremioClient::instance().hasCustomMetaAddon();
    size_t dispatched = 0;

    for (const auto& item : items) {
        if (dispatched >= maxCount) break;
        if (item.id.empty()) continue;

        const bool needsMeta = (item.description.empty() || item.imdbRating.empty() || item.releaseInfo.empty() ||
                                (!item.fromCustomAddon && hasCustomMeta));
        if (!needsMeta) {
            // Item already has full TMDB metadata -> just warm its HD logo + hero backdrop in GPU cache!
            if (warmArt && dispatched < 3) {
                if (!item.logo.empty()) ImageCache::instance().getOrRequest(item.logo, 520, 140);
                if (!item.background.empty()) ImageCache::instance().getOrRequest(item.background, 960, 456, true);
            }
            dispatched++;
            continue;
        }
        auto cacheIt = heroMetaCache_.find(item.id);
        if (cacheIt != heroMetaCache_.end() || heroMetaInFlight_.count(item.id)) {
            // Already cached (and not in-flight): still warm its HD logo + hero backdrop in GPU cache (O(1) hit if present)!
            if (warmArt && dispatched < 3 && cacheIt != heroMetaCache_.end() && !heroMetaInFlight_.count(item.id)) {
                std::string lg = cacheIt->second.bestLogo();
                std::string bg = cacheIt->second.bestBackdrop();
                if (!lg.empty()) ImageCache::instance().getOrRequest(lg, 520, 140);
                if (!bg.empty()) ImageCache::instance().getOrRequest(bg, 960, 456, true);
            }
            dispatched++;
            continue;
        }

        heroMetaCache_[item.id] = item;
        heroMetaInFlight_.insert(item.id);
        bool doWarmArt = (warmArt && dispatched < 3);
        dispatched++;

        auto alive    = alive_;
        MetaItem copy = item;
        HttpClient::postTask([this, alive, copy, doWarmArt]() {
            MetaItem enriched = StremioClient::instance().fetchMeta(copy.type, copy.id, &copy);
            brls::sync([this, alive, enriched, doWarmArt]() {
                if (!alive->load()) return;
                heroMetaInFlight_.erase(enriched.id);
                heroMetaCache_[enriched.id] = enriched;
                if (doWarmArt) {
                    std::string lg = enriched.bestLogo();
                    std::string bg = enriched.bestBackdrop();
                    if (!lg.empty()) ImageCache::instance().getOrRequest(lg, 520, 140);
                    if (!bg.empty()) ImageCache::instance().getOrRequest(bg, 960, 456, true);
                }
                if (activeHeroId_ == enriched.id) {
                    if (canvas_) canvas_->setHeroMeta(enriched, false);
                    if (heroTitle_) heroTitle_->setText(enriched.name);
                    if (heroDesc_) {
                        std::string d = enriched.description;
                        if (d.size() > 210) d = d.substr(0, 207) + "...";
                        heroDesc_->setText(d);
                    }
                }
            });
        });
    }
}

void HomeActivity::openDetail(const MetaItem& item) {
    // Reuse already-enriched Hero metadata from cache so Detail/Streams open immediately with zero metadata flash!
    const MetaItem* useItem = &item;
    auto it = heroMetaCache_.find(item.id);
    if (it != heroMetaCache_.end() && heroMetaInFlight_.count(item.id) == 0) {
        useItem = &it->second;
    }
    // Exact official stremio-theater flow: Movies open Streams directly; Series open Episodes (Videos) first!
    if (useItem->type == "movie") {
        brls::Application::pushActivity(new StreamsActivity(*useItem, useItem->id));
    } else {
        brls::Application::pushActivity(new DetailActivity(*useItem));
    }
}

void HomeActivity::loadTypeBoardAsync(const std::string& type) {
    bool isMovie = (type == "movie");
    bool& flag   = isMovie ? moviesLoading_ : seriesLoading_;
    if (flag) return;
    flag = true;
    auto alive = alive_;

    std::thread([this, alive, type, isMovie]() {
        auto rows = StremioClient::instance().fetchTypeBoard(type);
        brls::sync([this, alive, rows, type, isMovie]() {
            if (!alive->load()) return;
            if (isMovie) {
                moviesLoading_ = false;
                moviesRows_    = rows;
                if (activeTab_ == Tab::MOVIES) renderBoardRows(moviesRows_, false);
            } else {
                seriesLoading_ = false;
                seriesRows_    = rows;
                if (activeTab_ == Tab::SERIES) renderBoardRows(seriesRows_, false);
            }
        });
    }).detach();
}

void HomeActivity::renderTypeBoardView(const std::string& type) {
    bool isMovie = (type == "movie");
    const auto& cached = isMovie ? moviesRows_ : seriesRows_;
    renderBoardRows(cached, false);
    if (cached.empty()) {
        loadTypeBoardAsync(type);
    }
}

void HomeActivity::renderBoardRows(const std::vector<CatalogRow>& rows, bool enableSpotlight) {
    if (!contentHost_) return;
    clearContentHostSafely();
    uint64_t gen       = boardGen_;
    heroTitle_         = nullptr;
    heroDesc_          = nullptr;
    spotlightDotsView_ = nullptr;
    spotlightTitleLbl_ = nullptr;
    spotlightActive_   = false;

    // Collect up to 6 featured items for the dedicated Home Spotlight (Holofote) banner row
    const bool useSpotlight = enableSpotlight && AppSettings::instance().get().showSpotlight;
    if (useSpotlight) {
        spotlightItems_.clear();
        for (const auto& r : rows) {
            if (r.id == "continue_watching") continue;
            for (const auto& it : r.items) {
                if (it.id.empty()) continue;
                bool dup = false;
                for (const auto& ex : spotlightItems_) {
                    if (ex.id == it.id) { dup = true; break; }
                }
                if (dup) continue;
                spotlightItems_.push_back(it);
                if (spotlightItems_.size() >= 6) break;
            }
            if (spotlightItems_.size() >= 6) break;
        }
        if (spotlightIdx_ >= spotlightItems_.size()) spotlightIdx_ = 0;
    } else {
        spotlightItems_.clear();
    }
    const bool showSpotRow = (useSpotlight && !spotlightItems_.empty());

    // ── Exact stremio-theater .home-meta-preview (100% pure Hero for the currently focused title!) ──
    auto* heroArea = new brls::Box(brls::Axis::COLUMN);
    heroArea->setWidthPercentage(100);
    heroArea->setHeight(224);
    heroArea->setPadding(136, 48, 8, 42);
    heroArea->setJustifyContent(brls::JustifyContent::FLEX_START);

    heroTitle_ = nullptr; // Title/Logo painted directly & crisply by HeroCanvas

    heroDesc_ = new brls::Label();
    heroDesc_->setFontSize(14.5f);
    heroDesc_->setTextColor(colors::kTextSecondary); // exact hsla(0,0%,100%,0.6)
    heroDesc_->setMaxWidth(620);
    heroDesc_->setMaxHeight(68);
    heroArea->addView(heroDesc_);

    contentHost_->addView(heroArea);

    // ── Exact stremio-theater .home-content rows ─────────────────────────
    auto* vScroll = new brls::ScrollingFrame();
    vScroll->setGrow(1.0f);
    vScroll->setWidthPercentage(100);
    vScroll->setScrollingIndicatorVisible(false);

    auto* stack = new brls::Box(brls::Axis::COLUMN);
    stack->setWidthPercentage(100);
    // 28px stack left + 14px rowContent left = 42px exact alignment with hero text!
    // Extra 280px bottom padding lets the last row snap cleanly to the top!
    stack->setPadding(4, 18, 280, 28);

    // ── Dedicated Holofote (Spotlight) Banner Row INSIDE vScroll (completely separate from movie Hero!) ──
    // Scrolls cleanly out of sight as soon as you browse down into Continue Watching / catalog rows!
    constexpr float kSpotRowHeight = 98.0f;
    brls::View* spotlightPlayBtn = nullptr;
    if (showSpotRow) {
        class SpotlightDotsView : public brls::View {
        public:
            SpotlightDotsView(size_t* idxPtr, size_t count)
                : idxPtr_(idxPtr), count_(count) {
                setWidth(static_cast<float>(count) * 18.0f + 16.0f);
                setHeight(24);
                setMargins(0, 0, 0, 10);
            }
            void draw(NVGcontext* vg, float x, float y, float width, float height,
                      brls::Style, brls::FrameContext*) override {
                (void)width;
                nvgSave(vg);
                nvgShapeAntiAlias(vg, 1);
                float cy = y + height * 0.5f;
                float cx = x + 4.0f;
                size_t cur = idxPtr_ ? *idxPtr_ : 0;
                for (size_t i = 0; i < count_; ++i) {
                    bool act = (i == cur);
                    float w  = act ? 22.0f : 7.0f;
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, cx, cy - 3.5f, w, 7.0f, 3.5f);
                    nvgFillColor(vg, act ? colors::kWhite : nvgRGBA(255, 255, 255, 85));
                    nvgFill(vg);
                    cx += w + 8.0f;
                }
                nvgRestore(vg);
            }
        private:
            size_t* idxPtr_ = nullptr;
            size_t count_   = 0;
        };

        auto* spotCard = new brls::Box(brls::Axis::ROW);
        spotCard->setWidthPercentage(100);
        spotCard->setHeight(76);
        spotCard->setMargins(4, 24, 18, 14);
        spotCard->setPadding(0, 20, 0, 22);
        spotCard->setCornerRadius(10);
        spotCard->setBackgroundColor(nvgRGBA(0xFF, 0xFF, 0xFF, 16));
        spotCard->setAlignItems(brls::AlignItems::CENTER);
        spotCard->setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);

        auto* leftInfo = new brls::Box(brls::Axis::COLUMN);
        leftInfo->setGrow(1.0f);
        leftInfo->setJustifyContent(brls::JustifyContent::CENTER);

        auto* badgeRow = new brls::Box(brls::Axis::ROW);
        badgeRow->setAlignItems(brls::AlignItems::CENTER);
        badgeRow->setMargins(0, 0, 3, 0);

        auto* tagLbl = new brls::Label();
        tagLbl->setText(tr("BOARD_SPOTLIGHT", "Spotlight"));
        tagLbl->setFontSize(12.5f);
        tagLbl->setTextColor(colors::kGreen);
        badgeRow->addView(tagLbl);

        if (spotlightItems_.size() > 1) {
            spotlightDotsView_ = new SpotlightDotsView(&spotlightIdx_, spotlightItems_.size());
            badgeRow->addView(spotlightDotsView_);
        }
        leftInfo->addView(badgeRow);

        spotlightTitleLbl_ = new brls::Label();
        spotlightTitleLbl_->setText(spotlightItems_[spotlightIdx_].name);
        spotlightTitleLbl_->setFontSize(18.0f);
        spotlightTitleLbl_->setTextColor(colors::kWhite90);
        spotlightTitleLbl_->setSingleLine(true);
        leftInfo->addView(spotlightTitleLbl_);
        spotCard->addView(leftInfo);

        auto* btnRow = new brls::Box(brls::Axis::ROW);
        btnRow->setAlignItems(brls::AlignItems::CENTER);

        auto onSpotFocus = [this, vScroll]() {
            if (spotlightItems_.empty()) return;
            spotlightActive_   = true;
            lastSpotlightTick_ = std::chrono::steady_clock::now();
            if (spotlightTitleLbl_) spotlightTitleLbl_->setText(spotlightItems_[spotlightIdx_].name);
            updateHeroItem(spotlightItems_[spotlightIdx_]);
            if (spotlightItems_.size() > 1) {
                size_t nextSpot = (spotlightIdx_ + 1) % spotlightItems_.size();
                prefetchHeroItems({spotlightItems_[nextSpot]}, 1, true);
            }
            if (!brls::Application::isPointerHoverFocusing()) {
                vScroll->setContentOffsetY(0.0f, true);
            }
        };

        auto* playBtn = new TheaterButton(
            "▶  " + tr("BOARD_SPOTLIGHT_WATCH", "Watch"), 142.0f, 40.0f, TheaterButton::Variant::GLASS,
            [this]() {
                if (!spotlightItems_.empty() && spotlightIdx_ < spotlightItems_.size()) {
                    openDetail(spotlightItems_[spotlightIdx_]);
                }
            });
        playBtn->getFocusEvent()->subscribe([onSpotFocus](brls::View*) { onSpotFocus(); });
        playBtn->setMargins(0, 10, 0, 0);
        spotlightPlayBtn = playBtn;
        btnRow->addView(playBtn);

        if (spotlightItems_.size() > 1) {
            auto* prevBtn = new TheaterButton(
                "‹", 40.0f, 40.0f, TheaterButton::Variant::SURFACE,
                [this]() {
                    if (spotlightItems_.empty()) return;
                    spotlightIdx_      = (spotlightIdx_ + spotlightItems_.size() - 1) % spotlightItems_.size();
                    spotlightActive_   = true;
                    lastSpotlightTick_ = std::chrono::steady_clock::now();
                    if (spotlightTitleLbl_) spotlightTitleLbl_->setText(spotlightItems_[spotlightIdx_].name);
                    updateHeroItem(spotlightItems_[spotlightIdx_]);
                });
            prevBtn->getFocusEvent()->subscribe([onSpotFocus](brls::View*) { onSpotFocus(); });
            prevBtn->setMargins(0, 8, 0, 0);
            btnRow->addView(prevBtn);

            auto* nextBtn = new TheaterButton(
                "›", 40.0f, 40.0f, TheaterButton::Variant::SURFACE,
                [this]() {
                    if (spotlightItems_.empty()) return;
                    spotlightIdx_      = (spotlightIdx_ + 1) % spotlightItems_.size();
                    spotlightActive_   = true;
                    lastSpotlightTick_ = std::chrono::steady_clock::now();
                    if (spotlightTitleLbl_) spotlightTitleLbl_->setText(spotlightItems_[spotlightIdx_].name);
                    updateHeroItem(spotlightItems_[spotlightIdx_]);
                    size_t nextSpot = (spotlightIdx_ + 1) % spotlightItems_.size();
                    prefetchHeroItems({spotlightItems_[nextSpot]}, 1, true);
                });
            nextBtn->getFocusEvent()->subscribe([onSpotFocus](brls::View*) { onSpotFocus(); });
            nextBtn->setMargins(0, 0, 0, 0);
            btnRow->addView(nextBtn);
        }
        spotCard->addView(btnRow);
        stack->addView(spotCard);
    }

    if (rows.empty()) {
        // Clear stale Hero from previous tab so Hero & rows show synchronized shimmer skeletons!
        if (canvas_) {
            canvas_->setHeroMeta(MetaItem{});
            canvas_->setHeroMetaLoading(true);
        }
        if (heroDesc_) heroDesc_->setText("");
        // Full-layout Skeleton placeholders (matching exact Holofote + 2 Carousel heights -> ZERO layout shift!)
        if (useSpotlight) {
            auto* skSpot = new SkeletonRectView(0.0f, 76.0f, 10.0f, 0.00f);
            skSpot->setMargins(4, 24, 18, 14);
            stack->addView(skSpot);
        }
        stack->addView(buildSkeletonCarouselRow(7, 0.08f));
        stack->addView(buildSkeletonCarouselRow(7, 0.24f));
    } else {
        auto onSelect   = [this](const MetaItem& m) { openDetail(m); };
        auto onPrefetch = [this](const std::vector<MetaItem>& nb) {
            if (nb.empty()) return;
            pendingPrefetchItem_ = nb[0];
            pendingPrefetchPosters_.clear();
            for (size_t i = 1; i < nb.size(); ++i) {
                pendingPrefetchPosters_.push_back(nb[i].bestPosterSmall());
            }
            pendingPrefetchAt_  = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
            hasPendingPrefetch_ = true;
        };

        for (size_t rowIdx = 0; rowIdx < rows.size(); ++rowIdx) {
            const auto& r = rows[rowIdx];
            bool isCw = (r.id == "continue_watching");
            auto onFocus = [this, vScroll, rowIdx, showSpotRow](const MetaItem& m) {
                spotlightActive_ = false; // Pause Spotlight auto-rotation while browsing posters!
                updateHeroItem(m);
                // Exact stremio-theater vertical row snap on D-pad (pushes Holofote strip cleanly off-screen!)
                if (!brls::Application::isPointerHoverFocusing()) {
                    float yOff = (showSpotRow ? kSpotRowHeight : 0.0f) + static_cast<float>(rowIdx) * 294.0f;
                    vScroll->setContentOffsetY(yOff, true);
                }
            };
            auto onCtx = [this, isCw](const MetaItem& m) { openItemContextModal(m, isCw); };
            stack->addView(buildPosterCarousel(r.title, r.items, onFocus, onSelect,
                                               alive_, r.addonBaseUrl, r.type, r.catalogId, onCtx, "", onPrefetch));
        }

        if (showSpotRow) {
            spotlightActive_   = true;
            lastSpotlightTick_ = std::chrono::steady_clock::now();
            updateHeroItem(spotlightItems_[spotlightIdx_]);
            // Pre-warm top 3 Spotlight slides (metadata + HD logo/backdrop) for 0ms slide transitions!
            prefetchHeroItems(spotlightItems_, 3, true);
        } else if (!rows[0].items.empty()) {
            updateHeroItem(rows[0].items[0]);
        }

        // Pre-warm top 6 Continue Watching items in parallel so browsing CW has 0ms PT-BR metadata & HD art!
        for (const auto& r : rows) {
            if (r.id == "continue_watching" && !r.items.empty()) {
                prefetchHeroItems(r.items, 6, true);
                break;
            }
        }
    }

    vScroll->setContentView(stack);
    contentHost_->addView(vScroll);

    // Auto-focus Spotlight play button (when Spotlight is ON on Home) or first poster row!
    if (!rows.empty()) {
        auto alive     = alive_;
        Tab expectTab  = activeTab_;
        brls::View* initialFocus = (showSpotRow && spotlightPlayBtn) ? spotlightPlayBtn : static_cast<brls::View*>(vScroll);
        brls::sync([this, alive, initialFocus, gen, expectTab]() {
            if (!alive->load() || activeTab_ != expectTab || boardGen_ != gen) return;
            brls::Application::giveFocus(initialFocus);
            setSidebarExpanded(false);
        });
    }
}

void HomeActivity::renderDiscoverView() {
    if (!contentHost_) return;
    clearContentHostSafely();
    heroTitle_ = nullptr;
    heroDesc_  = nullptr;

    // Gather all installed catalog addons (TMDB/custom first, then Cinemeta!)
    std::vector<AddonManifest> catAddons;
    for (const auto& a : StremioClient::instance().addons()) {
        if (!a.supportsCatalog || a.baseUrl.empty()) continue;
        if (a.baseUrl.find("127.0.0.1") != std::string::npos) continue;
        bool hasNonSearch = false;
        for (const auto& c : a.catalogs) {
            if (!c.requiresSearch) { hasNonSearch = true; break; }
        }
        if (hasNonSearch) catAddons.push_back(a);
    }
    std::stable_sort(catAddons.begin(), catAddons.end(), [](const AddonManifest& x, const AddonManifest& y) {
        bool xTmdb = x.baseUrl.find("tmdb") != std::string::npos;
        bool yTmdb = y.baseUrl.find("tmdb") != std::string::npos;
        if (xTmdb != yTmdb) return xTmdb;
        bool xCin = x.baseUrl.find("v3-cinemeta") != std::string::npos;
        bool yCin = y.baseUrl.find("v3-cinemeta") != std::string::npos;
        return !xCin && yCin;
    });
    if (catAddons.empty()) return;
    if (discAddonIdx_ < 0 || discAddonIdx_ >= static_cast<int>(catAddons.size())) discAddonIdx_ = 0;
    const auto& selAddon = catAddons[discAddonIdx_];

    // Collect available types for selected addon
    std::vector<std::string> availTypes;
    for (const auto& c : selAddon.catalogs) {
        if (c.requiresSearch) continue;
        if (std::find(availTypes.begin(), availTypes.end(), c.type) == availTypes.end()) {
            availTypes.push_back(c.type);
        }
    }
    if (!availTypes.empty() &&
        std::find(availTypes.begin(), availTypes.end(), discType_) == availTypes.end()) {
        discType_ = availTypes[0];
    }

    // Collect available catalogs for selected addon + type
    std::vector<AddonCatalogRef> availCats;
    for (const auto& c : selAddon.catalogs) {
        if (!c.requiresSearch && c.type == discType_) availCats.push_back(c);
    }
    const AddonCatalogRef* selCat = nullptr;
    for (const auto& c : availCats) {
        if (c.id == discCatalog_) { selCat = &c; break; }
    }
    if (!selCat && !availCats.empty()) {
        discCatalog_ = availCats[0].id;
        selCat       = &availCats[0];
    }

    // 1. Hero preview
    auto* heroArea = new brls::Box(brls::Axis::COLUMN);
    heroArea->setWidthPercentage(100);
    heroArea->setHeight(206);
    heroArea->setPadding(132, 48, 6, 42);
    heroArea->setJustifyContent(brls::JustifyContent::FLEX_START);

    heroDesc_ = new brls::Label();
    heroDesc_->setFontSize(14.5f);
    heroDesc_->setTextColor(colors::kTextSecondary);
    heroDesc_->setMaxWidth(620);
    heroDesc_->setMaxHeight(64);
    heroArea->addView(heroDesc_);
    contentHost_->addView(heroArea);

    // 2. Dynamic Filter Bars: Addon + Type + Catalog + Genres
    auto* filtersWrap = new brls::Box(brls::Axis::COLUMN);
    filtersWrap->setWidthPercentage(100);
    filtersWrap->setPadding(0, 32, 4, 42);

    auto* row1Scroll = new brls::HScrollingFrame();
    row1Scroll->setWidthPercentage(100);
    row1Scroll->setHeight(40);
    row1Scroll->setScrollingIndicatorVisible(false);
    auto* filterRow1 = new brls::Box(brls::Axis::ROW);
    filterRow1->setAlignItems(brls::AlignItems::CENTER);

    // Addon selector tabs
    for (int i = 0; i < static_cast<int>(catAddons.size()); ++i) {
        std::string nm = catAddons[i].name;
        if (nm.find("The Movie Database") != std::string::npos) nm = "TMDB";
        if (nm.size() > 16) nm = nm.substr(0, 15) + "…";
        filterRow1->addView(new TheaterSegmentTab(nm, i == discAddonIdx_, [this, i]() {
            discAddonIdx_ = i;
            discCatalog_.clear();
            discGenre_ = "All";
            brls::sync([this]() { renderDiscoverView(); });
        }));
    }
    auto* sep1 = new brls::Box();
    sep1->setWidth(18);
    filterRow1->addView(sep1);

    // Type tabs
    for (const auto& tp : availTypes) {
        std::string tLbl = (tp == "movie") ? tr("STREMIO_TV_NAV_MOVIES", "Movies")
                                           : (tp == "series" ? tr("STREMIO_TV_NAV_SERIES", "Series") : tp);
        filterRow1->addView(new TheaterSegmentTab(tLbl, discType_ == tp, [this, tp]() {
            discType_ = tp;
            discCatalog_.clear();
            discGenre_ = "All";
            brls::sync([this]() { renderDiscoverView(); });
        }));
    }
    auto* sep2 = new brls::Box();
    sep2->setWidth(18);
    filterRow1->addView(sep2);

    // Catalog tabs (dynamic from manifest!)
    for (size_t i = 0; i < availCats.size() && i < 6; ++i) {
        const auto& c = availCats[i];
        std::string cLbl = c.name.empty() ? c.id : c.name;
        if (c.id == "top") cLbl = tr("DISCOVER_TOP", "Popular");
        else if (c.id == "imdbRating") cLbl = tr("DISCOVER_FEATURED", "Featured");
        filterRow1->addView(new TheaterSegmentTab(cLbl, discCatalog_ == c.id, [this, cid = c.id]() {
            discCatalog_ = cid;
            discGenre_   = "All";
            brls::sync([this]() { renderDiscoverView(); });
        }));
    }
    row1Scroll->setContentView(filterRow1);
    filtersWrap->addView(row1Scroll);

    // Genre tabs (dynamic from manifest extra.options, fallback to standard genres!)
    std::vector<std::string> genres = {"All"};
    if (selCat && !selCat->genres.empty()) {
        for (const auto& g : selCat->genres) genres.push_back(g);
    } else {
        const std::vector<std::string> defGenres = {
            "Action", "Adventure", "Animation", "Comedy", "Crime", "Drama", "Fantasy", "Horror", "Sci-Fi", "Thriller"
        };
        genres.insert(genres.end(), defGenres.begin(), defGenres.end());
    }
    if (std::find(genres.begin(), genres.end(), discGenre_) == genres.end()) discGenre_ = "All";

    auto* genreScroll = new brls::HScrollingFrame();
    genreScroll->setWidthPercentage(100);
    genreScroll->setHeight(40);
    genreScroll->setScrollingIndicatorVisible(false);
    auto* genreRow = new brls::Box(brls::Axis::ROW);
    genreRow->setAlignItems(brls::AlignItems::CENTER);
    for (const auto& g : genres) {
        std::string gLabel = (g == "All") ? tr("GENRE_ALL", "All") : tr(g, g);
        genreRow->addView(new TheaterSegmentTab(gLabel, discGenre_ == g, [this, g]() {
            discGenre_ = g;
            brls::sync([this]() { renderDiscoverView(); });
        }));
    }
    genreScroll->setContentView(genreRow);
    filtersWrap->addView(genreScroll);
    contentHost_->addView(filtersWrap);

    // 3. Poster carousel host
    discoverGridHost_ = new brls::Box(brls::Axis::COLUMN);
    discoverGridHost_->setWidthPercentage(100);
    discoverGridHost_->setGrow(1.0f);
    discoverGridHost_->setPadding(4, 18, 0, 28);
    contentHost_->addView(discoverGridHost_);

    loadDiscoverAsync();
}

void HomeActivity::loadDiscoverAsync() {
    if (!discoverGridHost_) return;
    if (canvas_) {
        canvas_->setHeroMeta(MetaItem{});
        canvas_->setHeroMetaLoading(true);
    }
    if (heroDesc_) heroDesc_->setText("");
    discoverGridHost_->clearViews();
    discoverGridHost_->addView(buildSkeletonCarouselRow(7, 0.05f));

    // Resolve selected catalog addon baseUrl & name
    std::vector<AddonManifest> catAddons;
    for (const auto& a : StremioClient::instance().addons()) {
        if (!a.supportsCatalog || a.baseUrl.empty() || a.baseUrl.find("127.0.0.1") != std::string::npos) continue;
        for (const auto& c : a.catalogs) {
            if (!c.requiresSearch) { catAddons.push_back(a); break; }
        }
    }
    std::stable_sort(catAddons.begin(), catAddons.end(), [](const AddonManifest& x, const AddonManifest& y) {
        bool xTmdb = x.baseUrl.find("tmdb") != std::string::npos;
        bool yTmdb = y.baseUrl.find("tmdb") != std::string::npos;
        if (xTmdb != yTmdb) return xTmdb;
        bool xCin = x.baseUrl.find("v3-cinemeta") != std::string::npos;
        bool yCin = y.baseUrl.find("v3-cinemeta") != std::string::npos;
        return !xCin && yCin;
    });
    std::string useBase = "https://v3-cinemeta.strem.io";
    std::string catTitle = discCatalog_;
    if (discAddonIdx_ >= 0 && discAddonIdx_ < static_cast<int>(catAddons.size())) {
        useBase = catAddons[discAddonIdx_].baseUrl;
        for (const auto& c : catAddons[discAddonIdx_].catalogs) {
            if (c.type == discType_ && c.id == discCatalog_ && !c.name.empty()) {
                catTitle = c.name;
                break;
            }
        }
    }
    if (catTitle == "top") catTitle = tr("DISCOVER_TOP", "Popular");
    else if (catTitle == "imdbRating") catTitle = tr("DISCOVER_FEATURED", "Featured");

    auto alive       = alive_;
    uint64_t gen     = boardGen_;
    std::string type = discType_;
    std::string cat  = discCatalog_.empty() ? "top" : discCatalog_;
    std::string genr = discGenre_;

    HttpClient::postTask([this, alive, gen, type, cat, genr, useBase, catTitle]() {
        std::string extraPrefix = (genr != "All") ? ("genre=" + HttpClient::urlEncode(genr)) : "";
        auto items = StremioClient::instance().fetchCatalog(useBase, type, cat, extraPrefix);
        brls::sync([this, alive, gen, items, type, cat, genr, useBase, catTitle, extraPrefix]() {
            if (!alive->load() || activeTab_ != Tab::DISCOVER || boardGen_ != gen || !discoverGridHost_) return;
            discoverGridHost_->clearViews();
            if (items.empty()) {
                auto* none = new brls::Label();
                none->setText(tr("DISCOVER_NO_FILTER_RESULTS", "No titles found."));
                none->setFontSize(16);
                none->setTextColor(colors::kTextSecondary);
                none->setMargins(18, 0, 0, 14);
                discoverGridHost_->addView(none);
                return;
            }
            updateHeroItem(items[0]);
            std::string rowTitle = catTitle + " — " +
                                   (type == "movie" ? tr("STREMIO_TV_NAV_MOVIES", "Movies") : tr("STREMIO_TV_NAV_SERIES", "Series")) +
                                   (genr != "All" ? (" — " + tr(genr, genr)) : "");
            auto onFocus    = [this](const MetaItem& m) { updateHeroItem(m); };
            auto onSelect   = [this](const MetaItem& m) { openDetail(m); };
            auto onCtx      = [this](const MetaItem& m) { openItemContextModal(m, false); };
            auto onPrefetch = [this](const std::vector<MetaItem>& nb) {
                if (nb.empty()) return;
                pendingPrefetchItem_ = nb[0];
                pendingPrefetchPosters_.clear();
                for (size_t i = 1; i < nb.size(); ++i) pendingPrefetchPosters_.push_back(nb[i].bestPosterSmall());
                pendingPrefetchAt_  = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
                hasPendingPrefetch_ = true;
            };
            auto* carousel = buildPosterCarousel(rowTitle, items, onFocus, onSelect, alive_,
                                                 useBase, type, cat, onCtx, extraPrefix, onPrefetch);
            discoverGridHost_->addView(carousel);
        });
    });
}

void HomeActivity::renderSearchView() {
    if (!contentHost_) return;
    clearContentHostSafely();
    heroTitle_ = nullptr;
    heroDesc_  = nullptr;

    auto* wrap = new brls::Box(brls::Axis::COLUMN);
    wrap->setWidthPercentage(100);
    wrap->setHeightPercentage(100);
    wrap->setPadding(20, 36, 12, 42);

    std::string placeholder = tr("SEARCH_ANYTHING", "Search movies, series, actors or tt IMDb ID...");
    auto updateQueryDisplay = [this, placeholder]() {
        if (!searchInputLbl_) return;
        searchInputLbl_->setText(searchQuery_.empty() ? placeholder : searchQuery_);
        searchInputLbl_->setTextColor(searchQuery_.empty() ? nvgRGBA(0x79, 0x8A, 0xC2, 110) : colors::kWhite90);
    };

    auto openNativeIme = [this, placeholder, updateQueryDisplay]() {
        auto* ime = brls::Application::getPlatform()->getImeManager();
        if (!ime) return;
        auto alive = alive_;
        ime->openForText(
            [this, alive, updateQueryDisplay](std::string text) {
                if (!alive->load()) return;
                searchQuery_ = std::move(text);
                updateQueryDisplay();
                if (!searchQuery_.empty()) runSearchAsync(searchQuery_);
            },
            tr("STREMIO_TV_NAV_SEARCH", "Search"),
            placeholder,
            120,
            searchQuery_);
    };

    // Search input bar (clickable -> triggers native LG webOS Virtual Keyboard & Magic Remote Voice Input!)
    auto* topBar = new brls::Box(brls::Axis::ROW);
    topBar->setWidthPercentage(100);
    topBar->setHeight(48);
    topBar->setMargins(0, 0, 10, 0);
    topBar->setAlignItems(brls::AlignItems::CENTER);

    auto* queryBar = new brls::Box(brls::Axis::ROW);
    queryBar->setGrow(1.0f);
    queryBar->setHeight(48);
    queryBar->setPadding(0, 22, 0, 22);
    queryBar->setCornerRadius(8);
    queryBar->setBackgroundColor(colors::kBgSurface);
    queryBar->setAlignItems(brls::AlignItems::CENTER);
    queryBar->setMargins(0, 12, 0, 0);
    queryBar->setFocusable(true);
    queryBar->registerClickAction([openNativeIme](brls::View*) {
        openNativeIme();
        return true;
    });

    searchInputLbl_ = new brls::Label();
    searchInputLbl_->setText(searchQuery_.empty() ? placeholder : searchQuery_);
    searchInputLbl_->setFontSize(19);
    searchInputLbl_->setTextColor(searchQuery_.empty() ? nvgRGBA(0x79, 0x8A, 0xC2, 110) : colors::kWhite90);
    queryBar->addView(searchInputLbl_);
    topBar->addView(queryBar);

    auto* voiceBtn = new TheaterButton(
        "Teclado TV / Voz", 184.0f, 48.0f, TheaterButton::Variant::GLASS,
        openNativeIme);
    voiceBtn->setMargins(0, 0, 0, 0);
    topBar->addView(voiceBtn);
    wrap->addView(topBar);

    // Persisted Search History row (clickable chips + Clear History!)
    auto hist = AppSettings::instance().get().searchHistory;
    if (!hist.empty()) {
        auto* histScroll = new brls::HScrollingFrame();
        histScroll->setWidthPercentage(100);
        histScroll->setHeight(38);
        histScroll->setMargins(0, 0, 8, 0);
        histScroll->setScrollingIndicatorVisible(false);
        auto* histRow = new brls::Box(brls::Axis::ROW);
        histRow->setAlignItems(brls::AlignItems::CENTER);

        auto* hLbl = new brls::Label();
        hLbl->setText(tr("STREMIO_TV_SEARCH_HISTORY_TITLE", "Recent") + ":");
        hLbl->setFontSize(13.5f);
        hLbl->setTextColor(colors::kTextMuted);
        hLbl->setMargins(0, 10, 0, 0);
        histRow->addView(hLbl);

        for (const auto& q : hist) {
            histRow->addView(new TheaterSegmentTab(q, false, [this, q, updateQueryDisplay]() {
                searchQuery_ = q;
                updateQueryDisplay();
                runSearchAsync(q);
            }));
        }
        histRow->addView(new TheaterSegmentTab("✕ " + tr("CLEAR", "Clear"), false, [this]() {
            AppSettings::instance().clearSearchHistory();
            brls::sync([this]() { renderSearchView(); });
        }));
        histScroll->setContentView(histRow);
        wrap->addView(histScroll);
    }

    const std::vector<std::string> kbRows = {
        "1234567890",
        "QWERTYUIOP",
        "ASDFGHJKL",
        "ZXCVBNM",
    };

    auto* kbBox = new brls::Box(brls::Axis::COLUMN);
    kbBox->setMargins(0, 0, 10, 0);

    for (const auto& rowStr : kbRows) {
        auto* rBox = new brls::Box(brls::Axis::ROW);
        rBox->setMargins(0, 0, 6, 0);
        for (char c : rowStr) {
            auto* key = new TheaterButton(
                std::string(1, c), 52.0f, 35.0f, TheaterButton::Variant::SURFACE,
                [this, c, updateQueryDisplay]() {
                    searchQuery_.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                    updateQueryDisplay();
                });
            key->setMargins(0, 6, 0, 0);
            rBox->addView(key);
        }
        kbBox->addView(rBox);
    }

    auto* ctrlRow = new brls::Box(brls::Axis::ROW);
    auto addCtrl  = [&](const std::string& label, float w, TheaterButton::Variant v, std::function<void()> fn) {
        auto* b = new TheaterButton(label, w, 35.0f, v, std::move(fn));
        b->setMargins(0, 8, 0, 0);
        ctrlRow->addView(b);
    };
    addCtrl(tr("STREMIO_TV_SEARCH_KEY_SPACE", "SPACE"), 118.0f, TheaterButton::Variant::SURFACE, [this, updateQueryDisplay]() {
        if (!searchQuery_.empty() && searchQuery_.back() != ' ') searchQuery_.push_back(' ');
        updateQueryDisplay();
    });
    addCtrl(tr("STREMIO_TV_SEARCH_KEY_DEL", "DEL"), 88.0f, TheaterButton::Variant::SURFACE, [this, updateQueryDisplay]() {
        if (!searchQuery_.empty()) searchQuery_.pop_back();
        updateQueryDisplay();
    });
    addCtrl(tr("STREMIO_TV_SEARCH_KEY_CLEAR", "CLEAR"), 92.0f, TheaterButton::Variant::SURFACE, [this, updateQueryDisplay]() {
        searchQuery_.clear();
        updateQueryDisplay();
    });
    addCtrl(tr("STREMIO_TV_SEARCH_BUTTON", "SEARCH"), 142.0f, TheaterButton::Variant::GLASS, [this]() {
        runSearchAsync(searchQuery_);
    });
    kbBox->addView(ctrlRow);
    wrap->addView(kbBox);

    auto* resScroll = new brls::ScrollingFrame();
    resScroll->setGrow(1.0f);
    resScroll->setWidthPercentage(100);
    resScroll->setScrollingIndicatorVisible(false);

    searchResultsBox_ = new brls::Box(brls::Axis::COLUMN);
    searchResultsBox_->setWidthPercentage(100);
    resScroll->setContentView(searchResultsBox_);
    wrap->addView(resScroll);

    contentHost_->addView(wrap);
}

void HomeActivity::runSearchAsync(const std::string& query) {
    if (query.empty() || !searchResultsBox_) return;
    AppSettings::instance().addSearchHistory(query);

    // Direct IMDb ID lookup (e.g. "tt12324366") -> jump straight to title with shimmer feedback!
    if (query.size() >= 7 && query.rfind("tt", 0) == 0 &&
        std::all_of(query.begin() + 2, query.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
        searchResultsBox_->clearViews();
        searchResultsBox_->addView(buildSkeletonCarouselRow(5, 0.00f));
        auto alive = alive_;
        HttpClient::postTask([this, alive, query]() {
            MetaItem m = StremioClient::instance().fetchMeta("movie", query);
            if (m.name.empty()) m = StremioClient::instance().fetchMeta("series", query);
            brls::sync([this, alive, m]() {
                if (!alive->load()) return;
                if (searchResultsBox_) searchResultsBox_->clearViews();
                if (!m.name.empty()) openDetail(m);
                else brls::Application::notify(tr("SEARCH_NO_RESULTS", "No results found"));
            });
        });
        return;
    }

    searchResultsBox_->clearViews();
    searchResultsBox_->addView(buildSkeletonCarouselRow(7, 0.00f));
    searchResultsBox_->addView(buildSkeletonCarouselRow(7, 0.18f));

    auto alive   = alive_;
    uint64_t gen = boardGen_;
    HttpClient::postTask([this, alive, gen, query]() {
        auto rows = StremioClient::instance().searchAll(query);
        brls::sync([this, alive, gen, rows]() {
            if (!alive->load() || activeTab_ != Tab::SEARCH || boardGen_ != gen || !searchResultsBox_) return;
            searchResultsBox_->clearViews();
            if (rows.empty()) {
                auto* none = new brls::Label();
                none->setText(tr("SEARCH_NO_RESULTS", "No results found."));
                none->setFontSize(16);
                none->setTextColor(colors::kTextSecondary);
                searchResultsBox_->addView(none);
                return;
            }
            auto onFocus    = [this](const MetaItem& m) { updateHeroItem(m); };
            auto onSelect   = [this](const MetaItem& m) { openDetail(m); };
            auto onCtx      = [this](const MetaItem& m) { openItemContextModal(m, false); };
            auto onPrefetch = [this](const std::vector<MetaItem>& nb) {
                if (nb.empty()) return;
                pendingPrefetchItem_ = nb[0];
                pendingPrefetchPosters_.clear();
                for (size_t i = 1; i < nb.size(); ++i) pendingPrefetchPosters_.push_back(nb[i].bestPosterSmall());
                pendingPrefetchAt_  = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
                hasPendingPrefetch_ = true;
            };
            for (const auto& r : rows) {
                searchResultsBox_->addView(buildPosterCarousel(r.title, r.items, onFocus, onSelect,
                                                               alive_, "", "", "", onCtx, "", onPrefetch));
            }
            if (!rows[0].items.empty()) updateHeroItem(rows[0].items[0]);
        });
    });
}

void HomeActivity::renderLibraryView() {
    if (!contentHost_) return;
    clearContentHostSafely();
    heroTitle_ = nullptr;
    heroDesc_  = nullptr;

    // 1. Live Hero Preview
    auto* heroArea = new brls::Box(brls::Axis::COLUMN);
    heroArea->setWidthPercentage(100);
    heroArea->setHeight(206);
    heroArea->setPadding(132, 48, 6, 42);
    heroArea->setJustifyContent(brls::JustifyContent::FLEX_START);

    heroDesc_ = new brls::Label();
    heroDesc_->setFontSize(14.5f);
    heroDesc_->setTextColor(colors::kTextSecondary);
    heroDesc_->setMaxWidth(620);
    heroDesc_->setMaxHeight(64);
    heroArea->addView(heroDesc_);
    contentHost_->addView(heroArea);

    auto items = StremioClient::instance().libraryItems();
    auto cw    = StremioClient::instance().continueWatching();

    if (items.empty() && cw.empty()) {
        auto* emptyBox = new brls::Box(brls::Axis::COLUMN);
        emptyBox->setPadding(24, 48, 24, 42);
        auto* msg = new brls::Label();
        msg->setText(StremioClient::instance().isLoggedIn()
                         ? tr("LIBRARY_EMPTY", "Your Stremio Library is empty.")
                         : tr("LIBRARY_NOT_LOGGED_IN", "Sign in via Settings using the QR code to sync your Stremio Library."));
        msg->setFontSize(18);
        msg->setTextColor(colors::kTextSecondary);
        emptyBox->addView(msg);
        contentHost_->addView(emptyBox);
        return;
    }

    // 2. Library Type Filter & Sort Bar (Last Watched / Name A-Z / Name Z-A / Watched / Not Watched!)
    auto* filterScroll = new brls::HScrollingFrame();
    filterScroll->setWidthPercentage(100);
    filterScroll->setHeight(42);
    filterScroll->setPadding(0, 32, 4, 42);
    filterScroll->setScrollingIndicatorVisible(false);
    auto* filterRow = new brls::Box(brls::Axis::ROW);
    filterRow->setAlignItems(brls::AlignItems::CENTER);

    filterRow->addView(new TheaterSegmentTab(tr("TYPE_ALL", "All"), libTypeFilter_ == "all", [this]() {
        libTypeFilter_ = "all";
        brls::sync([this]() { renderLibraryView(); });
    }));
    filterRow->addView(new TheaterSegmentTab(tr("STREMIO_TV_NAV_MOVIES", "Movies"), libTypeFilter_ == "movie", [this]() {
        libTypeFilter_ = "movie";
        brls::sync([this]() { renderLibraryView(); });
    }));
    filterRow->addView(new TheaterSegmentTab(tr("STREMIO_TV_NAV_SERIES", "Series"), libTypeFilter_ == "series", [this]() {
        libTypeFilter_ = "series";
        brls::sync([this]() { renderLibraryView(); });
    }));

    auto* sep = new brls::Box();
    sep->setWidth(20);
    filterRow->addView(sep);

    const std::vector<std::string> sortLabels = {
        tr("STREMIO_TV_LIBRARY_SORT_LAST_WATCHED", "Last Watched"),
        tr("STREMIO_TV_LIBRARY_SORT_NAME", "A-Z"),
        tr("STREMIO_TV_LIBRARY_SORT_NAME_REVERSE", "Z-A"),
        tr("STREMIO_TV_LIBRARY_SORT_WATCHED", "Watched"),
        tr("STREMIO_TV_LIBRARY_SORT_NOT_WATCHED", "Not Watched"),
    };
    for (int i = 0; i < static_cast<int>(sortLabels.size()); ++i) {
        filterRow->addView(new TheaterSegmentTab(sortLabels[i], libSortMode_ == i, [this, i]() {
            libSortMode_ = i;
            brls::sync([this]() { renderLibraryView(); });
        }));
    }
    filterScroll->setContentView(filterRow);
    contentHost_->addView(filterScroll);

    // Filter & sort library items cleanly
    std::vector<MetaItem> filtered;
    for (const auto& it : items) {
        if (libTypeFilter_ != "all" && it.type != libTypeFilter_) continue;
        bool w = (it.flaggedWatched > 0 || it.timesWatched > 0 || StremioClient::instance().isItemWatched(it.id));
        if (libSortMode_ == 3 && !w) continue;
        if (libSortMode_ == 4 && w)  continue;
        filtered.push_back(it);
    }
    if (libSortMode_ == 1) {
        std::sort(filtered.begin(), filtered.end(), [](const MetaItem& a, const MetaItem& b) { return a.name < b.name; });
    } else if (libSortMode_ == 2) {
        std::sort(filtered.begin(), filtered.end(), [](const MetaItem& a, const MetaItem& b) { return a.name > b.name; });
    }

    std::vector<CatalogRow> libRows;
    if (!cw.empty() && libTypeFilter_ == "all" && libSortMode_ == 0) {
        libRows.push_back({"lib_cw", tr("CONTINUE_WATCHING", "Continue Watching"), "mixed", cw, "", ""});
    }
    std::vector<MetaItem> libMovies, libSeries;
    for (const auto& it : filtered) {
        if (it.type == "series") libSeries.push_back(it);
        else libMovies.push_back(it);
    }
    std::string libWord = tr("STREMIO_TV_NAV_LIBRARY", "Library");
    if (!libMovies.empty()) libRows.push_back({"lib_movies", libWord + " — " + tr("STREMIO_TV_NAV_MOVIES", "Movies"), "movie", libMovies, "", ""});
    if (!libSeries.empty()) libRows.push_back({"lib_series", libWord + " — " + tr("STREMIO_TV_NAV_SERIES", "Series"), "series", libSeries, "", ""});

    auto* vScroll = new brls::ScrollingFrame();
    vScroll->setGrow(1.0f);
    vScroll->setWidthPercentage(100);
    vScroll->setScrollingIndicatorVisible(false);

    auto* stack = new brls::Box(brls::Axis::COLUMN);
    stack->setWidthPercentage(100);
    stack->setPadding(4, 18, 280, 28);

    auto onSelect   = [this](const MetaItem& m) { openDetail(m); };
    auto onPrefetch = [this](const std::vector<MetaItem>& nb) {
        if (nb.empty()) return;
        pendingPrefetchItem_ = nb[0];
        pendingPrefetchPosters_.clear();
        for (size_t i = 1; i < nb.size(); ++i) pendingPrefetchPosters_.push_back(nb[i].bestPosterSmall());
        pendingPrefetchAt_  = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
        hasPendingPrefetch_ = true;
    };
    for (size_t rowIdx = 0; rowIdx < libRows.size(); ++rowIdx) {
        const auto& r = libRows[rowIdx];
        bool isCw = (r.id == "lib_cw");
        auto onFocus = [this, vScroll, rowIdx](const MetaItem& m) {
            updateHeroItem(m);
            if (!brls::Application::isPointerHoverFocusing()) {
                vScroll->setContentOffsetY(static_cast<float>(rowIdx) * 294.0f, true);
            }
        };
        auto onCtx = [this, isCw](const MetaItem& m) { openItemContextModal(m, isCw); };
        stack->addView(buildPosterCarousel(r.title, r.items, onFocus, onSelect, alive_, "", "", "", onCtx, "", onPrefetch));
    }

    if (!libRows.empty() && !libRows[0].items.empty()) {
        updateHeroItem(libRows[0].items[0]);
    }

    vScroll->setContentView(stack);
    contentHost_->addView(vScroll);
}

void HomeActivity::closeOverlayModal() {
    if (!modalOverlay_) return;
    modalOpen_ = false;
    if (contentHost_) {
        if (auto* def = contentHost_->getDefaultFocus()) {
            brls::Application::giveFocus(def);
        }
    }
    modalOverlay_->clearViews();
    modalOverlay_->setVisibility(brls::Visibility::GONE);
}

void HomeActivity::openItemContextModal(const MetaItem& item, bool isContinueWatching) {
    if (!modalOverlay_) return;
    modalOverlay_->clearViews();
    modalOpen_ = true;

    auto* card = new brls::Box(brls::Axis::COLUMN);
    card->setWidth(520);
    card->setPadding(28, 32, 26, 32);
    card->setCornerRadius(14);
    card->setBackgroundColor(colors::kBgSurface);

    auto* title = new brls::Label();
    title->setText(item.name);
    title->setFontSize(22);
    title->setTextColor(colors::kWhite);
    title->setMargins(0, 0, 18, 0);
    card->addView(title);

    brls::View* firstBtn = nullptr;
    auto addAction = [&](const std::string& label, std::function<void()> fn) {
        auto* btn = new TheaterButton(label, 456.0f, 46.0f, TheaterButton::Variant::GLASS, [this, fn]() {
            closeOverlayModal();
            if (fn) fn();
        });
        btn->setMargins(0, 0, 10, 0);
        if (!firstBtn) firstBtn = btn;
        card->addView(btn);
    };

    addAction(tr("LIBRARY_DETAILS", "Details / Open"), [this, item]() { openDetail(item); });

    if (isContinueWatching || item.timeOffsetMs > 0) {
        addAction(tr("LIBRARY_CLEAR_PROGRESS", "Clear Progress / Rewind"), [this, item]() {
            auto alive = alive_;
            std::thread([this, alive, item]() {
                StremioClient::instance().clearWatchProgress(item);
                brls::sync([this, alive]() {
                    if (!alive->load()) return;
                    brls::Application::notify(tr("LIBRARY_CLEAR_PROGRESS", "Progress cleared"));
                    HomeActivity::requestBoardRefresh();
                    willAppear(false);
                });
            }).detach();
        });
    }

    bool watched = (item.flaggedWatched > 0 || StremioClient::instance().isItemWatched(item.id));
    addAction(watched ? "Unmark Watched" : tr("WATCHED", "Mark as Watched"), [this, item, watched]() {
        auto alive = alive_;
        std::thread([this, alive, item, watched]() {
            StremioClient::instance().markItemWatched(item, !watched);
            brls::sync([this, alive]() {
                if (!alive->load()) return;
                HomeActivity::requestBoardRefresh();
                willAppear(false);
            });
        }).detach();
    });

    bool inLib = StremioClient::instance().isInLibrary(item.id);
    addAction(inLib ? tr("REMOVE_FROM_LIB", "Remove from Library") : tr("ADD_TO_LIB", "Add to Library"), [this, item]() {
        auto alive = alive_;
        std::thread([this, alive, item]() {
            StremioClient::instance().toggleLibrary(item);
            brls::sync([this, alive]() {
                if (!alive->load()) return;
                if (activeTab_ == Tab::LIBRARY) renderLibraryView();
            });
        }).detach();
    });

    addAction(tr("BUTTON_CANCEL", "Cancel"), nullptr);

    modalOverlay_->addView(card);
    modalOverlay_->setVisibility(brls::Visibility::VISIBLE);
    if (firstBtn) brls::Application::giveFocus(firstBtn);
}

void HomeActivity::openTextPromptModal(const std::string& title, const std::string& initial,
                                       const std::string& hint, std::function<void(const std::string&)> onSubmit) {
    if (!modalOverlay_) return;
    modalOverlay_->clearViews();
    modalOpen_ = true;

    auto buf = std::make_shared<std::string>(initial);

    auto* card = new brls::Box(brls::Axis::COLUMN);
    card->setWidth(820);
    card->setPadding(24, 28, 22, 28);
    card->setCornerRadius(14);
    card->setBackgroundColor(colors::kBgDeep);

    auto* hdrRow = new brls::Box(brls::Axis::ROW);
    hdrRow->setWidthPercentage(100);
    hdrRow->setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
    hdrRow->setAlignItems(brls::AlignItems::CENTER);
    hdrRow->setMargins(0, 0, 12, 0);

    auto* hdr = new brls::Label();
    hdr->setText(title);
    hdr->setFontSize(22);
    hdr->setTextColor(colors::kWhite);
    hdrRow->addView(hdr);

    auto* field = new brls::Box(brls::Axis::ROW);
    field->setWidthPercentage(100);
    field->setHeight(46);
    field->setPadding(0, 16, 0, 16);
    field->setCornerRadius(8);
    field->setBackgroundColor(colors::kBgSurface);
    field->setAlignItems(brls::AlignItems::CENTER);
    field->setMargins(0, 0, 12, 0);

    auto* lbl = new brls::Label();
    lbl->setText(buf->empty() ? hint : *buf);
    lbl->setFontSize(17);
    lbl->setTextColor(buf->empty() ? colors::kTextMuted : colors::kWhite);
    field->addView(lbl);

    auto refreshLbl = [lbl, buf, hint]() {
        lbl->setText(buf->empty() ? hint : *buf);
        lbl->setTextColor(buf->empty() ? colors::kTextMuted : colors::kWhite);
    };

    auto alive = alive_;
    auto* imeBtn = new TheaterButton("Teclado TV / Voz", 184.0f, 38.0f, TheaterButton::Variant::GLASS,
        [alive, title, hint, buf, refreshLbl]() {
            auto* ime = brls::Application::getPlatform()->getImeManager();
            if (!ime) return;
            ime->openForText(
                [alive, buf, refreshLbl](std::string text) {
                    if (!alive->load()) return;
                    *buf = std::move(text);
                    refreshLbl();
                },
                title, hint, 256, *buf);
        });
    imeBtn->setMargins(0, 0, 0, 0);
    hdrRow->addView(imeBtn);
    card->addView(hdrRow);
    card->addView(field);

    const std::vector<std::string> rows = {
        "1234567890-:/.",
        "qwertyuiop@_?&",
        "asdfghjkl=#%~+",
        "zxcvbnm",
    };
    brls::View* firstKey = nullptr;
    for (const auto& rStr : rows) {
        auto* rBox = new brls::Box(brls::Axis::ROW);
        rBox->setMargins(0, 0, 6, 0);
        for (char c : rStr) {
            auto* k = new TheaterButton(std::string(1, c), 46.0f, 34.0f, TheaterButton::Variant::SURFACE,
                                        [buf, c, refreshLbl]() { buf->push_back(c); refreshLbl(); });
            k->setMargins(0, 5, 0, 0);
            if (!firstKey) firstKey = k;
            rBox->addView(k);
        }
        card->addView(rBox);
    }

    auto* actRow = new brls::Box(brls::Axis::ROW);
    actRow->setMargins(8, 0, 0, 0);
    auto addB = [&](const std::string& l, float w, TheaterButton::Variant v, std::function<void()> fn) {
        auto* b = new TheaterButton(l, w, 40.0f, v, std::move(fn));
        b->setMargins(0, 10, 0, 0);
        actRow->addView(b);
    };
    addB("http://", 88.0f, TheaterButton::Variant::SURFACE, [buf, refreshLbl]() { *buf += "http://"; refreshLbl(); });
    addB("https://", 94.0f, TheaterButton::Variant::SURFACE, [buf, refreshLbl]() { *buf += "https://"; refreshLbl(); });
    addB(".com", 72.0f, TheaterButton::Variant::SURFACE, [buf, refreshLbl]() { *buf += ".com"; refreshLbl(); });
    addB("DEL", 74.0f, TheaterButton::Variant::SURFACE, [buf, refreshLbl]() {
        if (!buf->empty()) buf->pop_back();
        refreshLbl();
    });
    addB("CLEAR", 84.0f, TheaterButton::Variant::SURFACE, [buf, refreshLbl]() { buf->clear(); refreshLbl(); });
    addB(tr("BUTTON_CONFIRM", "Confirm"), 130.0f, TheaterButton::Variant::GLASS, [this, buf, onSubmit]() {
        std::string val = *buf;
        closeOverlayModal();
        if (onSubmit) onSubmit(val);
    });
    addB(tr("BUTTON_CANCEL", "Cancel"), 110.0f, TheaterButton::Variant::SURFACE, [this]() { closeOverlayModal(); });
    card->addView(actRow);

    modalOverlay_->addView(card);
    modalOverlay_->setVisibility(brls::Visibility::VISIBLE);
    if (firstKey) brls::Application::giveFocus(firstKey);
}

void HomeActivity::openAddonDetailModal(const AddonManifest& addon) {
    if (!modalOverlay_) return;
    modalOverlay_->clearViews();
    modalOpen_ = true;

    auto* card = new brls::Box(brls::Axis::ROW);
    card->setWidth(820);
    card->setPadding(28, 32, 28, 32);
    card->setCornerRadius(14);
    card->setBackgroundColor(colors::kBgSurface);
    card->setAlignItems(brls::AlignItems::CENTER);

    // Left: Info + Actions (Reorder / Uninstall / Close)
    auto* left = new brls::Box(brls::Axis::COLUMN);
    left->setGrow(1.0f);
    left->setMargins(0, 28, 0, 0);

    auto* nameLbl = new brls::Label();
    nameLbl->setText(addon.name + (addon.version.empty() ? "" : ("  v" + addon.version)));
    nameLbl->setFontSize(22);
    nameLbl->setTextColor(colors::kWhite);
    nameLbl->setMargins(0, 0, 8, 0);
    left->addView(nameLbl);

    auto* descLbl = new brls::Label();
    std::string desc = addon.description.empty() ? addon.id : addon.description;
    if (desc.size() > 180) desc = desc.substr(0, 177) + "...";
    descLbl->setText(desc);
    descLbl->setFontSize(14.5f);
    descLbl->setTextColor(colors::kTextSecondary);
    descLbl->setMargins(0, 0, 18, 0);
    left->addView(descLbl);

    std::string turl = addon.transportUrl;
    brls::View* firstBtn = nullptr;
    auto addBtn = [&](const std::string& l, std::function<void()> fn) {
        auto* b = new TheaterButton(l, 290.0f, 44.0f, TheaterButton::Variant::GLASS, std::move(fn));
        b->setMargins(0, 0, 10, 0);
        if (!firstBtn) firstBtn = b;
        left->addView(b);
    };

    addBtn("↑  Move Up (Higher Priority)", [this, turl]() {
        closeOverlayModal();
        auto alive = alive_;
        std::thread([this, alive, turl]() {
            std::string err;
            bool ok = StremioClient::instance().reorderAddon(turl, -1, &err);
            brls::sync([this, alive, ok, err]() {
                if (!alive->load()) return;
                brls::Application::notify(ok ? "Addon moved up!" : err);
                if (activeTab_ == Tab::ADDONS) renderAddonsView();
            });
        }).detach();
    });

    addBtn("↓  Move Down", [this, turl]() {
        closeOverlayModal();
        auto alive = alive_;
        std::thread([this, alive, turl]() {
            std::string err;
            bool ok = StremioClient::instance().reorderAddon(turl, +1, &err);
            brls::sync([this, alive, ok, err]() {
                if (!alive->load()) return;
                brls::Application::notify(ok ? "Addon moved down!" : err);
                if (activeTab_ == Tab::ADDONS) renderAddonsView();
            });
        }).detach();
    });

    if (addon.baseUrl.find("v3-cinemeta.strem.io") == std::string::npos) {
        addBtn("✕  Uninstall Addon", [this, turl]() {
            closeOverlayModal();
            auto alive = alive_;
            std::thread([this, alive, turl]() {
                std::string err;
                bool ok = StremioClient::instance().uninstallAddon(turl, &err);
                brls::sync([this, alive, ok, err]() {
                    if (!alive->load()) return;
                    brls::Application::notify(ok ? "Addon uninstalled!" : err);
                    if (activeTab_ == Tab::ADDONS) renderAddonsView();
                });
            }).detach();
        });
    }

    addBtn(tr("BUTTON_CLOSE", "Close"), [this]() { closeOverlayModal(); });
    card->addView(left);

    // Right: QR Code to addon's /configure page (scan on phone to configure!)
    auto* right = new brls::Box(brls::Axis::COLUMN);
    right->setWidth(240);
    right->setAlignItems(brls::AlignItems::CENTER);

    std::string cfgUrl = addon.baseUrl + "/configure";
    auto* qr = new QrCodeView();
    qr->setData(cfgUrl);
    qr->setMargins(0, 0, 10, 0);
    right->addView(qr);

    auto* qrHint = new brls::Label();
    qrHint->setText("Scan to Configure");
    qrHint->setFontSize(14);
    qrHint->setTextColor(colors::kTextSecondary);
    right->addView(qrHint);
    card->addView(right);

    modalOverlay_->addView(card);
    modalOverlay_->setVisibility(brls::Visibility::VISIBLE);
    if (firstBtn) brls::Application::giveFocus(firstBtn);
}

void HomeActivity::renderAddonsView() {
    if (!contentHost_) return;
    clearContentHostSafely();

    auto* wrap = new brls::Box(brls::Axis::COLUMN);
    wrap->setWidthPercentage(100);
    wrap->setHeightPercentage(100);
    wrap->setPadding(28, 48, 20, 48);

    auto* hdrRow = new brls::Box(brls::Axis::ROW);
    hdrRow->setJustifyContent(brls::JustifyContent::SPACE_BETWEEN);
    hdrRow->setAlignItems(brls::AlignItems::CENTER);
    hdrRow->setMargins(0, 0, 14, 0);

    auto* title = new brls::Label();
    title->setText(tr("ADDONS", "Addons"));
    title->setFontSize(28);
    title->setTextColor(colors::kWhite90);
    hdrRow->addView(title);

    auto* btnGroup = new brls::Box(brls::Axis::ROW);
    auto* installBtn = new TheaterButton(
        "+ Install URL", 160.0f, 42.0f, TheaterButton::Variant::GLASS,
        [this]() {
            openTextPromptModal("Install Addon (manifest.json URL)", "", "https://.../manifest.json",
                [this](const std::string& url) {
                    if (url.empty()) return;
                    brls::Application::notify("Installing addon...");
                    auto alive = alive_;
                    std::thread([this, alive, url]() {
                        std::string err;
                        bool ok = StremioClient::instance().installAddon(url, &err);
                        brls::sync([this, alive, ok, err]() {
                            if (!alive->load()) return;
                            brls::Application::notify(ok ? "Addon installed!" : ("Error: " + err));
                            if (activeTab_ == Tab::ADDONS) renderAddonsView();
                        });
                    }).detach();
                });
        });
    installBtn->setMargins(0, 12, 0, 0);
    btnGroup->addView(installBtn);

    auto* syncBtn = new TheaterButton(
        tr("STREMIO_TV_ADDONS_SYNC_ADDONS", "Sync Addons"), 190.0f, 42.0f, TheaterButton::Variant::SURFACE,
        [this]() {
            if (!StremioClient::instance().isLoggedIn()) {
                brls::sync([this]() { switchTab(Tab::SETTINGS); });
                return;
            }
            brls::Application::notify("Syncing Stremio Cloud Addons...");
            auto alive = alive_;
            std::thread([this, alive]() {
                StremioClient::instance().syncCloudAccount();
                brls::sync([this, alive]() {
                    if (!alive->load()) return;
                    brls::Application::notify(tr("STREMIO_TV_ADDONS_SYNC_SUCCESS", "Addons synced!"));
                    if (activeTab_ == Tab::ADDONS) renderAddonsView();
                });
            }).detach();
        });
    btnGroup->addView(syncBtn);
    hdrRow->addView(btnGroup);
    wrap->addView(hdrRow);

    // Filter tabs (All / Catalog / Streams / Subtitles)
    auto* filterRow = new brls::Box(brls::Axis::ROW);
    filterRow->setMargins(0, 0, 14, 0);
    filterRow->addView(new TheaterSegmentTab(tr("TYPE_ALL", "All"), addonFilter_ == "all", [this]() {
        addonFilter_ = "all";
        brls::sync([this]() { renderAddonsView(); });
    }));
    filterRow->addView(new TheaterSegmentTab("Catalog", addonFilter_ == "catalog", [this]() {
        addonFilter_ = "catalog";
        brls::sync([this]() { renderAddonsView(); });
    }));
    filterRow->addView(new TheaterSegmentTab(tr("STREAMS", "Streams"), addonFilter_ == "stream", [this]() {
        addonFilter_ = "stream";
        brls::sync([this]() { renderAddonsView(); });
    }));
    filterRow->addView(new TheaterSegmentTab(tr("SUBTITLES", "Subtitles"), addonFilter_ == "subtitles", [this]() {
        addonFilter_ = "subtitles";
        brls::sync([this]() { renderAddonsView(); });
    }));
    wrap->addView(filterRow);

    auto* scroll = new brls::ScrollingFrame();
    scroll->setGrow(1.0f);
    scroll->setScrollingIndicatorVisible(false);
    auto* list = new brls::Box(brls::Axis::COLUMN);
    list->setWidthPercentage(100);

    class AddonRowCard : public brls::Box {
    public:
        AddonRowCard(std::string title, std::string sub, std::string caps, bool isStream, std::function<void()> onClick)
            : brls::Box(brls::Axis::ROW),
              title_(std::move(title)),
              sub_(std::move(sub)),
              caps_(std::move(caps)),
              isStream_(isStream),
              onClick_(std::move(onClick)) {
            setFocusable(true);
            setHideHighlight(true);
            setWidthPercentage(100);
            setHeight(70);
            setMargins(0, 0, 10, 0);
            registerClickAction([this](brls::View*) {
                if (onClick_) onClick_();
                return true;
            });
        }
        void onFocusGained() override { brls::Box::onFocusGained(); focused_ = true; }
        void onFocusLost() override { brls::Box::onFocusLost(); focused_ = false; }
        void draw(NVGcontext* vg, float x, float y, float width, float height,
                  brls::Style, brls::FrameContext*) override {
            nvgSave(vg);
            nvgShapeAntiAlias(vg, 1);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, width, height, 8.0f);
            nvgFillColor(vg, focused_ ? colors::kBgSurfaceHi : colors::kBgSurface);
            nvgFill(vg);

            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            nvgFontSize(vg, 16.5f);
            nvgFillColor(vg, focused_ ? colors::kWhite : colors::kWhite90);
            nvgIntersectScissor(vg, x + 20.0f, y + 8.0f, width - 220.0f, height - 16.0f);
            nvgText(vg, x + 20.0f, y + 14.0f, title_.c_str(), nullptr);

            nvgFontSize(vg, 13.0f);
            nvgFillColor(vg, colors::kTextSecondary);
            nvgText(vg, x + 20.0f, y + 39.0f, sub_.c_str(), nullptr);
            nvgRestore(vg);

            nvgSave(vg);
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 12.5f);
            nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, isStream_ ? colors::kGreen : colors::kBlueMuted);
            nvgText(vg, x + width - 22.0f, y + height * 0.5f, caps_.c_str(), nullptr);
            nvgRestore(vg);
        }
    private:
        std::string title_, sub_, caps_;
        bool isStream_ = false;
        bool focused_  = false;
        std::function<void()> onClick_;
    };

    for (const auto& a : StremioClient::instance().addons()) {
        if (addonFilter_ == "catalog" && !a.supportsCatalog) continue;
        if (addonFilter_ == "stream" && !a.supportsStream) continue;
        if (addonFilter_ == "subtitles" && !a.supportsSubtitles) continue;
        std::string t = a.name + (a.version.empty() ? "" : ("   v" + a.version));
        std::string d = a.description.empty() ? a.id : a.description;
        std::string caps;
        if (a.supportsStream) caps += "STREAMS  ";
        if (a.supportsCatalog) caps += "CATALOG  ";
        if (a.supportsSubtitles) caps += "SUBS";
        if (caps.empty()) caps = "META";
        AddonManifest copy = a;
        list->addView(new AddonRowCard(std::move(t), std::move(d), std::move(caps), a.supportsStream,
                                       [this, copy]() { openAddonDetailModal(copy); }));
    }

    scroll->setContentView(list);
    wrap->addView(scroll);
    contentHost_->addView(wrap);
}

void HomeActivity::refreshRailLabels() {
    const std::vector<std::string> labels = {
        tr("STREMIO_TV_NAV_SEARCH", "Search"),
        tr("STREMIO_TV_NAV_HOME", "Home"),
        tr("STREMIO_TV_NAV_MOVIES", "Movies"),
        tr("STREMIO_TV_NAV_SERIES", "Series"),
        tr("STREMIO_TV_NAV_DISCOVER", "Discover"),
        tr("STREMIO_TV_NAV_LIBRARY", "Library"),
        tr("STREMIO_TV_NAV_ADDONS", "Addons"),
        tr("STREMIO_TV_NAV_SETTINGS", "Settings"),
    };
    for (size_t i = 0; i < railBtns_.size() && i < labels.size(); ++i) {
        railBtns_[i]->setLabel(labels[i]);
    }
}

void HomeActivity::renderSettingsView(int sectionIdx, int focusOptionIdx) {
    if (!contentHost_) return;
    if (sectionIdx >= 0) settingsSection_ = sectionIdx;
    clearContentHostSafely();
    qrPolling_.store(false);
    qrView_      = nullptr;
    qrCodeLbl_   = nullptr;
    qrStatusLbl_ = nullptr;

    // Exact 1:1 stremio-theater Settings two-column layout:
    // Left: Section selector (Account / Interface / Playback / About)
    // Right: Crisp .option-XIrJQ option rows (label left, value right, OK cycles & saves!)
    class SettingsNavRow : public brls::Box {
    public:
        SettingsNavRow(std::string label, bool active, std::function<void()> onClick)
            : brls::Box(brls::Axis::ROW), label_(std::move(label)), active_(active), onClick_(std::move(onClick)) {
            setFocusable(true);
            setHideHighlight(true);
            setWidthPercentage(100);
            setHeight(50);
            setMargins(0, 0, 8, 0);
            registerClickAction([this](brls::View*) {
                if (onClick_) onClick_();
                return true;
            });
        }
        void onFocusGained() override { brls::Box::onFocusGained(); focused_ = true; }
        void onFocusLost() override { brls::Box::onFocusLost(); focused_ = false; }
        void draw(NVGcontext* vg, float x, float y, float width, float height,
                  brls::Style, brls::FrameContext*) override {
            nvgSave(vg);
            nvgShapeAntiAlias(vg, 1);
            if (focused_ || active_) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, x, y, width, height, 8.0f);
                nvgFillColor(vg, focused_ ? nvgRGBA(255, 255, 255, 42) : nvgRGBA(255, 255, 255, 18));
                nvgFill(vg);
            }
            if (active_) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, x + 2.0f, y + 12.0f, 3.5f, height - 24.0f, 2.0f);
                nvgFillColor(vg, colors::kWhite);
                nvgFill(vg);
            }
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 17.0f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, (focused_ || active_) ? colors::kWhite : colors::kTextSecondary);
            nvgText(vg, x + 18.0f, y + height * 0.5f, label_.c_str(), nullptr);
            nvgRestore(vg);
        }
    private:
        std::string label_;
        bool active_  = false;
        bool focused_ = false;
        std::function<void()> onClick_;
    };

    class SettingOptionRow : public brls::Box {
    public:
        SettingOptionRow(std::string label, std::string value, std::function<void()> onClick)
            : brls::Box(brls::Axis::ROW), label_(std::move(label)), value_(std::move(value)), onClick_(std::move(onClick)) {
            setFocusable(true);
            setHideHighlight(true);
            setWidthPercentage(100);
            setHeight(56);
            setMargins(0, 0, 10, 0);
            registerClickAction([this](brls::View*) {
                if (onClick_) onClick_();
                return true;
            });
        }
        void onFocusGained() override { brls::Box::onFocusGained(); focused_ = true; }
        void onFocusLost() override { brls::Box::onFocusLost(); focused_ = false; }
        void draw(NVGcontext* vg, float x, float y, float width, float height,
                  brls::Style, brls::FrameContext*) override {
            nvgSave(vg);
            nvgShapeAntiAlias(vg, 1);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, width, height, 8.0f);
            nvgFillColor(vg, focused_ ? colors::kBgSurfaceHi : colors::kBgSurface);
            nvgFill(vg);
            if (focused_) {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, x + 0.5f, y + 0.5f, width - 1.0f, height - 1.0f, 8.0f);
                nvgStrokeColor(vg, nvgRGBA(255, 255, 255, 190));
                nvgStrokeWidth(vg, 2.0f);
                nvgStroke(vg);
            }
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 16.5f);
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, focused_ ? colors::kWhite : colors::kWhite90);
            nvgText(vg, x + 20.0f, y + height * 0.5f, label_.c_str(), nullptr);

            if (!value_.empty()) {
                nvgFontSize(vg, 15.5f);
                nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
                nvgFillColor(vg, focused_ ? colors::kGreen : colors::kTextSecondary);
                nvgText(vg, x + width - 22.0f, y + height * 0.5f, value_.c_str(), nullptr);
            }
            nvgRestore(vg);
        }
    private:
        std::string label_, value_;
        bool focused_ = false;
        std::function<void()> onClick_;
    };

    auto* outer = new brls::Box(brls::Axis::COLUMN);
    outer->setWidthPercentage(100);
    outer->setHeightPercentage(100);
    outer->setPadding(34, 52, 28, 48);

    auto* pageTitle = new brls::Label();
    pageTitle->setText(tr("STREMIO_TV_NAV_SETTINGS", "Settings"));
    pageTitle->setFontSize(30);
    pageTitle->setTextColor(colors::kWhite90);
    pageTitle->setMargins(0, 0, 22, 0);
    outer->addView(pageTitle);

    auto* columns = new brls::Box(brls::Axis::ROW);
    columns->setWidthPercentage(100);
    columns->setGrow(1.0f);

    // ── Left Column: Official Stremio TV Settings Sections ──
    auto* leftCol = new brls::Box(brls::Axis::COLUMN);
    leftCol->setWidth(240);
    leftCol->setMargins(0, 36, 0, 0);

    const std::vector<std::string> secNames = {
        tr("ACCOUNT", "Account"),
        tr("INTERFACE", "Interface"),
        tr("PLAYBACK", "Playback"),
        tr("SETTINGS_NAV_STREAMING", "Streaming"),
        tr("ABOUT", "About"),
    };
    brls::View* activeNavBtn = nullptr;
    for (int i = 0; i < static_cast<int>(secNames.size()); ++i) {
        auto* nav = new SettingsNavRow(secNames[i], i == settingsSection_, [this, i]() {
            brls::sync([this, i]() { renderSettingsView(i); });
        });
        if (i == settingsSection_) activeNavBtn = nav;
        leftCol->addView(nav);
    }
    columns->addView(leftCol);

    // ── Right Column: Active Section Options ──
    auto* rightScroll = new brls::ScrollingFrame();
    rightScroll->setGrow(1.0f);
    rightScroll->setHeightPercentage(100);
    rightScroll->setScrollingIndicatorVisible(false);

    auto* rightCol = new brls::Box(brls::Axis::COLUMN);
    rightCol->setWidthPercentage(100);
    rightCol->setPadding(2, 16, 48, 2);

    auto addGroupTitle = [&](const std::string& t) {
        auto* l = new brls::Label();
        l->setText(t);
        l->setFontSize(14.5f);
        l->setTextColor(colors::kTextMuted);
        l->setMargins(10, 0, 10, 4);
        rightCol->addView(l);
    };

    auto cfg  = AppSettings::instance().get();
    auto sess = StremioClient::instance().session();

    std::vector<brls::View*> optionRows;
    auto addOpt = [&](const std::string& label, const std::string& value, std::function<void()> fn) {
        auto* row = new SettingOptionRow(label, value, std::move(fn));
        optionRows.push_back(row);
        rightCol->addView(row);
    };

    auto cycleVec = [](const std::vector<std::string>& v, const std::string& cur) {
        for (size_t i = 0; i < v.size(); ++i) {
            if (v[i] == cur) return v[(i + 1) % v.size()];
        }
        return v[0];
    };

    if (settingsSection_ == 0) {
        // ── SECTION 0: ACCOUNT ──
        if (sess.isLoggedIn()) {
            addGroupTitle(tr("ACCOUNT", "Account"));
            addOpt(
                sess.email.empty() ? "Stremio Account" : sess.email,
                std::to_string(StremioClient::instance().addons().size()) + " " + tr("STREMIO_TV_NAV_ADDONS", "Addons") +
                    "  •  " + std::to_string(StremioClient::instance().libraryItems().size()) + " " + tr("STREMIO_TV_NAV_LIBRARY", "Library"),
                nullptr);

            addOpt(
                tr("STREMIO_TV_ADDONS_SYNC_ADDONS", "Sync Addons"),
                "OK",
                [this]() {
                    brls::Application::notify(tr("STREMIO_TV_ADDONS_SYNC_ADDONS", "Syncing Stremio Cloud..."));
                    loadBoardAsync(true);
                });

            addOpt(
                tr("SETTINGS_STORAGE_BUTTON", "Clear Local Cache"),
                std::to_string(ImageCache::instance().currentGpuBytes() / (1024 * 1024)) + " MB",
                [this]() {
                    if (auto* vg = brls::Application::getNVGContext()) {
                        ImageCache::instance().clearGpu(vg);
                    }
                    heroMetaCache_.clear();
                    brls::Application::notify(tr("CLEAR_DATA", "Cache cleared!"));
                    brls::sync([this]() { renderSettingsView(0, 2); });
                });

            addOpt(
                tr("SETTINGS_ACCOUNT_SETTINGS", "Account & Trakt (QR)"),
                "stremio.com",
                [this]() {
                    if (!modalOverlay_) return;
                    modalOverlay_->clearViews();
                    modalOpen_ = true;
                    auto* card = new brls::Box(brls::Axis::COLUMN);
                    card->setWidth(440);
                    card->setPadding(28, 32, 24, 32);
                    card->setCornerRadius(14);
                    card->setBackgroundColor(colors::kBgSurface);
                    card->setAlignItems(brls::AlignItems::CENTER);
                    auto* l = new brls::Label();
                    l->setText(tr("SETTINGS_ACCOUNT_SETTINGS", "Stremio Account & Trakt"));
                    l->setFontSize(20);
                    l->setTextColor(colors::kWhite);
                    l->setMargins(0, 0, 16, 0);
                    card->addView(l);
                    auto* qr = new QrCodeView();
                    qr->setData("https://www.stremio.com/acc-settings");
                    qr->setMargins(0, 0, 14, 0);
                    card->addView(qr);
                    auto* closeB = new TheaterButton(tr("BUTTON_CLOSE", "Close"), 200.0f, 42.0f,
                                                     TheaterButton::Variant::GLASS, [this]() { closeOverlayModal(); });
                    card->addView(closeB);
                    modalOverlay_->addView(card);
                    modalOverlay_->setVisibility(brls::Visibility::VISIBLE);
                    brls::Application::giveFocus(closeB);
                });

            addOpt(
                tr("LOGOUT", "Log Out"),
                "",
                [this]() {
                    StremioClient::instance().logout();
                    brls::Application::notify(tr("LOGOUT", "Logged out"));
                    brls::sync([this]() { renderSettingsView(0, -1); });
                });
        } else if (showEmailLogin_) {
            addGroupTitle(tr("LOG_IN", "Log In") + "  •  Email & Password");
            addOpt("Email", loginEmail_.empty() ? "Tap to enter email" : loginEmail_, [this]() {
                openTextPromptModal("Stremio Email", loginEmail_, "you@example.com", [this](const std::string& v) {
                    loginEmail_ = v;
                    renderSettingsView(0, 0);
                });
            });
            addOpt("Password", loginPass_.empty() ? "Tap to enter password" : std::string(loginPass_.size(), '*'), [this]() {
                openTextPromptModal("Stremio Password", loginPass_, "Password", [this](const std::string& v) {
                    loginPass_ = v;
                    renderSettingsView(0, 1);
                });
            });
            addOpt(tr("LOG_IN", "Sign In"), "OK", [this]() {
                if (loginEmail_.empty() || loginPass_.empty()) {
                    brls::Application::notify("Enter email and password first");
                    return;
                }
                brls::Application::notify("Signing in...");
                auto alive = alive_;
                std::string em = loginEmail_, pw = loginPass_;
                std::thread([this, alive, em, pw]() {
                    std::string err;
                    bool ok = StremioClient::instance().loginWithPassword(em, pw, &err);
                    brls::sync([this, alive, ok, err]() {
                        if (!alive->load()) return;
                        if (ok) {
                            loginPass_.clear();
                            showEmailLogin_ = false;
                            brls::Application::notify("Signed in! Synced Stremio Cloud!");
                            switchTab(Tab::HOME);
                            loadBoardAsync(false);
                        } else {
                            brls::Application::notify(err.empty() ? tr("LOGIN_FAILED", "Login failed") : err);
                        }
                    });
                }).detach();
            });
            addOpt("← " + tr("LOGIN_SCAN_QR_CODE", "Back to QR Code Login"), "", [this]() {
                showEmailLogin_ = false;
                brls::sync([this]() { renderSettingsView(0, -1); });
            });
        } else {
            auto* qrWrap = new brls::Box(brls::Axis::COLUMN);
            qrWrap->setWidthPercentage(100);
            qrWrap->setAlignItems(brls::AlignItems::CENTER);
            qrWrap->setPadding(6, 0, 12, 0);

            auto* h1 = new brls::Label();
            h1->setText(tr("LOG_IN", "Log in to Stremio"));
            h1->setFontSize(26);
            h1->setTextColor(colors::kWhite90);
            h1->setMargins(0, 0, 12, 0);
            qrWrap->addView(h1);

            qrView_ = new QrCodeView();
            qrView_->setMargins(0, 0, 10, 0);
            qrWrap->addView(qrView_);

            qrCodeLbl_ = new brls::Label();
            qrCodeLbl_->setText("----");
            qrCodeLbl_->setFontSize(32);
            qrCodeLbl_->setTextColor(colors::kWhite);
            qrCodeLbl_->setMargins(0, 0, 8, 0);
            qrWrap->addView(qrCodeLbl_);

            auto* step1 = new brls::Label();
            step1->setText("1. https://link.stremio.com");
            step1->setFontSize(15.5f);
            step1->setTextColor(colors::kTextSecondary);
            step1->setMargins(0, 0, 4, 0);
            qrWrap->addView(step1);

            qrStatusLbl_ = new brls::Label();
            qrStatusLbl_->setText("...");
            qrStatusLbl_->setFontSize(14.0f);
            qrStatusLbl_->setTextColor(colors::kTextMuted);
            qrStatusLbl_->setMargins(4, 0, 14, 0);
            qrWrap->addView(qrStatusLbl_);

            auto* emailBtn = new TheaterButton(tr("SETTINGS_IMPORT_ACCOUNT_OR_EMAIL", "Or use email"),
                                               240.0f, 42.0f, TheaterButton::Variant::SURFACE, [this]() {
                qrPolling_.store(false);
                showEmailLogin_ = true;
                brls::sync([this]() { renderSettingsView(0, 0); });
            });
            qrWrap->addView(emailBtn);

            rightCol->addView(qrWrap);
            startQrLoginFlow();
        }
    } else if (settingsSection_ == 1) {
        // ── SECTION 1: INTERFACE ──
        addGroupTitle(tr("INTERFACE", "Interface"));

        addOpt(
            tr("SETTINGS_UI_LANGUAGE", "UI Language"),
            I18n::instance().localeDisplayName(),
            [this]() {
                const auto& locs = I18n::supportedLocales();
                auto cur = AppSettings::instance().get();
                size_t nextIdx = 0;
                for (size_t i = 0; i < locs.size(); ++i) {
                    if (locs[i].code == cur.uiLanguage) { nextIdx = (i + 1) % locs.size(); break; }
                }
                cur.uiLanguage = locs[nextIdx].code;
                AppSettings::instance().update(cur);
                I18n::instance().setLocale(cur.uiLanguage);
                refreshRailLabels();
                brls::sync([this]() { renderSettingsView(1, 0); });
            });

        addOpt(
            tr("THEME", "Theme"),
            AppSettings::themeLabel(cfg.theme),
            [this, cycleVec]() {
                static const std::vector<std::string> kThemes = {
                    "default", "oled_black", "midnight", "aurora", "ember", "plum", "graphite"
                };
                auto cur = AppSettings::instance().get();
                cur.theme = cycleVec(kThemes, cur.theme);
                AppSettings::instance().update(cur);
                applyStremioTheme(cur.theme);
                ImageCache::instance().setVignetteBgColor(
                    static_cast<uint8_t>(colors::kBgDeep.r * 255.0f + 0.5f),
                    static_cast<uint8_t>(colors::kBgDeep.g * 255.0f + 0.5f),
                    static_cast<uint8_t>(colors::kBgDeep.b * 255.0f + 0.5f));
                if (auto* vg = brls::Application::getNVGContext()) {
                    ImageCache::instance().clearGpu(vg);
                }
                brls::sync([this]() { renderSettingsView(1, 1); });
            });

        addOpt(
            tr("SETTINGS_SHOW_TITLE_UNDER_CATALOG_ITEMS", "Show titles on posters"),
            cfg.showTitlesUnderPosters ? tr("ON", "ON") : tr("OFF", "OFF"),
            [this]() {
                auto cur = AppSettings::instance().get();
                cur.showTitlesUnderPosters = !cur.showTitlesUnderPosters;
                AppSettings::instance().update(cur);
                brls::sync([this]() { renderSettingsView(1, 2); });
            });

        addOpt(
            tr("SETTINGS_SHOW_SPOTLIGHT", "Show Home Spotlight"),
            cfg.showSpotlight ? tr("ON", "ON") : tr("OFF", "OFF"),
            [this]() {
                auto cur = AppSettings::instance().get();
                cur.showSpotlight = !cur.showSpotlight;
                AppSettings::instance().update(cur);
                brls::sync([this]() { renderSettingsView(1, 3); });
            });

        addOpt(
            tr("SETTINGS_BLUR_UNWATCHED_IMAGE", "Hide spoilers on unwatched episodes"),
            cfg.blurUnwatchedThumbs ? tr("ON", "ON") : tr("OFF", "OFF"),
            [this]() {
                auto cur = AppSettings::instance().get();
                cur.blurUnwatchedThumbs = !cur.blurUnwatchedThumbs;
                AppSettings::instance().update(cur);
                brls::sync([this]() { renderSettingsView(1, 4); });
            });

        addOpt(
            tr("SETTINGS_PLAYER_SHOW_CLOCK", "Show clock & Ends At in player"),
            cfg.showPlayerClock ? tr("ON", "ON") : tr("OFF", "OFF"),
            [this]() {
                auto cur = AppSettings::instance().get();
                cur.showPlayerClock = !cur.showPlayerClock;
                AppSettings::instance().update(cur);
                brls::sync([this]() { renderSettingsView(1, 5); });
            });

        addOpt(
            "FPS / Performance HUD",
            cfg.showFpsHud ? tr("ON", "ON") : tr("OFF", "OFF"),
            [this]() {
                auto cur = AppSettings::instance().get();
                cur.showFpsHud = !cur.showFpsHud;
                AppSettings::instance().update(cur);
                brls::sync([this]() { renderSettingsView(1, 6); });
            });
    } else if (settingsSection_ == 2) {
        // ── SECTION 2: PLAYBACK (Subtitles + Live Preview + Audio + Controls) ──
        addGroupTitle(tr("SUBTITLES", "Subtitles"));

        // Live Subtitle Style Preview Box!
        class SubPreviewBox : public brls::View {
        public:
            explicit SubPreviewBox(SettingsData s) : s_(std::move(s)) {
                setWidthPercentage(100);
                setHeight(82);
                setMargins(0, 0, 12, 0);
            }
            void draw(NVGcontext* vg, float x, float y, float w, float h, brls::Style, brls::FrameContext*) override {
                nvgSave(vg);
                nvgShapeAntiAlias(vg, 1);
                NVGpaint bg = nvgLinearGradient(vg, x, y, x + w, y + h,
                                                nvgRGB(24, 28, 44), nvgRGB(14, 14, 22));
                nvgBeginPath(vg);
                nvgRoundedRect(vg, x, y, w, h, 8.0f);
                nvgFillPaint(vg, bg);
                nvgFill(vg);

                std::string sample = tr("SETTINGS_SUBTITLES_PREVIEW_TEXT", "I will be there in a few minutes.");
                float fs = std::min(30.0f, static_cast<float>(s_.subFontSize) * 0.78f);
                nvgFontFaceId(vg, brls::Application::getDefaultFont());
                nvgFontSize(vg, fs);
                nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                float cx = x + w * 0.5f, cy = y + h * 0.52f;

                NVGcolor bgC = AppSettings::bgColorValue(s_.subBgColor, s_.subBgOpacity);
                if (bgC.a > 0.01f) {
                    float tb[4] = {0};
                    nvgTextBounds(vg, cx, cy, sample.c_str(), nullptr, tb);
                    nvgBeginPath(vg);
                    nvgRoundedRect(vg, tb[0] - 10.0f, tb[1] - 4.0f, (tb[2] - tb[0]) + 20.0f, (tb[3] - tb[1]) + 8.0f, 5.0f);
                    nvgFillColor(vg, bgC);
                    nvgFill(vg);
                }
                NVGcolor outC = AppSettings::outlineColorValue(s_.subOutlineColor);
                if (outC.a > 0.01f) {
                    nvgFillColor(vg, outC);
                    nvgText(vg, cx - 1.4f, cy, sample.c_str(), nullptr);
                    nvgText(vg, cx + 1.4f, cy, sample.c_str(), nullptr);
                    nvgText(vg, cx, cy - 1.4f, sample.c_str(), nullptr);
                    nvgText(vg, cx, cy + 1.4f, sample.c_str(), nullptr);
                }
                nvgFillColor(vg, AppSettings::textColorValue(s_.subTextColor));
                nvgText(vg, cx, cy, sample.c_str(), nullptr);
                nvgRestore(vg);
            }
        private:
            SettingsData s_;
        };
        rightCol->addView(new SubPreviewBox(cfg));

        auto colorLabel = [](const std::string& c) -> std::string {
            if (c == "yellow")    return tr("SETTINGS_SUBTITLES_COLOR_YELLOW", "Yellow");
            if (c == "cyan")      return tr("SETTINGS_SUBTITLES_COLOR_CYAN", "Cyan");
            if (c == "green")     return tr("SETTINGS_SUBTITLES_COLOR_GREEN", "Green");
            if (c == "blue")      return tr("SETTINGS_SUBTITLES_COLOR_BLUE", "Blue");
            if (c == "red")       return tr("SETTINGS_SUBTITLES_COLOR_RED", "Red");
            if (c == "magenta")   return tr("SETTINGS_SUBTITLES_COLOR_MAGENTA", "Magenta");
            if (c == "black")     return tr("SETTINGS_SUBTITLES_COLOR_BLACK", "Black");
            if (c == "gray")      return "Gray";
            if (c == "dark_gray") return "Dark Gray";
            if (c == "semi")      return "Semi-Black";
            if (c == "none")      return tr("NONE", "None");
            return tr("SETTINGS_SUBTITLES_COLOR_WHITE", "White");
        };

        int optIdx = 0;
        addOpt(tr("DEFAULT_LANGUAGE", "Default Language"), AppSettings::langCodeLabel(cfg.subDefaultLang),
               [this, cycleVec, i = optIdx++]() {
                   static const std::vector<std::string> kSubLangs = {"pob", "por", "eng", "spa", "fre", "ger", "ita", "off"};
                   auto cur = AppSettings::instance().get();
                   cur.subDefaultLang = cycleVec(kSubLangs, cur.subDefaultLang);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("DEFAULT_SECONDARY_LANGUAGE", "Secondary Language"), AppSettings::langCodeLabel(cfg.subSecondaryLang),
               [this, cycleVec, i = optIdx++]() {
                   static const std::vector<std::string> kSecLangs = {"eng", "pob", "por", "spa", "fre", "off"};
                   auto cur = AppSettings::instance().get();
                   cur.subSecondaryLang = cycleVec(kSecLangs, cur.subSecondaryLang);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("SETTINGS_SUBTITLES_SHOW_ONLY_PREFERRED_LANGS", "Only preferred subtitle languages"),
               cfg.subOnlyPreferred ? tr("ON", "ON") : tr("OFF", "OFF"),
               [this, i = optIdx++]() {
                   auto cur = AppSettings::instance().get();
                   cur.subOnlyPreferred = !cur.subOnlyPreferred;
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("SIZE", "Size"), std::to_string(cfg.subFontSize) + "px",
               [this, i = optIdx++]() {
                   auto cur = AppSettings::instance().get();
                   cur.subFontSize = (cur.subFontSize < 27) ? 30 : (cur.subFontSize < 33 ? 36 : (cur.subFontSize < 39 ? 42 : 24));
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("PLAYER_SUBTITLES_VERTICAL_POSITION", "Vertical Position"), std::to_string(cfg.subVerticalPos) + "%",
               [this, i = optIdx++]() {
                   auto cur = AppSettings::instance().get();
                   cur.subVerticalPos = (cur.subVerticalPos >= 25) ? 5 : (cur.subVerticalPos + 5);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("TEXT_COLOR", "Text Color"), colorLabel(cfg.subTextColor),
               [this, cycleVec, i = optIdx++]() {
                   static const std::vector<std::string> kCols = {"white", "yellow", "cyan", "green", "blue", "red", "magenta", "black"};
                   auto cur = AppSettings::instance().get();
                   cur.subTextColor = cycleVec(kCols, cur.subTextColor);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("OUTLINE_COLOR", "Outline Color"), colorLabel(cfg.subOutlineColor),
               [this, cycleVec, i = optIdx++]() {
                   static const std::vector<std::string> kCols = {"black", "gray", "white", "none"};
                   auto cur = AppSettings::instance().get();
                   cur.subOutlineColor = cycleVec(kCols, cur.subOutlineColor);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("BACKGROUND_COLOR", "Background Color"), colorLabel(cfg.subBgColor),
               [this, cycleVec, i = optIdx++]() {
                   static const std::vector<std::string> kBgs = {"none", "black", "dark_gray", "white"};
                   auto cur = AppSettings::instance().get();
                   cur.subBgColor = cycleVec(kBgs, cur.subBgColor);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("SETTINGS_SUBTITLES_OPACITY_BACKGROUND", "Background Opacity"), std::to_string(cfg.subBgOpacity) + "%",
               [this, i = optIdx++]() {
                   auto cur = AppSettings::instance().get();
                   cur.subBgOpacity = (cur.subBgOpacity >= 100) ? 0 : (cur.subBgOpacity + 25);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addGroupTitle(tr("AUDIO", "Audio"));

        addOpt(tr("SETTINGS_DEFAULT_AUDIO_TRACK", "Default Audio Track"), AppSettings::langCodeLabel(cfg.audioDefaultLang),
               [this, cycleVec, i = optIdx++]() {
                   static const std::vector<std::string> kAud = {"orig", "por", "eng", "spa", "fre", "ger", "ita", "jpn"};
                   auto cur = AppSettings::instance().get();
                   cur.audioDefaultLang = cycleVec(kAud, cur.audioDefaultLang);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("SETTINGS_SECONDARY_AUDIO_TRACK", "Secondary Audio Track"), AppSettings::langCodeLabel(cfg.audioSecondaryLang),
               [this, cycleVec, i = optIdx++]() {
                   static const std::vector<std::string> kAud2 = {"eng", "por", "spa", "jpn", "off"};
                   auto cur = AppSettings::instance().get();
                   cur.audioSecondaryLang = cycleVec(kAud2, cur.audioSecondaryLang);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addGroupTitle(tr("PLAYBACK", "Playback"));

        addOpt(tr("STREMIO_TV_PLAYER_VIDEO_SCALING", "Default Video Scale"), AppSettings::videoScaleLabel(cfg.videoScaleMode),
               [this, cycleVec, i = optIdx++]() {
                   static const std::vector<std::string> kSc = {"fit", "crop", "stretch", "original"};
                   auto cur = AppSettings::instance().get();
                   cur.videoScaleMode = cycleVec(kSc, cur.videoScaleMode);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("SEEK_TIME_DURATION", "Seek Time Duration"), std::to_string(cfg.seekDurationSec) + "s",
               [this, i = optIdx++]() {
                   auto cur = AppSettings::instance().get();
                   cur.seekDurationSec = (cur.seekDurationSec == 10) ? 15 : (cur.seekDurationSec == 15 ? 30 : 10);
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("AUTO_PLAY", "Auto-play next episode"), cfg.autoPlayNext ? tr("ON", "ON") : tr("OFF", "OFF"),
               [this, i = optIdx++]() {
                   auto cur = AppSettings::instance().get();
                   cur.autoPlayNext = !cur.autoPlayNext;
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("SETTINGS_NEXT_VIDEO_POPUP_DURATION", "Next Video Popup"),
               cfg.nextVideoPopupSec == 0 ? tr("OFF", "OFF") : (std::to_string(cfg.nextVideoPopupSec) + "s"),
               [this, i = optIdx++]() {
                   auto cur = AppSettings::instance().get();
                   cur.nextVideoPopupSec = (cur.nextVideoPopupSec == 15) ? 30
                                           : (cur.nextVideoPopupSec == 30 ? 45
                                           : (cur.nextVideoPopupSec == 45 ? 60
                                           : (cur.nextVideoPopupSec == 60 ? 0 : 15)));
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });

        addOpt(tr("PLAYER_SKIP_INTRO", "Skip Intro / Outro (IntroDB)"),
               cfg.skipIntroEnabled ? tr("ON", "ON") : tr("OFF", "OFF"),
               [this, i = optIdx++]() {
                   auto cur = AppSettings::instance().get();
                   cur.skipIntroEnabled = !cur.skipIntroEnabled;
                   AppSettings::instance().update(cur);
                   brls::sync([this, i]() { renderSettingsView(2, i); });
               });
    } else if (settingsSection_ == 3) {
        // ── SECTION 3: STREAMING SERVER (Unlocks P2P torrents via user's PC/NAS Stremio Server!) ──
        addGroupTitle(tr("SETTINGS_GROUP_STREAMING_SERVER", "Streaming Server"));

        addOpt(
            tr("STREMIO_TV_SETTINGS_SERVER_URL", "Streaming Server URL"),
            cfg.streamingServerUrl.empty() ? tr("OFF", "Not Set") : cfg.streamingServerUrl,
            [this]() {
                auto cur = AppSettings::instance().get();
                openTextPromptModal(tr("SETTINGS_SERVER_CONFIGURE_TITLE", "Remote Stremio Streaming Server URL"),
                                    cur.streamingServerUrl, "http://192.168.1.100:11470",
                                    [this](const std::string& url) {
                                        auto c = AppSettings::instance().get();
                                        c.streamingServerUrl = url;
                                        AppSettings::instance().update(c);
                                        renderSettingsView(3, 0);
                                    });
            });

        addOpt(
            tr("SETTINGS_SERVER_STATUS_ONLINE", "Test Server Connection"),
            "OK",
            [this]() {
                auto url = AppSettings::instance().get().streamingServerUrl;
                if (url.empty()) {
                    brls::Application::notify("Configure a LAN Streaming Server URL first");
                    return;
                }
                brls::Application::notify("Testing " + url + " ...");
                auto alive = alive_;
                std::thread([alive, url]() {
                    std::string ver;
                    bool ok = StremioClient::instance().checkStreamingServer(url, &ver);
                    brls::sync([alive, ok, ver]() {
                        if (!alive->load()) return;
                        brls::Application::notify(ok ? ("Server Online (" + ver + ")") : "Server Unreachable");
                    });
                }).detach();
            });

        addOpt(
            tr("CLEAR", "Clear Server URL"),
            "",
            [this]() {
                auto cur = AppSettings::instance().get();
                cur.streamingServerUrl.clear();
                AppSettings::instance().update(cur);
                brls::sync([this]() { renderSettingsView(3, 0); });
            });
    } else {
        // ── SECTION 4: ABOUT & LG REMOTE SHORTCUTS ──
        addGroupTitle(tr("ABOUT", "About"));
        addOpt(tr("SETTINGS_APP_VERSION", "App Version"), "v1.3.1 (Cinema Launch Intro + 60fps)", nullptr);
        addOpt("AI Control API", "http://127.0.0.1:19870/api/capabilities", nullptr);
        addOpt("Renderer", "1920x1080 GLES2 60fps • 4K HDR10/DV Starfish", nullptr);
        addOpt("Translations", "Stremio/stremio-translations (11 locales)", nullptr);

        addGroupTitle(tr("SETTINGS_NAV_SHORTCUTS", "LG Magic Remote Shortcuts"));
        addOpt("Red / Yellow (on poster)", "Context Menu (Mark Watched / Clear Progress)", nullptr);
        addOpt("Play / Pause / RW / FF", "Hardware Media Control in Player", nullptr);
        addOpt("Green (in Player)", tr("PLAYER_SKIP_INTRO", "Skip Intro / Outro"), nullptr);
        addOpt("Blue (in Player)", tr("PLAYER_STATISTICS", "Toggle Statistics HUD"), nullptr);
        addOpt("CH+ / CH- (in Player)", "-30s / +30s Quick Jump", nullptr);
    }

    rightScroll->setContentView(rightCol);
    columns->addView(rightScroll);
    outer->addView(columns);
    contentHost_->addView(outer);

    setSidebarExpanded(false);
    if (focusOptionIdx >= 0 && focusOptionIdx < static_cast<int>(optionRows.size())) {
        brls::Application::giveFocus(optionRows[focusOptionIdx]);
    } else if (activeNavBtn) {
        brls::Application::giveFocus(activeNavBtn);
    }
}

void HomeActivity::startQrLoginFlow() {
    qrPolling_.store(true);
    auto alive = alive_;

    std::thread([this, alive]() {
        auto qr = StremioClient::instance().createQrLink();
        if (!qr.error.empty() || qr.code.empty()) {
            brls::sync([this, alive, err = qr.error]() {
                if (!alive->load() || activeTab_ != Tab::SETTINGS || !qrStatusLbl_) return;
                qrStatusLbl_->setText("Failed to create link code: " + err);
            });
            return;
        }

        brls::sync([this, alive, qr]() {
            if (!alive->load() || activeTab_ != Tab::SETTINGS) return;
            if (qrView_) qrView_->setData(qr.link);
            if (qrCodeLbl_) qrCodeLbl_->setText(qr.code);
            if (qrStatusLbl_) qrStatusLbl_->setText("Waiting for approval on " + qr.link + " ...");
        });

        for (int attempt = 0; attempt < 100 && alive->load() && qrPolling_.load(); ++attempt) {
            std::this_thread::sleep_for(std::chrono::seconds(3));
            if (!alive->load() || !qrPolling_.load()) break;

            if (StremioClient::instance().pollQrLink(qr.code)) {
                brls::sync([this, alive]() {
                    if (!alive->load()) return;
                    qrPolling_.store(false);
                    brls::Application::notify("Signed in! Synced your Stremio Cloud & Addons!");
                    // Switch cleanly to Home and fetch updated Continue Watching + catalogs
                    activeTab_ = Tab::HOME;
                    for (size_t i = 0; i < railBtns_.size(); ++i) {
                        railBtns_[i]->setActive(i == static_cast<size_t>(Tab::HOME));
                    }
                    if (canvas_) canvas_->setShowHeroArt(true);
                    renderBoardRows({}, true);
                    loadBoardAsync(false);
                });
                return;
            }
        }
    }).detach();
}

} // namespace stremio
