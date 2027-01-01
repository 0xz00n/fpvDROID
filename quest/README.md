# fpvDROID for Meta Quest

This experimental Android app presents the receiver picture in OpenXR. It targets Quest 2, 3 and 3S with arm64-v8a, hand tracking, passthrough, analog and HDZero reception, and DVR. Hardware testing so far covers Quest 2.

In fullscreen, raise your active hand and aim at the picture with your thumb and index finger apart to see the laser and controls hint. Pinch or tap the picture to open the menu. Aim away to hide the hint. To move the window, start a pinch on the handle beneath the picture, either directly or with the laser. Pinches on the picture and controls leave the window in place.

**Settings → Hand tracking** lets you choose your active hand and prevent accidental pinches while holding a radio. Set **Filter scope** to **Fullscreen only** (default), **Always** to include menus, or **Off**. By default, raise your palm to 35 cm below the headset or higher and aim for 150 ms. Once active, your palm can drop another 5 cm before pointing turns off. Adjust all three values here. Direct touch and controllers still work below the threshold.

**Show height plane** previews the threshold on this page only. The grid turns mint at or above the threshold, amber below it and grey when the palm is untracked. To calibrate, select **Start**, rest your active hand on the radio within five seconds and hold still for one second. **Apply** saves the suggested height. Leave the page to discard it.

When the DVR starts recording, the timer appears for three seconds and then becomes a steady red dot in the upper-right corner. Open **Settings → DVR** to see elapsed time. A fullscreen warning can hide the brief save notice after recording stops.

## Build

The Windows build was tested with JDK 17, Gradle 8.11.1, Android SDK Platform 35, Build Tools 35.0.1, NDK 28.2.13676358 and CMake 3.31.6. Set `ANDROID_HOME` to the SDK directory and put Git and Gradle on your path. Gradle fetches the OpenXR loader from Maven.

Windows uses the repository's assembled adapter firmware. Other hosts need `xxd` and three MIPS tools (`as`, `ld` and `objcopy`). The default MIPS prefix is `mipsel-linux-gnu-`. Set `FPVDROID_MIPS_PREFIX` if the tools have a different prefix. The repository's [Nix shell](../shell.nix) sets it for you.

From the repository root, initialize the same receiver sources as the Android app and build the viewer.

```sh
git submodule update --init third_party/libusb third_party/wifi-sdr
git -C third_party/wifi-sdr submodule update --init external/devourer
gradle -p quest/android assembleDebug testDebugUnitTest lintDebug
```

Debug and release both install as **fpvDROID XR** (`com.fpvdroid.app.quest`). The debug output is `quest/android/app/build/outputs/apk/debug/app-debug.apk`. Use `assembleRelease` for `quest/android/app/build/outputs/apk/release/app-release.apk`. Release builds use the Android project's signing environment variables or the local debug key for testing.

## Developer tools

The default release keeps signal readings, USB recovery, recording and all viewing controls. With no receiver connected, the Scan button becomes Retry. R8 removes unused code and resources. [quest.pro](android/app/quest.pro) preserves the callbacks the OpenXR loop looks up by name.

Debug builds include a test pattern when disconnected and a Developer options button under Signal. This opens the USB check, IQ capture and manual log export. To include these tools in a release build, pass `-PquestTools=true` to `assembleRelease`. This leaves automatic receiver logging off. Timing traces require a separate debug flag.

## Integration with fpvDROID

* [Native build](native/CMakeLists.txt) consumes the existing DSP and HDZero libraries, radio source list, receiver patches, firmware selection and USB support. The Android phone target and other platforms have no dependency on the Quest project.
* [Android build](android/app/build.gradle.kts) selects Android helpers, tests, icons, USB device IDs and OSD assets from the phone tree. The Quest activity, panel, hand interaction, OpenXR session, renderer and JNI bridge live here. Some Kotlin, DVR and renderer code still diverges from the phone implementation.
* [Field delivery](native/render/field_delivery.h) lets the analog decoder deinterlace incrementally. With Vsync on, only the finished field is posted. No intermediate pixel pointer survives the callback. With Vsync off, each strip is posted. The mode is latched at the start of a field. HDZero uses its own delivery path. During automatic channel selection the radio uses the user's strip setting until the receiver identifies the source.
* The screen owns a copy of incoming rows because the decoder can reuse them as soon as its callback returns. DVR still uses the shared radio's picture keeper. The Quest path disables the radio's optional two-field concealment. The user's torn-line setting remains separate.

