// fpvDROID radio: how keenly, and on which cores, the OS runs the radio's own threads.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace kp {

// Raise the calling thread's priority, to nice -10 (the USB stream thread must never miss a chip deadline; the DSP
// and decode threads must keep up). Best effort: logs what the OS allowed.
// The stream thread no higher than the other two: kepyur has it at nice -19 since its loaded Quest 3S missed the
// chip's deadlines, but a Pixel 8 Pro loses far more that way. MEASURED 2026-12-02, the worse of the two in four runs
// of four: at 40 MS/s 3000-5700 banks a minute dropped and 11 restarts in two minutes, where -10 dropped 2-280 with
// 0-2 restarts; at 20 MS/s 43-48 a minute against 0-2, with twice the C2H wedges.
// The thread also takes what as its name (the first 15 characters of it), so that top -H, simpleperf and /proc tell
// the radio's threads apart.
void boost_thread(const char *what);

// The other way, for work that must keep out of those threads' way (the DVR's threads): the calling thread at nice
// 10 and asked once onto the slow cores (cores_named), the same name rule. Threads it starts afterwards inherit
// both (MediaCodec's and MediaMuxer's own). A plain setpriority, not Android's background group, whose small share
// of the CPU could starve the encoder's feed. Best effort: logs what the OS allowed; on a chip without slow cores,
// or when the OS later moves the app between its groups of cores, the thread is wherever the OS puts it.
void calm_thread(const char *what);

// A number the kernel keeps for a core, from /sys/devices/system/cpu/cpu<cpu>/<leaf>: its capacity (cpu_capacity),
// or a clock in kHz (cpufreq/cpuinfo_max_freq, the top; cpufreq/scaling_max_freq, the top allowed now;
// cpufreq/scaling_cur_freq). -1: not readable (no such core or file, or not Linux).
long core_value(int cpu, const char *leaf);

// For HDZero's front-end thread (kepyur's radio/cores.h), which no core but a phone's fastest runs with room to spare
// (dsp/hdz/README.md): the core with the highest top clock, -1 if none is readable; alone: whether no other core is as
// fast (a Quest 3S has four alike). Android resets a thread's affinity whenever it moves the app between cpusets, so a
// pin has to be put back, not set once: keep_on_core pins the calling thread to cpu unless it already is, alone, and
// says whether it changed anything; any_core undoes it.
int fastest_core(bool *alone = nullptr);
bool keep_on_core(int cpu);
void any_core();

// A chip's cores by name, from each core's capacity (the kernel's cpu_capacity, else its top clock):
//   fast     all but the slowest kind, where at least two are left: the cores a CoreKeeper keeps a thread on
//   fastest  the one core faster than all the others (a Pixel 8 Pro's cpu8); none where several are as fast (an LG
//            G7's four)
//   others   the fast cores but that one (all of them where there is no such one)
//   slow     the slowest kind: the cores no CoreKeeper of a processing thread asks for
// Any other name, or a chip without slower and faster cores: none.
std::vector<int> cores_named(const std::vector<long> &capacity, std::string_view name);

// When a thread that is kept on some cores asks the OS for them, from masks alone (a mask: the cores a thread may
// run on, in rising order), so that it can be tested without a phone. Asking once, at the thread's start, does
// not last on Android. When it moves the app to another of its groups of cores (a cpuset), as it does when the app
// leaves the screen and again when it returns, a kernel before 6.2 gives every thread the group's whole list,
// whatever the thread had asked for, also between two groups with the same cores; and while the app is not in
// front its group has none of the fast cores (an LG G7's: 0-3), so a mask of fast cores is refused there.
// MEASURED 2026-12-10 on a 5.15 kernel with cpusets laid out as a Pixel 8 Pro's: the mask gone at each of four
// moves, refused in the background, and with a look a second back half a second after each return.
// So the thread looks at its mask now and then, and asks:
//   - at its first look, whatever the mask;
//   - when the mask has a core that is not wanted (the OS has put its own there), unless the OS refused the wanted
//     ones at this very mask: then it waits for the OS to change the mask again, so a thread in the background
//     asks once, not every second.
// A mask with wanted cores only is left as it is, also when some are missing: the app's group may lack one, the
// kernel may have set a core aside (an LG G7's then leaves it out of the mask it reports: 6-7 where 4-7 was asked
// and given), and a thread its owner has pinned to one of them stays pinned. So a look never moves a thread that
// is on a wanted core.
class KeepRule {
 public:
  using Cores = std::vector<int>;
  enum class Look {
    Nothing,  // nothing asked; or asked once more and refused as before
    First,    // the first ask: the thread has the cores
    PutBack,  // the OS had taken them, or never given them, and the thread has them now: by this ask, or because
              // the OS, having refused, gave them back itself (a kernel that remembers a thread's own mask)
    Refused,  // the OS would not give them (said once, however often it is asked until it does)
  };
  explicit KeepRule(Cores want = {});  // none: a thread left to the OS, never asked for
  // now: the thread's mask (none: not readable). ask(wanted) asks the OS for them: whether it agreed (it then
  // gives those of them the app's group has; refusing, it leaves the mask as it was).
  Look look(const Cores &now, const std::function<bool(const Cores &)> &ask);
  const Cores &wanted() const { return _want; }

