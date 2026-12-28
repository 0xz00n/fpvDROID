// fpvDROID decoder: acquisition. What a buffer of the sync path's samples (kAcqS) says of the signal, two ways:
//  - By its pulses, the spike's way (score_pulses): with the levels from a histogram of the buffer
//    (SyncLevels::survey), the pulses of an hsync's length between two crossings of the threshold, and how many of
//    them come a line apart; read either way up, for the polarity (acquire_by_pulses).
//  - fpvDROID: by the fold of its lines (acquire_by_fold), for a signal too weak for that. The first way wants two
//    peaks in a histogram for the levels and then pulses between crossings of a threshold: in noise as large as the
//    sync is deep it finds neither, at any picture. The fold of the lines does (fold.h). The 60 ms are folded at
//    the standard's line period (or the transmitter's, where it is known from before) in kAcqParts parts. In each
//    the hsync is looked for, and must be what lies lowest in the whole line. A transmitter's line period is a few
//    tens of parts in a million off the standard's, so the pulse moves along from part to part: at least five of
//    the eight must have it on one straight line, to 0.5 us, and that line's slope is the period. (Five places in
//    a 63 us line that agree so by chance: once in hours of pure noise, and then the fold does not show a pulse,
//    and the lock is given up again: LineHold::lost.)
// Neither changes anything: the decoder does what they say (video.cpp: acquire).
// fpvDROID: and later, while the lock is poor, whether the signal is plainly another than it was acquired as, the other
// way up or of the other standard, by the first way too (Misread).
#pragma once
#include <cstddef>
#include <optional>
#include <vector>

#include "sync_levels.h"
#include "video_std.h"

namespace kp {

constexpr double kAcqS = 0.06;  // how long a stretch of the sync path acquisition looks at

struct PulseScore {
  LevelPair levels;  // the levels, from a histogram of the buffer (SyncLevels::survey)
  size_t pulses;     // pulses of an hsync's length found against the threshold half way between them
  float score;       // the share of them that came a line after the one before
  double T_us;       // ... and the line period by them all (0: none did)
};
// buf[0..cnt) read with the polarity sgn. Nothing: no levels, or fewer than 30 such pulses.
std::optional<PulseScore> score_pulses(const std::vector<float> &buf, size_t cnt, double fs, float sgn);

// ... both ways up (only the inverted one with force_invert): the better way's, if either has pulses a line apart.
struct PulseLock {
  float sign;           // the polarity
  PulseScore by;        // what it shows that way up
  const VideoStd *std;  // the standard whose lines are the nearer in length (std_now, with one forced: std_force)
  double T;             // the line period, samples
};
std::optional<PulseLock> acquire_by_pulses(const std::vector<float> &buf, size_t cnt, double fs, bool force_invert,
                                           int std_force, const VideoStd *std_now);

constexpr int kAcqParts = 8;
struct FoldLock {
  const VideoStd *std;  // the standard whose lines fold
  int parts;            // how many of the kAcqParts parts have the hsync on one line
  double T;             // the line period, samples
  double edge;          // where the fold has the last hsync in the buffer, samples from its start
  float tip, blank;     // the levels, by the polarity
};
// buf[0..cnt) folded, with the polarity sign (the one in use: the one found last, the usual one before that).
// std_force: DecoderOpts::std_force. T_known: the line period of the standard std_now's transmitter, where it is
// known from before.
std::optional<FoldLock> acquire_by_fold(const std::vector<float> &buf, size_t cnt, double fs, float sign, int std_force,
                                        const VideoStd *std_now, std::optional<double> T_known);

// The mean of buf[0..cnt), by every fourth sample (the sync path is a 1 MHz low-pass): where a signal lies that neither
// way found.
float stretch_mean(const std::vector<float> &buf, size_t cnt);

// fpvDROID: a signal that is plainly another than the decoder has it for. While the lock is poor (few lines find their
// hsync), a stretch of the sync path as long as acquisition's is read the first way, both ways up, every kEveryS; when
// what it shows best scores kPlain or more, and is not what the decoder has, the signal is acquired again. It is one of
// two:
//  - Upside down. A VTX that was just powering up passed the first way with its sync at the wrong end (2026-12-06:
//    "sync high end ... score 0.44", where the same VTX had scored 0.97 the right way up); once its picture was there,
//    the grid found the picture's bright parts for pulses, re-phased from one to the next, and neither found the hsync
//    nor gave up: a grey flicker until the channel was changed.
//  - Of the other standard: another camera on the channel. Held on the last one's lines, the lock was lost only once
//    nothing had shown the grid to be right for as long as it had lasted, 3 to 5 s later. (The levels are the stretch's
//    own: the kept ones went with whatever the fold of lines of the wrong length showed. Where the lines are followed
//    all the same, at the other standard's length, the lock is not poor, and that length says it:
//    Decoder::check_lost.)
// The right way up, a clean signal scores 0.95 and over (0.91 with the carrier 9 dB over the noise); a weak one held
// the right way up scored 0.02 to 0.14 the other way, and noise nothing either way. (A signal too noisy for kPlain
// loses its lock all the same, after half a second with nothing showing the grid right: LineHold::lost.) Every sample is
// read, as acquisition does. (Every fourth one does for the polarity, and those scores are of such. But a line period that
// lost banks have put wrong is known by being a few samples off, period_far_apart, and a few of those were more than the
// two standards are apart: with a bank in ten lost, PAL was plainly NTSC in four looks of ten.) On a weak recording,
// scored about once a second, it did not show in the decoder's time; a clean lock is never poor, and never scored.
class Misread {
public:
  static constexpr float kPlain = 0.8f;
  static constexpr double kEveryS = 0.5;

  // fs: the sync path's rate. force_invert, std_force: as acquisition has them (DecoderOpts)
  Misread(double fs, bool force_invert, int std_force);
  // The sync path's next cnt samples. poor: the lock is poor now (nothing is collected while it is not); sign, std: the
  // polarity and the standard the decoder has. When a stretch is in: what it plainly is, if that is another.
  std::optional<PulseLock> feed(const float *m, size_t cnt, bool poor, float sign, const VideoStd *std);
  // Acquisition: nothing collected before it carries over.
  void restart() { _n = 0; }

private:
  double _fs;
  bool _force_invert;
  int _std_force;
  std::vector<float> _buf;  // the stretch (kAcqS) ...
  size_t _n = 0;            // ... so far
  uint64_t _wait = 0;       // samples of the sync path still to pass over before the next stretch
};

}  // namespace kp
