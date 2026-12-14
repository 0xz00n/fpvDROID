// kp_placement_tests: where the radio's threads run, the rules that need no phone, and the stream thread's account of
// what it costs (ctest: "placement"). Plain checks, as in radio_tests.cpp. A thread kept on its cores is tested
// twice: its rule against a phone made of masks, and the keeper itself on a thread of the machine the test runs on.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "thread_placement.h"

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

using Cores = std::vector<int>;

// The cores KP_STREAM_CPUS can name, on the chips at hand.
static void cores_by_name() {
  // a Pixel 8 Pro: four little cores, four middle ones, one prime core
  const std::vector<long> pixel = {250, 250, 250, 250, 891, 891, 891, 891, 1024};
  CHECK(cores_named(pixel, "fast") == Cores({4, 5, 6, 7, 8}));
  CHECK(cores_named(pixel, "fastest") == Cores({8}));
  CHECK(cores_named(pixel, "others") == Cores({4, 5, 6, 7}));
  CHECK(cores_named(pixel, "slow") == Cores({0, 1, 2, 3}));
  // an LG G7: four slow cores and four fast ones alike, so no fastest, and the others are the fast ones
  const std::vector<long> g7 = {1766400, 1766400, 1766400, 1766400, 2803200, 2803200, 2803200, 2803200};
  CHECK(cores_named(g7, "fast") == Cores({4, 5, 6, 7}));
  CHECK(cores_named(g7, "fastest").empty());
  CHECK(cores_named(g7, "others") == Cores({4, 5, 6, 7}));
  CHECK(cores_named(g7, "slow") == Cores({0, 1, 2, 3}));
  // the fastest core need not be the last
  CHECK(cores_named({1024, 600, 600, 300, 300}, "fastest") == Cores({0}));
  CHECK(cores_named({1024, 600, 600, 300, 300}, "others") == Cores({1, 2}));
  CHECK(cores_named({1024, 600, 600, 300, 300}, "slow") == Cores({3, 4}));
  // cores all alike, one fast core only, nothing readable: none, whatever the name
  for (const char *name : {"fast", "fastest", "others", "slow"}) {
    CHECK(cores_named({1024, 1024, 1024, 1024}, name).empty());
    CHECK(cores_named({300, 300, 300, 1024}, name).empty());
    CHECK(cores_named({}, name).empty());
    CHECK(cores_named({-1, -1, -1, -1}, name).empty());
  }
  // and no cores by any other name: the thread is left to the OS
  for (const char *name : {"", "0", "1", "all", "Fast", "fast ", "4,5,6,7"}) CHECK(cores_named(pixel, name).empty());
}

// The phone's side of a kept thread: the group of cores (cpuset) the app is in, and each thread's mask, as a kernel
// before 6.2 has them; remembers: as one from 6.2 on, which keeps the mask a thread last asked for and was given,
// and at a move gives the thread those of its cores the new group has. A thread starts with the group's cores.
struct Phone {
  Cores group;
  std::vector<Cores> mask, own;  // own: what the thread last asked for and got (none: nothing yet)
  bool remembers = false;
  int asks = 0;
  Phone(Cores cores, int threads) : group(cores), mask(threads, cores), own(threads) {}
  static Cores both(const Cores &a, const Cores &b) {
    Cores out;
    std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
    return out;
  }
  // Android moves the app to another group: every thread gets that group's whole list, whatever it had asked for
  // (a kernel that remembers: its own cores of that group, if there are any)
  void move(const Cores &cores) {
    group = cores;
    for (size_t t = 0; t < mask.size(); t++) {
      const Cores kept = remembers ? both(own[t], cores) : Cores();
      mask[t] = kept.empty() ? cores : kept;
    }
  }
  // a thread asks for cores: it gets those of them the group has; none of them: refused, its mask as it was
  bool ask(int thread, const Cores &want) {
    asks++;
    const Cores got = both(want, group);
    if (got.empty()) return false;
    mask[thread] = got, own[thread] = want;
    return true;
  }
  KeepRule::Look look(KeepRule &rule, int thread = 0) {
    return rule.look(mask[thread], [this, thread](const Cores &want) { return ask(thread, want); });
  }
  // `seconds` looks, a second apart, at which nothing may be asked or said
  bool quiet(KeepRule &rule, int seconds, int thread = 0) {
    const int before = asks;
    for (int i = 0; i < seconds; i++)
      if (look(rule, thread) != KeepRule::Look::Nothing) return false;
    return asks == before;
  }
};

