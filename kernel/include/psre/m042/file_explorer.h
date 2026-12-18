#ifndef PSRE_M042_FILE_EXPLORER_H
#define PSRE_M042_FILE_EXPLORER_H
/*
 * M042: File Explorer, laid out like the Windows 11 File Explorer (details view).
 *
 *   +--------------------------------------------------------------------------------------+
 *   | <  >  ^  (R)   [ This PC > Local Disk (C:) > Documents        ]  [ Search Documents ] |  toolbar
 *   | [New folder] [Copy] [Paste] [Delete] | [Open] [Recover] [Add to queue] [Export] ...     |  command bar
 *   |--------------------+-----------------------------------------------------------------|
 *   | This PC            | Name                          Type                 Size       |  header
 *   |   Local Disk (C:)  | [] Documents                  File folder                     |
 *   |   EFI System       | [] README.TXT                 Text Document        1 KB       |  rows
 *   | Recovery queue     |                                                                 |
 *   |--------------------+-----------------------------------------------------------------|
 *   | 12 items | 1 item selected  48 bytes                     Queue: 1 file, 48 B / 128 KiB |  status bar
 *   +--------------------------------------------------------------------------------------+
 *
 * The window is custom drawn (like the terminal): psre_m042_render_window() paints it in stacking order and
 * psre_m042_handle_event() handles mouse and keyboard while the window has the focus. The PC's disks are
 * read-only: "Recover to RAM" and "Add to queue" copy file data into RAM, never to the source disk.
 * Copy and Paste (M076) copy files and folders from any drive onto a USB stick formatted FAT32, the only
 * kind of drive PSRE writes to; New folder and Delete also work on such a stick only. A paste runs in the
 * background with a progress panel (Esc or Cancel stops it).
 *
 * Mouse: click selects (Ctrl+click adds or removes one item, Shift+click selects a range), double-click
 * opens, right-click opens a context menu, wheel and scroll bar scroll, column headers sort, address-bar
 * segments navigate, a click on the address bar's empty part edits the path. Keys: arrows/Home/End/PgUp/PgDn
 * select, Enter opens, Backspace or Alt+Up goes up, Alt+Left/Right go back and forward, F5 refreshes,
 * Ctrl+L/F4 edit the address, Ctrl+F/F3 search, Esc cancels, letters jump to a name, Ctrl+A selects all,
 * Ctrl+C copies, Ctrl+V pastes, Ctrl+Shift+N makes a new folder, Delete deletes (after a confirmation).
 */
#include <stdbool.h>
#include <stdint.h>
#include <psre/m038/container.h>
#include <psre/m040/controls.h>
#include <psre/m006/fs.h>

#define PSRE_M042_MAX_ITEMS  4096u /* directory entries kept per folder (more are counted, not listed) */
#define PSRE_M042_HISTORY    16u
#define PSRE_M042_COMMANDS   10u
#define PSRE_M042_FILTER_MAX 40u

typedef enum {
    PSRE_M042_FILES = 0,  /* a folder on the mounted volume */
    PSRE_M042_QUEUE = 1,  /* the RAM recovery queue (M009) */
    PSRE_M042_THIS_PC = 2 /* drives (FAT32 and NTFS volumes) */
} psre_m042_view_t;

typedef enum {
    PSRE_M042_SORT_NAME = 0,
    PSRE_M042_SORT_TYPE = 1,
    PSRE_M042_SORT_SIZE = 2
} psre_m042_sort_t;

typedef enum {
    PSRE_M042_CMD_OPEN = 0,
    PSRE_M042_CMD_STAGE,
    PSRE_M042_CMD_QUEUE_ADD,
    PSRE_M042_CMD_QUEUE_EXPORT,
    PSRE_M042_CMD_QUEUE_CLEAR,
    PSRE_M042_CMD_PROPERTIES,
    PSRE_M042_CMD_NEW_FOLDER, /* the four below: shown first in the command bar */
    PSRE_M042_CMD_COPY,
    PSRE_M042_CMD_PASTE,
    PSRE_M042_CMD_DELETE
} psre_m042_command_t;

typedef struct {
    int32_t x, y, w, h;
} psre_m042_rect_t;

