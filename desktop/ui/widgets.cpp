#include "widgets.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include "core.h"
#include "imgui_internal.h"  // ItemAdd, ButtonBehavior: a control of one's own in ImGui; keys with an owner

namespace kp::desk::ui {
namespace {

constexpr float kInterLine =
    1.21f;   // a line of Inter, against the size of its letters: ImGui goes by the line's height
constexpr float kInterCaps = 0.727f;  // its capitals' height

ImVec2 v2(float x, float y) { return {x, y}; }
ImVec2 lo(const Box &b) { return {b.x, b.y}; }
ImVec2 hi(const Box &b) { return {b.right(), b.bottom()}; }
ImDrawList *list(ImDrawList *on = nullptr) { return on ? on : ImGui::GetWindowDrawList(); }
const char *end_of(std::string_view s) { return s.data() + s.size(); }
ImFont *font(Type t) { return t.medium ? core().medium : core().regular; }
float font_px(Type t) { return std::max(std::round(t.size * core().scale * kInterLine), 1.f); }

// Where the top of a line is, its capitals level with cy
float top_for(Type t, float baseline) { return baseline - font(t)->GetFontBaked(font_px(t))->Ascent; }
float baseline_for(Type t, float cy) { return std::round(cy + font_px(t) / kInterLine * kInterCaps / 2); }

ImGuiID id_of(std::string_view s) { return ImGui::GetID(s.data(), end_of(s)); }

float decided(float v, float width, float want, Align a) {
  return a == Align::Left ? v : a == Align::Middle ? v + (width - want) / 2 : v + width - want;
}

}  // namespace

// ------------------------------------------------------------------------------------------------ places
Box Box::middle(float width, float height) const {
  return {std::round(x + (w - width) / 2), std::round(y + (h - height) / 2), width, height};
}
Box Box::column(int of, int i, float gap) const {
  const float each = (w + gap) / static_cast<float>(of);
  const float from = std::round(x + each * static_cast<float>(i)),
              to = std::round(x + each * static_cast<float>(i + 1)) - gap;
  return {from, y, to - from, h};
}

float dp_exact(float v) { return v * core().scale; }
float dp(float v) {
  const float p = std::round(std::fabs(v) * core().scale);
  return v == 0 ? 0 : std::copysign(std::max(p, 1.f), v);
}
double now() { return core().now; }
void wake(double at) { core().want(at); }

// ------------------------------------------------------------------------------------------------ text
float line_height(Type t) { return font_px(t); }

float text_width(std::string_view words, Type t) {
  return words.empty() ? 0 : font(t)->CalcTextSizeA(font_px(t), FLT_MAX, 0, words.data(), end_of(words)).x;
}

void text_at(float x, float baseline, std::string_view words, Type t, Colour c, Align align, ImDrawList *on) {
  if (words.empty()) return;
  if (align != Align::Left) x -= text_width(words, t) * (align == Align::Middle ? 0.5f : 1);
  list(on)->AddText(font(t), font_px(t), v2(std::round(x), top_for(t, baseline)), c, words.data(), end_of(words));
}

bool text(const Box &in, std::string_view words, Type t, Colour c, Align align, ImDrawList *on) {
  if (words.empty()) return true;
  const float base = baseline_for(t, in.cy());
  const float want = text_width(words, t);
  if (want <= in.w + 0.5f) {
    text_at(decided(in.x, in.w, want, align), base, words, t, c, Align::Left, on);
    return true;
  }
  constexpr std::string_view kDots = "\xe2\x80\xa6";
  const float dots = text_width(kDots, t);
  const char *cut = words.data();
  font(t)->CalcTextSizeA(font_px(t), std::max(in.w - dots, 0.f), 0, words.data(), end_of(words), &cut);
  while (cut > words.data() && cut[-1] == ' ') cut--;  // ("a long…", not "a long …")
  text_at(in.x, base, std::string(words.data(), cut) + std::string(kDots), t, c, Align::Left, on);
  return false;
}

namespace {
template <class Line> int each_line(std::string_view words, Type t, float width, Line &&line) {
  int n = 0;
  const char *at = words.data(), *const end = end_of(words);
  while (at < end) {
    const char *stop = static_cast<const char *>(std::memchr(at, '\n', static_cast<size_t>(end - at)));
    if (!stop) stop = end;
    if (at == stop) line(n++, std::string_view());
    while (at < stop) {
      const char *cut = font(t)->CalcWordWrapPosition(font_px(t), at, stop, std::max(width, 1.f));
      if (cut <= at) cut = at + 1;
      while (cut < stop && (static_cast<unsigned char>(*cut) & 0xc0) == 0x80) cut++;  // (not within a letter)
      const char *last = cut;
      while (last > at && last[-1] == ' ') last--;
      line(n++, std::string_view(at, static_cast<size_t>(last - at)));
      for (at = cut; at < stop && *at == ' ';) at++;
    }
    at = stop + 1;
  }
  return n;
}
}  // namespace

float wrapped_height(std::string_view words, Type t, float width, float gap) {
  const int n = each_line(words, t, width, [](int, std::string_view) {});
  return n ? n * line_height(t) + (n - 1) * dp(gap) : 0;
}

float wrapped(float x, float y, float width, std::string_view words, Type t, Colour c, float gap, ImDrawList *on) {
  const float step = line_height(t) + dp(gap);
  const int n = each_line(words, t, width, [&](int i, std::string_view line) {
    if (!line.empty())
      list(on)->AddText(font(t), font_px(t), v2(std::round(x), std::round(y + step * static_cast<float>(i))), c,
                        line.data(), end_of(line));
  });
  return n ? n * step - dp(gap) : 0;
}

namespace {
template <class Letter> float each_letter(std::string_view words, Type t, float spacing, Letter &&letter) {
  float x = 0;
  const float apart = spacing * font_px(t) / kInterLine;
  for (const char *p = words.data(), *end = end_of(words); p < end;) {
    const char *next = p + 1;
    while (next < end && (static_cast<unsigned char>(*next) & 0xc0) == 0x80) next++;
    const std::string_view one(p, static_cast<size_t>(next - p));
    letter(x, one);
    x += text_width(one, t) + apart;
    p = next;
  }
  return x > 0 ? x - apart : 0;
}
}  // namespace

float spaced_width(std::string_view words, Type t, float spacing) {
  return each_letter(words, t, spacing, [](float, std::string_view) {});
}
float spaced(const Box &in, std::string_view words, Type t, Colour c, float spacing, Align align) {
  const float want = spaced_width(words, t, spacing), base = baseline_for(t, in.cy()),
              x0 = std::round(decided(in.x, in.w, want, align));
  // (each letter where it falls: put on whole pixels, the gaps between them come out unequal)
  list()->PushDrawFlag(ImDrawFlags_TextNoPixelSnap, true);
  each_letter(words, t, spacing, [&](float x, std::string_view one) {
    list()->AddText(font(t), font_px(t), v2(x0 + x, top_for(t, base)), c, one.data(), end_of(one));
  });
  list()->PopDrawFlag();
  return want;
}

bool text_over_picture(const Box &in, std::string_view words, Type t, Colour c, Align align) {
  // a blur would have to be drawn a pixel at a time: the words again, faint, a little way off on every side, come near it
  const Colour shade = skin::rgba(0, 0, 0, static_cast<int>(26 * static_cast<float>(c >> 24) / 255));
  const float r = std::max(dp_exact(1), 1.f);
  for (int ring = 1; ring <= 2; ring++)
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++)
        text({in.x + static_cast<float>(dx * ring) * r, in.y + (static_cast<float>(dy * ring) + 0.5f) * r, in.w, in.h},
             words, t, shade, align);
  return text(in, words, t, c, align);
}

