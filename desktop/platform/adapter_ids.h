// fpvDROID desktop: the adapters the app opens, by their USB ids. The same six as the Android app's USB filter
// (android/app/src/main/res/xml/device_filter.xml), wifi-sdr's open (kUsbAliases in session.h), the Windows driver's
// INF (driver/fpvdroid_winusb.inf), the Linux rule (linux/70-fpvdroid.rules) and the web version (web/site/app.js): the
// platform tests hold them against each other.
#pragma once

namespace kp::desk {

struct AdapterId {
  int vid, pid;
};
inline constexpr AdapterId kAdapterIds[] = {
    {0x0bda, 0xb812},  // Realtek RTL8812BU
    {0x2357, 0x0115},  // TP-Link Archer T4U v3
    {0x2357, 0x0116},  // TP-Link Archer T5U Plus
    {0x2357, 0x012d},  // TP-Link Archer T3U
    {0x2357, 0x0138},  // TP-Link Archer T3U Plus
    {0x0411, 0x03d0},  // BUFFALO WI-U3-866DHP
    {0x0b05, 0x19aa},  // ASUS USB-AC58
};
inline bool known_adapter(int vid, int pid) {
  for (const AdapterId &a : kAdapterIds)
    if (a.vid == vid && a.pid == pid) return true;
  return false;
}

}  // namespace kp::desk
