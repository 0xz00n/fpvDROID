// fpvDROID desktop: what menu.cpp and the menu's pages share; for ui/ alone. A page is drawn into the box it is given, on
// every frame it is to be seen. It keeps what is its own (which section is open), changes the settings itself and then says
// so by the Actions, as the Android app's pages do.
#pragma once
#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "app/actions.h"
#include "app/channels.h"
#include "app/info_place.h"
#include "app/settings.h"
#include "app/state.h"
#include "app/text.h"
#include "menu.h"
#include "widgets.h"

namespace kp::desk::pages {

// What there is to go by in one frame.
struct Context {
  const AppState &state;
  const WindowInfo &window;
  SettingsStore &store;
  Actions &on;
  Settings s;  // as they are now, with what was changed in this frame
  void set(const std::function<void(Settings &)> &change) {
    store.update(change);
    s = store.get();
  }
};

// ---- rows that set one thing. True: it was changed, and is in the settings. ----
bool toggle(ui::Page &p, Context &c, Txt title, const std::string &detail, bool Settings::*what, bool enabled = true);
// The width a row leaves its words where its control is that wide (px): Page::lay_row.
float words_room(const ui::Page &p, float control);
// others: what else the row comes to say by itself. It has room for the longest of them all, so that nothing under it moves
// from under the pointer.
template <class E>
bool choice(ui::Page &p, Context &c, Txt title, const std::string &detail, float width,
            const std::vector<std::string> &labels, E Settings::*what, const std::vector<std::string> &others = {}) {
  int now = static_cast<int>(c.s.*what);
  float high = 0;
  for (const std::string &o : others)
    high = std::max(high, ui::wrapped_height(o, ui::kDetail, words_room(p, ui::dp(width))));
  if (!p.choice(tr(title), detail, width, labels, &now, true, high)) return false;
  c.set([&](Settings &s) { s.*what = static_cast<E>(now); });
  return true;
}
// A row whose button has a longish label: what is cut of it is in the button's tooltip.
// others: what else the row and its button come to say while they are at work. The row is laid out for the longest of them
// all, so that no button moves from under the pointer as they change.
struct Says {
  std::vector<std::string> details, words;
};
bool button(ui::Page &p, const std::string &title, const std::string &detail, const std::string &words,
            bool enabled = true, const Says &others = {});
// One at the foot of a page `whole` pixels high, with a line over it. What comes and goes above it does not move it, unless
// the page is full.
bool button_at_foot(ui::Page &p, float whole, const std::string &title, const std::string &detail,
                    const std::string &words);

// "Stop recording", and under it its keys: "Ctrl+R"
std::string hint(Txt what, Txt keys);
std::string hint(const std::string &what, Txt keys);
// (F11 is a Mac's own; there the Window menu, SDL's, has a key for it)
#ifdef __APPLE__
inline constexpr Txt kFullScreenKeys = Txt::shortcut_full_screen_keys_mac;
#else
inline constexpr Txt kFullScreenKeys = Txt::shortcut_full_screen_keys;
#endif
std::string hz_words(float hz);  // "60 Hz", "59.94 Hz"

// A page's sides: narrower in a narrow menu.
float page_pad(const ui::Box &card);

// ---- the status ----
// As it is shown: the app's own, or that the window cannot draw at all.
struct Status {
  Tone tone = Tone::Idle;
  std::string headline, detail, action;
  bool quiet() const { return detail.empty() && action.empty(); }
  bool say_over_picture() const { return !quiet() && tone != Tone::Live; }
};
Status status_of(const AppState &state, const WindowInfo &window);
skin::Colour tone_colour(Tone t);
// `words` with a \n wherever a line of them ends within `width`: at a space, or in a path too long for a line after one of
// its slashes. Of more than `most` lines (0: any number) the rest is cut off with "…", which `cut` tells.
std::string in_lines(const std::string &words, ui::Type t, float width, int most = 0, bool *cut = nullptr);
// The figures of a line ("40 MS/s · gain 30 dB") kept whole where it is broken.
std::string figures_whole(const std::string &words);

// ---- the rail's tabs ----
bool tab_button(Tab t, const ui::Box &at, bool chosen);

// ---- the pages ----
// The pickers at the head of the Channel and the Spectrum tab: the system on the left; the band on the right of it, or
// under it in a narrow menu, with the band's long name where that leaves room.
struct Head {
  std::vector<std::string> systems;
  int system = 0;
  enum class Bands { Analog, Hdzero, Dji } bands = Bands::Analog;
  bool system_changed = false;
  std::optional<char> band;    // another was picked
  std::optional<int> model;    // ... of DJI's
  void draw(ui::Page &p, const Settings &s);
};

class ChannelPage {
public:
  // On every frame, whichever page is shown: what a sweep finds is kept for the channels' marks
  void hear(const AppState &state);
  // high: of the page, also while a card takes some of `at`: what is at the page's foot stays where it is
  void draw(Context &c, const ui::Box &at, float high);

private:
  LastSweep _swept;
};

class SpectrumPage {
public:
  // high: of the page, also while a card takes some of `at`: the graph is as high as that has room for
  void draw(Context &c, const ui::Box &at, float high);

private:
  void pick(Context &c, const Spot &spot);
  double _digital_at = -1e9;  // when something digital was picked: the tab says for a moment that it cannot be watched
  Spectrum _last;             // what was seen last, of _last_span: it stays up after the sweep, while there is a radio
  Span _last_span;
};

class ViewPage {
public:
  void draw(Context &c, const ui::Box &at);
};

class PicturePage {
public:
  void draw(Context &c, const ui::Box &at);

private:
  bool _analog = false, _hdzero = false;  // the sections that are open
};

// The foot of the Signal tab.
class DevOptions {
public:
  void draw(Context &c, ui::Page &p);

private:
  bool _open = false, _again = false;
  int _length = 1;
};

class SignalPage {
public:
  void draw(Context &c, const ui::Box &at);
  void leave(Context &c);  // the page is no longer shown: a gain still being set holds

private:
  void tell_gain(Context &c);
  std::optional<float> _gain_told;  // what the radio has, while the slider is on another
  float _figures_wide = 0, _figures_high = 0;  // the most room the figures have taken, at that width
  DevOptions _dev;
};

class DvrPage {
public:
  // pick_folder: Menu::on_pick_clips_folder
  void draw(Context &c, const ui::Box &at, const std::function<void()> &pick_folder);
  // Another folder for the clips ("": the default one).
  static void save_in(SettingsStore &store, Actions &on, const std::string &folder);

private:
  void ask_quality(Context &c, std::optional<VideoStd> locked, Codec codec);
  void ask_keep(Context &c);
  void keep(SettingsStore &store, Actions &on, int gb, std::function<void()> on_no = {});
  ClipsInfo _clips;  // as last counted in the folder there is now, for a dialog's answer
};

// ---- what lies over the picture, or in the black beside it ----
class InfoSection {
public:
  // stage: the picture's part of the window; the columns stay under left_from and right_from (px). Where the right
  // column begins (Line: the line).
  float draw(const Context &c, const ui::Box &stage, const InfoPlace &place, float left_from, float right_from);
  void away() { _shown = false; }  // when it comes again, its places are laid out afresh

private:
  struct Room {
    float w = 0, h = 0;
  };
  bool _shown = false;
  InfoPlace _place;
  InfoDetail _detail = InfoDetail::None;
  float _scale = 0;
  std::map<InfoFigure::Id, Room> _rooms;  // the most each figure has taken since
};

class Overlay {
public:
  std::function<void()> on_menu, on_full_screen;
  void pointer_moved() { _moved = true; }
  bool buttons_up() const { return _moved || _up; }
  // Over `stage`, with the menu beside it or (menu_open false) away.
  void draw(Context &c, const Status &status, const ui::Box &stage, bool menu_open);
  void away() { _info.away(); }  // the menu covers all of the window

private:
  bool _moved = false, _up = false;  // the pointer has moved since the last frame; the buttons are up
  double _until = 0;
  InfoSection _info;
};

}  // namespace kp::desk::pages