using Look = KeepRule::Look;
static const std::vector<long> kPixel = {250, 250, 250, 250, 891, 891, 891, 891, 1024};
static const std::vector<long> kG7 = {1766400, 1766400, 1766400, 1766400, 2803200, 2803200, 2803200, 2803200};
static const Cores kPixelAll = {0, 1, 2, 3, 4, 5, 6, 7, 8}, kG7All = {0, 1, 2, 3, 4, 5, 6, 7}, kSlow = {0, 1, 2, 3};

// A trip out of the app and back within the 30 s the adapter stays open: the threads are the same ones after it,
// and the mask they asked for at their start is gone twice over.
static void a_trip_out_of_the_app() {
  for (const bool pixel : {true, false}) {
    const Cores all = pixel ? kPixelAll : kG7All, fast = cores_named(pixel ? kPixel : kG7, "fast");
    Phone phone(all, 1);  // the app in front
    KeepRule rule(fast);
    CHECK(phone.look(rule) == Look::First);
    CHECK(phone.mask[0] == fast);
    CHECK(phone.quiet(rule, 60));
    phone.move(kSlow);  // Home: the background group, which has none of the fast cores
    CHECK(phone.look(rule) == Look::Refused);
    CHECK(phone.mask[0] == kSlow);
    CHECK(phone.quiet(rule, 29));  // asked once, not every second of the trip
    phone.move(all);  // back in front
    CHECK(phone.mask[0] == all);  // which is how the thread would run for the rest of the session
    CHECK(phone.look(rule) == Look::PutBack);
    CHECK(phone.mask[0] == fast);
    CHECK(phone.quiet(rule, 60));
    // a move between two groups with the same cores (Android 13's top-app to foreground and back, while the app
    // stays in front: unlocking, the recents) takes the mask off as well
    phone.move(all);
    CHECK(phone.look(rule) == Look::PutBack);
    CHECK(phone.mask[0] == fast);
    CHECK(phone.asks == 4);
  }
}

// The same trip on a kernel that remembers a thread's own mask (Linux from 6.2 on): the kernel gives the cores back
// itself at the return. Nothing more is asked, and the thread still says that it lost its cores and has them again,
// if it looked while they were gone.
static void a_trip_on_a_kernel_that_remembers() {
  const Cores fast = cores_named(kPixel, "fast");
  Phone phone(kPixelAll, 1);
  phone.remembers = true;
  KeepRule rule(fast);
  CHECK(phone.look(rule) == Look::First);
  phone.move(kSlow);
  CHECK(phone.mask[0] == kSlow);
  CHECK(phone.look(rule) == Look::Refused);
  CHECK(phone.quiet(rule, 10));
  phone.move(kPixelAll);
  CHECK(phone.mask[0] == fast);  // (the kernel's doing)
  CHECK(phone.look(rule) == Look::PutBack);
  CHECK(phone.asks == 2);
  CHECK(phone.quiet(rule, 10));
  // a trip shorter than a second, between two looks: nothing was lost that the thread could see
  phone.move(kSlow);
  phone.move(kPixelAll);
  CHECK(phone.quiet(rule, 10));
  // and a move between two groups with the same cores leaves the mask alone there
  phone.move(kPixelAll);
  CHECK(phone.mask[0] == fast && phone.quiet(rule, 10));
}

