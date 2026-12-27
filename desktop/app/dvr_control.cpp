// fpvDROID desktop: the DVR's side of the session. See dvr_control.h.
#include "dvr_control.h"

#include <filesystem>
#include <memory>
#include <system_error>
#include <utility>

#include "record/clip_file.h"
#include "status_words.h"
#include "text.h"

namespace kp::desk {

namespace fs = std::filesystem;

DvrControl::DvrControl(Engine &engine, Recorder &recorder, SettingsStore &settings, const SystemPorts &system,
                       Worker &files, Worker &asks, std::function<void(std::function<void()>)> post,
                       std::function<void(const std::string &)> say)
    : _engine(engine), _recorder(recorder), _settings(settings), _system(system), _files(files), _asks(asks),
      _post(std::move(post)), _say(std::move(say)) {}

// ---------------------------------------------------------------------------------------- the clips
void DvrControl::update(std::optional<VideoStd> locked, bool watching) {
  carry_out(_rule.update(locked, watching, watching ? _engine.picture_generation() : 0, _settings.get().auto_record,
                         _system.now_ms()));
}

void DvrControl::toggle(bool watching) {
  carry_out(_rule.toggle(watching, _engine.picture_generation(), _system.now_ms()));
}

void DvrControl::tuned(bool another) { _rule.tuned(another); }

void DvrControl::stop() {
  if (_making) _recorder.stop();
}

void DvrControl::carry_out(const DvrRule::Order &o) {
  if (o.stop) stop();
  if (!o.start) return;
  const Settings s = _settings.get();
  ClipSpec clip;
  clip.std = *o.start;
  clip.wide = shown_wide(s, *o.start);
  clip.osd = s.dvr_osd;
  clip.bitrate = dvr_bitrate(s.dvr_quality, s.dvr_bitrate_bps, *o.start, clip.wide);
  clip.folder = folder(s);
  _making = true;  // (done() may be on its way before start() is back)
  const std::string why = _recorder.start(clip, [post = _post, this](bool, std::string words) {
    post([this, words = std::move(words)] {
      _making = false;
      if (_encoder) _encoder = _recorder.encoder();  // (the clip may have had to take another; known by now: no wait)
      _rule.ended();
      _engine.log(words);
      _say(words);
      count();
    });
  });
  if (why.empty()) return;
  _making = false;
  _rule.not_started();
  _engine.log("DVR: no clip: " + why);
  _say(why);
}

// ---------------------------------------------------------------------------------------- their folder
std::string DvrControl::folder(const Settings &s) const {
  if (!s.dvr_folder.empty()) return s.dvr_folder;
  if (!_videos) _videos = _system.videos_folder();  // (a clip before the session has said: not without a folder)
  return _videos->empty() ? "" : *_videos + "/fpvDROID";
}

void DvrControl::count() {
  if (_counting) {  // (once more when that is over, however often it was asked for)
    _count_again = true;
    return;
  }
  _counting = true;
  struct Counted {
    std::vector<ClipFile> gone;
    ClipsInfo clips;
    bool usable = true;
  };
  const auto c = std::make_shared<Counted>();
  const Settings s = _settings.get();  // (once: the space set for one folder must not clear another)
  const int gb = keep_in_force(s);
  const std::string in = folder(s);
  _files.run("DVR clips",
             [c, gb, in, chosen = s.dvr_folder, free = _system.free_bytes] {
               std::error_code no;
               if (!chosen.empty() && !fs::is_directory(path_of(in), no)) c->usable = fs::create_directories(path_of(in), no);
               std::vector<ClipFile> all = clips_in(in), own;
               for (const ClipFile &f : all)
                 if (own_clip_name(utf8_of(path_of(f.path).filename()))) own.push_back(f);
               for (const ClipFile &f : oldest_beyond(std::move(own), keep_bytes(gb))) {
                 std::error_code e;
                 if (!fs::remove(path_of(f.path), e)) continue;  // (open in a player, say: the next time, then)
                 c->gone.push_back(f);
                 std::erase_if(all, [&](const ClipFile &x) { return x.path == f.path; });
               }
               c->clips = clips_info(all, in.empty() ? std::nullopt : free(in));
               c->clips.folder = chosen;
             },
             [this, c, gb, in, chosen = s.dvr_folder] {
               _counting = false;
               if (c->usable) _unusable.clear();
               else if (std::exchange(_unusable, in) != in) _say(tr(Txt::dvr_folder_unusable, {in}));  // (told once)
               _clips = c->clips;
               if (const ClipsInfo gone = clips_info(c->gone, {}); gone.count > 0) {
                 const std::string said =
                     tr(Plural::dvr_deleted_oldest, gone.count, {gone.count, size_words(gone.bytes), keep_words(gb)});
                 _engine.log("DVR: " + said);
                 _say(said);
               }
               // a space set for another folder, and these clips are within it: it holds for them too from now on
               if (c->usable && keep_waits(_settings.get()))
                 _settings.update([&](Settings &now) {
                   if (now.dvr_folder == chosen && keep_question(_clips, now.dvr_keep_gb).empty()) now.dvr_keep_folder = chosen;
                 });
               if (std::exchange(_count_again, false)) count();
             });
}

void DvrControl::open_folder() {
  const std::string in = folder(_settings.get());
  const auto opened = std::make_shared<bool>(false);
  _asks.run("clips folder",
            [opened, in, open = _system.open_folder] {
              std::error_code e;
              if (!in.empty()) fs::create_directories(path_of(in), e);  // (there is none before the first clip)
              *opened = open(in);
            },
            [this, opened, in] {
              if (!*opened) _say(tr(Txt::dvr_no_folder_app, {in}));
            });
}

void DvrControl::find_encoder() {
  _finding = true;
  const auto found = std::make_shared<ClipEncoder>();
  _asks.run("video encoder", [found, &recorder = _recorder] { *found = recorder.encoder(); },
            [this, found] {
              _finding = false;
              _engine.log("DVR: encoder: " + (found->name.empty() ? "none" : found->name));
              _encoder = *found;
            });
}

}  // namespace kp::desk
