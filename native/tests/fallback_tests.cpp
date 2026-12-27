// kp_fallback_tests: when lost blocks take a watch from 40 to 20 MS/s (FallbackPolicy by LostBlocksRule, and a
// computer's by LossKeptUpRule: radio/fallback_policy.h), on the losses of the phones' and of a computer's own watches
// as their logs have them, and case by case; and when a computer's watches are back at 40 (ctest: "fallback"). Plain
// checks, as in radio_tests.cpp; a failed one prints its line on stdout, and the policy's log lines (stderr) are shown
// only with KP_FALLBACK_TESTS_LOG set. It prints when each watch falls back.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "fallback_policy.h"
#include "log.h"
#include "quiet.h"

using namespace kp;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    g_checks++;                                                          \
    if (!(c)) {                                                          \
      g_failed++;                                                        \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                    \
  } while (0)

using FP = FallbackPolicy;
using Rule = LostBlocksRule;
using KeptUp = LossKeptUpRule;
static constexpr FallbackRule kComputer = FallbackRule::Computer;

// Blocks lost at one go, ms after the watch began.
struct Loss {
  int64_t ms;
  unsigned blocks;
};
using Losses = std::vector<Loss>;

static uint64_t lost_by(const Losses &l, int64_t ms) {
  uint64_t n = 0;
  for (const Loss &x : l)
    if (x.ms <= ms) n += x.blocks;
  return n;
}

static std::string g_logged;  // FallbackPolicy's last log line
static bool always(int64_t) { return true; }

// When FallbackPolicy falls back on these losses (-1: not by end_ms), fed as the radio feeds it in a watch at 40 MS/s that
// may fall back. Its log has a line for each spell, by which a phone's log is read: that it falls back, that the spell is of
// the watch's first 10 s, or that it was let pass and another within 40 s will not be. picture: whether there is one, by
// the ms.
static int64_t falls(const Losses &l, int64_t end_ms, const std::function<bool(int64_t)> &picture = always) {
  FP p;
  p.watch_started(0);
  int64_t let_pass = -1;  // when the last one was
  for (int64_t t = 0; t <= end_ms + FP::kPollMs; t += FP::kPollMs) {
    g_logged.clear();
    const bool fell = p.poll_due(t) && p.blocks_lost(t, 40e6, lost_by(l, t), 0.0, picture(t));
    CHECK(p.active() == fell);
    const auto says = [](const char *words) { return g_logged.find(words) != std::string::npos; };
    const bool noted = says("first 10 s"), passed = says("let pass");
    CHECK(g_logged.empty() || g_logged.find("radio: 40 MS/s lost ") == 0);
    CHECK(says("watching at 20 MS/s") == fell && fell + noted + passed == !g_logged.empty());
    CHECK(!passed || (t >= FP::kGraceMs && (let_pass < 0 || t - let_pass > Rule::kAgainMs)));
    if (passed) let_pass = t;
    if (fell) return t;
  }
  return -1;
}

// ... and by a computer's rule, whose log has a line for nothing but the fallback: with 25 blocks or more lost in
// `bad_seconds` of the last ten.
static int64_t falls_on_a_computer(const Losses &l, int64_t end_ms, int bad_seconds = 5) {
  FP p(kComputer);
  p.watch_begins(5658e6);
  p.watch_started(0);
  uint64_t lost = 0;
  size_t next = 0;  // (the losses are in the order of their times)
  for (int64_t t = 0; t <= end_ms + FP::kPollMs; t += FP::kPollMs) {
    for (; next < l.size() && l[next].ms <= t; next++) lost += l[next].blocks;
    g_logged.clear();
    const bool fell = p.poll_due(t) && p.blocks_lost(t, 40e6, lost, 0.0, true);
    CHECK(p.active() == fell && g_logged.empty() == !fell);
    if (!fell) continue;
    CHECK(g_logged.find("25 or more in " + std::to_string(bad_seconds) +
                        " of the last 10 s: watching at 20 MS/s until the next channel or scan") != std::string::npos);
    CHECK(p.rate_for(1) == 2);
    return t;
  }
  return -1;
}

// ------------------------------------------------------------------------- the phones' watches

// A watch at 40 MS/s from a phone's log: every go of lost blocks until the app fell back or the watch ended. The
// times are the log's (the stream's own lines and the decoder's re-phases); the sizes are the stream's counts
// where it logged them, and else what the re-phase says (a hole of N banks moves the line grid by N x 204.8 us,
// which names N up to a multiple of 9 on NTSC) with the status line's totals every 5 s to settle it.
struct Watch {
  const char *name;
  Losses lost;
  int64_t fell_ms;  // when the app of the time fell back, by its log, on any kDrops blocks (-1: it did not)
  int64_t end_ms;   // how far the log goes at 40 MS/s
  bool kept_up;     // what the rule is to make of it: falls back there too, or lets it pass
};

