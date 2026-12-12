// kp_stream_tests: the framing of the adapter's stream, fed the transfers a phone's stream was made of, without an
// adapter (ctest: "stream"). The framing is wifi-sdr's BankAssembler (stream88xx.h), which
// patches/wifi-sdr-0001-playrx-stream.patch puts there; the shapes are the ones in patches/c2h-wedge.md and in the
// phones' logs. Plain checks, as in radio_tests.cpp; a failed one prints its line on stdout, and the framing's own
// log lines (stderr) are shown only with KP_STREAM_TESTS_LOG set.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

#include "stream88xx.h"

using wsdr::BankAssembler;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    g_checks++;                                                          \
    if (!(c)) {                                                          \
      g_failed++;                                                        \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c);  \
    }                                                                    \
  } while (0)

// ------------------------------------------------------------------------- the chip's side: what it sends

using Xfer = std::vector<uint8_t>;  // one bulk-IN transfer as the host got it
using Banks = std::vector<uint32_t>;

static constexpr size_t kBankBytes = wsdr::Stream8822b::kBankBytes, kPrefix = wsdr::Stream8822b::kPrefix,
                        kChunk = wsdr::Stream8822b::kChunk, kTrailerPayload = wsdr::Stream8822b::kTrailerPayload;
static constexpr size_t kData = 24 + kChunk, kTrl = 24 + kTrailerPayload;  // a data packet, a trailer
static constexpr size_t kFull = 16384;                                     // a transfer filled to its end

// The 24 bytes the onboard program writes ahead of each packet.
static void desc(uint8_t *d, size_t payload) {
  std::memset(d, 0, 24);
  d[0] = static_cast<uint8_t>(payload & 0xFF);
  d[1] = static_cast<uint8_t>((payload >> 8) & 0x3F);
  d[3] = 0x80;
  d[11] = 0x10;
}

// Bank n as the ADC wrote it: any bytes, the same every time, and no two banks alike.
static std::vector<uint8_t> bank_bytes(uint32_t n) {
  std::vector<uint8_t> b(kBankBytes);
  uint64_t x = 0x9E3779B97F4A7C15ull * (n + 1);
  for (size_t i = 0; i < kBankBytes; i += 8) {
    x ^= x << 13, x ^= x >> 7, x ^= x << 17;
    std::memcpy(&b[i], &x, 8);
  }
  return b;
}

// A half of the ring in a synthetic run (StreamCfg::synthetic: the host fills both halves with a pattern and the
// ADC stays off, so the stream can check every byte it hands on: BankInfo::pattern_bad). The pattern is wifi-sdr's
// (fill() in stream88xx.cpp), and in it what the onboard program writes as it sends: each data packet's
// descriptor in the 24 bytes ahead of it, and its mark in the last sample.
static std::vector<uint8_t> pattern_bytes(int half) {
  std::vector<uint8_t> b(kBankBytes);
  for (size_t i = 0; i < kBankBytes; i++) {
    uint32_t x = static_cast<uint32_t>(i) * 0x9E3779B1u ^ (half ? 0x5bd1e995u : 0x1b873593u);
    x ^= x >> 15;
    x *= 0x2c1b3c6du;
    b[i] = static_cast<uint8_t>(x >> 24);
  }
  for (size_t k = 0; k < 4; k++) desc(&b[kPrefix + k * kChunk - 24], kChunk);
  const uint8_t mark[8] = {0xE1, 0xF1, 0x47, 0x5E, 0xA5, 0xA5, 0xA5, 0xA5};
  std::memcpy(&b[kBankBytes - 8], mark, 8);
  return b;
}

