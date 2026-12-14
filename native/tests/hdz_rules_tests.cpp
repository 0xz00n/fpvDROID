// kp_hdz_rules_tests: the rules the HDZero decoder goes by, each by itself on numbers, no samples (ctest:
// "hdz_rules"): the VTX's own word on its mode in its status packet, the mode a frame's symbols say and the vote on it,
// where a mode's pictures are taken from (dsp/hdz/mode.h), how a symbol's kind is told and whether it brings picture
// cells (dsp/hdz/symbol_kind.h), and what a block's bits stand for (dsp/hdz/blocks.cpp). The decoder as a whole on
// the synthetic transmitter is kp_hdz_tests' (hdz_tests.cpp).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>

#include "blocks.h"
#include "hdz_tx.h"
#include "mode.h"
#include "symbol_kind.h"
#include "tables.h"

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

// The VTX's own word on its mode, the first byte of its status packet (mode.h, kStatusModes: the goggles' bytes), and
// what the front end goes by: a status packet that names a mode the decoder does not take keeps the frames back
// (undecoded_mode; nothing else does: no packet yet, a mode the decoder takes, a byte the goggles do not know), and two
// in a row that name one of the decoder's modes of the front end's band tell it (told_mode).
static void the_vtx_says_its_mode() {
  // the bytes of the modes the decoder takes say them by the decoder's own names (which is how they count as taken),
  // and the goggles know six more
  const auto says = [](uint8_t code, const char *name) {
    const hdz::StatusMode *m = hdz::status_mode(code);
    return m && m->code == code && std::strcmp(m->name, name) == 0;
  };
  CHECK(says(0xAA, hdz::k720p60.name) && says(0x99, hdz::k720p60.name));
  CHECK(says(0x44, hdz::k540p90crop.name) && says(0x77, hdz::k1080p30.name));
  CHECK(says(0x66, "720p50") && says(0xCC, "720p30") && says(0xEE, "540p90") && says(0x55, "960x720p60") &&
        says(0x33, "540p60") && says(0xBB, "1080p24"));
  int known = 0;
  for (int c = 0; c < 256; c++) known += hdz::status_mode(uint8_t(c)) != nullptr;
  CHECK(known == 10);  // and no other byte
  for (const hdz::Mode *m : hdz::kModes) CHECK(hdz::decoder_takes(m->name));
  CHECK(!hdz::decoder_takes("720p50") && !hdz::decoder_takes("1080p24"));

  hdz::Osd link;  // the data link as the front end holds it: no status packet yet
  link.status[0] = 0xBB;
  CHECK(hdz::undecoded_mode(link) == nullptr);
  link.have_status = true;  // a 1080p24 VTX's
  const hdz::StatusMode *u = hdz::undecoded_mode(link);
  CHECK(u && u->code == 0xBB && std::strcmp(u->name, "1080p24") == 0);
  for (uint8_t c : {0xAA, 0x99, 0x44, 0x77, 0xEE, 0x55, 0x33, 0x00, 0x12, 0xFF}) {  // decoded, or not a mode the goggles know
    link.status[0] = c;
    CHECK(hdz::undecoded_mode(link) == nullptr);
  }
  for (uint8_t c : {0x66, 0xCC, 0xBB}) {
    link.status[0] = c;
    CHECK(hdz::undecoded_mode(link) == hdz::status_mode(c));
  }
  // told: two packets in a row, the mode of the front end's band (the narrow band's 540p60 to a narrow front end alone)
  link.status_repeats = 1, link.status[0] = 0x55;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == nullptr);
  link.status_repeats = 2;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == &hdz::k960x720p60 && hdz::told_mode(link, hdz::Band::Narrow) == nullptr);
  link.status[0] = 0xAA;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == &hdz::k720p60);
  link.status[0] = 0x33;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == nullptr && hdz::told_mode(link, hdz::Band::Narrow) == &hdz::k540p60);
  link.status[0] = 0x66;
  CHECK(hdz::told_mode(link, hdz::Band::Wide) == nullptr);  // (not decoded: undecoded_mode's)
  for (const hdz::Mode *m : hdz::kModes) {  // the transmitter's bytes, as the VTX's firmware sends them
    link.status[0] = uint8_t(hdztx::vtx_byte(*m));
    CHECK(hdz::told_mode(link, m->band) == m);
  }

  // the shape the goggles show the picture at: the mode's own, or in 720p60 and 960x720p60 the camera's, which the
  // status packet's byte 11 gives (none before a packet, or of a byte they do not know)
  const auto shape = [](const hdz::Mode &m, const hdz::Osd &l) {
    const char *a = hdz::picture_aspect(m, l);
    return std::string(a ? a : "none");
  };
  const hdz::Osd fresh;
  CHECK(shape(hdz::k720p60, fresh) == "none" && shape(hdz::k960x720p60, fresh) == "none");
  CHECK(shape(hdz::k1080p30, fresh) == "16:9");
  for (const hdz::Mode *m : {&hdz::k540p90crop, &hdz::k540p90, &hdz::k540p60}) CHECK(shape(*m, fresh) == "4:3");
  link.status[11] = 0x55;  // a 16:9 camera
  CHECK(shape(hdz::k720p60, link) == "16:9" && shape(hdz::k960x720p60, link) == "16:9");
  CHECK(shape(hdz::k540p90crop, link) == "4:3" && shape(hdz::k540p90, link) == "4:3");  // (the goggles' own)
  link.status[11] = 0xAA;  // a 4:3 one
  CHECK(shape(hdz::k720p60, link) == "4:3" && shape(hdz::k960x720p60, link) == "4:3");
  CHECK(shape(hdz::k1080p30, link) == "16:9");
  link.status[11] = 0x00;
  CHECK(shape(hdz::k720p60, link) == "none" && shape(hdz::k1080p30, link) == "16:9");
}

