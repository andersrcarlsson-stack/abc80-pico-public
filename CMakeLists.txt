cmake_minimum_required(VERSION 3.13)

# Board must be set before the SDK import
if(NOT DEFINED PICO_BOARD)
    set(PICO_BOARD pico2)
endif()

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(abc80-pico)
pico_sdk_init()

add_subdirectory(lib/pico_hdmi)

# --- bring-your-own ROMs and disk images -----------------------------------------
# The Luxor ROMs and the ABCDOS floppy images are third-party and NOT in this repo.
# ROMs:  tools/make_roms.py roms      (required)
# Disks: tools/img2header.py <disk.img> embedded_disk_image src/embedded_disk_image.h
#        (an ABCDOS system disk for DR0:; without it the build has NO floppy drives)
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/embedded_rom.h OR
   NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/embedded_dos_rom.h)
    message(FATAL_ERROR
        "ROM headers missing. Run: python3 tools/make_roms.py roms  (see README)")
endif()
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/embedded_disk_image.h)
    message(WARNING
        "src/embedded_disk_image.h is missing: this build will have NO floppy drives. "
        "See README, 'Disk images'.")
endif()

add_executable(abc80-pico
    src/main.cpp
    src/memory.cpp
    src/z80.cpp
    src/display.cpp
    src/disk_controller.cpp
    src/sn76477.cpp
    src/audio_out.cpp
    src/keyboard_matrix.cpp
)

target_include_directories(abc80-pico PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
pico_generate_pio_header(abc80-pico ${CMAKE_CURRENT_SOURCE_DIR}/src/audio_i2s.pio)

target_compile_options(abc80-pico PRIVATE -Wall -Wextra -std=c++17)
target_compile_definitions(abc80-pico PRIVATE SN76477_RAM=1)
# Bench test: -DAUDIO_TEST_TONE=ON plays a plain 1 kHz tone instead of the SN76477 model.
option(AUDIO_TEST_TONE "Bench test: 1 kHz tone to the I2S amp" OFF)
if(AUDIO_TEST_TONE)
    target_compile_definitions(abc80-pico PRIVATE AUDIO_TEST_TONE=1)
endif()

target_link_libraries(abc80-pico PRIVATE
    pico_stdlib
    pico_multicore
    hardware_clocks
    hardware_dma
    hardware_irq
    hardware_flash   # floppy SAVE persistence (flash_range_erase/program)
    hardware_pio     # I2S sound out (GP5 BCLK, GP6 LRC, GP7 DIN)
    hardware_adc     # volume knob on GP28 (ADC2)
    pico_hdmi
)

# UART0 (GP0/GP1) goes to the V24 plug on the PCB. USB/TinyUSB is off: it could not
# coexist with the HSTX/DVI pipeline. Never poll the UART in the Z80 loop -- APB-bus
# contention starves the HSTX FIFO and DVI loses lock.
pico_enable_stdio_usb(abc80-pico 0)
pico_enable_stdio_uart(abc80-pico 0)   # GP0/GP1 are the V24 port (plain pins)

pico_add_extra_outputs(abc80-pico)