static Xfer head(const Xfer &x, size_t n) { return Xfer(x.begin(), x.begin() + static_cast<std::ptrdiff_t>(n)); }
static Xfer tail_from(const Xfer &x, size_t n) { return Xfer(x.begin() + static_cast<std::ptrdiff_t>(n), x.end()); }
template <class V> static V join(V a, const V &b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
// A piece of something: n bytes that begin like samples, or with zeros as the pieces a pulse leaves do.
static Xfer piece(size_t n, bool zeros = true) {
  Xfer x(n);
  for (size_t i = 0; i < n; i++) x[i] = zeros && i < 32 ? 0 : static_cast<uint8_t>(0x51 + i * 7);
  return x;
}

// A run as the chip sends it: bank after bank, four data packets and a trailer each, a transfer a packet. A test
// puts the transfers together by hand where the stream was broken, and calls done() as the chip goes on to its
// next bank.
enum class Layout {
  Continuous,  // the ADC goes round the ring's two halves, a bank from each in turn
  Gapped,      // StreamCfg::gapped: one bank is captured, sent, and the next begun, always in the first half
  Synthetic,   // StreamCfg::synthetic: the host's pattern in both halves, the ADC off
};

struct Stream {
  int rate_sel;
  uint32_t period5;                  // a bank, in fifths of a us
  Layout layout;
  std::vector<Xfer> x;
  uint32_t n = 0;                    // the chip's number for the bank it is at
  uint32_t pulses = 0, skipped = 0;  // its counts, as its trailers carry them

  explicit Stream(int rate = 1, Layout l = Layout::Continuous) : rate_sel(rate), period5(512u << rate), layout(l) {}
  int half_of(uint32_t bank) const { return layout == Layout::Gapped ? 0 : static_cast<int>(bank & 1); }
  std::vector<uint8_t> bytes_of(uint32_t bank) const {  // a bank as it stands in the ring when it is sent
    return layout == Layout::Synthetic ? pattern_bytes(half_of(bank)) : bank_bytes(bank);
  }
  const std::vector<uint8_t> &bytes() const {  // bank n's (kept: each packet of a bank asks for them)
    if (kept.empty() || kept_n != n) kept = bytes_of(n), kept_n = n;
    return kept;
  }
  Xfer part(int k) const {  // data packet k of bank n
    Xfer p(kData);
    desc(p.data(), kChunk);
    std::memcpy(p.data() + 24, bytes().data() + kPrefix + static_cast<size_t>(k) * kChunk, kChunk);
    return p;
  }
  // The trailer of bank n, started late_us after it was due (a Pixel 8 Pro: ~10 us, and a packet in ~43).
  Xfer trl(int late_us = 10) const {
    Xfer t(kTrl);
    desc(t.data(), kTrailerPayload);
    const std::vector<uint8_t> &b = bytes();
    std::memcpy(t.data() + 24, b.data(), kPrefix);
    wsdr::TrailerStamps ts{};
    ts.seq = n;
    ts.target5 = 5000 + n * period5;
    ts.start5 = ts.target5 + 5u * static_cast<uint32_t>(late_us);
    for (int k = 0; k < 4; k++) ts.taken5[k] = ts.start5 + 215u * static_cast<uint32_t>(k + 1);
    ts.end5 = ts.taken5[3] + 20;
    ts.pulses = pulses;
    ts.skipped = skipped;
    std::memcpy(t.data() + 24 + kPrefix, &ts, sizeof ts);
    return t;
  }
  void put(Xfer t) { x.push_back(std::move(t)); }
  void done() { n++; }
  void whole(int count = 1) {  // banks as they should come
    for (int i = 0; i < count; i++) {
      for (int k = 0; k < 4; k++) put(part(k));
      put(trl());
      done();
    }
  }
  void skip(uint32_t count) {  // the onboard program is too late for these banks and does not send them
    n += count;
    skipped += count;
  }
  void parts(int from, int to) {  // data packets from..to - 1 of bank n
    for (int k = from; k < to; k++) put(part(k));
  }
  // Data packet k of bank n freed by a pulse `at` bytes in: those bytes, then all of it again (two transfers).
  void twice(int k, size_t at) {
    const Xfer p = part(k);
    put(join(head(p, at), head(p, kFull - at)));
    put(tail_from(p, kFull - at));
  }
  void short_bank(int got) {  // the chip sends the trailer after `got` data packets
    parts(0, got);
    put(trl());
    done();
  }

  mutable std::vector<uint8_t> kept;  // bytes()'s
  mutable uint32_t kept_n = 0;
};

// ------------------------------------------------------------------------- the host's side: what comes out

struct Run {
  Banks banks;             // the numbers of the banks handed on, in order
  unsigned wrong = 0;      // banks handed on whose bytes or half of the ring are not that bank's
  uint32_t first_wrong = 0;
  unsigned drops = 0;      // banks reported lost (StreamCfg::on_drop), the first of a run among them
  unsigned start_drops = 0;  // ... of them, reported as among the first of the run
  unsigned unwedged = 0;   // pulses reported (StreamCfg::on_unwedge)
  wsdr::StreamStats st;
  std::string error;       // what ended the run, if anything did
  uint32_t next = 0;       // the bank the framing was at when the transfers ran out
  // every bank the chip went through is either handed on or counted as lost
  bool accounts_for(uint32_t chip_banks) const { return error.empty() && banks.size() + drops == chip_banks; }
};

static Run feed(const Stream &s) {
  Run r;
  wsdr::StreamCfg c;
  c.la.rate_sel = s.rate_sel;
  c.guard_us = s.rate_sel == 1 && s.layout != Layout::Gapped ? 4 : 20;  // the Receiver's
  c.gapped = s.layout == Layout::Gapped;
  c.synthetic = s.layout == Layout::Synthetic;
  c.on_drop = [&](bool at_start) { r.drops++, r.start_drops += at_start; };
  c.on_unwedge = [&] { r.unwedged++; };
  BankAssembler as(c, r.st);
  try {
    for (const Xfer &t : s.x) {
      if (!as.feed(t.data(), static_cast<int>(t.size()))) continue;
      const wsdr::BankInfo &bi = as.info();
      r.banks.push_back(bi.seq);
      const bool wrong = std::memcmp(as.bank(), s.bytes_of(bi.seq).data(), kBankBytes) != 0 ||
                         bi.bank != s.half_of(bi.seq) || bi.stale || bi.pattern_bad;
      if (wrong && !r.wrong++) r.first_wrong = bi.seq;
    }
  } catch (const std::exception &e) {
    r.error = e.what();
  }
  r.next = as.seq();
  return r;
}

static Banks range(uint32_t from, uint32_t to, Banks but = {}) {  // from..to - 1, without `but`
  Banks b;
  for (uint32_t i = from; i < to; i++) {
    bool skip = false;
    for (const uint32_t x : but) skip |= x == i;
    if (!skip) b.push_back(i);
  }
  return b;
}

static bool starts_with(const std::string &s, const char *with) { return s.rfind(with, 0) == 0; }
static bool ends_with(const std::string &s, const std::string &with) {
  return s.size() >= with.size() && s.compare(s.size() - with.size(), with.size(), with) == 0;
}

// ------------------------------------------------------------------------- a stream with nothing wrong

static void whole_stream() {
  for (const int rate : {1, 2}) {  // 40 and 20 MS/s
    Stream s(rate);
    s.whole(300);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0);
    CHECK(r.banks == range(0, 300));
    CHECK(r.drops == 0 && r.unwedged == 0 && r.next == 300);
    CHECK(r.st.banks == 300 && r.st.stale == 0);
    CHECK(r.st.strays == 0 && r.st.mid_drops == 0 && r.st.start_late_skips == 0 && r.st.cut == 0);
    CHECK(r.st.mended == 0 && r.st.skipped == 0 && r.st.resyncs == 0 && r.st.rx_pulses == 0);
    CHECK(r.st.late_max_us == 10 && r.st.ship_max_us == 176 && r.st.end_max_us == 186);
  }
  // one bank at a time, each from the ring's first half; and the host's pattern, every byte of it checked
  for (const Layout layout : {Layout::Gapped, Layout::Synthetic}) {
    Stream s(1, layout);
    s.whole(300);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0 && r.banks == range(0, 300));
    CHECK(r.drops == 0 && r.st.banks == 300 && r.st.stale == 0 && r.st.pattern_bad == 0 && r.st.strays == 0);
  }
}

// A synthetic run is how a phone shows that no wrong bank comes out (the stream checks every byte of the host's
// pattern itself). So the check must see a wrong byte, and none in a stream that slips and is put in step again.
static void synthetic_pattern() {
  // a byte that is not the pattern's, in a packet and in what the trailer carries of the bank: seen, once each
  for (const bool in_trailer : {false, true}) {
    Stream s(1, Layout::Synthetic);
    s.whole(6);
    Xfer p = s.part(2), t = s.trl();
    (in_trailer ? t[24 + 50] : p[24 + 5000]) ^= 0x01;
    s.parts(0, 2);
    s.put(p);
    s.parts(3, 4);
    s.put(t);
    s.done();
    s.whole(6);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.banks == range(0, 13) && r.st.pattern_bad == 1 && r.wrong == 1 && r.first_wrong == 6);
  }
  // not where the onboard program writes over the pattern: the descriptor ahead of a packet, the last sample
  {
    Stream s(1, Layout::Synthetic);
    s.whole(6);
    Xfer p = s.part(1), q = s.part(3);
    p[24 + kChunk - 24] ^= 0xFF;  // the next packet's descriptor
    q[24 + kChunk - 1] ^= 0xFF;   // the mark
    s.parts(0, 1);
    s.put(p);
    s.parts(2, 3);
    s.put(q);
    s.put(s.trl());
    s.done();
    s.whole(6);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.banks == range(0, 13) && r.st.pattern_bad == 0);
  }
  // a stream that slips in each of the ways that cost a bank, and is in step again each time: every bank handed on
  // is the pattern's
  Stream s(1, Layout::Synthetic);
  s.whole(6);
  s.parts(0, 4);  // no trailer
  s.done();
  s.whole(6);
  s.put(piece(8235));  // two banks unseen
  s.done();
  s.put(piece(380));
  s.done();
  s.whole(6);
  s.parts(0, 2);  // a packet cut, its trailer straight after it
  s.put(join(head(s.part(2), 9216), s.trl()));
  s.done();
  s.whole(6);
  s.parts(0, 3);  // a packet twice
  s.parts(2, 4);
  s.put(s.trl());
  s.done();
  s.whole(6);
  s.put(s.part(0));  // a packet gone, and another twice in its place
  s.parts(2, 4);
  s.put(s.part(3));
  s.put(s.trl());
  s.done();
  s.whole(6);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0 && r.st.pattern_bad == 0);
  CHECK(r.st.resyncs == 2 && r.drops == 7 && r.accounts_for(s.n));
  CHECK(r.banks == range(0, 42, {6, 7, 13, 14, 15, 21, 35}));
}

// ------------------------------------------------------------------------- what a run always got over in place

// The chip sends a bank's trailer early, a data packet or more short.
static void short_bank() {
  for (int got = 0; got < 4; got++) {
    Stream s;
    s.whole(10);
    s.short_bank(got);
    s.whole(10);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0);
    CHECK(r.banks == range(0, 21, {10}));
    CHECK(r.drops == 1 && r.st.mid_drops == 1 && r.st.resyncs == 0);
  }
  // among the first banks of a run it is the late start's, counted apart
  Stream s;
  s.whole(1);
  s.short_bank(3);
  s.whole(10);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.banks == range(0, 12, {1}));
  CHECK(r.drops == 1 && r.st.mid_drops == 0 && r.st.start_late_skips == 1);
}

