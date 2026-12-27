// The DVR's part that every system shares. A clip has one thread (low in priority where calm() says so): it opens the
// encoder, takes the decoder's pictures from the clip's queue in order, brings each to the clip's shape and colours
// (clip_picture.h) and gives it to the encoder at its place in time (clip_places.h). The decode thread only swaps a
// picture's storage for a spare (native/render/dvr_queue.h) and waits for nobody: when the encoder is behind, pictures
// are left out and counted.
#include "recorder.h"

#include <algorithm>
#include <atomic>
#include <list>
#include <mutex>
#include <optional>
#include <thread>

#ifdef __APPLE__
#include <pthread.h>
#elif !defined(_WIN32)
#include <sys/resource.h>
#include <unistd.h>
#endif

#include "app/text.h"
#include "clip_file.h"
#include "clip_picture.h"
#include "clip_places.h"
#include "dvr_queue.h"
#include "encoder.h"
#include "log.h"

namespace kp::desk {
namespace {

using Clock = std::chrono::steady_clock;

// The least that must be free on the disk for a clip to begin and to go on, as on the phone: half a minute's even at
// 80 Mb/s, so that a look a second comes in time, and room for the MP4's index.
constexpr uint64_t kLeastFree = 300'000'000;

#ifdef __linux__
constexpr Txt kNoneFound = Txt::dvr_no_ffmpeg;  // (the clips are made with that program there)
#else
constexpr Txt kNoneFound = Txt::dvr_no_encoder;
#endif

struct Raster {
  int w = 0, h = 0;
};
// A clip's rasters, the best first (DvrFormat.kt sizes): square pixels, so that no player has to read an aspect from
// the file; the decoder's lines as they are, and across the width that gives the shape the picture is shown at. The
// second is for an encoder that takes only multiples of 16.
std::vector<Raster> rasters_of(VideoStd std, bool wide) {
  switch (std) {
    case VideoStd::Pal: return {{wide ? 1024 : 768, 576}};
    case VideoStd::Hdz720p60: return {{wide ? 1280 : 960, 720}};
    case VideoStd::Hdz540p90:
    case VideoStd::Hdz540p60: return {{720, 536}, {720, 528}};
    case VideoStd::Hdz1080p30: return {{1920, 1080}};
    case VideoStd::Ntsc: break;
  }
  return {{wide ? 860 : 646, 484}, {wide ? 864 : 640, 480}};
}
// NTSC's fields are 59.94 a second; the others' pictures come as often as their names say.
ClipRate rate_of(VideoStd std) {
  return std == VideoStd::Ntsc ? ClipRate{60000, 1001} : ClipRate{info(std).fps * 1000, 1000};
}

// The calling thread out of the way of the radio's and the screen's, ahead of its encoder's opening: ffmpeg, started
// then, has its niceness from this thread. Not on Windows: there the radio's threads are two steps above normal and the
// screen's is in the multimedia class, so a normal thread holds neither up, and one below normal gets only what other
// programs leave. MEASURED there (a Ryzen 9 7950X, 6 cores for the app, 6 busy threads of another program on the same,
// 2026-12-25), of a clip's pictures 32 % were kept below normal and all of them at normal (analog, NVIDIA's encoder;
// 9 % and all with Microsoft's on the processor, HDZero 720p60), and the live picture's delay was the same: a mean of
// 1.21 and 1.22 ms from the sample to the screen, 3.5 and 3.7 ms at the 99th percentile (analog).
void calm() {
#ifdef __APPLE__
  pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#elif !defined(_WIN32)
  setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10);
#endif
}

// Which encoder this computer's clips are made with: found once, by a clip of a few grey pictures that goes nowhere. An
// encoder that can be opened can still fail at its first picture.
class Encoders {
public:
  explicit Encoders(EncoderMaker make) : _make(std::move(make)) {}

