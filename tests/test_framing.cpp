#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include "check.h"
#include "serial_driver.h"

namespace {

// Captures what would be written. Bytes can be fed in directly, or queued for the
// receive thread to pick up as a real driver would.
class FakeDriver : public SerialDriver {
public:
    ~FakeDriver() override { StopReceiving(); }

    bool HandlesDriverID(const std::string&) const override { return true; }
    void Open() override { StartReceiving(); }

    void Feed(const std::string& bytes) {
        HandleReceived(bytes.data(), bytes.size(), Clock::now());
    }

    void Queue(const std::string& bytes) {
        std::lock_guard<std::mutex> lock(input_mutex_);
        input_ += bytes;
    }

    void Unplug() {
        std::lock_guard<std::mutex> lock(input_mutex_);
        unplugged_ = true;
    }

    std::string Encode(FrameType type, std::uint32_t sequence, const std::string& payload) {
        WriteMessage(type, sequence, payload);
        return written_;
    }

protected:
    void InterruptServiceRoutine() override {
        std::string bytes;
        {
            std::lock_guard<std::mutex> lock(input_mutex_);
            if (unplugged_) throw std::runtime_error("unplugged");
            bytes.swap(input_);
        }
        Feed(bytes);
        std::this_thread::yield();
    }

    WriteTiming WriteRaw(const std::string& bytes) override {
        written_ = bytes;
        return {};
    }

private:
    std::string written_;
    std::mutex input_mutex_;
    std::string input_;
    bool unplugged_ = false;
};

// Both ends must agree on these exact bytes (see README.md, "Wire format").
const std::string kFrame =
    "\x02"
    "Q00000001hello4DAE"
    "\x03";

void TestWireFormat() {
    FakeDriver driver;
    CHECK(SerialDriver::FramedSize(5) == kFrame.size());

    Configuration slow;
    slow.baud = 1200;
    slow.data_bits = 8;
    slow.parity = "even";
    slow.stop_bits = 2;  // 12 bits per byte -> 10 ms/byte -> 200 ms for 20 bytes
    driver.Configure(slow);
    // WriteTimeout = WireTime * 2 + 1000 ms = 1400 ms
    CHECK(driver.WriteTimeout(20) == std::chrono::milliseconds(1400));

    CHECK(driver.Encode(FrameType::Request, 1, "hello") == kFrame);
    CHECK(driver.Encode(FrameType::Reply, 0xABCD, "").substr(0, 10) ==
          "\x02"
          "R0000ABCD");
}

void TestDecoding() {
    FakeDriver driver;
    int notified = 0;
    driver.Subscribe([&notified] { ++notified; });

    // Line noise first, then the frame split across two reads.
    driver.Feed(std::string("\x00\xff", 2) + kFrame.substr(0, 7));
    CHECK(!driver.GetMessage());
    driver.Feed(kFrame.substr(7));
    auto message = driver.GetMessage();
    CHECK(message.has_value());
    CHECK(message->type == FrameType::Request);
    CHECK(message->sequence == 1);
    CHECK(message->payload == "hello");
    CHECK(notified == 1);

    std::string corrupt = kFrame;
    corrupt[10] ^= 1;
    driver.Feed(corrupt);
    CHECK(!driver.GetMessage());
    CHECK(driver.BadFrames() == 1);

    // A good checksum but an unknown frame type.
    driver.Feed(
        "\x02"
        "X00000001helloDDA4"
        "\x03");
    CHECK(!driver.GetMessage());
    CHECK(driver.BadFrames() == 2);

    // A truncated frame must not swallow the next one.
    driver.Feed(kFrame.substr(0, 8) + kFrame);
    CHECK(driver.GetMessage().has_value());
    CHECK(!driver.GetMessage());

    // A frame may hold at most 65536 bytes between STX and ETX.
    const std::string largest = driver.Encode(FrameType::Request, 2, std::string(65536 - 13, 'a'));
    driver.Feed(largest);
    CHECK(driver.GetMessage().has_value());
    CHECK(driver.BadFrames() == 2);
    driver.Feed(driver.Encode(FrameType::Request, 3, std::string(65536 - 12, 'a')));
    CHECK(!driver.GetMessage());
    CHECK(driver.BadFrames() == 3);
}

void TestReplyDecoding() {
    FakeDriver driver;
    driver.Feed(
        "\x02"
        "R0000ABCDD53B"
        "\x03");
    const auto message = driver.GetMessage();
    CHECK(message.has_value());
    CHECK(message->type == FrameType::Reply);
    CHECK(message->sequence == 0xABCD);
    CHECK(message->payload.empty());
}

// Exercises the receive thread against the main thread, for TSan.
void TestReceiveThread() {
    constexpr int kCount = 200;
    {
        FakeDriver healthy;
        healthy.Open();
    }  // hangs here if the destructor cannot stop the thread

    std::atomic<int> notified{0};
    FakeDriver driver;
    driver.Subscribe([&notified] { ++notified; });
    driver.Open();

    int received = 0;
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    for (int i = 0; i < kCount; ++i) {
        driver.Queue(kFrame);
        if (i == kCount / 2) {
            // Exercise concurrent Subscribe() while the receive thread calls Notify().
            driver.Subscribe([] {});
        }
        if (driver.GetMessage()) ++received;
        CHECK(driver.Failure().empty());
    }
    while (received < kCount && Clock::now() < deadline) {
        if (driver.GetMessage()) ++received;
    }
    CHECK(received == kCount);

    // Every message notified once; the failure must notify once more.
    driver.Unplug();
    // Read while the receive thread may still be writing, so TSan sees an unlocked access.
    while (driver.Failure().empty() && Clock::now() < deadline) std::this_thread::yield();
    while (notified <= kCount && Clock::now() < deadline) std::this_thread::yield();
    CHECK(notified == kCount + 1);
    CHECK(driver.Failure() == "unplugged");
}

void TestBoundedQueue() {
    FakeDriver driver;
    constexpr std::size_t kExtra = 5;
    const std::size_t total = SerialDriver::kMaxQueuedMessages + kExtra;
    for (std::size_t i = 1; i <= total; ++i) {
        driver.Feed(driver.Encode(FrameType::Reply, static_cast<std::uint32_t>(i), "x"));
    }
    CHECK(driver.DroppedMessages() == kExtra);
    const auto first = driver.GetMessage();
    CHECK(first.has_value());
    CHECK(first->sequence == kExtra + 1);
    std::size_t remaining = 1;
    while (driver.GetMessage()) ++remaining;
    CHECK(remaining == SerialDriver::kMaxQueuedMessages);
}

}  // namespace

int main() {
    TestWireFormat();
    TestDecoding();
    TestReplyDecoding();
    TestBoundedQueue();
    TestReceiveThread();
    return 0;
}
