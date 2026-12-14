# fpvDROID

fpvDROID turns an Android phone into an FPV VRX. Plug a cheap USB Wi-Fi adapter with the RTL8812BU chip into the phone, and watch 5.8Ghz analog or HDZero video feeds.

Glass to glass latency, measured with a 240fps camera:
- 9ms first pixel
- 15ms average

![The Channel tab, with the live picture in the preview at the bottom left](https://github.com/user-attachments/assets/12f6ec39-aa7e-4cf1-b296-7af7aaf47928)

## What you need

- A phone with Android 10 or later and a USB-C port that does USB 3.
- A USB 3 Wi-Fi adapter with the Realtek RTL8812BU chip. A cheap generic one works: fpvDROID is developed with
  [this Comfast one from AliExpress](https://www.aliexpress.com/item/1005007123363018.html) (antenna version).
- A USB 3 OTG adapter or cable between the two. Video needs USB 3, and the app tells you when the link is only USB 2.

The app accepts an adapter that reports Realtek's own USB ID for the chip (`0bda:b812`), as the Comfast does, or
one of TP-Link's Archer T4U v3, T3U and T3U Plus. The two T3U models are untested so far. Reports are welcome.

fpvDROID has been tested on a Pixel 8 Pro, a Pixel 7a and an LG G7+. The adapter takes the phone's USB-C port, so the
phone cannot charge by cable while you watch.

It shows analog video and HDZero. HDZero support is new: it is kepyur's decoder, and in fpvDROID it has so far been
tried on one phone (a Pixel 8 Pro) with a real VTX. DJI and Walksnail signals appear on the Spectrum tab, but the app
cannot decode them.

## Install

Download [`fpvdroid.apk`](https://github.com/Auburn/fpvDROID/releases/latest/download/fpvdroid.apk) from the
[latest release](https://github.com/Auburn/fpvDROID/releases/latest) and open it on the phone. A newer release
installs over it and keeps your settings.

For changes that are not in a release yet, the [main pre-release](https://github.com/Auburn/fpvDROID/releases/tag/main-latest)
has `fpvdroid-main.apk`, rebuilt on every change to `main`. It is signed with the same key as the releases, so you
can move between the two and keep your settings.

APKs from before version 0.1.0 were each signed with a different key. If one of those is on the phone, or a
fpvDROID you built yourself, uninstall it first (its settings go with it). An older kepyur build is a separate app
and stays installed until you remove it.

## Watching

1. Plug the adapter into the phone and open fpvDROID. When Android asks whether the app may use the adapter,
   allow it.
2. Give it a few seconds: the adapter switches to USB 3 and the radio starts. The line at the top of the menu
   says what is going on.
3. On the Channel tab, pick a band and a channel, or press Scan to look for video on every channel. For an HDZero
   VTX, set System to HDZero first (a scan finds HDZero by itself, and switches to it).
4. Tap the small picture at the bottom left. The menu closes and the picture fills the screen.

To get the menu back, press Back, or tap the picture and then the MENU button that shows for three seconds.
The app remembers your channel for next time.

![The picture full screen, with the menu closed](https://github.com/user-attachments/assets/99bc9308-f722-4517-8e93-835b44e3eaa4)

## Features

### Spectrum

![The Spectrum tab during a sweep, with a DJI signal, an analog one and two Wi-Fi networks](https://github.com/user-attachments/assets/75744b8d-fa79-4152-b092-8f783b886e94)

- A spectrum analyser that sweeps 5635 to 5955 MHz (5340 to 5640 MHz for Lowband) about every two seconds.
- The channels of the chosen band sit under the graph. Those with a signal are lit and listed, and tapping an
  analog or HDZero one watches it.
- The marks can switch from the analog bands to the channels of DJI (V1/V2, O3, O4) or HDZero (its Raceband or
  Lowband). Walksnail Avatar uses the DJI V1/V2 channels.
- The sweep recognises DJI, HDZero and other digital signals and names them, whichever channels are marked.
- It marks 5 GHz Wi-Fi networks, the most common thing in the way at 5.8 GHz, and says whether each is in use
  or idle.

### HDZero

- Set System on the Channel tab to HDZero to watch an HDZero VTX. The tab then shows HDZero's own two bands, as
  its goggles do: Raceband (R1-R8, E1, F1, F2 and F4) and Lowband (L1-L8, for a VTX with its low band unlocked).
  Scan finds HDZero on those channels by itself, and its chips say "HDZ".
- The picture is 960 × 720 at 60 frames a second, 720 × 536 at 90 with the VTX set to 540p90 or its crop, 720 × 536
  at 60 in the narrow band (540p60), or 1440 × 1080 at 30 with it set to 1080p30. The app tells which by itself and
  says it on the status line. 960x720p60, 540p90 and 540p60 (a Nano 90's settings) are kepyur's work and have not
  been tried here on a real VTX. The VTX's other modes (720p30 and 50, 1080p24) are not decoded yet: the app shows
  no picture then, and the status line says which mode the VTX is in.
- The picture is shown at the aspect ratio the VTX says its camera has, as the goggles show it: 4:3, or 16:9 for a
  widescreen camera (1080p30 always is). The View tab's aspect ratio is for analog cameras.
- The flight controller's OSD is drawn over the picture as the HDZero goggles lay it out (the Picture tab's HDZero
  OSD turns it off). Over a 4:3 picture its characters are narrower than on the goggles, which draw it across their
  whole 16:9 screen.
- On a weak signal the picture keeps coming, more and more speckled, until the signal is really gone. Before
  kepyur's weak-signal fix the decoder froze about 8 dB earlier. Parts that are noise alone are left out, so the
  last good picture stays there. Blocks received too weakly to trust keep the picture before for a frame or two
  instead of flashing, which takes more than half the one-frame flashes out of a weak picture (the Picture tab's
  HDZero hide bad blocks turns it off).
- With Vsync off the picture is drawn in strips as it is decoded, as analog's is: on kepyur's phone that brought the
  picture about 10 ms sooner (not measured with this app yet).
- Diversity works with HDZero too: Combine joins the two antennas carrier by carrier, Best uses the stronger one
  while the one in use is weak.
- Gain on automatic follows the signal's level, as the HDZero decoder wants.
- The decoder is kepyur's, which runs on five threads and needs a fast phone: the app says so if it cannot keep up.
- On the Spectrum tab, tapping a signal recognised as HDZero, or an HDZero channel with HDZero's channels marked,
  watches it.

### View

![Goggles mode: the picture twice, side by side](https://github.com/user-attachments/assets/271eca40-abcb-48d1-b227-01e407a1060c)

- Aspect ratio: an analog camera's, 4:3 or 16:9 for a widescreen one. HDZero takes the VTX's.
- Scaling: fit the whole picture with black bars, stretch it to the screen, or crop it to fill the screen.
- Goggles: two pictures side by side, one for each eye in goggles that hold a phone. Sliders for size, eye
  spacing and horizontal and vertical offset line the two pictures up with the lenses.

While you drag a slider on the View tab, the menu steps aside so you can judge the change on the picture.

### Picture

![The Picture tab](https://github.com/user-attachments/assets/26a2fcf5-d05a-4bcb-aae9-d4200a8b6b19)

| Setting | What it does | Default |
|---|---|---|
| Comb filter | A sharper picture with no rainbow fringes on text and fine detail. Off saves processing | On |
| Smooth lines | A steady picture with clean diagonals instead of stair steps | On |
| Max screen Hz | Holds the screen at its fastest refresh rate | On |
| Vsync | Shows only complete pictures. Off, each part of the picture is drawn as soon as it is decoded | Off |
| HDZero OSD | The flight controller's OSD over an HDZero picture | On |
| HDZero hide bad blocks | Blocks of an HDZero picture received too weakly to trust keep the picture before for a frame or two, instead of flashing. Off saves processing | On |

Neither of the first two adds delay.

The decoder shows NTSC and PAL in colour, and drops to black and white when the colour signal is too weak. It
holds the picture on a signal too weak for its sync pulses to be found, and on a transmitter whose sync levels
jump when a light flashes in the picture.

Max screen Hz and Vsync are about delay. With Vsync off, on phones whose graphics allow it, the app draws
straight into the buffer the screen is showing.

#### Measured latency

On a Pixel 8 Pro with its screen at 120 Hz and the default settings (Max screen Hz on, Vsync off)
Tested using a 240fps recording, glass to screen latency using a flashing LED

| Measured | Result |
|---|---|
| The picture starts to change | 13 ms |
| Half the picture has changed | 22 ms |

### Signal

![The Signal tab, with Diversity on Combine](https://github.com/user-attachments/assets/0b162e6a-8b9e-4702-8bb0-486e0bf9b335)

- Sample rate: 40 MS/s hears more of the channel, 20 MS/s is easier on the USB link. The app switches to 20 by
  itself when 40 keeps dropping out.
- Diversity uses both of the adapter's antennas. Combine adds them together, so a fade on one is covered by the
  other. Best uses whichever antenna is cleaner at the moment, for less processing, and switches between
  them without a jump in the picture. Off uses one antenna.
- Tune beside the channel keeps the chip's blind spot out of the picture, where it would show as stripes at the
  left edge and ghost outlines. It needs 40 MS/s.
- Blind spot repair clears those stripes and outlines on a strong signal, at 20 MS/s or when not tuned beside the
  channel.
- Gain is automatic (high for a weak signal; at 20 MS/s, or not tuned beside the channel, turned down while a close
  transmitter overloads the adapter), or set by hand.
- A line of numbers under the settings gives the USB speed, processing load, dropped blocks, restarts and the
  picture's delay.

### Recording

You can record NTSC or PAL on any analog band, including Raceband and Lowband. HDZero is currently live-view only.

1. Open the channel's picture full screen. Once the picture locks, tap **Record** in the top right.
2. Tap **Stop recording** to save the clip in **Movies/fpvDROID**. You can play it back in the gallery, or open the
   folder from **Menu → DVR**.

Each clip is a video-only MP4 of the received picture, including the camera's on-screen display.
Changing channels or starting a scan saves the current clip.

#### DVR settings

Open **Menu → DVR** to change how clips start and stop or how much storage they use, and to find them.

| Setting | What it does | Default |
|---|---|---|
| Auto-record | Starts a clip after one second of stable analog video, and saves it when the picture starts fading to colour bars. | Off |
| Quality | Choose **Low**, **Balanced**, or **Best**. The menu shows each one's Mb/s for the preferred hardware encoder and the standard it is for: the feed's once one locks (**Balanced · NTSC 7 Mb/s**), NTSC's and PAL's before that. **Custom bitrate...** lets you enter an exact target. | Balanced |
| Recordings | How many clips the app has made, their total size and length. **Open** shows the folder in the phone's file app. | |

With **Auto-record** on, each time the signal returns starts a new clip. To keep one clip open through brief
dropouts, leave it off and use **Record**. If you stop a clip by hand, **Auto-record** waits for a new feed.

Recording uses the device's hardware HEVC (H.265) encoder first, with hardware H.264 as a fallback.
Clips have square pixels, so every player and editor shows them at the **View → Aspect ratio** setting in
effect when recording starts. PAL clips are 768 × 576 (4:3) or 1024 × 576 (16:9), every line of the picture.
For NTSC, the app first tries 646 × 484 (4:3) or 860 × 484 (16:9) at 60 fps and the selected bitrate with each
codec. If that size fails, it tries 640 × 480 or 864 × 480 at the same rate, which omits two rows from the top
and two from the bottom of the received picture.
The [DVR technical notes](docs/development.md#android-analog-dvr) describe how the app selects an encoder.

### When something goes wrong

The line at the top of the menu says what the adapter is doing. With the menu closed it shows over the picture
when there is something to report. Nothing in it needs your attention unless it says so.

- If the radio does not start, or stops sending data, the app starts it again on the channel it was on.
- Some phones lock up the adapter's USB 3 link every few seconds to minutes. The adapter frees itself, and if
  it keeps happening the app says that another phone or adapter may do better.
- A frame torn by a stream restart is not shown. The one before it stays up.
- When the phone cannot keep up, the app says so and names the settings to turn off.
- If the picture goes away while the menu is closed (the adapter unplugged, for one), the menu opens to say
  why, and closes again when the picture is back.
- After 30 seconds in the background the app lets go of the adapter, and opens it again when you return.

## What changed since kepyur

When fpvDROID forked from it, kepyur's Android app scanned the band, listed the transmitters it found and showed
the one you tapped. fpvDROID builds on its radio and decoder and adds:

- Handles errors in the USB 3 link on some phones, which lock-ups the feed. Certain phones go from unusable to working.
- Improved decoder: vastly improved image quality and sync lock through low signal strength.
- A faster decoder: its filters were reworked for about 40 % less processor time on a phone, helps slower
  phones keep up with decoding.
- A tabbed menu in place of the transmitter list. Any band and channel can be picked directly, scanning
  is optional, and the channel is remembered.
- [Recording](#recording) saves the received picture to the device's gallery.
- The Spectrum tab, with its recognition of DJI, HDZero and Wi-Fi.
- Picture processing: a comb filter over whole lines, for NTSC and PAL, and smooth lines.
- Two-antenna diversity and tuning beside the channel
- Blind spot repair, for the stripes the adapter leaves at the left edge.
- At 20 MS/s the adapter's own 20 MHz filter is on, for about 2 dB less noise.
- HDZero, with the OSD, ported back from kepyur, which added it after the fork. fpvDROID also decodes its 1080p30
  mode and 540p90 crop, has its Lowband, shows the picture at the VTX's aspect ratio and draws the bottom row whole.
- View settings: aspect ratio, scaling and goggles mode.
- Lower latency ([measured](#measured-latency)). The picture is drawn in strips as it is decoded, straight to
  the screen where the phone allows, with the screen held at its fastest refresh rate.

kepyur has since taken fpvDROID's analog decoder and its low-latency drawing, so both apps now have those.

## Credits

- [kepyur](https://github.com/gilankpam/kepyur) is the app fpvDROID is forked from, and the source of its HDZero
  decoder.
- [hdzero-goggle](https://github.com/hd-zero/hdzero-goggle) is the source of the OSD font (MIT:
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)) and of the OSD's layout.
- [Play RX](https://github.com/scerstt/PlayRX), a Windows receiver built on kepyur, is the source of Smooth
  lines, combining the two antennas, tuning beside the channel and sturdier USB streaming.
- [wifi-sdr](https://github.com/snokvist/wifi-sdr) and [devourer](https://github.com/OpenIPC/devourer) make the
  adapter deliver raw radio samples.
- [FPVDesktopWiFiReceiver](https://github.com/Pwn3dP4nd4/FPVDesktopWiFiReceiver) is the source of the digital
  signal detector and of the idea for the Wi-Fi marks.

## Building and details

[docs/development.md](docs/development.md) has the build steps, the phone and desktop test tools, and the exact
rules behind the scan and the Spectrum tab.

License: GPL-2.0 (wifi-sdr is GPL-2.0-only).