static std::vector<Watch> watches() {
  std::vector<Watch> w = {
      // LG G7, 2026-12-09, an NTSC camera, 768 transfers posted: pauses of its USB host, the chip skipping 4 to 15
      // banks at each, every few seconds, from the first second on (logs/rev40/bench/out/g7-an-*.err)
      {"LG G7       g7-an-base-1", {{3410, 6}, {5148, 5}, {7500, 9}, {11398, 13}}, 11488, 11488, true},
      {"LG G7       g7-an-base-2", {{8057, 9}, {12503, 6}, {14356, 16}}, 14490, 14490, true},
      {"LG G7       g7-an-opt-1",
       {{860, 11}, {1475, 10}, {5571, 8}, {8848, 13}, {12434, 1}, {14574, 3}, {37214, 12}}, 37287, 37287, true},
      {"LG G7       g7-an-opt-2", {{770, 15}, {961, 10}, {3127, 10}, {6198, 13}, {18692, 14}}, 18701, 18701, true},
      {"LG G7       g7-an-optoff-1", {{3524, 11}, {4548, 11}, {5671, 4}, {30657, 11}}, 30699, 30699, true},
      // Pixel 8 Pro, cool, the same evening and settings: nothing lost for 20 to 64 s, then one spell of short
      // and skipped banks, 0.01 to 0.3 s long (px-usb-a-*.err; pt1's and rf40's follow a wedge's new start)
      {"Pixel 8 Pro px-usb-a-c40n1", {{63605, 7}, {63860, 16}}, 63950, 63950, false},
      {"Pixel 8 Pro px-usb-a-t40-1", {{64145, 13}}, 64193, 64193, false},
      {"Pixel 8 Pro px-usb-a-pt1", {{20850, 29}}, 20915, 20915, false},
      {"Pixel 8 Pro px-usb-a-rf40", {{36422, 9}, {36560, 6}}, 36590, 36590, false},
      // ... and one spell of 137 blocks in 30 ms, the stream thread on a middle core (k40f2's second open)
      {"Pixel 8 Pro px-usb-a-k40f2 (2)", {{21690, 137}}, 21756, 21756, true},
      // Pixel 8 Pro, 2026-12-02, 256 transfers posted (logs/p8div/off/div-6.log): four blocks as the stream began,
      // one 13.5 s in, and a spell of 18 a second later
      {"Pixel 8 Pro div-6 (256)", {{140, 4}, {13521, 1}, {14632, 18}}, 14714, 14714, false},
      // LG G7 in the field, 2026-12-20 and 22: every fallback in those logs, each on one pause of the USB host
      // (fpvdroid.log's lines; the first: "part 1 late ... 11723 us after due" and 60 blocks skipped)
      {"LG G7       field 12-20, 1", {{213500, 61}}, 213586, 213586, false},
      {"LG G7       field 12-20, 2", {{14800, 19}}, 14898, 14898, false},
      {"LG G7       field 12-20, 3", {{156600, 44}}, 156650, 156650, false},
      {"LG G7       field 12-20, 4", {{11900, 23}}, 11968, 11968, false},
      {"LG G7       field 12-22, 1", {{38200, 14}}, 38304, 38304, false},
      {"LG G7       field 12-22, 2", {{17700, 21}}, 17747, 17747, false},
      {"LG G7       field 12-22, 3", {{24100, 44}}, 24182, 24182, false},
  };
  // Pixel 8 Pro, k40f2's third open: the stream fell apart 7.5 s in and lost 18,879 blocks in 10 s. That watch
  // could not fall back (the falling back had been given up in that run of the app), so its log goes on.
  Watch apart = {"Pixel 8 Pro px-usb-a-k40f2 (3)", {}, -1, 17500, true};
  for (int64_t t = 7600; t <= 17400; t += 200) apart.lost.push_back({t, 378});
  w.push_back(apart);
  return w;
}

static std::string at(int64_t ms, const char *never) {
  char b[24];
  if (ms < 0) return never;
  std::snprintf(b, sizeof b, "%.1f s", static_cast<double>(ms) / 1000);
  return b;
}

static void the_phones_watches() {
  std::printf("%-32s %-14s %s\n", "watch (fell back at)", "the app's log", "now");
  for (const Watch &w : watches()) {
    const int64_t at_ms = falls(w.lost, w.end_ms);
    std::printf("%-32s %-14s %s\n", w.name, at(w.fell_ms, "could not").c_str(), at(at_ms, "lets it pass").c_str());
    CHECK((at_ms >= 0) == w.kept_up);
    if (w.kept_up && w.fell_ms >= 0) CHECK(at_ms >= w.fell_ms - 250 && at_ms <= w.fell_ms + 250);
  }
}

// ------------------------------------------------------------------------- the rule, case by case

static const int64_t kG = FP::kGraceMs;

static void one_spell_is_let_pass() {
  // at one go, whatever its size short of kHeavy; and over a few polls
  for (const unsigned n : {10u, 13u, 29u, 40u, 99u}) CHECK(falls({{kG + 20000, n}}, kG + 90000) < 0);
  CHECK(falls({{kG + 20000, 6}, {kG + 20200, 6}, {kG + 20400, 6}, {kG + 20800, 6}}, kG + 90000) < 0);
  // fewer than kDrops in the window is no spell at all
  CHECK(falls({{kG + 20000, 9}, {kG + 25400, 9}, {kG + 30800, 9}}, kG + 90000) < 0);
}

