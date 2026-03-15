cmake_minimum_required(VERSION 3.16)
project(optimi-cpp-modbus-master VERSION 0.1.0 LANGUAGES CXX)

include(FetchContent)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

FetchContent_Declare(
    optimi_cpp_logger
    GIT_REPOSITORY https://github.com/gustafssonjoel/optimi-cpp-logger.git
    GIT_TAG main
)
FetchContent_MakeAvailable(optimi_cpp_logger)

add_library(modbus_tcp_master
    src/optimi_modibus_master_config.cpp
    src/optimi_modbus_tcp_master.cpp
)

target_include_directories(modbus_tcp_master
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if (UNIX AND NOT APPLE)
    target_link_libraries(modbus_tcp_master PUBLIC pthread)
endif()

add_executable(modbus_example
    examples/read_write_example.cpp
)

target_link_libraries(modbus_example PRIVATE modbus_tcp_master optimi_logger)
