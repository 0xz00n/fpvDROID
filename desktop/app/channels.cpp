// fpvDROID desktop: the channels. See channels.h.
#include "channels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

#include "spectrum.h"

namespace kp::desk {

namespace {
// The name and frequency of native/dsp/spectrum.h's tables: a letter and a digit.
Channel channel_of(const char *name, double mhz) {
  return {name[0], name[1] - '0', static_cast<int>(std::lround(mhz))};
}

using ByBand = std::array<std::vector<Channel>, std::size(kBands)>;
const ByBand &by_band() {
  static const ByBand all = [] {
    ByBand t;
    for (const FpvChannel &c : fpv_channels())
      for (size_t b = 0; b < t.size(); b++)
        if (kBands[b].letter == c.name[0]) t[b].push_back(channel_of(c.name, c.mhz));
    for (auto &band : t)
      std::sort(band.begin(), band.end(), [](const Channel &a, const Channel &b) { return a.number < b.number; });
    return t;
  }();
  return all;
}

std::vector<Marker> dji_markers(std::initializer_list<double> narrow, std::initializer_list<Marker> wide) {
  std::vector<Marker> m;
  for (const double mhz : narrow) m.push_back({"CH" + std::to_string(m.size() + 1), mhz, false, {}});
  m.insert(m.end(), wide);
  return m;
}
}  // namespace

// ---------------------------------------------------------------------------------------- analog
int band_index(char band) {
  for (size_t i = 0; i < std::size(kBands); i++)
    if (kBands[i].letter == band) return static_cast<int>(i);
  return 0;
}

const std::vector<Channel> &channels(char band) {
  static const std::vector<Channel> kNone;
  for (size_t i = 0; i < std::size(kBands); i++)
    if (kBands[i].letter == band) return by_band()[i];
  return kNone;
}

std::optional<Channel> channel_named(std::string_view name) {
  if (name.size() != 2) return std::nullopt;
  const char band = name[0] >= 'a' && name[0] <= 'z' ? static_cast<char>(name[0] - 'a' + 'A') : name[0];
  for (const Channel &c : channels(band))
    if (c.number == name[1] - '0') return c;
  return std::nullopt;
}

std::optional<Channel> nearest_channel(double mhz, char prefer, double max_off) {
  std::optional<Channel> best;
  double best_off = max_off;
  const auto look = [&](char band) {
    for (const Channel &c : channels(band))
      if (const double off = std::fabs(c.mhz - mhz); off < best_off - 0.01) {
        best_off = off;
        best = c;
      }
  };
  look(prefer);
  for (const Band &b : kBands) look(b.letter);
  return best;
}

// ---------------------------------------------------------------------------------------- plans
Span span_of(char band) { return band == 'L' ? kLowSpan : kMainSpan; }

std::string Spot::name() const {
  std::string n = marker ? marker->name : channel ? channel->name() : std::to_string(std::lround(mhz));
  return kind ? label(*kind) + (" " + n) : n;
}

const Marker *Plan::near_to(double mhz, double width_mhz) const {
  const bool has_wide = std::any_of(markers.begin(), markers.end(), [](const Marker &m) { return m.wide; });
  const Marker *best = nullptr;
  for (const Marker &m : markers) {
    const double off = std::fabs(m.mhz - mhz);
    if (off >= kSameChannelMhz || (has_wide && m.wide != (width_mhz >= kWideMhz))) continue;
    if (!best || off < std::fabs(best->mhz - mhz)) best = &m;
  }
  return best;
}

Spot Plan::spot(double mhz, double width_mhz, char band) const {
  if (const Marker *m = near_to(mhz, width_mhz)) return {mhz, *m, m->channel, std::nullopt};
  return {mhz, std::nullopt, nearest_channel(mhz, band, kSameChannelMhz), std::nullopt};
}

Plan analog_plan(char band) {
  Plan p{kBands[band_index(band)].title, {}, true, span_of(band)};
  for (const Channel &c : channels(band)) p.markers.push_back({c.name(), static_cast<double>(c.mhz), false, c});
  return p;
}

namespace {
struct DjiModel {
  std::string name;
  Plan plan;
};
// DJI's 5.8 GHz systems (centre frequencies as DJI publishes them, FCC), by the name the picker gives each.
const std::vector<DjiModel> &dji() {
  static const std::vector<DjiModel> kModels = {
      // The DJI FPV System (goggles V1/V2, Air Unit, Vista): 20 MHz channels at 25 Mbps. At 50 Mbps (FCC only) a
      // channel
      // takes 40 MHz and three are left, CH1-CH3 on the goggles, on the 25 Mbps CH2, CH4 and CH6, and the public CH8
      // (Oscar Liang's chart and 50 Mbps guide: DJI publishes only the 25 Mbps table). Walksnail Avatar has the same.
      {"V1/V2",
       {"DJI V1/V2",
        dji_markers({5660, 5695, 5735, 5770, 5805, 5878, 5914, 5839}, {{"CH1 50M", 5695, true, {}},
                                                                       {"CH2 50M", 5770, true, {}},
                                                                       {"CH3 50M", 5878, true, {}},
                                                                       {"CH8 50M", 5839, true, {}}}),
        false, kMainSpan}},
      // O3 Air Unit: three channels at 20 or 10 MHz, one at 40 (DJI calls it Channel 1 too)
      {"O3", {"DJI O3", dji_markers({5768.5, 5804.5, 5839.5}, {{"40M", 5794.5, true, {}}}), false, kMainSpan}},
      // O4 Air Unit: channels 2 and 3 moved from the O3's; one at 40 or 60 MHz
      {"O4", {"DJI O4", dji_markers({5768.5, 5789.5, 5814.5}, {{"40/60M", 5794.5, true, {}}}), false, kMainSpan}},
  };
  return kModels;
}
}  // namespace

const std::vector<std::string> &dji_models() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> n;
    for (const DjiModel &m : dji()) n.push_back(m.name);
    return n;
  }();
  return names;
}

