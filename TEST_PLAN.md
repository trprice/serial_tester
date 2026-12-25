# Test plan

What to measure next, and why. Results go in `RESULTS.md`; `README.md` explains the existing
timings.

## Questions to answer

1. How can a program be sure a serial message has actually made it to the wire?
2. How long does that take?
3. How does the way a C++ program handles serial I/O change that time?
4. How far do results from FTDI USB adapters carry over to other hardware, such as National
   Instruments (NI) cards in embedded computers?

## Where things stand

From the runs of 2026-12-21 and 2026-12-22 (271-byte frames, 115200 8N1, FT232R both ends):

| Finding | Status |
|---|---|
| Linux `write` returns in about 25 µs for a frame that needs about 23.5 ms | Measured |
| Windows `WriteFile` completes at about 16.6 ms, with about 80 bytes still to send | Completion time measured; bytes left calculated |
| The event character on both ends cuts the round trip by 0.87 ms | Measured, one run per setting |
| 96 to 98% of the round trip is wire time | Calculated from the baud rate |
| Main end "on wire" time, 23.524 ms | **Not measured.** Every value is the baud-rate floor |
| Responder "on wire" time, 23.8 to 24.0 ms | Reported by the driver, with no independent check |

### Known weaknesses

- **The Linux drain status is cached.** For `TIOCSERGETLSR`, `ftdi_sio` returns the
  transmitter-empty bit from the last USB packet the chip sent ([ftdi_sio.c], `get_lsr_info`
  and `ftdi_process_packet`). The note in `RESULTS.md` that a
  stale status "can only make a report late" holds for 271-byte frames at 115200 with a 1 ms
  latency timer. A short frame, a longer timer (test 6) or a higher baud rate (test 5) may
  instead see the "empty" left over from *before* the write. That is inferred from the source,
  not measured; tests 4 to 6 check it.
- **`tcdrain` is a better check on FTDI, but coarse.** It asks the chip directly
  ([ftdi_sio.c], `ftdi_tx_empty`), then waits at least one kernel tick between checks
  ([usb-serial generic.c], `usb_serial_generic_wait_until_sent`).
- **The early drain reports are not fully explained.** The two causes in `RESULTS.md` add up
  to about 0.125 ms; the earliest report was about 0.15 ms early, before any USB start delay.
- **The baud-rate floor is slightly long.** It uses 115200, while the divider gives 115,385:
  23.487 ms, not 23.524.
- **The data is thin.** Runs have 100 samples in a fixed order. The log has per-message on-wire
  and round-trip times, but the write, drain and turnaround parts survive only as
  avg/min/max.

## What to build first

| | Change | Needed by |
|---|---|---|
| A | **CSV output:** one row per message with every timestamp, frame size, baud and settings | 4 to 8 |
| B | **Percentiles** in the summary: p50, p90, p99, p99.9 and standard deviation | 6 to 8 |
| C | **Sweeps** over payload size and baud rate, in random order, with the seed recorded. The ends run on separate machines, so see tests 4 and 5 for what can be shuffled | 4, 5 |
| D | **Selectable drain method:** current status polling; `tcdrain` straight after the write; `tcdrain` after sleeping until the calculated finish; calculation only | 4, 8 |
| E | **Selectable write style:** one write, fixed-size chunks, byte by byte; blocking or on a writer thread | 8 |
| F | **Switches for test 8:** arm the Windows drain event or not; log each message in the timed path or after it | 8 |

Tests 1 to 3 need none of these. Each change needs unit tests and the checks in `AGENTS.md`.
E changes the rule that the main thread does all writing, so update `AGENTS.md` with it.

## Rules for every run

- Write the prediction down before running. Record a failed prediction as well.
- Change one thing at a time, and randomise or interleave the order.
- Repeat each setting at least three times. Use 100 or more samples for averages and 10,000
  or more for p99.9. At 115200 with the default messages and interval, 10,000 round trips
  take about 16 minutes.
- Record the commit, build type, OS, driver version, latency timer, `event_char`, cable length
  and machine load.
- Label each number **measured**, **driver-reported** or **calculated**.

## Tests

### Did it reach the wire, and when?