// ------------------------------------------------------------------------------------------------ shapes
namespace {
float corner(const Box &at, float radius) {
  return std::max(std::min({dp(radius), std::floor(at.w / 2), std::floor(at.h / 2)}), 0.f);
}
// A half circle at either end: ImGui's own box stops a pixel short of that, which shows on a small button
bool round_ends(const Box &at, float radius) { return at.h >= 8 && at.w >= at.h && dp(radius) >= at.h / 2; }
void path_round_ends(ImDrawList *l, const Box &at) {
  const float r = at.h / 2;
  l->PathClear();
  l->PathArcTo(v2(at.right() - r, at.y + r), r, -IM_PI / 2, IM_PI / 2);
  l->PathArcTo(v2(at.x + r, at.y + r), r, IM_PI / 2, 3 * IM_PI / 2);
}
}  // namespace

void fill(const Box &at, float radius, Colour c, ImDrawList *on) {
  if (at.w <= 0 || at.h <= 0) return;
  if (round_ends(at, radius)) path_round_ends(list(on), at), list(on)->PathFillConvex(c);
  else list(on)->AddRectFilled(lo(at), hi(at), c, corner(at, radius));
}
void outline(const Box &at, float radius, Colour c, float width, ImDrawList *on) {
  if (at.w <= 0 || at.h <= 0) return;
  if (round_ends(at, radius))
    path_round_ends(list(on), at), list(on)->PathStroke(c, dp(width), ImDrawFlags_Closed | ImDrawFlags_StrokeInside);
  else list(on)->AddRect(lo(at), hi(at), c, corner(at, radius), dp(width));
}
void card(const Box &at, Colour c, ImDrawList *on) {
  fill(at, skin::kPanelRadius, c, on);
  outline(at, skin::kPanelRadius, skin::kStroke, 1, on);
}
void dot(float cx, float cy, float across, Colour c) { list()->AddCircleFilled(v2(cx, cy), dp_exact(across) / 2, c); }

void ring(float cx, float cy, float across, Colour c, float width) {
  const float w = std::max(dp_exact(width), 1.f);
  list()->AddCircle(v2(cx, cy), dp_exact(across) / 2 - w / 2, c, 0, w, ImDrawFlags_StrokeCenter);
}

void bars(float right, float bottom, float unit, int lit, Colour on, Colour off) {
  if (lit <= 0) return;
  const float u = std::max(dp(unit), 1.f), step = std::round(u * 1.7f);
  bottom = std::round(bottom);
  right = std::round(right);
  for (int i = 0; i < 4; i++) {
    const float x1 = right - static_cast<float>(3 - i) * step;
    list()->AddRectFilled(v2(x1 - u, std::round(bottom - u * (1.4f + static_cast<float>(i)))), v2(x1, bottom),
                          i < lit ? on : off, std::max(1.f, std::floor(u * 0.3f)));
  }
}
void mark(float cx, float cy, float across, Mark m, float on_light) {
  if (m == Mark::Dot) dot(cx, cy, across * 0.72f, skin::mix(skin::kWarn, skin::kWarnOnLight, on_light));
  if (m != Mark::Star) return;
  const float outer = dp_exact(across) / 2 * 1.08f, inner = dp_exact(across) / 2 * 0.48f;
  for (int i = 0; i < 10; i++) {
    const float a = std::numbers::pi_v<float> * (static_cast<float>(i) / 5 - 0.5f), d = i % 2 ? inner : outer;
    list()->PathLineTo(v2(cx + d * std::cos(a), cy + d * std::sin(a)));
  }
  list()->PathFillConcave(skin::mix(skin::kAccent, skin::kAccentOnLight, on_light));
}
int bars_for(float snr_db) { return snr_db >= 35 ? 4 : snr_db >= 25 ? 3 : snr_db >= 15 ? 2 : snr_db > 0 ? 1 : 0; }