// A packet freed by the onboard program's pulse comes with its first K bytes twice (K = 8192 for a wedged one;
// 6144, 13312, 14336 and others where the pulse fell on a packet that was only slow): put back together, and the
// pulse is counted from the trailer.
static void packet_twice() {
  for (const size_t at : {size_t{1024}, size_t{6144}, size_t{8192}, size_t{13312}, size_t{14336}, size_t{15360}}) {
    for (int k = 0; k < 4; k++) {
      if (at == 15360 && k != 3) continue;  // (there a packet's own start is told from the packet before by its bytes)
      Stream s;
      s.whole(6);
      s.parts(0, k);
      s.twice(k, at);
      s.parts(k + 1, 4);
      s.pulses++;
      s.put(s.trl());
      s.done();
      s.whole(6);
      const Run r = feed(s);
      CHECK(r.error.empty() && r.wrong == 0);
      CHECK(r.banks == range(0, 13));
      CHECK(r.drops == 0 && r.st.mended == 1 && r.unwedged == 1 && r.st.rx_pulses == 1);
    }
  }
  // its own start at 15360 too, when the bytes say so
  Stream s;
  s.whole(6);
  s.twice(0, 15360);
  s.parts(1, 4);
  s.put(s.trl());
  s.done();
  s.whole(6);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0 && r.banks == range(0, 13) && r.st.mended == 1);
}

// A packet short of its last 1016 bytes: nothing ends its transfer, and the next packet runs on in it. The bank
// cannot be completed; the next one can.
static void packet_cut() {
  for (int k = 0; k < 3; k++) {  // the packet after it in the same transfer
    Stream s;
    s.whole(6);
    s.parts(0, k);
    const Xfer cut = head(s.part(k), 15360), after = s.part(k + 1);
    s.put(join(cut, head(after, 1024)));
    s.put(tail_from(after, 1024));
    s.parts(k + 2, 4);
    s.put(s.trl());
    s.done();
    s.whole(6);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0);
    CHECK(r.banks == range(0, 13, {6}));
    CHECK(r.drops == 1 && r.st.cut == 1 && r.st.mid_drops == 1 && r.st.mended == 0);
  }
  // a bank's last data packet cut so has its trailer straight after it: 15552 bytes
  Stream s;
  s.whole(6);
  s.parts(0, 3);
  s.put(join(head(s.part(3), 15360), s.trl()));
  s.done();
  s.whole(6);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, 13, {6}));
  CHECK(r.drops == 1 && r.st.cut == 1 && r.st.mid_drops == 1 && r.st.strays == 0);
}

// The onboard program does not send a bank it is too late for: the next trailer's number and its count of skipped
// banks say so, and the bank that comes with it is whole.
static void chip_skips() {
  Stream s;
  s.whole(8);
  s.skip(3);
  s.whole(8);
  s.skip(1);
  s.whole(8);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, 28, {8, 9, 10, 19}));
  CHECK(r.drops == 4 && r.st.skipped == 4 && r.st.mid_drops == 4 && r.st.resyncs == 0);
  CHECK(r.accounts_for(s.n));
  // the chip's count of skipped banks moves while its number is in step: the bank is the one of its number and is
  // handed on, and the count goes on from the chip's, so the next skip is the one bank it is
  Stream t;
  t.whole(8);
  t.skipped += 2;
  t.whole(5);
  t.skip(1);
  t.whole(5);
  const Run v = feed(t);
  CHECK(v.error.empty() && v.wrong == 0 && v.banks == range(0, 19, {13}) && v.drops == 1 && v.st.skipped == 3);
  // a pause of the host can cost hundreds at one go (the chip waits on a full queue): still one hole, no new start
  Stream p;
  p.whole(8);
  p.skip(900);
  p.whole(8);
  const Run q = feed(p);
  CHECK(q.error.empty() && q.banks == join(range(0, 8), range(908, 916)) && q.drops == 900);
}

// What is none of the stream's is skipped: a foreign 134-byte packet that has the C2H bit, bare descriptors and
// odd pieces after a pause of the host, a full transfer that the rest of a packet does not follow. The bank they
// were in goes on if it has all its packets.
static void strays() {
  Stream s;
  s.whole(6);
  s.parts(0, 2);
  Xfer foreign = piece(134, false);
  foreign[11] = 0x10;
  s.put(foreign);
  s.put(piece(24));
  s.put(piece(4021));
  s.put(piece(12475));
  s.put(piece(kFull, false));  // nothing of a packet follows it
  s.parts(2, 4);
  s.put(s.trl());
  s.done();
  s.whole(6);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, 13));
  CHECK(r.drops == 0 && r.st.strays == 5);
  // a piece in place of a packet: its bank comes short and is dropped
  Stream t;
  t.whole(6);
  t.parts(0, 2);
  t.put(piece(8349));
  t.parts(3, 4);
  t.put(t.trl());
  t.done();
  t.whole(6);
  const Run q = feed(t);
  CHECK(q.error.empty() && q.wrong == 0);
  CHECK(q.banks == range(0, 13, {6}));
  CHECK(q.drops == 1 && q.st.strays == 1);
}

// A bank that went out after the ADC was back in it, by the chip's own stamps, and a data packet whose descriptor
// the ADC has overwritten: dropped, with all their packets read.
static void late_and_overwritten() {
  Stream s;  // 40 MS/s: part 0 may start until 181 us after due
  s.whole(6);
  s.parts(0, 4);
  s.put(s.trl(300));
  s.done();
  s.whole(6);
  s.parts(0, 2);
  Xfer over = s.part(2);
  std::memset(over.data(), 0x33, 24);
  over[11] = 0x10;
  s.put(over);
  s.parts(3, 4);
  s.put(s.trl());
  s.done();
  s.whole(6);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, 20, {6, 13}));
  CHECK(r.drops == 2 && r.st.mid_drops == 2);
  // 20 MS/s gives a bank twice the time: 300 us after due is in time there
  Stream t(2);
  t.whole(6);
  t.parts(0, 4);
  t.put(t.trl(300));
  t.done();
  t.whole(6);
  const Run q = feed(t);
  CHECK(q.error.empty() && q.banks == range(0, 13) && q.drops == 0);
}

// ------------------------------------------------------------------------- a trailer stamp that is no time

// The trailer of bank n with one of its stamps put off5 fifths of a us from when the bank was due, as the chip's
// 32-bit count wraps: 0 when part 0 started, 1 to 3 when parts 0 to 2 had been taken (when parts 1 to 3 started),
// 4 when the last had gone, 5 when part 3 had been taken (which the stream does not go by); 6 moves when the bank
// was due, so that every stamp is off5 further from it.
static Xfer trl_stamp(const Stream &s, int which, uint32_t off5) {
  Xfer t = s.trl();
  wsdr::TrailerStamps ts;
  std::memcpy(&ts, t.data() + 24 + kPrefix, sizeof ts);
  uint32_t *const at[6] = {&ts.start5, &ts.taken5[0], &ts.taken5[1], &ts.taken5[2], &ts.end5, &ts.taken5[3]};
  if (which < 6) *at[which] = ts.target5 + off5;
  else ts.target5 -= off5;
  std::memcpy(t.data() + 24 + kPrefix, &ts, sizeof ts);
  return t;
}

// What the framing writes to stderr while f runs, line by line (through a temporary file, so that no amount of it
// can block f).
template <class F> static std::vector<std::string> logged(F f) {
  std::fflush(stderr);
  FILE *const tmp = std::tmpfile();
  if (!tmp) return {};
  const int saved = dup(2);
  dup2(fileno(tmp), 2);
  f();
  std::fflush(stderr);
  dup2(saved, 2);
  close(saved);
  std::string all;
  std::rewind(tmp);
  char buf[4096];
  for (size_t n; (n = std::fread(buf, 1, sizeof buf, tmp)) > 0;) all.append(buf, n);
  std::fclose(tmp);
  std::vector<std::string> lines;
  for (size_t at = 0, nl; (nl = all.find('\n', at)) != std::string::npos; at = nl + 1)
    lines.push_back(all.substr(at, nl - at));
  return lines;
}

