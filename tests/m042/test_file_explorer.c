#include <psre/m042/file_explorer.h>
#include <psre/m043/process.h>
#include <psre/m006/fs.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static char widgets[16][128];
static bool checks[16];
static uint8_t selected_row = 0;
static bool selection_valid = false;
static char cells[12][3][64];
static uint8_t table_rows;
static int staged, queued, exported, cleared;
static uint32_t qcount, qbytes;
static psre_m009_queue_entry_t qitems[16];
static psre_m007_dir_entry_t sample[10];

bool psre_m038_get_container(psre_m038_container_id_t id, psre_m038_container_info_t *out) {
    (void)id;
    *out = (psre_m038_container_info_t){.used = true};
    return true;
}

static int32_t client_w = 556, client_h = 290; /* a 560x316 window: 4px/26px of chrome */

typedef struct {
    int32_t x, y, w, h;
} rect_t;

static rect_t wrect[16], trect, prect;

bool psre_m038_get_client_size(psre_m038_container_id_t c, int32_t *cw, int32_t *ch) {
    (void)c;
    *cw = client_w;
    *ch = client_h;
    return true;
}

bool psre_m038_client_size_for_window(int32_t ww, int32_t wh, int32_t *cw, int32_t *ch) {
    *cw = ww - 4;
    *ch = wh - 26;
    return *cw > 0 && *ch > 0;
}

bool psre_m038_set_geometry(psre_m038_container_id_t c, psre_m038_widget_id_t w, int32_t x, int32_t y,
                            int32_t ww, int32_t hh) {
    (void)c;
    if (w >= 16 || x < 0 || y < 0 || x > client_w - ww || y > client_h - hh) {
        return false;
    }
    wrect[w] = (rect_t){x, y, ww, hh};
    return true;
}

bool psre_m040_set_geometry(psre_m040_control_id_t id, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (x < 0 || y < 0 || x > client_w - w || y > client_h - h) {
        return false;
    }
    if (id == 0) {
        trect = (rect_t){x, y, w, h};
    } else {
        prect = (rect_t){x, y, w, h};
    }
    return true;
}

static char header[3][16];
static uint8_t col_pct[2];

bool psre_m040_set_table_header(psre_m040_control_id_t id, uint8_t col, const char *t) {
    (void)id;
    if (col >= 3) {
        return false;
    }
    strncpy(header[col], t, 15);
    return true;
}

bool psre_m040_set_table_columns(psre_m040_control_id_t id, uint8_t a, uint8_t b) {
    (void)id;
    col_pct[0] = a;
    col_pct[1] = b;
    return true;
}

uint8_t psre_m033_ui_line_height(void) {
    return 14;
} /* the real GUI runs in large-UI mode */

psre_m038_widget_id_t psre_m038_add_textbox(psre_m038_container_id_t c, const char *t, int32_t x, int32_t y,
                                            int32_t w, int32_t h, uint16_t m) {
    (void)c;
    (void)m;
    strncpy(widgets[0], t, 127);
    wrect[0] = (rect_t){x, y, w, h};
    return 0;
}

psre_m038_widget_id_t psre_m038_add_label(psre_m038_container_id_t c, const char *t, int32_t x, int32_t y,
                                          uint32_t w) {
    (void)c;
    (void)t;
    wrect[1] = (rect_t){x, y, (int32_t)w, 16};
    return 1;
}

psre_m038_widget_id_t psre_m038_add_button(psre_m038_container_id_t c, const char *t, int32_t x, int32_t y,
                                           int32_t w, int32_t h, psre_m038_action_t a, void *ctx) {
    (void)c;
    (void)t;
    (void)a;
    (void)ctx;
    static uint8_t id = 3;
    uint8_t n = id++;
    wrect[n] = (rect_t){x, y, w, h};
    return n;
}

psre_m038_widget_id_t psre_m038_add_checkbox(psre_m038_container_id_t c, const char *t, int32_t x, int32_t y,
                                             uint32_t w, bool checked) {
    (void)c;
    (void)t;
    wrect[2] = (rect_t){x, y, (int32_t)w, 20};
    checks[2] = checked;
    return 2;
}

bool psre_m038_set_text(psre_m038_container_id_t c, psre_m038_widget_id_t id, const char *t) {
    (void)c;
    if (id >= 16) {
        return false;
    }
    strncpy(widgets[id], t, 127);
    return true;
}

bool psre_m038_get_text(psre_m038_container_id_t c, psre_m038_widget_id_t id, char *out, uint32_t cap) {
    (void)c;
    if (id >= 16 || !cap) {
        return false;
    }
    strncpy(out, widgets[id], cap - 1);
    out[cap - 1] = 0;
    return true;
}

