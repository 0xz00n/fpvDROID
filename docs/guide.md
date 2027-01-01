# fpvDROID guide

What the settings do, what the figures on the screen mean, and the finer points of HDZero and recording. The
[readme](../README.md) covers installing the app and getting a picture. For how it all works inside, see
[development.md](development.md).

The app for [Windows, Linux and macOS](desktop.md) has the same tabs and nearly all of these settings. Its own page says
what is different there.

- [Channel tab](#channel-tab)
- [Full screen figures](#full-screen-figures)
- [Spectrum tab](#spectrum-tab)
- [View tab](#view-tab)
- [Picture tab](#picture-tab)
- [Signal tab](#signal-tab)
- [DVR tab](#dvr-tab)
- [HDZero in detail](#hdzero-in-detail)
- [How the app looks after the adapter](#how-the-app-looks-after-the-adapter)
- [New versions](#new-versions)

## Channel tab

A star marks the channels that are best to use, and an orange dot those with Wi-Fi or digital video on them. Under the
channels the app says what is in the way on the one you picked. A channel with neither mark works too: take a starred one if
you have the choice.

- **What others send.** Press Sweep on the Spectrum tab first (on a phone, opening the tab is enough). Channels with Wi-Fi,
  DJI or another digital signal on them then get the dot. An idle Wi-Fi network only costs a channel its star. This is the
  mark that matters most. It is kept for ten minutes after the sweep. Another pilot's analog video gets no mark, as the app
  can't tell it from yours: look for the signal bars that Scan puts on the channels.
- **The receiver's blind spot.** The adapter hears nothing right where it is tuned, and it can only tune in steps of 5 MHz.
  - HDZero: on R2, R7, E1, F1, F2, F4 and L5 it falls in the empty middle of the signal. On the others it takes a little of
    the picture, most of which the app repairs.
  - Analog at sample rate 40: no channel is affected, as the adapter is tuned beside the picture
    ([Signal tab](#signal-tab), Tune beside the channel).
  - Analog at sample rate 20, or with that setting off: it is inside the picture, as stripes at the left edge and ghost
    outlines. It shows least on R1, R3, R6, R8, B1, B2, B6, B7, L1, L4 and L6, and most on R5, B3, B8, L3 and L8, where it
    sits on black. The stars change with the setting, when Auto falls back to 20, and on a USB 2 link.
- **The adapter's own clock.** It leaks a faint signal at every multiple of 40 MHz. For analog that is close to R6, R7, R8,
  F2, F4, F6, F8 and L1 to L3. The app removes it there, so this is only a reason to choose between two channels that are
  otherwise equal. For HDZero it is not removed, and lies inside the signal on R4, R5, R6, R8 and L3 to L5. It costs about
  half of what the blind spot does. In HDZero's Lowband no channel is free of both: L5 comes closest, with only the clock.

## Full screen figures

With the menu closed, the black beside the picture shows how the channel is arriving.

| Where | Figure | What it is |
|---|---|---|
| Left | Channel and frequency | What you are watching |
| Left | ± MHz | How far the VTX is from the channel's frequency, as the radio measures it. On a USB 2 link, **USB 2.0** in red instead |
| Left | Format | NTSC, PAL or the HDZero mode |
| Left | Battery and temperature | The phone's |
| Right | **A** and **B** | Each antenna's signal in dB |
| Right | **Lock** (analog) | The share of the picture's lines in sync |
| Right | **Corrupt** (HDZero) | The share of the picture's blocks that came in corrupt. Needs Hide bad blocks on |
| Right | **USB** | How much of the adapter's stream arrives |
| Right | MS/s | The sample rate. Amber if 40 kept dropping out and it fell back to 20 |
| Right | **CPU** | How busy the app's busiest processing thread is. At 100 % it falls behind and the picture breaks up |
| Right | **Gain** | The adapter's gain, while it is automatic |

Lock, Corrupt and USB cover the past two seconds. A figure that is low turns amber, or red when it is bad.

**View → Fullscreen Info** picks how many are shown: **Full** (the default), **Minimal** (the channel, the battery, the
antennas, and Lock or Corrupt) or **None**.

The record button is at the top right, with the clip's time under it while it records.

If the picture leaves no black at its sides, the figures go in a line in the bar under it. Over a picture that fills
the screen (Stretch, Crop, or enlarged) they go along its bottom edge. Where there is not room for them all, the least
important are left out. They are not shown in goggles mode.

## Spectrum tab

- The sweep covers 5635 to 5955 MHz, or 5340 to 5640 MHz for Lowband, about every two seconds.
- The channels of the chosen band sit under the graph. Those with a signal are lit and listed, and tapping an
  analog or HDZero one watches it.
- The marks can switch from the analog bands to the channels of DJI (V1/V2, O3, O4) or HDZero (its Raceband or
  Lowband). Walksnail Avatar uses the DJI V1/V2 channels.
- DJI, HDZero and other digital signals are recognised and named, whichever channels are marked.
- 5 GHz Wi-Fi networks are marked too, as in use or idle.

## View tab

- **Aspect ratio**: an analog camera's, 4:3 or 16:9 for a widescreen one. HDZero takes the VTX's.
- **Scaling**: fit the whole picture with black bars, stretch it to the screen, or crop it to fill the screen.
- **Fullscreen Info**: how many of the [full screen figures](#full-screen-figures) to show.
- **Goggles**: two pictures side by side, with sliders for size, eye spacing and horizontal and vertical offset to
  line them up with the lenses.

While you drag a slider, the menu steps aside so you can judge the change on the picture.

## Picture tab

These two are about delay, and work for analog and HDZero:

| Setting | What it does | Default |
|---|---|---|
| Max screen Hz | Holds the screen at its fastest refresh rate | On |
| Vsync | Shows only complete pictures. Off, each part of the picture is drawn as soon as it is decoded, straight to the screen on phones whose graphics allow it | Off |

The rest are in two sections. Tap a heading to open or close it.

### Analog

| Setting | What it does | Default |
|---|---|---|
| Comb filter | A sharper picture with no rainbow fringes on text and fine detail | On |
| Smooth lines | A steady picture with clean diagonals instead of stair steps | On |
| Hide static rows | Rows torn by interference, blanked by another transmitter coming on, or lost in a short dropout, show the previous frame, for 1 or 2 frames at most. Off saves processing | 2 frames |
| Auto levels | Adjust the white/black point based on the video feed, increases contrast without clipping | On |
| Noise filter | Reduces colour speckle and grain. Needs the comb filter. Off saves processing | On |
| Weak signal recovery | Brings shapes back out of the static when the signal is weak, a little softer. Off saves processing | On |

None of them adds delay.

The picture is in colour, and drops to black and white when the colour signal is too weak.

Auto levels learns the camera's black and white from the picture, since few cameras keep to the standard's levels.
The darkest and brightest the camera has sent are drawn as black and white. The range only ever widens, so a dull scene
after a bright one is not stretched. It learns from a clean signal only, so noise can't throw it off, and it leaves out
the OSD's text and the flight controller's start-up logo, which are whiter than the camera's picture.

### HDZero

| Setting | What it does | Default |
|---|---|---|
| Show OSD | The flight controller's OSD over an HDZero picture | On |
| Hide bad blocks | Corrupted blocks are repaired to fit the picture around them, or show the previous frame, instead of flashing. Off saves processing | On |

## Signal tab

| Setting | What it does | Default |
|---|---|---|
| SDR sample rate | 40 MS/s hears more of the channel, 20 is easier on the USB link. Auto runs at 40 and switches to 20 if 40 keeps dropping out while there is a picture. Set to 40, it stays at 40 whatever happens | Auto |
| USB mode | What the adapter is asked for each time you plug it in. Auto asks for USB 3, and leaves that out once after the adapter got lost on the way there. USB 3 asks every time. USB 2 never does: for a phone that keeps losing the adapter at USB 3, with analog in black and white and no HDZero. A change takes effect when you next plug the adapter in | Auto |
| Diversity | Combine adds the two antennas together, so a fade on one is covered by the other. Best uses whichever is cleaner at the moment, for less processing | Combine |
| Tune beside the channel | Keeps the adapter's blind spot out of the picture, where it would show as stripes at the left edge and ghost outlines. Needs 40 MS/s | On |
| Blind spot repair | Clears those stripes and outlines on a strong signal, at 20 MS/s or when not tuned beside the channel | On |
| Gain | Automatic keeps it high for a weak signal, and turns it down when a close transmitter overloads the adapter (for analog, only at 20 MS/s or when not tuned beside the channel). Manual holds the gain you set | Auto |

The line of numbers under the settings gives the USB speed, processing load, dropped blocks, restarts and the picture's
delay. `5% over 21 ms` there means that one part of the picture in twenty took longer than 21 ms.

### Developer options

These save things worth sending with a bug report, to **Download/fpvDROID**:

- **USB check**: whether your phone's USB link carries the adapter's data. It takes two minutes, at 40 and then 20 MS/s.
  Turn the VTX on first: some phones drop data only while there is no picture. Keep the app on the screen. It then says how
  many of the seconds had drops and what to try, and saves a report with the logs in it. If the adapter drops off, it waits
  for it to come back. If it does not, the report says so. It also says if the phone, not the link, is too slow. A warm phone
  does worse, so run it right after the trouble showed.
- **Logs**: the app's log and Android's log of it, as one text file.
- **IQ capture**: 2, 5 or 10 seconds of the channel as the adapter sends it, from both antennas, in a .zip with the
  logs. They are big: about 100 to 200 MB a second at 40 MS/s.
- **Repeat captures**: one capture after another until you press Stop. Each starts 2 seconds after the last one is
  saved.
- **Show IQ capture button in fullscreen**: puts the capture's button under the record button too. It is off by default,
  and there is none in goggles mode.

## DVR tab

You can record NTSC and PAL on any analog band, and HDZero in every mode the app shows.

Once the picture locks, tap the red dot at the top right of the full screen picture to start, and tap it again to
save. In goggles mode there is no button, so use Auto-record. Changing channels or starting a scan saves the current
clip. So does a nearly full phone: with less than 300 MB free a clip ends, and no new one starts.

| Setting | What it does | Default |
|---|---|---|
| Auto-record | Starts a clip after one second of stable video, and saves it when the picture has been lost for 10 seconds | Off |
| HDZero: Record OSD | Records the flight controller's OSD in HDZero clips. Off, it is only on the screen. A clip under way keeps what it started with | On |
| Record microphone | Puts what the phone's microphone hears in the clips. Android asks for permission when you turn it on, and not before. It listens only while a clip is recording, and a clip under way keeps what it started with | Off |
| Quality | Low, Balanced, Best or a custom bitrate. The menu shows what each comes to in Mb/s for the feed you are watching | Balanced |
| Keep recordings | The most space the clips may take: 1, 5 or 20 GB, or your own limit. After each clip is saved, the oldest are deleted until the rest fit. The newest is always kept | All |
| Recordings | How many clips there are, their size and length, and the free space on the phone. Open shows the folder | |

With Auto-record on, a dropout of up to 10 seconds stays in the same clip. When you play it, the picture stands still
there (on analog after a few seconds of snow). After a longer one the clip is saved, and the next stable video starts a
new one. To keep one clip going through dropouts of any length, leave Auto-record off and use the record button. If you
stop a clip by hand, Auto-record starts no other until the app tunes to a channel again or the picture has been lost for
10 seconds.

Choosing a limit below what the clips already take asks before deleting anything. Only clips made by this install of
the app are counted or deleted.

### The clips

Clips are MP4s in H.265, or in H.264 where the phone can't do that. An analog OSD is part of the picture, so it is always
recorded. There is no sound unless **Record microphone** is on (the app does not receive the drone's own audio).

If Android takes the microphone permission back (you allowed it "only this time", for example), the app says so when you
open it and turns the switch off. If the microphone fails, the clip is still saved, without the missing sound, and the app
says so. During a phone call, or with Android's microphone switch off, the clip has silence.

| Feed | 4:3 | 16:9 | Frame rate |
|---|---|---|---|
| NTSC | 646 × 484 | 860 × 484 | 60 fps |
| PAL | 768 × 576 | 1024 × 576 | 50 fps |
| HDZero 720p60, 960x720p60 | 960 × 720 | 1280 × 720 | 60 fps |
| HDZero 540p90 and its crop | 720 × 536 | | 90 fps |
| HDZero 540p60 | 720 × 536 | | 60 fps |
| HDZero 1080p30 | | 1920 × 1080 | 30 fps |

Analog clips take the shape set in **View → Aspect ratio** when the recording starts. HDZero clips take the one the VTX
reports.

Some phones' encoders refuse 484 or 536 lines. The app then leaves out a few rows at the top and bottom, for 480 or 528.
The [DVR technical notes](development.md#android-dvr) describe how it picks an encoder.

## HDZero in detail

Switch from Analog to HDZero on the Channel tab, or let a scan find the VTX (its channels are marked "HDZ"). The tab
then shows the two bands HDZero's goggles have: Raceband (R1-R8, E1, F1, F2 and F4) and Lowband (L1-L8, for a VTX with
its low band unlocked).

| VTX mode | Picture |
|---|---|
| 720p60, 960x720p60 | 960 × 720 at 60 fps |
| 540p90 and its crop | 720 × 536 at 90 fps |
| 540p60 (narrow band) | 720 × 536 at 60 fps |
| 1080p30 | 1440 × 1080 at 30 fps |

- The app works out the mode by itself and says it on the status line. 540p60 has been checked only on
  a recording of a real VTX, and 960x720p60 only by what one user's log shows, so reports are welcome.
- 720p30, 720p50 and 1080p24 can't be shown yet. The status line says so if the VTX is in one of them.
- The picture has the shape of the VTX's camera, 4:3 or 16:9, as in the goggles (1080p30 is always 16:9). Over a 4:3
  picture the OSD's characters are narrower than in the goggles, which draw them across their whole 16:9 screen.
- On a weak signal the picture gets more and more speckled until the signal is really gone. Parts that are only noise
  are left out, so the last good picture stays there.
- Diversity works here too: Combine joins the two antennas carrier by carrier, and takes out the noise both hear.
- The decoder is kepyur's. It runs on five threads and needs a fast phone.

## How the app looks after the adapter

The line at the top of the menu says what the adapter is doing. With the menu closed it shows over the picture when
there is something to report.

- The adapter is asked for USB 3 once each time it is plugged in, unless **USB mode** on the Signal tab is set to USB 2.
  If the link stays at USB 2, the app uses that: analog at the full frame rate but in black and white, Scan for analog
  only, and the Spectrum tab. HDZero does not fit through USB 2. On-screen text can lose some of its white, more so on a
  weak signal. The adapter tries for USB 3 again when it is unplugged and plugged back in.
- On some phones the adapter never comes back from the switch to USB 3. The app says so and leaves the switch out the next
  time you plug the adapter in, so it runs on USB 2. If your phone has had the adapter at USB 3 before, it tries once more
  first. The time after that it tries for USB 3 again. To stay on USB 2, set **USB mode** on the Signal tab to USB 2.
- Some phones' USB 2 is too slow for any picture. The app then stops and says how fast the link is, rather than starting
  the radio over and over.
- If the radio does not start, or stops sending data, the app starts it again on the channel it was on.
- Some phones lock up the adapter's USB 3 link every few seconds to minutes. The app frees it, and if it keeps
  happening says that another phone or adapter may do better.
- A frame torn by a restart is not shown. The one before it stays up.
- If the picture goes away while the menu is closed (the adapter unplugged, for one), the menu opens to say why, and
  closes again when the picture is back.
- The app lets go of the adapter as soon as the screen goes off, or after 30 seconds behind another app, and opens it
  again when you return. It powers the adapter's chip down as it lets go, so one left plugged in does not keep drawing
  from the battery.

## New versions

Each time the app starts it asks GitHub whether a newer release is out, and says so over the menu if there is one:

- **Update** downloads it in the phone's browser. Open the download to install it; your settings are kept. On a computer it
  opens that release's page, where you download it.
- **Skip this version** says no more of that one. The next release is told of again.
- The cross closes it until the next start.

It never comes up over the full screen picture, and without a network nothing is said. The question to GitHub is the only
thing the app uses the network for, and nothing about you, the phone or the computer is in it.
