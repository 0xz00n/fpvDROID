// fpvDROID desktop: the menu's look, the Android app's (Widgets.kt Skin): white on dark panels, one accent colour; and what
// a phone has no need of: how a control looks under the mouse, and which has the keyboard. Lengths are in dp, sizes of
// text in sp: a pixel each on a screen at 100 %.
#pragma once
#include <cstdint>

namespace kp::desk::skin {

// R, G, B, A from the lowest byte up, the colour not multiplied by the alpha: Dear ImGui's ImU32
using Colour = uint32_t;

constexpr Colour rgba(int r, int g, int b, int a = 255) {
  return static_cast<Colour>(r) | static_cast<Colour>(g) << 8 | static_cast<Colour>(b) << 16 |
         static_cast<Colour>(a) << 24;
}
constexpr Colour white(int a) { return rgba(255, 255, 255, a); }
constexpr Colour alpha(Colour c, int a) { return (c & 0xffffffu) | static_cast<Colour>(a) << 24; }
constexpr Colour faded(Colour c, float by) {
  return alpha(c, static_cast<int>(static_cast<float>(c >> 24) * by + 0.5f));
}
// From a to b, channel by channel, by t (0..1)
constexpr Colour mix(Colour a, Colour b, float t) {
  if (t <= 0) return a;
  if (t >= 1) return b;
  Colour out = 0;
  for (int s = 0; s < 32; s += 8) {
    const float from = static_cast<float>(a >> s & 255), to = static_cast<float>(b >> s & 255);
    out |= static_cast<Colour>(from + (to - from) * t + 0.5f) << s;
  }
  return out;
}

inline constexpr Colour kAccent = rgba(61, 220, 180);
inline constexpr Colour kText = white(242);
inline constexpr Colour kText2 = white(194);  // what explains
inline constexpr Colour kText3 = white(150);  // what merely labels
inline constexpr Colour kFill = white(22);
inline constexpr Colour kFillStrong = white(40);
inline constexpr Colour kStroke = white(30);
inline constexpr Colour kLine = white(18);    // between two settings
inline constexpr Colour kPanel = rgba(20, 22, 26);
inline constexpr Colour kOnLight = rgba(16, 18, 22);  // text on a white control
inline constexpr Colour kLight = white(236);  // a chosen tile, a picker's thumb
inline constexpr Colour kWarn = rgba(255, 182, 72);
inline constexpr Colour kAccentOnLight = rgba(0, 150, 115), kWarnOnLight = rgba(200, 118, 0);  // on a white control
inline constexpr Colour kError = rgba(255, 112, 112);
inline constexpr Colour kWifi = rgba(150, 160, 255);  // a Wi-Fi network on the Spectrum tab
inline constexpr Colour kOnPicture = rgba(10, 12, 15, 150);  // the surface of a control over the live picture
inline constexpr Colour kOnPictureStroke = white(70);

// ---- the mouse and the keyboard ----
inline constexpr Colour kFillHover = white(33);         // kFill with the pointer on it
inline constexpr Colour kFillPressed = white(54);
inline constexpr Colour kOnPictureHover = rgba(36, 39, 44, 180);
inline constexpr Colour kOnPicturePressed = rgba(70, 72, 76, 190);
inline constexpr Colour kFocus = rgba(61, 220, 180, 235);  // the ring round the control the keyboard works
inline constexpr float kFocusWidth = 2, kFocusGap = 2;  // of it, and between it and the control
inline constexpr float kDimmed = 0.38f;                 // a control that does nothing now

// ---- shapes ----
inline constexpr float kPanelRadius = 22, kTileRadius = 14, kTabRadius = 13, kDialogRadius = 18;
inline constexpr float kPagePadX = 22, kPagePadY = 16;  // from a panel's edge to what is in it

// ---- text: how large, by what it is ----
inline constexpr float kTitleSize = 15, kDetailSize = 12.5f, kButtonSize = 14, kPickerSize = 13.5f, kSmallSize = 11.5f;

}  // namespace kp::desk::skin
