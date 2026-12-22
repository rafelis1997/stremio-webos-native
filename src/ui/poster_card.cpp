#include "ui/poster_card.hpp"
#include "core/image_cache.hpp"
#include "core/settings.hpp"
#include "stremio/client.hpp"
#include "ui/theater_widgets.hpp"
#include "ui/theme.hpp"

#include <algorithm>
#include <cmath>

namespace stremio {

PosterCard::PosterCard(const MetaItem& item,
                       std::function<void(const MetaItem&)> onFocus,
                       std::function<void(const MetaItem&)> onSelect,
                       CardStyle style,
                       std::function<void(const MetaItem&)> onContext)
    : brls::Box(brls::Axis::COLUMN),
      item_(item),
      cardStyle_(style),
      imageUrl_(style == CardStyle::LANDSCAPE ? item.bestBackdrop() : item.bestPosterSmall()),
      onFocus_(std::move(onFocus)),
      onSelect_(std::move(onSelect)),
      onContext_(std::move(onContext)),
      watched_(item.flaggedWatched > 0 || StremioClient::instance().isItemWatched(item.id)) {
    setFocusable(true);
    setHideHighlight(true);

    if (cardStyle_ == CardStyle::LANDSCAPE) {
        setWidth(256);
        setHeight(144);
    } else {
        setWidth(148);
        setHeight(219);
    }
    setMargins(10, 18, 10, 0);

    registerClickAction([this](brls::View*) {
        if (onSelect_) onSelect_(item_);
        return true;
    });
    if (onContext_) {
        registerAction("Options", brls::BUTTON_X, [this](brls::View*) {
            if (onContext_) onContext_(item_);
            return true;
        });
        registerAction("OptionsYellow", brls::BUTTON_START, [this](brls::View*) {
            if (onContext_) onContext_(item_);
            return true;
        });
    }
}

void PosterCard::onFocusGained() {
    brls::Box::onFocusGained();
    focused_ = true;
    if (onFocus_) onFocus_(item_);
}

void PosterCard::onFocusLost() {
    brls::Box::onFocusLost();
    focused_ = false;
}

void PosterCard::draw(NVGcontext* vg, float x, float y, float width, float height,
                      brls::Style style, brls::FrameContext* ctx) {
    (void)style;
    (void)ctx;

    const bool isLand = (cardStyle_ == CardStyle::LANDSCAPE);
    // Exact 1:1 physical pixel size at 1920x1080 (focused 1.06x = 235x348px) -> crisp bilinear, zero mipmaps!
    const int reqW    = isLand ? 400 : 236;
    const int reqH    = isLand ? 225 : 350;

    if (x + width < -380.0f || x > brls::Application::contentWidth + 380.0f ||
        y + height < -280.0f || y > brls::Application::contentHeight + 280.0f) {
        return;
    }
    if (x + width < -40.0f || x > brls::Application::contentWidth + 40.0f ||
        y + height < -40.0f || y > brls::Application::contentHeight + 40.0f) {
        ImageCache::instance().getOrRequest(imageUrl_, reqW, reqH);
        return;
    }

    float target = focused_ ? 1.0f : 0.0f;
    focusAnim_ += (target - focusAnim_) * 0.35f;
    if (std::fabs(focusAnim_ - target) < 0.01f) focusAnim_ = target;

    const float sc = 1.0f + 0.06f * focusAnim_;
    const float pw = width * sc;
    const float ph = height * sc;
    const float px = x - (pw - width) * 0.5f;
    const float py = y - (ph - height) * 0.5f;
    const float r  = 6.0f;

    nvgSave(vg);

    int tex         = ImageCache::instance().getOrRequest(imageUrl_, reqW, reqH);
    float cardAlpha = 0.64f + 0.36f * focusAnim_;

    nvgShapeAntiAlias(vg, focused_ ? 1 : 0);
    nvgBeginPath(vg);
    nvgRoundedRect(vg, px, py, pw, ph, r);
    if (tex > 0) {
        int iw = 0, ih = 0;
        nvgImageSize(vg, tex, &iw, &ih);
        float scale       = std::max(pw / std::max(1, iw), ph / std::max(1, ih));
        float dw          = iw * scale;
        float dh          = ih * scale;
        float ox          = px + (pw - dw) * 0.5f;
        float oy          = py + (ph - dh) * (isLand ? 0.35f : 0.5f);
        NVGpaint imgPaint = nvgImagePattern(vg, ox, oy, dw, dh, 0.0f, tex, cardAlpha);
        nvgFillPaint(vg, imgPaint);
        nvgFill(vg);
    } else {
        drawSkeletonShimmerRect(vg, px, py, pw, ph, r, static_cast<float>(static_cast<int>(px) % 400) / 1400.0f);
        if (!item_.name.empty()) {
            nvgFontFaceId(vg, brls::Application::getDefaultFont());
            nvgFontSize(vg, 14.0f);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, colors::kTextSecondary);
            nvgTextBox(vg, px + 10.0f, py + ph * 0.5f, pw - 20.0f, item_.name.c_str(), nullptr);
        }
    }

