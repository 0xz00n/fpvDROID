// The settings (app/settings.h): their file there and back, what a file with nonsense in it gives, the store that
// writes it; and against the Android app's Settings.kt, whose keys, defaults and ranges are the desktop's: a setting
// that is new there fails here until the desktop has it too, or it stands in the list below of what it leaves out.
#include "app/settings.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <thread>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "app/json.h"
#include "app/state.h"
#include "checks.h"

using namespace kp::desk;
namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
void write_file(const fs::path &p, const std::string &s) { std::ofstream(p, std::ios::binary) << s; }

// One of every setting, none at its default.
Settings all_changed() {
  Settings s;
  s.channel_mhz = 5769;
  s.band = 'F';
  s.hdzero = true;
  s.auto_record = true;
  s.dvr_osd = false;
  s.dvr_bitrate_bps = 7250000;
  s.dvr_quality = DvrQuality::Low;
  s.dvr_keep_gb = 5;
  s.dvr_folder = "D:\\Vidéos \"FPV\"\\クリップ";
  s.dvr_keep_folder = "D:/clips";
  s.wide = s.hdz_wide = true;
  s.fit = 2;
  s.scale = 0.85f;
  s.info_detail = InfoDetail::Minimal;
  s.comb = s.smooth_lines = s.auto_levels = s.noise_filter = s.weak_signal = false;
  s.hold_frames = 1;
  s.vsync = true;
  s.osd = s.hdz_hide = false;
  s.sample_rate = RateChoice::R20;
  s.diversity = DiversityChoice::Best;
  s.offset_tune = s.blind_spot_repair = false;
  s.gain_auto = false;
  s.gain_db = 12.5f;
  s.adapter = "2:1.4";
  s.spectrum_system = ChannelSystem::Hdzero;
  s.dji_model = 2;
  s.update_skipped = "1.3.0";
  s.menu_open = false;
  s.menu_width = 512.25f;
  s.window_x = -1920;
  s.window_y = 0;
  s.window_w = 1600;
  s.window_h = 900;
  s.maximized = s.fullscreen = true;
  s.tab = 4;
  return s;
}

void the_file_and_back() {
  CHECK(settings_from_text(to_text(Settings{})) == Settings{});
  const Settings s = all_changed();
  CHECK(settings_from_text(to_text(s)) == s);
  // all_changed has every one of them, or a setting could be missing from the file unseen
  const auto was = Json::parse(to_text(Settings{})), now = Json::parse(to_text(s));
  CHECK(was && now);
  for (const auto &[key, value] : was->members())
    if ((*now)[key].text() == value.text())
      std::fprintf(stderr, "all_changed() leaves %s as it is\n", key.c_str()), g_failed++;
  SAME(Settings{}.aspect(), 4.f / 3);
  SAME(s.aspect(), 16.f / 9);
}

void nonsense_gives_the_default_or_the_nearest() {
  for (const char *broken : {"", "x", "[]", "7", "{\"scale\": 1", "{\"scale\": 1} {"})
    CHECK(settings_from_text(broken) == Settings{});
  const Settings s =
      settings_from_text(R"({"scale": 9, "gain_db": -3, "fit": 7, "tab": 60, "menu_width": 1, "dji_model": 3,
    "band": "Q", "channel_mhz": "5769", "vsync": 1, "comb": false, "luma_comb": null, "sample_rate": "R80",
    "diversity_mode": 2, "window_w": -5, "dvr_keep_gb": 1e300, "dvr_bitrate_bps": nan, "info_detail": "MINIMAL"})");
  Settings want;
  want.scale = Settings::kScaleMax;
  want.gain_db = 0;
  want.fit = 2;
  want.tab = kTabs - 1;
  want.menu_width = Settings::kMenuMin;
  want.dji_model = 2;
  want.window_w = 1;
  want.dvr_keep_gb = 10000;
  want.info_detail = InfoDetail::Minimal;
  SAME(to_text(s), to_text(want));
}

// Hide static rows was a switch, "hold_torn", up to 1.3.1: on was two frames. What has been chosen since goes before it.
void a_saved_hold_switch_becomes_two_frames_or_off() {
  SAME(settings_from_text("{}").hold_frames, 2);
  SAME(settings_from_text(R"({"hold_torn": true})").hold_frames, 2);
  SAME(settings_from_text(R"({"hold_torn": false})").hold_frames, 0);
  SAME(settings_from_text(R"({"hold_torn": false, "hold_frames": 1})").hold_frames, 1);
  SAME(settings_from_text(R"({"hold_frames": 9})").hold_frames, 2);
}