At 120 Hz with Vsync off, a new NTSC strip can arrive during texture upload. The render thread tries once to include an adjacent strip if its midpoint was last updated two successful strip submissions ago. The check uses a nonblocking lock and skips long uploads, incomplete pictures, pending DVR conflicts and stream changes. It takes no extra refresh pulse. Whole fields, PAL, HDZero and other refresh rates bypass this check.

## USB and optional timing

Signal → USB mode applies on reconnect. Auto initially tries USB 3. If the adapter disappears during the switch, Auto allows a USB 2 connection on the next attempt. After a successful SuperSpeed connection it takes two such timeouts to fall back. USB 2 carries monochrome analog video at 5 MS/s. Signal → Sample rate controls the analog rate on USB 3. In builds with developer tools, the USB check tests 40 and 20 MS/s for a minute each on USB 3. On USB 2 it saves a report without running either test. Leaving that page stops the check.

With a locked signal, the Signal page can show picture delay from the adapter's estimated sample time to the return of `eglSwapBuffers`. This works without a trace.

Only debug builds with `-PquestTiming=true` write timing traces. A background worker drains bounded queues to the app's private `files/quest-trace.csv`. At 64 MiB it rotates the file to `files/quest-trace.previous.csv`. Older files can survive an update, so check the timestamps. No video or audio is saved by this diagnostic. Read the trace with `adb exec-out run-as com.fpvdroid.app.quest cat files/quest-trace.csv`.

In format 2 the T records anchor monotonic nanoseconds to wall-clock milliseconds. B records give received row ranges and their first and last sample times. Q records identify submissions by their first B timestamp. An optional thirteenth numeric Q field gives the B key of a single extra strip included during upload, or zero. G records contain delayed EGL timestamps keyed by Q swap completion. X records distinguish the XR layers, menu and passthrough. D signals queue overflow. Delivered ranges do not reveal decoder-internal missing lines. The later of rendering completion and latch estimates compositor readiness. Optical latency requires a separate measurement.

## Native regression tests

The tests use the repository's signal generator and compare moving NTSC and PAL fields, including pixels and timestamps. They also cover a Vsync switch in either direction, an interrupted field, an untimed final strip, digital passthrough and picking up a strip while preserving DVR copies. On Windows use Ninja and Clang by adding `-G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++` to the first command. Run these commands from the repository root.

```sh
cmake -S quest/native/tests -B build/quest-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build/quest-tests --config Release
ctest --test-dir build/quest-tests -C Release --output-on-failure
```

With OpenXR headers available the build also includes `quest_input_test` for tracking loss, pinch release, touch and controller query failures. Set `-DOPENXR_INCLUDE_DIR=<directory containing openxr/openxr.h>` if CMake cannot find the headers. This test uses simulated input and needs no runtime.

For Android, configure that same project with the NDK toolchain, `ANDROID_ABI=arm64-v8a`, `ANDROID_PLATFORM=android-29` and `ANDROID_STL=c++_static`. Run `field_delivery_test` and, when enabled, `quest_input_test` on the device.

## Limitations under evaluation

The decoder can coast through a dropout for up to five seconds. With Auto-record enabled, ten seconds without a live picture feed or in analog search stops the recording, even if static is still visible. This timeout also applies to clips started with the Record button. Turn off Auto-record to disable the timeout.

The decoder does not report an unsupported grid separately during coasting. The viewer accepts video immediately if a watch starts directly after the receiver opens. An intervening scan or spectrum sweep clears that exception. Switching channels uses a 120 ms guard against late pictures from the previous channel. Reapplying signal settings on the same channel skips this guard.

Quest 2 flight comparisons cover analog reception in earlier builds. For a new revision, check sustained loss, recording stop and restart, USB reattachment, scan transitions, frame pacing at 120 Hz and progressive delivery with passthrough on and off. HDZero, Quest 3 and Quest 3S still need hardware verification.