// The adapter opened while the app is not in front (the phone locked, another app over it): the first ask is
// refused, and the thread gets its cores when the app comes to the front.
static void opened_while_not_in_front() {
  const Cores fast = cores_named(kG7, "fast");
  Phone phone(kSlow, 1);
  KeepRule rule(fast);
  CHECK(phone.look(rule) == Look::Refused);
  CHECK(phone.mask[0] == kSlow);
  CHECK(phone.quiet(rule, 10));
  phone.move(kG7All);
  CHECK(phone.look(rule) == Look::PutBack);
  CHECK(phone.mask[0] == fast);
  CHECK(phone.asks == 2);
}

// Masks with fewer cores than were asked for are not the OS taking the mask off, and nothing is asked: a group
// that lacks one of the fast cores, cores the kernel has set aside for a while, and both in the background.
static void fewer_cores_than_wanted() {
  const Cores fast = cores_named(kG7, "fast");
  Phone phone({0, 1, 2, 3, 4, 5, 6}, 1);  // a foreground group without the last core
  KeepRule rule(fast);
  CHECK(phone.look(rule) == Look::First);
  CHECK(phone.mask[0] == Cores({4, 5, 6}));
  CHECK(phone.quiet(rule, 60));  // (held against the wanted mask this would ask, and count, every second)
  phone.move(kG7All);
  CHECK(phone.look(rule) == Look::PutBack);
  CHECK(phone.mask[0] == fast);
  phone.mask[0] = {4, 5};  // cores 6 and 7 set aside: the mask the kernel reports goes without them
  CHECK(phone.quiet(rule, 5));
  phone.mask[0] = fast;
  CHECK(phone.quiet(rule, 5));
  // in the background the same comes as a new mask each time: asked again, refused again, said once
  phone.move(kSlow);
  CHECK(phone.look(rule) == Look::Refused);
  phone.mask[0] = {0, 1};
  const int before = phone.asks;
  CHECK(phone.look(rule) == Look::Nothing);
  CHECK(phone.asks == before + 1);
  CHECK(phone.quiet(rule, 5));
  phone.move(kG7All);
  CHECK(phone.look(rule) == Look::PutBack);
  // and a mask that cannot be read is nothing to go by
  phone.mask[0] = {};
  CHECK(phone.quiet(rule, 5));
}

// HDZero's front-end thread's pin (PinRule), a look every 0.1 s: on the fastest core while that core may run at its
// full clock, off it at the first look that finds the clock held back, back on once the clock has been whole for
// kBackLooks looks in a row; the debug switch forces it either way, and where no core is faster than the others there
// is no pin. The clocks are a Pixel 8 Pro's cpu8: 2914 MHz at the top, 2850, 2687 and 1885 as heat takes it down.
static void the_front_ends_pin() {
  const auto share = [](double mhz) { return mhz / 2914; };
  const auto looks = [](PinRule r, int n, int mode, bool alone, double allowed) {
    for (int i = 0; i < n; i++) r = r.after(mode, alone, allowed);
    return r;
  };
  const int kBack = PinRule::kBackLooks;
  // a watch begun on a cool phone: pinned with its first look, and for as long as the clock is whole
  PinRule r = PinRule().after(-1, true, share(2914));
  CHECK(r.pinned);
  CHECK(looks(r, 1000, -1, true, share(2914)).pinned);
  CHECK(looks(r, 1000, -1, true, share(2850)).pinned);  // a step down the core's table, 2 %: still whole
  CHECK(PinRule::kFull > share(2687) && PinRule::kFull <= share(2850));
  // the clock held back (the runs that lost the picture were at 1885 to 2363): off at that look
  r = r.after(-1, true, share(1885));
  CHECK(!r.pinned);
  CHECK(!looks(PinRule().after(-1, true, 1), 1, -1, true, share(2687)).pinned);  // 8 % down is enough
  // whole again: not before kBackLooks looks in a row
  CHECK(!looks(r, kBack - 1, -1, true, share(2914)).pinned);
  CHECK(looks(r, kBack, -1, true, share(2914)).pinned);
  // a clock that comes and goes (a second whole, a look held back) never brings the pin back; nor does it flap
  PinRule edge = r;
  int changes = 0;
  for (int i = 0; i < 3000; i++) {
    const PinRule next = edge.after(-1, true, i % 11 == 10 ? share(2687) : share(2914));
    changes += next.pinned != edge.pinned;
    edge = next;
  }
  CHECK(!edge.pinned && changes == 0);
  // ... and one that is whole five seconds in six changes the pin once each way in those six
  edge = r, changes = 0;
  for (int i = 0; i < 3000; i++) {
    const PinRule next = edge.after(-1, true, i % 60 >= 50 ? share(2687) : share(2914));
    changes += next.pinned != edge.pinned;
    edge = next;
  }
  CHECK(changes >= 98 && changes <= 100);
  // a watch begun on a warm phone: not pinned until the clock has been whole that long
  r = PinRule().after(-1, true, share(1885));
  CHECK(!r.pinned && !looks(r, kBack - 1, -1, true, 1).pinned && looks(r, kBack, -1, true, 1).pinned);
  // a clock that cannot be read counts as whole (the caller gives 1), as before there was this rule
  CHECK(PinRule().after(-1, true, 1).pinned);
  // no core faster than the others: never by itself
  CHECK(!looks(PinRule(), 100, -1, false, 1).pinned);
  // forced: always, whatever the clock or the cores; never, likewise; and back to the rule, the first look decides
  CHECK(looks(PinRule(), 3, 1, true, share(1885)).pinned && looks(PinRule(), 3, 1, false, share(1885)).pinned);
  CHECK(!looks(PinRule(), 3, 0, true, 1).pinned && !looks(looks(PinRule(), 3, 1, true, 1), 1, 0, true, 1).pinned);
  CHECK(looks(looks(PinRule(), 3, 0, true, 1), 1, -1, true, 1).pinned);
  CHECK(!looks(looks(PinRule(), 3, 1, true, 1), 1, -1, true, share(1885)).pinned);
}

