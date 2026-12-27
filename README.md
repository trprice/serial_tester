# serial_tester

Times serial messages over USB to RS-485/422 adapters, on Windows and Linux.

## Build

Needs CMake 3.20+, a C++17 compiler and Git (CMake downloads toml++ 3.4.0).

Windows:

    cmake -S . -B build
    cmake --build build --config Release
    ctest --test-dir build -C Release

Linux (a different folder, so one checkout can serve both):

    cmake -S . -B build-linux
    cmake --build build-linux
    ctest --test-dir build-linux

The program is `build\Release\serial_tester.exe` (Visual Studio) or
`build-linux/serial_tester` (Linux).

## Run

Set `port` in each file under `config/`, then start the responder first:

    serial_tester config/responder.toml      # one end
    serial_tester config/main.toml           # the other end

To find the adapter's port on Windows, list the ports before and after plugging it in
(PowerShell: `Get-PnpDevice -Class Ports -PresentOnly`); on Linux, check
`ls /dev/ttyUSB* /dev/ttyACM*`. If no new port appears and Device Manager shows a
"USB Serial Port" with a warning (Code 28, often under Other devices), the port driver did not
install: unplug the adapter and plug it back in, or use Update driver, or install the
maker's driver.

Stop the responder with Ctrl+C to see its summary. Record each run in `RESULTS.md`.

On Linux your user needs access to the port. `ls -l /dev/ttyUSB0` shows the group that owns
it: `dialout` on Debian, Ubuntu and Fedora, `uucp` on Arch and its derivatives. Join that
group, for example `sudo usermod -aG uucp $USER`, then log out of the desktop and back in
(or restart): terminals opened before that keep the old groups. `id -nG` shows the groups
the current shell has.

`config/responder_sh-u11.toml` is a responder set up for a DSD Tech SH-U11 (FTDI FT232R)
on Linux. It names the port by its `/dev/serial/by-id/` link, which stays the same when
other adapters take `ttyUSB0`; change it to your adapter's link
(`ls -l /dev/serial/by-id/`).

## What the numbers mean

| Result | From | To |
|---|---|---|
| SerialDriver hand-off to on wire | `WriteMessage` called | on wire |
| OS write call to on wire | `WriteFile` / `write` called | on wire |
| time inside the OS write API | `WriteFile` / `write` called | write completed |
| additional wait for drain report | write completed | `EV_TXEMPTY` / `TIOCOUTQ` + `TIOCSERGETLSR` (`tcdrain` fallback) |
| SerialDriver hand-off to reply received | `WriteMessage` called | whole reply received |
| SerialDriver hand-off to own echo | `WriteMessage` called | own message received back |

