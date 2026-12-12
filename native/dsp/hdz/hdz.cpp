#include "hdz.h"

#include "blocks.h"

namespace hdz {

Decoder::Decoder(Options o)
    : fe_(o.offset_hz, o.avg_cycles, o.antennas, o.band),
      rgbx_(size_t(MAX_W) * MAX_H * 4),
      hidden_(o.hide > 0 ? std::optional<HideState>(std::in_place) : std::nullopt),
      hide_(o.hide),
      hide_colour_(o.hide_colour),
      on_cells_([this](const uint8_t *cells, size_t n, const Mode &mode, int, int) {  // (no strips: whole frames)
        const Hide hide = hidden_ ? hidden_->from(mode, 0, hide_, hide_colour_) : Hide{};
        decode_frame(mode, cells, n, rgbx_.data(), &prof_, hidden_ ? &hide : nullptr);
        (*on_frame_)(rgbx_.data(), mode);
      }) {
  fe_.set_doubt(o.hide > 0);
}

void Decoder::push(const int16_t *iq, size_t pairs, const FrameFn &on_frame, const int16_t *iq_b) {
  on_frame_ = &on_frame;
  fe_.push(iq, pairs, on_cells_, iq_b);
}

Profile Decoder::profile() const {
  Profile p = fe_.profile();
  p.blocks = prof_.blocks, p.colour = prof_.colour;
  return p;
}

}  // namespace hdz
