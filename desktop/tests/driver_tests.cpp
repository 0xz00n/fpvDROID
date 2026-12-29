// The adapter's set-up, as far as it can be tried without an administrator's rights and without an adapter. Windows:
// Windows reads the INF and ranks it as meant, the catalog and its signature are sound (all that is missing is that the
// PC trusts them), and the app hears what fpvdroid_driver.exe says. Linux: the set-up script, on a root folder of the
// test's own. Everywhere: the lists of adapters are one list. Run in desktop/ (ctest does).
//
// What it cannot try is to be done by hand after a change to driver/ or linux/. Windows, in a terminal opened "as
// administrator", with the adapter plugged into a USB 3 port:
//   1. fpvdroid_driver status     what it has now
//   2. fpvdroid_driver install    ends with "... WINUSB (oemNN.inf, fpvDROID)" and exit code 0 (echo %errorlevel%)
//   3. certlm.msc                 no "fpvDROID adapter set-up" under Trusted Root or Trusted Publishers
//   4. fpvDROID                   receives. Unplug the adapter and plug it into another port, and into a USB 2 one: it
//                                 receives again each time, and status still says fpvDROID's package
//   5. fpvdroid_driver install    again: the same oemNN.inf, no second one in status
//   6. fpvdroid_driver remove     status then names RtlWlanU, and Windows lists Wi-Fi networks through the adapter
//   7. connect it to a network, and install: refused, exit code 3, nothing changed
//   8. with the adapter unplugged: remove, install, and only then plug it in: status says WINUSB
//   9. from the app, the same by its two buttons; once with "No" to Windows' question
//  10. the installer: with the box ticked, with it unticked, and with "No" to Windows; with an adapter plugged in and with
//      none; over itself (no box). Then the Start menu's "Give the adapter back to Wi-Fi", and the uninstaller's question
// Linux, as an ordinary user with the adapter plugged in: the app's two buttons, with the right password and with the
// question closed; lsusb -t names no driver after the first, and the kernel's Wi-Fi driver after the second.
#if defined(_WIN32)  // (before checks.h, whose NEAR is a word of theirs too)
#include <winsock2.h>

#include "driver/install.h"

#include <initguid.h>
#include <devguid.h>
#include <mscat.h>
#include <ncrypt.h>
#include <setupapi.h>
#include <softpub.h>
#include <wintrust.h>
#undef NEAR
#endif

#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <string>
#include <utility>

#include "checks.h"
#include "platform/adapter_ids.h"

namespace fs = std::filesystem;

namespace {

std::string read(const fs::path &path) {
  std::ifstream f(path, std::ios::binary);
  std::string s((std::istreambuf_iterator<char>(f)), {});
  std::erase(s, '\r');  // (a checkout on Windows may have put them in)
  return s;
}

void write(const fs::path &path, const std::string &text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

using Ids = std::set<std::pair<int, int>>;

Ids ids_in(const std::string &text, const char *pattern) {
  Ids out;
  const std::regex re(pattern, std::regex::icase);
  for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it)
    out.emplace(std::stoi((*it)[1], nullptr, 16), std::stoi((*it)[2], nullptr, 16));
  return out;
}

// One missing from a list is an adapter that is seen and cannot be set up, or is set up and never seen.
void one_list_of_adapters() {
  Ids app;
  for (const auto &a : kp::desk::kAdapterIds) app.emplace(a.vid, a.pid);
  SAME(app.size(), 7u);
  CHECK(app == ids_in(read("../android/app/src/main/res/xml/device_filter.xml"),
                      R"re(vendor-id="0x([0-9a-f]{4})"\s+product-id="0x([0-9a-f]{4})")re"));
  CHECK(app ==
        ids_in(read("driver/fpvdroid_winusb.inf"), R"(WinUsb_Install,\s*USB\\VID_([0-9A-F]{4})&PID_([0-9A-F]{4})\n)"));
  CHECK(app == ids_in(read("../web/site/app.js"), R"(\[0x([0-9a-f]{4}), 0x([0-9a-f]{4})\],)"));
  const std::string rule = read("linux/70-fpvdroid.rules"), script = read("linux/fpvdroid-setup-adapter");
  CHECK(
      app ==
      ids_in(rule, R"re(ATTR\{idVendor\}=="([0-9a-f]{4})", ATTR\{idProduct\}=="([0-9a-f]{4})", TAG\+="uaccess"\n)re"));
  // The script has the two files in it, and the ids once more in its `case`
  CHECK(script.find("\n" + rule + "END\n") != std::string::npos);
  CHECK(script.find("\n" + read("linux/fpvdroid-blacklist.conf") + "END\n") != std::string::npos);
  const size_t at = script.find("0bda:b812 |");
  CHECK(at != std::string::npos);
  if (at != std::string::npos)
    CHECK(app == ids_in(script.substr(at, script.find(')', at) - at), R"(([0-9a-f]{4}):([0-9a-f]{4}))"));
}

}  // namespace