const Plan &dji_plan(int model) {
  return dji()[static_cast<size_t>(std::clamp(model, 0, static_cast<int>(dji().size()) - 1))].plan;
}

Plan plan_of(const Settings &s) {
  switch (s.spectrum_system) {
    case ChannelSystem::Dji: return dji_plan(s.dji_model);
    case ChannelSystem::Hdzero: return hdz_plan(hdz_band_of(s.band));
    case ChannelSystem::Analog: break;
  }
  return analog_plan(s.band);
}

// ---------------------------------------------------------------------------------------- HDZero
const char *title(HdzBand b) { return b == HdzBand::Lowband ? "Lowband" : "Raceband"; }
HdzBand hdz_band_of(char band) { return band == 'L' ? HdzBand::Lowband : HdzBand::Raceband; }
char hdz_band_picked(HdzBand b, char band) { return hdz_band_of(band) == b ? band : b == HdzBand::Lowband ? 'L' : 'R'; }

const std::vector<Channel> &channels(HdzBand b) {
  // The table is in frequency order. The goggles name R1-R8 first, then the four more.
  static const auto of = [](HdzBand band) {
    std::vector<Channel> v;
    for (const HdzChannel &c : kHdzChannels)
      if (hdz_band_of(c.name[0]) == band) v.push_back(channel_of(c.name, c.hz / 1e6));
    std::stable_partition(v.begin(), v.end(), [](const Channel &c) { return c.band != 'E' && c.band != 'F'; });
    return v;
  };
  static const std::vector<Channel> raceband = of(HdzBand::Raceband), lowband = of(HdzBand::Lowband);
  return b == HdzBand::Lowband ? lowband : raceband;
}

const Plan &hdz_plan(HdzBand b) {
  static const auto of = [](HdzBand band) {
    Plan p{std::string("HDZero ") + title(band), {}, false, band == HdzBand::Lowband ? kLowSpan : kMainSpan};
    for (const Channel &c : channels(band)) p.markers.push_back({c.name(), static_cast<double>(c.mhz), false, {}});
    std::sort(p.markers.begin(), p.markers.end(), [](const Marker &x, const Marker &y) { return x.mhz < y.mhz; });
    return p;
  };
  static const Plan raceband = of(HdzBand::Raceband), lowband = of(HdzBand::Lowband);
  return b == HdzBand::Lowband ? lowband : raceband;
}

std::optional<Channel> hdz_channel_at(double mhz, double within) {
  std::optional<Channel> best;
  for (const HdzBand b : {HdzBand::Raceband, HdzBand::Lowband})
    for (const Channel &c : channels(b))
      if (const double off = std::fabs(c.mhz - mhz); off < within) {
        within = off;
        best = c;
      }
  return best;
}

// ---------------------------------------------------------------------------------------- on the air
namespace {
struct Kind {
  SignalKind kind;
  const char *code, *label;
};
constexpr Kind kKinds[] = {{SignalKind::Dji, "dji", "DJI"},
                           {SignalKind::Hdzero, "hdzero", "HDZero"},
                           {SignalKind::HdzeroNarrow, "hdzero_narrow", "HDZero narrow"},
                           {SignalKind::Digital, "digital", "Digital"},
                           {SignalKind::Wifi, "wifi", "Wi-Fi"}};
}  // namespace