// Play RX (Uncle-Wade's fork) twice saw bank 8 of a run read "part 1 started 429280460 us after due", on Windows at
// 40 MS/s: 2^31 ticks less ~1 M, a stamp that is no time. Such a bank is dropped, whichever of the five stamps the
// stream goes by it is and whichever way it is off, in every layout: not judged late (a stamp as far before its
// due time is not late, and the bank went on with it), counted in StreamStats::bogus_stamps and not as a late bank,
// and none of its times handed on. The run goes on, and the banks around it come out whole.
static void stamp_no_time() {
  constexpr uint32_t kLogged5 = 429280460u * 5;  // the fork's log line, in fifths of a us
  constexpr uint32_t kLimit5 = 5000000;          // 1 s (kStampSane5 in stream88xx.cpp)
  for (const Layout layout : {Layout::Continuous, Layout::Gapped, Layout::Synthetic}) {
    for (const int rate : {1, 2}) {  // 40 and 20 MS/s
      for (int which = 0; which < 5; which++) {
        for (const uint32_t off5 : {kLogged5, 0u - kLogged5, 0x80000000u}) {
          Stream s(rate, layout);
          s.whole(8);
          s.parts(0, 4);
          s.put(trl_stamp(s, which, off5));
          s.done();
          s.whole(8);
          const Run r = feed(s);
          CHECK(r.error.empty() && r.wrong == 0 && r.banks == range(0, 17, {8}));
          CHECK(r.drops == 1 && r.start_drops == 0 && r.accounts_for(s.n));
          CHECK(r.st.bogus_stamps == 1 && r.st.mid_drops == 0 && r.st.start_late_skips == 0 && r.st.resyncs == 0);
          CHECK(r.st.banks == 16 && r.st.late_max_us == 10 && r.st.ship_max_us == 176 && r.st.end_max_us == 186);
        }
      }
    }
  }
  // At the limit and one fifth of a us past it, either way. At the limit a stamp is a time: after due, the bank is
  // late in a continuous run (the ADC was back in it long before) and dropped as such, and in a gapped one handed
  // on with its times (there the ADC is stopped while a bank ships); before due, handed on in both.
  for (const Layout layout : {Layout::Continuous, Layout::Gapped}) {
    for (const int rate : {1, 2}) {
      for (int which = 0; which < 5; which++) {
        for (const int sign : {1, -1}) {
          for (const uint32_t past : {0u, 1u}) {
            Stream s(rate, layout);
            s.whole(8);
            s.parts(0, 4);
            const uint32_t off5 = kLimit5 + past;
            s.put(trl_stamp(s, which, sign > 0 ? off5 : 0u - off5));
            s.done();
            s.whole(8);
            const Run r = feed(s);
            CHECK(r.error.empty() && r.wrong == 0 && r.accounts_for(s.n));
            if (past) {
              CHECK(r.banks == range(0, 17, {8}) && r.drops == 1 && r.st.bogus_stamps == 1 && r.st.mid_drops == 0);
            } else if (sign > 0 && layout == Layout::Continuous) {
              CHECK(r.banks == range(0, 17, {8}) && r.drops == 1 && r.st.bogus_stamps == 0 && r.st.mid_drops == 1);
            } else {
              CHECK(r.banks == range(0, 17) && r.drops == 0 && r.st.bogus_stamps == 0);
            }
          }
        }
      }
    }
  }
  // the stamp the stream does not go by (when the last data packet had been taken): the bank is handed on; when
  // the bank was due, off itself: every stamp is no time
  for (const int which : {5, 6}) {
    Stream s;
    s.whole(8);
    s.parts(0, 4);
    s.put(trl_stamp(s, which, kLogged5));
    s.done();
    s.whole(8);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0 && r.accounts_for(s.n));
    CHECK(r.banks == (which == 5 ? range(0, 17) : range(0, 17, {8})) && r.st.bogus_stamps == (which == 5 ? 0u : 1u));
  }
  // among the first banks of a run: dropped too, and the caller told it was one of them; not a late start's bank
  {
    Stream s;
    s.whole(1);
    s.parts(0, 4);
    s.put(trl_stamp(s, 1, kLogged5));
    s.done();
    s.whole(8);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0 && r.banks == range(0, 10, {1}));
    CHECK(r.drops == 1 && r.start_drops == 1 && r.st.start_late_skips == 0 && r.st.bogus_stamps == 1);
  }
  // with another fault on the same bank: dropped and told once. A short bank's trailer is read for its number
  // alone, so its stamps are not looked at; banks the chip skipped before it are counted as ever
  {
    Stream s;
    s.whole(8);
    s.parts(0, 2);  // a part the ADC overwrote
    Xfer over = s.part(2);
    std::memset(over.data(), 0x33, 24);
    over[11] = 0x10;
    s.put(over);
    s.parts(3, 4);
    s.put(trl_stamp(s, 0, kLogged5));
    s.done();
    s.whole(4);
    s.parts(0, 2);  // a short bank
    s.put(trl_stamp(s, 0, kLogged5));
    s.done();
    s.whole(4);
    s.skip(3);  // banks the chip skipped
    s.parts(0, 4);
    s.put(trl_stamp(s, 4, 0u - kLogged5));
    s.done();
    s.whole(4);
    s.parts(0, 1);  // bytes, then the trailer
    s.put(join(piece(3072), trl_stamp(s, 2, kLogged5)));
    s.done();
    s.whole(4);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0 && r.accounts_for(s.n));
    CHECK(r.banks == range(0, s.n, {8, 13, 18, 19, 20, 21, 26}));
    CHECK(r.drops == 7 && r.st.skipped == 3 && r.st.bogus_stamps == 3 && r.st.mid_drops == 6);
  }
  // a packet too many (the one before it again, a bit changed): the bank is given up where it came and its trailer
  // read as a short bank's, for its number alone, so its stamps are not looked at either
  for (const int k : {0, 3}) {
    Stream s;
    s.whole(6);
    s.parts(0, k + 1);
    Xfer again = s.part(k);
    again[24 + 100] ^= 0x40;
    s.put(again);
    s.parts(k + 1, 4);
    s.put(trl_stamp(s, 2, kLogged5));
    s.done();
    s.whole(6);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0 && r.accounts_for(s.n));
    CHECK(r.banks == range(0, 13, {6}) && r.drops == 1 && r.st.bogus_stamps == 0);
  }
  // A run of them. Each is a bank this side lost: the run goes on through 50 ms of them in a row, and ends as any
  // stream does that hands on nothing (BankAssembler::lost): for all its stamps say, a new start is the one thing
  // that may mend it
  for (const Layout layout : {Layout::Continuous, Layout::Gapped}) {
    for (const int rate : {1, 2}) {
      const uint32_t limit = BankAssembler::kLostRunUs * 5 / (512u << rate);
      for (const uint32_t row : {limit, limit + 1}) {
        Stream s(rate, layout);
        s.whole(8);
        for (uint32_t i = 0; i < row; i++) {
          s.parts(0, 4);
          s.put(trl_stamp(s, static_cast<int>(i % 5), i & 1 ? kLogged5 : 0u - kLogged5));
          s.done();
        }
        s.whole(8);
        const Run r = feed(s);
        CHECK(r.wrong == 0 && r.st.mid_drops == 0);
        if (row == limit) {
          CHECK(r.error.empty() && r.banks == join(range(0, 8), range(8 + row, 16 + row)) && r.drops == row);
          CHECK(r.st.bogus_stamps == row && r.accounts_for(s.n));
        } else {
          CHECK(starts_with(r.error, "framing: bank ") &&
                ends_with(r.error, " banks lost in a row, the last for a trailer stamp that is no time"));
          CHECK(r.banks == range(0, 8) && r.drops == limit && r.st.bogus_stamps == row);
        }
      }
      // ... and more than nine in ten of the last 200 ms, with a bank whole now and then
      Stream s(rate, layout);
      s.whole(8);
      for (int i = 0; i < 3000; i++) {
        if (i % 50 == 49) {
          s.whole(1);
        } else {
          s.parts(0, 4);
          s.put(trl_stamp(s, 0, kLogged5));
          s.done();
        }
      }
      const Run r = feed(s);
      CHECK(ends_with(r.error, " banks lost, the last for a trailer stamp that is no time") &&
            r.error.find("in a row") == std::string::npos);
      CHECK(r.wrong == 0);
    }
  }
  // the log: the first 8 and every 100th, with the stamps as they came
  Stream s;
  s.whole(8);
  for (int i = 0; i < 500; i++) {
    s.parts(0, 4);
    s.put(trl_stamp(s, 1, kLogged5));
    s.done();
    s.whole(1);
  }
  Run r;
  const std::vector<std::string> lines = logged([&] { r = feed(s); });
  CHECK(r.error.empty() && r.wrong == 0 && r.banks.size() == 508 && r.st.bogus_stamps == 500 && r.accounts_for(s.n));
  std::vector<std::string> told;
  for (const std::string &l : lines)
    if (l.find("a trailer stamp that is no time") != std::string::npos) told.push_back(l);
  CHECK(told.size() == 13);
  if (told.size() == 13) {
    CHECK(starts_with(told[0], "stream: bank 8: a trailer stamp that is no time, dropped (1 this run): due 00003388, "
                               "parts started 000033ba 7fefb384 00003568 0000363f, taken 00003716, ended 0000372a"));
    CHECK(starts_with(told[7], "stream: bank 22: ") && told[7].find("(8 this run)") != std::string::npos);
    CHECK(starts_with(told[8], "stream: bank 206: ") && told[8].find("(100 this run)") != std::string::npos);
    CHECK(starts_with(told[12], "stream: bank 1006: ") && told[12].find("(500 this run)") != std::string::npos);
  }
}

