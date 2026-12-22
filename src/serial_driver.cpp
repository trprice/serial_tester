#include "serial_driver.h"

#include <array>
#include <cstdio>
#include <exception>
#include <utility>

namespace {

constexpr char kStx = '\x02';
constexpr char kEtx = SerialDriver::kEndOfFrame;
constexpr std::size_t kHeader = 9;   // type + sequence
constexpr std::size_t kTrailer = 4;  // CRC
constexpr std::size_t kMaxFrame = 65536;

constexpr std::array<std::uint16_t, 256> MakeCrc16Table() {
    std::array<std::uint16_t, 256> table{};
    for (std::size_t i = 0; i < 256; ++i) {
        auto crc = static_cast<std::uint16_t>(i << 8);
        for (int bit = 0; bit < 8; ++bit) {
            crc = static_cast<std::uint16_t>((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1);
        }
        table[i] = crc;
    }
    return table;
}

constexpr std::array<std::uint16_t, 256> kCrc16Table = MakeCrc16Table();

// CRC-16/CCITT-FALSE
std::uint16_t Crc16(const char* data, std::size_t size) {
    std::uint16_t crc = 0xFFFF;
    for (std::size_t i = 0; i < size; ++i) {
        const auto index =
            static_cast<std::size_t>((crc >> 8) ^ static_cast<unsigned char>(data[i]));
        crc = static_cast<std::uint16_t>((crc << 8) ^ kCrc16Table[index]);
    }
    return crc;
}

bool ParseHex(std::string_view text, std::uint32_t& value) {
    if (text.empty() || text.size() > 8) return false;
    std::uint32_t result = 0;
    for (char c : text) {
        std::uint32_t digit = 0;
        if (c >= '0' && c <= '9') {
            digit = static_cast<std::uint32_t>(c - '0');
        } else if (c >= 'A' && c <= 'F') {
            digit = static_cast<std::uint32_t>(c - 'A' + 10);
        } else {
            return false;
        }
        result = (result << 4) | digit;
    }
    value = result;
    return true;
}

}  // namespace

WriteTiming SerialDriver::WriteMessage(FrameType type, std::uint32_t sequence,
                                       const std::string& payload) {
    std::string frame;
    frame.reserve(FramedSize(payload.size()));
    frame.push_back(kStx);
    char header[16];
    std::snprintf(header, sizeof header, "%c%08X", static_cast<char>(type),
                  static_cast<unsigned>(sequence));
    frame.append(header, kHeader);
    frame.append(payload);
    char crc[8];
    std::snprintf(crc, sizeof crc, "%04X",
                  static_cast<unsigned>(Crc16(frame.data() + 1, kHeader + payload.size())));
    frame.append(crc, kTrailer);
    frame.push_back(kEtx);
    return WriteRaw(frame);
}

std::optional<Message> SerialDriver::GetMessage() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (messages_.empty()) return std::nullopt;
    Message message = std::move(messages_.front());
    messages_.pop_front();
    return message;
}

void SerialDriver::Subscribe(std::function<void()> callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto next = std::make_shared<SubscriberList>(*subscribers_);
    next->push_back(std::move(callback));
    subscribers_ = std::move(next);
}

void SerialDriver::Notify() {
    std::shared_ptr<const SubscriberList> subscribers;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        subscribers = subscribers_;
    }
    for (const auto& subscriber : *subscribers) subscriber();
}

std::chrono::duration<double> SerialDriver::WireTime(std::size_t bytes) const {
    const int bits = 1 + config_.data_bits + (config_.parity == "none" ? 0 : 1) + config_.stop_bits;
    return std::chrono::duration<double>(static_cast<double>(bytes) * bits / config_.baud);
}

std::chrono::milliseconds SerialDriver::WriteTimeout(std::size_t bytes) const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(WireTime(bytes) * 2) +
           std::chrono::milliseconds(1000);
}

std::string SerialDriver::Failure() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return failure_;
}

void SerialDriver::HandleReceived(const char* data, std::size_t size, TimePoint when) {
    for (std::size_t i = 0; i < size; ++i) {
        const char c = data[i];
        if (c == kStx) {  // always resynchronise on a new start
            frame_.clear();
            in_frame_ = true;
        } else if (!in_frame_) {
            continue;  // line noise between frames
        } else if (c == kEtx) {
            in_frame_ = false;
            DecodeFrame(when);
        } else if (frame_.size() < kMaxFrame) {
            frame_ += c;
        } else {
            in_frame_ = false;
            ++bad_frames_;
        }
    }
}

void SerialDriver::DecodeFrame(TimePoint when) {
    std::uint32_t sequence = 0;
    std::uint32_t crc = 0;
    const std::string_view view(frame_);
    if (view.size() < kHeader + kTrailer || (view[0] != 'Q' && view[0] != 'R') ||
        !ParseHex(view.substr(1, 8), sequence) ||
        !ParseHex(view.substr(view.size() - kTrailer), crc) ||
        crc != Crc16(view.data(), view.size() - kTrailer)) {
        ++bad_frames_;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (messages_.size() >= kMaxQueuedMessages) {
            messages_.pop_front();
            ++dropped_messages_;
        }
        messages_.push_back({static_cast<FrameType>(view[0]), sequence,
                             frame_.substr(kHeader, frame_.size() - kHeader - kTrailer), when});
    }
    Notify();
}

void SerialDriver::StartReceiving() {
    running_ = true;
    receiver_ = std::thread([this] {
        try {
            while (running_) InterruptServiceRoutine();
        } catch (const std::exception& error) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                failure_ = error.what();
            }
            Notify();  // wake anyone waiting so they see the failure
        }
    });
}

void SerialDriver::StopReceiving() {
    running_ = false;
    if (receiver_.joinable()) receiver_.join();
}