const char *label(SignalKind k) {
  for (const Kind &x : kKinds)
    if (x.kind == k) return x.label;
  return "";
}

std::optional<SignalKind> signal_kind(std::string_view code) {
  for (const Kind &x : kKinds)
    if (x.code == code) return x.kind;
  return std::nullopt;
}

std::vector<OnAir> on_air(const Spectrum &s, const Plan &plan, char band) {
  std::vector<OnAir> all;
  for (const Carrier &c : s.carriers) {
    all.push_back({c, plan.spot(c.mhz, c.width_mhz, band)});
    all.back().spot.kind = c.kind;
  }
  std::stable_sort(all.begin(), all.end(),
                   [](const OnAir &a, const OnAir &b) { return a.carrier.mhz < b.carrier.mhz; });
  return all;
}

std::vector<AirSignal> wifi_in(const Spectrum &s, const Span &span) {
  std::vector<AirSignal> all;
  for (const AirSignal &a : s.signals)
    if (a.kind == SignalKind::Wifi && a.hi_mhz > span.lo && a.lo_mhz < span.hi) all.push_back(a);
  std::stable_sort(all.begin(), all.end(), [](const AirSignal &a, const AirSignal &b) { return a.lo_mhz < b.lo_mhz; });
  return all;
}

// ---------------------------------------------------------------------------------------- how good a channel is
std::optional<InTheWay> in_the_way(int mhz, bool hdzero, bool beside, const std::vector<AirSignal> &heard) {
  const double half = hdzero ? kHdzeroHalfMhz : kAnalogHalfMhz;
  const AirSignal *busy = nullptr, *idle = nullptr;
  for (const AirSignal &a : heard) {
    if (a.lo_mhz >= mhz + half || a.hi_mhz <= mhz - half) continue;
    // (HDZero on this very channel is what is looked for there; on the one next to it, it is in the way)
    if (hdzero && is_hdzero(a.kind))
      if (const auto its = hdz_channel_at((a.lo_mhz + a.hi_mhz) / 2, kHdzSnapMhz); its && its->mhz == mhz) continue;
    const AirSignal *&first = a.active ? busy : idle;
    if (!first) first = &a;
  }
  if (busy) return *busy;
  const auto nearest = [mhz](int step) { return (mhz + step / 2) / step * step; };
  const int off = std::abs(mhz - nearest(kTuningStepMhz));  // from where the adapter is tuned, unless beside it
  if (hdzero ? off != 0 : !beside && off < kBlindSpotClearMhz) return BlindSpot{};
  const int clock = nearest(kClockMhz), from = std::abs(mhz - clock);
  if (hdzero ? from != 0 && from <= kClockReachHdzeroMhz : from <= kClockReachMhz) return ClockLine{clock};
  if (idle) return *idle;
  return std::nullopt;
}

Rating rating(const std::optional<InTheWay> &w) {
  if (!w) return Rating::Best;
  const AirSignal *on_air = std::get_if<AirSignal>(&*w);
  return on_air && on_air->active ? Rating::Taken : Rating::Fair;
}

void LastSweep::note(const Spectrum &s, double now) {
  if (s.sweeps == 0) return;
  _signals = s.signals;
  _from_mhz = s.first_mhz;
  _to_mhz = s.first_mhz + s.bin_mhz * static_cast<double>(s.db.size());
  _at = now;
}

const std::vector<AirSignal> *LastSweep::over(const std::vector<Channel> &channels, double now) const {
  const auto swept = [this](const Channel &c) { return c.mhz > _from_mhz && c.mhz < _to_mhz; };
  return now - _at < kKeepS && std::all_of(channels.begin(), channels.end(), swept) ? &_signals : nullptr;
}

// ---------------------------------------------------------------------------------------- tuning
void choose(Settings &s, const std::optional<Channel> &ch, double mhz, bool hdzero) {
  s.channel_mhz = ch ? ch->mhz : static_cast<int>(std::lround(mhz));
  if (ch) s.band = ch->band;
  s.hdzero = hdzero;
}

bool pick(Settings &s, const Spot &spot) {
  const bool hdzero =
      spot.kind ? is_hdzero(*spot.kind) : spot.digital() && s.spectrum_system == ChannelSystem::Hdzero;
  const auto ch = hdzero ? hdz_channel_at(spot.mhz, kHdzSnapMhz) : std::nullopt;
  if (ch) choose(s, ch, ch->mhz, true);
  else if (spot.digital()) return false;
  else choose(s, spot.channel, spot.mhz, false);
  return true;
}

}  // namespace kp::desk
