#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "configuration.h"
#include "logging.h"
#include "serial_driver.h"
#include "tester.h"

namespace {

// Lines written through the "capture" log output, which main() registers.
class CapturedLog {
public:
    void Add(const std::string& line) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lines_.push_back(line);
        }
        changed_.notify_all();
    }

    void Clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        lines_.clear();
    }

    // True if one line holds 'text', and 'also' too when given.
    bool Contains(const std::string& text, const std::string& also = "") {
        std::lock_guard<std::mutex> lock(mutex_);
        return ContainsLocked(text, also);
    }

    bool WaitFor(const std::string& text, std::chrono::seconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return ContainsLocked(text, ""); });
    }

private:
    bool ContainsLocked(const std::string& text, const std::string& also) const {
        return std::any_of(lines_.begin(), lines_.end(), [&](const std::string& line) {
            return line.find(text) != std::string::npos && line.find(also) != std::string::npos;
        });
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::string> lines_;
};

CapturedLog& Captured() {
    static CapturedLog log;
    return log;
}

class CaptureLogger : public Logger {
public:
    bool HandlesDriverID(const std::string& id) const override { return id == "capture"; }
    void Configure(const Configuration&) override {}
    void Write(const std::string& line) override { Captured().Add(line); }
};

class LoopbackDriver : public SerialDriver {
public:
    ~LoopbackDriver() override { StopReceiving(); }

    bool HandlesDriverID(const std::string&) const override { return true; }
    void Open() override { StartReceiving(); }

    void SetWriteHook(std::function<void(const std::string&)> hook) {
        write_hook_ = std::move(hook);
    }

    void QueueIncoming(const std::string& bytes) {
        std::lock_guard<std::mutex> lock(input_mutex_);
        input_ += bytes;
    }

    int WriteCount() const { return write_count_.load(); }

    // How the fake reports the drain: confirmed 'after' the write call
    // started (but never before it returned), or not confirmed at all.
    void SetDrain(bool confirmed, Clock::duration after) {
        drain_confirmed_ = confirmed;
        drain_after_ = after;
    }

