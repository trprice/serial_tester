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
