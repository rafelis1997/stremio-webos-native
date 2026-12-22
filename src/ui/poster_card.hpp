#pragma once

#include "stremio/models.hpp"

#include <borealis.hpp>
#include <functional>

namespace stremio {

enum class CardStyle {
    POSTER,    // Standard Stremio 2:3 movie/series poster
    LANDSCAPE, // 16:9 card
};

class PosterCard : public brls::Box {
public:
    PosterCard(const MetaItem& item,
               std::function<void(const MetaItem&)> onFocus,
               std::function<void(const MetaItem&)> onSelect,
               CardStyle style = CardStyle::POSTER,
               std::function<void(const MetaItem&)> onContext = nullptr);

    void onFocusGained() override;
    void onFocusLost() override;
    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override;

    const MetaItem& item() const { return item_; }

private:
    MetaItem item_;
    CardStyle cardStyle_;
    std::string imageUrl_;
    std::function<void(const MetaItem&)> onFocus_;
    std::function<void(const MetaItem&)> onSelect_;
    std::function<void(const MetaItem&)> onContext_;
    bool focused_    = false;
    bool watched_    = false;
    float focusAnim_ = 0.0f;
};

} // namespace stremio