// How the VTX's mode is settled from what its frames say (mode.h ModeVote): 720p60 for a start, another mode from a
// fresh one's first frames at once, from a settled one only by MODE_CHANGE more frames for it than against, so a
// burst of misread frames moves nothing; each other mode counted apart.
static void the_modes_vote() {
  const hdz::Mode &a = hdz::k720p60, &b = hdz::k540p90crop, &c = hdz::k1080p30;
  const auto tell = [](hdz::ModeVote &v, const hdz::Mode &m, int times) {  // how often that changed the mode
    int changes = 0;
    for (int i = 0; i < times; i++) changes += v.told(m);
    return changes;
  };
  hdz::ModeVote v;
  CHECK(&v.mode() == &a);
  CHECK(tell(v, b, hdz::MODE_FIRST - 1) == 0 && &v.mode() == &a);
  CHECK(v.told(b) && &v.mode() == &b);
  // settled: ten headers misread leave it, and count for nothing once as many right ones have followed
  CHECK(tell(v, a, 10) == 0 && tell(v, b, 10) == 0);
  CHECK(tell(v, a, hdz::MODE_CHANGE - 1) == 0 && &v.mode() == &b);
  CHECK(tell(v, c, hdz::MODE_CHANGE - 1) == 0 && &v.mode() == &b);  // (two others, each short of a change)
  CHECK(v.told(a) && &v.mode() == &a);  // the VTX was set to another mode
  // a fresh one whose first headers say 720p60 is settled on it: as many of another mode no longer move it ...
  hdz::ModeVote agreed;
  CHECK(tell(agreed, a, hdz::MODE_FIRST) == 0 && tell(agreed, b, hdz::MODE_FIRST) == 0 && &agreed.mode() == &a);
  // ... unless the lock broke among them: those were not headers in a row
  hdz::ModeVote broken;
  tell(broken, a, hdz::MODE_FIRST - 1), broken.stream_broken(), tell(broken, a, 1);
  CHECK(tell(broken, b, hdz::MODE_FIRST) == 1 && &broken.mode() == &b);
}

// What a frame says of the mode is a vote only where its frame ends (mode.h VtxMode): when the next header comes a
// frame of that mode after its own. Frames begun at false headers in 540p90 crop's long run read as 1080p30, and their
// next header comes a 540p90 crop frame later: they settle nothing.
static void a_reading_votes_where_its_frame_ends() {
  const hdz::Mode &p60 = hdz::k720p60, &crop = hdz::k540p90crop, &p30 = hdz::k1080p30;
  // the first symbols of a frame of mode `of` (its frame 0: these three's headers are one length in every frame), as
  // the front end classes them, read by v: does it say v's mode?
  const auto read = [](hdz::VtxMode &v, const hdz::Mode &of) {
    bool agrees = true;
    for (int s = 0; s <= hdz::ModeReader::LONG_TO; s++) agrees &= v.symbol(s, s >= hdztx::header_end(of, 0));
    return agrees;
  };
  // n frames of mode `of`, the next frame begun `gap` symbols after each: how often that changed v's mode
  const auto frames = [&](hdz::VtxMode &v, const hdz::Mode &of, int n, int gap, bool header_seen = true) {
    int changes = 0;
    for (int i = 0; i < n; i++) read(v, of), changes += v.frame_begins(header_seen, uint64_t(gap));
    return changes;
  };
  hdz::VtxMode v;
  CHECK(&v.mode() == &p60 && !v.agreed());
  CHECK(read(v, p60) && v.agreed());  // a frame of the mode it has
  v.frame_begins(true, uint64_t(p60.frame));
  CHECK(!read(v, crop) && !v.agreed());  // one of another: no picture of this mode
  v.frame_begins(true, 0);
  // read as 1080p30, the next header where a 540p90 crop frame ends: no votes, however many
  CHECK(frames(v, p30, 2 * hdz::MODE_FIRST, crop.frame) == 0 && &v.mode() == &p60);
  // nor when the next frame was begun on schedule, its header not seen
  CHECK(frames(v, p30, 2 * hdz::MODE_FIRST, p30.frame, false) == 0 && &v.mode() == &p60);
  // the next header where a 1080p30 frame ends, a long one too: the first MODE_FIRST of them settle the mode
  CHECK(frames(v, p30, hdz::MODE_FIRST - 1, p30.frame) == 0 && &v.mode() == &p60);
  CHECK(frames(v, p30, 1, p30.frame + 1) == 1 && &v.mode() == &p30);
  CHECK(read(v, p30) && v.agreed());
  // what a frame said waits for the next header only while the frames come one after the other
  v.stream_broken();
  CHECK(!v.agreed() && !v.frame_begins(true, uint64_t(p30.frame)));
}

