#ifndef PSRE_M035_SHELL_H
#define PSRE_M035_SHELL_H
#include <stdbool.h>
#include <stdint.h>
#include <psre/m034/window.h>

typedef enum {
    PSRE_M035_APP_RECOVERY = 0,
    PSRE_M035_APP_SYSTEM_INFO,
    PSRE_M035_APP_USB_MANAGER,
    PSRE_M035_APP_SETTINGS,
    PSRE_M035_APP_FILE_EXPLORER,
    PSRE_M035_APP_TERMINAL,
    PSRE_M035_APP_MALWARE_SCAN,
    PSRE_M035_APP_COUNT
} psre_m035_app_t;

typedef struct {
    bool initialized;
    bool start_menu_open;
    uint8_t selected_menu_item;
    uint32_t input_events, redraws, app_launches;
    uint64_t uptime_seconds;
    /* Taskbar clock: local wall-clock time from M072 (or the uptime when no RTC is available). */
    uint64_t clock_seconds; /* the second the taskbar clock currently shows */
    bool calendar_open;     /* the date/calendar flyout opened by clicking the clock */
    uint16_t calendar_year; /* month shown in the flyout */
    uint8_t calendar_month; /* 1..12 */
} psre_m035_status_t;

bool psre_m035_initialize(void);
bool psre_m035_render(void);
/* Redraw the desktop if the second shown by the taskbar clock has changed. The desktop is otherwise only
   redrawn on input events, so without this the clock stopped whenever the mouse was not moved.
   Returns true if a redraw was done. */
bool psre_m035_refresh_clock(void);
bool psre_m035_draw_desktop(void);
/* Opens/closes the calendar flyout above the taskbar clock (same as clicking the clock). */
void psre_m035_toggle_calendar(void);
bool psre_m035_handle_event(const psre_input_event_t *event);
bool psre_m035_launch_app(psre_m035_app_t app);
void psre_m035_toggle_start_menu(void);
const psre_m035_status_t *psre_m035_get_status(void);
void psre_m035_report(void);
#endif
