[![discord](https://img.shields.io/discord/1579541820348567585?logo=discord "Discord")](https://discord.gg/3shCmk8Fq2)
[![GitHub Downloads (all assets, latest release)](https://img.shields.io/github/downloads/Auburn/fpvDROID/latest/total)](https://github.com/Auburn/fpvDROID/releases/latest)

# fpvDROID

fpvDROID turns an Android phone or a computer into an FPV VRX. Plug a cheap USB Wi-Fi adapter with the RTL8812BU chip into it, and watch 5.8GHz analog or HDZero video feeds.

Get it for [Android](#android), or try the early version for [Windows, Linux and macOS](#windows-linux-and-macos).

Glass to glass latency on a phone, measured with a 240fps camera:
- 8ms first pixel
- 12ms average

![The Channel tab, with the live picture in the preview at the bottom left](https://github.com/user-attachments/assets/a175d529-f10b-40aa-983b-96862a584aec)

- **[Analog](#analog)** in colour, NTSC and PAL, with lots of signal cleanup tricks
- **[HDZero](#hdzero)** with the OSD, up to 90fps or 1080p
- **[Spectrum analyser](#spectrum)** that names the DJI, HDZero and Wi-Fi signals around you
- **[Diversity](#diversity)** using both of the adapter's antennas
- **[Recording](#recording)** to MP4 clips
- **[Goggles mode](#goggles-mode)** for goggles that hold a phone
- **[On a computer](#on-a-computer)** too, with the same decoders and settings

## What you need

- A USB 3 Wi-Fi adapter with the Realtek RTL8812BU chip.
- One of these to plug it into:
  - A phone with Android 10 or later and a USB-C port, best one that does USB 3. You also need a USB 3 OTG adapter or
    cable between the two.
  - A computer with a USB 3 port and Windows 10 or 11, macOS 13 or later, or a recent Linux.

Colour and HDZero need USB 3 all the way. Where the phone, port, adapter or cable only does USB 2, the app shows analog in
black and white, and says "USB 2.0" in red beside the full-screen picture.

The app accepts any wifi adapter that reports Realtek's own USB ID for the chip (`0bda:b812`), as most generic
adapters do, or one of TP-Link's Archer T4U, T3U, T3U Plus and T5U Plus, BUFFALO's WI-U3-866DHP, or ASUS's USB-AC58.
The T5U Plus is untested so far, the BUFFALO has only been tried with kepyur, and the ASUS only with analog on Windows:
reports are welcome.

I'd recommend the TP-Link Archer T4U or T3U plus if possible since its antennas are connected via ufl connectors so the antennas
can be upgraded fairly easily.

## Install

### Android

Download [`fpvdroid.apk`](https://github.com/Auburn/fpvDROID/releases/latest/download/fpvdroid.apk) from the
[latest release](https://github.com/Auburn/fpvDROID/releases/latest) and open it on the phone. Newer releases
install over it and keep your settings; the app tells you when there is one.

If Android refuses to install it, the phone probably has a version from before 0.1.0, or one you built yourself.
Uninstall that first (its settings go with it).

To try changes before they are released, get `fpvdroid-main.apk` from the
[main pre-release](https://github.com/Auburn/fpvDROID/releases/tag/main-latest). You can swap between it and the
releases without losing your settings.

### Windows, Linux and macOS

| Your computer | Download |
|---|---|
| Windows 10 or 11 | [Installer](https://github.com/Auburn/fpvDROID/releases/latest/download/fpvdroid-windows-x64-setup.exe), or a [zip](https://github.com/Auburn/fpvDROID/releases/latest/download/fpvdroid-windows-x64.zip) to unpack anywhere |
| macOS 13 or later, Apple or Intel chip | [Disk image](https://github.com/Auburn/fpvDROID/releases/latest/download/fpvdroid-macos-universal.dmg) |
| Ubuntu 24.04, Debian 13, or later | [.deb package](https://github.com/Auburn/fpvDROID/releases/latest/download/fpvdroid-linux-x64.deb) |
| Another recent Linux (glibc 2.38 or newer) | [.tar.gz](https://github.com/Auburn/fpvDROID/releases/latest/download/fpvdroid-linux-x64.tar.gz) |

The Windows and Linux ones are for 64-bit Intel and AMD processors.

The programs are not signed, so Windows and macOS warn you the first time. On Windows, click **More info**, then **Run
anyway**. On a Mac, try to open it once, then press **Open Anyway** in **System Settings → Privacy & Security**.

On Windows and Linux, fpvDROID sets the adapter up for you. After that **it no longer works as a Wi-Fi adapter**, and neither
does any other of the same kind, until you press **Give back** at the foot of the Channel tab. A Mac needs no set-up.

This is an early version. So far it has been tried with an adapter on one Windows PC and one MacBook, and not yet on Linux.
Reports are welcome, good ones too. [fpvDROID on a computer](docs/desktop.md) has the steps for each system in full.

## Watching

1. Plug in the adapter and open fpvDROID. When Android asks whether the app may use the adapter,
   allow it.
2. Give it a few seconds to switch the adapter to USB 3 and start the radio. The line at the top of the menu says
   what is going on.
3. On the Channel tab, pick a band and a channel, or press Scan to look for video on every channel. For an HDZero
   VTX, switch from Analog to HDZero first (a scan finds HDZero by itself).
4. On a phone, tap the small picture at the bottom left to fill the screen with it.

To get the menu back, press Back, or tap the picture and then the MENU button. The app remembers your channel for
next time.

![The picture full screen, with the signal figures beside it and the record button at the top right](https://github.com/user-attachments/assets/2966efba-6584-4dce-9a11-4247a0cebcf2)

In full screen, the black bars beside the picture show the channel, each antenna's signal, how much of the picture is
getting through, and the phone's battery and temperature. A figure turns amber when it is low and red when it is bad.
The [guide](docs/guide.md#full-screen-figures) explains each one.

### On a computer

![The desktop window, with the Channel tab beside the live picture](https://github.com/user-attachments/assets/6fa9bf43-2a16-40e4-b7b5-d669270c6b1d)

The tabs and settings are the same as on a phone, with the menu beside the picture. The video keeps playing while you use
the menu or work in another window.

- Double click the picture for full screen, which is also the best way to low latency. Esc brings you back.
- Type a channel to tune to it: `R` `4`.
- Ctrl+R (Cmd+R on a Mac) starts and stops recording.

There is no goggles mode on a computer, and clips have no sound. The [other keys](docs/desktop.md#watching) are in the
desktop guide.

## Features

This is the short tour. The [guide](docs/guide.md) goes through the settings in detail.

### Low latency

The picture is drawn in strips as it is decoded, straight to the screen where the phone or computer allows it. A
phone's screen is also held at its fastest refresh rate. None of the analog picture filters below adds any delay.

### Analog

All the usual bands are there: Raceband, Fatshark, Boscam A, B and E, and Lowband. The decoder keeps hold of the
picture when the signal is too weak for its sync pulses to be found, and cleans it up as it goes:

- **Weak signal recovery** brings shapes back out of the static.
- **Hide static rows** covers rows destroyed by interference with the previous frame.
- **Noise filter** reduces colour speckle and grain.
- **Comb filter** gives a sharper picture, with no rainbow fringes on the OSD and fine detail.
- **Smooth lines** gives clean diagonals instead of stair steps.
- **Auto levels** adjusts the black and white points to the camera, for more contrast without clipping.

All of it is on by default. Each one has a switch on the Picture tab.

### HDZero

- Works on Raceband, and on Lowband for a VTX that has it unlocked.
- Shows 720p60, 960x720p60, 540p90, 540p60 and 1080p30. The app works out which one the VTX is using.
- The flight controller's OSD is drawn over the picture, laid out as it is in the HDZero goggles.
- On a weak signal the picture gets more and more speckled instead of freezing, and corrupted blocks are repaired, or
  keep the previous frame's picture, instead of flashing.

The HDZero decoder needs a fast phone or computer. The app says so if yours can't keep up.

### Spectrum

![The Spectrum tab during a sweep, with a DJI signal, an analog one and two Wi-Fi networks](https://github.com/user-attachments/assets/1b2b7eec-6d0b-49d4-98ee-98bcafeaccd2)

See what is in the air before you pick a channel. The Spectrum tab sweeps the whole band about every two seconds,
lights up the channels in use, and names the DJI, HDZero and other digital signals it finds. Tap an analog or HDZero
signal to watch it.

It also marks 5 GHz Wi-Fi networks, the most common thing in the way at 5.8 GHz, and says whether each is in use or
idle. You can switch the channel marks to DJI's (V1/V2, O3, O4) or HDZero's. Walksnail Avatar uses the DJI V1/V2
channels.

### Diversity

The app uses both of the adapter's antennas. **Combine**, the default, adds them together, so a fade on one is covered
by the other. **Best** switches to whichever antenna is cleaner at the moment, for less processing.

### Recording

Tap the red dot at the top right of the full screen picture to start recording, and tap it again to save the clip. It
works for analog and HDZero, and the clips are MP4s in **Movies/fpvDROID**, so they show up in the phone's gallery. On a
computer they are in **fpvDROID** in your videos folder (Movies on a Mac).

On the DVR tab you can:

- Turn on **Auto-record**, which starts a clip when the signal locks and saves it once the signal is lost for
  10 seconds.
- Pick the quality, or set your own bitrate.
- Leave the OSD out of HDZero clips.
- On a phone, record the microphone with the picture. It is off, and asks for no permission, until you turn it on.
- Limit how much space the clips take. The oldest are deleted to make room for new ones.

### Goggles mode

![Goggles mode: the picture twice, side by side](https://github.com/user-attachments/assets/693b3f95-74e2-46d6-b0f8-97b0ee442be6)

Two pictures side by side, one for each eye in goggles that hold a phone. Sliders for size, eye spacing and
horizontal and vertical offset line the two pictures up with the lenses.

Without goggles, the View tab has 4:3 and 16:9 for analog cameras, and can fit, stretch or crop the picture to the
screen.

## When something goes wrong

The line at the top of the menu says what the adapter is doing, and what to do if it needs your help. Most hiccups the
app sorts out by itself: if the radio stops, it is started again on the channel it was on.

These are for phones. There is [a list for computers](docs/desktop.md#when-something-goes-wrong) too.

- **It says USB 2.0, or that HDZero needs USB 3.** Unplug the adapter and plug it back in. If that doesn't help, try
  another USB 3 OTG adapter or cable, with no hub. Some phones only have USB 2.
- **It says the USB 2 link is too slow for video.** The phone, OTG adapter, cable or hub can't carry the adapter's data. Try
  another OTG adapter or cable, with no hub. If it says so again, you need a phone with USB 3.
- **The adapter disappears after the switch to USB 3.** Install the phone's latest system update. That fixed it on a
  Pixel 8. If it still happens, unplug the adapter and plug it back in: it then runs on USB 2, with analog in black and
  white. To keep it there, set **Signal → USB mode** to USB 2.
- **The USB link keeps freezing.** Some phones do this every few seconds to minutes. The app gets it going again, but
  another phone or adapter may do better. So may a USB 3 hub in between: on one Galaxy S9+ it ended nearly all of it, at a
  sample rate of 20.
- **Any other trouble with the USB link.** Run **Signal → Developer options → USB check**. It says what to try, and saves a
  report with the logs in it. Attach that when you ask for help.
- **The phone can't keep up.** The app names the settings to turn off.

If you are still stuck, ask on [Discord](https://discord.gg/3shCmk8Fq2) or
[open an issue](https://github.com/Auburn/fpvDROID/issues). It helps to attach the app's logs: **Signal → Developer
options → Logs** saves them to **Download/fpvDROID**, or on a computer to **fpvDROID** in your downloads folder.

## What changed since kepyur

fpvDROID is a fork of [kepyur](https://github.com/gilankpam/kepyur). At the time of the fork, kepyur's Android app
scanned the band, listed the transmitters it found and showed the one you tapped. fpvDROID builds on its radio and
decoder and adds:

- Handles errors in the USB 3 link on some phones, which locks up the feed. Certain phones go from unusable to working.
- Improved decoder: vastly improved image quality and sync lock through low signal strength.
- A faster decoder: its filters were reworked for about 40 % less processor time on a phone, helps slower
  phones keep up with decoding.
- Lower latency.
- A tabbed menu in place of the transmitter list. Any band and channel can be picked directly, scanning
  is optional, and the channel is remembered.
- Recording, the Spectrum tab, two-antenna diversity and goggles mode.
- An app for Windows, Linux and macOS.
- For HDZero, which kepyur added after the fork and fpvDROID ported back: the 1080p30 and 540p90 crop modes, Lowband,
  and the aspect ratio of the VTX's camera.

kepyur has since taken fpvDROID's analog decoder and its low-latency drawing, so both apps now have those.

## Credits

- [kepyur](https://github.com/gilankpam/kepyur) is the app fpvDROID is forked from.
- [hdzero-goggle](https://github.com/hd-zero/hdzero-goggle) is the source of the OSD font (MIT:
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)) and of the OSD's layout.
- [waybeam-sdr](https://github.com/snokvist/waybeam-sdr) (formerly wifi-sdr) and
  [devourer](https://github.com/OpenIPC/devourer) make the adapter deliver raw radio samples.

## Building

[docs/development.md](docs/development.md) has the build steps, the phone and desktop test tools, and how everything
works inside. The app for computers is built as [docs/desktop.md](docs/desktop.md#building) says.

License: GPL-2.0 (wifi-sdr is GPL-2.0-only).