bool psre_m038_set_checked(psre_m038_container_id_t c, psre_m038_widget_id_t id, bool v) {
    (void)c;
    checks[id] = v;
    return true;
}

bool psre_m038_is_checked(psre_m038_container_id_t c, psre_m038_widget_id_t id, bool *out) {
    (void)c;
    *out = checks[id];
    return true;
}

bool psre_m038_set_enabled(psre_m038_container_id_t c, psre_m038_widget_id_t id, bool enabled) {
    (void)c;
    (void)id;
    (void)enabled;
    return true;
}

psre_m040_control_id_t psre_m040_create(psre_m038_container_id_t c, psre_m040_type_t t, const char *title,
                                        int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)c;
    (void)t;
    (void)title;
    static uint8_t id = 0;
    uint8_t n = id++;
    if (n == 0) {
        trect = (rect_t){x, y, w, h};
    } else {
        prect = (rect_t){x, y, w, h};
    }
    return n;
}

bool psre_m040_set_range(psre_m040_control_id_t id, int32_t a, int32_t b) {
    (void)id;
    (void)a;
    (void)b;
    return true;
}

bool psre_m040_set_value(psre_m040_control_id_t id, int32_t v) {
    (void)id;
    (void)v;
    return true;
}

bool psre_m040_clear_table(psre_m040_control_id_t id) {
    (void)id;
    table_rows = 0;
    memset(cells, 0, sizeof(cells));
    return true;
}

bool psre_m040_set_table_cell(psre_m040_control_id_t id, uint8_t r, uint8_t c, const char *s) {
    (void)id;
    strncpy(cells[r][c], s, 63);
    if (table_rows <= r) {
        table_rows = r + 1;
    }
    return true;
}

bool psre_m040_get_table_selection(psre_m040_control_id_t id, uint8_t *r) {
    (void)id;
    if (!selection_valid) {
        return false;
    }
    selection_valid = false;
    *r = selected_row;
    return true;
}

bool psre_m040_render_container(psre_m038_container_id_t id) {
    (void)id;
    return true;
}

bool psre_fat32_is_mounted(void) {
    return true;
}

bool psre_m007_read_dir(const char *path, psre_m007_dir_entry_t *e, uint32_t cap, uint32_t *count,
                        uint32_t *total) {
    if (strcmp(path, "/") && strcmp(path, "/DOCS")) {
        return false;
    }
    uint32_t n = strcmp(path, "/DOCS") ? 10u : 2u;
    *count = n < cap ? n : cap;
    *total = n;
    for (uint32_t i = 0; i < *count; ++i) {
        e[i] = sample[i];
    }
    return true;
}

bool psre_m043_start_stage(const char *p) {
    assert(strcmp(p, "/TEST.TXT") == 0);
    ++staged;
    return true;
}

bool psre_m009_queue_add(const char *p) {
    assert(strcmp(p, "/TEST.TXT") == 0);
    ++queued;
    qitems[0] = (psre_m009_queue_entry_t){.size = 123, .crc32 = 0xAABBCCDD};
    strcpy(qitems[0].path, p);
    qcount = 1;
    qbytes = 123;
    return true;
}

bool psre_m009_queue_get_info(uint32_t *c, uint32_t *b) {
    *c = qcount;
    *b = qbytes;
    return true;
}

bool psre_m009_queue_get_entry(uint32_t i, psre_m009_queue_entry_t *out) {
    if (i >= qcount) {
        return false;
    }
    *out = qitems[i];
    return true;
}

bool psre_m009_queue_export(void) {
    ++exported;
    return qcount != 0;
}

void psre_m009_queue_clear(void) {
    ++cleared;
    qcount = qbytes = 0;
}

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

