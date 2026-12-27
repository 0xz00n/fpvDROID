// The DVR's rules (app/dvr_rules.h): one clip of a reception, through each loss of the picture shorter than 10 s;
// bitrates, against the Android app's table; which clips go. The Android app's AutoRecordScenariosTest and DvrKeepTest.
#include "app/dvr_rules.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <limits>

#include "checks.h"

using namespace kp::desk;

namespace {
// A watched channel with the app polling it four times a second: a picture that comes and goes, and the clips made of
// it.
struct Watch {
  DvrRule rule;
  Settings s;
  bool watching = true;
  int64_t now = 100'000, generation = 2;
  std::optional<VideoStd> std;  // what the decoder has locked to
  int clips = 0;                // started so far
  bool making = false, stopped = false;
  std::optional<VideoStd> clip_std;

  void done(const DvrRule::Order &o) {
    if (o.stop) {
      CHECK(making);
      stopped = true;
    }
    if (o.start) {
      CHECK(!making && !o.stop);
      clips++;
      making = true;
      stopped = false;
      clip_std = o.start;
    }
  }
  void poll() { done(rule.update(std, watching, generation, s.auto_record, now)); }
  void advance(int64_t ms) {
    for (const int64_t end = now + ms; now < end;) {
      now += 250;
      poll();
    }
  }
  void button() { done(rule.toggle(watching, generation, now)); }
  void comes(std::optional<VideoStd> of = VideoStd::Ntsc) {
    CHECK(generation % 2 == 0);
    generation++;
    std = of;
  }
  void goes() {
    CHECK(generation % 2 == 1);
    generation++;
    std.reset();
  }
  void tune(bool another) { rule.tuned(another); }
  // The clip has ended and is saved (or has failed).
  void saved() {
    making = false;
    rule.ended();
  }
  bool goes_on(int nth) const { return making && !stopped && clips == nth; }
};

// Auto-record's clip of the channel's picture under way.
Watch recording(VideoStd std = VideoStd::Ntsc) {
  Watch w;
  w.s.auto_record = true;
  w.advance(500);
  w.comes(std);
  w.advance(750);
  CHECK(!w.making);  // a second of lock comes first
  w.advance(750);
  CHECK(w.goes_on(1) && w.clip_std == std);
  return w;
}
Watch recording_by_hand() {
  Watch w;
  w.comes();
  w.advance(250);
  CHECK(w.rule.state(false).kind == RecordState::Kind::Ready);
  w.button();
  CHECK(w.goes_on(1));
  return w;
}

void a_picture_back_within_the_wait_goes_on_in_the_same_clip() {
  Watch w = recording();
  for (int i = 0; i < 3; i++) {  // each loss has the whole wait to itself
    w.goes();
    w.advance(9000);
    CHECK(w.goes_on(1));
    w.comes();
    w.advance(1500);
    CHECK(w.goes_on(1));
  }
}

// The wait is for a picture: one that takes its time to lock again is back all the same.
void a_picture_back_but_not_yet_locked_ends_the_wait() {
  Watch w = recording();
  w.goes();
  w.advance(9000);
  w.comes(std::nullopt);
  w.advance(12'000);
  CHECK(w.goes_on(1));
  w.std = VideoStd::Ntsc;
  w.advance(1500);
  CHECK(w.goes_on(1));
}

void a_picture_not_back_within_the_wait_saves_the_clip_and_auto_record_is_armed_again() {
  Watch w = recording();
  w.goes();
  w.advance(9500);
  CHECK(w.goes_on(1));
  w.advance(1000);
  CHECK(w.stopped);
  CHECK(w.rule.state(true).kind == RecordState::Kind::Saving);
  w.saved();
  w.advance(3000);
  CHECK(w.clips == 1);  // nothing to record
  w.comes();
  w.advance(750);
  CHECK(w.clips == 1);  // a second of lock comes first
  w.advance(750);
  CHECK(w.goes_on(2));
}

void another_channel_during_the_wait_ends_the_clip() {
  Watch w = recording();
  w.goes();
  w.advance(3000);
  w.tune(true);
  w.stopped = true;  // (the radio sends the picture elsewhere: Recorder::feed_ends)
  w.saved();
  w.comes();
  w.advance(1500);
  CHECK(w.goes_on(2));
}

// The same channel tuned again, for a setting, is no other channel.
void a_retune_of_the_same_channel_during_the_wait_keeps_the_clip() {
  Watch w = recording();
  w.goes();
  w.advance(3000);
  w.tune(false);
  w.advance(3000);
  w.comes();
  w.advance(1500);
  CHECK(w.goes_on(1));
  w.goes();  // ... and it is still the clip of this reception
  w.advance(10'500);
  CHECK(w.stopped);
}

// 540p90 and 540p60 have pictures of one size: only the mode's name tells them apart.
void another_standard_during_the_wait_ends_the_clip_at_once() {
  for (const auto &[was, is] : {std::pair{VideoStd::Ntsc, VideoStd::Pal}, {VideoStd::Hdz540p90, VideoStd::Hdz540p60}}) {
    Watch w = recording(was);
    w.goes();
    w.advance(3000);
    w.comes(is);
    w.advance(250);
    CHECK(w.stopped && w.clips == 1);
    w.saved();
    w.advance(1500);
    CHECK(w.goes_on(2) && w.clip_std == is);
  }
}

// Stopped while it waited, the clip ends at once and none follows it when the picture is back in time.
void a_clip_stopped_by_hand_during_the_wait_is_not_started_again() {
  Watch w = recording();
  w.goes();
  w.advance(3000);
  w.button();
  CHECK(w.stopped);
  w.saved();
  w.comes();
  w.advance(3000);
  CHECK(w.clips == 1);
  w.goes();  // a loss that would have ended the clip arms it again
  w.advance(10'500);
  w.comes();
  w.advance(1500);
  CHECK(w.goes_on(2));
}

void a_clip_stopped_by_hand_is_followed_by_one_on_another_channel() {
  Watch w = recording();
  w.button();
  w.saved();
  w.advance(3000);
  CHECK(w.clips == 1);
  w.tune(true);
  w.advance(1500);
  CHECK(w.goes_on(2));
}

// One found for a moment in the noise, say: the clip ends, and the picture's next one is not held back.
void a_moment_of_another_standard_is_followed_by_a_clip_of_the_first() {
  Watch w = recording();
  w.goes();
  w.advance(3000);
  w.comes(VideoStd::Pal);
  w.advance(500);
  CHECK(w.stopped);
  w.saved();
  w.std = VideoStd::Ntsc;
  w.advance(1500);
  CHECK(w.goes_on(2) && w.clip_std == VideoStd::Ntsc);
}

// The encoder, say, or the disk: no other is tried at once, nor after a loss a clip goes on through.
void a_clip_that_fails_is_not_started_again_until_the_picture_has_been_lost_for_long() {
  for (const bool at_the_start : {false, true}) {
    Watch w = recording();
    if (at_the_start) w.rule.not_started(), w.making = false;
    else w.saved();
    w.advance(3000);
    CHECK(w.clips == 1);
    w.goes();
    w.advance(2000);
    w.comes();
    w.advance(1500);
    CHECK(w.clips == 1);
    w.goes();
    w.advance(10'500);
    w.comes();
    w.advance(1500);
    CHECK(w.goes_on(2));
  }
}

void a_scan_or_a_sweep_ends_the_clip() {
  Watch w = recording();
  w.watching = false;
  w.poll();
  CHECK(w.stopped);
}

// With Auto-record off a clip waits for as long as it takes.
void a_clip_from_the_button_has_no_wait() {
  Watch w = recording_by_hand();
  w.goes();
  w.advance(30'000);
  CHECK(w.goes_on(1));
  w.comes();
  w.advance(1500);
  CHECK(w.goes_on(1));
}

// ... but not into another standard or mode: 540p90 and 540p60 are of one size, and the clip has the pace of the first.
void a_clip_from_the_button_ends_when_the_picture_is_back_in_another_mode() {
  Watch w;
  w.comes(VideoStd::Hdz540p90);
  w.advance(250);
  w.button();
  CHECK(w.goes_on(1) && w.clip_std == VideoStd::Hdz540p90);
  w.goes();
  w.advance(3000);
  w.comes(VideoStd::Hdz540p90);
  w.advance(1000);
  CHECK(w.goes_on(1));
  w.std = VideoStd::Hdz540p60;  // the VTX's mode changed, with no loss seen between two polls
  w.poll();
  CHECK(w.stopped);
  w.stopped = false;
  w.advance(1000);
  CHECK(!w.stopped);  // (told once)
  w.saved();
  w.advance(3000);
  CHECK(w.clips == 1);
}

void turned_on_after_a_clip_by_hand_it_starts_one() {
  Watch w = recording_by_hand();
  w.button();
  w.saved();
  w.advance(1500);
  CHECK(w.clips == 1);
  w.s.auto_record = true;
  w.advance(1500);
  CHECK(w.goes_on(2));
}

void turned_on_during_a_clip_by_hand_it_takes_that_one_over() {
  Watch w = recording_by_hand();
  w.advance(500);
  w.s.auto_record = true;
  w.advance(1500);
  CHECK(w.goes_on(1));
  w.button();
  CHECK(w.stopped);
  w.saved();
  w.advance(3000);
  CHECK(w.clips == 1);  // stopped by hand
}

void the_record_button() {
  Watch w;
  using Kind = RecordState::Kind;
  w.advance(500);
  CHECK(w.rule.state(false).kind == Kind::Off);
  w.button();
  CHECK(w.clips == 0);  // nothing to record
  w.comes(VideoStd::Pal);
  w.button();
  CHECK(w.clips == 0);  // not before a poll has seen the picture
  w.advance(250);
  CHECK(w.rule.state(false).kind == Kind::Ready && w.rule.state(false).std == VideoStd::Pal);
  w.generation += 2;  // the picture went and another came since the last poll
  w.button();
  CHECK(w.clips == 0);
  w.advance(250);
  w.button();
  const RecordState st = w.rule.state(false);
  CHECK(st.kind == Kind::Recording && st.since == static_cast<double>(w.now) / 1000);
  CHECK(w.rule.state(true).kind == Kind::Saving);
  w.saved();
  w.tune(false);  // after any tune the next poll has to say what is there
  CHECK(w.rule.state(false).kind == Kind::Off);
}

// ---------------------------------------------------------------------------------------- bitrates
void bitrates_are_the_android_apps() {
  std::ifstream in("../android/app/src/main/java/com/fpvdroid/app/DvrFormat.kt", std::ios::binary);
  const std::string kt(std::istreambuf_iterator<char>(in), {});
  CHECK(!kt.empty());
  struct Clip {
    VideoStd std;
    bool wide;
    int width, height, fps;  // the first of DvrFormat.sizes
  };
  using enum VideoStd;
  for (const Clip &c : {Clip{Ntsc, false, 646, 484, 60},
                        {Ntsc, true, 860, 484, 60},
                        {Pal, false, 768, 576, 50},
                        {Pal, true, 1024, 576, 50},
                        {Hdz720p60, false, 960, 720, 60},
                        {Hdz720p60, true, 1280, 720, 60},
                        {Hdz540p90, false, 720, 536, 90},
                        {Hdz540p60, false, 720, 536, 60},
                        {Hdz1080p30, true, 1920, 1080, 30}}) {
    char key[80];
    std::snprintf(key, sizeof key, "DvrFormat(%d, %d, %d) to CodecRates(Rates(", c.width, c.height, c.fps);
    const size_t at = kt.find(key);
    std::vector<int> theirs(6), ours;  // H.265's three, then H.264's
    if (at != std::string::npos)
      std::sscanf(kt.c_str() + at + std::string(key).size(), "%d, %d, %d), Rates(%d, %d, %d)", &theirs[0], &theirs[1],
                  &theirs[2], &theirs[3], &theirs[4], &theirs[5]);
    for (const Codec codec : {Codec::H265, Codec::H264})
      for (const DvrQuality q : {DvrQuality::Low, DvrQuality::Balanced, DvrQuality::Best})
        ours.push_back(dvr_bitrate(q, 7, c.std, c.wide).of(codec) / 1'000'000);
    SAME(ours, theirs);
  }
  CHECK((dvr_bitrate(DvrQuality::Custom, 7'250'000, Ntsc, false) == ClipBitrate{7'250'000, 7'250'000}));
  // the shapes a mode always has
  CHECK(dvr_bitrate(DvrQuality::Best, 0, Hdz1080p30, false) == dvr_bitrate(DvrQuality::Best, 0, Hdz1080p30, true));
  CHECK(dvr_bitrate(DvrQuality::Best, 0, Hdz540p90, false) == dvr_bitrate(DvrQuality::Best, 0, Hdz540p90, true));
}

void bitrates_in_words() {
  SAME(mbps_words(6'000'000), "6");
  SAME(mbps_words(7'250'000), "7.25");
  SAME(mbps_words(500'001), "0.500001");
  const auto parsed = [](const char *s) { return parse_mbps(s).value_or(-1); };
  SAME(parsed("6"), 6'000'000);
  SAME(parsed(" 6,5 "), 6'500'000);
  SAME(parsed(".5"), 500'000);
  SAME(parsed("7."), 7'000'000);
  SAME(parsed("0.000001"), 1);
  SAME(parsed("1.2500000000"), 1'250'000);
  SAME(parsed("2147.483647"), 2'147'483'647);
  for (const char *none : {"", " ", ".", "0", "0.0", "-1", "+1", "1e3", "1.2.3", "1.0000001", "0.0000001",
                           "2147.483648", "99999999999999999999", "six", "1 2"})
    SAME(parsed(none), -1);

  Settings s;
  SAME(quality_words(s, DvrQuality::Balanced, std::nullopt, Codec::H264), "Balanced · NTSC 8, PAL 9 Mb/s");
  SAME(quality_words(s, DvrQuality::Balanced, std::nullopt, Codec::H265), "Balanced · NTSC 7, PAL 8 Mb/s");
  SAME(quality_words(s, DvrQuality::Balanced, VideoStd::Pal, Codec::H264), "Balanced · PAL 9 Mb/s");
  s.wide = true;
  SAME(quality_words(s, DvrQuality::Low, std::nullopt, Codec::H264), "Low · NTSC/PAL 5 Mb/s");
  s.hdzero = true;
  SAME(quality_words(s, DvrQuality::Best, std::nullopt, Codec::H264), "Best · HDZero 16–29 Mb/s");
  // (4:3: the VTX's shape, not the analog camera's)
  SAME(quality_words(s, DvrQuality::Best, VideoStd::Hdz720p60, Codec::H264), "Best · HDZero 720p60 22 Mb/s");
  s.dvr_bitrate_bps = 7'250'000;
  SAME(quality_words(s, DvrQuality::Custom, std::nullopt, Codec::H265), "Custom bitrate · 7.25 Mb/s");
}

// ---------------------------------------------------------------------------------------- which clips go
constexpr int64_t kGb = 1'000'000'000;
ClipFile clip(const char *name, double gb, int64_t modified) {
  return {name, static_cast<int64_t>(gb * kGb), 60, modified};
}
std::string names(const std::vector<ClipFile> &clips) {
  std::string s;
  for (const ClipFile &c : clips) s += c.path;
  return s;
}

void the_oldest_go_until_the_rest_fit() {
  // given out of order: the age is the time, not the order the folder lists them in
  const std::vector<ClipFile> clips = {clip("3", 4, 300), clip("1", 3, 100), clip("4", 2, 400), clip("2", 5, 200)};
  SAME(names(oldest_beyond(clips, 14 * kGb)), "");
  SAME(names(oldest_beyond(clips, 11 * kGb)), "1");
  SAME(names(oldest_beyond(clips, 6 * kGb)), "12");
  SAME(names(oldest_beyond(clips, 5 * kGb)), "123");
  // the newest is kept even when it alone is more
  SAME(names(oldest_beyond({clip("1", 3, 100), clip("2", 8, 200)}, 5 * kGb)), "1");
  SAME(names(oldest_beyond({clip("1", 8, 100)}, 5 * kGb)), "");
  SAME(names(oldest_beyond({}, 5 * kGb)), "");
  // all: no limit
  SAME(names(oldest_beyond({clip("1", 900, 100), clip("2", 900, 200)}, keep_bytes(0))), "");
  SAME(keep_bytes(20), 20 * kGb);
  // of one second: by their names
  SAME(names(oldest_beyond({clip("b", 2, 100), clip("a", 2, 100), clip("c", 2, 200)}, 4 * kGb)), "a");
}

void the_space_in_words() {
  SAME(keep_words(0), "All");
  SAME(keep_words(20), "20 GB");
  SAME(parse_keep_gb(" 40 ").value_or(-1), 40);
  SAME(parse_keep_gb("10000").value_or(-1), 10'000);
  for (const char *none : {"", "0", "10001", "99999999999", "-1", "1.5", "x"}) CHECK(!parse_keep_gb(none));
  const char *kOwn1 = "D:/Clips/fpvDROID 2026-12-24 10.00.00.mp4", *kOwn2 = "D:/Clips/fpvDROID 2026-12-25 10.00.00 (2).mp4";
  ClipsInfo c = clips_info({clip(kOwn1, 31, 1), clip(kOwn2, 0.4, 2)}, 41 * kGb);
  CHECK(c.known && c.count == 2 && c.free == 41 * kGb);
  SAME(clips_words(c), "2 clips · 31.4 GB · 2 min 0 s");
  SAME(clips_words(clips_info({}, std::nullopt)), "No clips");
  SAME(clips_words(clips_info({clip("1", 0.412, 1)}, std::nullopt)), "1 clip · 412 MB · 1 min 0 s");
  SAME(keep_question(c, 0), "");
  SAME(keep_question(c, 32), "");
  SAME(keep_question(c, 20), "The clips come to 31.4 GB. The oldest are deleted now, until the rest fit in 20 GB.");
  SAME(keep_question(ClipsInfo{}, 20), "The oldest clips are deleted now, until the rest fit in 20 GB.");
  // Only clips with the app's own names are ever deleted, so only they are asked about: not the user's own files
  // beside them, and not the newest, which stays whatever its size.
  c = clips_info({clip(kOwn1, 3, 1), clip("D:/Clips/Race day.mp4", 30, 2), clip(kOwn2, 4, 3)}, 41 * kGb);
  SAME(clips_words(c), "3 clips · 37.0 GB · 3 min 0 s");
  SAME(keep_question(c, 20), "");
  SAME(keep_question(c, 5), "The clips come to 7.0 GB. The oldest are deleted now, until the rest fit in 5 GB.");
  SAME(keep_question(clips_info({clip(kOwn1, 31, 1), clip("D:/Clips/Race day.mp4", 30, 2)}, 41 * kGb), 20), "");
}
}  // namespace

int main() {
  a_picture_back_within_the_wait_goes_on_in_the_same_clip();
  a_picture_back_but_not_yet_locked_ends_the_wait();
  a_picture_not_back_within_the_wait_saves_the_clip_and_auto_record_is_armed_again();
  another_channel_during_the_wait_ends_the_clip();
  a_retune_of_the_same_channel_during_the_wait_keeps_the_clip();
  another_standard_during_the_wait_ends_the_clip_at_once();
  a_clip_stopped_by_hand_during_the_wait_is_not_started_again();
  a_clip_stopped_by_hand_is_followed_by_one_on_another_channel();
  a_moment_of_another_standard_is_followed_by_a_clip_of_the_first();
  a_clip_that_fails_is_not_started_again_until_the_picture_has_been_lost_for_long();
  a_scan_or_a_sweep_ends_the_clip();
  a_clip_from_the_button_has_no_wait();
  a_clip_from_the_button_ends_when_the_picture_is_back_in_another_mode();
  turned_on_after_a_clip_by_hand_it_starts_one();
  turned_on_during_a_clip_by_hand_it_takes_that_one_over();
  the_record_button();
  bitrates_are_the_android_apps();
  bitrates_in_words();
  the_oldest_go_until_the_rest_fit();
  the_space_in_words();
  return done("dvr_rules_tests");
}
