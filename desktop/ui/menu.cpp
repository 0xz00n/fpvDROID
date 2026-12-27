// fpvDROID desktop: the menu docked beside the picture: the status along its top, with the buttons for full screen and for
// hiding it; under it the rail of tabs, and beside that the chosen tab's page, with a card over it where something has to
// be done (the adapter's set-up) or under it where something could be (a newer release). Whatever the status says and
// whichever card is there, the tabs stay where they are. The Android app's MenuView.kt, StatusLine.kt and UpdatePopup.kt.
// The pages are page_*.cpp; what lies over the picture is overlay.cpp's.
#include "menu.h"

#include <algorithm>
#include <cmath>

#include "app/versions.h"
#include "core.h"
#include "dialogs.h"
#include "pages.h"

namespace kp::desk {

using namespace ui;
using namespace pages;

namespace {
constexpr float kLeastPicture = 320;  // dp: with less left beside it, the menu covers the window
constexpr float kMargin = 8, kRail = 84, kHeadSide = 18;
constexpr float kLeastPage = 80;     // dp: a tiling window manager may give the window less, and nothing is laid out in that
constexpr Colour kBehind = skin::rgba(11, 12, 15);  // the menu's own ground, behind its cards

// How wide the menu is in a window `width` px wide (0: it is away), and whether it covers all of it.
struct Shape {
  float width = 0;
  bool covers = false;
  float most_dp = Settings::kMenuMax;  // the widest it can be made there
};
Shape shape_of(const Settings &s, int width, float scale) {
  Shape m;
  if (!s.menu_open) return m;
  const float room = std::floor(static_cast<float>(width) / scale - kLeastPicture);
  if (room < Settings::kMenuMin) return {static_cast<float>(width), true, Settings::kMenuMax};
  m.most_dp = std::min(room, Settings::kMenuMax);
  m.width = std::round(std::clamp(s.menu_width, Settings::kMenuMin, m.most_dp) * scale);
  return m;
}
}  // namespace

struct Menu::Impl {
  Menu *menu;
  SettingsStore &store;
  Actions &on;

  ChannelPage channel;
  SpectrumPage spectrum;
  ViewPage view;
  PicturePage picture;
  SignalPage signal;
  DvrPage dvr;
  Overlay overlay;

  bool built = false;              // a frame has been: there is a UiHost to ask for another
  bool was_open = false;
  bool full = false;               // the window was in full screen in the last frame
  std::optional<Tab> shown;        // the page the app was last told of being on screen (none: the menu is away)
  uint64_t notices_seen = 0;
  std::string update_closed;       // the release whose card was closed, or answered
  std::string update_shown;        // ... whose card is there, and since when
  double update_since = 0;

  Impl(Menu *m, SettingsStore &s, Actions &a) : menu(m), store(s), on(a) {}

  void again() const {
    if (built) wake(0);
  }
  void full_screen(bool to) const {
    if (menu->on_fullscreen) menu->on_fullscreen(to);
  }
  // Tells the app which page is on screen now, if that is another: the Spectrum and the DVR tab want something for it.
  void tell_shown() {
    const Settings s = store.get();
    const std::optional<Tab> now =
        s.menu_open ? std::optional(static_cast<Tab>(std::clamp(s.tab, 0, kTabs - 1))) : std::nullopt;
    if (now == shown) return;
    const std::optional<Tab> was = shown;
    shown = now;
    if (was == Tab::Signal) {
      AppState none;
      WindowInfo window;
      Context c{none, window, store, on, s};
      signal.leave(c);
    }
    if (was == Tab::Spectrum) on.spectrum_shown(false);  // (a sweep under way ends with it)
    if (now == Tab::Spectrum) on.spectrum_shown(true);
    if (now == Tab::Dvr) on.count_clips();
  }