// ------------------------------------------------------------------------------------------------ a control's beginning
Touch touch(std::string_view id, const Box &at, bool enabled, bool keyboard) {
  Core &c = core();
  Touch t;
  t.id = id_of(id);
  const ImRect bb(lo(at), hi(at));
  if (!enabled) ImGui::BeginDisabled();
  if (ImGui::ItemAdd(bb, t.id, nullptr, keyboard ? ImGuiItemFlags_None : ImGuiItemFlags_NoNav)) {
    bool hovered = false, held = false;
    t.clicked = ImGui::ButtonBehavior(bb, t.id, &hovered, &held, ImGuiButtonFlags_None);
    t.hovered = hovered && enabled && c.pointer_in;
    t.pressed = held;
    t.focused = enabled && ImGui::GetIO().NavVisible && c.im->NavId == t.id;
    if (hovered && c.pointer_in) {
      if (c.rests_on != t.id || c.rest_seen < c.number - 1) c.rests_on = t.id, c.rests_since = c.now;
      if (t.pressed) c.rests_since = Core::kNever;  // (no tooltip after that until the pointer has left it)
      c.rest_seen = c.number;
    }
  }
  if (!enabled) ImGui::EndDisabled();
  if (c.controls) c.controls->push_back({std::string(id), t.id, at.x, at.y, at.w, at.h, enabled, keyboard});
  c.last = t.id;
  c.last_at = {static_cast<int>(at.x), static_cast<int>(at.y), static_cast<int>(at.right()),
               static_cast<int>(at.bottom())};
  return t;
}

bool tapped_twice() { return core().rests_on == core().last && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left); }

void focus_ring(const Box &at, float radius) {
  const float out = dp(skin::kFocusGap + skin::kFocusWidth);
  outline(at.in(-out), radius + skin::kFocusGap + skin::kFocusWidth, skin::kFocus, skin::kFocusWidth);
}

void tooltip(std::string_view words) {
  constexpr double kRest = 0.5;
  Core &c = core();
  if (words.empty() || c.last == 0 || c.rests_on != c.last || c.rest_seen != c.number) return;
  if (c.now < c.rests_since + kRest) {
    c.want(c.rests_since + kRest);
    return;
  }
  c.tip = words;
  c.tip_at = c.last_at;
}

// ------------------------------------------------------------------------------------------------ where things are put
Surface::Surface(const char *id, const Box &at, bool inert) {
  ImGui::SetNextWindowPos(lo(at));
  ImGui::SetNextWindowSize({std::max(at.w, 1.f), std::max(at.h, 1.f)});
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                           ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus |
                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoScrollWithMouse;
  if (inert) flags |= ImGuiWindowFlags_NoInputs;
  ImGui::Begin(id, nullptr, flags);
  // Tab begins in the window that has the keyboard: the menu, with no click in it first
  if (!inert && !core().im->NavWindow) ImGui::SetWindowFocus();
}
Surface::~Surface() { ImGui::End(); }

Page::Page(const char *id, const Box &at, float pad_x, float pad_y, Colour behind) : _view(at), _behind(behind) {
  Core &c = core();
  ImGui::SetCursorScreenPos(lo(at));
  ImGui::BeginChild(id, {std::max(at.w, 1.f), std::max(at.h, 1.f)}, ImGuiChildFlags_NavFlattened,
                    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
  _id = c.im->CurrentWindow->ID;
  Core::Scroll &s = c.scrolls[_id];
  const float scrolled = ImGui::GetScrollY();
  // moved by something else (the keyboard went to a control out of sight): from there on
  if (s.seen != c.number - 1 || std::fabs(scrolled - std::round(s.at)) > 0.5f) s.at = s.to = scrolled;
  s.seen = c.number;
  _pad_y = dp(pad_y);
  _at = {at.x + dp(pad_x), at.y - scrolled, at.w - 2 * dp(pad_x), at.h};
  _y = _at.y + _pad_y;
}

Page::~Page() {
  Core &c = core();
  Core::Scroll &s = c.scrolls[_id];
  const float end = _y + _pad_y, high = end - _at.y, most = std::max(high - _view.h, 0.f);
  ImGui::SetCursorScreenPos(v2(_view.x, end));
  ImGui::Dummy({0, 0});
  const ImGuiIO &io = ImGui::GetIO();
  if (_shown_to == -2) _shown_to = _y;
  if (_shown_to > 0) {  // rows have appeared: into view, and no further than the row above them at the top
    const float down = std::min(_shown_to + _pad_y - _at.y - _view.h, _shown_from - _at.y - dp(8));
    s.to = std::max(s.to, down);
  }
  if (io.MouseWheel != 0 && !c.wheel_used &&
      ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
    s.to -= io.MouseWheel * dp(72);
    if (most > 0) c.wheel_used = true, c.rests_since = c.now;
    if (io.MouseWheel != std::round(io.MouseWheel)) s.at = s.to;  // a touch pad: it moves smoothly by itself
  }

  if (most > 0) {  // the handle, in the padding at the right
    const Box track{_view.right() - dp(13), _view.y + dp(16), dp(9), _view.h - dp(32)};  // clear of the card's corners
    const float h = std::max(track.h * _view.h / high, dp(32)), room = track.h - h;
    const Box thumb{track.x, std::round(track.y + room * std::clamp(s.at / most, 0.f, 1.f)), track.w, h};
    const Touch t = touch("##scroll", thumb, true, false);
    if (t.pressed) {
      if (ImGui::IsItemActivated()) c.scroll_from = s.at;
      s.to = s.at = c.scroll_from + ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0).y * most / std::max(room, 1.f);
    }
    const float wide = dp(t.hovered || t.pressed ? 6 : 3);
    fill({track.right() - wide, thumb.y, wide, thumb.h}, 3, skin::white(t.pressed ? 110 : t.hovered ? 84 : 40));
  }
  s.to = std::clamp(s.to, 0.f, most);
  s.at = std::clamp(s.at, 0.f, most);
  s.at += (s.to - s.at) * (1 - std::exp(-std::min(io.DeltaTime, 0.05f) * 22));
  if (std::fabs(s.to - s.at) < 0.5f) s.at = s.to;
  else c.want(c.now);
  const float scrolled = ImGui::GetScrollY();
  if (std::round(s.at) != scrolled) {
    ImGui::SetScrollY(std::round(s.at));
    c.want(c.now);
  }

  // the edge it goes on past is faded: with the handle, the sign that there is more
  const float fade = dp(24), x0 = _at.x - dp(5), x1 = _at.right() + dp(5);
  const Colour gone = skin::alpha(_behind, 0);
  const auto shade = [&](float hidden, bool top) {
    const float h = std::round(std::min(fade, hidden));
    if (h < 1) return;
    const float y = top ? _view.y : _view.bottom() - h;
    list()->AddRectFilledMultiColor(v2(x0, y), v2(x1, y + h), top ? _behind : gone, top ? _behind : gone,
                                    top ? gone : _behind, top ? gone : _behind);
  };
  shade(scrolled, true);
  shade(most - scrolled, false);
  ImGui::EndChild();
}

