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
| OS | Windows 11 Pro | |
| Adapter (make, chip) | FTDI FT232R based USB to RS-485 | |
| Port | COM8 | |
| Latency timer / `low_latency` | 1 ms | |
| `rts_toggle` | false | |

- Line: 115200 8N1
- Wiring: not recorded
- Messages: default, 256-byte payload (271 bytes framed, 23.524 ms on the wire);
  `iterations` 100, `interval_ms` 50, `reply_timeout_ms` 2000; responder `reply_delay_ms` 0
  (its config default; confirm from the responder side)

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

To be filled in from the responder side.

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