// ---- the store ----
struct Folder {
  fs::path path;
  Folder() {
    path = fs::temp_directory_path() / fs::path(u8"fpvdroid é settings");
    fs::remove_all(path);
  }
  ~Folder() {
    std::error_code e;
    fs::remove_all(path, e);
  }
  std::string file() const {
    const auto u = (path / "a" / "settings.json").u8string();
    return {u.begin(), u.end()};
  }
};

bool soon(const std::function<bool()> &so) {
  for (int i = 0; i < 1000; i++) {
    if (so()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

void a_store_keeps_them() {
  Folder folder;
  const fs::path file = folder.path / "a" / "settings.json";
  {
    const auto began = std::chrono::steady_clock::now();
    SettingsStore store(folder.file());  // (neither the file nor its folder is there yet)
    CHECK(store.get() == Settings{});
    SAME(store.revision(), uint64_t{0});
    store.update([](Settings &) {});
    SAME(store.revision(), uint64_t{0});  // nothing changed
    store.update([&](Settings &s) {
      s.tab = 3;
      CHECK(store.get().tab == 0);  // may be asked from in there
    });
    SAME(store.revision(), uint64_t{1});
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    // a moment after, not at once: a slider being dragged is not written at each step
    const bool written = fs::exists(file);
    if (std::chrono::steady_clock::now() - began < std::chrono::milliseconds(450)) CHECK(!written);
    CHECK(soon([&] { return settings_from_text(read_file(file)).tab == 3; }));
    store.update([](Settings &s) { s = all_changed(); });
  }  // what is still to be written is written here
  CHECK(settings_from_text(read_file(file)) == all_changed());
  CHECK(!fs::exists(folder.path / "a" / "settings.json.part"));
  {
    SettingsStore store(folder.file());
    CHECK(store.get() == all_changed());
  }
  {
    SettingsStore nowhere("");
    nowhere.update([](Settings &s) { s.tab = 2; });
    SAME(nowhere.get().tab, 2);
  }
}

// Another version's settings, which this one does not know, are still there after it has written the file.
void keys_it_does_not_know_are_left_alone() {
  Folder folder;
  fs::create_directories(folder.path / "a");
  const fs::path file = folder.path / "a" / "settings.json";
  write_file(file, R"({"goggles_3d": {"on": [1, 2.50, "x\"y"]}, "tab": 1})");
  { SettingsStore(folder.file()).update([](Settings &s) { s.tab = 2; }); }
  const auto j = Json::parse(read_file(file));
  CHECK(j.has_value());
  if (!j) return;
  SAME((*j)["goggles_3d"].text(), R"({"on": [1, 2.50, "x\"y"]})");
  SAME((*j)["tab"].whole(), 2);
}

void a_damaged_file_is_kept_aside() {
  Folder folder;
  fs::create_directories(folder.path / "a");
  const fs::path file = folder.path / "a" / "settings.json", aside = folder.path / "a" / "settings.json.damaged";
  for (const std::string &damaged : {std::string("{\"tab\": 3, \"sca"), std::string(), std::string(4096, '\0')}) {
    write_file(file, damaged);
    {
      SettingsStore store(folder.file());
      CHECK(store.get() == Settings{});
      store.update([](Settings &s) { s.tab = 5; });
    }
    CHECK(read_file(aside) == damaged);
    SAME(settings_from_text(read_file(file)).tab, 5);
  }
}

// The file, so that no other program can open it, until this goes.
struct Kept {
  explicit Kept(const fs::path &file) : _file(file) {
#ifdef _WIN32
    ok = _wsopen_s(&_fd, file.c_str(), _O_RDONLY, _SH_DENYRW, 0) == 0;
#else
    ok = chmod(file.c_str(), 0) == 0 && geteuid() != 0;  // (root reads it all the same)
#endif
  }
  ~Kept() {
#ifdef _WIN32
    if (ok) _close(_fd);
#else
    chmod(_file.c_str(), 0644);
#endif
  }
  bool ok = false;

private:
  fs::path _file;
#ifdef _WIN32
  int _fd = -1;
#endif
};

void a_file_that_cannot_be_opened_at_the_start_is_waited_for_and_never_replaced() {
  Folder folder;
  fs::create_directories(folder.path / "a");
  const fs::path file = folder.path / "a" / "settings.json";
  write_file(file, to_text(all_changed()));
  {  // another program has it for a moment: it is read all the same
    auto kept = std::make_unique<Kept>(file);
    if (!kept->ok) return;
    std::thread lets_go([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      kept.reset();
    });
    SettingsStore store(folder.file());
    lets_go.join();
    CHECK(store.get() == all_changed());
  }
  {  // ... and for long: the defaults, and what the file has stays in it
    const Kept kept(file);
    const auto began = std::chrono::steady_clock::now();
    SettingsStore store(folder.file());
    CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(3));
    CHECK(store.get() == Settings{});
    store.update([](Settings &s) { s.tab = 2; });
    SAME(store.get().tab, 2);
  }
  CHECK(settings_from_text(read_file(file)) == all_changed());
  CHECK(!fs::exists(folder.path / "a" / "settings.json.damaged"));
  SettingsStore store(folder.file());
  CHECK(store.get() == all_changed());
}

