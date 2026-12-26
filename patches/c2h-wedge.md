# The C2H wedge and the 40 MS/s deadlines: lab record

(2026-12-17: the onboard pulse, the per-packet deadline, the skip of a late bank, the 4 us guard and the stale count
recorded here are wifi-sdr's own since its main of 2026-12-15, in wifi-sdr's names: `rxdma_pulse_us` for
`unwedge_us`, `skip_late_us` for `skip_late`, `RxStatus::drops` for `mid_drops`, `rxdma_pulses` and `rxdma_stalls`
for `unwedged`. [README.md](README.md) says what is still fpvDROID's.)

What was tried and measured behind fpvDROID's additions to `wifi-sdr-0001-playrx-stream.patch` (its comments
marked `fpvDROID:`). [README.md](README.md) says what the patch carries, and the code comments give each rule
with its reason. The numbers behind them are here, in the order the work went.

- A **bank** is 64 KiB of samples (205 us of them at 40 MS/s, 410 us at 20 MS/s), shipped as four data packets
  (its **parts**) and a trailer.
- A **new start** restarts the stream on the open adapter and leaves a hole of ~40 to 55 ms. An **open** of the
  adapter takes ~3 s.
- The **wedge** is wifi-sdr's FINDINGS §4: on some USB 3 hosts the chip's C2H engine stops taking requests.
- The phones: a Pixel 8 Pro (Android 17), an LG G7+ (Android 10, kernel 4.9, the one host with U1 on) and a
  Pixel 7a (Android 17).
- No video transmitter was on in any of these runs: they measure the stream, not the picture.

## Where it stands

The patch as built on 2026-11-24:

| | Pixel 8 Pro | LG G7+ | Pixel 7a |
|---|---|---|---|
| Wedges, each freed in place | ~130 a minute | ~1 a minute | ~50 a minute |
| 20 MS/s watch | 185 s: one new start (the first wedge), one bank dropped | 120 s: two new starts from the first wedge, then none | 150 s: one new start, 10 banks dropped |
| 40 MS/s watch | 155 s: two new starts; fell back to 20 MS/s after 150 s | 2 x 150 s: no new start, no fall back | fell back to 20 MS/s 16 to 25 s in |
| 40 MS/s stream test | 4 min: one new start | 150 s: no new start | 146 s: one new start, ~400 banks dropped |

Since 2026-12-09 the guard at 40 MS/s is 4 us, not 20: "Samples lost while a bank is still going out", below.

## The pulse that frees a wedge

What frees a wedged engine is switching the RX DMA enables in REG_CR (0x100 bits 1 and 3) off and on. It was
found on the Pixel 8 Pro by giving each of 93 wedges one of nine candidates in turn: this one freed 13 of 13;
a new start alone, a USB port reset and the others freed 0 of 13.

The onboard program (`src/fw/stream8822b.S`, `SEND`) gives that pulse itself when a request has been pending
for `StreamCfg::unwedge_us`, and counts its pulses in the bank's trailer.

The packet it frees comes with 8192 bytes too many, as a 16384-byte and an 8184-byte transfer, and the stream
puts it back together.

- **20 MS/s:** 97 % of the wedges are at a bank's first packet, the bank still arrives in time and nothing is
  lost. Of 334 wedges in 148 s, 322 went so and 12 were at a later packet, which cost a new start of ~40 ms
  each. None cost an open.
- **40 MS/s:** a bank has no time to spare for it, so a wedge there cost a new start. There are far fewer of
  them: about 10 in 190 s, against about 100 a minute at 20 MS/s.
- In three minutes at each rate the stream delivered 99.7 % and 99.6 % of its banks.

## Holding the pulse back (tried, not in)

The pulse also fires when the host stops reading for more than `unwedge_us` (96 times in one 10 ms stall). Two
ways of holding it back were tried against forced stalls of ~0.5 to 1.2 ms at 20 MS/s, about 46 stalls a
setting. The trial's sources are not in the tree.

| Setting | Stalls that ended the run |
|---|---|
| The pulse as it is | 65 % |
| At most one pulse a request | 71 % |
| No pulse while RXDMA_REQ (REG 0x284 BIT19) reads 1 | 48 %, but 11 new starts in its 88 s check run, against 4 in 193 s without it |
| No pulse at all | 76 %, most of them as a wedge |

So neither is in. With no pulse, the chip wedged about 15 times as often as usual while the host was not
collecting its transfers.

## What sets the wedge off (tried, not in)

This was tried from both ends, at 20 MS/s in settings of 30 s. These sources are not in the tree either.

When the host resubmits its transfers matters:

| How the host resubmits | Wedges a minute |
|---|---|
| As the stream thread does it (it sleeps between packets) | 100 to 136 |
| Each packet collected at once, so the bank's last transfer is resubmitted a full idle gap before the next bank | 284 |
| The same with three more resubmits spread through the gap | 88, no better than as it is |
| The last two held back until the next bank starts | 1301 |

The idle gap matters too. With the chip pausing between packets so that a bank's five start 60 us apart, there
were 16 wedges a minute; 88 us apart (no gap over ~55 us), 2. But those two settings had 10 and 9 new starts
in their 30 s, against 1 to 5 as it is and none in the two settings that collect at once. The cause was packets
that came as a 16384-byte transfer with no 8184-byte one after it, which the stream did not then put back
together. So spreading the packets cost more than it saved.

Spreading was tried again once the stream could put those packets back together (next section), 50 s each:
2 wedges and one bank dropped with it, 82 wedges and one bank dropped without, no new start either way. It
leaves a bank ~85 us to spare instead of ~215 and gains nothing more, so it is not in. On the LG at 20 MS/s it
made no difference: 0 to 1 wedges in 3 minutes either way.

## The shapes a freed packet comes in

Ten of the packets that were not put back together were recorded (that transfer and the four after it). All
ten are one shape: K bytes, then a whole 16376-byte packet starting at K, as a 16384-byte transfer and one of
K - 8, with the stream in step after it.

- **In seven,** the K bytes are the packet's own start over again (K is 6144, 13312 or 14336, where the wedged
  packet has 8192). The pulse came when the packet was already well on its way, and the packet at K is whole.
- **In three,** K is 15360, the bytes before it are the packet before, short of its last 1016, and the chip had
  given no pulse. That packet is lost; the one at K is whole. A part 3 so cut comes with the trailer straight
  after it in one transfer: 15532 bytes with the trailer of that day, 15552 with today's.

The stream now puts the first kind back together at any K, and drops only the bank of a packet cut short
(`StreamStats::cut`). Before, each cost a new start.

With that, 55 s at 20 MS/s: 127 wedges freed, three packets put back together from 13312, 5120 and 6144 bytes
in, one bank dropped for a cut packet, and no new start. Two runs of 50 s before it had none either; as it was,
there were 1 to 5 in 30 s.

## 40 MS/s: strays and the burst rule

At 40 MS/s the packets run back to back and a bank has ~14 us to spare: it ends 171 us after due, of the 185
then allowed. So a packet put back together there cost its bank and the one or two after it.

Eleven new starts at that rate were recorded:

- **Eight** were the host pausing for 1 to 4 ms with the onboard program pulsing all the while. Bare 24-byte
  descriptors and pieces of packets come out.
- **Three** were a 134 to 138-byte packet that is none of the stream's but has the C2H bit in byte 11.

So a transfer of none of the stream's lengths is now skipped whatever that bit says, and so is a 16384-byte
transfer that the rest of a packet does not follow. More than 256 in one bank still end the run. The bank they
were in comes short and is dropped.

With that:

- **20 MS/s, 3 minutes:** 364 wedges freed, four packets put back together at other cut points, one bank
  dropped, no new start. In about 15 minutes at 20 MS/s since the wider re-join there was one new start, when
  the host stopped reading for 4.4 ms.
- **40 MS/s:** 5 new starts and 25 banks dropped in a 2 minute watch; 7 and 92 in a 4 minute stream test.
  Every new start left at 40 MS/s was the burst rule (more than 4 banks dropped within 64). That rule is gone
  since 2026-12-10: "A framing fault costs its bank", at the end.

One thing changed for the app. Lost blocks at 40 MS/s now come in ones to fours where a new start came before,
and that can reach the 10 in 5 s at which a 40 MS/s watch goes on at 20 MS/s
(`native/radio/fallback_policy.h`). It did in one run of three, 20 s in.

## The pulse waits for the first wedge

The pulse is not given from the start, because of the LG. At 20 MS/s the LG runs for minutes without a wedge,
and then wedges at every start for a while.

- **The pulse from the start:** three runs of four had new starts: 1, 5, and one that failed start after start
  for its last minute, through six opens of the adapter. Two runs without the pulse had one new start between
  them. The pulse also falls on packets that are merely slow, and on that phone those come out in pieces for
  banks on end.
