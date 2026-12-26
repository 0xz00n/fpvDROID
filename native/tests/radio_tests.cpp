// kp_radio_tests: the radio's rules that need no adapter (ctest: "radio"). Plain checks, no framework: each
// failed CHECK prints its line, and the program's exit status says whether any did.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "bank_holes.h"
#include "bank_order.h"
#include "capture_pack.h"
#include "crc32.h"
#include "decoder_helps.h"
#include "fallback_policy.h"
#include "frame_gate.h"
#include "gain_control.h"
#include "hdz_gain.h"
#include "iq_file.h"
#include "recording.h"
#include "steps.h"

using namespace kp;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                  \
  do {                                                                            \
    g_checks++;                                                                   \
    if (!(c)) {                                                                   \
      g_failed++;                                                                 \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                             \
  } while (0)

using FP = FallbackPolicy;
static constexpr double k40 = 40e6, k20 = 20e6;
static constexpr FP::Stopped kWedged = FP::Stopped::Wedged, kFailing = FP::Stopped::StreamFailing;
// the busier processing thread's load at the polls: busy unless a test says otherwise
static constexpr double kBusy = 0.9, kIdle = 0.6;

// A watch from t0 to t1 with the receiver's count read whenever the policy asks: `total` at every poll, with the
// processing at `load`. True when a poll said to fall back.
static bool poll(FP &p, int64_t t0, int64_t t1, double fs, uint64_t total, double load = kBusy) {
  for (int64_t t = t0; t <= t1; t += 50)
    if (p.poll_due(t) && p.blocks_lost(t, fs, total, load, /*picture=*/true)) return true;
  return false;
}

// ---------------------------------------------------------------------------------------- FallbackPolicy

static void fallback_restarts() {
  FP p;
  CHECK(!p.active() && p.rate_for(1) == 1 && p.rate_for(2) == 2);
  p.watch_started(1000);
  // any number of them inside the grace: a stream that starts badly is left alone
  for (int64_t t = 1000; t < 1000 + FP::kGraceMs; t += 300) CHECK(!p.stream_restarted(t, k40));
  CHECK(!p.active());
  // after it, the third within the window
  const int64_t g = 1000 + FP::kGraceMs;
  CHECK(!p.stream_restarted(g, k40));
  CHECK(!p.stream_restarted(g + 2000, k40));
  CHECK(p.stream_restarted(g + FP::kWindowMs, k40));  // the first is still (just) inside the window
  CHECK(p.active() && p.rate_for(1) == 2 && p.rate_for(2) == 2);
}

static void fallback_restarts_spread_out() {
  FP p;
  p.watch_started(0);
  // two in any window, for a minute: a stream that restarts now and then stays at 40 MS/s
  for (int64_t t = FP::kGraceMs; t < 60000; t += FP::kWindowMs / 2 + 1) CHECK(!p.stream_restarted(t, k40));
  CHECK(!p.active());
}

static void fallback_only_from_40() {
  FP p;
  p.watch_started(0);
  for (int64_t t = FP::kGraceMs; t < FP::kGraceMs + 3000; t += 100) CHECK(!p.stream_restarted(t, k20));
  CHECK(!poll(p, FP::kGraceMs + 3000, FP::kGraceMs + 6000, k20, 0));
  CHECK(!poll(p, FP::kGraceMs + 6050, FP::kGraceMs + 9000, k20, 500));
  CHECK(!p.active());
}

static void fallback_lost_blocks() {
  FP p;
  p.watch_started(0);
  // lost during the grace: not held against the stream, however many
  CHECK(!poll(p, 0, 5000, k40, 7));
  CHECK(!poll(p, 5050, FP::kGraceMs + 1000, k40, 7 + 400));
  // one short of the threshold after it: still not
  CHECK(!poll(p, FP::kGraceMs + 1050, FP::kGraceMs + 2000, k40, 407 + LostBlocksRule::kDrops - 1));
  CHECK(!p.active());
  // the one more: a spell, after the one that was in the grace
  CHECK(poll(p, FP::kGraceMs + 2050, FP::kGraceMs + 3000, k40, 407 + LostBlocksRule::kDrops));
  CHECK(p.active());
}

static void fallback_lost_blocks_slowly() {
  FP p;
  p.watch_started(0);
  // the threshold less one in every window, kept up: a host that stalls now and then stays at 40 MS/s
  uint64_t total = 0;
  for (int64_t t = FP::kGraceMs; t < 90000; t += FP::kWindowMs + FP::kPollMs + 50) {
    total += LostBlocksRule::kDrops - 1;
    CHECK(!poll(p, t, t + FP::kWindowMs + FP::kPollMs, k40, total));
  }
  CHECK(!p.active());
}

// The kernel resets the adapter's USB port under the stream (issue 115's Fold8), which goes on in place: nothing the
// drop cost is held against 40 MS/s, and the fresh stream has a grace of its own, as after an open.
static void fallback_not_for_a_port_reset() {
  FP p;
  p.watch_started(0);
  uint64_t lost = 0;
  int64_t t = FP::kGraceMs;
  // every 15 s for five minutes, each with 21 blocks lost as the fresh stream begins (an LG G7+'s, 2026-12-22), and
  // now and then two restarts before it holds
  for (int i = 0; i < 20; i++) {
    CHECK(!poll(p, t, t + 14000, k40, lost));
    t += 15000;
    p.port_reset(t);
    for (int k = 0; k <= i % 3; k++) CHECK(!p.stream_restarted(t + 300 * k, k40));
    lost += 21;
  }
  CHECK(!p.active());
  // what was counted before a reset is forgotten: two restarts, the reset, and one more
  FP q;
  q.watch_started(0);
  const int64_t g = FP::kGraceMs;
  CHECK(!q.stream_restarted(g, k40) && !q.stream_restarted(g + 100, k40));
  q.port_reset(g + 200);
  CHECK(!q.stream_restarted(g + 200, k40) && !q.active());
  // a stream that does not hold up falls back all the same, once the new grace is over
  const int64_t g2 = g + 200 + FP::kGraceMs;
  CHECK(!q.stream_restarted(g2, k40) && !q.stream_restarted(g2 + 100, k40) && q.stream_restarted(g2 + 200, k40));
  // and a fallback made stays through the resets after it
  q.port_reset(g2 + 5000);
  CHECK(q.active() && q.rate_for(1) == 2);
}

static void fallback_poll_cadence() {
  FP p;
  p.watch_started(100);
  CHECK(p.poll_due(100));  // the watch's first block gives the count to measure from
  CHECK(!p.poll_due(100 + FP::kPollMs - 1));
  CHECK(p.poll_due(100 + FP::kPollMs));
  CHECK(!p.poll_due(100 + FP::kPollMs + 1));
}

static void fallback_cleared() {
  FP p;
  p.watch_started(0);
  for (int i = 0; i < FP::kFaults; i++) p.stream_restarted(FP::kGraceMs + i, k40);
  CHECK(p.active());
  // Radio::open(): 40 MS/s is tried again ...
  p.adapter_opened();
  CHECK(!p.active() && !p.disabled() && p.rate_for(1) == 1);
  // ... and so it is after a changed Radio::set_watch_rate()
  FP r;
  r.watch_started(0);
  for (int i = 0; i < FP::kFaults; i++) r.stream_restarted(FP::kGraceMs + i, k40);
  CHECK(r.active());
  r.watch_rate_set();
  CHECK(!r.active() && !r.disabled() && r.rate_for(1) == 1);
  // ... and can fall back again
  p.watch_started(100000);
  bool fell = false;
  for (int i = 0; i < FP::kFaults; i++) fell = p.stream_restarted(100000 + FP::kGraceMs + i, k40);
  CHECK(fell && p.active());
}

static void fallback_disabled_by_a_wedge_at_20() {
  FP p;
  p.watch_started(0);
  // a wedge at 40 MS/s, or outside a watch, says nothing about 20 MS/s
  p.receiver_stopped(kWedged, true, k40);
  CHECK(!p.disabled() && !p.active());
  for (int i = 0; i < FP::kFaults; i++) p.stream_restarted(FP::kGraceMs + i, k40);
  CHECK(p.active());
  p.receiver_stopped(kWedged, false, k20);
  CHECK(!p.disabled());
  // nor does a stop of another kind (the adapter lost, a retune that kept failing)
  p.receiver_stopped(FP::Stopped::Other, true, k20);
  CHECK(!p.disabled() && p.active());
  // fallen back, watching, wedged: 20 MS/s is the worse of the two here
  p.receiver_stopped(kWedged, true, k20);
  CHECK(p.disabled() && p.active());
  // the reopen clears the fallback and keeps the lesson: no evidence of either kind counts from now on
  p.adapter_opened();
  CHECK(p.disabled() && !p.active() && p.rate_for(1) == 1);
  p.watch_started(100000);
  const int64_t g = 100000 + FP::kGraceMs;
  for (int64_t t = g; t < g + 2000; t += 50) CHECK(!p.stream_restarted(t, k40));
  CHECK(!poll(p, g + 2000, g + 3000, k40, 0));
  CHECK(!poll(p, g + 3050, g + 6000, k40, 1000));
  CHECK(!p.active());
}

static void fallback_when_40_never_streams() {
  FP p;
  p.watch_started(0);
  // the receiver gives up at 20 MS/s, or outside a watch, or for another reason: that says nothing about 40 MS/s
  p.receiver_stopped(kFailing, true, k20);
  p.receiver_stopped(kFailing, false, k40);
  p.receiver_stopped(FP::Stopped::Other, true, k40);
  CHECK(!p.active());
  // in a 40 MS/s watch it falls back at once, inside the grace
  p.receiver_stopped(kFailing, true, k40);
  CHECK(p.active() && p.rate_for(1) == 2);
  // the reopen that follows keeps it, and so does the next
  p.adapter_opened();
  CHECK(p.active() && p.rate_for(1) == 2);
  p.watch_started(5000);
  p.adapter_opened();
  CHECK(p.active() && p.rate_for(1) == 2);
  // a wedge at 20 MS/s then does not end the falling back: 20 MS/s is all this host has
  p.watch_started(9000);
  p.receiver_stopped(kWedged, true, k20);
  CHECK(!p.disabled() && p.active());
  // the watch rate set anew tries 40 MS/s again, and the next reopen does not bring the fallback back
  p.watch_rate_set();
  CHECK(!p.active() && p.rate_for(1) == 1);
  p.adapter_opened();
  CHECK(!p.active() && p.rate_for(1) == 1);
  // ... and it can fall back the same way again
  p.watch_started(20000);
  p.receiver_stopped(kFailing, true, k40);
  CHECK(p.active());
}

static void fallback_not_held_after_giving_up() {
  FP p;
  p.watch_started(0);
  for (int i = 0; i < FP::kFaults; i++) p.stream_restarted(FP::kGraceMs + i, k40);
  p.receiver_stopped(kWedged, true, k20);  // fallen back by restarts, then wedged at 20 MS/s: no more falling back
  CHECK(p.disabled());
  p.adapter_opened();
  p.watch_started(100000);
  p.receiver_stopped(kFailing, true, k40);
  CHECK(!p.active() && p.rate_for(1) == 1);
  // a fallback already running is not made to hold over reopens either
  FP q;
  q.watch_started(0);
  for (int i = 0; i < FP::kFaults; i++) q.stream_restarted(FP::kGraceMs + i, k40);
  q.receiver_stopped(kFailing, true, k40);
  CHECK(q.active());
  q.adapter_opened();
  CHECK(!q.active());
}

// A watch that may not fall back (HDZero's): restarts, lost blocks and a receiver that gives up, past the grace, take
// it to 20 MS/s no more than they do a later watch; its lost blocks while busy count for late_busy as any watch's.
static void no_fallback_for_a_watch_that_may_not() {
  FP p;
  p.watch_started(0, /*may_fall_back=*/false);
  const int64_t g = FP::kGraceMs;
  for (int64_t t = g; t < g + 2000; t += 100) CHECK(!p.stream_restarted(t, k40));
  CHECK(!poll(p, 0, g + 2000, k40, 0));
  CHECK(!poll(p, g + 2050, g + 4000, k40, 500));
  p.receiver_stopped(kFailing, true, k40);
  p.receiver_stopped(kWedged, true, k40);
  CHECK(!p.active() && !p.disabled() && p.rate_for(1) == 1);
  CHECK(p.late_busy(g + 4000) == 500);
  p.adapter_opened();
  CHECK(!p.active() && p.rate_for(1) == 1);
  // the next watch, one that may, falls back as ever: on the receiver giving up, and on evidence after its grace
  p.watch_started(100000);
  p.receiver_stopped(kFailing, true, k40);
  CHECK(p.active());
  p.watch_rate_set();
  p.watch_started(200000);
  CHECK(!poll(p, 200000, 200000 + g + 500, k40, 500));
  CHECK(poll(p, 200000 + g + 550, 200000 + g + 1500, k40, 500 + LostBlocksRule::kHeavy));
  CHECK(p.active());
}

static void late_busy_counts_the_current_watch() {
  FP p;
  CHECK(p.late_busy(0) == 0);  // no watch
  // what the count stood at before the watch (a scan, a stream test, an earlier watch) is not this watch's
  p.watch_started(1000);
  CHECK(!poll(p, 1000, 2000, k20, 50));
  CHECK(p.late_busy(2000) == 0);
  // at any rate, and inside the grace: three more
  CHECK(!poll(p, 2050, 3000, k20, 53));
  CHECK(p.late_busy(3000) == 3);
  // they stay for the window, then go
  CHECK(!poll(p, 3050, 2000 + FP::kWindowMs, k20, 53));
  CHECK(p.late_busy(2000 + FP::kWindowMs) == 3);
  CHECK(!poll(p, 2050 + FP::kWindowMs, 3000 + FP::kWindowMs, k20, 53));
  CHECK(p.late_busy(3000 + FP::kWindowMs) == 0);
  // another mode: nothing
  CHECK(!poll(p, 3050 + FP::kWindowMs, 20000, k20, 53));
  CHECK(!poll(p, 20050, 21000, k20, 60));
  CHECK(p.late_busy(21000) == 7);
  p.watch_ended();
  CHECK(p.late_busy(21000) == 0);
  // the next watch starts from the count as it then stands
  p.watch_started(30000);
  CHECK(!poll(p, 30000, 31000, k40, 90));
  CHECK(p.late_busy(31000) == 0);
  CHECK(!poll(p, 31050, 32000, k40, 91));
  CHECK(p.late_busy(32000) == 1);
}

// One poll at t: the receiver's count stands at `total`, the processing busy.
static void count_at(FP &p, int64_t t, uint64_t total) {
  CHECK(p.poll_due(t));
  CHECK(!p.blocks_lost(t, k40, total, kBusy, /*picture=*/true));
}

static void late_busy_leaves_out_a_streams_first_moments() {
  FP p;
  p.watch_started(0);
  // the stream's first block comes 100 ms into the watch; 11 ms later it loses four (a Pixel 8 Pro, every start)
  count_at(p, 100, 20);
  CHECK(p.late_busy(100) == 0);
  count_at(p, 300, 24);
  CHECK(p.late_busy(300) == 0);
  // settled: counted from here
  count_at(p, 500, 24);
  CHECK(p.late_busy(500) == 0);
  count_at(p, 700, 25);
  CHECK(p.late_busy(700) == 1);
  count_at(p, 900, 27);
  CHECK(p.late_busy(900) == 3);
  // long after, the start no longer matters: only the window does
  for (int64_t t = 1100; t <= 20000; t += FP::kPollMs) count_at(p, t, 27);
  CHECK(p.late_busy(20000) == 0);
  count_at(p, 20200, 30);
  CHECK(p.late_busy(20200) == 3);
  // and the same at the start of the next watch
  p.watch_ended();
  p.watch_started(30000);
  count_at(p, 30050, 30);
  count_at(p, 30250, 34);
  CHECK(p.late_busy(30250) == 0);
  count_at(p, 30450, 34);
  count_at(p, 30650, 35);
  CHECK(p.late_busy(30650) == 1);
}

static void late_busy_goes_when_the_stream_stops() {
  FP p;
  p.watch_started(0);
  CHECK(!poll(p, 0, 1000, k40, 0));
  CHECK(!poll(p, 1050, 2000, k40, 4));
  CHECK(p.late_busy(2000) == 4);
  // no more blocks, so no more polls: the last count ages out by the clock alone
  CHECK(p.late_busy(1000 + FP::kWindowMs) == 4);
  CHECK(p.late_busy(2100 + FP::kWindowMs) == 0);
  CHECK(p.late_busy(60000) == 0);
}

static void late_busy_starts_over_at_a_fallback() {
  FP p;
  p.watch_started(0);
  CHECK(!poll(p, 0, FP::kGraceMs + 500, k40, 0));
  CHECK(poll(p, FP::kGraceMs + 550, FP::kGraceMs + 1500, k40, LostBlocksRule::kHeavy));
  CHECK(p.active());
  // the 20 MS/s stream is measured from its own first block
  const int64_t t = FP::kGraceMs + 2000;
  CHECK(p.late_busy(t) == 0);
  CHECK(!poll(p, t, t + 1000, k20, LostBlocksRule::kHeavy + 5));
  CHECK(p.late_busy(t + 1000) == 0);
  CHECK(!poll(p, t + 1050, t + 2000, k20, LostBlocksRule::kHeavy + 7));
  CHECK(p.late_busy(t + 2000) == 2);
}

static void late_busy_leaves_out_what_the_link_lost_by_itself() {
  FP p;
  p.watch_started(0);
  CHECK(!poll(p, 0, 1000, k20, 0));
  // the adapter's link stalls with the processing half idle: 38 lost at one go, none of them the host's doing
  CHECK(!poll(p, 1050, 2000, k20, 38, kIdle));
  CHECK(p.late_busy(2000) == 0);
  // the processing busy from here on: what was lost before still does not count, what is lost now does
  CHECK(!poll(p, 2050, 3000, k20, 38));
  CHECK(p.late_busy(3000) == 0);
  CHECK(!poll(p, 3050, 4000, k20, 41));
  CHECK(p.late_busy(4000) == 3);
  // exactly at the line is not busy
  CHECK(!poll(p, 4050, 5000, k20, 45, FP::kBusyLoad));
  CHECK(p.late_busy(5000) == 3);
  // the fallback from 40 MS/s goes by every block lost, busy or not
  FP q;
  q.watch_started(0);
  CHECK(!poll(q, 0, FP::kGraceMs + 500, k40, 0, kIdle));
  CHECK(poll(q, FP::kGraceMs + 550, FP::kGraceMs + 1500, k40, LostBlocksRule::kHeavy, kIdle));
}

// ---------------------------------------------------------------------------------------- FrameGate

static void gate_hides_the_frames_after_a_gap() {
  int shown = 0;
  FrameGate g([&](const Frame &) { shown++; });
  const FrameSink in = g.sink();
  const Frame f{nullptr, 0, 0, 0, 0};
  in(f);
  in(f);
  CHECK(shown == 2 && g.hidden() == 0);
  g.gap(1000);
  for (int i = 0; i < FrameGate::kFrames; i++) in(f);
  CHECK(shown == 2 && g.hidden() == FrameGate::kFrames);
  in(f);
  CHECK(shown == 3);
}

static void gate_hides_at_most_so_often() {
  int shown = 0;
  FrameGate g([&](const Frame &) { shown++; });
  const Frame f{nullptr, 0, 0, 0, 0};
  g.gap(1000);
  g.frame(f);
  // more gaps close behind: the frames already marked go, no new ones are
  g.gap(1100);
  g.gap(1000 + FrameGate::kEveryMs - 1);
  g.frame(f);
  g.frame(f);
  CHECK(shown == 1 && g.hidden() == FrameGate::kFrames);
  g.gap(1000 + FrameGate::kEveryMs);
  g.frame(f);
  CHECK(shown == 1 && g.hidden() == FrameGate::kFrames + 1);
}

static void gate_switched_off_and_reset() {
  int shown = 0;
  FrameGate g([&](const Frame &) { shown++; });
  const Frame f{nullptr, 0, 0, 0, 0};
  g.set_enabled(false);
  g.gap(1000);
  g.frame(f);
  CHECK(shown == 1 && g.hidden() == 0);
  g.set_enabled(true);
  g.gap(2000);
  g.frame(f);
  CHECK(shown == 1 && g.hidden() == 1);
  // a radio opened anew: the frame still marked is shown, the count starts over
  g.reset();
  g.frame(f);
  CHECK(shown == 2 && g.hidden() == 0);
}

// A picture that comes in strips (low latency) is hidden from the gap on: the strips before the gap were shown, the
// rest of that picture's and all of the next one's go nowhere, and the pictures count as hidden when they finish.
static void gate_hides_the_strips_of_hidden_frames() {
  int strips = 0, finished = 0;
  FrameGate g([&](const Frame &f) { (f.finished() ? finished : strips)++; });
  const FrameSink in = g.sink();
  const Frame top{nullptr, 720, 480, 0, 64}, bottom{nullptr, 720, 480, 448, 480};
  in(top);
  g.gap(1000);  // in the middle of a picture
  in(top);
  in(bottom);
  CHECK(g.hidden() == 1);
  in(top);
  in(top);
  in(bottom);
  CHECK(strips == 1 && finished == 0 && g.hidden() == FrameGate::kFrames);
  in(top);
  in(bottom);
  CHECK(strips == 2 && finished == 1);
}

// The keeper (the DVR) is offered the pictures shown, and only those: a hidden one is not the clip's either. With no
// keeper given the decoders are given none.
static void gate_offers_the_keeper_only_pictures_shown() {
  int kept = 0;
  FrameGate none([](const Frame &) {});
  CHECK(!none.keeper());
  FrameGate g([](const Frame &) {}, [&](const Frame &, PictureBuffer &) { kept++; });
  const FrameSink in = g.sink();
  const PictureKeeper keep = g.keeper();
  const Frame f{nullptr, 720, 480, 0, 480};
  PictureBuffer b;
  in(f);
  keep(f, b);
  CHECK(kept == 1);
  g.gap(1000);
  for (int i = 0; i < FrameGate::kFrames; i++) {
    in(f);
    keep(f, b);
  }
  CHECK(kept == 1 && g.hidden() == FrameGate::kFrames);
  in(f);
  keep(f, b);
  CHECK(kept == 2);
}

// --------------------------------------------------------------------------------------------- HdzGain
// HDZero's gain follows the level: still inside kLow..kHigh; outside, towards kTarget in whole dB, at most kUp up and
// kDown down; within the receiver's range, and no higher than kTop. (Which stretches it is given is GainControl's:
// gain_of_an_hdzero_watch.)
static void hdz_gain_follows_the_level() {
  HdzGain g(49);
  CHECK(g.gain() == HdzGain::kStart);
  CHECK(g.update(150) == 12 && g.update(90) == 12 && g.update(250) == 12);
  CHECK(g.update(10) == 18);    // 23.5 dB too weak: kUp at most
  CHECK(g.update(10) == 24);
  CHECK(g.update(1250) == 6);   // overloaded: kDown at most
  CHECK(g.update(270) == 1);    // just over kHigh: towards kTarget, 5.1 dB rounded
  for (int i = 0; i < 20; i++) g.update(3);
  CHECK(g.gain() == HdzGain::kTop);  // an empty channel: kTop, not the receiver's 49
  CHECK(g.update(1250) == 18);       // a strong signal back: one change down, not three
  HdzGain top(30);
  for (int i = 0; i < 20; i++) top.update(5);
  CHECK(top.gain() == 30);     // no more than the receiver has
  for (int i = 0; i < 20; i++) top.update(2000);
  CHECK(top.gain() == 0);
  CHECK(HdzGain(8).gain() == 8);  // a receiver with less than kStart starts at its top
}

// --------------------------------------------------------------------------------------------- GainControl
using GC = GainControl;

// A bank of the HDZero watch as the radio gives it to the gain: a quarter of HdzGain::kStretchS of samples at the
// level rms on antenna A, stamped by the chip with the gain db as wifi-sdr does (its 0.95 dB steps; < 0: none), of
// stream gen. True: the app's pick has changed.
static bool hdz_bank(GC &g, double rms, double db, uint32_t gen = 1) {
  const size_t quarter = static_cast<size_t>(std::ceil(HdzGain::kStretchS * 40e6 / 4));
  const double stamp = db < 0 ? -1 : std::lround(db / 0.95) * 0.95;
  return g.hdz_bank({40e6, 0, stamp, gen}, {rms * rms * static_cast<double>(quarter) / HdzLevel::kStride, 0, quarter});
}
// A bank for each of dbs; a whole stretch of them at db.
static bool hdz_banks(GC &g, double rms, std::initializer_list<double> dbs, uint32_t gen = 1) {
  bool changed = false;
  for (const double db : dbs) changed = hdz_bank(g, rms, db, gen) || changed;
  return changed;
}
static bool hdz_stretch(GC &g, double rms, double db, uint32_t gen = 1) {
  return hdz_banks(g, rms, {db, db, db, db}, gen);
}

// An HDZero watch: the app's pick is HdzGain's, which follows the level of a stretch summed of the banks the chip
// took at the pick alone (their stamps), as an analog reading is: not those taken before a change, nor while a write
// is held up or under way, nor any of a stream never stamped, nor the hand's gain after a switch back to Auto. By
// hand, or with the chip's own gain control, the level moves nothing and the stretch starts again; the next analog
// watch has its own pick again, with what it knew of its carrier.
static void gain_of_an_hdzero_watch() {
  GC g;
  g.watch_started(5769e6);
  CHECK(g.for_tune(true).db == AnalogGain::kTop);
  g.hdz_watch_started(49);
  CHECK(g.for_tune(true).db == HdzGain::kStart && g.asked_db() == HdzGain::kStart && !g.for_tune(true).chip);
  CHECK(!hdz_stretch(g, 150, 12));                              // in range: no change
  CHECK(!hdz_banks(g, 10, {12, 12, 12}));                       // too weak, but not a stretch yet
  CHECK(hdz_bank(g, 10, 12) && g.for_tune(true).db == 18);      // the stretch's last bank: up (HdzGain::kUp at most)
  CHECK(!hdz_banks(g, 10, {12, 12, -1}));                       // banks queued before the write, none during it
  CHECK(!hdz_banks(g, 10, {18, 18, 18}));                       // the new gain's: a stretch from the first of them
  CHECK(hdz_bank(g, 10, 18) && g.for_tune(true).db == 24);
  for (int k = 0; k < 3; k++) CHECK(!hdz_stretch(g, 10, 18));   // a write held up three stretches: none of it read
  CHECK(!hdz_banks(g, 10, {-1, -1, 24, 24, 24}) && g.picked_db() == 24);  // none while under way: the gain before
  CHECK(hdz_bank(g, 10, 24) && g.for_tune(true).db == 30);
  CHECK(!hdz_stretch(g, 10, -1, 2) && !hdz_stretch(g, 10, -1, 2) && g.picked_db() == 30);  // a stream not stamped
  CHECK(g.for_tune(false).db == GC::kScan);                     // a scan step: not the watch's pick
  CHECK(!hdz_banks(g, 10, {30, 30}, 3));                        // half a stretch, then the gain by hand:
  g.set_by_hand(40);
  CHECK(!hdz_stretch(g, 10, 40, 3) && g.for_tune(true).db == 40);  // held, and the pick stays where it was
  g.set_by_hand(-1);
  CHECK(g.for_tune(true).db == 30);
  CHECK(!hdz_banks(g, 10, {40, 40, 30, 30}, 3));                // the hand's gain not read, nor the half from before
  CHECK(hdz_banks(g, 10, {30, 30}, 3) && g.for_tune(true).db == 36);
  g.set_enabled(false);                                         // the chip's own gain control (KP_APP_GAIN=0)
  CHECK(!hdz_stretch(g, 10, -1, 4) && g.for_tune(true).chip && g.picked_db() == 36);
  g.set_enabled(true);
  CHECK(!hdz_stretch(g, 10, 36, 5) && g.picked_db() == HdzGain::kTop);  // the app's again: at kTop, it stays there
  CHECK(hdz_stretch(g, 1250, 36, 5) && g.for_tune(true).db == 18);       // and moves on from there
  g.hdz_watch_started(49);                                      // each HDZero watch starts at kStart
  CHECK(g.for_tune(true).db == HdzGain::kStart && hdz_stretch(g, 10, 12, 6) && g.picked_db() == 18);
  g.watch_started(5769e6);                                      // analog again
  CHECK(g.for_tune(true).db == AnalogGain::kTop && !hdz_stretch(g, 10, 30, 7) && g.picked_db() == AnalogGain::kTop);
}

// The level as HdzLevel sums it, bank by bank: each antenna's rms over a stretch of kStretchS of samples, the stronger
// one's for the gain; nothing before the stretch is whole, and the next begins after it. A bank's sums as look() makes
// them of the samples (every kStride-th, in 12-bit units) read back as their rms.
static void hdz_level_sums_a_stretch() {
  HdzLevel lv;
  const size_t bank = 8192, banks = static_cast<size_t>(std::ceil(HdzGain::kStretchS * 40e6 / bank));
  const double looked = static_cast<double>(bank) / HdzLevel::kStride;
  for (size_t k = 0; k + 1 < banks; k++) {
    lv.add({100.0 * 100 * looked, 200.0 * 200 * looked, bank});
    CHECK(!lv.stretch(40e6));
  }
  lv.add({100.0 * 100 * looked, 200.0 * 200 * looked, bank});
  const std::optional<HdzLevel::Read> r = lv.stretch(40e6);
  CHECK(r && std::fabs(r->a - 100) < 1e-9 && std::fabs(r->b - 200) < 1e-9 && r->rms() == r->b);
  lv.add({1, 0, bank});
  CHECK(!lv.stretch(40e6));
  // A: I 60, Q 80 (rms 100) on the samples looked at, 0 between them; B: I and Q -1600 (rms 1600 x sqrt 2)
  std::vector<int16_t> a(2 * bank, 0), b(2 * bank, -1600 * 16);
  for (size_t i = 0; i < bank; i += HdzLevel::kStride) a[2 * i] = 60 * 16, a[2 * i + 1] = 80 * 16;
  const HdzLevel::Looked alone = HdzLevel::look(a.data(), nullptr, bank);
  CHECK(alone.samples == bank && alone.power_a > 0 && alone.power_b == 0);
  HdzLevel by_look;
  for (size_t k = 0; k < banks; k++) by_look.add(HdzLevel::look(a.data(), b.data(), bank));
  const std::optional<HdzLevel::Read> rl = by_look.stretch(40e6);
  CHECK(rl && std::fabs(rl->a - 100) < 1e-9 && std::fabs(rl->b - 1600 * std::sqrt(2.0)) < 1e-6);
}

// ----------------------------------------------------------------------------------------- Recording

// A folder of its own for a test's files, removed with everything in it at the end.
struct TempDir {
  std::filesystem::path p;
  TempDir() : p(std::filesystem::temp_directory_path() / ("kp_radio_tests_" + std::to_string(std::random_device{}()))) {
    std::filesystem::create_directories(p);
  }
  ~TempDir() {
    std::error_code e;
    std::filesystem::remove_all(p, e);
  }
  std::string operator/(const char *name) const { return (p / name).string(); }
};

// -1: no such file
static long long file_size(const std::string &path) {
  std::error_code e;
  const auto n = std::filesystem::file_size(path, e);
  return e ? -1 : static_cast<long long>(n);
}

static std::string file_text(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

static constexpr size_t kRecBank = 4096;  // samples in a bank, as the 8822B's stream gives them

// A bank's words as the stream gives them: path A's I and Q at instant i (i % 1000, -(i % 1000)), path B's (-3, 5),
// and in some words a bit above the four samples' set (the recording clears it).
struct RecWords {
  std::vector<uint64_t> w;
  RecWords() : w(kRecBank) {
    for (size_t i = 0; i < kRecBank; i++) {
      const int k = static_cast<int>(i % 1000);
      const int16_t a[2] = {static_cast<int16_t>(k * 16), static_cast<int16_t>(-k * 16)}, b[2] = {-48, 80};
      w[i] = la_word(a, b) | (i % 7 == 0 ? uint64_t(1) << 53 : 0);
    }
  }
  const uint8_t *data() const { return reinterpret_cast<const uint8_t *>(w.data()); }
};

// Path `path` (0: A, 1: B) of PREFIX.pk48 as the tools read it (iq_file.h, by its .json): every pair.
static std::vector<int16_t> rec_path(const std::string &pre, int path) {
  IqFile f;
  if (!f.open(pre + (path ? "_b.pk48" : ".pk48"))) return {};
  std::vector<int16_t> v(2 * f.pairs());
  v.resize(2 * f.read(v.data(), f.pairs()));
  return v;
}

// What the .json says of the .pk48 beside it: its length and its CRC-32, here of `pk`, the bytes themselves.
static std::string rec_account(const std::string &pk) {
  return "\"pk48_bytes\":" + std::to_string(pk.size()) + ",\"pk48_crc32\":" +
         std::to_string(crc32(0, pk.data(), pk.size())) + ",";
}

// The recording `pre` written out (its writer done: the app's wait, by progress()). False: not within 10 s.
static bool rec_ended(Recording &r, const std::string &pre) {
  for (int i = 0; i < 2000; i++) {
    const Recording::Progress g = r.progress();
    if (g.busy.empty() && g.last == pre) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

// The seconds asked for, at the first bank's rate, in whole banks and the last one cut to fit; then the .json, with
// the first bank's stream and the gain as of the last bank. Both paths in the .pk48 as they came (the bits above
// their samples cleared), the last bank filled out with zeros; and the banks' numbers.
static void recording_packs_both_paths_then_its_json() {
  uint32_t seq = 100;  // the banks' numbers
  TempDir d;
  const std::string pre = d / "watch";
  RecWords w;
  Recording r;
  const Recording::Stream s{40e6, 5770e6, -1e6, 15};
  Recording::Progress g = r.progress();
  CHECK(g.waiting.empty() && g.busy.empty() && g.last.empty() && g.last_end == Recording::End::None);
  r.bank(s, seq++, w.data(), kRecBank);  // nothing asked for: nothing written
  CHECK(file_size(pre + ".pk48") < 0);
  r.request(1.0 / 1024, pre);  // 39062.5 samples at 40 MS/s: 9 banks and 2198 samples of a 10th
  g = r.progress();
  CHECK(g.waiting == pre && g.busy.empty() && g.done_s == 0 && g.total_s == 0);
  for (int i = 0; i < 9; i++) r.bank(s, seq++, w.data(), kRecBank);
  CHECK(file_size(pre + ".pk48") >= 0 && file_size(pre + ".json") < 0);
  g = r.progress();  // under way: how far, in the seconds of its first bank's rate
  CHECK(g.waiting.empty() && g.busy == pre && g.last.empty() && g.last_end == Recording::End::None);
  CHECK(std::fabs(g.done_s - 9.0 * kRecBank / 40e6) < 1e-12 && std::fabs(g.total_s - 39062 / 40e6) < 1e-12);
  CHECK(!g.writing_out);
  Recording::Stream last = s;
  last.centre_hz = 5775e6, last.gain_db = 9;
  seq += 2;  // (two banks lost before this one)
  r.bank(last, seq++, w.data(), kRecBank);
  g = r.progress();  // all of it taken: being written out, or written
  CHECK(g.busy.empty() ? g.last == pre : g.busy == pre && g.writing_out && g.done_s == g.total_s);
  CHECK(rec_ended(r, pre));
  g = r.progress();  // ended whole: its .json is written by now
  CHECK(g.waiting.empty() && g.busy.empty() && g.done_s == 0 && !g.writing_out && g.last_end == Recording::End::Whole);
  CHECK(file_text(pre + ".json") ==
        "{\"format\":\"pk48\",\"sample_rate\":40000000,\"centre_hz\":5770000000,\"shift_hz\":-1000000,"
        "\"samples\":39062,\"source\":\"fpvDROID watch\",\"gain_db\":9,\"pk48\":\"watch.pk48\"," +
            rec_account(file_text(pre + ".pk48")) + "\"path\":\"ab\",\"dma\":4,\"seq\":\"watch.seq\",\"bank_samples\":4096,\"left_out\":0}\n");
  // the number of each bank written: the two lost before the last one show as a step
  const std::string rs = file_text(pre + ".seq");
  uint32_t numbers[10] = {};
  CHECK(rs.size() == sizeof numbers);
  std::memcpy(numbers, rs.data(), std::min(rs.size(), sizeof numbers));
  CHECK(numbers[0] == 101 && numbers[8] == 109 && numbers[9] == 112);
  // wifi-sdr's own reading of it: its file header, then ten banks, the last filled out with zeros
  const std::string pk = file_text(pre + ".pk48");
  const auto *p = reinterpret_cast<const uint8_t *>(pk.data());
  uint16_t layout = 9;
  CHECK(wsdr::pk48::read_file_header(p, pk.size(), &layout) == kRecBank && layout == 0);
  std::vector<uint64_t> words(kRecBank);
  size_t at = wsdr::pk48::kFileHeader, banks = 0;
  while (at < pk.size()) {
    const size_t used =
        wsdr::pk48::decode(p + at, pk.size() - at, kRecBank, reinterpret_cast<uint8_t *>(words.data()), 0);
    if (!used) break;
    at += used, banks++;
  }
  CHECK(at == pk.size() && banks == 10);
  const size_t in_last = 39062 % kRecBank;
  CHECK(words[in_last - 1] == (w.w[in_last - 1] & ((uint64_t(1) << 48) - 1)) && words[in_last] == 0);
  // the tools' reading: every sample of both paths, to where the .json says it ends
  const std::vector<int16_t> a = rec_path(pre, 0), b = rec_path(pre, 1);
  CHECK(a.size() == 2 * 39062 && b.size() == 2 * 39062);
  bool same = a.size() == 2 * 39062 && b.size() == 2 * 39062;
  for (size_t i = 0; same && i < 39062; i++) {
    const int k = static_cast<int>(i % kRecBank % 1000);
    same = a[2 * i] == k * 16 && a[2 * i + 1] == -k * 16 && b[2 * i] == -48 && b[2 * i + 1] == 80;
  }
  CHECK(same);
  // done: the banks after it are not written
  const long long size = file_size(pre + ".pk48");
  r.bank(s, seq++, w.data(), kRecBank);
  CHECK(file_size(pre + ".pk48") == size && r.progress().busy.empty());
}

// PREFIX.seq that cannot be written: none, and no "seq" in the .json; the rate the first bank's (20 MS/s).
static void recording_without_its_seq() {
  uint32_t seq = 100;  // the banks' numbers
  TempDir d;
  const std::string pre = d / "solo";
  std::filesystem::create_directory(pre + ".seq");  // a folder in the file's place
  RecWords w;
  Recording r;
  const Recording::Stream s{20e6, 5800e6, 0, 15};
  r.request(1.0 / 2048, pre);  // 9765.625 samples at 20 MS/s: 2 banks and 1573 samples of a 3rd
  for (int i = 0; i < 4; i++) r.bank(s, seq++, w.data(), kRecBank);
  CHECK(rec_ended(r, pre));
  CHECK(file_text(pre + ".json") == "{\"format\":\"pk48\",\"sample_rate\":20000000,\"centre_hz\":5800000000,"
                                    "\"shift_hz\":0,\"samples\":9765,\"source\":\"fpvDROID watch\",\"gain_db\":15,"
                                    "\"pk48\":\"solo.pk48\"," + rec_account(file_text(pre + ".pk48")) +
                                    "\"path\":\"ab\",\"dma\":4,\"bank_samples\":4096,"
                                    "\"left_out\":0}\n");
  CHECK(rec_path(pre, 0).size() == 2 * 9765);
}

// CRC-32 as a .zip has it, in one go and in pieces of any length.
static void crc_is_a_zips() {
  CHECK(crc32(0, "", 0) == 0 && crc32(0, "123456789", 9) == 0xCBF43926u);
  std::vector<uint8_t> v(1000);
  for (size_t i = 0; i < v.size(); i++) v[i] = static_cast<uint8_t>(i * i >> 3);
  uint32_t slow = ~0u;
  for (const uint8_t b : v) {
    slow ^= b;
    for (int i = 0; i < 8; i++) slow = slow & 1 ? slow >> 1 ^ 0xEDB88320u : slow >> 1;
  }
  CHECK(crc32(0, v.data(), v.size()) == ~slow);
  for (size_t cut = 0; cut <= 20; cut++)
    CHECK(crc32(crc32(0, v.data(), cut), v.data() + cut, v.size() - cut) == ~slow);
}

// The .pk48 into a file the caller has begun and gives (the app's IQ capture: into its .zip): the same bytes, after
// what is there; no PREFIX.pk48, its .json and .seq beside the prefix as ever.
static void recording_goes_into_a_file_it_is_given() {
  uint32_t seq = 100;
  TempDir d;
  RecWords w;
  Recording r;
  const Recording::Stream s{40e6, 5770e6, -1e6, 15};
  const std::string head = "a zip's header";
  const auto begun = [&](const std::string &path) {
    Recording::File f(std::fopen(path.c_str(), "wb"));
    std::fputs(head.c_str(), f.get());
    return f;
  };
  const auto says = [](const std::string &json, const std::string &what) {
    return file_text(json).find(what) != std::string::npos;
  };
  r.request(1.0 / 1024, d / "own");
  for (int i = 0; i < 10; i++) r.bank(s, seq++, w.data(), kRecBank);
  CHECK(rec_ended(r, d / "own"));
  const std::string own = file_text(d / "own.pk48");
  r.request(1.0 / 1024, d / "given", begun(d / "a.zip"));
  for (int i = 0; i < 10; i++) r.bank(s, seq++, w.data(), kRecBank);
  CHECK(rec_ended(r, d / "given") && r.progress().last_end == Recording::End::Whole);
  CHECK(!own.empty() && file_text(d / "a.zip") == head + own);
  CHECK(file_size(d / "given.pk48") < 0 && file_size(d / "given.seq") == 40);
  CHECK(says(d / "given.json", "\"pk48\":\"given.pk48\"," + rec_account(own)));
  // one cut short after a bank: its own bytes alone
  r.request(1, d / "cut", begun(d / "b.zip"));
  r.bank(s, seq++, w.data(), kRecBank);
  r.close();
  CHECK(rec_ended(r, d / "cut"));
  const std::string cut = file_text(d / "b.zip").substr(head.size());
  CHECK(!cut.empty() && cut.size() < own.size() && says(d / "cut.json", rec_account(cut)));
  // a file that could not be opened: the request is dropped, and nothing written under its name
  r.request(1, d / "none", Recording::File());
  r.bank(s, seq++, w.data(), kRecBank);
  CHECK(r.progress().last == d / "none" && r.progress().last_end == Recording::End::Failed);
  CHECK(file_size(d / "none.pk48") < 0 && file_size(d / "none.json") < 0);
}

// A write that fails (here a disk that is full at once): the rest is left out, and the .json tells of what was written.
static void recording_onto_a_full_disk_says_what_it_wrote() {
  Recording::File full(std::fopen("/dev/full", "wb"));
  if (!full) return;  // (Linux's own)
  uint32_t seq = 100;
  TempDir d;
  RecWords w;
  Recording r;
  r.request(1.0 / 1024, d / "full", std::move(full));
  for (int i = 0; i < 10; i++) r.bank({40e6, 5770e6, -1e6, 15}, seq++, w.data(), kRecBank);
  CHECK(rec_ended(r, d / "full") && r.progress().last_end == Recording::End::Whole);
  const std::string json = file_text(d / "full.json");
  CHECK(json.find("\"samples\":0,") != std::string::npos && json.find(rec_account("")) != std::string::npos);
  CHECK(json.find("\"left_out\":10}") != std::string::npos);
}

// The packer and the writer that have fallen behind, their memory full: a bank with no room on the queue is left out
// of the recording (here a queue with no room at all), counted and said in the .json, and missing from the .seq; the
// recording still ends when its seconds of the stream have gone by.
static void recording_leaves_out_what_the_queue_has_no_room_for() {
  uint32_t seq = 100;
  TempDir d;
  const std::string pre = d / "full";
  RecWords w;
  Recording r(0);
  const Recording::Stream s{40e6, 5770e6, -1e6, 15};
  r.request(1.0 / 1024, pre);  // 10 banks
  for (int i = 0; i < 9; i++) r.bank(s, seq++, w.data(), kRecBank);
  Recording::Progress g = r.progress();
  CHECK(g.busy == pre && std::fabs(g.done_s - 9.0 * kRecBank / 40e6) < 1e-12);
  r.bank(s, seq++, w.data(), kRecBank);
  CHECK(rec_ended(r, pre));
  CHECK(r.progress().last_end == Recording::End::Whole);
  CHECK(file_size(pre + ".pk48") == static_cast<long long>(wsdr::pk48::kFileHeader) && file_size(pre + ".seq") == 0);
  CHECK(file_text(pre + ".json") ==
        "{\"format\":\"pk48\",\"sample_rate\":40000000,\"centre_hz\":5770000000,\"shift_hz\":-1000000,"
        "\"samples\":0,\"source\":\"fpvDROID watch\",\"gain_db\":15,\"pk48\":\"full.pk48\"," +
            rec_account(file_text(pre + ".pk48")) + "\"path\":\"ab\",\"dma\":4,\"seq\":\"full.seq\",\"bank_samples\":4096,\"left_out\":10}\n");
  // the next one starts afresh: its own bank left out, cut short
  r.request(1.0 / 1024, d / "next");
  r.bank(s, seq++, w.data(), kRecBank);
  r.close();
  CHECK(rec_ended(r, d / "next"));
  CHECK(file_text(d / "next.json").find(",\"left_out\":1,\"cut_short\":true}") != std::string::npos);
}

// A request waits for the recording under way (until its file is written), the last one asked counts and seconds 0
// takes one back; one whose file cannot be written is dropped. close() cuts a recording short (what was taken stays,
// written out after it returns, and its .json says so) and leaves the request waiting for the next watch.
static void recording_requests_wait_and_close_cuts_short() {
  uint32_t seq = 100;  // the banks' numbers
  TempDir d;
  RecWords w;
  Recording r;
  const Recording::Stream s{40e6, 5770e6, -1e6, 15};
  r.request(1, d / "missing/folder/rec");
  r.bank(s, seq++, w.data(), kRecBank);
  CHECK(file_size(d / "missing") < 0);
  Recording::Progress g = r.progress();  // said to have failed, nothing under way or waiting
  CHECK(g.waiting.empty() && g.busy.empty() && g.last == d / "missing/folder/rec" &&
        g.last_end == Recording::End::Failed);
  r.request(1.0 / 1024, d / "first");
  r.bank(s, seq++, w.data(), kRecBank);  // the dropped request did not stay: this one is taken up
  r.request(1.0 / 1024, d / "second");
  g = r.progress();  // under way, and another waiting for it to end; the last still the failed one
  CHECK(g.waiting == d / "second" && g.busy == d / "first" && g.last_end == Recording::End::Failed);
  r.request(1.0 / 1024, d / "third");
  for (int i = 0; i < 9; i++) r.bank(s, seq++, w.data(), kRecBank);  // the first ends with the 10th bank
  CHECK(rec_ended(r, d / "first"));
  CHECK(file_size(d / "first.json") > 0 && file_size(d / "third.pk48") < 0);
  g = r.progress();
  CHECK(g.waiting == d / "third" && g.busy.empty() && g.last == d / "first" && g.last_end == Recording::End::Whole);
  r.bank(s, seq++, w.data(), kRecBank);
  r.bank(s, seq++, w.data(), kRecBank);
  r.request(1.0 / 1024, d / "fourth");  // waits
  r.close();
  g = r.progress();  // cut short two banks in: being written out, not still being taken (or written already)
  CHECK(g.busy.empty() ? g.last == d / "third" : g.busy == d / "third" && g.writing_out && g.done_s < g.total_s);
  CHECK(rec_ended(r, d / "third"));
  CHECK(file_size(d / "second.pk48") < 0);
  CHECK(file_text(d / "third.json") ==  // its gain the last bank's; cut_short
        "{\"format\":\"pk48\",\"sample_rate\":40000000,\"centre_hz\":5770000000,\"shift_hz\":-1000000,"
        "\"samples\":8192,\"source\":\"fpvDROID watch\",\"gain_db\":15,\"pk48\":\"third.pk48\"," +
            rec_account(file_text(d / "third.pk48")) + "\"path\":\"ab\",\"dma\":4,\"seq\":\"third.seq\",\"bank_samples\":4096,\"left_out\":0,\"cut_short\":true}\n");
  CHECK(rec_path(d / "third", 1).size() == 2 * 8192 && file_size(d / "third.seq") == 8);
  g = r.progress();  // cut short; the fourth still waiting
  CHECK(g.waiting == d / "fourth" && g.busy.empty() && g.last == d / "third" && g.last_end == Recording::End::Cut);
  r.close();  // nothing under way: nothing changes
  CHECK(r.progress().last == d / "third" && r.progress().last_end == Recording::End::Cut);
  r.bank(s, seq++, w.data(), kRecBank);  // the next watch takes the request up
  CHECK(file_size(d / "fourth.pk48") >= 0);
  r.close();
  CHECK(rec_ended(r, d / "fourth"));
  r.request(1, d / "fifth");
  r.request(0, d / "fifth");
  CHECK(r.progress().waiting.empty());
  r.bank(s, seq++, w.data(), kRecBank);
  CHECK(file_size(d / "fifth.pk48") < 0);
  CHECK(r.progress().last == d / "fourth" && r.progress().last_end == Recording::End::Cut);
}

// A capture's banks (capture_pack.h) and their reading back (tools/iq_file.h): wifi-sdr's pk48 decoder (after its
// file header) and the tools' reader both give every sample of both antennas as they went in, the last bank filled
// out with zeros and the samples cut where the .json says; the reader also takes a capture of fpvDROID 1.0.1, which
// had no file header, and refuses one of an 8812CU's words.
static void a_capture_packs_losslessly_and_reads_back() {
  TempDir d;
  const size_t bank = 4096;
  const uint64_t n = 3 * bank + 1000;  // the last bank part filled
  std::vector<int16_t> a(2 * n), b(2 * n);
  std::mt19937 rng(5);
  for (size_t i = 0; i < 2 * n; i++) {
    a[i] = static_cast<int16_t>((static_cast<int>(i % 4096) - 2048) * 16);  // every 12-bit value, the extremes too
    b[i] = static_cast<int16_t>((static_cast<int>(rng() % 61) - 30) * 16);  // noise
  }
  {  // path A as a .cs16 too, which the reader takes as it is
    FILE *f = std::fopen((d / "cap.cs16").c_str(), "wb");
    std::fwrite(a.data(), 2, a.size(), f);
    std::fclose(f);
  }
  std::vector<uint8_t> pk(wsdr::pk48::kFileHeader);
  capture_header(pk.data(), bank);
  std::vector<uint64_t> words(bank);
  std::vector<uint8_t> out(wsdr::pk48::max_bytes(bank));
  for (uint64_t at = 0; at < n; at += bank) {
    const size_t k = static_cast<size_t>(std::min<uint64_t>(bank, n - at));
    for (size_t i = 0; i < k; i++) words[i] = la_word(&a[2 * (at + i)], &b[2 * (at + i)]);
    const size_t len = pack_bank(words.data(), k, bank, out.data());
    pk.insert(pk.end(), out.begin(), out.begin() + len);
  }
  // never more than a field's 12 bits of its 16 (and a bank's header and widths): here less (57720 bytes), B's
  // noise taking 6
  CHECK(pk.size() < 6 * n && pk.size() > n);
  // wifi-sdr's decoder: the file header (the banks' length, layout 0: the 8812BU's words), then four banks, the words
  // as wifi-sdr ships them
  constexpr size_t kHead = wsdr::pk48::kFileHeader;
  uint16_t layout = 9;
  CHECK(wsdr::pk48::read_file_header(pk.data(), pk.size(), &layout) == bank && layout == 0);
  std::vector<uint64_t> got(4 * bank);
  size_t at = kHead;
  for (size_t k = 0; k < 4; k++) {
    const size_t used = wsdr::pk48::decode(pk.data() + at, pk.size() - at, bank,
                                           reinterpret_cast<uint8_t *>(got.data() + k * bank), layout);
    CHECK(used > 0);
    at += used;
  }
  CHECK(at == pk.size());
  bool same = true, zeros = true;
  const auto field = [](uint64_t w, int k) { return static_cast<int16_t>(static_cast<uint16_t>((w >> (12 * k)) << 4)); };
  for (size_t i = 0; i < 4 * bank; i++) {
    if (i < n)
      same = same && field(got[i], 0) == a[2 * i] && field(got[i], 1) == a[2 * i + 1] &&
             field(got[i], 2) == b[2 * i] && field(got[i], 3) == b[2 * i + 1];
    else
      zeros = zeros && got[i] == 0;
  }
  CHECK(same && zeros);
  // NAME.pk48 with its .json, as the app's zip has them: path A by its name, path B as NAME_b.pk48; and as fpvDROID
  // 1.0.1 wrote them, with no file header (old.pk48); one of an 8812CU's words (layout 1) is refused
  const auto capture = [&](const std::string &name, const uint8_t *p, size_t len) {
    FILE *f = std::fopen((d / (name + ".pk48").c_str()).c_str(), "wb");
    std::fwrite(p, 1, len, f);
    std::fclose(f);
    std::ofstream(d / (name + ".json").c_str())
        << "{\"format\":\"pk48\",\"sample_rate\":40000000,\"samples\":" << n << ",\"bank_samples\":" << bank
        << ",\"path\":\"ab\",\"dma\":4}\n";
  };
  capture("cap", pk.data(), pk.size());
  capture("old", pk.data() + kHead, pk.size() - kHead);
  std::vector<uint8_t> cu = pk;
  cu[6] = 1;  // the file header's layout
  capture("cu", cu.data(), cu.size());
  const auto read_all = [](IqFile &f, uint64_t from, size_t most) {
    std::vector<int16_t> v(2 * most);
    f.seek(from);
    size_t got_n = 0, step;
    while (got_n < most && (step = f.read(v.data() + 2 * got_n, std::min<size_t>(777, most - got_n))) > 0) got_n += step;
    v.resize(2 * got_n);
    return v;
  };
  IqFile fa, fb, fc, fo, fob;
  CHECK(fa.open(d / "cap.pk48") && fb.open(d / "cap_b.pk48") && fc.open(d / "cap.cs16"));
  CHECK(fo.open(d / "old.pk48") && fob.open(d / "old_b.pk48") && !IqFile().open(d / "cu.pk48"));
  CHECK(fa.pairs() == n && fb.pairs() == n && fc.pairs() == n && fo.pairs() == n && fob.pairs() == n);
  CHECK(read_all(fa, 0, n + 10) == a && read_all(fb, 0, n + 10) == b && read_all(fc, 0, n + 10) == a);
  CHECK(read_all(fo, 0, n + 10) == a && read_all(fob, 0, n + 10) == b);
  const std::vector<int16_t> mid_a(a.begin() + 2 * (2 * bank - 5), a.begin() + 2 * (2 * bank + 5));
  CHECK(read_all(fa, 2 * bank - 5, 10) == mid_a && read_all(fc, 2 * bank - 5, 10) == mid_a);  // across a bank
  CHECK(fa.tell() == 2 * bank + 5 && fc.tell() == 2 * bank + 5);
  int16_t one[2];
  CHECK(fa.seek(n) && fa.read(one, 1) == 0 && !fa.seek(n + 1));
  CHECK(!IqFile().open(d / "none.pk48") && !IqFile().open(d / "none_b.pk48"));
}

// ----------------------------------------------------------------------------------------- BankOrder
// What each bank taken is to the one before it (bank_order.h): the next number of its run follows on; banks lost
// between the two are counted; another run of the stream follows on from nothing, and nor does a number that did not go
// up. The first bank of all has no bank before it that it could be cut off from. (Called one of another run, it had every
// new watch hide its first two pictures as torn: 33 ms more to each change of channel.)
static void banks_in_their_order() {
  BankOrder o;
  CHECK(o.next(7, 1).follows());
  CHECK(o.next(8, 1).follows());
  const BankOrder::Step lost = o.next(11, 1);
  CHECK(!lost.restarted && lost.missing == 2 && !lost.follows());
  const BankOrder::Step again = o.next(0, 2);
  CHECK(again.restarted && again.missing == 0 && !again.follows());
  CHECK(o.next(1, 2).follows());
  CHECK(!o.next(1, 2).follows() && !o.next(0, 2).follows());
  o.reset();
  CHECK(o.next(5, 3).follows());
}

// ----------------------------------------------------------------------------------------- BankHoles
// The quarters of a bank lost on the way (bank_holes.h). Its runs, the samples that came and the holes by turns, are
// the bank from end to end, each sample in a run of its own kind, whichever quarters are holes; a bank without holes
// is one run, whatever its length. zero() leaves zeros in the holes of the bank's words and nothing else changed.
static void a_banks_holes_in_runs() {
  constexpr size_t kBank = BankHoles::kBank, kAt = BankHoles::kAt, kQuarter = BankHoles::kQuarter;
  for (unsigned bits = 0; bits < 16; bits++) {
    const BankHoles holes{static_cast<uint8_t>(bits)};
    const auto in_hole = [&](size_t i) { return i >= kAt && (bits >> ((i - kAt) / kQuarter) & 1); };
    size_t at = 0, runs = 0;
    bool right = true, before = false;
    holes.runs(kBank, [&](size_t from, size_t to, bool hole) {
      right &= from == at && to > from && (runs == 0 || hole != before);
      for (size_t i = from; i < to; i++) right &= hole == in_hole(i);
      at = to, before = hole, runs++;
    });
    CHECK(right && at == kBank && static_cast<bool>(holes) == (bits != 0));
    std::vector<uint8_t> words(8 * kBank, 0x5A);
    holes.zero(words.data());
    bool zeros = true;
    for (size_t i = 0; i < 8 * kBank; i++) zeros &= words[i] == (in_hole(i / 8) ? 0 : 0x5A);
    CHECK(zeros);
  }
  int whole = 0;
  BankHoles{}.runs(1000, [&](size_t from, size_t to, bool hole) { whole += from == 0 && to == 1000 && !hole ? 1 : 100; });
  CHECK(whole == 1);
  // the patterns tests and tools make such banks with: the ten of one and two holes, round and round
  unsigned seen = 0;
  for (size_t i = 0; i < 10; i++) {
    const uint8_t bits = BankHoles::pattern(i).bits;
    CHECK(bits && bits < 16 && __builtin_popcount(bits) <= 2 && bits == BankHoles::pattern(i + 10).bits);
    seen |= 1u << bits;
  }
  CHECK(__builtin_popcount(seen) == 10);
}

// The noise an analog watch has in a bank's holes (noise_in_holes): as strong as the rest of that path of the bank,
// both its I and its Q, about nothing; what came is left as it came. Path by path: a path ten times weaker gets
// noise ten times weaker.
static void noise_in_a_banks_holes_is_as_strong_as_the_rest() {
  constexpr size_t kBank = BankHoles::kBank;
  std::mt19937 rng(5);
  for (const float level : {300.f, 30.f}) {
    std::normal_distribution<float> nd(0, level);
    for (const unsigned bits : {0x1u, 0x8u, 0x6u, 0x9u}) {
      const BankHoles holes{static_cast<uint8_t>(bits)};
      std::vector<cf> came(kBank);
      for (cf &v : came) v = cf(nd(rng), nd(rng));
      std::vector<cf> bank = came;
      holes.runs(kBank, [&](size_t from, size_t to, bool hole) {
        if (hole) std::fill(bank.begin() + from, bank.begin() + to, cf(0));  // as the stream hands it on
      });
      uint32_t seed = 1;
      noise_in_holes(bank.data(), holes, seed);
      double p_i = 0, p_q = 0, sum_i = 0, sum_q = 0, n = 0;
      bool kept = true;
      holes.runs(kBank, [&](size_t from, size_t to, bool hole) {
        for (size_t i = from; i < to; i++) {
          if (!hole) {
            kept &= bank[i] == came[i];
            continue;
          }
          p_i += bank[i].real() * bank[i].real(), p_q += bank[i].imag() * bank[i].imag();
          sum_i += bank[i].real(), sum_q += bank[i].imag(), n++;
        }
      });
      CHECK(kept && n == __builtin_popcount(bits) * BankHoles::kQuarter);
      CHECK(std::fabs(std::sqrt(p_i / n) - level) < 0.05 * level && std::fabs(std::sqrt(p_q / n) - level) < 0.05 * level);
      CHECK(std::fabs(sum_i / n) < 0.05 * level && std::fabs(sum_q / n) < 0.05 * level);
      CHECK(seed != 1);  // (the next bank's holes get other noise)
    }
  }
}

// --------------------------------------------------------------------------------------------- Steps
// A bank of n samples, each valued seq: what a capture holds says which banks went into it.
static std::vector<cf> bank_of(uint64_t seq, size_t n = 100) {
  return std::vector<cf>(n, cf(static_cast<float>(seq), 0));
}

// A step lets kSettleBanks go by, then takes the samples it needs in a row, across banks; the next step starts over
// at its first bank, and until then the last capture stays.
static void steps_settle_then_capture() {
  Steps s;
  s.start({5650e6, 5680e6}, 250);
  CHECK(!s.done() && s.hz() == 5650e6);
  uint64_t seq = 0;
  bool early = false;
  for (; seq < Steps::kSettleBanks; seq++) early = early || s.take(bank_of(seq), seq, 1, 5650e6);
  CHECK(!early && s.iq().empty());
  CHECK(!s.take(bank_of(seq), seq, 1, 5650e6));
  seq++;
  CHECK(!s.take(bank_of(seq), seq, 1, 5650e6));
  seq++;
  CHECK(s.take(bank_of(seq), seq, 1, 5650e6));
  const auto x = s.iq();
  CHECK(x.size() == 250 && x.front().real() == Steps::kSettleBanks && x.back().real() == Steps::kSettleBanks + 2);
  CHECK(s.centre_hz() == 5650e6);
  CHECK(s.next() && s.hz() == 5680e6 && s.at() == 1);
  CHECK(s.iq().size() == 250);
  seq++;
  CHECK(!s.take(bank_of(seq), seq, 1, 5680e6) && s.iq().empty());  // settling again
  CHECK(!s.next() && s.done() && s.at() == 2);
}

// A gap starts the capture over, kRestarts times; after that it is taken with its gaps. want() takes more of the
// same step.
static void steps_start_over_after_a_gap_but_not_for_ever() {
  Steps s;
  s.start({5650e6}, 300);
  uint64_t seq = 0;
  for (; seq < Steps::kSettleBanks; seq++) s.take(bank_of(seq), seq, 1, 5650e6);
  s.take(bank_of(seq), seq, 1, 5650e6);
  for (int r = 0; r < Steps::kRestarts; r++) {
    seq += 2;  // one lost on the way
    s.take(bank_of(seq), seq, 1, 5650e6);
  }
  CHECK(s.iq().size() == 100 && s.iq().front().real() == seq);
  seq += 2;
  CHECK(!s.take(bank_of(seq), seq, 1, 5650e6) && s.iq().size() == 200);  // this gap stays in
  seq++;
  CHECK(s.take(bank_of(seq), seq, 1, 5650e6));
  s.want(450);
  seq++;
  CHECK(!s.take(bank_of(seq), seq, 1, 5650e6));
  seq++;
  CHECK(s.take(bank_of(seq), seq, 1, 5650e6) && s.iq().size() == 450);
  // a stream restart (a new generation, its count from 0) is a gap too
  Steps t;
  t.start({5650e6}, 150);
  for (seq = 0; seq < Steps::kSettleBanks; seq++) t.take(bank_of(seq), seq, 1, 5650e6);
  t.take(bank_of(seq), seq, 1, 5650e6);
  CHECK(!t.take(bank_of(0), 0, 2, 5650e6) && t.iq().size() == 100 && t.iq().front().real() == 0);
}

// ------------------------------------------------------------------------------------------ DecoderHelps
// The table itself: no two rows with one name or one flag.
static void decoder_helps_one_row_each() {
  for (const DecoderHelp &a : kDecoderHelps)
    for (const DecoderHelp &b : kDecoderHelps)
      if (&a != &b) CHECK(std::string_view(a.name) != b.name && a.flag != b.flag);
}

// All on to begin with (as DecoderOpts has them), whatever the options they are filled into had.
static void decoder_helps_start_on() {
  const DecoderHelps h;
  DecoderOpts o;
  for (const DecoderHelp &r : kDecoderHelps) o.*r.flag = false;
  h.fill(o);
  for (const DecoderHelp &r : kDecoderHelps) CHECK(o.*r.flag && DecoderOpts{}.*r.flag);
}

// Each name turns its own flag off and on again, and no other; fill() leaves the options that are not helps alone.
static void decoder_helps_by_name() {
  for (const DecoderHelp &r : kDecoderHelps) {
    DecoderHelps h;
    CHECK(DecoderHelps::known(r.name));
    CHECK(h.set(r.name, false));
    DecoderOpts o;
    o.std_force = 2;
    o.colour = false;
    h.fill(o);
    for (const DecoderHelp &other : kDecoderHelps) CHECK(o.*other.flag == (&other != &r));
    CHECK(o.std_force == 2 && !o.colour);
    CHECK(h.set(r.name, true));
    h.fill(o);
    for (const DecoderHelp &other : kDecoderHelps) CHECK(o.*other.flag);
  }
}

// The radio's other switches and near misses are not helps, and setting one changes nothing.
static void decoder_helps_not_by_other_names() {
  for (const char *name : {"KP_CONCEAL", "KP_FAST_CPUS", "KP_FRONT_BUFFER", "WSDR_WEDGE_US", "", "KP_LEVEL",
                           "KP_LEVELSX", "kp_levels", " KP_HOLD"}) {
    DecoderHelps h;
    CHECK(!DecoderHelps::known(name));
    CHECK(!h.set(name, false));
    DecoderOpts o;
    h.fill(o);
    for (const DecoderHelp &r : kDecoderHelps) CHECK(o.*r.flag);
  }
}

int main() {
  hdz_gain_follows_the_level();
  gain_of_an_hdzero_watch();
  hdz_level_sums_a_stretch();
  decoder_helps_one_row_each();
  decoder_helps_start_on();
  decoder_helps_by_name();
  decoder_helps_not_by_other_names();
  banks_in_their_order();
  a_banks_holes_in_runs();
  noise_in_a_banks_holes_is_as_strong_as_the_rest();
  steps_settle_then_capture();
  steps_start_over_after_a_gap_but_not_for_ever();
  fallback_restarts();
  fallback_restarts_spread_out();
  fallback_only_from_40();
  fallback_lost_blocks();
  fallback_lost_blocks_slowly();
  fallback_not_for_a_port_reset();
  fallback_poll_cadence();
  fallback_cleared();
  fallback_disabled_by_a_wedge_at_20();
  fallback_when_40_never_streams();
  fallback_not_held_after_giving_up();
  no_fallback_for_a_watch_that_may_not();
  late_busy_counts_the_current_watch();
  late_busy_leaves_out_a_streams_first_moments();
  late_busy_goes_when_the_stream_stops();
  late_busy_starts_over_at_a_fallback();
  late_busy_leaves_out_what_the_link_lost_by_itself();
  gate_hides_the_frames_after_a_gap();
  gate_hides_at_most_so_often();
  gate_switched_off_and_reset();
  gate_hides_the_strips_of_hidden_frames();
  gate_offers_the_keeper_only_pictures_shown();
  recording_packs_both_paths_then_its_json();
  recording_without_its_seq();
  crc_is_a_zips();
  recording_goes_into_a_file_it_is_given();
  recording_onto_a_full_disk_says_what_it_wrote();
  recording_leaves_out_what_the_queue_has_no_room_for();
  recording_requests_wait_and_close_cuts_short();
  a_capture_packs_losslessly_and_reads_back();
  std::fprintf(stderr, "kp_radio_tests: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
