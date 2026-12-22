#include "linux_serial_driver.h"

#include "logging.h"

#include <fcntl.h>
#include <linux/serial.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <system_error>
#include <thread>

namespace {

const bool kRegistered =
    Configurable::Register([] { return std::make_unique<LinuxSerialDriver>(); });

[[noreturn]] void Fail(const std::string& what) {
    throw std::runtime_error(what + " failed: " + std::strerror(errno));
}

bool IsUnsupportedIoctl(int err) {
    return err == ENOTTY || err == EINVAL || err == EOPNOTSUPP || err == ENOSYS;
}

speed_t Speed(std::uint32_t baud) {
    switch (baud) {
        case 1200:
            return B1200;
        case 2400:
            return B2400;
        case 4800:
            return B4800;
        case 9600:
            return B9600;
        case 19200:
            return B19200;
        case 38400:
            return B38400;
        case 57600:
            return B57600;
        case 115200:
            return B115200;
        case 230400:
            return B230400;
        case 460800:
            return B460800;
        case 500000:
            return B500000;
        case 576000:
            return B576000;
        case 921600:
            return B921600;
        case 1000000:
            return B1000000;
        case 1152000:
            return B1152000;
        case 1500000:
            return B1500000;
        case 2000000:
            return B2000000;
        case 2500000:
            return B2500000;
        case 3000000:
            return B3000000;
        case 3500000:
            return B3500000;
        case 4000000:
            return B4000000;
        default:
            throw std::runtime_error("unsupported baud rate on Linux: " + std::to_string(baud));
    }
}

}  // namespace

LinuxSerialDriver::~LinuxSerialDriver() {
    StopReceiving();
    if (fd_ >= 0) close(fd_);
}

bool LinuxSerialDriver::HandlesDriverID(const std::string& id) const {
    return id.rfind("/dev/", 0) == 0;
}

void LinuxSerialDriver::Open() {
    fd_ = open(config_.port.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) Fail("opening " + config_.port);
    if (ioctl(fd_, TIOCEXCL) != 0 && log_) log_->Warn("could not get exclusive use of the port");

    termios tty{};
    if (tcgetattr(fd_, &tty) != 0) Fail("tcgetattr");
    cfmakeraw(&tty);
    constexpr tcflag_t kLineMask = CSIZE | PARENB | PARODD | CSTOPB
#ifdef CMSPAR
                                   | CMSPAR
#endif
        ;
    tty.c_cflag &= ~(kLineMask | CRTSCTS);
    tty.c_cflag |= (config_.data_bits == 7 ? CS7 : CS8) | CLOCAL | CREAD;
    if (config_.parity != "none") tty.c_cflag |= PARENB;
    if (config_.parity == "odd") tty.c_cflag |= PARODD;
    if (config_.stop_bits == 2) tty.c_cflag |= CSTOPB;
    tty.c_iflag &= ~(IXON | IXOFF | IXANY);
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;
    const speed_t speed = Speed(config_.baud);
    if (cfsetispeed(&tty, speed) != 0) Fail("cfsetispeed");
    if (cfsetospeed(&tty, speed) != 0) Fail("cfsetospeed");
    if (tcsetattr(fd_, TCSANOW, &tty) != 0) Fail("tcsetattr");
    termios actual{};
    if (tcgetattr(fd_, &actual) != 0) Fail("tcgetattr");
    if (cfgetispeed(&actual) != speed || cfgetospeed(&actual) != speed ||
        (actual.c_cflag & kLineMask) != (tty.c_cflag & kLineMask)) {
        throw std::runtime_error("serial port did not accept the requested line settings");
    }

    if (config_.low_latency) {
        // Mainly lowers the FTDI latency timer from 16 ms to 1 ms.
        serial_struct serial{};
        bool ok = ioctl(fd_, TIOCGSERIAL, &serial) == 0;
        if (ok) {
            serial.flags |= ASYNC_LOW_LATENCY;
            ok = ioctl(fd_, TIOCSSERIAL, &serial) == 0;
        }
        if (!ok && log_) log_->Warn("low_latency is not supported by this port");
    }

    // Only once the port is open: ftdi_sio sends the chip a reset on open.
    ApplyEventChar();

    if (config_.rts_toggle) {
        serial_rs485 rs485{};
        rs485.flags = SER_RS485_ENABLED | SER_RS485_RTS_ON_SEND;
        if (ioctl(fd_, TIOCSRS485, &rs485) != 0 && log_) {
            log_->Warn("rts_toggle: driver has no RS-485 mode; relying on the adapter");
        }
    }

    if (tcflush(fd_, TCIOFLUSH) != 0) Fail("tcflush");
    StartReceiving();
}