static void a_second_spell_falls_back() {
  for (const int64_t apart : {int64_t{1200}, int64_t{2000}, int64_t{12000}, int64_t{28400}, Rule::kAgainMs})
    CHECK(falls({{kG + 20000, 12}, {kG + 20000 + apart, 12}}, kG + 90000) == kG + 20000 + apart);
  // further apart than kAgainMs each is alone; a third within it of the second is not
  CHECK(falls({{kG + 20000, 12}, {kG + 20200 + Rule::kAgainMs, 12}}, kG + 150000) < 0);
  CHECK(falls({{kG + 20000, 12}, {kG + 20200 + Rule::kAgainMs, 12}, {kG + 75000, 12}}, kG + 150000) == kG + 75000);
  // what is lost within kSpellMs of a spell's being noted is that spell
  CHECK(falls({{kG + 20000, 12}, {kG + 20000 + Rule::kSpellMs, 40}}, kG + 90000) < 0);
}

// The grace does not act on a spell, but it remembers one (an LG G7 has one in its first 10 s every time).
static void the_grace_remembers() {
  CHECK(falls({{3000, 12}, {kG + 5000, 12}}, kG + 90000) == kG + 5000);
  CHECK(falls({{3000, 12}, {6000, 30}, {9000, 12}}, kG + 90000) < 0);  // all of it in the grace
  // what the grace lost does not make up the blocks of a spell that falls back: 6 in it and 6 past it are a
  // spell to remember, no more
  CHECK(falls({{3000, 12}, {kG - 400, 6}, {kG + 400, 6}}, kG + 90000) < 0);
  CHECK(falls({{3000, 12}, {kG - 400, 6}, {kG + 400, 6}, {kG + 3000, 10}}, kG + 90000) == kG + 3000);
}

static void heavy_is_no_spell() {
  CHECK(falls({{kG + 20000, Rule::kHeavy}}, kG + 90000) == kG + 20000);
  CHECK(falls({{kG + 20000, 60}, {kG + 20400, 40}}, kG + 90000) == kG + 20400);
  CHECK(falls({{kG + 20000, 60}, {kG + 25400, 40}}, kG + 90000) == kG + 25400);  // (a second spell)
  CHECK(falls({{kG + 20000, 60}, {kG + 20400, 39}}, kG + 90000) < 0);
  // what the grace lost is not weighed: a thousand in it and nothing after
  CHECK(falls({{kG - 1000, 1000}}, kG + 90000) < 0);
}

// Loss that is kept up falls back soon: a link that loses a block every 0.5 s, 7 a second (kp_sim's
// KP_SIM_DROP_EVERY=700), 50 a second, 2000 a second (a throttled Pixel 8 Pro), from the start of the watch and from a
// minute in.
static void loss_kept_up() {
  for (const int64_t from : {int64_t{0}, kG + 60000}) {
    for (const int a_second : {2, 7, 50, 2000}) {
      Losses l;
      for (int64_t t = from; t < from + 30000; t += 100) {
        // (under 10 a second: a block wherever the second's count of them steps)
        const bool step = (t % 1000) * a_second / 1000 != ((t + 100) % 1000) * a_second / 1000;
        const int n = a_second >= 10 ? a_second / 10 : step;
        if (n) l.push_back({t, static_cast<unsigned>(n)});
      }
      const int64_t at = falls(l, from + 30000), counts_from = from < kG ? kG : from;
      // two spells' worth of blocks and kSpellMs more, at the most
      CHECK(at >= counts_from && at - counts_from <= 2 * Rule::kDrops * 1000 / a_second + Rule::kSpellMs + 3 * FP::kPollMs);
    }
  }
}

// Galaxy Tab S8+, 2026-12-26, a watch and then the USB check on an empty channel: the blocks lost in each 5 s, by the status
// lines (one at a time). With the transmitter on it lost none in the two minutes of the next check. By the rule before, a
// watch would have left 40 MS/s after 17.6 s, as the check says, with no picture yet.
static void lost_without_a_picture() {
  Losses l;
  int64_t t = 0;
  for (const int n : {14, 18, 15, 12, 19, 9, 23, 11, 10, 17, 20, 17, 16, 13, 8}) {
    for (int i = 0; i < n; i++) l.push_back({t + (2 * i + 1) * 5000 / (2 * n), 1});
    t += 5000;
  }
  const auto never = [](int64_t) { return false; };
  const auto from = [](int64_t ms) { return [=](int64_t now) { return now >= ms; }; };
  const int64_t with = falls(l, t);
  CHECK(with > kG && with < 25000);
  CHECK(falls(l, t + 60000, never) < 0);
  CHECK(falls(l, t + 60000, from(t)) < 0);
  // the picture comes while it goes on: spells count from then on, one let pass and one not
  const int64_t late = falls(l, t, from(40000));
  CHECK(late > 40000 + 2000 && late < 40000 + 15000);
  // ... and what was lost just before it came does not make one up
  CHECK(falls({{kG + 20000, 9}, {kG + 22000, 9}, {kG + 40000, 9}, {kG + 42000, 9}}, kG + 90000, from(kG + 21000)) < 0);
  // a spell with a picture is remembered while there is none
  CHECK(falls({{kG + 20000, 12}, {kG + 30000, 12}, {kG + 45000, 12}}, kG + 90000,
              [](int64_t now) { return now < kG + 25000 || now >= kG + 40000; }) == kG + 45000);
  // a picture that is gone for a moment (a weak signal) is one still
  const auto weak = [](int64_t now) { return now % 1000 == 0; };
  CHECK(falls({{kG + 20100, 12}, {kG + 32500, 12}}, kG + 90000, weak) == kG + 32600);
  // a stream that falls apart shows no picture, and falls back all the same
  CHECK(falls({{kG + 20000, Rule::kHeavy}}, kG + 90000, never) == kG + 20000);
}

