// fpvDROID front end: the folded 5 MS/s stream of a USB 2 link unfolded. See unfold.h.
#include "unfold.h"

#include <algorithm>
#include <cmath>

#include "log.h"

namespace kp {

namespace {
constexpr float kFold = 5.f;       // MHz: what a sample's frequency is known but for multiples of
constexpr double kNtscLine = kNtsc.T_us * 1e-6 * Unfolder::kFs, kPalLine = kPal.T_us * 1e-6 * Unfolder::kFs;  // samples
// acquire() wants the sync on one line of places in kParts stretches of kLines lines each, and its level no further from
// one to the next than kSlide, MHz: levels that slide with the picture move 0.8 in as many lines
constexpr int kLines = 48, kParts = 3;
constexpr float kSlide = 1.25f;
constexpr size_t kLook = static_cast<size_t>(kPalLine * kLines * kParts) + 400;  // samples it looks at
// What settle() goes by, MHz and what each costs (what they are worth: native/tests/unfold_tests.cpp, and
// docs/development.md, "Video over a USB 2 link")
constexpr float kStep = 0.8f, kStepMost = 2.5f;  // a step from sample to sample, by the MHz, and its most
constexpr float kBend = 0.2f, kBendMost = 6.f;   // a change of that step
constexpr float kLine = 0.1f, kLineMost = 3.f;   // off the line before
constexpr float kUnder = 2.4f, kOver = 0.8f;     // under black, over white (each by the MHz)
constexpr float kMargin = 0.25f;                 // black is let go so far under blank
constexpr float kNoisy = 0.75f;                  // ... and by this much of the sync tip's noise
constexpr float kMost = 5.4f;                    // white is so far over blank at most: an OSD's, not the camera's
constexpr float kText = 0.3f;                    // brighter than the camera's white (100 IRE to the sync's 40), as an
                                                 // OSD's strokes are, two or three samples each: so much a sample
constexpr float kBright = 0.01f;                 // the higher of the two, a sample
// What look() goes by: how alike the samples of a line's sync, and of each porch, are for them to show its level, and
// how far that is from the lines before for it to have moved, sync depths (as sync_levels.cpp has it)
constexpr float kPlain = 0.7f, kJump = 0.25f;
constexpr float kFollow = 0.25f;                 // so much of the way there a line is followed where it has not
// x into [lo, lo + kFold)
float into(float x, float lo) { return x - kFold * std::floor((x - lo) / kFold); }
cf turn(float mhz) { return std::polar(1.f, static_cast<float>(2 * M_PI) * mhz / kFold); }
float mhz_of(cf z) { return std::arg(z) * kFold / static_cast<float>(2 * M_PI); }
}  // namespace

Unfolder::Unfolder(double carrier) : _lowest(static_cast<float>(carrier) - 3.2f - kFold / 2) {
  // the stream's samples as impulses at kUp times the rate through this: flat to 2.1 MHz with the mean over a sample
  // that each frequency is (0.2 us) evened out, nothing from 2.5
  for (int u = 0; u < kUp; u++)
    for (int k = 0; k < kTaps; k++) {
      // (a sample's frequency is the mean of the 0.2 us up to it, so its place is half a sample before: kDelay has it)
      const double at = (kTaps / 2 - k) + static_cast<double>(u) / kUp;  // from that sample to the output, samples
      const double t = at / (kFs * 1e-6);                                  // us
      double a = 0;
      for (double f = 0.01; f < 2.5; f += 0.02) {
        const double box = std::sin(M_PI * f * 0.2) / (M_PI * f * 0.2);
        a += 2 * std::min(1.0, (2.5 - f) / 0.4) / box * std::cos(2 * M_PI * f * t) * 0.02;
      }
      const double w = std::fabs(at) < 8.25 ? 0.5 + 0.5 * std::cos(M_PI * at / 8.25) : 0;
      _fir[u][k] = static_cast<float>(a / (kFs * 1e-6) * w);
    }
}

void Unfolder::restart() {
  for (auto *v : {&_d, &_zr, &_zi, &_v}) v->clear();
  _holes.clear();
  _base = _done = _sent = _tried = 0;
  _prev = {1, 0};
  _period = 0;
  _broad = 0;
  _st.locked = false;
}

// lines from `from` on averaged a period apart, and the sync looked for in that: everywhere (reach < 0), or up to `reach`
// samples from `around`. each: the lines, by themselves: those of use are taken, each from its own level, so the tip found
// is what is left. A place in the line is the mean of the samples there that were not lost.
Unfolder::Found Unfolder::survey(size_t from, double period, int lines, double around, int reach, const Line *each) const {
  const int n = static_cast<int>(period);
  std::vector<cf> m(2 * n + 1);  // twice over, as sums up to each place
  std::vector<float> there(2 * n + 1);
  for (int l = 0; l < lines; l++) {
    if (!each[l].use) continue;
    const size_t at = from - _base + static_cast<size_t>(std::lround(l * period));
    const cf off = std::conj(turn(each[l].tip));
    for (int i = 0; i < n; i++) {
      const cf z(_zr[at + i], _zi[at + i]);
      m[i + 1] += z * off, there[i + 1] += std::norm(z);  // (1 long, a lost one 0)
    }
  }
  for (int i = 0; i < n; i++) m[n + i + 1] = m[i + 1], there[n + i + 1] = there[i + 1];
  for (int i = 0; i < 2 * n; i++) m[i + 1] += m[i], there[i + 1] += there[i];
  // (of a quarter of the lines at the least)
  const auto mean = [&](int a, int b) {
    const float k = there[b] - there[a];
    return k * 4 < static_cast<float>((b - a) * lines) ? cf(0, 0) : (m[b] - m[a]) / k;
  };
  Found best;
  for (int p = 0; p < n; p++) {
    if (reach >= 0) {
      const double off = std::remainder(static_cast<double>(from) + p - around, period);
      if (std::fabs(off) > reach) continue;
    }
    const int s = p < 8 ? p + n : p;  // (room before it)
    if (s + 46 > 2 * n) continue;
    const cf t = mean(s + 2, s + kSync - 2), b = mean(s + kSync + 4, s + kSync + 20), f = mean(s - 6, s - 1);
    const float up = into(mhz_of(b * std::conj(t)), 0), porch = mhz_of(f * std::conj(b));
    if (up < 1.2f || up > 3.4f || std::fabs(porch) > 0.6f) continue;
    const float sure = std::min({std::abs(t), std::abs(b), std::abs(f)});
    if (sure > best.sure) best = {static_cast<double>(from) + p, mhz_of(t), up, sure};
  }
  if (best.sure <= 0) return best;
  // its edge between two samples: where the average is half way down
  const cf half = turn(best.tip + best.up / 2);
  const int p0 = static_cast<int>(best.at - static_cast<double>(from));
  const int s = p0 < 8 ? p0 + n : p0;
  float last = 0;
  for (int i = s - 4; i <= s + 4; i++) {
    const float over = mhz_of(mean(i, i + 1) * std::conj(half));
    if (i > s - 4 && last > 0 && over <= 0 && last - over < kFold / 2) {
      best.at += i - s - over / (over - last) + 0.5;
      break;
    }
    last = over;
  }
  return best;
}

// The lines looked for in what has come since the last look.
bool Unfolder::acquire() {
  const size_t end = _base + _d.size();
  if (end < std::max(_tried, _base) + kLook) return false;
  const size_t from = end - kLook;
  _tried = end - kLook / 2;
  _st.surveys++;
  static const Line as_they_are[kLines];
  double best = 0;
  for (const double nominal : {kNtscLine, kPalLine}) {
    Found f[kParts];
    const size_t part = static_cast<size_t>(std::lround(nominal * kLines));
    float sure = 1;
    for (int i = 0; i < kParts; i++) {
      f[i] = survey(from + i * part, nominal, kLines, 0, -1, as_they_are);
      sure = std::min(sure, f[i].sure);
    }
    const double a = std::remainder(f[1].at - f[0].at, nominal), b = std::remainder(f[2].at - f[1].at, nominal);
    const auto level = [&](int i, int j) { return std::fabs(std::remainder(f[i].tip - f[j].tip, kFold)); };
    if (sure < 0.35f || sure <= best) continue;
    if (std::fabs(a) > 4 || std::fabs(a - b) > 2 || level(0, 1) > kSlide || level(1, 2) > kSlide) continue;
    best = sure;
    _period = nominal + (a + b) / 2 / kLines;
    _at = f[2].at;
    _tip = into(f[2].tip, _lowest);
    _up = (f[0].up + f[1].up + f[2].up) / 3;
  }
  if (best <= 0) return false;
  while (_at < static_cast<double>(_done) + 8) _at += _period;
  while (_at - _period >= static_cast<double>(_done) + 8) _at -= _period;
  _since = _poor = 0;
  _broad = 0;
  _level = _tip;
  std::fill(std::begin(_last), std::end(_last), Line{_tip, true});
  _st.found++;
  KP_LOGI("unfold: lines found, %.3f us each, tip %.2f MHz, blank %.2f over it, sure %.2f", _period / 5, _tip, _up, best);
  return true;
}

// The lines followed: the last ones' average again, near where they are thought to be. Each is taken from its own level
// (look), so that what is averaged is how far those are off, and lines at different levels are as good as alike ones.
void Unfolder::track() {
  const double back = _at - kLast * _period - 40;
  if (back < static_cast<double>(_base)) return;
  const size_t from = static_cast<size_t>(back);
  int whole = 0, use = 0;  // of them
  for (int l = 0; l < kLast; l++)
    if (!lost(from + static_cast<size_t>(l * _period), static_cast<size_t>(_period))) whole++, use += _last[l].use;
  if (use * 3 < kLast) {  // too few to say anything
    // ... but for where most are whole: the field sync has no more than ten that are of no use. A smooth picture or a bare
    // carrier has, at a wrong place: it is as level there as a broad pulse (broad()).
    if (whole * 3 >= kLast * 2) _poor++;
    return;
  }
  const Found f = survey(from, _period, kLast, _at, 6, _last);
  if (f.sure < 0.3f) {
    _poor++;
    return;
  }
  _poor = 0;
  // (its place is that of the lines' middle, half of them ago)
  const double off = std::remainder(f.at - _at, _period);
  _at += 0.5 * off;
  _period += 0.02 * off / 8;
  _tip += 0.3f * f.tip;
  _up += 0.3f * (f.up - _up);
  // the tip's noise, by how far the angles there lie apart
  float r = 0;
  int cnt = 0;
  for (int l = 0; l < kLast; l += 2) {
    const size_t at = static_cast<size_t>(f.at + l * _period) - _base + 4;
    if (at + kSync - 8 > _d.size()) break;
    if (!_last[l].use || lost(at + _base, kSync - 8)) continue;
    const cf t = turn(_last[l].tip);
    for (int i = 0; i < kSync - 8; i++, cnt++) r += _zr[at + i] * t.real() + _zi[at + i] * t.imag();
  }
  if (!cnt) return;
  const float alike = std::clamp(r / static_cast<float>(cnt), 0.05f, 1.f);
  _noise = std::sqrt(std::max(0.f, -2 * std::log(alike))) * kFold / static_cast<float>(2 * M_PI);
}

// Whether any of the stream's n samples from `from` on is missing.
bool Unfolder::lost(size_t from, size_t n) const {
  return std::any_of(_holes.begin(), _holes.end(), [&](const auto &h) { return h.from < from + n && from < h.to; });
}

// The mean of the stream's samples [from, to), as vectors: 1 long where all are of one frequency.
cf Unfolder::mean(size_t from, size_t to) const {
  cf m = 0;
  for (size_t i = from - _base; i < to - _base; i++) m += cf(_zr[i], _zi[i]);
  return m / static_cast<float>(to - from);
}

// The level of the line whose sync is at `sync`. Some transmitters' whole signal moves up or down from one line to the
// next, with the picture's brightness or once a field (sync_levels.h), further than unfolding by the lines before it
// allows. So a line that shows its sync and porches plainly, as far apart as ever, is at the level these say: at once where
// it has moved far, or the line before is lost and with it how it got there.
void Unfolder::look(size_t sync) {
  const cf t = mean(sync + 2, sync + kSync - 2), b = mean(sync + kSync + 4, sync + kSync + 20), f = mean(sync - 6, sync - 1);
  if (std::min({std::abs(t), std::abs(b), std::abs(f)}) < kPlain) return;
  if (std::fabs(into(mhz_of(b * std::conj(t)), 0) - _up) > kJump * _up || std::fabs(mhz_of(f * std::conj(b))) > 0.6f) return;
  const float moved = mhz_of(t * std::conj(turn(_tip)));
  const bool anew = std::fabs(moved) > kJump * _up || lost(sync - static_cast<size_t>(_period), static_cast<size_t>(_period));
  _tip += anew ? moved : kFollow * moved;
}

// A line of the field sync: at the tip where its back porch would be. (The tip is the lines' before it, unless this
// line's own, as long as the shortest pulses are, is plainly another: look() has not come to it yet.)
bool Unfolder::broad(double at) const {
  const size_t sync = static_cast<size_t>(at);
  const cf kept = turn(_tip), own = mean(sync + 2, sync + 11), porch = mean(sync + kSync + 4, sync + kSync + 21);
  const float size = std::abs(own);
  const bool moved = size > kPlain && std::fabs(mhz_of(own * std::conj(kept))) > kJump * _up;
  const cf rel = porch * std::conj(moved ? own / size : kept);
  const float is_tip = rel.real(), is_blank = (rel * std::conj(turn(_up))).real();
  return is_tip > 0.4f && is_tip > is_blank + 0.6f;
}

// The next line, from where the last one ended (its sync may have moved since: track()) to where the one after it begins.
void Unfolder::line() {
  const size_t sync = static_cast<size_t>(std::lround(_at));
  const size_t end = static_cast<size_t>(std::lround(_at + _period)) - kFront;
  const size_t length = end + kFront - sync, half = sync - kFront + length / 2;
  look(sync);
  const float low = -(kFold - 1.6f * _up) / 2;  // over the tip: for what lies between that and a little over blank
  const auto sync_range = [&](size_t from, size_t to) {
    for (size_t i = from; i < to; i++) _v[i - _base] = _level + into(_d[i - _base] - _tip, low);
  };
  // The picture's part of it: none in the field sync, whose equalizing pulses are the three lines and a half before its
  // broad ones and after them
  const auto is_broad = [&](int l) { return (_broad >> (kAhead - l) & 1) != 0; };  // the line l after this one
  bool field_sync = false;
  for (int l = -3; l <= 3; l++) field_sync |= is_broad(l);
  std::copy(_last + 1, _last + kLast, _last);
  _last[kLast - 1] = {_tip, !field_sync && !is_broad(-4)};
  const size_t from = field_sync ? end : is_broad(-4) ? half : sync + kPorch;
  const size_t to = !field_sync && is_broad(4) ? half : end;
  sync_range(_done, from);
  settle(from, to, length);
  sync_range(to, end);
  // What is lost is a line of black with its sync: the decoder is told not to draw it, but while it looks for the lines it
  // takes them all, and goes by the levels it finds.
  for (const auto &h : _holes)
    for (size_t i = std::max(h.from, _done); i < std::min(h.to, end); i++)
      _v[i - _base] = _level + (i >= sync && i < sync + kSync ? 0 : _up);
  _done = end;
}

// The picture's samples [from, to): each its folded frequency put over black, or that and 5 MHz. The cheapest way
// through, by costs, from black (the porch) to black, two samples at a time looked back on. length: the line's, so many
// samples before which the line before has the same place.
void Unfolder::settle(size_t from, size_t to, size_t length) {
  if (from >= to) return;
  const float blank = _up, room = std::clamp(kMargin + 3 * _noise, 0.6f, 1.2f);  // (all of it over the line's tip)
  const float lo = blank - room, white = blank + kMost, camera = blank + 2.7f * _up;
  const size_t n = to - from;
  _back.resize(4 * n);
  const float *d = &_d[from - _base];
  float *v = &_v[from - _base];
  const float *up = from >= _base + length + 1 && !lost(from - length - 1, n + 2) ? v - length : nullptr;
  float cost[4] = {0, 1e9f, 1e9f, 1e9f};  // of the last two samples' choices: before * 2 + now
  float g1 = blank, g2 = blank;           // the lower values of the two samples before
  const float black = blank - kMargin - kNoisy * _noise;
  for (size_t i = 0; i < n; i++) {
    const float g = into(d[i] - _tip, lo);
    float own[2];
    for (int k = 0; k < 2; k++) {
      const float x = g + kFold * k;
      own[k] = std::max(0.f, black - x) * kUnder + std::max(0.f, x - white - _noise) * kOver + (x > camera ? kText : 0) +
               kBright * static_cast<float>(k);
      if (up) {
        const float y = _level + x;
        const float off = std::min({std::fabs(y - up[i]), std::fabs(y - up[i - 1]),
                                    i + 1 < length ? std::fabs(y - up[i + 1]) : 1e9f});
        own[k] += kLine * std::min(off, kLineMost);
      }
    }
    float now[4];
    for (int b = 0; b < 2; b++)
      for (int k = 0; k < 2; k++) {
        const float x = g + kFold * k, y = g1 + kFold * b, s1 = x - y;
        const float to_here = own[k] + kStep * std::min(std::fabs(s1), kStepMost);
        float least = 1e30f;
        uint8_t way = 0;
        for (int a = 0; a < 2; a++) {
          const float s0 = y - (g2 + kFold * a);
          const float w = cost[a * 2 + b] + kBend * std::min(std::fabs(s1 - s0), kBendMost);
          if (w < least) least = w, way = static_cast<uint8_t>(a);
        }
        now[b * 2 + k] = least + to_here;
        _back[4 * i + b * 2 + k] = way;
      }
    std::copy(now, now + 4, cost);
    g2 = g1, g1 = g;
  }
  int q = cost[0] <= cost[2] ? 0 : 2;  // it ends at black
  for (size_t i = n; i-- > 0;) {
    const int k = q & 1, b = q >> 1;
    v[i] = _level + into(d[i] - _tip, lo) + kFold * static_cast<float>(k);
    q = _back[4 * i + q] * 2 + b;
  }
}

// Without lines to go by: a level, in which the decoder finds no sync (in what is folded it can find one upside down).
void Unfolder::raw(size_t to) {
  for (; _done < to; _done++) _v[_done - _base] = _lowest + kFold;
}

void Unfolder::push(const cf *x, size_t n, size_t lost, std::vector<float> &out, std::vector<Demodulated::Stretch> &holes) {
  const size_t first = _base + _d.size();
  if (lost) _holes.push_back({first, first + lost});
  _d.reserve(_d.size() + lost + n), _zr.reserve(_d.capacity()), _zi.reserve(_d.capacity());
  for (size_t i = 0; i < lost; i++) _d.push_back(0), _zr.push_back(0), _zi.push_back(0);
  for (size_t i = 0; i < n; i++) {
    const cf p = x[i] * std::conj(_prev);
    _prev = x[i];
    const float a = std::abs(p), k = a > 0 ? 1 / a : 0;
    _zr.push_back(p.real() * k), _zi.push_back(p.imag() * k);
    _d.push_back(std::arg(p) * kFold / static_cast<float>(2 * M_PI));
  }
  _v.resize(_d.size());
  const size_t end = _base + _d.size(), goal = end > kDelay - 200 ? end - (kDelay - 200) : 0;  // to be unfolded by now
  if ((_period <= 0 || _poor > 12) && acquire())
    raw(std::min<size_t>(static_cast<size_t>(std::lround(_at)) - kFront, end));
  while (_period > 0) {
    const double ahead = _at + kAhead * _period;
    if (ahead + _period + 60 >= static_cast<double>(end)) break;
    _broad = _broad << 1 | broad(ahead);
    line();
    _at += _period;
    if (++_since >= 8) _since = 0, track();
  }
  if (_period <= 0) raw(goal);
  _st.locked = _period > 0 && _poor <= 12;
  _st.tip = _tip, _st.blank = _tip + _up, _st.period = _period;
  // out: as many as came in
  const size_t sent = _sent, at = out.size();
  emit(sent + lost + n, out);
  for (const auto &h : _holes) {
    const size_t a = std::max(h.from + kDelay, sent), b = std::min(h.to + kDelay, _sent);
    if (a < b) holes.push_back({at + (a - sent) * kUp, at + (b - sent) * kUp});
  }
  while (!_holes.empty() && _holes.front().to + kDelay <= _sent) _holes.erase(_holes.begin());
  trim();
}

// The output up to the stream's sample `to`, kDelay late.
void Unfolder::emit(size_t to, std::vector<float> &out) {
  const size_t n = to - _sent, at = out.size();
  _in.assign(n + kTaps - 1, 0.f);  // _v from kTaps / 2 before the first one out (nothing before the stream began)
  const long first = static_cast<long>(_sent) - static_cast<long>(kDelay) - kTaps / 2, base = static_cast<long>(_base);
  for (long k = std::max(first, base); k < std::min(first + static_cast<long>(_in.size()), static_cast<long>(_done)); k++)
    _in[static_cast<size_t>(k - first)] = _v[static_cast<size_t>(k - base)];
  out.resize(at + n * kUp);
  float *o = out.data() + at;
  const float *in = _in.data();
  for (size_t i = 0; i < n; i++)
    for (int u = 0; u < kUp; u++) {
      float a = 0;
      for (int k = 0; k < kTaps; k++) a += in[i + k] * _fir[u][k];
      o[i * kUp + u] = a;
    }
  _sent = to;
}

void Unfolder::trim() {
  constexpr size_t keep = kLook + kLook / 4;  // what acquire() may still look at, and track()
  if (_d.size() < 2 * keep) return;
  const size_t cut = std::min(_d.size() - keep, _sent > kDelay + 100 ? _sent - kDelay - 100 - _base : 0);
  for (auto *v : {&_d, &_zr, &_zi, &_v}) v->erase(v->begin(), v->begin() + static_cast<long>(cut));
  _base += cut;
}

}  // namespace kp