// HDZero's front end on a Pixel 8 Pro: kept on the fast cores, then pinned to the fastest by its own rule. The
// keeper leaves the pin alone; when the rule lets go of the pin, a new keeper starts and nothing counts as put back.
static void a_thread_pinned_on_purpose() {
  const Cores fast = cores_named(kPixel, "fast");
  Phone phone(kPixelAll, 1);
  KeepRule rule(fast);
  CHECK(phone.look(rule) == Look::First);
  for (int core : fast) {
    phone.mask[0] = {core};
    CHECK(phone.quiet(rule, 5));
    CHECK(phone.mask[0] == Cores({core}));
  }
  phone.mask[0] = kPixelAll;  // the pin undone by its owner (any_core)
  KeepRule again(fast);
  CHECK(phone.look(again) == Look::First);
  CHECK(phone.mask[0] == fast);
}

// Threads left to the OS are never asked for, whatever Android does with them: KP_FAST_CPUS=0, a phone whose
// cores are alike, the stream thread without KP_STREAM_CPUS or with a name that means no core on this phone.
static void left_to_the_os() {
  const std::vector<long> alike = {1024, 1024, 1024, 1024};
  KeepRule off, none(cores_named(alike, "fast")), unnamed(cores_named(kPixel, "")),
      no_fastest(cores_named(kG7, "fastest"));
  for (KeepRule *rule : {&off, &none, &unnamed, &no_fastest}) {
    Phone phone(kG7All, 1);
    CHECK(phone.quiet(*rule, 3));
    phone.move(kSlow);
    CHECK(phone.quiet(*rule, 3));
    phone.move(kG7All);
    CHECK(phone.quiet(*rule, 3));
    phone.mask[0] = {2};  // somebody's pin
    CHECK(phone.quiet(*rule, 3));
    CHECK(phone.mask[0] == Cores({2}) && phone.asks == 0);
  }
}

