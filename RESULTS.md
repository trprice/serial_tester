# Results

One section per run, newest first. Copy the template, fill in the setup, and paste the
summary that each end prints at the finish. All times are in milliseconds. See README.md,
"What the numbers mean", for what each line measures.

## Template

### YYYY-MM-DD: short description

**Setup**

| | Main | Responder |
|---|---|---|
| OS | | |
| Adapter (make, chip) | | |
| Port | | |
| Latency timer / `low_latency` | | |
| `rts_toggle` | | |

- Line: baud, data bits, parity, stop bits (e.g. 115200 8N1)
- Wiring: two-wire (half duplex) or four-wire (RS-422), cable length
- Messages: default, or the sizes used; `iterations`, `interval_ms`, `reply_delay_ms`

**Main summary**

| Result | avg | min | max | n |
|---|---|---|---|---|
| SerialDriver hand-off to on wire | | | | |
| OS write call to on wire | | | | |
| - time inside the OS write API | | | | |
| - additional wait for drain report | | | | |
| SerialDriver hand-off to reply received | | | | |
| SerialDriver hand-off to own echo (only if the adapter echoes) | | | | |

Replies missing: , corrupt frames: , dropped messages:
Warnings (early or missing drain reports):

**Responder summary**

| Result | avg | min | max | n |
|---|---|---|---|---|
| SerialDriver hand-off to on wire | | | | |
| OS write call to on wire | | | | |
| - time inside the OS write API | | | | |
| - additional wait for drain report | | | | |
| request received to reply write call | | | | |

Corrupt frames: , dropped messages:
Warnings (early or missing drain reports):

**Notes**

What changed from the last run, and anything odd.

## Runs

### 2026-12-22: FTDI event character off and on, four runs at 115200 8N1

Four runs in a row with `event_char` (added in f90449c) switched on each end: the responder
alternated off, on, off, on and the main end ran off, off, on, on. Same hardware and wiring
as the 2026-12-21 run. Times in the column headings are approximate local start times on
each machine; the two clocks are not synchronised.

**Setup**

| | Main | Responder |
|---|---|---|
| OS | Windows 11 Pro | Linux 7.3.6 (Omarchy, Arch based) |
| Adapter (make, chip) | FTDI FT232R based USB to RS-485 | DSD Tech SH-U11 (FTDI FT232R), `ftdi_sio` driver |
| Port | COM8 | `/dev/ttyUSB0` by its by-id link (`config/responder_sh-u11.toml`) |
| Latency timer / `low_latency` | 1 ms | `low_latency = true`: latency timer 16 ms lowered to 1 ms |
| `rts_toggle` | false | false |
| `event_char` | false, false, true, true (runs 1 to 4) | false, true, false, true (runs 1 to 4) |

- Line: 115200 8N1
- Wiring: four-wire, full duplex: each end's Tx+/Tx- goes to the other end's Rx+/Rx-, each
  pair terminated with 120 Ω across + and -, and ground to ground. Cable length not recorded.
- Messages: default, 256-byte payload (271 bytes framed, 23.524 ms on the wire at exactly
  115200 baud; see the notes); 100 requests per run; main `interval_ms` 50,
  `reply_timeout_ms` 2000; responder `reply_delay_ms` 0.
- So the four runs cover every combination: 1 both off, 2 responder only, 3 main only,
  4 both on.
- The responder's `event_char` write to sysfs needs the udev rule in README.md, which was
  installed first; each run logged "FTDI event character set to ETX" or "... off".

**Main summary**

| Result (avg, min to max) | 1: both off (09:16) | 2: responder on (09:17) | 3: main on (09:21) | 4: both on (09:23) |
|---|---|---|---|---|
| SerialDriver hand-off to on wire | 23.650, 23.602 to 24.582 | 23.649, 23.611 to 24.629 | 23.630, 23.606 to 23.786 | 23.637, 23.603 to 23.708 |
| OS write call to on wire | 23.524, 23.524 to 23.524 | 23.524, 23.524 to 23.524 | 23.524, 23.524 to 23.524 | 23.524, 23.524 to 23.524 |
| - time inside the OS write API | 16.558, 16.524 to 16.630 | 16.566, 16.526 to 16.637 | 16.551, 16.522 to 16.625 | 16.558, 16.529 to 16.629 |
| - additional wait for drain report | 0.009, 0.006 to 0.013 | 0.009, 0.005 to 0.018 | 0.009, 0.005 to 0.016 | 0.009, 0.006 to 0.015 |
| SerialDriver hand-off to reply received | 48.754, 47.659 to 50.974 | 48.302, 47.742 to 49.470 | 48.333, 47.559 to 49.531 | 47.885, 47.476 to 49.455 |

n = 100 for every line. Replies missing 0, corrupt frames 0, dropped messages 0 in every
run. Warnings: "driver reported drained sooner than physically possible" in 100 of 100
writes in every run, as in the 2026-12-21 run.

Round trip in more detail. Run 1 kept only its summary, so it has no median or spread.
"99th" is the 99th of the 100 values in order.

