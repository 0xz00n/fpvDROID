// What each system does its own way (platform/platform.h), tried on the system the test runs on. Nothing on the USB bus
// is opened. FPVDROID_TEST_NET=1: a page is fetched from the web too, and the PC is taken to be on a network.
#if defined(_WIN32)  // (first: libusb.h brings in windows.h, which else has the old winsock)
#include <winsock2.h>

#include <windows.h>

#include <timeapi.h>
#include <tlhelp32.h>
#undef NEAR
#endif

#include <libusb.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

#include "checks.h"
#include "platform/adapter_ids.h"
#include "platform/bus.h"
#include "platform/platform.h"
#include "platform/program_name.h"

#if defined(_WIN32)
#include "driver/devices.h"
#include "platform/adapters_win.h"
#elif defined(__linux__)
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/platform_linux.h"
#endif

using namespace kp::desk;
namespace fs = std::filesystem;

namespace {

fs::path path_of(const std::string &utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

void places() {
  std::set<std::string> all;
  for (const std::string &p : {config_folder(), videos_folder(), downloads_folder()}) {
    CHECK(!p.empty() && p.back() != '/' && p.back() != '\\');
    CHECK(fs::is_directory(path_of(p)));
    all.insert(p);
  }
  SAME(all.size(), 3u);
  CHECK(config_folder().ends_with("fpvDROID"));
  CHECK(log_file().starts_with(config_folder()));

  const std::optional<int64_t> here = free_bytes(downloads_folder());
  CHECK(here && *here > 0);
  // A folder that is not made yet: what its disk has
  const std::optional<int64_t> to_come = free_bytes(downloads_folder() + "/not there/nor this");
  CHECK(to_come && std::llabs(*to_come - *here) < (int64_t{4} << 30));
  CHECK(!free_bytes("") || *free_bytes("") >= 0);

  // Neither a program nor anything but a web page is ever opened
  CHECK(!open_folder(downloads_folder() + "/not there"));
  CHECK(!open_folder(""));
  for (const char *u : {"", "http://example.com", "file:///etc/passwd", "calc.exe", " https://example.com"}) {
    CHECK(!open_url(u));
    SAME(https_get(u, 1000), std::string());
  }
}

void system_said() {
  const std::string line = system_line();
  std::printf("  %s\n", line.c_str());
  CHECK(line.find(", ") != std::string::npos && line.find('\n') == std::string::npos);
}

void web() {
  const auto t0 = std::chrono::steady_clock::now();
  SAME(https_get("https://fpvdroid.invalid/", 3000), std::string());  // (a name that never is)
  CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(20));
  if (!std::getenv("FPVDROID_TEST_NET")) return;
  const std::string page = https_get("https://example.com/", 10000);
  CHECK(page.find("Example Domain") != std::string::npos);
  CHECK(!https_get("https://github.com/robots.txt", 10000).empty());
  SAME(https_get("https://github.com/fpvdroid-no-such-page-404/x", 10000), std::string());  // no page is no answer
}

void bus() {
  const std::vector<Adapter> all = list_adapters();
  std::set<std::string> keys;
  for (const Adapter &a : all) {
    std::printf("  adapter %04x:%04x at %s, speed %d, driver \"%s\", access %d\n", a.vid, a.pid, a.key().c_str(),
                a.speed, a.driver.c_str(), static_cast<int>(a.access));
    CHECK(known_adapter(a.vid, a.pid) && a.bus > 0 && !a.port.empty() && a.speed >= LIBUSB_SPEED_HIGH);
    keys.insert(a.key());
  }
  SAME(keys.size(), all.size());
  CHECK(list_adapters() == all);

  // The watch ends when it is let go of, soon, and says nothing by itself
  std::atomic<int> said{0};
  const auto t0 = std::chrono::steady_clock::now();
  std::unique_ptr<BusWatch> w = watch_bus([&] { said++; });
  std::printf("  watch: %s\n", w ? "yes" : "this system does not tell");
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  w.reset();
  CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2));
