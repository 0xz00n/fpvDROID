// fpvDROID desktop: the settings, and the file they are kept in. See settings.h.
#include "settings.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#include "channels.h"
#include "dvr_rules.h"
#include "files.h"
#include "json.h"
#include "log.h"

namespace kp::desk {

namespace {

// ---------------------------------------------------------------------------------------- the file's text
// The enums' values by the names the Android app keeps them by, each list in its enum's order.
constexpr const char *kDiversity[] = {"BEST", "COMBINE"};
constexpr const char *kInfoDetail[] = {"NONE", "MINIMAL", "FULL"};
constexpr const char *kRate[] = {"AUTO", "R40", "R20"};
constexpr const char *kSystem[] = {"ANALOG", "DJI", "HDZERO"};
constexpr const char *kQuality[] = {"SPACE_SAVING", "BALANCED", "BEST", "CUSTOM"};

// Every setting that is kept: v(key, the setting, what it may be). One list for writing and for reading.
template <class S, class V>
void each(S &s, V &&v) {
  constexpr int kAny = 1 << 20;
  // channel
  v.number("channel_mhz", s.channel_mhz, 0, 7000);
  v.band("band", s.band);
  v.flag("channel_hdz", s.hdzero);
  // dvr
  v.flag("auto_record", s.auto_record);
  v.flag("dvr_osd", s.dvr_osd);
  v.number("dvr_bitrate_bps", s.dvr_bitrate_bps, ClipSpec::kLeastBps, ClipSpec::kMostBps);
  v.name("dvr_quality", s.dvr_quality, kQuality);
  v.number("dvr_keep_gb", s.dvr_keep_gb, 0, kMaxKeepGb);
  v.words("dvr_folder", s.dvr_folder);
  v.words("dvr_keep_folder", s.dvr_keep_folder);
  // view
  v.flag("wide", s.wide);
  v.flag("hdz_wide", s.hdz_wide);
  v.number("fit", s.fit, 0, 2);
  v.number("scale", s.scale, Settings::kScaleMin, Settings::kScaleMax);
  v.name("info_detail", s.info_detail, kInfoDetail);
  // picture
  v.flag("luma_comb", s.comb);
  v.flag("smooth_lines", s.smooth_lines);
  v.number("hold_frames", s.hold_frames, 0, 2);
  v.flag("auto_levels", s.auto_levels);
  v.flag("noise_filter", s.noise_filter);
  v.flag("weak_signal", s.weak_signal);
  v.flag("vsync", s.vsync);
  v.flag("hdz_osd", s.osd);
  v.flag("hdz_hide", s.hdz_hide);
  // signal
  v.name("sample_rate", s.sample_rate, kRate);
  v.name("diversity_mode", s.diversity, kDiversity);
  v.flag("offset_tune", s.offset_tune);
  v.flag("blind_spot_repair", s.blind_spot_repair);
  v.flag("gain_auto", s.gain_auto);
  v.number("gain_db", s.gain_db, 0.f, Settings::kGainMax);
  v.words("adapter", s.adapter);
  // spectrum
  v.name("spectrum_marks", s.spectrum_system, kSystem);
  v.number("dji_model", s.dji_model, 0, static_cast<int>(dji_models().size()) - 1);
  v.words("update_skipped", s.update_skipped);
  // the window
  v.flag("menu_open", s.menu_open);
  v.number("menu_width", s.menu_width, Settings::kMenuMin, Settings::kMenuMax);
  v.number("window_x", s.window_x, -kAny, kAny);
  v.number("window_y", s.window_y, -kAny, kAny);
  v.number("window_w", s.window_w, 1, kAny);
  v.number("window_h", s.window_h, 1, kAny);
  v.flag("maximized", s.maximized);
  v.flag("fullscreen", s.fullscreen);
  v.number("tab", s.tab, 0, kTabs - 1);
}

class Writer {
public:
  std::string out;
  void flag(const char *key, bool v) { put(key, v ? "true" : "false"); }
  void number(const char *key, int v, int, int) { put(key, std::to_string(v)); }
  // (to a thousandth, in whole numbers: printf would write a comma for the point where the system's language does)
  void number(const char *key, float v, float, float) {
    const long long m = std::llround(static_cast<double>(v) * 1000);
    std::string rest = std::to_string(std::llabs(m) % 1000);
    rest.insert(0, 3 - rest.size(), '0');
    put(key, (m < 0 ? "-" : "") + std::to_string(std::llabs(m) / 1000) + "." + rest);
  }
  void band(const char *key, char v) { put(key, json_quoted({&v, 1})); }
  void words(const char *key, const std::string &v) { put(key, json_quoted(v)); }
  template <class E, size_t N>
  void name(const char *key, E v, const char *const (&names)[N]) { put(key, json_quoted(names[static_cast<int>(v)])); }
  void put(const std::string &key, const std::string &value) {
    out += (out.empty() ? "  " : ",\n  ") + json_quoted(key) + ": " + value;
  }
};

// Leaves a setting as it is where the file has none, or none that it could be.
class Reader {
public:
  explicit Reader(const Json &file) : _file(file) {}
  void flag(const char *key, bool &v) { v = _file[key].flag(v); }
  template <class N>
  void number(const char *key, N &v, N least, N most) {
    const Json &j = _file[key];
    if (j.is(Json::Kind::Number)) v = static_cast<N>(std::clamp<double>(j.num(v), least, most));
  }
  void band(const char *key, char &v) {
    const std::string b = _file[key].str();
    if (b.size() == 1 && !channels(b[0]).empty()) v = b[0];
  }
  void words(const char *key, std::string &v) { v = _file[key].str(v); }
  template <class E, size_t N>
  void name(const char *key, E &v, const char *const (&names)[N]) {
    const std::string n = _file[key].str();
    for (size_t i = 0; i < N; i++)
      if (n == names[i]) v = static_cast<E>(i);
  }

private:
  const Json &_file;
};

// The keys that each() has.
class Keys {
public:
  std::vector<std::string> all;
  template <class... Rest>
  void flag(const char *key, Rest &&...) { all.push_back(key); }
  template <class... Rest>
  void number(const char *key, Rest &&...) { all.push_back(key); }
  template <class... Rest>
  void band(const char *key, Rest &&...) { all.push_back(key); }
  template <class... Rest>
  void words(const char *key, Rest &&...) { all.push_back(key); }
  template <class... Rest>
  void name(const char *key, Rest &&...) { all.push_back(key); }
};

using Others = std::vector<std::pair<std::string, std::string>>;  // key, value as it stood

std::string to_text(const Settings &s, const Others &others) {
  Writer w;
  each(s, w);
  for (const auto &[key, value] : others) w.put(key, value);
  return "{\n" + w.out + "\n}\n";
}

Settings read(const Json &file) {
  Settings s;
  if (!file["hold_torn"].flag(true)) s.hold_frames = 0;  // (a switch up to 1.3.1: on was 2 frames)
  Reader r(file);
  each(s, r);
  return s;
}

// ---------------------------------------------------------------------------------------- the file
// `text` as `file`: whenever the power goes, the old one or the new is there and whole.
bool write_whole(const std::string &file, const std::string &text) {
  std::error_code e;
  const std::filesystem::path to = path_of(file);
  if (to.has_parent_path()) std::filesystem::create_directories(to.parent_path(), e);
  WholeFile f(file);
  return f.write(text.data(), text.size()) && f.finish();
}

}  // namespace

std::string to_text(const Settings &s) { return to_text(s, {}); }

Settings settings_from_text(const std::string &text) {
  const auto file = Json::parse(text);
  return file ? read(*file) : Settings{};
}

// ---------------------------------------------------------------------------------------- the store
struct SettingsStore::Impl {
  // A moment after a change: a slider being dragged is some tens of them a second, and is written once or twice.
  static constexpr auto kMoment = std::chrono::milliseconds(500);
  // ... and after a write that failed (a full disk, a virus scanner that has the file open)
  static constexpr auto kAgain = std::chrono::seconds(5);
  static constexpr int kReadMs = 1000;  // how long a file that is there and cannot be opened is tried at the start