#if defined(_WIN32)

#include "app/text.h"
#include "platform/adapters_win.h"
#include "platform/platform.h"

using namespace kp::desk::driver;

namespace {

std::string field(HINF inf, const std::wstring &section, const wchar_t *key) {
  INFCONTEXT at;
  wchar_t text[256] = L"";
  if (!SetupFindFirstLineW(inf, section.c_str(), key, &at) ||
      !SetupGetStringFieldW(&at, 1, text, ARRAYSIZE(text), nullptr))
    return "(none)";
  return utf8(text);
}

// As Windows' own reader has it. A section misspelt is no error to it: the driver would be put in by halves.
void inf_is_whole(const std::wstring &path) {
  const HINF inf = SetupOpenInfFileW(path.c_str(), nullptr, INF_STYLE_WIN4, nullptr);
  CHECK(inf != INVALID_HANDLE_VALUE);
  if (inf == INVALID_HANDLE_VALUE) return;
  SAME(field(inf, L"Version", L"CatalogFile"), utf8(kCatalogName));
  int month = 0, day = 0, year = 0;
  SAME(std::sscanf(inf_version(path).c_str(), "%d/%d/%d", &month, &day, &year), 3);
  SYSTEMTIME now;
  GetLocalTime(&now);
  CHECK(year * 10000 + month * 100 + day <=
        now.wYear * 10000 + now.wMonth * 100 + now.wDay);  // (one to come is refused)
  INFCONTEXT at;
  wchar_t models[LINE_LEN] = L"";
  CHECK(SetupFindFirstLineW(inf, L"Manufacturer", nullptr, &at) &&
        SetupDiGetActualModelsSectionW(&at, nullptr, models, ARRAYSIZE(models), nullptr, nullptr));
  SAME(SetupGetLineCountW(inf, models), static_cast<LONG>(std::size(kp::desk::kAdapterIds)));
  for (LONG i = 0; i < SetupGetLineCountW(inf, models); i++) {
    wchar_t name[LINE_LEN] = L"", install[LINE_LEN] = L"", section[LINE_LEN] = L"";
    CHECK(SetupGetLineByIndexW(inf, models, i, &at) && SetupGetStringFieldW(&at, 0, name, ARRAYSIZE(name), nullptr) &&
          SetupGetStringFieldW(&at, 1, install, ARRAYSIZE(install), nullptr) &&
          SetupDiGetActualSectionToInstallW(inf, install, section, ARRAYSIZE(section), nullptr, nullptr));
    CHECK(name[0] && name[0] != L'%');  // (a string that is not there stands as %its name%)
    SAME(field(inf, section, L"FeatureScore"), std::string("0x80"));
    const HINF windows = SetupOpenInfFileW(L"winusb.inf", nullptr, INF_STYLE_WIN4, nullptr);
    CHECK(windows != INVALID_HANDLE_VALUE);
    for (const wchar_t *part : {L"", L".HW", L".Services"}) {
      SAME(field(inf, std::wstring(section) + part, L"Include"), std::string("winusb.inf"));
      const std::wstring needs = wide(field(inf, std::wstring(section) + part, L"Needs"));
      SAME(utf8(needs), "WINUSB.NT" + utf8(part));
      CHECK(SetupGetLineCountW(windows, needs.c_str()) >= 0);  // (WINUSB.NT.HW is there, and empty)
    }
    SetupCloseInfFile(windows);
    const std::string reg = field(inf, std::wstring(section) + L".HW", L"AddReg");
    CHECK(SetupFindFirstLineW(inf, wide(reg).c_str(), nullptr, &at));
    std::set<std::string> values;
    do {
      wchar_t value[64] = L"";
      SetupGetStringFieldW(&at, 3, value, ARRAYSIZE(value), nullptr);  // HKR,,the value's name,...
      values.insert(utf8(value));
    } while (SetupFindNextLine(&at, &at));
    CHECK(values.count("DeviceInterfaceGUIDs") && values.count("DeviceIdleEnabled") &&
          values.count("DefaultIdleState"));
  }
  SetupCloseInfFile(inf);
}

// Windows' own ranking of it against every driver this PC has for an adapter it once saw. Asking installs nothing.
void inf_comes_first(const std::wstring &path) {
  int asked = 0;
  for (const Device &d : adapters(true)) {
    const std::vector<Candidate> ours = candidates(d, path);
    SAME(ours.size(), 1u);
    if (ours.size() != 1) continue;
    asked++;
    // (the top byte is the signature's, and this INF has none yet)
    const DWORD rank = ours[0].rank & 0xffffff;
    SAME(rank >> 16, DWORD{0x80});
    CHECK(ours[0].cls == L"USBDevice");
    for (const Candidate &c : candidates(d)) {
      if (_stricmp(c.provider.c_str(), "fpvDROID") == 0) continue;
      std::printf("  0x%06lx before %s's %s, 0x%06lx\n", rank, c.provider.c_str(), c.inf.c_str(), c.rank & 0xffffff);
      CHECK(rank < (c.rank & 0xffffff));
    }
  }
  if (!asked) std::printf("  (this PC has seen no adapter: how Windows ranks the INF was not asked)\n");
}

// What Windows says of a driver package's signature: 0, or its reason
DWORD verdict(const std::wstring &inf) {
  SP_INF_SIGNER_INFO_W signer{};
  signer.cbSize = sizeof signer;
  return SetupVerifyInfFileW(inf.c_str(), nullptr, &signer) ? 0 : GetLastError();
}

// Whether the certificate is one to sign code with, to somebody who trusts it as a root: the PC's own stores are left
// out.
DWORD verdict_trusted(PCCERT_CONTEXT c) {
  const HCERTSTORE roots = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
  CertAddCertificateContextToStore(roots, c, CERT_STORE_ADD_ALWAYS, nullptr);
  CERT_CHAIN_ENGINE_CONFIG config{};
  config.cbSize = sizeof config;
  config.hExclusiveRoot = roots;
  config.dwExclusiveFlags = CERT_CHAIN_EXCLUSIVE_ENABLE_CA_FLAG;
  HCERTCHAINENGINE engine = nullptr;
  if (!CertCreateCertificateChainEngine(&config, &engine)) return GetLastError();
  char code_signing[] = szOID_PKIX_KP_CODE_SIGNING;
  LPSTR uses[] = {code_signing};
  CERT_CHAIN_PARA para{};
  para.cbSize = sizeof para;
  para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
  para.RequestedUsage.Usage = {1, uses};
  PCCERT_CHAIN_CONTEXT chain = nullptr;
  DWORD said = GetLastError();
  if (CertGetCertificateChain(engine, c, nullptr, nullptr, &para, CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, nullptr,
                              &chain)) {
    CERT_CHAIN_POLICY_PARA policy{};
    policy.cbSize = sizeof policy;
    CERT_CHAIN_POLICY_STATUS status{};
    status.cbSize = sizeof status;
    said = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_AUTHENTICODE, chain, &policy, &status) ? status.dwError
                                                                                                     : GetLastError();
    CertFreeCertificateChain(chain);
  }
  CertFreeCertificateChainEngine(engine);
  CertCloseStore(roots, 0);
  return said;
}