int main(void) {
    strcpy(sample[0].name, "DOCS");
    sample[0].attributes = 0x10;
    strcpy(sample[1].name, "TEST.TXT");
    sample[1].size = 123;
    sample[1].attributes = 0x20;
    for (unsigned i = 2; i < 10; ++i) {
        snprintf(sample[i].name, sizeof(sample[i].name), "F%02u.BIN", i);
        sample[i].size = i * 10;
        sample[i].attributes = 0x20;
    }
    assert(psre_m042_initialize(0));
    const psre_m042_status_t *st = psre_m042_get_status();
    assert(st->initialized && st->directory_total == 10);
    assert(st->page_rows == 6 && table_rows == st->page_rows); /* rows follow the window height */
    assert(strcmp(widgets[1], "Directory loaded: 10 entries cached / 10 total") ==
           0); /* was cut after "Directory loaded:" */
    assert(strcmp(header[0], "NAME") == 0 && strcmp(header[1], "TYPE") == 0 &&
           strcmp(header[2], "SIZE") == 0);
    assert(col_pct[0] == 55 && col_pct[1] == 20);
    assert(strcmp(cells[0][0], "DOCS") == 0 && strcmp(cells[1][0], "TEST.TXT") == 0);
    selected_row = 1;
    selection_valid = true;
    psre_input_event_t mouse = {.type = PSRE_INPUT_MOUSE_BUTTON_DOWN};
    (void)psre_m042_handle_event(&mouse);
    assert(st->selected_valid && !st->selected_checked);
    checks[2] = true;
    psre_input_event_t key = {.type = PSRE_INPUT_KEY_DOWN};
    (void)psre_m042_handle_event(&key);
    assert(psre_m042_stage_selected() && staged == 1);
    assert(psre_m042_queue_selected() && queued == 1);
    assert(st->queue_count == 1 && st->queue_bytes == 123);
    assert(psre_m042_set_view(PSRE_M042_QUEUE));
    assert(strcmp(cells[0][0], "/TEST.TXT") == 0);
    assert(psre_m042_set_view(PSRE_M042_FILES));
    selected_row = 0;
    selection_valid = true;
    (void)psre_m042_handle_event(&mouse);
    assert(psre_m042_open_selected());
    assert(strcmp(widgets[0], "/DOCS") == 0);
    assert(psre_m042_set_path("/"));
    assert(st->directory_total == 10);
    /* ---- responsive layout: everything inside the client area, nothing overlapping ---------------- */
    static const int32_t sizes[5][2] = {{556, 290}, {956, 430}, {700, 380}, {556, 560}, {556, 330}};
    for (unsigned pass = 0; pass < 5; ++pass) {
        client_w = sizes[pass][0];
        client_h = sizes[pass][1];
        assert(psre_m042_relayout());
        rect_t all[15];
        for (unsigned i = 0; i < 13; ++i) {
            all[i] = wrect[i];
        }
        all[13] = trect;
        all[14] = prect;
        for (unsigned i = 0; i < 15; ++i) {
            assert(all[i].w > 0 && all[i].h > 0 && all[i].x >= 0 && all[i].y >= 0);
            assert(all[i].x + all[i].w <= client_w && all[i].y + all[i].h <= client_h);
            for (unsigned j = i + 1; j < 15; ++j) {
                assert(all[i].x + all[i].w <= all[j].x || all[j].x + all[j].w <= all[i].x ||
                       all[i].y + all[i].h <= all[j].y || all[j].y + all[j].h <= all[i].y);
            }
        }
        assert(st->page_rows >= 1 && st->page_rows <= PSRE_M042_MAX_PAGE_ROWS);
        assert(wrect[1].h >= 2 * 14);            /* status label: two lines of text */
        assert(prect.h >= 34 && prect.w >= 190); /* progress: title + bar, "Queue RAM (128 KiB)" fits */
        static const int tw[10] = {17, 62, 35, 35, 44, 35, 44, 44, 53, 53}; /* caption widths in px */
        for (unsigned i = 0; i < 10; ++i) {
            assert(wrect[3 + i].w >= tw[i] + 12);
        }
    }
    assert(psre_m042_relayout());
    /* a taller window shows more rows, but never more than M040 can hold */
    client_w = 556;
    client_h = 290;
    assert(psre_m042_relayout());
    uint8_t rows_small = st->page_rows;
    client_h = 560;
    assert(psre_m042_relayout());
    assert(st->page_rows > rows_small && st->page_rows == PSRE_M042_MAX_PAGE_ROWS);
    /* the first visible entry stays visible when the page size changes */
    client_h = 290;
    assert(psre_m042_relayout());
    assert(st->page * st->page_rows < 10u);
    /* window size follows the screen: monotonic in width, inside the screen, above the taskbar */
    {
        static const uint32_t scr[][2] = {{640, 480},  {800, 600},  {1024, 768},  {1280, 720},
                                          {1366, 768}, {1600, 900}, {1920, 1080}, {2560, 1440}};
        int32_t pw = 0, ph = 0, lastw = 0;
        for (unsigned i = 0; i < sizeof(scr) / sizeof(scr[0]); ++i) {
            assert(psre_m042_preferred_window_size(scr[i][0], scr[i][1], (int32_t)scr[i][1] - 50, &pw, &ph));
            assert(pw <= (int32_t)scr[i][0] - 40 && ph <= (int32_t)scr[i][1] - 50 && ph >= 64 && pw >= 560 &&
                   pw >= lastw);
            lastw = pw;
        }
        assert(pw == 960);
        assert(psre_m042_preferred_window_size(1024, 768, 718, &pw, &ph) && pw == 563);
        assert(!psre_m042_preferred_window_size(0, 0, 0, &pw, &ph));
    }
    puts("M042 File Explorer tests: PASS");
    return 0;
}
