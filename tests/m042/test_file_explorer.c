/* M042 File Explorer (Windows Explorer style) host tests: the real explorer with a fake file tree, fake
   drives, a fake recovery queue, and drawing primitives that only count calls. Input goes through
   psre_m042_handle_event exactly as the shell delivers it. */
#include <psre/m042/file_explorer.h>
#include <psre/m043/process.h>
#include <psre/m006/fs.h>
#include <psre/m032/graphics.h>
#include <psre/m033/font.h>
#include <psre/m034/window.h>
#include <psre/m030/input.h>
#include <psre/m076/copy.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- window / container ----------------------------------------------------------------------------------
 */
static psre_m034_window_info_t win = {
    .id = 3, .x = 100, .y = 50, .width = 900, .height = 560, .visible = true, .focused = true};
static psre_m034_status_t wm;
static uint32_t generation = 7;
static int renders, draws, texts;

bool psre_m038_get_container(psre_m038_container_id_t id, psre_m038_container_info_t *out) {
    (void)id;
    *out = (psre_m038_container_info_t){.used = true, .window = win.id, .generation = generation};
    return true;
}

bool psre_m038_get_client_size(psre_m038_container_id_t c, int32_t *cw, int32_t *ch) {
    (void)c;
    *cw = win.width - 4;
    *ch = win.height - 26;
    return true;
}

bool psre_m034_get_window(psre_m034_window_id_t id, psre_m034_window_info_t *out) {
    if (id != win.id) {
        return false;
    }
    *out = win;
    return true;
}

const psre_m034_status_t *psre_m034_get_status(void) {
    return &wm;
}

bool psre_m034_render(void) {
    ++renders;
    return true;
}

bool psre_m032_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    (void)c;
    /* everything the explorer paints stays inside its client area */
    assert(x >= win.x + 2 && y >= win.y + 24 && x + w <= win.x + win.width - 2 &&
           y + h <= win.y + win.height - 2);
    ++draws;
    return true;
}

bool psre_m032_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    return psre_m032_fill_rect(x, y, w, h, c);
}

bool psre_m032_fill_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                             psre_m032_color_t c) {
    (void)x0, (void)y0, (void)x1, (void)y1, (void)x2, (void)y2, (void)c;
    ++draws;
    return true;
}

bool psre_m032_draw_circle(int32_t cx, int32_t cy, int32_t r, psre_m032_color_t c) {
    (void)cx, (void)cy, (void)r, (void)c;
    ++draws;
    return true;
}

static char last_text_drawn[256];

bool psre_m033_draw_string(const char *t, const psre_m033_text_style_t *s) {
    /* one line only, never wider than the box it was given */
    assert(strlen(t) * 9u <= s->width + 9u && !strchr(t, '\n'));
    snprintf(last_text_drawn, sizeof last_text_drawn, "%s", t);
    ++texts;
    return true;
}

uint8_t psre_m033_ui_line_height(void) {
    return 14;
}

static uint64_t ticks = 1000;

uint64_t psre_pit_ticks(void) {
    return ticks;
}

void serial_write(const char *s) {
    (void)s;
}

/* ---- fake file system ------------------------------------------------------------------------------------
 */
typedef struct {
    const char *name;
    uint32_t size;
    uint8_t attr;
} fake_t;

static const fake_t root_entries[] = {
    {"Windows", 0, 0x10},      {"Users", 0, 0x10},          {"README.TXT", 48, 0x20},
    {"photo.JPG", 5000, 0x20}, {"big.iso", 900000, 0x20},   {"Long File Name With Spaces.txt", 500, 0x20},
    {"hidden.sys", 10, 0x06},  {"archive.zip", 2048, 0x20}, {"Program Files", 0, 0x10},
    {"zero.bin", 0, 0x20},
};
static bool mounted;
static int read_dir_calls;

bool psre_fat32_is_mounted(void) {
    return mounted;
}

