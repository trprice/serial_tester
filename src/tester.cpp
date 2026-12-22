#include "tester.h"

#include "configuration.h"
#include "logging.h"
#include "serial_driver.h"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace {

double Ms(std::chrono::duration<double> time) { return time.count() * 1000.0; }

std::string Fixed(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.3f", value);
    return text;
}

struct Stats {
    double sum = 0, low = 0, high = 0;
    unsigned count = 0;

    void Add(double value) {
        low = count ? std::min(low, value) : value;
        high = count ? std::max(high, value) : value;
        sum += value;
        ++count;
    }

    std::string Text(const char* name) const {
        char line[160];
        if (!count) {
            std::snprintf(line, sizeof line, "  %-40s no samples", name);
        } else {
            std::snprintf(line, sizeof line, "  %-40s avg %9.3f  min %9.3f  max %9.3f  (n=%u)",
                          name, sum / count, low, high, count);
        }
        return line;
    }
};

// Times derived from one write.
struct Sent {
    double accept;    // OS write call until the OS accepted the data
    double extra;     // further time until the driver reported it sent
    double total;     // handed to SerialDriver until on the wire
    double os_total;  // OS write call until on the wire
    bool early;       // driver reported "sent" sooner than the baud rate allows
};

Sent Measure(const SerialDriver& driver, TimePoint handed, const WriteTiming& timing) {
    const TimePoint floor = timing.api_start + std::chrono::duration_cast<Clock::duration>(
                                                   driver.WireTime(timing.bytes));
    // "Reasonably on the wire": the driver says so AND enough time has passed.
    const TimePoint on_wire = std::max(timing.drained, floor);
    return {Ms(timing.api_returned - timing.api_start), Ms(timing.drained - timing.api_returned),
            Ms(on_wire - handed), Ms(on_wire - timing.api_start), timing.drained < floor};
}

struct WriteStats {
    Stats total, os_total, accept, extra;
    unsigned writes = 0, early = 0, unconfirmed = 0;

    void Add(const Sent& sent, bool confirmed) {
        total.Add(sent.total);
        os_total.Add(sent.os_total);
        accept.Add(sent.accept);
        if (confirmed) extra.Add(sent.extra);
        ++writes;
        if (!confirmed)
            ++unconfirmed;
        else if (sent.early)
            ++early;
    }

    void Report(Logging& log) const {
        log.Info(total.Text("SerialDriver hand-off to on wire"));
        log.Info(os_total.Text("OS write call to on wire"));
        log.Info(accept.Text("  - time inside the OS write API"));
        log.Info(extra.Text("  - additional wait for drain report"));
        if (early) {
            log.Warn("  driver reported drained sooner than physically possible in " +
                     std::to_string(early) + " of " + std::to_string(writes) +
                     " writes; on-wire times for those use the baud-rate calculation");
        }
        if (unconfirmed) {
            log.Warn("  driver gave no drain report for " + std::to_string(unconfirmed) +
                     " writes; on-wire times for those are calculated");
        }
    }
};

// Set by the driver's Notify() from the receive thread. Shared with the callback
// so it stays valid for as long as the driver may call it.
struct Signal {
    std::mutex mutex;
    std::condition_variable changed;
    bool set = false;

    void Raise() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            set = true;
        }
        changed.notify_all();
    }

    void WaitUntil(TimePoint deadline) {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait_until(lock, deadline, [this] { return set; });
        set = false;
    }
};

void CheckHealthy(const SerialDriver& driver) {
    const std::string failure = driver.Failure();
    if (!failure.empty()) throw std::runtime_error("receive failed: " + failure);
}

void SleepInterruptible(std::chrono::milliseconds duration, const std::atomic<bool>& stop) {
    const TimePoint until = Clock::now() + duration;
    while (!stop) {
        const auto remaining = until - Clock::now();
        if (remaining <= Clock::duration::zero()) break;
        std::this_thread::sleep_for(std::min(
            remaining, std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(50))));
    }
}

