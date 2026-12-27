# Working on serial_tester

Rules for anyone changing this repository, people and AI agents alike.

## The project

- Times serial messages over USB to RS-485/422 adapters on Windows and Linux.
  C++17, CMake, plain CTest executables in `tests/`. `tools/uart_timing.py` (Python 3,
  standard library only) analyses logic-analyser captures; `tests/test_uart_timing.py`
  tests it and CTest runs it when Python 3 is found.
- `README.md` describes the timings and the wire format; read it before
  changing either.

## Build and test

Windows (MSVC; must build with no `/W4` warnings):

```sh
cmake -S . -B build && cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Linux, or WSL on a Windows machine:

```sh
cmake -S . -B build-linux && cmake --build build-linux -j
ctest --test-dir build-linux --output-on-failure
```

Sanitizer trees: `build-asan` (`-DSANITIZE=address,undefined`) and
`build-tsan` (`-DSANITIZE=thread`). The `cpp-verify` script needs Linux: on
Windows run it inside WSL.

## Code

- **Errors:** throw `std::runtime_error` with what failed and the OS error;
  `main` reports it. Never ignore a returned error.
- **Threads:** each `SerialDriver` has one receive thread, which runs
  `InterruptServiceRoutine` and the `Notify` callbacks. The main thread does
  all writing.
  - `SerialDriver::mutex_` guards `messages_`, `subscribers_` and `failure_`.
    `running_`, `bad_frames_` and `dropped_messages_` are atomics. `frame_`
    and `in_frame_` belong to the receive thread.
  - The tester's `Signal` (mutex and condition variable) wakes the main thread
    from a `Notify` callback.
  - `g_stop` in `main.cpp` is an atomic set by the signal handler.
  - `Logging::level_` is an atomic; `Logging::mutex_` guards `loggers_`.
- Do not include `<windows.h>` in a header: its `GetMessage` macro renames
  `SerialDriver::GetMessage`.
- Only the target OS's driver is compiled; it registers itself with
  `Configurable::Register`.
- No raw owning pointers, no C-style casts. `.clang-format` sets the layout.
- Every change comes with tests; a bug fix gets one that fails without the
  fix. Docs change with the code.

## Checks before a change is done

1. The normal build and its tests.
2. The ASan/UBSan and TSan builds and their tests.
3. clang-tidy with no diagnostics on changed lines.
4. clang-format on changed lines.
5. A review by a different model that starts with no context, repeated
   until it reports nothing important.

The Linux checks do not compile `src/windows_serial_driver.cpp` or its
header. After changing them, or code they use, also run the Windows build and
tests above. If you changed those two files, `cpp-verify` reports them as not
checked and fails check 3: report that to the user as a check that was not
run, never as a pass.

A `cpp-verify` script without `drop_mode_only` fails clang-format on a Windows
drive mounted in WSL for a permission change alone (`old mode 100644`,
`new mode 100755`). Tell the user that copy needs updating; don't edit it
yourself. Don't reformat for those files; any other difference in the log is
a real failure.

## Secrets

Never print, log or commit keys, tokens, passwords or account details.
Never point tests at a real database or a live service or a device on a
serial port that you were not told to use.
