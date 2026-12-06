// fpvDROID radio: the watch's debug recording, the samples as they came in (Radio::record(), for kp_replay).
#pragma once
#include <complex>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace kp {

using cf = std::complex<float>;

// Saves the next `seconds` of a watch: path A as PREFIX.cs16 and path B as PREFIX_b.cs16 (I and Q as int16 pairs,
// the LA value << 4, as wsdr_probe writes .cs16), then PREFIX.json beside them, which kp_replay reads the rate and
// the centre from, on one line:
//   {"format":"cs16","sample_rate":40000000,"centre_hz":5770000000,"shift_hz":-1000000,"samples":40000000,
//    "source":"fpvDROID watch","gain_db":15,"path_b":"PREFIX_b.cs16"}
// path_b without the folder (the file is beside it, as Play RX writes it), and only when PREFIX_b.cs16 was written.
// PREFIX_b.cs16 has no .json of its own: kp_replay takes PREFIX.json for it, the paths' rate and centre being one.
//  - A request is taken up by the next bank (only a watch gives banks), and its seconds are counted at that bank's
//    rate: whole banks from there, the last one cut to fit. The .json's rate, centre and shift are that first
//    bank's (a retune or a fallback to 20 MS/s during a recording goes on into the same files, unmarked); its gain
//    is the one the receiver had last been given when the last bank came.
//  - A request made while a recording is under way waits for it to end. Of several waiting, the last counts, and
//    seconds <= 0 takes back the one waiting.
//  - PREFIX.cs16 cannot be opened: the request is dropped (logged). PREFIX_b.cs16 cannot: path A alone.
//  - Path B is asked for (bank()'s path_b) only for the banks written to PREFIX_b.cs16: the radio unpacks it only
//    when something needs it.
//  - close() (the radio closing, and the destructor): a recording cut short keeps what was written, without its
//    .json (kp_replay then needs --fs). A request still waiting stays for the next watch.
//
// request() is for any thread; the rest is the DSP thread's.
class Recording {
public:
  // What a bank's samples were taken with: the stream's rate, its hardware centre and the carrier's offset from that
  // (Hz), and the gain the receiver had last been given (dB).
  struct Stream {
    double fs, centre_hz, shift_hz, gain_db;
  };
  // Path B's samples of the bank in hand.
  using PathB = std::function<const std::vector<cf> &()>;

  Recording() = default;
  ~Recording() { close(); }
  Recording(const Recording &) = delete;
  Recording &operator=(const Recording &) = delete;

  // Save the next `seconds` of the watch as PREFIX.cs16 and the rest (prefix: a path without the extension).
  void request(double seconds, const std::string &prefix);
  // A watched bank: s, its stream; a, path A's samples.
  void bank(const Stream &s, const std::vector<cf> &a, const PathB &path_b);
  // A recording is under way or waiting for the next bank: bank() has something to do (a watch that keeps its samples
  // in another form only unpacks them for it then).
  bool wanted();
  // A recording under way ends here, without its .json.
  void close();

private:
  bool begin(const Stream &s);
  void end(double gain_db);

  std::mutex _m;  // the request
  double _req_s = 0;
  std::string _req_prefix;
  // the recording under way
  FILE *_a = nullptr, *_b = nullptr;  // path A (PREFIX.cs16) and B (PREFIX_b.cs16)
  std::string _prefix;
  uint64_t _left = 0, _samples = 0;
  Stream _first{};  // the stream of its first bank
};

}  // namespace kp
