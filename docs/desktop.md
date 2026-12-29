# fpvDROID on a computer

fpvDROID for Windows, Linux and macOS: the Android app's radio, decoders and settings in a window, with the same adapters.
What the settings do is in the [guide](guide.md). This page has what is different on a computer, how to build it, and what
has been tested so far, which is little: [What has been tested](#what-has-been-tested).

- [What you need](#what-you-need)
- [Windows](#windows)
- [Linux](#linux)
- [macOS](#macos)
- [Watching](#watching)
- [Full screen and latency](#full-screen-and-latency)
- [Recording](#recording)
- [When something goes wrong](#when-something-goes-wrong)
- [Building](#building)
- [How it is put together](#how-it-is-put-together)
- [Packages and releases](#packages-and-releases)
- [What has been tested](#what-has-been-tested)

## What you need

- An adapter the [readme](../README.md#what-you-need) names, with the RTL8812BU chip.
- A USB 3 port, best one on the computer itself, with no hub. The adapter sends up to 320 MB a second, so give it a port
  whose neighbours are not busy. On USB 2 there is analog in black and white, and no HDZero.
- Windows 10 or 11 (64-bit, Intel or AMD), a Linux with glibc 2.38 or newer (Ubuntu 24.04, Debian 13, Fedora 39, or later),
  or a Mac with macOS 13 or later, with an Apple chip or an Intel one.

The packages are on the [releases page](https://github.com/Auburn/fpvDROID/releases/latest) beside the APK, from 1.3.1 on. The
[main pre-release](https://github.com/Auburn/fpvDROID/releases/tag/main-latest) has those of the newest changes, some
minutes after each. There their names begin with `fpvdroid-main-` (`fpvdroid-main-linux-x64.deb`): use those in the steps
below.

## Windows

1. Download `fpvdroid-windows-x64-setup.exe` and open it. It installs for you alone and needs no administrator.
   `fpvdroid-windows-x64.zip` is the same without an installer: unpack it anywhere and start `fpvdroid.exe`. Keep
   `fpvdroid_driver.exe` beside it.
2. The programs are not signed, so Windows says "Windows protected your PC" the first time. Click **More info**, then **Run
   anyway**. On a PC with Smart App Control on there is no such button, and fpvDROID can't run there.
3. Leave **Set up my adapter for fpvDROID** ticked in the installer, and allow it when Windows asks. The adapter need not be
   plugged in for that.

If you unticked it, said no to Windows, or have the zip: plug the adapter in and start fpvDROID. Windows takes it for a Wi-Fi
adapter, so fpvDROID says **Driver needed**. Press **Install driver**, and allow it when Windows asks.

### What the driver step does

It gives the adapter WinUSB, a driver that is part of Windows and lets a program use a USB device by itself. From then on
the adapter is **no Wi-Fi adapter any more**, in no USB port of this PC. The same goes for every other adapter of its kind
(the same USB ID). If the PC is on a network through one of them, nothing is changed and fpvDROID says so.

Windows only takes a driver package that is signed. fpvDROID makes a certificate for that on your PC, signs the package with
it, and removes it from the PC's trusted ones again when the driver is in.

### Using the adapter for Wi-Fi again

Any one of these removes fpvDROID's driver again, with the adapter plugged in or not:

- In the Start menu, **Give the adapter back to Wi-Fi (fpvDROID)**. Close fpvDROID first.
- In fpvDROID, **Give back** at the foot of the Channel tab.
- Uninstalling fpvDROID, which asks. If you say no there, the driver stays.

Windows asks for your permission each time. With the zip there is only the second way: use it before you delete the folder.

If you used Zadig or Play RX with the adapter before, their driver is still on the PC, and the adapter may get that one.
fpvDROID says so. If the adapter then doesn't work for Wi-Fi, give it back once more while it is plugged in.

The set-up and its undoing can be done by hand as well, in a terminal opened as administrator, in fpvDROID's folder (the
installer's is `%LOCALAPPDATA%\Programs\fpvDROID`):

```
fpvdroid_driver install
fpvdroid_driver remove
fpvdroid_driver status
```

## Linux

On Ubuntu, Debian and their relatives, install `fpvdroid-linux-x64.deb`:

```sh
sudo apt install ./fpvdroid-linux-x64.deb
```

It sets the adapter up as it is installed. Removing the package undoes that.

Elsewhere, unpack `fpvdroid-linux-x64.tar.gz` anywhere and start `bin/fpvdroid`. When it finds the adapter it says **Set-up
needed**. Press **Add rule** and give your password. Without a desktop that can ask for it, in a terminal in the unpacked
folder:

```sh
sudo lib/fpvdroid/fpvdroid-setup-adapter install    # remove: undoes it. status: what there is now
```

The set-up is two files: a udev rule that lets whoever sits at the computer open the adapter
(`/etc/udev/rules.d/70-fpvdroid.rules`), and a list that keeps the kernel's RTL8812BU Wi-Fi drivers from taking it
(`/etc/modprobe.d/fpvdroid.conf`). The adapter is **no Wi-Fi adapter any more** until you press **Give back** at
the foot of the Channel tab. Those drivers go by the chip, so the same goes for every other Wi-Fi stick that has
it, also one fpvDROID can't use. If the computer is on a network through one of them, nothing is changed and the set-up says
so.

Recording needs the `ffmpeg` program. The .deb brings it along; elsewhere install the package of that name.

## macOS

1. Open `fpvdroid-macos-universal.dmg` and drag fpvDROID to Applications.
2. It is not signed by a developer Apple knows, so macOS won't open it at first. Try once, then go to **System Settings →
   Privacy & Security** and press **Open Anyway**.

The adapter needs no driver and no set-up.

## Watching

Give the adapter a few seconds to go over to USB 3 and start. The line at the top of the menu says what it is doing. Then
pick a band and a channel on the Channel tab, or press Scan.

The menu is beside the picture, and hiding it gives the picture the whole window. The live picture goes on while you use
the menu, move the window or work in another one. Only a scan or a sweep pauses it: on a computer the Spectrum tab sweeps
when you press **Sweep**, not as soon as you open it.

| Key | What it does |
|---|---|
| F11, or a double click on the picture | Full screen, and back |
| Esc | Leaves full screen, or shows the menu |
| M | Shows or hides the menu |
| Ctrl+1 to Ctrl+6 | Goes to a tab of the menu |
| A letter and a number: R 4 | Tunes to that channel |
| Ctrl+R | Starts or stops recording |
| I | More or fewer figures beside the picture |

On a Mac it is Cmd in place of Ctrl, and Ctrl+Cmd+F for full screen: F11 is the system's own there.

`fpvdroid --channel R4 --fullscreen` starts with that channel in full screen; `fpvdroid --help` lists the rest.

The figures over the picture show while the menu is hidden, in a window too: **View → Info beside the picture**, which the
guide calls Fullscreen Info. There are no goggles mode, microphone or battery figures on a computer.

## Full screen and latency

As on a phone, the picture is drawn in strips as it is decoded, and with **Vsync** off (Picture tab) each goes to the
monitor at once. How long it then takes to be seen depends on whether the system lets it through:

- **Direct**: the picture goes straight to the monitor.
- **Through the desktop**: the system first puts the window together with all the others (its compositor does that), which
  takes one or two refreshes of the monitor.

**Picture path** on the Signal tab says which it is now. Full screen is the best way to a direct path. On the PC it was tried
on, Windows gave one to a window as well. GNOME on Linux always draws through the desktop. If full screen is not direct,
close what lies over the picture: an overlay, a screen recorder, a notification.

What it costs, on one Windows PC with simulated reception: from a strip being ready to when Windows expected it on the
screen, about 2.3 ms on the direct path of a 240 Hz monitor, and about 19.5 ms through the desktop on a 60 Hz one. Those are
Windows' own figures. On a MacBook Pro (M1 Pro, its own 120 Hz screen) with a real analog picture, from a line's samples to
when macOS says it was on the screen: 5 to 8 ms in full screen, 17 to 19 ms in a window. Later that day full screen took 17 to
21 ms too, with HDZero and with a simulated analog picture, most likely because of a notification on the screen. The delay on
the glass has not been measured with a camera, as the phone's has.

A faster refresh rate helps on either path: if your monitor has one, set it in the system's display settings.

## Recording

Press the red dot over the picture, or Ctrl+R. Clips are MP4s, in **fpvDROID** in your videos folder, or where you choose on
the DVR tab. There is no sound.

They are made in H.265 where the graphics card has an encoder for it that works, else in H.264: by the graphics card, or by
the processor where that has none. On Linux the ffmpeg program does it. The DVR tab says which encoder is in use. In H.265 a
clip takes up to a quarter less space for the same picture, but not everything plays it (see
[below](#when-something-goes-wrong)).

If fpvDROID crashes while it records, the clip up to then is kept, and after a power cut as much of it as was on the disk
already. It is among the others once fpvDROID has been started again. On a Mac it is lost.

## When something goes wrong

The line at the top of the menu says what is wrong and what to do about it. Beyond that:

- **USB 2.0 in red, or HDZero needs USB 3.** Unplug the adapter and plug it into another USB 3 port, with no hub or
  extension.
- **The adapter keeps dropping off USB.** Plug it straight into a USB 3 port of the computer, with no hub or extension. A
  USB-C to USB-A adapter can be the cause too: use a USB-A port if the computer has one, else try another such adapter. The
  Wi-Fi adapter is opened again each time it comes back, so the picture may still come.
- **Adapter in use.** Another program has it open: Play RX, a page in a browser, or on Linux a virtual machine. Only one can
  have it at a time. Close that program or page, and the radio starts by itself within a few seconds. fpvDROID names the
  program where the system lets it look: not one that runs as administrator or for another user, and none on a Mac. Of two
  adapters it takes the free one, unless you chose the other under Signal.
- **Blocks are dropped, or it runs at 20 MS/s.** Small hiccups are normal at 40 MS/s on a PC: a few of its 4900 blocks a second
  get lost, a few more while other programs keep the computer busy, and the picture hardly shows it. Only if it is much more
  does Auto go to 20, and the Signal tab says so. Then try another port (those of one computer can differ a lot), and move
  other busy USB devices (a disk, a camera, a second adapter) away from it. Another channel tries 40 again. After a second time
  in a row it stays at 20 until the adapter is plugged in again, best into another port. **Signal → Developer options → USB
  check** tests the link for two minutes and says what to try. To see if another program adds to the drops, close it and run
  the check again.
- **Losing USB data.** The same loss where fpvDROID stays at 40 MS/s, because you chose 40 or because HDZero needs it. Try
  another USB 3 port with no hub, another cable, or for analog a sample rate of 20.
- **The picture stood still for a moment.** If it was the USB link, the last line of the figures on the Signal tab says when,
  and for how long: "USB data stopped for 0.3 s at 14:02:11". If the adapter had to be opened again, which takes a few seconds,
  the status line says so while it lasts, and after that only the log has it. fpvDROID can't tell what caused it, but you may
  know what started on the computer just then. The log has a line for each time.
- **The computer can't keep up.** Here the processor is too slow, not the USB link, and the message says what to turn off, if
  there is something. If another program takes much of a processor that is nearly full, the message names that program and its
  share instead. (Not on a Mac.)
- **Windows: Driver needed comes back.** Press Install driver again. If it stays, send the logs.
- **Windows: the adapter is with WSL or a virtual machine.** While it is passed on to one of those, it is gone for Windows, or
  seems to need a driver. Detach it there first. Don't press Install driver.
- **Windows: the adapter still is no Wi-Fi adapter after Give back.** Unplug it and plug it back in. If that is not
  enough, open Device Manager, right-click the adapter, choose **Uninstall device**, tick the box that removes the driver,
  and plug it in again.
- **Linux: Set-up needed, though the rule is there.** Unplug the adapter and plug it back in. If it still says that Linux
  uses it for Wi-Fi, restart the computer.
- **A clip doesn't play.** It is probably in H.265 (the DVR tab says), which some programs don't know. Windows' own player
  needs the **HEVC Video Extensions** from the Microsoft Store, which many PCs came with. [VLC](https://www.videolan.org/vlc/)
  plays it on every system with nothing added.
- **It doesn't start, or ends by itself.** The log says why:

| System | The log, and `fpvdroid.log.1`, the one before |
|---|---|
| Windows | `%APPDATA%\fpvDROID\fpvdroid.log` (and `fpvdroid.dmp` after a crash) |
| Linux | `~/.config/fpvDROID/fpvdroid.log` |
| macOS | `~/Library/Application Support/fpvDROID/fpvdroid.log` |

Attach it when you ask on [Discord](https://discord.gg/3shCmk8Fq2) or
[open an issue](https://github.com/Auburn/fpvDROID/issues). While the app runs, **Signal → Developer options → Logs** saves it
with the settings to **fpvDROID** in your downloads folder. It never lists what runs on your computer: another program is
named in it only where the screen has named it, in the same sentence.

## Building

Get the sources as [development.md](development.md#build) says; of the submodules only `third_party/wifi-sdr` and its
`external/devourer` are needed. Then, in the repository (on Windows in Git Bash):

```sh
scripts/build-desktop-app.sh            # the app, its tests, and this system's packages, in build/desktop-app
scripts/build-desktop-app.sh build      # ... or one of the three: build, test, package
```

What has to be there:

- **Windows**: Visual Studio 2022 or later, or its Build Tools, with "Desktop development with C++" and "C++ Clang tools for
  Windows" (it brings a CMake and a Ninja too), and Git. For the installer also Inno Setup 6; without it there is the
  zip. `cl` and `clang-cl` can't build the decoders.
- **Linux**: clang, CMake 3.24 or later, Ninja, and on Ubuntu or Debian:

  ```sh
  sudo apt install libegl-dev libgles-dev libwayland-dev libxkbcommon-dev libdecor-0-dev libdbus-1-dev libx11-dev \
    libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev
  ```

- **macOS**: Xcode or its command line tools, CMake and Ninja. The script builds for Apple silicon and Intel at once; with
  `CMAKE_ARGS=-DCMAKE_OSX_ARCHITECTURES=arm64` ahead of it, for one alone in half the time.

By hand it is one line and the build, on Windows in an "x64 Native Tools" prompt with Visual Studio's `VC\Tools\Llvm\x64\bin`
on the path. `--target fpvdroid fpvdroid_driver` leaves the tests out:

```sh
cmake -S desktop -B build/desktop-app -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build/desktop-app
ctest --test-dir build/desktop-app -j 8 --output-on-failure
```

On Linux GCC 13 or later builds it as well: leave the two compiler options out.

The first configure downloads SDL3, Dear ImGui and libusb, each checked against its hash (`desktop/cmake/deps.cmake`). An
SDL3 of 3.4 or later that is installed is used in place of the first. A program for others has to have everything linked in,
which the script sees to and checks.

`fpvdroid_sim`, built along with it, is the app with a recording in place of the adapter: `KP_SIM_FILE` names the recording
(how to make one: `kp_gen`, in [development.md](development.md#desktop-bench)). `FPVDROID_LOG=-` leaves the log in the
terminal, and `FPVDROID_CONFIG` names another folder for the settings (on Linux `XDG_CONFIG_HOME`).

## How it is put together

`desktop/` is a third shell over `native/`, beside `android/` and `web/`: the radio and the decoders are the same sources.
Each folder in it is a library:

- `app/`: the rules, with no window and no drawing: the adapter's life, scan and sweep, when clips are made, the settings, the
  words. The Android app's Kotlin, written again in C++, on a thread of its own.
- `display/`: the picture on the screen. A render thread takes the decoder's strips and presents each as it comes, through
  Direct3D 11, Metal, or OpenGL ES on Wayland and X11. The menu is one more image in the same pass, so nothing lies over the
  window that would cost it the direct path.
- `ui/`: the menu, laid out by Dear ImGui and drawn by the processor into that image.
- `record/`: the DVR, on Media Foundation, AVFoundation or the ffmpeg program. Windows writes no H.265 into an MP4 that
  outlives a crash, so there the app writes the file itself (`clip_fragments.h`).
- `platform/`: what each system does its own way: folders, the log, thread priorities, the adapters on the bus and their
  set-up, which program has the adapter and which the most of the processor. `driver/` is `fpvdroid_driver.exe`, the only part
  that ever has an administrator's rights; `linux/` has the script that does the same there.
- `shell/`: the window, and the radio as the rules see it.

The words are Android's `strings.xml`, with `desktop/res/strings.xml` over it for what a computer says otherwise. The main
thread has the window and the menu and never waits for the radio, for Windows holds it whenever a window is dragged. libusb
is 1.0.30 here (the phones' is 1.0.29), because on Windows the adapter's full rate needs its raw I/O
([patches](../patches/README.md)). On Windows its thread that all from the adapter comes through runs ahead of the others
(`platform/usb_thread.h`): at normal priority a busy PC held up the video and the start of the radio.

On Windows 40 MS/s has 0.2 ms of slack, whatever the app does. Windows keeps five bulk reads on the USB controller, however
many are posted (the app posts 768), and the chip ends every packet, so each read takes one packet and the five make one
block. If Windows takes longer than that to hand on the next reads, a block is lost. On one PC, on a port of its own, 0.35 to 0.9
blocks a second were lost with nothing but the reads running, 1 to 1.8 in the app, and 2 to 3 while other programs kept the
processor busy. At 20 MS/s the five last twice as long, and the reads alone lost none. That is why a computer has its own rule
for leaving 40 MS/s (`LossKeptUpRule` in `native/radio/fallback_policy.h`): a loss that is kept up, not a few blocks. "Losing
USB data" goes by the same rule (`desktop/app/usb_loss.h`).

## Packages and releases

`.github/workflows/desktop-app.yml` builds, tests and packs the app on all three systems, on every pull request and push to
`main`. The packages are at the foot of the run's page, and a picture of the app's window (`window-...`). GitHub does not
always have a Mac free, and then the Mac jobs are cancelled and the run counts as failed. Look at them before a release:
without them it has no Mac package until they have been run again.

The Mac package is universal: one program with the code for Apple silicon and for Intel in it.

A release is made as [development.md](development.md#releases) says. `android.yml` drafts it, and
`.github/workflows/desktop-release.yml` adds the desktop packages to the draft, and to the main pre-release, once both builds of
that commit are done. **Wait for them before you publish the draft**: it takes longer than the APK. Each system's come by
themselves: if one's are missing, its job in the `desktop-app` run of that commit has failed or was cancelled; run it again and
they are added when it ends. A release that is out already gets those it lacks, and none it has is replaced.

The version is the Android app's `versionName`. Nothing is signed on Windows. For a Mac, `desktop/mac/bundle.sh` signs and
notarises with a Developer ID, which the project does not have. The icons are made from the Android app's drawing by
`desktop/mac/icon.py`.

After a crash the log names places in the program: `fpvdroid.exe+0x1234`, on Linux `fpvdroid(+0x1234)`. Which function and
line that is, the program's symbols tell. They are `symbols-...` beside the packages, at the foot of the `desktop-app` run
of the commit the log names as it starts (GitHub keeps them for 90 days), and in `build/desktop-app/symbols` after a build
by the script:

```sh
llvm-symbolizer --obj=fpvdroid.exe --relative-address 0x1234    # Windows, with fpvdroid.pdb beside the program
addr2line -Cfie fpvdroid.debug 0x1234                           # Linux
```

## What has been tested

As of December 2026:

- **Windows**: the picture's whole way, from a simulated receiver to a real window, on one PC (Windows 11, Ryzen 9 7950X, RTX
  3080 Ti, one 240 Hz and one 60 Hz monitor). The recorder with NVIDIA's and AMD's encoders in H.265 and H.264, and
  Microsoft's in H.264. The driver step with a real adapter: set up, set up again, given back to Wi-Fi, set up from the app.
  The radio on that adapter at 40 MS/s, scans included, and a real analog picture (NTSC, a transmitter in the same room): in
  a window and full screen, at 40 and 20 MS/s, and recorded, while other programs kept the processor at 100%. HDZero off the
  air as well (720p60 on R5, a transmitter in the same room): found by each of four scans in about 5 seconds, watched for
  half a minute each in a window and full screen, and recorded. 0.02% of the blocks were lost, and 2 of 3,300 pictures.
  Behind two USB hubs about one opening in 20 still loses the adapter, and is tried again by itself; once open it stayed, and
  lost 0.1% of the blocks, or about 1% with the processor at 100%. On the PC's own port no opening failed. Another program
  that has the adapter, or that keeps the processor busy, was named, but only small test programs were tried. **Not** tested:
  a real picture from far away, PAL off the air, the installer, a laptop, an Intel graphics chip, HDR or variable refresh,
  Play RX or a browser having the adapter, WSL or a virtual machine having it, a link that goes on losing data.
- **Linux**: only under WSL on that PC. It builds, its tests pass, and it draws on WSL's Wayland and X11. **Not** tested: a real
  desktop (GNOME, KDE, Sway), an adapter, the set-up with its password, recording with a native ffmpeg.
- **macOS**: on one MacBook Pro (M1 Pro, macOS 27), from the build folder, the adapter in a port of its own: a real analog
  picture (NTSC, a transmitter in the same room) in a window and full screen, at 40 and 20 MS/s, with no block lost in the
  minute and a half it ran, and recorded with Apple's encoder in H.264. HDZero off the air as well (720p60 on R5, a
  transmitter in the same room): found by a scan in 3 seconds, watched for over three minutes, in a window and full screen,
  with no block lost and no picture dropped, and recorded. Its tests pass there. The Intel half of the package on the same
  Mac, by Rosetta: its tests, and the analog picture at 40 MS/s with no block lost. Recording in H.265 with Apple's encoder:
  from a simulated receiver, analog and HDZero. **Not** tested: that off the air, the app on a Mac with an Intel chip, the
  downloaded .dmg and its **Open Anyway**, an older macOS, a second monitor, a weak HDZero signal, hours of it, a link that
  loses data.

Reports are welcome, good ones too.
