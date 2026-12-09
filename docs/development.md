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
  34 ms (the app's own readout), for a quarter of a core more. On other phones the strips go to the compositor
  once a refresh. The Signal tab's numbers include the picture's delay, from the adapter taking its top and
  bottom lines to the display, and say when the picture is drawn straight to the screen. **HDZero OSD** (on by
  default): the flight controller's OSD drawn into an HDZero picture ([HDZero](#hdzero)).
- **Signal** — sample rate (40 MS/s, or 20 for a USB link that cannot carry 40; the app also falls back by
  itself when 40 keeps restarting or losing blocks past the first 10 s of watching, and stops doing so for the
  session once 20 has locked up on that phone, where 20 is the worse of the two), diversity (Combine, the default:
  both antennas combined, fit two, though a missing one drops out by itself, and on a signal too weak to weigh them
  by, the one that has the picture is used alone; it adds about half again to the work of one of the two processing
  threads. Best: the cleaner antenna alone at a time, judged on an eighth of each
  1024 samples, changing over when the other's SNR is 1.5 dB better with each counted up to 15 dB, the carrier's
  phase carried through the change; the combiner's own work is about a third of Combine's (`kp_radio_tests
  --time`), and path B is still read, repaired and watched for clipping. Off: antenna A alone. A phone that had the
  old switch saved gets Combine for on and Off for off), tune beside the channel (keeps the
  picture off the chip's DC point; at 40 MS/s only: at 20 the stream is too narrow and the radio stays on
  the channel), blind spot repair (there, and without tuning beside the channel, what the chip's DC filter does to
  the picture is undone in the samples instead; on unless switched off, which saves a slower phone the work; see
  `KP_DC` below), gain (automatic: a fixed gain the radio picks, turned down while a close transmitter overloads
  the adapter and back up when there is room, `native/radio/gain_control.h`; or by hand), and a line of numbers
  (USB speed, the gain in use, processing load, drops, restarts).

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
adapter may hold up better. The shorter stream restarts that some phones make every few seconds leave a hole
of about 55 ms; the frame torn by one is not shown (the one before it stays up), at most twice a second. While watching it also says when the phone is not keeping up, and what to switch off: when
a block of samples is lost in the app's own queues, when a processing thread has no time to spare, or when
the adapter's stream gives up on three blocks within about five seconds while a processing thread is more than
four fifths busy. Blocks the stream loses while the processing has time to spare are the adapter's link
stalling by itself, as it does for a moment every few minutes on some phones (ten to forty blocks in one go):
those are only counted, under Signal, since nothing the advice names would help. When the picture goes away
for such a reason while the menu is closed (the adapter
unplugged, the radio being started again), the menu opens by itself to say so, and closes again when the
picture is back unless it was touched meanwhile. After 30 s in the background the adapter is let go; it is
opened and tuned again when the app returns.

Dragging the Size slider or a goggles slider makes the menu step aside and shows the picture sharp, so the
change can be judged as it is made.

## Android analog DVR

**Record** at the top right of the full-screen picture starts a video-only MP4 once NTSC or PAL has locked.
The Recording tab stores Auto-record and Auto-stop independently, both off by default. The UI's status
poll requires a second of continuous analog lock to auto-start. The renderer publishes a generation
when a picture arrives or starts fading to its no-signal card, so a loss between polls still triggers
Auto-stop. A manual stop or encoder failure suppresses another automatic attempt on the same feed.
Each clip uses the decoder's native samples at the camera's field cadence (about 59.94 or 50 pictures/s).
Hardware HEVC is tried first, then hardware AVC. A candidate is accepted after the input worker
validates its EGL surface dimensions and blit, before any sample is submitted. Within each family the
exact raster is tried first.
The 720 × 480 NTSC fallback crops the outermost two rows at each edge. The MP4 track carries sample
aspect ratio metadata for the 4:3 or 16:9 setting at clip start. Each encoder candidate must support
surface input, the raster, field rate and bitrate.

The JNI sink posts each strip to the screen first. At the end of a field the decoder can exchange its
completed RGBX allocation for a spare in a bounded queue. During the following field the decoder keeps
the old picture readable for a strip-mode preview that needs its untouched rows. The encoder worker
reuses the raw camera rows from the preview after its live swap. Shared GLES textures and fences keep
an in-flight picture immutable. If the next field already overwrote some top rows, only those rows
are uploaded from the decoder allocation. A missed presentation, unavailable share group or busy slot
uses a full upload on the encoder worker. The clip-end log counts each path and reports MiB uploaded
against the volume of the decoded pictures. A full queue drops a recording picture immediately.
Capture timestamps preserve the gap on playback. A separate worker drains the codec and finalizes the
pending MediaStore file in Movies/fpvDROID. Scanning, retuning, a standard change, disconnecting or
leaving the app closes the clip. The debug IQ recording for `kp_replay` is separate.

For a latency comparison, use the same camera, phone, screen refresh and Vsync setting for the original build,
the DVR build while idle, and a sustained recording. Compare top-line delay and dropped blocks, and repeat the
README's flashing-LED measurement after the phone warms up. The desktop screen tests exercise a stalled reader,
partial fields and source changes; the JVM menu test covers stopping admission when a scan begins.

#### Recording bitrate suggestions

The menu shows the target for the first compatible hardware encoder once an analog feed locks.
Each encoder tried at startup gets the preset for its own codec, frame size and frame rate, limited
to its advertised bitrate range. A custom target is used exactly as entered. HDZero is currently
live-view only. Its rows cover all the distinct decoded sizes and frame rates for future recording.

| Feed | Frame size | fps | HEVC Low / Balanced / Best (Mb/s) | H.264 Low / Balanced / Best (Mb/s) |
|---|---|---:|---|---|
| PAL | 720 × 576 | 50 | 4 / 5 / 14 | 4 / 6 / 15 |
| NTSC | 720 × 484 | 60 | 4 / 5 / 14 | 4 / 6 / 15 |
| NTSC cropped | 720 × 480 | 60 | 4 / 5 / 14 | 4 / 6 / 15 |
| HDZero 720p60 and 960×720p60 | 960 × 720 | 60 | 5 / 6 / 19 | 6 / 8 / 22 |
| HDZero 540p60 | 720 × 536 | 60 | 4 / 5 / 15 | 5 / 6 / 16 |
| HDZero 540p90 and 540p90 crop | 720 × 536 | 90 | 5 / 6 / 18 | 6 / 7 / 20 |
| HDZero 1080p30 | 1440 × 1080 | 30 | 5 / 7 / 20 | 6 / 8 / 24 |

The three columns per codec target VMAF 76, 82 and 94. Each figure is the median modeled bitrate
across the 26 HEVC Main or 38 AVC High chipsets with matching data for zero B-frames, one-second
keyframes and no extra encoder tuning. The calculation interpolates CodecDB's model coefficients
at width × height × fps, then rounds the median prediction to the nearest whole Mb/s.
PAL and cropped NTSC process exactly the same number of pixels per second, so their suggestions match.
These estimates have yet to be measured on FPV footage. CodecDB is used during development only.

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
- **The look** (`native/dsp/hdz/blocks.cpp`): where the goggles' DVR cannot tell how their picture is made (its HEVC,
  at QP 34-39, keeps nothing that fine: pictures put on kepyur's steps lose them all through an HEVC at that QP), the
  block decoder does what looks best on the app's recordings: the luma's zigzag coefficients 8 to 31 on 0.7 of
  kepyur's step (2867 for 4096; kepyur's leaves a woven ripple over ground, leaves and sky, 0.7 calms it and keeps
  the texture, half the step was too smooth), and the colour, 8 samples a row for 16 pixels, evaluated at each
  pixel's place instead of every value twice. Neither costs anything. Not done: a deblocking filter (on the
  recordings it changed nearly nothing).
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
  are given up. Where these three modes' headers end was not measured: their picture is taken from symbol 19 on (the
  front end passes over the header's kind, as inside every picture) until five frames' pictures have begun, three
  symbols over the line in a row, and from the median of where they began after that (`PictureStart` in `mode.h`; on
  the synthetic transmitter at 8 dB, the header's last symbols, taken for picture now and then, slipped a frame here
  and there before). The
  loudness check of the weak-signal section starts where a frame's picture has begun in every mode (it was the mode's
  first picture symbol plus 3: the same frames on the phone's recordings). The narrow band (`band.h`, kepyur's
  detect.h): the cyclic prefix's correlation at each band's symbol period tells it from 3.3 ms of samples before any
  lock. The scan's try tells it first and runs its front end in that band (the pilot keeps it for the watch), and a
  watch whose front end has no lock looks every quarter second and is made again in the other band once two looks in
  a row show it (`BandProbe`, `HdzWatch::band`; the status's
  `"hdz":{"band":17}`). A narrow watch resamples to 17 MS/s from the
  same 40 (kepyur's resampler; its 20 MS/s input, a lighter stream, is not used here). Not run on a real VTX in any
  of the three here. The VTX's other modes (1080p24, 720p50 and 30) are not decoded, and the symbols after their
  headers do not tell them apart (before 1080p30 was decoded its frames read as 540p90 crop, and came out as noise).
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
  (QPSK on the 16QAM's corners, 2 dB): in a fast fade the equalizer's scale lags and picture symbols fell under the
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
- **Strips** (kepyur's 02fcec9, with Vsync off: `HdzWatch::Settings::strips`, `FrontEnd::set_strips`): a frame goes to
  the screen in strips of 10 picture rows (80 lines; 9 a 720p60 frame, 7 a 540p90 crop one, 14 a 1080p30 one) as the
  equalizer completes them, instead of whole once its last symbol is in. The decode thread decodes a strip's rows from
  their own cells and draws the OSD into its lines only; a strip that finds the one before it still queued for a decoder
  that is behind joins it, so the decode queue holds at most 4 frames either way. A frame started on schedule (its
  header not seen) comes whole, one given up after some of its strips leaves those on the screen, and a strip whose
  symbols are mostly noise alone is passed over (the picture before stays in its rows). kepyur measured
  the readout on a phone with front-buffer drawing at 20.5 ms whole, 10.0 in strips.
- **Threads.** The DSP thread unpacks each bank and resamples it; the front end (pinned to the fastest core where one
  core is faster than all the others, `KP_HDZ_PIN=1|0` to force it), the equalizer and the block decoder (with a
  helper taking every other picture row) each have a thread; with Combine, antenna B's resampler has one too. Each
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
pilots and frame header, and a test card sent as flat blocks; in each mode): `kp_hdz_tests` (ctest "hdz") checks
lock, every cell of every frame as sent, the carrier and clock readings, a weak signal, a channel 3 MHz off, Combine
through fades, Best on an antenna that goes dark, each mode (960x720p60 and 540p90 told by the status packets, 540p60
in the narrow band), the band told before a lock, a VTX that changes mode, and one whose status packet names a mode
the decoder does not take (no frame given; `kp_hdz_watch_tests` has a watch of it, and one of a narrow VTX begun in
the wide band); `kp_sim` plays `kp_gen --hdz` recordings to the radio (scan, watch, both antennas; `--hdz-mode
540p90crop`, `1080p30`, `960x720p60`, `540p90` or `540p60`; kp_gen sends the VTX's status packet). Of the data link
the synthetic signal has the status packet alone (no recording of a real
VTX in a mode not decoded is left, now that 1080p30 is decoded); the OSD's drawing is tested with a made-up screen.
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
  synthetic VTX, no hardware (`ctest`; `scripts/build-desktop.sh` runs them).
- `native/render/` — the picture on screen (OpenGL ES 3): layout, side-by-side view, the menu's preview,
  the NO SIGNAL card.
- `native/jni/` — the app's native side; a render thread draws each frame on the video Surface as it is decoded.
- `native/tools/` — desktop: `kp_replay` (recordings), `kp_live` (adapter on this PC), `kp_sim` (kp_live
  against a recording played back as a tunable adapter), `kp_gen` (a synthetic transmitter, analog or digital, and
  Wi-Fi beside a VTX, or an HDZero VTX the decoder takes: recordings to test with; its OFDM, `digital_tx.h`, and its
  HDZero, `hdz_tx.h`, are the tests' too), `kp_render` (the app's
  renderer off screen, to a picture file).
- `android/` — the app (Kotlin, plain Views): `MainActivity` (the screen), `MenuView` + `Widgets` (the menu),
  `UsbLink` (the adapter's life: permission, USB 3 switch, open, watch over, reopen), `Settings`.
- `patches/` — Play RX's changes to wifi-sdr and devourer, applied to the submodules by the build
  (`native/cmake/patches.cmake`; by hand: `scripts/apply-patches.sh`).
- `web/` — the web version (`fpvdroid_web.cpp` + `site/`). `scripts/` — build and phone helpers.

## Build

Everything comes from `shell.nix`:

```sh
git clone https://github.com/0xz00n/fpvDROID && cd fpvDROID
git submodule update --init third_party/libusb third_party/wifi-sdr
git -C third_party/wifi-sdr submodule update --init external/devourer
nix-shell
scripts/build-desktop.sh      # build/desktop/kp_replay, kp_live, kp_sim, kp_gen (+ kp_render with EGL / GLES 3)
scripts/build-android.sh      # android/app/build/outputs/apk/debug/app-debug.apk (release: see Releases)
scripts/build-web.sh          # build/web/site; serve it with: node web/serve.mjs (http://localhost:8080)
```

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
phone has to uninstall the app, and lose its settings, before the next APK installs. Its certificate (`CN=fpvDROID-0xz00n`)
has the SHA-256 `4299d9742a8f2696ae994c7c5b3812f741c966e6b0c543fca460a282494a6e82`, and CI publishes no APK
signed with any other (`RELEASE_CERT_SHA256` in the workflow). The key was made once, outside the checkout:

```sh
keytool -genkeypair -keystore fpvdroid-release.p12 -storetype PKCS12 -alias fpvdroid \
  -keyalg RSA -keysize 4096 -validity 10000 -dname "CN=fpvDROID-0xz00n"     # asks for the password
base64 -w0 fpvdroid-release.p12 | gh secret set FPVDROID_KEYSTORE -R 0xz00n/fpvDROID
gh secret set FPVDROID_KEYSTORE_PASSWORD -R 0xz00n/fpvDROID          # asks for it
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
(a few in a run are normal; a steady share of the ~4900 blocks a second is not). The app's own, under the same
extra: `KP_CONCEAL=0` shows the frames torn by a stream restart (at once), and `KP_FAST_CPUS=0` lets Android put
the two processing threads on any core (from the next open; by default they are kept off the phone's slowest
cores, where they fall behind). `KP_APP_GAIN=0` hands Gain on Auto back to the chip's own gain control (from the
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
faster than all the others; at once).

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
build/desktop/kp_live --watch 5769 --hdz --frames | ffplay -f rawvideo -pixel_format rgb0 -video_size 960x720 -framerate 60 -fflags nobuffer -i -
```

`kp_sim` streams at well under real time on a slow PC (a stream test there shows how much: its banks against the
expected), and HDZero's frame rate in it falls with it. It shifts the recording across the band without filtering,
so the 40 MS/s recording's edges wrap: a scan sees copies of a wide signal further up the band, and tries HDZero there
too (it does not lock).

Measured on the spike's recordings (R4 NTSC VTX on the bench): 96.5 % of lines locked, no lock losses
over 10 s; the picture holds to about 5 dB CNR (it gets snowy, it doesn't drop).

License: GPL-2.0 (wifi-sdr is GPL-2.0-only).