// Where a mode's pictures are taken from (mode.h PictureStart), and when a frame's has begun: at three picture symbols
// in a row. A measured mode's are taken from its picture_from, wherever its frames' pictures begin. One not measured
// (960x720p60) from its picture_from until ENOUGH frames have taught where theirs begin, then from the earliest symbol
// a SHARE-th of them began at: the earlier of two starts however few frames have it (540p90's 38 in 4 frames of 11,
// 540p60's in 2 of 59: the median of the last 15, which this replaces, took the later and cut those frames), and not a
// start one frame alone had. What it has learned stays for as long as the mode does: frames that do not teach (begun
// on schedule, or in a signal that is not clean) change nothing, however many and wherever they begin; an earlier
// start that shows later is taken at once, a later one only when the start it has is down to half a share; and it
// goes with the mode.
static void where_pictures_are_taken_from() {
  using PS = hdz::PictureStart;
  // n frames of mode m whose pictures begin at symbol `at` (the symbols before it of the header's kind), as the front
  // end gives them: from the mode's picture_from on
  const auto frames = [](PS &p, const hdz::Mode &m, int n, int at, bool header = true, bool quiet = true) {
    for (int f = 0; f < n; f++) {
      p.frame_begins(header);
      for (int s = m.picture_from; s < at + 3; s++) p.symbol(s, s >= at, quiet);
    }
  };
  const hdz::Mode &p90 = hdz::k540p90, &wide = hdz::k960x720p60;
  CHECK(p90.measured && p90.picture_from == 38 && !wide.measured);
  PS p(p90);
  for (int cycle = 0; cycle < 40; cycle++) frames(p, p90, 4, 38), frames(p, p90, 7, 39);  // its cycle of 11
  CHECK(p.from() == 38);
  // begun: at the third picture symbol in a row, not at two and one after a symbol of the header's kind
  p.frame_begins(true);
  for (const int s : {38, 39}) p.symbol(s, true, true);
  p.symbol(40, false, true), p.symbol(41, true, true), p.symbol(42, true, true);
  CHECK(!p.begun());
  p.symbol(43, true, true);
  CHECK(p.begun());
  p.frame_begins(true);
  CHECK(!p.begun());

  // not measured: learned, once enough frames have taught
  const int from = wide.picture_from, enough = int(PS::ENOUGH);
  p.mode(wide);
  CHECK(p.from() == from);
  frames(p, wide, 1, from);  // (one frame begun at the mode's picture_from itself, by noise: that is no start either)
  frames(p, wide, enough - 2, 58);
  CHECK(p.from() == from);
  frames(p, wide, 1, 58);
  CHECK(p.from() == 58);
  // frames that do not teach change nothing, and one frame begun early (noise) is no start
  frames(p, wide, 2000, 30, false), frames(p, wide, 2000, 30, true, false);  // (begun on schedule; not clean)
  frames(p, wide, 1, 40);
  CHECK(p.from() == 58);
  // an earlier start is taken at once when two frames have it; the later is gone back to only when the earlier one's
  // frames are down to half a share (here two frames of 6 x SHARE)
  frames(p, wide, 1, 56);
  CHECK(p.from() == 58);
  frames(p, wide, 1, 56);
  CHECK(p.from() == 56);
  frames(p, wide, 6 * int(PS::SHARE) - enough - 5, 58);
  CHECK(p.from() == 56);
  frames(p, wide, 5, 58);
  CHECK(p.from() == 58);
  // two starts by turns: the earlier, from the first moment (the median took the later: 540p90's static frames)
  p.mode(wide);
  CHECK(p.from() == from);
  for (int cycle = 0; cycle < 24; cycle++) frames(p, wide, 4, 57), frames(p, wide, 7, 58);  // 264 frames
  CHECK(p.from() == 57);
  // ... and when few frames have it (2 in 59), through the counts' halving (FULL frames) and long after
  p.mode(wide);
  for (int i = 0; i < 5; i++) frames(p, wide, 2, 57), frames(p, wide, 57, 58);  // 295 frames
  CHECK(p.from() == 57);
  for (int i = 0; i < 3 * int(PS::FULL) / 59; i++) frames(p, wide, 2, 57), frames(p, wide, 57, 58);
  CHECK(p.from() == 57);
  // a start past the symbols counted is taken as the last of them
  p.mode(wide);
  frames(p, wide, enough, from + PS::SPAN + 6);
  CHECK(p.from() == from + PS::SPAN - 1);
}