void threads_change_them_at_once() {
  Folder folder;
  {
    SettingsStore store(folder.file());
    std::atomic<bool> over{false};
    std::thread reader([&] {
      while (!over) {
        const Settings s = store.get();
        if (s.window_w - 1280 != s.window_h - 800) g_failed++;  // never half of a change
      }
    });
    std::vector<std::thread> all;
    for (int t = 0; t < 4; t++)
      all.emplace_back([&] {
        for (int i = 0; i < 2000; i++) store.update([](Settings &s) { s.window_w++, s.window_h++; });
      });
    for (auto &t : all) t.join();
    over = true;
    reader.join();
    SAME(store.get().window_w, 1280 + 8000);
    SAME(store.revision(), uint64_t{8000});
  }
  SAME(settings_from_text(read_file(folder.path / "a" / "settings.json")).window_h, 800 + 8000);
}

// ---- against Settings.kt ----
const char *kKotlin = "../android/app/src/main/java/com/fpvdroid/app/";

// `var name by pref("key", default)`: the key and the default's words, their space folded.
std::map<std::string, std::string> kotlin_prefs(const std::string &s) {
  std::map<std::string, std::string> all;
  const std::string by = " by pref(\"";
  for (size_t at = s.find(by); at != std::string::npos; at = s.find(by, at)) {
    at += by.size();
    const size_t end = s.find('"', at);
    const std::string key = s.substr(at, end - at);
    std::string value;
    int depth = 1;
    for (at = s.find(',', end) + 1; at < s.size(); at++) {
      if (s[at] == '(') depth++;
      if (s[at] == ')' && --depth == 0) break;
      const bool space = s[at] == ' ' || s[at] == '\n' || s[at] == '\r';
      if (!space) value += s[at];
      else if (!value.empty() && value.back() != ' ') value += ' ';
    }
    all[key] = value;
  }
  return all;
}

// The words of `const val NAME = ...` in s.
std::string kotlin_const(const std::string &s, const std::string &name) {
  const std::string is = "val " + name + " = ";
  const size_t at = s.find(is);
  if (at == std::string::npos) return "(no " + name + ")";
  std::string v = s.substr(at + is.size(), s.find_first_of("\r\n/", at) - at - is.size());
  std::erase_if(v, [](char c) { return c == ' ' || c == '_' || c == 'f'; });
  return v;
}