"On wire" is the **later** of the driver's drain report and
`write call time + bytes * bits per byte / baud`. It is an estimate. With USB adapters the
driver often reports "drained" once data has reached the adapter, not once the last bit has
left it, and the program warns when a report is impossibly early. For a true figure, use an
oscilloscope or logic analyser on the A/B pair; `tools/uart_timing.py` times the frames
in a logic-analyser export (see [Timing frames on the wire](#timing-frames-on-the-wire)).

The echo line appears only if the adapter receives its own transmissions. It includes the
USB receive delay, so it is an upper bound on the time to the wire.

On Linux the drain is confirmed only by `TIOCSERGETLSR`. If the driver lacks it (for
example `cdc_acm`), an empty `TIOCOUTQ` shows only that the kernel queue is empty, so the
write counts as unconfirmed and its on-wire time is calculated. The `tcdrain` fallback, used
only when `TIOCOUTQ` is missing too, has no timeout. The drain is polled about every 0.1 ms,
which rounds the drain wait up by that much.

On Windows, `WriteFile` may not complete until the data has gone to the adapter, so much of
the wire time can appear inside the write API rather than in the drain wait.

## Getting consistent results

- FTDI adapters buffer received data for up to 16 ms by default, which inflates round-trip
  times. Windows: Device Manager > Ports > the adapter's port > Port Settings > Advanced >
  Latency Timer (msec) = 1 (needs administrator rights; Windows keeps it for that adapter).
  Linux: `low_latency = true` (the default).
- Even at 1 ms, the timer can hold the end of each message for up to 1 ms on each end.
  `event_char = true` (the default) has FTDI adapters pass each frame on as soon as it
  ends; see [The FTDI event character](#the-ftdi-event-character). Set `event_char = false`
  on both ends to compare.
- The round trip includes both messages, both USB stacks and the responder's turnaround.
- If replies are lost or corrupt on a two-wire bus, try `reply_delay_ms = 1` or more.
- With `rts_toggle = false`, Windows holds RTS asserted, while Linux leaves it as the port
  opened it (normally asserted). An adapter that uses RTS as transmit enable needs
  `rts_toggle = true` on both.

## The FTDI event character

FTDI chips hold received bytes until their buffer fills, the latency timer runs out, or the
*event character* arrives; [AN232B-04] names the FT232R, FT245R, FT2232C, FT232BM and
FT245BM. When the event character arrives the chip sends its buffer to the computer at once.
It is not a fixed byte: the chip keeps a programmable 8-bit value and a separate enable bit,
and acts on it only while it is enabled. The chip does not remove it from the data, and it
has no effect as the first byte in the buffer. [AN232B-04] covers this in sections 3.1 and
4.1, and [D2XX] in `FT_SetChars`.

This program sets it to `ETX` (0x03), which ends every frame and appears nowhere else in
one. A frame whose `ETX` lands first in the chip's buffer still waits for the timer.

**Linux.** The `ftdi_sio` driver sends the setting to the chip only through the sysfs
file `event_char`, at `/sys/class/tty/ttyUSB0/device/event_char` for `ttyUSB0`
([ftdi_sio.c], `event_char_store`). That file:

- is write-only and owned by root (`DEVICE_ATTR_WO`);
- takes a number in decimal, or in hex with `0x`: bits 0–7 are the character and bit 8
  the enable, so 259 (0x103) turns `ETX` on and 3 turns it off ([ftdi_sio.h],
  `FTDI_SIO_SET_EVENT_CHAR`);
- is missing on the oldest SIO chips.

The driver has no ioctl for it: its `ftdi_ioctl` handles only `TIOCSERGETLSR`. The program
writes the file each time it opens the port, after `ftdi_open` has sent the chip a reset
(the source doesn't show whether that reset clears the character, so this is the safe
order), and warns if it can't. To let a normal user write it, add a udev rule that
hands the file to the port's group, which `ls -l /dev/ttyUSB0` shows (`uucp` on Arch,
`dialout` on Debian, Ubuntu and Fedora), for example in
`/etc/udev/rules.d/99-ftdi-event-char.rules`:

    ACTION=="add", SUBSYSTEM=="usb-serial", DRIVER=="ftdi_sio", RUN+="/bin/sh -c 'chgrp uucp /sys%p/event_char && chmod g+w /sys%p/event_char'"

then run `sudo udevadm control --reload` and plug the adapter in again.

**Windows.** Win32 takes the event character from the `EvtChar` member of the port's
`DCB`, applied with `SetCommState`, and reports its arrival as `EV_RXFLAG`
([DCB], [communications events]). FTDI's D2XX library has the same pair
(`FT_W32_SetCommState`, `FTDCB.EvtChar`). No FTDI document found says how the virtual COM
port driver maps `EvtChar` to the chip, or whether it needs `EV_RXFLAG` in the event mask
as well. So the program sets `EvtChar` to `ETX` and keeps `EV_RXFLAG` in the mask between
writes. While it waits for a write to drain the mask holds only `EV_TXEMPTY`, so the
character may not act on our own echo. Compare runs with `event_char` on and off to see
whether it takes effect.

[AN232B-04]: https://mikrocontroller.net/attachment/287526/AN232B-04_DataLatencyFlow.pdf
[D2XX]: https://www.mikrocontroller.net/attachment/57942/D2XXPG21.pdf
[ftdi_sio.c]: https://github.com/torvalds/linux/blob/fad0fd120e29041b3e6cdf41bb12e3184fb524a2/drivers/usb/serial/ftdi_sio.c#L1661-L1716
[ftdi_sio.h]: https://github.com/torvalds/linux/blob/027bf37dbe82bb6ce8aa7845f5c7653a869695cd/drivers/usb/serial/ftdi_sio.h#L340-L368
[DCB]: https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-dcb
[communications events]: https://learn.microsoft.com/en-us/windows/win32/devio/communications-events

The two FTDI links are copies hosted by mikrocontroller.net. FTDI publishes both
documents on its own site: AN232B-04, and the D2XX Programmer's Guide (FT_000071).

## Timing frames on the wire

`tools/uart_timing.py` reads a logic analyser's capture of the A/B pairs and times each
frame from its edges, independently of either PC. It needs Python 3 and nothing else, and
decodes 8N1 only (`parity = "none"`, `stop_bits = 1`).

Capture each direction through an RS-485 receiver (requests on one channel, replies on
another) and export the capture as CSV with one row per change: a header row, time in
seconds in the first column and one 0/1 column per channel, as KingstVIS's data export
writes it. Then:

```sh
python -I tools/uart_timing.py capture.csv --log serial_tester.log
```

`--request` and `--reply` name the two columns (default `Channel 0` and `Channel 8`), and
`--baud` is the rate it samples at (default 115,385, what an FT232R makes of 115200).
The log is optional: the main instance's output, either saved from the console or written
by adding `"file"` to `[logging] outputs` (the file is relative to where serial_tester
runs). The file is appended to on every run, so if it holds several runs pick one with
`--run` (1 is the first, -1 the last). If the capture itself holds more than one run, its
sequence numbers repeat or go back and no overhead is worked out. A negative overhead means the log
is from a different run.

For each frame it checks the length, type, sequence and CRC, and reports:

| Result | Meaning |
|---|---|
| span | first falling edge to the end of ETX's stop bit |
| bit | bit rate fitted from the falling edges inside each byte; threshold skew cancels |
| pitch | byte start-to-start time / 10; slower than `bit` if there is idle between bytes |
| max gap | the longest idle between two bytes |
| two-line | the best single change of pitch within the frame, with the rms fit before and after |

It then pairs each request with its reply by sequence number and reports the responder's
turnaround (end of the request to the start of the reply) and the wire span (start of the
request to the end of the reply). With `--log` it subtracts the wire span from the logged
round trip, which leaves what this end's software, driver and USB add.

Frames with a bad CRC, a framing error or a glitch are reported and left out of the
timing. Pulses shorter than a quarter of a bit count as glitches (`--glitch`). The export
ends at the last edge, so a byte the capture cuts off is reported and dropped. A small
two-line change is noise: compare it with the same figures for a channel whose rate is
known to be steady.

## Wire format

`STX`, type (`Q` request / `R` reply), 8 hex digits of sequence, payload, 4 hex digits of
CRC-16/CCITT-FALSE, `ETX`: 15 bytes plus the payload.

## Adding a driver

Derive from `SerialDriver`, register it with `Configurable::Register` as the existing
drivers do, and add its source file to the right branch in `CMakeLists.txt`.

## License

MIT; see `LICENSE`.
