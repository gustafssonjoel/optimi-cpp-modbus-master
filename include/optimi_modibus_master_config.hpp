#pragma once

#include <cstdint>
#include <string>

namespace modbus {

struct ModbusMasterConfig {
    std::string host = "127.0.0.1";
    uint16_t port = 502;
    uint8_t unitId = 1;
    int timeoutMs = 1500;
    bool keepAlive = false;
};

ModbusMasterConfig parseModbusMasterConfigJson(const std::string& jsonText);
ModbusMasterConfig loadModbusMasterConfigFromFile(const std::string& filePath);

} // namespace modbus
