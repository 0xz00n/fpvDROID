// fpvDROID desktop: the menu's controls and what lays them out: the Android app's (Widgets.kt), worked by a mouse and a
// keyboard. Called while a frame is built (UiHost::frame), each on every frame it is to be seen: a control draws itself,
// and says at once what was done with it. All places are in the window's pixels (Box); all sizes given as numbers are dp,
// and are turned into pixels by dp() or by what takes them.
//
//   ui::Surface menu("menu", {0, 0, w, h});
//   ui::card(at);
//   ui::Page page("signal", at);
//   if (page.toggle(tr(Txt::offset_tune), tr(Txt::offset_tune_detail), &s.offset_tune)) actions.signal();
//   page.line();
//
// Tab and the arrows go from control to control, Space and Enter work the one with the ring round it; a picker and a slider
// take Left and Right for themselves. ImGui itself may be used beside these (ImGui::GetWindowDrawList() to draw a graph).
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "display/layout.h"
#include "skin.h"

struct ImDrawList;

namespace kp::desk::ui {

using skin::Colour;

// ------------------------------------------------------------------------------------------------ places
// A place in the window, in pixels.
struct Box {
  float x = 0, y = 0, w = 0, h = 0;
  float right() const { return x + w; }
  float bottom() const { return y + h; }
  float cx() const { return x + w / 2; }
  float cy() const { return y + h / 2; }
  bool has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
  Box in(float dx, float dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }  // smaller by that on each side
  Box in(float d) const { return in(d, d); }
  Box left_part(float width) const { return {x, y, width, h}; }
  Box right_part(float width) const { return {x + w - width, y, width, h}; }
  Box from(float dx) const { return {x + dx, y, w - dx, h}; }                 // without dx at the left
  Box upto(float dx) const { return {x, y, w - dx, h}; }                      // without dx at the right
  Box middle(float width, float height) const;  // that large, in the middle, on whole pixels
  Box column(int of, int i, float gap) const;  // the i-th of so many side by side, equal but for a pixel, `gap` between
  Rect rect() const { return {x, y, w, h}; }
};

float dp(float v);            // a length in dp as whole pixels (at least one, if there is any)
float dp_exact(float v);      // ... and as it comes out
double now();                 // the frame's time (s)
void wake(double at);         // another frame at that time: something the page draws moves by itself

// ------------------------------------------------------------------------------------------------ text
struct Type {
  float size;           // sp
  bool medium = false;  // the heavier of the two weights
};
inline constexpr Type kTitle{skin::kTitleSize, true}, kDetail{skin::kDetailSize}, kButton{skin::kButtonSize, true},
    kPicker{skin::kPickerSize, true}, kSmall{skin::kSmallSize};
enum class Align { Left, Middle, Right };

float line_height(Type t);
float text_width(std::string_view words, Type t);
// One line in `in`, its capitals level with the middle of it. What does not fit is cut off with "…": false then.
bool text(const Box &in, std::string_view words, Type t, Colour c, Align align = Align::Left, ImDrawList *on = nullptr);
void text_at(float x, float baseline, std::string_view words, Type t, Colour c, Align align = Align::Left,
             ImDrawList *on = nullptr);
// Lines as wide as `width`, broken at spaces and at \n, `gap` dp between: how high they are; and drawn from y down.
float wrapped_height(std::string_view words, Type t, float width, float gap = 2);
float wrapped(float x, float y, float width, std::string_view words, Type t, Colour c, float gap = 2,
              ImDrawList *on = nullptr);
// Letters `spacing` of their size apart (the app's name, a button over the picture); its width.
float spaced(const Box &in, std::string_view words, Type t, Colour c, float spacing, Align align = Align::Left);
float spaced_width(std::string_view words, Type t, float spacing);
// Over the live picture: with a shadow under it, so that it reads whatever is shown there.
bool text_over_picture(const Box &in, std::string_view words, Type t, Colour c, Align align = Align::Left);

// ------------------------------------------------------------------------------------------------ shapes
void fill(const Box &at, float radius, Colour c, ImDrawList *on = nullptr);  // radius in dp
void outline(const Box &at, float radius, Colour c, float width = 1, ImDrawList *on = nullptr);  // inside the box's edge
void card(const Box &at, Colour c = skin::kPanel, ImDrawList *on = nullptr);  // a panel with its hairline
void dot(float cx, float cy, float across, Colour c);                    // a disc: the status's
void ring(float cx, float cy, float across, Colour c, float width = 1);  // `across` to its outer edge
void bars(float right, float bottom, float unit, int lit, Colour on, Colour off);  // four, rising; lit 0: none at all
int bars_for(float snr_db);  // 0..4
// Beside a name: a star (the best) or a dot (something else is there), `across` dp, its middle on cx, cy. on_light: this much
// of the way to a white ground under it.
enum class Mark { None, Star, Dot };
void mark(float cx, float cy, float across, Mark m, float on_light = 0);

// ------------------------------------------------------------------------------------------------ where things are put
// A part of the window that is the menu's: a click or the wheel there is the menu's, everywhere else the picture's. All
// that is drawn is drawn in one, and is cut off at its edge. inert: it is only looked at, and what is under it gets the
// mouse.
class Surface {
public:
  explicit Surface(const char *id, const Box &at, bool inert = false);
  ~Surface();
  Surface(const Surface &) = delete;
};

// One value out of a range (Slider in Widgets.kt).
struct Slide {
  float min = 0, max = 1;
  float standard = 0;         // what a double click puts back; dragging near it catches on it, and a mark shows it
  bool from_standard = false;  // drawn filled from there, for a value that goes either way
  float step = 0;             // of the arrow keys and the wheel (0: a twentieth of the range)
  float whole = 0;            // dragged, it stops at multiples of this from min (0: anywhere)
};
struct Slid {
  bool changed = false;  // the value is another
  bool done = false;     // it was let go: once after a drag, and once the keys or the wheel have come to rest
};

// A column of rows that scrolls when it is higher than its place, inside a card (or on its own).
class Page {
public:
  explicit Page(const char *id, const Box &at, float pad_x = skin::kPagePadX, float pad_y = skin::kPagePadY,
                Colour behind = skin::kPanel);
  ~Page();
  Page(const Page &) = delete;

