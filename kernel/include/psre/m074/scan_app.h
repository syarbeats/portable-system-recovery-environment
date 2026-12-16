#ifndef PSRE_M074_SCAN_APP_H
#define PSRE_M074_SCAN_APP_H
/*
 * M074 - "Malware Scan" window for the M073 offline malware scanner.
 *
 *   +--------------------------------------------------------------------------------------+
 *   | (shield)  Malware Scan                                                               |  header
 *   |           Ready. Signatures: 3 built in, 0 loaded. Nothing on the disk is changed.   |
 *   | [Quick scan] [Full scan] [Scan folder] [Stop]   [x] All drives   [ C:\Users        ] |  commands
 *   | [=====>                ]  Files 1,234  Folders 210  Read 56 MiB  0:42                |  progress
 *   |   C:\Users\bob\AppData\Local\Temp\x.exe                                              |
 *   | Severity  Detection                       Location                                   |  results
 *   | High      Eicar-Test-Signature            C:\Users\bob\Downloads\eicar.com           |
 *   | Medium    PSRE.Autostart.SuspiciousRun    HKLM\SOFTWARE\...\Run\Updater              |
 *   |------------------------------------------------------------------------------------- |
 *   | details of the selected finding (reason, SHA-256)                                     |
 *   | [ ] Show low and info findings                         2 high, 1 medium, 4 low/info  |  footer
 *   +--------------------------------------------------------------------------------------+
 *
 * Custom drawn like the File Explorer (M042): psre_m074_render_window paints it, psre_m074_handle_event
 * takes mouse and keyboard while it has the focus. The folder box accepts typing; Enter scans that folder.
 */
#include <stdbool.h>
#include <stdint.h>
#include <psre/m038/container.h>
#include <psre/m025/input.h>
#include <psre/m034/window.h>

typedef struct {
    bool initialized;
    psre_m038_container_id_t container;
    bool show_all; /* include low and info findings */
    bool all_drives;
    bool folder_focus;
    char folder[128];
    uint32_t selected; /* index into the visible list, UINT32_MAX = none */
    uint32_t scroll;
    uint32_t visible_rows;
    uint32_t renders, clicks;
} psre_m074_status_t;

bool psre_m074_preferred_window_size(uint32_t screen_w, uint32_t screen_h, int32_t avail_h, int32_t *w,
                                     int32_t *h);
bool psre_m074_initialize(psre_m038_container_id_t container);
bool psre_m074_render_window(psre_m034_window_id_t window);
bool psre_m074_handle_event(const psre_input_event_t *event);
/* Called from the event loop: redraws about four times a second while a scan runs. */
void psre_m074_tick(void);
const psre_m074_status_t *psre_m074_get_status(void);

/* For tests and the terminal: button actions. */
typedef enum {
    PSRE_M074_QUICK = 0,
    PSRE_M074_FULL,
    PSRE_M074_FOLDER,
    PSRE_M074_STOP
} psre_m074_action_t;

bool psre_m074_run(psre_m074_action_t action);
/* Number of findings shown with the current filter, and the n-th of them. */
uint32_t psre_m074_visible_count(void);

/* Screen rectangle {x, y, w, h} of a control (tests, and pointing at it in help texts). */
typedef enum {
    PSRE_M074_BOX_QUICK = 0,
    PSRE_M074_BOX_FULL,
    PSRE_M074_BOX_FOLDER_BUTTON,
    PSRE_M074_BOX_STOP,
    PSRE_M074_BOX_ALL_DRIVES,
    PSRE_M074_BOX_FOLDER,
    PSRE_M074_BOX_SHOW_ALL,
    PSRE_M074_BOX_LIST
} psre_m074_box_t;

bool psre_m074_get_box(psre_m074_box_t which, int32_t out[4]);
#endif
