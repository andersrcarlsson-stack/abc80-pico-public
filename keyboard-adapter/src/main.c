// uf2 #2: USB-HID keyboard host -> UART adapter for the ABC80-Pico setup.
//
// Runs on the spare Pico 2 W (RP2350). Its native USB port is a HOST: plug a
// USB keyboard in, and this firmware translates keystrokes (Swedish layout) into
// the SAME byte stream the laptop terminal sends today, out UART1 TX on GP4 into
// the target's UART0 RX (GP1). Zero target changes -- keyboard_vblank_poll on the
// target decodes it unchanged.
//
// Pin/wiring (reuses the existing debug-probe wiring, GP4 = probe UART TX):
//   GP4 (UART1 TX) --> target GP1 (UART0 RX)   [data to the ABC80]
//   GND <-> GND     (shared, incl. the external +5V supply)
// The target's UART0 is 115200 8N1 (stdio_init_all default), so match that.

#include "pico/stdlib.h"
#include "hardware/uart.h"
#include "hardware/gpio.h"
#include "bsp/board_api.h"   // board_init() for the USB host clock/PHY bring-up
#include "tusb.h"

#define KBD_UART        uart1
#define KBD_UART_TX_PIN 4        // GP4 = UART1 TX (matches debug-probe wiring)
#define KBD_UART_BAUD   115200

// Called by hid_app.c to send one translated byte to the target.
void kbd_uart_putc(uint8_t b) {
    uart_putc_raw(KBD_UART, (char)b);
}

extern void hid_app_task(void);

int main(void) {
    board_init();   // clocks + USB host PHY (safe alongside pico_stdlib)

    // UART1 TX on GP4 -> target UART0 RX. TX only; we never read the target here.
    uart_init(KBD_UART, KBD_UART_BAUD);
    gpio_set_function(KBD_UART_TX_PIN, GPIO_FUNC_UART);
    uart_set_format(KBD_UART, 8, 1, UART_PARITY_NONE);
    uart_set_fifo_enabled(KBD_UART, true);

    // Init the TinyUSB host stack on the native root-hub port.
    tusb_rhport_init_t host_init = {
        .role  = TUSB_ROLE_HOST,
        .speed = TUSB_SPEED_AUTO,
    };
    tusb_init(BOARD_TUH_RHPORT, &host_init);
    if (board_init_after_tusb) board_init_after_tusb();

    while (true) {
        tuh_task();       // service USB host (enumeration, HID reports)
        hid_app_task();   // drive typematic auto-repeat
    }
}
