// What the window goes by (shell/window_rules.h), the OSD font's bitmap (shell/osd_font.h), one app at a time
// (shell/one_app.h), and the engine with the real USB behind it and no such adapter. With no window. The window itself:
// tests/app_window_tests.cpp.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "checks.h"
#include "hdz/osd_draw.h"
#include "log.h"
#include "shell/native_engine.h"
#include "shell/one_app.h"
#include "shell/osd_font.h"
#include "shell/system_ports.h"
#include "shell/window_rules.h"

using namespace kp::desk;

namespace {

// ---- a channel's name, typed ----

// The keys one after another, `apart` seconds between two: the channels they made, and what they left ("R4 R" ...)
std::string typed(const std::string &keys, double apart = 0.2) {
  TypedChannel t;
  std::string out;
  double now = 100;
  for (const char c : keys) {
    now += apart;
    if (t.look(now)) out += "- ";
    std::optional<Channel> ch;
    const bool taken = t.typed(c, now, ch);
    if (ch) out += ch->name() + " ";
    if (!taken) out += std::string("(") + c + ") ";
    CHECK(!ch || taken);
  }
  return out + t.text();
}

void typing() {
  SAME(typed("R4"), "R4 ");
  SAME(typed("r4"), "R4 ");
  SAME(typed("R"), "R");
  SAME(typed("RF4"), "F4 ");      // a second letter: the first was a mistake
  SAME(typed("R94"), "R4 ");      // there is no R9
  SAME(typed("R0"), "R");
  SAME(typed("4"), "(4) ");       // a number alone is nobody's
  SAME(typed("R4F8"), "R4 F8 ");
  SAME(typed("R4", 2.5), "- (4) ");  // too late
  // the shortcuts' letters are no band's, and leave what there is of a name alone
  SAME(typed("M"), "(M) ");
  SAME(typed("I"), "(I) ");
  SAME(typed("RM4"), "(M) R4 ");
  for (const Band &b : kBands) CHECK(b.letter != 'M' && b.letter != 'I');
  for (const HdzBand h : {HdzBand::Raceband, HdzBand::Lowband})
    for (const Channel &c : channels(h)) SAME(typed(c.name()), c.name() + " ");  // HDZero has no letter of its own

  TypedChannel t;
  std::optional<Channel> ch;
  CHECK(!t.give_up());
  CHECK(t.until() > 1e200);
  t.typed('R', 10, ch);
  NEAR(t.until(), 12, 1e-9);
  CHECK(!t.look(11.9));
  SAME(t.text(), "R");
  CHECK(t.look(12));
  CHECK(!t.look(13));
  SAME(t.text(), "");
  t.typed('R', 20, ch);
  CHECK(t.give_up());
  SAME(t.text(), "");
}

void choosing() {
  Settings s;
  choose_typed(s, *channel_named("F8"));
  SAME(s.channel_mhz, 5880);
  SAME(s.band, 'F');
  CHECK(!s.hdzero);
  s.hdzero = true;
  choose_typed(s, *channel_named("R7"));  // HDZero has it
  SAME(s.channel_mhz, 5880);
  CHECK(s.hdzero && s.band == 'R');
  choose_typed(s, *channel_named("L3"));
  CHECK(s.hdzero && s.band == 'L');
  choose_typed(s, *channel_named("B3"));  // it has not: that can only be analog
  CHECK(!s.hdzero && s.band == 'B');
}

void titles() {
  Settings s;
  SAME(window_title(s), "fpvDROID");
  choose_typed(s, *channel_named("R4"));
  SAME(window_title(s), "fpvDROID · R4");
  s.hdzero = true;
  SAME(window_title(s), "fpvDROID · HDZero R4");
  s.hdzero = false, s.channel_mhz = 5895;
  SAME(window_title(s), "fpvDROID · 5895 MHz");
}

// ---- where the window goes ----

void placing() {
  // (31 px: Windows' title bar at 100 %)
  const ScreenArea main{{0, 0, 2560, 1400}, 31}, right{{2560, 200, 1920, 1040}, 31}, above{{0, -1080, 1920, 1080}, 31};
  const auto put = [](Area was, std::vector<ScreenArea> screens) { return window_area(was, screens, 640, 400); };
  const auto stays = [&](Area a, std::vector<ScreenArea> screens) { return put(a, screens) == a; };
  // where it was, on any screen, also in part over an edge
  CHECK(stays({100, 100, 1280, 800}, {main}));
  CHECK(stays({2700, 300, 1280, 800}, {main, right}));
  CHECK(stays({100, -900, 1280, 800}, {main, above}));
  CHECK(stays({-1000, 100, 1280, 800}, {main}));
  CHECK(stays({2000, 1300, 1280, 800}, {main}));
  // the second screen has gone, and the one above: to the middle of the main one, as large as it was
  for (const Area gone : {Area{2700, 300, 1280, 800}, Area{100, -900, 1280, 800}}) {
    const Area a = put(gone, {main});
    SAME(a.w, 1280);
    SAME(a.h, 800);
    CHECK(std::abs(2 * a.x + a.w - 2560) <= 1 && a.y >= 31 && a.y + a.h <= 1400);
  }
  // nothing to take hold of: the title bar over the top, a sliver at the side
  CHECK(!stays({100, 0, 1280, 800}, {main}));
  CHECK(!stays({-1200, 100, 1280, 800}, {main}));
  CHECK(!stays({100, 1430, 1280, 800}, {main}));
  // never anywhere yet
  const Area first = put({-1, -1, 1280, 800}, {main, right});
  CHECK(first.x == 640 && first.y > 31);
  // too large for the screen there is now: all of its title bar is to be seen, and it stays there at the next start
  const Area big = put({-1, -1, 3800, 2000}, {{{0, 0, 1366, 728}, 31}});
  CHECK(big.x == 0 && big.y == 31 && big.w == 1366 && big.h == 697);
  const ScreenArea laptop{{0, 0, 1920, 1008}, 45};  // 1920 x 1080 at 150 %
  const Area at_150 = put({-1, -1, 1920, 1200}, {laptop});
  CHECK(at_150.y >= 45 && at_150.y + at_150.h <= 1008);
  CHECK(stays(at_150, {laptop}));
  // too small for the menu
  const Area small = put({100, 100, 20, 0}, {main});
  CHECK(small.w == 640 && small.h == 400);
  // over two screens: the one that has most of it says how large it can be
  CHECK(stays({2460, 400, 1280, 800}, {main, right}));
  CHECK(stays({1700, 250, 1280, 1300}, {main, right}));
  SAME(put({2000, 250, 1280, 1300}, {main, right}).h, 1009);
  CHECK((put({5, 5, 700, 500}, {}) == Area{5, 5, 700, 500}));  // no screens to be had: as it was
}

// ---- the picture's path ----

void path() {
  using P = Display::Path;
  using W = WindowInfo::Path;
  SettledPath p;
  p.again(0);
  CHECK(p.look(P::Composited, 0.1) == W::Unknown);  // as a window begins
  CHECK(p.look(P::Direct, 1) == W::Unknown);
  CHECK(p.look(P::Direct, 3.9) == W::Unknown);
  CHECK(p.look(P::Direct, 4) == W::Direct);
  CHECK(p.look(P::Composited, 10) == W::Direct);  // something passed over it
  CHECK(p.look(P::Direct, 11) == W::Direct);
  CHECK(p.look(P::Composited, 20) == W::Direct);
  CHECK(p.look(P::Composited, 23) == W::Composited);
  CHECK(p.look(P::Unknown, 30) == W::Composited);  // the display does not know for now: what it was
  CHECK(p.look(P::Unknown, 60) == W::Composited);
  p.again(100);
  CHECK(p.look(P::Composited, 100.1) == W::Unknown);
  CHECK(p.look(P::Composited, 103.2) == W::Composited);
}

// ---- the command line ----

void commands() {
  const auto read = [](std::vector<std::string> a) { return read_command(a); };
  const Command none = read({});
  CHECK(none.wrong.empty() && !none.help && !none.fullscreen && none.channel.empty() && none.shots.empty());
  CHECK(none.width == 0 && none.quit_after == 0);
  const Command c = read({"--fullscreen", "--channel", "r4", "--test-card", "--size", "1280x720", "--quit-after", "2.5",
                          "--shot", "a b.png", "1", "--shot", "c.png", "2"});
  SAME(c.wrong, "");
  CHECK(c.fullscreen && c.test_card && c.channel == "r4" && c.width == 1280 && c.height == 720 && c.quit_after == 2.5);
  CHECK(c.shots.size() == 2 && c.shots[0].file == "a b.png" && c.shots[1].at == 2);
  CHECK(read({"--help"}).help && read({"-h"}).help && read({"--version"}).version);
  CHECK(!none.give_back);
#ifdef _WIN32
  CHECK(read({"--give-back"}).give_back);
#else
  CHECK(!read({"--give-back"}).wrong.empty());  // (Windows' Start menu has an entry for it, no other system does)
#endif
  for (const std::vector<std::string> &a : std::vector<std::vector<std::string>>{
           {"--no-such"}, {"R4"}, {"--channel"}, {"--channel", "Z9"}, {"--size", "1280"}, {"--size", "0x5"},
           {"--size", "1x2x3"}, {"--quit-after", "soon"}, {"--quit-after"}, {"--shot", "a.png"}, {"--quit-after", "-3"}})
    CHECK(!read(a).wrong.empty() || (std::fprintf(stderr, "  %s\n", a[0].c_str()), false));
  CHECK(read({"--channel", "Z9"}).wrong.find("Z9") != std::string::npos);
}

// ---- the bitmap ----

std::vector<uint8_t> bmp(int w, int h, int bits, const std::vector<uint8_t> &lines) {
  std::vector<uint8_t> f(54);
  const auto put = [&](size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) f[at + size_t(i)] = uint8_t(v >> 8 * i);
  };
  f[0] = 'B', f[1] = 'M';
  put(2, uint32_t(54 + lines.size()));
  put(10, 54), put(14, 40), put(18, uint32_t(w)), put(22, uint32_t(h)), put(26, 1u | uint32_t(bits) << 16);
  f.insert(f.end(), lines.begin(), lines.end());
  return f;
}

