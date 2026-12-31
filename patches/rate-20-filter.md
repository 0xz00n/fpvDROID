# The 8812BU's receive filter at 20 MS/s

What the wifi-sdr patch changed in `Receiver::worker()` (`c.la.dfir`), and what it measured on air. wifi-sdr has
it itself since 2026-12-09 ([snokvist/waybeam-sdr#39](https://github.com/snokvist/waybeam-sdr/pull/39): `Receiver::dfir_for`,
at a fixed gain; with the chip's own gain control the BW20 set freezes the capture, so it keeps the 40 MHz one).

## What was wrong

wifi-sdr runs the 8812BU's 20 MS/s stream on a 40 MHz channel: at 20 MHz width the chip's packet detection
freezes the capture (`RxSettings::wide`). The chip's digital receive filter (the RX DFIR) was meant to stay the
20 MHz one, "so nothing aliases into the band", and the Receiver left it as devourer set it (`dfir = 0`). Since
devourer #497 (2026-10-26) devourer sets that filter by the channel's width, so the 40 MHz one was in. The 20 MS/s
tap is every other sample of what the filter passes: everything 10 to 20 MHz from the centre folded into the
stream. The patch writes the BW20 set wherever the rate does not carry the channel's whole width.

## Measured on air

Pixel 8 Pro, 2026-12-08, one VTX on R8 (5917 MHz, PAL, no colour), strong on antenna A and about 30 dB weaker
on B, gain 15 dB by hand. Raw recordings of a watch (`--ef record`), the rate and the channel set between runs. The
second half with a test build that could switch the fix off, so fix, no fix and 40 MS/s were taken by turns.

**The radio tuned beside the VTX, at 20 MS/s** (how much of the VTX reaches the stream):

| VTX from the centre | without the fix | with the fix |
|---|---|---|
| 12.4 MHz | 1 to 3 dB down | 17 dB down (its carrier 23 dB) |
| 17.4 MHz | 3 to 6 dB down | not taken |
| 22.4 MHz | 25 to 31 dB down | not taken |

The filter itself, as the 12.4 MHz step shows it: the recording with the fix over the one without, per 0.5 MHz,
where the VTX stands 20 dB or more over the noise (what lies past 10 MHz lands 20 MHz lower in the stream):

| MHz from the centre | 8.75 | 9.25 | 9.75 | 10.25 | 10.75 | 11.25 | 11.75 | 12.36 (the carrier) | 12.75 |
|---|---|---|---|---|---|---|---|---|---|
| dB | -0.1 | -0.3 | -1.4 | -3.2 | -5.6 | -7.9 | -12.5 | -23 | -27 |

From 13 MHz on, what is left of the VTX is under the noise (without the fix it stood 14 to 18 dB over it).

**Noise on an empty channel** (5860 MHz, dB re 1 count² per MHz, where a watched signal sits: 3 MHz under the
centre to 7 MHz over it):

| | antenna A | antenna B |
|---|---|---|
| 20 MS/s without the fix | -0.2 | -2.9 |
| 20 MS/s with the fix | -1.7 | -4.5 |
| 40 MS/s | -1.8 | -4.5 |

Without the fix the total noise was the same at 20 and at 40 MS/s (to 0.15 dB), and 2.5 to 3 dB more per MHz
towards the edges of the 20 MS/s stream.

**The weak antenna, lines that found their hsync** (kp_replay on antenna B's recording, three rounds):

| | round 1 | round 2 | round 3 |
|---|---|---|---|
| 20 MS/s without the fix | 64 % | 58 % | 58 % |
| 20 MS/s with the fix | 78 % | 81 % | 83 % |
| 40 MS/s | 85 % | 90 % | 89 % |

**Antenna A's signal turned down** over the recording of the empty channel made the same way (the receiver's own
noise, as it is in that case), lines locked; the signal's strength is its power over the 40 MS/s noise in 10 MHz.
Mean of two rounds (12 and 2 dB: one round):

| signal over noise | 12 dB | 10 dB | 8 dB | 6 dB | 4 dB | 2 dB |
|---|---|---|---|---|---|---|
| 20 MS/s without the fix | 96 % | 88 % | 66 % | 37 % | 8 % | 6 % |
| 20 MS/s with the fix | 97 % | 96 % | 86 % | 73 % | 35 % | 6 % |
| 40 MS/s | 97 % | 96 % | 89 % | 71 % | 50 % | 26 % |

The fix moves the 20 MS/s curve by 2 dB. The picture's noise (a still picture's pixels over time) is the same
three ways on the strong signal as recorded (5.3, 5.5 and 5.3 levels rms: fix, no fix, 40 MS/s), and at 12 dB it is
13.4, 16.1 and 12.5.

## Off the air: the filter's model

`kp_replay --as20` makes the adapter's 20 MS/s stream out of a 40 MS/s recording. It took every other sample, as the
adapter did; it now has a model of the filter first (a 35-tap low-pass, -6 dB at 10.85 MHz: within 0.3 dB of the
table above as far as 10.75 MHz, within 1.5 dB beyond). The two held against the adapter: the weak antenna's 40 MS/s recording of each round, its carrier moved to
where the 20 MS/s stream has it, lines that found their hsync:

| | round 1 | round 2 | round 3 |
|---|---|---|---|
| the adapter without the fix | 64 % | 58 % | 58 % |
| every other sample | 53 % | 65 % | 65 % |
| the adapter with the fix | 78 % | 81 % | 83 % |
| the filter's model, then every other sample | 82 % | 91 % | 85 % |

**Colour**, which the VTX on air did not send: kp_gen's colour bars (PAL and NTSC, 6, 8 and 10 MHz of deviation,
no noise) through the model, against the 40 MS/s picture of the same signal. Past the stream's edge the filter cuts
a signal's far sidebands, which every other sample folded back in whole. With the carrier up to 3 MHz from the
stream's centre nothing shows of it: every bar's colour is within 2 % of the 40 MS/s picture's and its brightness
within 2 levels of 255. At 20 MS/s the centre is at most 2.5 MHz from the carrier (`Radio::offset_centre`). Further
out the brightest colours fade: at 4 MHz yellow keeps 85 to 100 % of its colour, at 5 MHz 69 to 91 %.

## Not covered

- Colour on air: the VTX sent none (the bars above are a model's).
- 40 MS/s (unchanged: the channel's own filter, as before), the 8812CU (devourer's filter is left, as before),
  other phones, other VTXs.
- Why 40 MS/s still does better at the weakest steps. The chip's DC point lies inside the signal at 20 MS/s
  (the blind spot), which the fix does not change.