// The stream thread placed by KP_STREAM_CPUS beside a processing thread, on a Pixel 8 Pro: each has its own cores
// back after a trip, and neither's keeper has touched the other thread.
static void the_stream_thread_beside() {
  for (const char *name : {"fast", "fastest", "others"}) {
    const Cores fast = cores_named(kPixel, "fast"), named = cores_named(kPixel, name);
    Phone phone(kPixelAll, 2);  // thread 0: the DSP thread; thread 1: the stream thread
    KeepRule dsp(fast), stream(named);
    CHECK(phone.look(dsp, 0) == Look::First && phone.look(stream, 1) == Look::First);
    CHECK(phone.mask[0] == fast && phone.mask[1] == named);
    CHECK(phone.quiet(dsp, 10, 0) && phone.quiet(stream, 10, 1));
    phone.move(kSlow);
    CHECK(phone.look(dsp, 0) == Look::Refused && phone.look(stream, 1) == Look::Refused);
    phone.move(kPixelAll);
    CHECK(phone.look(dsp, 0) == Look::PutBack);
    CHECK(phone.mask[0] == fast && phone.mask[1] == kPixelAll);  // (the stream thread has not looked yet)
    CHECK(phone.look(stream, 1) == Look::PutBack);
    CHECK(phone.mask[0] == fast && phone.mask[1] == named);
    CHECK(phone.quiet(dsp, 10, 0) && phone.quiet(stream, 10, 1));
  }
  // cores in any order, or named twice: the same rule
  CHECK(KeepRule({7, 4, 4, 5}).wanted() == Cores({4, 5, 7}));
}

// The stream thread's part of the status line, from its looks (a Pixel 8 Pro's at 40 MS/s, as in
// docs/development.md) and the receiver's counts: nothing until two looks of one thread are a stretch apart.
static void the_stream_threads_account() {
  const auto cost = [](double user_s, double kernel_s, uint64_t sleeps, uint64_t taken_off, long khz) {
    ThreadCost c;
    c.user_s = user_s, c.kernel_s = kernel_s, c.sleeps = sleeps, c.taken_off = taken_off, c.cpu = 8, c.khz = khz;
    return c;
  };
  StreamAccount a;
  CHECK(a.line({}).empty());
  a.note(cost(1.0, 4.0, 1000, 50, 2914000), 10.0, 10000);
  CHECK(a.line({10000, 30000, 0, 0}).empty());  // the first look of the thread: nothing to hold it against
  int s = 0;
  for (const long khz : {2600000L, 2700000L, 2760000L, 2680000L}) {  // a look a second: between two lines, only
    s++;                                                              // their clocks count
    a.note(cost(1.0 + 0.05 * s, 4.0, 1000, 50, khz), 10.0 + s, 11000);
  }
  a.note(cost(1.25, 7.4, 4200, 160, 2660000), 15.0, 15000);
  CHECK(a.line({15000, 41850, 0, 0}) ==
        ", usb thread 73% (kernel 68%) on cpu8 at 2.68 GHz, per block 0.64 sleeps 2.37 polls, taken off 22/s");
  // WSDR_TIMES=1: the reader's two times as well
  a.note(cost(1.5, 10.8, 7400, 270, 2680000), 20.0, 20000);
  CHECK(a.line({20000, 53700, 510000000, 225150000}) ==
        ", usb thread 73% (kernel 68%) on cpu8 at 2.68 GHz, per block 0.64 sleeps 2.37 polls, taken off 22/s, a "
        "resubmit 20.4 us, a pass 19.0 us");
  // no new look since the line before, or one too soon after it: nothing
  CHECK(a.line({21000, 56000, 0, 0}).empty());
  a.note(cost(1.6, 11.0, 7500, 280, 2680000), 20.4, 21000);
  CHECK(a.line({22000, 58000, 0, 0}).empty());
  // a new open's thread: nothing until its second look, which is held against its first
  a.restart();
  a.note(cost(0.01, 0.02, 10, 1, 2914000), 30.0, 100);
  CHECK(a.line({100, 240, 0, 0}).empty());
  a.note(cost(0.26, 0.72, 1610, 21, 2914000), 31.0, 2600);
  CHECK(a.line({2600, 6240, 0, 0}) ==
        ", usb thread 95% (kernel 70%) on cpu8 at 2.91 GHz, per block 0.64 sleeps 2.40 polls, taken off 20/s");
}

