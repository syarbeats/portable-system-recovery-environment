#ifndef PSRE_M068_PS2_H
#define PSRE_M068_PS2_H
#include <stdbool.h>
#include <stdint.h>

/* M068 PS/2 (i8042) keyboard and mouse, polled. Fallback for PCs whose keyboard/touchpad/mouse are not
   USB devices (laptops, desktops with PS/2 ports). Events go through M025, so the desktop sees no
   difference between USB and PS/2 input. Keyboard: scan set 1 (controller translation). Mouse: standard
   3-byte protocol, IntelliMouse 4-byte (wheel) when the device supports it. */
typedef struct {
    bool controller_present, keyboard_present, mouse_present, mouse_wheel;
    uint32_t key_events, mouse_packets, resyncs, init_errors;
} psre_m068_status_t;

bool psre_m068_initialize(void);       /* true if a PS/2 keyboard or mouse answered */
bool psre_m068_poll(void);             /* registered as the M025 poll hook; true if input arrived */
const psre_m068_status_t *psre_m068_get_status(void);
/* usage for a set-1 scan code (0 = unknown); ext = preceded by 0xE0. Exposed for tests. */
uint8_t psre_m068_scancode_to_usage(uint8_t code, bool ext);
/* Port access, provided by ports.c (replaced in host tests). */
uint8_t psre_m068_port_in(uint16_t port);
void psre_m068_port_out(uint16_t port, uint8_t value);
#endif