void package_is_sound(const std::string &inf_text) {
  const fs::path folder = fs::temp_directory_path() / ("fpvdroid-driver-test-" + std::to_string(GetCurrentProcessId()));
  fs::create_directories(folder);
  const std::wstring inf = folder / kInfName, catalog = folder / kCatalogName;
  try {
    write(inf, inf_text);
    make_catalog(folder.wstring());
    SAME(verdict(inf), static_cast<DWORD>(TRUST_E_NOSIGNATURE));
    const Certificate c = make_package(folder.wstring(), inf_text);
    // Signed, and wanting in nothing but this PC's trust
    SAME(verdict(inf), static_cast<DWORD>(CERT_E_UNTRUSTEDROOT));
    SAME(verdict_trusted(c.get()), DWORD{0});
    // The INF is in the catalog by its SHA-256
    const HANDLE h = CryptCATOpen(const_cast<LPWSTR>(catalog.c_str()), CRYPTCAT_OPEN_EXISTING, 0, 0, 0);
    CHECK(h != INVALID_HANDLE_VALUE && h);
    bool sha256 = false;
    for (CRYPTCATMEMBER *m = nullptr; (m = CryptCATEnumerateMember(h, m));)
      sha256 |= m->pIndirectData && !strcmp(m->pIndirectData->DigestAlgorithm.pszObjId, szOID_NIST_sha256);
    CryptCATClose(h);
    CHECK(sha256);
    // The key that signed it is nowhere to be found
    HCRYPTPROV_OR_NCRYPT_KEY_HANDLE key = 0;
    DWORD spec = 0;
    BOOL to_free = FALSE;
    CHECK(!CryptAcquireCertificatePrivateKey(c.get(), CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG | CRYPT_ACQUIRE_SILENT_FLAG,
                                             nullptr, &key, &spec, &to_free));
    // A word changed in the INF, and the signature is no longer its
    write(inf, inf_text + "; one line more\r\n");
    SAME(verdict(inf), static_cast<DWORD>(TRUST_E_NOSIGNATURE));
  } catch (const DriverError &e) {
    std::fprintf(stderr, "%s\n", e.what());
    CHECK(!"the package could be made");
  }
  remove_folder(folder);
}

