// macOS's encoder: AVFoundation's asset writer, which puts VideoToolbox's encoder and an MP4 file together.
// Written with ARC (record/libs.cmake).
//
// The writer is given a file of its own in a folder that macOS keeps for this on the same disk, and that file takes the
// clip's name in one step when it is whole: the writer refuses a path where there is a file already (the recorder has
// made one), and nothing says that it takes a name that does not end in .mp4 (the recorder's ends in .part).
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>

#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "encoder.h"
#include "log.h"

#if !__has_feature(objc_arc)
#error "encoder_mac.mm is written for ARC: -fobjc-arc"
#endif

namespace kp::desk {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int64_t kFinishSeconds = 30;  // (a slow disk has much of a clip still to write)

NSString *name_of(CFStringRef key) { return (__bridge NSString *)key; }

class AvEncoder final : public Encoder {
public:
  explicit AvEncoder(EncoderKind kind)
      : _hardware(kind != EncoderKind::Processor), _codec(codec_of(kind)) {}
  ~AvEncoder() override {
    @autoreleasepool {
      // (cancelWriting deletes what was written; one whose end was asked for is left to come to it)
      if (_writer.status == AVAssetWriterStatusWriting && !_ending) [_writer cancelWriting];
      if (_folder) [[NSFileManager defaultManager] removeItemAtURL:_folder error:nil];
    }
  }

  bool open(const ClipFormat &f, const std::string &path) override {
    @autoreleasepool {
      _format = f;
      _path = path;
      return make_folder() && guarded([&] { return begin(); });
    }
  }

  bool frame(const uint8_t *nv12, int64_t n) override {
    if (_failed) return false;
    @autoreleasepool {
      return keeps_up() && guarded([&] { return append(nv12, n); });
    }
  }

  bool finish() override {
    if (_failed || _last < 0) return false;
    @autoreleasepool {
      return guarded([&] { return end(); });
    }
  }

  std::string name() const override {
#if defined(__arm64__)
    const char *chip = "Apple";
#else
    const char *chip = "hardware";  // (Intel's, or that of Apple's T2)
#endif
    return std::string(name_of(_codec)) + ", " + (_hardware ? chip : "software");
  }

private:
  CMTime time_of(int64_t n) const { return CMTimeMake(n * _format.rate.den, _format.rate.num); }

  // AVFoundation throws at settings it will not have, and at calls that come at the wrong time: nobody above would
  // catch that.
  template <class F>
  bool guarded(F &&f) {
    @try {
      return f();
    } @catch (NSException *e) {
      return failed("an exception", e.reason);
    }
  }

  // A folder for the file: one that macOS makes on the clip's own disk, so that the file can be renamed into its place;
  // for a trial, one among the temporary files.
  bool make_folder() {
    NSFileManager *files = [NSFileManager defaultManager];
    NSError *error = nil;
    NSString *near = _path.empty() ? NSTemporaryDirectory() : [NSString stringWithUTF8String:_path.c_str()];
    if (near)
      _folder = [files URLForDirectory:NSItemReplacementDirectory
                              inDomain:NSUserDomainMask
                     appropriateForURL:[NSURL fileURLWithPath:near isDirectory:_path.empty()]
                                create:YES
                                 error:&error];
    if (!_folder) return no("a folder for the file", error.localizedDescription);
    _file = [_folder URLByAppendingPathComponent:@"clip.mp4" isDirectory:NO];
    return true;
  }

  bool begin() {
    NSError *error = nil;
    _writer = [[AVAssetWriter alloc] initWithURL:_file fileType:AVFileTypeMPEG4 error:&error];
    if (!_writer) return no("the MP4 writer", error.localizedDescription);
    const double hz = _format.rate.hz();
    NSDictionary *compression = @{
      AVVideoAverageBitRateKey : @(_format.bitrate_bps),
      AVVideoProfileLevelKey : _codec == Codec::H265 ? name_of(kVTProfileLevel_HEVC_Main_AutoLevel)
                                                     : AVVideoProfileLevelH264HighAutoLevel,
      AVVideoAllowFrameReorderingKey : @NO,
      AVVideoMaxKeyFrameIntervalKey : @(std::lround(hz * kKeyFrameSeconds)),
      AVVideoMaxKeyFrameIntervalDurationKey : @(kKeyFrameSeconds),
      AVVideoExpectedSourceFrameRateKey : @(std::lround(hz)),
    };
    // The colours are named as kColour* has them. 709's transfer function is the same curve as SMPTE 170M's, for which
    // AVFoundation has no name.
    NSDictionary *colour = @{
      AVVideoColorPrimariesKey : AVVideoColorPrimaries_EBU_3213,
      AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
      AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_601_4,
    };
    NSDictionary *square = @{
      AVVideoPixelAspectRatioHorizontalSpacingKey : @1,
      AVVideoPixelAspectRatioVerticalSpacingKey : @1,
    };
    NSDictionary *encoder =
        _hardware ? @{name_of(kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder) : @YES}
                  : @{name_of(kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder) : @NO};
    NSDictionary *settings = @{
      AVVideoCodecKey : _codec == Codec::H265 ? AVVideoCodecTypeHEVC : AVVideoCodecTypeH264,
      AVVideoWidthKey : @(_format.width),
      AVVideoHeightKey : @(_format.height),
      AVVideoPixelAspectRatioKey : square,
      AVVideoColorPropertiesKey : colour,
      AVVideoCompressionPropertiesKey : compression,
      AVVideoEncoderSpecificationKey : encoder,
    };
    if (![_writer canApplyOutputSettings:settings forMediaType:AVMediaTypeVideo]) return no("the clip's format", nil);
    _input = [[AVAssetWriterInput alloc] initWithMediaType:AVMediaTypeVideo outputSettings:settings];
    _input.expectsMediaDataInRealTime = YES;
    _input.mediaTimeScale = _format.rate.num;
    _writer.movieTimeScale = _format.rate.num;
    _adaptor = [[AVAssetWriterInputPixelBufferAdaptor alloc]
           initWithAssetWriterInput:_input
        sourcePixelBufferAttributes:@{
          name_of(kCVPixelBufferPixelFormatTypeKey) :
              @(static_cast<unsigned int>(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)),
          name_of(kCVPixelBufferWidthKey) : @(_format.width),
          name_of(kCVPixelBufferHeightKey) : @(_format.height),
          name_of(kCVPixelBufferIOSurfacePropertiesKey) : @{},
        }];
    if (![_writer canAddInput:_input]) return no("the clip's track", nil);
    [_writer addInput:_input];
    if (![_writer startWriting])
      return no(_hardware ? "a hardware encoder" : "the encoder", _writer.error.localizedDescription);
    [_writer startSessionAtSourceTime:kCMTimeZero];
    return true;
  }

