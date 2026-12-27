// fpvDROID desktop: the DVR's rules: when a clip begins and ends, at what bitrate, which clips go when the space for
// them is used up, and the words on its tab. The Android app's DvrControl.kt, DvrFormat.kt, DvrFolder.kt and
// DvrPage.kt; making the clips and naming them is record/'s.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "record/recorder.h"
#include "settings.h"
#include "state.h"

namespace kp::desk {

// When a clip is recorded, one at a time: the Record button, and Auto-record. Told at each poll what the decoder has
// locked to and which stretch of picture is on the screen, and when a channel is tuned; it says when to start a clip
// and when to stop the one under way. A clip also ends by itself when the picture goes elsewhere (Recorder::feed_ends).
//
// Auto-record makes one clip of a reception, which is over when the picture has been away for kOutageMs, or is back in
// another standard or mode: a shorter loss is part of it, and of its clip. It starts no other until then, also when
// that clip was stopped by hand or failed.
//
// A clip from the button waits for the picture as long as it takes, but ends too when it is back in another standard or
// mode: a clip keeps the pace it began with (record/clip_places.h), and two HDZero modes can be of one size.
class DvrRule {
public:
  static constexpr int64_t kLockMs = 1000;  // how long a picture must have been locked for Auto-record to start
  // How long it may be lost before the clip ends (dvr_auto_record_detail says it).
  static constexpr int64_t kOutageMs = 10'000;

  struct Order {
    bool stop = false;  // the clip under way takes no more pictures
    // A clip of this: what came of it is said by not_started() or, once it is over, ended().
    std::optional<VideoStd> start;
  };

  // At each status poll. locked: the standard (or HDZero mode) of a watched picture the decoder has locked to;
  // generation: Screen::picture_generation(), odd while there is a picture; now_ms: the steady clock's.
  Order update(std::optional<VideoStd> locked, bool watching, int64_t generation, bool auto_record, int64_t now_ms);
  Order toggle(bool watching, int64_t generation, int64_t now_ms);  // the Record button
  // A tune. another: a new channel is a new reception, also when its picture replaces the old between two looks at the
  // screen. After any, Record waits for the next poll to say what is there.
  void tuned(bool another);
  void not_started() { _making.reset(); }  // the clip that was ordered could not be
  void ended() { _making.reset(); }        // it is saved, or has failed

  RecordState state(bool stopping) const;  // the Record button's; stopping: Recorder::stopping()

private:
  struct Making {
    VideoStd std;
    int64_t since;
  };
  Order start(VideoStd std, int64_t now_ms);

  std::optional<VideoStd> _std;       // what a clip would be recorded in now (none: Record is not offered)
  int64_t _feed = 0;                  // the picture's generation at the last poll (0: no channel watched)
  int64_t _since = 0;                 // when a poll first found that standard, or none, in that feed
  std::optional<Making> _making;
  std::optional<VideoStd> _recorded;  // what the clip of the reception under way is of, or was (none: it has had none)
};

// ---- bitrates ----
// The shape a picture of it, and so its clip, is shown at: 16:9, else 4:3.
bool shown_wide(const Settings &s, VideoStd std);
ClipBitrate dvr_bitrate(DvrQuality quality, int custom_bps, VideoStd std, bool wide);
std::string mbps_words(int bps);                   // "6", "7.25"
std::optional<int> parse_mbps(std::string_view text);  // "6,5": bits/s; none: no positive number of whole bits
// A choice of quality, with what it comes to: "Balanced · NTSC 7, PAL 8 Mb/s". locked: the standard there is now;
// before there is one, any of the channel's (an analog one's two, or the span of HDZero's modes). codec: the clips'.
std::string quality_words(const Settings &s, DvrQuality quality, std::optional<VideoStd> locked, Codec codec);

// ---- the space for the clips ----
inline constexpr int kKeepChoices[] = {0, 1, 5, 20};  // GB, before Custom (0: all of them)
inline constexpr int kMaxKeepGb = 10'000;
// The space set for the clips deletes the oldest at once, so it holds for the folder it was accepted for alone. In another
// it waits, and nothing is deleted there, until that one's clips have been counted: where they fit it is accepted by itself
// (DvrControl::count()), and else the user is asked (the DVR tab).
int keep_in_force(const Settings &s);  // GB in the folder there is now; 0: no limit
bool keep_waits(const Settings &s);
int64_t keep_bytes(int gb);        // the most the clips may come to: no limit for 0
std::string keep_words(int gb);    // "All", "20 GB"
std::optional<int> parse_keep_gb(std::string_view text);
// Only clips named as the app names them (own_clip_name() in record/clip_file.h) are deleted to make room, and only they
// count towards the limit. What to ask before that is set to gb, which deletes the oldest at once; "": nothing, they fit.
std::string keep_question(const ClipsInfo &clips, int gb);
// The oldest of the clips, to be deleted so that the rest come to at most that much: oldest first. The newest is never
// among them, even when it alone is more.
std::vector<ClipFile> oldest_beyond(std::vector<ClipFile> clips, int64_t most_bytes);

ClipsInfo clips_info(const std::vector<ClipFile> &clips, std::optional<int64_t> free);
std::string clips_words(const ClipsInfo &c);  // "3 clips · 412 MB · 9 min 12 s", "No clips"

}  // namespace kp::desk