// ------------------------------------------------------------------------- what used to end the run

// A trailer at the end of a transfer, after K x 1024 bytes of what ran on into it. On a throttled Pixel 8 Pro at
// 40 MS/s the strays logged just before a new start had these lengths; the trailer went unseen with them, and
// the next bank's packets were then counted as this one's until one stood where the trailer was due.
static void trailer_after_a_cut_packet() {
  // a data packet cut at K, the trailer straight after it: 6336, 9408, 11456 bytes at the last packet
  for (const size_t at : {size_t{6144}, size_t{9216}, size_t{11264}, size_t{15360}}) {
    for (int k = 0; k < 4; k++) {  // (the chip ends the bank there, whichever packet it was)
      Stream s;
      s.whole(6);
      s.parts(0, k);
      s.put(join(head(s.part(k), at), s.trl()));
      s.done();
      s.whole(6);
      const Run r = feed(s);
      CHECK(r.error.empty() && r.wrong == 0);
      CHECK(r.banks == range(0, 13, {6}));
      CHECK(r.drops == 1 && r.st.cut == 1 && r.st.mid_drops == 1 && r.st.resyncs == 0);
      CHECK(r.accounts_for(s.n));
    }
  }
  // bytes that are no packet's start, then the trailer: 1216, 2240 and 8384 bytes where the last packet was due,
  // 12480 where the trailer was (the bank had its four packets: still not handed on, nothing accounts for the bytes)
  const std::pair<int, size_t> seen[] = {{3, 1024}, {3, 2048}, {3, 8192}, {4, 12288}};
  for (const auto &[k, at] : seen) {
    Stream s;
    s.whole(6);
    s.parts(0, k);
    s.put(join(piece(at, false), s.trl()));
    s.done();
    s.whole(6);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0);
    CHECK(r.banks == range(0, 13, {6}));
    CHECK(r.drops == 1 && r.st.mid_drops == 1 && r.st.strays == 1 && r.st.cut == 0);
  }
  // only a trailer's descriptor in the right place makes one: 1216 bytes of samples are a stray
  Stream s;
  s.whole(6);
  s.parts(0, 2);
  s.put(piece(1216, false));
  s.parts(2, 4);
  s.put(s.trl());
  s.done();
  s.whole(6);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.banks == range(0, 13) && r.st.strays == 1);
}

// A bank's trailer never comes (it went with a stray of a length that says nothing), and the next bank's first
// packet stands where it was due: "framing: bank N part 4 len 16376", 168 of the 251 new starts on record. The
// bank is not handed on unchecked. Nor is the next: it did not begin after a trailer, so which packet its first
// one was is a guess. Its trailer puts the stream in step again: two banks, where the new start cost ~475.
static void no_trailer() {
  Stream s;
  s.whole(6);
  s.parts(0, 4);
  s.put(piece(4337));  // where the trailer went
  s.done();
  s.whole(6);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, 13, {6, 7}));
  CHECK(r.drops == 2 && r.st.mid_drops == 2 && r.st.resyncs == 1);
  CHECK(r.accounts_for(s.n));
  // the next bank's first packet may itself come with its start twice: "part 4 len 16384"
  Stream t;
  t.whole(6);
  t.parts(0, 4);
  t.done();
  t.twice(0, 11264);
  t.parts(1, 4);
  t.put(t.trl());
  t.done();
  t.whole(6);
  const Run q = feed(t);
  CHECK(q.error.empty() && q.wrong == 0);
  CHECK(q.banks == range(0, 14, {6, 7}));
  CHECK(q.drops == 2 && q.st.mended == 1);
  // and among the first banks of a run
  Stream u;
  u.whole(2);
  u.parts(0, 4);
  u.done();
  u.whole(6);
  const Run v = feed(u);
  CHECK(v.error.empty() && v.banks == range(0, 9, {2, 3}) && v.drops == 2 && v.st.start_late_skips == 2);
}

// The packet standing where the trailer was due need not be the next bank's first. A stray took two packets and
// the trailer of bank 6, so two packets of bank 7 were counted as bank 6's. No mix of the two is handed on, and
// bank 7's own trailer, which comes early for what is taken to be bank 7, puts the stream in step.
static void no_trailer_and_packets_missing() {
  Stream s;
  s.whole(6);
  s.parts(0, 2);
  s.put(piece(12712));
  s.done();
  s.whole(8);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, 15, {6, 7}));
  CHECK(r.drops == 2 && r.accounts_for(s.n));
}

// A data packet of a bank comes twice, whole (a pulse just as it had gone). The second is the first over again,
// byte for byte, which the next packet's samples never are: skipped, and the bank is whole.
static void packet_twice_whole() {
  for (int k = 0; k < 4; k++) {
    Stream s;
    s.whole(6);
    s.parts(0, k + 1);
    s.parts(k, 4);
    s.put(s.trl());
    s.done();
    s.whole(6);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0);
    CHECK(r.banks == range(0, 13));
    CHECK(r.drops == 0 && r.st.strays == 1 && r.st.resyncs == 0);
  }
  // with another packet of the bank gone, the copy does not stand in its place: four packets with their
  // descriptor and a trailer in step, and no bank handed on with a quarter of it wrong
  for (int gone = 0; gone < 4; gone++) {
    for (int twice = 0; twice < 4; twice++) {
      if (twice == gone) continue;
      Stream s;
      s.whole(6);
      for (int i = 0; i < 4; i++) {
        if (i != gone) s.put(s.part(i));
        if (i == twice) s.put(s.part(i));
      }
      s.put(s.trl());
      s.done();
      s.whole(6);
      const Run r = feed(s);
      CHECK(r.error.empty() && r.wrong == 0);
      CHECK(r.banks == range(0, 13, {6}));
      CHECK(r.drops == 1 && r.st.mid_drops == 1 && r.st.strays == 1 && r.accounts_for(s.n));
    }
  }
}

