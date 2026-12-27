// Linux' encoder: the ffmpeg program, as every distribution has it with what its own graphics chips need, as a child
// process at low priority. The pictures go to its standard input, each with its time (a Matroska stream of raw NV12:
// raw video alone has no times, and a clip's losses must stay as long as they were); it writes the MP4 itself. What it
// says goes to the log.
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

#include "encoder.h"
#include "log.h"

extern char **environ;

namespace kp::desk {
namespace {

using Clock = std::chrono::steady_clock;
using Args = std::vector<std::string>;

// A way of encoding that ffmpeg may have, and that this computer may have the chip for.
struct Way {
  const char *name;
  EncoderKind kind;
  Args before, after;  // options ahead of the input, and those of the encoder
};
const std::vector<Way> &ways() {
  using enum EncoderKind;
  // (hvc1: Apple's players open H.265 under this name alone; ffmpeg's own for it is another)
  static const std::vector<Way> all = {
      {"H.265, NVIDIA", ChipH265, {}, {"-c:v", "hevc_nvenc", "-rc", "vbr", "-tag:v", "hvc1"}},
      {"H.265, VA-API", ChipH265, {"-vaapi_device", "/dev/dri/renderD128"},
       {"-vf", "format=nv12,hwupload", "-c:v", "hevc_vaapi", "-tag:v", "hvc1"}},
      {"H.265, Intel", ChipH265, {}, {"-c:v", "hevc_qsv", "-tag:v", "hvc1"}},
      {"H.264, NVIDIA", ChipH264, {}, {"-c:v", "h264_nvenc", "-rc", "vbr"}},
      {"H.264, VA-API", ChipH264, {"-vaapi_device", "/dev/dri/renderD128"},
       {"-vf", "format=nv12,hwupload", "-c:v", "h264_vaapi"}},
      {"H.264, Intel", ChipH264, {}, {"-c:v", "h264_qsv"}},
      {"H.264, x264", Processor, {}, {"-c:v", "libx264", "-preset", "veryfast"}},
      {"H.264, OpenH264", Processor, {}, {"-c:v", "libopenh264"}},  // (where a distribution leaves x264 out: Fedora)
  };
  return all;
}

// ---- the stream ffmpeg reads: Matroska's elements, each its number, its size and what is in it ----
void put(std::string &s, uint64_t v, int bytes) {
  for (int i = bytes - 1; i >= 0; i--) s += static_cast<char>(v >> (8 * i));
}
std::string element(uint32_t id, const std::string &body) {
  std::string s;
  put(s, id, id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1);
  put(s, uint64_t(1) << 56 | body.size(), 8);
  return s + body;
}
std::string element(uint32_t id, uint64_t v) {
  std::string body;
  put(body, v, 8);
  return element(id, body);
}

constexpr uint64_t kTick = 10000;  // ns: the stream's times are counted in these

std::string stream_begins(const ClipFormat &f) {
  const std::string colour = element(0x55B1, uint64_t(kColourMatrix)) + element(0x55BA, uint64_t(kColourTransfer)) +
                             element(0x55BB, uint64_t(kColourPrimaries)) +
                             element(0x55B9, uint64_t(1));  // the limited range
  const std::string video = element(0xB0, uint64_t(f.width)) + element(0xBA, uint64_t(f.height)) +
                            element(0x2EB524, std::string("NV12")) + element(0x55B0, colour);
  const std::string track = element(0xD7, uint64_t(1)) + element(0x73C5, uint64_t(1)) + element(0x83, uint64_t(1)) +
                            element(0x86, std::string("V_UNCOMPRESSED")) +
                            element(0x23E383, uint64_t(1e9 / f.rate.hz() + 0.5)) + element(0xE0, video);
  const std::string info = element(0x2AD7B1, kTick) + element(0x4D80, std::string("fpvDROID")) +
                           element(0x5741, std::string("fpvDROID"));
  std::string s = element(0x1A45DFA3, element(0x4282, std::string("matroska")) + element(0x4287, uint64_t(4)) +
                                          element(0x4285, uint64_t(2)));
  s += "\x18\x53\x80\x67\x01\xff\xff\xff\xff\xff\xff\xff";  // the segment, its size not known yet
  return s + element(0x1549A966, info) + element(0x1654AE6B, element(0xAE, track));
}
// What goes ahead of picture n's own bytes: a cluster of one block
std::string picture_begins(const ClipFormat &f, int64_t n) {
  const std::string time = element(0xE7, uint64_t(double(n) / f.rate.hz() * 1e9 / kTick + 0.5));
  std::string block;
  put(block, 0xA3, 1), put(block, uint64_t(1) << 56 | (f.bytes() + 4), 8);
  block += std::string("\x81\x00\x00\x80", 4);  // track 1, at the cluster's time, a key frame
  std::string s;
  put(s, 0x1F43B675, 4), put(s, uint64_t(1) << 56 | (time.size() + block.size() + f.bytes()), 8);
  return s + time + block;
}

// ---- the program ----
class Child {
public:
  ~Child() { kill(); }

