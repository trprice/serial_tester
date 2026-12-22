#include "logging.h"

#include "configuration.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <stdexcept>

namespace {

const bool kConsoleRegistered =
    Configurable::Register([] { return std::make_unique<ConsoleLogger>(); });
const bool kFileRegistered = Configurable::Register([] { return std::make_unique<FileLogger>(); });

std::string Timestamp() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t seconds = system_clock::to_time_t(now);
    const int millis =
        static_cast<int>(duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &seconds);
#else
    localtime_r(&seconds, &parts);
#endif
    char date[32];
    std::strftime(date, sizeof date, "%Y-%m-%d %H:%M:%S", &parts);
    char text[48];
    std::snprintf(text, sizeof text, "%s.%03d", date, millis);
    return text;
}

}  // namespace

void ConsoleLogger::Write(const std::string& line) { std::cout << line << '\n' << std::flush; }

void FileLogger::Configure(const Configuration& config) {
    file_.open(config.log_file, std::ios::app);
    if (!file_) throw std::runtime_error("cannot open log file " + config.log_file);
}

void FileLogger::Write(const std::string& line) { file_ << line << '\n' << std::flush; }

void Logging::Configure(const Configuration& config) {
    LogLevel level = LogLevel::Info;
    if (config.log_level == "debug") {
        level = LogLevel::Debug;
    } else if (config.log_level == "info") {
        level = LogLevel::Info;
    } else if (config.log_level == "warn") {
        level = LogLevel::Warn;
    } else if (config.log_level == "error") {
        level = LogLevel::Error;
    } else {
        throw std::runtime_error("logging level must be debug, info, warn or error");
    }

    std::vector<std::unique_ptr<Logger>> loggers;
    for (const std::string& id : config.log_outputs) {
        auto logger = Configurable::Create<Logger>(id);
        if (!logger) throw std::runtime_error("no logger handles output '" + id + "'");
        logger->Configure(config);
        loggers.push_back(std::move(logger));
    }
    std::lock_guard<std::mutex> lock(mutex_);
    SetLogLevel(level);
    loggers_ = std::move(loggers);
}

void Logging::SetLogLevel(LogLevel level) { level_.store(level, std::memory_order_relaxed); }

void Logging::Write(LogLevel level, const std::string& message) {
    static const char* const kNames[] = {"DEBUG", "INFO ", "WARN ", "ERROR"};
    if (level < level_.load(std::memory_order_relaxed)) return;
    const std::string line = Timestamp() + " " + kNames[static_cast<int>(level)] + " " + message;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& logger : loggers_) logger->Write(line);
}