// A bank with a packet too many that is not the one before it over again (the same packet with the ADC back in it
// by the second time; a packet of a data packet's length that is not the stream's). The fifth stands where the
// trailer is due, the bank is given up, and then its trailer comes. That trailer is the given-up bank's: one bank
// lost, the count is not moved on by it, and the next bank begins after a trailer. It is one bank in the stream's
// own counts too, as in what the caller is told.
static void a_packet_too_many() {
  for (int k = 0; k < 4; k++) {
    Stream s;
    s.whole(6);
    s.parts(0, k + 1);
    Xfer again = s.part(k);
    again[24 + 100] ^= 0x40;
    s.put(again);
    s.parts(k + 1, 4);
    s.put(s.trl());
    s.done();
    s.whole(6);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0);
    CHECK(r.banks == range(0, 13, {6}));
    CHECK(r.drops == 1 && r.st.mid_drops == 1 && r.st.resyncs == 1 && r.accounts_for(s.n));
  }
  // what stood where the trailer was due was itself dropped, as a packet the ADC had overwritten, before the
  // trailer showed whose it was: still one bank
  {
    Stream s;
    s.whole(6);
    s.parts(0, 4);
    Xfer odd = s.part(0);
    std::memset(odd.data(), 0x33, 24);
    odd[11] = 0x10;
    s.put(odd);
    s.put(s.trl());
    s.done();
    s.whole(6);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0 && r.banks == range(0, 13, {6}));
    CHECK(r.drops == 1 && r.st.mid_drops == 1 && r.st.start_late_skips == 0 && r.accounts_for(s.n));
  }
  // among the first banks of a run, where a lost bank is counted apart
  {
    Stream s;
    s.whole(1);
    s.parts(0, 4);
    Xfer again = s.part(3);
    again[24 + 100] ^= 0x40;
    s.put(again);
    s.put(s.trl());
    s.done();
    s.whole(8);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0 && r.banks == range(0, 10, {1}));
    CHECK(r.drops == 1 && r.start_drops == 1 && r.st.start_late_skips == 1 && r.st.mid_drops == 0);
  }
}

// A trailer comes twice (not on record from a phone: the next bank's trailer would have been one behind the count,
// and no new start was for that). The copy reads as a bank that came with no packets and is counted as one, so the
// count is a bank ahead of the chip's. The next bank's trailer, one behind it, puts the count right: that bank is
// the one the copy was counted for, and it is not handed on. One bank, where it was a new start.
static void trailer_twice() {
  Stream s;
  s.whole(8);
  s.parts(0, 4);
  const Xfer t = s.trl();
  s.put(t);
  s.put(t);
  s.done();
  s.whole(8);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, 17, {9}));
  CHECK(r.drops == 1 && r.st.mid_drops == 1 && r.st.resyncs == 1 && r.accounts_for(s.n));
  // what the copy must not lead to. With the count a bank ahead, a bank that comes without its trailer ends on
  // the trailer of the one after it (here a bank that is its trailer alone), and the count agrees with that
  // number by chance: four packets with their descriptor and a trailer in step, of two banks
  Stream u;
  u.whole(8);
  u.parts(0, 4);
  const Xfer v = u.trl();
  u.put(v);
  u.put(v);
  u.done();
  u.short_bank(0);
  u.parts(0, 4);
  u.done();
  u.short_bank(0);
  u.whole(8);
  const Run q = feed(u);
  CHECK(q.error.empty() && q.wrong == 0);
  CHECK(q.banks == join(range(0, 9), range(12, 20)));
  CHECK(q.drops == 3 && q.accounts_for(u.n));
  // any trailer of a short bank that the count cannot place leaves it a guess: one numbered 0 (as the trailers of
  // 17 whole banks were on a Pixel, cause not known) is left unread as ever, and the bank after it is not handed on
  Stream w;
  w.whole(8);
  w.parts(0, 3);
  const Stream zero;
  w.put(zero.trl());
  w.done();
  w.whole(8);
  const Run x = feed(w);
  CHECK(x.error.empty() && x.wrong == 0);
  CHECK(x.banks == range(0, 17, {8, 9}));
  CHECK(x.drops == 2 && x.st.resyncs == 1 && x.accounts_for(w.n));
}

// Banks went by unseen, their packets and trailers in strays: "trailer seq 754 != 752", 40 of the 251 new starts,
// the trailer 1 to 6 banks ahead. The bank in hand goes with them, since its packets may be of more than one
// bank, and the count is the trailer's from there.
static void trailer_ahead() {
  for (const uint32_t unseen : {1u, 2u, 6u, BankAssembler::kMaxResync}) {
    Stream s;
    s.whole(8);
    for (uint32_t i = 0; i < unseen; i++) {
      s.put(piece(8235));
      s.done();
    }
    s.whole(8);
    const Run r = feed(s);
    CHECK(r.error.empty() && r.wrong == 0);
    CHECK(r.banks == join(range(0, 8), range(8 + unseen + 1, 16 + unseen)));
    CHECK(r.drops == unseen + 1 && r.st.resyncs == 1 && r.accounts_for(s.n));
  }
  // the mix that must never be handed on: two packets of bank 8, then (all else in strays) two of bank 9 and
  // bank 9's trailer, four packets and a trailer in all
  Stream s;
  s.whole(8);
  s.parts(0, 2);
  s.put(piece(12186));
  s.done();
  s.put(piece(8501));
  s.parts(2, 4);
  s.put(s.trl());
  s.done();
  s.whole(8);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, 18, {8, 9}));
  CHECK(r.drops == 2 && r.st.resyncs == 1);
  // a short bank after unseen ones: its early trailer has the number, so the bank after it is whole
  Stream t;
  t.whole(8);
  t.put(piece(380));
  t.done();
  t.short_bank(3);
  t.whole(8);
  const Run q = feed(t);
  CHECK(q.error.empty() && q.wrong == 0);
  CHECK(q.banks == range(0, 18, {8, 9}));
  CHECK(q.drops == 2 && q.accounts_for(t.n));
  // skipped banks among the unseen ones are counted once
  Stream u;
  u.whole(8);
  u.put(piece(380));
  u.done();
  u.skip(2);
  u.whole(8);
  const Run v = feed(u);
  CHECK(v.error.empty() && v.wrong == 0);
  CHECK(v.banks == join(range(0, 8), range(12, 19)));
  CHECK(v.drops == 4 && v.st.skipped == 2 && v.accounts_for(u.n));
  // a trailer ahead by fewer banks than the chip says it skipped, which is no reason to end the run. The chip
  // skips four banks, and the bank after them has a packet too many (here one of the stream's before its first):
  // its fifth packet stands where the trailer is due and a bank is given up there, so the count is a bank ahead of
  // the chip's, and the trailer three ahead of the count. Five banks lost, as the chip went through five.
  Stream w;
  w.whole(8);
  w.skip(4);
  w.n--;
  w.put(w.part(3));
  w.n++;
  w.whole(9);
  const Run y = feed(w);
  CHECK(y.error.empty() && y.wrong == 0);
  CHECK(y.banks == join(range(0, 8), range(13, 21)));
  CHECK(y.drops == 5 && y.st.skipped == 4 && y.st.resyncs == 2 && y.accounts_for(w.n));
  // ... nor is a count of skipped banks that is simply not the step of the number (5 against 3): the number is
  // gone by, the banks to it and the one in hand are counted, none of them handed on
  Stream z;
  z.whole(8);
  z.skip(3);
  z.skipped += 2;
  z.whole(8);
  const Run a = feed(z);
  CHECK(a.error.empty() && a.wrong == 0);
  CHECK(a.banks == join(range(0, 8), range(12, 19)));
  CHECK(a.drops == 4 && a.st.skipped == 5 && a.st.resyncs == 1 && a.accounts_for(z.n));
}

