#include <psre/m042/file_explorer.h>
#include <psre/m043/process.h>
#include <psre/m033/font.h>
#include <psre/m006/fs.h>
#include <psre/serial.h>
#include <stddef.h>

enum {
    ACT_UP = 0,
    ACT_REFRESH,
    ACT_PREV,
    ACT_NEXT,
    ACT_VIEW,
    ACT_OPEN,
    ACT_STAGE,
    ACT_QUEUE_ADD,
    ACT_QUEUE_EXPORT,
    ACT_QUEUE_CLEAR
};

static psre_m042_status_t state;
static psre_m038_widget_id_t path_widget, status_widget, select_widget;
static psre_m038_widget_id_t buttons[10];
static psre_m040_control_id_t table_id, progress_id;
static psre_m007_dir_entry_t directory[PSRE_M007_MAX_DIRECTORY_ENTRIES];
static char current_path[PSRE_FS_MAX_PATH];

static uint32_t rows_per_page(void) {
    return state.page_rows ? state.page_rows : PSRE_M042_PAGE_SIZE;
}

static const char *button_names[10] = {"Up",   "Refresh", "Prev",  "Next",   "Queue",
                                       "Open", "Stage",   "Add Q", "Export", "ClearQ"};

static void cp(char *d, const char *s, uint32_t cap) {
    uint32_t i = 0;
    if (!d || !cap) {
        return;
    }
    while (s && s[i] && i + 1u < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static void dec(uint32_t v, char out[12]) {
    char t[11];
    uint8_t n = 0;
    do {
        t[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v && n < 10);
    uint8_t j = 0;
    while (n) {
        out[j++] = t[--n];
    }
    out[j] = 0;
}

static void set_status(const char *s) {
    if (state.initialized) {
        (void)psre_m038_set_text(state.container, status_widget, s);
    }
}

static bool read_path(char out[PSRE_FS_MAX_PATH]) {
    if (!psre_m038_get_text(state.container, path_widget, out, PSRE_FS_MAX_PATH)) {
        return false;
    }
    if (!out[0]) {
        cp(out, "/", PSRE_FS_MAX_PATH);
    }
    return true;
}

static void refresh_progress(void) {
    (void)psre_m009_queue_get_info(&state.queue_count, &state.queue_bytes);
    (void)psre_m040_set_range(progress_id, 0, 131072);
    (void)psre_m040_set_value(progress_id, (int32_t)state.queue_bytes);
}

static void clear_table(void) {
    (void)psre_m040_clear_table(table_id);
}

static void set_row(uint8_t row, const char *a, const char *b, const char *c) {
    (void)psre_m040_set_table_cell(table_id, row, 0, a);
    (void)psre_m040_set_table_cell(table_id, row, 1, b);
    (void)psre_m040_set_table_cell(table_id, row, 2, c);
}

static void update_selection(void) {
    state.selected_valid = false;
    state.selected_checked = false;
    (void)psre_m038_set_checked(state.container, select_widget, false);
}

bool psre_m042_refresh(void) {
    if (!state.initialized) {
        return false;
    }
    char path[PSRE_FS_MAX_PATH];
    if (!read_path(path)) {
        ++state.errors;
        set_status("Invalid path textbox.");
        return false;
    }
    cp(current_path, path, sizeof(current_path));
    update_selection();
    clear_table();
    state.mounted = psre_fat32_is_mounted();
    if (state.view == PSRE_M042_FILES) {
        uint32_t count = 0, total = 0;
        if (!psre_m007_read_dir(current_path, directory, PSRE_M007_MAX_DIRECTORY_ENTRIES, &count, &total)) {
            state.directory_count = state.directory_total = 0;
            ++state.errors;
            set_status("Directory read failed. Check FAT32 mount and path.");
            return false;
        }
        state.directory_count = count;
        state.directory_total = total;
        uint32_t start = (uint32_t)state.page * rows_per_page();
        for (uint8_t row = 0; row < rows_per_page(); ++row) {
            uint32_t index = start + row;
            if (index >= count) {
                break;
            }
            psre_m007_dir_entry_t *e = &directory[index];
            char size[12];
            dec(e->size, size);
            set_row(row, e->name, (e->attributes & 0x10u) ? "DIR" : "FILE", size);
        }
        char msg[96], n[12], t[12];
        dec(total, n);
        dec(count, t);
        cp(msg, "Directory loaded: ", sizeof(msg));
        uint32_t pos = 18;
        for (uint32_t i = 0; t[i] && pos + 1 < sizeof(msg); ++i) {
            msg[pos++] = t[i]; /* strlen("Directory loaded: ") */
        }
        const char suffix[] = " entries cached / ";
        for (uint32_t i = 0; suffix[i] && pos + 1 < sizeof(msg); ++i) {
            msg[pos++] = suffix[i];
        }
        for (uint32_t i = 0; n[i] && pos + 1 < sizeof(msg); ++i) {
            msg[pos++] = n[i];
        }
        const char end[] = " total";
        for (uint32_t i = 0; end[i] && pos + 1 < sizeof(msg); ++i) {
            msg[pos++] = end[i];
        }
        msg[pos] = 0;
        set_status(msg);
    } else {
        uint32_t count = 0, used = 0;
        if (!psre_m009_queue_get_info(&count, &used)) {
            ++state.errors;
            return false;
        }
        state.queue_count = count;
        state.queue_bytes = used;
        uint32_t start = (uint32_t)state.page * rows_per_page();
        for (uint8_t row = 0; row < rows_per_page(); ++row) {
            psre_m009_queue_entry_t item;
            if (start + row >= count) {
                break;
            }
            if (!psre_m009_queue_get_entry(start + row, &item)) {
                continue;
            }
            char size[12];
            dec(item.size, size);
            set_row(row, item.path, "QUEUED", size);
        }
        char msg[96], a[12], b[12];
        dec(count, a);
        dec(used, b);
        cp(msg, "Recovery queue: ", sizeof(msg));
        uint32_t pos = 16;
        for (uint32_t i = 0; a[i] && pos + 1 < sizeof(msg); ++i) {
            msg[pos++] = a[i];
        }
        const char mid[] = " files / ";
        for (uint32_t i = 0; mid[i] && pos + 1 < sizeof(msg); ++i) {
            msg[pos++] = mid[i];
        }
        for (uint32_t i = 0; b[i] && pos + 1 < sizeof(msg); ++i) {
            msg[pos++] = b[i];
        }
        const char end[] = " bytes";
        for (uint32_t i = 0; end[i] && pos + 1 < sizeof(msg); ++i) {
            msg[pos++] = end[i];
        }
        msg[pos] = 0;
        set_status(msg);
    }
    refresh_progress();
    ++state.refreshes;
    (void)psre_m040_render_container(state.container);
    return true;
}

bool psre_m042_set_path(const char *path) {
    if (!state.initialized || !path || !*path) {
        return false;
    }
    uint32_t n = 0;
    while (path[n] && n < PSRE_M038_TEXT_CAPACITY) {
        ++n;
    }
    if (n >= PSRE_M038_TEXT_CAPACITY) {
        return false;
    }
    if (!psre_m038_set_text(state.container, path_widget, path)) {
        return false;
    }
    state.page = 0;
    return psre_m042_refresh();
}

bool psre_m042_set_view(psre_m042_view_t view) {
    if (!state.initialized || view > PSRE_M042_QUEUE) {
        return false;
    }
    state.view = view;
    state.page = 0;
    (void)psre_m038_set_enabled(state.container, select_widget, view == PSRE_M042_FILES);
    return psre_m042_refresh();
}

static bool selected_file(psre_m007_dir_entry_t **entry) {
    if (!state.selected_valid || state.view != PSRE_M042_FILES ||
        state.selected_index >= state.directory_count) {
        return false;
    }
    psre_m007_dir_entry_t *e = &directory[state.selected_index];
    if (e->attributes & 0x10u) {
        return false;
    }
    if (entry) {
        *entry = e;
    }
    return true;
}

static bool selected_path(char out[PSRE_FS_MAX_PATH]) {
    psre_m007_dir_entry_t *e;
    if (!selected_file(&e)) {
        return false;
    }
    uint32_t n = 0;
    while (current_path[n] && n < PSRE_FS_MAX_PATH - 1u) {
        out[n] = current_path[n];
        ++n;
    }
    if (n > 1 && out[n - 1] != '/') {
        out[n++] = '/';
    }
    uint32_t j = 0;
    while (e->name[j] && n + 1u < PSRE_FS_MAX_PATH) {
        out[n++] = e->name[j++];
    }
    out[n] = 0;
    return true;
}

bool psre_m042_open_selected(void) {
    if (!state.initialized || state.view != PSRE_M042_FILES || !state.selected_valid) {
        return false;
    }
    psre_m007_dir_entry_t *e = &directory[state.selected_index];
    if (!(e->attributes & 0x10u)) {
        set_status("Selected entry is a file; use Stage RAM or Queue Add.");
        return false;
    }
    char next[PSRE_FS_MAX_PATH];
    uint32_t n = 0;
    while (current_path[n] && n < PSRE_FS_MAX_PATH - 1u) {
        next[n] = current_path[n];
        ++n;
    }
    if (n > 1 && next[n - 1] != '/') {
        next[n++] = '/';
    }
    uint32_t j = 0;
    while (e->name[j] && n + 1u < PSRE_FS_MAX_PATH) {
        next[n++] = e->name[j++];
    }
    next[n] = 0;
    return psre_m042_set_path(next);
}

bool psre_m042_stage_selected(void) {
    char path[PSRE_FS_MAX_PATH];
    if (!state.initialized || !state.selected_checked || !selected_path(path)) {
        set_status("Select a file row and tick Select highlighted file.");
        return false;
    }
    bool ok = psre_m043_start_stage(path);
    if (ok) {
        ++state.stage_operations;
        set_status("M043 staging job started; use m035-poll to advance.");
    } else {
        ++state.errors;
        set_status("Staging job could not start; see serial diagnostics.");
    }
    return ok;
}

bool psre_m042_queue_selected(void) {
    char path[PSRE_FS_MAX_PATH];
    if (!state.initialized || !state.selected_checked || !selected_path(path)) {
        set_status("Select a file row and tick Select highlighted file.");
        return false;
    }
    bool ok = psre_m009_queue_add(path);
    if (ok) {
        ++state.queue_operations;
    } else {
        ++state.errors;
    }
    refresh_progress();
    (void)psre_m042_refresh();
    set_status(ok ? "File added to recovery queue." : "Queue add failed; see serial diagnostics.");
    return ok;
}

static void action(psre_m038_container_id_t c, psre_m038_widget_id_t w, void *ctx) {
    (void)c;
    (void)w;
    uintptr_t a = (uintptr_t)ctx;
    switch (a) {
        case ACT_UP: {
            char path[PSRE_FS_MAX_PATH];
            if (!read_path(path)) {
                cp(path, current_path, sizeof(path));
            }
            uint32_t n = 0;
            while (path[n]) {
                ++n;
            }
            while (n > 1 && path[n - 1] != '/') {
                --n;
            }
            if (n > 1) {
                --n;
            }
            path[n] = 0;
            (void)psre_m042_set_path(path);
            break;
        }
        case ACT_REFRESH:
            (void)psre_m042_refresh();
            break;
        case ACT_PREV:
            if (state.page) {
                --state.page;
                (void)psre_m042_refresh();
            }
            break;
        case ACT_NEXT: {
            uint32_t total = state.view == PSRE_M042_FILES ? state.directory_total : state.queue_count;
            if (state.view == PSRE_M042_FILES && total > state.directory_count) {
                total = state.directory_count;
            }
            uint32_t pages = (total + rows_per_page() - 1u) / rows_per_page();
            if ((uint32_t)(state.page + 1u) < pages) {
                ++state.page;
                (void)psre_m042_refresh();
            }
            break;
        }
        case ACT_VIEW:
            (void)psre_m042_set_view(state.view == PSRE_M042_FILES ? PSRE_M042_QUEUE : PSRE_M042_FILES);
            break;
        case ACT_OPEN:
            (void)psre_m042_open_selected();
            break;
        case ACT_STAGE:
            (void)psre_m042_stage_selected();
            break;
        case ACT_QUEUE_ADD:
            (void)psre_m042_queue_selected();
            break;
        case ACT_QUEUE_EXPORT:
            if (psre_m009_queue_export()) {
                set_status("Queue export sent over serial HEX.");
            } else {
                set_status("Queue export failed or queue is empty.");
            }
            break;
        case ACT_QUEUE_CLEAR:
            psre_m009_queue_clear();
            (void)psre_m042_refresh();
            set_status("Recovery queue cleared.");
            break;
        default:
            break;
    }
}

/* ---- Responsive layout ---------------------------------------------------------------------------
   All positions derive from the client area the window really has (see psre_m038_get_client_size), so the
   same code serves a 640x480 VM and a 1920x1080 or 2560x1440 physical PC. Wider windows get roomier margins,
   spacing and buttons; taller windows show more table rows (up to the 12 M040 can hold) and page by that many
   rows. The 8x8 bitmap font has a fixed advance, so text does not grow; the widgets around it do. */
#define M042_PROGRESS_W 190 /* "Queue RAM (128 KiB)" = 19 chars = 171px plus the box's 4px insets */
#define M042_PROGRESS_H 34  /* 12px title + 12px bar + padding: the bar is drawn 20px below the top */
#define M042_CHECK_H    20
#define M042_TABLE_ROW  18 /* M040 table row pitch, header row included */

typedef struct {
    int32_t margin, gap, bh, usable;
    int32_t path_w, top_x[4], top_w[4];
    int32_t y_actions, act_cols, act_rows, act_w;
    int32_t y_select, select_w, stacked, prog_x, prog_y, prog_w;
    int32_t y_table, rows, table_h, y_status, status_h, content_h;
} layout_t;

static void layout_for(int32_t cw, int32_t rows, layout_t *L) {
    int32_t margin = 8, gap = 4, bh = 22, extra = 0;
    if (cw >= 900) {
        margin = 16;
        gap = 10;
        bh = 32;
        extra = 14;
    } else if (cw >= 700) {
        margin = 14;
        gap = 8;
        bh = 28;
        extra = 8;
    } else if (cw >= 480) {
        margin = 10;
        gap = 6;
        bh = 24;
    }
    static const int32_t base_top[4] = {50, 82, 58,
                                        58}; /* Up, Refresh, Prev, Next: caption + >=8px padding each side */
    int32_t usable = cw - 2 * margin;
    if (usable < 24) {
        usable = 24;
    }
    int32_t sum = 0;
    for (int i = 0; i < 4; ++i) {
        L->top_w[i] = base_top[i] + extra;
        sum += L->top_w[i];
    }
    int32_t path_w = usable - sum - 4 * gap;
    if (path_w < 24) {
        path_w = 24;
    }
    int32_t x = margin + path_w + gap;
    for (int i = 0; i < 4; ++i) {
        L->top_x[i] = x;
        x += L->top_w[i] + gap;
    }
    int32_t act_cols =
        (usable >= 6 * 72 + 5 * gap) ? 6 : 3; /* 6 action buttons: one row if each can stay >=72px wide */
    int32_t act_rows = (6 + act_cols - 1) / act_cols;
    int32_t y_actions = margin + bh + gap;
    int32_t y_select = y_actions + act_rows * bh + (act_rows - 1) * gap + gap;
    int32_t stacked =
        usable < M042_PROGRESS_W + gap + 250; /* checkbox needs ~230px next to the progress box */
    int32_t row_h = stacked ? M042_CHECK_H + gap + M042_PROGRESS_H : M042_PROGRESS_H;
    int32_t y_table = y_select + row_h + gap;
    int32_t table_h = M042_TABLE_ROW + rows * M042_TABLE_ROW + 2;
    int32_t y_status = y_table + table_h + gap;
    int32_t status_h =
        2 * (int32_t)psre_m033_ui_line_height() + 2; /* long messages wrap onto a second line */
    if (status_h < 16) {
        status_h = 16;
    }
    L->margin = margin;
    L->gap = gap;
    L->bh = bh;
    L->usable = usable;
    L->path_w = path_w;
    L->y_actions = y_actions;
    L->act_cols = act_cols;
    L->act_rows = act_rows;
    L->act_w = (usable - (act_cols - 1) * gap) / act_cols;
    L->y_select = y_select;
    L->stacked = stacked;
    L->select_w = stacked ? usable : usable - M042_PROGRESS_W - gap;
    L->prog_w = stacked ? usable : M042_PROGRESS_W;
    L->prog_x = stacked ? margin : margin + usable - M042_PROGRESS_W;
    L->prog_y = stacked ? y_select + M042_CHECK_H + gap : y_select;
    L->y_table = y_table;
    L->rows = rows;
    L->table_h = table_h;
    L->y_status = y_status;
    L->status_h = status_h;
    L->content_h = y_status + status_h + margin;
}

/* Show as many table rows as the window height allows (1..PSRE_M040_MAX_ITEMS). */
static void compute_layout(int32_t cw, int32_t ch, layout_t *L) {
    for (int32_t rows = (int32_t)PSRE_M042_MAX_PAGE_ROWS; rows >= 1; --rows) {
        layout_for(cw, rows, L);
        if (L->content_h <= ch) {
            return;
        }
    }
}

static void action_pos(const layout_t *L, uint8_t i, int32_t *x, int32_t *y, int32_t *w, int32_t *h) {
    if (i < 4) {
        *x = L->top_x[i];
        *y = L->margin;
        *w = L->top_w[i];
        *h = L->bh;
        return;
    }
    int32_t k = (int32_t)i - 4;
    *x = L->margin + (k % L->act_cols) * (L->act_w + L->gap);
    *y = L->y_actions + (k / L->act_cols) * (L->bh + L->gap);
    *w = L->act_w;
    *h = L->bh;
}

bool psre_m042_preferred_window_size(uint32_t screen_w, uint32_t screen_h, int32_t avail_h, int32_t *w,
                                     int32_t *h) {
    if (!w || !h || screen_w < 100u || screen_h < 100u) {
        return false;
    }
    /* ~55% of the screen width, but never below 560px (when it fits) or above 960px. */
    int32_t ww = (int32_t)(screen_w * 55u / 100u);
    if (ww < 560) {
        ww = 560;
    }
    if (ww > 960) {
        ww = 960;
    }
    if (ww > (int32_t)screen_w - 40) {
        ww = (int32_t)screen_w - 40;
    }
    if (ww < 96) {
        ww = 96;
    }
    int32_t cw, ch;
    if (!psre_m038_client_size_for_window(ww, 1000, &cw, &ch)) {
        return false;
    }
    int32_t chrome = 1000 - ch; /* title bar + borders */
    int32_t rows = screen_h >= 900u ? 12 : screen_h >= 720u ? 10 : screen_h >= 600u ? 8 : 6;
    layout_t L;
    for (;;) {
        layout_for(cw, rows, &L);
        if (L.content_h + chrome <= avail_h || rows <= 1) {
            break; /* shrink the table until the window fits above the taskbar */
        }
        --rows;
    }
    int32_t wh = L.content_h + chrome;
    if (wh > avail_h) {
        wh = avail_h;
    }
    if (wh < 64) {
        wh = 64;
    }
    *w = ww;
    *h = wh;
    return true;
}

bool psre_m042_relayout(void) {
    if (!state.initialized) {
        return false;
    }
    int32_t cw, ch;
    layout_t L;
    bool ok = true;
    if (!psre_m038_get_client_size(state.container, &cw, &ch)) {
        return false;
    }
    compute_layout(cw, ch, &L);
    ok = psre_m038_set_geometry(state.container, path_widget, L.margin, L.margin, L.path_w, L.bh) && ok;
    for (uint8_t i = 0; i < 10; ++i) {
        int32_t x, y, bw, bh;
        action_pos(&L, i, &x, &y, &bw, &bh);
        ok = psre_m038_set_geometry(state.container, buttons[i], x, y, bw, bh) && ok;
    }
    ok = psre_m038_set_geometry(state.container, select_widget, L.margin,
                                L.stacked ? L.y_select : L.y_select + (M042_PROGRESS_H - M042_CHECK_H) / 2,
                                L.select_w, M042_CHECK_H) &&
         ok;
    ok = psre_m040_set_geometry(progress_id, L.prog_x, L.prog_y, L.prog_w, M042_PROGRESS_H) && ok;
    ok = psre_m040_set_geometry(table_id, L.margin, L.y_table, L.usable, L.table_h) && ok;
    ok = psre_m038_set_geometry(state.container, status_widget, L.margin, L.y_status, L.usable, L.status_h) &&
         ok;
    /* keep the first visible entry on screen when the number of rows per page changes */
    uint32_t old_rows = rows_per_page();
    state.page = (uint8_t)(((uint32_t)state.page * old_rows) / (uint32_t)L.rows);
    state.page_rows = (uint8_t)L.rows;
    if (psre_fat32_is_mounted()) {
        ok = psre_m042_refresh() && ok;
    }
    return ok;
}

bool psre_m042_initialize(psre_m038_container_id_t container) {
    psre_m038_container_info_t ci;
    if (!psre_m038_get_container(container, &ci) || !ci.used) {
        return false;
    }
    int32_t cw, ch;
    layout_t L;
    if (!psre_m038_get_client_size(container, &cw, &ch)) {
        return false;
    }
    compute_layout(cw, ch, &L);
    state =
        (psre_m042_status_t){.container = container, .view = PSRE_M042_FILES, .page_rows = (uint8_t)L.rows};
    table_id = psre_m040_create(container, PSRE_M040_TABLE, "NAME                 TYPE       SIZE", L.margin,
                                L.y_table, L.usable, L.table_h);
    progress_id = psre_m040_create(container, PSRE_M040_PROGRESS, "Queue RAM (128 KiB)", L.prog_x, L.prog_y,
                                   L.prog_w, M042_PROGRESS_H);
    if (table_id == PSRE_M040_INVALID_CONTROL || progress_id == PSRE_M040_INVALID_CONTROL) {
        return false;
    }
    state.table = table_id;
    state.progress = progress_id;
    (void)psre_m040_set_range(progress_id, 0, 131072);
    (void)psre_m040_set_value(progress_id, 0);
    (void)psre_m040_set_value(table_id, -1);
    /* headers are drawn per column so they line up with the cells below; the file name column gets the most
     * room */
    (void)psre_m040_set_table_header(table_id, 0, "NAME");
    (void)psre_m040_set_table_header(table_id, 1, "TYPE");
    (void)psre_m040_set_table_header(table_id, 2, "SIZE");
    (void)psre_m040_set_table_columns(table_id, 55, 20);
    path_widget = psre_m038_add_textbox(container, "/", L.margin, L.margin, L.path_w, L.bh,
                                        PSRE_M038_TEXT_CAPACITY - 1u);
    if (path_widget == PSRE_M038_INVALID_WIDGET) {
        return false;
    }
    select_widget =
        psre_m038_add_checkbox(container, "Select highlighted file", L.margin,
                               L.stacked ? L.y_select : L.y_select + (M042_PROGRESS_H - M042_CHECK_H) / 2,
                               (uint32_t)L.select_w, false);
    if (select_widget == PSRE_M038_INVALID_WIDGET) {
        return false;
    }
    status_widget = psre_m038_add_label(container, "Initializing FAT32 Explorer...", L.margin, L.y_status,
                                        (uint32_t)L.usable);
    if (status_widget == PSRE_M038_INVALID_WIDGET) {
        return false;
    }
    (void)psre_m038_set_geometry(container, status_widget, L.margin, L.y_status, L.usable,
                                 L.status_h); /* two lines tall */
    for (uint8_t i = 0; i < 10; ++i) {
        int32_t bx, by, bw, bh;
        action_pos(&L, i, &bx, &by, &bw, &bh);
        buttons[i] =
            psre_m038_add_button(container, button_names[i], bx, by, bw, bh, action, (void *)(uintptr_t)i);
        if (buttons[i] == PSRE_M038_INVALID_WIDGET) {
            return false;
        }
    }
    state.initialized = true;
    state.mounted = psre_fat32_is_mounted();
    cp(current_path, "/", sizeof(current_path));
    (void)psre_m038_set_text(container, path_widget, current_path);
    serial_write("[M042] GUI File Explorer initialized.\n");
    if (!state.mounted) {
        set_status("FAT32 not mounted. Use M041 Mount Volume or mount from CLI.");
        return true;
    }
    return psre_m042_refresh();
}

bool psre_m042_handle_event(const psre_input_event_t *event) {
    if (!state.initialized || !event) {
        return false;
    }
    if (event->type == PSRE_INPUT_MOUSE_BUTTON_DOWN) {
        uint8_t row;
        if (psre_m040_get_table_selection(table_id, &row)) {
            state.selected_index = (uint8_t)((uint32_t)state.page * rows_per_page() + row);
            state.selected_valid = (state.view == PSRE_M042_FILES)
                                       ? state.selected_index < state.directory_count
                                       : state.selected_index < state.queue_count;
            state.selected_checked = false;
            (void)psre_m038_set_checked(state.container, select_widget, false);
        }
    }
    bool checked = false;
    if (psre_m038_is_checked(state.container, select_widget, &checked)) {
        state.selected_checked = checked;
    }
    return false;
}

const psre_m042_status_t *psre_m042_get_status(void) {
    return &state;
}

static void num(uint32_t v) {
    char b[12];
    dec(v, b);
    serial_write(b);
}

void psre_m042_report(void) {
    serial_write("[M042] initialized=");
    serial_write(state.initialized ? "yes" : "no");
    serial_write(" view=");
    serial_write(state.view == PSRE_M042_FILES ? "FILES" : "QUEUE");
    serial_write(" entries=");
    num(state.directory_total);
    serial_write(" queue_files=");
    num(state.queue_count);
    serial_write(" queue_bytes=");
    num(state.queue_bytes);
    serial_write("\n");
}