// How a symbol's kind is told by its share of cells on the inner points (symbol_kind.h), where how its cells lie
// does not say (a_symbols_kind_by_how_its_cells_lie has that). The line between picture symbols and the header's kind
// follows the noise, by the median of the last symbols' shares: at 8 dB the header's kind have 0.141 there, over the
// fixed line of 0.1, and 540p90 crop's header is 52 of them in a row, which must not become the median. And a symbol
// under the noise's line is a picture symbol all the same (a fade's) unless it is louder than the symbols around it,
// as the header's kind are. And the signal is clean enough to learn where pictures begin from (quiet: mode.h
// PictureStart) by the line, once the run's own symbols have made it, and not before.
static void the_kinds_of_symbol() {
  constexpr int kLook = 15;  // (the front end's, with its channel window of 8 pilot cycles)
  hdz::SymbolKinds k(kLook);
  uint64_t s = 0;
  // n symbols with that share, their cells lying neither way (a fade's dip): how many are picture symbols
  const auto pictures = [&](int n, float share) {
    int got = 0;
    for (int i = 0; i < n; i++) got += k.picture(s++, {.inner = share, .axes = 0.0f});
    return got;
  };
  CHECK(pictures(200, 0.258f) == 200 && pictures(52, 0.003f) == 0 && pictures(200, 0.258f) == 200);  // clean
  CHECK(pictures(hdz::SymbolKinds::WIN, 0.327f) == hdz::SymbolKinds::WIN);                          // 8 dB
  CHECK(pictures(52, 0.141f) == 0 && pictures(200, 0.327f) == 200 && pictures(1, 0.141f) == 0);
  CHECK(hdz::SymbolKinds::noise_alone(0.43f) && !hdz::SymbolKinds::noise_alone(0.37f));
  // cells that lie as neither kind's (noise, or the front end's window off the symbols: about 0, whatever the share),
  // against a picture symbol's with noise and the header's kind's
  const auto neither = [](float axes, float share) {
    return hdz::SymbolKinds::neither({.inner = share, .axes = axes});
  };
  CHECK(neither(0.0f, 0.41f) && neither(-0.06f, 0.26f) && neither(0.2f, 0.48f));
  CHECK(!neither(-0.6f, 0.29f) && !neither(-0.98f, 0.26f) && !neither(0.96f, 0.01f) && !neither(0.6f, 0.14f));
  // symbols as they come, each asked about kLook later (as the front end equalizes them): all as loud as each other
  // but the 50th
  bool first = true, quiet = false, under_fixed = true, loud = true;
  for (uint64_t sym = 0; sym <= 60 + kLook; sym++) {
    k.came(sym, sym == 50 ? 1.2f : 1.0f);
    if (sym == 1 + kLook) first = k.faded_picture(1, 0.15f);  // (not known: nothing came two before it)
    if (sym == 40 + kLook) quiet = k.faded_picture(40, 0.15f), under_fixed = k.faded_picture(40, 0.05f);
    if (sym == 50 + kLook) loud = k.faded_picture(50, 0.15f);
  }
  CHECK(quiet && !under_fixed && !loud && !first);
  CHECK(k.faded_picture(60, 0.15f));
  k.reset();  // a new run of symbols: none of those came in it
  CHECK(!k.faded_picture(60, 0.15f));
  // clean: once WIN symbols of the run have come (until then the line is partly the one reset() puts where a clean
  // signal has it); not at 8 dB; nor in the first 60 symbols of a run at 8 dB, though the line is still the reset's
  const int win = hdz::SymbolKinds::WIN;
  CHECK(!k.quiet());
  pictures(win - 1, 0.258f);
  CHECK(!k.quiet());
  pictures(1, 0.258f);
  CHECK(k.quiet());
  pictures(win, 0.327f);
  CHECK(!k.quiet());
  k.reset();
  pictures(60, 0.327f);
  CHECK(!k.quiet() && k.line() < 0.14f);
}