void the_keys_and_defaults_are_the_android_apps() {
  const std::string kt = read_file(std::string(kKotlin) + "Settings.kt"),
                    dvr = read_file(std::string(kKotlin) + "DvrFormat.kt");
  const auto prefs = kotlin_prefs(kt);
  CHECK(prefs.size() > 30);
  // What the desktop leaves out: it has no microphone in its clips, no goggles, no button for an IQ capture over the
  // picture, leaves the monitor's brightness alone, and its refresh rate to the system.
  const std::set<std::string> left_out = {"dvr_mic",        "goggles",      "goggles_scale",
                                          "eye_spacing",    "eye_offset_x", "eye_offset_y",
                                          "brightness_set", "brightness",   "max_screen_hz",
                                          "capture_button"};
  // What it has besides.
  const std::set<std::string> own = {"dvr_folder", "dvr_keep_folder", "adapter",   "menu_open",  "menu_width", "window_x",
                                     "window_y",   "window_w",        "window_h",  "maximized",  "fullscreen", "tab"};
  // Defaults that are worked out there: what for (from settings of older versions), and what they come to in a new
  // install.
  const std::map<std::string, std::pair<std::string, std::string>> worked_out = {
      {"sample_rate", {"if (prefs.getBoolean(\"rate40\", true)) SampleRate.AUTO else SampleRate.R20", "\"AUTO\""}},
      {"diversity_mode",
       {"if (prefs.getString(\"diversity_mode\", null) == \"OFF\" || !prefs.getBoolean(\"diversity\", true)) "
        "Diversity.BEST "
        "else Diversity.COMBINE",
        "\"COMBINE\""}},
      {"hold_frames", {"if (prefs.getBoolean(\"hold_torn\", true)) 2 else 0", "2"}},
      {"update_skipped", {"0", "\"\""}},  // a versionCode there, the version itself here
  };
  const auto desktop = Json::parse(to_text(Settings{}));
  CHECK(desktop.has_value());
  if (!desktop) return;
  for (const auto &[key, words] : prefs) {
    if (left_out.count(key)) {
      CHECK(!desktop->has(key));
      continue;
    }
    g_checks++;
    if (!desktop->has(key)) {
      std::fprintf(
          stderr,
          "Settings.kt has \"%s\" (%s): the desktop has it neither in app/settings.cpp nor in this test's left_out\n",
          key.c_str(), words.c_str());
      g_failed++;
      continue;
    }
    std::string want = words;
    if (const auto w = worked_out.find(key); w != worked_out.end()) {
      SAME(words, w->second.first);
      want = w->second.second;
    } else if (words[0] == '\'') {
      want = "\"" + words.substr(1, 1) + "\"";
    } else if (words == "DEFAULT_DVR_BITRATE") {
      want = kotlin_const(dvr, words);
    } else if (const size_t dot = words.find('.'); dot != std::string::npos && !(words[0] >= '0' && words[0] <= '9')) {
      want = "\"" + words.substr(dot + 1) + "\"";  // DvrQuality.BALANCED
    } else if (words[0] >= 'A' && words[0] <= 'Z') {
      want = kotlin_const(kt, words);
    } else if (words.back() == 'f') {
      want = words.substr(0, words.size() - 1);
    }
    const Json &have = (*desktop)[key];
    const auto number = Json::parse(want);
    const bool good = have.is(Json::Kind::Number) && number ? have.num() == number->num(-1) : have.text() == want;
    if (!good) SAME(key + " " + have.text(), key + " " + want);
  }
  for (const auto &[key, value] : desktop->members()) {
    g_checks++;
    if (prefs.count(key) || own.count(key)) continue;
    std::fprintf(stderr, "the desktop's \"%s\" is neither in Settings.kt nor in this test's own\n", key.c_str());
    g_failed++;
  }
  for (const std::string &key : left_out) CHECK(prefs.count(key));  // (no longer left out of anything)
  SAME(kotlin_const(kt, "SCALE_MIN"), "0.2");
  SAME(kotlin_const(kt, "SCALE_MAX"), "1.5");
  SAME(kotlin_const(kt, "GAIN_MAX"), "45");
  CHECK(Settings::kScaleMin == 0.2f && Settings::kScaleMax == 1.5f && Settings::kGainMax == 45);

  // the names of the choices kept by name
  const auto kept_as = [](const std::function<void(Settings &)> &change, const char *key) {
    Settings s;
    change(s);
    return (*Json::parse(to_text(s)))[key].str();
  };
  std::vector<std::string> names;
  for (const auto r : {RateChoice::Auto, RateChoice::R40, RateChoice::R20})
    names.push_back(kept_as([r](Settings &s) { s.sample_rate = r; }, "sample_rate"));
  for (const auto d : {DiversityChoice::Best, DiversityChoice::Combine})
    names.push_back(kept_as([d](Settings &s) { s.diversity = d; }, "diversity_mode"));
  for (const auto d : {InfoDetail::None, InfoDetail::Minimal, InfoDetail::Full})
    names.push_back(kept_as([d](Settings &s) { s.info_detail = d; }, "info_detail"));
  const std::string plans = read_file(std::string(kKotlin) + "Plans.kt");
  for (const auto c : {ChannelSystem::Analog, ChannelSystem::Dji, ChannelSystem::Hdzero})
    names.push_back(kept_as([c](Settings &s) { s.spectrum_system = c; }, "spectrum_marks"));
  for (const auto q : {DvrQuality::Low, DvrQuality::Balanced, DvrQuality::Best, DvrQuality::Custom})
    names.push_back(kept_as([q](Settings &s) { s.dvr_quality = q; }, "dvr_quality"));
  for (const std::string &n : names)
    if ((kt + plans + dvr).find(n + "(") == std::string::npos) SAME(n, "a name of the Android app's");
}
}  // namespace

int main() {
  the_file_and_back();
  nonsense_gives_the_default_or_the_nearest();
  a_saved_hold_switch_becomes_two_frames_or_off();
  a_store_keeps_them();
  keys_it_does_not_know_are_left_alone();
  a_damaged_file_is_kept_aside();
  a_file_that_cannot_be_opened_at_the_start_is_waited_for_and_never_replaced();
  threads_change_them_at_once();
  the_keys_and_defaults_are_the_android_apps();
  return done("settings_tests");
}
