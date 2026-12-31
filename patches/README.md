# Patches to the submodules

Changes to `third_party/wifi-sdr` and its `external/devourer` that are not (yet) upstream. They come from
[Play RX](https://github.com/scerstt/PlayRX) (GPL-2.0, like fpvDROID), a Windows receiver built on kepyur, and from
fpvDROID itself, and are regenerated against the submodule commits this repository pins.

| Patch | Applies in | What it carries |
|---|---|---|
| `wifi-sdr-0001-playrx-stream.patch` | `third_party/wifi-sdr` | Play RX's: `RxSettings::centre` (put the hardware centre beside the pilot, off the chip's DC point; `shift_hz` stays `freq - centre`); the `WSDR_FW_TABLE_OFLD` override, the firmware table offload on by default only on Windows. From [Uncle-Wade's Play RX fork](https://github.com/Uncle-Wade/PlayRX) (its `wifi-sdr-0006`): a bank with a trailer stamp more than 1 s from when it was due is dropped before it can be judged late, and counted apart (`StreamStats::bogus_stamps`) (twice on Windows, bank 8 of a run read 7 minutes late: 2^31 clock ticks, a stamp that is no time; it ended the run, and the receiver gave up); here in gapped mode too, so that its times never reach the picture's delay. **fpvDROID's own** are listed below |
| `devourer-0001-playrx-usb.patch` | `third_party/wifi-sdr/external/devourer` | control reads retried with a back-off; a circuit breaker that fails every control transfer at once after 8 failures in a row (or one NO_DEVICE), instead of minutes of retries on a vanished adapter; on Windows only: synchronous EP0 writes and retried writes. **fpvDROID's:** the 8822B's radio tables wait 100 us at a `0xfe` entry, as the vendor's driver does, not 50 ms, which took 0.3 s of every open; and on Windows the short waits as the 8822B's firmware is loaded last as long as they say (`precise_delay_us`, devourer's own), not 1 to 2 ms each: now and then the firmware does not come up at the first try, and it took 10 s until the second |
| `wifi-sdr-0002-winusb-raw-io.patch` | `third_party/wifi-sdr`, over 0001 | **fpvDROID's**, for the [desktop app](../docs/desktop.md) on Windows: the stream's reads go straight to the USB driver (WinUSB's raw I/O, `InOrderReader::raw_io`, set at every start). Without it WinUSB hands on the reads that wait one at a time, and at 40 MS/s the chip loses banks in between. It needs libusb 1.0.30, which the submodule is; with an older one, and on every other system, it is nothing. On a real adapter (RTL8812BU, Windows 11, 2026-12-25) WinUSB takes it, and 40 MS/s streams with it; what is lost there without it was not measured |

The `#ifdef _WIN32` parts are inert on Android, Linux and the web build.

## What wifi-sdr itself does

The submodule follows the `main` of [snokvist/waybeam-sdr](https://github.com/snokvist/waybeam-sdr) (4d8996a, 2026-12-30),
which was called wifi-sdr until 2026-12-26 and still is here, in the submodule's path too; its devourer is at cab2a07. Until
2026-12-17 it followed `gilankpam/wifi-sdr`'s `kepyur-base` (6b70d22, of 2026-12-01), and most of what this patch carried has
since been taken into wifi-sdr, much of it from fpvDROID
([snokvist/waybeam-sdr#41](https://github.com/snokvist/waybeam-sdr/issues/41) has the list). It drives MediaTek's cards as
well, which the builds here leave out (`WSDR_MT7921U`). What fpvDROID relies on wifi-sdr for, beside the patch:

- **The onboard program frees the RX-DMA stall inside the bank** (the C2H wedge of [c2h-wedge.md](c2h-wedge.md);
  wifi-sdr's FINDINGS call it the RX-DMA stall): a request still pending 100 us after it was written gets an RX DMA
  pulse (`TAKEN` in `src/fw/stream8822b.S`), from the first start after a run met the stall, on USB 3; the stream
  puts the freed packet back together (`StreamCfg::rxdma_pulse_us`). fpvDROID's, as
  [#34](https://github.com/snokvist/waybeam-sdr/pull/34).
- **Late banks are dropped instead of restarting the stream** (`StreamCfg::drop_late`, `BankMeta::gap`,
  `RxStatus::drops`), and the onboard program **skips a bank it would start too late** to go out whole
  (`skip_late_us`, set by the Receiver), so the next one goes on time. A bank is **late part by part**: when one
  of its four data packets started after the ADC came back to it, or had not gone by the time the ADC came back to
  its end, by the times the trailer carries (`TrailerStamps`, fpvDROID's layout). Before, a bank was late when it
  ended after the ADC came back to its start, which dropped every bank of a host that sends a little slower (an LG
  G7+ at 40 MS/s).
- **At 40 MS/s a bank starts going out 4 us after the ADC has left it,** not 20 (fpvDROID's PR 58): while a bank
  is still going out after the ADC is back at its first byte, those samples are lost and come out two banks later
  as what was there before. Such banks are flagged (`BankMeta::stale`) and counted (`RxStatus::stale`).
- **No USB 3 link sleep** on the 8812BU: `Session::open` has the chip refuse the host's U1 and U2. An LG G7+ asks
  for them, and a bank's first packet then waited for the link: at 40 MS/s, late banks 3.6-3.8 % -> 0.1 % and stale
  ones 0.7-1 % -> almost none in fpvDROID's runs (2026-12-14); a Pixel 8 Pro does not ask, and was unchanged. On a
  computer fpvDROID has it refused sooner, and for good (below).
- **An adapter that is let go draws less** (both fpvDROID's: the link's sleep allowed again as the session ends,
  [#89](https://github.com/snokvist/waybeam-sdr/pull/89), and in devourer the 8812BU's chip powered down as the device goes,
  [#624](https://github.com/OpenIPC/devourer/pull/624)). One left plugged into a phone held its idle link awake and kept its
  chip on: an LG G7 with the screen off, after a session, drew 285 mA with neither, 165 with the power-down alone, 111-113
  with both (95 with a freshly plugged adapter, at USB 2).
- **A chip that has stopped answering is not written back to register by register**, a second each (`Reg::give_up`): after two
  timeouts in a row the adapter is lost (`RxGaveUp::AdapterLost`), or on a computer opened anew if it answers again.
- **A tune's register writes are read back** and done again where they did not hold (devourer, 8822B), and a bring-up waits
  for the oscillator's calibration to end (199 ms) in place of 150 ms at most.
- **Each bank ships ~3 us sooner** (its first 128 bytes copied to the trailer while packet 0 is in flight).
- **Why a receiver gave up** (`RxStatus::gave_up`: `AdapterLost`, `StreamFailing`, ...), a **shorter hole at a
  restart** (10 ms pause and 10 ms drain after a fault), `request_usb3(..., force)`, **whether the link is
  SuperSpeed** from the descriptors when the kernel cannot say (older Android kernels; fpvDROID's), the **8812BU's 20
  MHz receive filter at 20 MS/s** at a fixed gain (fpvDROID's PR 60, [rate-20-filter.md](rate-20-filter.md)), and the
  **USB 2 link measured at open** (continuous only at rates it carries).
- **The gain changed while the stream runs** (`StreamCfg::live_igi`), each bank stamped with the gain it was taken
  at (`BankMeta::gain_db`); a transfer the chip refuses is sent again (`RxStatus::gain_retries`).
- **The posted bulk-IN transfers** as a setting (`RxSettings::depth`: the radio asks for 768 for a watch at
  40 MS/s), and a run that posts what the kernel's usbfs memory allows (64 at least).
- **The web build's bulk-IN reader**: wifi-sdr's `web/site/wsdr_bulkin.js` (fpvDROID's `scripts/build-web.sh` copies
  it beside `worker.js`), which lands a read only in a slot the stream has released.

## fpvDROID's additions to the wifi-sdr patch

Their comments are marked `fpvDROID:`. How each was found, and what it measured on the phones, is in
[c2h-wedge.md](c2h-wedge.md).

- **A framing fault costs its bank, not the run.** The framing is a class of its own, `BankAssembler` in
  `stream88xx.h`: `Stream8822b::run` hands it each transfer, and `native/tests/stream_tests.cpp` feeds it the
  shapes a phone's stream came in, with no adapter. A bank is handed on by wifi-sdr's rule: four data packets with
  their descriptor, then a trailer with the bank's number, each packet in time. What follows when that is not met:
  - a trailer at the end of a transfer, after K x 1024 bytes that ran on into it, still ends its bank;
  - a bank whose trailer does not come is dropped, and so is the next, which did not begin after a trailer; the
    stream is in step again from that one's trailer;
  - a trailer up to 64 banks ahead of the count is believed: the banks between went by unseen and are counted;
  - banks dropped close together do not end the run (wifi-sdr: more than a quarter of the last 0.5 s does; its
    `StreamCfg::drop_share` is not asked, its `kDropWindowS` taken out, and `StreamCfg::drop_late` only lets the chip skip a late
    bank). 50 ms of banks lost in a row, with none handed on between, does, and so does a stream that has handed
    on fewer than one bank in ten for 200 ms (banks the chip skipped are not counted in that; a bank dropped for a
    trailer stamp that is no time, Play RX's rule in the table above, is);
  - a data packet that is byte for byte the one before it is that packet sent again, and is skipped. Taken for the
    next one, a bank that had lost another packet as well would be handed on with a quarter of it wrong;
  - a short bank's trailer with a number the count cannot place (a trailer that came twice reads as one) leaves
    the count a guess: the bank after it is not handed on, and its trailer puts the count right.

  A bank is marked dropped in one place, `BankAssembler::drop()`, with what for (`StreamCfg::on_drop` hears it as
  the bank ends); only a bank whose trailer stamp is no time is marked apart, for it is not counted as late.
  Each of the first three and the burst used to be a new start, a hole of ~97 ms at 40 MS/s. Still a new start:
  a trailer numbered zero, behind the count or further ahead, counts that run backwards, a packet that is none
  of the stream's where a data packet is due, more than 256 strays in one bank. Every bank lost is in
  `RxStatus::drops` (`StreamStats::mid_drops` and `start_late_skips` say among which banks of the run) and a step
  of `BankMeta::seq`.
- **A packet lost on the way costs its quarter of the bank, not the bank** (from
  [apoorv1in/fpvDROID](https://github.com/apoorv1in/fpvDROID)'s wifi-sdr patch). The onboard program writes in each
  data packet's descriptor which quarter of the bank it is (word 3: the packets left, this one among them, 4 to 1; one
  instruction in `src/fw/stream8822b.S`), so the framing knows a lost one's place, and a bank short of a packet for
  what it is wherever the packet is missing (`BankAssembler::place`). A bank one or two packets short (lost on the
  way, or cut short by the chip: the same to its bank) is handed on with zeros where they are missing, and
  `BankMeta::holes` says which quarters (`StreamCfg::keep_short`, on in the Receiver, asked in one place:
  `BankAssembler::keep`; `WSDR_KEEPSHORT=0` drops such a bank as before). Three lost, a packet numbered behind the
  count, or one that came without its number (its place is then the count's guess): the bank is dropped as before.
  Its trailer is read as a short bank's always was, so one whose number cannot be placed costs that bank and the
  next, not the run, whichever packet was lost. `RxStatus::holed` counts the banks handed on with holes. A late bank
  is still dropped: its samples are not the ADC's. The fork's patch also waits 55 us for a stuck
  request instead of 100 and runs the program as a guest of the vendor firmware: neither is taken here (its copy of
  the prefix while packet 0 is in flight is wifi-sdr's own now).
- **A stall the onboard program does not free is freed from the host**, and gets one new start. A run that waits
  in vain with the request pending says so at once (`StreamStats::wedged`), ahead of the start retry that would
  cycle RXDMA_EN in place, and is freed on its way out, at both ends. The chip's (`pulse_rxdma()`): both RX DMA
  enables, off for 2 ms (13 of 13 stalls freed on a Pixel 8 Pro, where a new start alone freed none). The host's:
  the claimed interface selected again (`Session::relink`; lesharodin's, fpvDROID PR 136), which has the host set
  up its end of the bulk pipe anew and leaves the adapter open, so an fd Android granted stays good. On a Galaxy Z
  Fold8 and a Pixel 11 Pro XL the pulse alone left bulk IN silent through the new start and every open after it;
  with the interface selected again the next start delivered 9 times of 9 on the Fold8 and 15 of 15 on the Pixel,
  through four plug-ins, with no open of the adapter again. Stalled again before a bank came, the Receiver gives
  up with `RxGaveUp::Wedged`, so that its owner opens the adapter again at once instead of waiting out five more
  failed starts (the app's FallbackPolicy).
- **A USB link that fails under the stream costs a new start, not an open of the adapter.** Every run that failed,
  whatever on, now ends the same way:
  1. It gives the chip up to 500 ms to answer (`Session::link_back`; the rule, `answers_again` and `kLinkBack` in
     `rtlreg.h`, is tested in `stream_tests.cpp`). That comes before the chip's registers are put back, which would
     not reach it sooner. A chip that does not answer is lost (`StreamStats::lost`; the Receiver goes by that and
     does not ask a second time), and an adapter that was pulled out is reported so half a second later than before.
  2. After a stall, the RX DMA is pulsed (above).
  3. The link is set up again with the adapter open (`Session::relink`): its sleep refused once more, which a port
     reset undoes, and the interface selected again. The Receiver then starts the stream again. (wifi-sdr refuses the sleep
     ahead of every start after a fault. That is taken out: it would clear the bits a port reset is told by, below.)

  It used to ask once, straight away, and call the adapter lost: on a Galaxy Z Fold8 (fpvDROID issue 115) 7 times in
  167 s, each an open of 2 to 12 s, with the chip answering again within 0.16 s wherever the log shows it. With
  the port reset under the stream on an LG G7+, a loss cost 0.4 s in place of 3 to 13 s ([c2h-wedge.md](c2h-wedge.md)).
  A retune that fails waits and sets the link up the same way, on the 8822C too; the 8822C's stream does not.
- **The kernel's resets of the port are told apart from a stream that does not hold up** (`RxStatus::port_resets`).
  The chip says so itself: a USB reset sets the bits of 0xFF08 that `Session::open` cleared (`Session::port_reset`).
  The Receiver then tunes again before the next run (devourer does not say when a register write of its tune was
  lost, and an open of the adapter used to put that right), and the app does not hold the restart against 40 MS/s
  (`FallbackPolicy::port_reset`). It asks after every tune too: one may wait a reset out and fail in nothing, and the
  link's sleep would stay on. That tune is done once more, in full, and the second one stands (`tune_over_reset`); it
  is not counted, as no stream ended on it. Not seen at USB 2, nor on the 8822C, where that register is not known.
- **A chip that sets those bits by itself is not gone by.** Where they are set again by the end of the second tune, or
  already are when `Session::open` has just cleared them, the session no longer asks (`Session::no_reset_mark`; one
  line in the log, with what the register reads). v1.2.0 took each for a tune that had failed and gave up after five,
  so a Galaxy S24 Ultra with an Archer T4U v3 never got a stream ([c2h-wedge.md](c2h-wedge.md)). A stream that fails
  before the first tune is still taken for a reset there, once an open. Bits that came back later than a tune takes
  would not be found out: each tune done twice, each failed stream taken for a reset.
- **That this host stalls is kept for the process** (`g_stall_seen` in `receiver.cpp`). An app makes a new
  Receiver at every open of the adapter, and each used to find out for itself: one stalled run, ~0.3 s of stream,
  a second or so into every open. Now only the first open of a process pays it, and a Receiver made after it has
  the pulse armed from its first run. `WSDR_WEDGE_KEEP=0` makes each find out for itself again.
  `WSDR_GIVE_UP_S=N` (debug) ends a Receiver N seconds after its first bank as a stall that would not come free
  ends it (`RxGaveUp::Wedged`), so that its owner opens the adapter again: the way to see a second open in one
  process without waiting for one.
- **The pulses are counted as they happen** (`StreamCfg::on_pulse` into `RxStatus::rxdma_pulses`), not only as a
  run ends: a run that keeps going shows its pulses in the status line.
- **Every start drains bulk-IN for 10 ms**, not 30 after an open or a retune (a packet ships in ~40 us): each step
  of the app's scan is a new start. It is the run's own setting, which wifi-sdr's shorter drain for a sweep step
  still overrides.
- **A retune starts at once.** A change of settings (`Receiver::set`) no longer waits until 30 ms after the call, which
  is wifi-sdr's settle for a burst of calls (`sweep()` keeps it): 10-30 ms off every retune, so off each step of the
  app's scan, each step of the Spectrum tab and every channel change.
- **A run ends with the chip's processor halted.** wifi-sdr lets the onboard program come to rest after its bank and leaves
  the processor on (`kRestReg` in `stream88xx.cpp`), because the calibration that goes with a change between 5 and 2.4 GHz
  could fail or wait for minutes without it. fpvDROID never leaves 5 GHz, and on an LG G7+ it cost scans, whose every step is
  a run: with the program at rest a scan lost 1830 banks and took 4.9 s, halted 750 and 4.6 s, and 940 and 4.5 s before
  wifi-sdr had it (2026-12-31, 40 MS/s, 12 to 16 scans each from three or four fresh starts, by turns). One version's starts
  differ a lot: 1660 to 2068 banks a scan at rest, 236 to 1226 halted, 495 to 1726 before, so the last two are not told
  apart. A watch lost none either way. The banks go to the RX-DMA stall ([c2h-wedge.md](c2h-wedge.md)): by the logs of those
  scans 6.1 steps a scan began in it at rest (none of the first bank's four parts came whole), 1.8 halted and 1.9 before,
  and all three had some 1.6 RX DMA pulses for each bank lost. How the program at rest brings the stall on is not known.
- **An open walks the adapter's EFUSE once.** `Session::open` asked for the chip's name before the bring-up, which on
  the 8822B walks the whole EFUSE (0.2-0.37 s on a Pixel 8 Pro); the bring-up walks it again for itself. The name is
  asked for after it. With the radio tables' shorter waits (the devourer patch, in the table above), the log goes from
  "opening adapter" to the chip's name in 1.8-1.9 s instead of 2.35-2.6 on a Pixel 8 Pro (2026-12-10, 8 opens against
  3) and in 1.4-1.6 instead of 1.8-2.0 on an LG G7 (2026-12-23, 13 against 10); none failed.
- **The stream's reader counts its passes through libusb** (`ReaderTally` in `bulkin88xx.h`, `BankInfo::polls`,
  `RxStatus::polls`), and with `WSDR_TIMES=1` (`StreamCfg::time_reader`) times its resubmits and those passes
  (`RxStatus::submit_ns`, `pass_ns`). With the stream thread's own count of its CPU and its sleeps they are the
  thread's account of itself in the app's status line: what the thread costs, and where it goes.
- **When a bank's samples were taken:** `BankMeta::end_us` (from the user's Play RX fork) is each bank's shipping
  time on the adapter's own clock, from its last sample to its last packet. With the time the bank came in, that
  says when its samples were taken (the picture-delay readout).
- **A USB 2 link is measured again when it reads slow** (`least_ship_us` in `receiver.h`, tested in
  `stream_tests.cpp`). wifi-sdr streams 5 MS/s there only if the slowest of 64 banks shipped in time, with 1 % to
  spare on a good link, and one slow moment of the host halved the rate until the next open: on an LG G7+ twice in
  8 opens, as the app came to the front or went to the back. It is now measured up to three times, and the least
  counts. `Receiver::need_continuous(fs)` keeps a rate however slow the link measures, for a host to whom slower
  ones are of no use (the app: its picture needs 5 MS/s). `WSDR_SLOW_PROBES=N` (debug) makes the first N
  measurements at each open read twice as slow.
- **Debug switches** (the app's "env" extra): `WSDR_WEDGE_US` (the pulse's wait from the first run on, any host; 0:
  none), `WSDR_GUARD_US` (the wait before a bank ships, at every rate), `WSDR_SKIP=0` (the onboard program ships late
  banks too), `WSDR_KEEPSHORT=0` (a bank that lost a packet or two is dropped). They, `WSDR_WEDGE_KEEP`,
  `WSDR_GIVE_UP_S` and `WSDR_TIMES` are read once as a receiver starts, in one place (`DebugSwitches` in
  `receiver.cpp`).
- **The stream thread's priority is the app's to set** (`StreamThread`, `native/radio/thread_placement.h`: nice -10, no
  higher than the decoder's threads). wifi-sdr's worker raises itself as it starts (`raise_worker_priority`: real-time,
  else nice -10), and that is taken out: on a Linux PC that allows it the thread stayed real-time after `boost_thread`,
  ahead of every other thread of the app, and so did each thread it started.
- **On a computer the USB 3 link never sleeps** (`kComputer` in `session.cpp`; not on Android or in the web build, where
  it was not tried): the 8812BU refuses U1 and U2 before the bring-up too, and goes on refusing them after the session,
  where wifi-sdr allows them again.
  Behind two hubs of a Windows 11 PC (2026-12-25, a generic `0bda:b812`), with the sleep allowed as after every reset,
  the idle adapter left the bus and came back 90 to 120 times a minute with no program open, while the hubs stayed, and
  1 opening of 31 got through in a test program, 4 of 29 in the app. One write to 0xFF08 and it stayed (0 times in 25
  s), another and it left again (15 times in 10 s). With the change 40 openings of 44 got through, a 45 s stream at 40
  MS/s kept the adapter to its end (it lost 4.2 banks a second; on the PC's own port that day it was 0.5 to 4, once 15,
  by how busy the PC was), and the adapter stays after the session. The 4 that failed lost the adapter while the PHY
  tables were loaded, and why is not known: 0xFF08 was clear all through the 12 bring-ups in which it was watched (none
  of them failed). On the PC's own port 12 of 12 got through without the change.
- **The BUFFALO WI-U3-866DHP (`0411:03d0`) and the ASUS USB-AC58 (`0b05:19aa`)** in the alias table (`kUsbAliases` in
  `session.h`), which turned them away as "not the requested adapter" (kepyur issue 36, fpvDROID PR 235; why they are
  taken as the same chip: [docs/development.md](../docs/development.md)). They are in the list of the web build's
  bulk-IN reader too (`web/site/wsdr_bulkin.js`), which found "no adapter open over WebUSB" with either and streamed
  nothing. ctest `adapter_ids` checks every adapter of the app's USB filter against both. wifi-sdr's own udev rules and
  studio do not have them (fpvDROID uses neither): an upstream change would add them there too. (The TP-Link Archer T5U
  Plus, `2357:0116`, fpvDROID issue 63, is in wifi-sdr's own table now.)
- **`WSDR_FW_PREBUILT`** (a CMake setting): a folder with the receive core's onboard programs already assembled, for a
  computer without mipsel binutils (below).

In devourer's patch, for the same: where the project builds a libusb of its own (the target `usb-1.0-static`, on Android
and Windows: `native/cmake/libusb.cmake`), devourer links that and does not ask pkg-config for one.

## The onboard programs, assembled

wifi-sdr assembles its programs for the adapter's own processor with mipsel binutils, which do not exist for Windows.
The three the receive core takes along (`stream8822b`, `stream8822c`, `txvid8822b`: 1332 bytes in all) are therefore kept
in `firmware/` as wifi-sdr's build makes them, each under a line with the SHA-256 of the source it was made of, the patch
applied. Builds on Windows take them, and the desktop app's (`desktop/`) on every system: such a build stops at the
configure where a source is no longer that one. Every other build assembles them as before, and its ctest `firmware`
compares the two (CI: `desktop.yml`). After a change to one of those sources, on Linux:

    cmake --build build/desktop --target wsdr_fw
    cmake -DBUILT=build/desktop/wifi-sdr/fw -DKEEP=ON -P native/cmake/firmware.cmake

## Applying

The build applies them: `native/`, `desktop/` and `web/` take wifi-sdr by `native/cmake/wifi-sdr.cmake`, whose
`patches.cmake` applies each patch unless it is already in, and stops the configure if one neither applies nor
is in (the submodule pin moved without the patch). To build wifi-sdr some other way, run
`scripts/apply-patches.sh` first: it runs the same file as a script (`cmake -P native/cmake/patches.cmake`).
`wifi-sdr-0002` is applied by `desktop/CMakeLists.txt` alone, on Windows, once the other two are in.
`.gitmodules` has `ignore = dirty` for wifi-sdr, so the patched working trees do not show in `git status`.

It works on the sources as plain directories too (no submodule metadata: an archive, or fpvDROID copied into
another repository), and on a copy of a checkout made without its top `.git` directory, whose submodules still
have a `.git` file that now leads nowhere. It checks after the fact that a line each patch adds is really in
the tree: the marker, at the end of `patches.cmake`. A patch that adds or removes that line needs its marker
changed with it.

## Regenerating one

After changing the patched code, or after moving a submodule pin and fixing whatever no longer applies:

    git -C third_party/wifi-sdr diff --ignore-submodules > patches/wifi-sdr-0001-playrx-stream.patch
    git -C third_party/wifi-sdr/external/devourer diff --ignore-submodules > patches/devourer-0001-playrx-usb.patch

The first takes in all that is changed in the tree, so make it in one without `wifi-sdr-0002` (`git -C
third_party/wifi-sdr apply -R ../../patches/wifi-sdr-0002-winusb-raw-io.patch` takes that out). That one is the diff of
`src/bulkin88xx.h` against the tree with 0001 in.

A checkout made before 2026-12-17 has the submodule's remote at `gilankpam/wifi-sdr`, which lacks the new pin: run
`git submodule sync third_party/wifi-sdr` once, then `git submodule update`.
