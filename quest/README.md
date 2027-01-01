# fpvDROID for Meta Quest

Plug a [supported RTL8812BU adapter](../README.md#what-you-need) into the headset and use it to watch your
5.8 GHz FPV feed. The picture sits in a window you can move and resize. Turn on **Passthrough** if you want
to see your radio and the room around the picture.

This port is experimental. We've flown analog NTSC on a Quest 2. The app also supports PAL, HDZero,
Quest 3 and Quest 3S, but those still need testing on hardware.

## Watching

Open **fpvDROID XR** and allow USB access when the headset asks. Pick your band and channel or use **Scan**.
Choose **Watch** to hide the menu. The [fpvDROID guide](../docs/guide.md) covers the receiver and picture
settings shared with the phone app.

- To get the menu back, point at the picture with your thumb and index finger apart. When you see the laser
  and the pinch hint, pinch once. You can also reach out and tap the picture.
- To move the window, pinch the handle underneath it. You can grab it with the laser or with your fingertips.
  Let go where you want it. A pinch on the picture itself leaves the window in place.
- **Screen** changes the size of the window. **Refresh** lists the rates the headset offers.

### If the menu opens while you're holding the radio

Open **Settings → Hand tracking**. Choose the hand you point with (right by default), then set the
laser to come on only when you lift that hand off the radio.

1. Under **Calibration**, choose **Start**. You have five seconds to put your hand back on the sticks.
2. Hold it there for a second, then choose **Apply** to save the suggested height. Leaving the page
   discards the suggestion.
3. Turn on **Show height plane** to check it. The grid goes from amber to mint as you lift your palm
   through it. Grey means the headset has lost track of your palm. The grid only appears on this page.

The defaults are 35 cm below the headset and 150 ms of aiming with an open hand. Once the laser comes on,
your palm can drop another 5 cm before it goes off. You can adjust all three.

**Filter scope** defaults to **Fullscreen only**. Choose **Always** to include menus, or **Off** to
disable the filter. Touch and controllers work at any height.

### Vsync and frame pacing

On analog video, **Vsync** decides when to show each field. Leave it on for a complete field at a time.
Turn it off to see new lines as they arrive. This can show part of the next field sooner, at the cost of
a visible seam in motion.

If you notice a regular stutter on NTSC, try **120 Hz** with **Vsync** on, then enable **Frame pacing**
under **Settings → Picture**. That's the only combination where frame pacing takes effect. It can
smooth out the motion at the cost of showing some fields one refresh later.

### Recording

The DVR records the receiver picture. After three seconds the timer shrinks to a red dot in the top right.
Open **Settings → DVR** to check the elapsed time. A warning can cover the brief save notice in fullscreen.

With **Auto-record** on, the DVR stops after ten seconds without a live picture or in analog search.
This applies even if you started the clip yourself. You may still see snow during that time. The decoder
can also keep following a weak signal for up to five seconds before it goes back to searching.
Turn off **Auto-record** if you want to keep recording through a longer outage.

### If you only get black and white

Check the USB connection first. On USB 2 you get monochrome analog at 5 MS/s. Colour and HDZero need USB 3.
**Settings → Signal → Sample rate** sets the analog rate on USB 3.

Changes to **USB mode** take effect when you reconnect the adapter. **Auto** tries USB 3 first. If the
adapter disappears during the switch and times out, the next attempt can use USB 2. Once USB 3 has worked,
it takes two such timeouts to fall back. In a normal release build, **Retry** takes the place of **Scan**
when there's no receiver.

## Building the Quest APK

The Quest app is an Android app with its own Gradle project. Gradle runs CMake to compile the C++
code and packages it with the Kotlin code and resources in one APK. You don't need to build the phone app.

### What you need on your computer

On Windows we used JDK 17, Gradle 8.11.1, Android SDK Platform 35, Build Tools 35.0.1, NDK 28.2.13676358
and CMake 3.31.6. Set `ANDROID_HOME` to the SDK directory and put Git and Gradle on your path. Gradle
fetches the OpenXR loader from Maven.

Windows uses the adapter firmware already assembled in this repository. Other hosts need `xxd` and the
MIPS tools `as`, `ld` and `objcopy`. If their prefix differs from `mipsel-linux-gnu-`, set
`FPVDROID_MIPS_PREFIX`. The [Nix shell](../shell.nix) sets it for you.

### Build and install

Run these commands from the repository root. The first two fetch the receiver code. The last one
builds the debug APK, runs the Android unit tests and checks the code with Android Lint.

```sh
git submodule update --init third_party/libusb third_party/wifi-sdr
git -C third_party/wifi-sdr submodule update --init external/devourer
gradle -p quest/android assembleDebug testDebugUnitTest lintDebug
```

With the headset connected and USB debugging authorised, install the debug APK with ADB.

```sh
adb install -r quest/android/app/build/outputs/apk/debug/app-debug.apk
```

To build just the APK, use either of these commands.

| Command | APK |
| --- | --- |
| `gradle -p quest/android assembleDebug` | `quest/android/app/build/outputs/apk/debug/app-debug.apk` |
| `gradle -p quest/android assembleRelease` | `quest/android/app/build/outputs/apk/release/app-release.apk` |

Both builds install as **fpvDROID XR** (`com.fpvdroid.app.quest`, arm64-v8a). For release signing, set
`FPVDROID_KEYSTORE` and `FPVDROID_KEYSTORE_PASSWORD` as for the phone app. Without a keystore the build
uses the local debug key. R8 removes unused code and resources. [quest.pro](android/app/quest.pro) keeps
the callbacks OpenXR looks up by name.

## Developer tools

Debug builds have a moving test picture you can use without a receiver.
**Signal → Developer options** has the USB check, IQ capture and manual log export. On USB 3 the check runs for a minute each at
40 and 20 MS/s. Stay on the page until it finishes. On USB 2 it saves a report without running either test.

To include those tools in a release build, use `gradle -p quest/android assembleRelease -PquestTools=true`.
Automatic receiver logging stays off.

With a signal locked, **Signal** can show picture delay in either build. It measures from the estimated
sample time at the adapter until `eglSwapBuffers` returns. The headset still has to display the picture.
Measuring glass-to-glass latency takes a separate optical test.

<details>
<summary>How to read a timing trace</summary>

Build with `gradle -p quest/android assembleDebug -PquestTiming=true`. Install the debug APK, run
the viewer and pull the trace with ADB. Release builds never write these traces.

```sh
adb exec-out run-as com.fpvdroid.app.quest cat files/quest-trace.csv
```

A worker drains bounded queues into the app's private files. At 64 MiB the current file becomes
`files/quest-trace.previous.csv`. Check the dates if you've updated the app, as old traces can survive
an update. The trace contains no audio or video.

| Format 2 record | What it tells you |
| --- | --- |
| T | Pairs monotonic nanoseconds with wall-clock milliseconds. |
| B | Rows received and the first and last sample times. |
| Q | A submission, keyed by its first B timestamp. The optional 13th numeric field is the B key of an extra strip picked up during upload, or zero. |
| G | EGL timestamps reported later, matched to Q by swap completion time. |
| X | OpenXR layers, menu and passthrough state. |
| D | A queue overflowed. |

The later of rendering completion and latch gives an estimate of when the picture was ready for the
compositor. The row ranges tell you what the decoder delivered. They can't tell you which lines it lost
internally.

</details>

## What the Quest app shares with fpvDROID

The Quest uses the same receiver and video decoders as the other ports. Once the decoder has a picture,
the Quest code draws it in a window in front of you. OpenXR handles the headset, hand tracking and
passthrough.

If you're looking through the source, the two directories under `quest/` are parts of the same app.

- **`quest/android/`** contains the Kotlin code for the menus, settings, USB connection and recording
  controls. The [Gradle file](android/app/build.gradle.kts) also pulls in selected code, icons, adapter
  IDs and on-screen display assets from the phone app, along with some of its tests.
- **`quest/native/`** contains the C++ code for OpenXR, video display and the encoder input, plus the
  interface between Kotlin and C++. The [CMake file](native/CMakeLists.txt) links that code with
  fpvDROID's radio, analog and HDZero decoders and USB support. It uses the same receiver patches and
  firmware as the other ports.

The phone and desktop apps build without the `quest/` directory.

<details>
<summary>Getting the picture from the decoder to the screen</summary>

The analog decoder can deinterlace a field a strip at a time. [FieldDelivery](native/render/field_delivery.h)
takes the Vsync setting at the start of each field. With Vsync on, it keeps the timing information from
each strip and posts the finished field. With Vsync off, it posts each strip. During automatic channel
selection the radio uses the selected strip setting until it identifies the source. HDZero has its own path.

The screen copies the rows it needs before the callback returns, when the decoder is free to reuse them.
The DVR gets its pictures through the shared radio's picture keeper. The Quest viewer disables the radio's
optional two-field concealment. The torn-line setting still works independently.

At 120 Hz with Vsync off, an NTSC strip can arrive during the previous upload.
The renderer checks once for an adjacent strip whose midpoint last changed two successful strip submissions
ago. It takes the strip only if the lock is free, without waiting for another refresh. It skips this check
after long uploads, on incomplete pictures or stream changes, and when a pending DVR copy would conflict.
Whole fields, PAL, HDZero and other refresh rates bypass it.

If the first thing the receiver does after opening is watch a channel, the viewer accepts pictures
immediately. This shortcut only applies if you haven’t scanned or swept the spectrum first. On a channel change the viewer ignores
pictures for 120 ms to let the previous channel drain. Reapplying signal settings on the same channel
skips that wait. While the analog decoder coasts through a dropout it doesn't separately report whether
the signal still supports the timing grid.

</details>

## Testing

### C++ tests

You can run these tests on your computer without a headset. They're separate from the APK build.
Run the commands from the repository root. On Windows add
`-G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++` to the first command.

```sh
cmake -S quest/native/tests -B build/quest-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build/quest-tests --config Release
ctest --test-dir build/quest-tests -C Release --output-on-failure
```

`field_delivery_test` uses the repository's signal generator to compare pixels and timestamps on moving
NTSC and PAL pictures. It switches Vsync both ways, interrupts a field, supplies a final strip without
timing and checks digital delivery and DVR copies during strip pickup.

If CMake finds the OpenXR headers it also builds `quest_input_test`. Set `OPENXR_INCLUDE_DIR` to the
directory containing `openxr/openxr.h` if needed. The test simulates tracking loss, pinch release, touch
and failed controller queries. It runs without an OpenXR runtime.

To run these tests on a headset, configure the same project with the NDK toolchain,
`ANDROID_ABI=arm64-v8a`, `ANDROID_PLATFORM=android-29` and `ANDROID_STL=c++_static`. Run the resulting
executables on the device.

### On the headset

Check USB reconnection, scanning and channel changes. After a sustained signal loss,
check that Auto-record stops and starts again when the picture returns. At 120 Hz, try frame pacing
and progressive updates with passthrough on and off.
