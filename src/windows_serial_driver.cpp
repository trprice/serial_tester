#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef GetMessage

#include "windows_serial_driver.h"

#include "logging.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <thread>

namespace {

// If registration cannot allocate at startup, terminating is right.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const bool kRegistered =
    Configurable::Register([] { return std::make_unique<WindowsSerialDriver>(); });

// Accepts "COM7", "com7", "\\.\COM7" or "7" and returns the number, else "".
std::string ComNumber(std::string id) {
    if (id.rfind("\\\\.\\", 0) == 0) id.erase(0, 4);
    if (id.size() > 3 && std::toupper(static_cast<unsigned char>(id[0])) == 'C' &&
        std::toupper(static_cast<unsigned char>(id[1])) == 'O' &&
        std::toupper(static_cast<unsigned char>(id[2])) == 'M') {
        id.erase(0, 3);
    }
    if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos) return "";
    return id;
}

[[noreturn]] void FailWithCode(const std::string& what, DWORD code) {
    throw std::runtime_error(what + " failed (Windows error " + std::to_string(code) + ")");
}

[[noreturn]] void Fail(const std::string& what) { FailWithCode(what, GetLastError()); }

// The FTDI driver sets the chip's event character from DCB.EvtChar. EV_RXFLAG
// is in the event mask between writes while 'event_char' is on, in case the
// driver enables the character only for a mask that asks for it.
DWORD IdleMask(const Configuration& config) { return config.event_char ? EV_RXFLAG : 0; }

}  // namespace

WindowsSerialDriver::~WindowsSerialDriver() { Close(); }

bool WindowsSerialDriver::HandlesDriverID(const std::string& id) const {
    return !ComNumber(id).empty();
}

void WindowsSerialDriver::Open() {
    const std::string name = "\\\\.\\COM" + ComNumber(config_.port);
    // Overlapped I/O is required: on a synchronous handle a pending ReadFile
    // would block WriteFile and ruin the timing.
    HANDLE port = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED, nullptr);
    if (port == INVALID_HANDLE_VALUE) Fail("opening " + config_.port);
    port_ = port;

    read_event_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!read_event_) Fail("CreateEvent");
    write_event_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!write_event_) Fail("CreateEvent");
    comm_event_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    if (!comm_event_) Fail("CreateEvent");

    DCB dcb{};
    dcb.DCBlength = sizeof dcb;
    if (!GetCommState(port, &dcb)) Fail("GetCommState");
    dcb.BaudRate = config_.baud;
    dcb.ByteSize = static_cast<BYTE>(config_.data_bits);
    dcb.Parity = config_.parity == "even"  ? EVENPARITY
                 : config_.parity == "odd" ? ODDPARITY
                                           : NOPARITY;
    dcb.StopBits = config_.stop_bits == 2 ? TWOSTOPBITS : ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = config_.parity != "none";
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = config_.rts_toggle ? RTS_CONTROL_TOGGLE : RTS_CONTROL_ENABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fNull = FALSE;
    dcb.fErrorChar = FALSE;
    dcb.fAbortOnError = FALSE;
    // An FTDI chip then passes received data on at the end of each frame
    // instead of waiting for its latency timer.
    dcb.EvtChar = config_.event_char ? kEndOfFrame : '\0';
    if (!SetCommState(port, &dcb)) Fail("SetCommState");
    if (!SetCommMask(port, IdleMask(config_))) Fail("SetCommMask");

    // ReadFile returns as soon as any bytes are available, or after 100 ms.
    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = 100;
    if (!SetCommTimeouts(port, &timeouts)) Fail("SetCommTimeouts");

    if (!PurgeComm(port, PURGE_RXCLEAR | PURGE_TXCLEAR)) Fail("PurgeComm");
    StartReceiving();
}

void WindowsSerialDriver::Close() {
    StopReceiving();
    if (port_) CloseHandle(port_);
    if (read_event_) CloseHandle(read_event_);
    if (write_event_) CloseHandle(write_event_);
    if (comm_event_) CloseHandle(comm_event_);
    port_ = read_event_ = write_event_ = comm_event_ = nullptr;
}

void WindowsSerialDriver::InterruptServiceRoutine() {
    char buffer[4096];
    OVERLAPPED overlapped{};
    overlapped.hEvent = read_event_;
    DWORD count = 0;
    if (!ReadFile(port_, buffer, sizeof buffer, nullptr, &overlapped) &&
        GetLastError() != ERROR_IO_PENDING) {
        Fail("ReadFile");
    }
    if (!GetOverlappedResult(port_, &overlapped, &count, TRUE)) Fail("ReadFile");
    if (count > 0) HandleReceived(buffer, count, Clock::now());
}