Box Page::take(float height) {
  const Box b{_at.x + _inset, _y, _at.w - _inset, dp(height)};
  _y += b.h;
  return b;
}

namespace {
float line_height() { return std::max(1.f, std::floor(dp_exact(1))); }
}  // namespace

void Page::to_foot(float high, float whole) { _y = std::max(_y, std::floor(_at.y + whole - _pad_y - high)); }

void Page::line() {
  const float h = line_height();
  fill({_at.x + _inset, _y, _at.w - _inset, h}, 0, skin::kLine);
  _y += h;
}

void Page::set_in(float by) { _inset = dp(by); }

void Page::words(std::string_view w, Type t, Colour c, float gap) {
  _y += std::round(wrapped(_at.x + _inset, _y, width(), w, t, c, gap));
}

void Page::to_top() {
  Core::Scroll &s = core().scrolls[_id];
  s.at = s.to = 0;
}

namespace {
constexpr float kRowPad = 9;
}  // namespace

Page::RowSize Page::row_size(std::string_view title, std::string_view detail, float control_w, float control_h,
                             float least_detail) const {
  const float gap = dp(20), cw = dp(control_w), ch = dp(control_h), pad = dp(kRowPad), full = width();
  const bool below = control_w > 100 && full - cw - gap < dp(160);  // too little room beside it for words
  const float words_w = below || control_w == 0 ? full : full - cw - gap;
  const float title_h = wrapped_height(title, kTitle, words_w, 1),
              detail_h = std::max(wrapped_height(detail, kDetail, words_w), least_detail);
  const float words_h = title_h + (detail.empty() ? 0 : dp(4) + detail_h);
  const float h =
      below ? pad + words_h + dp(10) + ch + pad + dp(3) : std::max({words_h + 2 * pad, ch + 2 * pad, dp(56)});
  return {below, words_w, title_h, words_h, std::round(h)};
}

Page::RowPlace Page::lay_row(std::string_view title, std::string_view detail, float control_w, float control_h,
                             bool enabled, float least_detail) {
  const auto [below, words_w, title_h, words_h, high] = row_size(title, detail, control_w, control_h, least_detail);
  const float cw = dp(control_w), ch = dp(control_h), pad = dp(kRowPad), full = width();
  const Box all{_at.x + _inset, _y, full, high};
  _row_top = _y;
  _y += all.h;
  if (_shown_rows > 0 && --_shown_rows == 0) _shown_to = _y;
  const float y = below ? all.y + pad : std::round(all.y + (all.h - words_h) / 2), dim = enabled ? 1 : skin::kDimmed;
  wrapped(all.x, y, words_w, title, kTitle, skin::faded(skin::kText, dim), 1);
  wrapped(all.x, y + title_h + dp(4), words_w, detail, kDetail, skin::faded(skin::kText2, dim));
  if (below) return {all, {all.x, y + words_h + dp(10), full, ch}};
  return {all, {all.right() - cw, std::round(all.y + (all.h - ch) / 2), cw, ch}};
}

bool Page::shows(std::string_view id, bool on, int rows) {
  Core &c = core();
  const ImGuiID key = id_of(id);
  const auto was = c.motions.find(key);
  if (on && was != c.motions.end() && was->second.seen == c.number - 1 && was->second.to == 0)
    _shown_from = _row_top, _shown_rows = rows;
  c.move(key, on ? 1 : 0, 1);
  return on;
}

Box Page::row(std::string_view title, std::string_view detail, float control_w, float control_h, bool enabled) {
  return lay_row(title, detail, control_w, control_h, enabled).control;
}