Command asked(std::vector<const wchar_t *> argv, std::wstring *pipe = nullptr) {
  argv.insert(argv.begin(), L"fpvdroid_driver");
  const Request r = parse(static_cast<int>(argv.size()), argv.data());
  if (pipe) *pipe = r.pipe;
  return r.command;
}

void arguments() {
  std::wstring pipe;
  SAME(asked({L"install"}), Command::Install);
  SAME(asked({L"remove", L"--pipe", L"x"}, &pipe), Command::Remove);
  CHECK(pipe == L"x");
  SAME(asked({L"status"}), Command::Status);
  // Anything not understood does nothing at all
  for (const auto &a : std::vector<std::vector<const wchar_t *>>{{},
                                                                 {L"/?"},
                                                                 {L"Install"},
                                                                 {L"install", L"remove"},
                                                                 {L"install", L"now"},
                                                                 {L"--pipe", L"x"},
                                                                 {L"install", L"--pipe"}})
    SAME(asked(a), Command::Help);
}

// Started with the rights this test has: its manifest wants an administrator's, which "RunAsInvoker" has Windows
// overlook
HANDLE start_as(DWORD flags, const std::wstring &program, const std::wstring &arguments, DWORD *error) {
  SetEnvironmentVariableW(L"__COMPAT_LAYER", L"RunAsInvoker");
  std::wstring line = L"\"" + program + L"\" " + arguments;
  STARTUPINFOW s{};
  s.cb = sizeof s;
  PROCESS_INFORMATION p{};
  const BOOL ok = CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | flags,
                                 nullptr, nullptr, &s, &p);
  *error = ok ? 0 : GetLastError();
  SetEnvironmentVariableW(L"__COMPAT_LAYER", nullptr);
  if (ok) CloseHandle(p.hThread);
  return ok ? p.hProcess : nullptr;
}
HANDLE start_here(const std::wstring &program, const std::wstring &arguments, DWORD *error) {
  return start_as(0, program, arguments, error);
}

struct Loaded {
  DWORD code = 0;           // the program's exit code
  std::set<fs::path> dlls;  // every one it loaded, from its start to its end
};
// Run as a debugger does, which is told of each DLL and of the file it is in.
Loaded what_it_loads(const std::wstring &program, const wchar_t *arguments) {
  Loaded r;
  DWORD error = 0;
  const HANDLE process = start_as(DEBUG_ONLY_THIS_PROCESS, program, arguments, &error);
  CHECK(process);
  for (bool runs = process != nullptr; runs;) {
    DEBUG_EVENT e;
    if (!WaitForDebugEvent(&e, 60000)) {
      CHECK(!"the program ended");
      TerminateProcess(process, 1);
      break;
    }
    DWORD answer = DBG_CONTINUE;
    if (e.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT && e.u.LoadDll.hFile) {
      wchar_t path[1024];
      const DWORD n = GetFinalPathNameByHandleW(e.u.LoadDll.hFile, path, ARRAYSIZE(path), VOLUME_NAME_DOS);
      if (n && n < ARRAYSIZE(path)) r.dlls.insert(path);
      CloseHandle(e.u.LoadDll.hFile);
    } else if (e.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT) {
      if (e.u.CreateProcessInfo.hFile) CloseHandle(e.u.CreateProcessInfo.hFile);
    } else if (e.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) {
      if (e.u.Exception.ExceptionRecord.ExceptionCode != EXCEPTION_BREAKPOINT) answer = DBG_EXCEPTION_NOT_HANDLED;
    } else if (e.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) {
      r.code = e.u.ExitProcess.dwExitCode;
      runs = false;
    }
    ContinueDebugEvent(e.dwProcessId, e.dwThreadId, answer);
  }
  if (process) CloseHandle(process);
  return r;
}