/* Window layout in client coordinates (0,0 = top-left of the window's client area). */
typedef struct {
    psre_m042_rect_t toolbar, back, forward, up, refresh, address, search;
    psre_m042_rect_t command_bar, commands[PSRE_M042_COMMANDS];
    bool command_labels; /* false when the window is too narrow: icon-only commands */
    bool command_label[PSRE_M042_COMMANDS];                      /* per command: label shown */
    psre_m042_rect_t dialog, dialog_ok, dialog_cancel, name_box; /* delete / paste panel, new-folder name */
    psre_m042_rect_t nav, list, header, rows, scrollbar, status;
    int32_t row_height, nav_item_height, column_type_x, column_size_x,
        column_end_x; /* columns end at column_end_x */
    uint32_t visible_rows;
} psre_m042_layout_t;

typedef struct {
    char name[PSRE_FS_MAX_PATH]; /* file name, queue path, or drive display name */
    char type[32];               /* "File folder", "Text Document", "Local Disk", ... */
    uint64_t size;
    bool directory;
} psre_m042_item_t;

typedef struct {
    bool initialized, mounted, selected_valid;
    psre_m042_view_t view;
    psre_m038_container_id_t container;
    uint32_t selected_index; /* index in the visible (sorted, filtered) item list */
    uint32_t item_count;     /* items in the visible list */
    uint32_t scroll;         /* first visible row */
    uint32_t visible_rows;
    uint32_t directory_count, directory_total, queue_count, queue_bytes, volume_count;
    uint32_t refreshes, stage_operations, queue_operations, errors;
    psre_m042_sort_t sort_column;
    bool sort_descending;
    bool editing_address, search_focused, menu_open;
    bool naming_folder;      /* typing the name of a new folder */
    bool confirm_delete;     /* "Delete N items?" is shown */
    bool pasting;            /* a paste started here is running (progress panel) */
    uint32_t selected_count; /* items selected (Ctrl/Shift+click, Ctrl+A) */
    uint32_t copy_operations, paste_operations, delete_operations, folders_created;
    char new_folder_name[PSRE_FS_NAME_MAX];
    char path[PSRE_FS_MAX_PATH];
    char filter[PSRE_M042_FILTER_MAX];
    char notice[112];      /* last message (errors, results of commands) */
    char status_text[192]; /* what the status bar shows on the left */
} psre_m042_status_t;

/* Window size for this screen: about 80% of the width (640..1180 px) and 78% of avail_h (the space above the
   taskbar). Use it when opening the File Explorer window. */
bool psre_m042_preferred_window_size(uint32_t screen_w, uint32_t screen_h, int32_t avail_h, int32_t *w,
                                     int32_t *h);
bool psre_m042_initialize(psre_m038_container_id_t container);
/* Paints the explorer if window is its window (call from the window painter, back to front). */
bool psre_m042_render_window(psre_m034_window_id_t window);
bool psre_m042_handle_event(const psre_input_event_t *event);
/* Layout for the window's current size. */
bool psre_m042_get_layout(psre_m042_layout_t *out);
/* Re-reads the current folder, queue or drive list (F5). */
bool psre_m042_refresh(void);
bool psre_m042_relayout(void);
/* Navigation (each step goes into the Back/Forward history). */
bool psre_m042_set_path(const char *path);
bool psre_m042_set_view(psre_m042_view_t view);
bool psre_m042_back(void);
bool psre_m042_forward(void);
bool psre_m042_up(void);
/* Items in the visible list. */
bool psre_m042_get_item(uint32_t index, psre_m042_item_t *out);
bool psre_m042_select(uint32_t index);
bool psre_m042_select_toggle(uint32_t index); /* Ctrl+click */
bool psre_m042_select_range(uint32_t index);  /* Shift+click: from the last plainly clicked item */
bool psre_m042_select_all(void);
bool psre_m042_is_selected(uint32_t index);
bool psre_m042_sort(psre_m042_sort_t column, bool descending);
bool psre_m042_set_filter(const char *text);
/* Commands on the selected item. */
bool psre_m042_open_selected(void);
bool psre_m042_stage_selected(void);
bool psre_m042_queue_selected(void);
bool psre_m042_run_command(psre_m042_command_t command);
/* Copy / paste (M076). Delete and New folder through run_command ask first (confirmation, name box);
   these do the work at once. */
bool psre_m042_copy_selected(void);
bool psre_m042_paste(void);
bool psre_m042_new_folder(const char *name);
bool psre_m042_delete_selected(void);
bool psre_m042_command_enabled(psre_m042_command_t command);
const psre_m042_status_t *psre_m042_get_status(void);
void psre_m042_report(void);
#endif