LinuxSerialDriver::EventCharOutcome LinuxSerialDriver::SetFtdiEventChar(const std::string& port,
                                                                        bool enable,
                                                                        const std::string& sysfs) {
    EventCharOutcome outcome;
    // A /dev/serial/by-id link resolves to the ttyUSBn name sysfs uses.
    std::error_code error;
    const std::filesystem::path device = std::filesystem::canonical(port, error);
    if (error) {
        outcome.error = error.value();
        return outcome;
    }
    outcome.path = sysfs + "/class/tty/" + device.filename().string() + "/device/event_char";

    // O_TRUNC as a shell redirect would: sysfs ignores it, an ordinary file needs it.
    const int fd = open(outcome.path.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0) {
        outcome.error = errno;
        if (errno == ENOENT) outcome.result = EventCharOutcome::Result::NotFtdi;
        if (errno == EACCES || errno == EPERM)
            outcome.result = EventCharOutcome::Result::NoPermission;
        return outcome;
    }
    // The character is in the low 8 bits and bit 8 enables it.
    const unsigned value = (enable ? 0x100U : 0U) | static_cast<unsigned char>(kEndOfFrame);
    const std::string text = std::to_string(value) + "\n";
    const ssize_t written = write(fd, text.data(), text.size());
    const int write_error = errno;
    const bool closed = close(fd) == 0;
    if (written != static_cast<ssize_t>(text.size())) {
        outcome.error = written < 0 ? write_error : EIO;
    } else if (!closed) {
        outcome.error = errno;
    } else {
        outcome.result = EventCharOutcome::Result::Set;
    }
    return outcome;
}

void LinuxSerialDriver::ApplyEventChar() {
    const EventCharOutcome outcome = SetFtdiEventChar(config_.port, config_.event_char);
    if (!log_) return;
    switch (outcome.result) {
        case EventCharOutcome::Result::Set:
            log_->Info(config_.event_char ? "event_char: FTDI event character set to ETX"
                                          : "event_char: FTDI event character off");
            break;
        case EventCharOutcome::Result::NotFtdi:
            log_->Debug("event_char: not an FTDI port; nothing to set");
            break;
        case EventCharOutcome::Result::NoPermission:
            log_->Warn("event_char: no permission to write " + outcome.path + "; see the README");
            break;
        case EventCharOutcome::Result::Failed:
            log_->Warn("event_char: could not set " +
                       (outcome.path.empty() ? config_.port : outcome.path) + ": " +
                       std::strerror(outcome.error));
            break;
    }
}

void LinuxSerialDriver::InterruptServiceRoutine() {
    pollfd event{fd_, POLLIN, 0};
    const int ready = poll(&event, 1, 100);
    if (ready < 0) {
        if (errno == EINTR) return;
        Fail("poll");
    }
    if (ready == 0) return;

    char buffer[4096];
    const ssize_t count = read(fd_, buffer, sizeof buffer);
    if (count > 0) {
        HandleReceived(buffer, static_cast<std::size_t>(count), Clock::now());
    } else if (count < 0 && errno != EAGAIN && errno != EINTR) {
        Fail("read");
    } else if (event.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        throw std::runtime_error("serial port disconnected");
    }
}

WriteTiming LinuxSerialDriver::WriteRaw(const std::string& bytes) {
    WriteTiming timing;
    timing.bytes = bytes.size();
    const auto limit = WriteTimeout(bytes.size());

    timing.api_start = Clock::now();
    const TimePoint deadline = timing.api_start + limit;
    std::size_t sent = 0;
    while (sent < bytes.size()) {
        const ssize_t count = write(fd_, bytes.data() + sent, bytes.size() - sent);
        if (count > 0) {
            sent += static_cast<std::size_t>(count);
            continue;
        }
        if (count < 0 && errno != EAGAIN && errno != EINTR) Fail("write");
        if (Clock::now() >= deadline) throw std::runtime_error("write timed out");
        pollfd event{fd_, POLLOUT, 0};
        const int ready = poll(&event, 1, 10);
        if (ready < 0 && errno != EINTR) Fail("poll");
        if (ready > 0 && (event.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            throw std::runtime_error("serial port disconnected");
        }
    }
    timing.api_returned = Clock::now();

    // Poll TIOCOUTQ, then TIOCSERGETLSR, so the wait is bounded by 'deadline'.
    // An empty TIOCOUTQ only means the kernel queue is empty, not the UART, so
    // without TIOCSERGETLSR the drain stays unconfirmed.
    int queued = 0;
    if (ioctl(fd_, TIOCOUTQ, &queued) == 0) {
        bool ok = true;
        while (ok && queued > 0 && Clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
            ok = ioctl(fd_, TIOCOUTQ, &queued) == 0;
        }
        int lsr = 0;
        if (ok && queued == 0 && ioctl(fd_, TIOCSERGETLSR, &lsr) == 0) {
            while (ok && (lsr & TIOCSER_TEMT) == 0 && Clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::microseconds(100));
                ok = ioctl(fd_, TIOCSERGETLSR, &lsr) == 0;
            }
            timing.drain_confirmed = ok && (lsr & TIOCSER_TEMT) != 0;
        }
    } else if (IsUnsupportedIoctl(errno) && Clock::now() < deadline) {
        // tcdrain() has no timeout: on a stuck port this can block past
        // 'deadline'. Only ports without TIOCOUTQ get here.
        int result = 0;
        do {
            result = tcdrain(fd_);
        } while (result != 0 && errno == EINTR && Clock::now() < deadline);
        timing.drain_confirmed = result == 0;
    }
    timing.drained = timing.drain_confirmed ? Clock::now() : timing.api_returned;
    if (!timing.drain_confirmed && log_) log_->Debug("driver did not report the transmitter empty");
    return timing;
}