  bool start(const Args &args) {
    std::array<int, 2> in{-1, -1}, err{-1, -1};
    if (pipe2(in.data(), O_CLOEXEC) != 0 || pipe2(err.data(), O_CLOEXEC) != 0) {
      for (int fd : in) shut(fd);
      return false;
    }
    std::vector<char *> argv;
    for (const auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, in[0], 0);
    posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_adddup2(&files, err[1], 2);
    // In a group of its own, so that a Ctrl+C in the terminal is the app's alone, which then ends the clip; and with
    // the signals as a program expects them (this thread has SIGPIPE held back).
    posix_spawnattr_t how;
    posix_spawnattr_init(&how);
    sigset_t none, all;
    sigemptyset(&none), sigfillset(&all);
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setsigdefault(&how, &all);
    posix_spawnattr_setpgroup(&how, 0);
    posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP);
    const int e = posix_spawnp(&_pid, argv[0], &files, &how, argv.data(), environ);  // (its niceness is this thread's)
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&how);
    ::close(in[0]), ::close(err[1]);
    _in = in[1], _err = err[0];
    if (e != 0) {
      _pid = -1;
      kill();
      errno = e;
      return false;
    }
    for (const int fd : {_in, _err}) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    fcntl(_in, F_SETPIPE_SZ, 1 << 20);  // (64 KB otherwise: a waking up for each)
    return true;
  }

  // All of it into the program's standard input. False: it has gone, or took nothing for `patience` seconds.
  bool write(const void *bytes, size_t n, double patience) {
    const auto *p = static_cast<const uint8_t *>(bytes);
    auto since = Clock::now();
    while (n > 0) {
      const ssize_t w = ::write(_in, p, n);
      if (w > 0) {
        p += w, n -= size_t(w);
        since = Clock::now();
        continue;
      }
      if (w < 0 && errno != EAGAIN && errno != EINTR) return false;  // (EPIPE: it has gone)
      if (std::chrono::duration<double>(Clock::now() - since).count() > patience) return false;
      pollfd wait[2] = {{_in, POLLOUT, 0}, {_err, POLLIN, 0}};
      ::poll(wait, _err >= 0 ? 2 : 1, 100);
      listen();
    }
    return true;
  }