// ------------------------------------------------------------------------------------------------ the controls
namespace {
void draw_toggle(const Box &at, float pos, bool enabled, const Touch &t) {
  const float dim = enabled ? 1 : skin::kDimmed;
  Colour track = skin::mix(skin::kFillStrong, skin::kAccent, pos);
  if (t.hovered || t.pressed) track = skin::mix(track, skin::white(pos > 0.5f ? 255 : 90), pos > 0.5f ? 0.18f : 0.5f);
  fill(at, at.h, skin::faded(track, dim));
  const float r = at.h / 2 - dp_exact(3);
  list()->AddCircleFilled(v2(at.x + at.h / 2 + pos * (at.w - at.h), at.cy()), r,
                          skin::faded(skin::white(255), enabled ? 1 : 0.5f));
  if (t.focused) focus_ring(at, kToggleH / 2);
}

bool work_toggle(const Box &hit, const Box &at, std::string_view id, bool *on, bool enabled) {
  const Touch t = touch(id, hit, enabled);
  if (t.clicked) *on = !*on;
  draw_toggle(at, core().move(t.id, *on ? 1 : 0, 160), enabled, t);
  return t.clicked;
}
}  // namespace

bool toggle(std::string_view id, const Box &at, bool *on, bool enabled) { return work_toggle(at, at, id, on, enabled); }

bool Page::toggle(std::string_view title, std::string_view detail, bool *on, bool enabled) {
  const RowPlace p = lay_row(title, detail, kToggleW, kToggleH, enabled);
  return work_toggle(p.all, p.control, title, on, enabled);  // the whole row works it
}

bool Page::section(std::string_view title, bool *open, std::string_view detail) {
  if (_shown_to == -2) _shown_to = _y;
  const float top = _y;
  const RowPlace p = lay_row(title, detail, kToggleW, kToggleH, true);
  const Touch t = touch(title, p.all);
  if (t.clicked) {
    *open = !*open;
    if (*open) _shown_from = top, _shown_to = -2;  // (until where: once the rows have been laid)
  }
  // the arrow, half round from closed (down) to open (up)
  const float turn = core().move(t.id, *open ? 1 : 0, 160) * IM_PI, cs = std::cos(turn), sn = std::sin(turn);
  const auto at = [&](float x, float y) {
    return v2(p.control.cx() + dp_exact(x * cs - y * sn), p.control.cy() + dp_exact(x * sn + y * cs));
  };
  const ImVec2 arrow[3] = {at(-5.5f, -2.8f), at(0, 2.8f), at(5.5f, -2.8f)};
  list()->AddPolyline(arrow, 3, t.hovered || t.pressed ? skin::kText : skin::kText2, dp_exact(1.8f));
  if (t.focused) focus_ring(p.all.in(-dp(4), dp(5)), 10);
  return *open;
}

float segmented_width(const std::vector<std::string> &labels) {
  float most = 0;
  for (const std::string &l : labels) most = std::max(most, text_width(l, kPicker));
  return std::ceil(std::max(most + dp(24), dp(38)) * static_cast<float>(labels.size())) + 2 * dp(3);
}

bool segmented(std::string_view id, const Box &at, const std::vector<std::string> &labels, int *chosen, bool enabled) {
  const int n = static_cast<int>(labels.size());
  if (n == 0) return false;
  Core &c = core();
  const Touch t = touch(id, at, enabled);
  const float pad = dp(3), seg = (at.w - 2 * pad) / static_cast<float>(n);
  const auto under = [&](float x) { return std::clamp(static_cast<int>((x - at.x - pad) / seg), 0, n - 1); };
  const ImGuiIO &io = ImGui::GetIO();
  int pick = *chosen;
  if (t.clicked) {
    if (c.im->NavActivateId == t.id) {
      pick = (*chosen + 1) % n;  // Space and Enter: on to the next, and round
    } else if (const int i = under(io.MousePos.x); i == under(io.MouseClickedPos[0].x)) {
      pick = i;  // the one it went down on, if it is still there: sliding off cancels
    }
  }
  if (t.focused) {
    ImGui::SetKeyOwner(ImGuiKey_LeftArrow, t.id);
    ImGui::SetKeyOwner(ImGuiKey_RightArrow, t.id);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, t.id)) pick = std::max(pick - 1, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, t.id)) pick = std::min(pick + 1, n - 1);
  }
  const bool changed = pick != *chosen && pick >= 0;
  if (changed) *chosen = pick;

  const float dim = enabled ? 1 : skin::kDimmed;
  fill(at, at.h, skin::faded(skin::kFill, dim));
  const float thumb = c.move(t.id, static_cast<float>(std::max(*chosen, 0)), 180);
  if (*chosen >= 0) {
    const float x0 = std::round(at.x + pad + thumb * seg), x1 = std::round(at.x + pad + (thumb + 1) * seg);
    fill({x0, at.y + pad, x1 - x0, at.h - 2 * pad}, at.h, skin::faded(skin::white(238), dim));
  }
  const int lit = t.hovered ? under(io.MousePos.x) : -1;
  for (int i = 0; i < n; i++) {
    const float on = *chosen < 0 ? 0 : 1 - std::min(std::fabs(thumb - static_cast<float>(i)), 1.f);
    const Colour words = skin::mix(i == lit ? skin::kText : skin::kText2, skin::kOnLight, on);
    const float x = std::round(at.x + pad + static_cast<float>(i) * seg),
                w = std::round(at.x + pad + static_cast<float>(i + 1) * seg) - x;
    if (i == lit && on < 0.5f) fill({x, at.y + pad, w, at.h - 2 * pad}, at.h, skin::white(16));
    text({x + dp(4), at.y, w - dp(8), at.h}, labels[static_cast<size_t>(i)], kPicker, skin::faded(words, dim),
         Align::Middle);
  }
  if (t.focused) focus_ring(at, at.h);
  return changed;
}