- **No pulse at all:** a wedge left it wedged through 18 opens, about 70 s.
- **The pulse once a run had ended wedged:** it was running again 0.3 s and 1.8 s after the two wedges it had
  (2 and 10 failed starts).

So that last one is the rule. On the Pixel 8 Pro the first wedge comes within a second and costs the one new
start. Since 2026-12-09 that is once in a process, not once an open: "The first wedge of every open", below.

## Lateness judged per part

At 40 MS/s the LG's banks all end ~194 us after due. A bank used to be late, and dropped, once it ended more
than period - guard after due (185 us): when the ADC comes back to its first byte. Every bank was dropped,
every run ended within ten banks, and the app opened the adapter 13 times in 2.5 minutes.

But the ADC overwrites a part only when it gets back to that part, and the chip takes a packet faster than the
ADC writes one (16376 bytes in 38 to 49 us, against 51 at 40 MS/s). So what matters is when each part starts.
The trailer now carries when each of the four data packets was taken (`TrailerStamps`). A bank is late if a
part started within 20 us of the ADC's return to it, or if the bank ended so late that the sentinel written
after it would land on the next revolution (`adc_back5` in `Stream8822b::run`).

With that, on the LG at 40 MS/s:

- a stream test of 127 s had one new start and 4 banks dropped;
- watches of 157 s and 187 s had no new start, and two banks dropped in all.

## Skipping a bank that starts too late

Before, after the host stopped reading for a few ms, the onboard program shipped bank after bank late until it
caught up (at 40 MS/s ~34 us a bank on the Pixel 8 Pro), and the run ended on the burst rule. Now the program
does not ship a bank that starts too late. It skips it, the trailer's seq jumps and counts the skipped banks,
and the next bank goes on time. The stream counts them as dropped banks but not as a burst
(`StreamCfg::skip_late`; `WSDR_SKIP=0` turns it off).

### The first limit did not save the run

The first limit was part 0's deadline, 165 us at 40 MS/s. On the Pixel 8 Pro, of 17 skips in 8 minutes at
40 MS/s, 16 were followed by a new start within 0 to 4 banks. The pause that makes the chip late also breaks
packets (the onboard pulse falls on them while the host is not reading), 3 or 4 banks come short and are
dropped, and the next marginal bank is the fifth drop within 64.

Starting the burst count afresh after a skip, which is in the patch, did not change that by itself: 10 of 12
skips were still followed by a new start. The spells of broken packets last 0.1 to 0.4 s, with nearly every
bank in them coming short. So the count fills again after the skip, and the new starts come in clusters of
2 to 5.

On the LG that limit fired once a run, at the start.

### What a broken bank is

Sixteen spells were recorded raw on the Pixel 8 Pro, every transfer whole. The commonest broken piece is a
part the chip sends short (42 of the 127 odd transfers):

- it is cut at 4, 8 or 12 KiB plus 9 to 26 bytes, or runs 11 to 138 bytes past 16 KiB;
- its first 32 bytes are zero where the descriptor should be;
- by the chip's own clock it took only as long as its length, so the rest was never sent and the bank cannot be
  put back together.

Such parts nearly all went out more than ~185 us after due, once the ADC was back in their bank: 75 % of the
parts sent that late were in broken banks, against 4 % of those sent in time.

A spell typically starts with a packet freed by the pulse, which makes its bank ~70 to 100 us late. With
~35 us a bank to catch up at 40 MS/s, the banks after it keep sending their last parts after 185 us and lose
them. On the LG, parts go out past 185 us whole, so lateness alone does not cut a part there.

### The limit in the patch

So the limit became the time left for a whole bank to go out before the ADC is back at its first byte: the
period less the guard less 165 us. That is about a bank's send time at USB 3 (168 to 181 us for 90 % of the
Pixel 8 Pro's banks, median 173). It comes to 20 us at 40 MS/s and ~225 us at 20 MS/s. (36 us at 40 MS/s since
the guard there is 4 us: "Samples lost while a bank is still going out", below.)

Tried on the Pixel 8 Pro's 40 MS/s stream test, two minutes per arm, each limit twice, interleaved:

