cmake_minimum_required(VERSION 3.20)
project(serial_tester LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Link the MSVC runtime statically so the .exe can be copied to another PC.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Before FetchContent so dependencies are sanitized too.
include(cmake/Sanitizers.cmake)

include(FetchContent)
FetchContent_Declare(tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG        v3.4.0
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(tomlplusplus)

find_package(Threads REQUIRED)

add_executable(serial_tester
    src/main.cpp
    src/configuration.cpp
    src/configurable.cpp
    src/logging.cpp
    src/serial_driver.cpp
    src/tester.cpp)

# Only the driver for the target OS is compiled. It registers itself at startup.
if(WIN32)
    target_sources(serial_tester PRIVATE src/windows_serial_driver.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(serial_tester PRIVATE src/linux_serial_driver.cpp)
else()
    message(FATAL_ERROR "Only Windows and Linux are supported")
endif()

target_link_libraries(serial_tester PRIVATE tomlplusplus::tomlplusplus Threads::Threads)

function(enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()
enable_warnings(serial_tester)

include(CTest)
if(BUILD_TESTING)
    # The portable sources only: no OS serial driver and no real port.
    foreach(name framing configuration)
        add_executable(test_${name}
            tests/test_${name}.cpp
            src/configuration.cpp
            src/configurable.cpp
            src/serial_driver.cpp)
        target_include_directories(test_${name} PRIVATE src)
        target_link_libraries(test_${name} PRIVATE tomlplusplus::tomlplusplus Threads::Threads)
        enable_warnings(test_${name})
        add_test(NAME ${name} COMMAND test_${name})
        set_tests_properties(${name} PROPERTIES TIMEOUT 30)
    endforeach()
    add_executable(test_tester
        tests/test_tester.cpp
        src/configuration.cpp
        src/configurable.cpp
        src/logging.cpp
        src/serial_driver.cpp
        src/tester.cpp)
    target_include_directories(test_tester PRIVATE src)
    target_link_libraries(test_tester PRIVATE tomlplusplus::tomlplusplus Threads::Threads)
    enable_warnings(test_tester)
    add_test(NAME tester COMMAND test_tester)
    set_tests_properties(tester PROPERTIES TIMEOUT 30)
    target_compile_definitions(test_configuration PRIVATE
        CONFIG_DIR="${CMAKE_CURRENT_SOURCE_DIR}/config")

    # tools/uart_timing.py against generated captures; skipped without Python 3.
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME uart_timing
            COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_uart_timing.py)
        set_tests_properties(uart_timing PROPERTIES TIMEOUT 120)
    endif()

    # The Linux driver against a pseudo-terminal: no real port needed.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(test_linux_driver
            tests/test_linux_driver.cpp
            src/linux_serial_driver.cpp
            src/configuration.cpp
            src/configurable.cpp
            src/logging.cpp
            src/serial_driver.cpp)
        target_include_directories(test_linux_driver PRIVATE src)
        target_link_libraries(test_linux_driver PRIVATE
            tomlplusplus::tomlplusplus Threads::Threads)
        enable_warnings(test_linux_driver)
        add_test(NAME linux_driver COMMAND test_linux_driver)
        set_tests_properties(linux_driver PROPERTIES TIMEOUT 30)
    endif()
endif()