// A symbol's kind by how its cells lie (symbol_kind.h picture: `axes`, 16QAM -1, about -0.6 with noise; the header's
// kind's points on the axes +1), which comes before its share wherever it is sure: the header's kind whose share is
// over the line (a fast fall of the signal, the running scale lagging: up to 1; a real VTX's header on rec-221735:
// 0.15 with the line at 0.128), which the line alone took for picture symbols, so that the header's run of 13 was
// not seen; and picture symbols whose share is under it (a fade's end), 13 of which began a frame where none was.
// Where the lie does not say, the line. And the line itself is where it was: it goes by the shares alone.
static void a_symbols_kind_by_how_its_cells_lie() {
  constexpr int kLook = 15;
  hdz::SymbolKinds k(kLook), by_share(kLook);
  uint64_t s = 0;
  const auto picture = [&](float share, float axes) {
    by_share.picture(s, {.inner = share, .axes = 0.0f});  // the same shares, their lie unknown
    return k.picture(s++, {.inner = share, .axes = axes});
  };
  int clean = 0;  // clean picture symbols: the line at 0.129
  for (int i = 0; i < 200; i++) clean += picture(0.258f, -0.9f);
  CHECK(clean == 200 && std::fabs(k.line() - 0.129f) < 1e-4f);
  // points on the axes are the header's kind: clean, in a fall (every point inside the inner square), with a share
  // just over the line, and in noise (fewer of their cells by the axes: 0.6)
  CHECK(!picture(0.003f, 0.99f) && !picture(0.99f, 0.96f) && !picture(0.152f, 0.98f) && !picture(0.141f, 0.6f));
  CHECK(!picture(0.30f, 0.25f));  // (sure from 0.2: lower than the cells' rule asks, a_symbols_cells_by_how_they_lie)
  // 16QAM's cells are a picture symbol's: a fade's end (the scale too small, no point inside), and in noise
  CHECK(picture(0.0f, -0.7f) && picture(0.05f, -0.2f));
  // neither: the line (a header's-kind symbol in a fade's dip is lost as before, noise alone is a picture symbol)
  CHECK(picture(0.20f, 0.1f) && !picture(0.11f, 0.1f) && picture(0.43f, 0.0f) && !picture(0.05f, -0.1f));
  // a header: 13 in a row of the header's kind, whatever their shares
  int run = 0;
  for (int i = 0; i < 13; i++) run += !picture(i % 2 ? 0.14f : 0.9f, 0.97f);
  CHECK(run == 13);
  // the line went by the shares alone: where it would be had none of them been told by its lie
  for (int i = 0; i < 2 * hdz::SymbolKinds::WIN; i++) picture(i % 3 ? 0.30f : 0.02f, i % 3 ? -0.6f : 0.9f);
  CHECK(k.line() == by_share.line() && k.line() > 0.129f);
}