bool psre_m007_read_dir(const char *path, psre_m007_dir_entry_t *e, uint32_t cap, uint32_t *count,
                        uint32_t *total) {
    ++read_dir_calls;
    if (!mounted) {
        return false;
    }
    uint32_t n = 0;
    if (strcmp(path, "/") == 0) {
        n = sizeof root_entries / sizeof root_entries[0];
        for (uint32_t i = 0; i < n && i < cap; ++i) {
            memset(&e[i], 0, sizeof e[i]);
            snprintf(e[i].name, sizeof e[i].name, "%s", root_entries[i].name);
            e[i].size = root_entries[i].size;
            e[i].attributes = root_entries[i].attr;
        }
    } else if (strcmp(path, "/Windows") == 0) {
        n = 5000; /* more than the explorer keeps */
        for (uint32_t i = 0; i < n && i < cap; ++i) {
            memset(&e[i], 0, sizeof e[i]);
            snprintf(e[i].name, sizeof e[i].name, "file%04u.dll", 4999u - i);
            e[i].size = i * 7u;
            e[i].attributes = 0x20;
        }
    } else if (strcmp(path, "/Users") == 0) {
        n = 1;
        memset(&e[0], 0, sizeof e[0]);
        snprintf(e[0].name, sizeof e[0].name, "Public");
        e[0].attributes = 0x10;
    } else if (strcmp(path, "/Users/Public") == 0 || strcmp(path, "/Program Files") == 0) {
        n = 0;
    } else {
        return false;
    }
    *count = n < cap ? n : cap;
    *total = n;
    return true;
}

/* ---- fake drives -----------------------------------------------------------------------------------------
 */
static psre_fs_volume_info_t fake_volumes[3] = {
    {.fs = 1, .efi_system = true, .sectors = 204800, .label = "EFI"},
    {.fs = 2, .letter = 'C', .sectors = 2000000, .label = ""},
    {.fs = 2, .letter = 'D', .sectors = 4000000, .label = "Data"},
};
static int mounted_volume = -1;

uint32_t psre_fs_scan_volumes(psre_fs_volume_info_t *out, uint32_t cap) {
    for (uint32_t i = 0; i < 3 && i < cap; ++i) {
        out[i] = fake_volumes[i];
        out[i].mounted = (int)i == mounted_volume;
    }
    return 3;
}

bool psre_fs_mount_scanned(uint32_t index) {
    if (index >= 3) {
        return false;
    }
    mounted_volume = (int)index;
    mounted = true;
    return true;
}

/* ---- fake recovery queue and staging ---------------------------------------------------------------------
 */
static psre_m009_queue_entry_t queue[16];
static uint32_t queue_count, queue_bytes;
static int staged, exported;
static char last_staged[PSRE_FS_MAX_PATH];

bool psre_m009_queue_add(const char *p) {
    uint32_t size = 0;
    for (uint32_t i = 0; i < sizeof root_entries / sizeof root_entries[0]; ++i) {
        if (p[0] == '/' && strcmp(p + 1, root_entries[i].name) == 0) {
            size = root_entries[i].size;
        }
    }
    if (queue_count >= 16 || queue_bytes + size > 131072u) {
        return false;
    }
    snprintf(queue[queue_count].path, sizeof queue[queue_count].path, "%s", p);
    queue[queue_count].size = size;
    queue[queue_count].crc32 = 0xCAFEF00Du;
    ++queue_count;
    queue_bytes += size;
    return true;
}

bool psre_m009_queue_get_info(uint32_t *c, uint32_t *b) {
    *c = queue_count;
    *b = queue_bytes;
    return true;
}

bool psre_m009_queue_get_entry(uint32_t i, psre_m009_queue_entry_t *out) {
    if (i >= queue_count) {
        return false;
    }
    *out = queue[i];
    return true;
}

bool psre_m009_queue_export(void) {
    ++exported;
    return queue_count > 0;
}

void psre_m009_queue_clear(void) {
    queue_count = queue_bytes = 0;
}

bool psre_m043_start_stage(const char *p) {
    ++staged;
    snprintf(last_staged, sizeof last_staged, "%s", p);
    return true;
}

/* ---- fake copy & paste (M076) and input state ------------------------------------------------------------
 */
static psre_m030_status_t input_status;

const psre_m030_status_t *psre_m030_get_status(void) {
    return &input_status;
}

static uint32_t devices_gen;

uint32_t psre_fs_devices_generation(void) {
    return devices_gen;
}

static const char *claimed;

const char *psre_fs_claimed_by(void) {
    return claimed;
}

static psre_copy_status_t cstat;
static bool fake_target, fake_busy;
static char clip[PSRE_CLIP_MAX_ITEMS][PSRE_COPY_PATH_MAX];
static uint32_t clip_n;
static char last_paste[PSRE_COPY_PATH_MAX], last_mkdir[PSRE_COPY_PATH_MAX], first_deleted[PSRE_COPY_PATH_MAX];
static uint32_t deletes;

bool psre_clip_set(const char *const *paths, uint32_t count) {
    if (!count || count > PSRE_CLIP_MAX_ITEMS) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        snprintf(clip[i], sizeof clip[i], "%s", paths[i]);
    }
    clip_n = count;
    return true;
}