// Short banks close together: more than four, each within 64 banks of the one before, used to end the run (24 of
// the 251 new starts; on a throttled Pixel a spell has a tenth to a quarter of its banks short for 0.1 to 0.4 s,
// and the new start did not end the spell). Each costs its own bank.
static void many_short_banks() {
  Stream s;
  s.whole(8);
  Banks lost;
  for (int i = 0; i < 40; i++) {
    lost.push_back(s.n);
    s.short_bank(3);
    s.whole(i % 4);  // one bank in two to one in four short, some back to back
  }
  s.whole(8);
  const Run r = feed(s);
  CHECK(r.error.empty() && r.wrong == 0);
  CHECK(r.banks == range(0, s.n, lost));
  CHECK(r.drops == 40 && r.st.mid_drops == 40 && r.accounts_for(s.n));
}

// ------------------------------------------------------------------------- what still ends the run

static void still_ends_the_run() {
  // a trailer with number 0 mid-run (17 of the 251, cause not known), its counts zero too: no pulses reported
  {
    Stream s;
    s.whole(8);
    s.pulses = 5;
    s.whole(8);
    s.parts(0, 4);
    Stream zero;
    s.put(zero.trl());
    const Run r = feed(s);
    CHECK(r.error == "trailer seq 0 != 16" && r.banks == range(0, 16) && r.unwedged == 5 && r.wrong == 0);
  }
  // a trailer behind the count
  {
    Stream s;
    s.whole(8);
    s.n = 6;
    s.whole(1);
    const Run r = feed(s);
    CHECK(r.error == "trailer seq 6 != 8" && r.banks == range(0, 8) && r.wrong == 0);
  }
  // one further ahead than a slip leaves it
  {
    Stream s;
    s.whole(8);
    s.n += BankAssembler::kMaxResync + 1;
    s.whole(1);
    const Run r = feed(s);
    CHECK(r.error == "trailer seq 73 != 8" && r.banks == range(0, 8));
  }
  // the chip's counts running backwards, with the number in step
  {
    Stream s;
    s.pulses = 9;
    s.whole(8);
    s.pulses = 3;
    s.whole(1);
    const Run r = feed(s);
    CHECK(starts_with(r.error, "trailer of bank 8: ") && r.banks == range(0, 8) && r.unwedged == 9);
  }
  // a packet that is none of the stream's where a data packet is due, and where the trailer is
  for (int k : {1, 4}) {
    Stream s;
    s.whole(8);
    s.parts(0, k);
    Xfer odd = s.trl();
    odd[0] ^= 0xFF;
    s.put(odd);
    const Run r = feed(s);
    CHECK(starts_with(r.error, k == 1 ? "framing: bank 8 part 1 len 192" : "framing: bank 8 part 4 len 192"));
    CHECK(r.banks == range(0, 8));
  }
  // more strays in one bank than a pause leaves
  {
    Stream s;
    s.whole(8);
    for (int i = 0; i < 257; i++) s.put(piece(24));
    const Run r = feed(s);
    CHECK(starts_with(r.error, "framing: bank 8: more than 256 strays") && r.banks == range(0, 8));
  }
  // every bank lost: the run ends after 50 ms of them (244 banks at 40 MS/s, 122 at 20). A bank handed on begins
  // that count again
  for (const int rate : {1, 2}) {
    const uint32_t limit = BankAssembler::kLostRunUs * 5 / (512u << rate);
    CHECK(limit == (rate == 1 ? 244u : 122u));
    Stream s(rate);
    s.whole(8);
    for (int i = 0; i < 400; i++) s.short_bank(3);
    const Run r = feed(s);
    CHECK(starts_with(r.error, "framing: bank ") && ends_with(r.error, " banks lost in a row"));  // (no why)
    CHECK(r.banks == range(0, 8) && r.drops == limit && r.wrong == 0);
    Stream t(rate);
    t.whole(8);
    for (uint32_t i = 0; i < 2 * limit + 1; i++) {
      if (i == limit) t.whole(1);
      else t.short_bank(3);
    }
    t.whole(8);
    const Run q = feed(t);
    CHECK(q.error.empty() && q.banks.size() == 17 && q.drops == 2 * limit && q.accounts_for(t.n));
  }
}

// A stream that hands on a bank only now and then. Each such bank begins the count of banks lost in a row again,
// so that count never ends the run; more than nine in ten of the last 200 ms of banks lost does (976 banks at
// 40 MS/s, 488 at 20). No phone's stream is on record like this (its spells lost 9 to 27 % of their banks): it is
// for a state that only a new start would end, which an HDZero watch, with no other rate to go to, would stay in.
static void nearly_all_lost() {
  for (const int rate : {1, 2}) {
    const uint32_t span = BankAssembler::kLostSpanUs * 5 / (512u << rate);
    CHECK(span == (rate == 1 ? 976u : 488u));
    // (the lost banks of these streams are a trailer alone, the least there is to make of a short bank)
    for (const int every : {50, 20}) {  // one bank in 50 whole, 98 % lost; one in 20, 95 %
      Stream s(rate);
      s.whole(8);
      for (int i = 0; i < 20000; i++) {  // (4 s at 40 MS/s)
        if (i % every == every - 1) s.whole(1);
        else s.short_bank(0);
      }
      const Run r = feed(s);
      CHECK(starts_with(r.error, "framing: bank ") && ends_with(r.error, " banks lost"));
      CHECK(r.error.find("in a row") == std::string::npos && r.wrong == 0);
      // ... as soon as there are 200 ms of banks to go by
      CHECK(r.banks.size() + r.drops >= span - 1 && r.banks.size() + r.drops <= span);
    }
    // one in eight whole, 87.5 % lost: the run goes on, and every bank is handed on or counted
    Stream t(rate);
    t.whole(8);
    for (int i = 0; i < 6000; i++) {
      if (i % 8 == 7) t.whole(1);
      else t.short_bank(0);
    }
    const Run q = feed(t);
    CHECK(q.error.empty() && q.wrong == 0 && q.banks.size() == 758 && q.drops == 5250 && q.accounts_for(t.n));
    // banks the chip skipped are not this side's: a host that pauses so much that the chip skips 30 banks of
    // every 31, with each one that does come whole, has no broken stream for a new start to mend
    Stream u(rate);
    u.whole(8);
    for (int i = 0; i < 300; i++) {
      u.skip(30);
      u.whole(1);
    }
    const Run v = feed(u);
    CHECK(v.error.empty() && v.wrong == 0 && v.banks.size() == 308 && v.drops == 9000 && v.accounts_for(u.n));
    // ... and its skips do not hide a broken one: what the chip does send comes short nineteen times in twenty
    Stream w(rate);
    w.whole(8);
    for (int i = 0; i < 2000; i++) {
      w.skip(3);
      if (i % 20 == 19) w.whole(1);
      else w.short_bank(0);
    }
    const Run x = feed(w);
    CHECK(x.error.find(" banks lost") != std::string::npos && x.error.find("in a row") == std::string::npos);
    CHECK(x.wrong == 0 && x.banks.size() >= 8 + (span - 8) / 20 - 1 && x.banks.size() <= 8 + span / 20);
  }
}

// ------------------------------------------------------------------------- spells of everything at once

