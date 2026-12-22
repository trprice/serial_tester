#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.h"
#include "configuration.h"

namespace {

const char* const kPath = "test_configuration.toml";

Configuration Load(const std::string& text) {
    std::ofstream file(kPath, std::ios::trunc);
    file << text;
    file.close();
    CHECK(file.good());
    return Configuration::Load(kPath);
}

bool Rejects(const std::string& text) {
    try {
        Load(text);
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

const std::string kSerial = "[serial]\nport = \"/dev/ttyUSB0\"\n";

void TestDefaults() {
    const Configuration config = Load(kSerial);
    CHECK(config.port == "/dev/ttyUSB0");
    CHECK(config.baud == 115200);
    CHECK(config.data_bits == 8);
    CHECK(config.parity == "none");
    CHECK(config.stop_bits == 1);
    CHECK(!config.rts_toggle);
    CHECK(config.low_latency);
    CHECK(!config.main_instance);
    CHECK(config.message.size() == 256);
    CHECK(config.response.size() == 256);
    CHECK(Load("[serial]\nport = 3\n").port == "COM3");
}

void TestEveryKey() {
    const Configuration config = Load(kSerial +
                                      "baud = 9600\ndata_bits = 7\nparity = \"even\"\n"
                                      "stop_bits = 2\nrts_toggle = true\nlow_latency = false\n"
                                      "[test]\nmain_instance = true\nmessage = \"ping\"\n"
                                      "response = \"pong\"\niterations = 7\n"
                                      "reply_timeout_ms = 8\ninterval_ms = 9\n"
                                      "reply_delay_ms = 10\n"
                                      "[logging]\nlevel = \"debug\"\n"
                                      "outputs = [\"file\", \"console\"]\nfile = \"a.log\"\n");
    CHECK(config.baud == 9600);
    CHECK(config.data_bits == 7);
    CHECK(config.parity == "even");
    CHECK(config.stop_bits == 2);
    CHECK(config.rts_toggle);
    CHECK(!config.low_latency);
    CHECK(config.main_instance);
    CHECK(config.message == "ping");
    CHECK(config.response == "pong");
    CHECK(config.iterations == 7);
    CHECK(config.reply_timeout_ms == 8);
    CHECK(config.interval_ms == 9);
    CHECK(config.reply_delay_ms == 10);
    CHECK(config.log_level == "debug");
    CHECK((config.log_outputs == std::vector<std::string>{"file", "console"}));
    CHECK(config.log_file == "a.log");
}

void TestRejections() {
    CHECK(Rejects(""));
    CHECK(Rejects("[serial]\nport = 0\n"));
    CHECK(Rejects("[serial]\nport = -3\n"));
    CHECK(Rejects("not toml"));
    CHECK(Rejects(kSerial + "baud = \"fast\"\n"));
    CHECK(Rejects(kSerial + "baud = 49\n"));
    CHECK(!Rejects(kSerial + "baud = 50\n"));
    CHECK(Rejects(kSerial + "data_bits = 9\n"));
    CHECK(Rejects(kSerial + "stop_bits = 3\n"));
    CHECK(Rejects(kSerial + "parity = \"mark\"\n"));
    CHECK(Rejects(kSerial + "[test]\nmain_instnce = true\n"));
    CHECK(Rejects(kSerial + "[test]\niterations = 0\n"));
    CHECK(Rejects(kSerial + "[test]\nmessage = \"\"\n"));
    CHECK(Rejects(kSerial + "[test]\nmessage = \"\\u0002\"\n"));
    CHECK(Rejects(kSerial + "[test]\nresponse = \"\\u0003\"\n"));
    CHECK(Rejects(kSerial + "[logging]\noutputs = \"console\"\n"));
    CHECK(!Rejects(kSerial + "parity = \"odd\"\n"));
    CHECK(!Rejects(kSerial + "baud = 12000000\n"));
    CHECK(Rejects(kSerial + "baud = 12000001\n"));
    CHECK(Rejects(kSerial + "bauds = 9600\n"));
    CHECK(Rejects(kSerial + "[tset]\n"));
    CHECK(Rejects("test = 1\n" + kSerial));
    const std::string message = kSerial + "[test]\nmessage = \"";
    CHECK(!Rejects(message + std::string(60000, 'a') + "\"\n"));
    CHECK(Rejects(message + std::string(60001, 'a') + "\"\n"));
}

// The sample files that ship with the program must load.
void TestShippedFiles() {
    const std::string folder = CONFIG_DIR;
    CHECK(Configuration::Load(folder + "/main.toml").main_instance);
    CHECK(!Configuration::Load(folder + "/responder.toml").main_instance);
}

}  // namespace

int main() {
    TestDefaults();
    TestEveryKey();
    TestRejections();
    TestShippedFiles();
    std::remove(kPath);
    return 0;
}
