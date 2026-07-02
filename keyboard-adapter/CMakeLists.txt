cmake_minimum_required(VERSION 3.13)

# uf2 #2 for the spare Pico 2 W: USB-HID keyboard host -> UART adapter.
# Reflash the spare with this (BOOTSEL) to plug a real USB keyboard into it
# instead of typing on the laptop; it emits the SAME byte stream the laptop
# terminal sends today, into the target's UART0 RX. See README.md.
#
# Build:  mkdir build && cd build
#         cmake -DPICO_BOARD=pico2_w .. && make -j$(nproc)
# Flash:  hold BOOTSEL on the spare, drag build/probe_usb_keyboard.uf2

include(pico_sdk_import.cmake)

project(probe_usb_keyboard C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

add_executable(probe_usb_keyboard
    src/main.c
    src/hid_app.c
)

target_include_directories(probe_usb_keyboard PRIVATE src)

target_link_libraries(probe_usb_keyboard PRIVATE
    pico_stdlib
    hardware_uart
    tinyusb_host
    tinyusb_board
)

# We own the USB port as a HOST, so it can't also be a stdio device.
# Debug printf (when KBD_DEBUG=1 in main.c) goes out uart0/GP0 instead.
pico_enable_stdio_usb(probe_usb_keyboard 0)
pico_enable_stdio_uart(probe_usb_keyboard 0)

pico_add_extra_outputs(probe_usb_keyboard)
