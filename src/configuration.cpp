#include "configuration.h"

#include <toml++/toml.hpp>

#include <initializer_list>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {

constexpr std::size_t kDefaultLength = 256;
constexpr std::size_t kMaxPayload = 60000;

std::string Fill(std::string text, const std::string& filler) {
    while (text.size() < kDefaultLength) text += filler;
    text.resize(kDefaultLength);
    return text;
}

void CheckKeys(const toml::table& table, const std::string& where,
               std::initializer_list<std::string_view> known) {
    for (const auto& entry : table) {
        bool found = false;
        for (auto name : known) found = found || entry.first.str() == name;
        if (!found) {
            throw std::runtime_error("unknown key '" + std::string(entry.first.str()) + "' in " +
                                     where);
        }
    }
}

const toml::table* Section(const toml::table& root, const char* name) {
    const toml::node* node = root.get(name);
    if (!node) return nullptr;
    if (!node->is_table()) throw std::runtime_error(std::string(name) + " must be a table");
    return node->as_table();
}

template <class T>
void Read(const toml::table& table, const char* key, T& out) {
    const toml::node* node = table.get(key);
    if (!node) return;
    auto value = node->value_exact<T>();
    if (!value) throw std::runtime_error(std::string("wrong type for '") + key + "'");
    out = *value;
}

void ReadInt(const toml::table& table, const char* key, int& out, int low, int high) {
    std::int64_t value = out;
    Read(table, key, value);
    if (value < low || value > high) {
        throw std::runtime_error(std::string("'") + key + "' must be between " +
                                 std::to_string(low) + " and " + std::to_string(high));
    }
    out = static_cast<int>(value);
}

void CheckPayload(const std::string& text, const char* key) {
    if (text.empty() || text.size() > kMaxPayload) {
        throw std::runtime_error(std::string("'") + key + "' must be 1 to 60000 bytes");
    }
    // STX and ETX delimit frames on the wire.
    if (text.find_first_of("\x02\x03") != std::string::npos) {
        throw std::runtime_error(std::string("'") + key + "' may not contain STX or ETX");
    }
}

// Each Load function leaves the defaults alone if its section is absent.
void LoadSerial(const toml::table& root, Configuration& config) {
    const toml::table* serial = Section(root, "serial");
    if (!serial) return;
    CheckKeys(*serial, "[serial]",
              {"port", "baud", "data_bits", "parity", "stop_bits", "rts_toggle", "low_latency",
               "event_char"});
    const toml::node* port = serial->get("port");
    if (port && port->is_integer()) {  // a bare Windows COM number
        const std::int64_t number = *port->value<std::int64_t>();
        if (number <= 0) throw std::runtime_error("'port' number must be positive");
        config.port = "COM" + std::to_string(number);
    } else {
        Read(*serial, "port", config.port);
    }
    int baud = static_cast<int>(config.baud);
    ReadInt(*serial, "baud", baud, 50, 12000000);
    config.baud = static_cast<std::uint32_t>(baud);
    ReadInt(*serial, "data_bits", config.data_bits, 7, 8);
    ReadInt(*serial, "stop_bits", config.stop_bits, 1, 2);
    Read(*serial, "parity", config.parity);
    Read(*serial, "rts_toggle", config.rts_toggle);
    Read(*serial, "low_latency", config.low_latency);
    Read(*serial, "event_char", config.event_char);
}

void LoadTest(const toml::table& root, Configuration& config) {
    const toml::table* test = Section(root, "test");
    if (!test) return;
    CheckKeys(*test, "[test]",
              {"main_instance", "message", "response", "iterations", "reply_timeout_ms",
               "interval_ms", "reply_delay_ms"});
    const int max = std::numeric_limits<int>::max();
    Read(*test, "main_instance", config.main_instance);
    Read(*test, "message", config.message);
    Read(*test, "response", config.response);
    ReadInt(*test, "iterations", config.iterations, 1, max);
    ReadInt(*test, "reply_timeout_ms", config.reply_timeout_ms, 1, 600000);
    ReadInt(*test, "interval_ms", config.interval_ms, 0, 600000);
    ReadInt(*test, "reply_delay_ms", config.reply_delay_ms, 0, 600000);
}

void LoadLogging(const toml::table& root, Configuration& config) {
    const toml::table* logging = Section(root, "logging");
    if (!logging) return;
    CheckKeys(*logging, "[logging]", {"level", "outputs", "file"});
    Read(*logging, "level", config.log_level);
    Read(*logging, "file", config.log_file);
    const toml::node* node = logging->get("outputs");
    if (!node) return;
    const toml::array* outputs = node->as_array();
    if (!outputs) throw std::runtime_error("'outputs' must be an array of strings");
    config.log_outputs.clear();
    for (const auto& item : *outputs) {
        auto name = item.value_exact<std::string>();
        if (!name) throw std::runtime_error("'outputs' must be an array of strings");
        config.log_outputs.push_back(*name);
    }
}

}  // namespace

std::string Configuration::DefaultMessage() {
    return Fill("RS485-PING|", "The quick brown fox jumps over the lazy dog 0123456789|");
}

std::string Configuration::DefaultResponse() {
    return Fill("RS485-PONG|", "Pack my box with five dozen liquor jugs 9876543210|");
}

Configuration Configuration::Load(const std::string& path) {
    toml::table root;
    try {
        root = toml::parse_file(path);
    } catch (const toml::parse_error& error) {
        std::ostringstream text;
        text << path << ": " << error.description() << " at " << error.source().begin;
        throw std::runtime_error(text.str());
    }

    Configuration config;
    CheckKeys(root, "the top level", {"serial", "test", "logging"});

    LoadSerial(root, config);
    LoadTest(root, config);
    LoadLogging(root, config);

    if (config.port.empty()) throw std::runtime_error("[serial] port is required");
    if (config.parity != "none" && config.parity != "even" && config.parity != "odd") {
        throw std::runtime_error("'parity' must be none, even or odd");
    }
    CheckPayload(config.message, "message");
    CheckPayload(config.response, "response");
    return config;
}