// It has an administrator's rights in a folder that any program of the user's can put a file in: none of its DLLs may
// come from there. A copy of it is started with every DLL that it loads lying beside it.
void takes_no_dll_from_its_folder() {
  const std::wstring program = kp::desk::own_folder() + L"fpvdroid_driver.exe";
  if (!fs::exists(program)) return;  // (app_hears_the_program says so)
  const fs::path folder = fs::temp_directory_path() / ("fpvdroid-dll-test-" + std::to_string(GetCurrentProcessId()));
  fs::create_directories(folder);
  fs::copy_file(program, folder / "fpvdroid_driver.exe");
  const Loaded usual = what_it_loads(program, L"status");
  CHECK(usual.dlls.size() > 3);
  for (const fs::path &dll : usual.dlls) fs::copy_file(dll, folder / dll.filename(), fs::copy_options::skip_existing);
  const Loaded there = what_it_loads(folder / "fpvdroid_driver.exe", L"status");
  SAME(there.code, usual.code);
  for (const fs::path &dll : there.dlls) {
    if (!fs::equivalent(dll.parent_path(), folder)) continue;
    std::fprintf(stderr, "loaded from the program's own folder: %s\n", utf8(dll.filename()).c_str());
    CHECK(!"every DLL is Windows' own");
  }
  remove_folder(folder);
}

void app_hears_the_program() {
  using namespace kp::desk;
  if (!fs::exists(own_folder() + L"fpvdroid_driver.exe")) {
    std::printf("  (fpvdroid_driver.exe is not built: starting it was not tried)\n");
  } else {
    const HelperRun r = run_helper(L"status", start_here);
    CHECK(r.started && r.ended);
    std::string want;
    bool all = true;
    for (const Device &d : adapters(true)) {
      want += (want.empty() ? "" : "\n") + line_of(d);
      all &= !d.present || d.winusb();
    }
    SAME(r.words, want);
    SAME(r.code, static_cast<DWORD>(all ? kDone : kNotSetUp));
    const HelperRun wrong = run_helper(L"nothing", start_here);
    SAME(wrong.code, static_cast<DWORD>(kUsage));
    CHECK(!outcome(wrong).empty());
  }
  HelperRun r;
  r.error = ERROR_CANCELLED;  // the user said no
  SAME(outcome(r), tr(Txt::setup_refused));
  r.error = ERROR_FILE_NOT_FOUND;
  SAME(outcome(r), tr(Txt::setup_files_missing));
  r.started = true;
  SAME(outcome(r), tr(Txt::setup_too_long));
  r.ended = true;
  SAME(outcome(r), std::string());
  r.code = kRefused;
  r.words = "why";
  SAME(outcome(r), std::string("why"));
  r.code = kRestartNeeded;  // done, and still something for the user to do
  SAME(outcome(r), tr(Txt::setup_restart));

  // Of a removal, done but for a restart is done
  const auto back = [&](Exit code) {
    r.code = code;
    return given_back(r);
  };
  CHECK(back(kDone).failed.empty() && !back(kDone).restart && !back(kDone).others);
  CHECK(back(kRestartNeeded).failed.empty() && back(kRestartNeeded).restart);
  CHECK(back(kOthersLeft).failed.empty() && back(kOthersLeft).others);
  SAME(back(kFailed).failed, std::string("why"));
  r = {};
  r.error = ERROR_CANCELLED;
  SAME(given_back(r).failed, tr(Txt::setup_refused));
}

