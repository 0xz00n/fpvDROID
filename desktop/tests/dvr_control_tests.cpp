// The DVR in a running session (app/dvr_control.h, over dvr_rules.h): when Auto-record and the Record button make clips,
// and the folder they go to. The Android app's AutoRecordScenariosTest, and what DvrControl does with the clips. The rule
// by itself is dvr_rules_tests.cpp's, the encoder recorder_tests.cpp's.
#include "app/dvr_control.h"

#include <filesystem>
#include <fstream>

#include "app/status_words.h"
#include "app/text.h"
#include "fake_engine.h"
#include "record/clip_file.h"

using namespace kp::desk;
namespace fs = std::filesystem;

namespace {
using Kind = RecordState::Kind;

// A session with a picture, and clips of it.
class Dvr : public Bench {
public:
  void picture_goes() {
    CHECK(engine.generation % 2 == 1);
    engine.locked = false;
    engine.generation++;
  }
  // locked: and the decoder says what it is.
  void picture_comes(bool locked = true) {
    CHECK(engine.generation % 2 == 0);
    engine.locked = locked;
    engine.generation++;
  }
  // Auto-record's clip of the channel's picture is under way: which it is.
  int recording() {
    settings.update([](Settings &s) { s.auto_record = true; });
    run();
    engine.locked = true;
    pass(1500);
    SAME(recorder.begun, 1);
    CHECK(!recorder.stopped);
    return recorder.begun;
  }
  // The Record button's, with Auto-record off.
  int by_hand() {
    run();
    engine.locked = true;
    pass(300);
    SAME(state().record.kind, Kind::Ready);
    press();
    SAME(recorder.begun, 1);
    return recorder.begun;
  }
  void press() {
    act([](Actions &a) { a.record(); });
  }
  void auto_record_on() {
    settings.update([](Settings &s) { s.auto_record = true; });
  }
  void tune(int mhz) {
    channel(mhz, 'F', settings.get().hdzero);
    act([](Actions &a) { a.tune(); });
  }
  void ended_and_saved(int clip) {
    CHECK(recorder.stopped);
    SAME(recorder.begun, clip);
    SAME(state().record.kind, Kind::Saving);
    recorder.finish();
    pass(50);
  }
  void goes_on(int clip) {
    CHECK(!recorder.stopped);
    SAME(recorder.begun, clip);
    SAME(state().record.kind, Kind::Recording);
  }
};

// ---------------------------------------------------------------------------------------- one clip of a reception
void a_picture_back_within_the_wait_goes_on_in_the_same_clip() {
  Dvr d;
  const int clip = d.recording();
  for (int i = 0; i < 3; i++) {  // each loss has the whole wait to itself
    d.picture_goes();
    d.pass(9000);
    d.goes_on(clip);
    d.picture_comes();
    d.pass(1500);
    d.goes_on(clip);
  }
}

void a_picture_back_but_not_yet_locked_ends_the_wait() {
  Dvr d;
  const int clip = d.recording();
  d.picture_goes();
  d.pass(9000);
  d.picture_comes(false);
  d.pass(5000);
  d.goes_on(clip);
  d.engine.locked = true;
  d.pass(1500);
  d.goes_on(clip);
}

void a_picture_not_back_within_the_wait_saves_the_clip_and_auto_record_is_armed_again() {
  Dvr d;
  const int clip = d.recording();
  d.picture_goes();
  d.pass(9500);
  d.goes_on(clip);
  d.pass(1000);
  d.ended_and_saved(clip);
  SAME(d.state().notices, std::vector<std::string>{"Saved test clip"});
  d.pass(3000);
  SAME(d.recorder.begun, clip);
  d.picture_comes();
  d.pass(700);
  SAME(d.recorder.begun, clip);  // a second of lock comes first
  d.pass(800);
  d.goes_on(clip + 1);
}

void another_channel_during_the_wait_ends_the_clip_at_once() {
  Dvr d;
  const int clip = d.recording();
  d.picture_goes();
  d.pass(3000);
  d.tune(5800);
  d.ended_and_saved(clip);
  d.picture_comes();
  d.pass(1500);
  d.goes_on(clip + 1);
}

// The same channel tuned again, for a setting, is no other channel.
void a_retune_of_the_same_channel_during_the_wait_keeps_the_clip() {
  Dvr d;
  const int clip = d.recording();
  d.picture_goes();
  d.pass(3000);
  d.settings.update([](Settings &s) { s.sample_rate = RateChoice::R20; });
  d.act([](Actions &a) { a.signal(); });
  SAME(d.engine.last("watch"), "watch 5760 again");
  d.pass(3000);
  d.picture_comes();
  d.pass(1500);
  d.goes_on(clip);
  d.picture_goes();  // and the reception is over when it would have been without the setting
  d.pass(10'500);
  d.ended_and_saved(clip);
}

void another_mode_or_standard_during_the_wait_ends_the_clip_at_once(bool hdzero) {
  Dvr d;
  if (hdzero) d.channel(5760, 'F', true);
  d.engine.hdz_std = {"HDZero 540p90", 90};
  const int clip = d.recording();
  SAME(d.recorder.spec.std, hdzero ? VideoStd::Hdz540p90 : VideoStd::Ntsc);
  d.picture_goes();
  d.pass(3000);
  d.goes_on(clip);
  d.engine.hdz_std = {"HDZero 540p60", 60};  // (its pictures are of one size with the other's)
  d.engine.video_std = {"PAL", 50};
  d.picture_comes();
  d.pass(300);
  d.ended_and_saved(clip);
  d.pass(1500);
  d.goes_on(clip + 1);
  SAME(d.recorder.spec.std, hdzero ? VideoStd::Hdz540p60 : VideoStd::Pal);
}

// One found for a moment in the noise, say: the clip ends, and the picture's next one is not held back.
void a_moment_of_another_standard_is_followed_by_a_clip_of_the_first() {
  Dvr d;
  const int clip = d.recording();
  d.picture_goes();
  d.pass(3000);
  d.engine.video_std = {"PAL", 50};
  d.picture_comes();
  d.pass(500);
  d.ended_and_saved(clip);
  d.engine.video_std = {"NTSC", 59.94};
  d.pass(1500);
  d.goes_on(clip + 1);
  SAME(d.recorder.spec.std, VideoStd::Ntsc);
}

void a_clip_stopped_by_hand_during_the_wait_is_not_started_again() {
  Dvr d;
  const int clip = d.recording();
  d.picture_goes();
  d.pass(3000);
  d.press();
  d.ended_and_saved(clip);
  d.picture_comes();
  d.pass(3000);
  SAME(d.recorder.begun, clip);
  d.picture_goes();  // a loss that would have ended the clip arms it again
  d.pass(10'500);
  d.picture_comes();
  d.pass(1500);
  d.goes_on(clip + 1);
}

void a_clip_stopped_by_hand_is_followed_by_one_on_another_channel() {
  Dvr d;
  const int clip = d.recording();
  d.press();
  d.ended_and_saved(clip);
  d.pass(3000);
  SAME(d.recorder.begun, clip);
  d.tune(5800);
  d.pass(1500);
  d.goes_on(clip + 1);
}

// The encoder, say, or the disk: no other is tried at once, nor after a loss that a clip goes on through.
void a_clip_that_fails_is_not_started_again_until_the_picture_has_been_lost_for_long() {
  Dvr d;
  const int clip = d.recording();
  d.recorder.finish("Recording failed", false);
  d.pass(3000);
  SAME(d.state().notices, std::vector<std::string>{"Recording failed"});
  SAME(d.recorder.begun, clip);
  d.picture_goes();
  d.pass(2000);
  d.picture_comes();
  d.pass(1500);
  SAME(d.recorder.begun, clip);
  d.picture_goes();
  d.pass(10'500);
  d.picture_comes();
  d.pass(1500);
  d.goes_on(clip + 1);
}

// The same for one that cannot even be begun: said once, not at every poll.
void a_clip_that_cannot_be_begun_is_told_of_once() {
  Dvr d;
  d.recorder.refuses = "no encoder";
  d.settings.update([](Settings &s) { s.auto_record = true; });
  d.run();
  d.engine.locked = true;
  d.pass(8000);
  SAME(d.state().notices, std::vector<std::string>{"no encoder"});
  SAME(d.state().record.kind, Kind::Ready);
}

// The adapter opened again under it: the clip ends, and the picture that is back has its own.
void a_reopen_ends_the_clip_and_the_picture_that_is_back_has_another() {
  Dvr d;
  const int clip = d.recording();
  d.recorder.by_itself = true;
  d.engine.stopped = "wedged";
  d.pass(3000);
  SAME(d.link(), LinkState::Running);
  SAME(d.recorder.begun, clip + 1);
  CHECK(!d.recorder.stopped);
}

// ---------------------------------------------------------------------------------------- the Record button
void a_clip_from_the_record_button_has_no_wait() {
  Dvr d;
  const int clip = d.by_hand();
  d.picture_goes();
  d.pass(90'000, 250);
  d.goes_on(clip);
  SAME(d.system.screen, std::vector<bool>{true});  // (nor does the screen go dark on it)
  d.picture_comes();
  d.pass(1500);
  d.goes_on(clip);
  d.press();
  d.ended_and_saved(clip);
  SAME(d.state().record.kind, Kind::Ready);
}

void turned_on_after_a_clip_by_hand_auto_record_starts_one() {
  Dvr d;
  const int clip = d.by_hand();
  d.press();
  d.ended_and_saved(clip);
  d.auto_record_on();
  d.pass(1500);
  d.goes_on(clip + 1);
}

void turned_on_during_a_clip_by_hand_auto_record_takes_that_one_over() {
  Dvr d;
  const int clip = d.by_hand();
  d.auto_record_on();
  d.pass(1500);
  d.goes_on(clip);
  d.press();
  d.ended_and_saved(clip);
  d.pass(3000);
  SAME(d.recorder.begun, clip);
}

void with_no_picture_there_is_nothing_to_record() {
  Dvr d;
  d.run();
  SAME(d.state().record.kind, Kind::Off);
  d.press();
  SAME(d.recorder.begun, 0);
}

void a_clip_is_of_the_shape_the_rate_and_in_the_folder_the_settings_say() {
  Dvr d;
  d.settings.update([](Settings &s) { s.wide = true, s.dvr_quality = DvrQuality::Best, s.dvr_osd = false; });
  d.by_hand();
  CHECK(d.recorder.spec.wide && !d.recorder.spec.osd);
  CHECK(d.recorder.spec.bitrate == dvr_bitrate(DvrQuality::Best, 0, VideoStd::Ntsc, true));
  SAME(d.recorder.spec.folder, d.system.clips());
  d.press();
  d.recorder.finish();
  d.settings.update([&](Settings &s) { s.dvr_folder = d.system.folder.path() + "/Flüge"; });
  d.pass(300);
  d.press();
  SAME(d.recorder.spec.folder, d.system.folder.path() + "/Flüge");
}

// ---------------------------------------------------------------------------------------- the folder
void write(const std::string &folder, const std::string &name, size_t bytes) {
  std::error_code e;
  fs::create_directories(fs::path(folder), e);
  std::ofstream(fs::path(folder) / name, std::ios::binary) << std::string(bytes, 'x');
}
std::vector<std::string> left(const std::string &folder) {
  std::vector<std::string> names;
  for (const auto &f : fs::directory_iterator(folder)) names.push_back(f.path().filename().string());
  std::sort(names.begin(), names.end());
  return names;
}

void only_names_the_app_gives_are_its_own() {
  for (const char *own : {"fpvDROID 2026-12-25 14.03.59.mp4", "fpvDROID 2026-12-25 14.03.59 (2).mp4",
                          "fpvDROID 2026-12-25 14.03.59 (12).mp4"})
    CHECK(own_clip_name(own));
  for (const char *other : {"fpvDROID-20261225-140359-123.mp4",  // the phone's
                            "fpvDROID 2026-12-25 14.03.59 best.mp4", "best fpvDROID 2026-12-25 14.03.59.mp4",
                            "fpvDROID 2026-12-25 14.03.59.mp4.part", "fpvDROID 2026-12-25 14.03.59.mov",
                            "fpvDROID 2026-12-25 14.03.59 ().mp4", "fpvDROID 2026-12-25 14.03.59 (2.mp4",
                            "fpvDROID 2026-12-25 14.03.59(2).mp4", "fpvDROID.mp4", ".mp4", ""})
    CHECK(!own_clip_name(other));
}

void the_clips_are_counted_and_beyond_the_space_set_the_oldest_deleted() {
  // (the least limit is a gigabyte: files of 400 MB, given that length and never written to)
  Dvr d;
  const std::string folder = d.system.clips();
  const std::vector<std::string> own = {"fpvDROID 2026-12-01 10.00.00.mp4", "fpvDROID 2026-12-02 10.00.00.mp4",
                                        "fpvDROID 2026-12-03 10.00.00.mp4", "fpvDROID 2026-12-04 10.00.00.mp4"};
  const std::string phones = "fpvDROID-20261101-100000-000.mp4", kept = "fpvDROID 2026-11-02 10.00.00 the gap.mp4";
  const auto now = fs::file_time_type::clock::now();
  int age = 100;
  for (const std::string &name : {phones, kept, own[0], own[1], own[2], own[3]}) {
    write(folder, name, 0);
    std::error_code e;
    fs::resize_file(fs::path(folder) / name, 400'000'000, e);
    CHECK(!e);
    fs::last_write_time(fs::path(folder) / name, now - std::chrono::hours(age--));
  }
  write(folder, "notes.txt", 10);
  write(folder, "fpvDROID 2026-10-01 10.00.00.mp4.part", 10);
  d.start();
  d.pass(300);
  CHECK(d.state().clips.known && d.state().clips.count == 6 && d.state().clips.bytes == 2'400'000'000 &&
        d.state().clips.free == d.system.free);
  SAME(left(folder).size(), size_t{8});  // no limit, nothing deleted
  // 1 GB: the app's own come to 1.6, and two go; what is the user's stays, though it is older
  d.settings.update([](Settings &s) { s.dvr_keep_gb = 1; });
  d.act([](Actions &a) { a.count_clips(); });
  const auto names = left(folder);
  SAME(names.size(), size_t{6});
  for (const std::string &gone : {own[0], own[1]}) CHECK(std::find(names.begin(), names.end(), gone) == names.end());
  for (const std::string &there : {own[2], own[3], phones, kept})
    CHECK(std::find(names.begin(), names.end(), there) != names.end());
  SAME(d.state().clips.count, 4);
  SAME(d.state().notices,
       std::vector<std::string>{tr(Plural::dvr_deleted_oldest, 2, {2, size_words(800'000'000), tr(Txt::dvr_keep_gb, {1})})});
  // and again when a clip has been saved, not before
  write(folder, "fpvDROID 2026-12-05 10.00.00.mp4", 0);
  fs::resize_file(fs::path(folder) / "fpvDROID 2026-12-05 10.00.00.mp4", 400'000'000);
  d.pass(1000);
  SAME(left(folder).size(), size_t{7});
  d.plug(at_usb3());
  d.engine.finish_scan({{5769.2, "R4", 31}});
  d.engine.locked = true;
  d.pass(500);
  d.press();
  d.press();
  d.recorder.finish();
  d.pass(300);
  SAME(left(folder).size(), size_t{6});
  SAME(d.state().clips.count, 4);
}

// The space set for the clips is of the folder it was set for: a count of that one still under way as another is chosen
// clears the first alone, and the figures say which folder they are of.
void another_folder_is_not_cleared_by_the_space_set_for_the_last() {
  Dvr d;
  const std::string first = d.system.clips(), other = d.system.folder.path() + "/Flights";
  for (const std::string &folder : {first, other})
    for (int day = 1; day <= 6; day++) {
      const std::string name = "fpvDROID 2026-11-0" + std::to_string(day) + " 10.00.00.mp4";
      write(folder, name, 0);
      fs::resize_file(fs::path(folder) / name, 400'000'000);
    }
  d.start();
  d.pass(300);
  SAME(d.state().clips.count, 6);
  d.files.held = true;
  d.settings.update([](Settings &s) { s.dvr_keep_gb = 1; });
  d.act([](Actions &a) { a.count_clips(); });
  // (as the menu does it)
  d.settings.update([&](Settings &s) { s.dvr_folder = other; });
  d.act([](Actions &a) { a.count_clips(); });
  SAME(d.state().clips.folder, std::string());
  d.files.held = false;
  d.pass(300);
  SAME(left(first).size(), size_t{2});
  SAME(left(other).size(), size_t{6});
  CHECK(d.state().clips.folder == other && d.state().clips.count == 6);
  // it waits there, however often they are counted, and across the app's end
  CHECK(keep_waits(d.settings.get()) && keep_in_force(d.settings.get()) == 0);
  SAME(settings_from_text(to_text(d.settings.get())).dvr_keep_gb, 1);
  d.act([](Actions &a) { a.count_clips(); });
  SAME(left(other).size(), size_t{6});
  // back in the first it still holds; and in the other once the user has said so
  d.settings.update([](Settings &s) { s.dvr_folder = ""; });
  SAME(keep_in_force(d.settings.get()), 1);
  d.settings.update([&](Settings &s) { s.dvr_folder = s.dvr_keep_folder = other; });
  d.act([](Actions &a) { a.count_clips(); });
  SAME(left(other).size(), size_t{2});
}

// Where the clips of the other folder are within it, nobody has to be asked: it holds there as soon as they are counted.
void where_the_clips_fit_the_space_set_holds_in_another_folder_too() {
  Dvr d;
  const std::string other = d.system.folder.path() + "/Flights";
  write(other, "fpvDROID 2026-11-01 10.00.00.mp4", 5);
  write(d.system.folder.path(), "file", 1);
  d.settings.update([&](Settings &s) { s.dvr_keep_gb = 1, s.dvr_folder = other; });
  CHECK(keep_waits(d.settings.get()));
  d.start();
  d.pass(300);
  SAME(d.settings.get().dvr_keep_folder, other);
  SAME(keep_in_force(d.settings.get()), 1);
  // not in one that is not there now (a disk unplugged): what is in it nobody knows
  const std::string away = d.system.folder.path() + "/file/Clips";
  d.settings.update([&](Settings &s) { s.dvr_folder = away; });
  d.act([](Actions &a) { a.count_clips(); });
  d.pass(300);
  CHECK(keep_waits(d.settings.get()));
}

void counted_once_more_however_often_it_was_asked_for_meanwhile() {
  Dvr d;
  d.files.held = true;
  d.start();
  for (int i = 0; i < 20; i++) d.act([](Actions &a) { a.count_clips(); });
  SAME(d.files.waiting(), size_t{1});
  CHECK(!d.state().clips.known);
  write(d.system.clips(), "fpvDROID 2026-12-05 10.00.00.mp4", 5);
  d.files.held = false;
  d.pass(100);
  SAME(d.state().clips.count, 1);
  SAME(d.system.frees, 2);  // the one under way, which may have looked before the last of them asked, and one more
}

void a_folder_chosen_that_cannot_be_is_told_of_once() {
  Dvr d;
  write(d.system.folder.path(), "file", 1);  // (no folder can be made in a file)
  const std::string bad = d.system.folder.path() + "/file/Clips";
  d.settings.update([&](Settings &s) { s.dvr_folder = bad; });
  d.start();
  d.pass(100);
  d.act([](Actions &a) { a.count_clips(); });
  SAME(d.state().notices, std::vector<std::string>{tr(Txt::dvr_folder_unusable, {bad})});
}

void the_folder_is_opened_and_made_if_there_is_none() {
  Dvr d;
  d.start();
  d.act([](Actions &a) { a.open_clips_folder(); });
  SAME(d.system.opened, std::vector<std::string>{d.system.clips()});
  CHECK(fs::is_directory(d.system.clips()));
  CHECK(d.state().notices.empty());
  d.system.opens = false;
  d.act([](Actions &a) { a.open_clips_folder(); });
  SAME(d.state().notices, std::vector<std::string>{tr(Txt::dvr_no_folder_app, {d.system.clips()})});
}

void the_encoder_is_asked_for_off_the_sessions_thread() {
  Dvr d;
  d.asks.held = true;
  d.run();
  CHECK(!d.state().encoder);  // (it takes seconds: the adapter is not kept waiting)
  d.asks.held = false;
  d.pass(100);
  CHECK(d.state().encoder == d.recorder.with);
  // a clip had to take another: the DVR tab says that one from then on
  d.recording();
  d.recorder.with = {"H.265, a test's", Codec::H265};
  d.press();
  d.recorder.finish();
  d.pass(100);
  CHECK(d.state().encoder == d.recorder.with);
  Dvr none;
  none.recorder.with.name = "";
  none.start();
  none.pass(100);
  CHECK(none.state().encoder && none.state().encoder->name.empty());
}
}  // namespace

int main() {
  a_picture_back_within_the_wait_goes_on_in_the_same_clip();
  a_picture_back_but_not_yet_locked_ends_the_wait();
  a_picture_not_back_within_the_wait_saves_the_clip_and_auto_record_is_armed_again();
  another_channel_during_the_wait_ends_the_clip_at_once();
  a_retune_of_the_same_channel_during_the_wait_keeps_the_clip();
  another_mode_or_standard_during_the_wait_ends_the_clip_at_once(true);
  another_mode_or_standard_during_the_wait_ends_the_clip_at_once(false);
  a_moment_of_another_standard_is_followed_by_a_clip_of_the_first();
  a_clip_stopped_by_hand_during_the_wait_is_not_started_again();
  a_clip_stopped_by_hand_is_followed_by_one_on_another_channel();
  a_clip_that_fails_is_not_started_again_until_the_picture_has_been_lost_for_long();
  a_clip_that_cannot_be_begun_is_told_of_once();
  a_reopen_ends_the_clip_and_the_picture_that_is_back_has_another();
  a_clip_from_the_record_button_has_no_wait();
  turned_on_after_a_clip_by_hand_auto_record_starts_one();
  turned_on_during_a_clip_by_hand_auto_record_takes_that_one_over();
  with_no_picture_there_is_nothing_to_record();
  a_clip_is_of_the_shape_the_rate_and_in_the_folder_the_settings_say();
  only_names_the_app_gives_are_its_own();
  the_clips_are_counted_and_beyond_the_space_set_the_oldest_deleted();
  another_folder_is_not_cleared_by_the_space_set_for_the_last();
  where_the_clips_fit_the_space_set_holds_in_another_folder_too();
  counted_once_more_however_often_it_was_asked_for_meanwhile();
  a_folder_chosen_that_cannot_be_is_told_of_once();
  the_folder_is_opened_and_made_if_there_is_none();
  the_encoder_is_asked_for_off_the_sessions_thread();
  return done("dvr_control_tests");
}
