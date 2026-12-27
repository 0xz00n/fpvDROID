// fpvDROID desktop: the menu's Channel tab: what the channel is watched as (analog video, HDZero), the band, a tile for
// each of its channels, marked where that is a good one to use or Wi-Fi or digital video is on it, and Scan with what it
// found. The Android app's ChannelPage.kt and BandPickers.kt.
// At its foot the adapter is given back to Wi-Fi, which a phone has no need of.
#include <algorithm>
#include <cmath>

#include "app/status_words.h"
#include "dialogs.h"
#include "pages.h"

namespace kp::desk::pages {

using namespace ui;

// ------------------------------------------------------------------------------------------------ the pickers
void Head::draw(Page &p, const Settings &s) {
  std::vector<std::string> labels;
  int chosen = 0;
  float width = 228;
  if (bands == Bands::Analog) {
    for (const Band &b : kBands) labels.emplace_back(1, b.letter);
    chosen = band_index(s.band);
  } else if (bands == Bands::Hdzero) {
    labels = {title(HdzBand::Raceband), title(HdzBand::Lowband)};
    chosen = static_cast<int>(hdz_band_of(s.band));
    width = 196;
  } else {
    labels = dji_models();
    chosen = std::clamp(s.dji_model, 0, static_cast<int>(labels.size()) - 1);
    width = 186;
  }
  // beside each other if the widest of the band pickers has room there: then all have, and the rows stay where they are
  const float system_w = dp(72 * static_cast<float>(systems.size())), gap = dp(12);
  const bool beside = p.width() >= system_w + gap + dp(228);
  const Box first = p.take(kPickerHeight);
  if (segmented("system", first.left_part(system_w), systems, &system)) system_changed = true;
  Box at = first;
  if (beside) {
    at = first.right_part(dp(width));
  } else {
    p.gap(8);
    at = p.take(kPickerHeight);
  }
  if (bands == Bands::Analog) {  // the letter's long name, where the row has room
    const Box name = {first.x + system_w + gap, first.y,
                      (beside ? at.x - gap : first.right() - dp(2)) - first.x - system_w - gap, first.h};
    const char *words = kBands[band_index(s.band)].title;
    if (name.w >= text_width(words, kDetail)) text(name, words, kDetail, skin::kText2, Align::Right);
  }
  static constexpr const char *kIds[] = {"band", "HDZero band", "DJI"};
  if (!segmented(kIds[static_cast<int>(bands)], at, labels, &chosen)) return;
  if (bands == Bands::Analog) band = kBands[chosen].letter;
  else if (bands == Bands::Hdzero) band = hdz_band_picked(static_cast<HdzBand>(chosen), s.band);
  else model = chosen;
}

// ------------------------------------------------------------------------------------------------ the page
namespace {
std::string found_words(const Found &f) {
  std::string s = tr(Txt::mhz, {std::lround(f.mhz)});
  if (!f.std.empty()) s += kSep + f.std;
  return s + kSep + tr(Txt::status_db, {static_cast<double>(f.snr_db)});
}
int bars_of(const Found &f) { return std::max(bars_for(f.snr_db), 1); }

Mark mark_of(Rating r) { return r == Rating::Best ? Mark::Star : r == Rating::Taken ? Mark::Dot : Mark::None; }

std::string words_of(const InTheWay &w, const std::string &channel, bool hdzero) {
  if (const AirSignal *a = std::get_if<AirSignal>(&w))
    return tr(a->active ? Txt::channel_on_air : Txt::channel_on_air_idle, {channel, a->label});
  if (const ClockLine *line = std::get_if<ClockLine>(&w))
    return tr(hdzero ? Txt::channel_clock_line_hdzero : Txt::channel_clock_line, {channel, line->mhz});
  return tr(hdzero ? Txt::channel_blind_spot_hdzero : Txt::channel_blind_spot, {channel});
}

// What the marks on the tiles say (`taken`: there is a dot among them), and under it `says`. Always as high, whatever is
// said: Scan is under it, and must not move from under the pointer.
void marks_row(Page &p, bool swept, bool taken, const std::string &says) {
  p.gap(10);
  const Box line = p.take(18);
  float x = line.x;
  const auto one = [&](Mark m, const std::string &words) {
    mark(x + dp(6), line.cy(), 11, m);
    text(line.from(x - line.x + dp(17)), words, kDetail, skin::kText2);
    x += dp(17 + 16) + std::ceil(text_width(words, kDetail));
  };
  one(Mark::Star, tr(swept ? Txt::channel_best : Txt::channel_best_adapter));
  if (taken) one(Mark::Dot, tr(Txt::channel_taken));
  p.gap(4);
  const Box under = p.take(std::ceil(2 * line_height(kDetail) / dp_exact(1)) + 2);
  wrapped(under.x, under.y, under.w, says, kDetail, skin::kText3);
}

// The way back from the set-up of the adapter, with one plugged in or without: whoever wants their Wi-Fi back may have
// put it away. A Mac needs no set-up.
void give_back_row(Page &p, Context &c, float high) {
#ifdef __APPLE__
  (void)p, (void)c, (void)high;
#else
#ifdef _WIN32
  constexpr Txt kRowSays = Txt::give_back_driver_detail, kAsks = Txt::give_back_driver_confirm;
#else
  constexpr Txt kRowSays = Txt::give_back_rule_detail, kAsks = Txt::give_back_rule_confirm;
#endif
  if (!c.state.can_give_back) return;
  p.gap(16);
  if (button_at_foot(p, high, tr(Txt::give_back), tr(kRowSays), tr(Txt::give_back_button)))
    ask_confirm(tr(Txt::give_back_confirm_title), tr(kAsks), tr(Txt::give_back_button),
                [on = &c.on] { on->give_adapter_back(); });
#endif
}
}  // namespace

void ChannelPage::hear(const AppState &state) {
  if (state.spectrum) _swept.note(*state.spectrum, now());
}

void ChannelPage::draw(Context &c, const Box &at, float high) {
  Page p("channel", at, page_pad(at));
  // Nothing to tune otherwise. The strongest first.
  std::vector<Found> found;
  for (const Found &f : c.state.found)
    if (std::isfinite(f.mhz) && f.mhz > 0) found.push_back(f);
  std::stable_sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return a.snr_db > b.snr_db; });

  Head head;
  head.systems = {tr(Txt::system_analog), tr(Txt::system_hdzero)};
  head.system = c.s.hdzero;
  head.bands = c.s.hdzero ? Head::Bands::Hdzero : Head::Bands::Analog;
  head.draw(p, c.s);
  if (head.band) c.set([&](Settings &s) { s.band = *head.band; });
  if (head.system_changed) {
    c.set([&](Settings &s) { s.hdzero = head.system == 1; });
    if (c.s.channel_mhz > 0) c.on.tune();
  }

  // four to a row: an analog band's 8 channels take two rows, HDZero's Raceband's 12 three
  p.gap(12);
  constexpr int kPerRow = 4;
  const std::vector<Channel> list = c.s.hdzero ? channels(hdz_band_of(c.s.band)) : channels(c.s.band);
  static const std::vector<AirSignal> kNothing;
  const std::vector<AirSignal> *heard = _swept.over(list, now());
  bool taken = false;  // there is a dot among them
  std::string way_says = heard ? "" : tr(Txt::channel_sweep_hint);  // ... or what is in the way on the channel picked
  const float across = p.width() / dp_exact(1) / kPerRow;
  const float tile = std::clamp(std::round(across * 0.62f), 56.f, 76.f);
  for (size_t from = 0; from < list.size(); from += kPerRow) {
    if (from) p.gap(8);
    const Box line = p.take(tile);
    for (size_t i = from; i < std::min(from + kPerRow, list.size()); i++) {
      const Channel &ch = list[i];
      const Found *seen = nullptr;
      for (const Found &f : found)
        if (!seen && std::fabs(f.mhz - ch.mhz) < kSameChannelMhz) seen = &f;
      const auto way = in_the_way(ch.mhz, c.s.hdzero, c.state.tuned_beside(ch.mhz), heard ? *heard : kNothing);
      const std::string in_its_way = way ? words_of(*way, ch.name(), c.s.hdzero) : "";
      const Rating good = rating(way);
      const bool chosen = ch.mhz == c.s.channel_mhz;
      taken = taken || good == Rating::Taken;
      if (chosen && way) way_says = in_its_way;
      if (channel_tile(ch.name(), line.column(kPerRow, static_cast<int>(i - from), dp(8)), ch.name(),
                       std::to_string(ch.mhz), seen ? bars_of(*seen) : 0, chosen, mark_of(good))) {
        c.set([&](Settings &s) {
          s.channel_mhz = ch.mhz;
          s.band = ch.band;
        });
        c.on.tune();
      }
      const std::string tip = seen ? found_words(*seen) : hint(Txt::shortcut_channel, Txt::shortcut_channel_keys);
      tooltip(way ? in_its_way + "\n" + tip : tip);
    }
  }
  marks_row(p, heard != nullptr, taken, way_says);

  // Scan, what it says beside it, and what it found
  p.gap(16);
  const AppState &st = c.state;
  const std::string scan = tr(st.scanning ? Txt::scan_running : Txt::scan);
  const Box line = p.take(kPillHeight);
  const float scan_w = pill_width(scan);
  if (pill("scan", line.left_part(scan_w), scan, st.radio_ready && !st.scanning)) c.on.scan();
  const std::string says = st.scanning                ? tr(Txt::scan_progress, {st.scan_step, st.scan_steps})
                           : !st.radio_ready          ? ""
                           : st.scan_found_nothing    ? tr(Txt::scan_found_nothing)
                           : found.empty()            ? tr(Txt::scan_hint)
                                                      : "";
  const Box beside = line.from(scan_w + dp(14));
  wrapped(beside.x, beside.cy() - wrapped_height(says, kDetail, beside.w) / 2, beside.w, says, kDetail, skin::kText2);
  // (in lines of their own: beside Scan they would move there as its words go, from under a pointer on its way to one)
  if (!found.empty()) p.gap(12);
  Flow flow(p, kChipHeight, 8);
  for (size_t i = 0; i < found.size(); i++) {
    const Found &f = found[i];
    // further than that from any channel it is shown, kept and tuned by its own frequency; HDZero is on one of its own
    // channels (R7, not F8)
    const auto ch = f.hdz ? hdz_channel_at(f.mhz, kSameChannelMhz) : nearest_channel(f.mhz, c.s.band, kSameChannelMhz);
    const std::string name = (f.hdz ? "HDZ " : "") + (ch ? ch->name() : std::to_string(std::lround(f.mhz)));
    if (chip(name + "##" + std::to_string(i), flow.next(chip_width(name)), name, bars_of(f))) {
      c.set([&](Settings &s) { choose(s, ch, f.mhz, f.hdz); });
      c.on.tune();
    }
    tooltip(found_words(f));
  }
  give_back_row(p, c, high);
}

}  // namespace kp::desk::pages
