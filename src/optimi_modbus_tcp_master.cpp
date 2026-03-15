#include "optimi_modbus_tcp_master.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

namespace {

constexpr uint16_t kProtocolId = 0;
constexpr uint16_t kMaxRegistersPerRead = 125;
constexpr uint16_t kMaxRegistersPerWrite = 123;

std::string errnoMessage(const std::string& prefix) {
    return prefix + ": " + std::strerror(errno);
}

std::vector<uint8_t> toBytes(uint16_t value) {
    return {
        static_cast<uint8_t>((value >> 8) & 0xFF),
        static_cast<uint8_t>(value & 0xFF)
    };
}

uint16_t fromBytes(uint8_t high, uint8_t low) {
    return static_cast<uint16_t>((static_cast<uint16_t>(high) << 8) | low);
}

} // namespace

namespace modbus {

ModbusException::ModbusException(const std::string& message)
    : std::runtime_error(message) {
}

OptimiModbusTcpMaster::OptimiModbusTcpMaster(ModbusMasterConfig config)
    : OptimiModbusTcpMaster(std::move(config.host), config.port, config.unitId, config.timeoutMs, config.keepAlive) {
}

OptimiModbusTcpMaster::OptimiModbusTcpMaster(
    std::string host,
    uint16_t port,
    uint8_t unitId,
    int timeoutMs,
    bool keepAlive
)
    : host_(std::move(host)),
      port_(port),
      unitId_(unitId),
      timeoutMs_(timeoutMs),
      keepAlive_(keepAlive),
      socketFd_(-1),
      transactionId_(0) {
}

OptimiModbusTcpMaster::~OptimiModbusTcpMaster() {
    disconnect();
}

OptimiModbusTcpMaster::OptimiModbusTcpMaster(OptimiModbusTcpMaster&& other) noexcept
    : host_(std::move(other.host_)),
      port_(other.port_),
      unitId_(other.unitId_),
      timeoutMs_(other.timeoutMs_),
    keepAlive_(other.keepAlive_),
      socketFd_(other.socketFd_),
      transactionId_(other.transactionId_) {
    other.socketFd_ = -1;
}

OptimiModbusTcpMaster& OptimiModbusTcpMaster::operator=(OptimiModbusTcpMaster&& other) noexcept {
    if (this == &other) {
        return *this;
    }

    disconnect();
    host_ = std::move(other.host_);
    port_ = other.port_;
    unitId_ = other.unitId_;
    timeoutMs_ = other.timeoutMs_;
    keepAlive_ = other.keepAlive_;
    socketFd_ = other.socketFd_;
    transactionId_ = other.transactionId_;
    other.socketFd_ = -1;

    return *this;
}

void OptimiModbusTcpMaster::connect() {
    if (socketFd_ >= 0) {
        return;
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* result = nullptr;
    const std::string portString = std::to_string(port_);

    const int gaiStatus = getaddrinfo(host_.c_str(), portString.c_str(), &hints, &result);
    if (gaiStatus != 0) {
        throw ModbusException("getaddrinfo failed: " + std::string(gai_strerror(gaiStatus)));
    }

    int fd = -1;
    for (addrinfo* rp = result; rp != nullptr; rp = rp->ai_next) {
        fd = ::socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) {
            continue;
        }

        if (::connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) {
            break;
        }

        ::close(fd);
        fd = -1;
    }

    freeaddrinfo(result);

    if (fd < 0) {
        throw ModbusException(errnoMessage("Unable to connect to " + host_ + ":" + portString));
    }

    timeval timeout{};
    timeout.tv_sec = timeoutMs_ / 1000;
    timeout.tv_usec = (timeoutMs_ % 1000) * 1000;

    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0) {
        ::close(fd);
        throw ModbusException(errnoMessage("Failed to set receive timeout"));
    }

    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0) {
        ::close(fd);
        throw ModbusException(errnoMessage("Failed to set send timeout"));
    }

    if (keepAlive_) {
        const int enabled = 1;
        if (setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &enabled, sizeof(enabled)) != 0) {
            ::close(fd);
            throw ModbusException(errnoMessage("Failed to enable TCP keepalive"));
        }
    }

    socketFd_ = fd;
}

void OptimiModbusTcpMaster::disconnect() {
    if (socketFd_ >= 0) {
        ::close(socketFd_);
        socketFd_ = -1;
    }
}

bool OptimiModbusTcpMaster::isConnected() const {
    return socketFd_ >= 0;
}

