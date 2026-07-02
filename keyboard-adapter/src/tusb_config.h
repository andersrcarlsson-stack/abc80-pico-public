#ifndef _TUSB_CONFIG_H_
#define _TUSB_CONFIG_H_

#ifdef __cplusplus
extern "C" {
#endif

// CFG_TUSB_MCU is supplied by the pico-sdk tinyusb integration (RP2350 -> the
// rp2040 family port, which drives the native USB controller in host mode).
#ifndef CFG_TUSB_MCU
#error CFG_TUSB_MCU must be defined
#endif

#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS           OPT_OS_NONE
#endif

#ifndef CFG_TUSB_DEBUG
#define CFG_TUSB_DEBUG        0
#endif

#ifndef CFG_TUH_MEM_SECTION
#define CFG_TUH_MEM_SECTION
#endif
#ifndef CFG_TUH_MEM_ALIGN
#define CFG_TUH_MEM_ALIGN     __attribute__ ((aligned(4)))
#endif

//--------------------------------------------------------------------
// HOST configuration -- native root-hub port 0, full/low speed.
//--------------------------------------------------------------------
#define CFG_TUH_ENABLED       1

#ifndef BOARD_TUH_RHPORT
#define BOARD_TUH_RHPORT      0
#endif
#ifndef BOARD_TUH_MAX_SPEED
#define BOARD_TUH_MAX_SPEED   OPT_MODE_DEFAULT_SPEED
#endif
#define CFG_TUH_MAX_SPEED     BOARD_TUH_MAX_SPEED

#define CFG_TUH_ENUMERATION_BUFSIZE 256

// A directly-attached keyboard: no hub, a small number of HID interfaces.
#define CFG_TUH_HUB                 0
#define CFG_TUH_CDC                 0
#define CFG_TUH_HID                 4   // some keyboards expose several HID ifaces
#define CFG_TUH_MSC                 0
#define CFG_TUH_VENDOR              0
#define CFG_TUH_DEVICE_MAX          1

#define CFG_TUH_HID_EP_BUFSIZE      64

#ifdef __cplusplus
}
#endif

#endif /* _TUSB_CONFIG_H_ */
