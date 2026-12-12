// kp_fallback_tests: the lost-blocks rule of the fallback from 40 to 20 MS/s that lets one spell pass
// (LostBlocksRule in radio/fallback_policy.h) beside the rule as it was, on the losses of the phones' own watches
// as their logs have them (ctest: "fallback"), and FallbackPolicy itself on the same polls: when it falls back, and
// what its log line says the rule made of that. Plain checks, as in radio_tests.cpp; a failed one prints its line
// on stdout, and the policy's log lines (stderr) are shown only with KP_FALLBACK_TESTS_LOG set. It prints when
// each rule falls back in each watch.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "fallback_policy.h"
#include "log.h"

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

// When each rule falls back on these losses, polled as the radio polls them (-1: not by end_ms).
struct Falls {
  int64_t was = -1;   // the rule as it was: kDrops blocks within the window past the grace, however they came
  int64_t rule = -1;  // LostBlocksRule
  bool made_one = false;  // LostBlocksRule fell back at a poll where the rule as it was would not have
  int64_t policy = -1;    // FallbackPolicy itself, given the same polls
  bool said_kept_up = false;  // ... and what its log line said LostBlocksRule made of that fallback
};

static std::string g_logged;  // FallbackPolicy's last log line

// FallbackPolicy on these losses, as the radio feeds it in a watch at 40 MS/s that may fall back: when it falls
// back, and how its line about that ends.
static void policy_falls(const Losses &l, int64_t end_ms, Falls &f) {
  FP p;
  p.watch_started(0);
  for (int64_t t = 0; t <= end_ms + FP::kPollMs; t += FP::kPollMs) {
    g_logged.clear();
    if (!p.poll_due(t) || !p.blocks_lost(t, 40e6, lost_by(l, t), 0.0)) continue;
    f.policy = t;
    f.said_kept_up = g_logged.find("(kept up: a spell after another, or a heavy one)") != std::string::npos;
    CHECK(p.active() && g_logged.find("radio: 40 MS/s lost ") == 0);
    CHECK(f.said_kept_up || g_logged.find("(one spell, which LostBlocksRule would let pass)") != std::string::npos);
    return;
  }
  CHECK(!p.active());
}

static Falls falls(const Losses &l, int64_t end_ms) {
  Falls f;
  Rule rule;
  std::deque<std::pair<int64_t, uint64_t>> marks;  // FallbackPolicy::blocks_lost's, as it counts them
  for (int64_t t = 0; t <= end_ms + FP::kPollMs; t += FP::kPollMs) {
    const uint64_t total = lost_by(l, t);
    marks.push_back({t, total});
    while (t - marks.front().first > FP::kWindowMs) marks.pop_front();
    bool was = false;
    if (t >= FP::kGraceMs) {
      for (const auto &m : marks)
        if (m.first >= FP::kGraceMs) {
          was = total - m.second >= static_cast<uint64_t>(FP::kDrops);
          break;
        }
    }
    if (was && f.was < 0) f.was = t;
    if (f.rule < 0 && rule.poll(t, total, t >= FP::kGraceMs)) {
      f.rule = t;
      f.made_one = !was;
    }
  }
  // FallbackPolicy goes by the rule as it was: it falls back at the poll where the copy of that rule above does.
  // LostBlocksRule is fed beside it and heard in its line: kept up where the rule falls back at that very poll,
  // one spell where it does not.
  policy_falls(l, end_ms, f);
  CHECK(f.policy == f.was);
  CHECK(f.policy < 0 || f.said_kept_up == (f.rule == f.was));
  return f;
}

// ------------------------------------------------------------------------- the phones' watches

// A watch at 40 MS/s from a phone's log: every go of lost blocks until the app fell back or the watch ended. The
// times are the log's (the stream's own lines and the decoder's re-phases); the sizes are the stream's counts
// where it logged them, and else what the re-phase says (a hole of N banks moves the line grid by N x 204.8 us,
// which names N up to a multiple of 9 on NTSC) with the status line's totals every 5 s to settle it.
struct Watch {
  const char *name;
  Losses lost;
  int64_t fell_ms;  // when the app fell back, by its log (-1: it did not)
  int64_t end_ms;   // how far the log goes at 40 MS/s
  bool kept_up;     // what LostBlocksRule is to make of it: falls back where the app did, or lets it pass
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
  };
  // Pixel 8 Pro, k40f2's third open: the stream fell apart 7.5 s in and lost 18,879 blocks in 10 s. That watch
  // could not fall back (the falling back had been given up in that run of the app), so its log goes on.
  Watch apart = {"Pixel 8 Pro px-usb-a-k40f2 (3)", {}, -1, 17500, true};
  for (int64_t t = 7600; t <= 17400; t += 200) apart.lost.push_back({t, 378});
  w.push_back(apart);
  return w;
}