int RunMain(const Configuration& config, SerialDriver& driver, Logging& log, Signal& signal,
            const std::atomic<bool>& stop) {
    WriteStats writes;
    Stats round_trip, echo;
    unsigned timeouts = 0;

    for (int i = 1; !stop; ++i) {
        CheckHealthy(driver);
        while (driver.GetMessage()) {
        }  // discard anything stale

        const auto sequence = static_cast<std::uint32_t>(i);
        const TimePoint handed = Clock::now();
        const WriteTiming timing =
            driver.WriteMessage(FrameType::Request, sequence, config.message);
        const Sent sent = Measure(driver, handed, timing);
        writes.Add(sent, timing.drain_confirmed);

        const TimePoint deadline = handed + std::chrono::milliseconds(config.reply_timeout_ms);
        std::optional<Message> reply;
        const auto drain_messages = [&] {
            while (auto message = driver.GetMessage()) {
                if (message->sequence != sequence) continue;
                if (message->type == FrameType::Reply) {
                    reply = std::move(message);
                    return;
                }
                // Our own request coming back: the adapter echoes what it sends.
                echo.Add(Ms(message->received - handed));
            }
            CheckHealthy(driver);
        };
        drain_messages();
        while (!reply && !stop && Clock::now() < deadline) {
            // Wake at least every 100 ms to notice Ctrl+C.
            signal.WaitUntil(std::min(deadline, Clock::now() + std::chrono::milliseconds(100)));
            drain_messages();
        }

        std::string line = "#" + std::to_string(i) + ": to wire " + Fixed(sent.total) +
                           " ms (OS to wire " + Fixed(sent.os_total) + " ms)";
        if (reply) {
            const double elapsed = Ms(reply->received - handed);
            round_trip.Add(elapsed);
            log.Info(line + ", round trip " + Fixed(elapsed) + " ms");
        } else if (!stop) {
            ++timeouts;
            log.Warn(line + ", no reply");
        }
        if (i == config.iterations) break;
        if (!stop && config.interval_ms > 0) {
            SleepInterruptible(std::chrono::milliseconds(config.interval_ms), stop);
        }
    }

    log.Info("---- results in milliseconds ----");
    writes.Report(log);
    log.Info(round_trip.Text("SerialDriver hand-off to reply received"));
    if (echo.count) log.Info(echo.Text("SerialDriver hand-off to own echo"));
    log.Info("  replies missing: " + std::to_string(timeouts) +
             ", corrupt frames: " + std::to_string(driver.BadFrames()) +
             ", dropped messages: " + std::to_string(driver.DroppedMessages()));
    return round_trip.count ? 0 : 2;
}

int RunResponder(const Configuration& config, SerialDriver& driver, Logging& log, Signal& signal,
                 const std::atomic<bool>& stop) {
    WriteStats writes;
    Stats turnaround;
    log.Info("waiting for messages; press Ctrl+C to finish");

    while (!stop) {
        signal.WaitUntil(Clock::now() + std::chrono::milliseconds(100));
        while (auto message = driver.GetMessage()) {
            if (message->type != FrameType::Request) continue;  // e.g. our own echo
            if (config.reply_delay_ms > 0) {
                SleepInterruptible(std::chrono::milliseconds(config.reply_delay_ms), stop);
                if (stop) break;
            }
            const TimePoint handed = Clock::now();
            const WriteTiming timing =
                driver.WriteMessage(FrameType::Reply, message->sequence, config.response);
            const Sent sent = Measure(driver, handed, timing);
            writes.Add(sent, timing.drain_confirmed);
            turnaround.Add(Ms(timing.api_start - message->received));
            log.Info("replied to #" + std::to_string(message->sequence) + ": to wire " +
                     Fixed(sent.total) + " ms (OS to wire " + Fixed(sent.os_total) + " ms)");
        }
        CheckHealthy(driver);
    }

    log.Info("---- results in milliseconds ----");
    writes.Report(log);
    log.Info(turnaround.Text("request received to reply write call"));
    log.Info("  corrupt frames: " + std::to_string(driver.BadFrames()) +
             ", dropped messages: " + std::to_string(driver.DroppedMessages()));
    return 0;
}

}  // namespace

int RunTester(const Configuration& config, SerialDriver& driver, Logging& log,
              const std::atomic<bool>& stop) {
    auto signal = std::make_shared<Signal>();
    driver.Subscribe([signal] { signal->Raise(); });
    driver.Open();

    const std::string& outgoing = config.main_instance ? config.message : config.response;
    const std::size_t framed = SerialDriver::FramedSize(outgoing.size());
    log.Info(std::string(config.main_instance ? "main" : "responder") + " instance on " +
             config.port + " at " + std::to_string(config.baud) + " baud; " +
             std::to_string(framed) + " bytes per message, " + Fixed(Ms(driver.WireTime(framed))) +
             " ms on the wire");

    return config.main_instance ? RunMain(config, driver, log, *signal, stop)
                                : RunResponder(config, driver, log, *signal, stop);
}