  // Waits for the trial the first time (a second or two; more on a graphics chip that others keep busy), after that for
  // nothing.
  ClipEncoder which() {
    if (!_looked.load()) {
      std::lock_guard l(_m);
      if (!_looked.load()) look();
    }
    std::lock_guard l(_which_m);
    return _which;
  }
  // One of them, the first that can make such a clip: each kind in any of the rasters, before the next.
  std::unique_ptr<Encoder> open(ClipFormat &f, const std::vector<Raster> &rasters, const ClipBitrate &bitrate,
                                const std::string &path) {
    std::lock_guard l(_m);
    if (!_first) look();  // (none before: ffmpeg may have been installed since)
    if (!_first) return nullptr;
    for (const EncoderKind kind : kEncoderKinds) {
      if (kind < *_first) continue;
      f.bitrate_bps = std::clamp(bitrate.of(codec_of(kind)), ClipSpec::kLeastBps, ClipSpec::kMostBps);
      for (const Raster &r : rasters) {
        f.width = r.w, f.height = r.h;
        if (auto e = _make(kind); e && e->open(f, path)) {
          it_is(*e, kind);
          return e;
        }
      }
    }
    return nullptr;
  }

private:
  void look() {
    std::thread([this] {  // (one of its own: whoever asks must not lose its priority)
      calm();
      for (const EncoderKind kind : kEncoderKinds) {
        if (!works(kind)) continue;
        _first = kind;
        break;
      }
    }).join();
    // (a graphics chip's may still refuse a clip: another program has all that the chip has, or it takes no such size.
    // Then those after it; with ffmpeg, which says so only once the clip runs, from the clip after that one.)
    if (!_first) KP_LOGW("DVR: no encoder found");
    _looked.store(true);
  }
  bool works(EncoderKind kind) {
    const ClipFormat f{720, 576, {50000, 1000}, 6000000};
    auto e = _make(kind);
    if (!e || !e->open(f, "")) return false;
    const std::vector<uint8_t> grey(f.bytes(), 128);
    for (int n = 0; n < 5; n++)
      if (!e->frame(grey.data(), n)) return false;
    if (!e->finish()) return false;
    KP_LOGI("DVR: encoder: %s", e->name().c_str());
    it_is(*e, kind);
    return true;
  }
  void it_is(const Encoder &e, EncoderKind kind) {
    std::lock_guard l(_which_m);
    _which = {e.name(), codec_of(kind)};
  }

  const EncoderMaker _make;
  std::mutex _m;  // one trial, or one encoder being opened, at a time
  std::atomic<bool> _looked{false};
  std::optional<EncoderKind> _first;  // the best that works here, under _m; none: not looked for yet, or none does
  std::mutex _which_m;
  ClipEncoder _which;  // the one the latest clip, or the trial, was made with
};

struct Clip {
  Clip(const ClipSpec &s, std::function<void(bool, std::string)> d) : spec(s), done(std::move(d)) {}

  const ClipSpec spec;
  const std::function<void(bool, std::string)> done;
  std::unique_ptr<DvrQueue> queue;    // the worker's until `taking`
  std::atomic<bool> ending{false};    // set under the recorder's gate; no picture comes after it
  std::atomic<bool> stopping{false};  // ... or it ended by itself
};

class SharedRecorder : public Recorder {
public:
  explicit SharedRecorder(EncoderMaker make) : _encoders(std::move(make)) {}
  ~SharedRecorder() override {
    {
      std::lock_guard l(_m);
      _closing = true;
    }
    end_clip();
    for (;;) {
      std::list<Worker> last;
      {
        std::lock_guard l(_m);
        last.swap(_workers);
      }
      if (last.empty()) return;
      for (auto &w : last) w.thread.join();
    }
  }

  ClipEncoder encoder() override { return _encoders.which(); }

