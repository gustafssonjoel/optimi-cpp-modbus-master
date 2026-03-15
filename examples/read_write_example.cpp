#include "modbus/optimi_modbus_tcp_master.hpp"
#include "optimi/logger/logger.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string joinRegisters(const std::vector<uint16_t>& values) {
    std::ostringstream stream;
    for (std::size_t i = 0; i < values.size(); ++i) {
        stream << values[i];
        if (i + 1 < values.size()) {
            stream << ", ";
        }
    }
    return stream.str();
}

} // namespace

int main(int argc, char** argv) {
    const std::string configPath = (argc > 1) ? argv[1] : "examples/master_config.json";
    const std::string loggerConfigPath = (argc > 2) ? argv[2] : "examples/logger_config.json";

    auto& logger = optimi::logger::Logger::instance();
    logger.shutdown();

    std::string loggerError;
    if (!logger.init_from_json_file(loggerConfigPath, loggerError)) {
        std::cerr << "Failed to initialize logger from " << loggerConfigPath << ": " << loggerError << '\n';
        return 1;
    }

    try {
        const auto config = modbus::loadModbusMasterConfigFromFile(configPath);
        OPTIMI_LOG_INFO("Using master config: " + configPath);
        OPTIMI_LOG_INFO(
            "Target: " + config.host + ":" + std::to_string(config.port) +
            ", unitId=" + std::to_string(static_cast<int>(config.unitId)) +
            ", keepAlive=" + std::string(config.keepAlive ? "true" : "false")
        );

        modbus::OptimiModbusTcpMaster master(config);
        master.connect();
        OPTIMI_LOG_INFO("Connected to Modbus server");

        const auto holding = master.readHoldingRegisters(0, 4);
        OPTIMI_LOG_INFO("Holding registers [0..3]: " + joinRegisters(holding));

        master.writeSingleRegister(10, 1234);
        OPTIMI_LOG_INFO("Wrote HR[10] = 1234");
        // Public server accepts FC16 writes with up to 2 registers per request.
        master.writeMultipleRegisters(11, std::vector<uint16_t>{55, 66});
        OPTIMI_LOG_INFO("Wrote HR[11..12] = 55, 66");

        const auto inputs = master.readInputRegisters(0, 2);
        OPTIMI_LOG_INFO("Input registers [0..1]: " + joinRegisters(inputs));

        master.disconnect();
        OPTIMI_LOG_INFO("Disconnected");
        logger.shutdown();
        return 0;
    } catch (const modbus::ModbusException& ex) {
        OPTIMI_LOG_ERROR(std::string("Modbus error: ") + ex.what());
    } catch (const std::exception& ex) {
        OPTIMI_LOG_ERROR(std::string("Unexpected error: ") + ex.what());
    }

    logger.shutdown();

    return 1;
}