void bitmaps() {
  // 3 x 2, blue green red, a line filled up to 12 bytes, the lowest line first
  const std::vector<uint8_t> lines{1, 2,  3,  4,  5,  6,  7,  8,  9,  0, 0, 0,  //
                                   10, 20, 30, 40, 50, 60, 70, 80, 90, 0, 0, 0};
  const std::vector<uint32_t> up{0xff1e140a, 0xff3c3228, 0xff5a5046, 0xff030201, 0xff060504, 0xff090807};
  const auto f = bmp(3, 2, 24, lines);
  const auto b = read_bmp(f.data(), f.size());
  CHECK(b && b->width == 3 && b->height == 2);
  if (b) CHECK(b->argb == up);
  const auto down = bmp(3, -2, 24, lines);  // the highest line first
  const auto d = read_bmp(down.data(), down.size());
  CHECK(d && d->height == 2 && d->argb == (std::vector<uint32_t>{up[3], up[4], up[5], up[0], up[1], up[2]}));
  const auto four = bmp(1, 1, 32, {1, 2, 3, 0});  // (the fourth byte means nothing there)
  const auto x = read_bmp(four.data(), four.size());
  CHECK(x && x->argb == std::vector<uint32_t>{0xff030201});
  for (size_t n = 0; n < f.size(); n++) CHECK(!read_bmp(f.data(), n));  // cut short anywhere
  CHECK(!read_bmp(bmp(3, 2, 8, lines).data(), 78));
  CHECK(!read_bmp(bmp(0, 2, 24, lines).data(), 78));
  CHECK(!read_bmp(bmp(1 << 30, 1 << 30, 24, lines).data(), 78));

  // the font itself: 16 characters across of 24 x 36, 512 of them, on a ground of 0x7f7f7f
  const auto font = read_bmp(kOsdFont, kOsdFontBytes);
  CHECK(font && font->width == 384 && font->height == 1152);
  if (!font) return;
  SAME(font->argb[0], 0xff7f7f7fu);
  size_t ground = 0;
  for (const uint32_t p : font->argb) ground += p == 0xff7f7f7fu;
  CHECK(ground > font->argb.size() / 2 && ground < font->argb.size());
  kp::OsdPainter painter;
  CHECK(painter.set_font(font->argb.data(), font->width, font->height));
}