// What FallbackPolicy does with the rule besides polling it: a spell of the grace is remembered into the watch,
// each watch begins with nothing noted, and a watch that may not fall back does not, whatever it loses.
static void the_policy_and_its_watches() {
  const int64_t g = FP::kGraceMs;
  const auto lose = [](FP &p, int64_t t0, int64_t t1, uint64_t total) {  // polls of that count; true: it fell back
    for (int64_t t = t0; t <= t1; t += FP::kPollMs)
      if (p.poll_due(t) && p.blocks_lost(t, 40e6, total, 0.0, true)) return true;
    return false;
  };
  // a spell in the grace, then one past it: it falls back
  {
    FP p;
    p.watch_started(0);
    CHECK(!lose(p, 0, 3000, 0) && !lose(p, 3200, g + 4800, 12));
    CHECK(lose(p, g + 5000, g + 6000, 24));
  }
  // the same spell past the grace in the watch after one that had a spell (begun with and without the first
  // one's end): the new watch has none noted, so it is let pass
  for (const bool ended : {true, false}) {
    FP p;
    p.watch_started(0);
    CHECK(!lose(p, 0, 1000, 0) && !lose(p, 1200, g - 200, 30));
    if (ended) p.watch_ended();
    p.watch_started(g);
    CHECK(!lose(p, g, 2 * g + 4800, 30));
    CHECK(!lose(p, 2 * g + 5000, 2 * g + 6000, 42));
  }
  // a watch that may not fall back (HDZero's) does not, whatever it loses; the watch after it begins with nothing
  // noted
  {
    FP p;
    p.watch_started(0, false);
    CHECK(!lose(p, 0, 3000, 0) && !lose(p, 3200, g + 60000, 500) && !p.active());
    p.watch_started(g + 60000);
    CHECK(!lose(p, g + 60000, 2 * g + 64800, 500));
    CHECK(!lose(p, 2 * g + 65000, 2 * g + 66000, 512) && lose(p, 2 * g + 70000, 2 * g + 71000, 524));
  }
}

// ------------------------------------------------------------------------- a computer

// The watches at 40 MS/s of a Windows PC's logs (2026-12-25, logs/desktop/driver-test), its adapter behind two hubs or
// on the PC's own port, no transmitter on. The app had the phones' rule then, which took it to 20 MS/s in two of the
// four. By the bank's number: a loss that the log has a line for (the stream writes no more than a run's first 8). The
// rest, placed so that the status lines' totals, every 5 s, come out right.
static std::vector<Watch> computers_watches() {
  const auto bank = [](int64_t n) { return 90 + n * 2048 / 10000; };
  return {
      {"2-run2, hubs",
       {{bank(409), 1}, {bank(433), 1}, {bank(1084), 1}, {bank(5004), 1}, {bank(5017), 1}, {bank(9867), 1},
        {bank(11815), 1}, {bank(12035), 1}, {4500, 1}, {5800, 1}, {6600, 1}, {7400, 1}, {8200, 1}, {9000, 1}, {9800, 1},
        {10800, 1}, {11800, 1}, {12800, 1}, {13800, 1}, {14800, 1}}, -1, 19500, false},
      {"6-app, hubs",
       {{bank(4747), 1}, {bank(4752), 1}, {bank(14934), 1}, {bank(28209), 1}, {bank(37586), 1}, {bank(44382), 1},
        {bank(59381), 1}, {13200, 8}, {15700, 1}, {16700, 1}, {17700, 1}, {18700, 1}, {19700, 1}, {20900, 1},
        {22000, 1}, {22700, 1}, {23150, 1}, {26000, 1}, {27500, 1}, {29000, 1}, {32000, 1}, {39640, 10}, {40050, 2}},
       40077, 40077, false},
      {"6-app, its own port",
       {{bank(457), 1}, {bank(5081), 1}, {bank(22781), 1}, {bank(23288), 1}, {bank(34016), 1}, {bank(34763), 1},
        {bank(35788), 1}}, -1, 8000, false},
      {"7-direct-quiet, its own port",
       {{bank(19465), 1}, {bank(19658), 1}, {bank(21363), 1}, {6000, 1}, {bank(31525), 1}, {bank(31540), 2},
        {bank(35428), 1}, {bank(39769), 1}, {8600, 1}, {8900, 1}, {9500, 1}, {10600, 2}, {11300, 3}, {11900, 5}},
       12083, 12083, false},
  };
}