  // The next so many dp of it, the whole width, for a row of the page's own.
  Box take(float height);
  void gap(float height) { take(height); }
  float width() const { return _at.w - _inset; }  // in pixels
  float y() const { return _y; }                  // where the next row will be
  void line();                                    // the hairline between two settings
  // The next `high` pixels of it are at the foot of a page `whole` pixels high, if there is room for them there under what
  // came before. (As high as this one is seen, or higher: then it is rolled to them.)
  void to_foot(float high, float whole);
  void set_in(float by);                          // the rows from here on start that far in (a section's; 0: no more)
  void words(std::string_view w, Type t = kDetail, Colour c = skin::kText2, float gap = 3);

  // A setting: what it is called and what it does on the left, its control on the right; or under the words, as wide as
  // the page, where that would leave them too little room. The control's place comes back.
  Box row(std::string_view title, std::string_view detail, float control_w, float control_h, bool enabled = true);
  // ... with the usual controls. True: it was changed, or pressed.
  bool toggle(std::string_view title, std::string_view detail, bool *on, bool enabled = true);
  // least_detail: as button()'s
  bool choice(std::string_view title, std::string_view detail, float control_w, const std::vector<std::string> &labels,
              int *chosen, bool enabled = true, float least_detail = 0);
  Slid slider(std::string_view title, std::string_view detail, const Slide &range, float *value, bool enabled = true);
  // least_w, least_detail (px): room for a wider button and a longer detail than these, for a row that will have them
  bool button(std::string_view title, std::string_view detail, std::string_view words, bool enabled = true,
              float least_w = 0, float least_detail = 0);
  // ... and how high its row is, with a line() over it (px)
  float button_height(std::string_view title, std::string_view detail, std::string_view words) const;
  // A heading that shows and hides the rows after it: `if (page.section(title, &open)) { rows }`. As they appear they are
  // scrolled into view, but never so far that the heading leaves at the top.
  bool section(std::string_view title, bool *open, std::string_view detail = {});
  // Rows that come and go with the row above them: `if (page.shows("gain", !automatic)) { line and slider }`. Answers `on`; as
  // they appear, `rows` of them are brought into view the same way.
  bool shows(std::string_view id, bool on, int rows = 1);

