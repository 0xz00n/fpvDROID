// fpvDROID radio: the scan's last part, HDZero. Once the analog plan is done (scan.h) the scan tries HDZero's channels
// for HDZero: a try is a retune to the channel and kHdzCapture of samples through the decoder's front end (try_hdz),
// and the channel is listed if that locks, as kepyur's scan does on R1-R8.
//
// Plain values in and out, so that it is tested without an adapter. The steps themselves are the radio's
// (Radio::start_hdz_steps).
#pragma once
#include <array>
#include <complex>
#include <cstdint>
#include <optional>
#include <vector>

#include "pilots.h"
#include "spectrum.h"

namespace kp {

// HDZero's channels: Raceband and the four more its VTX offers (E1, F1, F2, F4; its unlockable L1-L8 are left out).
struct HdzChannel {
  const char *name;
  double hz;
};
inline constexpr std::array<HdzChannel, 12> kHdzChannels{{
    {"R1", 5658e6}, {"R2", 5695e6}, {"E1", 5705e6}, {"R3", 5732e6}, {"F1", 5740e6}, {"F2", 5760e6},
    {"R4", 5769e6}, {"F4", 5800e6}, {"R5", 5806e6}, {"R6", 5843e6}, {"R7", 5880e6}, {"R8", 5917e6},
}};
// Only the channels where the scan's spectrum shows something wide are tried, so that a scan of a band with no HDZero
// in it takes no longer than it did. An HDZero VTX fills 23 MHz evenly, and the decoder needs it some 14 dB over the
// noise: a channel is tried when at least kHdzShare of what the scan saw of its middle (+-kHdzLook) stands kHdzMinDb
// over the floor, or when the scan saw none of it. db: BandMap::get over that span (kNone where nothing was seen).
constexpr double kHdzLook = 10e6;
constexpr float kHdzMinDb = 6, kHdzShare = 0.6f;
bool hdz_worth_trying(const std::vector<float> &db);
// A channel to try, and what the scan saw of its middle: the median of that span, dB over the floor (0: nothing seen),
// which its pilot is listed with.
struct HdzTry {
  HdzChannel ch;
  float level_db;
};
// The channels worth trying after a scan whose spectrum is in `band`, in kHdzChannels' order.
std::vector<HdzTry> hdz_tries(const BandMap &band);
// The try itself. x: the step's capture at 40 MS/s, kHdzCapture of it, the hardware centre on centre_hz (the decoder's
// lock-on reads ~10 ms, then tracks). Through a fresh front end: the channel's pilot when that locks, seen at now_ms.
constexpr double kHdzCapture = 0.03;  // s
std::optional<Pilot> try_hdz(const HdzTry &t, const std::vector<std::complex<float>> &x, double centre_hz,
                             int64_t now_ms);

}  // namespace kp