bool OptimiModbusTcpMaster::keepAliveEnabled() const {
    return keepAlive_;
}

void OptimiModbusTcpMaster::setUnitId(uint8_t unitId) {
    unitId_ = unitId;
}

uint8_t OptimiModbusTcpMaster::unitId() const {
    return unitId_;
}

std::vector<uint16_t> OptimiModbusTcpMaster::readHoldingRegisters(uint16_t startAddress, uint16_t quantity) {
    if (quantity == 0 || quantity > kMaxRegistersPerRead) {
        throw ModbusException("Quantity for readHoldingRegisters must be in range 1..125");
    }

    std::vector<uint8_t> payload;
    const auto startBytes = toBytes(startAddress);
    const auto quantityBytes = toBytes(quantity);
    payload.insert(payload.end(), startBytes.begin(), startBytes.end());
    payload.insert(payload.end(), quantityBytes.begin(), quantityBytes.end());

    const auto pdu = transact(0x03, payload);
    if (pdu.size() < 2) {
        throw ModbusException("Invalid response length for readHoldingRegisters");
    }

    const uint8_t byteCount = pdu[1];
    if (byteCount != quantity * 2 || pdu.size() != static_cast<std::size_t>(2 + byteCount)) {
        throw ModbusException("Unexpected byte count in readHoldingRegisters response");
    }

    std::vector<uint16_t> result;
    result.reserve(quantity);

    for (std::size_t index = 0; index < quantity; ++index) {
        const uint8_t high = pdu[2 + (index * 2)];
        const uint8_t low = pdu[3 + (index * 2)];
        result.push_back(fromBytes(high, low));
    }

    return result;
}

std::vector<uint16_t> OptimiModbusTcpMaster::readInputRegisters(uint16_t startAddress, uint16_t quantity) {
    if (quantity == 0 || quantity > kMaxRegistersPerRead) {
        throw ModbusException("Quantity for readInputRegisters must be in range 1..125");
    }

    std::vector<uint8_t> payload;
    const auto startBytes = toBytes(startAddress);
    const auto quantityBytes = toBytes(quantity);
    payload.insert(payload.end(), startBytes.begin(), startBytes.end());
    payload.insert(payload.end(), quantityBytes.begin(), quantityBytes.end());

    const auto pdu = transact(0x04, payload);
    if (pdu.size() < 2) {
        throw ModbusException("Invalid response length for readInputRegisters");
    }

    const uint8_t byteCount = pdu[1];
    if (byteCount != quantity * 2 || pdu.size() != static_cast<std::size_t>(2 + byteCount)) {
        throw ModbusException("Unexpected byte count in readInputRegisters response");
    }

    std::vector<uint16_t> result;
    result.reserve(quantity);

    for (std::size_t index = 0; index < quantity; ++index) {
        const uint8_t high = pdu[2 + (index * 2)];
        const uint8_t low = pdu[3 + (index * 2)];
        result.push_back(fromBytes(high, low));
    }

    return result;
}

void OptimiModbusTcpMaster::writeSingleRegister(uint16_t address, uint16_t value) {
    std::vector<uint8_t> payload;
    const auto addressBytes = toBytes(address);
    const auto valueBytes = toBytes(value);
    payload.insert(payload.end(), addressBytes.begin(), addressBytes.end());
    payload.insert(payload.end(), valueBytes.begin(), valueBytes.end());

    const auto pdu = transact(0x06, payload);
    if (pdu.size() != 5) {
        throw ModbusException("Invalid response length for writeSingleRegister");
    }

    const uint16_t echoedAddress = fromBytes(pdu[1], pdu[2]);
    const uint16_t echoedValue = fromBytes(pdu[3], pdu[4]);

    if (echoedAddress != address || echoedValue != value) {
        throw ModbusException("writeSingleRegister echo mismatch");
    }
}

