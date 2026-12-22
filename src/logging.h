#pragma once

#include "configurable.h"

#include <atomic>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

enum class LogLevel { Debug, Info, Warn, Error };

// One log destination.
class Logger : public Configurable {
public:
    virtual void Write(const std::string& line) = 0;
};

class ConsoleLogger : public Logger {
public:
    bool HandlesDriverID(const std::string& id) const override { return id == "console"; }
    void Configure(const Configuration&) override {}
    void Write(const std::string& line) override;
};

class FileLogger : public Logger {
public:
    bool HandlesDriverID(const std::string& id) const override { return id == "file"; }
    void Configure(const Configuration& config) override;
    void Write(const std::string& line) override;

private:
    std::ofstream file_;
};

// Thread-safe front end that sends each message to every configured Logger.
class Logging {
public:
    void Configure(const Configuration& config);

    void SetLogLevel(LogLevel level);
    void Write(LogLevel level, const std::string& message);

    void Debug(const std::string& message) { Write(LogLevel::Debug, message); }
    void Info(const std::string& message) { Write(LogLevel::Info, message); }
    void Warn(const std::string& message) { Write(LogLevel::Warn, message); }
    void Error(const std::string& message) { Write(LogLevel::Error, message); }

private:
    std::atomic<LogLevel> level_{LogLevel::Info};
    std::mutex mutex_;
    std::vector<std::unique_ptr<Logger>> loggers_;
};