  std::string file;
  Others others;            // what the file has that this version does not know: another's, written back as it was
  std::mutex changing;      // one change at a time, from its reading to its end
  std::mutex m;             // what follows
  std::condition_variable wake;
  Settings now;
  uint64_t revision = 0, written = 0;
  bool over = false;
  std::thread writer;

  void load() {
    std::ifstream in(path_of(file), std::ios::binary);
    std::error_code e;
    const auto there = [&] { return std::filesystem::exists(path_of(file), e); };
    for (int tries = kReadMs / 50; !in && tries > 0 && there(); tries--) {  // (another program has it for a moment)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      in.clear();
      in.open(path_of(file), std::ios::binary);
    }
    if (!in && there()) {
      // it has settings in it that the defaults must not take the place of
      KP_LOGW("settings: %s cannot be read: the defaults, and nothing is written this time", file.c_str());
      file.clear();
      return;
    }
    if (!in) return;  // the first start
    const std::string text(std::istreambuf_iterator<char>(in), {});
    in.close();
    std::string why;
    const auto json = Json::parse(text, &why);
    if (!json || !json->is(Json::Kind::Object)) {
      std::error_code e;
      std::filesystem::rename(path_of(file), path_of(file + ".damaged"), e);
      KP_LOGW("settings: the file is damaged (%s): the defaults, and it is kept as %s.damaged%s", why.c_str(),
              file.c_str(), e ? " (that failed)" : "");
      return;
    }
    now = read(*json);
    Keys known;
    each(now, known);
    for (const auto &[key, value] : json->members())
      if (std::find(known.all.begin(), known.all.end(), key) == known.all.end()) others.emplace_back(key, value.text());
  }

