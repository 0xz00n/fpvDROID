# fpvDROID: details and development

The exact behaviour behind each tab, the web version, the source layout, and how to build and test. The
[readme](../README.md) is the short version for people who use the app.

Android analog FPV receiver for spectating, a fork of [kepyur](https://github.com/gilankpam/kepyur). An RTL8812BU Wi-Fi adapter plugged into the phone (a generic one that reports `0bda:b812`, or a TP-Link Archer T4U v3)
streams 40 MS/s raw IQ through [wifi-sdr](https://github.com/snokvist/wifi-sdr) (fork:
`gilankpam/wifi-sdr`, branch `kepyur-base`) and [devourer](https://github.com/OpenIPC/devourer); fpvDROID
decodes the channel you pick (or scans the 5.8 GHz bands for one) in colour (NTSC and PAL; grey when the colour
burst is too weak).

Smooth lines, two-antenna diversity, tuning beside the channel and the sturdier USB streaming come from
[Play RX](https://github.com/scerstt/PlayRX), which built them on top of kepyur for Windows.

The TP-Link Archer T3U (`2357:012d`) and T3U Plus (`2357:0138`) carry the same chip and should work the same
way, but are untested so far: reports welcome.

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
  one you were on, if it found that one again). It retunes every 20 MHz and sees 33 MHz at each, so a transmitter
  close by (15–20 MHz wide) may never be whole in one: F1–F8 and R7 sit halfway between two retunes, E8 past the
  highest. Such a transmitter gets a retune of its own as soon as the scan knows where it is (up to eight a scan,
  each one more in the count under Scan). After the analog bands it tries HDZero's channels (L1–L8, R1–R8, E1, F1,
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
  **Stretch** it to the screen, or **Crop** it to fill the screen), size (50–150 %), and **Goggles**: the
  picture twice, side by side, for goggles that hold a phone. Goggles have a size of their own (in place of
  the screen's), and to line the two pictures up with the lenses an eye spacing slider and a horizontal and
  vertical offset that move both together.
- **Picture** — comb filter (the picture's colour told from its brightness by one 3-line comb over whole lines,
  `native/dsp/line_separator.h`: sharper, no rainbow fringes on text and fine detail; NTSC is combed with the
  lines next to each line, PAL with the lines two away; off, a 3 MHz low-pass and a notch, for an eighth to a
  fifth less of the decoder's time on a phone) and smooth lines (no stair steps, no shimmer). Both are on by
  default, work on every camera, and neither adds delay. Two more are about the delay itself. **Max screen Hz**
  (on by default) holds the display in its fastest mode while the app is in front, with or without a picture
  (Battery Saver, heat and the phone's own refresh-rate setting can still cap it), and says under it what rate
  the screen runs at; off, the display is asked for the camera's field rate, which suits a screen that has such a
  mode. **Vsync** (off by default) shows each picture whole, once its field has ended; off, each part of the
  picture goes up as soon as its lines are decoded, a strip of 32 lines at a time (HDZero: 10 picture rows, 80
  lines, [HDZero](#hdzero)). Where the phone's graphics
  allow it, each strip is drawn straight into the buffer the display is showing, past the compositor: on a Pixel
  8 Pro at 120 Hz the top line is then drawn 5 ms after the adapter took it, where the compositor shows it after
  34 ms (the app's own readout), for a quarter of a core more. Each strip's swap still hands that buffer to the
  compositor, so that it and the display know it changed: with the compositor taking it at every refresh instead
  (EGL's auto refresh, up to v0.1.1), Android passes such frames on as unchanged, and a Pixel 10 Pro XL showed a
  still picture until the screen was tapped. Where a phone's swaps do not reach the compositor (EGL allows that),
  the log says so and auto refresh is used. On other phones the strips go to the compositor once a refresh. The
  Signal tab's numbers include the picture's delay, from the adapter taking its top and bottom lines to the display, and say when the picture is drawn straight to the screen. **HDZero OSD** (on by
  default): the flight controller's OSD drawn into an HDZero picture ([HDZero](#hdzero)). **HDZero hide bad blocks**
  (on by default): blocks of an HDZero picture received too weakly to trust keep the picture before for a frame or
  two instead of flashing; off saves up to 14 % of the decoder's work ([HDZero](#hdzero), hiding blocks received badly).
- **Signal** — sample rate (40 MS/s, or 20 for a USB link that cannot carry 40; the app also falls back by
  itself when 40 keeps restarting or losing blocks past the first 10 s of watching, and stops doing so for the
  session once 20 has locked up on that phone, where 20 is the worse of the two), diversity (Combine, the default:
  both antennas combined, fit two, though a missing one drops out by itself, and on a signal too weak to weigh them
  by, the one that has the picture is used alone; it adds about half again to the work of one of the two processing
  threads. Best: the cleaner antenna alone at a time, judged on an eighth of each
  1024 samples, changing over when the other's SNR is 1.5 dB better with each counted up to 15 dB, the carrier's
  phase carried through the change; the combiner's own work is about a third of Combine's (`kp_radio_tests
  --time`), and path B is still read for its level (the gain). With Blind spot repair at work both paths are read and
  repaired whole; without it, of the path not in use only the eighth that is judged is read (but for the live SNR's
  12 ms every half second). Off: antenna A alone. A phone that had the
  old switch saved gets Combine for on and Off for off), tune beside the channel (keeps the
  picture off the chip's DC point; at 40 MS/s only: at 20 the stream is too narrow and the radio stays on
  the channel), blind spot repair (there, and without tuning beside the channel, what the chip's DC filter does to
  the picture is undone in the samples instead; on unless switched off, which saves a slower phone the work; see
  `KP_DC` below), gain (automatic: 30 dB, where a weak analog signal is clearest, back up at once when the stream
  falls, and turned down 15 dB at a time after it has stood at the receiver's ceiling for a second, up to 4 s when
  a step down was soon undone; held at 30 dB at 40 MS/s with tuning beside the channel, where the ceiling costs the
  colour little, `native/radio/gain_control.h`; or by hand), and a line of numbers
  (USB speed, the gain in use, processing load, drops, restarts). On an analog watch the line's `stream N counts` is
  the size the gain goes by: the stronger antenna's samples, rms, less their DC line (the adapter's offset, about 10
  counts at any gain), in the counts of the recordings (int16 / 16); Auto turns the gain down from 800 and up from
  50 after 0.15 s (at once from 18).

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
adapter may hold up better. An adapter that stops answering while it is still plugged in (the radio's "adapter
lost" with Android still listing the device: seen on a Pixel 8 Pro, where the same device opened without
trouble a moment later) is opened again the same way, up to three times in two minutes; after that, or when the
adapter is no longer listed, it is a failure like any other: the menu, a wait, and for one that keeps dropping
out the advice to unplug it and plug it back in. A stream restart, which is what a fault costs that the stream
cannot get over in place (the first lock-up after the app starts, mostly; a slip in its framing costs a block or
two instead), leaves a hole of 55 to 100 ms; the frame torn by one is not shown (the one before it stays up), at
most twice a second. While watching it also says when the phone is not keeping up, and what to switch off: when
a block of samples is lost in the app's own queues, when a processing thread has no time to spare, or when
the adapter's stream gives up on three blocks within about five seconds while a processing thread is more than
four fifths busy. Blocks the stream loses while the processing has time to spare are the adapter's link
stalling by itself, as it does for a moment every few minutes on some phones (ten to forty blocks in one go):
those are only counted, under Signal, since nothing the advice names would help. When the picture goes away
for such a reason while the menu is closed (the adapter
unplugged, the radio being started again, a reopen at once that did not bring the radio back: the picture kept
for it is let go then), the menu opens by itself to say so, and closes again when the
picture is back unless it was touched meanwhile. After 30 s in the background the adapter is let go; it is
opened and tuned again when the app returns.

An adapter comes up at USB 2 when it is plugged in, and is asked for USB 3 once (it restarts itself as a USB 3
device; the request is repeated for every adapter newly plugged in, also one changed while the app was in the
background). On a cable or port without USB 3 lines it comes back at USB 2, and its chip remembers having been
asked until it loses power: the status then says "USB 2 link" at once, without starting the radio (nothing can
use it there, and the bring-up takes two to five seconds), and advises plugging the adapter in again before
blaming the cable, since that is the one thing that makes the chip try again, and a link that fell back to USB 2
on a good cable has come back that way. Where the switch cannot say what the link is, the radio is opened and
says so itself, and the status offers "Try again".

Dragging the Size slider or a goggles slider makes the menu step aside and shows the picture sharp, so the
change can be judged as it is made.

## Android analog DVR

**Record** at the top right of the full-screen picture starts a video-only MP4 once NTSC or PAL has locked.
The DVR tab's Auto-record (off by default) starts and stops clips on the signal. The UI's status
poll requires a second of continuous analog lock to auto-start. The renderer publishes a generation
when a picture arrives or starts fading to its no-signal card, so a loss between polls still stops
the clip. A manual stop or encoder failure suppresses another automatic attempt on the same feed. With
Auto-record off, a clip runs from Record to Stop through any dropouts. The tab also counts the clips in
Movies/fpvDROID (MediaStore; the app asks for no media permission, so only the clips this install made)
when it opens, when the app comes back and after each save, and its Open shows the folder in the phone's
file app (DocumentsUI by name, as other apps can also offer to view folders and the phone would ask which).
Each clip has the decoder's lines at the camera's field cadence (about 59.94 or 50 pictures/s) and square
pixels: across, the decoder's 720 samples a line are resampled to the width that gives the shape View → Aspect
ratio has at clip start, so no player or editor needs to read an aspect from the file. (With the decoder's own
raster and the aspect in the MP4 alone, Android 10's muxer wrote square pixels anyway, its aspect keys being API
30, and Firefox reads no `pasp` box.) NTSC is 646 × 484 for 4:3 and 860 × 484 for 16:9, PAL 768 × 576 and
1024 × 576. The resize is Lanczos-3 (`render/dvr_resample.h`: weights worked out once a clip, a shader on the
input worker's context). On a strong NTSC recording through x265 at 5 Mb/s, seen full screen, it costs 0.7 dB
PSNR against the decoder's own raster with its aspect in the file; a GL_LINEAR blit cost 1.9 dB, Catmull-Rom and
Lanczos-2 1.0 dB. Hardware HEVC is tried first, then hardware AVC. A candidate is accepted after the input
worker validates its EGL surface dimensions and draws once, before any sample is submitted. Within each family
every decoded row is tried first; the 480-line NTSC fallback (640 × 480 or 864 × 480, widths of 16s, for
encoders that ask for them) leaves out the outermost two rows at each edge, the picture then 0.8 % narrow or
0.4 % wide. Each encoder candidate must support surface input, the raster, field rate and bitrate.

The pictures are not copied on the decode thread. Each finished picture goes to the screen (the frame sink) and
then, if it was shown, to the Radio's keeper (`PictureKeeper`, `video.h`; `keep_dvr_picture`, `jni/dvr.cpp`),
which swaps the decoder's RGBX storage for a spare from a small ring (`render/dvr_queue.h`) and so keeps the
picture. The decoder draws the next one into the spare; with strips, until it is whole, the lines below the newest
strip come from the picture kept (`Frame::rest`). The input worker (`Session::run`, native), in an EGL context of
its own, uploads each picture, draws it resized into the encoder's surface and gives the storage back: the
screen's thread does nothing for a clip. The clip-end log counts the pictures and the MiB uploaded. A full ring
drops a recording picture immediately.
Capture timestamps preserve the gap on playback. A separate worker drains the codec and finalizes the
pending MediaStore file in Movies/fpvDROID. The radio's own calls that send the picture elsewhere (a scan,
another channel, a sweep, a stream test, idle, the radio closed: disconnecting, or leaving the app) end the clip
natively before they act (`end_dvr_clip`), and so does a change of standard. The debug IQ recording for
`kp_replay` is separate.

The pictures go to a clip from when its encoder's surface has opened, not from the tap on **Record**: the
MediaStore file and the codec take a while to start, and pictures before then would only fill the queue and be
counted as drops. The input worker sleeps until the decoder keeps a picture or the clip is stopped (a semaphore:
the decode thread's post never waits), at the latest a tenth of a second. Both workers run at nice 10 on the
phone's slow cores (`kp::calm_thread`), out of the way of the decode, DSP and screen threads; the input worker
asks for them again each second, as the radio's threads do; MediaCodec's and MediaMuxer's threads, started by the
output worker, inherit its cores. Not yet measured on a phone: what the
upload, a 1.3 or 1.6 MiB picture 60 or 50 times a second, costs a slow core.

For a latency comparison, use the same camera, phone, screen refresh and Vsync setting for the original build,
the DVR build while idle, and a sustained recording. Compare top-line delay and dropped blocks, and repeat the
README's flashing-LED measurement after the phone warms up. The desktop tests exercise the ring (full, a change of
standard, the input worker's sleep), the keeper after the sink with strips (`decoder_tests`) and the gate's
hidden pictures (`radio_tests`); the JVM menu test covers the clip ending when a scan begins. The start and stop
of clips is `DvrControl.kt`, made through `Recorder.kt` (`AnalogDvr.kt` on the phone), the DVR tab
`DvrPage.kt`, the clips' folder `DvrFolder.kt`.

#### Recording bitrate suggestions

The menu shows each preset's target for the first compatible hardware encoder and the standard it is for: the feed's
once an analog feed locks ("Balanced · NTSC 7 Mb/s"), before that NTSC's and PAL's ("Balanced · NTSC 7, PAL 8 Mb/s",
"Low · NTSC/PAL 4 Mb/s" where they agree).
Each encoder tried at startup gets the preset for its own codec, frame size and frame rate, limited
to its advertised bitrate range. A custom target is used exactly as entered. HDZero is currently
live-view only. Its rows cover all the distinct decoded sizes and frame rates for future recording.

| Feed | Frame size | fps | HEVC Low / Balanced / Best (Mb/s) | H.264 Low / Balanced / Best (Mb/s) |
|---|---|---:|---|---|
| PAL 4:3 | 768 × 576 | 50 | 4 / 8 / 14 | 5 / 9 / 15 |
| PAL 16:9 | 1024 × 576 | 50 | 4 / 9 / 17 | 5 / 10 / 19 |
| NTSC 4:3 | 646 × 484 | 60 | 4 / 7 / 13 | 4 / 8 / 14 |
| NTSC 4:3 cropped | 640 × 480 | 60 | 4 / 7 / 13 | 4 / 8 / 14 |
| NTSC 16:9 | 860 × 484 | 60 | 4 / 8 / 16 | 5 / 9 / 17 |
| NTSC 16:9 cropped | 864 × 480 | 60 | 4 / 8 / 15 | 5 / 9 / 17 |
| HDZero 720p60 and 960×720p60 | 960 × 720 | 60 | 5 / 10 / 19 | 6 / 12 / 22 |
| HDZero 540p60 | 720 × 536 | 60 | 4 / 8 / 15 | 5 / 9 / 16 |
| HDZero 540p90 and 540p90 crop | 720 × 536 | 90 | 5 / 9 / 18 | 6 / 11 / 20 |
| HDZero 1080p30 | 1440 × 1080 | 30 | 5 / 10 / 20 | 6 / 12 / 24 |

The three columns per codec target VMAF 76, 88 and 94. Each figure is the median modeled bitrate
across the 26 HEVC Main or 38 AVC High chipsets with matching data for zero B-frames, one-second
keyframes and no extra encoder tuning. The calculation interpolates CodecDB's model coefficients
at width × height × fps, then rounds the median prediction to the nearest whole Mb/s.
CodecDB is used during development only. Balanced's VMAF 88 puts it halfway in quality between Low and Best as
measured on FPV footage: the decoder's 646 × 484 pictures of a strong and a weak (noisy) NTSC bench recording, through
a PC's hardware HEVC and H.264 encoders and x265 with the phones' settings, reach VMAF halfway between their Low and
Best scores at 6.5-6.7 Mb/s (strong) and 7.6-8.1 Mb/s (weak). On the strong recording every preset scores 94 or more;
on the weak one noise takes the bits, and each Mb/s up to 8 still adds about 3.5. Not yet measured with a phone's
encoder or in flight.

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
- **HDZero block format** (`native/dsp/hdz/blocks.cpp`, `tables.h`; fpvDROID's change to the block decoder): what a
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
    +7 %). So on arm64 a block's values are worked out four at once (NEON: `four` in `blocks.cpp`, which `head` and
    `group` call there; elsewhere one by one, to the same values: 2 million random blocks and the recordings' cells,
    compared under qemu). With it the whole decode of a unit is 4 % under kepyur's values on 540p90 crop, 9 % under on
    720p60 and 1 % over on 1080p30 (on the G7 the 40 MS/s review's first form of it took block decode 6-7 % under the
    PR's own). The two halves of `head` and `group` must give the same values: the review's `ph.cpp` holds them
    against each other (`logs/pr67-review` of the PR's worktree).
  - Not done: a deblocking filter (against that DVR it made the picture further from the goggles'). The colour, 8
    samples a row for 16 pixels, is evaluated at each pixel's place instead of every value twice.
  - The work is in `logs/dvr-compare` of the branch's worktree (not in the repository): `scripts/fmt` has the
    programs, `ref.py` the block decode in numpy that the C++ equals coefficient for coefficient.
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
  stopped from 10 dB), a frame whose symbols are mostly noise alone is not given (the picture before stays),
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
- **The adapter's DC** (`native/dsp/hdz/channel.cpp`: `channel_gain`, `dc_comb`): the 8812BU's DC canceller leaves a
  notch at the samples' 0 Hz, its signal 3 dB down at about ±50 kHz (measured on the recordings of 2026-12-05), and
  the tuning puts that up to 2.5 MHz from the VTX's centre, among its carriers. The equalizer has the channel's
  rotation per comb carrier from the scattered pilots squared (their signs are unknown), so it unwraps the square
  roots from one comb carrier to the next; a comb carrier within a carrier or so of the notch is turned by up to 90
  degrees against its neighbours, the unwrapping took the wrong root there now and then, and every carrier from there
  to the band's centre was equalized upside down. On the one 540p60 recording (a Nano 90 in the narrow band,
  pilot1-20261205-213904; the DC at carrier 114.9, a carrier under the comb carrier 116) that was a grid of wrong
  blocks at the same places in every frame with any antenna setting, and antenna B alone gave no frame. The narrow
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
  filled in the wide (`channel_gain` takes about 1.4 us a time on a PC). `hdz_replay --bench` on a PC, least of 9 by
  turns, main 9fed9fc / with this: the equalize stage 0.037 / 0.037 s for 3 s of 540p60 with antenna A, 0.054 /
  0.055 s with Combine, and on the wide band's 540p90 crop, 540p90 and 720p60 recordings within 2 ms of 0.08 to
  0.26 s (the bench's step is 1 ms). An earlier build of it with #75's change took 0.5 % more CPU on the LG G7 in a 540p60 Combine
  watch. No setting: it is not a stage of its own. This code has not run on a phone, nor live on a 540p60 VTX (none
  on hand). Measurements and scripts: the PR's (`logs/rev40/scratch/nb60` and `nb72` in the 40 MS/s review's
  worktree) and its review's (`logs/pr77-review`).
- **The adapter's offset** (`native/dsp/hdz/resample.cpp`, `Resampler::process`): the 8812BU leaves an offset of its own
  (its LO leak) at the samples' 0 Hz, and wifi-sdr tunes that to the 5 MHz Wi-Fi grid: 2 MHz from the carrier on R1, R3,
  R6 and R8 and 1 MHz on R4 and R5, where it lands on data carriers (about +-76 or +-38, plus the VTX's own offset); on
  R2 and R7 it falls in the signal's empty centre, where acquisition and the noise reading look. MEASURED in the app's
  recordings of 2026-12-06 and 2026-12-11 with both paths (30, at gains 0 to 48 dB): path A's is 8.9 to 10.5 LSB, about
  (-9, +4), in 23 of them, path B's 4.4 to 6.3, about (+4.5, +3), in all 30, whatever the gain (in the other 7 a signal
  near the ADC's top, rms 1230 to 1380, pulls A's mean to 2.3 to 7.6); on an empty channel A's is 5.5 dB over the noise.
  (kepyur's notes, "Two antennas", give B ~21 and A 2.4 in the recordings of 2026-11-24.) kepyur's resampler took it out
  only when asked (`remove_dc()`), with two antennas combined; every `Resampler` now takes it out, of whatever it is
  given (the mean of each 4096 inputs, a running mean of the last 64, off the blocks after it), so one antenna
  (Diversity Off), the scan's HDZero try and `hdz_replay` have it out as Combine had. Best's selector goes on taking
  each antenna's own out first (`select.h`): a change of antenna is a step in the offset, which the resampler's one
  running mean would be wrong about for milliseconds; after the selector the resampler finds nothing left.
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
- **The frames' place after a break** (`FrontEnd::own_span`, `late_header` in `frontend.cpp`,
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
  header not seen) comes whole, one given up after some of its strips leaves those on the screen, and a strip whose
  symbols are mostly noise alone is passed over (the picture before stays in its rows). kepyur measured
  the readout on a phone with front-buffer drawing at 20.5 ms whole, 10.0 in strips.
- **Hiding blocks received badly** (Picture's HDZero hide bad blocks, on by default: `HdzWatch::Settings::hide`,
  `FrontEnd::set_doubt`, `blocks.h` `Hide`; from "HDZero: how the link codes video", 2026-10-20, sections 4 and 6). The
  picture has no error correction and every 8 × 8 block is coded alone, so a wrong bit spoils one block for one frame:
  it flashes. The front end flags each cell's doubts in its byte's spare bits (`doubt.h` `kSignDoubt`, `kLevelDoubt`, a
  pass of their own over the symbol's decisions): its less sure sign bit, and its less sure level bit, has a chance over
  1 in 21 of being wrong (log-likelihood ratio under 3, from its distance to the decision line and the symbol's own
  noise: its mean squared error to the nearest points, which the EVM sums anyway; the mean, because the noise has heavy
  tails: 3.7 % of rec-134602's cells err by over 9 times the median). The block decoder counts, inside the parse of each
  unit with a flagged cell, what each flagged bit would do to its block if wrong, as the RMS change of its pixels: a bit
  of a value's size moves the value by its place's worth of steps, a sign bit by twice the value (a size of 0 standing
  for something either side), a bit of the header (the code and the groups' widths, which move every field after them)
  by what such a bit does on average, a bit the block does not read by nothing; each at a chance of 0.2 (both bits of a
  flagged pair). A half-unit whose luma block and unit colour come to more than `kHideLimit` (64 levels) is shown as it
  was last shown, decoded again from the cells the `Hide` keeps of each block: its luma for at most `kHideFrames` (2)
  frames in a row, so that nothing stands still for long, and with it the unit's colour; a colour block is also kept by
  itself (below); cells past the end of a cut-short stream count as doubted. Measured with main's decoder of 2026-12-12
  (PR 67's values; the header bits' damage measured again on them) on rec-134602 (R8, 540p90 crop): its clean second
  (EVM −21.0 dB) and the same with noise added; flashes are 8 × 8 blocks that jump by more than 48 levels from both
  neighbouring frames while those agree (0.88 % of them on the clean second, some from natural motion):

  | | EVM | held | flashes off → on | wrong content off → on | error off → on |
  |---|---|---|---|---|---|
  | clean second | −21.0 dB | 3.1 % | 0.88 → 0.43 % | (the truth) | |
  | + noise | −17.6 dB | 5.9 % | 1.21 → 0.46 % | 1.95 → 0.63 % | 5.12 → 4.42 |
  | + noise | −16.0 dB | 7.8 % | 1.38 → 0.49 % | 2.61 → 0.86 % | 6.80 → 5.90 |
  | + noise | −14.4 dB | 12.8 % | 1.83 → 0.52 % | 4.27 → 1.67 % | 9.89 → 8.51 |
  | whole flight, 8 s | (weak) | 10.3 % | 1.90 → 0.52 % | | |

  (Wrong content: blocks off by more than 48 from both the true frame and the one before, so a held block's frame of lag
  is not counted; error: mean abs luma against the true frame, lag and all.) On the flight the colour's flashes go from
  2.90 to 0.89 %, the frames garbage almost all over from 18 to 2, and the units whose colour is wrong by over 40 for a
  frame (against the 7-frame median with nothing held) from 91 to 32 a frame, but at the 52 units by the adapter's
  centre that keep going wrong only from 7.8 to 6.6. Limit 84 holds 8.3 % of the flight's blocks for 0.59 % luma and
  1.01 % colour flashes, 112 holds 6.6 % for 0.68 %; at −14.4 dB 84 leaves less wrong content and error (1.58 %, 8.29)
  for more flashes (0.58 %): 64 was chosen (2026-12-12) for the fewer flashes, at about a fifth more blocks held.
  Against the goggles' DVR of the same flight, the 47 frames paired with it are its better
  received ones, where hiding now holds next to nothing (0.0 blocks a frame at 84, 0.4 at 64: the broken ones among
  those go from 98 to 48 levels off): per frame the picture is as near the DVR at every limit as with nothing held (mean
  error 9.16). What decided the rule (on the parse before PR 67): the sign bits are what shows when counted alike
  (halves of units with a wrong sign bit held 95 % of the blocks off by more than 48 levels), but a bit's damage in its
  own block decides it better still: counting the sign bits alike (the first version: more than 0.5 wrong sign bits
  expected) held more blocks for more flashes (10.6 % for 1.25 % on the flight) and never brought the picture nearer the
  truth than holding nothing; a table of each bit's average damage by its place, with or without the bits the block does
  not read, did no better than counting alike; the damage from the parse did as well as flipping each bit and parsing
  the block again. Finer doubts (two bits of chance each, or one flag per bit) did no better than the two flags. A noise
  for each carrier marks the adapter's centre carriers by itself, but in 540p90 crop a frame is a whole number of pilot
  cycles, so a bad carrier feeds the same blocks every frame, which were then held again and again: it counts for a
  colour block kept by itself only (below). Tried and left: a noise running over the frames before; holding whole rows
  that are mostly doubted (the same as a lower limit). What it cannot hide: a frame whose stream slips (a symbol
  misjudged as carrying no cells, or the reverse, about 7 % of frames at −14 dB) is garbage from there on, from cells
  each received cleanly.

  A colour block by itself, and each carrier's own noise. What still got through was mostly colour, and not at random: a
  unit's Cb or Cr block is 9 cells with its header in the first 5, and about 50 of them, always the same, went wrong in
  13 to 20 % of the flight's frames against 2 % for the rest. Their cells lie on the six carriers at the adapter's own
  centre (−82 to −77 on R8, 2 MHz from the signal's): with the adapter's offset removed those still run 4 to 9 times
  their symbols' mean error, the two in the middle at under half their size (the chip's DC filter), and only a tenth to
  a fifth of their cells are flagged by the symbol's noise. So:
  - a colour block is kept by itself, the luma under it shown as it came, when its own damage is over `kHideColour`
    (20), for up to `kHideColourFrames` (4): a colour a few frames old shows far less than a block that stands still;
  - its damage for that is counted with its cells' doubts on their own carriers (`kSignDoubtCarrier`,
    `kLevelDoubtCarrier`: the symbol's noise times how much worse the carrier runs than its symbols, as a running mean
    over every ninth picture symbol, 1/64 of each, counted from 1.5 times; `doubt.h` `CarrierNoise`);
  - a colour block that would be kept is shown all the same when it is within `kHideAgree` (20 levels, RMS) of the one
    shown, or of the one that came the frame before: two receptions do not go wrong alike. A block on a bad carrier is
    doubted in nearly every frame; kept blindly, what was shown when its turn came, as often wrong as any, stood for
    frames.

  On the flight with main's decoder of 2026-12-12 (colour flashes: blocks that jump by more than 48 in their worst
  channel; wrong colour: units whose mean colour is over 40 from its median over 7 frames with nothing held, a frame, in
  the 52 units that keep going wrong and in the other 2963, which counts a wrong colour that stays as the flashes do
  not; the DVR's 46 frames paired with it: the mean error, where a kept block costs by lagging):

  | | held | flashes | colour flashes | wrong colour: the 52, the rest | error against the DVR |
  |---|---|---|---|---|---|
  | nothing held | | 1.90 % | 2.90 % | 7.8, 91 | 9.00 |
  | halves alone, at 84 | 8.3 % | 0.59 % | 1.01 % | 6.7, 35 | 9.00 |
  | halves alone (the rule above, at 64) | 10.3 % | 0.52 % | 0.89 % | 6.6, 32 | 9.00 |
  | + colour blocks by themselves, on their carriers' doubts, at 84 | 9.8 % | 0.59 % | 0.84 % | 4.7, 23 | 8.99 |
  | the same at 64 (as built) | 11.7 % | 0.53 % | 0.75 % | 4.7, 21 | 8.99 |

  With noise added to the clean second the colour flashes go from 0.86, 0.94 and 0.99 % (halves alone, at −17.6,
  −16.0 and −14.4 dB) to 0.75, 0.78 and 0.80 %; the luma's, the wrong content and the error are those of the halves
  alone. At the 52 units the wrong colour is three tenths less, not gone, and more of it comes in runs of three frames
  or more than before (46 % of it, 28 % with halves alone): those carriers' noise is what a change to the adapter's DC
  filter has to take away. What decided it (on the parse before PR 67): a colour block kept for 2 frames let one doubted
  three frames running through on the third; every block on a limit of its own, the luma too, did worse, because noise
  comes in bursts and a luma block in one is wrong although its own damage is small, which the unit's sum catches (a
  frame of the flight with its lower rows in a burst: 41 blocks flashing against 21); the carriers' doubts given to the
  halves' rule as well kept some 50 luma blocks on those carriers in over a quarter of the frames, for flashes of 0.52 %
  instead of 0.54 %; without the test against the one shown and the one before, the carriers' doubts took four fifths of
  those units' flashes away and none of their wrong colour (7.3 a frame, 70 % of it in runs); that test at 10 levels
  changes nothing (a colour block that is right moves by more from frame to frame in a flight), at 45 wrong blocks pass
  it, and without the carriers' doubts it adds nothing; taking the middle carriers' fixed loss of size out changed
  nothing in the picture (their noise is what breaks the headers). Tried and left: holding a block whose mean or detail
  jumps while its neighbours' do not (it halves the flashes but, against the DVR, keeps real changes more often than
  errors); a block that declares more bits than it has (nearly every block does: the VTX cuts them off); holding a block
  with more detail than a picture holds (12 a frame, which the colour blocks' rule now mostly has).

  The cost (at 84), against main in the app's arm64 instructions (qemu), on a weak 540p90 crop recording (rec-134602,
  one antenna): the equalizer +33 % (the flags, each carrier's noise), the block decoder +43 % (the damage's count, the
  cells remembered, and a block that is kept or nearly so parsed again; the colour is main's again), 14 % of the whole
  decode (Combine 8 %; rec-222057, the Pixel's 720p60: 11 %, Combine 7 %; halves alone were 7.4 %). With it off, none,
  and main's pictures byte for byte (the flags and each carrier's noise are worked out only when it is on, and the parse
  that counts damage is a separate instantiation). `hdz_replay --hide LEVELS` sets the limit and `--hide-colour LEVELS`
  a colour block's own (0: off).
- **Threads.** The DSP thread unpacks each bank and resamples it; the front end (pinned to the fastest core where one
  core is faster than all the others, for as long as that core may run at 95 % of its top clock or more: once the
  phone holds it back for heat the thread is let off it, and put back when the clock has been whole for 5 s (the log
  says `let off cpu8` and `back on cpu8` on a Pixel 8 Pro); a phone that caps that core all the time, as a battery
  saver does, never has it pinned; `KP_HDZ_PIN=1|0` to force it), the equalizer and the block decoder (with a helper
  taking every other picture row) each have a thread; with Combine, antenna B's resampler has one too. Each
  queue drops its oldest entry when it is full. The threads start with an HDZero watch and end with it (an analog
  watch has none of them). The status's `decode_load` is the busiest of them, and the app's "can't keep up" advice
  follows it.
- **Gain** (Auto): HDZero's OFDM must not overload the receiver, nor sit under the ADC's noise, so the gain follows
  the samples' level, 85–260 rms aiming at 150, from 12 dB at the start of each watch (`native/radio/hdz_gain.h`,
  kepyur's measurements; `gain_control.h` has it as the app's pick for an HDZero watch). It is written to the chip
  while the stream runs, as analog's is. Manual gain holds.
- **Diversity**: Off is antenna A; Combine is the decoder's own, carrier by carrier with each antenna's channel
  and noise; Best is one antenna at a time through the one-antenna decoder, leaving the one in use only while it
  reads under 20 dB (`native/dsp/hdz/select.h`). A change makes a new decoder (it locks in a frame or two); the
  gain stays where it was.
- **Tuning**: always 40 MS/s, the hardware centre on the 5 MHz grid point nearest the channel (tuning beside the
  channel would put HDZero's 23 MHz past the stream's flat band), no 20 MS/s fallback. The blocks its stream loses
  while the phone is busy are counted as an analog watch's are (`"late_busy"`), for the "can't keep up" advice.
- **OSD**: the data link (the VTX's status, the flight controller's characters) is decoded by the equalizer
  (`datalink.cpp`), and `native/radio/osd_draw.cpp` draws the screen into each frame with the goggles' font, which
  the app hands over (`assets/osd/BTFL_000.bmp`, MIT: [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)). Drawn
  into the picture, it is wherever the picture is (fitted, cropped, goggles, the preview). The goggles put the 50 × 18
  grid on a 1280 × 720 screen, wider than a 4:3 picture: here it is squeezed to the picture's width, and stretched
  back with a 16:9 camera's picture (over a 4:3 one its characters stay narrower than on the goggles).
- **Status**: `"kind":"hdzero"`, and the keys every watch has, filled HDZero's way: `"decode_load"`, `"snr_db"`, a
  `"video"` with the analog keys (`"std"`: "HDZero " and the mode; `"rate"`: the mode's frames a second, 59.9991,
  90 or 30.0008, where an analog watch's is its standard's fields a second, 59.94 or 50, and either, to the
  hundredth, is what the app asks the display for without Max screen Hz; `"locked"`: a picture is coming; and HDZero's
  own `"aspect"`, the shape to show it at, under Modes) and
  `"antennas"` (which of the three, the one in use, each one's signal over noise; in Best the idle antenna's is an
  estimate from the two levels). Then the detail under `"hdz"` (lock, the mode, carrier, clock, EVM, frames, each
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
and one of a narrow VTX begun in the wide band); `kp_hdz_hide_tests` (ctest "hdz_hide") checks the hiding of blocks
received badly (in each mode which blocks are kept and for how long, the cells' doubts against the bits that are
wrong, a clean signal's pictures left as they are); `kp_sim` plays `kp_gen --hdz` recordings to the radio (scan,
watch, both antennas; `--hdz-mode 540p90crop`, `1080p30`, `960x720p60`, `540p90` or `540p60`; kp_gen sends the VTX's
status packet). Of the data link the synthetic signal has the status packet alone (no recording of a real
VTX in a mode not decoded is left, now that 1080p30 is decoded); the OSD's drawing is tested with a made-up screen.
The front end's rules by themselves, on numbers and no samples, are `kp_hdz_rules_tests`' (ctest "hdz_rules"): the
kind of a symbol and whether it brings picture cells, the mode the frames say and the vote on it, the status bytes.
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

- `native/dsp/` — video decoder (`video.cpp`: sync, fields; the FM discriminator, acquisition, the sync levels, the
  hold and channel filter for a weak signal (and the colour evened out behind that filter), the colour reference,
  the luma and colour filters,
  line drawing, the whole-line comb (`line_separator.cpp`) and deinterlacing in files of their own), the adapter's DC
  filter undone ahead of it (`dc_restore.cpp`), spectrum + pilot finding, the band picture the Spectrum tab draws
  (`BandMap`), a sweep step's 12 ms cut into time and frequency once for every measure that reads it (`step_grid.cpp`),
  DJI, HDZero and other digital signals told apart (`digital.cpp`), the Wi-Fi networks it marks (`wifi.cpp`). No
  hardware. `native/dsp/hdz/`: kepyur's HDZero decoder ([HDZero](#hdzero)).
- `native/radio/` — the adapter (wifi-sdr `Receiver`) + a DSP thread: scan, watch, sweep, stream test; antenna
  combining (`combine.cpp`; its estimate of signal and noise, and the reading it takes of a signal too weak for
  that, `m2m4.h`); when 40 MS/s gives way to 20 (`fallback_policy.cpp`); torn frames kept off the
  screen (`frame_gate.cpp`); a watch's samples saved for `kp_replay` (`recording.cpp`, the debug recording);
  Blind spot repair: where and when the adapter's DC filter is undone on a watch, each antenna's samples by a stage
  of their own, and what the log says of it (`blind_spot_repair.cpp`);
  the retunes of a scan or sweep and each one's capture (`steps.cpp`); the scan's
  plan and the retunes it adds for a transmitter none of them sees whole (`scan.cpp`); what a scan found,
  less a strong transmitter's copy, and what it watches after (`pilots.cpp`); the sweep's passes, what each step's
  capture is measured for, and the band picture that goes into, as the app reads it, with the signals the sweep
  has recognised in it (`sweep.cpp`). HDZero's watch (`hdz_watch.cpp`), its gain (`hdz_gain.h`) and its OSD drawn
  into the picture (`osd_draw.cpp`); the scan's HDZero channels and its try of each (`hdz_scan.cpp`); how the radio
  drives them (`radio_hdz.cpp`). The queues between the radio's threads are `thread_queue.h`; what the radio says of
  itself is `radio_status.cpp`.
- `native/tests/` — unit tests of the radio's and the scan's rules, the decoder's sync, the adapter's DC filter
  undone (on a carrier put through a model of the chip), the Spectrum tab's band
  picture (and the FFT under it), its telling digital signals apart and its Wi-Fi networks, HDZero's decoder on a
  synthetic VTX, no hardware (`ctest -j`, see Build; `scripts/build-desktop.sh` runs them).
- `native/render/` — the picture on screen (OpenGL ES 3): layout, side-by-side view, the menu's preview,
  the NO SIGNAL card; the DVR's queue of pictures (`dvr_queue.h`) and the resize of its pictures to square
  pixels (`dvr_resample.h`).
- `native/jni/` — the app's native side; a render thread draws each frame on the video Surface as it is decoded.
  The DVR's input to its encoder is `dvr.cpp` ([Android analog DVR](#android-analog-dvr)).
- `native/tools/` — desktop: `kp_replay` (recordings), `kp_live` (adapter on this PC), `kp_sim` (kp_live
  against a recording played back as a tunable adapter), `kp_gen` (a synthetic transmitter, analog or digital, and
  Wi-Fi beside a VTX, or an HDZero VTX the decoder takes: recordings to test with; its OFDM, `digital_tx.h`, and its
  HDZero, `hdz_tx.h`, are the tests' too), `kp_render` (the app's
  renderer off screen, to a picture file).
- `android/` — the app (Kotlin, plain Views): `MainActivity` (the screen), `MenuView` + `Widgets` (the menu),
  `UsbLink` (the adapter's life: permission, USB 3 switch, open, watch over, reopen), `Settings`; the DVR:
  `DvrControl` (when it records), `Recorder` + `AnalogDvr` + `DvrFormat` (the encoder and the MP4), `DvrPage` (its tab),
  `DvrFolder` (the clips' folder: counted, opened).
- `patches/` — Play RX's changes to wifi-sdr and devourer, applied to the submodules by the build
  (`native/cmake/patches.cmake`; by hand: `scripts/apply-patches.sh`).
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

The app's own code runs without a phone, in JVM tests (Robolectric) against a stand-in for the native side:
the activity and the adapter's state machine through a failed start, a radio that dies or stalls, the USB 3
switch, unplugging, the background; every menu control down to the call it makes; and the menu itself drawn
to PNG files, with a transparent background where the picture shows through.

```sh
cd android && gradle testDebugUnitTest                                                               # everything
cd android && gradle testDebugUnitTest --tests com.fpvdroid.app.MenuScreenshotTest -Pshots=/tmp/menu   # /tmp/menu/*.png
```

## Releases

The version is `versionName` in `android/app/build.gradle.kts` (`versionCode` follows from it: 1.2.3 is 10203).
To release, raise it, say from 0.1.0 to 0.2.0, and merge that into `main`. CI then opens a draft release, `v0.2.0` at
that commit, with `fpvdroid.apk` and the commits since the last version tag as its notes. Edit the notes and
publish it: GitHub makes the tag then, and the readme's download link (`releases/latest/download/fpvdroid.apk`)
gives the new APK.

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
scripts/phone.sh usbtest    # 60 s at 40 MS/s + 60 s at 20 MS/s, then scan/watch; logs -> logs/
scripts/phone.sh run        # normal start
scripts/phone.sh logs NAME  # pull fpvdroid.log + logcat
```

Without an adapter, `adb shell am start -n com.fpvdroid.app/.MainActivity --ez testcard true` puts a moving test
picture where the video would be (`false` takes it away): enough to try the view settings, or to line up
goggles before there is anything to watch.

While a channel is watched `fpvdroid.log` has the radio's status every five seconds (`status: watch ...`, or
`status: HDZero ...`), and beside it the phone's own state. That line is also written once when the app starts, and
every five seconds through a USB stream test (`usbtest`, or the soak below), in each case while the app is in front:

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
for a watch at 40 MS/s on USB 3 (31 ms of the stream, as kepyur's on a loaded Quest 3S; `kWatchDepth40` in
`native/radio/radio.cpp` says why, `patches/c2h-wedge.md` what it was measured against), 256 for the rest (10 ms
at 40 MS/s, 21 at 20): a scan's and a sweep's steps, the stream test, a watch at 20 MS/s. More rides out longer
pauses of the phone, and a phone whose usbfs memory runs short posts what fits and says so in the log.
`WSDR_WEDGE_US=0` is another: it turns off the chip's own
recovery from the adapter's USB 3 lock-up (it frees itself within the block, and the status line counts that as
`unwedged`), so that each lock-up shows in the log as a stream fault. `WSDR_GUARD_US=20` is a third: how long
after the adapter's ADC has left a block the chip starts sending it (4 us at 40 MS/s, 20 us below). A phone whose
USB sends too slowly for 40 MS/s is still sending a block when the ADC comes back to it, and the samples taken
meanwhile are lost: the status line counts the blocks that came with old samples in their place as `stale`
(a few in a run are normal; a steady share of the ~4900 blocks a second is not). Three more are about the thread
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
`WSDR_GIVE_UP_S=20` makes the receiver stop 20 s after every open, saying a lock-up did not come free, so that
the app opens the adapter again: several opens in one run of the app, to see what the later ones do (the app
takes it for a real one: a watch that had gone from 40 to 20 MS/s before it no longer falls back in that run).
The app's own, under the same
extra: `KP_CONCEAL=0` shows the frames torn by a stream restart (at once), and `KP_FAST_CPUS=0` lets Android put
the processing threads on any core (from the next open; by default they are kept off the phone's slowest
cores, where they fall behind). Kept, not put there once: Android takes a thread's cores off it whenever it
moves the app to another of its groups of cores, which it does when the app leaves the screen and again when it
returns, and while the app is not in front its group has the slow cores only. So each thread looks once a
second whether it still has its cores and asks for them again when Android has changed them. The log then says
`dsp thread on cores 4,5,6,7 again (the OS had it on 0-7)` (or, once, `dsp thread on cores 4,5,6,7: Invalid
argument (the OS has it on 0-3)` while the app is not in front), and the status counts the times the DSP and
decode threads got their cores back as `cores put back` (`"cores_back"`): as a rule two for a trip out of the
app and back within the 30 s the adapter stays open, one a thread (more where Android brings the app back in two
moves and a look falls between them; fewer on a kernel that gives the cores back itself, Linux from 6.2 on, when
a thread did not look while they were gone). An HDZero watch's own threads do the same and count theirs in that
watch's `re-pins`, with the times its pinned front end was put back on its core.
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
With Blind spot repair on (it is, unless switched off), that mean is rebuilt and put back, on
each antenna's samples, wherever the chip's DC point is within 5 MHz of the carrier (always at 20 MS/s; at 40 MS/s
without tuning beside the channel) and the signal is strong enough for it to show. Not while the chip's own gain
control is stepping its gain, though (only with `KP_APP_GAIN=0`): the mixer's offset steps with it, the chip's
filter takes each such step out again, and with the filter undone it would be back in the picture (on a middling
signal as false syncs). The stream is then left as it came until the gain has kept still for 20 ms. The log says
what the chip's time constant measures as (it is measured on the signal, differs from adapter to adapter, and is
not the same at every gain: what was measured at each gain is kept for it), when the gain is stepping, and
when a signal is too strong for the adapter (its samples are clipped then: they are made up, but a transmitter
that close wants the gain set by hand).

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
build/desktop/kp_replay rec/r4.cs16 --comb --smooth   # the picture switches
build/desktop/kp_replay rec-1.cs16 --no-undc   # one of the app's own recordings as the chip gave it (its DC filter is undone by default, as in the app; --undc: for any other recording too)
build/desktop/kp_replay rec-1_b.cs16   # its path B: rate and centre from rec-1.json; a carrier too weak for the scanner is taken where the app watched it
KP_SIM_FILE=rec/r4.cs16 build/desktop/kp_sim --scan --offset-tune --diversity   # the radio's switches, no hardware
KP_SIM_FILE=rec/r4.cs16 KP_SIM_LEAD_NS=146 build/desktop/kp_sim --watch 5769 --diversity   # path B 146 ns ahead of A: the combiner measures and undoes it
KP_SIM_FILE=rec/r4.cs16 build/desktop/kp_sim --watch 5769 --best   # Diversity Best: the antenna in use and its changes every second
build/desktop/kp_radio_tests --time   # what the combiner costs a sample, combining and in Best
KP_SIM_FILE=rec/r4.cs16 build/desktop/kp_sim --sweep 5635 5955   # the Spectrum tab's sweep: its band picture every second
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