// Whether a symbol inside a frame brings picture cells (symbol_kind.h picture_cells): first by how its cells lie
// (`axes`: 16QAM -1, about -0.6 with noise; the header's kind's points on the axes +1), where the share's line and
// the loudness do not speak against it; else as before (the line, and faded_picture where inside the picture). Before
// the frame's picture has begun, points on the axes alone make a symbol the header's.
static void a_symbols_cells_by_how_they_lie() {
  using Place = hdz::SymbolKinds::Place;
  constexpr int kLook = 15;
  hdz::SymbolKinds k(kLook);
  // clean picture symbols: the line at 0.129
  for (uint64_t s = 0; s < 200; s++) k.picture(s, {.inner = 0.258f, .axes = -0.9f});
  CHECK(std::fabs(k.line() - 0.129f) < 1e-4f);
  // symbols as they come, each asked about kLook later (as the front end equalizes them): as loud as each other but 50
  // (1.3 x: the header's kind's) and 60 (1.12 x)
  uint64_t came = 0;
  const auto until = [&](uint64_t s) {  // the symbols to s + kLook have come
    for (; came <= s + kLook; came++) k.came(came, came == 50 ? 1.3f : came == 60 ? 1.12f : 1.0f);
  };
  // the share by the symbol's own power (own(): a function that gives it); a symbol inside the picture, that share the
  // same as by the running scale (as it is outside a fast fade)
  const auto own = [](float share) { return [share] { return share; }; };
  const auto cells = [&](uint64_t s, float share, float axes) {
    return k.picture_cells(s, {.inner = share, .axes = axes}, Place::Inside, own(share));
  };
  until(40);
  CHECK(std::fabs(k.loudness(40) - 1.0f) < 1e-4f);
  // 16QAM's cells are picture cells, whatever the share (a fade's picture symbol, its share under the line)
  CHECK(cells(40, 0.258f, -0.5f) && cells(40, 0.05f, -0.5f));
  // points on the axes: the header's kind, its share pushed over the line by noise or a lagging scale ...
  CHECK(!cells(40, 0.003f, 0.95f) && !cells(40, 0.15f, 0.9f));
  // ... unless the share is well over the line and the symbol not loud: a 16QAM symbol a fade turned by 45 degrees,
  // which reads as the header's kind. Its share by its own power says the same; a fast fade's start, where the running
  // scale is too big and every symbol's points shrink into the inner square (the share 1 or near it), does not move
  // that one
  CHECK(cells(40, 0.20f, 0.5f) && k.picture_cells(40, {.inner = 0.20f, .axes = 0.5f}, Place::Inside, own(0.26f)));
  CHECK(!k.picture_cells(40, {.inner = 0.28f, .axes = 0.73f}, Place::Inside, own(0.01f)));
  CHECK(!k.picture_cells(40, {.inner = 0.99f, .axes = 0.96f}, Place::Inside, own(0.0f)));
  // not sure how they lie (a fade's dip, near 0): as before
  CHECK(cells(40, 0.20f, 0.2f) && !cells(40, 0.05f, 0.2f));  // (under the fixed line: not a picture symbol)
  CHECK(cells(40, 0.11f, 0.2f));  // faded_picture: inside the picture only
  CHECK(!k.picture_cells(40, {.inner = 0.11f, .axes = 0.2f}, Place::End, own(0.11f)));
  // Before the frame's picture has begun: the header's last symbol as a 1080p30 recording had it with noise at 8 dB
  // (its points on the axes +0.27 to +0.54, its share 0.01 to 0.05 over the line, 1.07 x as loud as the symbols
  // around it, the picture's on one side) is the header's, where inside a picture or at its end the line has it; a
  // turned 16QAM symbol's share does not make it the picture's there; and the picture's first symbol (-0.13 at the
  // least of nine in ten) is the picture's, as is one whose cells lie nowhere in particular and whose share is over
  // the line
  for (const float axes : {0.27f, 0.43f, 0.54f}) {
    const hdz::SymbolKinds::Shares last{.inner = k.line() + 0.04f, .axes = axes};
    const auto by_own = own(last.inner);
    CHECK(!k.picture_cells(40, last, Place::Before, by_own));
    CHECK(k.picture_cells(40, last, Place::Inside, by_own) && k.picture_cells(40, last, Place::End, by_own));
  }
  CHECK(!k.picture_cells(40, {.inner = 0.20f, .axes = 0.5f}, Place::Before, own(0.20f)));
  CHECK(k.picture_cells(40, {.inner = 0.20f, .axes = -0.13f}, Place::Before, own(0.20f)));
  CHECK(k.picture_cells(40, {.inner = 0.20f, .axes = 0.05f}, Place::Before, own(0.20f)));
  CHECK(!k.picture_cells(40, {.inner = 0.11f, .axes = 0.05f}, Place::Before, own(0.11f)));  // (not a faded one there)
  until(50);
  CHECK(std::fabs(k.loudness(50) - 1.3f) < 1e-4f);
  CHECK(cells(50, 0.05f, -0.5f));  // 16QAM, however loud (a picture symbol whose neighbours have faded)
  // loud, not sure how they lie and the share not far over the line: the header's kind; far over it, as before
  CHECK(!cells(50, 0.20f, 0.2f) && cells(50, 0.26f, 0.2f) && !cells(50, 0.11f, 0.2f));
  until(60);  // 1.12 x: loud enough to make points on the axes the header's kind, not to make unsure ones so
  CHECK(!cells(60, 0.20f, 0.5f) && cells(60, 0.20f, 0.2f));
  // loudness not known (the symbols two before did not come in this run): the cells and the line decide
  k.reset();
  CHECK(k.loudness(60) < 0 && cells(60, 0.20f, 0.2f) && !cells(60, 0.15f, 0.9f) && cells(60, 0.20f, -0.4f));
}

