# fpvDROID for Meta Quest

Plug a [supported RTL8812BU adapter](../README.md#what-you-need) into your Quest to watch a 5.8 GHz FPV feed.
You can move and resize the picture and turn on **Passthrough** to see your radio and the room around you.

We've flown analog NTSC on a Quest 2. This port is experimental. PAL, HDZero, Quest 3 and Quest 3S still
need testing on hardware.

## Installing

Use the **Quest APK**. The phone download (`fpvdroid.apk`) is a separate app.
If you need the Quest APK, [build it first](#building).

On your computer, get [Android SDK Platform Tools](https://developer.android.com/tools/releases/platform-tools)
and add the folder containing `adb` to your path.

1. [Enable Developer Mode](https://developers.meta.com/vr/documentation/android-apps/enable-developer-mode/)
   on the headset. Connect it to your computer with a USB data cable.
2. Run `adb devices` on the computer. Put on the headset and allow USB debugging if prompted.
   Run `adb devices` again and check that the headset shows up as `device`.
3. Install **one** APK. For a downloaded file, run `adb install -r "path/to/your.apk"` using its actual
   path. For a local build, run one of the commands below from the repository root.

**Debug** includes a moving test picture you can try without a receiver.

```sh
adb install -r quest/android/app/build/outputs/apk/debug/app-debug.apk
```

**Release** is the usual choice for flying.

```sh
adb install -r quest/android/app/build/outputs/apk/release/app-release.apk
```

Once ADB reports `Success`, disconnect the USB cable and plug the receiver into the headset. Open
**Library → Unknown Sources → fpvDROID XR**. Allow the app to use the USB receiver when asked.

## Watching

The receiver scans if you haven't saved a channel. Otherwise it goes back to the last channel you used.
Pick **System**, **Band** and **Channel** yourself or select **Scan** to search again.
Choose **Watch full screen** to hide the menu. The [fpvDROID guide](../docs/guide.md) explains the
receiver and picture settings the Quest shares with the phone app.

- **Open the menu again.** Point at the picture with your thumb and index finger apart. When you see
  the laser and the pinch hint, pinch once. You can also tap the picture with your fingertip.
- **Move the window.** Pinch the handle underneath the picture, either with the laser or by reaching out
  to grab it. Let go where you want the window. Use **Recenter** to bring it back in front of you.
- **Change the size or refresh rate.** Use **Screen** to resize the picture and **Refresh** to choose
  one of the rates offered by the headset.

With Touch controllers, use either stick to navigate, **A** to select and **B** to open the menu
or go back. **X** scans, **Y** starts or stops recording, and clicking the right stick recentres the window.

### If the menu opens while you're holding the radio

In **Settings → Hand tracking**, choose your **Active hand** (right by default). To keep the laser off
while that hand rests on the sticks, set the height at which it starts pointing.

1. Under **Calibration**, select **Start**. You have five seconds to put your hand back on the radio.
2. Hold it still for one second. Choose **Apply** to save the suggested height, or leave the page to
   discard it.
3. Turn on **Show height plane** to check the result. The grid changes from amber to mint as you lift
   your palm through it. Grey means the headset has lost track of your palm. The grid only appears on
   this page. If the grid is unavailable, check the palm height reading instead.

By default, aim with an open hand for 150 ms with your palm no more than 35 cm below the headset.
Once the laser comes on, you can lower your palm another 5 cm before it goes off. You can adjust all
three values.

**Filter scope** defaults to **Fullscreen only**. Choose **Always** to include menus, or **Off** to
disable the height filter. It doesn't affect direct touch or controllers.

### Vsync and frame pacing

On analog video, **Vsync** is off by default. You see new lines as they arrive, which can leave a
visible seam in a turn. Turn Vsync on to show a whole field at a time.

If you notice a regular stutter on NTSC, set **Refresh** to **120 Hz**, turn on **Vsync** and try
**Settings → Picture → Frame pacing**. Check that the display actually reads 120 Hz.
With usable timing data from the headset, the app can hold a field for up to 2 ms to smooth out the
cadence. That can put the field on the next refresh.

### Recording

When the receiver shows **LOCKED**, choose **Record** on the quick menu. The DVR saves the video to
`Movies/fpvDROID` on the headset. The menus and your surroundings stay out of the recording.
For audio, turn on **Settings → DVR → Microphone** and allow microphone access before recording.

After three seconds the timer gives way to a red dot in the top right. Open **Settings → DVR** to
check elapsed time, or choose **Stop recording** on the quick menu to finish the clip. A fullscreen
warning can cover the brief save notice.

**Auto-record** starts a clip after a second of stable video lock. It stops after ten seconds without
a live picture or in analog search, even if you still see snow. The decoder can follow a weak signal
for up to five seconds before it starts searching again. The ten-second timeout applies to clips
you start yourself too. Turning off **Auto-record** disables the timeout. Unplugging the receiver,
changing channels or switching picture dimensions can still end a clip.

**Storage limit** defaults to **Keep all**. Confirming a limit can delete older clips immediately,
starting with the oldest.

### If you only get black and white

Check that the adapter, cable and any USB-C converter all support USB 3. USB 2 carries only monochrome
analog video at 5 MS/s. Colour and HDZero need USB 3.

In **Settings → Signal**, **Sample rate** controls the analog rate on USB 3. Changes to **USB mode**
take effect when you reconnect the adapter. **Auto** tries USB 3 first. If the adapter disappears
during the switch and times out, the next attempt can use USB 2. After USB 3 has worked, Auto allows two
timeouts before falling back. If the adapter keeps coming back as USB 2, the app stops asking it
to switch after two requests on that connection. In a standard release build, **Retry** replaces
**Scan** when no receiver is connected.

## Building

Use a checkout that contains `quest/build.sh`. Run the commands below from the repository root.
First fetch the same receiver sources as the [phone app](../docs/development.md#build).

```sh
git submodule update --init third_party/libusb third_party/wifi-sdr
git -C third_party/wifi-sdr submodule update --init external/devourer
```

### With Nix

Run `nix-shell` to enter the repository's [build environment](../shell.nix). Then choose one command.

```sh
quest/build.sh           # debug
quest/build.sh release   # release
```

Each command prints the path to the APK. Gradle runs CMake for the C++ code and packages it with the
Kotlin code and resources. You don't need to build the phone app first.

### Windows and other setups without Nix

On Windows we used JDK 17, Gradle 8.11.1, Android SDK Platform 35, Build Tools 35.0.1, NDK 28.2.13676358
and CMake 3.31.6. Set `ANDROID_HOME` to the SDK directory and put Git and Gradle on your path.

Windows uses the adapter firmware already assembled in the repository. Other hosts need `xxd` and
the MIPS tools `as`, `ld` and `objcopy`. Set `FPVDROID_MIPS_PREFIX` if their prefix differs from
`mipsel-linux-gnu-`.

Run the Gradle command for the APK you want, then follow the [installation steps](#installing).

```sh
gradle -p quest/android assembleDebug
gradle -p quest/android assembleRelease
```

### Signing

Both variants use the same app ID (`com.fpvdroid.app.quest`) and target arm64-v8a. You can have only
one installed at a time. To update in place and keep your settings, sign the new APK with the same key.

For local testing, both variants use the debug key by default. To sign a release with your own key,
set `FPVDROID_KEYSTORE` to the full path of your PKCS12 file and `FPVDROID_KEYSTORE_PASSWORD` to its
password before building. The [Gradle project](android/app/build.gradle.kts) expects the alias
`fpvdroid` and the same password for the key and the store.

## Developer tools

A debug build includes a moving test picture and **Settings → Signal → Developer options**.
From there you can check the USB connection, capture IQ samples and export logs. On USB 3 the check
runs for a minute each at 40 and 20 MS/s. Stay on the page until it finishes. On USB 2 it saves a
report without running either test.

To include these tools in a release build, run `gradle -p quest/android assembleRelease -PquestTools=true`.
Automatic receiver logging stays off.

With a signal locked, **Signal** can show picture delay in either build. It measures from the estimated
sample time at the adapter until `eglSwapBuffers` returns. The headset still has to display the picture.
Measuring glass-to-glass latency takes a separate optical test.

<details>
<summary>How to record and read a timing trace</summary>

Run `gradle -p quest/android assembleDebug -PquestTiming=true` and install the debug APK. Use the
receiver as usual. Reconnect the headset to the computer and save the trace with ADB.

```sh
adb exec-out run-as com.fpvdroid.app.quest cat files/quest-trace.csv > quest-trace.csv
```

Release builds never write traces. A worker drains bounded queues into the app's private files.
When the file reaches 64 MiB, the next batch starts a new file. To retrieve the previous one,
substitute `quest-trace.previous.csv` in both places above. Check the timestamps because old files
can survive an update. The trace contains no audio or video.

| Format 2 record | What it tells you |
| --- | --- |
| T | Pairs monotonic nanoseconds with wall-clock milliseconds. |
| B | Rows received and the first and last sample times. |
| Q | A swap attempt with new video rows, including failed attempts. The second number matches the B batch timestamp. The 13th, when present, identifies an extra batch picked up during upload, or is zero. |
| G | Result of an EGL timestamp query, matched to Q by swap completion time. |
| X | OpenXR layers, menu and passthrough state on frames rendered within two seconds of a successful swap with new video rows. |
| D | A queue overflowed. |

For a compositor readiness estimate, use G records where the query succeeded (eighth number is 1)
and the rendering and latch timestamps (third and fourth numbers) are both positive. Take the later
of the two. The B records show what the decoder delivered, so they can't tell you which lines it
lost internally.

</details>

## What the Quest app shares with fpvDROID

The Quest uses the same radio and video decoders as the other ports. The two directories here
hold different parts of the same app.

- **`quest/android/`** contains the Kotlin code for menus, settings, USB connections and recording
  controls. [Gradle](android/app/build.gradle.kts) also picks up helpers, tests, icons, adapter IDs
  and on-screen display assets from the phone app.
- **`quest/native/`** contains the C++ code for OpenXR, hand tracking, video display and encoder input,
  along with the interface to Kotlin. [CMake](native/CMakeLists.txt) links that code with fpvDROID's
  radio, analog and HDZero decoders and USB support. It reuses the receiver patches and firmware.

The phone and desktop apps build without the `quest/` directory.

<details>
<summary>Getting the picture from the decoder to the screen</summary>

The analog decoder can deinterlace a field a strip at a time. [FieldDelivery](native/render/field_delivery.h)
takes the Vsync setting at the start of the field. With Vsync on it keeps the timestamps from the strips
and posts the finished field. With Vsync off it posts each strip. During a scan the radio uses the
selected strip setting until it identifies the source. HDZero has its own path.

The screen copies the rows it needs before returning control to the decoder, which can then reuse them.
The DVR gets pictures through the shared radio's picture keeper. The Quest viewer disables the radio's
optional two-field concealment. The torn-line setting still works independently.

With Vsync off at 120 Hz, an NTSC strip can arrive during the previous upload. The renderer checks
once for an adjacent strip whose midpoint last changed two successful strip submissions ago. It takes
the strip only if the lock is free, without waiting for another refresh. It skips the check after
long uploads, on incomplete pictures or stream changes, and if a DVR copy would conflict.
Whole fields, PAL, HDZero and other refresh rates bypass this check.

When the receiver opens directly onto a channel, the viewer accepts pictures immediately. Scanning
or sweeping the spectrum first cancels that shortcut. On a channel change the viewer ignores pictures
for 120 ms to let the previous channel drain. Reapplying signal settings on the same channel skips
that wait. During a dropout the decoder can keep following the old line timing without reporting
separately whether the signal still supports it.

</details>

## Testing

Run the Android unit tests and lint from the repository root.

```sh
gradle -p quest/android testDebugUnitTest lintDebug
gradle -p quest/android testReleaseUnitTest lintRelease
```

### C++ tests

These run on your computer with CMake 3.22 or later and a C++20 compiler. On Windows add
`-G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++` to the first command.

```sh
cmake -S quest/native/tests -B build/quest-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build/quest-tests --config Release
ctest --test-dir build/quest-tests -C Release --output-on-failure
```

Check that CTest lists **both tests**. If you only see `field_delivery`, add
`-DOPENXR_INCLUDE_DIR=/path/to/include` to the first command and repeat all three. Use the directory
containing `openxr/openxr.h`. The tests don't need a headset or an OpenXR runtime.

- `field_delivery` compares pixels and timestamps on moving NTSC and PAL pictures. It switches Vsync
  both ways, interrupts a field, supplies an untimed final strip and checks digital delivery and DVR copies.
- `quest_input` simulates tracking loss, pinch release, touch and failed controller queries.

<details>
<summary>Building the C++ tests for the headset</summary>

Use Bash with Ninja on your path and `ANDROID_HOME` set. Replace
`/path/to/include` with your OpenXR include directory.

```sh
cmake -S quest/native/tests -B build/quest-tests-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_HOME/ndk/28.2.13676358/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static \
  -DCMAKE_BUILD_TYPE=Release -DOPENXR_INCLUDE_DIR=/path/to/include
cmake --build build/quest-tests-android
adb push build/quest-tests-android/field_delivery_test build/quest-tests-android/quest_input_test /data/local/tmp/
adb shell /data/local/tmp/field_delivery_test
adb shell /data/local/tmp/quest_input_test
```

</details>

### On the headset

Check USB reconnection, scanning and channel changes. After a sustained signal loss,
check that Auto-record stops and starts again when the picture returns. For NTSC at 120 Hz,
try Vsync on with frame pacing, then Vsync off for progressive updates. Repeat with passthrough
on and off.
