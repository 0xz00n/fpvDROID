// The channels, and what the Spectrum tab makes of them and of what is on the air (app/channels.h).
#include "app/channels.h"

#include <cmath>
#include <cstdlib>

#include "checks.h"
#include "kotlin.h"

using namespace kp::desk;

namespace {
std::string names(const std::vector<Channel> &all) {
  std::string s;
  for (const Channel &c : all) s += (s.empty() ? "" : " ") + c.name();
  return s;
}
std::string named(const std::optional<Channel> &c) { return c ? c->name() : "none"; }

void the_bands() {
  for (const Band &b : kBands) {
    SAME(channels(b.letter).size(), size_t{8});
    for (int i = 0; i < 8; i++) CHECK(channels(b.letter)[static_cast<size_t>(i)].number == i + 1);
  }
  SAME(channels('R')[3].mhz, 5769);
  SAME(channels('E')[4].mhz, 5885);
  SAME(channels('L')[7].mhz, 5621);
  SAME(channels('Q').size(), size_t{0});
  SAME(band_index('F'), 1);
  SAME(named(channel_named("r4")), "R4");
  for (const char *none : {"", "R", "R0", "R9", "Q1", "R44", "4R"}) SAME(named(channel_named(none)), "none");
}

void the_nearest_channel() {
  SAME(named(nearest_channel(5769.9)), "R4");
  SAME(named(nearest_channel(5880)), "R7");       // Raceband first
  SAME(named(nearest_channel(5880, 'F')), "F8");  // the band chosen before that
  SAME(named(nearest_channel(5880, 'A')), "R7");
  SAME(named(nearest_channel(5842, 'F')), "R6");  // (1 MHz off beats F6's 2, whatever the band)
  SAME(named(nearest_channel(5600)), "none");
  SAME(named(nearest_channel(5774.5, 'R', kSameChannelMhz)), "B3");
  SAME(named(nearest_channel(5653, 0, 4)), "none");
  SAME(named(nearest_channel(NAN)), "none");
}

void hdzeros_channels() {
  SAME(names(channels(HdzBand::Raceband)), "R1 R2 R3 R4 R5 R6 R7 R8 E1 F1 F2 F4");
  SAME(names(channels(HdzBand::Lowband)), "L1 L2 L3 L4 L5 L6 L7 L8");
  SAME(named(hdz_channel_at(5880.4, 6)), "R7");  // not F8, which it does not have
  SAME(named(hdz_channel_at(5785, 6)), "none");
  SAME(hdz_band_picked(HdzBand::Raceband, 'F'), 'F');
  SAME(hdz_band_picked(HdzBand::Lowband, 'F'), 'L');
  SAME(hdz_band_picked(HdzBand::Raceband, 'L'), 'R');
  const Plan &p = hdz_plan(HdzBand::Raceband);
  SAME(p.title, "HDZero Raceband");
  for (size_t i = 1; i < p.markers.size(); i++) CHECK(p.markers[i - 1].mhz < p.markers[i].mhz);
  CHECK(p.span == kMainSpan && hdz_plan(HdzBand::Lowband).span == kLowSpan);
}

void what_the_tab_marks() {
  Settings s;
  SAME(plan_of(s).title, "Raceband");
  s.band = 'L';
  CHECK(plan_of(s).span == kLowSpan);
  s.spectrum_system = ChannelSystem::Hdzero;
  SAME(plan_of(s).title, "HDZero Lowband");
  s.spectrum_system = ChannelSystem::Dji;
  SAME(plan_of(s).title, "DJI V1/V2");
  s.dji_model = 2;
  SAME(plan_of(s).title, "DJI O4");
  s.dji_model = 99;
  SAME(plan_of(s).title, "DJI O4");
  SAME(dji_models(), (std::vector<std::string>{"V1/V2", "O3", "O4"}));

  // every channel in its plan's span
  for (const Band &b : kBands)
    for (const Marker &m : analog_plan(b.letter).markers)
      CHECK(m.mhz >= span_of(b.letter).lo && m.mhz <= span_of(b.letter).hi);
}

void where_a_signal_is_put() {
  const Plan race = analog_plan('R');
  SAME(race.spot(5770.5, 12, 'R').name(), "R4");
  SAME(race.spot(5760.5, 12, 'R').name(), "F2");  // on none of the plan's: on the analog channel it would tune
  SAME(race.spot(5719.4, 12, 'R').name(), "5719");
  CHECK(!race.spot(5719.4, 12, 'R').digital());
  // DJI gives one frequency another number in its wide mode
  const Plan &v1 = dji_plan(0);
  SAME(v1.spot(5770, 18, 'R').name(), "CH4");
  SAME(v1.spot(5770, 38, 'R').name(), "CH2 50M");
  CHECK(v1.spot(5770, 18, 'R').digital());
  SAME(v1.spot(5660, 38, 'R').name(), "R1");  // a wide one where there is no wide channel
  Spot dji = v1.spot(5735, 18, 'R');
  dji.kind = SignalKind::Dji;
  SAME(dji.name(), "DJI CH3");
}

// The channels with a star, before any sweep: the ChannelRatingTest of the Android app has the same.
void the_best_for_the_adapter() {
  const auto best = [](const std::vector<Channel> &all, bool hdzero, bool beside = true) {
    std::vector<Channel> v;
    for (const Channel &c : all)
      if (rating(in_the_way(c.mhz, hdzero, beside, {})) == Rating::Best) v.push_back(c);
    return names(v);
  };
  SAME(best(channels('R'), false), "R1 R2 R3 R4 R5");
  SAME(best(channels('F'), false), "F1 F3 F5 F7");
  SAME(best(channels('A'), false), "A1 A2 A3 A4 A5 A6 A7 A8");
  SAME(best(channels('L'), false), "L4 L5 L6 L7 L8");
  SAME(best(channels(HdzBand::Raceband), true), "R2 R7 E1 F1 F2 F4");
  SAME(best(channels(HdzBand::Lowband), true), "");  // (L5 is clear of the blind spot, but not of the clock)
  // the clock's line in the way, MHz; or the blind spot; or nothing
  const auto way = [](int mhz, bool hdzero, bool beside) -> std::string {
    const auto w = in_the_way(mhz, hdzero, beside, {});
    if (!w) return "";
    if (const ClockLine *line = std::get_if<ClockLine>(&*w)) return std::to_string(line->mhz);
    return std::holds_alternative<BlindSpot>(*w) ? "blind spot" : "a signal";
  };
  SAME(way(5510, true, true), "5520");
  // on the channel (at 20 MS/s): the blind spot is in the picture, and shows least 2 MHz from the carrier
  SAME(best(channels('R'), false, false), "R1 R3");
  SAME(best(channels('F'), false, false), "");
  SAME(best(channels('B'), false, false), "B1 B2 B6 B7");
  SAME(best(channels('L'), false, false), "L4 L6");
  SAME(best(channels(HdzBand::Raceband), true, false), "R2 R7 E1 F1 F2 F4");  // (HDZero is always on its channel)
  SAME(way(5806, false, false), "blind spot");
  SAME(way(5917, false, false), "5920");
  SAME(way(5917, false, true), "5920");
  SAME(way(5843, false, true), "5840");
  SAME(way(5880, false, true), "5880");
  SAME(way(5769, true, true), "blind spot");
}

// The limits those rules go by are the Android app's: read in its own files.
void the_limits_are_the_android_apps() {
  const std::string rating = kotlin_file("ChannelRating.kt"), plans = kotlin_file("Plans.kt");
  const auto limit = [&](const std::string &kt, const char *name, double here) {
    const std::string there = kotlin_const(kt, name);
    if (std::strtod(there.c_str(), nullptr) != here) SAME(std::string(name) + " " + shown(here), name + (" " + there));
    else g_checks++;
  };
  limit(rating, "CLOCK_MHZ", kClockMhz);
  limit(rating, "CLOCK_REACH_MHZ", kClockReachMhz);
  limit(rating, "CLOCK_REACH_HDZERO_MHZ", kClockReachHdzeroMhz);
  limit(rating, "TUNING_STEP_MHZ", kTuningStepMhz);
  limit(rating, "BLIND_SPOT_CLEAR_MHZ", kBlindSpotClearMhz);
  limit(rating, "ANALOG_HALF_MHZ", kAnalogHalfMhz);
  limit(rating, "HDZERO_HALF_MHZ", kHdzeroHalfMhz);
  limit(rating, "KEEP_MS", LastSweep::kKeepS * 1000);
  limit(plans, "SNAP_MHZ", kHdzSnapMhz);
}

void somebody_else_on_the_air() {
  const AirSignal wifi{5735, 5755, SignalKind::Wifi, "Wi-Fi 149", true};
  AirSignal idle = wifi;
  idle.active = false;
  const AirSignal hdz{5866.5, 5893.5, SignalKind::Hdzero, "HDZero", true};
  const auto of = [](int mhz, bool hdzero, std::vector<AirSignal> heard) { return rating(in_the_way(mhz, hdzero, true, heard)); };
  CHECK(of(5732, false, {wifi}) == Rating::Taken);  // R3 reaches into it
  CHECK(of(5695, false, {wifi}) == Rating::Best);
  CHECK(of(5769, false, {wifi}) == Rating::Best);   // R4: 14 MHz from its edge
  CHECK(of(5732, false, {idle}) == Rating::Fair);
  CHECK(of(5732, false, {idle, wifi}) == Rating::Taken);  // the one in use counts
  CHECK(of(5880, false, {hdz}) == Rating::Taken);
  CHECK(of(5740, true, {wifi}) == Rating::Taken);
  SAME(std::get<AirSignal>(*in_the_way(5732, false, true, {idle, wifi})).active, true);
}

// HDZero is looked for on its own channel, and in the way on those next to it.
void hdzero_beside_hdzero() {
  const auto taken = [](const AirSignal &on) {
    std::vector<Channel> v;
    for (const Channel &c : channels(HdzBand::Raceband))
      if (rating(in_the_way(c.mhz, true, true, {on})) == Rating::Taken) v.push_back(c);
    return names(v);
  };
  const AirSignal on_r7{5866.5, 5893.5, SignalKind::Hdzero, "HDZero", true};
  const AirSignal on_f1{5727, 5754.5, SignalKind::Hdzero, "HDZero", true};  // its middle 0.75 MHz out, as measured
  const AirSignal narrow{5731.5, 5748.5, SignalKind::HdzeroNarrow, "HDZero narrow", true};
  const AirSignal wifi{5735, 5755, SignalKind::Wifi, "Wi-Fi 149", true};
  SAME(taken(on_r7), "");
  SAME(taken(on_f1), "R3 F2");
  SAME(taken(narrow), "R3 F2");
  SAME(taken(wifi), "R3 F1 F2");  // anybody else's is in the way on all it reaches into
  for (const AirSignal &on : {on_f1, narrow}) CHECK(rating(in_the_way(5740, true, true, {on})) == Rating::Best);
}

void what_the_last_sweep_is_good_for() {
  LastSweep last;
  const std::vector<Channel> &raceband = channels('R');
  const auto known = [&](double now) { return last.over(raceband, now) && last.over(raceband, now)->size() == 1; };
  CHECK(!last.over(raceband, 0));
  Spectrum s;
  s.first_mhz = 5635, s.bin_mhz = 1, s.db.assign(320, 0.f);
  s.signals = {{5735, 5755, SignalKind::Wifi, "Wi-Fi 149", true}};
  s.at_mhz = 5700, s.sweeps = 0;
  last.note(s, 10);
  CHECK(!last.over(raceband, 10));  // it has not been over the band yet
  s.sweeps = 1;
  last.note(s, 20);
  CHECK(known(20));
  CHECK(!last.over(channels('L'), 20));  // the low band was not swept
  s.at_mhz = 0, s.sweeps = 0, s.signals.clear();
  last.note(s, 400);  // the same shown again later
  s.at_mhz = 5700;
  last.note(s, 500);  // a new one, left before it had been over the band
  CHECK(known(500));
  CHECK(known(20 + LastSweep::kKeepS - 1) && !last.over(raceband, 20 + LastSweep::kKeepS));
  // one look at a sweep is all a band's marks need: whichever span it is swept in has all of its channels
  const auto in = [](const Span &span, const std::vector<Channel> &all) {
    for (const Channel &c : all) CHECK(c.mhz > span.lo && c.mhz < span.hi);
  };
  for (const Band &b : kBands) in(span_of(b.letter), channels(b.letter));
  for (const HdzBand b : {HdzBand::Raceband, HdzBand::Lowband}) in(hdz_plan(b).span, channels(b));
}

void what_picking_one_tunes() {
  const auto picks = [](Settings s, const Spot &spot) -> std::string {
    const Settings was = s;
    if (!pick(s, spot)) return s == was ? "nothing" : "refused, and changed all the same";
    return (s.hdzero ? "HDZero " : "") + std::string(1, s.band) + " " + std::to_string(s.channel_mhz);
  };
  Settings s;
  s.band = 'F';
  SAME(picks(s, analog_plan('R').spot(5768, 12, 'F')), "R 5769");
  SAME(picks(s, analog_plan('R').spot(5719.4, 12, 'F')), "F 5719");  // on none: the frequency, the band as it is
  Spot hdz = analog_plan('R').spot(5881.5, 27, 'F');
  hdz.kind = SignalKind::HdzeroNarrow;
  SAME(picks(s, hdz), "HDZero R 5880");
  hdz.mhz = 5790;
  SAME(picks(s, hdz), "nothing");  // HDZero, but on none of its channels
  SAME(picks(s, dji_plan(1).spot(5768.5, 18, 'F')), "nothing");
  s.spectrum_system = ChannelSystem::Hdzero;
  const Plan &p = hdz_plan(HdzBand::Raceband);
  SAME(picks(s, p.spot(p.markers.front())), "HDZero R 5658");
  SAME(picks(s, p.spot(5820, 12, 'F')), "F 5820");  // an analog signal beside them
  Spot wifi = p.spot(5745, 38, 'F');
  wifi.kind = SignalKind::Wifi;
  SAME(picks(s, wifi), "nothing");
}

void what_is_on_the_air() {
  Spectrum s;
  s.first_mhz = 5635, s.bin_mhz = 0.5, s.at_mhz = 5700, s.at_width_mhz = 30, s.sweeps = 4;
  CHECK(s.empty());
  s.db = {NAN, NAN};
  CHECK(s.empty());
  s.db = {1.5f, NAN, NAN, -2};
  CHECK(!s.empty() && s == Spectrum(s));  // (what has not been seen is the same as itself)
  s.carriers = {{5806.2, 17.5, 31.5, SignalKind::HdzeroNarrow}, {5769, 12, 20, std::nullopt}};
  s.signals = {{5735, 5815, SignalKind::Wifi, "Wi-Fi 149", false},
               {5490, 5570, SignalKind::Wifi, "Wi-Fi", true},
               {5700, 5720, SignalKind::Dji, "DJI", true}};
  std::string where;
  for (const OnAir &a : on_air(s, analog_plan('R'), 'R')) where += a.spot.name() + "; ";
  SAME(where, "R4; HDZero narrow R5; ");  // left to right
  SAME(wifi_in(s, kMainSpan).size(), size_t{1});
  SAME(wifi_in(s, kLowSpan).size(), size_t{1});
}
}  // namespace

int main() {
  the_bands();
  the_nearest_channel();
  hdzeros_channels();
  what_the_tab_marks();
  where_a_signal_is_put();
  what_picking_one_tunes();
  what_is_on_the_air();
  the_best_for_the_adapter();
  the_limits_are_the_android_apps();
  somebody_else_on_the_air();
  hdzero_beside_hdzero();
  what_the_last_sweep_is_good_for();
  return done("channels_tests");
}