#if defined(_WIN32)
  CHECK(w == nullptr && libusb_has_capability(LIBUSB_CAP_HAS_HOTPLUG));  // (what the app does not have to poll for)
#endif
}

#if defined(_WIN32)

// find_access tells one device of the PC from another by libusb's bus and port. Tried on whatever is plugged in: each
// device libusb lists is to be the one Plug and Play has in that place.
void places_on_the_bus() {
  libusb_context *ctx = nullptr;
  CHECK(libusb_init_context(&ctx, nullptr, 0) == 0);
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  int tried = 0;
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor d{};
    uint8_t ports[8];
    const int depth = libusb_get_port_numbers(list[i], ports, sizeof ports);
    if (libusb_get_device_descriptor(list[i], &d) != 0 || depth <= 0) continue;  // (a root hub)
    std::string port;
    for (int k = 0; k < depth; k++) port += (k ? "." : "") + std::to_string(ports[k]);
    int found = 0;
    for (const driver::Device &p : driver::devices({d.idVendor, d.idProduct}, false))
      if (p.bus == libusb_get_bus_number(list[i]) && p.port == port) found++;
    tried++;
    if (found != 1)
      std::printf("  %04x:%04x at %d:%s\n", d.idVendor, d.idProduct, libusb_get_bus_number(list[i]), port.c_str());
    SAME(found, 1);
  }
  std::printf("  %d devices on the bus, each found by its place\n", tried);
  libusb_free_device_list(list, 1);
  libusb_exit(ctx);
}

// This program once more, with that file or device open until it is let go of ("--hold"), or waiting to read from it, too
// ("--wait")
class Holding {
public:
  Holding(const char *self, const std::wstring &what, const wchar_t *how = L"--hold") {
    SECURITY_ATTRIBUTES inherited{sizeof inherited, nullptr, TRUE};
    HANDLE in = nullptr, out = nullptr;
    CreatePipe(&in, &out, &inherited, 0);
    std::wstring line = L"\"" + fs::path(self).wstring() + L"\" " + how + L" \"" + what + L"\"";
    STARTUPINFOW s{};
    s.cb = sizeof s, s.dwFlags = STARTF_USESTDHANDLES, s.hStdOutput = out;
    CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &s, &_p));
    CloseHandle(out);
    char said = 0;
    DWORD n = 0;
    CHECK(ReadFile(in, &said, 1, &n, nullptr) && said == 'h');  // it has it
    CloseHandle(in);
  }
  ~Holding() {
    TerminateProcess(_p.hProcess, 0);
    WaitForSingleObject(_p.hProcess, 5000);
    CloseHandle(_p.hProcess), CloseHandle(_p.hThread);
  }
  DWORD pid() const { return _p.dwProcessId; }

private:
  PROCESS_INFORMATION _p{};
};

// The game controllers, keypads and so on (HID) that any program may open
std::vector<std::wstring> hid_devices() {
  GUID hid = {0x4d1e55b2, 0xf16f, 0x11cf, {0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};
  ULONG chars = 0;
  std::vector<std::wstring> all;
  constexpr ULONG kThere = CM_GET_DEVICE_INTERFACE_LIST_PRESENT;
  if (CM_Get_Device_Interface_List_SizeW(&chars, &hid, nullptr, kThere) != CR_SUCCESS) return all;
  std::vector<wchar_t> list(chars + 1);
  if (CM_Get_Device_Interface_ListW(&hid, nullptr, list.data(), chars, kThere) != CR_SUCCESS) return all;
  for (const wchar_t *path = list.data(); *path; path += wcslen(path) + 1) {
    const HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                 OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) continue;
    CloseHandle(h);
    all.push_back(path);
  }
  return all;
}

