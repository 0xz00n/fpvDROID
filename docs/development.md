# fpvDROID: details and development

The exact behaviour behind each tab, the web version, the source layout, and how to build and test. The
[readme](../README.md) is the short version for people who use the app, and the [guide](guide.md) goes through its
settings.

Android analog FPV receiver for spectating, a fork of [kepyur](https://github.com/gilankpam/kepyur). An RTL8812BU Wi-Fi adapter plugged into the phone (a generic one that reports `0bda:b812`, or a TP-Link Archer T4U v3)
streams 40 MS/s raw IQ through [wifi-sdr](https://github.com/snokvist/waybeam-sdr) (its `main`, with fpvDROID's
patch: [patches/README.md](../patches/README.md)) and [devourer](https://github.com/OpenIPC/devourer); fpvDROID
decodes the channel you pick (or scans the 5.8 GHz bands for one) in colour (NTSC and PAL; grey when the colour
burst is too weak).

Smooth lines, two-antenna diversity, tuning beside the channel and the sturdier USB streaming come from
[Play RX](https://github.com/scerstt/PlayRX), which built them on top of kepyur for Windows.

The TP-Link Archer T3U (`2357:012d`), T3U Plus (`2357:0138`) and T5U Plus (`2357:0116`) carry the same chip and
should work the same way, but are untested so far: reports welcome. No source names the T5U Plus's chip outright: it
is taken by its USB ID, which Realtek's own 88x2bu driver (v5.13.1, 2021) and Linux's `rtw88_8822bu` list as an
RTL8822B, as they do the T4U v3's.

The BUFFALO WI-U3-866DHP (`0411:03d0`, since 2026-12-27) is in Linux's `rtw88_8822bu` too. Its owner had a colour picture
with it in kepyur's web version, best at 20 MS/s; at 40 the stream restarted (gilankpam/kepyur issue 36). Not tried with
fpvDROID.

The ASUS USB-AC58 (`0b05:19aa`, since 2026-12-29) is an RTL8822B in Realtek's driver and in Linux's too ("rev A1"). Analog
video works with it on Windows (PR 235); HDZero, Android, Linux and macOS are not tried.

An adapter's USB ID goes into these lists, which tests hold against each other:

- the Android app's USB filter (`android/app/src/main/res/xml/device_filter.xml`): Android starts the app for what it
  lists, and the app opens nothing else;
- for an ID that is not Realtek's own, wifi-sdr's alias table (`kUsbAliases`, through
  [the patch](../patches/README.md)), or the radio refuses the adapter as "not the requested adapter" (ctest
  `adapter_ids`);
- the desktop app's `desktop/platform/adapter_ids.h`, its Windows driver's INF (whose `DriverVer` has to go up with it,
  or a PC that has the package keeps the old one), and its Linux rule and setup script (the desktop's `driver` test);
- the web version's `ADAPTERS` in `web/site/app.js` (the `driver` test too).

What people read is changed by hand: the README, and in `web/site/index.html` the start card and the Zadig and udev steps.

CI (`.github/workflows/android.yml`) puts two kinds of APK on the releases page, both release builds signed with
the project's key ([Releases](#releases)): a release for each version, and the rolling **main** pre-release (tag
`main-latest`), rebuilt on every push to `main`. A locally built fpvDROID is signed with your own debug key: to
put one of those over it, or it over one of those, uninstall first (`adb uninstall com.fpvdroid.app`). Builds
from before the rename are `com.kepyur.app`, a separate app that stays installed beside it until uninstalled.

## The app

The picture fills the screen. The menu lies over a black screen, with the picture moved into a small preview
at the foot of its left-hand column; the menu is open when the app starts. Tapping the preview closes the menu
and leaves nothing on screen but the picture. A tap on the picture brings up a **MENU** button (bottom centre)
for three seconds; Back does the same. Where there is no picture (no adapter, a scan or sweep, a channel with nothing on
it, a picture that has stopped), full size or in the preview, colour bars show the chosen channel (**R8**), or
**NO SIGNAL** before one has been chosen.

- **Channel** — the band (Raceband, Fatshark, Boscam A / B / E, Lowband) and its eight channels. **Scan** is
  optional: it sweeps every band, marks the channels with video on them and tunes the strongest it found (or the
  one you were on, if it found that one again). It finds a weak transmitter about as far out as the decoder shows it, by
  the few peaks that are left of it over the noise. It retunes every 20 MHz and sees 33 MHz at each, so a transmitter
  close by (15–20 MHz wide) may never be whole in one: F1–F8 and R7 sit halfway between two retunes. Such a
  transmitter gets a retune of its own as soon as the scan knows where it is (up to eight a scan, each one more in
  the count under Scan). After the analog bands it tries HDZero's channels (L1–L8, R1–R8, E1, F1,
  F2, F4) where it saw something wide, each a retune and 30 ms of samples through the HDZero decoder's front end: listed
  (an "HDZ" chip) if it locks. **System** (Analog or HDZero) says what the chosen channel is watched as; a scan that
  ends on an HDZero VTX, or an HDZ chip, switches it. With HDZero the band picker offers HDZero's two bands in place
  of the analog ones, as its goggles do (`HdzBand`): Raceband, R1–R8, E1, F1, F2 and F4 (three rows
  of tiles, lower on a short screen), and Lowband, L1–L8. Which one is shown follows the band (Lowband on L,
  Raceband on any other), and back on Analog the tab shows the analog band of the channel picked. A channel off
  HDZero's (A1, say) stays watched as HDZero when System switches, with no tile lit. The channel is remembered for
  the next start.
- **Spectrum** — a spectrum analyser: the band swept over and over (5635–5955 MHz, or 5340–5640 for Lowband),
  each channel of the chosen band marked under it, the ones with something on the air lit and listed (any
  transmitter, analog or not, at least 2 MHz wide and 6 dB over the noise). A pass takes about two seconds
  (11 or 12 retunes). The picture is paused while it sweeps: the sweep starts when the tab is opened (or
  **Sweep** is pressed) and ends when a channel is picked on it, which tunes that channel, or when another tab
  is opened or the menu closed, which goes back to the channel. Besides the analog bands it can mark the
  channels of the digital systems flown beside them: **DJI** V1/V2 (the DJI FPV System's CH1–CH8; Walksnail
  Avatar uses the same ones), O3 and O4 (CH1–CH3 at 20 or 10 MHz and the one 40/60 MHz channel, from DJI's
  spec pages: the O4's CH2 and CH3 are not the O3's), and **HDZero** in the two bands its goggles pick between:
  Raceband (R1–R8, E1, F1, F2, F4) and Lowband (L1–L8, the analog Lowband's channels, which an HDZero VTX sends on
  once unlocked). HDZero's band is the band's own, so its Lowband is swept over the low band's span, and picking
  Raceband from there moves the band to R. A signal is then named by that system's channel, and for DJI by its width
  too, since DJI numbers its wide modes apart: 30 MHz or wider is V1/V2 at 50 Mbps (its CH1–CH3 are the 25 Mbps
  CH2, CH4 and CH6, per Oscar Liang's chart; DJI publishes only the 25 Mbps table) or the O3's or O4's widest
  channel. Analog video and HDZero can be watched: with HDZero's channels marked, picking one of them watches it as
  HDZero; picking a DJI channel tunes nothing.

  The sweep also tells digital signals apart by itself, whichever channels are marked, from each retune's 12 ms
  of samples, and the signal's chip says so before its channel's name ("DJI R2", "HDZero R4", "DJI CH3" with
  DJI's channels marked): **DJI** by its TDD frame of 2.5 ms (it sends in bursts, with the goggles' uplink in the
  gaps), **HDZero** by a flat block that is sent without a break, 22–31 MHz wide and within 2 MHz of one of its
  channels (R1–R8, E1, F1, F2, F4, L1–L8), **HDZero narrow** the same 14–22 MHz wide (its 17 MHz mode), and
  **Digital** any other flat block 12–31 MHz wide that is there all the time or in a regular frame of its own.
  Analog video (its spectrum is not flat), Wi-Fi (bursts with no rhythm: named below), and anything narrower than 12 MHz
  (DJI's 10 MHz channels) or wider than 31 (DJI's 40 and 60 MHz modes: wider than a retune can see) are not
  judged and keep their channel's name alone. A chip that says HDZero or HDZero narrow watches that channel as HDZero
  (the one within 6 MHz of the block's middle; the radio tells the band itself); one that says DJI or Digital tunes
  nothing. A
  signal does not always fit in one retune's 33 MHz: one cut between two neighbouring retunes is put back
  together, and since the two grids of passes cut a signal in different places, it may be judged on one of them
  only. So a verdict is kept until the retunes over it (those at the ends reach 16.5 MHz past the band shown) have
  not found it again for 8 s, and it stays with the rest of the picture when the sweep stops. Each retune's
  samples are cut up once for all of this (its spectrum, and its 12 ms in 6.4 µs frames), in about half the time
  the spectrum alone took before (on a PC: `kp_digital_tests --time`). The detector comes from FPVDesktopWiFiReceiver. Its DJI frame was
  measured there on recordings of a real DJI transmitter (20 MHz on R2); its HDZero side has been tested only on
  synthetic signals (continuous OFDM 27 and 17 MHz wide, as Divimath describes HDZero), so a real HDZero may go
  unnamed, or be named Digital, until it has been tried. fpvDROID's own tests are synthetic too: none of it has
  been tried yet with the adapter on a real DJI or HDZero transmitter.

  It also recognises **5 GHz Wi-Fi** networks, the most common thing in the way at 5.8 GHz, and marks each one on
  the graph as a span of its own, named at the top (**Wi-Fi 149**, or **Wi-Fi 100–112** for one of 80 MHz), with a
  chip after the others that says whether it is **in use** (on the air 5 % of the time or more) or **idle**. A
  network is a channel of the Wi-Fi grid whose whole 16.6 MHz lights up at once, evenly, in bursts, and goes quiet
  again: each retune's 12 ms are looked at a tenth of a millisecond at a time, in the same slices as the digital
  signals (it adds about 0.02 ms to a retune on a PC: `kp_wifi_tests --time`). Analog video (a few MHz wide at any
  instant, its sync pulses there all the time) and a digital link that never stops are not taken for one. An idle
  network only sends its beacons (a few tenths of a millisecond, ten times a second), so it barely shows in the band
  picture, but takes its channel as soon as someone uses it. It is only caught now and then and may take a minute
  to show; every network seen stays marked for 5 minutes after it was last seen (and with the rest of the picture
  when the sweep stops), with dashed edges while only its beacons have been heard (a network of 40 or 80 MHz sends
  them on one 20 MHz channel, and lights its whole block only when it is in use). One in use shows in the band
  picture too, as something on the air: it lights its channel under the graph but has no chip beside the network's.
  Channels next to one another within one 40, 80 or 160 MHz block of the Wi-Fi grid read as one network. Every
  region's channels are looked for (36–177, the US plan, which holds Europe's): a router only uses what its country
  allows, so what is seen is what is there, and there is nothing to set. Not marked: a network right under a VTX
  that is on (that channel is taken anyway), a network so busy it is never off (it shows as something on the air),
  the shoulders of a strong network, the bursts that a VTX very close to the phone makes 10 to 45 MHz either side
  of it, and what the adapter itself makes of a network and a VTX: its third-order product, at twice the VTX's
  frequency less the network's, bursts with the network and is as flat as it, so it looks like one (a VTX on R3
  beside a network on 149 put a weak, idle "network" on 144 on a phone), and a channel there that is weaker than
  both is taken for it. Tapping a Wi-Fi chip tunes nothing. The radio lists the networks with the digital signals
  (`spectrum_json`'s "signals", of kind "wifi", in use or idle as "active"; a busy one's carrier has its kind). The
  idea comes from the channel analyser of [FPVDesktopWiFiReceiver](https://github.com/Pwn3dP4nd4/FPVDesktopWiFiReceiver).
- **View** — aspect ratio (an analog camera's, 4:3 or 16:9 for a widescreen one: an HDZero picture takes its
  VTX's, under HDZero's Modes), scaling (**Fit** the whole picture,
  **Stretch** it to the screen, or **Crop** it to fill the screen), size (20–150 %), and **Goggles**: the
  picture twice, side by side, for goggles that hold a phone. Goggles have a size of their own (in place of
  the screen's), and to line the two pictures up with the lenses an eye spacing slider and a horizontal and
  vertical offset that move both together.
- **Picture** (`PicturePage.kt`) — Max screen Hz and Vsync, then what is for one system only, under a heading each
  that a tap opens (`SectionArrow`; both closed to begin with): Analog, and HDZero. Analog's first two are the comb
  filter (the picture's colour told from its brightness by one 3-line comb over whole lines,
  `native/dsp/line_separator.h`: sharper, no rainbow fringes on text and fine detail; NTSC is combed with the
  lines next to each line, PAL with the lines two away, and each first with the same line a frame ago, PAL's two ago
  (`native/dsp/frame_comb.h`), so that leaning edges, an OSD's arrows and icons, are not drawn green and purple by
  turns; off, a 3 MHz low-pass and a notch, which saves processing only on a core without 16-bit floats) and smooth
  lines (no stair steps, no shimmer: `Deinterlacer`, `native/dsp/deinterlace.h`: the lines between a field's are
  interpolated along edges, and then made as bright as the picture before has them, which is the other field's own line
  there, as far as nothing moves. With the interpolation alone an OSD's level edges change by 84 levels from picture to
  picture, on a strong signal; with this by 17 on one flight and 42 on another). Both are on by default, work on every
  camera, and neither adds delay. (The first and the last lines of the frame are black, 4 of NTSC's 484 at either edge
  and 2 of PAL's 576 at the top: cameras have picture there in one field and not in the next, which flickers.
  `native/dsp/video_std.h`) **Hide static rows** (on by default, no delay either;
  `PictureOpts::hold_frames`, `native/dsp/torn_lines.h`) shows a line torn by a short burst of interference (noise in its
  blanking and across a stretch of its picture, as a Wi-Fi beacon makes) as the picture before had it, one frame or
  two in a row at most, as set (two by default), while such lines are rare, so a weak signal's noise is still shown
  as it is; a line that is noise from end to end (a dropout) is held the same way however many there are, and so is one
  with nothing on it, no sync pulse and no picture (a stronger carrier that is not modulated, as a transmitter's that is
  just coming on: a flat bar across the picture). The picture
  before is the other field's, a 60th of a second old. A line with samples lost shows it too, with this off as well.
  Off saves its share of the decoding (on a PC about a tenth). **Auto levels** (on by default, no delay;
  `PictureOpts::auto_levels`, `native/dsp/picture_levels.h`) draws the camera's own darkest and brightest, learned from
  the picture on a clean signal, as black and white, in place of black at blanking and white 2.5 sync depths above it
  (PAL: 2.33); the range only widens, and stays in use on a weak signal. The OSD, whiter than the camera, is kept out of
  it: its strokes are too thin to count for white, and what stands apart from the picture's other brightnesses (a bold
  logo, a window in a dark room) moves white up while it is there, and for good only if it stays
  (`native/dsp/passing_white.h`). Off, the standard's levels at once; on again, the range as
  learned, eased in over half a second. It costs 1 to 3 % of the decoding on a Pixel 8 Pro. **Noise filter** (on by
  default, no delay, with the comb filter only; `PictureOpts::noise_filter`, `native/dsp/noise_filter.h`) takes the
  signal's noise out of the level parts of the picture. An FM signal's noise grows with the frequency, so a sky is
  mottled purple and green and has a fine grain while the sync still reads clean (a quad 90 m off on 10 mW: sync snr
  110 to 140). How far it goes is set by the colour path's noise over the bursts (`BurstLock::noise`): next to nothing
  on a clean signal. The colour (`NoiseFilter::colour`) is smoothed along the line and down the field over neighbours
  of the same brightness and colour (not a noisy signal's, which `native/dsp/colour_cells.cpp` follows with the
  switch off as well). Of the brightness (`NoiseFilter::brightness`) the fine detail is turned down to
  a half at most, where it is no stronger than the noise, and a row is blended with the one above where the two
  differ by no more than noise. So edges, grass and OSD text stay. MEASURED (2026-12-22, LG G7, `kp_replay --comb
  --smooth --hold-torn --auto-levels` on a Cortex-A75, five rounds by turns, ms of decode() per second of video): on a
  noisy signal (26 dB CNR) 401 -> 457 (+14 %), on a clean one 386 -> 404 (+5 %); with the comb in 32-bit floats,
  noisy, 519 -> 603 (+16 %). **Weak signal recovery** (on by default, no delay; `PictureOpts::follow_carrier`,
  `native/dsp/carrier_track.h`) works while the channel filter is in, on a signal under some 15 dB. An FM discriminator
  loses a carrier that is less than 10 dB over the noise in its band; this follows the carrier by what the line in hand
  and the lines before say of it, turns the signal back by that, and gives the discriminator only what is left,
  through a narrower filter. Shapes and lines come out of the static, down to about 0 dB. Between 6 and 9 dB some fine
  detail goes with the noise, but not the OSD's thin strokes: where that filter takes more off than the noise there
  would have, the signal goes on as it was (at 8 dB its letters keep 80 of 100 of their contrast, as with the switch
  off; 64 without that). The price is some grain, the most of it beside a transmitter 35 dB stronger, whose leaks look
  like strokes: the letters keep 88 for 81 there, and the picture as a whole is further off (SSIM 72 for 73, moving 73
  for 76). It leaves off where there is no carrier at all, so that a signal that went is seen to be gone, and says
  which stretches of a line are noise more than signal, for Hide static rows. How strong the carrier is it reads off
  the noise beside the channel or, where a strong transmitter is there, off the signal's own envelope
  (`native/dsp/carrier_strength.h`). MEASURED (2026-12-24, LG G7, 40 MS/s, ms of demod() per second of signal on a
  Cortex-A75): 334 in a deep fade, 258 at 5 dB, 103 on a strong signal, where it is not at work. Demodulating has a
  thread of its own (`native/radio/analog_watch.h`). Two more are about the delay itself. **Max screen Hz**
  (on by default) holds the display in its fastest mode while the app is in front, with or without a picture
  (Battery Saver, heat and the phone's own refresh-rate setting can still cap it), and says under it what rate
  the screen runs at; off, the display is asked for the camera's field rate, which suits a screen that has such a
  mode. **Vsync** (off by default) shows each picture whole, once its field has ended; off, each part of the
  picture goes up as soon as its lines are decoded, a strip of 32 lines at a time (HDZero: 10 picture rows, 80
  lines, [HDZero](#hdzero)). Where the phone's graphics
  allow it, each strip is drawn straight into the buffer the display is showing, past the compositor: on a Pixel
  8 Pro at 120 Hz the top line is then drawn 5 ms after the adapter took it, where the compositor shows it after
  34 ms (the app's own readout), for a quarter of a core more. Each strip still hands that buffer to the
  compositor, so that it and the display know it changed: with the compositor taking it at every refresh instead
  (EGL's auto refresh, up to v0.1.1), Android passes such frames on as unchanged, and a Pixel 10 Pro XL showed a
  still picture until the screen was tapped. The swap comes before the wait for the GPU: with ANGLE as the phone's OpenGL
  ES a swap after it does nothing (`native/render/front_buffer.h`). The first strips are checked to reach the compositor.
  Where they do not, the log says so and front-buffer drawing is left. There, and on phones without it, the strips go to
  the compositor once a refresh. The
  Signal tab's numbers include the picture's delay, from the adapter taking its top and bottom lines to the display, and
  say when the picture is drawn straight to the screen. Those two are medians; `5% over 21 ms` is what one strip in twenty
  takes longer than (with Vsync, one picture in twenty). The log's `screen` line, one every 10 s, has it of every strip in
  them: the median, 95 %, 99 % and the worst (`native/render/latency.h`). HDZero's **Show OSD** (on by
  default): the flight controller's OSD drawn over an HDZero picture ([HDZero](#hdzero)). HDZero's **Hide bad blocks**
  (on by default): blocks of an HDZero picture received badly are read again to fit the picture around them, or keep the
  picture before for a few frames, instead of flashing; off saves up to a tenth of the decoder's work on a weak signal
  ([HDZero](#hdzero), hiding blocks received badly).
- **Signal** — sample rate (Auto, 40 MS/s or 20; 20 for a USB link that cannot carry 40. Auto, the default, runs
  at 40 and falls back to 20 by itself when 40 keeps restarting or losing blocks past the first 10 s of watching (one
  spell of lost blocks is let pass, and so are any while there is no picture: `LostBlocksRule`,
  `native/radio/fallback_policy.h`; on a computer only a loss that is kept up counts, `LossKeptUpRule` there, and the
  next channel tries 40 again, once),
  and stops doing so for the session once 20 has locked up on that phone, where 20 is the worse of the two; 40
  never falls back), USB mode (`UsbMode`: Auto, USB 3 or USB 2, what the adapter is asked for when it is plugged in,
  [below](#video-over-a-usb-2-link)), diversity (Combine, the default:
  both antennas combined, fit two, though a missing one drops out by itself, by the weights with the most signal for
  the noise, part of which the adapter's USB 3 link puts on both alike and is taken off
  (`native/dsp/antenna_weights.h`); on an LG G7's fast core it takes 12 % of the core at 40 MS/s, on a thread of
  its own beside the demodulator's and the decoder's. Best: the cleaner antenna alone at a time, judged on an
  eighth of each 2048 samples, changing over when the other's SNR is 1.5 dB better with each counted up to 15 dB,
  the carrier's phase carried through the change; there it takes 11 %, and on a phone whose cores have no 16-bit
  floats half of what Combine does. With Blind spot repair at work Best has both paths read and repaired whole;
  without it, of the path not in use only the eighth that is judged is read. There is no Off, antenna A alone: Best
  costs little more and rides out a fade on A. A phone that
  had Off saved, or the old switch off, gets Best; the switch on, Combine), tune beside the channel (keeps
  the picture off the chip's DC point; at 40 MS/s only: at 20 the stream is too narrow and the radio stays on
  the channel), blind spot repair (there, and without tuning beside the channel, what the chip's DC filter does to
  the picture is undone in the samples instead; on unless switched off, which saves a slower phone the work; see
  `KP_DC` below), gain (automatic: 30 dB, where a weak analog signal is clearest, back up at once when the stream
  falls, and turned down 15 dB at a time after it has stood at the receiver's ceiling for a second, up to 4 s when
  a step down was soon undone; held at 30 dB at 40 MS/s with tuning beside the channel, where the ceiling costs the
  colour little, `native/radio/analog_gain.h` and `gain_control.h`, how its numbers were chosen
  `docs/analog-gain.md`; or by hand), and a line of numbers
  (USB speed, the gain in use, processing load, drops, restarts). On an analog watch the line's `stream N counts` is
  the size the gain goes by: the stronger antenna's samples, rms, less their DC line (the adapter's offset, about 10
  counts at any gain), in the counts of the recordings (int16 / 16); Auto turns the gain down from 800 and up from
  50 after 0.15 s (at once from 18).

  Under the numbers, **Developer options** shows seven more rows (`DevOptions.kt`). **USB check** (`UsbCheck.kt`) streams
  for 60 s at 40 MS/s and 60 s at 20 in an analog watch of the channel watched last (`Radio::stream_test`), and saves
  `fpvdroid-usb-check-YYYYMMDD-HHMMSS.txt` to **Download/fpvDROID**: for the phones whose USB link gives trouble, in
  their owners' hands. A rate's minute (`RateCheck.kt`) runs from its first block, whatever happens then: the adapter
  lost and opened again (`UsbLink` does that) is time without data, and the check goes on for what is left. A rate is
  over after its minute, or after 30 s if no block came; the check is over after both, or 10 s after the link gave up on
  the adapter, or at once where it had given up before the check began. It saves a report in every case but when it is
  stopped or the app is left. The file begins (`UsbReport.kt`) with the result, the phone and its chip, what is plugged
  in and the core that serves the USB's interrupts (`native/radio/usb_core.h`), then each rate's figures side by side
  (`native/radio/stream_test.h`: the share of the data that came, the seconds something was lost in, the longest wait for
  a block, what the receiver counted meanwhile), what happened when, with the phone's heat and clocks as each rate began
  and at the end, and the logs.

  40 MS/s is judged as Auto judges it (`RateEvidence`, Auto's own): by a second spell of lost blocks beside a picture, or by
  restarts, after its first 10 s. That is no rule for 20, which has no slower rate to go to. Either rate fails if the stream ended
  for good though the adapter was there, if no block came, if more than 0.5 % of its blocks were lost (one with holes
  counts by its missing quarters; where the stream tells of no loss but fewer came than the time had, those are lost
  too) or if more than 5 % had old samples in them. Those two limits are a choice, not a measurement. What says nothing
  of the rate is kept out and said by itself: the adapter pulled or no longer answering, its port reset by Android, and
  the blocks that came but that one of the app's threads was too slow for, the DSP thread (`Bank::passed_over`) or those
  after it (`decode_dropped`). A rate that streamed for less than 30 s has not shown that it holds, and then no rate is
  advised. The report has how many of its seconds had a picture (`picture_s`), as some phones drop blocks only without one.
  An HDZero transmitter never has: the watch is an analog one. No capture runs beside the check: it would load the phone
  that is being measured.

  The banks are decoded as in any watch, whether or not a transmitter is on, because the link depends on it: a phone
  clocks its cores by their work, and the thread that collects the adapter's transfers is slower with them. With the banks
  only counted, an LG G7 lost 17 to 34 % of them at 20 MS/s to the adapter's lock-up, in each of four tests, where a
  watch at 20 MS/s lost none (`patches/c2h-wedge.md`).

  The other rows' work is `DevTools.kt`'s. **IQ
  capture** saves the next 2, 5 or 10 s of the watched channel, both antennas, as the adapter sends them, with the
  app's logs, as one `rec-YYYYMMDD-HHMMSS.zip` in **Download/fpvDROID** (MediaStore: no permission asked, the app sees
  only its own files there), where the phone's file app shows it and it can be shared. The radio makes its debug
  recording (`native/radio/recording.h`, which the `record` extra also asks for: `.pk48`, `.seq`, `.json`), its
  samples written straight into that zip (below), on three threads: the DSP thread copies each bank's words (320 MB a
  second at 40 MS/s) onto a queue (64 MB); a packer packs them losslessly as wifi-sdr's pk48
  (`native/radio/capture_pack.h`, with wifi-sdr's own `src/pk48.h`: its file header, layout 0; 1.3 to 3.3 times
  smaller, a strong signal the least) into 4 MB chunks held in memory, up to half of the phone's free memory
  (`MemAvailable`) and 1 GB; and a writer writes the chunks out as fast as the storage takes them, after the stream
  part of the capture has ended if it must (the Signal tab then says "Writing to the phone"). Up to 1.1.0 the DSP
  thread wrote the samples as two `.cs16` files, packed only once the recording had ended; on an LG G7 Android took
  the first 3 s of a 10 s capture into its cache, then held the DSP thread up on every write, and the live stream and
  the recording lost half of every 100 ms from there (19 % and 38 % of the banks, 2026-12-20). Now the DSP thread
  never waits: only when the memory is full too does a bank find no room on the queue, and it is left out of the
  recording alone, counted in its `.json` (`"left_out"`), and missing from its `.seq` as a bank lost on the way; the
  Signal tab says what share of the capture was left out. The writer also sends what it has written to the storage
  32 MB at a time and lets it go from Android's cache once it is there, so that a capture does not fill the cache
  (2 GB for 10 s of a strong signal) and the phone does not reclaim it while the stream goes on. MEASURED on the
  LG G7 (2026-12-20, 10 s captures at 40 MS/s, Combine, gain 30; banks missing from the `.seq`, and lost by the live
  stream; logs/recq in the worktree it was made in):

  | 10 s capture | noise (stream 15-23 counts) | strong NTSC on R8 beside the phone (1100 counts) |
  |---|---|---|
  | 1.1.0 (`.cs16` from the DSP thread) | 20.3 %, first hole at 4.1 s; picture lost the same | 32.8 %, first hole at 1.4 s; the same |
  | queue + packer + writer, RAM held | 0 | 0.2 % (78 banks), 0, 1.2 % (one hole of 618): stalls of the DSP thread |
  | ... and the cache let go | 0 | 0, 0 |

  The G7's storage took the packed stream as fast as it came, 1.4 GB (noise) to 2.3 GB (strong, 1.39 to 1) in 10 s,
  with at most 16 MB held in memory. The DSP thread's load rose from ~60 % to 70-95 % while it recorded (the other
  two threads and the kernel's writing share the fast cores with it). The app
  asks the radio how its recordings stand at each refresh, whatever the adapter is doing (`Radio::recording_json`:
  the request waiting, the one under way and how far it has got, and how the last one ended: whole, cut short by the
  adapter closing, its `.json` then saying `"cut_short":true`, or not begun because its file could not be opened).
  The zip (`CaptureZip.kt`) is begun before the radio is asked for the recording: a file in Download/fpvDROID that
  other apps do not see yet (MediaStore's `IS_PENDING`), with room for the header of its first entry, `NAME.pk48`,
  stored. The radio is given that file, writes the samples behind that room, and counts their CRC-32 as it goes
  (`native/radio/crc32.h`: with the CPU's own instruction where it has one), which its `.json` then says with their
  length (`"pk48_bytes"`, `"pk48_crc32"`). Once the recording has ended (written out), a worker writes the header,
  puts the `.json` (in the keys `wsdr_probe` writes for pk48: `"format":"pk48"`, `"path":"ab"`, `"dma":4`, the radio's
  `bank_samples` and `samples`, the last bank being filled out), the `.seq` (these two come from the app's own folder)
  and the logs behind the samples, then the zip's index, and publishes the file (`CaptureFiles.kt`). So the samples are written once. Up
  to 1.2.2 the recording went into the app's folder, and the zip was a second copy of it, made once it had ended: 7 to
  29 s for 1.3 to 2.4 GB on the LG G7 (2026-12-24), with the storage's queue so full that whatever else had to read or
  write waited behind it, up to 16 s for one of Android's own files. The app was among them: the code that closes the
  menu, not run for the minutes the captures took, had been dropped from memory for the gigabytes going through, and
  the menu stayed up over the full-screen picture until it had been read back. MEASURED on the G7 (2026-12-25, a
  debug build, the app's recorder fed made-up samples of a strong signal's size, 2.4 GB a 10 s capture): from the end
  of the recording to the zip saved 13 to 35 s with the second copy and 2 to 5 s without; the menu, closed for the
  first time during the fourth capture of a series, gone after 0.42 and 1.03 s during the second copy, and after 0.22 to
  0.24 s without it, also while recording.

  A capture asked for while nothing is watched (a scan, a sweep, no adapter) begins with the next watch, and until then
  Cancel takes it back (one the radio has already begun runs to its end). It is not begun without room for the
  recording unpacked at the sample rate set and 200 MB more. One that fails, or that the app is closed during, leaves
  no zip behind (one that Android kills the app during does: a hidden, unfinished file, which Android clears away in
  time); the `.json` and `.seq` that the radio ends after the app has closed go when the next capture begins.

  **Show IQ capture button in fullscreen** (`Settings.captureButton`, off by default) has the same button under the
  Record button too (`CaptureButton`): `DevOptions.overPicture` gives it what the menu's says and does, and for 5 s after
  a capture how it ended.

  With **Repeat captures** on, Capture begins a series (`DevTools.kt`): each capture is asked for 2 s after the one
  before is saved, which is when its zip is published and its bytes are on the storage (`DevFolder.kt` syncs the file:
  Android would else go on writing it from its cache into the next capture). So no capture is taken while the phone
  still stores another. Stop ends the series: a capture under way runs to its end and is saved, one still waiting for
  samples is taken back (its button says Cancel). A series also ends with a capture that could not be made or saved,
  for want of room most likely, and the row then says which it was and why ("Capture 4 · Not enough room on the
  phone"). One cut short by the adapter closing is saved, and the next waits for the adapter to be back. The app
  follows its captures only while it is on screen: a series left in the background goes on when the app is back.

  Unzipped, `kp_replay`, `hdz_replay` and `kp_sim` read the `.pk48` (`native/tools/iq_file.h`) as path A by its
  name and as path B by `NAME_b.pk48` (`hdz_replay NAME.pk48 --b NAME_b.pk48`), and wifi-sdr's `tools/pk48.py` reads
  it as it is (a capture of fpvDROID 1.0.1 has no file header, which `pk48.py` now wants; `iq_file.h` still reads
  it). How it was chosen (2026-12-17, lossless every one; 1 s of the app's recordings with both antennas, the size
  of the two `.cs16` files over the packed one; speed on one core of the Pixel 8 Pro):

  | Recording | pk48 | zip (deflate -1) | zip (deflate -6) | pk48, then deflate -1 |
  |---|---|---|---|---|
  | analog on the G7, gain 15 / 30 / 45 | 3.27 / 2.75 / 1.98 | 2.70 / 2.22 / 1.65 | 3.22 / 2.49 / 1.74 | 3.57 / 2.94 / 2.09 |
  | HDZero 540p90 crop, Pixel, gain 21 | 2.20 | 1.85 | 1.98 | 2.30 |
  | HDZero 1080p30, Pixel, gain 0 (strong) | 1.64 | 1.44 | 1.48 | 1.68 |
  | an empty channel, gain 15 | 3.18 | 2.62 | 3.10 | 3.46 |
  | MB of `.cs16` a second, Pixel 8 Pro | 1780 to 1820 (1040 on a middle core) | 75 to 85 | 5 to 6 | 90 to 110 |

  So for 5 s at 40 MS/s (1.6 GB) pk48 leaves 0.5 to 1 GB (on the G7's field captures 2.1 to 1, and 1.3 to 1 for a
  strong signal close by). In 1.1.0, which packed after the recording, the whole save (reading, packing, the zip into
  Download/fpvDROID) took 0.9 s for 1 s of capture on the Pixel 8 Pro (2026-12-17). Zip's deflate alone took 20 to
  28 s for 5 s and left a fifth more, its default level minutes. Deflate over the pk48 adds ~7 % for ten times the
  time: the samples are stored in the zip as packed. The comparison tool and its runs: `logs/devopts/pkcmp.cpp` in the worktree it was made
  in (not in the repository).

  **Logs** saves `fpvdroid-log-YYYYMMDD-HHMMSS.txt` there: the app's version, the phone, its Android and the app's
  settings, then `fpvdroid.log` (its last 16 MB) and Android's log of the app (`logcat -d`, the app's own lines: a
  crash's stack is there). **Open** shows the folder (`DevFolder.kt`).

A scan marks a channel as found when a picture locks on the signal there. A strong analog transmitter close by (a
quad on the table next to the phone) can show a copy of itself a few dB weaker beside it, whose picture locks too:
FPVDesktopWiFiReceiver measured one on R3 at 5731 MHz with a copy at 5743 MHz, which it listed as A7. So a signal
within 15 MHz of one at least 2 dB stronger is taken for that one's copy: it is not marked, and the scan never tunes
it. Two real transmitters that close would spoil each other's picture anyway. The chosen channel is the exception:
whether a signal there is a copy cannot be told for sure, so it stays marked beside the stronger one, and the scan
does not move you from it to another transmitter.

The status at the top left says what the adapter is doing. Nothing there needs attention unless it says so:
a radio that does not start, or stops delivering samples, is closed and started again by itself, on the
channel it was on. On some phones' USB 3 ports (a Pixel 8 Pro's, for one) the chip's USB data path locks up
every few seconds to minutes (wifi-sdr's "C2H wedge", FINDINGS §4), and only opening the adapter again brings
it back: that is done at once, a gap of about three seconds without the menu coming up (the last picture
stays up, dimmed, until the new one comes), and when it keeps happening the status says that another phone or
adapter may hold up better. A USB link that fails for a moment under the stream (a Galaxy Z Fold8's did every few
seconds to minutes) is waited for, up to half a second, and costs a stream restart (below) if the adapter answers by
then. When it was the phone that reset the USB port, that restart does not count towards Auto's going from 40 to 20 MS/s.
An adapter that has not answered, and is still plugged in (the radio's "adapter
lost" with Android still listing the device: seen on a Pixel 8 Pro, where the same device opened without
trouble a moment later) is opened again the same way, up to three times in two minutes; after that, or when the
adapter is no longer listed, it is a failure like any other: the menu, a wait, and for one that keeps dropping
out the advice to unplug it and plug it back in. A stream restart, which is what a fault costs that the stream
cannot get over in place (the first lock-up after the app starts, mostly; a slip in its framing costs a block or
two instead), leaves a hole of 55 to 100 ms; the frame torn by one is not shown (the one before it stays up), at
most twice a second, and the decoder is told, so that it takes the next field where it finds it and not where the
stream before had it due (`AnalogDecoder::restarted`). While watching it also says when the phone is not keeping up, and
what to switch off: when
a block of samples is lost in the app's own queues, when a processing thread has no time to spare, or when
the adapter's stream gives up on three blocks within about five seconds while a processing thread is more than
four fifths busy. Blocks the stream loses while the processing has time to spare are the adapter's link
stalling by itself, as it does for a moment every few minutes on some phones (ten to forty blocks in one go):
those are only counted, under Signal, since nothing the advice names would help. When the picture goes away
for such a reason while the menu is closed (the adapter
unplugged, the radio being started again, a reopen at once that did not bring the radio back: the picture kept
for it is let go then), the menu opens by itself to say so, and closes again when the
picture is back unless it was touched meanwhile. The adapter is let go at once when the screen goes off, and
after 30 s behind another app (a quick look elsewhere comes back to the picture without the bring-up); it is
opened and tuned again when the app returns. The screen is held on (FLAG_KEEP_SCREEN_ON) only between onStart
and onStop: on a phone with no lock screen (the LG G7) the window counts as shown while the display sleeps, and
the window manager kept its screen wake lock in the app's name all that while, which Android's battery pages
report as the app's background use. Letting go of an RTL8812BU powers its chip down and lets its USB 3 link sleep
again (a session has the chip refuse U1 and U2), both once fpvDROID's patches and now devourer's and wifi-sdr's own
(patches/README.md, with what each saved on the LG G7).

An adapter comes up at USB 2 when it is plugged in, and is asked for USB 3 once (it restarts itself as a USB 3
device; the request is repeated for every adapter newly plugged in, also one changed while the app was in the
background). On a cable or port without USB 3 lines it comes back at USB 2, and its chip remembers having been
asked until it loses power. The radio then runs there ([below](#video-over-a-usb-2-link)). The Signal tab, and the status
line where an HDZero channel is picked, advise plugging the adapter in again before blaming the cable, since that is the
one thing that makes the chip try again, and a link that fell back to USB 2 on a good cable has come back that way.

Dragging the Size slider or a goggles slider makes the menu step aside and shows the picture sharp, so the
change can be judged as it is made.

## Video over a USB 2 link

What the app falls back to where the adapter was asked for USB 3 and the link is still USB 2 (`UsbLink.usb2`): analog in
black and white, Scan and Spectrum, no HDZero.

On some phones the adapter never comes back from the switch (a Galaxy S24 FE, every time). **USB mode** on Auto therefore
counts the chances left (`usb3_chances`, `Settings.usb3Chances`): each loss takes one, and with none left a plug-in goes
without the switch, on USB 2. A phone has one, and two once it has had the adapter at USB 3. The count is kept with the
settings, as the next plug-in may find another launch of the app. An adapter that ran on USB 2 gives one back when it is
unplugged, so that the plug-in after it asks again: a new cable or a system update gets its chance. (If the app is closed
by then, one plug-in later.) USB 3 asks at every plug-in, USB 2 at none. A change interrupts no picture: it waits for the
next plug-in, or towards USB 3 for the adapter to be opened again for some other reason. (Back to USB 2 only a plug-in
will do: the chip keeps the mode it was put in until it loses power.) The computer app has no such setting.

USB 2 carries 5 MS/s of the adapter's samples in a row (40 MB/s), or more of them in bursts, a bank of 8192 at a time:
about 12 % of the time at 40 MS/s. `Receiver::open` measures the link, but 5 MS/s it stays however slow that reads
(`need_continuous`, patches/README.md): under it there is no picture to be made, and with blocks lost on the way there is.

A link can be too slow for even one. A bank counts only if it has shipped before the ADC is back at its end, two banks' time
(3.3 ms) after it is due. A Motorola moto g56 5G (USB 2 only; a user's log of v1.2.2, 2026-12-25) takes 8.5 ms, 7.7 MB/s: 14
opens, five starts each, and no bank. The chip's slowest rate would allow 6.6 ms, so no setting helps. The app used to open
the adapter again and again there. Now the radio says so once the receiver has given up on such a link (`kUsb2ShipMostUs`;
`stopped` is `usb2_too_slow` in the status, `usb2_mb_s` what the link carries), and `UsbLink` stops with the reason on the
status line until the adapter is plugged in again or Try again is tapped (`failForGood`).

**The picture** (`native/dsp/unfold.h`, behind `FrontEnd` where the stream is 5 MS/s). An analog signal swings over 7 to
8 MHz. Through the chip's 5 MHz filter, wifi-sdr's own pick at this rate, most of that is lost and the picture falls to
pieces. Through its 20 MHz filter (`RxSettings::narrow` off) all of it is there, but each sample's frequency is only known
but for multiples of 5 MHz. The `Unfolder` finds the lines in that first (the sync and the porches are stretches of one
angle a line apart), which leaves near black against near white to be told, 5 MHz apart, by the way the signal gets there
and back. The subcarrier is past half the rate: black and white only.

Each line is unfolded from its own sync tip, and all come out at one level (`Unfolder::look`, since 2026-12-26). Many
transmitters' video inputs are AC-coupled, so their whole signal moves with the picture's brightness, by a sync depth and
more within a field. The unfolder went by the average of the last 24 lines and had about 1 MHz of room under the tip: with
such a signal it put the sync itself at the wrong multiple, took picture lines for the field sync's, or found no lines at
all. Real recordings with such levels (NTSC, 20 MS/s, every fourth sample of them as USB 2 has it), before and after, with
the same recordings at 20 MS/s beside them:

| Recording | Lines locked before | After | At 20 MS/s | Samples at the wrong multiple, before and after |
|---|---|---|---|---|
| `lit-strong`, sky over ground | 81.3 % | 96.6 % | 96.6 % | 1.4 to 1.5 %, 0.6 % |
| `lit-now-1`, the same camera | 92.0 % | 96.5 % | 96.6 % | 1.4 %, 0.6 % |
| `led-7hz`, a light flashing in the picture | 91.0 % | 96.6 % | 96.4 % | 0.7 %, 0.6 % |

The first had a dark band across the picture, some 80 of its 484 rows, which is gone. Recordings whose levels keep still, and
the weak flight, came out as before or a little better, in about the same time.

**Every second bank lost.** A link has to ship a bank in the 1.64 ms that the next one takes to fill. One that is a little too
slow loses not a few banks but every second one: the chip skips a bank it cannot begin in time. A Samsung Galaxy A72 (USB 2
only) takes 2.01 ms, 33 of the 40 MB/s, by its owner's log of v1.3.0 (2026-12-26): 305 of the 610 banks a second lost, none
stale or with holes. Their clip of it shows it: half of the rows are refreshed in each field, 25.6 lines and a gap of as many
by turns, across bars of black and bands of other brightness. Lost banks went into the unfolder's averages as samples of
nothing, and field sync lines, a few among 24, were most of those that were left. Since then it goes by the lines that came,
and by none of the field sync's. On a PAL recording with its levels made to jump once a field, as that transmitter's do, and
every second bank dropped: 57 black rows a picture before, 2 after (the picture's own two), and brightness off by 33 of 255
from row to row before, 3 after. The picture moves in steps, as each row is new only half of the time.

Not explained: in that clip up to 4 % of the pixels in the first and the last quarter of each bank are short black or white
dashes, 0.3 % in the middle. The same loss made from recordings has none of that, so they come with the samples. An IQ capture
from such a phone would show how.

Measured against the same signal's own frequency at 40 MS/s (samples at the wrong multiple): 0.1 % on two camera
recordings with noise added to 10 dB; 0.2 % on a clean PAL one with an OSD, 2.8 % on that with noise added to 10 dB; 6 % in a
weak flight, the clicks of its own noise at 40 MS/s among them, and about 0.2 % of the picture in patches. An OSD's white
strokes, 4 to 5.5 MHz over black, are the hard part: some 8 % of them come out dark on the clean recording and over 40 % in
the weak flight. Two levels 5.0 MHz apart are one and the same in the stream, and no rule can tell them. The noise costs
about 3 dB against USB 3.

On an LG G7 (2026-12-23, an NTSC VTX close by, no OSD): 60 pictures a second, 96 to 97 % of the lines locked for a minute,
no block lost after the start, the demod thread 56 % and the decode thread 37 % of a core. On a Lenovo TB336FU tablet the
same day the link stays at USB 2: asked for USB 3 the adapter was back after 0.8 s, and the radio ran 3.2 s after opening
it again. 60 pictures a second, 96 to 97 % of the lines locked, no block lost, demod 48 % and decode 28 % of a core. Not
measured: a weak signal live, an OSD live, a flight.

**The antennas** are combined as ever, but the stream has no room beside the carrier for noise by itself, which the weights
and the readings go by on USB 3 (`antenna_weights.h`). Their noise is taken for equal and unrelated, and each antenna's signal
to noise is read by its envelope, as Best has it (`Combiner::read_envelopes`). On real recordings, every eighth sample against
all of them: within 0.5 dB of what Best reads at 40 MS/s, 6 to 16 dB.
Combine reads higher there: by up to 2 dB on the weak ones, by 10 on the strong one.

**The spectrum** sweeps in bursts at 40 MS/s, 30 of them a step (`kBurstSpan`). HDZero and Wi-Fi are told as ever, from
slices shorter than a burst. DJI is told by its 2.5 ms frame, which does not show in bursts, so it is drawn and not named
(`DigitalScan::step`, `in_a_row`). On the G7 a step takes 0.18 s: about 2 s for a pass of the 5.8 GHz band's 11.

**The scan** takes the same steps in bursts, which show where signals are and not what they are, and then tunes to each
at 5 MS/s for the unfolder and the usual sync check (`ScanCandidates`, `Radio::folded_scan_tries`). HDZero, 17 to 27 MHz
wide, cannot be received over USB 2 and is not looked for. On the G7, with an NTSC VTX close by on R8, four scans of four
found it from another channel in 8 to 10 s, 0.35 to 0.5 s of that to tell it is video; a packet radio at 5730 and 5734 MHz
and up to four weaker signals were looked at and passed over.

`kp_replay` takes a 5 MS/s capture as it is. `KP_SIM_USB2=1` gives `kp_sim` a USB 2 link, bursts and folding included.

## Android DVR

**Record** at the top right of the full-screen picture starts an MP4 once NTSC, PAL or an HDZero mode the
decoder takes has locked (`VideoStd`, `RadioStatus.kt`: the HDZero modes of one raster and rate are one; the clip's
rasters for each are `DvrFormat.sizes`).
The DVR tab's Auto-record (off by default) starts and stops clips on the signal (`DvrControl.kt`). The UI's status
poll requires a second of continuous lock to auto-start. The renderer publishes a generation
when a picture arrives or starts fading to its no-signal card (no frame for 1.2 s), so a loss between polls still
restarts that second. Auto-record makes one clip of a reception. Both are over once the picture has been away for 10 s,
at once when it is back in another standard or HDZero mode, and when the radio sends it elsewhere (below; opening the
adapter again after a USB fault is that too, though it takes only seconds). Until then the clip goes on through every
loss, and one that was stopped by hand or failed is not followed by another. The 10 s count from when the picture
leaves the screen. For analog that can be 5 s after the signal has gone, as the decoder coasts (`DecoderOpts::coast_s`),
and the snow of those seconds is in the clip. After it nothing goes into the encoder, and the pictures have their
capture times: a player holds the last one over a gap, and a clip stopped during a loss ends with its last picture. With
Auto-record off, a clip runs from Record to Stop through any dropouts. The tab also counts the clips in
Movies/fpvDROID (MediaStore; the app asks for no media permission, so only the clips this install made)
when it opens, when the app comes back and after each save, and its Open shows the folder in the phone's
file app (DocumentsUI by name, as other apps can also offer to view folders and the phone would ask which).
Each clip has the decoder's lines at the camera's field cadence (about 59.94 or 50 pictures/s) and square
pixels: across, the decoder's 720 samples a line are resampled to the width that gives the shape View → Aspect
ratio has at clip start, so no player or editor needs to read an aspect from the file. (With the decoder's own
raster and the aspect in the MP4 alone, Android 10's muxer wrote square pixels anyway, its aspect keys being API
30, and Firefox reads no `pasp` box.) NTSC is 646 × 484 for 4:3 and 860 × 484 for 16:9, PAL 768 × 576 and
1024 × 576. HDZero's pixels are square where the goggles show the mode's picture at its own shape (720p60 and
960x720p60 with a 4:3 camera: 960 × 720; the 540 modes, always 4:3: 720 × 536, within 0.8 % of 4:3); the rest are widened as the goggles show them (720p60 with a 16:9 camera: 1280 × 720;
1080p30, always 16:9: 1920 × 1080). The shape is the VTX's, as its status packet last said it (`Settings.hdzWide`,
`DvrControl.kt` `wideFor`). The resize is Lanczos-3 (`render/dvr_resample.h`: weights worked out once a clip, a shader
on the input worker's context; at the same width it gives back the picture as it is). On a strong NTSC recording through x265 at 5 Mb/s, seen full screen, it costs 0.7 dB
PSNR against the decoder's own raster with its aspect in the file; a GL_LINEAR blit cost 1.9 dB, Catmull-Rom and
Lanczos-2 1.0 dB. Hardware HEVC is tried first, then hardware AVC. A candidate is accepted after the input
worker validates its EGL surface dimensions and draws once, before any sample is submitted. Within each family
every decoded row is tried first; the 480-line NTSC fallback (640 × 480 or 864 × 480, widths of 16s, for
encoders that ask for them) leaves out the outermost two rows at each edge, the picture then 0.8 % narrow or
0.4 % wide, and HDZero 540's 528-line one the outermost four. Each encoder candidate must support surface input,
the raster, field or frame rate and bitrate.

The pictures are not copied on the decode thread. Each finished picture goes to the screen (the frame sink) and
then, if it was shown, to the Radio's keeper (`PictureKeeper`, `video.h`; `keep_dvr_picture`, `jni/dvr.cpp`),
which swaps the decoder's RGBX storage for a spare from a small ring (`render/dvr_queue.h`) and so keeps the
picture. The decoder draws the next one into the spare; with strips, until it is whole, the lines below the newest
strip come from the picture kept (`Frame::rest`; both decoders' side of it is `PictureInHand`, `video.h`). HDZero's
decode thread (`hdz_watch.cpp` `Picture`) does the
same with a finished picture whose rows all came from the stream since its mode began. Its picture's rows otherwise
stay as the frames before left them, so it fills from the picture kept the rows a swap left behind or the stream
skipped (a strip lost to a full queue); a block it hides is decoded again from the cells it was last shown from, not
from the pixels (`blocks.h` `Hide`), so the spare's stale pixels never show. `kp_hdz_watch_tests`
`a_watch_keeps_pictures_for_the_dvr`: with whole frames and with strips the pictures kept are the whole-frame watch's,
none written to after the keeper took it.

The input worker (`Session::run`, native), in an EGL context of
its own, draws each picture resized into the encoder's surface and gives the storage back. It takes the picture from
the GPU, where the screen has put it already: after a present the screen's thread copies lines of its texture, on the
GPU, into a texture of the picture's own, one of four the two contexts share (`render/dvr_share.h`), fences ordering
the two. With low latency no moment has one picture whole in the screen's texture where the screen is late: the next
picture's first strips are there before this one's last. So the screen counts whose lines it holds (`ShownRows`,
`shown_picture.h`) and copies each picture's into that picture's texture, always after the present. A picture's lines
stay until the next one's come over them from the top, and every copy is time the strips after it wait, so a screen
that keeps up makes one copy a picture, of all of it, when its last strip has come; one that finds a quarter of a
picture or more at a look is behind, and copies the lines of the picture under way then as well.
The worker uploads only what that copy lacks: lines the next picture had come over before they were copied (a screen
most of a picture behind), and all of a picture the screen passed by or has not finished copying in 50 ms. Its
steps are `DvrTextures`' own (`take`: the screen's copy of a picture, or the worker's own texture with every line
missing; `fill`: the missing lines sent; `release`), so `kp_dvr_share_tests` runs the worker's code; the session
(`jni/dvr.cpp`) adds only when to wait for the screen. Its
context has the GPU's low priority, and a width that stays as it is is copied instead of resampled. The clip-end log
counts the pictures of each kind and the MiB uploaded. A full ring drops a recording picture immediately.
Capture timestamps preserve the gap on playback. A separate worker drains the codec and finalizes the
pending MediaStore file in Movies/fpvDROID. After the first picture an error only ends the clip: it is finalized with what
it has, and the message says why it ended (`DvrClip.drain`); only one that cannot be finalized is deleted. Less than 300 MB
free on the phone, looked at once a second, is such an error, and starts no clip: a full disk can cost the whole file, as
Android 10's muxer does not say that its writes fail. The radio's own calls that send the picture elsewhere (a scan,
another channel, a sweep, a stream test, idle, the radio closed: disconnecting, or leaving the app) end the clip
natively before they act (`end_dvr_clip`), and so does a picture of another size (a change of standard, or of
HDZero mode). The same channel tuned again for a setting (the sample rate, tuning beside the channel) keeps it, an
HDZero one too. The debug IQ recording for
`kp_replay` is separate.

HDZero's OSD is the app's own drawing, and it is not in the pictures: the decode thread keeps it as a layer beside them,
the goggles' own 1280 × 720 screen with their font's pixels as they are (`PictureLayer`, `dsp/picture_layer.h`; `OsdLayer`,
`osd_draw.h`), drawing again only the rows of characters that changed, and every frame names it (`Frame::layer`). The
screen and the DVR's worker each keep
a texture of it (`render/layer_texture.h`), to which only the lines that changed are sent, and lay it over the whole picture
in the shader that draws it: the screen always (`video_renderer.cpp`, a program of its own with one more sample a
pixel; pictures without a layer, analog's among them, are drawn with the program they always were), the worker in a
clip that records it (the DVR tab's HDZero: Record OSD, on by default, as it stands when the clip starts:
`DvrInput.begin`), after its resize. So the picture goes to the
GPU once, without the OSD, and a clip with or without it is made from the same copy of the screen's texture.
The decode thread waits for neither of the two: it draws a row of characters only while none is taking the layer's
lines, else with its next frame (`PictureLayer::draw`), and the two take theirs side by side.
`kp_hdz_tests` `the_osd_layer_follows_the_screen`: through changes of rows, grid and font the layer is what
`OsdPainter` draws on a clear screen, with no more than the changed rows' lines sent. `kp_hdz_watch_tests`
`the_osd_is_a_layer_over_the_pictures`: from a test VTX whose data link sends an OSD character (`hdz_tx.h`
`Options::osd_char`), whole frames and strips, the pictures kept are those of a watch that shows no OSD, and the
frames have the layer. `kp_dvr_share_tests`: on a GPU, the layer laid on by the screen's shader and by the worker's
is the characters written into the picture's own pixels (a layer of the picture's size, at that size, the same; enlarged or
resized the same where no character is near), and one of another size lies over all of the picture. An analog OSD is in
the signal itself.

Seen on the G7 (Adreno 630, driver V@415; 2026-12-16, 720p60 with a flight controller's OSD): the picture whole and
the OSD on it with front-buffer drawing, idle and recording, with Vsync on and in the menu's preview; in the clip
only where it is recorded. An earlier form drew the live picture in tiles in the wrong places there with front-buffer
drawing, as blending a strip did before v0.1.1: that form gated the layer by a second, small texture and chose
between two bicubic filters in the shader. Which part set it off is not known, so after a change to the screen's
shaders look at that phone's screen with Vsync off, not only at the clips. (Owed since 2026-12-23, when the bicubic
filter lost its four corner samples: off screen the G7's GPU draws the same pictures as before to 3 levels, whole, strip
by strip and with the OSD on them; into the buffer the display shows it has not been seen.) That driver also loses a
shader macro's
argument that has a comma in it, and has no GL_QCOM_binning_control.

The pictures go to a clip from when its encoder's surface has opened, not from the tap on **Record**: the
MediaStore file and the codec take a while to start, and pictures before then would only fill the queue and be
counted as drops. The input worker sleeps until the decoder keeps a picture or the clip is stopped (a semaphore:
the decode thread's post never waits), at the latest a tenth of a second. Both workers run at nice 10 on the
phone's slow cores (`kp::calm_thread`), out of the way of the decode, DSP and screen threads; the input worker
asks for them again each second, as the radio's threads do; MediaCodec's and MediaMuxer's threads, started by the
output worker, inherit its cores. Measured on the G7 (2026-12-15, HDZero
720p60 off the air, 960 × 720 HEVC at 10 Mb/s, strips, recording on and off by turns in one session; "upload": every
picture uploaded by the worker, as before 2026-12-15):

| | one antenna, upload | one antenna, the screen's copy | two combined, upload | two combined, the screen's copy |
|---|---|---|---|---|
| input worker, % of a slow core | 46 | 12 | 51 | 27 |
| uploaded in a 31 s clip | 4950 MiB | 85 to 360 MiB | 4900 MiB | 2100 to 2400 MiB |
| delay (top), not recording | 4.7 to 5.2 ms | 4.8 to 5.4 ms | 7 to 19 ms | 7 to 19 ms |
| delay (top), recording | 5.1 to 5.7 ms | 5.6 to 6.2 ms | 16 to 23 ms | 18 to 21 ms |

(All of it with the OSD still drawn into the pictures, before it was a layer; two combined, the screen's copy: with
a wait of 17 ms for it and not 50.) With the OSD as a layer and the wait of 50 ms (2026-12-16, by turns with the build
of the table's "screen's copy" columns, one session each): one antenna, the delay 4.9 ms not recording and 6.0 to 7.6
recording (beside it: 4.7 to 5.0, 5.7 to 6.4), the worker 10 % of a slow core (8), 32 to 57 MiB uploaded a clip (45 to
56); two combined, 22 to 25 ms recording (19 to 23), the worker 24 % (30), 1290 to 1420 MiB (2330 to 2810): hardly a
picture uploaded whole any more, but three in four have their first lines sent again, the screen being a picture
behind. With a texture a picture (2026-12-16, by turns with that build; two combined one session each, one antenna
three and one): two combined, 200 to 210 MiB uploaded a clip (beside it 1470 to 1580), the worker 12 % of a slow core
(24), 145 pictures of 1890 with lines sent again (1350 to 1410), the delay recording 20 to 24 ms (22 to 25, no more
than sessions differ by); one antenna, 34 to 35 MiB (41 to 69) and the delay recording 6.2 to 7.3 ms, 6.2 to 8.0 in
the session next to it. A form that copied every quarter picture, behind or not, read 6.8 to 8.0 ms with one antenna
in two sessions against 5.7 to 6.8: hence one copy a picture where the screen keeps up. On the Pixel 8 Pro (2026-12-17,
120 Hz, one session each) the screen's thread is a strip or two behind with one antenna as well (some 300 presents a
second for 540 strips); two combined, 480 to 500 MiB a clip (beside it 620 to 760), 270 pictures of 1840 with lines
sent again (570), the delay recording 6.7 to 9.2 ms (6.4 to 10.2); one antenna was not compared there (another app's
background job spoilt the session: "can't keep up", and a clip with a third of its pictures dropped). Analog (NTSC,
clips of 646 × 484, the G7, 2026-12-17, one session each with one antenna and with two combined): 1 to 3 MiB uploaded a
clip (beside it 3 to 4), 4 to 12 pictures of 1850 with lines sent again (14 to 23), none uploaded whole, the delay 3.8
to 4.3 ms not recording and 4.2 to 4.8 ms recording with either build.
The decode thread's share did not change measurably without the OSD drawn into each picture. With two antennas
combined the decoder alone fills that phone's four fast cores; recording pushes the screen's thread onto the slow ones
(40 % of its time on fast cores before, 5 to 8 % with it), and that, not the upload, is the delay. A hot phone is as
slow without recording, so compare within one session. Changing the OSD switch (which then took effect in the clip
under way), the sample rate and Diversity during a
clip left it whole (steps of 33 to 35 ms at the last two); a scan ended it. Not measured: the other modes, a 16:9
camera, PAL, other phones.

The DVR tab's Record microphone (off by default) gives a clip sound, as it stands when the clip starts: `MicSound`,
`DvrSound.kt`, mono AAC at 48 kHz and 96 kb/s. Turning the switch on is the only thing that asks for `RECORD_AUDIO`, and
`Settings.dvrMic` is on only while Android allows it (`MicSwitch.kt`): looked at in `onStart`, as a permission given for
one time or taken back in Android's settings goes while the app is away. The microphone is open from the clip's start to
its end. A thread of its own reads it into the encoder, and the output worker, the one thread that writes the file, takes
the encoded sound between two pictures. Points to keep:

- *One clock.* The pictures go to their encoder with the time they were captured at (`CLOCK_MONOTONIC`), and
  `AudioRecord.getTimestamp` says on the same clock when a sample was heard. Those readings wander, and the microphone's
  own clock drifts from the phone's: `SoundClock` counts the samples and follows the readings by a thousandth of a block at
  each, so sound neither clicks nor drifts over a long clip; it jumps only where 40 ms or more were lost. The encoder is
  given the count alone, and the rest is added to what comes out: from Android 11 on, Android's own encoder
  (`C2SoftAacEnc`) does not let a block begin before the last one's end, and would undo every step back.
- *The sound comes first.* `MediaMuxer` takes no track after its start, and fails a file with an empty one. So the clip
  waits for the microphone's first encoded frame before it takes pictures (2 s at most, then it goes on without sound),
  and `SoundFrames` always has one to write, however short the clip. Of the sound before the first picture that is the
  last frame, written once a newer one has come: two of them at the clip's start put the sound after them late.
- *It ends with the last picture.* `MediaMuxer` takes nothing back either, so a frame waits for a picture from after it. A
  clip that ends in a loss ends with its last picture, not with 10 s of sound over it; the sound of a loss that the
  picture comes back from goes in then (the newest 30 s of it).
- *It never costs the pictures or the file.* A microphone that cannot be opened, or fails part-way, is let go of and leaves
  the clip with the sound it had, and the message at its saving says so. One that Android silences (a phone call, its
  microphone switch) is no failure: it gives silence, and its sound again after that.

`DvrSoundTest` covers the clock and the frames, `MicSoundTest` a microphone or encoder that fails, `DvrClipTest` the
sound at a clip's end, `MenuControlScenariosTest` the switch and the permission. Measured on the G7 (Android 10, NTSC off
the air, 2026-12-23) with a first form, whose sound went into the file as it came and whose encoder was given the sum:
clips of 3 pictures to 40 s whole; the phone's vibration motor heard 67 to 79 ms after it was turned on, its own spin-up
and the encoder's delay (not taken off) among that, and at the two ends of the 40 s clip within 1 ms of the same; from
Record to the first picture 0.25 to 0.35 s with the microphone, 0.55 s the first time, against 0.22 s in the one clip
without it. Not tried on a phone: the present form, Android 11 and later, HDZero, a loss of the picture, a microphone that
fails part-way.

For a latency comparison, use the same camera, phone, screen refresh and Vsync setting for the original build,
the DVR build while idle, and a sustained recording. Compare top-line delay and dropped blocks, and repeat the
README's flashing-LED measurement after the phone warms up. The desktop tests exercise the ring (full, a change of
standard, the input worker's sleep), the keeper after the sink with strips (`decoder_tests`) and the gate's
hidden pictures (`radio_tests`); the JVM menu test covers the clip ending when a scan begins. The start and stop
of clips is `DvrControl.kt`, made through `Recorder.kt` (`DvrClip.kt` on the phone, `DvrSound.kt` its sound), the DVR tab
`DvrPage.kt`, the clips' folder `DvrFolder.kt`.

#### Recording bitrate suggestions

The menu shows each preset's target for the first compatible hardware encoder and the feed it is for: the feed's
once one locks ("Balanced · NTSC 7 Mb/s", "Balanced · HDZero 720p60 10 Mb/s"), before that on an analog channel NTSC's
and PAL's ("Balanced · NTSC 7, PAL 8 Mb/s", "Low · NTSC/PAL 4 Mb/s" where they agree) and on an HDZero channel the
range of its modes' ("Balanced · HDZero 8–12 Mb/s").
Each encoder tried at startup gets the preset for its own codec, frame size and frame rate, limited
to its advertised bitrate range. A custom target is used exactly as entered.

| Feed | Frame size | fps | HEVC Low / Balanced / Best (Mb/s) | H.264 Low / Balanced / Best (Mb/s) |
|---|---|---:|---|---|
| PAL 4:3 | 768 × 576 | 50 | 4 / 8 / 14 | 5 / 9 / 15 |
| PAL 16:9 | 1024 × 576 | 50 | 4 / 9 / 17 | 5 / 10 / 19 |
| NTSC 4:3 | 646 × 484 | 60 | 4 / 7 / 13 | 4 / 8 / 14 |
| NTSC 4:3 cropped | 640 × 480 | 60 | 4 / 7 / 13 | 4 / 8 / 14 |
| NTSC 16:9 | 860 × 484 | 60 | 4 / 8 / 16 | 5 / 9 / 17 |
| NTSC 16:9 cropped | 864 × 480 | 60 | 4 / 8 / 15 | 5 / 9 / 17 |
| HDZero 720p60 and 960×720p60, 4:3 | 960 × 720 | 60 | 5 / 10 / 19 | 6 / 12 / 22 |
| HDZero 720p60 and 960×720p60, 16:9 | 1280 × 720 | 60 | 6 / 11 / 22 | 7 / 14 / 26 |
| HDZero 540p90 and 540p90 crop | 720 × 536 | 90 | 5 / 9 / 18 | 6 / 11 / 20 |
| HDZero 540p90 cropped | 720 × 528 | 90 | 5 / 9 / 18 | 6 / 11 / 20 |
| HDZero 540p60 | 720 × 536 | 60 | 4 / 8 / 15 | 5 / 9 / 16 |
| HDZero 540p60 cropped | 720 × 528 | 60 | 4 / 8 / 15 | 5 / 9 / 16 |
| HDZero 1080p30 | 1920 × 1080 | 30 | 6 / 12 / 23 | 8 / 15 / 29 |

The three columns per codec target VMAF 76, 88 and 94. Each figure is the median modeled bitrate
across the 26 HEVC Main or 38 AVC High chipsets with matching data for zero B-frames, one-second
keyframes and no extra encoder tuning. The calculation interpolates CodecDB's model coefficients
at width × height × fps, then rounds the median prediction to the nearest whole Mb/s.
CodecDB is used during development only. Balanced's VMAF 88 puts it halfway in quality between Low and Best as
measured on FPV footage: the decoder's 646 × 484 pictures of a strong and a weak (noisy) NTSC bench recording, through
a PC's hardware HEVC and H.264 encoders and x265 with the phones' settings, reach VMAF halfway between their Low and
Best scores at 6.5-6.7 Mb/s (strong) and 7.6-8.1 Mb/s (weak). On the strong recording every preset scores 94 or more;
on the weak one noise takes the bits, and each Mb/s up to 8 still adds about 3.5. Not yet measured with a phone's
encoder or in flight, nor on HDZero footage (the model's figures for the clip's raster: 1280 × 720 and 1920 × 1080
are widened from the decoder's 960 and 1440 pixels a line, and so ask more than their detail needs).

To reproduce the table, download the [pinned AndroidX database](https://raw.githubusercontent.com/androidx/media/4b3e4aa42a4332a1429bcf01208e1efd186cb57a/libraries/transformer/src/main/res/raw/media3_codecdb_database.sqlite)
and run `node scripts/dvr-bitrates.mjs path/to/media3_codecdb_database.sqlite` with Node 22.13 or newer.
The script verifies the database checksum. The prediction follows AndroidX's
[pixel-rate interpolation](https://github.com/androidx/media/blob/4b3e4aa42a4332a1429bcf01208e1efd186cb57a/libraries/transformer/src/main/java/androidx/media3/transformer/codecdb/VideoEncoderQualityModel.java)
and [rate-distortion model](https://github.com/androidx/media/blob/4b3e4aa42a4332a1429bcf01208e1efd186cb57a/libraries/transformer/src/main/java/androidx/media3/transformer/codecdb/PciRateDistortionModel.java).

## HDZero

The decoder is kepyur's (`native/dsp/hdz/`; its own notes, with kepyur's measurements on a real VTX, a phone and a
Quest, are `native/dsp/hdz/README.md`). It turns 40 MS/s of the channel into frames: a resampler to 27 MS/s, OFDM
symbol timing and carrier tracking, an equalizer, 16QAM decisions, then a block decoder (DCT coefficients to
pixels). Around it, `native/radio/hdz_watch.cpp` is kepyur's radio half as a part of this radio (`HdzWatch`: one
watch's decoder, made with the watch's first block of samples and gone with the watch):

- **The whole picture** (fpvDROID's change to the decoder, with the modes below): a frame's stream goes on past its
  own symbols, into the next frame's before its header (720p60 and 1080p30 symbol 2, between the header's 0-1 and
  the rest of it; 540p90 crop 0 to 2: `TAIL_END` in `mode.h`). kepyur's stopped at the last whole unit of the frame's
  own symbols and left the last row's last 10 units grey (540p90 crop: 27 of its 45; 1080p30 would lose 14 of its
  90); the front end now keeps a frame open until its stream is whole, 3 symbols (0.12 ms) past its end. Measured on
  the app's recordings of a real VTX: those symbols' units parse, line up with where the frame before left off, and
  join its picture above them. The synthetic transmitter sends frames the same way.
- **HDZero block format** (`native/dsp/hdz/block_code.h`, `tables.h`; fpvDROID's change to the block decoder): what a
  block's bits stand for, past what kepyur's notes had, worked out against a goggles' own recording of frames the
  phone also had off the air (an H.264 DVR, 540p90 crop, 36 Mbit/s, matched frame for frame; 250 000 blocks clear of
  the goggles' OSD and of blocks received plainly wrong). The link from this decoder's picture to the DVR's was
  fitted first (the goggles scale 4/3, plain bilinear, output pixel X at 0.75 X of the input; with the H.264's
  softening in it that is a kernel three to four pixels wide, the same across and down), then each coefficient's
  value in the goggles' picture taken by least squares through it and tabled against the bits.
  - *Steps.* The VTX holds a coefficient as a whole number of low bits: 256 for the three level-1 values, 512 for the
    luma's 4 to 15, 768 for 16 to 31, 40 for the colour. It sends the sign and the size with low bits dropped: 2 for
    the luma's 1 to 7; for 8 to 11 and for 12 to 15, 2, or 3 if the group starts after more than 64 of the block's
    bits; for 16 to 23 none, 1 past 48 bits, 2 past 64; 24 to 31 none; the colour's level-1 values 2, its 4 to 7 one,
    its 8 to 15 none. So a group's step is its low bit shifted by what is dropped: a block that is filling up codes
    its later groups coarser. The DVR's values double from one start bit to the next, and the stream shows the same
    without it: where bits are dropped a 0 comes with the minus sign less often than with the plus (a 0 counts as
    plus), 3 times in 7 for two bits, 7 in 15 for three, 1 in 3 for one, never for none. That holds in the phone's
    720p60 and 1080p30 recordings at the same bits 48 and 64 (1080p30's blocks are 76 bits, not 88).
  - *A size of 0* with low bits dropped still has its sign. The goggles draw it as the middle of what a 0 covers at
    its group's usual two (or one) dropped bits: +1.5 and -2 low bits (the colour's 4 to 7: +0.5 and -1). A size of
    m is m steps.
  - *Past the block's end* bits read 0. A size cut by the end counts with the bits it has; a coefficient of a group
    with a width that lies wholly past the end is a 0 with a plus sign. (Most blocks ask for more than they have:
    read kepyur's way the groups want a median 136 of the 88 bits.)
  - *Eight codes* kepyur's tables left unread, 2.4 % of the blocks: the first field's 51 to 54 (those blocks came out
    flat grey) and the 8-11 field's 4, 8, 10 and 12 (those lost everything from 8 on).
  - *What it was before:* kepyur's has 4096 for all of the luma's 8 to 31 and 320 for the colour's 4 to 15, two to
    eight times the VTX's, which is the woven ripple and the coloured speckle in its blocks, and the level-1 values
    half a step up. (The 0.7 of kepyur's step this decoder took by eye for 8 to 31 was the two states' average.)
  - *Against the DVR*, frames kept out of the fits, a block's error in grey levels (median; nine blocks in ten under):
    luma 5.7; 11.0 before, 5.1; 9.3 now. Colour 3.5; 6.1 before, 1.8; 3.1 now. What is left is the DVR's own coding
    and the phone's reception: in that recording it read 1.5 to 2 % of the bits in a block's second half wrong (those
    on the cells' inner or outer level; under 1 % of the first half's, on their quadrant), so about half the blocks
    carry a wrong bit, mostly in fine detail, where the goggles had them right.
  - *Levels:* the DVR is lighter than thumb's way of drawing (Y = 128 + the inverse DCT): 1.105 Y + 25.5, from its
    black at Y = -23 to its white at Y = 208, the colour differences as they are (their gain 1.00-1.04); 1.095 and
    26.2 on the second recording. That is taken to be the recording goggles' brightness setting, not the format, so
    the decoder keeps thumb's levels; the comparisons here put the decoder's picture on the DVR's levels first.
  - *Sharpness:* scaled as the goggles scale, on the DVR's levels and put through an H.264 at the DVR's rate, the
    decoder's frames have the DVR's amount of detail within 5 % in every band from 0.03 to 0.5 cycles a pixel. (Drawn
    through the fitted kernel instead they look soft beside the DVR: that kernel has the codec's softening in it.)
  - *What the DVR cannot tell:* the colour's 8 to 15 (its colour is at half the lines; their step is the format's
    logic, and they are other than 0 as often as the luma's 24 to 31 are on their low bits), and 16 to 31's low bit
    to better than a tenth (calm blocks, where they are sent, keep little of them in an H.264; the stream's own
    numbers say 16 to 23 and 24 to 31 share it). The zeros' values are right to about half a low bit.
  - *Cost:* every group's values are worked out, a size of 0 by its sign, which took the block decoder (and the colour
    after it, short of registers) 9 % more instructions a unit than kepyur's values on 540p90 crop, 7 % more on
    1080p30 and the same on 720p60 (the NDK's clang for arm64, counted under qemu; on an LG G7 block decode +15 % and
    +7 %). So on arm64 a block's values are worked out four at once (NEON: `four` in `block_code.h`, which `head` and
    `group` call there; elsewhere one by one, to the same values: 2 million random blocks and the recordings' cells,
    compared under qemu). With it the whole decode of a unit is 4 % under kepyur's values on 540p90 crop, 9 % under on
    720p60 and 1 % over on 1080p30 (on the G7 the 40 MS/s review's first form of it took block decode 6-7 % under the
    PR's own). The two halves of `head` and `group` must give the same values: the review's `ph.cpp` holds them
    against each other (`logs/pr67-review` of the PR's worktree).
  - Not done: a deblocking filter (against that DVR it made the picture further from the goggles'). The colour, 8
    samples a row for 16 pixels, is evaluated at each pixel's place instead of every value twice.
  - The work is in `logs/dvr-compare` of the branch's worktree (not in the repository): `scripts/fmt` has the
    programs, `ref.py` the block decode in numpy that the C++ equals coefficient for coefficient.
- **The block decoder's arithmetic** (`native/dsp/hdz/block_pixels.h`). The inverse DCT counts in what the work on the
  samples does (`eight.h`, "The resampler, eight groups side by side" below): 16-bit floats, eight to a register, on a
  core that has ARMv8.2's FP16, 32-bit ones elsewhere (the PC, the browser, older phones), or as `hdz_replay --floats`
  asks. In either a picture row's brightness and colour are kept as 16-bit whole numbers, a level in 1/16, until they
  become pixels: half the store, and the colour takes them as they are. `kp_hdz_blocks_tests` holds both against an
  inverse DCT in doubles. No level differs by more than 1 from the 32-bit floats before (2.6 to 4.3 % of them by 1, in
  16-bit floats 4.9 to 6.5 %; six recordings, five modes). MEASURED (2026-12-23, LG G7, both antennas, ms of one core per
  second of signal, block decode and colour together): on a Cortex-A75 720p60 124 → 96, a weak 540p90 crop flight 254 →
  218 (all of HDZero −1.9 and −2.0 %); on a Cortex-A55 720p60 344 → 236. Keeping the lines in 16 bits alone, the inverse
  DCT still in 32-bit floats, is 123 → 106: what a core without FP16 gains.
- **Modes** (`native/dsp/hdz/mode.h`, fpvDROID's other change to the decoder): kepyur's decodes 720p60 (960 × 720); this
  one the VTX's 540p90 crop (720 × 536 at 90 fps) and 1080p30 (1440 × 1080) too, as measured on recordings of a VTX
  set to each. 540p90 crop: frames 284 symbols apart instead of 426, 39 more of the header's symbols after it, the
  picture 45 units wide in 67 rows. 1080p30: frames 852 apart, the header's kind to symbol 34, the picture 90 units
  wide in 135 rows, in smaller units (54 cells: brightness blocks of 19 and colour halves of 8, where the others have
  62, 22 and 9). The symbols after each frame's header say its mode (`ModeReader`): fewer than 5 of symbols 19 to 26
  of the header's kind is 720p60 (a real 720p60 VTX's header goes on for 3 symbols after the 13, to symbol 18, and its
  picture begins at 19, overloaded or not); else 4 or more of 43 to 50 with picture points is 1080p30 and fewer
  540p90 crop (whose header goes on to 54). The frames go by the mode their readings have settled (`VtxMode`,
  counting with `ModeVote`): a reading counts only when the next header comes where a frame of that mode ends (a
  frame begun at a false header, 13 of 540p90's long run of the header's kind after a fade cut it, reads as 1080p30
  when the false header is late in the run, and the next header comes too soon). A new decoder (a new watch, a
  change of Diversity) takes the mode of its first three frames that count; after that another mode takes 60 more
  frames for it than for the settled one, a second or two (a VTX changes mode on the ground, and a fade can cut a
  540p90 header short, which then reads as 720p60, now and then several in a row). A frame that says another mode
  than the settled one is given up, a header seen inside the first 55 symbols of a frame is that frame's own, and
  frames are started on schedule through a fade only while the last frame seen said the settled mode (a 1080p30
  frame is three of 540p90's and two of 720p60's, so its headers fit their schedules). The status says the mode
  (`"std":"HDZero 540p90 crop"`, `"hdz":{"mode"}`), the Channel tab shows it, and without Max screen Hz the display
  is asked for the mode's rate (the status's `"rate"`: 90). The goggles name the mode by the first byte of the VTX's
  status packet (`hdzero-goggle` `camTypeDetect`: 0xAA or 0x99 720p60, 0x44 540p90 crop, 0x77 1080p30, and six more:
  `kStatusModes` in `mode.h`). Three more modes are kepyur's (bd401c4, measured on a Nano 90 by fumimatsu):
  960x720p60 (0x55: 960 × 720 at 60 fps in units of 56 cells, luma 20 and colour 8, read as 88 and 36 bits as
  720p60's are), 540p90 (0xEE: the crop's format with units of 66 cells, 23 and 10, all 92 and 40 bits read; 720 × 536,
  the encoder's lines, where kepyur's gives 540) and 540p60 (0x33: the VTX's narrow setting, 17 MS/s, frames 268
  symbols apart, units of 62). The VTX's firmware confirms the units (its encoder's register 0x21 is half a unit's
  cells in every format) and the sizes (its input registers), and the frames' timing is 720p60's and 540p90 crop's
  (the same clocks), so the symbols after the headers cannot tell these from those: two status packets in a row that
  name one tell it (`told_mode`, `VtxMode::told`; from then on the frames' readings only veto a frame of a mode they
  tell, read as another, and vote no more, and the told mode stays through lost locks). Before the first packets
  the frames decide among the three they tell, and a 960x720p60 or 540p90 VTX's frames, which read as none of them,
  are given up. 540p90's frames were measured on three recordings of a Nano 90 (2026-12-05): the header's kind runs
  on to symbol 37 in the four frames after a long one (two on one recording) and to 38 in the rest, and its stream
  ends in the next frame's symbol 2; 540p60's on one recording of the same day: its pictures begin at 39, and at 38 in
  two frames of 59, each after a long one. So both are taken from 38, the earliest their pictures begin
  (`Mode::measured`, as the three modes the frames tell). That is a trade: a frame that begins at 39 has its symbol 38
  open to noise, which can take it for picture and move the frame's cells (on a 540p90 recording at 10 dB, 7 to 12
  frames of 85; from symbol 19, 31 to 41); from 39, every frame that begins at 38 is cut, noise or not. Where
  960x720p60's header ends was not measured: its picture is taken from symbol 19 on (the front end passes over the
  header's kind, as inside every picture) while the front end learns where its pictures begin, three picture symbols
  in a row, and after that from the earliest symbol that one in 256 of its frames' pictures began at, once 256 frames
  have taught (`PictureStart` in `mode.h`). A VTX keeps its format in flight, so what is learned stays for as long as
  the mode does, through fades and lost locks, and only a frame begun at its header, in a clean signal, teaches
  (`SymbolKinds::quiet`: the share's line, worked out from the symbols since the last lock or move alone, near its
  clean value): in noise a picture seems to begin early or late, and noise is when the floor is wanted. The earliest
  start and not the commonest: the median of the last 15 frames' starts, as a start was learned
  before, took the later of 540p90's two, settled at 39, and the frames that begin at 38 came as static, 9 to 19 a
  second on those recordings (540p60's two in 59). MEASURED on main 1b94654 with 540p90 and 540p60 as if they had not
  been measured (each recording eight times in a row, 4 s clean, then 4 s with noise added, five draws): what is
  learned is the measured floor, as many static frames as from 38 in every draw of the three 540p90 recordings at 14,
  12 and 10 dB (on the weakest the same frames to the byte), where the median left 48 to 127 of about 340 static and a
  floor of 19 with nothing learned up to 3 at 12 dB and 28 to 49 of 348 at 10 dB on the weakest of them; clean, none
  is cut where the median cut 16 to 236 in 8 s. (540p60's start is learned in its first 4.3 s, and at 14 to 10 dB its
  frames come whole from 19 as from 38. With the noise there from the first sample nothing is learned on the weakest
  recording at 12 dB and under: a watch begun in a weak signal has no floor until it has had some seconds of a clean
  one.) `kp_hdz_rules_tests` holds the rule, and `kp_hdz_tests` a start learned on the synthetic transmitter and kept
  through half a second at 8 dB. The
  loudness check of the weak-signal section starts where a frame's picture has begun in every mode (it was the mode's
  first picture symbol plus 3: the same frames on the phone's recordings). The narrow band (`band.h`, kepyur's
  detect.h): the cyclic prefix's correlation at each band's symbol period tells it from 3.3 ms of samples before any
  lock. The scan's try tells it first and runs its front end in that band (the pilot keeps it for the watch), and a
  watch whose front end has no lock looks every quarter second and is made again in the other band once two looks in
  a row show it (`BandProbe`, `HdzWatch::band`; the status's
  `"hdz":{"band":17}`). A narrow watch resamples to 17 MS/s from the
  same 40 (kepyur's resampler; its 20 MS/s input, a lighter stream, is not used here). Not run on a real VTX in any
  of the three here (540p90 and 540p60 replayed from recordings only). The VTX's other modes (1080p24, 720p50 and 30)
  are not decoded, and the symbols after their headers do not tell them apart (before 1080p30 was decoded its frames
  read as 540p90 crop, and came out as noise).
  So the status byte vetoes: once the data link has a status packet
  naming one of those (`undecoded_mode`), the front end gives no frame on and counts them (`"hdz":{"held"}`;
  `hdz_replay` prints the count), the status names the VTX's mode instead, with no rate (`"std":"HDZero 1080p24"`,
  `"rate":0`, `"hdz":{"mode":"1080p24","decoded":false}`, "locked 1080p24 (not decoded)" in the log) and the app says
  it cannot show that mode yet. With no status packet (none decoded yet, or a byte the goggles do not know) the frames
  decide alone: those before the first packet are shown, noise and all. A
  byte counts as decoded when `kModes` has a mode of the name the goggles give it, so a mode added to the decoder is
  shown from then on with nothing to change in `kStatusModes` (a `static_assert` keeps the decoder's names the
  goggles'). Decoding the other modes needs a recording of each first. The camera's aspect ratio is not a mode: the
  status packet's byte 15 says it (0xAA 4:3, 0x55 16:9), and a 16:9 camera sends 720p60 or 1080p30 in the same format
  as a 4:3 one, squeezed to the width the goggles stretch it back from. The picture is shown at the shape the goggles
  give it (`picture_aspect`, from their source): in 720p60 and 960x720p60 the camera's, in 1080p30 always 16:9, in
  the 540 modes always 4:3. The VTX's firmware sends the same with the cameras it knows (a RunCam Micro V2 or V3 has
  1080p30 only at 16:9, the 540 modes are the Nano 90's, which is 4:3), and so do the phone's recordings (0xAA in
  720p60 and 540p90 crop, 0x55 in 1080p30). The status gives the shape as `"video":{"aspect":"16:9"}` while a picture
  is coming and the shape is known (in 720p60 and 960x720p60 not before a status packet); the app keeps the last one
  (`Settings.hdzWide`) for an HDZero channel, so a VTX's next watch starts at it, and View's aspect ratio is
  analog's alone.
- **Weak signal** (kepyur's 66ecb98, adapted to the modes: what kind a symbol is, `native/dsp/hdz/symbol_kind.h`, and
  what the frames make of it, `FrontEnd::frame_symbol` and `start_frame`): kepyur's
  decoder told a frame's header symbols (QPSK-like, none of their cells on the inner points) from its picture
  symbols (16QAM, a quarter there) by a fixed line, which noise carries both kinds over: from about 14 dB of signal
  over noise no header was found any more, though the lock held to 6 dB, and from 10 dB the symbols of the header's
  kind inside the picture passed for picture and moved the rest of the frame's cells by a symbol. Now the line
  follows the noise (halfway between where picture symbols are, the median of the last 128 symbols, and where the
  others then are: kepyur's window is 64, too short for 540p90 crop's 52 header symbols in a row, whose frames then
  stopped from 10 dB), a frame whose symbols are mostly noise alone is not given (the picture before stays; a symbol
  is noise alone by its share of inner points or by its cells lying as noise's, which the equalizer's scale lagging a
  deep fade does not move, `SymbolKinds::noise_alone`: by the share alone a frame a fade spoiled from its header on
  sat on the line, and the app's arm64 build gave it where x86 did not),
  and a header off the frames' rhythm (a fade's end) starts nothing unless the next one agrees. Two changes to
  kepyur's: the rhythm rule waits for two headers whole frames apart (a lock's first header is often seen a symbol
  late, a real VTX's header running on past the 13 symbols that find it, and kepyur's rule then passed over the next
  real headers and gave the late one's frame of slipped cells), and a symbol between the old fixed line and the
  noise's is taken for picture unless it is louder than the two symbols each side of it, as the header's kind are
  (1.1 dB: see Stream slips): in a fast fade the equalizer's scale lags and picture symbols fell under the
  noise's line, cutting frames short. On the synthetic transmitter every frame after the lock comes, in each mode, to
  6 dB (at 8 dB with ~54 % of the cells right, as the noise allows; kepyur's gave 38 of 60 frames in 720p60, 15 of 90
  in 540p90 crop and 12 of 30 in 1080p30, with 15 to 30 % of their cells right). On the phone's
  recordings (8 s each of R5 720p60, three of R8 540p90 crop in flight with fast fades, two of 1080p30; as recorded
  and with noise added at 14 and 8 dB; each frame judged by its picture against those around it) the good frames went
  from 1431 to 2790 and the garbage ones (a fade's slipped cells, mostly in the bottom of the picture) from 207 to 549.
  `hdz_replay --snr DB` adds the noise. Tried and left: the fixed line for the cells (more good frames, but 1080p30's
  header-kind symbols at 14 dB slipped its cells), a lower cap on the noise's line (headers lost), dropping a frame
  whose stream ended short (most of those are good above the slip), the gate on the equalizer's own power of the
  symbols before (weaker in fades).
- **Stream slips** (`SymbolKinds::picture_cells`, on its `Shares` from `FrontEnd::equalize_symbol`): inside a frame's
  picture a few symbols are of the header's kind and carry no cells (540p90 crop about 4 a frame, mostly 62 apart;
  720p60 one; 1080p30 about 21). One taken for a picture symbol, or a picture symbol passed over, moves every later
  cell of the frame by a symbol's 823 or 824 cells, and the rest of the frame decodes to blocks of garbage from cells
  that were each received well, which no per-cell measure sees. Measured with a dump of every symbol's measures and
  cells, the clean stretches of rec-134602 (540p90 crop, 1 to 2.5 s), rec-213551 (720p60, 0 to 1.2 s) and rec-221735
  (1080p30, 2 to 5 s) as truth and `hdz_replay --snr` noise at four to seven levels, three seeds each: by the line
  alone 5.0 to 7.2 % of 540p90 crop's frames slipped (2.0 to 3.2 % of all its units garbled by it), 1.8 to 2.7 % of
  1080p30's, up to 2.5 % of 720p60's. Mostly a symbol of the header's kind in a fade's dip, its share of inner points
  pushed over the line (by noise, or by the running scale lagging a fast fall, which shrinks every point into the
  inner square), and in 1080p30 hardly louder than its neighbours (1.02 to 1.09), so `faded_picture` let it through.
  The header's kind turned out to be four points on the axes, 1.3 the picture's power, in all three modes (kepyur had
  QPSK on the 16QAM's corners; the synthetic transmitter now sends them as measured), while every 16QAM point lies
  18 to 45 degrees off the axes. So the equalizer counts how many of a symbol's cells have their z^4 within 22.5
  degrees of the real axis (+1 the header's kind, about -0.6 for 16QAM at -14 dB EVM; noise widens it but does not
  move it, and no scale enters), and `picture_cells` takes a symbol's cells by that where it is sure and the share and
  the loudness do not speak against it (a fade can turn the constellation tens of degrees), else by the line as
  before; the share it checks is the lesser of the running scale's and one by the symbol's own power, which a fast
  fall does not push up. On the same stretches: slipped frames 0 to 0.8 % in 540p90 crop (units garbled by slips
  0.00 to 0.06 %), none in 720p60 and 1080p30; symbols of the header's kind taken 135 -> 10 times, picture symbols
  missed 21 -> 13. On rec-134602 as recorded (one antenna, its DC in) every frame that differs from before within the
  goggles' DVR pairs is nearer the DVR (blocks off by over 48 levels, e.g. 80 -> 32 %, 63 -> 18 %, 55 -> 4 %), none
  further. On the synthetic transmitter with fast fades (10 dB in 50 us every 11 ms) no frame after the lock slips in
  720p60, 540p90 crop or 1080p30, where the line alone slipped 23 to 27 of them (`kp_hdz_tests`
  `fast_fades_keep_the_cells_in_place`). Cost: two counts more in the equalizer's last loop over the band (its count
  of inner points, and the new ones, now add the carrier's 0 or 1 where a test holds: a select, where a bool times
  it compiled to a chain of conversions; the same values): the equalize stage 6 to 7 % slower with g++ and 7 to 9 %
  with clang (`hdz_replay --bench`, best of 8 by turns, rec-134602, rec-213551, rec-221735), about 1.1 % of the
  whole decoder; on arm64 that loop is 79 instructions for 8 carriers, 60 before. No setting for it: it is not a
  stage of its own, and the picture is the better for it in every case measured. Since then the share by the symbol's
  own power is worked out only when `picture_cells` asks for it (its `own()`: the two rules that weigh how far over
  the line the share is, for points on the axes of a symbol that is not loud and for a LOUDER one), in a pass of its
  own over the band (`FrontEnd::own_share`): on the phone's six recordings for 0 to 0.6 % of the symbols equalized as
  recorded (one antenna or Combine) and 0.05 to 1.6 % with noise at 14, 10 and 8 dB, where the pass costs less than
  the loop saves up to about half of them (on an LG G7's big core the pass 895 ns a symbol, the loop 455 less; on the
  PC 30 to 60 % by compiler and run). Worked out for every symbol whose cells do not lie plainly as 16QAM's it ran for
  1.1 to 4.0 % as recorded and up to 34 % (rec-213551 at 10 dB). And the inner points are counted from the larger of
  |re| and |im|, which the loop has for `axes` (re and im in (-0.67, 0.67] is that up to 0.67 but for a part at -0.67
  itself, where the smaller of re and im is -0.67: the same count). The loop is 63 instructions for 8 carriers on
  arm64, nothing on the stack (79 before, an accumulator spilled every pass), the pass 51 for 16. On the G7 the loop
  alone takes 2840 -> 2385 ns a symbol (-16 %; 2198 without the two counts), the equalizer thread's work 4 % less with
  one antenna on rec-134602; on the PC the loop 8 to 18 % less (clang and g++). The pictures are the same to the byte
  (`hdz_replay --frames` on 98 cases without fast-math, with g++ and clang, and on 22 as the phone's arm64 code).
  Tried and left: the blocks' own syntax (every code is valid since the format's eight missing codes were found, and
  most real blocks ask for more bits than they have, so cells moved by a symbol parse as well as real ones: their
  sizes of 0 with a sign that cannot be sent are rarer, not commoner); trying both alignments at a doubtful symbol
  against the frame before's block means (decisive on clean frames, but one wrong pick spoils the reference and the
  frames after it); the ratio Re(sum z^4) / sum |z|^4 (one carrier of the adapter's DC, left in by a one-antenna
  watch, outweighs the rest and made picture symbols read as the header's kind); a logistic fit of the three measures
  (no better than the rule). Not on a phone. Measurements and scripts: the PR's (`logs/slip` of its worktree).
- **A symbol's kind** (`SymbolKinds::picture`): what the frames go by besides the cells, the header (a run of 13
  symbols of the header's kind, `start_frame`), the mode's reading (`ModeReader`) and where a picture begins, went by
  the share's line alone, which Stream slips had found unable to tell the kinds in a fade; the front end had two
  answers to what a symbol is. Now the kind is told by how the cells lie first too: 16QAM's cells (`axes` under -0.15)
  are a picture symbol's and points on the axes (over 0.2) the header's kind's, whatever the share, and between them
  the line decides as before (the line itself is where it was: its median is of every symbol's share, whatever the
  symbol is taken for). Measured on the phone's six recordings (8 s each: rec-134602, rec-134613 and rec-134831 540p90
  crop in flight, rec-213551 720p60, rec-221735 and rec-214144 1080p30), as recorded and with `hdz_replay --snr` noise
  at 20, 14, 10 and 8 dB, two seeds each, with a dump of every symbol's measures and of what the frames made of them
  (headers seen, frames begun, read, given, dropped), against the frames' true starts, found offline from the whole
  header's pattern (the `axes` of a frame's first 25 to 61 symbols, lock by lock: the recordings have lost samples).
  Of the header's 13 symbols at the true starts the line took 3.4 to 16 % for picture symbols as recorded, the lie
  first 0.5 to 3.8 %, and one such loses the header: in a fast fall the running scale lags and every point shrinks
  into the inner square; in rec-221735's first 1.4 s the header's kind have 0.10 to 0.15 of their cells there with the
  line at 0.128 and their cells plainly on the axes (0.98), the picture symbols as ever, and the frames begun on
  schedule in their place were given up as noise for half a second, until the lock went; and noise. At a fade's end,
  the scale too small, picture symbols' shares fall under the line and 13 in a row begin a frame where none is. Frames
  given at true starts: as recorded 1175 -> 1288 (rec-134602 512 -> 545, rec-134613 157 -> 170, rec-134831 199 -> 228,
  rec-213551 107 -> 110, rec-221735 173 -> 207, rec-214144 27 -> 28), with noise 2229 -> 2434 at 20 dB, 2057 -> 2302
  at 14, 1793 -> 2139 at 10, 1518 -> 1916 at 8 (two seeds, all six), over all 54 runs 8772 -> 10 079 (+15 %), more in
  every recording and at every level. Frames whose symbols said another mode than the VTX's (each given up) 669 of 12
  887 -> 242 of 15 102; headers seen inside a frame 1701 -> 1558. What it costs: more headers are found 1 to 3 symbols
  late (180 -> 274, their first symbols misjudged), frames given at no true start (their cells a symbol or more out of
  place) 105 -> 120, and frames under way cut short by a false header 97 -> 187 (more are under way); the counts above
  are after these. Runs kept out of the choice of thresholds say the same: another seed at 17 and 12 dB 2053 -> 2335,
  the adapter's DC taken out (PR 70's) 2231 -> 2481, both antennas combined 2264 -> 2494. On the synthetic transmitter
  with fast fades (`kp_hdz_tests` `fast_fades_keep_the_cells_in_place`) 35 of the 36 frames sent come in 720p60, 50 of
  54 in 540p90 crop and 32 of 36 in 1080p30 (the lock's and the mode's first are the rest), where the line gave 33, 42
  and 24; at 8 dB the lock's first header is found a frame sooner. Where no symbol is judged differently the frames
  are the same to the byte (`hdz_replay --frames` on clean stretches of rec-213551 and rec-221735, that one with both
  antennas too). Cost: nothing per carrier (`axes` was counted already), two comparisons a symbol; on arm64 every loop
  of the front end is as long as before. No setting. The thresholds: 16QAM's is the cells' (in Stream slips' truth
  none of 30 353 symbols of the header's kind lies under it); on the axes from 0.2, lower than the cells' 0.45, as 5
  of 1.36 million picture symbols lie over it there and a header takes 13 symbols in a row, a mode's reading 5 of 8,
  where one symbol's cells move a frame (with 0.45 the frames at true starts were 9672 and the other modes read 395).
  Tried and left: the line and not on the axes (9577, and more false headers than before: it only adds symbols of the
  header's kind); the cells' own rule, whose check takes a symbol on the axes with its share over the line for 16QAM a
  fade has turned (9367: rec-221735's headers are such); on the axes from 0.1 (10 143, but between 0.1 and 0.2 the
  truth has 54 picture symbols to 15); 16QAM's side from 0 or -0.05 (fewer false headers, 1148 to 1402, and frames
  cut, 30 to 120, but 9892 to 10 001 frames and more given out of place); how they lie alone, one threshold and no
  line (9458 to 9761). Not on a phone. Measurements and scripts: `logs/kind` of the PR's worktree. Seen there, and
  done since (Late headers, below: it is the header that comes late): in 1080p30, whose long frames keep no fixed
  cycle, a frame was begun on schedule a symbol before its header ended whenever a long one came where the cycle did
  not have it (40 of rec-221735's 240), and with noise added, 20 dB or less, those were given up as noise (a frame
  begun on schedule is, when half its symbols' error is over -18 dB): a sixth of the frames. `start_frame`'s clause
  for a header a symbol after a scheduled start was never reached (a header within `HEADER_SPAN` of a start is passed
  over first).
- **Missing samples** (`FrontEnd::track`, `count_unread`, `SymbolKinds::neither`): when samples go missing (a lost
  bank of 8192, a full queue, a recording played again) the symbols after the break start somewhere else in the
  samples, and the front end has to find them again. It noticed by the continual pilots alone: 8 symbols in a row
  incoherent with their running reference, then the cyclic prefix is asked where the symbols start, and elsewhere
  means lock again: the frame the break cut is lost and the next comes. But the pilots are the same every symbol and
  sit on carriers that are multiples of 4 (20 of the 24 on multiples of 8), so a window 256 or 512 samples from a
  symbol's, the one before or the one after (of a symbol's 1056: at 256, 512, 544 and 800), finds each of them turned
  by whole turns. Against the reference from before the break they then read 0.78 coherent at 256 and 0.55 at 512
  (the line is 0.5), 8 in a row under the line come by chance or never, and the lock was held with two symbols'
  samples in every FFT, the frames started on schedule all noise, until the half second without a picture started it
  over. A lock found across a break (its 200 symbols on both sides of it) can sit like that from its first symbol,
  wherever the window is: its reference was taken there.
  Measured on the synthetic transmitter, a recording cut to a length and played three times in a row (two seams, as
  `kp_sim`'s loop makes them), 286 lengths a mode that move the symbols by every 16 samples and by every 2 around the
  quarters: a seam that moved them by 252 to 260 samples or by 800 cost 30 frames of 720p60, 28 of 960x720p60, 43 of
  540p90 and of 540p90 crop, 14 of 1080p30 and 17 to 48 of 540p60 (the half second without a picture; 0.8 s of the
  narrow band's symbols), one by 510 to 544 cost 3 to 13, one by 128 now and then 30; 73 of the 1716 seams cost over
  two frames, every other one the frame it cut.
  Now the equalizer says when it cannot read the symbols: 8 in a row whose cells lie as neither kind's (`axes`
  between the two kinds' lines: -0.06 to 0.00 with the window off, where their share of inner points is 0.41 at 256,
  under noise's line, and lags a break by the running scale), and every 64 while that goes on. The sync side then
  asks the cyclic prefix, as it does for incoherent pilots, and locks again when the symbols start more than the
  prefix's 32 samples from the window (nearer, the timing loop and the equalizer take it). In place, or no prefix (a
  fade, noise, an input too strong): nothing changes, so a picture the equalizer can read is never asked about. The
  count starts 100 symbols into a lock: before that, a lock found across a break is waiting for the break to pass,
  and locking again finds the same place (counted from the lock's first symbol: 22 % more locks for 0.3 % more whole
  frames, on recordings with a bank lost every 12 ms). The same 1716 seams after: none over two frames (the worst 1
  in five modes, 2 in 540p60), 3759 more frames from the three-pass runs, two seams one frame more than before.
  On the phone's recordings (the seventeen that decode, antenna A, whole) with breaks cut in 0.7 s apart, on the nine
  whose signal holds (18 breaks of each kind): a break that moves the symbols by 256 samples cost 22.5 frames and now
  1.1, by 512 14.9 and now 1.0, by 800 22.8 and now 1.1; one lost bank (249.6 samples, on the edge of the blind spot
  at 256) 2.6 and now 0.9 (15 each on rec-223025, one on most), two banks (499.2) and nine 0.9 to 1.0 as before. As
  recorded those nine have 8 unreadable symbols in a row twice (rec-222057, which has holes of its own; no unlock
  came of it), and give the frames they gave. The other eight are recordings in which the phone lost banks all the
  time (five of 2026-12-06, three of the modes' set; the lock lost every 4 to 130 ms). Over all seventeen the rule
  asks 1409 times, finds the prefix in place 992 times, none 93 times, within its length 18 times, and elsewhere
  306 times, all in those eight, which unlock. Sorted by how many of a frame's picture symbols the equalizer could
  read (all seventeen as recorded):
  whole frames 2312 -> 2317, in no recording fewer; frames given with part of their picture garbage 181 -> 174;
  mostly garbage 11 -> 4; locks 4262 -> 4394. Counted alike that is 9 frames fewer (2504 -> 2495; rec-134613 160 ->
  153): frames a lost bank cut, which were given with what followed the break as garbage, go now as a frame cut by
  any other break does. With a lost bank cut in every 0.7 s: whole 2191 -> 2275, mostly garbage 16 -> 4. Those
  recordings gain little as recorded: whoever notices a break, the frame it cut is lost, and there the next break
  comes within a frame or two. (Since then the window is moved onto the symbols instead of a new lock: next.)
  The frames a recording gives are the same byte for byte wherever the rule does not unlock: `hdz_replay --frames`
  before and after in three builds (g++ with and without fast-math, clang) over the recordings' first 5 s with both
  antennas, the four 540p90 and 540p60 ones also with noise at 14, 10 and 8 dB and three others at 12 dB, and the six
  synthetic modes: 27 of 40 cases the same in each build, and the 13 that differ are those in which it unlocks, at
  breaks of the recordings' own. `kp_hdz_tests` `samples_go_missing` moves the symbols by 256, 512, 544, 800 and 128
  in both bands and waits no longer than three frame periods for a whole frame after each (two, as measured; the
  front end as it was: nine after 256 and 800, all of the 0.15 s it looks at), and `kp_hdz_watch_tests`
  `a_watch_through_missing_samples` does it across a watch's threads (28 frames of 29; as it was, 6). `kp_sim`
  looping a second of 540p60, whose seam moves the symbols by 512: 12 to 20 frames dropped a run and half the frames
  missing, now none dropped. Cost: nothing per carrier (on arm64 the loops of `equalize_symbol`, `take_cells` and
  `frame_symbol` keep their lengths; `track`'s per-symbol body is 31 instructions longer in 1889, `equalize_in`, where
  the count is, 26 in 346); `hdz_replay --bench`, best of 8 by turns: the sync and the equalize stage as before on
  recordings without breaks (0.0 to 0.4 %), up to 1 % more on two with breaks (more locks). No setting for it. Not on
  a phone. Measured again on main 9eb00f8, where a symbol's kind goes by how its cells lie first (A symbol's kind,
  above), against it with this merged in: a break that moves the symbols by 256, 512 or 800 samples cost 24.0, 13.3
  and 24.1 frames and one lost bank 2.7, now 1.0 each; as recorded whole frames 2376 -> 2382, part garbage 238 -> 226,
  mostly garbage 13 -> 3 (counted alike 2627 -> 2611); with a lost bank cut in every 0.7 s whole 2256 -> 2342; the
  rule asks and unlocks as often as before (1409, 306); the seams' worst costs as above.
  Measurements and scripts: the PR's (`logs/seam` of its worktree).
- **Moving the window after missing samples** (`FrontEnd::move_window`): when the cyclic prefix puts the symbols
  elsewhere (asked after 8 incoherent symbols or by the equalizer's word, above), the window is moved there instead of
  a new lock. A break changes neither the VTX's carrier nor its clock nor the channel, so `cfo_`, `drift_` and the
  noise stay; the continual pilots' reference, the pilot cycle's votes and the channel window start afresh, and the
  equalizer gets a `Moved` event, which starts the frames over as a lock does (the frame the break cut counts as
  dropped) but keeps the status's signal. After a move the equalizer may ask from its first symbol, and 8 symbols in
  a row that it can read are its word that the move was right; after three moves in a row without that word the front
  end locks again (`MOVES_UNREAD`). Not after one: the banks the phone loses often come two or three within 10 to 25
  symbols, before the equalizer can say so, and with one rec-213551 still locked 373 times (105 with three).
  What a lock cost, MEASURED on main 5c881b4 (with #79 and #80's review) against it with this: a lock reads 200
  symbols from where the break was noticed and then tracks from there, so where a break comes alone a move gains
  nothing. The 1716 synthetic seams give the same frames (255 186 and 255 185 over the three-pass runs; three seams a
  frame apart, either way), read the symbols again as soon (7 symbols after the break, the median; the time to
  notice it) and give the first whole frame after each break at the same sample count. Where breaks come every few
  milliseconds, a lock's 200 symbols hold the next one, and it sits on whichever side holds more of them, or finds no
  place and tries again 100 symbols on. The phone's recordings with breaks cut in 0.7 s apart (420 breaks: one, two
  and nine lost banks, moves of 256, 512 and 800 samples): symbols from a break to the first of 8 readable in a row,
  mean 25 to 43 before and 11 to 26 after, the slowest tenth over 73 to 122 before and 12 to 28 after; the first whole
  frame after a break as before (28 to 30 ms; at one break a frame sooner); frames given 15 430 -> 15 471, dropped
  8557 -> 7841, locks 26 474 -> 4150. As recorded (the seventeen that decode, antenna A, whole): whole frames 2382 ->
  2383, part 226 -> 230, mostly garbage 3 -> 4, dropped 1396 -> 1271, locks 4393 -> 685 (6381 moves, 670 of them
  followed by a lock); with a lost bank cut in every 0.7 s 2342 -> 2342; with noise added to 14, 11 and 8 dB 2191 ->
  2202, 2038 -> 2042 and 1409 -> 1406 (mostly garbage 155 -> 162). So whole frames gain nothing: where the phone
  loses banks every 4 to 12 ms most frames hold a break however soon the symbols are read again. (On #80's first
  head, before #79, it was 2317 -> 2338 as recorded and 2275 -> 2300 with the banks cut in; main alone now gives 2382.)
  What a move saves is locks, dropped frames, the time to read the symbols again, and the front end's time at a break
  (below). The whole frames that change are in the eight recordings that lose banks all the time, and at 8 dB in
  rec-221735 (74 -> 72, after two moves). rec-134831 has four fewer as recorded (162 -> 158), none of them at a move
  (a move at 11.06 M samples left the window 2 samples from where a lock had put it, and what the symbols read in the
  rough stretches after drifted apart): at 15.1 to 15.7 M two headers seen late, their first symbols lost in a fade,
  were taken for moved frames, so the true headers of the next two frames began none; after a fallback lock (three
  moves unread) a header-like run began a frame 67 symbols into the true one; one has 5 symbols unread in place of 4
  (on 9fed9fc #92's late headers gave the first two back; main 29a84cd gives 161 as recorded with or without them:
  The frames' place after a break, below). Of
  the 2373 whole frames both give at the same place the constellation error is the same, -18.11 and -18.12 dB on
  average (17 better by over 0.3 dB, none worse): a window put by 8 symbols' prefix reads as well as one put by 200.
  The frames are the same byte for byte wherever the window never moves: `hdz_replay --frames` in three builds (g++ with
  and without fast-math, clang) over 27 cases of the phone's and the Nano 90's recordings (clean, with noise, with both
  antennas), 5 the same in each, and the 22 that differ are those in which it moves (1 to 2052 times; twice in
  rec-221735, which does not lose banks). `kp_hdz_tests` `missing_samples_keep_the_lock`: through one lost bank, two 12
  symbols apart, three in 30 symbols and moves of 256, 512 and 800 samples, in both bands, the front end is locked after
  every bank and waits 1.2 to 2.1 frame periods at most for a whole frame (the front end as it was: locked again at
  every break, and the same waits to the hundredth); a burst of 40 breaks 6 symbols apart ends in a lock, and whole
  frames are back within 2.1 periods.
  Cost: nothing per carrier (on arm64 the loops of `equalize_symbol`, `take_cells` and `frame_symbol` keep their
  lengths, and so do `track`'s over the carriers; `track` is 68 instructions longer in 2062, `move_window` inlined, and
  `equalize_in`, where `count_unread` is, 18 in 390); `hdz_replay --bench`, best of 8 by turns: on recordings without
  breaks as before (the sync and the equalize stage within 1 %); on the three that lose banks all the time the whole
  decoder 2 to 10 % less time, and its sync stage 8 to 12 % more, as it tracks 7 to 10 % more symbols (a lock's tries
  that found no place skipped 100 symbols each, and took their time outside the stages; per symbol tracked 0.7 to 1.9 %
  more). At a break the front end's thread is busy 22 to 61 us in its busiest bank, where a lock and its 200 symbols
  took 0.85 to 2.1 ms, and the equalizer's 12 to 33 us, where it took 0.32 to 0.98 ms (a PC, one antenna and Combine).
  No setting for it. Not on a phone. Measurements and scripts: the PR's (`logs/replace` of its worktree) and its
  review's (`logs/pr84-review`).
- **The scattered pilots** (`native/dsp/hdz/channel.h`, `channel.cpp`, `mrc.h`, `FrontEnd::track`): the equalizer's
  channel comes from the pilots on every eighth carrier, a quarter of them in each symbol. Their signs are fixed: every
  eighth bit of s[c] = s[c - 2] ^ s[c - 11], c the carrier from -444 on, the sequence of DVB-T's pilots; and so are the
  24 continual pilots' signs. All pilots are at 4/3 of the cells' size. The rule is from fpvdangy's OpenOFDM (a mod for
  the DJI Goggles 3 whose decoder began as a port of this one), which found it on one VTX's recording. MEASURED here on
  the recordings of two VTXs (the phone's of 2026-12-06 in 720p60, 1080p30 and 540p90 crop, a Nano 90's in 540p90 and
  540p60): every sign right in every recording that does not fade, 99.7 to 99.9 % in three that do; the cells' size 0.748
  to 0.756 of the pilots'; the sign of the picture's cells against the pilots' never turned in 237 000 symbols.
  Before, the signs were taken for unknown: the pilots were averaged squared, over 32 symbols, and the roots unwrapped
  from one comb carrier to the next. Where the channel had a notch, or turned within the window, a wrong root put the
  rest of the half band upside down, and the average was two symbols late for the four it served.
  Now: the pilots with their signs taken off, averaged over 16 symbols whose middle is the middle of the four; the mean
  delay taken out; and each carrier from the 8 comb carriers around it, by the least-squares weights for echoes within 16
  samples of the mean delay (`Fit`). The comb carriers that say nothing (the empty centre's, the one at the adapter's
  DC, those not received) are on the line between their neighbours. The size and the 180 degrees come with it, so the
  running mean of the cells' power, the continual pilots' vote per half band and Combine's agreement of the antennas'
  signs are gone, and a fall or rise of the signal is followed within 8 symbols.
  Only pilots that were received count (`FrontEnd::kHeard`, `kFallen`: a symbol whose carriers have under twice the empty
  ones' power, and under half of what the symbols received lately had, is noise): a placeholder's or a deep fade's shrank the average for the symbols beside them (a bank lost: 0.77 of a 540p90 crop
  frame right). And such a symbol is a lost one to its frame (`frame_symbol`): judged like the others, one of noise that
  passed for the other kind moved every cell after it by a symbol. Both are asked, since another transmitter on the empty
  carriers alone reads as noise over the signal: with a bare carrier there 20 dB under the VTX, or 6 MHz of noise 12 dB
  under it, the first test alone took every symbol for a lost one and gave 0 of 60 frames (22 of 60 with the noise),
  where all 60 come with both, as before (720p60 and 540p90, 0.5 s each; `a_carrier_on_the_empty_centre`).
  Measured (cells wrong, main ff8e6643 / with this; antenna A; the mean of four recordings, 720p60, 1080p30, 540p90 and
  540p60, 0.6 s each, against main's decode of them as recorded; an echo 0.28 us late added, then white noise):

  | echo: size, turns a second | as recorded | 20 dB | 16 dB | 13 dB |
  |---|---|---|---|---|
  | none | 0.00 / 0.03 % | 1.36 / 1.27 % | 7.95 / 7.61 % | 19.27 / 18.70 % |
  | 0.5, 100 | 0.12 / 0.05 % | 4.14 / 3.35 % | 11.73 / 10.76 % | 22.02 / 20.92 % |
  | 0.5, 300 | 11.59 / 0.33 % | 16.50 / 4.77 % | 22.33 / 12.15 % | 29.97 / 22.03 % |
  | 0.8, 100 | 16.22 / 0.42 % | 20.67 / 7.68 % | 26.31 / 14.83 % | 43.76 / 33.17 % |
  | 0.8, 300 | 51.44 / 6.82 % | 53.29 / 12.05 % | 56.36 / 19.55 % | 60.65 / 45.75 % |

  (main's 0.00 is by construction; a frame not given, or given as another mode's, counts as all wrong: 142 / 49 of
  2510). At 5.8 GHz an echo turns 19
  times a second for each m/s its path changes by. Combine on the 720p60 recording at 20 and 13 dB: 0.42 / 0.40 and 8.99 / 8.78 %
  without an echo, 1.46 / 0.41 and 9.85 / 7.47 % with 0.5 at 300 Hz. In flight as recorded (R8, 540p90 crop, three clips
  of 2.6 s, fading 10 to 15 dB): the error of the symbols whose cells are known beforehand (the header's kind) -9.8 /
  -10.6, -8.7 / -10.2 and -6.5 / -7.8 dB with antenna A, frames 476 / 492, OSD packets 760 / 797; the weak 1080p30
  rec-214144 the same within 0.2 dB. The window: 32 symbols are a little better standing still (7.32 % at 16 dB) and
  much worse with the 300 Hz echoes (7.84 and 23.96 % as recorded), 12 the other way round. The middle of the window alone (the
  same 16 symbols two symbols late, as before) gives 2.72 % where this has 0.33.
  Cost, a PC, clang, a second of 720p60 (`push_sync` / `equalize`): antenna A 61 / 72 ms before, 64 / 67 ms now;
  Combine 104 / 98 before, 110 / 86 now. Pictures come 6 symbols (0.23 ms) sooner. No setting: nothing is left that the
  old way does better. Not on a phone yet. Tests: `echoes_that_move`, `the_channel_from_the_pilots`; the synthetic
  transmitter sends the pilots as a VTX does (it drew the scattered ones' signs at random, which is why no test
  could show any of this). Scripts: `logs/tghdz` in the worktree video-feed-issues-0a1855.
- **The continual pilots** (`native/dsp/hdz/pilots.h`, `pilots.cpp`, `FrontEnd::track`): each symbol's common phase and
  timing slope come from the 24 carriers that are the same in every symbol, against their running reference. Until
  2026-12-23 each was weighed by how much stronger it came than its reference (|now| / |reference|), so the pilots in a
  notch of the channel, whose reference is mostly noise, counted the most, and the slope was the sum of the steps from one
  to the next, which one noisy pilot turns by a whole turn. Now each has the weight it was received with, and the slope is
  drawn to the one the symbols before give reason to expect (the window moves by the VTX's clock; an echo in a notch
  swings a symbol's slope, and so does noise). Where the pilots do not agree, 25 windows half a sample apart are tried:
  a few samples went missing.
  Measured on 12 stretches of 2.6 s of the phone's flights (540p90 crop with deep fades, and the weak 1080p30
  rec-214144), before / after: antenna A 939 / 989 frames given, OSD packets 1522 / 1802 whole and 136 / 51 spoiled;
  Combine (antenna B was dead in all of them) 934 / 993, 1538 / 1852 and 138 / 33. With echoes and noise added to four
  recordings (0.5 s each; the echo 0.28 or 0.05 us late, turning 100 or 300 times a second), antenna A at 13 dB, cells
  wrong: an echo of 0.5 20.9 to 22.0 / 20.5 to 21.6 %, one of 0.8 24.1 to 27.6 / 22.1 to 24.7 %, and of its 700 OSD packets
  149 / 30 spoiled; no echo 18.7 / 18.4 %. At 20 dB, and with Combine, a little better everywhere. 1 to 9 samples cut out
  every 30 ms, untold: 322 to 324 frames, at 9 samples 259 / 332 to 339 of 339.
  Three things a simpler fit got wrong, each with a test: without the 25 windows a jump of 2 to 6 samples lost frames;
  with the slope drawn to 0 the band's edges were off after a jump for as long as the window loop takes to follow it; and
  with sines for the pilots' angles an echo 0.05 us late, which swings the delay of the whole channel by a sample or more,
  came out worse than before. Tests: `an_echo_in_noise`, `a_few_samples_gone`. On an LG G7 (one A75, Combine, 720p60, 5
  rounds) the sync stage -2.3 %, all of HDZero -0.6 %. No setting. Not live. Measurements and scripts:
  `logs/review/build/hzlink` of the review of 2026-12-23.
- **The noise two antennas share** (`native/dsp/hdz/mrc.h`, `mrc.cpp`): part of the noise on the adapter's two paths is one
  and the same, its own USB 3 link's mostly (0.14 to 0.73 of the amplitude on four recordings with nothing on air, rising
  or level along the band, its phase the same all along). Weights that take the two for unrelated add it up like a signal.
  Now it is read from the carriers the VTX leaves empty (the band's centre and 44 either side), one symbol in four,
  averaged over 256 symbols: a line along the band and a delay; and the weights are h' R^-1 / (h' R^-1 h), h the channels
  and R the noises' covariance. A group of carriers over three times the quietest's power (another transmitter) is left
  out. Where the antennas' signals over their noise add up to 25 dB and more nothing is read, and what is known counts by
  half and less: the empty carriers have the signal's own spill on them then (a form that read the centre alone, without
  this limit, had four times the wrong cells at 25 dB).
  Antenna B's fixed delay of 6 samples is gone with it (the two paths are within 0.15 samples of each other on 17
  recordings of three rigs; with it left in, such weights are worse than none): a bank less to copy, 4 samples more of the
  prefix for echoes. A board that does have it (wifi-sdr measured one) loses nothing: `noise_the_antennas_share`.
  Measured on three 540p90 recordings with an LG G7's own two-antenna noise laid over them (193 frames), main 59d6bd09 /
  this (the pilots' fit, above, is 0.01 to 0.3 points of it), cells wrong and blocks over 24 levels off:

  | noise (its coherence) | 12 dB | 14 dB | 16 dB | 20 dB | 24 dB |
  |---|---|---|---|---|---|
  | rec-215618 (0.72) | 30.9 / 18.9 %, 12.9 / 4.5 % | 20.9 / 11.2, 4.8 / 1.5 | 12.5 / 5.8, 1.46 / 0.51 | 2.78 / 1.10, 0.21 / 0.17 | 0.37 / 0.20, 0.11 / 0.10 |
  | open1-224201 (0.5) | 24.8 / 19.6, 8.8 / 4.5 | 15.6 / 11.4, 3.0 / 1.4 | 8.5 / 5.6, 0.87 / 0.46 | 1.45 / 0.75, 0.18 / 0.17 | 0.16 / 0.11, 0.10 / 0.10 |
  | rec-220147 (0.25) | 27.3 / 26.4, 10.1 / 9.4 | 17.7 / 16.8, 3.6 / 3.3 | 9.9 / 9.4, 1.13 / 1.05 | 1.92 / 1.76, 0.27 / 0.26 | 0.26 / 0.24, 0.16 / 0.16 |
  | unrelated | 23.6 / 23.4, 6.0 / 5.9 | 14.4 / 14.2, 1.7 / 1.7 | 7.4 / 7.3, 0.56 / 0.54 | 1.09 / 1.06, 0.22 / 0.23 | 0.17 / 0.16, 0.14 / 0.15 |

  That is 2 to 2.5 dB with the most noise in common. On recordings as they are, 13 strong ones and 15 stretches of flights
  (antenna B dead in most): the same frames as without. The weights are worked out from the channels themselves now, not
  from each antenna's gains (`channel_from`, `gains_from`), which takes two divides a carrier off and pays for the rest:
  on an LG G7 (one A75, Combine, 5 rounds) the equalizer +1.6 % on 720p60 and +0.8 % on a 540p90 flight, all of HDZero
  +0.1 and +0.2 % against main. Tests: `noise_the_antennas_share`, `the_noise_two_antennas_share`,
  `the_weights_of_two_antennas`. No setting. Not live: no recording of a weak HDZero signal with both antennas alive
  exists. Scripts: `logs/review/kit/hz.sh` of the review of 2026-12-23.
- **The symbols without cells, told by what was sent** (`native/dsp/hdz/sequences.h`, `sequences.cpp`,
  `SymbolKinds::tell`): the header's symbols and those without cells inside the picture are always one of two, every
  carrier +-1 by a fixed sequence, s[c] = s[c - 4] ^ s[c - 22]: the "sync", once a frame, its symbol 3, and the "fill", all
  the others (found by tinkerglass's OpenOFDM and checked here on 14 recordings of two VTXs in five modes and both bands).
  Held against its sequence a symbol's 745 carriers add up as one, in eight parts of the band so that a wrong guess of the
  channel's phase does not hide it: 0.27 to 0.97 of its power, where symbols of cells and noise have 0.041 at most (800 000
  symbols; in a flight's deepest fades 2 in 1000 lie between that and 0.1, too faint to say what they were); the line is at
  0.06. Before, a symbol's kind was told by how its cells lie, which a fade turns over, and one misjudged moves every row
  below it by a symbol; so a doubtful symbol held back the strips after it until the frame's count of symbols could settle
  it ("Stream slips", below).
  Now the frame starts by its sync symbol, and a symbol brings cells unless it is a known one; nothing else is doubtful but
  a symbol lost altogether, which still holds back its frame. That is from the first sync after a lock on: a VTX that sends
  other symbols goes on being told by how they lie (both rules, and the choice, are `symbol_kind.h`'s).
  Measured with fades added to four recordings (flat Rayleigh, each antenna its own, two draws, 1.8 s each), before / after,
  Combine: rows of the picture in their place at 20 dB and 100 fades a second 89.8 / 99.8 %, at 25 dB and 150 75.4 / 99.8 %;
  rows given over 4 ms late 3.9 / 0 and 7.7 / 0 %. One antenna: in place 91.0 / 96.7 and 91.9 / 95.5 %, late as before
  (its deepest fades lose symbols altogether). The 12 stretches of flights: antenna A 989 / 1003 frames, Combine 993 / 1004.
  Cost: only a symbol that does not plainly lie as picture is held against the sequences (`plain_picture`: 5 to 35 % of
  them are): on an LG G7 (one A75, Combine, 5 rounds) with the two changes before it all of HDZero is +0.3 % on 720p60 and
  -0.9 % on a 540p90 flight against main. No setting. Not live. Tests: `both_antennas_fading`, `the_two_known_symbols`,
  `a_symbol_told_by_what_was_sent`; the synthetic transmitter sends the sequences, or others (`hdztx::Options::sequences`).
- **The doubts know the channel** (`channel.h` `share_out`, `gains_from`, `mrc.h` `weigh`: `share`; `doubt.h`): a cell's
  doubts, by which the Hide keeps a block back, took the symbol's noise for every carrier's alike. After the equalizer a
  carrier in a notch has its noise raised with it, and nearly all the wrong bits are there. Now the symbol's error is
  shared out over the carriers by the channel (with two antennas, by both), but for an even part at -23 dB, what a strong
  signal has on every carrier. Measured with an echo and noise added to four recordings (0.5 s each, antenna A), before /
  after: with an echo of 0.8 wrong sign bits doubted 25 to 42 / 78 to 85 %, and in the picture, the Hide on, 8 x 8 blocks over
  48 levels off at 13, 16 and 20 dB 4.48 / 2.63, 3.35 / 1.69 and 1.41 / 1.03 %; an echo of 0.5 at 13 dB 2.67 / 2.00 %;
  without an echo the same. In flight as recorded the blocks that flash 0.655 / 0.642 % with antenna A, 0.698 / 0.645 %
  with Combine, blocks left as they were 0.87 / 0.92 and 0.59 / 0.62 %. On an LG G7 (one A75, Combine, 5 rounds) the
  equalizer +2 %; all of HDZero with the three changes above +0.6 % on 720p60 and +0.3 % on a 540p90 flight against main.
  No setting: it is part of Hide bad blocks. Not live. Test: `the_doubt_knows_a_notch`.
- **These four together** (2026-12-24, the code as it is, over the resampler and the undone DC filter below; the same
  flights and fades), without them / with them: frames given with antenna A 936 / 1002, OSD packets spoiled 132 / 50;
  Combine 940 / 1003 and 141 / 30. Fades, Combine: rows in their place 89.9 / 99.8 % (100 a second) and 73.9 / 99.8 %
  (150), over 4 ms late 4.5 / 0 and 8.7 / 0 %; one antenna in place 91.0 / 96.8 and 92.0 / 95.5 %, late as before. The
  Hide on, in flight: blocks that flash by 48 levels 0.95 / 0.63 % with antenna A, 1.02 / 0.63 % with Combine, blocks
  left as they were 2.7 / 0.9 and 2.7 / 0.6 %.
- **The adapter's DC** (`native/dsp/hdz/channel.cpp`: `channel_from`, `dc_comb`; since "The scattered pilots", above,
  nothing is unwrapped, and the comb carrier at the DC is on the line between its neighbours; what follows is how it
  was found, and its numbers are the estimate's before that): the 8812BU's DC canceller leaves a
  notch at the samples' 0 Hz (a high pass of one pole, 3 dB down at 28 kHz at 0 dB of gain: "The adapter's DC
  filter, undone", below), and the tuning puts that up to 2.5 MHz from the VTX's centre, among its carriers. The
  equalizer has the channel's rotation per comb carrier from the scattered pilots squared (their signs are unknown), so
  it unwraps the square roots from one comb carrier to the next; a comb carrier within a carrier or so of the notch is
  turned by up to 90 degrees against its neighbours, the unwrapping took the wrong root there now and then, and every
  carrier from there to the band's centre was equalized upside down. On the one 540p60 recording (a Nano 90 in the
  narrow band, pilot1-20261205-213904; the DC at carrier 114.9, a carrier under the comb carrier 116) that was a grid of
  wrong blocks at the same places in every frame with any antenna setting, and antenna B alone gave no frame. The narrow
  band sets it off: there the channel turns by -45 to -60 degrees from one comb carrier to the next (mostly the FFT
  window's place in the prefix; -52 and -59 on that recording's antennas), so unwrapping against no turn had 30 to 45
  degrees in hand on one side, and noise took the rest. Now the comb carrier within 1.5 carriers of the DC (where the
  tuning and the carrier loop put it: `EqIn::dc`, minus `Status::carrier_hz` in carriers) is taken from its two
  neighbours, each turned one gap towards it by the channel's mean turn (the comb carriers' turns squared, summed and
  halved), and in the narrow band the unwrapping goes along that mean turn. In the wide band it stays against no turn
  (along the turn moved 17 of 37 recorded cases there, most for the better but not all).
  Measured on that recording (`hdz_replay --frames`; 8 x 8 blocks more than 12 levels off the run's median picture,
  in frames not static), main 9fed9fc / with this: Combine 3.83 / 1.15 %, antenna A 7.58 / 1.29 %, Best 3.85 /
  1.17 %, antenna B alone no frame (59 dropped) / 59 frames at 1.65 %; Combine with noise added to 14, 12, 10 and
  8 dB 5.16 / 1.25, 5.98 / 1.66, 8.32 / 3.57 and 14.60 / 8.56 %. No frame is static in either; the wrong blocks left
  fall at random places. EVM with Combine -22.9 / -24.7 dB, antenna A -8.1 / -14.0. In the wide band no recording
  that decodes has a comb carrier that near its DC (the phone's and the Nano 90's: 2.5 to 3.8 carriers off), and
  their pictures are main's byte for byte (42 cases: the three 540p90 recordings with Combine, A, Best and noise to
  10 dB; the phone's of 2026-12-06, the modes' and the live Pixel ones, one antenna and both); a VTX 2 MHz from the
  tuned centre puts its DC by the comb carrier 76 (R1 on 5658 tuned to 5660: 75.8). `kp_hdz_tests`
  `the_adapters_dc_notch`: the synthetic transmitter through the adapter's canceller (`hdztx::Options::dc_notch_hz`,
  40 kHz), the DC a carrier either side of a comb carrier in 540p60, and half a carrier and one carrier from one in
  720p60, antenna A and Combine: every frame 0.99 of its cells right, where main's front end gives worst frames of
  0.87 and 0.88 in 540p60 and 0.91 to 0.96 in 720p60 (8 of the 24 checks fail there).
  Cost: the mean turn, worked out with the gains once a pilot cycle in the narrow band, and where a comb carrier is
  filled in the wide. `hdz_replay --bench` on a PC, least of 9 by
  turns, main 9fed9fc / with this: the equalize stage 0.037 / 0.037 s for 3 s of 540p60 with antenna A, 0.054 /
  0.055 s with Combine, and on the wide band's 540p90 crop, 540p90 and 720p60 recordings within 2 ms of 0.08 to
  0.26 s (the bench's step is 1 ms). An earlier build of it with #75's change took 0.5 % more CPU on the LG G7 in a 540p60 Combine
  watch. No setting: it is not a stage of its own. This code has not run on a phone, nor live on a 540p60 VTX (none
  on hand). Measurements and scripts: the PR's (`logs/rev40/scratch/nb60` and `nb72` in the 40 MS/s review's
  worktree) and its review's (`logs/pr77-review`).
- **The adapter's DC filter, undone** (`native/dsp/hdz/resample.cpp` `Resampler::Lanes::mix`, `Resampler`'s
  `dc_corner_hz`): the DC canceller is a high pass of one pole at the samples' 0 Hz. MEASURED with an RF
  probe on 2026-12-18 and 19 (an HDZero VTX on R5 beside the adapter, 0 dB of gain, tuned to 5805 MHz against 5800 MHz,
  so that the same RF frequencies are compared with and without the DC among them; the PSD's Hann window in the one-pole
  fit): within 0.5 dB of one pole from 5 to 400 kHz, 3 dB down at 27 to 30 kHz (a time constant of about 5.7 us) on both
  paths; narrower than the +-50 kHz read off the recordings of 2026-12-05. The notch is the same on the raw ADC samples
  (the LA's 160 MS/s tap, before the DFIR) as after the receive chain at 40 and 80 MS/s, and at 20, 40 and 80 MHz of RF
  width: it is made in the analog chain. No RF register narrows it, and the tuning cannot move it off the 5 MHz grid
  (the probe's other findings: a 10-bit offset in RF 0xBD moves the synthesizer by 0 to +1.8 kHz, nothing more). One carrier
  from the DC the filter takes 3 dB and turns by 45 degrees, the two sides opposite ways, and its tail (5.7 us) carries
  each symbol into the next past the 1.2 us prefix. The first remedy (PR 130) divided the pilots and the gains near the DC
  by the filter, which puts size and phase right but not the spill: on a strong signal some 20 luma blocks a frame still
  stood out as stray squares.
  Now the resampler undoes the filter in the samples, before the mixer: with y as it came, what the filter took is x - y =
  m, m' = (a - l) y - l m, a its corner and l = 3 kHz, a high pass that stays so that a wrong offset or a hole is
  forgotten (in 0.05 ms). The offset comes off first (m makes what is left of it 9 times as much), so nothing is undone
  in a watch's first 0.1 ms, before its mean is any good, and after placeholders for lost samples, which neither the mean
  nor m learns from, m starts anew. Each of the resampler's eight groups sums its own inputs, and what the groups before
  have gathered is added after. The gains' correction is gone; the comb carrier at the DC is still taken from its
  neighbours. The watch and the scan's try undo it at `hdz::kDcCornerHz` (28 kHz), `hdz_replay` by default (`--dc-corner
  0`: left in); a front end alone does not, for samples that never went through the adapter; `kp_gen --hdz` puts the
  filter on its recordings, as the adapter would.
  MEASURED (2026-12-24). Synthetic, 30 dB, one antenna, cells wrong, left in / by the gains (PR 130) / undone: the DC at
  carrier -37.9 0.70 / 0.26 / 0.12 %, at -75.9 0.66 / 0.16 / 0.10 %, at -38.5 0.61 / 0.24 / 0.17 %; the DC in the empty
  centre (R2, R7) none wrong. Recordings, luma blocks a frame that break off from all their neighbours, by the gains /
  undone: rec-222732 23.8 / 6.7 (antenna A alone 23.5 / 5.1), rec-222057 21.7 / 7.2, rec-223025 22.3 / 6.5, rec-230928
  20.9 / 11.5, rec-231012 22.1 / 13.6, 1080p30 rec-220523 48.5 / 10.0, 540p90 pilot1-20261205-210252 18.3 / 4.3.
  With l = 1.5 kHz (2026-12-23): at 14 dB 13.61 left in, 12.92 % undone (without a filter 12.84); a filter of 20 or 40 kHz
  undone at 28 still under left in by a factor of 6 to 9; real two-antenna noise laid over four still scenes, blocks off
  the scene (each pixel's median over the frames), by the gains / undone: 0.35 / 0.12 % as recorded, 0.39 / 0.19 % at 20
  dB, 0.85 / 0.70 % at 16, 4.28 / 4.21 % at 13. The weak flights the same. The corner from 25 to 35 kHz makes no
  difference.
  What the adapter adds after its filter is the price: undoing it makes that a / l times as large at the DC. MEASURED
  with nothing on air (two phones, both paths; `n40_a` at 15 dB of gain, three recordings at 30 dB): as it comes the
  noise is as strong at the DC as beside it at 15 dB (-0.4, +2.4 dB) and 3 to 10 dB weaker at 30 dB, where more of it
  is the air's; undone with l = 1.5 kHz the DC's carrier has 9 to 23 dB more than the rest, with 3 kHz 4 to 18. So l
  is 3 kHz, not the 1.5 that left the fewest strays (4 a frame, 9 with 4 kHz): against twelve strong still scenes the
  two are 31.58 (1.5) and 31.62 dB with hiding off, 32.98 and 32.96 with it. Those scenes made weak (10 to 20 dB) in
  that noise, hiding on: 31.98 -> 32.15 dB, at 15 dB of gain up to +0.7 (antenna B at 13 dB). And a lock holds longer
  on a very weak signal: the weak antenna of four flights by itself (29 s), whole frames with l = 1 / 1.5 / 3 / 6 / 9
  kHz: 414 / 569 / 709 / 737 / 745, locks 245 / 196 / 160 / 152 / 151 (main 440 frames, 166 locks); the good antenna
  and both together the same at any (919, 920). The noise is read without the empty carriers within 3 of the DC
  (`channel.h` `tells_noise`), which are in the band's centre on a channel tuned without a shift (R2, R7). Read with
  them, as it first was, no signal under 17 to 20 dB locked there at 15 dB of gain, nor under 8 to 12 dB at 30 (main
  10 to 14, and 6); now it does from 10 to 14 dB, and 6 to 8 (`kp_hdz_tests` `a_weak_vtx_tuned_without_a_shift`; the
  synthetic transmitter's noise comes after its filter now).
  m is held to 5/8 of full scale: a bare carrier within some 3 kHz of the DC and nearly half as strong as the ADC takes (30
  ms of it at 900 counts) had the FFT's sums past a 16-bit float's 65504 otherwise, and on an LG G7 every cell of every
  frame after it was doubted for as long as the watch lasted, or no frame came (the carriers' noise had become infinite:
  `doubt.h` `CarrierNoise`): `a_carrier_at_the_adapters_dc`, `a_full_scale_carrier_at_the_dc`.
  Cost on an LG G7's Cortex-A75: the resampler 339 -> 382 ms a second of signal with both antennas, all of HDZero 1070 ->
  1106 (the resampler without FP16 561 -> 656). It ran over recordings on the G7, not live yet. No setting: it takes the
  place of the gains' correction. Tests: `the_adapters_dc_filter_undone`, `the_adapters_dc_filter_on_data_carriers`.
  (A comparison against a decode by the build before counts its stray squares
  as right.) Earlier: the 40 MS/s review's lane hdz-dc built the same, stepped every 16 samples; never merged. Scripts:
  `logs/rfprobe` (the probe) in the worktree chip-tuning-step-reduction-753a50.
- **The adapter's offset** (`native/dsp/hdz/resample.cpp`, `Resampler::process`): the 8812BU leaves an offset of its own
  (its LO leak) at the samples' 0 Hz, and wifi-sdr tunes that to the 5 MHz Wi-Fi grid: 2 MHz from the carrier on R1, R3,
  R6 and R8 and 1 MHz on R4 and R5, where it lands on data carriers (about +-76 or +-38, plus the VTX's own offset); on
  R2 and R7 it falls in the signal's empty centre, where acquisition and the noise reading look. MEASURED in the app's
  recordings of 2026-12-06 and 2026-12-11 with both paths (30, at gains 0 to 48 dB): path A's is 8.9 to 10.5 LSB, about
  (-9, +4), in 23 of them, path B's 4.4 to 6.3, about (+4.5, +3), in all 30, whatever the gain (in the other 7 a signal
  near the ADC's top, rms 1230 to 1380, pulls A's mean to 2.3 to 7.6); on an empty channel A's is 5.5 dB over the noise.
  (kepyur's notes, "Two antennas", give B ~21 and A 2.4 in the recordings of 2026-11-24.) kepyur's resampler took it out
  only when asked (`remove_dc()`), with two antennas combined; every `Resampler` now takes it out, of whatever it is
  given (a running mean over 6.6 ms of the inputs before), so one antenna (an
  adapter with one path), the scan's HDZero try and `hdz_replay` have it out as Combine had. Best's selector goes on
  taking each antenna's own out first (`select.h`): a change of antenna is a step in the offset, which the resampler's
  one running mean would be wrong about for milliseconds; after the selector the resampler finds nothing left.
  With no signal (`n40_a`, the phone's recording of an empty channel, 2.4 s), main cb757c2 / with this: with one antenna
  the front end found a "prefix" in every try (the offset agrees with itself at any lag) and the band's mask passed (one
  strong bin), so it locked and unlocked 1344 times, 560 a second, and its thread took 17 to 22 % of a PC core (the
  least of three rounds by turns: 18.8 % with g++, 17.0 with clang); with the offset out, 612 tries, none finds a
  prefix, and 2.3 to 3.6 % (2.3 and 2.5). #90's study found the same on 9fed9fc. Combine had it out already (612 tries,
  no prefix).
  Per-carrier error over data symbols (squared distance to the nearest point, against the median carrier) of the two
  carriers either side of the adapter's centre, one antenna, main cb757c2 / with this: `rec-134602` (R8, 540p90 crop,
  the centre at carrier -78.5, 4 s) +20.3, +18.3 / +6.3, +6.0 dB; `rec-213551` (R5, 720p60, -41.5, 4 s) +20.1, +22.0 /
  +11.7, +12.2 dB; `rec-224955` (R5, 720p60, 2026-12-11, 2 s) +4.2, +9.4 / +3.5, +4.4 dB. Best measures as one antenna
  with it out, Combine as before (+6.8, +6.5; +11.9, +12.4; +3.1, +4.0). (First measured on b31d68b, 2026-12-10:
  `rec-213551` +16.6, +18.5 / +7.9, +8.4; those carriers' own error is the same now, -9.4 dB with it out against -9.3,
  and main's median carrier is 3.9 dB better.) With one antenna the frames are as before (326, 110 and 114; on b31d68b
  310 -> 315 and 107 -> 108: main now decodes those with the offset in too), EVM -14.7 / -14.7, -20.7 / -21.8 and
  -11.3 / -11.3 dB; of the frames both give, 13.1, 6.5 and 22.3 % of the 8 x 8 blocks change (5.0, 3.7 and 7.0 % by more
  than 24 levels). Combine: the same pictures byte for byte. Best, its samples now cleaned twice (the selector's rounded
  mean of an eighth of them, then the resampler's): the six recordings of 2026-12-06 with a signal from eight starts
  0.1 s apart, 7 s each, 9357 -> 9349 frames (4 runs more, 6 fewer, 38 equal, the largest -5), where the resampler's
  removal alone in place of the selector's moves them as much (9357; 7 more, 4 fewer, the same -5); B is dead in those,
  so no run changes antenna. On the synthetic VTX with the offset on both antennas and 300 changes of antenna (12 seeds
  of 1 s: alternate fades on R4 and on R2, slow fades, a still weak signal) 2554 frames either way, two runs 2 frames
  apart, the cells right the same to 2 in 1000. With the selector's removal out, the alternate fades on R4 lost
  37 of 571 frames (b31d68b): the step at each change. `kp_hdz_tests` `the_adapters_offset`: (21, -13) and (-17, 12) LSB
  on the antennas (`hdztx::Options::leak_a`, `leak_b`) of a VTX 70 kHz off R4 and off R2, one antenna, Combine and Best:
  frames, cells, EVM and signal over noise as without it; with the removal taken out 16 of its 30 checks fail (one
  antenna's EVM -17.3 dB against -25.5 on R4; on R2 neither one antenna nor Combine locks).
  Cost: the sums for the mean are taken in the mixer's own loop (the NDK's arm64 build made a loop of their own 5
  instructions a pair). Counted under qemu per 40 MS/s pair (arm64, the app's flags), main cb757c2 / with this: one
  antenna 39.9 / 40.5 instructions (+1.5 %), each of Combine's antennas 45.4 / 40.5 (-10.8 %); Best's one resampler pays
  what one antenna's does. On a Ryzen 9 7950X (2 s of `rec-134602` in 4096-pair pieces, least of 9 runs, the least of
  five rounds by turns; other work on the PC moved the rounds by up to 20 %): one antenna 2.65 / 2.77 ns a pair with g++
  (+4 %), 2.50 / 2.57 with clang (+3 %); each of Combine's antennas 2.94 / 2.77 (-6 %) and 2.77 / 2.57 (-7 %). The
  output is main's Combine removal to the bit (g++ and clang, with and without fast-math, and arm64). No setting: it is
  not a stage of its own. Not run on a phone. Measurements and scripts: the PR's (`logs/dcall` in worktree
  thermo-nuclear-code-quality-pr-55-e4dfb1) and its reviews' (`logs/pr70-review` in worktrees
  thermo-nuclear-pr-70-af0ccd and thermo-nuclear-pr-78-485be7).
- **The resampler, eight groups side by side** (`native/dsp/hdz/resample.cpp` `Resampler::Lanes`, `eight.h`): the
  resampler was the largest part of an HDZero watch, on an LG G7 32 % of a big core for each antenna. It takes a block of
  320 inputs at a time as eight groups of 40, and works the groups' outputs out beside each other: a vector holds the
  same input, or the same output (27 a group, 17 in the narrow band), of all eight. So every load and store is a whole
  vector in its place and nothing is added up across a vector. One output at a time, its 24 products lying in three
  vectors that had to be added up, a Cortex-A75 took 26 cycles an output for 11 vector operations: such sums, not the
  products and not the unaligned loads, were the cost (MEASURED with the forms side by side: loads all on 8 bytes 23,
  the 27 branches written out with four outputs' sums taken together 18, this 6.6). The filter's taps and what comes out
  are as they were.
  Inputs short of a block wait for the next call (8 us at the most), so the samples that stand in for lost ones begin
  and end inside what the resampler hands on: `process` says where (`LostSpan`), and the front end is told. The
  oscillator is one table for an offset of whole 125 kHz, which every channel's is from the radio's tuning (MHz both); at
  another it is made anew every block.
  It is written once over two arithmetics (`eight.h`, `arithmetic.h`): 16-bit floats, eight to a NEON register, where an
  arm64 core has ARMv8.2's FP16 (the Cortex-A55 and A75 and Arm's cores since; `has_half` asks the kernel, whose
  `/proc/cpuinfo` names it `fphp asimdhp`), and 32-bit ones in fours everywhere else: older arm64 cores, the PC, the
  browser. The numbers are floats, not 16-bit whole numbers, because a float's error goes with the number: 65 dB under the
  signal, 63 under a dead antenna's noise (whole numbers were 28 to 36 dB under that). The desktop tests run
  both: off arm64 the 16-bit one is 32-bit floats with every step rounded to 16 bits and held to their range (over 65504
  there is only infinity, as on a phone), so `hdz_replay --floats 16` on a PC shows what a phone gives (`--floats 32`: the
  32-bit one on a phone), and `KP_HDZ_FLOATS=16|32` does the same for `kp_sim`; the radio's log says which a watch has.
  Cost (2026-12-23), cycles an output, mixer and all, before / now: LG G7's Cortex-A75 29.2 / 16.1 in 16-bit floats and
  37.1 / 27.9 in 32-bit; its A55 68.8 / 27.6 and 94.8 / 53.8. `hdz_replay --bench` on the G7, 720p60 with both antennas,
  ms a second of signal: on the A75 resample 635 -> 374 and all of HDZero 1500 -> 1232, on the A55 2446 -> 1120 and
  5432 -> 4030 (each block is copied together first: read from the recording in eight places at a time, it came to the
  A55 so late that the resampler took twice that).
  No setting. `kp_hdz_samples_tests`: `the_resampler_as_defined` (both arithmetics against the filter's definition worked
  out in doubles, both bands, both kinds of offset), `the_resampler_in_half_floats` (the two against each other at levels
  150, 245 and 10, any chunking the same bits, full scale), `lost_samples_are_told_by_their_place`,
  `a_half_floats_range`.
- **The samples and the FFT in 16-bit floats** (`native/dsp/hdz/samples.h`, `symbol.cpp`, `fft.cpp`): from the resampler
  on the samples stay 16-bit floats, on every machine (half the memory that goes from thread to thread and round the
  front end's ring), and where the core has FP16 the front end works in them as far as the equalizer: a symbol's
  carrier taken out, its FFT, the band turned by its phase and slope, the cyclic prefix's sums. All of it is written once
  over the two arithmetics, like the resampler. The FFT's error is 61 dB under its output at any level, the ADC's full
  scale stays in range. The band goes to the equalizer in 32-bit floats as before.
  Decoding is main's (2026-12-23): real two-antenna recordings with real noise laid over them at 12, 14, 16 and 20 dB,
  193 frames each: cells wrong the same to 0.02 %, blocks to 0.05 %; 13 recordings as they are: the same frames but for
  one or two of the three weak flights' (81, 53 and 77: 81, 53 and 75), EVM the same or up to 0.5 dB better.
  Cost, `hdz_replay --bench` on an LG G7's Cortex-A75, 720p60 with both antennas, ms a second of signal, before the
  resampler's change / with it / with this: resample 635 / 374 / 339, sync + FFT 425 / 425 / 299, all of HDZero 1500 /
  1232 / 1070. A transform takes 5,800 cycles for 11,400. Without FP16 (`--floats 32` there) resample 767 -> 561 and
  sync + FFT 428 -> 486. On a PC (g++, SSE2) the resampler takes a third longer than before it all and the sync side a
  fifth (its 16-bit floats are made by hand).
  Tried: a ring of 16 K samples while locked, which stays in the cache, in place of the 512 K a new lock reads: no gain
  on the G7. What is dear there and may be next: an int16 made a float (4 cycles for eight), a 16-bit float made 32-bit
  (2 for four); additions, products and shuffles take one or less.
  `kp_hdz_samples_tests` `the_fft` (both against the transform's definition), `kp_hdz_tests` `the_decoder_in_half_floats`
  (frames, cells, EVM, the status's carrier as with 32-bit floats; one antenna clean and weak, two combined).
- **Late headers** (1080p30: `k1080p30` in `mode.h`, `SymbolKinds::Place::Before`, `FrontEnd::start_frame`): a 1080p30
  VTX's headers and its pictures keep the camera's time each by itself. Measured frame by frame on rec-221735 (240
  frames) from how the symbols' cells lie, not from what the decoder took them for (the frame before's last cells, the
  header's run of 13, the first of three 16QAM symbols in a row after it): through stretches of frames (8 cycles of
  four, then 10 without, 11 with, 10 without, 9 with, 6 without, 6 with) the header of the frame that is long by the
  pictures' count comes a symbol late, 853 symbols after the header before it, and its picture where the pictures'
  cycle has it, 34 symbols from that header's start where it is else 35: 35 of 239 frames, each of the 34 whose next
  frame shows it the long one (rec-214144, a weak signal: 10 of 79). Such a frame went wrong in one of two ways. Begun
  at its header (a front end that locked inside such a stretch learns the frames' cycle from the late headers, and has
  them on time), its picture was taken from 35: the first symbol's cells lost and the rest out of place, a frame of
  static every fourth frame while the stretch lasts (as recorded 7 of rec-221735's 235 frames given, 4 of rec-214144's
  31). Begun on schedule (a front end that knew the cycle before the stretch has the frame due while its header's run
  stands at 12, a symbol before it ends: 38 of the 240 as recorded) its cells were in place, the schedule keeping the
  pictures' time, but it stayed a frame begun on schedule: given whole and never in strips, and given up as noise
  where its symbols' error is over -18 dB, which with `hdz_replay --snr` noise at 20 dB or less was every one of them,
  a sixth of the recording's frames. (The header that ended a symbol later was passed over as the frame's own;
  `start_frame`'s clause for it could not be reached.)
  Three changes. 1080p30's pictures are taken from 34, the earliest they begin, as 540p90's are from 38. It stays a
  measured mode (`PictureStart` learns nothing for it): set back to "from 19, learned", the learner found 34 on
  rec-221735 eight times in a row (at its 256th frame that taught, after some 9 s), but 22 on the weak rec-214144
  (some of 1080p30's symbols 20 to 34 are of neither kind); letting a frame begun on schedule teach once its header
  shows a symbol later changed nothing learned on either. Before a
  frame's picture has begun, a symbol whose points lie on the axes (`axes` over 0.1) is the header's whatever its
  share and its loudness say (`Place::Before`): the header's last symbol has its own kind on one side only, so it is
  hardly louder than the symbols around it (1.07 x, where one of its kind alone inside the picture is 1.14), and with
  noise at 8 dB its points are under the cells' rule's 0.45 in over half the frames (+0.43, a tenth under +0.27) and
  its share over the line in 64 %, so by the cells' rule it would bring picture cells in 223 of 416 frames (4 with the
  new line, and the picture's first symbol, -0.23, passed over in none); taking the pictures from 34 without it cost
  more at 8 dB than it gained (113 -> 79 frames in place, on the main before #79). And a header that ends a symbol
  after a frame was begun on schedule is that frame's: the frame stays where it began and goes on as one whose header
  was seen (read for its mode, given in strips, judged at its end as those are).
  Measured on the phone's recordings rec-221735 and rec-214144 (1080p30), rec-213551 (720p60) and rec-134602 (540p90
  crop), 8 s each, as recorded and with noise at 20, 14, 10 and 8 dB (two seeds), 36 runs: frames given with their
  cells in place (the first cells taken at the picture's first symbol, as the recording's own symbols show it, and the
  stream whole), main 7e85302 -> with it, as recorded and at the four levels: rec-221735 227 -> 234, 378 -> 468, 376
  -> 466, 375 -> 465, 293 -> 376 (of 240 frames, and of 480 with noise); rec-214144 27 -> 31, 54 -> 62, 48 -> 56, 48
  -> 54, 48 -> 54; rec-213551 104 and 191 as before, 139 -> 143, 51 -> 63, 26 -> 33; rec-134602 489, 973 and 951 as
  before, 901 -> 914, 877 -> 880.
  In all 6576 -> 7007, and frames given with their cells out of place 136 -> 13 (1080p30's 95 -> 0, 720p60's 26 -> 3:
  the header's last symbols before its picture, taken for picture). Frames given at the frames' true starts as an
  earlier measure has them (the whole header's pattern matched, which puts a late header's frame at its header): 6999
  -> 7102, no recording or level fewer. Runs kept out of the choice: a third seed 2875 -> 3078 (out of place 60 -> 6),
  both antennas combined 3681 -> 3866 (73 -> 13), two more 540p90 crop recordings (rec-134613, rec-134831) 2885 ->
  2890 (25 -> 22), none fewer in any. (On 9fed9fc, where the change was made: 6533 -> 6975 and 131 -> 12.) The parts
  were measured apart on the main before #79 (dbf7357: 5756 in place, 59 out of place): the pictures from 34 alone
  5747 (68), the header's rule alone 6003 (59), the pictures from 34 with the line before the picture 5804 (11), all
  three 6051 (11), and there the final build's frames were the measured rule's in all 36 runs, event for event. On
  7e85302, all but the line: 6666 in place and 354 out of place (rec-221735 at 8 dB 190 and 186 of 480), so the
  pictures from 34 need it. The line stands before every mode's picture: on the three 540p90 crop recordings
  (pictures from 55, begun at 55 or 56; 28 runs) 7 frames more in place and 8 fewer out of place, none fewer in any
  run; on the Nano 90's (three 540p90 and one 540p60, from 38, begun at 38 or 39; each eight times in a row, Combine
  and antenna A, noise from the first sample at 14 to 8 dB, three draws) the same frames from 12 dB up and on two of
  the four at every level, and at 10 and 8 dB on the other two 0 to 8 fewer of about 680 static (over 30 % of their 8
  x 8 blocks off the clean picture), none more. On the synthetic transmitter, which now sends 1080p30's late headers
  (through every other three cycles), at 14 dB the late frames no longer go (20 -> 23 frames of 27 sent), and with
  every fourth header late from the first frame on, the late frames come whole where they had 0.53 of their cells
  right clean and 0.30 at 8 dB (`kp_hdz_tests` `late_headers_as_recorded`; the line before the picture is
  `kp_hdz_rules_tests`'). Cost: nothing in the per-carrier loops (on arm64, against main 7e85302, every loop of
  `equalize_symbol`, `equalize_in`, `take_cells` and `frame_symbol` the same length; `frame_symbol` 433 -> 445
  instructions and `start_frame` 234 -> 250, once a symbol; `hdz_replay --bench`, the least of 10 by turns against
  7e85302 on five recordings: the equalize stage within +0.6 % with g++ and 0.0 % with clang, all stages -0.6 to
  +1.0 % and -0.4 to +0.2 %, which is scatter).
  Tried and left (on dbf7357). The frame moved to its header, the next frames' places taken from the longer gap: the
  same frames (6050 for 6051), with more to keep, and a header whose first symbol noise took for a picture symbol ends
  a symbol late too, where the frame is in place. A frame begun on schedule judged as the others are (noise alone), or
  by twice the error of the last frame whose header was seen: 234 more frames in place over the runs, nearly all
  1080p30's at 10 and 8 dB (302 -> 324, 139 -> 221); but on an input made too strong (rec-221735's samples times 3 to
  8 and limited, from 2 s to 4 s) it gave about 50 frames of garbage in those 2 s (0.11 of their cells right) where
  the -18 dB rule gives none, and those frames' symbols measure as a 14 dB signal's do (error -13 dB, share 0.28,
  `axes` -0.52): nothing in a symbol tells them apart. So that rule stands, and on 7e85302 with the change it still
  gives up 188 frames begun on schedule with their cells in place over the 36 runs (1080p30 26, all at 8 dB; 720p60
  46; 540p90 crop 116), where 7007 are given in place. The line before the picture at the picture's end as well: 5
  of 540p90 crop's 4192 frames cut short, none gained. That line at 0.2: one frame more out of place at 8 dB. Not on a
  phone. Measurements and scripts: `logs/sched` of the PR's worktree (`place.py` the measure, `layout.py` the frames'
  layout) and its review's (`logs/pr88-review`).
- **The frames' place after a break** (`FrontEnd::own_span`, `late_header` in `frames.cpp`,
  `VtxMode::frame_says_long_header`): after a lock or a move the frames start over, the first header seen begins one,
  and their rhythm waits for two headers whole frames apart. A move cannot keep the frames' place: missing samples take
  whole symbols with them, which the cyclic prefix does not tell (on the phone's recordings, of 55 single moves between
  two frames given, one of -250 samples skipped 5 symbols, a lost bank, -500 skipped 10, and only a move of +9 none).
  Until the rhythm was known, a header-like run in the first frame's picture (a fade's turned symbols) began a frame of
  its own, 60 to 200 symbols into the true one, which went: as recorded 7 such on main 9fed9fc (3 after a lock, 4 after
  a move), 4 on main 29a84cd. Now a frame that says the VTX's mode by the run of the header's kind after its header
  keeps the headers seen in its picture out, as its own (`own_span`: its length less `picture_from - 16` symbols, 245
  in 540p90 crop and 834 in 1080p30, where any other frame keeps `HEADER_SPAN`, 55). Only 540p90 crop and 1080p30 can
  say so, their run going on past the symbols the mode is read from: a frame begun at a run inside a picture reads as
  720p60, so a 720p60 frame's word proves no header, nor does a frame of a mode the symbols do not tell. The word
  proves the header, not its place to the symbol (a 540p90 crop frame reads as such begun up to 7 symbols late, a
  1080p30 one up to 11), so the span ends where the next frame's header can come at the soonest should this one's have
  been seen late, and the rhythm still waits for the next header. (The PR first had such a frame put the rhythm. On
  main 29a84cd a frame begun two symbols early after a move, in rec-134602 with a bank lost every 0.7 s, then had the
  next nine headers passed over as late, three of those frames whole, until a long frame's symbol took the offset in;
  and #88's measure, Late headers above, lost frames in place: 7007 -> 7005 in its 36 runs, 3078 -> 3053 with a third
  seed, 3866 -> 3842 with both antennas.) And a header late against the rhythm by no more than its 13 symbols can be,
  ending before the mode's first picture symbol (`late_header`: 39 symbols past a long frame in 540p90 crop, 18 in
  1080p30, 1 in 720p60, asserted), is the header of the frame at the rhythm's place, which began neither at a header
  nor on schedule, its first symbols lost in a fade: it begins nothing, and is no sign that the frames moved (missing
  samples bring them sooner, and no loss of whole banks that leaves the window on the symbols, 55, 110, ... banks in
  the wide band, puts them late against the rhythm). It never meets Late headers' header a symbol after a start on
  schedule, which is within that start's span. On main 9fed9fc two such headers 285 symbols apart in rec-134831 were
  taken for moved frames, and the true headers of the next two frames began none (158 -> 160 whole frames); on main
  29a84cd the seventeen recordings never take two late headers for moved frames, and the rule passes over 10 to 21
  headers in each condition and changes no frame.
  MEASURED on the seventeen recordings that decode (antenna A, whole), main 29a84cd against this, as recorded, with a
  lost bank cut in every 0.7 s and with noise added to 14, 11 and 8 dB: frames given 2637, 2594, 2534, 2461 and 2273 ->
  1, 1, 2, 0 and 1 more; whole frames 2386, 2345, 2276, 2109 and 1440 both, in every recording; dropped 5, 5, 5, 2 and 7
  fewer; true frames given up for a later header 4 -> 0, 4 -> 0, 4 -> 1, 3 -> 1 and 10 -> 4; frames begun off the rhythm
  (no frame given next to them whole frames away) 2, 3, 3, 2 and 4 both. The frames kept come in rough stretches after a
  break, as part frames. #88's measure (frames given with their cells in place; 36 runs): 7007 in place and 13 out of
  place both, the same in every run; a third seed 3078 both, both antennas 3866 both, rec-134613 and rec-134831 2890 ->
  2891; no run fewer in place or more out of place. `kp_hdz_tests` `a_header_like_run_after_a_break` (540p90 crop and
  1080p30, a run in the first two frames after a lost bank and after a burst of breaks that ends in a lock: both come,
  where main's front end lost them), `what_a_frames_word_proves` (720p60: a frame begun at a run in a picture keeps no
  header out, and the next frame comes; 540p90 crop: after a frame begun five symbols late the next frame comes) and
  `late_headers_keep_the_frames_place` (two headers seen ten symbols late: the frame after them comes, where it did not;
  then five symbols lost, and the moved frames are followed); the synthetic transmitter sends such runs
  (`hdztx::Options::header_kind`). Each rule taken out fails a test, the late header's limits their static_assert.
  `hdz_replay --frames` over #88's review's 42 cases in three builds (g++ with and without fast-math, clang) and 17
  under qemu for arm64, main against this: the same in each but rec-134831 as recorded (a part frame more, 266 -> 262
  dropped); rec-134613's frames the same, 395 -> 394 dropped. Cost: nothing per carrier. On arm64 (the NDK's clang, -O3
  -ffast-math) every loop of `equalize_symbol`, `equalize_in`, `take_cells` and `frame_symbol` keeps its length;
  `frame_symbol` is main's 445 instructions, `start_frame` 250 -> 282, and `own_span` 17 more when a header shows.
  `hdz_replay --bench`, least of 8 by turns against main on five recordings: the equalize stage 0.0 to +0.6 % with g++
  and -1.5 to 0.0 % with clang, where stages whose code is the same moved by up to 2.6 %: scatter. No setting. Not on a
  phone. Measurements and scripts: the PR's (`logs/frame-rhythm` of its worktree) and its review's (`logs/pr92-review`).
- **Long frames off the cycle** (`start_frame`, `due`, `start_at_header` in `frames.cpp`): a VTX makes some frames a symbol
  longer to keep its camera's time, about one in `Mode::long_every`. A user's 960x720p60 stuttered every few seconds
  (1.2.2, a Pixel 8, the log of 2026-12-23): 52.3 frames a second over 215 s, 13 % missing, 40 of the 1654 counted as
  dropped; 720p60 and 540p90 were whole. The mode table had one long frame in 12 for it, and one in 7.8 gives the log's
  frames a second (fitted to it: there is no recording of the mode). With more long frames than the table has, a frame
  begun on schedule was a symbol early and had the next begun early too; two early, no header was a frame's own any
  more, and after `FLY_MAX` frames they were passed over as late ones: ten frames in a row that never began. The table
  has 8 now, the nearest. That alone is not enough: any mode loses frames so when its camera is slow enough against its
  VTX. So:
  - A header told by its sync ("The symbols without cells", above) begins a frame, whatever the frames before say. (Of
    20 800 syncs on 17 recordings, as recorded and with noise to 8 dB, none was seen to be wrong.) "The frames' place
    after a break", above, holds since only for headers told by how their symbols lie: the first of a lock, and those of
    a VTX that sends other symbols.
  - A frame begins on schedule only once its picture does with no header seen: a header can come a symbol late.
  - A header a symbol after a frame is due is that frame's, which starts where it is due; the second in a row says that
    the schedule is early, and its frame starts at the header. Begun a symbol early a frame loses nothing; begun a symbol
    late it can lose its picture's first symbol. (Real VTXs send a header late now and then, 427 symbols after the one
    before and then 425 in 720p60. In the recordings every picture after such a header begins at the mode's `picture_from`
    or later, counted from it, so none was static with the frame moved: that is the synthetic transmitter's alone.)
  - A gap the cycle does not have no longer makes the frames' place in it unknown, which cost a frame whose header was
    lost for up to a cycle: a long gap begins the cycle anew, and a long frame that did not come when due still is.
  - A header off the rhythm, told by how its symbols lie, is kept in mind over frames begun on schedule, so that the
    second one puts a schedule right that a fade left late.
  Measured, main -> this. The synthetic transmitter with long frames of its own (`Options::long_frame`; it took them from
  the decoder's table, so no test could show this), 28 dB, 8 s, frames given: 960x720p60, one in 7.8, 428 -> 478 of 481
  (49 to 60 a second -> 59 to 61), at 13 dB 257 -> 478; 540p90 crop, one in 10, 625 -> 717 of 721. The six modes with
  long frames off the table, at random or each followed by a short one, or a tenth of the headers late, clean and with a
  fifth of the headers wiped, lost banks, noise and fades, 480 runs: 99 079 -> 120 282 of 124 368 frames in their place;
  15 runs are behind, by 5 frames at most, 12 of them 540p90 or 540p90 crop with late headers (two in a row now and
  then). The recordings: a fifth of their headers wiped, singly or four in a row, 6564 -> 6657 frames in their place in
  68 runs, none behind; as recorded, with noise to 8 dB and with banks lost the same cells in all 264 runs, and in 72 with
  the known symbols ignored. Still behind: 1080p30 from a VTX that sends other symbols (none is known) with a short frame
  after some long ones, in noise, fades or with banks lost, 3685 -> 3630 of 4768. And a header lost right after a long
  frame that did not come can turn its frame to static in 960x720p60: up to 3 of 479, one long in 8.7 and a fifth of the
  headers wiped, where main had none but gave some 95 frames fewer. Not on a phone, nor on a real
  960x720p60 signal. `kp_hdz_tests` `more_long_frames_in_...`, `lost_headers_off_the_table`,
  `the_schedule_late_after_a_fade`, `a_header_a_symbol_late_in_...`, `late_headers_keep_the_frames_place`.
- **Lost banks** (`HdzWatch::fill_lost`, `FrontEnd::push_lost`; from apoorv1in/fpvDROID): a bank the stream lost (the
  radio's bank numbers step over it: a full USB queue, the chip's own skips) took its 205 us of samples with it, and the
  front end moved its window and gave up the frame under way: one frame a lost bank. The radio now counts the banks
  missing before each one (`BankOrder`, which also tells the analog watch, a scan step's capture and the stream test
  that a bank does not follow on), and the watch stands placeholders of a bank's length in for each of up to 16
  (`hdz::placeholders`: faint noise, since samples that were zeros have read as a header; `hdz::kLostMost`), told to the
  front end as such. Every symbol after them comes when due, the lost symbols' cells are taken where they belong, all
  doubted (the Hide keeps the picture before in their blocks), and their kind is not judged (noise teaches the
  header's and the picture's rules nothing). Nor is the cyclic prefix asked about them (`FrontEnd::prefix_move` leaves
  their symbols out): placeholders are faint, so they take down the samples' power, which the prefix's sum is held
  against, and the few samples of the signal beside them pass for a prefix wherever they fall. Two or three banks lost
  in a row are long enough for the pilots to ask (8 symbols without coherence): through the app's watch with 23 loss
  runs a second, 13 of 24 such asks found a prefix, at up to 500 samples from the window's place, and the window was
  moved off symbols that had not moved (rec-213551: 97 of 107 pictures, 106 with the placeholders left out of the
  sums). `KP_HDZ_FILL=0` leaves lost banks out as before (`HdzWatch::Setup::fill_lost`). The debug recording writes each
  bank's number (`PREFIX.seq`, named in its `.json`), so that a recording shows where banks went missing, and
  `hdz_replay --seq` stands placeholders in for them as the watch does (a synthetic recording with 101 of its 4882 banks
  cut out: 7 of 59 frames without it, 56 with); `--lose N` does the same for N runs of banks a second, lost at random.
- **Banks with holes** (`wsdr::BankMeta::holes`, `StreamCfg::keep_short`; after apoorv1in/fpvDROID's wifi-sdr patch,
  `patches/README.md`): a bank that lost one or two of its four data packets on the way, or had them cut short (the
  same to it), used to be dropped whole. The onboard program now numbers its packets, and the stream hands such a
  bank on with zeros where they are missing and `holes` saying which quarters (`RxStatus::holed` and the status's
  `holed` count them). `BankHoles` (`native/dsp/bank_holes.h`) is where the quarters lie, 2044 samples each from
  16 + 2044 k, for the radio, the tools and the tests: a bank's runs of samples that came and holes, in turn. What
  each side makes of the holes:
  - The HDZero watch takes the bank run by run (`HdzWatch::bank`): what came goes on to the front end as a bank
    does, and a hole is lost samples like any others, placeholders told as such (`stand_in`, as for a lost bank). So
    the level, Best's selector and the band's probe are never shown placeholders. The front end knows the last
    eight runs of placeholders (`LostRuns`, `dsp/hdz/lost_runs.h`), for the symbol it takes and for the 8 symbols
    the cyclic prefix is asked about alike: two holes of a bank are 1.3 symbols apart, and a bank's last quarter
    and the next one's first 16 samples. Zeros taken for samples, as the fork's app had them, garble
    pictures: through the watch on 3 s of the phone's five recordings with 100 banks a second hit, 1080p30
    (rec-221735) gave 16 garbled of 85 (21 of 81 with noise added to 18 dB), told 0 of 82 (1 of 78), the banks lost
    whole 0 of 79 (2 of 75). Told, the pictures are about as many as with the banks lost whole, or more (+1 to
    +11 at 100 a second, -1 to +6 at 23), garbled ones about as many (`logs/keep-short` of the PR's worktree:
    `holerun.cpp`, `hdz.sh`).
  - The analog watch lays such a bank out whole and puts noise in the holes of each path, as strong as the rest of
    it (`noise_in_holes` in `bank_holes.h`; `Radio::watch_laid_out`), once the debug recording has had the bank as it
    came (the combiner and Blind spot repair learn nothing from them: the antennas' weights were up to a dB worse for
    the next banks), and tells the decoder of the discriminator output the holes reach (`FrontEnd::reached`: the
    history of the halfband, the channel filter, what follows a weak signal's carrier and the discriminator after each,
    94 samples at most at 40 MS/s, into the next block's output where a hole ends the bank; `Demodulated::holes`).
    With its line grid, the decoder runs on over them as
    over banks lost on the way (`FrontEnd::decode`'s stretches, `FrontEnd::lost`), the lines they cut into keeping
    the picture before. While it acquires, it takes the noise as it comes: joined over, as it joins over lost banks
    then, the holes broke up the stretch it reads the line period from, and a weak recording with a bank in 37
    holed acquired a quarter of a second late, 11 frames fewer in 3 s. Zeros there are a carrier standing still, a
    steady level it takes for a field's end (`--hole-zeros`: a strong recording acquired wrong, 24660 rows hit).
    `kp_replay --holes N` on the phone's six recordings, 3 s each, rows hit against the clean run
    (`logs/pr132-review/rv132an3.sh` of the PR's worktree), told / the noise taken for samples / the banks lost
    whole and told: a bank in 200, 6 to 620 / 188 to 976 / 12 to 1028; a bank in 37, 26 to 2408 / 994 to 42790 /
    42 to 43988 (7 frames gone). On the sixth, weak and snowy, told is 1342 and 10000 against 1048 and 2664 lost
    whole, as good to the eye (its frames side by side), every frame there. A bank with holes is left out of the
    gain's and the SNR's readings.
  - A scan or a sweep takes it as lost (its spectrum would read the quiet quarter: `Radio::capture_step`); the
    stream test counts it.
  - The debug recording, of either watch, has the holes as they came, zeros, and does not say where they were:
    `hdz_replay` and `kp_replay` of such a recording take them for samples.
  Off the phone: `kp_sim` with `KP_SIM_HOLES_EVERY=N` (`--record SECONDS PREFIX` for its debug recording),
  `kp_replay --holes N`, with the radio's own noise, the decoder told as the radio tells it (`--joined`: not;
  `--lose-banks N` for the same banks lost whole). Not on a phone:
  how many banks a phone's stream hands on with holes is not known here (the fork's
  author, an S25 Ultra at 40 MS/s, had lost banks fall from ~23 to 5.5 a second with this and a shorter wait before
  the RX DMA pulse, not taken here).
- **The frame's count of symbols without cells** (`SkipCount`, `native/dsp/hdz/skip_count.h`; the rule from
  apoorv1in/fpvDROID): a doubtful symbol (taken though it lies little like a picture symbol, passed over though it lies
  little like one without cells, or lost) judged the wrong way puts every cell after it one symbol off. A mode's
  frames pass over the same few numbers of symbols, so a frame whose count is none of them has a symbol misjudged, and
  before the frame is whole it is put right: a taken one out, or one passed over back (its cells kept aside for that),
  where it also lies like the other kind (a taken one with its points near the axes or louder than its neighbours; one
  passed over quieter and lying more like 16QAM: the header's kind at 540p90's symbol 38, which some frames have and
  others not, had been taken back by its loudness alone, and the frame went a symbol off). Where another symbol was as
  likely the one, the cells from the first of the two to the end of the last are doubted.
  The counts are learned as `PictureStart` learns where pictures begin: from frames that can hardly have it wrong, and
  for as long as the mode stands. A frame teaches its count when none of its symbols may move (a lost one may) and it
  began at its header on the frames' rhythm; a count is the mode's once two such frames had it, and a 32nd of those
  that taught. MEASURED on 3 s of each of the phone's five recordings (both antennas, and one) and the synthetic
  transmitter's six modes (2026-12-17, `classes.sh` and `teach.py` of the review's `logs/pr119-review`): 1080p30 22 in
  every frame; 720p60 3, and 4 in a frame in eight; 540p90 crop 4, and 5 in 4 to 7 % of frames (the synthetic one 3 in
  30 %, 4 in the rest); synthetic 540p90 5 and 6, 540p60 5, 4 and 3, 960x720p60 40. The frames that teach are 72 to
  100 % of the frames as recorded and 56 to 95 % with noise added to 14 dB; 0 to 2.5 % of them have a count that noise
  made, no one such count more than 2.1 % of a run's, where the rarest true one has 3.7 %. (Taught by the frames with
  no doubtful symbol alone, none of which had a wrong count, a signal with a fade in every frame teaches nothing: the
  fast fades below stayed main's.) The fork's rule, a vote on the last 8 frames' counts as they were judged, follows
  the misjudgements once they are the most: on rec-221735 (1080p30) with noise added it had 21 for 13 frames at 18 dB
  and 20 for 26 of 86 at 14 dB, and the repairs aimed there (garbled pictures at 14 dB: 16 on main, 17 with the vote, 1
  with the counts learned).
  A frame with lost symbols, any of which may have been one without cells, is to have the commonest of its mode's
  counts that it can have with some of them taken out. Where it cannot be told which of several lost symbols was the
  one (they differ in cells by their pilot phase), the frame is given up to the first symbol that may move, the Hide
  keeping the picture before below; and until a count is known, a lost symbol ends its frame there. In strips (Vsync
  off) the rows from the first symbol that may move on wait for the frame's end (`SkipCount::firm`).
  Measured on 3 s of five phone recordings through the app's own watch (`lossrun.cpp`, `rv119measure.sh` of the
  review's `logs/pr119-review`; the PR's own are in its `logs/hdz-port`), main against this; pictures counted garbled
  without a reference (16-pixel tiles far rougher than the same tile over the pictures around):

  | recording | as recorded: pictures, garbled | 23 runs of lost banks a second | noise to 18 dB | 14 dB |
  |---|---|---|---|---|
  | rec-134602 540p90 crop | 250, 1 / 249, 0 | 187 / 244 | 247, 2 / 247, 4 | 235, 6 / 235, 6 |
  | rec-134613 540p90 crop | 110, 4 / 109, 2 | 88 / 109 | 104, 4 / 103, 3 | 100, 7 / 99, 5 |
  | rec-134831 540p90 crop | 207, 10 / 206, 7 | 160 / 199 | 200, 9 / 200, 8 | 203, 10 / 203, 7 |
  | rec-213551 720p60 | 107, 0 / 107, 0 | 65 / 106 | 102, 5 / 102, 5 | 82, 10 / 82, 10 |
  | rec-221735 1080p30 | 86, 0 / 86, 0 | 36 / 84 | 85, 17 / 85, 0 | 85, 16 / 85, 1 |

  Over the 25 runs (those conditions and 5 loss runs a second): 3440 pictures and 122 garbled on main, 3691 and 72
  with this (with the fork's vote and the prefix asked of placeholders: 3654 and 100). The watch gives a few pictures
  more or fewer from run to run on the recordings made in flight (its threads' timing at the recordings' own gaps), and
  its garbled count moves by two or three.
  In strips, lines come later than main's in 0 to 6 % of frames (0.12 ms or less on average), but with noise added:
  720p60 in 3 % of frames at 18 dB and 5 % at 14 dB (0.2 and 0.3 ms on average), 1080p30 in 7 % at 18 dB (1.0 ms on
  average) and 20 % at 14 dB (2.0 ms).
  On the synthetic transmitter with kp_hdz_tests' fast fades (a 10 dB dip of 2 ms every 11 ms; `slipprobe.cpp` of the
  PR's `logs/hdz-port`), the frames that slip at 16, 13, 11, 10 and 9 dB, main against this: 720p60 9, 4, 3, 3, 0 /
  4, 1, 1, 0, 0; 1080p30 23, 24, 20, 13, 2 / 23, 24, 15, 2, 0; 540p60 32, 30, 26, 18, 4 / 32, 30, 25, 13, 4; 540p90
  crop 34, 29, 20, 13, 0 either way; none without fades either way.
  Cost (`hdz_replay --bench`, least of five rounds by turns against main, four recordings as recorded and two with
  noise added to 14 dB): the equalize stage -0.9 to +1.7 % with clang and -1.3 to +2.0 % with g++, where the sync
  stage, whose loops are the same, moved by -1.4 to +3.2 %: scatter. (Worked out anew at every symbol, over every
  doubtful symbol and with strips off as well, the strips' hold alone had cost the equalize stage 4 to 7 % on the
  recordings made in flight and 18 % on 720p60 at 14 dB, clang.) For arm64 as the app is built (`arm.sh` there),
  `FrontEnd`'s members are where main has them, the count's state one member at its end, and `equalize_symbol`,
  `own_share`, `fft_symbol` and `acquire` are main's to the instruction.
  Tests: `kp_hdz_rules_tests` (the count's rule on numbers), `kp_hdz_tests a_lost_bank_costs_no_frame` (single banks
  and three in a row), `kp_hdz_watch_tests` (lost banks through the watch), `kp_radio_tests` (the banks' order, the
  recording's bank numbers). Not on a phone.
- **No signal** (`FrontEnd::acq_prefix` in `native/dsp/hdz/prefix.cpp`): with no HDZero signal on the channel (the VTX
  off or out of range, an analog VTX on it, an HDZero one under the noise) the front end tries for a lock every 100
  symbols, each try the cyclic prefix's sums over the last 200 (`cp_start`), so every sample was summed twice, and that
  was nearly all its thread did. A try after one whose sums found no prefix now sums only its second 100 symbols, adds
  the sums of the first 100 that the try before kept, and asks `cp_start` only where those come within a fiftieth of its
  line (`LOOK_LINE`). The two differ by rounding alone (each place's sum is of up to 400 float products: 0.65 % of the
  line at the very most, 0.02 % with the power spread over the period as noise's and a signal's is), so where `cp_start`
  finds a prefix the look does too, and every lock is the one it was: the same try, the same carrier and window.
  MEASURED against main (`fe_idle`: the front-end thread bank by bank as the app splits it, the least of several decodes
  a bank, the two by turns, pinned; synthetic noise, the phone's recordings of an analog VTX on its channel and of its
  empty channel, kp_gen's NTSC and PAL, the synthetic 720p60 and a real one under 0 dB): on an LG G7's big core (main
  29a84cd, 0.6 s of each) 12.5 to 12.6 % -> 7.9 to 8.0 % with one antenna and 28.5 to 28.8 % -> 16.4 to 16.7 % with
  Combine, and on 18262ec the same shares less (0.59 to 0.64 of main's, the phone warm); on a PC under other work
  (18262ec) 2.0 to 3.0 % -> 1.4 to 2.3 % and 4.2 to 7.7 % -> 2.9 to 6.4 % (a bit over a quarter less; half of what is
  left is the samples' copy into the ring). Where a prefix is found and the band's mask has no empty centre (an HDZero
  signal 0 to 4.8 dB over the noise: 64 FFTs a try, about 5 % of the PC's core with one antenna and 10 % with Combine)
  the next try asks `cp_start` straight away, as before, and costs what it did. The look against `cp_start` on every try
  it made (20 496: the phone's recordings and the synthetic ones, with noise added to the line and past it): 3.3e-7 of
  the line apart at the most, and no try passed over where `cp_start` found a prefix. Byte for byte, 80 cases (every
  mode's synthetic VTX switched on after a second of its noise, the phone's recordings after a second of the phone's
  empty channel, as recorded, under noise and losing a bank every 50 ms, one antenna and Combine): the strips through
  the app's two threads with the status after every bank, and `hdz_replay --frames`, the same in four builds (g++,
  clang, g++ without fast-math, and the NDK's arm64 under qemu in 28 of them, shorter). The simpler road, no look and a
  try that finds no prefix moving the next a whole window on (each sample summed once too), is not main's: in 8 of the
  80 cases (on 29a84cd) it locks again at other tries after a loss. `kp_hdz_tests` `a_vtx_switched_on`: a VTX switched
  on after its noise is locked at the try a fresh front end locks at, in both bands, at two switch-on times a try apart
  (a front end that skipped a window or more would lock a try late). A scan's try (30 ms of a channel) makes 6 tries:
  the first asks `cp_start` and sums the next half, the other five look. No setting for it. Not run in the app on a
  phone (the G7's figures are the front end alone). Scripts: `logs/fe-idle` of the PR's worktree and its review's
  `logs/pr90-review`.
- **Strips** (kepyur's 02fcec9, with Vsync off: `HdzWatch::Settings::strips`, `FrontEnd::set_strips`): a frame goes to
  the screen in strips of 10 picture rows (80 lines; 9 a 720p60 frame, 7 a 540p90 crop one, 14 a 1080p30 one) as the
  equalizer completes them, instead of whole once its last symbol is in. The decode thread decodes a strip's rows from
  their own cells and draws the OSD into its lines only; a strip that finds the one before it still queued for a decoder
  that is behind joins it, so the decode queue holds at most 4 frames either way. A frame started on schedule (its
  header not seen) comes whole, one given up after some of its strips leaves those on the screen, and, with hiding
  off, a strip whose symbols are mostly noise alone is passed over (the picture before stays in its rows). kepyur
  measured the readout on a phone with front-buffer drawing at 20.5 ms whole, 10.0 in strips.
  With hiding on, the strips give the whole-frame watch's pictures, picture for picture. Before, they did not wherever
  the signal faded: a strip passed over as noise, a frame given up after some of its strips (whose blocks the Hide's
  memory then had, where a whole-frame watch never saw them), and cells `SkipCount::settle` doubted at the frame's end
  after their strips were out (the hold went back to an earlier symbol that lay like the one that may move) each made
  one picture differ, and the Hide's memory carried it on into the pictures after. Now no strip is passed over (the
  Hide keeps the picture before in the blocks of noise, as in a frame given whole), `HideState` takes back what the
  strips of a picture that never finished left in its memory, and `settle` doubts nothing before the hold, which never
  goes back. Measured with the two front ends side by side on the same samples (`cmp.cpp` of the PR's
  `logs/strips-hide`), pictures that differ in 8 s, main against this: rec-134602 192 of 549 / 0 (with noise to 16 and
  13 dB 199 of 510 and 246 of 490 / 0; losing a bank in 40, 122 of 492 / 0), rec-134613 74 of 159 / 0, rec-134831 127
  of 238 / 0, rec-221735 (1080p30) 4 of 235 / 0 (at 14 dB 60 of 234 / 0). Whole frames change in 0 to 11 pictures of
  those runs (the cells `settle` no longer doubts), their flashes (8 × 8 blocks that jump by 48 levels for one picture)
  within 0.003 points of main's; in strips the flashes are now the whole frames', 0.850 → 0.859 % on rec-134602,
  2.18 → 1.96 % on rec-134613, 1.20 → 1.15 % on rec-134831. Cost: the copy the take-back needs, 22 to 31 us a picture in
  540p90 crop and 115 in 1080p30 on the PC (2 to 3 % of the decode thread, in strips with hiding on), and the strips that
  were passed over are decoded, as whole frames always have them. Test: `kp_hdz_hide_tests
  strips_give_the_whole_frames_pictures`, two front ends on the same samples through fades at 14 dB, and with every
  40th bank lost as well (on main 17 of 20 and 8 of 26 pictures of 720p60 differed, 18 of 35 and 14 of 30 of 540p90
  crop). The decoder's test, not a watch's: through fades a threaded watch (`HdzWatch`) does not give the same
  pictures twice, strips or not. The equalizer's word to the front end that it cannot read the symbols lands at a
  symbol that depends on the threads' timing (two whole-frame watches under the address sanitizer gave 9 of 41
  pictures apart).
- **Hiding blocks received badly** (Hide bad blocks in Picture's HDZero section, on by default: `HdzWatch::Settings::hide`,
  `FrontEnd::set_doubt`, `doubt.h`, `blocks.h` `Hide`, `block_repair.h`). The picture has no error correction and every
  8 × 8 block is coded alone, so a wrong bit spoils one block for one frame: it breaks off from the blocks around it, and
  flashes. Nothing in the stream says which bit was wrong; the front end knows which were unsure, and the picture around
  the block knows what fits. So:
  - *Doubts.* The front end flags each of a cell's four stream bits in its byte's spare half when its log-likelihood ratio
    is under 6 (from the point's distance to the decision line and the symbol's own noise, times how much worse the cell's
    carrier runs than its symbols: a running mean over every ninth picture symbol, counted from 1.5 times). Such a bit is
    wrong once in seven to ten. Most of a strong signal's wrong blocks are on the two to four carriers at the adapter's
    own centre, where the symbol's noise alone says that all is well.
  - *Does it fit?* A doubted block's steps to its neighbours (all four, as received) are held against what is usual there
    (4 levels, and the neighbour's own step from its edge to the next pixel in). Where they are about twice that or less
    it stays as it came. On a strong signal 0.2 % of the blocks get past that gate, in a still scene at 12 dB 8 %, in a
    flight 13 to 24 %.
  - *What else could it be?* The block is parsed once more, with what each doubted bit would do to it. It is drawn with the
    one turned that would do most, and as it was last shown (`Hide` keeps each block's cells as shown), and what joins up
    best wins, each against a handicap: a turned bit's is fixed, the block before's falls with the damage expected of the
    doubted bits. A block is kept for at most `kHideFrames` (4) frames in a row.
  - *Garbage.* A block with every bit in doubt (lost samples, cells past the end of a stream cut short, 540p60's last units,
    which the VTX sends in every third frame only), and in a row with over 80 % of its blocks doubted and not fitting each
    one that does not, is the block before whatever it looks like: its neighbours are garbage too and tell nothing. That
    also bounds the cost.
  - *Rows.* A row's blocks go by the rows above and below them, ten rows together (`kHideRows`, a strip): so a strip needs
    nothing of the next one and adds no delay, two threads can take ten rows each, and strips and whole frames give the
    same pictures. (What the missing neighbours at a strip's edges cost is under 0.05 dB.)

  MEASURED (2026-12-23) against the rule before it, which kept a block whenever its expected damage was over a limit (PRs
  71 and 83). On strong signals as recorded, against each pixel's median over a still scene (both antennas; a stray: an
  8 × 8 block over 20 levels off all its neighbours, which the rule before left as they were):

  | | strays a frame | brightness against the median |
  |---|---|---|
  | rec-222732, rec-230928, rec-222057 (720p60) | 24.0, 20.9, 20.7 → 1.3, 2.8, 0.8 | 33.6, 35.3, 34.6 → 35.8, 38.5, 40.4 dB |
  | rec-221735 (1080p30) | 49.6 → 4.4 | 34.1 → 38.4 dB |
  | 540p90, 540p60 (Nano 90) | 19.8, 20.0 → 1.0, 0.9 | |

  With noise added, against the clean decode (one antenna; flashes: blocks that jump by more than 48 levels from both
  neighbouring frames while those agree):

  | | brightness: as received, before, now | blocks > 20 levels off | flashes |
  |---|---|---|---|
  | rec-222057, 12 dB | 22.5, 23.1, 32.6 dB | 4.9, 4.3, 0.5 % | 2.1, 1.8, 0.0 % |
  | rec-223025, 12 dB | 23.8, 24.2, 34.1 | 4.0, 3.7, 0.4 | 1.8, 1.6, 0.0 |
  | 540p90 (Nano 90), 14 dB | 22.4, 23.0, 30.5 | 3.8, 3.1, 0.5 | 2.0, 1.7, 0.0 |
  | rec-134602, flight, 16 dB | 24.5, 24.3, 27.3 | 4.8, 5.4, 3.5 | 3.8, 2.8, 2.8 |
  | the same, 13 dB | 21.2, 21.0, 25.0 | 9.7, 11.6, 6.6 | 4.5, 2.5, 2.6 |

  And flights as recorded, one antenna against both combined where those are sure of a block (the garbage of slipped
  streams left out), as received, before and now: 2 to 4 s of rec-134602, rec-134613 and rec-134831, antenna A 27.1,
  25.4 and 25.6 dB with flashes of 2.4, 1.2 and 1.1 %, antenna B 14.8, 14.4 and 17.2 dB with 4.6, 0.7 and 0.8 %. (One of
  the six is worse than with the rule before: rec-134602's A, 26.3 → 25.5 dB.) Colour flashes a little more than before
  (1.4 and 1.5 %; B 0.2 and 0.7 %) and is nearer the truth. On what the rule was not worked out on: other seconds of the
  same flights 0.1 to 3.1 dB better than before, six recordings through `hdz_replay --snr 12` to 16 1.6 to 11 dB.

  What decided it. Trying the three most damaging bits in turn, or two at once, brings 0.1 dB. Two bits of certainty a
  stream bit instead of one bring at most 0.3 dB in flight and nothing in a still scene; one flag a pair of bits, as
  before, costs 0.8 dB there. Judged by its neighbours as they are shown, mended ones first, a whole region went over
  to the picture before once its corner had (rec-134602 from 2 s: 1 dB worse). All four sides are better than the best
  three. What the code itself says of a block (its sizes' statistics) adds next to nothing beside the edges. A right
  block that stands out and has a bit in doubt can be changed for the worse: 0.1 to 0.9 % of the right ones, as with
  the rule before. What none of this sees is a frame whose stream slips: garbage from there on, from cells each
  received cleanly. (Play RX, GPL-2.0, repairs stray squares from the picture before and the pixels around them.)

  The cost (LG G7, one Cortex-A75, ms a frame for block decode and colour): without hiding 3.0 (720p60) and 1.8 (540p90
  crop); with it 3.4 on a strong 720p60 signal, 5.1 at 12 dB, 3.4 on a 540p90 crop flight at 16 dB, 5.8 in its deepest
  fades, 3.8 where all is garbage. (The rule before: 3.4, 4.2, 2.6 and 3.9; before the 16-bit rows as well: 4.5, 5.2, 3.1
  and 4.4.) The doubts cost the equalizer a fifth more, as before. All told hiding is a tenth of the decoder's work on
  that flight and 4 % on the strong signal. `hdz_replay --no-hide` shows every block as it came.
- **Threads.** The DSP thread unpacks each bank and resamples it; the front end (pinned to the fastest core where one
  core is faster than all the others, for as long as that core may run at 95 % of its top clock or more: once the
  phone holds it back for heat the thread is let off it, and put back when the clock has been whole for 5 s (the log
  says `let off cpu8` and `back on cpu8` on a Pixel 8 Pro); a phone that caps that core all the time, as a battery
  saver does, never has it pinned; `KP_HDZ_PIN=1|0` to force it), the equalizer and the block decoder (with a helper:
  each takes the next ten picture rows) each have a thread; with Combine, antenna B's resampler has one too. Each
  queue drops its oldest entry when it is full. The threads start with an HDZero watch and end with it (an analog
  watch has none of them). The status's `decode_load` is the busiest of them, and the app's "can't keep up" advice
  follows it.
- **Gain** (Auto): HDZero's OFDM must not overload the receiver, nor sit under the ADC's noise, so the gain follows
  the samples' level, 85–260 rms aiming at 150, from 12 dB at the start of each watch and no higher than 36 dB,
  where the receiver's own noise already limits a weak signal (`native/radio/hdz_gain.h`,
  kepyur's measurements; `gain_control.h` has it as the app's pick for an HDZero watch). It is written to the chip
  while the stream runs, and a stretch is summed of the banks the chip took at the gain in use alone (their
  stamps), as analog's readings are. Manual gain holds.
- **Diversity**: Combine is the decoder's own, carrier by carrier with each antenna's channel
  and noise; Best is one antenna at a time through the one-antenna decoder, leaving the one in use only while it
  reads under 20 dB (`native/dsp/hdz/select.h`). A change makes a new decoder (it locks in a frame or two); the
  gain stays where it was. An adapter with one path is watched on antenna A alone.
- **Tuning**: always 40 MS/s, the hardware centre on the 5 MHz grid point nearest the channel (tuning beside the
  channel would put HDZero's 23 MHz past the stream's flat band), no 20 MS/s fallback. The blocks its stream loses
  while the phone is busy are counted as an analog watch's are (`"late_busy"`), for the "can't keep up" advice.
- **OSD**: the data link (the VTX's status, the flight controller's characters) is decoded by the equalizer
  (`datalink.cpp`), and `native/dsp/hdz/osd_draw.cpp` draws the screen with the goggles' font, which
  the app hands over (`assets/osd/BTFL_000.bmp`, MIT: [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)), as a
  layer that the GPU stretches over the picture ([Android DVR](#android-dvr)): it is wherever the picture is
  (fitted, cropped, goggles, the preview). It stays through a lost lock and a stalled stream (the VTX sends each row
  about once a second). The goggles put the 50 × 18
  grid on a 1280 × 720 screen, wider than a 4:3 picture: here it is squeezed to the picture's width, and stretched
  back with a 16:9 camera's picture (over a 4:3 one its characters stay narrower than on the goggles).
- **Status**: `"kind":"hdzero"`, and the keys every watch has, filled HDZero's way: `"decode_load"`, `"snr_db"`, a
  `"video"` with the analog keys (`"std"`: "HDZero " and the mode; `"rate"`: the mode's frames a second, 59.9991,
  90 or 30.0008, where an analog watch's is its standard's fields a second, 59.94 or 50, and either, to the
  hundredth, is what the app asks the display for without Max screen Hz; `"locked"`: a picture is coming; and HDZero's
  own `"aspect"`, the shape to show it at, under Modes) and
  `"antennas"` (which of the three, the one in use, each one's signal over noise; in Best the idle antenna's is an
  estimate, by how far each is over its own noise floor). Then the detail under `"hdz"` (lock, the mode, carrier, clock,
  EVM, frames, each
  antenna's signal over noise, level, each thread's load and its queue's drops since the decoder was made) and
  `"link"` (packets, the flight controller's name, the OSD's size). What its queues lose is in the top-level
  `"decode_dropped"` too, which counts both systems' losses after the DSP thread since the adapter was opened: the
  Signal tab's "dropped" and the "can't keep up" advice go by it. Pilots have their `"kind"` too.

How it is tested here: kepyur checked its decoder on recordings of a real VTX, which are not public. fpvDROID's
tests use a synthetic HDZero transmitter (`native/tools/hdz_tx.h`), built from what the decoder reads (its carriers,
pilots and frame header, and a test card sent as flat blocks; in each mode): `kp_hdz_tests` (ctest "hdz.*", an
entry a case) checks lock, every cell of every frame as sent, the carrier and clock readings, a weak signal, fast
fades, a channel 3 MHz off, the adapter's DC notch beside a comb carrier, Combine through fades, Best on an antenna
that goes dark, the adapter's own offset (its LO leak) taken out on every use of the antennas, each mode (960x720p60
and 540p90 told by the status packets, 540p60 in the narrow band), the band told before a lock, a VTX that changes
mode, and one
whose status packet names a mode the decoder does not take (no frame given; `kp_hdz_watch_tests` has a watch of it,
and one of a narrow VTX begun in the wide band); `kp_hdz_blocks_tests` (ctest "hdz_blocks") holds the block decoder
against the block format read plainly, bit by bit; `kp_hdz_hide_tests` (ctest "hdz_hide") checks the hiding of blocks
received badly (in each mode a block with one wrong bit read as it was sent wherever it lies, which blocks are kept
and for how long, the cells' doubts against the bits that are wrong, a clean signal's pictures left as they are and a
weak one's put right); `kp_sim` plays `kp_gen --hdz` recordings to the radio (scan,
watch, both antennas; `--hdz-mode 540p90crop`, `1080p30`, `960x720p60`, `540p90` or `540p60`; kp_gen sends the VTX's
status packet). Of the data link the synthetic signal has the status packet alone (no recording of a real
VTX in a mode not decoded is left, now that 1080p30 is decoded); the OSD's drawing is tested with a made-up screen.
What the front end does to the samples, the resampler and the FFT against their definitions, is `kp_hdz_samples_tests`'
(ctest "hdz_samples.*"); its rules by themselves, on numbers and no samples, are `kp_hdz_rules_tests`' (ctest
"hdz_rules"): the kind of a symbol and whether it brings picture cells, the mode the frames say and the vote on it, the
status bytes; and what it reads off a symbol's carriers `kp_hdz_link_tests`' (ctest "hdz_link"): the noise two antennas
share, their weights, the known symbols.
On the phone (2026-12-06) a VTX in 720p60 gave 60 fps, and the app's recordings of one in 540p90 crop and in 1080p30
are what those modes were measured on: `hdz_replay` (kepyur's tool, here with the modes and `--osd-font` to draw the
OSD as the app does) decodes such a recording on a PC.

## Web version

The same receiver in Chrome or Edge on a computer (Windows, macOS, Linux): plug the adapter in, click Connect,
fly with the monitor as the video receiver. It is the app's own decoder compiled to WebAssembly, talking to the
adapter over WebUSB, and it watches at 20 MS/s (what WebUSB can carry). It is not hosted anywhere: build it with
`scripts/build-web.sh` and serve it with `node web/serve.mjs` ([Build](#build)). Firefox and Safari have no WebUSB.

- **Windows:** swap the adapter's driver for WinUSB once with [Zadig](https://zadig.akeo.ie/) (Options → List All
  Devices → the adapter, e.g. "802.11ac NIC" with USB ID 2357 0115 → WinUSB → Replace Driver). The page has the same steps under
  "First time on Windows?". Untested so far: reports welcome (open the page with `?debug` and use Copy report).
- **Linux:** keep `rtw88_8822bu` off the card and give your user access (a udev rule for its USB ID).
- **macOS:** nothing to set up.

On screen: the OSD pill (channel, frequency, SNR, decode → screen latency) can be dragged, ✕ / **O** hides it;
⚙ (top right) has Scan and the channels the last scan found (click one to watch it); full screen bottom right or
**F**.

## Layout

- `native/dsp/` — the decoders, which build by themselves too ([The decoders in another
  project](#the-decoders-in-another-project)). Analog video: a front end of two halves (`front_end.cpp`), from the
  stream to the discriminator's output (`demodulator.cpp`), with a weak signal's carrier followed ahead of the
  discriminator (`carrier_track.cpp`,
  by the lines before: `carrier_lines.cpp`; how strong it is: `carrier_strength.cpp`), and from there to pictures
  (`video.cpp`: sync, fields; acquisition, the sync levels (`sync_levels.cpp`: how far apart they are is learnt, so that
  a fade's noise does not take them off the signal), when each line begins (`line_clock.cpp`: its
  hsync's own edge, and how far the grid of lines goes to it, less the fewer lines find theirs), a weak signal's
  vertical sync by what its half lines are, its own or a field's folded over the fields before (`vert_sync.cpp`), the
  hold for a weak signal (`line_hold.cpp`: its lines carried by a fold of them, at their own steady period,
  `held_clock.h`) and its
  channel filter (and the colour evened out behind that filter), the levels a noisy
  signal's lines are drawn against (`drawn_levels.cpp`: the sync depth a clean signal has shown and the black of the
  lines' own back porches, since the levels sync is found with go wrong in a fade before the picture does, and drew it
  in bands of wrong brightness), what the bursts say of a line's colour (`burst_lock.cpp`: how noisy it is; and the
  subcarrier it is drawn against, by a reference that takes each burst for what its noise leaves it worth,
  `colour_reference.cpp`, NTSC's or PAL's; which of PAL's lines have their V switched, `v_switch.h`), the luma and
  colour filters, line drawing, the whole-line comb (`line_separator.cpp`) with the comb over frames
  (`frame_comb.cpp`), the noise filter (`noise_filter.cpp`) and a noisy signal's colour in cells followed from row to
  row and from field to field (`colour_cells.cpp`), and
  deinterlacing in files of their own), the adapter's DC filter undone ahead of it (`dc_restore.cpp`), the lines the
  adapter puts in the stream itself taken off (`adapter_lines.h`: its DC, and its 40 MHz clock's, at 5920 MHz 3 MHz over
  R8), two antennas made one stream (`combine.cpp`, in 16-bit floats `combine_half.h`, on a bank's words as
  `bank_paths.h` reads them; its weights, where part of the two antennas' noise is shared, `antenna_weights.cpp`, by the
  spectra `antenna_look.cpp` takes of both), spectrum + pilot finding,
  the band picture the Spectrum tab draws (`BandMap`), a sweep step's 12 ms cut into time and frequency
  once for every measure that reads it (`step_grid.cpp`),
  DJI, HDZero and other digital signals told apart (`digital.cpp`), the Wi-Fi networks it marks (`wifi.cpp`). No
  hardware. `native/dsp/hdz/`: kepyur's HDZero decoder ([HDZero](#hdzero)), and its OSD, a layer over the picture
  (`osd_draw.cpp`, `picture_layer.h`).
- `native/radio/` — the adapter (wifi-sdr `Receiver`) + a DSP thread: scan, watch, sweep, stream test (what it counts:
  `stream_test.cpp`); when a bank was sampled (`bank_clock.h`); where the threads run (`thread_placement.cpp`), and the
  core that serves the USB's interrupts (`usb_core.cpp`); an analog
  watch's banks, both antennas made one stream (`radio_watch.cpp`), and that through the demod thread and the decode
  thread to pictures (`analog_watch.cpp`, its queues `analog_queue.h`; how much waits in them, and for the DSP thread,
  when a thread falls behind: `Backlog`, `thread_queue.h`), and its live SNR, whose FFTs are spread over the banks so that
  none is late for them (`live_snr.cpp`); the gain, whose it is and how a change
  reaches the chip (`gain_control.cpp`), and an analog watch's Auto rule (`analog_gain.cpp`);
  when 40 MS/s gives way to 20 (`fallback_policy.cpp`); torn frames kept off
  the screen (`frame_gate.cpp`); a watch's samples saved for `kp_replay` (`recording.cpp`, the debug recording);
  Blind spot repair: where and when the adapter's DC filter is undone on a watch, on two combined antennas' sum or
  each one's samples, and what the log says of it (`blind_spot_repair.cpp`);
  the retunes of a scan or sweep and each one's capture (`steps.cpp`); the scan's
  plan and the retunes it adds for a transmitter none of them sees whole (`scan.cpp`); what a scan found,
  less a strong transmitter's copy, and what it watches after (`pilots.cpp`); the sweep's passes, what each step's
  capture is measured for, and the band picture that goes into, as the app reads it, with the signals the sweep
  has recognised in it (`sweep.cpp`). HDZero's watch (`hdz_watch.cpp`) and its gain (`hdz_gain.h`); the scan's
  HDZero channels and its try of each (`hdz_scan.cpp`); how the radio
  drives them (`radio_hdz.cpp`). The queues between the radio's threads are `thread_queue.h`; what the radio says of
  itself is `radio_status.cpp`.
- `native/tests/` — unit tests of the radio's and the scan's rules, the decoder's sync, the adapter's DC filter
  undone (on a carrier put through a model of the chip), the Spectrum tab's band
  picture (and the FFT under it), its telling digital signals apart and its Wi-Fi networks, HDZero's decoder on a
  synthetic VTX, no hardware (`ctest -j`, see Build; `scripts/build-desktop.sh` runs them).
- `native/render/` — the picture on screen (OpenGL ES 3): layout, side-by-side view, the menu's preview,
  the NO SIGNAL card; the screen's thread (`screen.h`) and what it takes from the decoder at each look
  (`handover.h`: only the rows that came, the end of one picture and the start of the next apart); the DVR's queue of
  pictures (`dvr_queue.h`) and the resize of its pictures to square pixels (`dvr_resample.h`).
- `native/jni/` — the app's native side; a render thread draws each frame on the video Surface as it is decoded.
  The DVR's input to its encoder is `dvr.cpp` ([Android DVR](#android-dvr)).
- `native/tools/` — desktop: `kp_replay` (recordings), `kp_live` (adapter on this PC), `kp_sim` (kp_live
  against a recording played back as a tunable adapter), `kp_gen` (a synthetic transmitter, analog or digital, and
  Wi-Fi beside a VTX, or an HDZero VTX the decoder takes: recordings to test with; its OFDM, `digital_tx.h`, and its
  HDZero, `hdz_tx.h`, are the tests' too), `kp_render` (the app's
  renderer off screen, to a picture file).
- `android/` — the app (Kotlin, plain Views): `MainActivity` (the screen), `MenuView` + `Widgets` (the menu; `SpectrumPage`,
  `PicturePage`, `DvrPage` and `DevOptions` are its parts with a file of their own), `UsbCheck` (the USB
  check; how each rate did: `RateCheck`, that in words: `UsbVerdict`, its file: `UsbReport`),
  `res/values/strings.xml` (its text: how to write there and how to translate it is at its top), `StatusWords` (the
  status and the Signal tab's figures in that text),
  `UsbLink` (the adapter's life: permission, USB 3 switch, open, watch over, reopen), `Settings`; the DVR:
  `DvrControl` (when it records), `Recorder` + `DvrClip` + `DvrFormat` + `DvrSound` (the encoders and the MP4), `DvrPage`
  (its tab), `MicSwitch` (the microphone's permission), `DvrFolder` (the clips' folder: counted, opened); `UpdatePopup`
  (a newer release told of at the start).
- `patches/` — Play RX's changes to wifi-sdr and devourer, applied to the submodules by the build
  (`native/cmake/patches.cmake`; by hand: `scripts/apply-patches.sh`).
- `desktop/` — the app for Windows, Linux and macOS, in C++: [desktop.md](desktop.md) has how to build it and what its
  folders are.
- `web/` — the web version (`fpvdroid_web.cpp` + `site/`). `scripts/` — build and phone helpers.

## Build

Everything comes from `shell.nix`:

```sh
git clone https://github.com/Auburn/fpvDROID && cd fpvDROID
git submodule update --init third_party/libusb third_party/wifi-sdr
git -C third_party/wifi-sdr submodule update --init external/devourer
nix-shell
scripts/build-desktop.sh      # build/desktop/kp_replay, kp_live, kp_sim, kp_gen (+ kp_render with EGL / GLES 3)
scripts/build-android.sh      # android/app/build/outputs/apk/debug/app-debug.apk (release: see Releases)
scripts/build-web.sh          # build/web/site; serve it with: node web/serve.mjs (http://localhost:8080)
```

`scripts/build-desktop.sh` builds the native unit tests too (`native/tests/`) and runs them. By themselves:

```sh
ctest --test-dir build/desktop -j "$(nproc)" --output-on-failure   # all of them, as many at once as the PC has cores
ctest --test-dir build/desktop -j 12 -R '^hdz\.'                    # the HDZero decoder's cases alone
build/desktop/kp_hdz_tests -v a_weak_signal                         # one case by itself, with its numbers (--list: the names)
```

Give ctest its `-j`: one after another the tests take about four minutes (most of it the synthetic HDZero
transmitter making its signal), twelve at once half a minute. The two long programs, `kp_hdz_tests` and
`kp_weak_signal_tests`, are a ctest entry a case for that (`hdz.a_weak_signal`, ...), each the program run with that
case alone (`native/tests/cases.h`). A new case there is its function and a `KP_CASE` line in the program's table;
ctest asks the program for its cases (`--list`) each time it runs. `kp_hdz_watch_tests` stays one entry: its watches
run the radio's threads at the adapter's pace, one after another, and its 30 s are that half minute (ctest begins
with it).

On Windows the decoders, the radio, the tools and the tests build with clang++, Visual Studio's (in its installer: "C++
Clang tools for Windows"), and need CMake and Ninja beside it, no Nix. `cl` and `clang-cl` are turned away: the first
cannot compile the decoders' vector code, the second leaves out `-O3` and `-ffast-math`.

```sh
cmake -S native -B build/desktop -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build/desktop && ctest --test-dir build/desktop -j 12 --output-on-failure
```

libusb is built from the submodule there, and the programs for the adapter's own processor are taken from
`patches/firmware/`, already assembled ([patches/README.md](../patches/README.md)). `.github/workflows/desktop.yml` builds
and tests it so on every pull request. `kp_live` has not been tried with an adapter there. No vector (`v4f` and the like)
goes into a `std::array`, `std::pair` or `std::optional`: Microsoft's library puts it where it may not lie, and the
program ends at the first use through a pointer (`Vectors`, `native/dsp/vec.h`).

The app's own code runs without a phone, in JVM tests (Robolectric) against a stand-in for the native side:
the activity and the adapter's state machine through a failed start, a radio that dies or stalls, the USB 3
switch, unplugging, the background; every menu control down to the call it makes; and the menu itself drawn
to PNG files, with a transparent background where the picture shows through.

```sh
cd android && gradle testDebugUnitTest                                                               # everything
cd android && gradle testDebugUnitTest --tests com.fpvdroid.app.MenuScreenshotTest -Pshots=/tmp/menu   # /tmp/menu/*.png
```

## The decoders in another project

`native/dsp/` is a CMake project of its own, which wants a C++20 compiler (GCC 13 or later, or clang; on Windows clang++
or MinGW's GCC) and nothing else: no submodule, no adapter. `.github/workflows/decoders.yml` builds and tests it on every
pull request, on x86-64 and on arm64, and `desktop.yml` on Windows.

```sh
cmake -S native/dsp -B build && cmake --build build -j "$(nproc)" && ctest --test-dir build -j "$(nproc)"
```

Another project adds that folder or fetches it (`native/dsp/CMakeLists.txt` says how) and links `fpvdroid::dsp`, the
analog decoder, or `fpvdroid::hdz`, HDZero's, which needs nothing of the other. It includes `<fpvdroid/analog.h>` or
`<fpvdroid/hdzero.h>`, which say what the samples have to be: their rate, and how large they are.
`native/dsp/examples/` has a program for each. The decoders' other headers are not on its include path. All of it
changes from one release to the next, so pin a release's tag. It is GPL-2.0, as the rest of this repository
([LICENSE](../LICENSE)), and so is what links it.

## Releases

The version is `versionName` in `android/app/build.gradle.kts` (`versionCode` follows from it: 1.2.3 is 10203).
To release, raise it, say from 0.1.0 to 0.2.0, and merge that into `main`. CI then opens a draft release, `v0.2.0` at
that commit, with `fpvdroid.apk` and the commits since the last version tag as its notes. Edit the notes and
publish it: GitHub makes the tag then, and the readme's download link (`releases/latest/download/fpvdroid.apk`)
gives the new APK. The desktop app's packages come into the draft some minutes after the APK
([desktop.md](desktop.md#packages-and-releases)): publish it once they are there. Installed apps with a lower version
tell of it at their next start (`UpdatePopup`), once it is published as the latest release. Only builds signed with the
release key ask: it could not install over any other.

Every APK CI publishes, the releases and the main pre-release, is signed with the one release key, so each
installs over the one before and the app keeps its settings. The key lives in two repository secrets,
`FPVDROID_KEYSTORE` (the PKCS12 keystore in base64) and `FPVDROID_KEYSTORE_PASSWORD`; the build fails without
them. Keep a copy of the keystore and its password somewhere safe (a password manager): with a new key, every
phone has to uninstall the app, and lose its settings, before the next APK installs. Its certificate (`CN=fpvDROID`)
has the SHA-256 `0a10cad4783778bbb6e56f4b90f468e5b5185e8032d6a8f11251208969146827`, and CI publishes no APK
signed with any other (`RELEASE_CERT_SHA256` in the workflow). The key was made once, outside the checkout:

```sh
keytool -genkeypair -keystore fpvdroid-release.p12 -storetype PKCS12 -alias fpvdroid \
  -keyalg RSA -keysize 4096 -validity 10000 -dname "CN=fpvDROID"     # asks for the password
base64 -w0 fpvdroid-release.p12 | gh secret set FPVDROID_KEYSTORE -R Auburn/fpvDROID
gh secret set FPVDROID_KEYSTORE_PASSWORD -R Auburn/fpvDROID          # asks for it
```

A release build signed with it on your own machine:

```sh
FPVDROID_KEYSTORE=/path/to/fpvdroid-release.p12 FPVDROID_KEYSTORE_PASSWORD=... scripts/build-android.sh release
```

Without `FPVDROID_KEYSTORE`, `scripts/build-android.sh release` signs with the local debug key.
`$ANDROID_HOME/build-tools/35.0.1/apksigner verify --print-certs APK` shows which key signed an APK.

## On the phone

The adapter takes the USB-C port, so adb runs over Wi-Fi (Developer options → Wireless debugging):

```sh
scripts/phone.sh pair 192.168.1.23:37000 123456   # once ("Pair device with pairing code")
scripts/phone.sh connect 192.168.1.23:41000       # the port on the Wireless debugging screen
scripts/phone.sh install
scripts/phone.sh usbtest    # the USB check (60 s at 40 MS/s + 60 s at 20 MS/s), then scan/watch; logs -> logs/
scripts/phone.sh run        # normal start
scripts/phone.sh logs NAME  # pull fpvdroid.log + logcat
```

Without an adapter, `adb shell am start -n com.fpvdroid.app/.MainActivity --ez testcard true` puts a moving test
picture where the video would be (`false` takes it away): enough to try the view settings, or to line up
goggles before there is anything to watch.

While a channel is watched `fpvdroid.log` has the radio's status every five seconds (`status: watch ...`, or
`status: HDZero ...`), and beside it the phone's own state. That line is also written once when the app starts, and
every five seconds through a USB stream test (the USB check, or the soak below; beside it `status: stream test ...`), in
each case while the app is in front:

```
app: phone: battery 34.3 C, thermal status 0, headroom 0.71, battery saver off, clocks allowed cpu0-3 1548 of 1704 MHz, cpu4-7 2245 of 2367 MHz, cpu8 2687 of 2914 MHz
```

The battery's temperature; Android's thermal status (0 none, 1 light, 2 moderate, 3 severe) and, from Android 11,
its forecast of the headroom ten seconds ahead (1.0 is where severe begins); Battery Saver; and for each kind of
core the fastest clock the phone allows it at the moment, of its top (`scaling_max_freq` of `cpuinfo_max_freq`).
A phone that is getting warm lowers the allowed clocks first: a Pixel 8 Pro by 7 to 9 % at a battery temperature
of 34 C with its thermal status still 0, which only steps at about 38.5 C. So a log of a watch or a stream test
that went badly says whether the phone was holding its cores back. What a phone does not tell is left out of the
line (`clocks unreadable` where the files are closed to apps). It costs a few file reads every five seconds, on a
thread of its own (`PhoneState.kt`).

To see how long a phone's USB link holds up, `--ez soak true` streams at 40 MS/s after every open instead of
watching; `fpvdroid.log` then has each stream fault as it happens (with what wifi-sdr itself reports) and the
adapter's USB 3 power management at every open. `--es env WSDR_URB_DEPTH=512` passes a switch to wifi-sdr
(several: comma-separated), in place from the next time the adapter is opened. That one is how many bulk-IN
transfers every stream keeps posted (`RxSettings::depth`, at most 1024), in place of the radio's own number: 768
for a watch or a stream test at 40 MS/s on USB 3 (31 ms of the stream, as kepyur's on a loaded Quest 3S; `kWatchDepth40` in
`native/radio/radio.cpp` says why, `patches/c2h-wedge.md` what it was measured against), 256 for the rest (10 ms
at 40 MS/s, 21 at 20): a scan's and a sweep's steps, a watch at 20 MS/s. More rides out longer
pauses of the phone, and a phone whose usbfs memory runs short posts what fits and says so in the log.
`WSDR_WEDGE_US=0` is another: it turns off the chip's own
recovery from the adapter's USB 3 lock-up (it frees itself within the block, and the status line counts that as
`unwedged`), so that each lock-up shows in the log as a stream fault. `WSDR_GUARD_US=20` is a third: how long
after the adapter's ADC has left a block the chip starts sending it (4 us at 40 MS/s, 20 us below). A phone whose
USB sends too slowly for 40 MS/s is still sending a block when the ADC comes back to it, and the samples taken
meanwhile are lost: the status line counts the blocks that came with old samples in their place as `stale`
(a few in a run are normal; a steady share of the ~4900 blocks a second is not). It says how late they came from the
adapter, too, `blocks up to 9.4 ms late (12 waits over 4 ms)`, held against the least delayed block of the stream so
far (`native/radio/bank_clock.h`; the picture's delay counts from when a block was sampled, not from when it came).
Three more are about the thread
that collects the adapter's transfers. The status line says what it costs: `usb thread 73% (kernel 68%) on cpu8 at
2.68 GHz, per block 0.64 sleeps 2.37 polls, taken off 22/s` is its share of a core since the line before and the
kernel's part of it (the USB calls), the core it was last on and the clock its cores ran at (the same work is a
larger share of a slower clock), how often for each block it gave its core up to wait (for a transfer or for a
lock: the OS counts both) and went through libusb's event loop, and how often a second its core was taken from
it. There is none of it in the first line of an open, whose thread is a new one. `WSDR_TIMES=1` has the stream
time its two calls into the kernel as well, and the line ends `a resubmit 20.4 us, a pass 19.0 us`: how long
posting one transfer again took by the clock (the call does not sleep), and the thread's time on a core in one
pass through libusb (the transfers it collects there; not the time it is asleep in one). Those are a Pixel 8
Pro's at 40 MS/s, where five resubmits a block are about two thirds of the thread (`patches/c2h-wedge.md`, "The
stream thread on a Pixel 8 Pro"). `WSDR_WEDGE_KEEP=0` makes every open forget that this phone locks the adapter
up: by default that is remembered for as long as the app runs, and every open after the first lock-up has the
chip's own recovery on from its start, where each open used to pay a stream restart for finding out again
(measured on a Pixel 8 Pro only; on a phone that seldom locks the adapter up this switch is the way back).
A lock-up the chip's own recovery does not free is freed from the phone, and the log has
`stream: RX-DMA stall: RX DMA pulsed` and `session: interface selected again (libusb 0)` for it: 0 says the phone
took the second request, and the `banks so far` of the `stream fault` lines after it say whether the stream came back.
`WSDR_GIVE_UP_S=20` makes the receiver stop 20 s after every open, saying a lock-up did not come free, so that
the app opens the adapter again: several opens in one run of the app, to see what the later ones do (the app
takes it for a real one: a watch that had gone from 40 to 20 MS/s before it no longer falls back in that run).
The app's own, under the same
extra: `KP_CONCEAL=0` shows the frames torn by a stream restart (at once), and `KP_FAST_CPUS=0` lets Android put
the processing threads on any core (from the next open; by default they are kept off the phone's slowest
cores, where they fall behind). Kept, not put there once: Android takes a thread's cores off it whenever it
moves the app to another of its groups of cores, which it does when the app leaves the screen and again when it
returns, and while the app is not in front its group has the slow cores only. So each thread looks once a
second, and at once when it falls behind its queue, whether it still has its cores and asks for them again when Android
has changed them. The log then says
`dsp thread on cores 4,5,6,7 again (the OS had it on 0-7)` (or, once, `dsp thread on cores 4,5,6,7: Invalid
argument (the OS has it on 0-3)` while the app is not in front), and the status counts the times the DSP,
demod and decode threads got their cores back as `cores put back` (`"cores_back"`): as a rule three for a trip out of
the app and back within the 30 s the adapter stays open, one a thread (more where Android brings the app back in two
moves and a look falls between them; fewer on a kernel that gives the cores back itself, Linux from 6.2 on, when
a thread did not look while they were gone). An HDZero watch's own threads do the same and count theirs in that
watch's `re-pins`, with the times its pinned front end was put back on its core. The threads that draw the picture, the
screen's own and the GPU driver's, are kept off the one core that serves the USB's interrupts: on a Pixel 8 Pro a strip
waited 12 to 18 ms at 40 MS/s when Android had put the screen's thread beside them, 4 to 6 on any other core
(`DrawingThreads`, `thread_placement.h`; the log's `threads that draw taken off core 0`). Which core that is an app may
not ask, and it is not the same on every phone, or for good. The app finds it by trying, for as long as the adapter is
open (`usb_core.h`): a thread of the lowest priority reads the clock on each core for 3 ms, and where it stands still
without having been taken off the core, that was an interrupt. The log says what it found: `the phone serves the USB's
interrupts on core 1: they take 64 % of it, of any other 7 % at most`.
`KP_STREAM_CPUS=fast`, `fastest`, `others` or `slow` keeps the USB stream thread on the
phone's fast cores, on its one fastest core, on the fast cores but that one, or on its slow cores, which leaves
the fast ones to the processing threads (from the next open; by default
Android places it. On a Pixel 8 Pro at 40 MS/s that is the fastest core most of the time, not always: one status
line in ten has the thread on a middle core, and at 20 MS/s it is on any core, now and then the slow one that
takes the USB's interrupts. Kept off the fastest core at 40 MS/s it needs 85 to 88 % of a core where it needs
72; whether keeping it on that core loses fewer blocks is not measured yet: `patches/c2h-wedge.md`, "Where it
runs"). `KP_APP_GAIN=0` hands Gain on Auto back to the chip's own gain control (from the
next channel watched), to see it beside the app's: with it the chip takes FM video for Wi-Fi frames about once a
line and steps its gain, and each step draws a dark streak on a middling signal
(`native/radio/gain_control.h`). The things the decoder does to keep its picture each turn off with `=0`, to see
each by itself (from the next channel or rate watched; they are the rows of `kDecoderHelps` in
`native/radio/decoder_helps.h`):

- `KP_LEVELS`: following a signal whose sync levels jump or slide with the picture's brightness (a light flashing
  in the picture, or a bright sky over dark ground, does that to some transmitters).
- `KP_FLYWHEEL`: beginning a field where the fields before say when its vertical sync is not found.
- `KP_HOLD`: holding the line grid through a signal too weak for its lines' hsyncs to be found (the status line
  then says `held`, and counts `holds`).
- `KP_COAST`: coasting through a dropout (with the signal gone altogether the lines and the fields run on for as
  long as the lock had lasted, 5 s at most, where without it the lock is given up after half a second; it is part
  of the hold).
- `KP_FILTER`: the channel filter that comes in ahead of the FM detector while the sync is noisy (the status line
  has the `sync snr` it goes by and how wide the filter is; it needs the hold).
- `KP_FILTER_COLOUR`: giving back what that filter takes of the colour. It lets less of a colour through at some
  brightnesses than at others (NTSC: bright colours a third paler than dark ones with the filter 10 MHz wide; PAL
  the other way round at 8 MHz), so each colour drawn is sized for the brightness it lies on
  (`native/dsp/filter_colour.h`).

`KP_HDZ_PIN=1` keeps HDZero's front-end thread on the fastest core always, `0` never (by default: when one core is
faster than all the others and may run at its full clock; at once).

`KP_DC=0` (at once) leaves the adapter's DC filter as it is, whatever the Signal tab's Blind spot repair says
(`native/radio/blind_spot_repair.h`; the undoing itself: `native/dsp/dc_restore.h`). The
chip takes a running mean off its samples, 5 to 6 us long; a carrier that comes near the stream's centre loses to
it, and what the mean gathered decays into the picture as bands from the left edge and trails after OSD letters.
With Blind spot repair on (it is, unless switched off), that mean is rebuilt and put back wherever the chip's DC
point is within 5 MHz of the carrier (always at 20 MS/s; at 40 MS/s without tuning beside the channel) and the signal
is strong enough for it to show; not on a USB 2 link's folded stream. Combine has it done once, on the two antennas'
sum. Best has each antenna's samples repaired, and so has Combine while the stream is at the receiver's ceiling, where
they are cut off, and for 10 s after (`BlindSpotRepair::next` has the whole rule). Not while the chip's own gain
control is stepping its gain, though (only with `KP_APP_GAIN=0`): the mixer's offset steps with it, the chip's filter
takes each such step out again, and with the filter undone it would be back in the picture (on a middling signal as
false syncs). The stream is then left as it came until the gain has kept still for 20 ms. The log says what the chip's
time constant measures as (it is measured on the signal, differs from adapter to adapter, and is not the same at every
gain: what was measured at each gain is kept for it), when the gain is stepping, and when a signal is too strong for
the adapter (its samples are clipped then: they are made up, but a transmitter that close wants the gain set by hand).

**The analog front end and the comb in 16-bit floats** (`native/dsp/lanes.h`, `native/dsp/half.h`): on a core with
ARMv8.2's FP16 (`half::cpu_has_fp16`, `DecoderOpts::half_floats`: the LG G7 and the Pixel 8 Pro both have it; not a
Cortex-A53, A57, A72 or A73) `demod()` and the comb's passes over a line count in IEEE 16-bit floats, eight to a NEON
register where 32-bit floats are four. Each pass is written once, over `Lanes16` or `Lanes32`: `demodulator.cpp` (the
mixer, the 40 MS/s halfband), `even_fir.cpp` (the channel filter), `carrier_track.cpp` and what it goes by, and
`discriminator.h` for `demod()`; `line_separator.cpp`, `frame_comb.cpp` and `noise_filter.cpp` for the comb.
The mixer (at either rate and in either arithmetic) turns the stream by a table of 4096 entries that goes round for
good: it takes the nearest frequency that turns a whole number of times in those, 4.9 kHz off at the most, and the
difference goes back onto the output with the channel filter's middle.
In 16 bits it makes the samples 64 times smaller, so that the products of two of them fit, and the
discriminator divides by an estimate of the reciprocal and one step. Its output (MHz) is 32-bit, and so are the
line sums a weak signal's carrier is followed by, the sync, the levels and the notch chain (the comb filter off). With
the comb filter on, a line is 16-bit from the pixel grid to its pixels (0 at blanking, 1 at white: an eighth of an 8-bit
level at white, finer the darker), but for a noisy signal's colour cells (`colour_cells.h`), 32-bit. Every other machine
(the PC, the browser) is 32-bit throughout: nothing builds for 16-bit there, so the desktop tests run the 32-bit path, and
the 16-bit one is tested on arm64: `kp_demod_tests` (each test in both arithmetics, and the two against each other),
`kp_carrier_track_tests`, `kp_half_lines_tests` (`lines_in_16_bit_floats_are_the_32_bit_ones`: one or two levels apart at
the most) and `kp_weak_signal_tests`, the static arm64 programs on a phone (a minute or three; under
`qemu-aarch64-static` the last takes the better part of an hour). The log says which a watch has (`video: the front end
in 16-bit floats`); `kp_replay --demod-float` (`half_floats` off) runs the 32-bit one on a core that has both.
What a pass costs on the LG G7's cores was not to be had from instruction counts or llvm-mca (up to twice off). MEASURED
there, of a vector of eight: a multiply-add, an addition or a compare 1 cycle on the Cortex-A75, two vectors put together
(`ext`) 0.7, but a conversion to or from 32-bit floats 4, the reciprocal's estimate 4, and a pairwise addition 1.5; a load
across an 8-byte boundary 0.7 more, a store across one twice its time (`Lanes16::Windows`). And a pass whose
steps hang on one another wants four vectors side by side: the discriminator is 92 cycles for eight outputs with one, 40
with four. MEASURED (2026-12-23, LG G7, both antennas combined, five rounds by turns against main 59d6bd09, two on the
A55, ms of demod() per second of 40 MS/s signal), after the passes were written so: on a strong signal, one of 5 dB with
the carrier followed and in a deep fade, Cortex-A75 143 -> 103, 385 -> 240 and 513 -> 311, Cortex-A55 461 -> 292,
1250 -> 618 and 1680 -> 784. In 32-bit floats, demod() alone, 244 -> 214 strong and 743 -> 610 in the fade (A75).
A 16-bit float keeps 1 part in 2048 of each sample, about what the ADC's 12 bits give, at any size; the sums
stay more than three times inside its range at the ADC's full scale.
What it changes: the discriminator's output is 0.0014 to 0.0015 MHz RMS from the 32-bit one's at 40 MS/s, 0.0009 to
0.0010 at 20 (`sixteen_bits_read_as_thirty_two`, any carrier size: a tenth of an 8-bit level of a picture whose black
to white is 3 to 5 MHz); arm64 pictures under qemu are 50 to 63 dB PSNR from the 32-bit path's on clean synthetic and
live recordings, filter in or out, with the same frames and lock, and no further from the still picture than the
32-bit ones (to 0.006 of a level). The few pixels that move by more than a few levels (0.03 to 0.06 % on a clean
signal, more on a noisy one) are the comb's and the line smoothing's choices tipping the other way where a pixel sits
on their threshold; with both off 0.001 % do. Weak signals (known scenes behind recorded weak links, as in
`carrier_track.h`, one still and one moving; 2026-12-23): likeness to the scene (SSIM x 100) 72.21 and 65.08 in 16
bits, 72.23 and 65.06 in 32, with 95.8 and 95.2 % of the lines locked in either. On a clean PAL signal the first
picture's colour may come on some 26 rows sooner or later than the 32-bit path's, by chance: either way as often, over
eight starts.
MEASURED, the comb's lines in 16-bit floats for 32-bit ones (2026-12-21, LG G7, `--comb --smooth`, six rounds
(A55: four) by turns, ms of decode() per second of signal): Cortex-A75, clean NTSC colour 467 -> 346, a live PAL
recording 292 -> 254, the weak flight recording 376 -> 329; Cortex-A55 1582 -> 1130, 954 -> 830 and 1312 ->
1130. Not timed on the Pixel 8 Pro.
The comb's grid is a sample and a half to a pixel (`Separator::onto_grid`; so the decoder's rate and the picture's width
are constants, `native/dsp/video_std.h`), and a line needs two sets of resampling weights and no sum across a vector. Its
colour is kept at every second pixel, since it is low-passed to 1.3 MHz (`Separator::bands`: its two filters and the
brightness's one from the same sums). MEASURED (2026-12-23, the same phone's A75, both antennas, the other picture
switches on, ms of decode() per second of signal; strong, at 5 dB, in a deep fade):

| | strong | 5 dB | deep fade |
|---|---|---|---|
| comb filter and noise filter | 381 | 401 | 431 |
| comb filter | 332 | 367 | 398 |
| neither (the noise filter needs the comb) | 430 | 418 | 447 |
| both, in 32-bit floats | 517 | 510 | 534 |
| comb filter, in 32-bit floats | 427 | 455 | 487 |

**Combine in 16-bit floats** (`Combiner::process` for a front end that `takes_halves()`,
`native/dsp/combine_half.h`, `native/dsp/bank_paths.h`): with both antennas combined on such a core, and nothing
that wants the paths laid out (a bank with holes) or the sum in 32 bits (Blind spot repair at work, so nearly always at
20 MS/s), the samples go from the bank's words into a 16-bit combiner and on into the mixer, with no 32-bit stream
between: an `IqBlock` (`native/dsp/iq_block.h`) carries either kind and says which. It says too whether the adapter's own
lines are in the samples still, its DC and its clock's (`native/dsp/adapter_lines.h`): the combiner has taken each
antenna's off, in either kind, and `demod()` looks for them in one antenna's samples alone (`IqBlock::adapter_lines`; both
take them for the mean of 32768 samples).
Best and every other machine combine in 32-bit, by the same rules: the test
`combining_in_16_bit_floats_makes_the_32_bit_stream` holds the one to 60 dB under the other (on an arm64 core only, where
the other cases of `kp_combiner_tests` and `kp_antenna_weights_tests` combine in 16 bits too). A block of 2048 samples
has one look at the paths (`antenna_look.cpp`: 256 samples of each, as four spectra a path, all eight taken side by side)
and one set of weights, which move in a line from block to block, in steps of 32 samples. The gain's reading looks at
every 64th sample of each path, picked out of the words once the combiner is done with them (`LevelReading::look_at`).
MEASURED (2026-12-23, LG G7, five rounds by turns against main 59d6bd09, ms of a core per second of 40 MS/s signal, a bank's
words in the cache as the USB thread leaves them; streamed from memory, as a bench has them, they take 30 to 40 more):

| | Cortex-A75 | Cortex-A55 |
|---|---|---|
| Combine, 16-bit | 250 -> 124 | 769 -> 315 |
| Combine, 32-bit | 311 -> 238 | 1021 -> 782 |
| Best | 135 -> 107 | |

Of the first line, 36 is the gain's reading (of every 8th sample before), 5 the blocks (of 1024 before), and the rest the
spectra side by side and the samples straight from the words. All analog work of the A75 for a strong signal 892 -> 768,
in a deep fade 1353 -> 1232. Not timed on the Pixel 8 Pro. At 20 MS/s, with Blind spot repair on the sum in place
of each path: 352 -> 220 on the A75 (the repair 193 -> 98), 1118 -> 687 on the A55.
Scripts and runs: worktree pr-139-code-quality-111d50 `logs/fp16-demod` (build.sh, qcheck.sh, weak.sh,
quality.sh, run.sh / push.sh for the G7, out*/).

The screen's, at once: `KP_FRONT_BUFFER=0` keeps Vsync off from drawing straight
into the buffer the display shows (the log says whether the phone can), so that the strips go through the
compositor; `KP_PRESENT_ALIGN=0` then puts each strip up as it comes (by default they go up once a refresh,
`KP_PRESENT_MARGIN_US` before the compositor's next frame). And `--ez vsync true|false`, `--es refresh field|max|none` (the display rate asked for,
in place of what Max screen Hz says) and `--ez menu false` (the menu closed, as when flying) for measuring the
picture's delay.

## Desktop bench

```sh
build/desktop/kp_gen rec/r4 --mhz 5769 --label R4 --cnr 12   # a synthetic transmitter: rec/r4.cs16 + .json
build/desktop/kp_gen rec/cp --mhz 5764 --centre 5770 --dev 5 --cnr 35 --copy 5776 4   # + a copy at 5776, 4 dB under (--mirror DB: its mirror image)
KP_SIM_FILE=rec/cp.cs16 build/desktop/kp_sim --scan   # "5776.2 MHz taken as a copy of 5764.2 MHz": one pilot found
build/desktop/kp_replay rec/r4.cs16 --comb --smooth --hold-torn   # the picture switches (--hold-frames 1: torn lines held for one frame, not two)
build/desktop/kp_replay rec-1.cs16 --no-undc   # one of the app's own recordings as the chip gave it (its DC filter is undone by default, as in the app; --undc: for any other recording too)
build/desktop/kp_replay rec-1_b.cs16   # its path B: rate and centre from rec-1.json; a carrier too weak for the scanner is taken where the app watched it
KP_SIM_FILE=rec/r4.cs16 build/desktop/kp_sim --scan --offset-tune --diversity   # the radio's switches, no hardware
KP_SIM_FILE=rec/r4.cs16 KP_SIM_LEAD_NS=146 build/desktop/kp_sim --watch 5769 --diversity   # path B 146 ns ahead of A: the combiner measures and undoes it
KP_SIM_FILE=rec/r4.cs16 build/desktop/kp_sim --watch 5769 --best   # Diversity Best: the antenna in use and its changes every second
build/desktop/kp_combiner_tests --time   # what the combiner costs a sample, combining and in Best
KP_SIM_FILE=rec/r4.cs16 build/desktop/kp_sim --sweep 5635 5955   # the Spectrum tab's sweep: its band picture every second
#   (the simulated receiver moves the recording with no chip filter, so this picture's floor stands up to 2.8 dB high at
#   every step's centre, every 15 MHz: BandMap takes out the chip's 40 MS/s passband, which the simulator never put in)
build/desktop/kp_gen rec/dji --digital dji --mhz 5770 --centre 5770   # a digital one: hdzero, narrow, dji, dji_idle, wifi, ofdm
KP_SIM_FILE=rec/dji.cs16 build/desktop/kp_sim --sweep 5635 5955   # ... among the band picture's "signals", its carrier with "kind":"dji"
build/desktop/kp_digital_tests --time   # what a sweep step costs: its spectrum, its grid, telling digital signals apart
build/desktop/kp_spectrum_tests --time  # an FFT, planned and as it was before (twiddles by recurrence)
build/desktop/kp_gen rec/wifi --mhz 5785 --centre 5770 --wifi 153   # a Wi-Fi network in use on channel 153 beside a VTX (--wifi-quiet 153: beacons only)
KP_SIM_FILE=rec/wifi.cs16 build/desktop/kp_sim --sweep 5635 5955   # ... among the "signals", one of "kind":"wifi": Wi-Fi 153 within a second (a quiet one: within a minute)
build/desktop/kp_wifi_tests --time   # what reading a sweep step's bursts for Wi-Fi costs, against the whole step
KP_STREAM_TESTS_LOG=1 build/desktop/kp_stream_tests   # the adapter stream's framing fed broken transfers, with its own log lines: what costs a block, what ends a run
KP_SIM_FILE=rec/r4.cs16 KP_SIM_DROP_EVERY=700 build/desktop/kp_sim --watch 5769   # a link that loses every 700th block: falls back to 20 MS/s (after the 10 s grace)
KP_SIM_FILE=rec/r4.cs16 KP_SIM_RESTART_EVERY_MS=1500 build/desktop/kp_sim --watch 5769   # a stream that restarts every 1.5 s: torn frames hidden, then 20 MS/s
KP_SIM_FILE=rec/r4.cs16 KP_SIM_RESTART_EVERY_MS=1500 build/desktop/kp_sim --watch 5769 --no-fallback   # ... the app's 40: it stays at 40 MS/s
KP_SIM_FILE=rec/r4.cs16 KP_SIM_RESTART_EVERY_MS=1500 KP_SIM_PORT_RESETS=1 build/desktop/kp_sim --watch 5769   # ... each for a reset of the USB port: it stays at 40 MS/s too
KP_SIM_FILE=rec/r4.cs16 KP_SIM_SILENT_40=1 build/desktop/kp_sim --test 2 10   # nothing comes at 40 MS/s: a stream test at 20 is begun all the same
KP_SIM_FILE=rec/r4.cs16 KP_SIM_SILENT_40=1 build/desktop/kp_sim --watch 5769 --msps 20   # ... and so is a watch
KP_SIM_FILE=rec/r4.cs16 KP_SIM_GAIN_DB=30 build/desktop/kp_sim --watch 5769   # the recording taken at 30 dB, its samples following the gain: too strong at 30, right at 15, where the app's own gain stays
KP_SIM_FILE=rec/r4.cs16 build/desktop/kp_sim --watch 5769 --msps 20               # watch at 20 MS/s (kp_live takes --msps too)
build/desktop/kp_render out.ppm --view 2400x1080 --aspect 16:9 --fit crop --stereo   # what a view setting draws
build/desktop/kp_render out.ppm --scale 0.8 --stereo --eye -0.02 --offset 0,0.04   # goggles: each picture 2 % of the width further out, both raised 4 % of the height
build/desktop/kp_render out.ppm --nofeed --label R8 --inset 1 --box 68,722,493,289 --radius 37   # no picture on R8, in the menu's preview
build/desktop/kp_replay ../vtx-spike/rec/demo.cs16            # lock numbers
build/desktop/kp_replay ../vtx-spike/rec/r4.cs16 --cnr 8      # with noise added (CNR in an 18 MHz channel)
build/desktop/kp_replay ../vtx-spike/rec/r4.cs16 --cnr 9 --fades 60 --fade-ms 8   # ... and deep fades at random: 60 a second, up to 8 ms each, 30 dB (--fade-db)
build/desktop/kp_replay ../vtx-spike/rec/r4.cs16 --frames | ffplay -f rawvideo -pixel_format rgb0 -video_size 720x484 -i -
KP_SIM_FILE=../vtx-spike/rec/r4.cs16 build/desktop/kp_sim --scan   # scan -> watch without hardware
build/desktop/kp_gen rec/f2 --mhz 5760 --centre 5770 --cnr 35 --label F2   # F2, halfway between the 5750 and 5770 retunes
KP_SIM_FILE=rec/f2.cs16 build/desktop/kp_sim --scan   # right after 5770, a retune at 5760 for it ("scan: 5770.0 MHz step: extra step at 5760...")
build/desktop/kp_live --scan --frames | ffplay -f rawvideo -pixel_format rgb0 -video_size 720x484 -framerate 60 -fflags nobuffer -i -
build/desktop/kp_gen rec/hdz --hdz --mhz 5769 --seconds 1   # a synthetic HDZero VTX on R4 (test card, 30 dB): rec/hdz.cs16, centred on 5770
KP_SIM_FILE=rec/hdz.cs16 build/desktop/kp_sim --watch 5769 --hdz   # HDZero: "hdz" in the status (locked, carrier, EVM, fps, each thread's load)
KP_SIM_FILE=rec/hdz.cs16 build/desktop/kp_sim --watch 5769 --hdz --frames | ffplay -f rawvideo -pixel_format rgb0 -video_size 960x720 -i -
KP_SIM_FILE=rec/hdz.cs16 build/desktop/kp_sim --scan   # the analog bands, then "scan: HDZero R4 5769 MHz ... -> HDZERO", and it watches R4 as HDZero
KP_SIM_FILE=rec/hdz.cs16 build/desktop/kp_sim --watch 5769 --hdz --diversity   # both antennas, combined in the decoder (--best: the better one)
build/desktop/kp_gen rec/hdz90 --hdz --mhz 5769 --hdz-mode 540p90crop   # the same VTX in 540p90 crop (720 x 536 at 90 fps)
build/desktop/kp_gen rec/hdz30 --hdz --mhz 5769 --hdz-mode 1080p30   # and in 1080p30 (1440 x 1080)
build/desktop/kp_gen rec/hdz60n --hdz --mhz 5769 --hdz-mode 540p60   # and in the narrow band (kp_sim moves its watch there)
build/desktop/hdz_replay rec-134602.cs16 --b rec-134602_b.cs16 --offset 2e6 --osd   # one of the app's recordings (offset: its .json's shift_hz)
build/desktop/hdz_replay rec-134602.cs16 --offset 2e6 --frames --osd-font android/app/src/main/assets/osd/BTFL_000.bmp | ffplay -f rawvideo -pixel_format rgb0 -video_size 720x536 -framerate 90 -i -
build/desktop/kp_hdz_tests -v   # the decoder on the synthetic VTX: each case's frames, cells as sent, carrier, clock, EVM
build/desktop/kp_hdz_hide_tests -v   # ... and its blocks received badly, hidden: the doubted bits wrong, the blocks kept
build/desktop/kp_live --watch 5769 --hdz --frames | ffplay -f rawvideo -pixel_format rgb0 -video_size 960x720 -framerate 60 -fflags nobuffer -i -
```

`kp_sim` streams at well under real time on a slow PC (a stream test there shows how much: its banks against the
expected), and HDZero's frame rate in it falls with it. It shifts the recording across the band without filtering,
so the 40 MS/s recording's edges wrap: a scan sees copies of a wide signal further up the band, and tries HDZero there
too (it does not lock).

Measured on the spike's recordings (R4 NTSC VTX on the bench): 96.5 % of lines locked, no lock losses
over 10 s; the picture holds to about 5 dB CNR (it gets snowy, it doesn't drop).

License: GPL-2.0 (wifi-sdr is GPL-2.0-only).