// Streams with faults thrown in at random, of every shape above, a spell of them close together and then a calm
// stretch. Whatever comes: no bank is handed on that is not, byte for byte, the bank of its number, and when the
// run has not ended, every bank the chip went through is handed on or counted.
// kinds: the first 13 are one fault to a bank; 17 adds four that are two at once (a packet gone and another twice,
// a packet of the bank before after its trailer, the trailer gone and a packet of the next bank, a short bank and
// the next one's trailer gone); 18 adds a trailer twice, which ends the run when it comes next to another fault
// that leaves the count a bank ahead (the two together leave it two ahead, and nothing says so): with it, runs may
// end. from_start: the faults begin with the run's first banks, where a late or short bank is counted apart, and
// not after five whole ones.
static void spells(uint32_t seed, int rounds, int kinds, bool from_start, Layout layout) {
  std::mt19937 rng(seed);
  const auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<uint32_t>(n)); };
  unsigned ended = 0, runs = 0, lost = 0, sent = 0;
  for (int round = 0; round < rounds; round++) {
    Stream s(round % 5 == 4 ? 2 : 1, layout);
    std::string made;  // the faults of this stream, kind.packet@bank, for a failed check to show
    s.whole(from_start ? pick(3) : 5);
    for (int spell = 0; spell < 6; spell++) {
      const int faults = 1 + pick(12);
      for (int f = 0; f < faults; f++) {
        const int k = pick(4);
        const int kind = pick(kinds);
        made += " " + std::to_string(kind) + "." + std::to_string(k) + "@" + std::to_string(s.n);
        switch (kind) {
        case 0:
          s.short_bank(k);
          break;
        case 1:  // a packet with its start twice
          s.parts(0, k);
          s.twice(k, static_cast<size_t>(1024 * (1 + pick(14))));
          s.parts(k + 1, 4);
          s.pulses++;
          s.put(s.trl());
          s.done();
          break;
        case 2:  // a packet cut, its trailer straight after
          s.parts(0, k);
          s.put(join(head(s.part(k), static_cast<size_t>(1024 * (1 + pick(15)))), s.trl()));
          s.done();
          break;
        case 3:  // the trailer gone
          s.parts(0, 4);
          if (pick(2)) s.put(piece(static_cast<size_t>(25 + pick(16000))));
          s.done();
          break;
        case 4:  // a bank, or a few, gone whole
          for (int i = 1 + pick(3); i > 0; i--) {
            s.put(piece(static_cast<size_t>(25 + pick(16000))));
            s.done();
          }
          break;
        case 5:
          s.skip(static_cast<uint32_t>(1 + pick(6)));
          break;
        case 6:  // a packet twice, whole
          s.parts(0, k + 1);
          s.parts(k, 4);
          s.put(s.trl());
          s.done();
          break;
        case 7:  // a packet and all after it gone, the trailer too
          s.parts(0, k);
          s.put(piece(static_cast<size_t>(25 + pick(16000))));
          s.done();
          break;
        case 8:  // late
          s.parts(0, 4);
          s.put(s.trl(250 + pick(400)));
          s.done();
          break;
        case 9:  // bytes, then the trailer
          s.parts(0, pick(5));
          s.put(join(piece(static_cast<size_t>(1024 * (1 + pick(15))), pick(2) != 0), s.trl()));
          s.done();
          break;
        case 10: {  // a packet gone, the others there
          for (int i = 0; i < 4; i++)
            if (i != k) s.put(s.part(i));
          s.put(s.trl());
          s.done();
          break;
        }
        case 11: {  // the packet after a cut one in its transfer
          const int at = pick(3);
          s.parts(0, at);
          const Xfer after = s.part(at + 1);
          s.put(join(head(s.part(at), 15360), head(after, 1024)));
          s.put(tail_from(after, 1024));
          s.parts(at + 2, 4);
          s.put(s.trl());
          s.done();
          break;
        }
        case 12:  // strays between a bank's packets
          s.parts(0, k);
          for (int i = pick(4); i >= 0; i--) s.put(piece(static_cast<size_t>(1 + pick(16383))));
          s.parts(k, 4);
          s.put(s.trl());
          s.done();
          break;
        case 13: {  // a packet gone and another twice: four packets between two trailers
          const int twice = (k + 1 + pick(3)) % 4;
          for (int i = 0; i < 4; i++) {
            if (i != k) s.put(s.part(i));
            if (i == twice) s.put(s.part(i));
          }
          s.put(s.trl());
          s.done();
          break;
        }
        case 14:  // the last packet of the bank before, again, after its trailer
          if (s.n == 0) break;
          s.n--;
          s.put(s.part(3));
          s.n++;
          s.whole(1);
          break;
        case 15:  // the trailer gone, and a packet of the next bank
          s.parts(0, 4);
          s.done();
          for (int i = 0; i < 4; i++)
            if (i != k) s.put(s.part(i));
          s.put(s.trl());
          s.done();
          break;
        case 16:  // a short bank, and the next one's trailer gone
          s.short_bank(k);
          s.parts(0, 4);
          s.done();
          break;
        default: {  // a trailer twice
          s.parts(0, 4);
          const Xfer t = s.trl();
          s.put(t);
          s.put(t);
          s.done();
          break;
        }
        }
        s.whole(pick(3));
      }
      s.whole(70);
    }
    const Run r = feed(s);
    runs++;
    CHECK(r.wrong == 0);
    if (r.wrong)
      std::printf("spells: seed %u, stream %d: bank %u handed on wrong; faults:%s\n", seed, round, r.first_wrong,
                  made.c_str());
    for (size_t i = 1; i < r.banks.size(); i++) CHECK(r.banks[i] > r.banks[i - 1]);
    if (!r.error.empty()) {
      ended++;
      if (kinds <= 17)
        std::printf("spells: seed %u, stream %d ended: %s; faults:%s\n", seed, round, r.error.c_str(), made.c_str());
      continue;
    }
    CHECK(r.accounts_for(s.n));
    CHECK(r.next == s.n && !r.banks.empty() && r.banks.back() == s.n - 1);
    lost += r.drops;
    sent += s.n;
  }
  // a random piece can pass for something it is not, and two faults on one bank can leave the count where
  // nothing puts it right: rare (in these streams of ~35 faults each, none, but for those with a trailer twice)
  if (kinds <= 17) CHECK(ended == 0);
  else CHECK(ended * 4 < runs);  // (six streams in seven have a trailer twice in them: by itself it ends none)
  std::printf("spells (%s, %d kinds%s, seed %u): %u streams, %u ended early, %u of %u banks lost\n",
              layout == Layout::Gapped ? "gapped" : layout == Layout::Synthetic ? "synthetic" : "continuous", kinds,
              from_start ? " from the first bank" : "", seed, runs, ended, lost, sent);
}

int main() {
  if (!std::getenv("KP_STREAM_TESTS_LOG") && !std::freopen("/dev/null", "w", stderr)) return 2;
  whole_stream();
  synthetic_pattern();
  short_bank();
  packet_twice();
  packet_cut();
  chip_skips();
  strays();
  late_and_overwritten();
  stamp_no_time();
  trailer_after_a_cut_packet();
  no_trailer();
  no_trailer_and_packets_missing();
  packet_twice_whole();
  a_packet_too_many();
  trailer_twice();
  trailer_ahead();
  many_short_banks();
  still_ends_the_run();
  nearly_all_lost();
  spells(20261210, 200, 13, false, Layout::Continuous);
  spells(1, 100, 17, true, Layout::Continuous);
  spells(2, 100, 17, true, Layout::Gapped);
  spells(3, 60, 17, true, Layout::Synthetic);
  spells(4, 60, 13, false, Layout::Gapped);
  spells(5, 100, 18, true, Layout::Continuous);
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
