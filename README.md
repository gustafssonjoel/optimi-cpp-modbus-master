# optimi-cpp-modbus-master

Reusable C++17 Modbus TCP master for reading and writing register values.

## Features

- Connect/disconnect lifecycle for Modbus TCP slave/server.
- Read holding registers (`0x03`).
- Read input registers (`0x04`).
- Write single register (`0x06`).
- Write multiple registers (`0x10`).
- Exception handling with `modbus::ModbusException`.
- Integrated logging via `optimi-cpp-logger`.

## Build

```bash
cmake -S . -B build
cmake --build build
```

### Build script

```bash
./scripts/build.sh build
./scripts/build.sh clean
./scripts/build.sh rebuild
```

Optional environment variables:

- `BUILD_DIR` (default: `build`)
- `BUILD_TYPE` (default: `Release`)
- `JOBS` (default: auto-detected)

## Example

Run example with default config files (`examples/master_config.json` and `examples/logger_config.json`):

```bash
./build/modbus_example
```

Run with custom master config only:

```bash
./build/modbus_example /path/to/master_config.json
```

Run with custom master and logger configs:

```bash
./build/modbus_example /path/to/master_config.json /path/to/logger_config.json
```

### JSON config format

```json
{
	"host": "modbus.pult.online",
	"port": 502,
	"unitId": 1,
	"timeoutMs": 1500,
	"keepAlive": true
}
```

Supported keys:

- `host` (string)
- `port` (number, `1..65535`)
- `unitId` (number, `0..255`)
- `timeoutMs` (number, `>=0`)
- `keepAlive` (boolean)

### Logger config format

```json
{
	"log_file_path": "./logs/modbus_example.log",
	"min_level": "info",
	"console_min_level": "info",
	"console_color": true,
	"show_thread_id": true,
	"auto_flush": true,
	"append": true,
	"daily_rotation": false
}
```

Logger implementation: `https://github.com/gustafssonjoel/optimi-cpp-logger`

## Library usage

```cpp
#include "modbus/optimi_modbus_tcp_master.hpp"

modbus::OptimiModbusTcpMaster master("192.168.1.100", 502, 1, 1500);
master.connect();
auto values = master.readHoldingRegisters(0, 10);
master.writeSingleRegister(20, 42);
master.writeMultipleRegisters(30, {1, 2, 3});
master.disconnect();
```

Or load from JSON:

```cpp
auto cfg = modbus::loadModbusMasterConfigFromFile("examples/master_config.json");
modbus::OptimiModbusTcpMaster master(cfg);
```