// It stays at 40 MS/s in each of them, and where that watch's losses come over and over for half an hour.
static void a_computers_watches() {
  std::printf("%-32s %-14s %-14s %s\n", "a computer's watch", "the app's log", "a phone's rule", "a computer's");
  for (const Watch &w : computers_watches()) {
    const int64_t phone_ms = falls(w.lost, w.end_ms), computer_ms = falls_on_a_computer(w.lost, w.end_ms);
    std::printf("%-32s %-14s %-14s %s\n", w.name, at(w.fell_ms, "stayed").c_str(), at(phone_ms, "stays").c_str(),
                at(computer_ms, "stays").c_str());
    // (the phones' rule does on these losses what it did in the app)
    CHECK((phone_ms < 0) == (w.fell_ms < 0) && std::llabs(phone_ms - w.fell_ms) <= 400);
    CHECK((computer_ms >= 0) == w.kept_up);
    Losses again;
    for (int64_t t = 0; t < 1800000; t += w.end_ms)
      for (const Loss &l : w.lost) again.push_back({t + l.ms, l.blocks});
    CHECK(falls_on_a_computer(again, 1800000) < 0);
  }
}

// So many blocks a second lost, one by one and evenly, from one time to another.
static Losses steady(double a_second, int64_t from_ms, int64_t to_ms) {
  Losses l;
  for (int64_t n = 1;; n++) {
    const int64_t t = from_ms + static_cast<int64_t>(static_cast<double>(n) * 1000 / a_second);
    if (t > to_ms) return l;
    l.push_back({t, 1});
  }
}

// By a computer's rule a loss of more than 0.5 % that is kept up falls back within 4 to 7 s, from the grace's end or
// from its own beginning, and one that takes a large part of everything within 3 to 5; a smaller one never does.
static void loss_kept_up_on_a_computer() {
  const double all = RateEvidence::kFs / 8192;  // a second's blocks
  for (const int64_t from : {int64_t{0}, kG + 60000, kG + 60700}) {
    for (const double share : {0.0002, 0.001, 0.004})
      CHECK(falls_on_a_computer(steady(share * all, from, 900000), 900000) < 0);
    const int64_t counts_from = from < kG ? kG : from;
    for (const double share : {0.006, 0.05, 0.4}) {
      const bool heavy = share > 0.17;  // (0.17 of three seconds is as much as 0.05 of ten)
      const int64_t fell = falls_on_a_computer(steady(share * all, from, from + 40000), from + 40000, heavy ? 3 : 5);
      CHECK(heavy ? fell >= counts_from + 2000 && fell <= counts_from + 5000
                  : fell >= counts_from + 4000 && fell <= counts_from + 7000);
    }
  }
}

// `blocks` in the middle of each second of every ten that `which` has a mark for, for ten minutes.
static Losses seconds(const char *which, unsigned blocks) {
  Losses l;
  for (int64_t s = 0; s < 600; s++)
    if (which[s % 10] == 'x') l.push_back({s * 1000 + 500, blocks});
  return l;
}

// It goes by the seconds: so many of the last ten with so many lost in each. The blocks do not matter as long as the ten
// lose less than 5 % (2440).
static void bad_seconds_on_a_computer() {
  CHECK(falls_on_a_computer(seconds("xxxxx.....", 25), 600000) == kG + 5000);
  CHECK(falls_on_a_computer(seconds("x.x.x.x.x.", 25), 600000) == kG + 9000);
  CHECK(falls_on_a_computer(seconds(".x.x..xx.x", 25), 600000) == kG + 10000);
  CHECK(falls_on_a_computer(seconds("xxxxxxxxxx", 24), 600000) < 0);
  CHECK(falls_on_a_computer(seconds("xxxx......", 600), 600000) < 0);
  CHECK(falls_on_a_computer(seconds("x..x..x..x", 25), 600000) < 0);  // (never more than 4 in ten)
}

// A link that loses a large part of everything in bursts, never more than four seconds of ten, is left as well: above 5 %
// 20 MS/s is the better rate. It takes three such seconds, and as much in all.
static void bursts_on_a_computer() {
  CHECK(falls_on_a_computer(seconds("xxx.......", 4394), 600000, 3) == kG + 3000);  // 90 % of 3 s in 10
  CHECK(falls_on_a_computer(seconds("xxxx......", 4000), 600000, 3) == kG + 3000);
  CHECK(falls_on_a_computer(seconds("xxxx......", 610), 600000, 4) == kG + 4000);
  CHECK(falls_on_a_computer(seconds("xx........", 4883), 600000) < 0);  // (two may be one pause)
  // half a second without a block, every 2.5 s; and 60 ms, which is 2.4 %
  Losses half, short_ones;
  for (int64_t t = 0; t < 600000; t += 2500) half.push_back({t, 2441}), short_ones.push_back({t, 293});
  const int64_t fell = falls_on_a_computer(half, 600000, 3);
  CHECK(fell >= kG + 5000 && fell <= kG + 8000);
  CHECK(falls_on_a_computer(short_ones, 600000) < 0);
  // a pause of nearly two seconds, and what a stream may lose as it finds its feet after it
  CHECK(falls_on_a_computer({{kG + 20900, 4400}, {kG + 21900, 4400}, {kG + 22500, 200}, {kG + 23500, 100}}, kG + 90000) < 0);
}