    // Optional Title strip along bottom of poster (Settings -> Show Titles Under Posters — lock-free!)
    if (AppSettings::instance().showTitlesUnderPostersFast() && !item_.name.empty() && tex > 0) {
        float barH = 34.0f;
        float barY = py + ph - barH - (item_.watchProgress > 0.01f ? 5.0f : 0.0f);
        NVGpaint grad = nvgLinearGradient(vg, px, barY - 12.0f, px, barY + barH,
                                          nvgRGBA(0, 0, 0, 0), nvgRGBA(0, 0, 0, 220));
        nvgBeginPath(vg);
        nvgRect(vg, px, barY - 12.0f, pw, barH + 12.0f);
        nvgFillPaint(vg, grad);
        nvgFill(vg);

        nvgSave(vg);
        nvgIntersectScissor(vg, px + 6.0f, barY, pw - 12.0f, barH);
        nvgFontFaceId(vg, brls::Application::getDefaultFont());
        nvgFontSize(vg, 12.0f);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, focused_ ? colors::kWhite : colors::kWhite90);
        nvgText(vg, px + pw * 0.5f, barY + barH * 0.55f, item_.name.c_str(), nullptr);
        nvgRestore(vg);
    }

    // Watched green checkmark badge (top-right corner — cached in ctor, zero per-frame mutex!)
    if (watched_) {
        nvgShapeAntiAlias(vg, 1);
        float bx = px + pw - 16.0f;
        float by = py + 16.0f;
        nvgBeginPath(vg);
        nvgCircle(vg, bx, by, 10.0f);
        nvgFillColor(vg, nvgRGBA(0x22, 0xB3, 0x65, 225));
        nvgFill(vg);
        nvgBeginPath(vg);
        nvgMoveTo(vg, bx - 4.5f, by + 0.5f);
        nvgLineTo(vg, bx - 1.0f, by + 4.0f);
        nvgLineTo(vg, bx + 5.0f, by - 3.5f);
        nvgStrokeColor(vg, colors::kWhite);
        nvgStrokeWidth(vg, 2.0f);
        nvgLineCap(vg, NVG_ROUND);
        nvgLineJoin(vg, NVG_ROUND);
        nvgStroke(vg);
    }

    // Continue Watching bottom white progress bar
    if (item_.watchProgress > 0.01f) {
        float barH = 5.0f;
        float barY = py + ph - barH;
        nvgBeginPath(vg);
        nvgRect(vg, px, barY, pw, barH);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, 140));
        nvgFill(vg);

        nvgBeginPath(vg);
        nvgRect(vg, px, barY, pw * std::min(1.0f, item_.watchProgress), barH);
        nvgFillColor(vg, nvgRGBA(255, 255, 255, 215));
        nvgFill(vg);
    }

    // Crisp antialiased white focus outline
    if (focusAnim_ > 0.02f) {
        nvgShapeAntiAlias(vg, 1);
        nvgBeginPath(vg);
        nvgRoundedRect(vg, px - 1.5f, py - 1.5f, pw + 3.0f, ph + 3.0f, r + 1.0f);
        nvgStrokeColor(vg, nvgRGBA(255, 255, 255, static_cast<unsigned char>(235 * focusAnim_)));
        nvgStrokeWidth(vg, 3.4f);
        nvgStroke(vg);
    }

    nvgRestore(vg);
}

} // namespace stremio
