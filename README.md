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
oscilloscope or logic analyser on the A/B pair.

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
- The round trip includes both messages, both USB stacks and the responder's turnaround.
- If replies are lost or corrupt on a two-wire bus, try `reply_delay_ms = 1` or more.
- With `rts_toggle = false`, Windows holds RTS asserted, while Linux leaves it as the port
  opened it (normally asserted). An adapter that uses RTS as transmit enable needs
  `rts_toggle = true` on both.

## Wire format

`STX`, type (`Q` request / `R` reply), 8 hex digits of sequence, payload, 4 hex digits of
CRC-16/CCITT-FALSE, `ETX`: 15 bytes plus the payload.

## Adding a driver

Derive from `SerialDriver`, register it with `Configurable::Register` as the existing
drivers do, and add its source file to the right branch in `CMakeLists.txt`.

## License

MIT; see `LICENSE`.