// One pause is let pass whatever its size: 146 blocks (30 ms) and 488 (100 ms) at one go, across the end of a second,
// and one after the other every three seconds. The phones' rule falls back on each of them.
static void a_pause_on_a_computer() {
  for (const unsigned n : {146u, 488u}) {
    CHECK(falls_on_a_computer({{kG + 20000, n}}, kG + 90000) < 0 && falls({{kG + 20000, n}}, kG + 90000) >= 0);
    CHECK(falls_on_a_computer({{kG + 20900, n / 2}, {kG + 21100, n / 2}}, kG + 90000) < 0);
    Losses often;
    for (int64_t t = kG + 1500; t < 600000; t += 3000) often.push_back({t, n});
    CHECK(falls_on_a_computer(often, 600000) < 0);
  }
  // no block for 8 s, and so no poll: that is one second of the ten, however many were lost in it
  LossKeptUpRule r;
  uint64_t lost = 0;
  for (int64_t t = 0; t <= 60000; t += t == 20000 ? 8000 : 200) {
    if (t == 28000) lost = 39000;
    CHECK(!r.poll(t, lost, true));
  }
}

// What the grace lost is not counted, nor what the fresh stream loses in the 10 s after a reset of the USB port.
static void the_grace_on_a_computer() {
  CHECK(falls_on_a_computer(steady(2000, 0, kG), 600000) < 0);
  Losses l = steady(2000, 0, kG);
  for (int s = 0; s < 4; s++) l.push_back({kG + 500 + 1000 * s, 600});
  CHECK(falls_on_a_computer(l, 600000) < 0);
  l.push_back({kG + 4500, 25});
  CHECK(falls_on_a_computer(l, 600000) == kG + 5000);
  FP p(kComputer);
  p.watch_started(0);
  const int64_t reset = kG + 4000;
  for (int64_t t = 0; t < 600000; t += FP::kPollMs) {
    if (t == reset) p.port_reset(t);
    const int64_t bad_ms = std::min(t, reset + kG);
    CHECK(!(p.poll_due(t) && p.blocks_lost(t, 40e6, static_cast<uint64_t>(bad_ms / 2), 0.0, true)));
  }
}

// A link that loses 10 % and never has a stream for long: its port is reset, the app opens the adapter again after a
// wedge, or the user changes the channel. The seconds past each grace add up, and it falls back all the same. Where it
// stopped losing meanwhile, or the adapter is in another port, they do not.
static void a_link_that_loses_and_starts_over() {
  enum Way { Reset, Reopened, OtherChannel };
  const auto falls_at = [](Way way, int64_t every_ms, int64_t loses_until, bool other_port) -> int64_t {
    FP p(kComputer);
    p.adapter_opened("2:4");
    p.watch_begins(5658e6);
    p.watch_started(0);
    uint64_t lost = 0;
    for (int64_t t = 0; t < 600000; t += 50) {
      if (t < loses_until) lost += t % 100 ? 25 : 24;
      if (t && t % every_ms == 0) {
        if (way == Reset) {
          p.port_reset(t);
        } else {
          p.watch_ended();
          if (way == Reopened) p.adapter_opened(other_port ? std::to_string(t) : "2:4"), lost = 0;
          p.watch_begins(way == Reopened ? 5658e6 : 5658e6 + 37e6 * static_cast<double>(t / every_ms % 5));
          CHECK(p.rate_for(1) == 1);
          p.watch_started(t);
        }
      }
      if (p.poll_due(t) && p.blocks_lost(t, 40e6, lost, 0.0, true)) return t;
    }
    return -1;
  };
  for (const Way way : {Reset, Reopened, OtherChannel}) {
    // two seconds, or four, of each stream count
    const int64_t of_12 = falls_at(way, 12500, 600000, false), of_14 = falls_at(way, 14500, 600000, false);
    CHECK(of_12 >= 2 * 12500 + kG && of_12 <= 2 * 12500 + kG + 1500);
    CHECK(of_14 >= 14500 + kG && of_14 <= 14500 + kG + 1500);
    CHECK(falls_at(way, 14500, 14500, false) < 0);  // it loses nothing after the first
    CHECK(falls_at(way, 10500, 600000, false) < 0);  // (no stream has a second of its own past the grace)
  }
  CHECK(falls_at(Reopened, 14500, 600000, true) < 0);
}

// A link that cannot carry 40 MS/s: what it does to a watch.
struct Link {
  double lost_a_second;
  int64_t restart_every_ms;  // 0: it does not restart
};

