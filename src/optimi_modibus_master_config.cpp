#include "optimi_modibus_master_config.hpp"
#include "optimi_modbus_tcp_master.hpp"

#include <cctype>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace {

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

} // namespace modbus