| Round trip | 1: both off | 2: responder on | 3: main on | 4: both on |
|---|---|---|---|---|
| Average | 48.754 | 48.302 | 48.333 | 47.885 |
| Change from run 1 | | −0.452 | −0.421 | −0.869 |
| Median | | 48.183 | 48.290 | 47.737 |
| 10th to 90th percentile | | 47.925 to 48.920 | 47.825 to 48.941 | 47.638 to 48.602 |
| 99th | | 49.452 | 49.469 | 48.872 |
| Standard deviation | | 0.413 | 0.421 | 0.386 |

**Responder summary**

| Result (avg, min to max) | 1: off (09:15) | 2: on (09:17) | 3: off (09:20) | 4: on (09:22) |
|---|---|---|---|---|
| SerialDriver hand-off to on wire | 23.812, 23.597 to 24.147 | 23.960, 23.529 to 24.494 | 23.819, 23.585 to 24.993 | 24.023, 23.529 to 24.581 |
| OS write call to on wire | 23.799, 23.585 to 24.132 | 23.947, 23.524 to 24.489 | 23.805, 23.573 to 24.980 | 24.010, 23.524 to 24.568 |
| - time inside the OS write API | 0.024, 0.008 to 0.066 | 0.023, 0.007 to 0.058 | 0.025, 0.007 to 0.102 | 0.026, 0.008 to 0.072 |
| - additional wait for drain report | 23.775, 23.561 to 24.110 | 23.919, 23.362 to 24.481 | 23.780, 23.549 to 24.957 | 23.980, 23.402 to 24.543 |
| request received to reply write call | 0.095, 0.023 to 0.184 | 0.088, 0.023 to 0.147 | 0.095, 0.022 to 0.153 | 0.104, 0.021 to 0.144 |

n = 100 for every line. Each run replied to all 100 requests; corrupt frames 0, dropped
messages 0.
Warnings (early or missing drain reports): runs 1 and 3 (off) none; runs 2 and 4 (on) "driver
reported drained sooner than physically possible" in 7 and 6 of 100 writes.

**Notes**

- **The event character works on both ends and cuts the round trip by 0.87 ms.** Each end
  saves about 0.4 to 0.45 ms, close to the 0.5 ms average wait expected from a 1 ms
  latency timer. The savings add up: run 4 (47.885) is within 0.004 ms of run 1 minus both
  single-end savings (47.881). Each run is a single run of 100 in a fixed order, with no
  repeats; the changes are about ten times the standard error of an average, so drift
  between runs is unlikely to explain them, but repeats would rule it out. Run 3 shows that the Windows FTDI driver acts on
  `DCB.EvtChar`, with `EV_RXFLAG` in the event mask; whether it needs both is still unknown.
- **What's left of the round trip:** the wire time of both frames (2 × 23.524) and the
  responder's turnaround (0.095 in run 1, 0.104 in run 4) leave about 1.61 ms in run 1 and
  0.73 ms in run 4, for USB transfers in both directions and driver scheduling. At the
  chips' real baud rate (see below) the frames are shorter, which adds about 0.075 ms to
  both figures.
- **The spread hardly changes.** The standard deviation is 0.39 to 0.42 in runs 2 to 4; only
  run 1's range (47.659 to 50.974, from one outlier) is wider, and it has no standard
  deviation to compare. In runs 2 to 4 the median sits below the average, so most round
  trips are tight with a tail of slower ones. One possible cause of the tail in run 4, not
  confirmed: the chip ignores the event character when the `ETX` is the first byte in its
  buffer, and that frame then waits for the timer.
- **Sending on the main end is unchanged** across the four runs, so restoring the event mask
  after each write costs nothing measurable.
- **Early drain reports come with the event character on the responder.** Both runs with the
  responder's `event_char` on had them (7 and 6 of 100 writes); neither run with it off had
  any, including run 3 where only the main end had it on, nor did the 2026-12-21 run.
  In those writes `TIOCSERGETLSR` reported the transmitter empty before the 23.524 ms the
  frame needs at 115200: the earliest about 0.15 ms early in run 2 and 0.11 ms in run 4. The
  program counts those writes as on the wire at the baud-rate time, which is why the minimum
  "OS write call to on wire" is exactly 23.524 in runs 2 and 4.
- **A stale status can only make a report late, so for a report to be early the chip itself
  must flag the transmitter empty before 23.524 ms.** Two things probably add up to that:
  - The FT232R does not run at exactly 115200 baud. `ftdi_sio` rounds its clock divider to
    26, giving 3,000,000 / 26 = 115,385 baud, 0.16% fast (`ftdi_232bm_baud_base_to_divisor`
    in `drivers/usb/serial/ftdi_sio.c`). A 271-byte frame then takes 23.487 ms, so the
    program's baud-rate floor of 23.524 is about 0.038 ms too long. The Windows driver
    programs the same chip, so it probably runs at the same rate.
  - The chip may flag the transmitter empty when the last byte leaves its buffer for the
    shift register, one character time (0.087 ms) before the last stop bit. Not confirmed.

  Together that is about 0.125 ms, which fits the 0.11 to 0.15 ms seen. Why only with the
  event character on, also unconfirmed: `ftdi_sio` answers `TIOCSERGETLSR` from the line
  status in the header of the last USB packet the chip sent, and with the latency timer at
  1 ms a packet comes about every 1 ms. With the character off, packets keep a fixed timing
  against the end of each reply and miss that early window. With it on, the chip sends a
  packet as soon as the request's `ETX` arrives, which shifts that timing. That would also
  explain the later reports below. A logic analyser on the A/B pair would show whether the
  data or only the report is early.