static void the_phones_watches() {
  const auto at = [](int64_t ms, const char *never) {
    char b[24];
    if (ms < 0) return std::string(never);
    std::snprintf(b, sizeof b, "%.1f s", ms / 1000.0);
    return std::string(b);
  };
  std::printf("%-32s %-14s %-12s %-15s %s\n", "watch (fell back at)", "the app's log", "as it was", "LostBlocksRule",
              "FallbackPolicy, and its line");
  for (const Watch &w : watches()) {
    const Falls f = falls(w.lost, w.end_ms);
    std::printf("%-32s %-14s %-12s %-15s %s (%s)\n", w.name, at(w.fell_ms, "could not").c_str(),
                at(f.was, "not").c_str(), at(f.rule, "lets it pass").c_str(), at(f.policy, "not").c_str(),
                f.said_kept_up ? "kept up" : "one spell");
    // the losses as written down here make the rule as it was fall back where the app did, to a poll
    if (w.fell_ms >= 0) CHECK(f.was >= w.fell_ms - 250 && f.was <= w.fell_ms + 250);
    CHECK(f.was >= 0 && !f.made_one);
    CHECK(w.kept_up ? f.rule == f.was : f.rule < 0);
    // ... and FallbackPolicy does, with the line a phone's log is to be read by
    CHECK(f.policy == f.was && f.said_kept_up == w.kept_up);
  }
}

// ------------------------------------------------------------------------- the rule, case by case

static const int64_t kG = FP::kGraceMs;

static void one_spell_is_let_pass() {
  // at one go, whatever its size short of kHeavy; and over a few polls
  for (const unsigned n : {10u, 13u, 29u, 40u, 99u}) {
    const Falls f = falls({{kG + 20000, n}}, kG + 90000);
    CHECK(f.was == kG + 20000 && f.rule < 0);
  }
  const Falls f = falls({{kG + 20000, 6}, {kG + 20200, 6}, {kG + 20400, 6}, {kG + 20800, 6}}, kG + 90000);
  CHECK(f.was == kG + 20200 && f.rule < 0);
  // fewer than kDrops in the window is no spell at all, as it was not
  const Falls g = falls({{kG + 20000, 9}, {kG + 25400, 9}, {kG + 30800, 9}}, kG + 90000);
  CHECK(g.was < 0 && g.rule < 0);
}

static void a_second_spell_falls_back() {
  for (const int64_t apart : {int64_t{1200}, int64_t{2000}, int64_t{12000}, int64_t{28400}, Rule::kAgainMs}) {
    const Falls f = falls({{kG + 20000, 12}, {kG + 20000 + apart, 12}}, kG + 90000);
    CHECK(f.was == kG + 20000 && f.rule == kG + 20000 + apart);
  }
  // further apart than kAgainMs each is alone; a third within it of the second is not
  const Falls f = falls({{kG + 20000, 12}, {kG + 20200 + Rule::kAgainMs, 12}}, kG + 150000);
  CHECK(f.rule < 0);
  const Falls g = falls({{kG + 20000, 12}, {kG + 20200 + Rule::kAgainMs, 12}, {kG + 75000, 12}}, kG + 150000);
  CHECK(g.rule == kG + 75000);
  // what is lost within kSpellMs of a spell's being noted is that spell
  const Falls h = falls({{kG + 20000, 12}, {kG + 20000 + Rule::kSpellMs, 40}}, kG + 90000);
  CHECK(h.rule < 0);
}

// The grace does not act on a spell, but it remembers one (an LG G7 has one in its first 10 s every time).
static void the_grace_remembers() {
  const Falls f = falls({{3000, 12}, {kG + 5000, 12}}, kG + 90000);
  CHECK(f.was == kG + 5000 && f.rule == kG + 5000);
  const Falls g = falls({{3000, 12}, {6000, 30}, {9000, 12}}, kG + 90000);  // all of it in the grace
  CHECK(g.was < 0 && g.rule < 0);
  // what the grace lost does not make up the blocks of a spell that falls back: 6 in it and 6 past it are a
  // spell to remember, no more
  const Falls h = falls({{3000, 12}, {kG - 400, 6}, {kG + 400, 6}}, kG + 90000);
  CHECK(h.was < 0 && h.rule < 0);
  const Falls i = falls({{3000, 12}, {kG - 400, 6}, {kG + 400, 6}, {kG + 3000, 10}}, kG + 90000);
  CHECK(i.was == kG + 3000 && i.rule == kG + 3000);
}