**1. Loopback on one adapter**

- *Why:* an echo is timed on the same clock as the write, so it gives a measured upper limit on
  the time to the wire. The baud-rate time is the lower limit.
- *Do:* stop both programs and disconnect the *other* adapter's two pairs from the junction,
  not the one under test: a stopped program may leave its driver on. Then wire the adapter
  under test's Tx+/Tx- to its own Rx+/Rx-, with one 120 Ω across the joined pair. With the
  analyser modules fitted, joining the pairs at the junction puts both modules' resistors on it
  (60 Ω, the normal load for two terminators); that is fine, or take one module off for the
  test. Set `reply_timeout_ms = 200` and run a main instance on the machine whose adapter is
  under test. Do this for each adapter and OS.
- *Expect:* "no reply" for every message and exit code 2, because nothing answers. Read the
  "own echo" line.
- *Predict:* with a 1 ms latency timer (on Windows, set it in Device Manager first), the echo
  arrives no more than about 1.5 ms after the calculated wire time.

**2. Logic analyser on the pair**

- *Why:* this is the only independent view of the wire, and the reference for every other test.
- *Equipment:* see [Logic analyser setup](#logic-analyser-setup).
- *Do:* capture both directions of a normal run. Measure:
  - the real baud rate and frame duration
  - any gaps between the 64-byte USB packets
  - the responder's turnaround on the wire
  - the span from the request's first start bit to the reply's last stop bit
- *Use:* software round trip minus that span is the main end's send plus receive overhead. No
  clock synchronisation is needed.
- *Predict:* 115,385 baud, a 23.487 ms frame and no gaps. This also shows whether the early
  drain reports are wrong or the data really leaves early. Matching a single drain report to
  the wire needs a marker both can see, such as a GPIO pin toggled by the program. A PC has no
  fast GPIO pin, and toggling RTS on a USB adapter adds about 1 ms of USB delay, so leave this
  for later; the rest of the test doesn't need it.

#### Logic analyser setup

**What it needs to do**

- *Sample rate:* 115200 baud needs only a few MHz. Even at 24 MHz an edge is timed to about
  0.04 µs, far finer than the 0.1 ms effects being measured. At 3M baud, 24 MHz gives 8 samples
  per bit: enough to decode, with little margin.
- *Channels:* two, one for each direction of the four-wire wiring. A third is useful later for a
  marker.
- *Long captures:* cheap analysers stream to the PC instead of storing samples on the device.
  For 115200 runs, sample at 4 to 8 MHz and keep other USB traffic off that port.

**Options**

| Option | Rough price | Fit |
|---|---|---|
| 8-channel 24 MHz clone (HiLetgo, KeeYees) with sigrok/PulseView | under £10 for two ([cheap clones]) | Enough for 115200 and 1M; marginal at 3M. Check the listing's input range: many cheap analysers take 0 to 5.5 V, which suits both 3.3 V and 5 V modules |
| Kingst LA1010 (16 channels, 100 MHz) | check | Handles 3M comfortably. Streams to the PC, with no memory of its own. Use Kingst's own software: sigrok lists it as untested and needs firmware taken from that software ([sigrok Kingst]) |
| DSLogic Plus (400 MHz, on-device memory) | between the Kingst and the Saleae | More than these tests need |
| Saleae Logic 8 | about $400 ([Saleae at Jameco]) | Inputs take ±25 V, so it can probe one RS-485 wire directly. The most polished software |

**Choice:** a cheap clone and two MAX3485 modules, with sigrok/PulseView. That covers 115200
and 1M, which is most of the plan. For 3M, add a Kingst LA1010 with Kingst's software, or a
DSLogic.

The prices are from a blog post and one store page, not current listings; check them before
buying. The [buying guide] compares other analysers but gives no prices.

**Connecting it to RS-485**

A cheap logic analyser can't read the differential pair directly ([Saleae differential]).
Convert each pair to a logic signal first, with one MAX3485 receiver module per pair
([sigrok Modbus], [RS-485 forum thread]).

The bench today: each pair has a single 120 Ω resistor across + and - at a lever-connector
junction, with the main adapter's wires on one side and the responder's on the other.

```
 MAIN (COM8)                 junction                RESPONDER (/dev/ttyUSB0)

   TX+ o───────────────────────┬───────────────────────o RX+
                            [120 Ω]
   TX- o───────────────────────┴───────────────────────o RX-

   RX+ o───────────────────────┬───────────────────────o TX+
                            [120 Ω]
   RX- o───────────────────────┴───────────────────────o TX-

   GND o───────────────────────────────────────────────o GND
```

With the modules, each resistor comes out and a module takes its place on the same two
points. The module's own 120 Ω resistor becomes that pair's only terminator, so the line is
terminated exactly as before. A single terminator in the middle is fine for a cable of a metre
or two, which is electrically short even at 3M. On a longer cable, check the edges with the
analyser, and record the cable length either way.

```
 MAIN (COM8)                 junction                RESPONDER (/dev/ttyUSB0)

   TX+ o───────────────────────┬───────────────────────o RX+
                          A ┌──┴──────────┐ RXD ──> analyser CH0 (requests)
                            │  module 1   │ EN ──> GND, TXD unconnected
                            │  (120 Ω)    │ VCC <── 3.3 V
                          B └──┬──────────┘ both GNDs ──> common ground
   TX- o───────────────────────┴───────────────────────o RX-

   RX+ o───────────────────────┬───────────────────────o TX+
                          A ┌──┴──────────┐ RXD ──> analyser CH1 (replies)
                            │  module 2   │ EN ──> GND, TXD unconnected
                            │  (120 Ω)    │ VCC <── 3.3 V
                          B └──┬──────────┘ both GNDs ──> common ground
   RX- o───────────────────────┴───────────────────────o TX-

   GND o───────────────────────────────────────────────o GND ── common ground,
                                                               analyser GND
```

1. **Check each module unpowered** before fitting it. These boards have pins marked RXD,
   TXD, EN, VCC and GND, often with no datasheet.
   - About 110 to 120 Ω between A and B; bias resistors can pull it a little below 120. Much
     lower (60 Ω, say) means a second resistor or a fault: don't fit it until you know why. If
     there is no resistor, keep the bench's 120 Ω in place for that pair.
   - RXD reaches the chip's pin 1 (RO) and TXD its pin 4 (DI). Boards name these from
     different sides; if they are the other way round, take the signal from the pin that
     reaches pin 1 and leave the other one unconnected.
   - EN connects to both DE (pin 3) and /RE (pin 2). If it reaches only DE, find what /RE
     connects to: at GND already, nothing is needed; anywhere else, use another module rather
     than grounding it.
   - Whether the GND beside A and B and the GND beside the logic pins are joined. If they are
     not, the board is isolated and both need connecting.
2. **Wire each module to listen only.**
   - A to the + wire and B to the - wire, at the junction, with short leads.
   - EN to GND: the driver is off and the receiver on, so the module never transmits.
   - Leave TXD unconnected; it feeds the driver, which is off.
   - VCC to 3.3 V, so RXD gives a 3.3 V signal. Cheap analysers usually have no supply pin, so
     use a 3.3 V regulator, a bench supply or another board's 3V3 pin, with its ground on the
     common ground, and keep the modules powered for the whole run. RXD to the analyser.
3. **Join all the grounds:** both adapters (already joined by the cable's ground wire), the
   modules' ground beside A and B, their logic ground, and the analyser. Never clip the
   analyser's ground lead to A or B.
4. **In PulseView** ([PulseView tutorial]), add a UART decoder on each channel at the run's baud
   rate and framing (115200 8N1 so far).
5. **Check polarity and idle.** Makers disagree on which of A and B is +. If a channel idles
   low or decodes as garbage, swap that module's A and B. A request should decode as STX, `Q`,
   then hex digits. Then confirm both RXD lines sit high and quiet between frames, and that a
   normal run still reports no corrupt frames: the modules must not disturb the link. Noise
   between frames, or a line that idles low whichever way round A and B go, means the pair is
   undriven when idle and needs bias resistors.

**3. Failure cases**

- *Why:* shows what each signal does *not* prove.
- *Do:* repeat a run with (a) the pair unplugged, (b) the responder powered off, and (c) the
  responder at the wrong baud rate.
- *Predict:* the write and drain still report success in all three. Only a valid reply, with
  the right CRC and sequence number, proves delivery.

### How long does it take?

**4. Payload sweep** (needs A, C, D)

- *Do:* use frames from 16 bytes (the minimum, a 1-byte payload) to 1,039 bytes. Include sizes
  either side of each multiple of 64. Repeat on Linux with each drain method.
- *Reply size:* the responder sends its own `response`, whatever the request's size, so the
  round trip mixes a changing request with a fixed reply. Analyse the main end's write and
  drain times, which depend only on the request. For round trips, set the responder's
  `response` to the same size and run one size per block, restarting the responder each time.
- *Predict, Windows:* `WriteFile` time climbs in steps, because the last USB packet is
  accepted once the chip's 128-byte transmit buffer ([FT232R datasheet]) has room for a
  full 64-byte packet. That fits today's 16.6 ms for 271 bytes; room for only the last
  15 bytes would give 12.4 ms. The test confirms which:

  | Framed bytes | Predicted completion at 115200 |
  |---|---|
  | up to 128 | near 0 |
  | 129 to 192 | 5.5 ms |
  | 193 to 256 | 11.1 ms |
  | 257 to 320 (includes today's 271) | 16.6 ms |
  | 321 to 384 | 22.2 ms |

- *Predict, Linux:* false "drained" reports jump for frames up to about 128 bytes with status
  polling, and disappear with `tcdrain` called straight after the write, apart from any within
  about 0.15 ms of the floor (the fast baud rate and early "empty" in `RESULTS.md`). `tcdrain`
  after a sleep to the calculated finish can't be judged this way: the program flags a report as
  early only when it comes before that same finish, so it never would. Judging it needs a
  marker the analyser can see (test 2), so it stays unverified until there is one.

**5. Baud sweep** (needs A, C)

- *Do:* use 9600, 115200, 1M and 3M. First confirm that both adapters' transceivers and the
  cable support the top rates.
  The program can't change the responder's baud rate, so run one baud rate per block, with
  both ends set by hand. Shuffle the order of the blocks, record it, and repeat each block.
  In each block, use test 4's frame sizes, with the responder's `response` matched where the
  round trip is fitted.
  Set `reply_timeout_ms` above the request and reply times plus 100 ms. At 9600 a 1,039-byte
  frame takes 1.08 s, so with a matching 1,039-byte reply the default 2000 would time out.
- *Use:* fit time against bytes. The slope is the wire and the intercept is the fixed cost of
  USB, driver and program.
- *Predict:* the fixed cost stays about the same, so it dominates at high baud rates.

  | Baud | 271-byte frame |
  |---|---|
  | 9600 | 282.3 ms |
  | 115200 | 23.5 ms |
  | 1M | 2.71 ms |
  | 3M | 0.90 ms |

**6. Latency timer and event character** (needs A, B)

- *Do:* run timers of 1, 2, 4, 8 and 16 ms with `event_char` on and off. On Windows set the timer
  in Device Manager. On Linux set `low_latency = false`, replug the adapter, write
  `/sys/class/tty/ttyUSB0/device/latency_timer` as root. Reading the file back shows only the
  driver's copy, and opening the port resets the chip, so confirm the timer from the data: the
  round-trip shift, or the analyser. Like `event_char`, the file is writable only by root
  ([ftdi_sio.c], `DEVICE_ATTR_RW`); a udev rule like the one in `README.md` lets a normal user
  write it.
- *Predict, off, timers of 1, 2 and 4 ms:* each timer millisecond adds about 0.5 ms on average,
  per end. The timer runs out before the 62 data bytes of a USB packet fill, which takes
  5.4 ms at 115200 ([AN232B-04]), so the chip sends on the timer and the last byte waits half
  a period on average.
- *Predict, off, timers of 8 and 16 ms:* a full buffer, not the timer, sends most of the frame.
  The last 23 bytes of a 271-byte frame (4 × 62 + 23) take 2.0 ms and then wait for the timer.
  If a full-buffer send restarts the timer, the wait is about the timer minus 2.0 ms on every
  frame, with little spread. If it doesn't, the wait varies from frame to frame. This test
  shows which.
- *Predict, on:* the average stays nearly flat, with a tail. The chip ignores an event character
  that lands first in its buffer ([AN232B-04]). With a 1 ms timer about 11.5 bytes arrive per
  period, so that should hit about 9% of frames per end.
- *Follow-up:* end each frame with two `ETX` bytes. If the first lands first in the buffer, the
  second should trigger the send. The parser already ignores the extra byte. It costs
  0.087 ms of line time per frame. Predict that most of the tail goes away.

**7. Tails under load** (needs A, B)

- *Do:* take 10,000 or more samples on an idle machine, then with the CPU busy, then with other
  USB traffic.
- *Use:* report p50, p99, p99.9 and the maximum. For a time-bound control loop the worst case
  matters more than the average.

### How does the C++ affect it?

**8. Compare handling styles** (needs A, B, D, E, F)

Compare each against the current program, one at a time. The program can't measure time to
the wire itself: on Windows its "on wire" figure is always the write call's start plus the
calculated wire time. The analyser can't see the program's write call without a marker (see
test 2), so where a row predicts the same time to the wire, check it with the echo (test 1) or
the round trip as a proxy. Set priority from outside the program: on Windows `start /realtime`
from an administrator prompt (without one it quietly gives High), on Linux `sudo chrt -f 50`.
Record the priority actually in effect.

| Compare | Predict |
|---|---|
| One write vs. chunks vs. byte by byte | Byte by byte is much worse on Windows, where each write is waited for |
| Blocking on drain vs. a writer thread | Same time to the wire; the caller gets back 17 to 24 ms per message |
| Status polling vs. `tcdrain` vs. calculation only | Different accuracy, same time to the wire |
| Arming the Windows drain event for every write vs. not arming it | Saves part of the 0.11 to 0.13 ms before `WriteFile`. That figure is the hand-off time minus the OS-write-to-wire time in the 2026-12-22 runs (0.153 ms on 2026-12-21), so it also covers building the frame; how much is the drain event is a guess |
| Logging between messages vs. in the timed path | Affects the tail more than the median |
| Normal vs. real-time priority | Helps the tail, mainly under load |
| Debug vs. Release | Microseconds; lost in the wire time at 115200 |

### Does it carry over to other hardware?

**9. NI and native UARTs**

Repeat tests 1 to 5 on a card without USB. Keep the baud sweep within the card's limit: NI lists
1M for the RS-232 8430 and 8432, 3M for the RS-485 8431 and 8433, and 2M in 2-Wire Auto mode
([serial specifications]). The same document gives the NI 9870 921.6 kbps and the NI 9871
3.6864 Mbps. Both make 3.6864 Mbps / (prescaler × divider), to within 2%, with a prescaler of
at least 4. That formula tops out at 921.6k, which doesn't fit the 9871's listed maximum, but
either way no whole divisor gives 1M or 3M within 2%. Pick rates the module can make. The
program opens only `COMn` and `/dev/...` ports: NI-VISA, or a 987x that doesn't show up as one
of those, needs a new driver class. What should change:

| | FTDI USB | NI PXI/PXIe 843x | NI 987x (cRIO) |
|---|---|---|---|
| Transmit buffer | 128 bytes | 128 bytes | 64 bytes |
| Time to empty it at 115200 | 11.1 ms | 11.1 ms | 5.6 ms |
| "Empty" status | Cached, or a USB request | Read live from the UART by Linux's standard driver | To find out |
| Receive delay at the end of a message | Latency timer or event character | Typically a 4-character FIFO timeout, about 0.35 ms at 115200 | To find out |

- *Predict:* "write complete" can still be early by up to one FIFO. The gain over USB is modest
  at 115200 and large at high baud rates, because the FIFO timeout shrinks with the baud rate
  and USB overhead does not.
- Test each driver separately: NI-Serial on Windows, the Linux kernel driver, and NI-VISA if it
  is used. NI's USB adapters still have USB in the path.
- On two-wire RS-485 use NI's 2-Wire Auto mode, so the hardware switches the transceiver.
- On a cRIO, find out whether the FPGA can timestamp the line itself.
- With no NI hardware to hand, a PCIe serial card or a single-board computer's own UART tests
  the same "no USB" idea.

Where these come from:

- **Transmit buffers:** the [FT232R datasheet] and NI's [serial specifications]. The 64 bytes for
  the NI 987x is from a search summary of the [CompactRIO overview]; check it before publishing.
- **Live status:** [serial_core.c] (`uart_get_lsr_info`). [8250_pci.c] lists NI's RS-232
  8430 and 8432 cards but not the RS-485 8431 and 8433, so check which driver those use.
  [8250_ni.c] drives NI's own 16550 UART, but it matches ACPI IDs (`NIC7750` and others), so
  it is for UARTs built into NI controllers, not plug-in cards.
- **Early "write complete":** an [NI forum answer][NI forum] describes writes finishing while
  data is still in the UART FIFO.
- **2-Wire Auto:** NI's [transceiver modes] page.
- **The 4-character receive timeout** is usual 16550 behaviour and was not looked up for NI's
  cards.

## Making the software more efficient

In order of expected payoff. Tests 5, 6 and 8 decide whether each one is worth keeping.

1. **Raise the baud rate or send fewer bytes.** Nothing else touches the 96 to 98% that is
   wire time.
2. **Don't block on drain.** Use a writer thread with a bounded queue, calculate the finish time
   and confirm it afterwards.
3. **End frames with two `ETX` bytes** on FTDI adapters.
4. **Stop arming the drain event before every Windows write.**
5. **Reduce jitter:** one write per frame, reused buffers, logging outside the timed path, and
   real-time priority.

Faster CRC or fewer allocations are not on the list. The responder's whole turnaround is
0.104 ms of a 47.9 ms round trip.

## What each result allows us to say

| Claim | Needs |
|---|---|
| "A returned write call does not mean the message was sent" | Have it for these adapters; test 4 extends it to other sizes |
| "The message was on the wire by this time" | 1 for an upper limit, 2 for the true figure |
| "This drain method can be trusted" | 2 and 4 |
| "The other end received it" | A valid reply; 3 shows nothing less will do |
| "Sending takes X fixed plus Y per byte" | 4 and 5 |
| "The worst case is X" | 7, for that machine and load |
| "This C++ style is faster" | 8 |
| "This applies beyond FTDI" | 9 |

## What's next

- [ ] Run test 1 (loopback) on both adapters. No code needed.
- [ ] Run test 3 (failure cases). No code needed.
- [ ] Buy a logic analyser and two MAX3485 modules (see
      [Logic analyser setup](#logic-analyser-setup)), then run test 2.
- [ ] Build A and B (CSV, percentiles).
- [ ] Build C and D (sweeps, drain methods), then run tests 4 and 5.
- [ ] Correct the "stale status" note in `RESULTS.md` and the `TIOCSERGETLSR` paragraph in
      `README.md` with what test 4 shows.
- [ ] Run test 6, then try the double `ETX`.
- [ ] Build E and F, then run tests 7 and 8.
- [ ] Find NI or other non-USB hardware for test 9.

## References

Linux kernel, read on 2026-12-23 at commit `86d355d` on `master`:

- [ftdi_sio.c]: FTDI driver; drain status, latency timer, event character, baud divider
- [usb-serial generic.c]: `tcdrain` and output-queue handling for USB adapters
- [serial_core.c]: the same for native UARTs
- [8250_pci.c]: PCI UART support, including NI's RS-232 PXI-8430 and 8432
- [8250_ni.c]: NI 16550 UART in NI controllers, and its RS-485 modes

FTDI:

- [AN232B-04]: data latency, the latency timer and event characters (a copy hosted by
  mikrocontroller.net)
- [FT232R datasheet]: buffer sizes (version 1.04, a copy hosted by SparkFun)

National Instruments:

- [serial specifications]: maximum baud rates and FIFO sizes (373170F, a copy hosted by dataTec;
  also on [NI's site][NI specifications])
- [transceiver modes]: RS-485 wire modes, including 2-Wire Auto
- [CompactRIO overview]: NI 987x modules
- [NI forum]: "serial TX completion" thread

Logic analysers:

- [Saleae differential]: Saleae on decoding differential and high-voltage signals
- [sigrok Modbus]: sigrok's notes on converting RS-485 to a single-ended signal
- [RS-485 forum thread]: an Arduino forum thread on reading RS-485 with a cheap analyser and a
  MAX485 module
- [PulseView tutorial]: SparkFun's guide to cheap analysers with sigrok PulseView
- [sigrok Kingst]: sigrok's support status for Kingst analysers, including the LA1010
- Prices: [Saleae at Jameco], [cheap clones]
- [buying guide]: a 2026 comparison of analysers, without prices

Background, from the Taylor Built Solutions blog:

- [Back to the job hunt]: "How long does it take to write a serial message out?"
- [Testing embedded drivers]: loopback testing on an NI PXIe chassis
- [Profile your code]: find the bottleneck before optimising
- [Trading strategies meet reality]: writing down pass/fail rules before a test

[ftdi_sio.c]: https://github.com/torvalds/linux/blob/86d355d34e65da9a2d131bbebaa247b6b049823a/drivers/usb/serial/ftdi_sio.c
[usb-serial generic.c]: https://github.com/torvalds/linux/blob/86d355d34e65da9a2d131bbebaa247b6b049823a/drivers/usb/serial/generic.c
[serial_core.c]: https://github.com/torvalds/linux/blob/86d355d34e65da9a2d131bbebaa247b6b049823a/drivers/tty/serial/serial_core.c
[8250_pci.c]: https://github.com/torvalds/linux/blob/86d355d34e65da9a2d131bbebaa247b6b049823a/drivers/tty/serial/8250/8250_pci.c
[8250_ni.c]: https://github.com/torvalds/linux/blob/86d355d34e65da9a2d131bbebaa247b6b049823a/drivers/tty/serial/8250/8250_ni.c
[AN232B-04]: https://mikrocontroller.net/attachment/287526/AN232B-04_DataLatencyFlow.pdf
[FT232R datasheet]: https://cdn.sparkfun.com/assets/2/5/b/9/e/FT232R_v104.pdf
[serial specifications]: https://www.datatec.eu/media/0e/ff/86/1682505565/373170f.pdf
[NI specifications]: https://ni.com/docs/en-US/bundle/ni-serial-hardware-specifications/resource/373170f.pdf
[CompactRIO overview]: https://www.ni.com/docs/en-US/bundle/ni-compactrio/page/programming-overview.html
[transceiver modes]: https://www.ni.com/en/support/documentation/supplemental/18/transceiver-modes-on-ni-rs-485-serial-cards.html
[NI forum]: https://forums.ni.com/t5/LabVIEW/serial-TX-completion/td-p/123269
[Back to the job hunt]: https://taylorbuiltsolutions.com/blog/back-to-the-job-hunt/
[Testing embedded drivers]: https://taylorbuiltsolutions.com/blog/software-dev-process/
[Profile your code]: https://taylorbuiltsolutions.com/blog/profile-your-code/
[Trading strategies meet reality]: https://taylorbuiltsolutions.com/blog/backtesting-trading-strategies-reality/
[Saleae differential]: https://support.saleae.com/protocol-analyzers/analyzer-user-guides/decode-differential-and-high-voltage-data
[sigrok Modbus]: https://sigrok.org/wiki/Protocol_decoder:Modbus
[RS-485 forum thread]: https://forum.arduino.cc/t/analyzing-rs485-with-cheap-logic-analyzer/618219
[PulseView tutorial]: https://learn.sparkfun.com/tutorials/using-the-usb-logic-analyzer-with-sigrok-pulseview
[buying guide]: https://microcontrollerslab.com/best-logic-analyzers-for-embedded-developers-2026-buying-guide/
[Saleae at Jameco]: https://www.jameco.com/z/LOGIC-8-Saleae-8-Channel-Logic-Analyzer-25MHz-100MS-s-10bits-USB-2-0_2217131.html
[sigrok Kingst]: https://sigrok.org/wiki/Kingst_LA_Series
[cheap clones]: https://lushprojects.com/blog/?p=645