// The share by a symbol's own power (symbol_kind.h picture_cells' own()) is asked for by the two rules that weigh how
// far over the line the share is, and by those alone, so that the front end works it out for those symbols only
// (FrontEnd::own_share): points on the axes of a symbol that is not loud, and a LOUDER symbol whose cells lie neither
// way. There the less of the two shares decides (a fast fall's start pushes the share by the running scale up, not the
// one by the symbol's own power). Not asked: 16QAM's cells, points on the axes before the picture or of a loud symbol,
// and cells that lie neither way in a symbol that is not LOUDER.
static void the_share_by_its_own_power_where_weighed() {
  using Place = hdz::SymbolKinds::Place;
  constexpr int kLook = 15;
  hdz::SymbolKinds k(kLook);
  for (uint64_t s = 0; s < 200; s++) k.picture(s, {.inner = 0.258f, .axes = -0.9f});  // clean: the line at 0.129
  uint64_t came = 0;
  const auto until = [&](uint64_t s) {  // the symbols to s + kLook have come: as loud as each other but 50 and 60
    for (; came <= s + kLook; came++) k.came(came, came == 50 ? 1.3f : came == 60 ? 1.12f : 1.0f);
  };
  // whether symbol s brings picture cells, by its share (by the running scale), how its cells lie, where it is and its
  // share by its own power: how many times that was asked for, or where not taken, -1 less that
  int asks = 0;
  const auto asked = [&](uint64_t s, float share, float axes, Place at, float by_own) {
    const int before = asks;
    const bool took = k.picture_cells(s, {.inner = share, .axes = axes}, at, [&] { return asks++, by_own; });
    return took ? asks - before : -1 - (asks - before);
  };
  until(40);  // as loud as the symbols around it
  CHECK(asked(40, 0.30f, 0.5f, Place::Inside, 0.30f) == 1 && asked(40, 0.30f, 0.5f, Place::Inside, 0.14f) == -2);
  CHECK(asked(40, 0.30f, 0.9f, Place::End, 0.30f) == 1 && asked(40, 0.30f, 0.9f, Place::End, 0.14f) == -2);
  for (const Place at : {Place::Before, Place::Inside, Place::End}) CHECK(asked(40, 0.05f, -0.5f, at, 0.0f) == 0);
  CHECK(asked(40, 0.30f, 0.5f, Place::Before, 0.30f) == -1);
  CHECK(asked(40, 0.30f, 0.2f, Place::Inside, 0.0f) == 0 && asked(40, 0.30f, 0.05f, Place::Before, 0.0f) == 0);
  CHECK(asked(40, 0.30f, -0.1f, Place::End, 0.0f) == 0);
  until(50);  // 1.3 x: LOUDER
  CHECK(std::fabs(k.loudness(50) - 1.3f) < 1e-4f);
  CHECK(asked(50, 0.30f, 0.2f, Place::Inside, 0.30f) == 1 && asked(50, 0.30f, 0.2f, Place::Inside, 0.20f) == -2);
  CHECK(asked(50, 0.30f, -0.1f, Place::Before, 0.30f) == 1 && asked(50, 0.30f, -0.1f, Place::Before, 0.20f) == -2);
  CHECK(asked(50, 0.05f, -0.5f, Place::Inside, 0.0f) == 0 && asked(50, 0.30f, 0.5f, Place::Inside, 0.30f) == -1);
  until(60);  // 1.12 x: loud, not LOUDER
  CHECK(std::fabs(k.loudness(60) - 1.12f) < 1e-4f);
  CHECK(asked(60, 0.30f, 0.5f, Place::Inside, 0.30f) == -1 && asked(60, 0.30f, 0.2f, Place::Inside, 0.0f) == 0);
}