// How long a watch begun at t0 (p.watch_started()) stays at 40 MS/s on it, up to for_ms (-1: longer).
static int64_t stays_at_40(FP &p, const Link &link, int64_t t0, int64_t for_ms = 60000) {
  static double lost = 0;  // (the receiver's count goes on from watch to watch)
  for (int64_t t = t0; t < t0 + for_ms; t += 50) {
    lost += link.lost_a_second / 20;
    if (link.restart_every_ms && t > t0 && (t - t0) % link.restart_every_ms == 0 && p.stream_restarted(t, 40e6))
      return t - t0;
    if (p.poll_due(t) && p.blocks_lost(t, 40e6, static_cast<uint64_t>(lost), 0.0, true)) return t - t0;
  }
  return -1;
}

static const Link kCannot[] = {{0, 300}, {30, 0}, {244, 0}, {1500, 0}, {100, 1500}};

static const Link kCarries = {1.5, 0};

// On a computer a new watch is at 40 MS/s again, and on a link that cannot carry it goes back to 20 after its 10 s of
// grace and at most 10 more. The second time in a row it stays there, over channels and scans, until the adapter is
// opened again; and then once more is enough. On a phone it stays at 20 at once.
static void a_new_watch_tries_40_again() {
  for (const Link &link : kCannot) {
    FP p(kComputer);
    p.adapter_opened("2:4");
    int64_t t = 1000;
    const auto watch = [&](int i) {  // another channel each time; how long it stayed at 40 (0: it began at 20)
      t += 100000;
      const int foretold = p.rate_for_new(1);
      p.watch_begins(5658e6 + 37e6 * (i % 2));
      const bool at_40 = p.rate_for(1) == 1;
      CHECK(at_40 == !p.active() && p.rate_for(1) == foretold);
      p.watch_started(t);
      const int64_t stayed = at_40 ? stays_at_40(p, link, t) : 0;
      CHECK(!at_40 || (stayed >= kG && stayed <= 2 * kG && p.active() && p.rate_for(1) == 2));
      CHECK(!at_40 || g_logged.find(i == 0 ? "until the next channel or scan" : "until the adapter is opened again") !=
                          std::string::npos);
      p.watch_ended();
      return stayed;
    };
    CHECK(watch(0) > 0 && watch(1) > 0);
    for (int i = 2; i < 20; i++) CHECK(watch(i) == 0);
    p.adapter_opened("2:4");
    CHECK(watch(20) > 0 && watch(21) == 0 && watch(22) == 0);
    p.watch_rate_set();
    CHECK(watch(0) > 0 && watch(1) > 0 && watch(2) == 0);
    p.adapter_opened("1:7");  // another port: as at the start
    CHECK(watch(0) > 0 && watch(1) > 0 && watch(2) == 0);
  }
  // it is no row where a watch in between held 40 MS/s for a minute; a shorter one says nothing
  for (const int64_t held : {59000, 61000}) {
    FP p(kComputer);
    int64_t t = 1000;
    const auto watch = [&](const Link &link, int64_t for_ms, double hz) {
      t += 100000;
      p.watch_begins(hz);
      if (p.active()) return int64_t{0};
      p.watch_started(t);
      return stays_at_40(p, link, t, for_ms);
    };
    CHECK(watch(kCannot[2], 60000, 5658e6) > 0);
    CHECK(watch(kCarries, held, 5695e6) == -1);
    CHECK(watch(kCannot[2], 60000, 5732e6) > 0);
    CHECK(watch(kCarries, held, 5769e6) == (held < FP::kHoldsMs ? 0 : -1));
  }
  FP p;
  p.watch_begins(5658e6);
  p.watch_started(0);
  CHECK(stays_at_40(p, kCannot[0], 0) >= kG);
  for (const double hz : {5658e6, 5695e6, 5658e6}) {
    p.watch_begins(hz);
    CHECK(p.active() && p.rate_for(1) == 2 && p.rate_for_new(1) == 2);
    p.watch_started(100000);
    p.watch_ended();  // (a scan)
  }
}

