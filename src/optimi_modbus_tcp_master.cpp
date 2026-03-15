#include "modbus/optimi_modbus_tcp_master.hpp"

#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <limits>
#include <netdb.h>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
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

struct JsonValue {
    enum class Type {
        String,
        Number,
        Boolean
    };

    Type type;
    std::string stringValue;
    long long numberValue = 0;
    bool boolValue = false;
};

class JsonConfigParser {
public:
    explicit JsonConfigParser(std::string text)
        : text_(std::move(text)) {
    }

    std::unordered_map<std::string, JsonValue> parseObject() {
        skipWhitespace();
        expect('{');

        std::unordered_map<std::string, JsonValue> result;

        skipWhitespace();
        if (match('}')) {
            return result;
        }

        while (true) {
            skipWhitespace();
            const std::string key = parseString();

            skipWhitespace();
            expect(':');

            skipWhitespace();
            JsonValue value = parseValue();
            result[key] = std::move(value);

            skipWhitespace();
            if (match('}')) {
                break;
            }

            expect(',');
        }

        skipWhitespace();
        if (!isEnd()) {
            throw std::runtime_error("Unexpected trailing content in JSON");
        }

        return result;
    }

private:
    void skipWhitespace() {
        while (!isEnd() && std::isspace(static_cast<unsigned char>(text_[position_]))) {
            ++position_;
        }
    }

    bool isEnd() const {
        return position_ >= text_.size();
    }

    bool match(char expected) {
        if (!isEnd() && text_[position_] == expected) {
            ++position_;
            return true;
        }
        return false;
    }

    void expect(char expected) {
        if (isEnd() || text_[position_] != expected) {
            throw std::runtime_error(std::string("Expected '") + expected + "' in JSON");
        }
        ++position_;
    }

    std::string parseString() {
        expect('"');
        std::string out;

        while (!isEnd()) {
            const char c = text_[position_++];
            if (c == '"') {
                return out;
            }

            if (c == '\\') {
                if (isEnd()) {
                    throw std::runtime_error("Invalid escape sequence in JSON string");
                }

                const char escaped = text_[position_++];
                switch (escaped) {
                case '"':
                    out.push_back('"');
                    break;
                case '\\':
                    out.push_back('\\');
                    break;
                case '/':
                    out.push_back('/');
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u':
                    throw std::runtime_error("Unicode escape sequences are not supported in config JSON");
                default:
                    throw std::runtime_error("Unsupported escape sequence in JSON string");
                }
                continue;
            }

            out.push_back(c);
        }

        throw std::runtime_error("Unterminated JSON string");
    }

    long long parseNumber() {
        const std::size_t start = position_;

        if (match('-')) {
            // Keep current parsing index after optional sign.
        }

        if (isEnd() || !std::isdigit(static_cast<unsigned char>(text_[position_]))) {
            throw std::runtime_error("Invalid number in JSON");
        }

        while (!isEnd() && std::isdigit(static_cast<unsigned char>(text_[position_]))) {
            ++position_;
        }

        if (!isEnd() && (text_[position_] == '.' || text_[position_] == 'e' || text_[position_] == 'E')) {
            throw std::runtime_error("Floating-point numbers are not supported in config JSON");
        }

        const std::string token = text_.substr(start, position_ - start);
        std::size_t parsedChars = 0;
        const long long value = std::stoll(token, &parsedChars, 10);
        if (parsedChars != token.size()) {
            throw std::runtime_error("Invalid integer in JSON");
        }

        return value;
    }

    bool parseBool() {
        if (text_.compare(position_, 4, "true") == 0) {
            position_ += 4;
            return true;
        }

        if (text_.compare(position_, 5, "false") == 0) {
            position_ += 5;
            return false;
        }

        throw std::runtime_error("Invalid boolean in JSON");
    }

    JsonValue parseValue() {
        if (isEnd()) {
            throw std::runtime_error("Unexpected end of JSON while parsing value");
        }

        if (text_[position_] == '"') {
            JsonValue value;
            value.type = JsonValue::Type::String;
            value.stringValue = parseString();
            return value;
        }

        if (std::isdigit(static_cast<unsigned char>(text_[position_])) || text_[position_] == '-') {
            JsonValue value;
            value.type = JsonValue::Type::Number;
            value.numberValue = parseNumber();
            return value;
        }

        if (text_.compare(position_, 4, "true") == 0 || text_.compare(position_, 5, "false") == 0) {
            JsonValue value;
            value.type = JsonValue::Type::Boolean;
            value.boolValue = parseBool();
            return value;
        }

        throw std::runtime_error("Unsupported JSON value type in config");
    }

    std::string text_;
    std::size_t position_ = 0;
};

void ensureNumberRange(long long value, long long minValue, long long maxValue, const std::string& key) {
    if (value < minValue || value > maxValue) {
        throw modbus::ModbusException(
            "Config key '" + key + "' must be in range " + std::to_string(minValue) + ".." + std::to_string(maxValue)
        );
    }
}

void ensureType(const JsonValue& value, JsonValue::Type expectedType, const std::string& key) {
    if (value.type != expectedType) {
        throw modbus::ModbusException("Config key '" + key + "' has invalid type");
    }
}

} // namespace

namespace modbus {

ModbusException::ModbusException(const std::string& message)
    : std::runtime_error(message) {
}

ModbusMasterConfig parseModbusMasterConfigJson(const std::string& jsonText) {
    try {
        JsonConfigParser parser(jsonText);
        const auto values = parser.parseObject();

        ModbusMasterConfig config;

        for (const auto& entry : values) {
            const std::string& key = entry.first;
            const JsonValue& value = entry.second;

            if (key == "host") {
                ensureType(value, JsonValue::Type::String, key);
                if (value.stringValue.empty()) {
                    throw ModbusException("Config key 'host' cannot be empty");
                }
                config.host = value.stringValue;
                continue;
            }

            if (key == "port") {
                ensureType(value, JsonValue::Type::Number, key);
                ensureNumberRange(value.numberValue, 1, 65535, key);
                config.port = static_cast<uint16_t>(value.numberValue);
                continue;
            }

            if (key == "unitId") {
                ensureType(value, JsonValue::Type::Number, key);
                ensureNumberRange(value.numberValue, 0, 255, key);
                config.unitId = static_cast<uint8_t>(value.numberValue);
                continue;
            }

            if (key == "timeoutMs") {
                ensureType(value, JsonValue::Type::Number, key);
                ensureNumberRange(value.numberValue, 0, std::numeric_limits<int>::max(), key);
                config.timeoutMs = static_cast<int>(value.numberValue);
                continue;
            }

            if (key == "keepAlive") {
                ensureType(value, JsonValue::Type::Boolean, key);
                config.keepAlive = value.boolValue;
                continue;
            }

            throw ModbusException("Unknown config key: '" + key + "'");
        }

        return config;
    } catch (const ModbusException&) {
        throw;
    } catch (const std::exception& ex) {
        throw ModbusException("Failed to parse master config JSON: " + std::string(ex.what()));
    }
}

ModbusMasterConfig loadModbusMasterConfigFromFile(const std::string& filePath) {
    std::ifstream input(filePath);
    if (!input) {
        throw ModbusException("Failed to open config file: " + filePath);
    }

    std::ostringstream buffer;
    buffer << input.rdbuf();

    if (!input.good() && !input.eof()) {
        throw ModbusException("Failed to read config file: " + filePath);
    }

    return parseModbusMasterConfigJson(buffer.str());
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
