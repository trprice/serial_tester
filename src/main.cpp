#include "configuration.h"
#include "logging.h"
#include "serial_driver.h"
#include "tester.h"

#include <atomic>
#include <csignal>
#include <exception>
#include <iostream>
#include <stdexcept>

namespace {

// A signal handler can only reach a global.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<bool> g_stop{false};

void OnSignal(int) { g_stop = true; }

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: serial_tester <config.toml>\n";
        return 1;
    }
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    Logging log;
    try {
        const Configuration config = Configuration::Load(argv[1]);
        log.Configure(config);

        auto driver = Configurable::Create<SerialDriver>(config.port);
        if (!driver) {
            throw std::runtime_error("no serial driver in this build handles port '" + config.port +
                                     "'");
        }
        driver->Configure(config);
        driver->SetLogging(&log);
        return RunTester(config, *driver, log, g_stop);
    } catch (const std::exception& error) {
        log.Error(error.what());
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