| Limit | New starts a minute | Banks dropped a minute | Banks delivered |
|---|---|---|---|
| 20 us | 3.6 | 14 | 97.6 % |
| 50 us | 7.1 | 39 | 95.9 % |
| 165 us (part 0's deadline) | 7.4 | 42 | 96.8 % |

Both 20 us arms had the fewest new starts of the six. But the arms varied a lot (4.4 and 10.4 a minute at
165 us), and the `LIBUSB_TRANSFER_NO_DEVICE` errors (below) were in every arm: 26 of the 71 run ends, with the
phone at 35 to 37 C.

### The built patch on the three phones

**Pixel 8 Pro,** with no USB errors at the time:

- 40 MS/s stream test, 4 minutes: one new start (the first wedge) and 8 skipped banks.
- 20 MS/s watch, 185 s: one new start, 397 wedges freed, one bank dropped, no skip.
- 40 MS/s watch, 155 s: two new starts and 8 skipped banks. It fell back to 20 MS/s after 150 s, on a spell of
  broken packets that lost 32 blocks in 5 s (25 s in on the build before).

**LG G7+.** The new limit could have cost more there: its banks take ~194 us to go out at 40 MS/s, so a pause
of more than 20 us costs a skipped bank where before the bank came late but whole. It did not:

- 40 MS/s watches of 150 s, alternating: the new limit skipped 3 and 2 banks and dropped nothing else; the old
  one dropped 12 and 0. No new start and no fall back to 20 MS/s in any of the four.
- 40 MS/s stream test, 150 s: no new start, and one skip, at the start.
- 20 MS/s watch, 120 s: the first wedge 2 s in (two new starts, the freed packet's pieces taken for strays),
  then none.

**Pixel 7a.** It wedges too, ~50 times a minute, each freed in place.

- 40 MS/s watches: they lost 10 blocks in 5 s as soon as the grace ended, and fell back to 20 MS/s 16 to 25 s
  in, with either skip limit.
- 40 MS/s stream test, 146 s: one new start (the first wedge), but ~400 banks dropped, nearly all short after a
  pulse.
- 20 MS/s watch, 150 s: one new start, 130 wedges freed, 10 banks dropped.

## Samples lost while a bank is still going out

"Lateness judged per part" let a bank end after the ADC was back at its first byte, because no part of it is
overwritten before it has gone. That is true of the bank being sent. But for as long as one of its packets is
still going out then, the samples the ADC writes at the bank's start do not reach the buffer, and two banks
later that bank comes with its first samples as they were before: 0.41 ms old at 40 MS/s. The stream has
always found such banks, by a descriptor of the revolution before left in them (`BankInfo::stale`), but nothing
above it read the count.

Measured on 2026-12-08 and 09 with raw recordings of half a second (2441 banks, both antennas, no transmitter
on, so the samples are noise and never repeat): a sample is stale when it equals, on both antennas, the one
two banks before it. Away from a bank's start that is 0.01 % of the samples or less, at every setting.

**LG G7+ at 40 MS/s,** by the guard (how long after the ADC has left a bank the onboard program starts on it):

| Guard | Stale samples, of all | Banks with a stale start |
|---|---|---|
| 20 us | 1.90 % | 46 % |
| 8 us | 0.13 % | 6 % |
| 4 us | 0.043 % | 1.6 % |
| 2 us | 0.027 % | 0.8 % |

Two more recordings at 20 us read 1.89 and 1.92 %. With 20 us the stale stretch ran up to ~775 samples (19 us)
into the bank, and the bank's samples 13 to 15, where the descriptor of its first data packet is written, still
held that descriptor in 49 % of the banks.

**Pixel 8 Pro at 40 MS/s:** 0.006 % at 20, 8, 4 and 2 us alike, and 0.000 to 0.009 % in four older recordings
at 20 us. Its banks are out before the ADC is back.

**The other end of the guard:** were it too short, the onboard program would be on a bank before the ADC had
left it, and the bank's last samples would be the stale ones. At every guard down to 2 us, on both phones, the
last 16 samples of the banks are stale no more often than the middle. The program's clock counts whole
microseconds, so 4 us leaves about 2.

**One-minute HDZero watches** (40 MS/s, by turns), banks dropped, with the RX DMA pulses in brackets:

| Guard | LG G7+ | Pixel 8 Pro, not throttled, pulse armed from the start |
|---|---|---|
| 20 us | 2, 17 | 10 (6), 12 (7) |
| 4 us | 0, 27 | 7 (3), 7 (3), 2 (1) |
| 2 us | 3, 8 | 12627 (12368; 125 new starts), 30 (31), 5 (3) |

No new start and no wedge on the LG in any of them. The one 2 us run that fell apart on the Pixel did so from
its first second, in the phone's usual way (pulses, packets that came with their start twice); its bank ends
were whole, so the guard is not shown to be the cause, but 2 us was not taken. After nine runs the Pixel
throttled (Thermal Status 1, 38.4 C) and lost thousands of banks a minute at every guard.

So the Receiver sets 4 us at 40 MS/s and leaves 20 us at the slower rates, where a bank has twice the time and
more, and at 40 MS/s gapped (which the app never asks for): there the capture is stopped while its bank goes
out, so a shorter guard has nothing to save. `WSDR_GUARD_US` sets it at every rate, gapped or not. The Receiver
counts the stale banks in `RxStatus::stale`, which the app's status line shows. Not measured: the picture with
a transmitter on, and another adapter.

## USB errors and run-to-run variation on the Pixel 8 Pro

The Pixel 8 Pro at 20 MS/s for 247 s, once the pulse waited for the first wedge: the first wedge 3 s in cost
its one new start, then 489 wedges were freed and 5 banks dropped. There was one more new start, for a transfer
that came back `LIBUSB_TRANSFER_NO_DEVICE` with the adapter still there.

Those errors come and go. There were none in that day's earlier runs. After the adapter was moved from the LG
there were 12 in 13 minutes, none in the next 7, then 24 in 12 minutes, on that build and on the one before
alike. A spell of broken packets often follows one.

At 40 MS/s the phone's new starts went from 1 to 16 a minute between 2-minute spells, one build's as much as
another's, so a short A/B cannot tell builds apart there. And on one evening every 40 MS/s watch fell back to
20 MS/s within 15 to 33 s, where one had held for 150 s a few hours before.

## What else the patch changed

- **The trailer** is 24 bytes longer than upstream's: the pulse count (4), when each data packet was taken
  (16) and the banks skipped (4).
- **A wedge that gets past the onboard program** is recognised as before: a packet does not come and the 0x294
  request is still pending. The run pulses the RX DMA on its way out, and the Receiver gives it one new start.
  Only a wedge that comes back before a bank ends the stream, with `RxStatus::gave_up` saying which way it
  ended. `RxStatus::unwedged` counts both kinds of freed wedge.
- **A restart after a fault** pauses 10 ms between starts instead of 100, and a start drains for 10 ms instead
  of 30. The hole a restart leaves in the stream goes from ~200 ms to ~55 ms (measured on the Pixel 8 Pro,
  which restarted every few seconds at 40 MS/s), with no more failed starts.
- **Whether the link is SuperSpeed** comes from the descriptors when the kernel cannot say (`Session::open`).
  libusb asks with USBDEVFS_GET_SPEED, which older kernels lack (the LG on Android 10). Taken as USB 2, a
  SuperSpeed link got 4096-byte EP0 writes, which the chip stalls: LIBUSB_ERROR_PIPE at every start. A bulk
  endpoint's 1024-byte packets now say USB 3.
- **The USB 3 PHY value (tried, no effect, taken out again).** Realtek's drivers write the 8822B's USB 3 PHY
  register 0x01 to 0xA841 on cut D at bring-up (halmac `usb3_phy_param_8822b`, rtw88 `usb3_param_8822b`), and
  devourer does not. It goes through 0xFF0D/0xFF0E (data) and 0xFF0C (address; BIT(7) writes, BIT(6) reads,
  with the value then in 0xFF0C's bytes 1 and 2). Written on the Pixel 8 Pro, it made no difference to the
  wedge.

## The app's fallback from 40 to 20 MS/s

The rules are in `native/radio/fallback_policy.h`. What they were measured against:

- **Pixel 8 Pro:** 20 MS/s is the better rate there, now that the wedge is freed in place: one new start in
  ~15 minutes at 20 MS/s, against two to four a minute at 40 MS/s. Before, 20 MS/s wedged within ~0.2 s there
  and was far the worse.
- **Lost blocks, not restarts:** what cost a restart at 40 MS/s there now mostly costs one to four lost blocks.
  So it is the lost blocks that take such a watch to 20 MS/s (in one run of three, 20 s in), where the restarts
  seldom did. Whether that is one spell or loss kept up: "One spell, or loss kept up", at the end.
- **LG G7+, with the old whole-bank deadline:** every 40 MS/s run ended within ten banks. The receiver gave up
  inside the 10 s grace, the app opened the adapter again, and that cleared the fallback: 13 opens in
  2.5 minutes. With the fallback held over reopens (`FallbackPolicy::receiver_stopped`, `StreamFailing`), it
  settled at 20 MS/s 3.6 s after the first failed start, with one reopen.

## The posted transfers of a 40 MS/s watch

The rule is `kWatchDepth40` in `native/radio/radio.cpp`: a watch at 40 MS/s on USB 3 keeps 768 bulk-IN transfers
posted, where wifi-sdr posts 256. A bank takes five of them, so 256 hold 10.5 ms of a 40 MS/s stream and 768
hold 31.5. What it was measured against:

- **The pauses it is for:** the Pixel 8 Pro keeps the stream thread from the processor 50 to 150 times a second,
  for 3 to 17 ms each (2026-12-02).
- **Posting them** takes 29 ms for 768 against 10 for 256, at every start of the stream. A scan's and a sweep's
  steps are each a new start, so they keep the 256. So does 20 MS/s, where 256 hold 21 ms and nothing was lost.

HDZero watches (always 40 MS/s) on 2026-12-08, a minute each, by turns, on a test build that took the number
from `WSDR_URB_DEPTH`.

**Pixel 8 Pro** (pulse armed from the start with `WSDR_WEDGE_US=100`), banks lost a minute:

| | 768 | 256 |
|---|---|---|
| Not throttled (30 to 38.4 C) | 15, 10, 19, 80, 8, 9, 2, 0 (mean 18, no new start) | 248, 140, 178, 178, 191, 131, 108, 210, 261 (mean 183, 6 new starts) |
| Throttled (Thermal Status 1, 38.5 C and up) | 608, 4782, 8372, 2168 | 236, 4971, 10434 |

The queue does not save a throttled phone.

**LG G7+:** 3, 2, 31, 39, 28 with 768 and 1, 0, 3, 3, 14 with 256 (of ~293,000 banks a minute), no new start and
no wedge in either. It does not need the deeper queue; the later runs of both were the warmer ones.

**What it costs.** A bank that waited in the queue comes that much later, where before it would have been lost.
How late banks came against the adapter's own sample clock (a test-only log line), on the Pixel, not throttled:

| | 768 | 256 |
|---|---|---|
| Median | 0.4 ms | 0.4 ms |
| More than 10 ms late | 0.7 to 1.9 % of banks | 0.1 to 0.4 % |
| More than 20 ms late | 0 to 0.5 % | none |
| Latest | 17 to 41 ms | about 7 ms (99 %) |

In normal running the queue is near empty and adds nothing. The app's picture-delay readout cannot see this
wait: it takes a bank's arrival less the chip's shipping time.

Not measured: an analog watch at 40 MS/s, the picture with a transmitter on, and the stream test, which kept
the 256 until the USB check (at 40 MS/s it posts 768 since, so its figures from before and after do not compare).

## A phone with nothing else to do wedges more

LG G7+, 2026-12-23, 20 MS/s, the phone at 22 to 27 C. The app's stream test only counted the banks until then, and at
20 MS/s it came out far worse than a watch on the same phone and adapter within the hour. A minute each:

| At 20 MS/s | The stream thread's core | RX DMA pulses | Banks lost |
|---|---|---|---|
| Stream test that only counts, four runs | 1.2 to 2.1 GHz | 95,514 to 126,342 | 17, 23, 33 and 34 % |
| The same, the pulse after 250 us instead of 100 | 0.7 to 1.7 GHz | 94,882 | 42 % |
| The same, no pulse (`WSDR_WEDGE_US=0`) | | | 99 %, 16 opens |
| A watch, no transmitter on | 2.2 to 2.6 GHz | 0 | 0 |
| Stream test that decodes as a watch does, two runs, no transmitter on | 2.4 to 2.8 GHz | 0 | 0 |
| The same with a picture | 2.7 to 2.8 GHz | 0 | 0.08 %, in two pauses of the phone |

- **It is the work, whatever it is.** In a fifth run of the test that only counts, three cores were left alone for 10 s
  and kept busy from outside for 10 s (loops in an `adb shell`), by turns, three times: 6,000, 4,400 and 9,800 pulses in
  the three spells alone, and none in the log while the loops ran.
- **40 MS/s is not touched:** the same test lost one bank in seven minutes there. So it takes the idle gap that 20 MS/s
  leaves between the banks, too. How cores that Android has clocked down lead to the wedge is not known.
- **A longer wait before the pulse is no help,** nor is none.

So the stream test decodes now: what it says is to be true of a watch.

## The stream thread on a Pixel 8 Pro

Measured on 2026-12-09 with an analog transmitter on (5917 MHz, PAL), Diversity Combine, the app's defaults,
watches of a minute with the last 45 s counted, the phone at 29 to 37 C and not throttled. The thread says what
it costs in the app's status line (`usb thread ...`, `docs/development.md`): its CPU by the kernel's own count,
its switches, and its reader's passes through libusb.

### What it costs, and where that goes

| | 40 MS/s | 20 MS/s |
|---|---|---|
| The thread | 72 to 73 % of a core (kernel 67 to 68, its own code 5 to 6): the prime core in nine status lines of ten, at 2.3 to 2.9 GHz of 2.91 | 55 to 57 % of whichever core Android has it on, a middle one mostly (kernel 48 to 50), at ~1.5 GHz |
| Sleeps a bank | 0.55 to 0.75 | 1.3 |
| Passes through libusb a bank | 2.2 to 2.5 | 2.3 |
| Taken off its core | 10 to 28 times a second | ~10 |
| One resubmit (SUBMITURB), by the clock, `WSDR_TIMES=1` | 20.4 us | 22.8 us |
| One pass (the poll and its reaps), the thread's CPU | 19.0 us | 40.5 us |
| Core 0 (the USB interrupts) | 95 to 98 % busy | 75 to 77 % |

The resubmit and the pass are from one timed watch at each rate, and by different clocks: a resubmit by the
wall clock, summed and shared among five transfers for each bank delivered (so a little high where banks were
dropped); a pass by the thread's own CPU time, with the clock's system call in it (under 1 us). The sleeps are
every time the thread gave its core up, for a lock as well as in a poll. The timed watch at 40 MS/s lost 13
banks in its last seconds and went on at 20 MS/s 0.7 s before its count closed: under a point of its 74.9 %.

All of it is with the transmitter's picture on the channel. An hour later the channel was empty (the transmitter
was on another), and the thread read more, in the build these figures are from as in the one after it: 61 to
62 % at 20 MS/s in three watches (kernel 54; sleeps and passes as above), and 76 to 78 % at 40 MS/s with 2.9 to
3.1 passes a bank in the 35 s of one watch before it went to 20 MS/s. Why is not known (the processing threads
do less without a picture). Hold two watches against each other only where both had the same signal.

- The thread does not sleep before every packet, as its code reads (a packet every 43 us, less than that to
  handle one): it is a transfer or two behind most of the time, finds them complete when it asks, and sleeps
  about once in seven transfers.
- **Posting a transfer again takes 20 us**, five times a bank: 102 us by the clock of the 154 us of CPU the
  thread spends on a bank at 40 MS/s, half of the prime core. The kernel's own count agrees (its 137 to 141 us a
  bank less the passes' 43 leave 94 to 98 for the resubmits), so the thread is on its core for all of it, not
  asleep. It is the same at 1.6 GHz as at 2.5 GHz, so the core is not computing in it but waiting, busy, for the
  host controller. A user build's profiler shows the app's own code only, so what it waits for is not known.
- So the thread's cost is the kernel's, per transfer, and only fewer transfers would cut it. Four packets a bank
  instead of five (built and shelved: it lost no fewer banks, and at 20 MS/s the chip wedged 4 to 8 times as
  often) would by these figures save a sixth of the thread. That was not measured.

### Where it runs (a switch; nothing changed)

`KP_STREAM_CPUS` keeps the thread on the fast cores, on the fastest core, or on the fast cores but that one. Two
turns of each at 40 MS/s:

| | Thread | On cpu8, of its status lines | Sleeps a bank | Taken off, a second | Banks dropped |
|---|---|---|---|---|---|
| Left to Android | 72.1, 72.9 % | 10 of 11, 10 of 12 | 0.71, 0.64 | 28, 26 | 6, 22 |
| The fast cores (4 to 8) | 72.1, 73.1 % | 12 of 12, 12 of 12 | 0.69, 0.67 | 24, 23 | 3, 3 |
| The fastest core (8) | 73.4 % (the other run went to 20 MS/s 21 s in) | 12 of 12 (3 of 3) | 0.62 | 10 | 0 |
| The fast cores but that one (4 to 7) | 84.8, 87.5 % | none | 0.26, 0.17 | 19, 27 | 3, 1 |

Off the prime core the thread has almost no room left, and on it the thread costs the same in the first three
rows. They are not one setting, though. Left to Android the thread is on the prime core most of the time, not
all of it: by the core in each status line (a look every 5 s) of all that evening's unplaced watches at 40 MS/s,
103 of 115 had it on cpu8 and 12 on a middle core (cpu4 to 6), where `fast` and `fastest` had 39 of 39 on cpu8.
Four unplaced opens fell apart at 40 MS/s that evening (three went on at 20 MS/s, one made 14 new starts). Two
of them had the thread on cpu4 in the line before, once at 2.30 GHz 4 s before the watch gave 40 MS/s up, once
at 1.89 GHz and 83 % busy at the open's start; the other two had it on cpu8. That proves nothing yet: a
`fastest` run went to 20 MS/s too, after its first wedge's new start, and the dropped banks in the table are
those around each run's first wedge and do not tell the rows apart. So the thread is still left to Android, and
the first thing to run next is `KP_STREAM_CPUS=fastest` against nothing over many opens at 40 MS/s (the receiver
made to give up every 30 s or so: which core each open's lines have, and what each open loses).

At 20 MS/s the unplaced thread is on any core: of 97 status lines 84 had it on a middle core, 10 on cpu8 and 3 on
cpu0, a slow core and the one that takes the USB's interrupts. No watch at 20 MS/s was begun with the thread
placed (the `fastest` run that left 40 MS/s went on at 20 MS/s on cpu8 at 46 to 48 %, where the unplaced thread
reads 55 to 57): `fast` against nothing at 20 MS/s is the next thing after that.

### One sleep a bank, by the clock (tried, not in)

The reader was made to sleep once a bank, by the clock, until the bank's packets had all but come, and to read
the five transfers one after the other (a nap before the bank's first packet, or before its fourth so that the
resubmits fall while a packet is on its way). It was meant to save three sleeps a bank. There are not three to
save, and at 40 MS/s the reader was in step for a nap in only one bank of five.

| | 40 MS/s: thread, sleeps a bank | 20 MS/s: thread | 20 MS/s: wedges freed in a minute |
|---|---|---|---|
| As it is | 72 to 73.5 %, 0.57 to 0.71 | 56.1, 55.4 % | 124, 163 (105, 129 and 215 in three other runs of 50 to 63 s) |
| A nap before the first packet | 70.2 %, 0.58 | 54.2, 55.7 % | **967, 1108** |
| A nap before the fourth | not run | 53.8 % | 273 |

Two to three points of a core at 40 MS/s (at the same core clock) and none to speak of at 20 MS/s, for seven
times the wedges there. Every one was freed in place and no bank was lost for it, but it is the resubmit timing
"What sets the wedge off" warns of, and at 40 MS/s a wedge costs banks. Taken out again.

### The first wedge of every open

The pulse waits for the first wedge, and the Receiver that had seen it was gone with the next open of the
adapter: the app opens it anew after 30 s in the background, after a wedge the pulse did not free, after a
replug. So every open paid the 200 ms wait and the new start again, ~0.3 s of stream: 40 of 44 opens in the
logs of the week before, at 20 MS/s within a second of the watch beginning.

Now the process keeps it (`g_wedge_seen`), and a Receiver made after the first wedge has the pulse armed from its
first run. Tried with the receiver made to give up 20 s after each open (`WSDR_GIVE_UP_S=20`), which the app
answers as it answers a wedge that will not come free: four opens in each 80 s watch, by turns with
`WSDR_WEDGE_KEEP=0` (as it was).

| 20 MS/s, two watches each | First open of the process | The three opens after it |
|---|---|---|
| Kept | a wedge the host saw, 1.1 s in, one new start (both watches) | **none in 6 opens**; 20 to 52 wedges freed in place in each, no bank dropped |
| As it was | the same, 0.7 to 0.8 s in | **one in each of the 6 opens**, 0.5 to 1.4 s after the watch began |

At 40 MS/s the first wedge takes longer to come (a median of 9 s), and a watch each way with 20 s opens had one
wedge in its four opens, the process's first both times: nothing either way. With 40 s opens, kept: the first
open's wedge 20 s in cost its new start, and the one wedge the three opens after it met (38 s into the second)
was freed in place for two banks. As it was, the same evening: the second open lost 137 blocks in 5 s, went on
at 20 MS/s and had its host-seen wedge half a second later; the third fell apart for 15 s for another reason
(the stream thread began it on a middle core at 1.9 GHz, 83 % busy; 14 new starts, mostly framing). So no clean
pair at 40 MS/s. An open that begins armed is also what `WSDR_WEDGE_US=100` gave the 39 opens of the queue and
guard runs above, and none of those lost anything for it.

Not kept beyond the process, and not armed before a first wedge: an LG G7 streams for minutes without one, and
"The pulse waits for the first wedge" is about what the pulse does there from the start. Not run on the LG, where
it is on all the same: once the LG has had a wedge, at either rate, every later open of that run of the app
begins armed, at 40 MS/s as well (within one open that was so already). What an armed start costs there is what
`WSDR_WEDGE_US=100` against nothing shows, at 20 and at 40 MS/s, and that run decides whether the memory stays
on for it; if only 40 MS/s is the worse for it, the memory is to be kept per rate. `WSDR_WEDGE_KEEP=0` is the
way back.

## A framing fault costs its bank

2026-12-10. Proven without the adapter (below); not yet run on a phone.

What ended runs on the Pixel 8 Pro, read from the logs: the 28 one-minute HDZero watches of 2026-12-08/09
behind "The posted transfers of a 40 MS/s watch", and the evening of 2026-12-09 (57 analog and HDZero watches
at 40 and 20 MS/s, and two scans).

| What ended the run | 12-08/09: 251 new starts | 12-09 evening: 95 |
|---|---|---|
| A data packet where the bank's trailer was due (once a full transfer) | 168 | 22 |
| A trailer ahead of the count, by 1 to 6 banks (once by 25) | 40 | 4 |
| The burst rule: a fifth bank dropped, each within 64 banks of the one before | 24 | 14 |
| A trailer numbered 0 | 17 | 0 |
| The wedge the host saw (the first of a process), a transfer that came back with an error | 2 | 55 |

- **The hole a new start leaves** (HDZero's front end, "ms since the block before"): a median of 97 ms with 768
  transfers posted (n = 169, 79 to 121), 70 ms with 256 (n = 73). That is ~475 banks.
- **How often:** 5 to 76 a minute in the seven throttled runs at 768, none in the 17 cool ones; about one a
  minute at 256 with the phone cool. The LG G7+ had none in 25 runs, nor in 58 of the evening.
- **What it cost:** in the seven throttled runs the stream dropped 46,492 banks, and the 169 new starts' holes
  were ~80,000 more: 63 % of all that was lost.
- **A new start does not end a spell.** The run after one lasted a median of 1707 banks (350 ms; n = 162, none
  under 200 banks), and at least 9 % of the banks in those runs were dropped (20 to 27 % in several).

So the framing rules were ending runs that the stream itself got through, and each ending cost ~475 banks
where the fault was one to three.

**The trailer was in a stray.** Seven of the strays logged straight before "a data packet where the trailer
was due" were K x 1024 + 192 bytes long: 1216, 2240, 6336, 8384, 9408, 11456 and 12480 (192 is a trailer with
its descriptor). No other stray of those spells ended 192 past a multiple of 1024. Three began with a data
packet's descriptor: a packet cut at K, its trailer straight after it in the same transfer, which is the shape
recorded whole for K = 15360 ("The shapes a freed packet comes in") and the only K the stream looked for. The
other four began with sample bytes. A stray's first 24 bytes are logged, so the trailer at the end of these
seven is inferred, not seen. With the trailer skipped, the next bank's packets were counted as this one's until
one stood where the trailer was due.

**What the framing does now** (`BankAssembler` in `stream88xx.h`; the rule for handing a bank on is the same):

| What comes | Before | Now |
|---|---|---|
| A trailer at the end of a transfer, K x 1024 bytes before it | a stray, unless K = 15360 at the last data packet; a new start a bank later | the trailer ends its bank; that bank is dropped (`StreamStats::cut` if a cut packet came before it) |
| A data packet, or a full transfer, where the trailer is due | a new start | that bank is dropped unchecked, and the next one too (it did not begin after a trailer, so which packet its first one was is a guess); in step from the next trailer |
| A trailer 1 to 64 banks ahead of the count, more than the chip's skipped banks account for | a new start | the banks between are counted as dropped, with the bank in hand (its packets may be of several banks) |
| A short bank's early trailer | dropped, its number not read | dropped; its number is read where it is ahead, so the bank after it is in step |
| A trailer a second time (it reads as a short bank with no packets), or any short bank's trailer with a number the count cannot place | counted as a bank, the count one further on whatever the number; a new start at the next whole bank's trailer, one behind the count | counted as a bank; the bank after it is not handed on, and its trailer, though one behind, puts the count right |
| A data packet a second time, whole, straight after the first | a new start (it stood where the trailer was due); if the bank had also lost a packet, the bank handed on with a quarter of it wrong | skipped: the bank is whole, or a packet short and dropped |
| A fifth bank dropped close to four others | a new start | dropped like the others |
| A trailer whose stamps are no time: one of the five the stream goes by more than 1 s from when its bank was due (Play RX's `wifi-sdr-0006`: on Windows bank 8 of a run read 2^31 ticks late) | without pull request 61: judged by its times, so dropped as late if one is far after due, and handed on with times that are none if before; with it: dropped before it is judged late, counted apart (`StreamStats::bogus_stamps`), outside the burst rule | dropped before it is judged late, counted apart, and none of its times handed on; one of the banks the two limits below count, and a run they end on one says so |
| 50 ms of banks dropped in a row, none handed on between (244 at 40 MS/s, 122 at 20) | (the burst rule, after 5) | a new start |
| More than nine in ten of the last 200 ms of banks dropped by the stream (976 at 40 MS/s, 488 at 20; the ones the chip skipped are not among them) | (the burst rule, after 5) | a new start |
| A trailer numbered 0, behind the count, or more than 64 ahead; its counts of skipped banks or pulses lower than the trailer's before | a new start (lower pulses: 2^32 calls of the pulse counter) | a new start |
| A packet that is none of the stream's where a data packet is due; more than 256 strays in a bank | a new start | a new start |

Every bank lost goes through `StreamCfg::on_drop` as it happens, so `RxStatus::mid_drops` and the steps of
`BankMeta::seq` say what was lost, as before. The app's fallback sees dropped blocks where it saw restarts.

**The two limits on drops.** A new start is for a stream that hands on next to nothing, since it costs ~475
banks itself. Banks lost in a row cover the stream that hands on none. A stream that still hands on a bank now
and then begins that count again each time: fed one bank whole in fifty, the framing went on for as long as it
was fed, 98 % lost. No phone's log has such a stream (the spells on record lost 9 to 27 % of their banks), but an
HDZero watch in one would have had no way out: it has no 20 MS/s to fall back to, and the new start it used to
get after five drops was gone. So the last 200 ms of banks are kept, each handed on or lost by the stream, and
more than nine in ten lost ends the run: a new start then costs under a tenth of its hole in banks that would
have come. Banks the chip skipped are not in the count. They say the host paused, not that the stream is out of
step, and a new start does not mend a host. A bank dropped for a trailer stamp that is no time is: such stamps say
nothing of the host, and a run of nothing else would hand on nothing.

**A packet twice.** A data packet that is, byte for byte, the one before it in its bank is that packet sent
again, which a pulse does when it falls on a packet just as it has gone. Taken for the next packet, as it was,
it gave the bank a packet too many (a new start), or, where the bank had also lost a packet, stood in that
packet's place: four packets with their descriptor and a trailer in step, and a bank handed on with a quarter of
it wrong. Thrown in at random among eighteen other faults, that got a wrong bank out of one stream in three
(682 of 2000), and the old loop is open to it as well. Now the copy is skipped. The whole packet is compared,
which costs nothing (the next packet's first byte differs), and samples do not come twice: in five of the
app's recordings of both antennas, an empty channel and weak signals among them (gain 15 dB; the empty
channel's I takes 36 values), none of 351,558 packets began with even the two samples the packet before it
began with. No log shows whether whole copies come at all: the stream now says so when it skips one ("the
packet before it came again").

**A trailer twice.** The copy reads as a short bank that came with no packets, and is counted as one, which
leaves the count a bank ahead of the chip's. As it was, the next whole bank's trailer, one behind the count,
then ended the run. And if, before a whole bank came, a bank lost its trailer and the next came as its trailer
alone, that trailer's number agreed with the count by chance, and four packets of one bank were handed on
under the number of the next: the one wrong bank left in those 2000 streams once the copied packet was dealt
with, and again one the old loop hands on too. Now a short bank's trailer whose number the count cannot place
marks the count as a guess. The bank after it is not handed on, and its trailer puts the count right, one
behind or not: a trailer twice costs a bank. No new start on record was for a trailer one behind the count,
so none is known to have come twice.

**Without the adapter:**

- `kp_stream_tests` (ctest "stream", `native/tests/stream_tests.cpp`) builds the transfers of a run, breaks them
  in each of the shapes above and in the ones the stream already got over, and checks what is handed on and
  what is counted, at 40 and 20 MS/s, and in the gapped and synthetic layouts too (in a synthetic run the stream
  checks every byte it hands on against the host's pattern: the test checks that it sees a wrong byte, and sees
  none in a stream that slips and is put in step again). It then runs 620 streams with ~35 faults each, thrown
  in at random in spells, in the three layouts, in some from a run's first bank on, and in some with two faults
  on one bank: no bank comes out that is not, byte for byte, the bank of its number, and every bank the chip
  went through is handed on or counted. None of 520 ends its run. The other 100 also have trailers that come
  twice, and two of them end: a trailer twice next to a bank with a packet too many leaves the count two banks
  ahead, and nothing says so. A trailer stamp that is no time (each of the five, either way, at 40 and 20 MS/s,
  in the three layouts; at the limit and one past it; among a run's first banks; with another fault on its bank;
  50 ms of them in a row and one past): its bank is dropped and counted apart, the banks around it come out
  whole, and no time of it is handed on.
- The loop as it was, taken word for word from the stream, against the new class on the same transfers
  (`logs/rev40/scratch/usb-b/diff/olddiff.cpp`, kept with the review):
  - 604 streams of ~1900 banks with only the faults the old loop got over, the first banks of a run among them,
    at 40 and 20 MS/s, 100 of them gapped and 100 synthetic, and streams with no fault at all: the same banks
    out of both (number, bytes, stale, the chip's three times), the same counts of banks lost and of pulses
    before each bank, the same `StreamStats`.
  - the test's own 746 streams: the old loop went on in 62, and 48 of those are the same out of both. In 13 it
    handed on wrong banks, and in one the bank after a short bank's unplaced trailer, which the new class does
    not hand on; nothing else differs in those 14. In all, the old loop handed on 41 wrong banks in 40 streams
    (the copied packet in a lost one's place, the bank made of two after a trailer twice), the new class none.
    In the 684 where the old loop ended the run, the banks it had handed on by then (less the wrong ones) are
    the first of the new one's; the two handed on 7127 and 288,874 banks.
  - with pull request 61's rule on the stamps (`logs/rev40/scratch/pr61-port/diff`): against main's loop the same
    as above, the test's 146 streams with a stamp that is no time set apart; against pull request 61's loop those
    too, and the 604 streams of its own faults with such trailers among them (1436 banks): the same out of both,
    `bogus_stamps` among the counts. The new class ends 8 of them that the old loop goes on with, on its limits.
- Both under the address and undefined-behaviour sanitizers: no report.

**What it should show on the phone** (the gain is the checker's estimate, `logs/rev40/verify/usb-stream-1.md`,
not a measurement): on a throttled Pixel 8 Pro at 40 MS/s, new starts from 5 to 76 a minute to about none (the
trailer numbered 0 stays, ~7 % of them), and 40 to 55 % fewer banks lost. Not more, because the holes fell in
spells that drop a tenth to a quarter of their banks anyway: the 100 ms holes become scattered lost banks. Cool,
and on the LG G7+, nothing changes: they had no such new starts. A new start for "N of the last M banks lost"
would be news, since nothing on record comes near nine in ten.

## One spell, or loss kept up: what the lost-blocks fallback goes by

2026-12-10, from the logs of the evening before; the app goes by it since 2026-12-23 (`LostBlocksRule` in
`native/radio/fallback_policy.h`), after two weeks of only saying in the log what it would have done. This is the phones'
rule. The desktop app has another, `LossKeptUpRule` there: a computer loses a few blocks all the time, which would add up
to spells.

The rule before: 10 blocks lost within 5 s, past the first 10 s of a watch, however they came. What it fell back
on in the analog watches at 40 MS/s of 2026-12-09 (768 transfers posted), each go of lost blocks timed by the
stream's lines and the decoder's re-phases, and sized by the stream's counts, the re-phase itself (a hole of N
banks moves the line grid by N x 204.8 us) and the status line's totals:

| Watch | Lost before it fell back: blocks at seconds into the watch | Fell back |
|---|---|---|
| LG G7, `g7-an-base-1` | 6 at 3.4, 5 at 5.1, 9 between 5 and 10, **13 at 11.4** | 11.5 s |
| LG G7, `g7-an-base-2` | 9 at 8.1, 6 at 12.5, **16 at 14.4** | 14.5 s |
| LG G7, `g7-an-opt-1` | 11 at 0.9, 10 at 1.5, 8 at 5.6, 13 at 8.8, 1 at 12.4, 3 at 14.6, **12 at 37.2** | 37.3 s |
| LG G7, `g7-an-opt-2` | 15 at 0.8, 10 at 1.0, 10 at 3.1, 13 at 6.2, **14 at 18.7** | 18.7 s |
| LG G7, `g7-an-optoff-1` | 11 at 3.5, 11 at 4.5, 4 at 5.7, **11 at 30.7** | 30.7 s |
| Pixel 8 Pro, `px-usb-a-c40n1` | nothing for 63.6 s, then **23 within 0.28 s** | 64.0 s |
| Pixel 8 Pro, `px-usb-a-t40-1` | (a wedge's new start at 6.6 s) nothing, then **13 within 12 ms at 64.1** | 64.2 s |
| Pixel 8 Pro, `px-usb-a-pt1` | nothing; a wedge's new start at 20.7 s and **29 within 30 ms after it** | 20.9 s |
| Pixel 8 Pro, `px-usb-a-rf40` | (a wedge's new start at 22.4 s) nothing, then **15 within 0.17 s at 36.4**, a new start among them | 36.6 s |
| Pixel 8 Pro, `px-usb-a-k40f2`, second open | nothing, then **137 within 30 ms at 21.7** (stream thread on a middle core) | 21.8 s |

- **The LG G7** loses 4 to 16 blocks at a go, a pause of its USB host with the banks the chip then skips, every
  few seconds from the first second on: a spell of 10 or more in the first 10 s of every watch, and the next 2 to
  28 s after the one before. At 20 MS/s it lost nothing in the same watches, and had none of the 89 to 122
  blocks a second with old samples in them. Falling back was right there, whichever spell did it.
- **The Pixel 8 Pro, cool,** fell back in 5 of 26 watches of one to two minutes, four times on a single spell
  of 13 to 29 blocks with nothing lost before it in the watch. That is the fallback taking a watch to 20 MS/s for the
  session, with ~0.3 s without a picture, for what cost two hidden frames. The same on 2026-12-02 with 256
  transfers (`div-6`: one block, then 18 a second later, 14.7 s in).

Counting the polls that saw a loss, in place of the blocks (10 of the last 25, or 5), would not tell these
apart the right way round: the G7's watches never have more than two such polls in 5 s, so it would stay at
40 MS/s, and a rule loose enough to catch its one go every 8 s would fall back on the small losses a cool Pixel
has in about four of every nine 5 s stretches (the cool HDZero minutes of "The posted transfers of a 40 MS/s
watch": 1 to 9 blocks in each). What does tell them apart in these logs is whether a spell comes again.

**The rule:** a spell is 10 blocks within 5 s, as before. One spell is let pass; a second within 40 s of the one
before falls back. What is lost within a second of a spell's being noted is that spell. 100 blocks within 5 s
fall back at once. Spells are noted from the watch's first block, the grace included, but a spell only falls
back on blocks lost past the grace, so it falls back only at a moment where the rule before would have: it can
leave a fallback out or make it later, never make one.

| Watch | The rule before (replayed) | `LostBlocksRule` |
|---|---|---|
| LG G7, all five | 11.4, 14.4, 37.4, 18.8, 30.8 s | the same moment in each: a spell in the grace came before it |
| Pixel 8 Pro `c40n1`, `t40-1`, `pt1`, `rf40`, and `div-6` | 64.0, 64.2, 21.0, 36.6, 14.8 s | lets each pass, as far as its log goes |
| Pixel 8 Pro `k40f2`, second open (137 at one go) | 21.8 s | 21.8 s (more than 100) |
| Pixel 8 Pro `k40f2`, third open (18,879 blocks in 10 s from 7.5 s in; could not fall back) | 10.2 s | 10.2 s |

The watches of that table are in `kp_fallback_tests` (ctest "fallback", `native/tests/fallback_tests.cpp`), with the
rule case by case.

**In the field** (LG G7, two sessions, 2026-12-20 and 22): the watches at 40 MS/s fell back seven times by the rule
before, 12 to 213 s in, each on one pause of the USB host and 14 to 61 blocks. The first had not lost a block in three
and a half minutes, and went to 20 MS/s for a pause of 12 ms. `LostBlocksRule` lets all seven pass.

**Without a picture** (a Galaxy Tab S8+ 5G on 1.3.0, its owner's two USB checks of 2026-12-26, minutes apart on one plug-in;
battery saver on):

| A minute each | 40 MS/s, transmitter off | 40, on | 20 MS/s, off | 20, on |
|---|---|---|---|---|
| Blocks lost | 202 in 56 of the 60 s | 0 | 3 | 0 |
| RX DMA pulses | 180 | 0 | 251 | 0 |
| Longest wait for a block | 9 ms | 6 ms | 14 ms | 4 ms |

Auto would have left 40 MS/s after 17.6 s, and for the session: with the transmitter turned on later the picture came at 20.
So since 2026-12-26 spells count only beside a picture (there until a second after it was last seen); 100 blocks within 5 s,
and restarts, count as before. What is not counted is in the log's status lines alone ("dropped stream"). A phone that
does lose blocks with a picture, like the LG G7, leaves 40 a spell later than it did, on the second one beside the picture.
Why the link is worse without one is not known. The phone does less then ("A phone with nothing else to do wedges more"), but
at 40 MS/s the stream thread's core ran at the same 1.8 GHz both times.

**What the logs cannot say.** Each of these logs ends at 40 MS/s where the rule before fell back, a poll after the tenth
block: how long a spell goes on, and whether another follows within 40 s, is not in them. The 40 s is above the G7's
longest gap at the desk (28 s); the 100 is between the single spells (13 to 61) and a stream falling apart. The app's log
now has a line for each spell past the first 10 s that it lets pass ("one spell, let pass"): should most of them be followed
by a fallback within the minute, the rule gains nothing there. (A spell within the first 10 s says so instead.)

## A wedge the pulse does not bring back: the interface selected again

From two outside reports of 2026-12-17 to 20, by their app logs alone (fpvDROID issue 115 and PR 136): a Galaxy
Z Fold8 with a TP-Link Archer T3U Plus and a Pixel 11 Pro XL with an RTL8812BU (`0bda:b812`), both Android 17, at
40 MS/s. None of it was run here, and there is no kernel log from either phone.

- **The first run of an open stops within 50 banks.** On the Fold8 after every plug-in; on the Pixel after each
  of three plug-ins through the USB 3 switch (its first connection, already at USB 3, ran 4203 banks to its first
  wedge). At bank 48 part 3 in every watch that says where: 3 of 3 on the Pixel (main at 6f9343c) and 4 of 4 on
  the Fold8 (PR 136's build); at bank 47 or 48 after 4 of 4 plug-ins on the Pixel with the rework (below), each
  begun with the pulse armed, where that run of the app's first open, with the pulse still off (a scan), went 4414
  banks to its first wedge. Whether the pulse armed is what stops it there is not settled: on 1.0.2 the Fold8's
  first plug-in began with it off and its second with it on, and each gave 50 banks.
- **The pulse from the host does not bring the stream back there.** The one new start after it got no bank (the
  request pending again), and neither did any open after it: 23 in a row on the Fold8 and some 35 on the Pixel,
  each a whole bring-up with the bulk-IN endpoint's halt cleared.
- **With the interface selected again after the pulse it comes back.** PR 136 (lesharodin's) sends SET_INTERFACE
  for the claimed interface, alternate setting 0, once the reader's transfers are in: the host sets up its end of
  the interface's pipes anew, and the adapter stays open. On the Fold8: 9 wedges, the request taken 9 times, and
  the next start delivered 9 times of 9, ~0.4 s from the watch beginning to the stream back; runs then went to
  92877 and 185749 banks. On the Pixel, this branch as reworked (6c36d07, 2026-12-21, the PR's author's log),
  HDZero at 40 MS/s, four plug-ins through the USB 3 switch in one run of the app: 15 wedges (7 in the first
  connection's scan, then 1, 2, 1 and 4 after the plug-ins), the request taken 15 times, the next start delivered
  15 times of 15, no open of the adapter again; 0.45 to 1.8 s from the watch beginning to a stream that lasted, and
  720p60 locked at 60 fps after those plug-ins it was left in long enough to say. On main the day before it had
  come back after none of three. In place of the pulse, SET_INTERFACE freed none of 13 on the Pixel 8 Pro ("The
  pulse that frees a wedge"): it is the second of two, and a run that ends on a wedge now does both, on every host.
- **On the Pixel 8 Pro, which the pulse alone frees, the second request changes nothing** (2026-12-20: this
  branch and main at 81a07e2 by turns as one test copy, no transmitter). With the onboard pulse off
  (`WSDR_WEDGE_US=0`), so that every wedge is the host's to free, in two 75 s watches each at 20 MS/s: 231 wedges
  with it, the request taken every time and the stream back at the next start after 228; 227 without it, back
  after 225. The others took an open, which brought the stream back each time. Banks delivered a second: 1227
  and 1369 with it, 1119 and 1340 without. At 40 MS/s, 12 of 12 and 2 of 2. Ordinary watches at 20 and 40 MS/s
  and five opens 20 s apart (`WSDR_WEDGE_KEEP=0,WSDR_GIVE_UP_S=20`) went alike on both. Transfers that came back in
  error, most at an open's start ("USB errors and run-to-run variation on the Pixel 8 Pro"): 5 in 13 opens with
  it, 3 in 11 without.
- **Not in: the pulse armed from the first run of every receiver on Android,** which PR 136's build also had. It
  is what the Pixel's three failures on main began with (the process had seen a wedge), and with it the Fold8's
  first run still stopped at bank 48. "The first wedge of every open" has why it waits for a first wedge.
- **kepyur on the same Pixel and adapter** (wifi-sdr without this patch: no pulse from the host, RXDMA_EN cycled
  in place at a start, the onboard pulse off until an open's own first wedge) went past bank 48 after 2 of 2
  plug-ins, wedged at bank 1089 and at bank 156, and a plain new start brought the stream back both times. Why
  its first run gets further is not known.
- **Left on the Fold8:** `adapter lost: bulk-IN status 1` (a transfer error) four times in ~100 s of stream, 5
  to 39 s into a run, each answered by a whole open (~2 s; 12 s once, two opens failing on a control read). Two
  came 0.1 s and 3.6 s after a burst of onboard pulses with strays and doubled packets. The cause is not known,
  nor whether 1.0.2 would do the same there, which never streamed that long on it. The next section goes on from here.

## A USB link that fails under the stream

From the Fold8's app log of 2026-12-22 (fpvDROID issue 115; main at a485d769, analog R1 at 5658 MHz, 167 s from the
first open to the save). Again a log alone: nothing was run here, and it has no kernel lines.

- **What came.** Nine wedges, each brought back at the next start. Beside them bulk IN failed 11 times: 4 times with
  libusb status 5 (no device), where the Receiver's one question to the chip was answered and a new start brought
  the stream back in ~0.3 s (one failed again 0.6 s later); 7 times the question was not answered, status 1 (a bus
  error) in each, and the adapter was given up as lost and opened again.
- **What it is, by the signs.** Closing the adapter after such a loss, the app no longer held its interface
  (`libusb_release_interface` -99, the ioctl refused with something other than ENODEV), though Android told of no
  detach or attach; after a real unplugging it is -4 with a detach, and after a plain wedge there is no error. That is
  what the kernel resetting the port under an open device leaves, as wifi-sdr saw for a failed wake-up from U2
  (FINDINGS "USB 3 link sleep"). The link's sleep is not the reason here: the phone has U1 and U2 off. That the
  device kept its address says nothing: on this phone it has the same one after a real replug.
- **Not the sample rate, by this log.** 4 losses and 2 restarts in 81 s of 40 MS/s, 3 and 2 in 37 s of 20 MS/s (after
  the app had fallen back, so after bad spells). Nor the stream alone: two opens failed half way through the
  bring-up, 0.8 s in, with nothing streaming. The plug, the OTG adapter and the port are left; not told apart.
- **What a loss cost.** 48 s of the 167 without a stream: 1.8 s where the open worked at once, 5.6 s where it failed
  first, and 10 to 12 s from the fourth loss within two minutes on, which the app takes for a failing radio
  (`LOSS_REOPENS`) and waits 10 s for.
- **How soon the chip is back.** In 5 of the 7 the app closed the adapter 0.04 to 0.16 s after it had seen the loss,
  and the chip took its power-off sequence on the same handle; in the other 2 it closed within 3 ms, and the chip did
  not answer yet.
- **So a run that failed now waits for the chip,** up to 500 ms, and starts again on the open adapter
  ([README.md](README.md), "A USB link that fails under the stream"). It does nothing about the link's failing.
  Not run on the Fold8 yet. What to look for in its log: `session: bulk-IN status 1: the chip answers after N ms`
  (only where it did not answer at once), `session: 0xFF08 reads 1b, as after a reset of the USB port` (up to v1.2.0
  `session: the USB port was reset under the adapter`), `session: interface selected again (libusb 0)`, and whether
  banks come after them; `no answer from the chip in` is a loss as before.

MEASURED on the LG G7+ (2026-12-22, `0bda:b812`, analog R1, no transmitter, runs of ~50 s; the change as it first
stood, 2a2f3969, which told a failed link by the kind of error and not by the chip's register) with a test copy that reset
its own USB port every 5 to 8 s of stream (USBDEVFS_RESET on its fd, from another thread) and could go back to the old
way by a switch:

- **A port reset is what the Fold8's faults look like.** With nothing else forced, broken packets and then bulk-IN
  status 5, no detach, the chip answering 2 to 3 ms after the fault was seen (the reset itself took 0.16 s): 4 of 4.
- **The reset does let the link sleep again:** 0xFF08 read 1b after it where `open()` had left 03, and 03 again after
  `Session::relink`. That cost the old way stale banks for the rest of the open on this phone, which has U1 on: 636 and
  615 in two runs of five resets, against 1 and 0.
- **The loss,** bulk-IN status 1 forced and the chip kept silent for 0.3 s from the reset, at 40 MS/s, two runs each by
  turns:

  | | Lost | From the reset to the next bank |
  |---|---|---|
  | Asked once, as before | 8 of 10 | 3.0 to 3.2 s (6), 13.1 s (2, the fourth in a run); not lost: 0.45, 0.67 s |
  | Waited for | 0 of 12 | 0.39 to 0.42 s (10); 0.70, 0.77 s with a wedge in the first start after it |

  At 20 MS/s 5 of 5 came back in place, and 9 of 9 on Auto, through its fallback to 20 MS/s: a retune after a
  recovery works.
- **A chip that stays silent** (2.5 s) is still a loss: `no answer from the chip in 504..510 ms`, then the open; 3.6 to
  3.7 s to the next bank, the half second more than before.
- **A reset took Auto to 20 MS/s for good.** On Auto the fourth reset, 20 s into the watch, was followed by 21 blocks
  lost within 80 ms of the new start, and that is the fallback's evidence against 40 MS/s. Before, the open that
  followed a loss gave the watch a new grace of 10 s, and cleared a fallback; a start in place did neither. So a reset
  of the port now begins the grace anew and what was counted is forgotten (`FallbackPolicy::port_reset`). It is told
  by the chip: 0xFF08 read 1b after all 30 resets in these runs, where `Session::open` had left 03 (wifi-sdr's FINDINGS
  have 19 after a reset on AMD's xHCI and on a Pixel 8 Pro, which do not ask for the link's sleep).

MEASURED again on the LG G7+ the same day with the change as it is now (merged with main ff8e6643, and 8e90a31e from
the question after each tune on; the same adapter and channel, no transmitter), the test copy also logging 0xFF08 at every recovery and tune, 25 to 60 s a run:

- **43 of 44 resets came back in place,** 40 of them under the stream and 4 inside a tune. With status 1 forced and the
  chip silent for 0.3 s, 0.42 to 0.60 s from the reset to the next bank, and 0.66 to 1.03 s where the first start after
  it stalled; with nothing forced, 0.28 to 0.42 s. That is ~0.05 s more than before, for the tune after each. The other one: a
  run with the onboard pulse off (`WSDR_WEDGE_US=0`), where the start stalled twice and the app opened the adapter
  again, the rule for that as it was; 4.1 s.
- **The chip tells a reset from a stall every time.** 0xFF08 read 1b at all 43 recoveries after a reset, and 03 at all
  14 after a stall.
- **Auto stayed at 40 MS/s** through resets every 5, 12 and 13 s, in runs that lost 118 to 482 blocks.
- **A reset inside a tune may fail nothing.** One of the first two was only waited out: the tune returned, the next run
  streamed, and with the link's sleep on 39 stale banks came within 2 s. So the Receiver asks the chip after every
  tune (`Session::port_reset`): the next two were seen, and that run ended with none stale.
- **The new start after a reset often begins with a burst of stalls** that the onboard pulse frees, 70 to 330 pulses and
  40 to 200 blocks lost at one go, with this change as with its first form; the runs that opened the adapter again had
  none. Why is not known.
- **A chip silent for 2.5 s** is lost as before, 3 of 3: 3.5 to 4.0 s to the next bank.

### A phone where the chip's mark of a reset does not clear

From the app log of a Galaxy S24 Ultra (SM-S928B, Android 17) with a TP-Link Archer T4U v3 (`2357:0115`), 2026-12-23,
v1.2.0, and from the logs and the word of its owner on the test builds that followed. Nothing was run here, and the logs
have no kernel lines.

- **No tune was let through.** 64 opens, 34 of them good, and no stream kept after any: `retune to channel N keeps
  failing: the USB port was reset as it tuned`. 0xFF08 had its bits set at all 151 recoveries, never clear.
- **They were not resets.** Five came 27 to 40 ms after the one before, whose recovery had cleared the bits, with no
  transfer failing between; the kernel's reset of a port takes longer than that by itself, and took 0.16 s on the G7.
  Most of the others came every 0.22 s, which is the Receiver's own pause after a failed tune and the next tune.
- **v1.1.0, which does not ask, streams on the same phone and adapter** (its owner, the same day: "noisy lines", and
  about 90 % on its USB reading, which is the share of the banks that arrive).
- **The bits do not stay clear** (a second log the same day, a test build that tunes once more and then no longer goes by
  them: `tune_over_reset`). 0xFF08 read 19, straight after the clear in 2 opens of 4, and within ~0.15 s of it in the
  other 2, again 20 ms after the next clear. What sets them is not known, nor whether it is the phone or the adapter. 19
  is what hosts that do not ask for the link's sleep leave there (1b on the G7, which does).
- **One is still taken for a reset** in an open whose stream fails before its first tune: 1 of those 4, on a stall 0.09 s
  after the open. The tune that follows finds the bits out.
- **With the check out of the way it streams** (its owner, the same evening, one build after another, the adapter plugged
  in anew for each and other copies of the app closed, as asked): #158, v1.2.0, #169 and main at a20f82de, each with this change. So
  do v1.1.0 and three commits between it and #158, which never asked.
- **Two sessions before that lost over 99 % of the banks,** at 40 and at 20 MS/s alike, with 4400 to 6100 onboard pulses a
  second, 4 of 8 and 4 of 10 opens failing. Not the code: the first was that of the last build above. Nor the recovery: the
  second went by v1.1.0's (nothing sent but the pulse) for 60 s and then by `Session::relink`, 0.1 % of the banks with the
  one, up to 0.7 % with the other. The adapter left the bus twice in each. The connection, or another copy of the app at the
  adapter: not told apart.
- **Beside it,** 30 of the 64 opens failed in the bring-up, on a control transfer in all but two of them, as two did
  on the Fold8.

MEASURED on the LG G7+ (2026-12-23, `0bda:b812`, analog R1, no transmitter there, PR 177 at e524565d) with a test copy that
reset its own USB port as in the runs of 2026-12-22, and that could set the two bits in the chip itself each time before it
was asked, which is this phone's fault made on another. 14 runs of 14 to 58 s:

- **Real resets are still told:** all 43 under the stream counted, and none of the 14 stalls taken for one. 0.26 to 0.84 s
  from the reset to the next bank, half of them within 0.47 s. Auto stayed at 40 MS/s.
- **A reset inside a tune,** 5 times: 1b after it, the link set up again, tuned once more, 03 after that, and not counted.
- **The mark set falsely:** at open it was given up there and then; from the second question on, after the second tune of the
  watch's start. Either way it streamed, 6 port resets forced after that came back in 0.41 to 0.84 s, and none was counted.
  With the bits held set this phone's link sleeps (it asks for U1; the S24 Ultra does not): 114 to 549 stale banks a run,
  against 0 to 3.
- **3 of the 49 resets under the stream have no next bank.** One run ended first. One, with the onboard pulse off
  (`WSDR_WEDGE_US=0`), stalled twice and the app opened the adapter again, the rule for that. In one the start after the
  reset stalled, and selecting the interface again took 8.1 s in place of ~0.02: the app gave up after 4 s without samples,
  the adapter dropped off the bus and was back 0.4 s later, for Android to ask its permission again. The driver sends the
  same there as before PR 177. None of the 15 stalls in the logs of 2026-12-22 took longer than 0.03 s; why is not known.