std::wstring object_of(const std::wstring &interface_path) {
  static const DEVPROPKEY kInstance = {{0x78c34fc8, 0x104a, 0x4aca, {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}}, 256};
  wchar_t id[MAX_DEVICE_ID_LEN];
  DEVPROPTYPE type = 0;
  ULONG size = sizeof id;
  driver::Device d;
  if (CM_Get_Device_Interface_PropertyW(interface_path.c_str(), &kInstance, &type, reinterpret_cast<BYTE *>(id), &size, 0) !=
          CR_SUCCESS ||
      CM_Locate_DevNodeW(&d.node, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
    return {};
  return driver::object_name(d);
}

// (in time, as the app asks it: a search that hangs is to fail here, and not to keep the test waiting for ever)
std::string who_in_time(const std::wstring &object) {
  return answer_in_time([object] { return std::to_string(who_has_open(object)); });
}

// A file that a program waits to read from does not tell its name before that is over: with one in the way, a pipe or one of
// the PC's own devices, the holder is found all the same.
void a_program_that_waits_is_no_hindrance(const char *self, const std::wstring &object, const std::wstring &path) {
  std::vector<std::wstring> files = hid_devices();
  if (files.size() > 4) files.resize(4);
  std::printf("  beside programs that wait at a pipe and at %zu HID devices\n", files.size());
  files.push_back(L"\\\\.\\pipe\\fpvdroid-test-" + std::to_wstring(GetCurrentProcessId()));
  for (const std::wstring &f : files) {
    const Holding waits(self, f, L"--wait"), holds(self, path);
    SAME(who_in_time(object), std::to_string(holds.pid()));
  }
}

// An adapter may have a name of Windows' making ("\Device\0000012a"), as those devices have: then they are looked at.
void a_name_by_windows_is_found_too(const char *self) {
  for (const std::wstring &path : hid_devices()) {
    const std::wstring object = object_of(path);
    if (object.empty() || who_in_time(object) != "0") continue;  // (some program has it, or keeps the search waiting)
    const Holding h(self, path);
    SAME(who_in_time(object), std::to_string(h.pid()));
    std::printf("  found by a name of Windows' making: %ls\n", object.c_str());
    return;
  }
}

void an_answer_that_takes_too_long_is_none() {
  using namespace std::chrono_literals;
  const auto t0 = std::chrono::steady_clock::now();
  std::atomic<bool> over{false};
  SAME(answer_in_time([] { return std::string("at once"); }), std::string("at once"));
  SAME(answer_in_time([&] {
         while (!over) std::this_thread::sleep_for(5ms);
         return std::string("late");
       }),
       std::string());
  CHECK(std::chrono::steady_clock::now() - t0 >= 400ms);
  const auto t1 = std::chrono::steady_clock::now();
  SAME(answer_in_time([] { return std::string("beside it"); }), std::string());  // not asked while that goes on
  CHECK(std::chrono::steady_clock::now() - t1 < 400ms);
  over = true;
  std::string later;  // ... and as before once it is over
  for (int i = 0; i < 200 && later.empty(); i++) {
    std::this_thread::sleep_for(10ms);
    later = answer_in_time([] { return std::string("after it"); });
  }
  SAME(later, std::string("after it"));
}

// In place of an adapter a device that every Windows has, that any program may open, and that is of the kind WinUSB's is: the
// first of these that no other program has open (the Explorer has the last).
void who_has_it(const char *self) {
  int tried = 0;
  for (const std::wstring name : {L"ahcache", L"WindowsTrustedRT", L"WMIDataDevice"}) {
    const std::wstring object = L"\\Device\\" + name;
    if (tried > 0 || who_in_time(object) != "0") continue;
    tried++;
    {
      const std::wstring path = L"\\\\.\\" + name;
      a_program_that_waits_is_no_hindrance(self, object, path);
      const Holding h(self, path);
      const auto t0 = std::chrono::steady_clock::now();
      SAME(who_in_time(object), std::to_string(h.pid()));
      std::printf("  who has it: %.0f ms\n",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      SAME(program_name(h.pid()), std::string("desk_platform_tests"));  // (it has no FileDescription)
      SAME(who_in_time(object.substr(0, object.size() - 1)), std::string("0"));  // (another's name, which this one begins with)
    }
    SAME(who_in_time(object), std::string("0"));
  }
  SAME(tried, 1);
  SAME(who_in_time(L""), std::string("0"));
  // the adapters that are plugged in, and one that is not: only looked up
  for (const Adapter &a : list_adapters()) {
    const auto t0 = std::chrono::steady_clock::now();
    const std::string who = who_has(a);
    std::printf("  %s: open in \"%s\", %.0f ms\n", a.key().c_str(), who.c_str(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
  Adapter none;
  none.bus = 99, none.port = "9", none.vid = 0x0bda, none.pid = 0xb812;
  SAME(who_has(none), std::string());
}

void process() {
  PROCESS_POWER_THROTTLING_STATE p{};
  p.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  CHECK(GetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &p, sizeof p));
  CHECK(p.ControlMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED);
  SAME(p.StateMask, ULONG{0});
  // Nor may Windows ignore how short its waits are to be. (Before Windows 11 there is no such setting, for the test either.)
  if (!(p.ControlMask & PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION)) {
    p.ControlMask |= PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    CHECK(!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &p, sizeof p));
  }
  // Waits of 1 ms are asked for, once: Windows takes back what was asked for and no more (not documented; Windows 11 does).
  // Their length is no test: GitHub's Windows Server 2025 has ticks of 15.6 ms most of the time, whoever asks.
  SAME(timeEndPeriod(1), MMRESULT{TIMERR_NOERROR});
  SAME(timeEndPeriod(1), MMRESULT{TIMERR_NOCANDO});
  timeBeginPeriod(1);
  std::thread([] {
    present_thread_starts();
    const int now = GetThreadPriority(GetCurrentThread());
    std::printf("  render thread: priority %d\n", now);
  }).join();
}

// Once that is asked for, a DLL that lies beside the program is not taken from there
void dlls() {
  wchar_t system[MAX_PATH];
  CHECK(GetSystemDirectoryW(system, ARRAYSIZE(system)));
  const fs::path beside = own_folder() + L"fpvdroid_beside_test.dll";
  fs::copy_file(fs::path(system) / L"version.dll", beside, fs::copy_options::overwrite_existing);
  const HMODULE taken = LoadLibraryW(beside.filename().c_str());
  CHECK(!taken);
  if (taken) FreeLibrary(taken);
  fs::remove(beside);
}

#elif defined(__linux__)

void write(const fs::path &path, const std::string &text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << text;
}

void user_folders() {
  const std::string text =
      "# a comment\nXDG_DESKTOP_DIR=\"$HOME/Desktop\"\nXDG_VIDEOS_DIR=\"$HOME/My \\\"Videos\\\"/\"\n"
      "  XDG_DOWNLOAD_DIR=\"/data/dl\"\nXDG_MUSIC_DIR=\"$HOME\"\nXDG_PICTURES_DIR=\"pics\"\n";
  SAME(user_dir(text, "XDG_VIDEOS_DIR", "/home/a"), std::string("/home/a/My \"Videos\""));
  SAME(user_dir(text, "XDG_DOWNLOAD_DIR", "/home/a"), std::string("/data/dl"));
  SAME(user_dir(text, "XDG_MUSIC_DIR", "/home/a"), std::string());     // turned off
  SAME(user_dir(text, "XDG_PICTURES_DIR", "/home/a"), std::string());  // a relative one is none
  SAME(user_dir(text, "XDG_VIDEOS", "/home/a"), std::string());
}

void children() {
  ChildRun r = run_child({"/bin/sh", "-c", "echo out; echo err >&2; exit 3"}, 5000);
  CHECK(r.started && r.ended);
  SAME(r.code, 3);
  SAME(r.out, std::string("out\n"));
  SAME(r.err, std::string("err\n"));
  // More than a pipe holds, whole; and the arguments are nobody's shell's
  r = run_child({"/usr/bin/head", "-c", "3000000", "/dev/zero"}, 5000);
  SAME(r.out.size(), 3000000u);
  r = run_child({"/bin/echo", "$HOME; `id`"}, 5000);
  SAME(r.out, std::string("$HOME; `id`\n"));
  CHECK(!run_child({"/no/such/program"}, 1000).started);
  const auto t0 = std::chrono::steady_clock::now();
  r = run_child({"/bin/sleep", "20"}, 300);
  CHECK(r.started && !r.ended);
  // One that leaves something running behind it has ended all the same
  r = run_child({"/bin/sh", "-c", "sleep 20 & echo x"}, 5000);
  CHECK(r.ended);
  SAME(r.out, std::string("x\n"));
  CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(4));
}

// The kernel's files on an adapter, made up
void access_by_sysfs() {
  const fs::path root = fs::temp_directory_path() / ("fpvdroid-access-test-" + std::to_string(getpid()));
  const fs::path device = root / "sys/bus/usb/devices/2-1.4", face = device / "2-1.4:1.0",
                 node = root / "dev/bus/usb/002/017";
  write(device / "devnum", "17\n");
  fs::create_directories(face);
  write(node, "");
  const auto look = [&] {
    Adapter a;
    a.bus = 2;
    a.port = "1.4";
    std::vector<Adapter> v{a};
    find_access(v, (root / "sys").string(), (root / "dev").string());
    return v[0];
  };
  const auto driver = [&](const char *name) {
    fs::remove(face / "driver");
    fs::create_directories(root / "sys/bus/usb/drivers" / name);
    fs::create_directory_symlink(root / "sys/bus/usb/drivers" / name, face / "driver");
  };
  SAME(look().access, Adapter::Access::Ok);
  if (geteuid() != 0) {  // (root may do everything)
    chmod(node.c_str(), 0444);
    SAME(look().access, Adapter::Access::Denied);  // to read is not enough
    chmod(node.c_str(), 0600);
  }
  driver("rtw88_8822bu");
  SAME(look().access, Adapter::Access::WrongDriver);
  SAME(look().driver, std::string("rtw88_8822bu"));
  driver("usbfs");
  SAME(look().access, Adapter::Access::Busy);
  const int fd = open(node.c_str(), O_RDWR);  // as while the app itself receives with it
  SAME(look().access, Adapter::Access::Ok);
  close(fd);
  fs::remove_all(device);  // unplugged meanwhile: no crash, and nothing to open
  SAME(look().access, Adapter::Access::Denied);
  fs::remove_all(root);
}

// A file in place of an adapter's node, which another program has open
void who_has_it(const char *self) {
  const fs::path root = fs::temp_directory_path() / ("fpvdroid-who-test-" + std::to_string(getpid())),
                 node = root / "dev/bus/usb/002/017";
  write(root / "sys/bus/usb/devices/2-1.4/devnum", "17\n");
  write(node, "");
  Adapter a;
  a.bus = 2, a.port = "1.4";
  const auto who = [&] { return who_has(a, (root / "sys").string(), (root / "dev").string()); };
  SAME(who(), std::string());
  const int own = open(node.c_str(), O_RDWR);  // (this program is not another)
  SAME(who(), std::string());
  close(own);
  int said[2];
  CHECK(pipe(said) == 0);
  const pid_t child = fork();
  if (child == 0) {
    dup2(said[1], 1);
    execl(self, self, "--hold", node.c_str(), nullptr);
    _exit(1);
  }
  close(said[1]);
  char h = 0;
  CHECK(read(said[0], &h, 1) == 1 && h == 'h');
  const auto t0 = std::chrono::steady_clock::now();
  SAME(who(), std::string("desk_platform_tests"));
  std::printf("  who has it: %.0f ms\n",
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  kill(child, SIGKILL);
  for (int i = 0; i < 100 && !who().empty(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  SAME(who(), std::string());
  close(said[0]);
  fs::remove_all(root);
}

void process() {
  std::thread([] {
    present_thread_starts();
    std::printf("  render thread: nice %d\n", getpriority(PRIO_PROCESS, static_cast<id_t>(gettid())));
  }).join();
}

#else
void process() {}
#endif

// This program once more, in a process of its own that keeps its log in that folder: its exit code.
unsigned run_logged(const char *self, const fs::path &folder, const char *what) {
#if defined(_WIN32)
  SetEnvironmentVariableW(L"FPVDROID_CONFIG", (folder / "fpvDROID").c_str());
  SetEnvironmentVariableW(L"FPVDROID_LOG", nullptr);
  std::string line = "\"" + std::string(self) + "\" --log " + what;
  STARTUPINFOA s{};
  s.cb = sizeof s;
  PROCESS_INFORMATION p{};
  if (!CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &s, &p))
    return ~0u;
  DWORD code = ~0u;
  if (WaitForSingleObject(p.hProcess, 20000) == WAIT_OBJECT_0) GetExitCodeProcess(p.hProcess, &code);
  CloseHandle(p.hProcess);
  CloseHandle(p.hThread);
  return code;
#elif defined(__linux__)
  const ChildRun r =
      run_child({"/usr/bin/env", "XDG_CONFIG_HOME=" + folder.string(), "FPVDROID_LOG=", self, "--log", what}, 20000);
  SAME(r.err, std::string());  // (all of it is in the log)
  return static_cast<unsigned>(r.code);
#else
  (void)self, (void)folder, (void)what;
  return 0;
#endif
}

// The log is a file from the start, the last run's is kept, and a crash says what and where.
void log_and_crash(const char *self) {
#if defined(_WIN32) || defined(__linux__)
  const fs::path folder = fs::temp_directory_path() / "fpvdroid-log-test";
  const auto log = [&](const char *name) {
    std::ifstream f(folder / "fpvDROID" / name, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), {});
  };
  const auto has = [](const std::string &text, const char *what) { return text.find(what) != std::string::npos; };
  remove_folder(folder);
  fs::create_directories(folder);
  SAME(run_logged(self, folder, "first"), 0u);
  CHECK(has(log("fpvdroid.log"), "says first") && log("fpvdroid.log.1").empty());
  SAME(run_logged(self, folder, "second"), 0u);
  CHECK(has(log("fpvdroid.log"), "says second") && has(log("fpvdroid.log.1"), "says first"));

  CHECK(run_logged(self, folder, "crash") != 0);
  const std::string crash = log("fpvdroid.log");
  CHECK(has(crash, "says crash") && has(crash, "desk_platform_tests"));
  CHECK(has(crash, "crash: signal 11") || has(crash, "crash: exception 0xc0000005 at desk_platform_tests.exe+0x"));
  for (const char *where : {"throw", "throw-in-a-thread"}) {
    CHECK(run_logged(self, folder, where) != 0);
    const std::string thrown = log("fpvdroid.log");
    CHECK(has(thrown, ": thrown"));
    CHECK(has(thrown, "crash: signal 6") || has(thrown, "crash: exception 0xe06d7363") || has(thrown, "crash: abort"));
    if (g_failed) std::fprintf(stderr, "---- %s\n%s", where, thrown.c_str());
  }
  if (g_failed) std::fprintf(stderr, "---- crash\n%s", crash.c_str());
#if defined(_WIN32)
  std::error_code ec;
  CHECK(fs::file_size(folder / "fpvDROID/fpvdroid.dmp", ec) > 10000 && !ec);
#endif
  remove_folder(folder);
#else
  (void)self, (void)run_logged;
#endif
}

[[gnu::noinline]] void end_badly(volatile int *nowhere) { *nowhere = 1; }

}  // namespace

#if defined(_WIN32)
// libusb's thread that every finished transfer comes through runs ahead of all others (platform/usb_thread.h): a newer
// libusb may start it in another way, and nothing else would tell.
static void libusb_hands_on_at_once() {
  const auto ahead = [] {
    int n = 0;
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 t{.dwSize = sizeof t};
    for (BOOL more = Thread32First(all, &t); more; more = Thread32Next(all, &t)) {
      if (t.th32OwnerProcessID != GetCurrentProcessId()) continue;
      const HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, t.th32ThreadID);
      if (h && GetThreadPriority(h) == THREAD_PRIORITY_TIME_CRITICAL) n++;
      if (h) CloseHandle(h);
    }
    CloseHandle(all);
    return n;
  };
  const int before = ahead();
  libusb_context *usb = nullptr;
  CHECK(libusb_init_context(&usb, nullptr, 0) == 0);
  CHECK(ahead() == before + 1);
  libusb_exit(usb);
  CHECK(ahead() == before);
}
#endif

int main(int argc, char **argv) {
  if (argc == 3 && std::string(argv[1]) == "--hold") {  // for who_has_it()
#if defined(_WIN32)
    const HANDLE h = CreateFileA(argv[2], GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    std::printf("%s", h != INVALID_HANDLE_VALUE ? "h" : "n");
#elif defined(__linux__)
    std::printf("%s", open(argv[2], O_RDWR) >= 0 ? "h" : "n");
#endif
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::seconds(20));
    return 0;
  }
#if defined(_WIN32)
  if (argc == 3 && std::string(argv[1]) == "--wait") {
    const std::string file = argv[2];
    HANDLE h = CreateFileA(argv[2], GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (file.find("\\pipe\\") != file.npos) {  // both of its ends
      h = CreateNamedPipeA(argv[2], PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 512, 512, 0, nullptr);
      CreateFileA(argv[2], GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    std::thread([h] {
      char part[4096];
      for (DWORD n = 0;;)
        if (!ReadFile(h, part, sizeof part, &n, nullptr)) Sleep(10);
    }).detach();
    Sleep(50);  // (it is in there by now)
    std::printf("%s", h != INVALID_HANDLE_VALUE ? "h" : "n");
    std::fflush(stdout);
    Sleep(20000);
    std::_Exit(0);
  }
#endif
  if (argc == 3 && std::string(argv[1]) == "--log") {
#if defined(_WIN32)
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);  // (nobody is to be shown this crash)
#endif
    process_starts();
    std::fprintf(stderr, "says %s\n", argv[2]);
    if (std::string(argv[2]) == "crash") end_badly(nullptr);
    if (std::string(argv[2]) == "throw") throw std::runtime_error("thrown");
    if (std::string(argv[2]) == "throw-in-a-thread") std::thread([] { throw std::runtime_error("thrown"); }).join();
    return 0;
  }
#if defined(_WIN32)
  _putenv_s("FPVDROID_LOG", "-");
#else
  setenv("FPVDROID_LOG", "-", 1);
#endif
#if defined(__linux__)
  signal(SIGCHLD, SIG_IGN);  // (as a program that started this one may have it: children() is to hear of its own)
#endif
  process_starts();
  places();
  system_said();
  web();
  bus();
#if defined(_WIN32)
  places_on_the_bus();
  an_answer_that_takes_too_long_is_none();
  who_has_it(argv[0]);
  a_name_by_windows_is_found_too(argv[0]);
  windows_dlls_only();
  dlls();
  libusb_hands_on_at_once();
#elif defined(__linux__)
  user_folders();
  children();
  access_by_sysfs();
  who_has_it(argv[0]);
#endif
  process();
  keep_screen_on(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  keep_screen_on(false);
  log_and_crash(argv[0]);
  return done("platform_tests");
}