  // Its input ends; its exit code once it is through with it, -1 when it is not after `patience` seconds or was killed.
  int end(double patience) {
    shut(_in);
    const auto since = Clock::now();
    while (_pid > 0) {
      listen();
      int status = 0;
      const pid_t p = waitpid(_pid, &status, WNOHANG);
      if (p == _pid) {
        _pid = -1;
        listen();
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
      }
      if ((p < 0 && errno != EINTR) || std::chrono::duration<double>(Clock::now() - since).count() > patience)
        return -1;
      pollfd wait{_err, POLLIN, 0};
      if (_err < 0 || ::poll(&wait, 1, 10) < 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return -1;
  }
  // Any thread, while another is at write(): that fails soon.
  void hurry() const {
    if (_pid > 0) ::kill(-_pid, SIGKILL);  // (its group: where ffmpeg is a script that starts it)
  }
  void kill() {
    if (_pid > 0) {
      hurry();
      while (waitpid(_pid, nullptr, 0) < 0 && errno == EINTR) {
      }
      _pid = -1;
    }
    listen();
    shut(_in), shut(_err);
  }

  bool quiet = false;  // what it says goes to the log as a detail only

private:
  static void shut(int &fd) {
    if (fd >= 0) ::close(fd);
    fd = -1;
  }
  // What it has said on its standard error, by the line
  void listen() {
    char b[1024];
    while (_err >= 0) {
      const ssize_t n = ::read(_err, b, sizeof b);
      if (n < 0 && errno == EINTR) continue;
      if (n < 0) return;  // nothing more for now
      if (n == 0) shut(_err);
      for (ssize_t i = 0; i < n; i++) {
        if (b[i] != '\n' && b[i] != '\r' && _said.size() < 400) {
          _said += b[i];
        } else if (!_said.empty()) {
          kp::logf(quiet ? LogLevel::Debug : LogLevel::Warn, "DVR: ffmpeg: %s", _said.c_str());
          _said.clear();
        }
      }
    }
  }

  pid_t _pid = -1;
  int _in = -1, _err = -1;
  std::string _said;
};

// Which way works, and the size and rate it was last seen to work at. way -1: not looked for yet, or none was found.
struct Found {
  int way = -1, width = 0, height = 0;
  ClipRate rate;
};
std::mutex found_m;
std::array<Found, std::size(kEncoderKinds)> found;  // a kind each

class FfmpegEncoder : public Encoder {
public:
  explicit FfmpegEncoder(EncoderKind kind) : _kind(kind) {}
  ~FfmpegEncoder() override {
    if (_feeder.joinable()) {  // given up
      _ffmpeg.hurry();
      stop_feeding(false);
    }
  }

  bool open(const ClipFormat &f, const std::string &path) override {
    // The first way that works, tried with a few pictures of this size and rate, and kept until a clip fails with it.
    // (Whether the chip is there only a run says: a distribution's ffmpeg lists them all. And a chip may take one size
    // and refuse another, which ffmpeg says only once it runs: tried again for each size that is new.)
    std::lock_guard l(found_m);
    Found &known = found[size_t(_kind)];
    const bool seen = known.way >= 0 && known.width == f.width && known.height == f.height &&
                      known.rate.num == f.rate.num && known.rate.den == f.rate.den;
    if (known.way >= 0 && !seen && !works(ways()[known.way], f)) return false;
    for (size_t i = 0; i < ways().size() && known.way < 0; i++)
      if (ways()[i].kind == _kind && works(ways()[i], f)) known.way = static_cast<int>(i);
    if (known.way < 0) return false;
    known.width = f.width, known.height = f.height, known.rate = f.rate;
    _name = ways()[known.way].name;
    return begin(ways()[known.way], f, path, false);
  }

  // The picture goes into a queue: a thread that has fallen asleep on a full pipe would keep the recorder from its own,
  // which is short.
  bool frame(const uint8_t *nv12, int64_t n) override {
    std::unique_lock l(_m);
    // (not for ever: the feeder gives up by itself, after kEncoderStuckSeconds)
    _cv.wait(l, [&] { return _failed || _queue.size() < kAhead; });
    if (_failed) return false;
    std::vector<uint8_t> spare;
    if (!_spares.empty()) spare = std::move(_spares.back()), _spares.pop_back();
    l.unlock();
    spare.assign(nv12, nv12 + _format.bytes());
    l.lock();
    _queue.push_back({n, std::move(spare)});
    _cv.notify_all();
    return true;
  }

  bool finish() override {
    // (after a feeder that failed, too: ffmpeg took no more because its encoder failed, and may be ending the file
    // with the last of the pictures it had)
    const bool fed = stop_feeding(true);
    const int code = _ffmpeg.end(fed ? kFinishSeconds : kGoneSeconds);
    if (code != 0) KP_LOGW("DVR: ffmpeg ended with %d", code);
    if (fed && code == 0) return true;
    if (!_trial) {  // this way works no longer (the chip is another program's now): the next clip looks again
      std::lock_guard l(found_m);
      found[size_t(_kind)] = {};
    }
    return false;
  }

  std::string name() const override { return _name; }

private:
  static constexpr size_t kAhead = 16;          // pictures that may wait for ffmpeg
  static constexpr double kFinishSeconds = 30;  // for the pictures it has in hand, and a slow disk
  static constexpr double kGoneSeconds = 3;     // ... where it took no more of them, to end what it has written
  struct Picture {
    int64_t n;
    std::vector<uint8_t> nv12;
  };

  static bool works(const Way &w, const ClipFormat &f) {
    FfmpegEncoder trial(w.kind);
    if (!trial.begin(w, f, "", true)) return false;
    const std::vector<uint8_t> grey(f.bytes(), 128);
    for (int n = 0; n < 3; n++)
      if (!trial.frame(grey.data(), n)) return false;
    return trial.finish();
  }

  bool begin(const Way &w, const ClipFormat &f, const std::string &path, bool trial) {
    _format = f;
    const auto num = [](double v) { return std::to_string(static_cast<long long>(v + 0.5)); };
    Args a{"ffmpeg", "-hide_banner", "-nostdin", "-loglevel", "warning", "-y"};
    a.insert(a.end(), w.before.begin(), w.before.end());
    for (const char *s : {"-probesize", "1000000", "-f", "matroska", "-i", "pipe:0", "-map", "0:v:0"}) a.push_back(s);
    a.insert(a.end(), w.after.begin(), w.after.end());
    const std::string rate = num(f.bitrate_bps), most = num(f.bitrate_bps * 1.5),
                      key = num(f.rate.hz() * kKeyFrameSeconds);
    const std::string ticks = std::to_string(f.rate.num);
    a.insert(a.end(), {"-b:v", rate, "-maxrate", most, "-bufsize", most, "-g", key, "-bf", "0"});
    a.insert(a.end(), {"-enc_time_base", std::to_string(f.rate.den) + ":" + ticks});
    // Each picture once, at its own time: ffmpeg 6 fills what is missing in an MP4 with copies of the one before
    a.insert(a.end(), {"-fps_mode", "passthrough"});
    a.insert(a.end(), {"-color_range", "tv", "-colorspace", "smpte170m", "-color_primaries", "bt470bg"});
    a.insert(a.end(), {"-color_trc", "smpte170m"});
    if (path.empty()) {
      a.insert(a.end(), {"-f", "null", "-"});
    } else {  // (file: whatever is in its name)
      // in fragments, a second each, as Windows' (encoder_win.cpp): ffmpeg may be killed too
      a.insert(a.end(), {"-video_track_timescale", ticks, "-movflags", "+frag_keyframe+empty_moov+default_base_moof"});
      a.insert(a.end(), {"-f", "mp4", "file:" + path});
    }
    _ffmpeg.quiet = _trial = trial;
    if (!_ffmpeg.start(a)) {
      if (!trial) KP_LOGW("DVR: ffmpeg cannot be started: %s", std::strerror(errno));
      return false;
    }
    _feeder = std::thread([this] { feed(); });
    return true;
  }

  // Its thread: the pictures into the pipe. Low in priority as the one that made it (Linux hands that on).
  void feed() {
    pthread_setname_np(pthread_self(), "DVR ffmpeg");
    // A pipe whose reader has gone raises SIGPIPE, which ends the whole app: held back here, the write says so instead.
    sigset_t pipe;
    sigemptyset(&pipe), sigaddset(&pipe, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe, nullptr);
    const std::string head = stream_begins(_format);
    bool ok = _ffmpeg.write(head.data(), head.size(), kEncoderStuckSeconds);
    std::unique_lock l(_m);
    while (ok) {
      _cv.wait(l, [&] { return _ending || !_queue.empty(); });
      if (_abandoned || _queue.empty()) break;
      Picture p = std::move(_queue.front());
      _queue.pop_front();
      l.unlock();
      const std::string before = picture_begins(_format, p.n);
      ok = _ffmpeg.write(before.data(), before.size(), kEncoderStuckSeconds) &&
           _ffmpeg.write(p.nv12.data(), p.nv12.size(), kEncoderStuckSeconds);
      l.lock();
      _spares.push_back(std::move(p.nv12));
      _cv.notify_all();
    }
    if (!ok) _failed = true;
    _cv.notify_all();
  }
  // The feeder ends, with what is in the queue written before or not. False: it had failed.
  bool stop_feeding(bool written) {
    {
      std::lock_guard l(_m);
      _ending = true;
      if (!written) _abandoned = true;
      _cv.notify_all();
    }
    if (_feeder.joinable()) _feeder.join();
    return !_failed;
  }

  const EncoderKind _kind;
  bool _trial = false;
  ClipFormat _format;
  std::string _name;
  Child _ffmpeg;
  std::thread _feeder;
  std::mutex _m;  // for all below
  std::condition_variable _cv;
  std::deque<Picture> _queue;
  std::vector<std::vector<uint8_t>> _spares;
  bool _ending = false, _abandoned = false, _failed = false;
};

}  // namespace

std::unique_ptr<Encoder> make_encoder(EncoderKind kind) { return std::make_unique<FfmpegEncoder>(kind); }

}  // namespace kp::desk