static void heavy_is_no_spell() {
  CHECK(falls({{kG + 20000, Rule::kHeavy}}, kG + 90000).rule == kG + 20000);
  CHECK(falls({{kG + 20000, 60}, {kG + 20400, 40}}, kG + 90000).rule == kG + 20400);
  CHECK(falls({{kG + 20000, 60}, {kG + 25400, 40}}, kG + 90000).rule == kG + 25400);  // (a second spell)
  CHECK(falls({{kG + 20000, 60}, {kG + 20400, 39}}, kG + 90000).rule < 0);
  // what the grace lost is not weighed: a thousand in it and nothing after falls back by neither rule
  const Falls f = falls({{kG - 1000, 1000}}, kG + 90000);
  CHECK(f.was < 0 && f.rule < 0);
}

// Loss that is kept up falls back by both, and by this rule not much later: a link that loses a block every 0.5 s,
// 7 a second (kp_sim's KP_SIM_DROP_EVERY=700), 50 a second, 2000 a second (a throttled Pixel 8 Pro), from the start
// of the watch and from a minute in.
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
      const Falls f = falls(l, from + 30000);
      CHECK(f.was >= 0 && f.rule >= f.was && !f.made_one);
      // one spell's worth of blocks and kSpellMs more, at the most
      CHECK(f.rule - f.was <= FP::kDrops * 1000 / a_second + Rule::kSpellMs + 2 * FP::kPollMs);
    }
  }
}

// Whatever is lost: this rule falls back only at a poll where the rule as it was would have, so never where that
// one did not, and never sooner.
static void never_makes_a_fallback() {
  std::mt19937 rng(40);
  unsigned was = 0, rule = 0;
  for (int round = 0; round < 3000; round++) {
    Losses l;
    int64_t t = static_cast<int64_t>(rng() % 20000);
    const unsigned most = 1 + rng() % (round % 3 == 0 ? 150 : 14);
    while (t < 150000) {
      l.push_back({t, 1 + static_cast<unsigned>(rng() % most)});
      t += 1 + static_cast<int64_t>(rng() % (round % 2 ? 30000 : 3000));
    }
    const Falls f = falls(l, 150000);
    CHECK(!f.made_one && (f.rule < 0 || (f.was >= 0 && f.rule >= f.was)));
    was += f.was >= 0;
    rule += f.rule >= 0;
  }
  CHECK(rule <= was && rule > 0);
  std::printf("3000 watches of random losses: the rule as it was falls back in %u, LostBlocksRule in %u\n", was, rule);
}

// What FallbackPolicy does with the rule besides polling it: a spell of the grace is remembered into the watch,
// each watch begins with nothing noted, and a watch that may not fall back does not, whatever it loses.
static void the_policy_and_its_watches() {
  const int64_t g = FP::kGraceMs;
  const auto lose = [](FP &p, int64_t t0, int64_t t1, uint64_t total) {  // polls of that count; true: it fell back
    for (int64_t t = t0; t <= t1; t += FP::kPollMs) {
      g_logged.clear();
      if (p.poll_due(t) && p.blocks_lost(t, 40e6, total, 0.0)) return true;
    }
    return false;
  };
  const auto said_kept_up = [] { return g_logged.find("(kept up: ") != std::string::npos; };
  // a spell in the grace, then one past it: the line says kept up
  {
    FP p;
    p.watch_started(0);
    CHECK(!lose(p, 0, 3000, 0) && !lose(p, 3200, g + 4800, 12));
    CHECK(lose(p, g + 5000, g + 6000, 24) && said_kept_up());
  }
  // the same spell past the grace in the watch after one that had a spell (begun with and without the first
  // one's end): the new watch has none noted, so the line says one spell
  for (const bool ended : {true, false}) {
    FP p;
    p.watch_started(0);
    CHECK(!lose(p, 0, 1000, 0) && !lose(p, 1200, g - 200, 30));
    if (ended) p.watch_ended();
    p.watch_started(g);
    CHECK(!lose(p, g, 2 * g + 4800, 30));
    CHECK(lose(p, 2 * g + 5000, 2 * g + 6000, 42) && !said_kept_up());
  }
  // a watch that may not fall back (HDZero's) does not, whatever it loses; the watch after it begins with nothing
  // noted
  {
    FP p;
    p.watch_started(0, false);
    CHECK(!lose(p, 0, 3000, 0) && !lose(p, 3200, g + 60000, 500) && !p.active());
    p.watch_started(g + 60000);
    CHECK(!lose(p, g + 60000, 2 * g + 64800, 500));
    CHECK(lose(p, 2 * g + 65000, 2 * g + 66000, 512) && !said_kept_up());
  }
}

int main() {
  if (!std::getenv("KP_FALLBACK_TESTS_LOG") && !std::freopen("/dev/null", "w", stderr)) return 2;
  set_log_sink([](LogLevel, const char *line) { g_logged = line; });
  the_phones_watches();
  the_policy_and_its_watches();
  one_spell_is_let_pass();
  a_second_spell_falls_back();
  the_grace_remembers();
  heavy_is_no_spell();
  loss_kept_up();
  never_makes_a_fallback();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