  std::string start(const ClipSpec &spec, std::function<void(bool, std::string)> done) override {
    std::lock_guard l(_m);
    // (those that are over; one may still be in its done(), which may be what calls)
    _workers.remove_if([](Worker &w) {
      if (!w.over->load()) return false;
      w.thread.join();
      return true;
    });
    if (_clip || _closing) return tr(Txt::dvr_cannot_start);  // (one at a time)
    auto clip = std::make_shared<Clip>(spec, std::move(done));
    {
      std::lock_guard g(_gate);
      _begun = clip.get();
    }
    _clip = clip;
    auto over = std::make_shared<std::atomic<bool>>(false);
    _workers.push_back({std::thread([this, clip, over] {
                          work(*clip);
                          over->store(true);
                        }),
                        over});
    return "";
  }

  void stop() override { end_clip(); }
  void feed_ends() override { end_clip(); }
  bool stopping() override {
    std::lock_guard l(_m);
    return _clip && (_clip->stopping.load() || _clip->ending.load());
  }
  bool making() override {
    std::lock_guard l(_m);
    return _clip != nullptr;
  }

  void keep(const Frame &f, PictureBuffer &storage) override {
    if (!_taking.load(std::memory_order_relaxed)) return;  // not recording: no lock tried
    std::unique_lock g(_gate, std::try_to_lock);
    if (!g.owns_lock()) return;  // (a clip begins or ends at this moment: the picture is not its)
    if (Clip *c = _taking.load(std::memory_order_relaxed)) c->queue->keep(f, storage);
  }

private:
  void end_clip() {
    std::lock_guard g(_gate);  // (waits out a keep() under way)
    if (_begun) end(*_begun);
  }
  void end(Clip &c) {  // under _gate
    c.ending.store(true);
    if (_taking.load() == &c) {
      _taking.store(nullptr);
      c.queue->wake();  // the worker takes what is queued without waiting out its sleep
    }
    _begun = nullptr;
  }

  void work(Clip &c) {
    calm();
    std::string said;
    bool ok = false;
    try {
      ok = make(c, said);
    } catch (const std::exception &e) {  // (no memory, or a path that is none)
      said = tr(Txt::dvr_failed, {e.what()});
    }
    {
      std::lock_guard g(_gate);
      if (_begun == &c) end(c);
    }
    if (c.queue)
      if (const unsigned n = c.queue->dropped.load()) said = tr(Plural::dvr_frames_dropped, n, {said, n});
    KP_LOGI("%s", said.c_str());
    {  // over with, for making() and another start(), before anyone is told
      std::lock_guard l(_m);
      _clip = nullptr;
    }
    if (c.done) c.done(ok, said);
  }

  static bool room(const std::string &folder) {
    std::error_code e;
    const auto s = std::filesystem::space(path_of(folder), e);
    return e || s.available >= kLeastFree;
  }

