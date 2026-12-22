#pragma once

#include "qrcodegen.hpp"
#include "ui/theater_widgets.hpp"
#include "ui/theme.hpp"

#include <borealis.hpp>
#include <string>

namespace stremio {

// Renders a crisp, ISO-compliant scannable QR code natively in NanoVG!
class QrCodeView : public brls::Box {
public:
    QrCodeView() {
        setWidth(220);
        setHeight(220);
        setCornerRadius(14);
    }

    void setData(const std::string& text) {
        if (text.empty()) {
            hasQr_ = false;
            return;
        }
        try {
            qr_    = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
            hasQr_ = true;
        } catch (...) {
            hasQr_ = false;
        }
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext* ctx) override {
        (void)style;
        (void)ctx;

        nvgSave(vg);
        if (hasQr_) {
            // Clean white quiet-zone card so phone cameras lock onto the QR code instantly
            nvgBeginPath(vg);
            nvgRoundedRect(vg, x, y, width, height, 14.0f);
            nvgFillColor(vg, colors::kWhite);
            nvgFill(vg);

            int sz       = qr_.getSize();
            float quiet  = 14.0f;
            float avail  = std::min(width, height) - quiet * 2.0f;
            float mod    = avail / static_cast<float>(sz);
            float startX = x + (width - mod * sz) * 0.5f;
            float startY = y + (height - mod * sz) * 0.5f;

            nvgBeginPath(vg);
            for (int r = 0; r < sz; ++r) {
                for (int c = 0; c < sz; ++c) {
                    if (qr_.getModule(c, r)) {
                        nvgRect(vg, startX + c * mod, startY + r * mod, mod + 0.35f, mod + 0.35f);
                    }
                }
            }
            nvgFillColor(vg, nvgRGB(0x0B, 0x09, 0x16));
            nvgFill(vg);
        } else {
            // Smooth dark cinema shimmer while QR link code is being fetched!
            drawSkeletonShimmerRect(vg, x, y, width, height, 14.0f, 0.0f);
        }

        nvgRestore(vg);
    }

private:
    qrcodegen::QrCode qr_ = qrcodegen::QrCode::encodeText("https://link.stremio.com", qrcodegen::QrCode::Ecc::LOW);
    bool hasQr_           = false;
};

} // namespace stremio
