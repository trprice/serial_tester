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

None yet.