WriteTiming WindowsSerialDriver::WriteRaw(const std::string& bytes) {
    const auto limit = WriteTimeout(bytes.size());
    const DWORD limit_ms = static_cast<DWORD>(limit.count());

    // Arm the transmitter-empty event before writing so it cannot be missed.
    OVERLAPPED wait{};
    wait.hEvent = comm_event_;
    DWORD events = 0;
    DWORD unused = 0;
    bool armed = false;
    // EV_TXEMPTY alone: an ETX arriving, such as our own echo on a two-wire
    // bus, must not end the wait. The idle mask goes back on after it.
    const DWORD idle_mask = IdleMask(config_);
    if (SetCommMask(port_, EV_TXEMPTY) && ResetEvent(comm_event_)) {
        // If WaitCommEvent finishes synchronously before WriteFile, it reflects
        // the prior empty state rather than this write, so leave armed = false.
        if (!WaitCommEvent(port_, &events, &wait) && GetLastError() == ERROR_IO_PENDING) {
            armed = true;
        }
    }
    // Cancels a pending WaitCommEvent; it must finish before 'wait' goes away.
    const auto disarm = [&] {
        if (!armed) return;
        CancelIoEx(port_, &wait);
        SetCommMask(port_, idle_mask);
        GetOverlappedResult(port_, &wait, &unused, TRUE);
        armed = false;
    };

    WriteTiming timing;
    timing.bytes = bytes.size();
    OVERLAPPED overlapped{};
    overlapped.hEvent = write_event_;
    DWORD written = 0;

    timing.api_start = Clock::now();
    const TimePoint deadline = timing.api_start + limit;
    const BOOL started =
        WriteFile(port_, bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &overlapped);
    if (!started) {
        const DWORD code = GetLastError();
        if (code != ERROR_IO_PENDING) {
            disarm();
            FailWithCode("WriteFile", code);
        }
    }
    const bool timed_out = WaitForSingleObject(write_event_, limit_ms) != WAIT_OBJECT_0;
    if (timed_out) {
        CancelIoEx(port_, &overlapped);
    }
    if (!GetOverlappedResult(port_, &overlapped, &written, TRUE)) {
        const DWORD code = GetLastError();
        disarm();
        if (timed_out && code == ERROR_OPERATION_ABORTED) {
            throw std::runtime_error("write timed out");
        }
        FailWithCode("WriteFile", code);
    }
    if (written != bytes.size()) {
        disarm();
        throw std::runtime_error("WriteFile wrote " + std::to_string(written) + " of " +
                                 std::to_string(bytes.size()) + " bytes");
    }
    timing.api_returned = Clock::now();

    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::max(Clock::duration::zero(), deadline - timing.api_returned));
    if (armed &&
        WaitForSingleObject(comm_event_, static_cast<DWORD>(remaining.count())) == WAIT_OBJECT_0) {
        if (GetOverlappedResult(port_, &wait, &unused, FALSE)) {
            armed = false;
            timing.drain_confirmed = (events & EV_TXEMPTY) != 0;
        } else if (GetLastError() != ERROR_IO_INCOMPLETE) {
            armed = false;
        }
        if (timing.drain_confirmed) {
            // Some drivers raise the event while data is still queued.
            COMSTAT status{};
            DWORD errors = 0;
            bool ok = ClearCommError(port_, &errors, &status) != FALSE;
            while (ok && status.cbOutQue > 0 && Clock::now() < deadline) {
                std::this_thread::yield();
                ok = ClearCommError(port_, &errors, &status) != FALSE;
            }
            timing.drain_confirmed = ok && status.cbOutQue == 0;
        }
    }
    timing.drained = timing.drain_confirmed ? Clock::now() : timing.api_returned;
    if (!timing.drain_confirmed) {
        disarm();
        if (log_) log_->Debug("driver did not report EV_TXEMPTY");
    }
    // Back to the idle mask, after the timing: replies come well after the drain.
    if (idle_mask != 0 && !SetCommMask(port_, idle_mask) && log_) {
        log_->Warn("SetCommMask failed (Windows error " + std::to_string(GetLastError()) +
                   "); the event character may be off");
    }
    return timing;
}
