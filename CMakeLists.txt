cmake_minimum_required(VERSION 3.13)

# Board must be set before the SDK import
if(NOT DEFINED PICO_BOARD)
    set(PICO_BOARD pico2)
endif()

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(abc80-pico)
pico_sdk_init()

add_subdirectory(lib/pico_hdmi)

add_executable(abc80-pico
    src/main.cpp
    src/memory.cpp
    src/z80.cpp
    src/display.cpp
    src/disk_controller.cpp
)

target_include_directories(abc80-pico PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_compile_options(abc80-pico PRIVATE -Wall -Wextra -std=c++17)
target_link_libraries(abc80-pico PRIVATE
    pico_stdlib
    pico_multicore
    hardware_clocks
    hardware_dma
    hardware_irq
    hardware_flash   # floppy SAVE persistence (flash_range_erase/program)
    pico_hdmi
)

# stdio + keyboard over UART0 (GP0/GP1). USB/TinyUSB dropped entirely (it could
# not coexist with the HSTX/DVI pipeline). Never poll the UART in the Z80 loop --
# APB-bus contention starves the HSTX FIFO and DVI loses lock.
pico_enable_stdio_usb(abc80-pico 0)
pico_enable_stdio_uart(abc80-pico 1)

pico_add_extra_outputs(abc80-pico)