// What it says at the end, by what the adapters then have
void endings() {
  Device wifi, winusb, none;
  wifi.service = "RtlWlanU";
  winusb.service = "WINUSB";
  Device broken = winusb;
  broken.problem = 10;
  SAME(ended({winusb}, true, false).code, kDone);
  SAME(ended({wifi}, false, false).code, kDone);
  SAME(ended({}, true, false).code, kDone);
  SAME(ended({}, false, false).code, kDone);
  // One that went on as it was is a failure, which names it
  for (const Device &d : {wifi, none, broken}) SAME(ended({winusb, d}, true, false).code, kFailed);
  for (const Device &d : {winusb, none}) {
    const Outcome o = ended({wifi, d}, false, false);
    SAME(o.code, kFailed);
    CHECK(o.words.find(line_of(d)) != std::string::npos);
  }
  // ... but where Windows sees to it as it starts
  for (const bool to_winusb : {true, false}) {
    const Outcome o = ended({winusb, wifi}, to_winusb, true);
    SAME(o.code, kRestartNeeded);
    CHECK(o.words.ends_with("Restart the PC to finish."));
  }
  // Another program's package that is left is told of, where the adapters were given back
  const std::set<std::string> zadig = {"oem5.inf, libwdi"};
  SAME(with_others(ended({wifi}, false, false), {}).code, kDone);
  const Outcome left = with_others(ended({wifi}, false, false), zadig);
  SAME(left.code, kOthersLeft);
  CHECK(left.words.find("oem5.inf, libwdi") != std::string::npos);
  SAME(with_others(ended({winusb}, false, true), zadig).code, kRestartNeeded);
  SAME(with_others(ended({winusb}, false, false), zadig).code, kFailed);
}

// The app asks Windows' store for its packages (set_up_there), the installer for their folders (windows/fpvdroid.iss,
// DriverIsThere): the two have to agree. Seen on other programs' WinUSB packages, where this PC has any.
void installer_sees_what_the_app_does() {
  wchar_t windows[MAX_PATH];
  CHECK(GetSystemWindowsDirectoryW(windows, ARRAYSIZE(windows)));
  std::set<std::string> folders;  // "rtl8812bu_winusb.inf", of "rtl8812bu_winusb.inf_amd64_1138861d137de076"
  for (const auto &e : fs::directory_iterator(fs::path(windows) / "System32/DriverStore/FileRepository"))
    if (const std::string n = utf8(e.path().filename()); e.is_directory() && n.find("winusb.inf_") != n.npos)
      folders.insert(n.substr(0, n.find("_amd64_")));
  folders.erase("winusb.inf");  // (Windows' own is no oemNN.inf)
  for (const std::string &name : folders) {
    std::printf("  %s is in Windows' store\n", name.c_str());
    CHECK(!packages(wide(name)).empty());
  }
  SAME(kp::desk::set_up_there(), folders.count(utf8(kInfName)) > 0);
}

// An adapter the PC is on a network through is left alone. There is none here to try it on, so on what there is: every
// network card of the PC, of which one is connected if the PC is.
void networks() {
  int up = 0, cards = 0;
  const HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_NET, nullptr, nullptr, DIGCF_PRESENT);
  SP_DEVINFO_DATA dev{};
  dev.cbSize = sizeof dev;
  for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); i++) {
    Device d;
    d.node = dev.DevInst;
    d.present = true;
    d.name = "a card";
    cards++;
    if (!carries_network(d)) {
      SAME(refusal({d}), std::string());
      continue;
    }
    up++;
    CHECK(refusal({Device{}, d}).find("a card") != std::string::npos);
  }
  SetupDiDestroyDeviceInfoList(set);
  std::printf("  network cards: %d, connected: %d\n", cards, up);
  if (std::getenv("FPVDROID_TEST_NET")) CHECK(up > 0);
}

}  // namespace

int main() {
  one_list_of_adapters();
  const std::wstring inf = fs::absolute("driver/fpvdroid_winusb.inf").make_preferred().wstring();
  inf_is_whole(inf);
  inf_comes_first(inf);
  package_is_sound(read(inf));
  arguments();
  app_hears_the_program();
  endings();
  installer_sees_what_the_app_does();
  takes_no_dll_from_its_folder();
  networks();
  return done("driver_tests");
}

#elif defined(__linux__)

#include <unistd.h>

#include "app/text.h"
#include "platform/platform_linux.h"

using kp::desk::ChildRun;
using kp::desk::run_child;

