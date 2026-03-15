#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace modbus {

class ModbusException : public std::runtime_error {
public:
    explicit ModbusException(const std::string& message);
};

struct ModbusMasterConfig {
    std::string host = "127.0.0.1";
    uint16_t port = 502;
    uint8_t unitId = 1;
    int timeoutMs = 1500;
    bool keepAlive = false;
};

ModbusMasterConfig parseModbusMasterConfigJson(const std::string& jsonText);
ModbusMasterConfig loadModbusMasterConfigFromFile(const std::string& filePath);

class OptimiModbusTcpMaster {
public:
    explicit OptimiModbusTcpMaster(ModbusMasterConfig config);
    OptimiModbusTcpMaster(
        std::string host,
        uint16_t port = 502,
        uint8_t unitId = 1,
        int timeoutMs = 1500,
        bool keepAlive = false
    );
    ~OptimiModbusTcpMaster();

    OptimiModbusTcpMaster(const OptimiModbusTcpMaster&) = delete;
    OptimiModbusTcpMaster& operator=(const OptimiModbusTcpMaster&) = delete;

    OptimiModbusTcpMaster(OptimiModbusTcpMaster&& other) noexcept;
    OptimiModbusTcpMaster& operator=(OptimiModbusTcpMaster&& other) noexcept;

    void connect();
    void disconnect();
    bool isConnected() const;
    bool keepAliveEnabled() const;

    void setUnitId(uint8_t unitId);
    uint8_t unitId() const;

    std::vector<uint16_t> readHoldingRegisters(uint16_t startAddress, uint16_t quantity);
    std::vector<uint16_t> readInputRegisters(uint16_t startAddress, uint16_t quantity);

    void writeSingleRegister(uint16_t address, uint16_t value);
    void writeMultipleRegisters(uint16_t startAddress, const std::vector<uint16_t>& values);

private:
    std::vector<uint8_t> transact(uint8_t functionCode, const std::vector<uint8_t>& payload);
    void ensureConnected() const;

    static void sendAll(int fd, const uint8_t* data, std::size_t size);
    static void recvAll(int fd, uint8_t* data, std::size_t size);

    std::string host_;
    uint16_t port_;
    uint8_t unitId_;
    int timeoutMs_;
    bool keepAlive_;
    int socketFd_;
    uint16_t transactionId_;
};

} // namespace modbus
