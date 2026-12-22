#pragma once

#include "configurable.h"
#include "configuration.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

class Logging;

using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

// Frames on the wire: STX, type, 8 hex sequence, payload, 4 hex CRC-16, ETX.
// The type tells a reply apart from our own echo on a half-duplex bus, and the
// sequence number stops a late reply being counted against the next message.
enum class FrameType : char { Request = 'Q', Reply = 'R' };

struct Message {
    FrameType type;
    std::uint32_t sequence;
    std::string payload;
    TimePoint received;  // when the last byte reached this program
};

struct WriteTiming {
    TimePoint api_start;     // just before the OS write call
    TimePoint api_returned;  // the OS has accepted all the data
    TimePoint drained;       // the OS or driver reports the transmitter empty
    bool drain_confirmed = false;
    std::size_t bytes = 0;  // framed length
};

class SerialDriver : public Configurable {
public:
    static constexpr std::size_t kFrameOverhead = 15;  // STX + type + 8 hex + 4 hex + ETX
    static constexpr std::size_t kMaxQueuedMessages = 1024;
    // ETX ends every frame and appears nowhere else in one, so the drivers
    // use it as the FTDI event character when 'event_char' is on.
    static constexpr char kEndOfFrame = '\x03';
    static constexpr std::size_t FramedSize(std::size_t payload_size) {
        return payload_size + kFrameOverhead;
    }

    void Configure(const Configuration& config) override { config_ = config; }
    void SetLogging(Logging* log) { log_ = log; }

    // Opens the configured port and starts receiving. Throws on failure.
    virtual void Open() = 0;

    // Blocks until the driver reports the data sent. Throws on I/O failure.
    WriteTiming WriteMessage(FrameType type, std::uint32_t sequence, const std::string& payload);

    // Next received message, or nothing if none is waiting.
    std::optional<Message> GetMessage();

    // Callbacks run on the receive thread when a message becomes available.
    void Subscribe(std::function<void()> callback);

    // Time the UART needs to shift out this many bytes at the configured settings.
    std::chrono::duration<double> WireTime(std::size_t bytes) const;

    // Upper bound for a blocking write + drain of this many bytes.
    std::chrono::milliseconds WriteTimeout(std::size_t bytes) const;

    std::string Failure() const;  // empty while the receive side is healthy
    unsigned BadFrames() const { return bad_frames_; }
    unsigned DroppedMessages() const { return dropped_messages_; }

protected:
    // Waits briefly for incoming data and passes it to HandleReceived(). Called
    // repeatedly on the receive thread; the user-space stand-in for an ISR.
    virtual void InterruptServiceRoutine() = 0;

    virtual WriteTiming WriteRaw(const std::string& bytes) = 0;

    void Notify();
    void HandleReceived(const char* data, std::size_t size, TimePoint when);

    // A derived class starts this once the port is open and MUST stop it in its
    // own destructor, before closing the port.
    void StartReceiving();
    void StopReceiving();

    Configuration config_;
    Logging* log_ = nullptr;

private:
    void DecodeFrame(TimePoint when);

    using SubscriberList = std::vector<std::function<void()>>;

    std::thread receiver_;
    std::atomic<bool> running_{false};
    std::atomic<unsigned> bad_frames_{0};
    std::atomic<unsigned> dropped_messages_{0};

    mutable std::mutex mutex_;  // guards the members below
    std::deque<Message> messages_;
    std::shared_ptr<const SubscriberList> subscribers_ = std::make_shared<const SubscriberList>();
    std::string failure_;

    // Used only by the receive thread.
    std::string frame_;
    bool in_frame_ = false;
};