// ---- one at a time ----

// (a second start is another thread here: Windows' mutex is the thread's that has it)
void one_at_a_time() {
  const std::string name = "fpvdroid_window_test";
  auto one = std::make_unique<OneApp>(name);
  CHECK(one->first());
  CHECK(!one->asked_to_show());
  std::thread([&] { CHECK(!OneApp(name, false).first()); }).join();
  CHECK(!one->asked_to_show());  // (that one only wanted to know)
  std::thread([&] { CHECK(!OneApp(name).first()); }).join();
  CHECK(one->asked_to_show());
  CHECK(!one->asked_to_show());
  CHECK(OneApp(name + "_2").first());

  // while the first is closing, the next one waits for it, and is the first then
  one->going();
  std::atomic<bool> gone{false}, early{false}, first{false};
  std::thread next([&] {
    const OneApp n(name);
    early = !gone, first = n.first();
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  gone = true;
  one.reset();
  next.join();
  CHECK(first && !early);
}

// ---- the engine with the real USB behind it ----

struct NoClips final : Recorder {
  ClipEncoder encoder() override { return {}; }
  std::string start(const ClipSpec &, std::function<void(bool, std::string)>) override { return ""; }
  void stop() override {}
  bool stopping() override { return false; }
  bool making() override { return false; }
  void keep(const kp::Frame &, kp::PictureBuffer &) override {}
  void feed_ends() override {}
};

// (at a place on the bus where no adapter is, so that one that is plugged in is left alone)
void no_adapter() {
  Screen screen([](const NativeWindow &, int, int, bool, std::string &) { return nullptr; });
  NoClips clips;
  NativeEngine engine(screen, clips);
  const Adapter nowhere{.bus = 253, .port = "9.9.9", .vid = 0x0bda, .pid = 0xb812, .speed = 3};
  SAME(engine.open(nowhere), "adapter not found");
  CHECK(engine.usb3_switch(nowhere).starts_with("failed"));
  CHECK(!engine.superspeed());
  engine.watch(5769e6, true, false);
  engine.close();
}

void ports() {
  for (const SystemPorts &s : {system_ports(), simulated_ports()}) {
    CHECK(s.now_ms && s.list_adapters && s.set_up_adapter && s.give_adapter_back && s.set_up_there && s.keep_screen_on);
    CHECK(s.videos_folder && s.downloads_folder && s.log_file && s.system_line && s.free_bytes);
    CHECK(s.open_folder && s.open_url && s.https_get);
    const int64_t t = s.now_ms();
    CHECK(t > 0 && s.now_ms() >= t);
  }
  const auto one = simulated_ports().list_adapters();
  CHECK(one.size() == 1 && one[0].access == Adapter::Access::Ok && one[0].speed >= 4);
}

}  // namespace

int main() {
  kp::set_log_sink([](kp::LogLevel, const char *) {});
  typing();
  choosing();
  titles();
  placing();
  path();
  commands();
  bitmaps();
  one_at_a_time();
  no_adapter();
  ports();
  return done("window_tests");
}