bool Page::choice(std::string_view title, std::string_view detail, float control_w,
                  const std::vector<std::string> &labels, int *chosen, bool enabled, float least_detail) {
  return segmented(title, lay_row(title, detail, control_w, kPickerHeight, enabled, least_detail).control, labels, chosen,
                   enabled);
}

Slid slider(std::string_view id, const Box &at, const Slide &r, float *value, bool enabled) {
  Core &c = core();
  Slid out;
  const Touch t = touch(id, at, enabled);
  const float edge = dp(9), span = r.max - r.min, run = std::max(at.w - 2 * edge, 1.f);
  const auto x_of = [&](float v) { return at.x + edge + (v - r.min) / span * run; };
  float v = std::clamp(*value, r.min, r.max);
  const float before = v;
  const ImGuiIO &io = ImGui::GetIO();
  // the keys and the wheel come in steps, and a click may be half of a double one: let go of once none has followed
  const auto let_go = [&](double after) { c.late[t.id] = c.now + after; };
  const float step = r.step > 0 ? r.step : span / 20;
  if (t.pressed && c.im->ActiveIdSource == ImGuiInputSource_Mouse) {
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) c.slider_reset = t.id;
    if (c.slider_reset == t.id) {
      v = r.standard;
    } else {
      v = r.min + std::clamp((io.MousePos.x - at.x - edge) / run, 0.f, 1.f) * span;
      if (std::fabs(v - r.standard) < span * 0.025f) v = r.standard;
      else if (r.whole > 0) v = std::min(r.min + std::round((v - r.min) / r.whole) * r.whole, r.max);
    }
    c.late.erase(t.id);
    c.slider_dragged = ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
    c.slider_held = c.wheel_on = t.id;
  } else if (c.slider_held == t.id) {
    c.slider_held = 0;
    if (c.slider_dragged || c.slider_reset == t.id) out.done = true;
    else let_go(0.35);
    c.slider_reset = 0;
  }
  if (t.focused) {
    ImGui::SetKeyOwner(ImGuiKey_LeftArrow, t.id);
    ImGui::SetKeyOwner(ImGuiKey_RightArrow, t.id);
    ImGui::SetKeyOwner(ImGuiKey_Home, t.id);
    ImGui::SetKeyOwner(ImGuiKey_End, t.id);
    float to = v;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, t.id)) to -= step;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, t.id)) to += step;
    if (ImGui::IsKeyPressed(ImGuiKey_Home, ImGuiInputFlags_None, t.id)) to = r.min;
    if (ImGui::IsKeyPressed(ImGuiKey_End, ImGuiInputFlags_None, t.id)) to = r.max;
    if (to != v) v = std::clamp(to, r.min, r.max), let_go(0.5);
  }
  // the wheel, from a press on it until the pointer leaves it. Else the page scrolls, however long the pointer has rested
  // there: it is that page that has brought the slider under it
  if (!t.hovered && !t.pressed && c.wheel_on == t.id) c.wheel_on = 0;
  if (c.wheel_on == t.id && io.MouseWheel != 0 && !c.wheel_used) {
    c.wheel_used = true;
    v = std::clamp(v + io.MouseWheel * step, r.min, r.max);
    let_go(0.5);
  }
  if (const auto it = c.late.find(t.id); it != c.late.end()) {
    if (c.now >= it->second) {
      c.late.erase(it);
      out.done = true;
    } else {
      c.want(it->second);
    }
  }
  out.changed = v != before;
  *value = v;

  const float dim = enabled ? 1 : skin::kDimmed, cy = at.cy(), thick = std::max(2.f, 2 * std::round(dp_exact(2)));
  const Box track{at.x + edge, std::round(cy - thick / 2), run, thick};
  fill(track, 3, skin::faded(skin::kFillStrong, dim));
  const float x = x_of(v), from = r.from_standard ? x_of(r.standard) : track.x;
  const float x0 = std::round(std::min(from, x)), x1 = std::round(std::max(from, x));
  if (x1 > x0) fill({x0, track.y, x1 - x0, track.h}, 3, skin::faded(skin::kAccent, dim));
  // the mark of the standard, clear of the thumb when the value is there
  dot(x_of(r.standard), cy + dp_exact(13), 3, skin::faded(skin::kText3, dim));
  const float radius = 8 + (t.hovered || t.pressed ? 1.f : 0.f);
  if (t.hovered || t.pressed) dot(x, cy, 2 * radius + (t.pressed ? 14.f : 10.f), skin::white(26));
  dot(x, cy, 2 * radius, enabled ? skin::white(255) : skin::rgba(120, 121, 123));
  if (t.focused) {
    const float d = dp_exact(radius);
    focus_ring(Box{x - d, cy - d, 2 * d, 2 * d}, radius);
  }
  return out;
}

Slid Page::slider(std::string_view title, std::string_view detail, const Slide &range, float *value, bool enabled) {
  return ui::slider(title, lay_row(title, detail, 210, kPickerHeight, enabled).control, range, value, enabled);
}

float pill_width(std::string_view words) { return std::ceil(text_width(words, kButton)) + 2 * dp(18); }

