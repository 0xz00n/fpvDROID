// fpvDROID desktop: the DVR's side of the session: clips made as dvr_rules.h says, by the Recorder; the folder they go
// to, kept within the space set for it; and what the DVR tab says of the two. The Android app's DvrControl.kt.
// A clip also ends by itself when the picture goes elsewhere (another channel, a scan, the radio closed): the Engine
// sees to that.
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dvr_rules.h"
#include "engine.h"
#include "ports.h"
#include "record/recorder.h"
#include "settings.h"
#include "state.h"

namespace kp::desk {

class DvrControl {
public:
  // files: the worker that reads and clears the folder. asks: the one for what the system may take its time over.
  // post: has what it is given done on the session's thread. say: a notice for the user.
  DvrControl(Engine &engine, Recorder &recorder, SettingsStore &settings, const SystemPorts &system, Worker &files,
             Worker &asks, std::function<void(std::function<void()>)> post, std::function<void(const std::string &)> say);

  // At each status poll. locked: the standard (or HDZero mode) of the watched picture; watching: a channel is watched.
  void update(std::optional<VideoStd> locked, bool watching);
  void toggle(bool watching);  // the Record button
  void tuned(bool another);    // a tune; another: of another channel
  void stop();                 // the clip under way takes no more pictures, and is saved
  bool making() const { return _making; }  // one is being made, or saved
  bool uses_recorder() const { return _making || _finding; }  // ... or the recorder is asked something, on a worker
  RecordState state() const { return _rule.state(_making && _recorder.stopping()); }

  // The clips kept within the space set for them (keep_in_force(): the oldest beyond it deleted), then counted: at
  // the start, when the DVR tab opens, when a clip has been saved, when that space changes.
  void count();
  const ClipsInfo &clips() const { return _clips; }
  // The system's folder for videos, in which the clips' own is: asked for once, by the session and on a worker, as the
  // system may take its time over it (a folder on a network).
  void videos_folder_is(std::string folder) { _videos = std::move(folder); }
  bool videos_folder_known() const { return _videos.has_value(); }
  void open_folder();
  // The encoder, asked for once: that takes seconds the first time.
  void find_encoder();
  const std::optional<ClipEncoder> &encoder() const { return _encoder; }  // none: not found out yet

private:
  void carry_out(const DvrRule::Order &o);
  std::string folder(const Settings &s) const;

  Engine &_engine;
  Recorder &_recorder;
  SettingsStore &_settings;
  const SystemPorts &_system;
  Worker &_files, &_asks;
  const std::function<void(std::function<void()>)> _post;
  const std::function<void(const std::string &)> _say;
  DvrRule _rule;
  bool _making = false;
  ClipsInfo _clips;
  mutable std::optional<std::string> _videos;
  bool _counting = false, _count_again = false;
  std::string _unusable;  // the folder chosen that is not there and cannot be made (a disk unplugged)
  bool _finding = false;
  std::optional<ClipEncoder> _encoder;
};

}  // namespace kp::desk