#if defined(__linux__)
static Cores mask_now() {
  cpu_set_t set;
  CPU_ZERO(&set);
  Cores out;
  if (sched_getaffinity(0, sizeof set, &set) != 0) return out;
  for (int c = 0; c < CPU_SETSIZE; c++)
    if (CPU_ISSET(c, &set)) out.push_back(c);
  return out;
}
static bool set_mask(int tid, const Cores &cores) {
  cpu_set_t set;
  CPU_ZERO(&set);
  for (int c : cores) CPU_SET(c, &set);
  return sched_setaffinity(tid, sizeof set, &set) == 0;
}

// The keeper itself on a thread of this machine, with another thread playing Android: it gives the kept thread
// all the cores again, as a move between cpusets does. (Skipped where the test has fewer than three cores: it keeps
// the thread on two, and with two to run on those are all there are, so nothing could be taken off it.)
static void on_a_real_thread() {
  std::thread([] {
    const Cores all = mask_now();
    if (all.size() < 3) {
      std::printf("on_a_real_thread: skipped, %zu core(s) to run on\n", all.size());
      return;
    }
    const int tid = static_cast<int>(gettid());
    const Cores two = {all[0], all[1]}, one = {all[1]};
    const auto android = [&] { std::thread([&] { CHECK(set_mask(tid, all)); }).join(); };
    CoreKeeper keeper("test", two, "two of this machine's");
    CHECK(mask_now() == two);
    CHECK(!keeper.look());
    for (int trip = 0; trip < 3; trip++) {
      android();
      CHECK(mask_now() == all);
      CHECK(keeper.look());  // put back, and said to be
      CHECK(mask_now() == two);
      CHECK(!keeper.look());
    }
    // pinned by its owner to one of its cores: left there
    CHECK(set_mask(0, one));
    CHECK(!keeper.look());
    CHECK(mask_now() == one);
    // cores this machine has not: refused, the mask untouched, and asked for once
    CoreKeeper absent("test", {CPU_SETSIZE - 1}, "a core this machine has not");
    CHECK(mask_now() == one);
    CHECK(!absent.look());
    CHECK(mask_now() == one);
    // left to the OS (KP_FAST_CPUS=0), and a keeper of nothing: the mask is whatever it is
    CoreKeeper off("test", false), nothing;
    CHECK(!off.look() && !nothing.look());
    CHECK(mask_now() == one);
    android();
    CHECK(!off.look() && !nothing.look() && !absent.look());
    CHECK(mask_now() == all);
    CHECK(keeper.look());
    CHECK(mask_now() == two);
  }).join();
}

// calm_thread on a thread of this machine: nice 10, and a thread it starts afterwards inherits that and its mask;
// the keeper it returns looks again without moving the thread.
// (Which cores it asks for comes from cores_named's "slow", checked above; this machine's mask is left as the OS
// has it where its cores are all alike.)
static void a_calm_thread() {
  std::thread([] {
    const Cores before = mask_now();
    CoreKeeper cores = calm_thread("test calm");
    CHECK(getpriority(PRIO_PROCESS, static_cast<id_t>(gettid())) == 10);
    const Cores after = mask_now();
    CHECK(!after.empty() && std::includes(before.begin(), before.end(), after.begin(), after.end()));
    std::thread([&] {
      CHECK(getpriority(PRIO_PROCESS, static_cast<id_t>(gettid())) == 10);
      CHECK(mask_now() == after);
    }).join();
    cores.look();
    CHECK(mask_now() == after);
  }).join();
}
#endif

int main() {
  cores_by_name();
  a_trip_out_of_the_app();
  a_trip_on_a_kernel_that_remembers();
  opened_while_not_in_front();
  fewer_cores_than_wanted();
  the_front_ends_pin();
  a_thread_pinned_on_purpose();
  left_to_the_os();
  the_stream_thread_beside();
  the_stream_threads_account();
#if defined(__linux__)
  on_a_real_thread();
  a_calm_thread();
#endif
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
