// fpvDROID desktop: the DVR's rules. See dvr_rules.h.
#include "dvr_rules.h"

#include <algorithm>
#include <limits>

#include "record/clip_file.h"
#include "status_words.h"
#include "text.h"

namespace kp::desk {

// ---------------------------------------------------------------------------------------- when
DvrRule::Order DvrRule::start(VideoStd std, int64_t now_ms) {
  _recorded = std;
  _making = {std, now_ms};
  return {false, std};
}

DvrRule::Order DvrRule::update(std::optional<VideoStd> locked, bool watching, int64_t generation, bool auto_record,
                               int64_t now_ms) {
  const int64_t feed = watching ? generation : 0;
  const bool live = feed % 2 == 1;  // a picture, not the card
  const auto eligible = live ? locked : std::nullopt;
  const bool another = eligible && eligible != _std && _making && *eligible != _making->std;
  if (feed != _feed || eligible != _std) _since = now_ms;
  _feed = feed;
  _std = eligible;
  if (!auto_record) {  // turned on, it takes over the clip under way, or starts one
    _recorded = _making ? std::optional(_making->std) : std::nullopt;
    return {another, std::nullopt};
  }
  if (!_recorded) {
    if (!_making && eligible && now_ms - _since >= kLockMs) return start(*eligible, now_ms);
  } else if (!watching || (eligible && eligible != _recorded) || (!live && now_ms - _since >= kOutageMs)) {
    _recorded.reset();
    return {_making.has_value(), std::nullopt};
  }
  return {};
}

DvrRule::Order DvrRule::toggle(bool watching, int64_t generation, int64_t now_ms) {
  if (_making) return {true, std::nullopt};
  // (only of the picture the last poll saw: another may be of another standard)
  if (watching && _std && generation == _feed) return start(*_std, now_ms);
  return {};
}

void DvrRule::tuned(bool another) {
  if (another) _recorded.reset();
  _std.reset();
}

RecordState DvrRule::state(bool stopping) const {
  using Kind = RecordState::Kind;
  if (_making)
    return {stopping ? Kind::Saving : Kind::Recording, _making->std, static_cast<double>(_making->since) / 1000};
  if (_std) return {Kind::Ready, *_std, 0};
  return {};
}

// ---------------------------------------------------------------------------------------- bitrates
bool shown_wide(const Settings &s, VideoStd std) { return info(std).hdzero ? s.hdz_wide : s.wide; }

ClipBitrate dvr_bitrate(DvrQuality quality, int custom_bps, VideoStd std, bool wide) {
  if (quality == DvrQuality::Custom) return {custom_bps, custom_bps};
  // Mb/s: Low, Balanced, Best: DvrFormat.kt's recordingRates (made by scripts/dvr-bitrates.mjs;
  // tests/dvr_rules_tests.cpp holds these against that file). HDZero's 540 modes are always 4:3 and its 1080p30 always
  // 16:9.
  struct Rates {
    int h265[3], h264[3];
  };
  struct Shapes {
    Rates narrow, wide;  // for a clip of the shape 4:3, and 16:9
  };
  static constexpr Shapes kRates[] = {
      {{{4, 7, 13}, {4, 8, 14}}, {{4, 8, 16}, {5, 9, 17}}},      // NTSC
      {{{4, 8, 14}, {5, 9, 15}}, {{4, 9, 17}, {5, 10, 19}}},     // PAL
      {{{5, 10, 19}, {6, 12, 22}}, {{6, 11, 22}, {7, 14, 26}}},  // HDZero 720p60
      {{{5, 9, 18}, {6, 11, 20}}, {{5, 9, 18}, {6, 11, 20}}},    // 540p90
      {{{4, 8, 15}, {5, 9, 16}}, {{4, 8, 15}, {5, 9, 16}}},      // 540p60
      {{{6, 12, 23}, {8, 15, 29}}, {{6, 12, 23}, {8, 15, 29}}},  // 1080p30
  };
  static_assert(std::size(kRates) == static_cast<size_t>(VideoStd::Hdz1080p30) + 1);
  const Shapes &s = kRates[static_cast<int>(std)];
  const Rates &r = wide ? s.wide : s.narrow;
  const int q = static_cast<int>(quality);
  return {r.h265[q] * 1'000'000, r.h264[q] * 1'000'000};
}

std::string mbps_words(int bps) {
  std::string s = std::to_string(bps / 1'000'000);
  if (const int rest = bps % 1'000'000) {
    const std::string r = std::to_string(rest);
    s += "." + std::string(6 - r.size(), '0') + r;
    s.erase(s.find_last_not_of('0') + 1);
  }
  return s;
}

namespace {
std::string_view trimmed(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

const char *quality_title(DvrQuality q) {
  switch (q) {
    case DvrQuality::Low: return raw(Txt::dvr_quality_low);
    case DvrQuality::Balanced: return raw(Txt::dvr_quality_balanced);
    case DvrQuality::Best: return raw(Txt::dvr_quality_best);
    case DvrQuality::Custom: break;
  }
  return raw(Txt::dvr_quality_custom);
}
}  // namespace

std::optional<int> parse_mbps(std::string_view text) {
  int64_t bps = 0;
  int decimals = -1, digits = 0;  // decimals: how many so far (-1: no point yet)
  for (const char c : trimmed(text)) {
    if (c == '.' || c == ',') {
      if (decimals >= 0) return std::nullopt;
      decimals = 0;
      continue;
    }
    if (c < '0' || c > '9') return std::nullopt;
    digits++;
    if (decimals >= 6) {  // less than a bit a second: nothing but noughts may be
      if (c != '0') return std::nullopt;
      continue;
    }
    if (decimals >= 0) decimals++;
    bps = bps * 10 + (c - '0');
    if (bps > std::numeric_limits<int>::max()) return std::nullopt;
  }
  for (int i = std::max(decimals, 0); i < 6; i++) bps *= 10;
  if (digits == 0 || bps <= 0 || bps > std::numeric_limits<int>::max()) return std::nullopt;
  return static_cast<int>(bps);
}

std::string quality_words(const Settings &s, DvrQuality quality, std::optional<VideoStd> locked, Codec codec) {
  const std::string title = quality_title(quality);
  if (quality == DvrQuality::Custom) return tr(Txt::dvr_quality_rates, {title, mbps_words(s.dvr_bitrate_bps)});
  const auto rate = [&](VideoStd std) { return dvr_bitrate(quality, 0, std, shown_wide(s, std)).of(codec); };
  const auto of = [&](VideoStd std) { return std::string(info(std).title) + " " + mbps_words(rate(std)); };
  std::string figures;
  if (locked) {
    figures = of(*locked);
  } else if (s.hdzero) {
    int least = std::numeric_limits<int>::max(), most = 0;
    for (const VideoStd std : {VideoStd::Hdz720p60, VideoStd::Hdz540p90, VideoStd::Hdz540p60, VideoStd::Hdz1080p30}) {
      least = std::min(least, rate(std));
      most = std::max(most, rate(std));
    }
    figures = tr(Txt::system_hdzero) + " " + mbps_words(least) + (least == most ? "" : "–" + mbps_words(most));
  } else if (rate(VideoStd::Ntsc) == rate(VideoStd::Pal)) {
    figures = "NTSC/PAL " + mbps_words(rate(VideoStd::Pal));
  } else {
    figures = of(VideoStd::Ntsc) + ", " + of(VideoStd::Pal);
  }
  return tr(Txt::dvr_quality_rates, {title, figures});
}

// ---------------------------------------------------------------------------------------- the space for the clips
bool keep_waits(const Settings &s) { return s.dvr_keep_gb > 0 && s.dvr_keep_folder != s.dvr_folder; }
int keep_in_force(const Settings &s) { return keep_waits(s) ? 0 : s.dvr_keep_gb; }

int64_t keep_bytes(int gb) { return gb <= 0 ? std::numeric_limits<int64_t>::max() : gb * int64_t{1'000'000'000}; }
std::string keep_words(int gb) { return gb <= 0 ? tr(Txt::dvr_keep_all) : tr(Txt::dvr_keep_gb, {gb}); }

std::optional<int> parse_keep_gb(std::string_view text) {
  int gb = 0;
  for (const char c : trimmed(text)) {
    if (c < '0' || c > '9') return std::nullopt;
    gb = gb * 10 + (c - '0');
    if (gb > kMaxKeepGb) return std::nullopt;
  }
  return gb > 0 ? std::optional(gb) : std::nullopt;
}

std::string keep_question(const ClipsInfo &clips, int gb) {
  // of the app's own, which alone are deleted: and not the newest of them (oldest_beyond())
  const int64_t bytes = clips.bytes - clips.others_bytes;
  if (gb <= 0 || (clips.known && (bytes <= keep_bytes(gb) || clips.count - clips.others_count < 2))) return "";
  if (!clips.known) return tr(Txt::dvr_keep_confirm_unknown, {keep_words(gb)});
  return tr(Txt::dvr_keep_confirm, {size_words(bytes), keep_words(gb)});
}

std::vector<ClipFile> oldest_beyond(std::vector<ClipFile> clips, int64_t most_bytes) {
  // (of one second: by their names, which hold the time they began)
  std::sort(clips.begin(), clips.end(), [](const ClipFile &a, const ClipFile &b) {
    return a.modified != b.modified ? a.modified < b.modified : a.path < b.path;
  });
  int64_t total = 0;
  for (const ClipFile &c : clips) total += c.bytes;
  size_t gone = 0;
  for (; gone + 1 < clips.size() && total > most_bytes; gone++) total -= clips[gone].bytes;
  clips.resize(gone);
  return clips;
}

ClipsInfo clips_info(const std::vector<ClipFile> &clips, std::optional<int64_t> free) {
  ClipsInfo c{true, static_cast<int>(clips.size()), 0, 0, free};
  for (const ClipFile &f : clips) {
    c.bytes += f.bytes;
    c.seconds += f.seconds;
    if (own_clip_name(utf8_of(path_of(f.path).filename()))) continue;
    c.others_count++;
    c.others_bytes += f.bytes;
  }
  return c;
}

std::string clips_words(const ClipsInfo &c) {
  if (c.count == 0) return tr(Txt::dvr_no_clips);
  return tr(Plural::dvr_clips, c.count, {c.count}) + kSep + size_words(c.bytes) + kSep + length_words(c.seconds);
}

}  // namespace kp::desk