  // The clip, from its file to its name. False: there is none, and `said` is why.
  bool make(Clip &c, std::string &said) {
    const auto fail = [&](const std::string &why) {
      said = tr(Txt::dvr_failed, {why});
      return false;
    };
    clear_leftovers(c.spec.folder);
    PartFile file(c.spec.folder, std::time(nullptr));
    if (!file.ok()) return fail(tr(Txt::dvr_cannot_create));
    if (!room(c.spec.folder)) return fail(tr(Txt::dvr_storage_low));

    const VideoStdInfo &in = info(c.spec.std);
    ClipFormat format;
    format.rate = rate_of(c.spec.std);
    auto encoder = _encoders.open(format, rasters_of(c.spec.std, c.spec.wide), c.spec.bitrate, file.part());
    if (!encoder) return fail(tr(_encoders.which().name.empty() ? kNoneFound : Txt::dvr_no_encoder));

    ClipPicture picture(in.width, in.height, format.width, format.height, encoder->bt709());
    c.queue = std::make_unique<DvrQueue>(in.width, in.height);
    KP_LOGI("DVR: %s, %dx%d at %.2f a second, %.1f Mb/s", encoder->name().c_str(), format.width, format.height,
            format.rate.hz(), format.bitrate_bps / 1e6);
    {
      std::lock_guard g(_gate);
      if (!c.ending.load()) _taking.store(&c);
    }

    ClipPlaces places(format.rate.hz());
    std::vector<uint8_t> nv12(format.bytes());
    int64_t pictures = 0;
    std::string cut;  // why it ended by itself
    for (auto look = Clock::now() + std::chrono::seconds(1); cut.empty();) {
      // Both read before the queue: once either is set no picture comes, so a queue empty after it is the end.
      const bool changed = c.queue->changed.load();
      const bool ending = c.ending.load() || changed;
      if (changed) c.stopping.store(true);
      if (const auto *p = c.queue->front()) {
        const int64_t n = places.next(p->captured_ns);
        picture.make(p->rgbx->data(), c.spec.osd ? p->layer : nullptr, nv12.data());
        c.queue->release();
        if (encoder->frame(nv12.data(), n)) pictures++;
        else cut = tr(Txt::dvr_encoder_refused);
      } else if (ending) {
        break;
      } else {
        c.queue->wait_for(std::chrono::milliseconds(100));  // (a wake comes with each picture, and at the end)
      }
      if (Clock::now() >= look) {
        look = Clock::now() + std::chrono::seconds(1);
        if (!room(c.spec.folder)) cut = tr(Txt::dvr_storage_low);
      }
    }
    c.stopping.store(true);
    {
      std::lock_guard g(_gate);
      if (_begun == &c) end(c);
    }
    if (!pictures) return fail(cut.empty() ? tr(Txt::dvr_no_pictures) : cut);
    // An encoder that did not come to its end has still written what it had until then, in fragments that can be read
    // (not a Mac's): that is kept, as on the phone.
    const bool ended = encoder->finish();
    encoder.reset();  // (it may have the file open until now)
    const double holds = file.made_whole();
    if (!ended) {
      if (holds < 0) file.leave();  // (another program has it: clear_leftovers() will look again)
      if (holds <= 0) return fail(cut.empty() ? tr(Txt::dvr_encoder_stuck) : cut);
      if (cut.empty()) cut = tr(Txt::dvr_encoder_stuck);
    }
    if (!file.publish()) {  // (the clip is whole, and stays under the name it was written with)
      said = tr(Txt::dvr_cut_short, {tr(Txt::dvr_cannot_publish), utf8_of(path_of(file.part()).filename())});
      return true;
    }
    KP_LOGI("DVR: %lld pictures in %s", static_cast<long long>(pictures), file.whole().c_str());
    said = cut.empty() ? tr(Txt::dvr_saved, {file.name()}) : tr(Txt::dvr_cut_short, {cut, file.name()});
    return true;
  }

  struct Worker {
    std::thread thread;
    std::shared_ptr<std::atomic<bool>> over;
  };

  Encoders _encoders;
  std::mutex _m;  // for the next three; the decode thread never takes it
  std::shared_ptr<Clip> _clip;
  std::list<Worker> _workers;  // a clip each
  bool _closing = false;
  // The clip as the decode thread sees it. It takes pictures (_taking) once its encoder has opened, not from start():
  // pictures kept before then would only fill the queue. The gate is taken to begin and to end a clip; the decoder only
  // tries it. So a clip that has been ended has had its last keep() when end_clip() returns.
  std::mutex _gate;
  Clip *_begun = nullptr;  // begun and not ended yet, taking pictures or not
  std::atomic<Clip *> _taking{nullptr};
};

}  // namespace

std::unique_ptr<Recorder> make_recorder(EncoderMaker make) { return std::make_unique<SharedRecorder>(std::move(make)); }
std::unique_ptr<Recorder> make_recorder() { return make_recorder(make_encoder); }

}  // namespace kp::desk
