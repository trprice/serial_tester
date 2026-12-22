#pragma once

#include <atomic>

class Configuration;
class Logging;
class SerialDriver;

// Runs the main or responder role until finished or 'stop' becomes true.
// The driver must be configured but not yet open. Returns the exit code.
int RunTester(const Configuration& config, SerialDriver& driver, Logging& log,
              const std::atomic<bool>& stop);