// ... and which watch is a new one: any but the one that fell back, begun again on its channel.
static void which_watch_is_new() {
  const double hz = 5658e6;
  const auto fallen = [&](FP &p) {
    p.watch_begins(hz);
    p.watch_started(0);
    CHECK(stays_at_40(p, kCannot[0], 0) >= kG && p.active());
    CHECK(p.rate_for(1) == 2 && p.rate_for_new(1) == 1 && p.rate_for_new(2) == 2);  // this one, and another
  };
  {  // the watch goes on at 20 MS/s for hours, by itself and through one setting after another
    FP p(kComputer);
    fallen(p);
    for (int64_t t = 20000; t < 4 * 3600000; t += FP::kPollMs) {
      if (t % 600000 == 0) {
        p.watch_begins(hz);
        CHECK(p.rate_for(1) == 2);
        p.watch_started(t);
      }
      CHECK(!(p.poll_due(t) && p.blocks_lost(t, 20e6, 0, 0.0, true)) && p.active());
    }
    // what is no watch of its own ends nothing either
    p.port_reset(5 * 3600000);
    p.watch_ended();
    CHECK(p.active());
    p.watch_begins(hz);  // the same channel, after a scan
    CHECK(!p.active() && p.rate_for(1) == 1);
  }
  {  // another channel: the nearest two are 1 MHz apart (A1 and B8)
    FP p(kComputer);
    fallen(p);
    p.watch_begins(hz + 1e6);
    CHECK(!p.active());
  }
  // A scan tunes to where it measured the signal, and a setting then to what the status had printed of that.
  for (double measured = 5333.1234e6; measured < 5950e6; measured += 1.23456789e6) {
    char printed[32];
    std::snprintf(printed, sizeof printed, "%.6g", measured / 1e6);
    FP p(kComputer);
    p.watch_begins(measured);
    p.watch_started(0);
    CHECK(stays_at_40(p, kCannot[0], 0) >= kG);
    for (int i = 0; i < 2; i++) {
      p.watch_begins(std::strtod(printed, nullptr) * 1e6);
      CHECK(p.active() && p.rate_for(1) == 2);
      p.watch_started(100000 * (i + 1));
    }
  }
  {  // HDZero on the same channel (always at 40 MS/s, it may not fall back)
    FP p(kComputer);
    fallen(p);
    p.watch_begins(hz, /*may_fall_back=*/false);
    CHECK(!p.active());
  }
  {  // a stream test in between, which is no new watch: the USB check has the fallback in its status
    FP p(kComputer);
    fallen(p);
    p.watch_ended();
    p.watch_started(30000, /*may_fall_back=*/false);
    CHECK(p.active());
    p.watch_begins(hz);
    CHECK(!p.active());
  }
}

// 40 MS/s that never streamed is held on a computer too: over new watches and reopens, until the rate is set anew. And
// a wedge at 20 MS/s after a fallback ends the falling back there as on a phone. (Either in the port where it was.)
static void what_a_new_watch_does_not_change() {
  FP p(kComputer);
  p.watch_begins(5658e6);
  p.watch_started(0);
  p.receiver_stopped(FP::Stopped::StreamFailing, true, 40e6);
  for (const double hz : {5658e6, 5695e6, 5732e6}) {
    p.adapter_opened();
    p.watch_begins(hz);
    CHECK(p.active() && p.rate_for(1) == 2);
    p.watch_started(1000);
    p.watch_ended();
  }
  p.watch_rate_set();
  CHECK(!p.active());
  p.watch_begins(5658e6);
  p.watch_started(100000);
  CHECK(stays_at_40(p, kCannot[0], 100000) >= kG);
  p.receiver_stopped(FP::Stopped::Wedged, true, 20e6);
  CHECK(p.disabled());
  p.adapter_opened();
  p.watch_begins(5695e6);
  p.watch_started(200000);
  CHECK(stays_at_40(p, kCannot[0], 200000) < 0 && stays_at_40(p, kCannot[3], 300000) < 0 && !p.active());
}

// In another port of the computer 40 MS/s is tried again whatever happened in the last one, as the Signal tab's row says
// it is. A phone knows no ports, and a name given all the same changes nothing there.
static void another_port_is_another_link() {
  for (const FallbackRule rule : {FallbackRule::Phone, kComputer}) {
    const bool computer = rule == kComputer;
    FP p(rule);
    p.adapter_opened("2:4");
    p.watch_begins(5658e6);
    p.watch_started(0);
    p.receiver_stopped(FP::Stopped::StreamFailing, true, 40e6);
    p.adapter_opened("2:4");
    p.watch_begins(5658e6);
    CHECK(p.active());
    p.adapter_opened("2:3.1");
    p.watch_begins(5658e6);
    CHECK(p.active() == !computer && p.rate_for(1) == (computer ? 1 : 2));
    if (!computer) p.watch_rate_set();
    p.watch_started(100000);
    CHECK(stays_at_40(p, kCannot[0], 100000) >= kG);
    p.receiver_stopped(FP::Stopped::Wedged, true, 20e6);
    p.adapter_opened("2:3.1");
    CHECK(p.disabled());
    p.adapter_opened("2:4");
    CHECK(p.disabled() == !computer);
    p.watch_begins(5658e6);
    p.watch_started(200000);
    CHECK((stays_at_40(p, kCannot[0], 200000) >= kG) == computer);
  }
}

int main() {
  if (!quiet("KP_FALLBACK_TESTS_LOG")) return 2;
  set_log_sink([](LogLevel, const char *line) { g_logged = line; });
  the_phones_watches();
  the_policy_and_its_watches();
  one_spell_is_let_pass();
  a_second_spell_falls_back();
  the_grace_remembers();
  heavy_is_no_spell();
  loss_kept_up();
  lost_without_a_picture();
  a_computers_watches();
  loss_kept_up_on_a_computer();
  bad_seconds_on_a_computer();
  a_pause_on_a_computer();
  bursts_on_a_computer();
  the_grace_on_a_computer();
  a_link_that_loses_and_starts_over();
  a_new_watch_tries_40_again();
  which_watch_is_new();
  what_a_new_watch_does_not_change();
  another_port_is_another_link();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
