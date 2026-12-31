// kp_adapter_ids_tests: every adapter the app opens, as its USB filter lists them
// (android/app/src/main/res/xml/device_filter.xml), is one wifi-sdr's open takes as an RTL8812BU (`kUsbAliases` in
// session.h, which patches/wifi-sdr-0001-playrx-stream.patch adds to) (ctest: "adapter_ids"). One missing from the
// alias table is let in by the app and then refused by the radio as "not the requested adapter". And one the web version's
// bulk-IN reader looks for (`ADAPTERS` in wifi-sdr's web/site/wsdr_bulkin.js, which the same patch adds to): one missing
// there is opened by the page, and then no stream comes of it.
#include <cstdio>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#include "session.h"

namespace {
std::string read(const char *path) {
  std::ifstream f(path);
  if (!f) std::printf("cannot read %s\n", path);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}

// The ids in the web reader's list: export const ADAPTERS = [[0x0bda, 0xb812], ...];
std::set<std::pair<int, int>> web_reader_ids() {
  const std::string js = read(FPVDROID_WEB_READER);
  const size_t at = js.find("ADAPTERS = [");
  if (at == std::string::npos) return {};
  const std::string list = js.substr(at, js.find("]];", at) + 1 - at);
  const std::regex id(R"re(\[(0x[0-9a-f]{4}), (0x[0-9a-f]{4})\])re");
  std::set<std::pair<int, int>> ids;
  for (std::sregex_iterator it(list.begin(), list.end(), id), end; it != end; ++it)
    ids.emplace(std::stoi((*it)[1], nullptr, 0), std::stoi((*it)[2], nullptr, 0));
  return ids;
}
}  // namespace

int main() {
  const std::string s = read(FPVDROID_DEVICE_FILTER);
  const std::set<std::pair<int, int>> web = web_reader_ids();
  const std::regex device(R"re(<usb-device\s+vendor-id="([^"]+)"\s+product-id="([^"]+)")re");
  int listed = 0, refused = 0, unread = 0;
  for (std::sregex_iterator it(s.begin(), s.end(), device), end; it != end; ++it, ++listed) {
    const int vid = std::stoi((*it)[1], nullptr, 0), pid = std::stoi((*it)[2], nullptr, 0);  // decimal or 0x
    if (wsdr::realtek_pid(vid, pid) != wsdr::kPid8812bu) {
      refused++;
      std::printf("%04x:%04x is in the app's USB filter but not an RTL8812BU to wifi-sdr (kUsbAliases)\n", vid, pid);
    }
    if (!web.count({vid, pid})) {
      unread++;
      std::printf("%04x:%04x is in the app's USB filter but not in the web reader's list (wsdr_bulkin.js)\n", vid, pid);
    }
  }
  std::printf("adapter ids: %d in the USB filter, %d refused by wifi-sdr, %d not read on the web\n", listed, refused,
              unread);
  return listed > 0 && refused == 0 && unread == 0 ? 0 : 1;
}
