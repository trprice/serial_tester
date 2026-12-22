#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Settings read from the TOML file. Every member holds its default until Load()
// overrides it.
class Configuration {
public:
    // Throws std::runtime_error on a parse error, unknown key or bad value.
    static Configuration Load(const std::string& path);

    // [serial]
    std::string port;
    std::uint32_t baud = 115200;
    int data_bits = 8;
    std::string parity = "none";  // none | even | odd
    int stop_bits = 1;
    bool rts_toggle = false;  // drive RTS as the RS-485 transmit enable
    bool low_latency = true;  // Linux only
    bool event_char = true;   // FTDI: pass received data on at each ETX

    // [test]
    bool main_instance = false;
    std::string message = DefaultMessage();
    std::string response = DefaultResponse();
    int iterations = 100;
    int reply_timeout_ms = 2000;
    int interval_ms = 50;    // main: pause between iterations
    int reply_delay_ms = 0;  // responder: pause before replying

    // [logging]
    std::string log_level = "info";
    std::vector<std::string> log_outputs = {"console"};
    std::string log_file = "serial_tester.log";

    // 256 bytes each: about 23.5 ms on the wire at 115200 8N1 once framed.
    static std::string DefaultMessage();
    static std::string DefaultResponse();
};