// The values a block's bits stand for (blocks.cpp luma, chroma), on blocks made by hand: the steps by where a group
// starts (more than 48 and more than 64 bits before it), a size of 0 by its sign, bits past the block's end read as 0
// (a size cut by the end, a group wholly past it), and the codes kepyur's tables had left unread.
static void the_block_values() {
  using hdztx::detail::put;
  uint8_t b[88];
  int32_t c[64];
  const auto header = [&](int code, int v4, int cf, int v12, int v16, int v24) {
    std::fill(b, b + 88, 0);
    put(b, 0, 6, code), put(b, 6, 3, v4), put(b, 9, 4, cf), put(b, 13, 3, v12), put(b, 16, 3, v16), put(b, 19, 2, v24);
  };
  const auto same = [&](int first, std::initializer_list<int32_t> want) {
    bool ok = true;
    int k = first;
    for (int32_t w : want) ok = ok && c[k++] == w;
    if (!ok) {
      std::fprintf(stderr, "coefficients from %d:", first);
      for (size_t i = 0; i < want.size(); i++) std::fprintf(stderr, " %d", c[first + int(i)]);
      std::fprintf(stderr, "\n");
    }
    return ok;
  };
  // every group: code 42 = an 8-bit mean and level-1 values of 2 bits, so 4 to 7 start at bit 39
  header(42, 2, 12, 1, 2, 3);
  b[21] = 1, put(b, 25, 8, 100);        // the mean: -100
  b[23] = 1, put(b, 33, 2, 2);          // level 1: +2, -0, +0
  b[39] = b[41] = 1, put(b, 43, 2, 3), put(b, 49, 2, 1);  // 4 to 7 (2 bits): -3, +0, -0, +1; 8 to 11 start at 51
  b[53] = b[54] = 1, put(b, 55, 2, 1), put(b, 59, 4, 9);  // 8 to 11, code 12 = widths 2, 2, 4, 4: +1, +0, -9, -0
  b[69] = b[70] = 1, b[71] = b[73] = 1;                   // 12 to 15 from 67 (1 bit): +1, +0, -1, -0
  b[76] = b[77] = 1, put(b, 83, 2, 3), b[87] = 1;         // 16 to 23 from 75 (2 bits): +3, -0, a -2 cut to its top bit
  hdz::luma_coefficients(b, c);
  CHECK(same(0, {-100 * 1024, 2 * 1024, -512, 384}));
  CHECK(same(4, {-3 * 2048, 768, -1024, 2048}));
  CHECK(same(8, {2048, 768, -9 * 2048, -1024}));        // starts at 51: 2 low bits dropped
  CHECK(same(12, {4096, 768, -4096, -1024}));           // starts past 64: 3 dropped, the zeros as before
  CHECK(same(16, {3 * 3072, 0, -2 * 3072, 0, 0, 0, 0, 0}));  // past 64: 2 dropped; a 0 is 0; the cut size counts
  CHECK(same(24, {0, 0, 0, 0, 0, 0, 0, 0}));            // wholly past the end, and a 0 there is 0
  for (int k = 32; k < 64; k++) CHECK(c[k] == 0);
  // groups with a width wholly past the end are sizes of 0 with a plus sign; with no width they are nothing
  header(48, 7, 1, 1, 1, 1);  // level-1 values of 8 bits: 4 to 7 from 57, 8 to 11 from 89
  hdz::luma_coefficients(b, c);
  CHECK(same(0, {0, 384, 384, 384, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768}));
  CHECK(same(16, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
  header(48, 7, 0, 0, 0, 0);
  hdz::luma_coefficients(b, c);
  CHECK(same(8, {0, 0, 0, 0, 0, 0, 0, 0}));
  // the switch points: 8 to 11 starting at 64 and at 65, 12 to 15 after them
  header(45, 3, 1, 1, 0, 0), b[68] = 1, b[76] = 1;  // code 45: 8 + 3 x 5 bits, 4 to 7 from 48, 8 to 11 from 64
  hdz::luma_coefficients(b, c);
  CHECK(c[8] == 2048 && c[12] == 4096);
  header(6, 3, 1, 0, 0, 0), b[69] = 1;  // code 6: 6 + 3 x 6 bits, 4 to 7 from 49, 8 to 11 from 65
  hdz::luma_coefficients(b, c);
  CHECK(c[8] == 4096);
  // 16 to 23 starting at 48, at 49 and at 65; 24 to 31 after them, always on the low bits
  header(45, 0, 0, 0, 1, 1), b[56] = 1, b[64] = 1, b[72] = 1;
  hdz::luma_coefficients(b, c);
  CHECK(c[16] == 768 && c[24] == -768);
  header(6, 0, 0, 0, 1, 0), b[57] = 1;
  hdz::luma_coefficients(b, c);
  CHECK(c[16] == 2 * 768);
  header(6, 3, 0, 0, 1, 0), b[73] = 1;
  hdz::luma_coefficients(b, c);
  CHECK(c[16] == 4 * 768);
  // the codes found: 53 = a 1-bit mean and level-1 values of 5 bits; the 8-11 field's 4 = widths 0, 0, 3, 3
  header(53, 1, 4, 0, 0, 0);
  b[25] = 1, put(b, 26, 5, 17), b[45] = 1;  // 4 to 7 from 41 (1 bit), 8 to 11 from 49
  b[50] = 1, put(b, 53, 3, 5);
  hdz::luma_coefficients(b, c);
  CHECK(same(0, {1024, 17 * 1024, 384, 384, 2048, 768, 768, 768}));
  CHECK(same(8, {768, -1024, 5 * 2048, 768}));
  for (int code : {51, 52, 54}) CHECK(hdz::LUMA_TAB[size_t(code)].L >= 0);
  for (const hdz::Ab &ab : hdz::CFIELD) CHECK(ab.a >= 0 && ab.b >= 0);

  // colour: code 9 = a 2-bit mean, level-1 values of 1 bit; 4 to 7 from 19 (1 bit), 8 to 15 from 27 (1 bit)
  uint8_t cb[36] = {};
  put(cb, 0, 5, 9), put(cb, 5, 3, 1), put(cb, 8, 2, 1);
  cb[10] = 1, put(cb, 14, 2, 3);  // the mean: -3
  cb[12] = 1, cb[16] = 1;         // level 1: +1, -0, +0
  cb[19] = cb[21] = 1, cb[23] = cb[24] = 1;  // 4 to 7: -1, +1, -0, +0
  cb[28] = 1, cb[35] = 1;         // 8 to 15: +1 (its size the block's last bit), -0, the rest past the end
  hdz::chroma_coefficients(cb, c);
  CHECK(same(0, {-3 * 256, 160, -80, 60, -80, 80, -40, 20}));
  CHECK(same(8, {40, 0, 0, 0, 0, 0, 0, 0}));
  for (int k = 16; k < 64; k++) CHECK(c[k] == 0);
  std::fill(cb, cb + 36, 0);
  put(cb, 5, 3, 1), cb[14] = 1;  // code 0, no colour: 4 to 7 start at bit 10
  hdz::chroma_coefficients(cb, c);
  CHECK(same(0, {0, 0, 0, 0, 80, 20, 20, 20}));
}

int main() {
  the_vtx_says_its_mode();
  the_modes_vote();
  a_reading_votes_where_its_frame_ends();
  where_pictures_are_taken_from();
  the_kinds_of_symbol();
  a_symbols_kind_by_how_its_cells_lie();
  a_symbols_cells_by_how_they_lie();
  the_share_by_its_own_power_where_weighed();
  the_block_values();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