bool pill(std::string_view id, const Box &at, std::string_view words, bool enabled, Look look) {
  const Touch t = touch(id, at, enabled);
  if (look == Look::Strong) {
    const Colour c = t.pressed   ? skin::mix(skin::kAccent, skin::rgba(0, 0, 0), 0.18f)
                     : t.hovered ? skin::mix(skin::kAccent, skin::white(255), 0.2f)
                                 : skin::kAccent;
    fill(at, at.h, enabled ? c : skin::faded(c, skin::kDimmed));
  } else {
    fill(at, at.h,
         !enabled    ? skin::kFill
         : t.pressed ? skin::kFillPressed
         : t.hovered ? skin::kFillHover
                     : skin::kFill);
    outline(at, at.h, skin::kStroke);
  }
  const Colour on = look == Look::Strong ? skin::kOnLight : skin::kText;
  text(at.in(dp(12), 0), words, kButton,
       enabled                ? on
       : look == Look::Strong ? skin::alpha(on, 150)
                              : skin::kText3,
       Align::Middle);
  if (t.focused) focus_ring(at, at.h);
  return t.clicked;
}

bool Page::button(std::string_view title, std::string_view detail, std::string_view words, bool enabled, float least_w,
                  float least_detail) {
  // (its words may be greyed with the rest: what the row says then holds all the same)
  const float w = std::max(pill_width(words), least_w) / core().scale;
  Box at = lay_row(title, detail, w, kPillHeight, true, least_detail).control;
  at = at.right_part(std::min(at.w, pill_width(words)));
  return pill(title, at, words, enabled);
}

float Page::button_height(std::string_view title, std::string_view detail, std::string_view words) const {
  return line_height() + row_size(title, detail, pill_width(words) / core().scale, kPillHeight, 0).high;
}

bool text_button(std::string_view id, const Box &at, std::string_view words, Colour c, Align align) {
  const Touch t = touch(id, at);
  if (t.hovered || t.pressed) fill(at, 10, skin::white(t.pressed ? 34 : 18));
  if (t.hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  text(at.in(align == Align::Middle ? dp(8) : 0, 0), words, kPicker, c, align);
  if (t.focused) focus_ring(at.in(dp(2)), 8);
  return t.clicked;
}

Slid edge(std::string_view id, const Box &at, float *width, float least, float most) {
  Core &c = core();
  const Touch t = touch(id, at, true, false);
  Slid out;
  if (t.pressed) {
    if (ImGui::IsItemActivated()) c.edge_from = *width;
    const float to =
        std::clamp(c.edge_from + ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0).x / c.scale, least, most);
    out.changed = to != *width;
    *width = to;
  }
  out.done = ImGui::IsItemDeactivated();
  if (t.hovered || t.pressed) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    fill(at.middle(dp(2), at.h), 1, t.pressed ? skin::kAccent : skin::white(70));
  }
  return out;
}

bool channel_tile(std::string_view id, const Box &at, std::string_view name, std::string_view mhz, int signal,
                  bool chosen, Mark m) {
  const Touch t = touch(id, at);
  const float sel = core().move(t.id, chosen ? 1 : 0, 160);
  fill(at, skin::kTileRadius,
       skin::mix(t.pressed   ? skin::kFillPressed
                 : t.hovered ? skin::kFillHover
                             : skin::kFill,
                 skin::kLight, sel));
  outline(at, skin::kTileRadius, skin::mix(skin::kStroke, skin::white(0), sel));
  // the name over the frequency, with the bars at the right, or in a small tile with less around them
  const float side = dp(at.w < dp(78) ? 9 : 14);
  const bool small = at.h < dp(48);
  const Type big{small ? 16.f : 19.f, true}, low{skin::kSmallSize};
  const float mid = std::round(at.cy());
  text_at(at.x + side, mid + dp(1), name, big, skin::mix(skin::kText, skin::kOnLight, sel));
  // (the mark beside the name; in the smallest the bars are there, and it is over them)
  if (at.w < dp(64)) mark(at.right() - side - dp(5), at.y + dp(10), 9, m, sel);
  else
    mark(at.x + side + text_width(name, big) + dp(at.w < dp(78) ? 9 : 12), mid + dp(1) - dp_exact(big.size) * 0.36f,
         at.w < dp(78) ? 9 : 11, m, sel);
  text_at(at.x + side, mid + dp(small ? 14 : 17), mhz, low, skin::mix(skin::kText2, skin::rgba(16, 18, 22, 170), sel));
  // (in the smallest the bars are level with the name: the frequency takes all of its line)
  bars(at.right() - side + dp(1), mid + dp(at.w < dp(64) ? 1 : 8), at.w < dp(78) ? 2.4f : 3.2f, signal,
       skin::mix(skin::kAccent, skin::kAccentOnLight, sel),
       skin::mix(skin::kFillStrong, skin::rgba(0, 0, 0, 50), sel));
  if (t.focused) focus_ring(at, skin::kTileRadius);
  return t.clicked;
}

namespace {
constexpr Type kNote{12.5f};
}
float chip_width(std::string_view title, std::string_view note) {
  return std::ceil(text_width(title, kPicker)) + (note.empty() ? dp(52) : std::ceil(text_width(note, kNote)) + dp(36));
}

bool chip(std::string_view id, const Box &at, std::string_view title, int signal, std::string_view note, Colour edge) {
  const Touch t = touch(id, at);
  fill(at, at.h, t.pressed ? skin::kFillPressed : t.hovered ? skin::kFillHover : skin::kFill);
  outline(at, at.h, edge);
  text(at.from(dp(14)), title, kPicker, skin::kText);
  if (note.empty()) bars(at.right() - dp(14), at.cy() + dp(6), 2.6f, signal, skin::kAccent, skin::kFillStrong);
  else text(at.from(dp(14) + std::ceil(text_width(title, kPicker)) + dp(8)), note, kNote, skin::kText3);
  if (t.focused) focus_ring(at, at.h);
  return t.clicked;
}