  float head(Context &c, const Status &status, const Box &at);
  float setup_card(Context &c, const Box &at);
  float update_card(Context &c, const Box &at);
  void body(Context &c, const Box &at);
};

// ------------------------------------------------------------------------------------------------ the status, at the top
// The dot and the headline, the two buttons; under them the detail and what can be done about it. The app's name where
// there is nothing to say. How high it is: always the same, with room for two lines of the detail, as the status changes by
// itself and the tabs under it must not move from under the pointer.
float Menu::Impl::head(Context &c, const Status &status, const Box &at) {
  const float side = dp(kHeadSide), b = dp(32);
  const Box line{at.x + side, at.y + dp(10), at.w - 2 * side, dp(24)};
  const Box hide{at.right() - dp(12) - b, line.cy() - b / 2, b, b}, full_at{hide.x - dp(2) - b, hide.y, b, b};
  if (icon_button("full screen", full_at, c.window.fullscreen ? Icon::Window : Icon::FullScreen))
    full_screen(!c.window.fullscreen);
  tooltip(c.window.fullscreen
              ? hint(Txt::full_screen_leave, kFullScreenKeys)
              : hint(Txt::full_screen, kFullScreenKeys) + "\n" + tr(Txt::full_screen_detail));
  if (icon_button("hide menu", hide, Icon::Left)) menu->show_menu(false);
  tooltip(hint(Txt::menu_hide, Txt::shortcut_menu_keys));

  const auto app_name = [](const Box &in) { spaced(in, tr(Txt::app_name), {11, true}, skin::kText3, 0.32f); };
  const Box words = line.upto(at.right() - side - full_at.x + dp(8));
  if (status.headline.empty()) {
    app_name(words);
  } else {
    dot(words.x + dp(4), words.cy(), 8, tone_colour(status.tone));
    const Box headline = words.from(dp(17));
    if (!text(headline, status.headline, kTitle, skin::kText)) {
      touch("headline", headline, true, false);
      tooltip(status.headline);
    }
  }
  const float y = line.bottom() + dp(7), room_h = 2 * line_height(kDetail) + dp(2), high = y + room_h + dp(8) - at.y;
  // (what an adapter's set-up is about its card says)
  if (status.quiet() || (c.state.setup != SetupNeeded::None && c.window.trouble.empty())) {
    if (!status.headline.empty()) app_name({line.x, y, line.w, room_h});
    return high;
  }
  const float act_w = status.action.empty() ? 0 : std::ceil(text_width(status.action, kPicker)) + 2 * dp(8);
  const float room = line.w - (act_w > 0 ? act_w + dp(6) : 0);
  bool cut = false;
  const std::string detail = in_lines(status.detail, kDetail, room, 2, &cut);  // (the Signal tab has it whole)
  wrapped(line.x, y + (room_h - wrapped_height(detail, kDetail, room)) / 2, room, detail, kDetail, skin::kText2);
  if (cut) {
    touch("detail", {line.x, y, room, room_h}, true, false);
    tooltip(status.detail);
  }
  if (act_w > 0 && text_button("status action",
                               {line.right() - act_w + dp(8), y + (room_h - dp(24)) / 2, act_w, dp(24)}, status.action))
    c.on.status_action();
  return high;
}

// ------------------------------------------------------------------------------------------------ the cards
// What is missing before the adapter can be used, what will happen, and one button, along the top of `at`. (The headline
// names it.) How high it is.
float Menu::Impl::setup_card(Context &c, const Box &at) {
  const AppState &st = c.state;
  const bool driver = st.setup == SetupNeeded::Driver;
  std::vector<std::pair<std::string, Colour>> says;
  if (st.setting_up) {
    says.push_back({tr(Txt::status_setting_up_detail), skin::kText2});
  } else {
    // the status's detail is what is missing, or, after a try that came to nothing, why
    const bool usual = st.detail.empty() || st.detail == raw(Txt::status_driver_detail) ||
                       st.detail == raw(Txt::status_access_detail) || st.detail == raw(Txt::status_held_detail);
    if (!usual) says.push_back({st.detail, skin::kError});
    says.push_back({usual && !st.detail.empty() ? st.detail
                                                : tr(driver ? Txt::status_driver_detail : Txt::status_access_detail),
                    skin::kText2});
    says.push_back({tr(driver ? Txt::setup_driver_what : Txt::setup_access_what), skin::kText2});
  }
  const float pad = dp(page_pad(at)), w = at.w - 2 * pad;
  constexpr float kApart = 7;
  float h = pad - dp(kApart);
  for (const auto &[words, colour] : says) h += dp(kApart) + wrapped_height(words, kDetail, w);
  const float button_h = dp(38);
  h = std::round(h + dp(14) + button_h + pad);
  const Box all{at.x, at.y, at.w, h};
  fill(all, skin::kPanelRadius, skin::kPanel);
  outline(all, skin::kPanelRadius, skin::alpha(st.setting_up ? skin::kText : skin::kWarn, 90));
  float y = all.y + pad - dp(kApart);
  for (const auto &[words, colour] : says)
    y += dp(kApart) + wrapped(all.x + pad, y + dp(kApart), w, words, kDetail, colour);
  const std::string words = tr(st.setting_up ? Txt::setup_busy
                               : driver      ? Txt::status_driver_action
                                             : Txt::status_access_action);
  if (pill("set up", {all.x + pad, y + dp(14), pill_width(words), button_h}, words, !st.setting_up, Look::Strong))
    c.on.set_up_adapter();
  return h;
}

// A newer release, along the foot of `at`: Update opens its page, Skip says no more of it, and the cross puts it off until
// the next start. It comes by itself, some seconds after the start: a press meant for what was in its place is no answer.
// How high it is.
float Menu::Impl::update_card(Context &c, const Box &at) {
  const std::string &version = c.state.update;
  if (update_shown != version) update_shown = version, update_since = now();
  const bool settled = now() >= update_since + kNewS;
  if (!settled) wake(update_since + kNewS);
  const std::string title = tr(Txt::update_title, {version}), detail = tr(Txt::update_detail, {app_version()});
  const std::string update = tr(Txt::update), skip = tr(Txt::update_skip);
  const float pad = dp(page_pad(at)), w = at.w - 2 * pad, button_h = dp(38), cross = dp(32);
  const float title_w = w - cross, title_h = wrapped_height(title, kTitle, title_w, 1);
  const float h = std::round(pad + title_h + dp(6) + wrapped_height(detail, kDetail, w) + dp(14) + button_h + pad);
  const Box all{at.x, at.bottom() - h, at.w, h};
  fill(all, skin::kPanelRadius, skin::kPanel);
  outline(all, skin::kPanelRadius, skin::alpha(skin::kAccent, 90));
  float y = all.y + pad;
  y += wrapped(all.x + pad, y, title_w, title, kTitle, skin::kText, 1) + dp(6);
  y += wrapped(all.x + pad, y, w, detail, kDetail, skin::kText2) + dp(14);
  const Box first{all.x + pad, y, pill_width(update), button_h};
  if (pill("update", first, update, settled, Look::Strong)) {
    update_closed = version;
    c.on.open_update();
  }
  if (pill("skip update", {first.right() + dp(8), y, pill_width(skip), button_h}, skip, settled)) {
    update_closed = version;
    c.set([&](Settings &s) { s.update_skipped = version; });
    c.on.skip_update();
  }
  if (icon_button("close update", {all.right() - dp(12) - cross, all.y + dp(11), cross, cross}, Icon::Close))
    update_closed = version;
  tooltip(tr(Txt::close));
  return h;
}

// ------------------------------------------------------------------------------------------------ the rail and the page
void Menu::Impl::body(Context &c, const Box &at) {
  const Tab tab = static_cast<Tab>(std::clamp(c.s.tab, 0, kTabs - 1));
  const float gap = dp(3), high = std::clamp(std::floor((at.h - gap * (kTabs - 1)) / kTabs), dp(26), dp(58));
  for (int i = 0; i < kTabs; i++) {
    const Box b{at.x + dp(kMargin), at.y + static_cast<float>(i) * (high + gap), dp(kRail) - 2 * dp(kMargin), high};
    if (tab_button(static_cast<Tab>(i), b, i == static_cast<int>(tab)) && i != static_cast<int>(tab)) {
      c.set([&](Settings &s) { s.tab = i; });
      wake(now());  // its page comes with the next frame
    }
    tooltip(hint(Txt::shortcut_tabs, Txt::shortcut_tabs_keys));
  }
  // the page, and the card that is there: the page gives way to it. The rail does not, and for the one that comes by itself
  // nor does the page's top
  Box all = at.from(dp(kRail)).upto(dp(kMargin));
  if (all.w < dp(kLeastPage)) return;
  if (c.state.setup != SetupNeeded::None) {
    const float taken = setup_card(c, all) + dp(kMargin);
    all.y += taken, all.h -= taken;
  }
  const float whole = all.h - 2 * dp(1);  // what is laid out by the page's height goes by this
  if (c.state.setup == SetupNeeded::None && !c.state.update.empty() && c.state.update != update_closed &&
      c.state.update != c.s.update_skipped) {
    all.h -= update_card(c, all) + dp(kMargin);
    keep_notices_over(all.bottom());
  }
  if (all.h < dp(24)) return;
  card(all);
  const Box page = all.in(dp(1));
  switch (tab) {
    case Tab::Channel: return channel.draw(c, page, whole);
    case Tab::Spectrum: return spectrum.draw(c, page, whole);
    case Tab::View: return view.draw(c, page);
    case Tab::Picture: return picture.draw(c, page);
    case Tab::Signal: return signal.draw(c, page);
    case Tab::Dvr: return dvr.draw(c, page, menu->on_pick_clips_folder);
  }
}

// ------------------------------------------------------------------------------------------------ the menu
Menu::Menu(SettingsStore &settings, Actions &actions) : _i(std::make_unique<Impl>(this, settings, actions)) {
  _i->overlay.on_menu = [this] { show_menu(true); };
  _i->overlay.on_full_screen = [this] { _i->full_screen(!_i->full); };
}
Menu::~Menu() = default;

Rect Menu::stage(int width, int height, float scale) const {
  const Shape m = shape_of(_i->store.get(), width, scale);
  const float left = m.covers ? 0 : m.width;  // (covered, the picture goes on under the menu)
  return {left, 0, static_cast<float>(width) - left, static_cast<float>(height)};
}

void Menu::build(const AppState &state, const WindowInfo &window, int width, int height) {
  Impl &i = *_i;
  i.tell_shown();
  Context c{state, window, i.store, i.on, i.store.get()};
  i.channel.hear(state);
  const Status status = status_of(state, window);
  const float scale = core().scale, w = static_cast<float>(width), h = static_cast<float>(height);
  set_dialog_words(tr(Txt::cancel), tr(Txt::save));

  // what is to be said in passing, each once, and for as long as it takes to read
  const uint64_t first = state.notice_seq - std::min<uint64_t>(state.notice_seq, state.notices.size());
  for (size_t n = 0; n < state.notices.size(); n++)
    if (first + n + 1 > i.notices_seen) notice(state.notices[n], std::max(5., state.notices[n].size() / 15.));
  i.notices_seen = std::max(i.notices_seen, state.notice_seq);
  if (window.fullscreen && !i.full) notice(tr(Txt::full_screen_hint), 3);
  i.full = window.fullscreen;

  const Shape m = shape_of(c.s, width, scale);
  if (!c.s.menu_open && i.was_open) {  // it has just been closed: with what it asked, and the keyboard's place in it
    if (dialog_open(core())) close_dialog(core());
    ImGui::SetNavCursorVisible(false);
  }
  i.was_open = c.s.menu_open;
  i.built = true;

  if (m.width > 0) {
    const Box all{0, 0, m.width, h};
    set_dialog_place(all);
    const float grip = m.covers ? 0 : dp(4);  // the edge is taken a little way into the picture too
    Surface surface("menu", {0, 0, m.width + grip, h});
    fill(all, 0, kBehind);
    if (!m.covers) fill({all.right() - dp(1), 0, dp(1), h}, 0, skin::white(20));
    const float y = i.head(c, status, all);
    i.body(c, {all.x, y, all.w, h - dp(kMargin) - y});
    if (!m.covers) {
      float wide = m.width / scale;
      const Box at{all.right() - grip, 0, 2 * grip, h};
      const Slid slid = ui::edge("edge", at, &wide, Settings::kMenuMin, m.most_dp);
      const bool standard = tapped_twice();
      if (slid.changed || standard) c.set([&](Settings &s) { s.menu_width = standard ? Settings().menu_width : wide; });
    }
  }
  if (m.covers) i.overlay.away();
  else i.overlay.draw(c, status, {m.width, 0, w - m.width, h}, m.width > 0);
  // (a click may have opened another tab, or closed the menu)
  i.tell_shown();
}

// ------------------------------------------------------------------------------------------------ from the shortcuts
void Menu::show_tab(Tab t) {
  _i->store.update([&](Settings &s) {
    s.menu_open = true;
    s.tab = static_cast<int>(t);
  });
  _i->tell_shown();
  _i->again();
}

void Menu::show_menu(bool open) {
  if (menu_open() == open) return;
  _i->store.update([&](Settings &s) { s.menu_open = open; });
  _i->tell_shown();
  _i->again();
}

bool Menu::menu_open() const { return _i->store.get().menu_open; }

void Menu::save_clips_in(const std::string &folder) {
  _i->dvr.save_in(_i->store, _i->on, folder);
  _i->again();
}

void Menu::next_info() {
  _i->store.update(
      [](Settings &s) { s.info_detail = static_cast<InfoDetail>((static_cast<int>(s.info_detail) + 1) % 3); });
  _i->again();
}

void Menu::pointer_over_picture() {
  const bool up = _i->overlay.buttons_up();
  _i->overlay.pointer_moved();
  if (!up) _i->again();
}

bool Menu::buttons_up() const { return menu_open() || _i->overlay.buttons_up(); }

}  // namespace kp::desk