- **The other drain reports come later with it on.** The average drain wait was 23.92 and
  23.98 ms with it on against 23.78 ms with it off (about 0.14 to 0.2 ms more), and the average
  "hand-off to on wire" rose from about 23.81 to 23.96 and 24.02 ms.
- **The responder's turnaround does not change:** 0.088 to 0.104 ms in all four runs.
- The event character is meant to cut the time for a received frame to reach the program,
  which none of the responder's figures measure. The main end's round trip shows that it
  does; see the first note.

### 2026-12-21: first run, default messages at 115200 8N1

**Setup**

| | Main | Responder |
|---|---|---|
| OS | Windows 11 Pro | Linux 7.3.6 (Omarchy, Arch based) |
| Adapter (make, chip) | FTDI FT232R based USB to RS-485 | DSD Tech SH-U11 (FTDI FT232R), `ftdi_sio` driver |
| Port | COM8 | `/dev/ttyUSB0` by its by-id link (`config/responder_sh-u11.toml`) |
| Latency timer / `low_latency` | 1 ms | `low_latency = true`: latency timer 16 ms lowered to 1 ms |
| `rts_toggle` | false | false |

- Line: 115200 8N1
- Wiring: four-wire, full duplex: each end's Tx+/Tx- goes to the other end's Rx+/Rx-, each
  pair terminated with 120 Ω across + and -, and ground to ground. Cable length not recorded.
- Messages: default, 256-byte payload (271 bytes framed, 23.524 ms on the wire);
  `iterations` 100, `interval_ms` 50, `reply_timeout_ms` 2000; responder `reply_delay_ms` 0

**Main summary**

| Result | avg | min | max | n |
|---|---|---|---|---|
| SerialDriver hand-off to on wire | 23.677 | 23.621 | 24.523 | 100 |
| OS write call to on wire | 23.524 | 23.524 | 23.524 | 100 |
| - time inside the OS write API | 16.579 | 16.541 | 16.666 | 100 |
| - additional wait for drain report | 0.014 | 0.010 | 0.028 | 100 |
| SerialDriver hand-off to reply received | 48.707 | 47.904 | 49.578 | 100 |
| SerialDriver hand-off to own echo (only if the adapter echoes) | none: no echo | | | |

Replies missing: 0, corrupt frames: 0, dropped messages: 0
Warnings (early or missing drain reports): drained sooner than physically possible in 100 of
100 writes, so every on-wire time is the baud-rate calculation.

**Responder summary**

| Result | avg | min | max | n |
|---|---|---|---|---|
| SerialDriver hand-off to on wire | 23.811 | 23.586 | 25.916 | 100 |
| OS write call to on wire | 23.798 | 23.571 | 25.903 | 100 |
| - time inside the OS write API | 0.025 | 0.008 | 0.060 | 100 |
| - additional wait for drain report | 23.773 | 23.546 | 25.879 | 100 |
| request received to reply write call | 0.104 | 0.038 | 0.173 | 100 |

Corrupt frames: 0, dropped messages: 0
Warnings (early or missing drain reports): none. Replied to all 100 requests (#1 to #100).

**Notes**

- The FTDI driver reports the write drained about 16.6 ms after `WriteFile` starts, roughly
  7 ms (about 80 bytes) before the last bit can leave at 115200: the rest is probably still
  in the adapter's own transmit buffer. The baud-rate floor of 23.524 ms is therefore the on-wire
  figure for every write.
- The program's own overhead is small: hand-off to on wire is about 0.15 ms above the wire
  time on average, 1 ms at worst.
- The round trip is almost all wire time: two 271-byte frames take 47.05 ms, leaving about
  1.66 ms for both USB stacks, the responder's turnaround and the receive delay. With the
  default 16 ms latency timer this would be up to 16 ms more.
- On the Linux responder `ftdi_sio` answers `TIOCOUTQ` and `TIOCSERGETLSR`, so every drain
  was confirmed and none was early. The report came 0.27 ms after the 23.524 ms wire time on
  average (0.05 ms at best), so the responder's on-wire figures are measured, not
  calculated. The `write` call itself returns in about 25 µs. On the main end, the Windows
  FTDI driver reports "drained" about 7 ms early.
- The responder's turnaround (request received to reply write call) averaged 0.104 ms, so
  about 1.55 ms of the round trip's 1.66 ms margin is USB transfer delay (sending and
  receiving) on the two ends and the main end's hand-off.
- One responder write took 25.9 ms to report drained, 2.4 ms above the wire time. The main
  end's slowest round trip was only 0.87 ms over its average, so that reply was not 2.4 ms
  late on the wire: the drain report was late, not the data.
