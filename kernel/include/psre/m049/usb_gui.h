#ifndef PSRE_M049_USB_GUI_H
#define PSRE_M049_USB_GUI_H
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    PSRE_M049_STAGE_IDLE = 0,
    PSRE_M049_STAGE_XHCI,
    PSRE_M049_STAGE_PORT,
    PSRE_M049_STAGE_SLOT,
    PSRE_M049_STAGE_ADDRESS,
    PSRE_M049_STAGE_CONFIG,
    PSRE_M049_STAGE_HID,
    PSRE_M049_STAGE_INPUT,
    PSRE_M049_STAGE_GUI,
    PSRE_M049_STAGE_READY,
    PSRE_M049_STAGE_FAILED
} psre_m049_stage_t;

typedef struct {
    bool attempted, initialized, controller_ready, device_enumerated;
    bool configuration_ready, hid_ready, input_ready, gui_ready;
    bool keyboard_ready, mouse_ready;
    uint8_t selected_port, ports_examined;
    psre_m049_stage_t stage;
    uint32_t enumeration_failures, event_polls, events_dispatched;
    uint32_t rescans, hotplug_added, hotplug_removed;
    bool storage_ready; /* a USB stick (mass storage) is set up for M047 */
    uint8_t storage_port, storage_slot;
    uint32_t storage_added, storage_removed;
} psre_m049_status_t;

/* Compile with -DPSRE_M049_ENABLE_AUTOSTART=1 to enable xHCI takeover and
   one-device USB HID enumeration during boot. Default is safe/off. */
bool psre_m049_initialize(void);

/* What happened on each root port (shown by the on-screen diagnostics). */
typedef enum {
    PSRE_M049_PORT_EMPTY = 0,
    PSRE_M049_PORT_INPUT,
    PSRE_M049_PORT_NOT_HID,
    PSRE_M049_PORT_STORAGE, /* a USB stick, set up for M047 (copy & paste target, read-only source) */
    PSRE_M049_PORT_FAIL_RESET,
    PSRE_M049_PORT_FAIL_SLOT,
    PSRE_M049_PORT_FAIL_ADDRESS,
    PSRE_M049_PORT_FAIL_CONFIG,
    PSRE_M049_PORT_FAIL_HID
} psre_m049_port_result_t;

typedef struct {
    uint8_t result, speed_id, tries, slot;
    uint8_t fail_stage, completion_code; /* M018 failure stage (4 = Address Device, 5 = descriptor read) and
                                            xHCI completion code */
    uint16_t vendor_id, product_id;
    bool keyboard, mouse;
} psre_m049_port_info_t;

uint8_t psre_m049_port_count(void);
const psre_m049_port_info_t *psre_m049_get_port_info(uint8_t port); /* NULL when out of range */

/* Hot-plug: look for newly connected ports (e.g. a wireless receiver plugged in after boot) and
   unplugged devices. Safe to call repeatedly; returns true if a keyboard/mouse was added. */
bool psre_m049_rescan(void);
/* Bounded, synchronous input/event pump. Call regularly from the kernel loop. */
bool psre_m049_poll(uint32_t timeout_ticks);
const psre_m049_status_t *psre_m049_get_status(void);
#endif