void psre_clip_clear(void) {
    clip_n = 0;
}

uint32_t psre_clip_count(void) {
    return clip_n;
}

const char *psre_clip_path(uint32_t i) {
    return i < clip_n ? clip[i] : 0;
}

char psre_clip_source_letter(void) {
    return 'D';
}

bool psre_copy_target_ok(char reason[96]) {
    if (!fake_target) {
        snprintf(reason, 96, "PSRE only writes to USB sticks formatted FAT32; this drive stays read-only");
    }
    return fake_target;
}

bool psre_copy_paste(const char *dest) {
    if (!fake_target || fake_busy) {
        return false;
    }
    snprintf(last_paste, sizeof last_paste, "%s", dest);
    fake_busy = true;
    cstat.state = PSRE_COPY_COPYING;
    cstat.total_files = 40;
    cstat.done_files = 10;
    cstat.total_bytes = 4000000;
    cstat.done_bytes = 1000000;
    snprintf(cstat.current, sizeof cstat.current, "/Windows/file0001.dll");
    return true;
}

bool psre_copy_mkdir(const char *dir, const char *name, char created[128]) {
    if (strcmp(name, "Users") == 0) {
        snprintf(cstat.message, sizeof cstat.message, "A folder named Users already exists");
        return false;
    }
    snprintf(last_mkdir, sizeof last_mkdir, "%s|%s", dir, name);
    snprintf(created, 128, "%s", name);
    ++cstat.changes;
    return true;
}

bool psre_copy_delete(const char *const *paths, uint32_t count, uint32_t *deleted) {
    deletes += count;
    snprintf(first_deleted, sizeof first_deleted, "%s", paths[0]);
    *deleted = count;
    ++cstat.changes;
    return true;
}

bool psre_copy_busy(void) {
    return fake_busy;
}

void psre_copy_cancel(void) {
    fake_busy = false;
    cstat.state = PSRE_COPY_CANCELLED;
    snprintf(cstat.message, sizeof cstat.message, "Paste cancelled (files pasted so far are kept)");
}

const psre_copy_status_t *psre_copy_get_status(void) {
    return &cstat;
}

/* ---- input helpers ---------------------------------------------------------------------------------------
 */
static psre_m042_layout_t L;

static void click(int32_t cx, int32_t cy, uint8_t button) {
    wm.cursor_x = win.x + 2 + cx;
    wm.cursor_y = win.y + 24 + cy;
    psre_input_event_t e = {.type = PSRE_INPUT_MOUSE_BUTTON_DOWN,
                            .device = PSRE_INPUT_DEVICE_MOUSE,
                            .code = button,
                            .buttons = (uint8_t)(1u << (button - 1u))};
    (void)psre_m042_handle_event(&e);
    e.type = PSRE_INPUT_MOUSE_BUTTON_UP;
    e.buttons = 0;
    (void)psre_m042_handle_event(&e);
}

static void click_rect(const psre_m042_rect_t *r) {
    click(r->x + r->w / 2, r->y + r->h / 2, 1);
}

static int32_t row_y(uint32_t row) {
    return L.rows.y + (int32_t)row * L.row_height + L.row_height / 2;
}

static void key(uint8_t code, char ch, uint8_t mods) {
    psre_input_event_t e = {.type = PSRE_INPUT_KEY_DOWN,
                            .device = PSRE_INPUT_DEVICE_KEYBOARD,
                            .code = code,
                            .modifiers = mods,
                            .character = ch};
    (void)psre_m042_handle_event(&e);
}

static void type(const char *s) {
    for (; *s; ++s) {
        key(0x04, *s, 0); /* the code does not matter for printable characters */
    }
}

static const char *item_name(uint32_t i) {
    static psre_m042_item_t it;
    assert(psre_m042_get_item(i, &it));
    return it.name;
}

static void render(void) {
    int before = draws;
    assert(psre_m042_render_window(win.id));
    assert(draws > before);
}