    static std::string BuildFrame(FrameType type, std::uint32_t sequence,
                                  const std::string& payload) {
        class Encoder : public SerialDriver {
        public:
            bool HandlesDriverID(const std::string&) const override { return false; }
            void Open() override {}
            std::string Run(FrameType t, std::uint32_t s, const std::string& p) {
                WriteMessage(t, s, p);
                return out_;
            }

        protected:
            void InterruptServiceRoutine() override {}
            WriteTiming WriteRaw(const std::string& bytes) override {
                out_ = bytes;
                return {};
            }

        private:
            std::string out_;
        };
        Encoder encoder;
        return encoder.Run(type, sequence, payload);
    }

protected:
    void InterruptServiceRoutine() override {
        std::string bytes;
        {
            std::lock_guard<std::mutex> lock(input_mutex_);
            bytes.swap(input_);
        }
        if (!bytes.empty()) {
            HandleReceived(bytes.data(), bytes.size(), Clock::now());
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    WriteTiming WriteRaw(const std::string& bytes) override {
        WriteTiming timing;
        timing.bytes = bytes.size();
        timing.api_start = Clock::now();
        ++write_count_;
        if (write_hook_) write_hook_(bytes);
        timing.api_returned = Clock::now();
        timing.drain_confirmed = drain_confirmed_;
        timing.drained = drain_confirmed_
                             ? std::max(timing.api_returned, timing.api_start + drain_after_)
                             : timing.api_returned;
        return timing;
    }

private:
    bool drain_confirmed_ = true;
    Clock::duration drain_after_{};
    std::function<void(const std::string&)> write_hook_;
    std::mutex input_mutex_;
    std::string input_;
    std::atomic<int> write_count_{0};
};

Configuration BaseConfig(bool main_instance) {
    Configuration config;
    config.port = "COM1";
    config.main_instance = main_instance;
    config.message = "ping";
    config.response = "pong";
    config.log_outputs = {"capture"};
    Captured().Clear();
    return config;
}

// Runs one main-instance iteration that gets its reply, with the given drain.
void RunOneRoundTrip(Configuration config, bool confirmed, Clock::duration after) {
    config.iterations = 1;
    config.interval_ms = 0;

    Logging log;
    log.Configure(config);

    LoopbackDriver driver;
    driver.Configure(config);
    driver.SetDrain(confirmed, after);
    driver.SetWriteHook([&](const std::string&) {
        driver.QueueIncoming(LoopbackDriver::BuildFrame(FrameType::Reply, 1, "pong"));
    });

    std::atomic<bool> stop{false};
    CHECK(RunTester(config, driver, log, stop) == 0);
}

const char* const kEarlyWarning = "sooner than physically possible";
const char* const kUnconfirmedWarning = "gave no drain report";

// A drain report later than the baud-rate time is the time on the wire.
void TestOnWireUsesLateDrainReport() {
    RunOneRoundTrip(BaseConfig(true), true, std::chrono::milliseconds(100));
    CHECK(Captured().Contains("OS to wire 100.000 ms"));
    CHECK(!Captured().Contains(kEarlyWarning));
    CHECK(!Captured().Contains(kUnconfirmedWarning));
}

// "ping" frames to 19 bytes: 19 * 10 bits at 1200 baud is 158.333 ms.
void TestEarlyDrainReportUsesWireTime() {
    Configuration config = BaseConfig(true);
    config.baud = 1200;
    RunOneRoundTrip(config, true, Clock::duration::zero());
    CHECK(Captured().Contains("OS to wire 158.333 ms"));
    CHECK(Captured().Contains(std::string(kEarlyWarning) + " in 1 of 1 writes"));
    CHECK(!Captured().Contains(kUnconfirmedWarning));
}

void TestUnconfirmedDrainUsesWireTime() {
    Configuration config = BaseConfig(true);
    config.baud = 1200;
    RunOneRoundTrip(config, false, Clock::duration::zero());
    CHECK(Captured().Contains("OS to wire 158.333 ms"));
    CHECK(Captured().Contains(std::string(kUnconfirmedWarning) + " for 1 writes"));
    CHECK(!Captured().Contains(kEarlyWarning));
}

// Regression test: if a reply arrives during a slow WriteMessage that already
// exceeded reply_timeout_ms, RunMain must still collect it instead of timing out.
void TestSlowWriteReplyAlreadyQueued() {
    Configuration config = BaseConfig(true);
    config.iterations = 1;
    config.reply_timeout_ms = 10;
    config.interval_ms = 0;

    Logging log;
    log.Configure(config);

    std::mutex ready_mutex;
    std::condition_variable ready_cv;
    bool reply_delivered = false;

    LoopbackDriver driver;
    driver.Configure(config);
    driver.Subscribe([&] {
        {
            std::lock_guard<std::mutex> lock(ready_mutex);
            reply_delivered = true;
        }
        ready_cv.notify_all();
    });
    driver.SetWriteHook([&](const std::string&) {
        driver.QueueIncoming(LoopbackDriver::BuildFrame(FrameType::Reply, 1, "pong"));
        // Wait until the receive thread has decoded the reply into messages_,
        // then sleep past reply_timeout_ms before returning from WriteRaw.
        std::unique_lock<std::mutex> lock(ready_mutex);
        CHECK(ready_cv.wait_for(lock, std::chrono::seconds(5), [&] { return reply_delivered; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    });

    std::atomic<bool> stop{false};
    CHECK(RunTester(config, driver, log, stop) == 0);
}

// Regression test: RunMain must not sleep interval_ms after the final iteration.
void TestNoSleepAfterLastIteration() {
    Configuration config = BaseConfig(true);
    config.iterations = 1;
    config.reply_timeout_ms = 500;
    config.interval_ms = 10000;

    Logging log;
    log.Configure(config);

    LoopbackDriver driver;
    driver.Configure(config);
    driver.SetWriteHook([&](const std::string&) {
        driver.QueueIncoming(LoopbackDriver::BuildFrame(FrameType::Reply, 1, "pong"));
    });

    std::atomic<bool> stop{false};
    const TimePoint start = Clock::now();
    CHECK(RunTester(config, driver, log, stop) == 0);
    CHECK(Clock::now() - start < std::chrono::seconds(1));
}

// Regression test: stop interrupts interval_ms between iterations promptly.
void TestStopInterruptsInterval() {
    Configuration config = BaseConfig(true);
    config.iterations = 5;
    config.reply_timeout_ms = 500;
    config.interval_ms = 10000;

    Logging log;
    log.Configure(config);

    LoopbackDriver driver;
    driver.Configure(config);
    driver.SetWriteHook([&](const std::string&) {
        driver.QueueIncoming(LoopbackDriver::BuildFrame(FrameType::Reply, 1, "pong"));
    });

    // Stop once the first round trip is logged, so the main thread is in (or
    // about to enter) the interval sleep, however slowly the test runs.
    std::atomic<bool> stop{false};
    std::thread stopper([&] {
        CHECK(Captured().WaitFor("round trip", std::chrono::seconds(5)));
        stop = true;
    });

    const TimePoint start = Clock::now();
    CHECK(RunTester(config, driver, log, stop) == 0);
    stopper.join();
    CHECK(Clock::now() - start < std::chrono::seconds(1));
    CHECK(driver.WriteCount() == 1);
}

// Regression test: stop interrupts reply_delay_ms in responder mode promptly.
void TestStopInterruptsReplyDelay() {
    Configuration config = BaseConfig(false);
    config.reply_delay_ms = 10000;

    Logging log;
    log.Configure(config);

    std::mutex ready_mutex;
    std::condition_variable ready_cv;
    bool delivered = false;

    LoopbackDriver driver;
    driver.Configure(config);
    driver.Subscribe([&] {
        {
            std::lock_guard<std::mutex> lock(ready_mutex);
            delivered = true;
        }
        ready_cv.notify_all();
    });
    driver.QueueIncoming(LoopbackDriver::BuildFrame(FrameType::Request, 1, "ping"));

    std::atomic<bool> stop{false};
    std::thread stopper([&] {
        std::unique_lock<std::mutex> lock(ready_mutex);
        ready_cv.wait_for(lock, std::chrono::seconds(5), [&] { return delivered; });
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        stop = true;
    });

    const TimePoint start = Clock::now();
    CHECK(RunTester(config, driver, log, stop) == 0);
    stopper.join();
    CHECK(delivered);
    CHECK(Clock::now() - start < std::chrono::seconds(1));
    CHECK(driver.WriteCount() == 0);
}

void TestResponderRepliesAndIgnoresEcho() {
    Configuration config = BaseConfig(false);
    config.reply_delay_ms = 0;

    Logging log;
    log.Configure(config);

    std::atomic<bool> stop{false};
    LoopbackDriver driver;
    driver.Configure(config);
    driver.SetWriteHook([&](const std::string&) { stop = true; });
    // Queue a Reply (e.g. own echo) followed by a real Request.
    driver.QueueIncoming(LoopbackDriver::BuildFrame(FrameType::Reply, 1, "pong"));
    driver.QueueIncoming(LoopbackDriver::BuildFrame(FrameType::Request, 7, "ping"));

    CHECK(RunTester(config, driver, log, stop) == 0);
    CHECK(driver.WriteCount() == 1);
}

void TestMainTimeoutAndEcho() {
    Configuration config = BaseConfig(true);
    config.iterations = 1;
    config.reply_timeout_ms = 200;
    config.interval_ms = 0;

    Logging log;
    log.Configure(config);

    LoopbackDriver driver;
    driver.Configure(config);
    // Feed own echo (Request) and wrong sequence Reply, but no matching Reply.
    driver.SetWriteHook([&](const std::string& bytes) {
        driver.QueueIncoming(bytes);
        driver.QueueIncoming(LoopbackDriver::BuildFrame(FrameType::Reply, 99, "wrong"));
    });

    std::atomic<bool> stop{false};
    CHECK(RunTester(config, driver, log, stop) == 2);
    CHECK(Captured().Contains("no reply"));
    CHECK(Captured().Contains("SerialDriver hand-off to own echo", "(n=1)"));
    CHECK(Captured().Contains("replies missing: 1"));
}

void TestLoggingAndConfigurable() {
    CHECK(!Configurable::Create<Logger>("nonexistent"));

    const char* const kLogPath = "test_tester_logging.log";
    std::remove(kLogPath);

    Configuration config = BaseConfig(true);
    config.log_level = "warn";
    config.log_outputs = {"file"};
    config.log_file = kLogPath;

    {
        Logging log;
        log.Configure(config);
        log.Info("filtered-out");
        log.Warn("kept-warn");

        std::thread worker([&] {
            for (int i = 0; i < 20; ++i) log.Error("thread-msg");
        });
        for (int i = 0; i < 20; ++i) log.Warn("main-msg");
        worker.join();
    }

    std::ifstream in(kLogPath);
    std::ostringstream contents;
    contents << in.rdbuf();
    const std::string text = contents.str();
    CHECK(text.find("filtered-out") == std::string::npos);
    CHECK(text.find("kept-warn") != std::string::npos);
    CHECK(text.find("thread-msg") != std::string::npos);
    CHECK(text.find("main-msg") != std::string::npos);
    std::remove(kLogPath);
}

}  // namespace

int main() {
    Configurable::Register([] { return std::make_unique<CaptureLogger>(); });
    TestOnWireUsesLateDrainReport();
    TestEarlyDrainReportUsesWireTime();
    TestUnconfirmedDrainUsesWireTime();
    TestSlowWriteReplyAlreadyQueued();
    TestNoSleepAfterLastIteration();
    TestStopInterruptsInterval();
    TestStopInterruptsReplyDelay();
    TestResponderRepliesAndIgnoresEcho();
    TestMainTimeoutAndEcho();
    TestLoggingAndConfigurable();
    return 0;
}