  void to_top();  // (another band, another list: from its start again)

private:
  struct RowPlace {
    Box all, control;
  };
  struct RowSize {
    bool below;  // the control, under the words
    float words_w, title_h, words_h, high;
  };
  RowSize row_size(std::string_view title, std::string_view detail, float control_w, float control_h,
                   float least_detail) const;
  RowPlace lay_row(std::string_view title, std::string_view detail, float control_w, float control_h, bool enabled,
                   float least_detail = 0);
  Box _view, _at;       // what is seen of it; the column's sides, and where it would begin unscrolled
  float _y, _inset = 0, _pad_y, _row_top = 0;
  float _shown_to = -1;  // rows that appeared: down to here they are to be seen, and from _shown_from
  float _shown_from = 0;
  int _shown_rows = 0;   // ... which ends so many rows from here
  Colour _behind;
  unsigned _id;
};

// Small things side by side, going on in the next line where one is full.
class Flow {
public:
  Flow(Page &page, float height, float gap = 8);
  Box next(float width);  // in pixels (chip_width, pill_width)
private:
  Page &_page;
  float _height, _gap, _x;
  Box _line;
  bool _begun = false;
};

// ------------------------------------------------------------------------------------------------ controls
// What the mouse and the keyboard do with a place: every control below begins with this, and so does one of a page's own.
struct Touch {
  bool clicked = false;  // let go on it, or worked by Space or Enter
  bool hovered = false, pressed = false;
  bool focused = false;  // the keyboard is on it, and shown to be: draw focus_ring()
  unsigned id = 0;
};
Touch touch(std::string_view id, const Box &at, bool enabled = true, bool keyboard = true);
void focus_ring(const Box &at, float radius);
// For the control just drawn: once the pointer has rested on it a moment, and until it is pressed or left
void tooltip(std::string_view words);
bool tapped_twice();                   // the control just drawn was double-clicked

enum class Look { Quiet, Strong };
bool pill(std::string_view id, const Box &at, std::string_view words, bool enabled = true, Look look = Look::Quiet);
float pill_width(std::string_view words);  // the pixels it wants; 44 dp high, or as its row has it
inline constexpr float kPillHeight = 40, kPickerHeight = 36, kChipHeight = 34, kToggleW = 46, kToggleH = 28;

// One of a few, side by side; the white thumb slides to the chosen one.
bool segmented(std::string_view id, const Box &at, const std::vector<std::string> &labels, int *chosen, bool enabled = true);
float segmented_width(const std::vector<std::string> &labels);  // the least it wants, all segments equal
bool toggle(std::string_view id, const Box &at, bool *on, bool enabled = true);
Slid slider(std::string_view id, const Box &at, const Slide &range, float *value, bool enabled = true);
// A channel: its name, marked or not, its frequency, and signal bars where a scan found video on it (0: none).
bool channel_tile(std::string_view id, const Box &at, std::string_view name, std::string_view mhz, int signal,
                  bool chosen, Mark m = Mark::None);
// A signal that was found: its name and bars; or, in place of them, a note in plain words, and an edge of its own colour.
bool chip(std::string_view id, const Box &at, std::string_view title, int signal, std::string_view note = {},
          Colour edge = skin::kStroke);
float chip_width(std::string_view title, std::string_view note = {});
bool rail_tab(std::string_view id, const Box &at, std::string_view title, bool chosen);
bool text_button(std::string_view id, const Box &at, std::string_view words, Colour c = skin::kAccent,
                 Align align = Align::Middle);
// The edge between the menu and the picture, dragged to make the menu wider or narrower: *width (dp) follows the pointer
// between the two limits. Beside a Page, not on one: a page has the pointer to itself.
Slid edge(std::string_view id, const Box &at, float *width, float least, float most);

// Over the live picture.
bool picture_button(std::string_view id, const Box &at, std::string_view words, bool enabled = true);  // in capitals
float picture_button_width(std::string_view words);
enum class RecordSign { Record, Stop, Saving };
bool record_button(std::string_view id, const Box &at, RecordSign sign);  // 56 dp to press, a disc of 40 dp drawn
enum class Icon { FullScreen, Window, Close, Left, Right, Down, Up };
bool icon_button(std::string_view id, const Box &at, Icon icon, bool over_picture = false);
void icon(const Box &at, Icon which, Colour c);

}  // namespace kp::desk::ui
