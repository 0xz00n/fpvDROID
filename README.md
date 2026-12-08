# fpvDROID

fpvDROID turns an Android phone into an FPV video receiver for spectating, analog and HDZero. Plug a cheap USB
Wi-Fi adapter with the RTL8812BU chip into the phone, pick a 5.8 GHz channel or let the app scan for one, and watch
the camera's picture: analog in colour (NTSC and PAL), HDZero at 960 × 720 (or its 90 fps, narrow-band and 1080p30 modes) with the
pilot's OSD.

It is a fork of [kepyur](https://github.com/gilankpam/kepyur) with a new menu, a spectrum analyser, more picture
processing and lower latency. [What changed since kepyur](#what-changed-since-kepyur) lists all of it.

![The Channel tab, with the live picture in the preview at the bottom left](https://github.com/user-attachments/assets/cc0854fc-a584-41cc-8557-2596b854e0a5)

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

![The picture full screen, with the menu closed](https://github.com/user-attachments/assets/28cd3f45-ae23-4ec9-ac07-b7fb460637e5)

## Features

### Analog DVR

With an NTSC or PAL picture locked, tap **Record** at the top right of the full-screen picture.
**Stop recording** saves a video-only H.264 MP4 in **Movies/fpvDROID**, visible in the phone's gallery.
In **Menu → Recording**, **Auto-record** starts a clip after one second of stable analog video.
**Auto-stop** saves the clip when the picture begins fading to colour bars. Both switches default to off
and work independently. Stopping by hand keeps Auto-record paused until a new feed is acquired.
With both switches on, a feed that returns after Auto-stop starts a new MP4. Leave Auto-stop off to keep
the same clip open across signal loss. The clip contains the received picture, including any camera OSD.
Choose **4:3** or **16:9** in **View → Aspect ratio**. Recording uses that shape and lists the supported resolutions for it.
**Bitrate** defaults to **Balanced**. The three presets follow the output resolution. **Custom bitrate...** keeps your
entered Mb/s across resolutions. The menu shows the target for the next clip.

| Resolution | Low | Balanced | Best |
| --- | ---: | ---: | ---: |
| Default | 4 Mb/s | 6 Mb/s | 9 Mb/s |
| 720p | 5 Mb/s | 7.5 Mb/s | 11.25 Mb/s |
| 1080p | 8 Mb/s | 12 Mb/s | 18 Mb/s |
| 1440p | 16 Mb/s | 24 Mb/s | 36 Mb/s |

**Default** resolution
uses 640 × 480 (4:3) or 960 × 540 (16:9) for NTSC, and 768 × 576 or 1024 × 576 for PAL. Larger choices
upscale to 720p, 1080p or 1440p at the selected aspect using the live preview's bicubic filter. The menu
offers sizes supported by the phone's hardware encoder at the camera's field rate. The recorder can skip
pictures when busy so live viewing can carry on.

### Spectrum

![The Spectrum tab during a sweep, with a DJI signal, an analog one and two Wi-Fi networks](https://github.com/user-attachments/assets/75744b8d-fa79-4152-b092-8f783b886e94)

- A spectrum analyser that sweeps 5635 to 5955 MHz (5340 to 5640 MHz for Lowband) about every two seconds.
- The channels of the chosen band sit under the graph. Those with a signal are lit and listed, and tapping an
  analog one tunes it.
- The marks can switch from the analog bands to the channels of DJI (V1/V2, O3, O4) or HDZero (its Raceband or
  Lowband). Walksnail Avatar uses the DJI V1/V2 channels.
- The sweep recognises DJI, HDZero and other digital signals and names them, whichever channels are marked.
- It marks 5 GHz Wi-Fi networks, the most common thing in the way at 5.8 GHz, and says whether each is in use
  or idle.

### HDZero

- Set System on the Channel tab to HDZero to watch an HDZero VTX. The tab then offers HDZero's own two bands, as
  its goggles do: Raceband (R1–R8, E1, F1, F2 and F4) and Lowband (L1–L8, for a VTX with its low band unlocked).
  Scan finds HDZero on those channels by itself, and its chips say "HDZ".
- The picture is 960 × 720 at 60 frames a second, 720 × 536 at 90 with the VTX set to 540p90 or its crop, 720 × 536
  at 60 in the narrow band (540p60), or 1440 × 1080 at 30 with it set to 1080p30; the app tells which by itself and
  says it on the status line. 960x720p60, 540p90 and 540p60 (a Nano 90's settings) are kepyur's work and have not
  been tried here on a real VTX. The VTX's other modes (720p30 and 50, 1080p24) are not decoded yet: the app shows
  no picture then, and the status line says which mode the VTX is in.
- The picture is shown at the aspect ratio the VTX says its camera has, as the goggles show it: 4:3, or 16:9 for a
  widescreen camera (1080p30 always is). The View tab's aspect ratio is for analog cameras.
- The flight controller's OSD is drawn over the picture as the HDZero goggles lay it out (the Picture tab's HDZero
  OSD turns it off). Over a 4:3 picture its characters are narrower than on the goggles, which draw it across their
  whole 16:9 screen.
- On a weak signal the picture keeps coming, more and more speckled, until the signal is really gone (kepyur's
  decoder froze about 8 dB earlier); parts that are noise alone are left out, so the last good picture stays there.
- With Vsync off the picture is drawn in strips as it is decoded, as analog's is: on kepyur's phone that brought the
  picture about 10 ms sooner (not measured with this app yet).
- Diversity works with HDZero too: Combine joins the two antennas carrier by carrier, Best uses the stronger one
  while the one in use is weak.
- Gain on automatic follows the signal's level, as the HDZero decoder wants.
- The decoder is kepyur's, which runs on five threads and needs a fast phone: the app says so if it cannot keep up.
- On the Spectrum tab, tapping a signal recognised as HDZero, or an HDZero channel with HDZero's channels marked,
  watches it.

### View

![Goggles mode: the picture twice, side by side](https://github.com/user-attachments/assets/1ad18927-f2cb-4136-98bc-c92292cdff04)

- Aspect ratio: an analog camera's, 4:3 or 16:9 for a widescreen one. HDZero takes the VTX's.
- Scaling: fit the whole picture with black bars, stretch it to the screen, or crop it to fill the screen.
- Goggles: two pictures side by side, one for each eye in goggles that hold a phone. Sliders for size, eye
  spacing and horizontal and vertical offset line the two pictures up with the lenses.

While you drag the size slider or a goggles slider, the menu steps aside so you can judge the change on the
picture.

### Picture

![The Picture tab](https://github.com/user-attachments/assets/c7535d96-0799-4dd8-b872-f7562868b1b9)

| Setting | What it does | Default |
|---|---|---|
| Comb filter | A sharper picture with no rainbow fringes on text and fine detail. Off saves processing | On |
| Smooth lines | A steady picture with clean diagonals instead of stair steps | On |
| Max screen Hz | Holds the screen at its fastest refresh rate | On |
| Vsync | Shows only complete pictures. Off, each part of the picture is drawn as soon as it is decoded | Off |
| HDZero OSD | The flight controller's OSD over an HDZero picture | On |

Neither of the first two adds delay.

The decoder shows NTSC and PAL in colour, and drops to black and white when the colour signal is too weak. It
holds the picture on a signal too weak for its sync pulses to be found, and on a transmitter whose sync levels
jump when a light flashes in the picture.

The last two settings are about delay. With Vsync off, on phones whose graphics allow it, the app draws
straight into the buffer the screen is showing.

#### Measured latency

On a Pixel 8 Pro with its screen at 120 Hz and the default settings (Max screen Hz on, Vsync off)
Tested using a 240fps recording, glass to screen latency using a flashing LED

| Measured | Result |
|---|---|
| The picture starts to change | 13 ms |
| Half the picture has changed | 22 ms |

### Signal

![The Signal tab with diversity on](https://github.com/user-attachments/assets/6f0a17e9-bf18-470c-b22b-f7a6ea7efb9b)

- Sample rate: 40 MS/s hears more of the channel, 20 MS/s is easier on the USB link. The app switches to 20 by
  itself when 40 keeps dropping out.
- Diversity uses both of the adapter's antennas. Combine adds them together, so a fade on one is covered by the
  other. Best uses the cleaner antenna at a time, for less processing, and changes over without a jump in the
  picture. Off uses one antenna.
- Tune beside the channel keeps the chip's blind spot out of the picture, where it would show as stripes at the
  left edge and ghost outlines. It needs 40 MS/s.
- Blind spot repair clears those stripes and outlines on a strong signal, at 20 MS/s or when not tuned beside the
  channel.
- Gain is automatic (it turns itself down while a close transmitter overloads the adapter), or set by hand.
- A line of numbers under the settings gives the USB speed, processing load, dropped blocks, restarts and the
  picture's delay.

### When something goes wrong

The line at the top of the menu says what the adapter is doing. With the menu closed it shows over the picture
when there is something to report. Nothing in it needs your attention unless it says so.

- A radio that does not start, or stops sending data, is started again on the channel it was on.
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
- A menu with five tabs in place of the transmitter list. Any band and channel can be picked directly, scanning
  is optional, and the channel is remembered.
- The Spectrum tab, with its recognition of DJI, HDZero and Wi-Fi.
- Picture processing: a comb filter over whole lines, for NTSC and PAL, and smooth lines.
- Two-antenna diversity and tuning beside the channel
- HDZero, with the OSD, ported back from kepyur, which added it after the fork.
- View settings: aspect ratio, scaling, size, picture brightness and goggles mode.
- Lower latency ([measured](#measured-latency)). The picture is drawn in strips as it is decoded, straight to
  the screen where the phone allows, with the screen held at its fastest refresh rate.

## Credits

- [kepyur](https://github.com/gilankpam/kepyur) is the app fpvDROID is forked from, and the source of its HDZero
  decoder.
- [hdzero-goggle](https://github.com/hd-zero/hdzero-goggle) is the source of the OSD font (MIT:
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)) and of the OSD's layout.
- [Play RX](https://github.com/scerstt/PlayRX), a Windows receiver built on kepyur, is the source of the picture
  processing, antenna diversity, tuning beside the channel and sturdier USB streaming.
- [wifi-sdr](https://github.com/snokvist/wifi-sdr) and [devourer](https://github.com/OpenIPC/devourer) make the
  adapter deliver raw radio samples.
- [FPVDesktopWiFiReceiver](https://github.com/Pwn3dP4nd4/FPVDesktopWiFiReceiver) is the source of the digital
  signal detector and of the idea for the Wi-Fi marks.

## Building and details

[docs/development.md](docs/development.md) has the build steps, the phone and desktop test tools, and the exact
rules behind the scan and the Spectrum tab.

License: GPL-2.0 (wifi-sdr is GPL-2.0-only).
