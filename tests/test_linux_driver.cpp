// Runs LinuxSerialDriver against a pseudo-terminal the test creates, never a
// real serial port.
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <string>

#include "check.h"
#include "configuration.h"
#include "linux_serial_driver.h"

namespace {

// The controlling side of a pseudo-terminal, closed on destruction.
class PtyMaster {
public:
    PtyMaster() : fd_(posix_openpt(O_RDWR | O_NOCTTY)) {
        CHECK(fd_ >= 0);
        CHECK(grantpt(fd_) == 0);
        CHECK(unlockpt(fd_) == 0);
        char name[128] = {};
        CHECK(ptsname_r(fd_, name, sizeof name) == 0);
        slave_ = name;
    }
    ~PtyMaster() { close(fd_); }
    PtyMaster(const PtyMaster&) = delete;
    PtyMaster& operator=(const PtyMaster&) = delete;
    PtyMaster(PtyMaster&&) = delete;
    PtyMaster& operator=(PtyMaster&&) = delete;

    const std::string& SlavePath() const { return slave_; }

    void Write(const std::string& bytes) const {
        CHECK(write(fd_, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()));
    }

    // Reads until 'size' bytes have arrived or five seconds pass.
    std::string Read(std::size_t size) const {
        std::string bytes;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (bytes.size() < size && std::chrono::steady_clock::now() < deadline) {
            pollfd event{fd_, POLLIN, 0};
            if (poll(&event, 1, 100) <= 0) continue;
            char buffer[256];
            const ssize_t count = read(fd_, buffer, sizeof buffer);
            if (count > 0) bytes.append(buffer, static_cast<std::size_t>(count));
        }
        return bytes;
    }

private:
    int fd_;
    std::string slave_;
};

Configuration PtyConfig(const std::string& path) {
    Configuration config;
    config.port = path;
    config.low_latency = false;  // a pty has no serial_struct
    return config;
}

// A pty has TIOCOUTQ but no TIOCSERGETLSR: an empty kernel queue alone must
// not count as the transmitter being empty.
void TestDrainUnconfirmedWithoutLineStatus() {
    PtyMaster master;
    LinuxSerialDriver driver;
    CHECK(driver.HandlesDriverID(master.SlavePath()));
    driver.Configure(PtyConfig(master.SlavePath()));
    driver.Open();

    const WriteTiming timing = driver.WriteMessage(FrameType::Request, 1, "hello");
    CHECK(!timing.drain_confirmed);
    CHECK(timing.drained == timing.api_returned);
    CHECK(timing.bytes == SerialDriver::FramedSize(5));
    CHECK(master.Read(timing.bytes) ==
          "\x02"
          "Q00000001hello4DAE"
          "\x03");
}

void TestReceivesFrame() {
    PtyMaster master;
    LinuxSerialDriver driver;
    driver.Configure(PtyConfig(master.SlavePath()));
    driver.Open();

    master.Write(
        "\x02"
        "R0000ABCDD53B"
        "\x03");
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    std::optional<Message> message;
    while (!message && Clock::now() < deadline) message = driver.GetMessage();
    CHECK(message.has_value());
    CHECK(message->type == FrameType::Reply);
    CHECK(message->sequence == 0xABCD);
    CHECK(driver.Failure().empty());
}

}  // namespace

int main() {
    TestDrainUnconfirmedWithoutLineStatus();
    TestReceivesFrame();
    return 0;
}
