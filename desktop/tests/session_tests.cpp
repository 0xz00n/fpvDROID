// The session's rules (app/session_core.h) on a fake radio and a clock moved by hand: what it asks of the engine, and what
// it tells the menu. The Android app's MainActivityScenariosTest, ScanResultScenariosTest, HdzeroModeScenariosTest,
// KeepingUpScenariosTest, SpectrumScenariosTest and UpdateScenariosTest, as far as they are about that. The adapter's life
// is link_tests.cpp's, the DVR dvr_control_tests.cpp's, the thread session_thread_tests.cpp's.
#include "app/session_core.h"

#include <fstream>

#include "app/text.h"
#include "app/zip.h"
#include "fake_engine.h"

using namespace kp::desk;

namespace {
using Pilot = FakeEngine::Pilot;
using Calls = std::vector<std::string>;
const std::vector<std::string> kModes = {"watch", "scan", "sweep", "idle", "test"};

// What has been asked of the engine since the last look, but for what each open asks again.
Calls since(Bench &b) {
  Calls c = std::exchange(b.engine.calls, {});
  std::erase_if(c, [](const std::string &s) { return s == "signal" || s == "picture"; });
  return c;
}
void tune(Bench &b, int mhz, char band, bool hdzero = false) {
  b.channel(mhz, band, hdzero);
  b.act([](Actions &a) { a.tune(); });
}
void scan(Bench &b) {
  b.act([](Actions &a) { a.scan(); });
}
std::string status_line(Bench &b) { return b.state().headline + "|" + b.state().detail; }

// ---------------------------------------------------------------------------------------- the start
void with_no_adapter_the_settings_are_given_and_nothing_else_is_asked() {
  Bench b;
  b.start();
  SAME(b.engine.calls, (Calls{"picture", "signal", "view 1.333 0 1.00", "card "}));
  b.pass(300);
  SAME(b.state().headline, "No adapter");
  CHECK(!b.state().radio_ready && !b.state().info && b.state().stats.empty());
  // nothing happens: nothing new is told of
  const int before = b.changes;
  b.pass(20'000);
  SAME(b.changes, before);
}

void a_first_run_scans_and_takes_the_channel_the_scan_ends_on() {
  Bench b;
  b.system.bus = {at_usb3()};
  b.start();
  SAME(b.engine.order(kModes), "scan");
  SAME(b.engine.last("scan"), "scan 0");
  b.pass(300);
  SAME(b.state().headline, "Scanning");
  CHECK(b.state().scanning && b.state().scan_step == 3 && b.state().scan_steps == 29 && b.state().radio_ready);
  b.engine.finish_scan({{5769.2, "R4", 31}});
  b.pass(300);
  SAME(b.settings.get().channel_mhz, 5769);
  SAME(b.settings.get().band, 'R');
  SAME(b.state().headline, "R4 · 5769 MHz");
  SAME(b.engine.last("card"), "card R4");
  SAME(b.engine.order(kModes), "scan");  // the radio is on it already
}

void a_first_scan_that_finds_nothing_says_so() {
  Bench b;
  b.system.bus = {at_usb3()};
  b.start();
  b.engine.finish_scan({});
  b.pass(300);
  SAME(status_line(b), "Ready|" + tr(Txt::status_ready_nothing_found));
  CHECK(b.state().scan_found_nothing);
  SAME(b.settings.get().channel_mhz, 0);
  b.pass(10'000);  // an idle radio still streams: nothing to recover from
  SAME(b.engine.count("open"), 1);
}

void a_saved_channel_is_watched_at_once() {
  Bench b;
  b.run();
  SAME(b.engine.named("card"), Calls{"card F2"});
  SAME(b.engine.order(kModes), "watch");
  SAME(b.engine.last("watch"), "watch 5760 fresh");
  SAME(status_line(b), "F2 · 5760 MHz|" + tr(Txt::status_looking));
  CHECK(b.state().info && b.state().info->channel == "F2" && b.state().info->mhz == 5760);
  b.engine.pilots = {{5800, "F4", 20}};  // (of a scan that was not this run's)
  b.pass(300);
  CHECK(b.state().found.empty());
  // the same poll after poll: nothing new is told of
  b.pass(3000);
  const int before = b.changes;
  b.pass(5000);
  SAME(b.changes, before);
  b.engine.locked = true;
  b.pass(300);
  CHECK(b.changes > before && b.state().locked && b.state().tone == Tone::Live);
  SAME(b.state().detail, "NTSC · 60 fps · 27 dB");
  CHECK(b.state().video_std == VideoStd::Ntsc && b.state().quiet() == false && !b.state().say_over_picture());
}

// ---------------------------------------------------------------------------------------- the settings
void picture_and_view_settings_reach_the_engine() {
  Bench b;
  b.run();
  since(b);
  b.settings.update([](Settings &s) { s.comb = false, s.vsync = true; });
  b.act([](Actions &a) { a.picture(); });
  SAME(b.engine.calls, Calls{"picture"});
  CHECK(!b.engine.picture.comb && b.engine.picture.vsync);
  since(b);
  b.act([](Actions &a) { a.view(); });
  SAME(since(b), Calls{});  // as it was
  b.settings.update([](Settings &s) { s.wide = true, s.fit = 2, s.scale = 0.75f; });
  b.act([](Actions &a) { a.view(); });
  SAME(since(b), Calls{"view 1.778 2 0.75"});
}

void a_signal_setting_that_a_watch_takes_only_as_it_starts_tunes_again() {
  Bench b;
  b.run();
  since(b);
  const auto change = [&](const std::function<void(Settings &)> &c) {
    b.settings.update(c);
    b.act([](Actions &a) { a.signal(); });
    return since(b);
  };
  SAME(change([](Settings &s) { s.sample_rate = RateChoice::R20; }), Calls{"watch 5760 again"});
  SAME(change([](Settings &s) { s.diversity = DiversityChoice::Best; }), Calls{});
  SAME(change([](Settings &s) { s.offset_tune = false; }), Calls{"watch 5760 again"});
  SAME(change([](Settings &s) { s.blind_spot_repair = false; }), Calls{});
  SAME(change([](Settings &s) { s.gain_auto = false; }), Calls{"watch 5760 again"});
  SAME(change([](Settings &s) { s.gain_db = 40; }), Calls{"watch 5760 again"});
  scan(b);
  since(b);
  SAME(change([](Settings &s) { s.gain_db = 20; }), Calls{});  // nothing is watched: the scan goes on
}

// ---------------------------------------------------------------------------------------- channels and scans
void a_channel_picked_is_watched_and_a_scan_starts_from_it() {
  Bench b;
  b.run();
  since(b);
  tune(b, 5800, 'F');
  SAME(since(b), (Calls{"card F4", "watch 5800 fresh"}));  // the card names it before the picture goes
  scan(b);
  SAME(since(b), Calls{"scan 5800"});
  CHECK(b.state().scanning && b.state().locked == false && !b.state().info);
}

void a_channel_picked_before_the_radio_is_up_is_watched_once_it_is() {
  Bench b;
  b.start();
  tune(b, 5658, 'R');
  scan(b);  // (there is nothing to scan with: it is not owed)
  SAME(b.engine.order(kModes), "");
  b.plug(at_usb3());
  SAME(b.engine.order(kModes), "watch");
  SAME(b.engine.last("watch"), "watch 5658 fresh");
}

void a_second_scan_that_sees_nothing_new_says_so_and_the_nominal_frequency_is_tuned() {
  Bench b;
  b.system.bus = {at_usb3()};
  b.start();
  b.engine.finish_scan({{5769.2, "R4", 31}, {5760.4, "F2", 12}});
  b.pass(300);
  SAME(b.state().found.size(), size_t{2});
  // while that scan's result stands, the channel is tuned where its transmitter was measured
  since(b);
  tune(b, 5769, 'R');
  SAME(since(b), (Calls{"card R4", "watch 5769.2 fresh"}));
  b.pass(10'000);  // the radio last saw them 10 s ago
  scan(b);
  SAME(b.engine.last("scan"), "scan 5769");
  CHECK(b.state().found.empty());
  b.pass(1000);
  b.engine.finish_scan({});
  b.pass(300);
  CHECK(b.state().found.empty() && b.state().scan_found_nothing);
  SAME(b.state().detail, tr(Txt::status_still_looking));  // the radio is back on the saved channel, looking
  since(b);
  tune(b, 5769, 'R');
  SAME(since(b), (Calls{"card R4", "watch 5769 fresh"}));
  CHECK(!b.state().scan_found_nothing);
  // and a picture after all takes the word back, too
  scan(b);
  b.engine.finish_scan({});
  b.engine.locked = true;
  b.pass(300);
  CHECK(b.state().locked && !b.state().scan_found_nothing);
}

void a_transmitter_off_the_channels_is_kept_by_its_own_frequency() {
  Bench b;
  b.system.bus = {at_usb3()};
  b.start();
  b.engine.finish_scan({{5653, "R1", 30}});  // 5 MHz below R1
  b.pass(300);
  SAME(b.settings.get().channel_mhz, 5653);
  SAME(b.state().headline, "5653 MHz");
  SAME(b.engine.last("card"), "card 5653");
  CHECK(b.state().info && b.state().info->channel.empty() && b.state().info->mhz == 5653);
  Bench again;
  again.channel(5653, 'R');
  again.run();
  SAME(again.engine.last("watch"), "watch 5653 fresh");
}

// ---------------------------------------------------------------------------------------- HDZero
void the_system_picked_watches_the_channel_as_hdzero_and_back() {
  Bench b;
  b.run();
  since(b);
  tune(b, 5760, 'F', true);
  SAME(since(b), (Calls{"card HDZero F2", "watch 5760 fresh hdzero"}));
  tune(b, 5800, 'F', true);
  SAME(since(b), (Calls{"card HDZero F4", "watch 5800 fresh hdzero"}));
  scan(b);
  SAME(since(b), Calls{"scan 5800 hdzero"});
  b.engine.finish_scan({});
  b.pass(300);
  since(b);
  tune(b, 5800, 'F');
  SAME(since(b), (Calls{"card F4", "watch 5800 fresh"}));
}

void a_scan_that_ends_on_hdzero_takes_it_and_what_it_found_is_tuned_as_it_is() {
  Bench b;
  b.run();
  scan(b);
  b.engine.finish_scan({{5805.5, "R5", 20, "HDZero", true}, {5732, "R3", 31}});
  b.pass(300);  // F2 was not seen: the strongest, R3 (analog)
  CHECK(!b.settings.get().hdzero && b.settings.get().channel_mhz == 5732);
  since(b);
  tune(b, 5806, 'R');  // (where an HDZero transmitter is says nothing of an analog one's place)
  SAME(since(b), (Calls{"card R5", "watch 5806 fresh"}));
  tune(b, 5806, 'R', true);
  SAME(since(b), (Calls{"card HDZero R5", "watch 5805.5 fresh hdzero"}));
  scan(b);
  b.engine.finish_scan({{5806, "R5", 20, "HDZero", true}});
  b.pass(300);
  CHECK(b.settings.get().hdzero);
  SAME(b.state().headline, "HDZero R5 · 5806 MHz");
  scan(b);
  b.engine.finish_scan({{5436, "L3", 22, "HDZero", true}});  // on its Lowband
  b.pass(300);
  CHECK(b.settings.get().hdzero && b.settings.get().channel_mhz == 5436 && b.settings.get().band == 'L');
}

void on_usb2_hdzero_says_it_needs_usb3_and_analog_on_the_same_channel_is_watched() {
  Bench b;
  b.engine.fast = false;
  b.engine.locked = true;
  b.run();
  const std::string picture = b.state().detail;
  CHECK(picture.starts_with("NTSC"));
  tune(b, 5760, 'F', true);
  SAME(b.engine.mode + "|" + b.state().detail, "idle|" + tr(Txt::hdzero_needs_usb3));
  tune(b, 5760, 'F');
  SAME(b.engine.mode + "|" + b.state().detail, "watch|" + picture);
}

// What the marks on the channels go by, whatever the radio does meanwhile: a scan is no reason for others.
void whether_analog_is_tuned_beside_its_channel_is_the_radios_to_say() {
  Bench b;
  b.start();  // no adapter: by the settings
  CHECK(b.state().tuned_beside(5760));
  b.settings.update([](Settings &s) { s.offset_tune = false; });
  b.pass(300);
  CHECK(!b.state().tuned_beside(5760));
  b.settings.update([](Settings &s) { s.offset_tune = true; });

  Bench on3;
  on3.run();
  const auto beside = [](Bench &x) {  // on the channel watched, and on another; and so in a scan and after it
    x.pass(300);
    return shown(x.state().tuned_beside(5760)) + " " + shown(x.state().tuned_beside(5800));
  };
  SAME(beside(on3), "true true");
  on3.engine.msps = 20;  // fallen back: this watch alone ...
  SAME(beside(on3), "false true");
  on3.engine.fallback_lasts = true;  // ... or those after it too
  SAME(beside(on3), "false false");
  scan(on3);
  SAME(beside(on3), "false false");
  on3.engine.finish_scan({});
  SAME(beside(on3), "false false");

  Bench on2;
  on2.engine.fast = false;
  on2.run();
  SAME(beside(on2), "false false");
  scan(on2);
  SAME(beside(on2), "false false");
}

void an_hdzero_picture_says_the_vtxs_mode_and_takes_the_shape_it_says() {
  Bench b;
  b.channel(5760, 'F', true);
  b.run();
  SAME(b.engine.last("view"), "view 1.333 0 1.00");  // nothing said yet
  b.engine.locked = true;
  b.engine.hdz_aspect = "16:9";
  b.pass(500);
  CHECK(b.state().detail.starts_with("HDZero 720p60 ·") && b.state().video_std == VideoStd::Hdz720p60);
  SAME(b.engine.last("view"), "view 1.778 0 1.00");
  CHECK(b.settings.get().hdz_wide && !b.settings.get().wide);  // the analog camera's is its own
  b.engine.hdz_std = {"HDZero 540p90 crop", 90};
  b.pass(500);
  CHECK(b.state().detail.starts_with("HDZero 540p90 crop ·"));
  // no picture, so no word: the shape stays, and the view is not given again
  b.engine.locked = false;
  b.engine.hdz_aspect = "";
  since(b);
  b.pass(500);
  SAME(since(b), Calls{});
  // analog: the View setting's; back to HDZero: the VTX's last word, before it says it again
  tune(b, 5760, 'F');
  SAME(b.engine.last("view"), "view 1.333 0 1.00");
  tune(b, 5760, 'F', true);
  SAME(b.engine.last("view"), "view 1.778 0 1.00");
  b.engine.locked = true;
  b.engine.hdz_aspect = "4:3";
  b.pass(500);
  SAME(b.engine.last("view"), "view 1.333 0 1.00");
  CHECK(!b.settings.get().hdz_wide);
}

void a_vtx_in_a_mode_not_decoded_is_named_instead_of_looked_for() {
  Bench b;
  b.channel(5760, 'F', true);
  b.run();
  SAME(b.state().detail, tr(Txt::status_looking));
  b.engine.locked = true;
  b.engine.hdz_undecoded = "1080p24";
  b.pass(500);
  const std::string advice = tr(Txt::undecoded_mode_advice, {"1080p24"});
  SAME(status_line(b), "HDZero F2 · 5760 MHz|" + advice);
  CHECK(b.state().tone == Tone::Warn && !b.state().locked);
  CHECK(b.state().stats.starts_with(advice + "\n"));
  b.engine.hdz_undecoded = "";
  b.pass(500);
  CHECK(b.state().detail.starts_with("HDZero 720p60 ·") && b.state().stats.find(advice) == std::string::npos);
}

// ---------------------------------------------------------------------------------------- is the computer keeping up
void blocks_lost_anywhere_are_counted_on_the_signal_tab() {
  Bench b;
  b.run();
  CHECK(b.state().stats.find(" 0 dropped") != std::string::npos);
  b.engine.dropped = 2;
  b.engine.stream_dropped = 5;
  b.pass(500);
  CHECK(b.state().stats.find(" 7 dropped") != std::string::npos);
}

void the_pictures_delay_is_on_the_signal_tab_while_there_is_one() {
  Bench b;
  b.run();
  const auto line = [&](const PictureDelay &delay) {
    b.engine.delay = delay;
    b.pass(500);
    const std::string &all = b.state().stats;
    const size_t at = all.find("Picture delay");
    return at == std::string::npos ? "" : all.substr(at, all.find('\n', at) - at);
  };
  PictureDelay shown;
  shown.shown = {46.2, 31.0, 0}, shown.refresh_hz = 144;
  SAME(line(shown), "");
  b.engine.locked = true;
  SAME(line(shown), "Picture delay 46 ms at the top, 31 at the bottom · 144 Hz display");
  SAME(line({}), "");  // nothing measured: nothing said
}

void a_block_lost_in_the_queue_says_it_for_five_seconds() {
  Bench b;
  b.run();
  b.pass(6000);
  b.engine.dropped = 1;
  b.pass(500);
  SAME(status_line(b), "F2 · 5760 MHz|" + tr(Txt::overload_advice));
  CHECK(b.state().tone == Tone::Warn && b.state().say_over_picture());
  CHECK(b.state().stats.starts_with(tr(Txt::overload_advice) + " " + tr(Txt::overload_rate_advice) + "\n"));
  b.pass(6000);
  SAME(b.state().detail, tr(Txt::status_looking));
  b.engine.demod_load = 0.97;  // the thread that Weak signal recovery works on
  b.pass(500);
  SAME(b.state().detail, tr(Txt::overload_advice_weak_signal));
  // the adapter opened anew: its queues count from 0 again, and the first block lost is a new one
  b.engine.demod_load = 0;
  b.engine.dropped = 5;
  b.pass(6000);
  b.engine.stopped = "wedged";
  b.engine.dropped = 1;  // (that one as it started, which says nothing)
  b.pass(1000);
  SAME(b.state().detail, tr(Txt::status_looking));
  b.pass(KeepingUp::kStartMs);
  b.engine.dropped = 2;
  b.pass(500);
  SAME(b.state().detail, tr(Txt::overload_advice));
}

void an_hdzero_watch_that_falls_behind_says_so_in_its_own_words() {
  Bench b;
  b.channel(5760, 'F', true);
  b.run();
  b.pass(KeepingUp::kStartMs);
  b.engine.decode_dropped = 3;
  b.pass(500);
  SAME(b.state().detail, tr(Txt::hdzero_overload_advice));
  b.settings.update([](Settings &s) { s.diversity = DiversityChoice::Best; });
  b.pass(500);
  SAME(b.state().detail, tr(Txt::hdzero_overload_advice_on_best));
}

void late_usb_blocks_say_it_only_while_the_radio_holds_enough_of_them_against_the_computer() {
  Bench b;
  b.run();
  b.engine.stream_dropped = 38;
  b.engine.late_busy = KeepingUp::kLateBlocks - 1;
  b.pass(500);
  SAME(b.state().detail, tr(Txt::status_looking));
  b.engine.late_busy = KeepingUp::kLateBlocks;
  b.pass(500);
  SAME(b.state().detail, tr(Txt::overload_advice));
  b.engine.late_busy = 1;
  b.pass(500);
  SAME(b.state().detail, tr(Txt::status_looking));
}

// ---------------------------------------------------------------------------------------- the Spectrum tab
constexpr const char *kMain = "sweep 5635 5955", *kLow = "sweep 5340 5640";

void the_spectrum_tab_sweeps_only_when_asked_and_leaving_it_ends_that() {
  Bench b;
  b.run();
  b.engine.locked = true;
  since(b);
  b.act([](Actions &a) { a.spectrum_shown(true); });
  b.pass(1000);
  SAME(since(b), Calls{});  // the picture goes on
  CHECK(b.state().locked && b.state().spectrum && !b.state().spectrum->empty());
  b.act([](Actions &a) { a.sweep(true); });
  SAME(since(b), Calls{kMain});
  CHECK(b.state().sweeping && !b.state().locked && b.state().spectrum->at_mhz > 0);
  SAME(b.state().headline, "Spectrum");
  b.act([](Actions &a) { a.sweep(false); });
  SAME(since(b), Calls{"watch 5760 fresh"});
  b.act([](Actions &a) { a.sweep(true); });
  since(b);
  b.act([](Actions &a) { a.spectrum_shown(false); });
  SAME(since(b), Calls{"watch 5760 fresh"});
  CHECK(!b.state().spectrum && !b.state().sweeping);
  b.pass(1000);
  b.act([](Actions &a) { a.spectrum_shown(true); });
  b.pass(1000);
  SAME(since(b), Calls{});  // and it does not begin again by itself
}

void a_channel_picked_ends_the_sweep_and_another_span_moves_it() {
  Bench b;
  b.run();
  b.act([](Actions &a) { a.spectrum_shown(true), a.sweep(true); });
  b.settings.update([](Settings &s) { s.band = 'L'; });
  since(b);
  b.act([](Actions &a) { a.spectrum_span(); });
  SAME(since(b), Calls{kLow});
  tune(b, 5800, 'F');
  SAME(since(b), (Calls{"card F4", "watch 5800 fresh"}));
  b.act([](Actions &a) { a.spectrum_span(); });
  SAME(since(b), Calls{});  // nothing sweeps
}

void with_no_channel_chosen_the_end_of_a_sweep_leaves_the_radio_idle() {
  Bench b;
  b.system.bus = {at_usb3()};
  b.start();
  b.engine.finish_scan({});
  b.pass(300);
  b.act([](Actions &a) { a.spectrum_shown(true), a.sweep(true); });
  SAME(b.engine.mode, "sweep");
  b.act([](Actions &a) { a.tune(); });
  SAME(b.engine.mode, "idle");
}

void a_scan_under_way_finishes_before_the_sweep_starts() {
  Bench b;
  b.system.bus = {at_usb3()};
  b.start();
  b.act([](Actions &a) { a.spectrum_shown(true), a.sweep(true); });
  b.pass(1000);
  SAME(b.engine.mode, "scan");
  b.engine.finish_scan({{5769.2, "R4", 31}});
  b.pass(300);
  SAME(b.engine.mode + " " + b.engine.last("sweep"), std::string("sweep ") + kMain);
  SAME(b.settings.get().channel_mhz, 5769);  // the channel the scan chose is kept for afterwards
}

void after_a_reopen_the_sweep_goes_on_and_with_no_radio_there_is_no_spectrum() {
  Bench b;
  b.run();
  b.act([](Actions &a) { a.spectrum_shown(true), a.sweep(true); });
  since(b);
  b.engine.stopped = "wedged";
  b.pass(1000);
  SAME(b.engine.last("sweep"), kMain);
  SAME(b.engine.count("watch"), 0);
  b.unplug(at_usb3());
  b.pass(500);
  CHECK(!b.state().spectrum && !b.state().sweeping);
}

// ---------------------------------------------------------------------------------------- developer options
void the_usb_check_runs_both_rates_and_then_watches_the_channel() {
  Bench b;
  b.run();
  since(b);
  b.act([](Actions &a) { a.usb_check(); });
  SAME(since(b), Calls{"test 1 60"});
  b.engine.test_runs(40, 1);
  b.pass(300);
  SAME(b.state().headline, "USB check");
  CHECK(!b.state().radio_ready && b.state().usb_check.kind == UsbCheckState::Kind::Measuring);
  // the radio is its own meanwhile
  tune(b, 5800, 'F');
  scan(b);
  b.act([](Actions &a) { a.sweep(true), a.sweep(false); });
  b.act([](Actions &a) { a.capture(2, false); });
  b.settings.update([](Settings &s) { s.sample_rate = RateChoice::R20; });
  b.act([](Actions &a) { a.signal(); });
  SAME(since(b), Calls{"card F4"});
  for (int t = 0; t < 60; t++) {
    b.pass(1000, 250);
    if (b.engine.mode == "test") b.engine.test_runs(40, t + 2);
  }
  b.engine.test_runs(40, 60, true);
  for (int i = 0; i < 10; i++) {  // (one test is over and the next begun between two words of the radio's)
    b.pass(50);
    SAME(b.state().headline, "USB check");
  }
  SAME(since(b), Calls{"test 2 60"});
  b.engine.test_runs(20, 60, true);
  b.pass(500);
  SAME(b.engine.order({"signal", "watch"}), "signal watch");
  SAME(since(b), Calls{"watch 5800 fresh"});
  CHECK(b.state().usb_check.kind == UsbCheckState::Kind::Saved && b.state().radio_ready);
}

void a_usb_check_stopped_gives_the_radio_back() {
  Bench b;
  b.run();
  b.act([](Actions &a) { a.usb_check(); });
  since(b);
  b.act([](Actions &a) { a.usb_check(); });
  SAME(since(b), Calls{"watch 5760 fresh"});
  SAME(b.state().usb_check.kind, UsbCheckState::Kind::Idle);
  // through a fault it goes on once the adapter is open again
  b.act([](Actions &a) { a.usb_check(); });
  since(b);
  b.engine.stopped = "wedged";
  b.pass(1000);
  SAME(b.engine.count("test"), 1);
  SAME(b.engine.count("watch"), 0);
  // and it ends when the adapter stays away, whatever else is plugged in and out meanwhile
  b.settings.update([](Settings &s) { s.adapter = "2:4"; });  // (this one: no other will do)
  b.plug(at_usb2("7"));
  b.unplug(at_usb3());
  b.pass(500);
  for (int i = 0; i < 24 && b.state().usb_check.kind != UsbCheckState::Kind::Saved; i++) {
    i % 2 ? b.unplug(at_usb2("8")) : b.plug(at_usb2("8"));
    b.pass(500);
  }
  b.pass(500);
  SAME(b.state().usb_check.kind, UsbCheckState::Kind::Saved);
}

void a_capture_is_asked_of_the_radio_and_the_check_waits_for_it() {
  Bench b;
  b.run();
  b.act([](Actions &a) { a.capture(2, false); });
  SAME(b.engine.last("record"), "record 2");
  CHECK(b.state().dev.capturing());
  b.act([](Actions &a) { a.usb_check(); });
  SAME(b.engine.count("test"), 0);
  b.act([](Actions &a) { a.stop_capture(); });
  SAME(b.engine.last("record"), "record 0");
}

void the_logs_are_saved_and_their_folder_opened() {
  Bench b;
  b.start();
  b.act([](Actions &a) { a.save_logs(); });
  b.pass(300);
  CHECK(!b.state().dev.saving_logs && !b.state().dev.logs.empty());
  b.act([](Actions &a) { a.open_dev_folder(); });
  SAME(b.system.opened.size(), size_t{1});
  CHECK(b.state().notices.empty());
  b.system.opens = false;
  b.act([](Actions &a) { a.open_dev_folder(); });
  SAME(b.state().notices, Calls{tr(Txt::dev_no_folder_app, {b.system.opened.back()})});
}

// The system may take its time over them (a folder on a network): the workers ask, and the session waits for neither.
void the_systems_folders_are_asked_for_on_a_worker_and_the_adapter_does_not_wait() {
  Bench b;
  b.channel(5760, 'F');
  b.system.bus = {at_usb3()};
  b.asks.held = b.files.held = true;
  b.start();
  b.act([](Actions &a) { a.count_clips(); });  // (the DVR tab is the one open)
  b.act([](Actions &a) { a.capture(2, false); });
  b.pass(1000);
  SAME(b.system.folders, 0);
  SAME(b.link(), LinkState::Running);
  CHECK(!b.state().clips.known && b.state().dev.folder.empty());
  b.asks.held = b.files.held = false;
  b.pass(300);
  CHECK(b.state().clips.known && !b.state().dev.folder.empty());
  SAME(b.engine.last("record"), "record 2");
}

// The zip of a capture that the app was closed in the middle of is in the downloads folder: the next start ends it.
void a_capture_left_by_the_run_before_is_saved_at_the_start() {
  Bench b;
  const std::filesystem::path in = std::filesystem::path(b.system.folder.path()) / "Downloads" / "fpvDROID";
  std::filesystem::create_directories(in);
  const std::string zip = utf8_of(in / "rec-20261225-045903.zip");
  std::fputs("samples", Zip::begin(zip, "rec-20261225-045903.pk48").get());
  std::ofstream(in / "rec-20261225-045903.json") << R"({"samples":1000,"bank_samples":4096,"pk48_bytes":7})";
  b.run();
  SAME(b.state().notices.size(), size_t{1});
  CHECK(b.state().notices.front().starts_with("Saved rec-20261225-045903.zip"));
  CHECK(std::filesystem::exists(in / "rec-20261225-045903.zip") &&
        !std::filesystem::exists(in / "rec-20261225-045903.zip.part"));
  CHECK(!b.state().dev.capturing());
}

// ---------------------------------------------------------------------------------------- a newer release
std::string release(const std::string &version, const std::string &file = "") {
#if defined(_WIN32)
  const std::string mine = "fpvdroid-windows-x64.zip";
#elif defined(__APPLE__)
  const std::string mine = "fpvdroid-macos-universal.dmg";
#else
  const std::string mine = "fpvdroid-linux-x64.tar.gz";
#endif
  return R"({"tag_name":"v)" + version + R"(","draft":false,"prerelease":false,"assets":[{"name":"fpvdroid.apk"},{"name":")" +
         (file.empty() ? mine : file) + "\"}]}";
}

void a_newer_release_is_told_of_once_some_seconds_after_the_start() {
  Bench b;
  b.build.release = true;
  b.system.web = release("1.3.0");
  b.start();
  b.pass(4000);
  CHECK(b.system.asked.empty());
  b.pass(1500);
  SAME(b.system.asked, Calls{kLatestRelease});
  SAME(b.state().update, "1.3.0");
  b.act([](Actions &a) { a.open_update(); });
  SAME(b.system.opened, Calls{"https://github.com/Auburn/fpvDROID/releases/tag/v1.3.0"});
  SAME(b.state().update, "");
  b.pass(60'000, 250);
  SAME(b.system.asked.size(), size_t{1});  // once in a run
  CHECK(b.state().update.empty() && b.settings.get().update_skipped.empty());  // (and it will be told of again)
}

void a_version_skipped_is_not_told_of_again_but_the_next_one_is() {
  const auto told = [](const std::string &version, const std::string &skipped, bool skip = false) {
    Bench b;
    b.build.release = true;
    b.settings.update([&](Settings &s) { s.update_skipped = skipped; });
    b.system.web = release(version);
    b.start();
    b.pass(6000);
    const std::string said = b.state().update;
    if (skip) b.act([](Actions &a) { a.skip_update(); });
    if (skip) SAME(b.state().update + "|" + b.settings.get().update_skipped, "|" + version);
    return said;
  };
  SAME(told("1.3.0", "", true), "1.3.0");
  SAME(told("1.3.0", "1.3.0"), "");
  SAME(told("1.4.0", "1.3.0"), "1.4.0");
  SAME(told("1.2.2", ""), "");
}

void nothing_is_said_of_a_release_without_this_systems_file_or_without_an_answer() {
  const auto told = [](const std::string &web, bool is_release = true) {
    Bench b;
    b.build.release = is_release;
    b.system.web = web;
    b.start();
    b.pass(6000);
    SAME(b.system.asked.size(), size_t{is_release});  // (a build of one's own does not even ask)
    return b.state().update;
  };
  SAME(told(release("1.3.0", "fpvdroid.apk")), "");
  SAME(told(""), "");
  SAME(told("<html>Sign in to the hotel's network</html>"), "");
  SAME(told(release("1.3.0"), false), "");
  const auto has = [](const char *file, System s) { return has_file_for({"1.3.0", {"fpvdroid.apk", file}}, s); };
  CHECK(has("fpvDROID-setup-1.3.0.exe", System::Windows) && has("fpvDROID-1.3.0-Windows-x64.zip", System::Windows));
  CHECK(has("fpvdroid_1.3.0_amd64.deb", System::Linux) && has("fpvDROID-x86_64.AppImage", System::Linux));
  CHECK(has("fpvDROID-1.3.0.dmg", System::Mac) && !has("fpvDROID-1.3.0.dmg", System::Windows));
  CHECK(!has("fpvdroid.apk", System::Linux) && !has("fpvDROID-1.3.0.msi", System::Linux));
}

void a_computer_without_a_browser_is_told_where_it_is() {
  Bench b;
  b.build.release = true;
  b.system.web = release("1.3.0");
  b.system.opens = false;
  b.start();
  b.pass(6000);
  b.act([](Actions &a) { a.open_update(); });
  SAME(b.state().notices, Calls{tr(Txt::update_no_browser, {kReleases})});
}

// ---------------------------------------------------------------------------------------- the rest
void the_last_notices_are_kept_and_numbered() {
  Bench b;
  b.start();
  b.system.opens = false;
  for (int i = 1; i <= 10; i++) b.act([](Actions &a) { a.open_clips_folder(); });
  SAME(b.state().notices.size(), SessionCore::kNotices);
  SAME(b.state().notice_seq, uint64_t{10});
}

void the_screen_is_kept_on_from_the_first_picture_to_a_minute_after_the_last() {
  Bench b;
  b.run();
  CHECK(b.system.screen.empty());
  b.engine.locked = true;
  b.pass(500);
  SAME(b.system.screen, std::vector<bool>{true});
  for (int i = 0; i < 3; i++) {  // fades and a swap of the battery
    b.engine.locked = false;
    b.pass(50'000, 250);
    b.engine.locked = true;
    b.pass(1000);
  }
  SAME(b.system.screen, std::vector<bool>{true});
  b.engine.locked = false;
  b.pass(61'000, 250);
  SAME(b.system.screen, (std::vector<bool>{true, false}));
  b.engine.locked = true;
  b.pass(500);
  b.core->stop();
  SAME(b.system.screen, (std::vector<bool>{true, false, true, false}));
}

void the_end_saves_the_clip_and_lets_go_of_the_adapter_and_nothing_is_asked_after_it() {
  Bench b;
  b.run();
  b.engine.locked = true;
  b.pass(500);
  b.act([](Actions &a) { a.record(); });
  SAME(b.state().record.kind, RecordState::Kind::Recording);
  b.usb.held = true;  // the driver takes its time
  since(b);
  b.act([](Actions &a) { static_cast<SessionCore &>(a).stop(); });
  CHECK(b.recorder.stopped && !b.core->ended());
  b.recorder.finish();
  b.pass(1000);
  CHECK(!b.core->ended());
  b.usb.held = false;
  b.pass(100);
  CHECK(b.core->ended());
  SAME(since(b), Calls{"close"});
  {
    Bench early;  // (nor while the recorder still looks for an encoder: it must outlive that)
    early.asks.held = true;
    early.start();
    early.core->stop();
    early.pass(1000);
    CHECK(!early.core->ended());
    early.asks.held = false;
    early.pass(300);
    CHECK(early.core->ended());
  }
  const int statuses = b.engine.statuses;
  b.act([](Actions &a) {
    a.tune(), a.scan(), a.record(), a.signal(), a.sweep(true), a.spectrum_shown(false), a.capture(2, false), a.stop_capture();
    a.save_logs(), a.usb_check(), a.status_action(), a.set_up_adapter(), a.give_adapter_back(), a.pick_adapter();
  });
  b.bus_changed();
  b.pass(1000);
  SAME(b.engine.order({"open", "watch", "scan", "sweep", "test", "record"}), "");
  SAME(b.engine.statuses, statuses);
}
}  // namespace

int main() {
  with_no_adapter_the_settings_are_given_and_nothing_else_is_asked();
  a_first_run_scans_and_takes_the_channel_the_scan_ends_on();
  a_first_scan_that_finds_nothing_says_so();
  a_saved_channel_is_watched_at_once();
  picture_and_view_settings_reach_the_engine();
  a_signal_setting_that_a_watch_takes_only_as_it_starts_tunes_again();
  a_channel_picked_is_watched_and_a_scan_starts_from_it();
  a_channel_picked_before_the_radio_is_up_is_watched_once_it_is();
  a_second_scan_that_sees_nothing_new_says_so_and_the_nominal_frequency_is_tuned();
  a_transmitter_off_the_channels_is_kept_by_its_own_frequency();
  the_system_picked_watches_the_channel_as_hdzero_and_back();
  a_scan_that_ends_on_hdzero_takes_it_and_what_it_found_is_tuned_as_it_is();
  on_usb2_hdzero_says_it_needs_usb3_and_analog_on_the_same_channel_is_watched();
  whether_analog_is_tuned_beside_its_channel_is_the_radios_to_say();
  an_hdzero_picture_says_the_vtxs_mode_and_takes_the_shape_it_says();
  a_vtx_in_a_mode_not_decoded_is_named_instead_of_looked_for();
  blocks_lost_anywhere_are_counted_on_the_signal_tab();
  the_pictures_delay_is_on_the_signal_tab_while_there_is_one();
  a_block_lost_in_the_queue_says_it_for_five_seconds();
  an_hdzero_watch_that_falls_behind_says_so_in_its_own_words();
  late_usb_blocks_say_it_only_while_the_radio_holds_enough_of_them_against_the_computer();
  the_spectrum_tab_sweeps_only_when_asked_and_leaving_it_ends_that();
  a_channel_picked_ends_the_sweep_and_another_span_moves_it();
  with_no_channel_chosen_the_end_of_a_sweep_leaves_the_radio_idle();
  a_scan_under_way_finishes_before_the_sweep_starts();
  after_a_reopen_the_sweep_goes_on_and_with_no_radio_there_is_no_spectrum();
  the_usb_check_runs_both_rates_and_then_watches_the_channel();
  a_usb_check_stopped_gives_the_radio_back();
  a_capture_is_asked_of_the_radio_and_the_check_waits_for_it();
  the_logs_are_saved_and_their_folder_opened();
  the_systems_folders_are_asked_for_on_a_worker_and_the_adapter_does_not_wait();
  a_capture_left_by_the_run_before_is_saved_at_the_start();
  a_newer_release_is_told_of_once_some_seconds_after_the_start();
  a_version_skipped_is_not_told_of_again_but_the_next_one_is();
  nothing_is_said_of_a_release_without_this_systems_file_or_without_an_answer();
  a_computer_without_a_browser_is_told_where_it_is();
  the_last_notices_are_kept_and_numbered();
  the_screen_is_kept_on_from_the_first_picture_to_a_minute_after_the_last();
  the_end_saves_the_clip_and_lets_go_of_the_adapter_and_nothing_is_asked_after_it();
  return done("session_tests");
}