 private:
  Cores _want, _refused_at;  // _refused_at: the thread's mask when the OS last refused
  bool _first = true, _refused = false;
};

// A processing thread kept off the phone's slowest cores for as long as it lives: on all but the slowest kind, on
// a chip with faster ones, so long as at least two are left. Left to itself, Android now and then runs a thread
// that is busy half the time on a little core (a Pixel 8 Pro's Cortex-A510s, about a third the speed of its
// A715s): the decode thread was there 7 % of its time, falling behind each time, and its queue overflowed in
// bursts with the thread at half load. on = false: left to the OS, and the log says so (Radio::set_fast_cores).
// Made on the thread itself, at its start: the first ask, logged. look(), on that thread about once a second and
// between two pieces of its work: KeepRule's look, one system call while nothing has changed. True: the thread
// had lost its cores and has them back (the log says so; for the status to count). Linux and Android only.
// MEASURED 2026-12-10 on an LG G7 without the adapter (the radio on a recording, masks changed from adb): a look
// that finds nothing to do takes 1.1 to 1.6 us. Every thread's mask opened to all cores, as a move between cpusets
// leaves it: an analog 40 MS/s watch's two threads and an HDZero watch's six had their cores back within 1.1 s,
// and neither watch's loads, lock or frame rate moved, nor was a block of samples lost. Every thread on the slow
// cores alone, until its next look: that second cost the analog watch 1280 blocks of samples and a third of its
// frames, the HDZero watch its lock.
class CoreKeeper {
 public:
  CoreKeeper() = default;  // keeps nothing
  CoreKeeper(const char *what, bool on);
  // The same for cores of the caller's choosing (none: left to the OS, nothing logged); why: said in the log.
  CoreKeeper(const char *what, std::vector<int> cores, const char *why);
  bool look();

 private:
  std::string _what, _why;
  KeepRule _rule;
};

// What the calling thread has cost since it started, by the OS's own count: its time on a core in its own code and
// in the kernel's (the sum is exact; the split is by the kernel's ticks), how often it gave its core up to wait
// (asleep in a poll(), or for a lock) and how often the core was taken from it; and the core it is on now with
// the clock that core runs at (0: not readable), since a share of a core means little without it.
// False where the OS does not say (not Linux).
struct ThreadCost {
  double user_s = 0, kernel_s = 0;
  uint64_t sleeps = 0, taken_off = 0;
  int cpu = -1;
  long khz = 0;
};
bool thread_cost(ThreadCost *out);

// The USB stream thread's own business, on that thread. Made at its first bank: its priority and name, and the cores
// it is kept on. Those are none, the thread is left to the OS, unless the debug switch KP_STREAM_CPUS (in the
// environment, read here) names some: fast, fastest, others or slow (cores_named). tick(), with every bank: once a second
// it looks whether the thread still has its cores (CoreKeeper) and says what the thread has cost.
class StreamThread {
 public:
  StreamThread();
  // now_s: the steady clock. True when *out was filled.
  bool tick(double now_s, ThreadCost *out);

 private:
  CoreKeeper _cores;
  double _next_s = 0;
};

// The stream thread's account of itself, for the radio's status line in the log. note(), on the stream thread at each
// of StreamThread's ticks: what the thread had cost then, when that was (the steady clock) and how many banks it had
// handed over by then. line(), at each status line: the thread over the stretch since the line before, from those
// looks and the receiver's own counts (wsdr::RxStatus): its share of a core, and the kernel's part of that (the USB
// calls); the core it was last on and the clock its cores ran at (the mean of the looks' readings: the same work is
// a larger share of a slower clock); for each block it handed over, how often it gave its core up to wait and how
// often its reader went through libusb's event loop (RxStatus::polls); and how often a second its core was taken
// from it. With the debug switch WSDR_TIMES=1 also what the reader's calls took: a transfer's resubmit by the clock
// (the sum shared among five transfers for each block handed over: a little high where blocks were dropped), and the
// thread's time on a core in a pass through libusb (the reaps). Nothing until there are two looks of one thread to
// compare, and nothing where the OS keeps no such count. Every open of the adapter has a new stream thread, whose cost
// the OS counts from nothing: restart() at each, or the first line would hold the new thread's cost against the last
// one's.
class StreamAccount {
 public:
  // The receiver's counts for the banks it has delivered (wsdr::RxStatus's)
  struct RxCounts {
    uint64_t banks = 0, polls = 0, submit_ns = 0, pass_ns = 0;
  };
  void restart();
  void note(const ThreadCost &cost, double at_s, uint64_t banks);
  // ", usb thread 73% (kernel 68%) on cpu8 at 2.68 GHz, per block 0.64 sleeps 2.37 polls, taken off 22/s", or none
  std::string line(const RxCounts &rx);

 private:
  struct Look {
    ThreadCost cost;
    double at_s = 0;
    uint64_t banks = 0;
    double khz_sum = 0;  // the clock of the thread's core at each look, summed
    uint64_t looks = 0;
  };
  std::mutex _m;
  Look _now;         // the last look
  Look _was;         // the last look as the line before had it
  RxCounts _rx_was;  // the receiver's counts as the line before had them
};

}  // namespace kp
