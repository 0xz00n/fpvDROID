// fpvDROID desktop: what makes an MP4 of a clip's pictures: the system's own encoder and MP4 writer
// (encoder_win.cpp, encoder_mac.mm), or the ffmpeg program (encoder_linux.cpp). Inside record/ only; what the app sees
// is recorder.h.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "recorder.h"

namespace kp::desk {

// Pictures a second, as an MP4 counts them: `num` ticks a second, `den` of them a picture.
struct ClipRate {
  int num = 60000, den = 1000;
  double hz() const { return double(num) / den; }
};

// What the encoder is to make: NV12 pictures with square pixels, width and height even. Their colours are BT.601's in
// the limited range at every size, and the file says so (kColour*, below); BT.709's for an encoder that asks for it
// (Encoder::bt709).
struct ClipFormat {
  int width = 0, height = 0;
  ClipRate rate;
  int bitrate_bps = 0;
  size_t bytes() const { return size_t(width) * height * 3 / 2; }  // of a picture
};

// As H.264 and H.265 number them (ITU-T H.273): what the phone's encoders say of its clips, at 720p too (a
// Snapdragon's: bt470bg, smpte170m, smpte170m). The decoders' own colours are BT.601's, so nothing is turned into
// another matrix.
constexpr int kColourPrimaries = 5, kColourTransfer = 6, kColourMatrix = 6;

// No B-frames, as on the phone, and a key frame a second, so that a player can go to any place in a clip.
constexpr double kKeyFrameSeconds = 1;

// All calls come from one thread (a clip's worker), which also makes and destroys it. Destroyed before
// finish(): the clip is given up, and the file is closed so that it can be deleted.
class Encoder {
public:
  virtual ~Encoder() = default;
  // Begins the file `path` (UTF-8, whatever its extension). path "": a trial, whose pictures go nowhere. False: this
  // one cannot do that (the log says why).
  virtual bool open(const ClipFormat &f, const std::string &path) = 0;
  // The next picture (f.bytes() of NV12), taken by the time it returns; it may wait for the encoder. n: its place on
  // the clip's grid, n / rate seconds from the beginning; it rises, and where it leaves places out the picture before
  // stands for that long. False: the encoder has failed or stands still. What it had before may still be saved:
  // finish().
  virtual bool frame(const uint8_t *nv12, int64_t n) = 0;
  // Everything out and the file whole. False: it is not; what is in the file by then may be a clip all the same
  // (mp4_made_whole() says, once this is destroyed).
  virtual bool finish() = 0;
  // What does the work, once it is open: "H.265, NVIDIA".
  virtual std::string name() const = 0;
  // Once it is open: it can only say of its pictures that they are BT.709's, and they are to be that.
  virtual bool bt709() const { return false; }
};

// What a clip can be encoded with, in the order it is tried: as on the phone the graphics chip's H.265 encoder, then
// its H.264 one; then the processor's, in H.264 alone, as H.265 would take several times the work.
enum class EncoderKind { ChipH265, ChipH264, Processor };
constexpr Codec codec_of(EncoderKind k) { return k == EncoderKind::ChipH265 ? Codec::H265 : Codec::H264; }
inline constexpr EncoderKind kEncoderKinds[] = {EncoderKind::ChipH265, EncoderKind::ChipH264, EncoderKind::Processor};

// This system's of the kind, whose open() fails where there is none. Null: this system has none of the kind.
std::unique_ptr<Encoder> make_encoder(EncoderKind kind);

using EncoderMaker = std::function<std::unique_ptr<Encoder>(EncoderKind kind)>;
std::unique_ptr<Recorder> make_recorder(EncoderMaker make);  // (the tests' own encoder)

// How long an encoder may stand still before it is given up. (5 s on the phone; ffmpeg was seen to take nothing for
// that long on a computer whose every core was busy with other programs, and the pictures of such a time are lost
// either way.)
constexpr double kEncoderStuckSeconds = 20;

}  // namespace kp::desk