bool rail_tab(std::string_view id, const Box &at, std::string_view title, bool chosen) {
  const Touch t = touch(id, at);
  if (chosen) fill(at, skin::kTabRadius, skin::kFillStrong);
  else if (t.hovered || t.pressed) fill(at, skin::kTabRadius, skin::white(t.pressed ? 28 : 14));
  text(at.in(dp(14), 0), title, {skin::kTitleSize, chosen}, chosen || t.hovered ? skin::kText : skin::kText2);
  if (t.focused) focus_ring(at.in(dp(3)), skin::kTabRadius - 3);
  return t.clicked;
}

// ------------------------------------------------------------------------------------------------ over the picture
namespace {
constexpr Type kOnPictureType{13, true};
constexpr float kOnPictureSpacing = 0.16f;
std::string capitals(std::string_view s) {
  std::string out(s);
  for (char &ch : out)
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
  return out;
}
Colour on_picture(const Touch &t) {
  return t.pressed ? skin::kOnPicturePressed : t.hovered ? skin::kOnPictureHover : skin::kOnPicture;
}
}  // namespace

float picture_button_width(std::string_view words) {
  return std::max(std::ceil(spaced_width(capitals(words), kOnPictureType, kOnPictureSpacing)) + 2 * dp(18), dp(104));
}

bool picture_button(std::string_view id, const Box &at, std::string_view words, bool enabled) {
  const Touch t = touch(id, at, enabled);
  fill(at, at.h, on_picture(t));
  outline(at, at.h, skin::kOnPictureStroke);
  spaced(at, capitals(words), kOnPictureType, enabled ? skin::white(255) : skin::kText3, kOnPictureSpacing,
         Align::Middle);
  if (t.focused) focus_ring(at, at.h);
  return t.clicked;
}

bool record_button(std::string_view id, const Box &at, RecordSign sign) {
  const Touch t = touch(id, at, sign != RecordSign::Saving);
  const float d = std::min({dp(40), at.w, at.h});
  const Box disc = at.middle(d, d);
  list()->AddCircleFilled(v2(disc.cx(), disc.cy()), d / 2, on_picture(t));
  list()->AddCircle(v2(disc.cx(), disc.cy()), d / 2, skin::kOnPictureStroke, 0, dp(1), ImDrawFlags_StrokeInside);
  if (sign == RecordSign::Record) {
    list()->AddCircleFilled(v2(disc.cx(), disc.cy()), d * 0.23f, skin::kError);
  } else {
    const float side = 2 * std::round(d * 0.19f);
    const Box square = disc.middle(side, side);
    list()->AddRectFilled(lo(square), hi(square), sign == RecordSign::Saving ? skin::kText3 : skin::kError,
                          std::max(1.f, std::round(d * 0.05f)));
  }
  if (t.focused) focus_ring(disc, disc.h);
  return t.clicked;
}

void icon(const Box &at, Icon which, Colour c) {
  const float cx = std::round(at.cx()), cy = std::round(at.cy()), wide = dp_exact(1.6f);
  const auto lines = [&](std::initializer_list<ImVec2> pts) {
    ImVec2 p[4];
    int n = 0;
    for (const ImVec2 &q : pts) p[n++] = v2(cx + dp_exact(q.x), cy + dp_exact(q.y));
    list()->AddPolyline(p, n, c, wide);
  };
  switch (which) {
    case Icon::FullScreen:
      for (float sx : {-1.f, 1.f})
        for (float sy : {-1.f, 1.f}) lines({v2(sx * 2, sy * 5), v2(sx * 5, sy * 5), v2(sx * 5, sy * 2)});
      break;
    case Icon::Window:
      for (float sx : {-1.f, 1.f})
        for (float sy : {-1.f, 1.f}) lines({v2(sx * 2, sy * 5), v2(sx * 2, sy * 2), v2(sx * 5, sy * 2)});
      break;
    case Icon::Close:
      lines({v2(-4.5f, -4.5f), v2(4.5f, 4.5f)});
      lines({v2(-4.5f, 4.5f), v2(4.5f, -4.5f)});
      break;
    case Icon::Left: lines({v2(2.5f, -5), v2(-2.5f, 0), v2(2.5f, 5)}); break;
    case Icon::Right: lines({v2(-2.5f, -5), v2(2.5f, 0), v2(-2.5f, 5)}); break;
    case Icon::Down: lines({v2(-5, -2.5f), v2(0, 2.5f), v2(5, -2.5f)}); break;
    case Icon::Up: lines({v2(-5, 2.5f), v2(0, -2.5f), v2(5, 2.5f)}); break;
  }
}

bool icon_button(std::string_view id, const Box &at, Icon which, bool over_picture) {
  const Touch t = touch(id, at);
  if (over_picture) {
    fill(at, at.h, on_picture(t));
    outline(at, at.h, skin::kOnPictureStroke);
  } else if (t.hovered || t.pressed) {
    fill(at, 9, skin::white(t.pressed ? 40 : 22));
  }
  icon(at, which, over_picture || t.hovered ? skin::white(255) : skin::kText2);
  if (t.focused) focus_ring(at, over_picture ? at.h : 9);
  return t.clicked;
}

// ------------------------------------------------------------------------------------------------ side by side
Flow::Flow(Page &page, float height, float gap) : _page(page), _height(height), _gap(gap), _x(0) {}

Box Flow::next(float width) {
  if (!_begun || (_x > 0 && _x + width > _line.w)) {
    if (_begun) _page.gap(_gap);
    _line = _page.take(_height);
    _begun = true;
    _x = 0;
  }
  const Box b{_line.x + _x, _line.y, std::min(width, _line.w), _line.h};
  _x += width + dp(_gap);
  return b;
}

}  // namespace kp::desk::ui
