// The session thread requests OpenXR performance levels after xrEndFrame and releases them when the session
// stops. A thermal notification can withdraw the request. The runtime controls the actual clock rates.
#pragma once
#include <initializer_list>
#include <openxr/openxr.h>

struct VideoPerformance {
  PFN_xrPerfSettingsSetPerformanceLevelEXT set{};
  unsigned warm = 0, high = 0, refused = 0;
  bool requested = false;

  static constexpr unsigned cpu = 1, gpu = 2;
  void thermal(XrPerfSettingsDomainEXT domain, XrPerfSettingsNotificationLevelEXT level) {
    const unsigned bit = domain == XR_PERF_SETTINGS_DOMAIN_CPU_EXT ? cpu : gpu;
    if (level == XR_PERF_SETTINGS_NOTIF_LEVEL_NORMAL_EXT)
      warm &= ~bit;
    else
      warm |= bit;
  }

  void update(XrSession session, bool active) {
    const bool want = active && !warm;
    if (!set || want == requested) return;
    requested = want;
    const auto level = want ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT;
    for (auto domain : {XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_DOMAIN_GPU_EXT}) {
      const unsigned bit = domain == XR_PERF_SETTINGS_DOMAIN_CPU_EXT ? cpu : gpu;
      if (want ? (refused & bit) : !(high & bit)) continue;
      const auto result = set(session, domain, level);
      if (XR_SUCCEEDED(result)) {
        if (want)
          high |= bit;
        else
          high &= ~bit;
      } else {
        refused |= bit;
      }
    }
  }
};
