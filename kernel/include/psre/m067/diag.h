#ifndef PSRE_M067_DIAG_H
#define PSRE_M067_DIAG_H
#include <stdbool.h>
#include <stdint.h>

/* M067 on-screen USB / input diagnostics. PCs usually have no serial port, so this panel shows what the
   USB stack found (controller, ports, devices, reports) directly on the desktop. It opens by itself while
   the keyboard or mouse is missing or silent. F12 toggles it, Esc or a click on its title closes it. */
#define PSRE_M067_MAX_LINES 16u
#define PSRE_M067_LINE_CHARS 78u
typedef struct {
    char text[PSRE_M067_MAX_LINES][PSRE_M067_LINE_CHARS + 1u];
    uint8_t count;
    uint8_t hint_from;                          /* first line that is a hint (== count when there is none) */
} psre_m067_report_t;

void psre_m067_build(psre_m067_report_t *out);   /* collects the current state; no drawing */
bool psre_m067_problem(void);                    /* keyboard/mouse missing or the mouse never reported */
bool psre_m067_visible(void);
void psre_m067_toggle(void);
void psre_m067_hide(void);
bool psre_m067_render(void);                     /* overlay painter hook */
bool psre_m067_hit_title(int32_t x, int32_t y);  /* click on the title bar closes the panel */
#endif