void OptimiModbusTcpMaster::writeMultipleRegisters(uint16_t startAddress, const std::vector<uint16_t>& values) {
    if (values.empty() || values.size() > kMaxRegistersPerWrite) {
        throw ModbusException("Register count for writeMultipleRegisters must be in range 1..123");
    }

    std::vector<uint8_t> payload;
    const auto startBytes = toBytes(startAddress);
    const auto quantityBytes = toBytes(static_cast<uint16_t>(values.size()));

    payload.insert(payload.end(), startBytes.begin(), startBytes.end());
    payload.insert(payload.end(), quantityBytes.begin(), quantityBytes.end());
    payload.push_back(static_cast<uint8_t>(values.size() * 2));

    for (uint16_t value : values) {
        const auto valueBytes = toBytes(value);
        payload.insert(payload.end(), valueBytes.begin(), valueBytes.end());
    }

    const auto pdu = transact(0x10, payload);
    if (pdu.size() != 5) {
        throw ModbusException("Invalid response length for writeMultipleRegisters");
    }

    const uint16_t echoedStartAddress = fromBytes(pdu[1], pdu[2]);
    const uint16_t echoedQuantity = fromBytes(pdu[3], pdu[4]);

    if (echoedStartAddress != startAddress || echoedQuantity != values.size()) {
        throw ModbusException("writeMultipleRegisters echo mismatch");
    }
}

std::vector<uint8_t> OptimiModbusTcpMaster::transact(uint8_t functionCode, const std::vector<uint8_t>& payload) {
    ensureConnected();

    const uint16_t transactionId = ++transactionId_;

    std::vector<uint8_t> requestPdu;
    requestPdu.reserve(1 + payload.size());
    requestPdu.push_back(functionCode);
    requestPdu.insert(requestPdu.end(), payload.begin(), payload.end());

    const uint16_t lengthField = static_cast<uint16_t>(1 + requestPdu.size());

    std::vector<uint8_t> adu;
    adu.reserve(7 + requestPdu.size());

    const auto transactionBytes = toBytes(transactionId);
    const auto protocolBytes = toBytes(kProtocolId);
    const auto lengthBytes = toBytes(lengthField);

    adu.insert(adu.end(), transactionBytes.begin(), transactionBytes.end());
    adu.insert(adu.end(), protocolBytes.begin(), protocolBytes.end());
    adu.insert(adu.end(), lengthBytes.begin(), lengthBytes.end());
    adu.push_back(unitId_);
    adu.insert(adu.end(), requestPdu.begin(), requestPdu.end());

    sendAll(socketFd_, adu.data(), adu.size());

    uint8_t header[7];
    recvAll(socketFd_, header, sizeof(header));

    const uint16_t responseTransactionId = fromBytes(header[0], header[1]);
    const uint16_t responseProtocolId = fromBytes(header[2], header[3]);
    const uint16_t responseLength = fromBytes(header[4], header[5]);

    if (responseTransactionId != transactionId) {
        throw ModbusException("Mismatched transaction ID in response");
    }

    if (responseProtocolId != kProtocolId) {
        throw ModbusException("Invalid protocol ID in response");
    }

    if (responseLength < 2) {
        throw ModbusException("Invalid response length field");
    }

    const std::size_t responsePduSize = responseLength - 1;
    std::vector<uint8_t> responsePdu(responsePduSize);
    recvAll(socketFd_, responsePdu.data(), responsePdu.size());

    if (responsePdu.empty()) {
        throw ModbusException("Empty response PDU");
    }

    const uint8_t responseFunctionCode = responsePdu[0];
    if ((responseFunctionCode & 0x80) != 0) {
        if (responsePdu.size() < 2) {
            throw ModbusException("Malformed Modbus exception response");
        }

        const uint8_t exceptionCode = responsePdu[1];
        throw ModbusException("Modbus exception response code: " + std::to_string(exceptionCode));
    }

    if (responseFunctionCode != functionCode) {
        throw ModbusException("Unexpected function code in response");
    }

    return responsePdu;
}

void OptimiModbusTcpMaster::ensureConnected() const {
    if (socketFd_ < 0) {
        throw ModbusException("Not connected. Call connect() first.");
    }
}

void OptimiModbusTcpMaster::sendAll(int fd, const uint8_t* data, std::size_t size) {
    std::size_t sent = 0;
    while (sent < size) {
        const ssize_t bytes = ::send(fd, data + sent, size - sent, 0);
        if (bytes <= 0) {
            throw ModbusException(errnoMessage("send failed"));
        }
        sent += static_cast<std::size_t>(bytes);
    }
}

void OptimiModbusTcpMaster::recvAll(int fd, uint8_t* data, std::size_t size) {
    std::size_t received = 0;
    while (received < size) {
        const ssize_t bytes = ::recv(fd, data + received, size - received, 0);
        if (bytes <= 0) {
            throw ModbusException(errnoMessage("recv failed"));
        }
        received += static_cast<std::size_t>(bytes);
    }
}

} // namespace modbus