namespace {

// A root folder with one adapter in it, held by the kernel's Wi-Fi driver, and a mouse
struct Root {
  fs::path path = fs::temp_directory_path() / ("fpvdroid-setup-test-" + std::to_string(getpid()));
  fs::path usb = path / "sys/bus/usb";
  Root() {
    device("2-1.4", "0bda", "b812", "rtw88_8822bu");
    device("1-2", "046d", "c077", "usbhid");
    write(usb / "drivers_probe", "");
    fs::create_directories(path / "sys/module/rtw88_8822bu");
  }
  ~Root() { fs::remove_all(path); }
  void device(const std::string &name, const char *vid, const char *pid, const char *driver) const {
    write(usb / "devices" / name / "idVendor", std::string(vid) + "\n");
    write(usb / "devices" / name / "idProduct", std::string(pid) + "\n");
    write(usb / "drivers" / driver / "unbind", "");
    const fs::path face = usb / "devices" / name / (name + ":1.0");
    const std::string kind = "usb:v" + std::string(vid) + "p" + pid;
    write(face / "modalias", kind + "\n");
    write(path / "drivers" / kind, std::string(driver) + "\n");  // (what modprobe -R would say of it)
    fs::create_directory_symlink(usb / "drivers" / driver, face / "driver");
  }
  ChildRun run(const std::string &verb) const {
    return run_child(
        {"/usr/bin/env", "FPVDROID_TEST_ROOT=" + path.string(), "/bin/sh", "linux/fpvdroid-setup-adapter", verb}, 5000);
  }
};

void script() {
  const Root r;
  const fs::path rule = r.path / "etc/udev/rules.d/70-fpvdroid.rules", list = r.path / "etc/modprobe.d/fpvdroid.conf";
  ChildRun run = r.run("status");
  SAME(run.code, 0);
  CHECK(run.out.find("2-1.4: held by rtw88_8822bu") != std::string::npos);
  CHECK(run.out.find("1-2:") == std::string::npos);

  // On the network through it: nothing is touched
  const fs::path net = r.usb / "devices/2-1.4/2-1.4:1.0/net/wlan0/operstate";
  write(net, "up\n");
  run = r.run("install");
  SAME(run.code, 1);
  CHECK(setup_outcome(run).find("wlan0") != std::string::npos);
  CHECK(!fs::exists(rule) && !fs::exists(list));
  SAME(read(r.usb / "drivers/rtw88_8822bu/unbind"), std::string());

  write(net, "down\n");
  run = r.run("install");
  SAME(run.code, 0);
  SAME(run.err, std::string());
  SAME(setup_outcome(run), std::string());
  SAME(read(rule), read("linux/70-fpvdroid.rules"));
  SAME(read(list), read("linux/fpvdroid-blacklist.conf"));
  CHECK(fs::status(rule).permissions() == fs::perms(0644));
  SAME(read(r.usb / "drivers/rtw88_8822bu/unbind"), std::string("2-1.4:1.0\n"));
  SAME(read(r.usb / "drivers/usbhid/unbind"), std::string());         // the mouse keeps its driver
  SAME(read(r.path / "modprobe"), std::string("-r rtw88_8822bu\n"));  // the one that is loaded, no other
  SAME(r.run("install").code, 0);                                     // again: the same
  SAME(read(rule), read("linux/70-fpvdroid.rules"));

  fs::remove(r.path / "modprobe");
  fs::remove(r.usb / "devices/2-1.4/2-1.4:1.0/driver");  // (as the kernel has it once it is taken from the driver)
  run = r.run("remove");
  SAME(run.code, 0);
  CHECK(!fs::exists(rule) && !fs::exists(list));
  // The driver is asked for by what the adapter is: by its name, one on the user's own blacklist would be loaded too
  SAME(read(r.path / "modprobe"), std::string("-qb usb:v0bdapb812\n"));
  SAME(read(r.usb / "drivers_probe"), std::string("2-1.4:1.0\n"));  // the kernel is asked for a driver again
  SAME(r.run("remove").code, 0);
  SAME(r.run("nonsense").code, 2);

  // Started without a file, as from an AppImage
  const std::vector<std::string> text = kp::desk::setup_command("linux/fpvdroid-setup-adapter", "status");
  SAME(text.size(), 5u);  // (this checkout is not root's)
  if (text.size() == 5) {
    std::vector<std::string> argv = {"/usr/bin/env", "FPVDROID_TEST_ROOT=" + r.path.string()};
    argv.insert(argv.end(), text.begin(), text.end());
    run = run_child(argv, 5000);
    SAME(run.code, 0);
    CHECK(run.out.find("2-1.4: no Wi-Fi driver has it") != std::string::npos);
  }
  CHECK(kp::desk::setup_command("linux/not-there", "status").empty());
  // A program that only root can have put there is started as it is
  const std::vector<std::string> file = kp::desk::setup_command("/usr/bin/env", "status");
  SAME(file.size(), 2u);
}

// A stick of another make with the same chip, which fpvDROID does not know: the drivers left alone are its own too
void another_make() {
  const Root r;
  const fs::path rule = r.path / "etc/udev/rules.d/70-fpvdroid.rules", list = r.path / "etc/modprobe.d/fpvdroid.conf";
  r.device("1-3", "2357", "012e", "rtw88_8822bu");
  const fs::path net = r.usb / "devices/1-3/1-3:1.0/net/wlan1/operstate";
  write(net, "up\n");
  ChildRun run = r.run("install");
  SAME(run.code, 1);
  CHECK(setup_outcome(run).find("wlan1") != std::string::npos);
  CHECK(!fs::exists(rule) && !fs::exists(list) && !fs::exists(r.path / "modprobe"));
  SAME(read(r.usb / "drivers/rtw88_8822bu/unbind"), std::string());

  write(net, "down\n");
  run = r.run("install");
  SAME(run.code, 0);
  CHECK(run.out.find("2357:012e") != std::string::npos);  // it is said that this one loses its driver
  CHECK(fs::exists(rule) && fs::exists(list));
  SAME(read(r.usb / "drivers/rtw88_8822bu/unbind"), std::string("2-1.4:1.0\n"));

  // On a network through something else, which keeps its driver
  r.device("1-4", "0bda", "8153", "r8152");
  write(r.usb / "devices/1-4/1-4:1.0/net/eth1/operstate", "up\n");
  SAME(r.run("install").code, 0);

  // Given back, it has its driver again, though none of fpvDROID's own adapters is there. A stick that the user has
  // taken from its driver for another program is left as it is.
  fs::remove_all(r.usb / "devices/2-1.4");
  r.device("1-5", "0bda", "2838", "dvb_usb_rtl28xxu");
  for (const char *face : {"1-3/1-3:1.0", "1-5/1-5:1.0"}) fs::remove(r.usb / "devices" / face / "driver");
  fs::remove(r.path / "modprobe");
  SAME(r.run("remove").code, 0);
  SAME(read(r.path / "modprobe"), std::string("-qb usb:v2357p012e\n"));
  SAME(read(r.usb / "drivers_probe"), std::string("1-3:1.0\n"));
}

// What a kernel driver does not let go of, a restart sees to, and the user hears of it
void in_use() {
  {
    const Root r;
    fs::create_directories(r.path / "modprobe");  // (it cannot be unloaded: the script's stand-in fails)
    const ChildRun run = r.run("install");
    SAME(run.code, kp::desk::kRestartNeeded);
    CHECK(run.out.find("rtw88_8822bu is in use\n") != std::string::npos);
    CHECK(fs::exists(r.path / "etc/udev/rules.d/70-fpvdroid.rules"));
  }
  const Root r;
  fs::remove(r.usb / "drivers/rtw88_8822bu/unbind");
  fs::create_directories(r.usb / "drivers/rtw88_8822bu/unbind");
  const ChildRun run = r.run("install");
  SAME(run.code, kp::desk::kRestartNeeded);
  CHECK(run.out.find("rtw88_8822bu keeps 2-1.4:1.0\n") != std::string::npos);
}

void outcomes() {
  using namespace kp::desk;
  ChildRun r;
  SAME(setup_outcome(r), tr(Txt::setup_cannot_ask));
  r.started = true;
  SAME(setup_outcome(r), tr(Txt::setup_too_long));
  r.ended = true;
  r.code = 126;
  SAME(setup_outcome(r), tr(Txt::setup_refused));
  r.code = 127;
  SAME(setup_outcome(r), tr(Txt::setup_cannot_ask));
  r.code = kRestartNeeded;
  SAME(setup_outcome(r), tr(Txt::setup_restart));
  r.code = 1;
  r.err = "a warning\nthe reason\n\n";
  SAME(setup_outcome(r), std::string("the reason"));
}

// udev's own reading of the rule, where this system's can be asked
void rule_is_read() {
  const ChildRun r = run_child({"udevadm", "verify", "--resolve-names=never", "linux/70-fpvdroid.rules"}, 5000);
  if (!r.started || r.err.find("Unknown command") != std::string::npos) {
    std::printf("  (udevadm cannot check a rule here)\n");
    return;
  }
  SAME(r.code, 0);
  if (r.code) std::fprintf(stderr, "%s%s", r.out.c_str(), r.err.c_str());
}

}  // namespace

int main() {
  one_list_of_adapters();
  script();
  another_make();
  in_use();
  outcomes();
  rule_is_read();
  return done("driver_tests");
}

#else  // macOS: there is nothing to set up
int main() {
  one_list_of_adapters();
  return done("driver_tests");
}
#endif