  // Writes what there is to write. The lock is let go of meanwhile: nobody waits for the disk.
  bool write(std::unique_lock<std::mutex> &l) {
    const Settings s = now;
    const uint64_t r = revision;
    l.unlock();
    const bool good = write_whole(file, to_text(s, others));
    if (!good) KP_LOGW("settings: %s could not be written", file.c_str());
    l.lock();
    if (good) written = r;
    return good;
  }

  void run() {
    std::unique_lock<std::mutex> l(m);
    for (;;) {
      wake.wait(l, [&] { return over || written != revision; });
      const auto ended = [&] { return over; };
      if (!over) wake.wait_for(l, kMoment, ended);
      const bool good = written == revision || write(l);
      if (over && (written == revision || !good)) return;
      if (!good) wake.wait_for(l, kAgain, ended);
    }
  }
};

SettingsStore::SettingsStore(std::string file) : _i(new Impl) {
  _i->file = std::move(file);
  if (_i->file.empty()) return;
  _i->load();
  if (_i->file.empty()) return;  // (it is there, and cannot be read)
  _i->writer = std::thread([i = _i] { i->run(); });
}

SettingsStore::~SettingsStore() {
  if (_i->writer.joinable()) {
    {
      std::lock_guard<std::mutex> l(_i->m);
      _i->over = true;
    }
    _i->wake.notify_one();
    _i->writer.join();
  }
  delete _i;
}

Settings SettingsStore::get() const {
  std::lock_guard<std::mutex> l(_i->m);
  return _i->now;
}

void SettingsStore::update(const std::function<void(Settings &)> &change) {
  std::lock_guard<std::mutex> one(_i->changing);
  Settings s = get();
  change(s);  // (with nothing locked that get() needs: it may be asked from in there)
  std::lock_guard<std::mutex> l(_i->m);
  if (s == _i->now) return;
  _i->now = s;
  _i->revision++;
  _i->wake.notify_one();
}

uint64_t SettingsStore::revision() const {
  std::lock_guard<std::mutex> l(_i->m);
  return _i->revision;
}

}  // namespace kp::desk