  bool append(const uint8_t *nv12, int64_t n) {
    CVPixelBufferPoolRef pool = _adaptor.pixelBufferPool;
    CVPixelBufferRef picture = nullptr;
    if (!pool || CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &picture) != kCVReturnSuccess)
      return failed("a picture's memory", nil);
    const bool ok = fill(picture, nv12) && [_adaptor appendPixelBuffer:picture withPresentationTime:time_of(n)];
    CVPixelBufferRelease(picture);
    if (!ok) return failed("a picture", _writer.error.localizedDescription);
    _last = n;
    return true;
  }

  bool end() {
    if (_writer.status != AVAssetWriterStatusWriting) return failed("the encoder", _writer.error.localizedDescription);
    [_input markAsFinished];
    [_writer endSessionAtSourceTime:time_of(_last + 1)];  // (the last picture stands for its place, as the others do)
    _ending = true;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [_writer finishWritingWithCompletionHandler:^{
      dispatch_semaphore_signal(done);
    }];
    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kFinishSeconds * NSEC_PER_SEC)) != 0)
      return failed("the end of the file did not come", nil);
    if (_writer.status != AVAssetWriterStatusCompleted)
      return failed("the end of the file", _writer.error.localizedDescription);
    // (rename: in the place of the empty file the recorder has made)
    if (!_path.empty() && std::rename(_file.fileSystemRepresentation, _path.c_str()) != 0)
      return failed("the file's place", @(std::strerror(errno)));
    return true;
  }

  // Waits while the encoder has all it can take; false when it stands still.
  bool keeps_up() {
    for (const auto since = Clock::now();; std::this_thread::sleep_for(std::chrono::milliseconds(2))) {
      if (_writer.status != AVAssetWriterStatusWriting)
        return failed("the encoder", _writer.error.localizedDescription);
      if (_input.readyForMoreMediaData) return true;
      if (Clock::now() - since > std::chrono::duration<double>(kEncoderStuckSeconds))
        return failed("the encoder stands still", nil);
    }
  }

  // The colours are said of each picture as well: one that names none is taken for what its size suggests, and would be
  // turned into the clip's.
  bool fill(CVPixelBufferRef picture, const uint8_t *nv12) const {
    CVBufferSetAttachment(picture, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_EBU_3213,
                          kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(picture, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2,
                          kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(picture, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_601_4,
                          kCVAttachmentMode_ShouldPropagate);
    if (CVPixelBufferLockBaseAddress(picture, 0) != kCVReturnSuccess) return false;
    const size_t line = static_cast<size_t>(_format.width);
    bool ok = true;
    for (size_t plane = 0; plane < 2; plane++) {  // the luma; then the chroma, half as many lines of as many bytes
      uint8_t *to = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(picture, plane));
      const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(picture, plane);
      const size_t lines = static_cast<size_t>(_format.height) / (plane ? 2 : 1);
      ok = ok && to && stride >= line;
      for (size_t y = 0; ok && y < lines; y++, nv12 += line) std::memcpy(to + y * stride, nv12, line);
    }
    CVPixelBufferUnlockBaseAddress(picture, 0);
    return ok;
  }

  bool no(const char *what, NSString *why) const {
    const char *said = why.UTF8String;
    KP_LOGW("DVR: AVFoundation, %s%s, %s: %s", name_of(_codec), _hardware ? "" : " software", what,
            said ? said : "no reason given");
    return false;
  }
  bool failed(const char *what, NSString *why) {
    _failed = true;
    return no(what, why);
  }

  const bool _hardware;
  const Codec _codec;
  bool _failed = false;
  bool _ending = false;  // finish() has asked for the end of the file
  ClipFormat _format;
  std::string _path;  // "": a trial
  NSURL *_folder = nil, *_file = nil;
  AVAssetWriter *_writer = nil;
  AVAssetWriterInput *_input = nil;
  AVAssetWriterInputPixelBufferAdaptor *_adaptor = nil;
  int64_t _last = -1;  // the newest picture's place
};

}  // namespace

std::unique_ptr<Encoder> make_encoder(EncoderKind kind) { return std::make_unique<AvEncoder>(kind); }

}  // namespace kp::desk
