// fpvDROID radio: how keenly, and on which cores, the OS runs the radio's own threads.
#pragma once

namespace kp {

// Raise the calling thread's priority, to nice -10 (the USB stream thread must never miss a chip deadline; the DSP
// and decode threads must keep up). Best effort: logs what the OS allowed.
// The stream thread no higher than the other two: kepyur has it at nice -19 since its loaded Quest 3S missed the
// chip's deadlines, but a Pixel 8 Pro loses far more that way. MEASURED 2026-12-02, the worse of the two in four runs
// of four: at 40 MS/s 3000-5700 banks a minute dropped and 11 restarts in two minutes, where -10 dropped 2-280 with
// 0-2 restarts; at 20 MS/s 43-48 a minute against 0-2, with twice the C2H wedges.
void boost_thread(const char *what);

// Keep the calling processing thread off the slowest cores: all but the slowest kind, on a chip with faster ones,
// so long as at least two are left. Left to itself, Android now and then runs a thread that is busy half the time
// on a little core (a Pixel 8 Pro's Cortex-A510s, about a third the speed of its A715s): the decode thread was
// there 7 % of its time, falling behind each time, and its queue overflowed in bursts with the thread at half
// load. on = false: left to the OS, and the log says so (Radio::set_fast_cores). Linux and Android only.
void keep_off_slow_cores(const char *what, bool on = true);

// For HDZero's front-end thread (kepyur's radio/cores.h), which no core but a phone's fastest runs with room to spare
// (dsp/hdz/README.md): the core with the highest top clock, -1 if none is readable; alone: whether no other core is as
// fast (a Quest 3S has four alike). Android resets a thread's affinity whenever it moves the app between cpusets, so a
// pin has to be put back, not set once: keep_on_core pins the calling thread to cpu unless it already is, alone, and
// says whether it changed anything; any_core undoes it.
int fastest_core(bool *alone = nullptr);
bool keep_on_core(int cpu);
void any_core();

}  // namespace kp