int main(void) {
    const psre_m042_status_t *st = psre_m042_get_status();

    /* Window size: ~80% of the width (640..1180), 78% of the space above the taskbar. */
    int32_t w, h;
    assert(psre_m042_preferred_window_size(1024, 768, 718, &w, &h) && w == 819 && h == 560);
    assert(psre_m042_preferred_window_size(1920, 1080, 1030, &w, &h) && w == 1180 && h == 803);
    assert(psre_m042_preferred_window_size(640, 480, 430, &w, &h) && w == 600 && h == 360);
    assert(!psre_m042_preferred_window_size(0, 0, 0, &w, &h));

    /* No volume mounted: the explorer opens on "This PC" with the drives, C: first like Windows. */
    assert(psre_m042_initialize(0));
    assert(st->initialized && st->view == PSRE_M042_THIS_PC && st->item_count == 3);
    assert(strcmp(item_name(0), "Local Disk (C:)") == 0 && strcmp(item_name(1), "Data (D:)") == 0 &&
           strcmp(item_name(2), "EFI System Partition") == 0);
    assert(strcmp(st->status_text, "3 items") == 0);
    assert(psre_m042_get_layout(&L));
    render();
    /* layout regions do not overlap and stay inside the client area */
    assert(L.toolbar.y == 0 && L.command_bar.y == L.toolbar.h && L.nav.y > L.command_bar.y &&
           L.status.y + L.status.h == win.height - 26 && L.list.x == L.nav.w + 1 && L.visible_rows >= 10);
    assert(L.address.x + L.address.w < L.search.x && L.command_labels);

    /* Double-click the C: tile: the drive is mounted and its root folder opens. */
    int32_t tile_x = L.list.x + 40, tile_y = L.list.y + 14 + 22 + 10;
    click(tile_x, tile_y, 1);
    assert(st->selected_valid && st->selected_index == 0 && st->view == PSRE_M042_THIS_PC);
    click(tile_x, tile_y, 1); /* same tick: a double-click */
    assert(mounted_volume == 1 && st->view == PSRE_M042_FILES && strcmp(st->path, "/") == 0);

    /* Details view: folders first, then files, by name (case-insensitive). */
    assert(st->item_count == 10);
    const char *expect[] = {"Program Files",
                            "Users",
                            "Windows",
                            "archive.zip",
                            "big.iso",
                            "hidden.sys",
                            "Long File Name With Spaces.txt",
                            "photo.JPG",
                            "README.TXT",
                            "zero.bin"};
    for (uint32_t i = 0; i < 10; ++i) {
        assert(strcmp(item_name(i), expect[i]) == 0);
    }
    psre_m042_item_t it;
    assert(psre_m042_get_item(0, &it) && it.directory && strcmp(it.type, "File folder") == 0);
    assert(psre_m042_get_item(8, &it) && strcmp(it.type, "Text Document") == 0 && it.size == 48);
    assert(psre_m042_get_item(7, &it) && strcmp(it.type, "JPEG image") == 0);
    assert(psre_m042_get_item(4, &it) && strcmp(it.type, "Disc Image File") == 0);
    assert(psre_m042_get_item(9, &it) && strcmp(it.type, "BIN File") == 0);
    assert(strcmp(st->status_text, "10 items") == 0);
    render();

    /* Selecting a file updates the status bar; commands follow the selection. */
    click(L.list.x + 60, row_y(8), 1);
    assert(st->selected_valid && st->selected_index == 8);
    assert(strcmp(st->status_text, "10 items  |  1 item selected  48 bytes") == 0);
    assert(!psre_m042_command_enabled(PSRE_M042_CMD_OPEN) && psre_m042_command_enabled(PSRE_M042_CMD_STAGE) &&
           psre_m042_command_enabled(PSRE_M042_CMD_QUEUE_ADD) &&
           psre_m042_command_enabled(PSRE_M042_CMD_PROPERTIES) &&
           !psre_m042_command_enabled(PSRE_M042_CMD_QUEUE_EXPORT));
    /* "Recover" (stage to RAM) via the command bar. */
    ticks += 100;
    click_rect(&L.commands[PSRE_M042_CMD_STAGE]);
    assert(staged == 1 && strcmp(last_staged, "/README.TXT") == 0);
    /* "Add to queue" via the command bar. */
    click_rect(&L.commands[PSRE_M042_CMD_QUEUE_ADD]);
    assert(queue_count == 1 && st->queue_count == 1 && st->queue_bytes == 48);
    assert(strncmp(st->status_text, "Added to the recovery queue.", 28) == 0);
    assert(psre_m042_command_enabled(PSRE_M042_CMD_QUEUE_EXPORT));
    /* Files over the 128 KB RAM limit cannot be copied, and the status bar says why. */
    assert(psre_m042_select(4) && strcmp(item_name(4), "big.iso") == 0);
    assert(!psre_m042_command_enabled(PSRE_M042_CMD_STAGE) &&
           !psre_m042_command_enabled(PSRE_M042_CMD_QUEUE_ADD));
    assert(strstr(st->status_text, "10 items  |  1 item selected  878 KB (over the 128 KB RAM limit)") !=
           NULL);
    assert(!psre_m042_queue_selected());

    /* Right-click menu on a file: Recover / Add / Copy / Properties (Delete only on a USB stick). */
    click(L.list.x + 60, row_y(3), 3); /* middle button: ignored */
    assert(!st->menu_open);
    click(L.list.x + 60, row_y(3), 2);
    assert(st->menu_open && st->selected_index == 3);
    render();
    /* fourth entry is Properties */
    click(L.list.x + 60 + 10, row_y(3) + 4 + 3 * L.row_height + L.row_height / 2, 1);
    assert(!st->menu_open &&
           strstr(st->notice, "archive.zip: Compressed (zipped) Folder, 2,048 bytes") != NULL);
    /* Right-click on empty space: Refresh / Sort by ...; Esc closes. */
    click(L.list.x + 60, row_y(12), 2);
    assert(st->menu_open && !st->selected_valid);
    key(0x29, 0, 0);
    assert(!st->menu_open);
    /* The hidden file is listed (greyed), with its attributes in Properties. */
    assert(psre_m042_select(5) && psre_m042_run_command(PSRE_M042_CMD_PROPERTIES));
    assert(strstr(st->notice, "hidden, system") != NULL);

    /* Column headers sort; clicking again reverses. Folders stay first. */
    click(L.column_size_x + 20, L.header.y + L.header.h / 2, 1);
    assert(st->sort_column == PSRE_M042_SORT_SIZE && !st->sort_descending);
    assert(strcmp(item_name(3), "zero.bin") == 0 && strcmp(item_name(9), "big.iso") == 0);
    click(L.column_size_x + 20, L.header.y + L.header.h / 2, 1);
    assert(st->sort_descending && strcmp(item_name(3), "big.iso") == 0);
    click(L.column_type_x + 20, L.header.y + L.header.h / 2, 1);
    assert(st->sort_column == PSRE_M042_SORT_TYPE && strcmp(item_name(3), "zero.bin") == 0); /* BIN File */
    assert(psre_m042_sort(PSRE_M042_SORT_NAME, false));

    /* Search filters the current folder as you type; Esc clears it. */
    click_rect(&L.search);
    assert(st->search_focused);
    type("TXT");
    assert(st->item_count == 2 && strcmp(st->filter, "TXT") == 0);
    assert(strcmp(st->status_text, "2 items (search results)") == 0);
    key(0x2A, 0, 0); /* Backspace */
    assert(strcmp(st->filter, "TX") == 0);
    key(0x29, 0, 0);
    assert(!st->search_focused && st->item_count == 10 && !st->filter[0]);

    /* Keyboard: Down/End/Home, Enter opens a folder, Backspace goes up and reselects it. */
    key(0x4A, 0, 0); /* Home */
    assert(st->selected_index == 0);
    key(0x51, 0, 0); /* Down */
    assert(st->selected_index == 1 && strcmp(item_name(1), "Users") == 0);
    key(0x28, 0, 0); /* Enter */
    assert(st->view == PSRE_M042_FILES && strcmp(st->path, "/Users") == 0 && st->item_count == 1);
    key(0x28, 0, 0); /* nothing selected yet: Enter does nothing */
    assert(strcmp(st->path, "/Users") == 0);
    key(0x51, 0, 0);
    key(0x28, 0, 0);
    assert(strcmp(st->path, "/Users/Public") == 0 && st->item_count == 0);
    render();        /* "This folder is empty." */
    key(0x2A, 0, 0); /* Backspace = Up */
    assert(strcmp(st->path, "/Users") == 0 && st->selected_valid &&
           strcmp(item_name(st->selected_index), "Public") == 0);
    /* type-ahead: "p" jumps to Public */
    key(0x04, 'p', 0);
    assert(strcmp(item_name(st->selected_index), "Public") == 0);

    /* Back / Forward history (toolbar buttons and Alt+Left/Right). */
    click_rect(&L.back);
    assert(strcmp(st->path, "/Users/Public") == 0);
    key(0x50, 0, 0x04); /* Alt+Left */
    assert(strcmp(st->path, "/Users") == 0);
    click_rect(&L.forward);
    assert(strcmp(st->path, "/Users/Public") == 0);
    click_rect(&L.up);
    click_rect(&L.up);
    assert(strcmp(st->path, "/") == 0);
    click_rect(&L.up); /* the drive's root: Up goes to This PC with the drive selected */
    assert(st->view == PSRE_M042_THIS_PC && st->selected_valid &&
           strcmp(item_name(st->selected_index), "Local Disk (C:)") == 0);

    /* Breadcrumbs: double-click into C: again, open Users\Public, click the "Users" segment. */
    assert(psre_m042_set_path("/Users/Public"));
    render();
    assert(psre_m042_get_layout(&L));
    /* segments: This PC > Local Disk (C:) > Users > Public. Each is its text (9 px per character, minus 1)
       plus 8 px, followed by a 20 px separator; the first starts 28 px into the address bar (after the icon).
     */
    int32_t users_x = L.address.x + 28 + (7 * 9 - 1 + 8) + 20 + (15 * 9 - 1 + 8) + 20;
    click(users_x + 10, L.address.y + L.address.h / 2, 1);
    assert(st->view == PSRE_M042_FILES && strcmp(st->path, "/Users") == 0 && !st->editing_address);
    click(L.address.x + 28 + 10, L.address.y + L.address.h / 2, 1); /* "This PC" */
    assert(st->view == PSRE_M042_THIS_PC);
    click_rect(&L.back);
    assert(strcmp(st->path, "/Users") == 0);
    click(L.address.x + L.address.w - 20, L.address.y + L.address.h / 2, 1); /* empty part: edit mode */
    assert(st->editing_address);
    key(0x29, 0, 0);

    /* Typing an address: Ctrl+L, Windows-style "D:\" mounts drive D:, "This PC" goes to This PC. */
    key(0x0F, 0, 0x01); /* Ctrl+L */
    assert(st->editing_address);
    for (int i = 0; i < 40; ++i) {
        key(0x2A, 0, 0);
    }
    type("D:\\Windows");
    key(0x28, 0, 0);
    assert(!st->editing_address && mounted_volume == 2 && strcmp(st->path, "/Windows") == 0);
    /* 5000 files: the first 4096 are kept (sorted, scrollable), the status bar says so */
    assert(st->directory_count == PSRE_M042_MAX_ITEMS && st->directory_total == 5000);
    assert(strstr(st->status_text, "4,096 items (first 4,096 of 5,000)") != NULL);
    assert(strcmp(item_name(0), "file0904.dll") == 0); /* names 4999..0904 are kept; sorted ascending */
    key(0x4D, 0, 0);                                   /* End */
    assert(st->selected_index == 4095 && st->scroll + st->visible_rows == 4096);
    render();
    /* mouse wheel and the scroll bar */
    wm.cursor_x = win.x + 2 + L.list.x + 50;
    wm.cursor_y = win.y + 24 + row_y(2);
    psre_input_event_t wheel = {.type = PSRE_INPUT_MOUSE_WHEEL, .wheel = 1};
    uint32_t before = st->scroll;
    (void)psre_m042_handle_event(&wheel);
    assert(st->scroll == before - 3);
    click(L.scrollbar.x + 5, L.scrollbar.y + 5, 1); /* track above the thumb: page up */
    assert(st->scroll < before - 3);
    key(0x0F, 0, 0x01);
    type("x");
    key(0x29, 0, 0); /* Esc cancels the edit */
    assert(!st->editing_address && strcmp(st->path, "/Windows") == 0);
    key(0x0F, 0, 0x01);
    for (int i = 0; i < 40; ++i) {
        key(0x2A, 0, 0);
    }
    type("Q:\\");
    key(0x28, 0, 0);
    assert(strstr(st->notice, "no drive with that letter") != NULL && strcmp(st->path, "/Windows") == 0);
    key(0x0F, 0, 0x01);
    for (int i = 0; i < 40; ++i) {
        key(0x2A, 0, 0);
    }
    type("/missing");
    key(0x28, 0, 0);
    assert(strstr(st->notice, "Cannot open /missing") != NULL && strcmp(st->path, "/Windows") == 0 &&
           st->item_count == PSRE_M042_MAX_ITEMS);

    /* Recovery queue view (navigation pane), export and clear from its commands. */
    assert(psre_m042_set_view(PSRE_M042_QUEUE));
    assert(st->item_count == 1 && strcmp(item_name(0), "/README.TXT") == 0);
    assert(psre_m042_get_item(0, &it) && strcmp(it.type, "CRC32 CAFEF00D") == 0);
    render();
    assert(psre_m042_run_command(PSRE_M042_CMD_QUEUE_EXPORT) && exported == 1);
    assert(psre_m042_run_command(PSRE_M042_CMD_QUEUE_CLEAR) && queue_count == 0 && st->item_count == 0);
    assert(!psre_m042_command_enabled(PSRE_M042_CMD_QUEUE_EXPORT));
    click_rect(&L.back);
    assert(st->view == PSRE_M042_FILES);

    /* ---- Copy & paste (M076)
     * -------------------------------------------------------------------------------- D: (an NTFS disk here)
     * can be copied from but not written: Paste, New folder and Delete stay off. */
    assert(psre_m042_set_path("/") && st->item_count == 10);
    assert(psre_m042_get_layout(&L));
    assert(!psre_m042_command_enabled(PSRE_M042_CMD_COPY) &&
           !psre_m042_command_enabled(PSRE_M042_CMD_PASTE) &&
           !psre_m042_command_enabled(PSRE_M042_CMD_NEW_FOLDER) &&
           !psre_m042_command_enabled(PSRE_M042_CMD_DELETE));
    /* the file commands come first in the command bar, Copy/Paste/Delete as icons */
    assert(L.commands[PSRE_M042_CMD_NEW_FOLDER].x < L.commands[PSRE_M042_CMD_COPY].x &&
           L.commands[PSRE_M042_CMD_DELETE].x < L.commands[PSRE_M042_CMD_OPEN].x &&
           !L.command_label[PSRE_M042_CMD_COPY] && L.command_label[PSRE_M042_CMD_NEW_FOLDER]);
    ticks += 100;
    click(L.list.x + 60, row_y(8), 1); /* README.TXT */
    input_status.modifiers = 0x01;     /* Ctrl+click adds archive.zip and Program Files */
    click(L.list.x + 60, row_y(3), 1);
    click(L.list.x + 60, row_y(0), 1);
    assert(st->selected_count == 3 && strstr(st->status_text, "3 items selected  2.0 KB") != NULL);
    click(L.list.x + 60, row_y(0), 1); /* Ctrl+click again: removed */
    assert(st->selected_count == 2 && !psre_m042_is_selected(0) && psre_m042_is_selected(3));
    input_status.modifiers = 0x02; /* Shift+click: the range from the last Ctrl+click (row 0) to row 5 */
    click(L.list.x + 60, row_y(5), 1);
    input_status.modifiers = 0;
    assert(st->selected_count == 6 && psre_m042_is_selected(0) && psre_m042_is_selected(5) &&
           !psre_m042_is_selected(8));
    render();
    key(0x06, 0, 0x01); /* Ctrl+C */
    assert(clip_n == 6 && strcmp(clip[0], "/Program Files") == 0 && strcmp(clip[5], "/hidden.sys") == 0);
    assert(strstr(st->notice, "6 items copied from D:. Open a USB stick (FAT32) and choose Paste.") != NULL);
    key(0x19, 0, 0x01); /* Ctrl+V on a drive PSRE does not write */
    assert(!fake_busy && strstr(st->notice, "only writes to USB sticks") != NULL);
    key(0x4C, 0, 0); /* Delete: refused with the reason */
    assert(!st->confirm_delete && strstr(st->notice, "only writes to USB sticks") != NULL);

    /* Now the open drive is a USB stick: paste runs with a progress panel; everything else waits. */
    fake_target = true;
    assert(psre_m042_command_enabled(PSRE_M042_CMD_PASTE) &&
           psre_m042_command_enabled(PSRE_M042_CMD_NEW_FOLDER));
    click_rect(&L.commands[PSRE_M042_CMD_PASTE]);
    assert(fake_busy && st->pasting && strcmp(last_paste, "/") == 0 && st->paste_operations == 1);
    render(); /* progress panel */
    int reads = read_dir_calls;
    key(0x51, 0, 0); /* ignored while pasting */
    assert(!psre_m042_set_path("/Users") && strcmp(st->path, "/") == 0 && read_dir_calls == reads);
    assert(!psre_m042_command_enabled(PSRE_M042_CMD_COPY) && !psre_m042_command_enabled(PSRE_M042_CMD_PASTE));
    key(0x29, 0, 0); /* Esc cancels */
    assert(!fake_busy && cstat.state == PSRE_COPY_CANCELLED);
    render(); /* the end of the paste: the folder is read again, the result shown */
    assert(!st->pasting && read_dir_calls > reads && strstr(st->notice, "Paste cancelled") != NULL);
    key(0x19, 0, 0x01); /* Ctrl+V again, this time it finishes */
    assert(fake_busy);
    click_rect(&L.dialog_ok); /* not a button while pasting */
    assert(fake_busy);
    fake_busy = false;
    cstat.state = PSRE_COPY_DONE;
    ++cstat.changes;
    snprintf(cstat.message, sizeof cstat.message, "Pasted 40 files, 3 folders (3.8 MB)");
    reads = read_dir_calls;
    render();
    assert(read_dir_calls == reads + 1 && strstr(st->status_text, "Pasted 40 files") != NULL);

    /* New folder: a name box in the first row; Enter creates it, Esc cancels. */
    click_rect(&L.commands[PSRE_M042_CMD_NEW_FOLDER]);
    assert(st->naming_folder && strcmp(st->new_folder_name, "New folder") == 0);
    render();
    for (int i = 0; i < 12; ++i) {
        key(0x2A, 0, 0);
    }
    type("Backup 2026");
    key(0x28, 0, 0);
    assert(!st->naming_folder && strcmp(last_mkdir, "/|Backup 2026") == 0 && st->folders_created == 1);
    assert(strstr(st->notice, "New folder: Backup 2026") != NULL);
    key(0x11, 0, 0x03); /* Ctrl+Shift+N */
    assert(st->naming_folder);
    type("Logs"); /* the suggested name is selected: typing replaces it */
    assert(strcmp(st->new_folder_name, "Logs") == 0);
    key(0x29, 0, 0);
    assert(!st->naming_folder);
    assert(!psre_m042_new_folder("Users") && strstr(st->notice, "already exists") != NULL);

    /* Delete asks first: Esc keeps the files, the Delete button removes them. */
    ticks += 100;
    click(L.list.x + 60, row_y(8), 1);
    assert(st->selected_count == 1);
    key(0x4C, 0, 0);
    assert(st->confirm_delete);
    render();
    key(0x29, 0, 0);
    assert(!st->confirm_delete && deletes == 0);
    key(0x4C, 0, 0);
    click_rect(&L.dialog_ok);
    assert(!st->confirm_delete && deletes == 1 && strcmp(first_deleted, "/README.TXT") == 0);
    assert(strstr(st->notice, "Deleted 1 item.") != NULL && st->delete_operations == 1);
    /* right-click on a selection keeps it; the menu has Copy and Delete */
    key(0x04, 0, 0x01); /* Ctrl+A */
    assert(st->selected_count == st->item_count);
    click(L.list.x + 60, row_y(2), 2);
    assert(st->menu_open && st->selected_count == st->item_count);
    render();
    key(0x29, 0, 0);
    fake_target = false;

    /* While the malware scan holds the drives, another drive is not opened. */
    claimed = "scan";
    assert(psre_m042_set_view(PSRE_M042_THIS_PC) && psre_m042_select(0)); /* C:, not open */
    assert(!psre_m042_open_selected() && strstr(st->notice, "malware scan") != NULL && mounted_volume == 2);
    claimed = 0;
    assert(psre_m042_set_path("/"));
    /* the open USB drive is pulled out: the explorer goes to This PC and says so */
    mounted = false;
    ++devices_gen;
    render();
    assert(st->view == PSRE_M042_THIS_PC && strstr(st->notice, "USB drive was removed") != NULL);
    mounted = true;
    mounted_volume = 2;
    ++devices_gen; /* plugged in again: This PC is read again */
    int reads_before = read_dir_calls;
    render();
    assert(st->view == PSRE_M042_THIS_PC && read_dir_calls == reads_before);
    assert(psre_m042_set_path("/"));

    /* Input only while the window has the focus; a closed window (container gone) is ignored. */
    win.focused = false;
    int r0 = renders;
    key(0x51, 0, 0);
    assert(renders == r0);
    win.focused = true;
    ++generation; /* the window closed and the container slot was reused */
    assert(!psre_m042_handle_event(&wheel) && psre_m042_render_window(win.id));
    --generation;

    /* Small window: icon-only commands, no search box, no navigation pane; nothing overlaps. */
    win.width = 520;
    win.height = 360;
    assert(psre_m042_get_layout(&L));
    assert(!L.command_labels && L.search.w == 0 && L.nav.w == 0 && L.column_type_x < L.column_size_x);
    render();
    win.width = 400; /* very narrow: the Type column goes too */
    assert(psre_m042_get_layout(&L) && L.column_type_x == L.column_size_x);
    render();
    win.width = 900;
    win.height = 560;
    psre_m042_report();
    printf("M042 File Explorer host tests: PASS (%d draws, %d text runs)\n", draws, texts);
    return 0;
}
