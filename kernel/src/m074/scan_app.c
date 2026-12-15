/* M074 - "Malware Scan" window (see psre/m074/scan_app.h). */
#include <psre/m074/scan_app.h>
#include <psre/m073/scan.h>
#include <psre/m073/sigdb.h>
#include <psre/m073/hash.h>
#include <psre/m006/fs.h>
#include <psre/m003/pit.h>
#include <psre/m032/graphics.h>
#include <psre/m033/font.h>
#include <psre/m050/event_loop.h>
#include <psre/serial.h>

#define RGB(r, g, b) ((psre_m032_color_t){(r), (g), (b)})
#define C_WINDOW     RGB(255, 255, 255)
#define C_CHROME     RGB(243, 243, 243)
#define C_LINE       RGB(229, 229, 229)
#define C_BORDER     RGB(204, 204, 204)
#define C_TEXT       RGB(28, 28, 28)
#define C_TEXT_2     RGB(96, 96, 96)
#define C_DISABLED   RGB(165, 165, 165)
#define C_ACCENT     RGB(0, 103, 192)
#define C_SELECT     RGB(204, 232, 255)
#define C_HOVER      RGB(229, 243, 255)
#define C_HIGH       RGB(196, 43, 28)
#define C_MEDIUM     RGB(214, 120, 0)
#define C_LOW        RGB(176, 150, 0)
#define C_INFO       RGB(110, 110, 110)
#define C_OK         RGB(16, 124, 16)

#define CLIENT_LEFT 2
#define CLIENT_TOP  24
#define CHAR_W      9

#define KEY_ENTER     0x28u
#define KEY_ESC       0x29u
#define KEY_BACKSPACE 0x2Au
#define KEY_HOME      0x4Au
#define KEY_PGUP      0x4Bu
#define KEY_END       0x4Du
#define KEY_PGDN      0x4Eu
#define KEY_DOWN      0x51u
#define KEY_UP        0x52u

typedef struct {
    int32_t x, y, w, h;
} box_t;

typedef struct {
    int32_t cw, ch, lh, row;
    bool compact; /* small window: one-line header, two-line details */
    box_t header, buttons[4], all_drives, folder_label, folder, progress, counters, current;
    box_t list, list_header, details, show_all, footer;
    int32_t col_sev, col_det, col_loc;
} layout_t;

static psre_m074_status_t state;
static uint32_t container_generation;
static int32_t ox, oy;
static uint16_t visible[PSRE_SCAN_MAX_FINDINGS];
static uint32_t visible_total;
static bool task_registered;
static uint32_t last_findings;
static psre_scan_state_t last_state;

static const char *button_names[4] = {"Quick scan", "Full scan", "Scan folder", "Stop"};

/* ---- helpers -------------------------------------------------------------- */

static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s && s[n]) {
        ++n;
    }
    return n;
}

static void scopy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    for (; s && s[i] && i + 1u < cap; ++i) {
        d[i] = s[i];
    }
    d[i] = 0;
}

static void sappend(char *d, uint32_t cap, const char *s) {
    uint32_t n = slen(d);
    for (uint32_t i = 0; s && s[i] && n + 1u < cap; ++i) {
        d[n++] = s[i];
    }
    d[n] = 0;
}

/* decimal with thousands separators */
static void sappend_num(char *d, uint32_t cap, uint64_t v) {
    char b[32];
    uint32_t n = 0, digits = 0;
    do {
        if (digits && digits % 3u == 0u) {
            b[n++] = ',';
        }
        b[n++] = (char)('0' + v % 10u);
        v /= 10u;
        ++digits;
    } while (v && n + 2u < sizeof(b));
    char r[32];
    uint32_t k = 0;
    while (n) {
        r[k++] = b[--n];
    }
    r[k] = 0;
    sappend(d, cap, r);
}

static int32_t line_height(void) {
    int32_t h = (int32_t)psre_m033_ui_line_height();
    return h < 8 ? 8 : h;
}

static int32_t text_width(const char *s) {
    uint32_t n = slen(s);
    return n ? (int32_t)n * CHAR_W - 1 : 0;
}

static bool in_box(const box_t *b, int32_t x, int32_t y) {
    return x >= b->x && y >= b->y && x < b->x + b->w && y < b->y + b->h;
}

static void fill(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    if (w > 0 && h > 0) {
        (void)psre_m032_fill_rect(ox + x, oy + y, w, h, c);
    }
}

static void frame(int32_t x, int32_t y, int32_t w, int32_t h, psre_m032_color_t c) {
    if (w > 1 && h > 1) {
        (void)psre_m032_draw_rect(ox + x, oy + y, w, h, c);
    }
}

/* One line of text, cut with "..." to fit (text never wraps). */
static void text(const char *s, int32_t x, int32_t y, int32_t width, psre_m032_color_t c) {
    if (width < CHAR_W || !s) {
        return;
    }
    char buf[PSRE_SCAN_PATH_MAX + 8];
    uint32_t max = (uint32_t)((width + 1) / CHAR_W);
    uint32_t n = slen(s);
    if (n <= max) {
        scopy(buf, sizeof(buf), s);
    } else if (max >= 4u) {
        scopy(buf, max - 2u < sizeof(buf) ? max - 2u : sizeof(buf), s);
        sappend(buf, sizeof(buf), "...");
    } else {
        scopy(buf, max + 1u < sizeof(buf) ? max + 1u : sizeof(buf), s);
    }
    psre_m033_text_style_t st = {.x = ox + x,
                                 .y = oy + y,
                                 .width = (uint32_t)width,
                                 .height = (uint32_t)line_height(),
                                 .spacing = 1,
                                 .font = PSRE_M033_FONT_8X8,
                                 .foreground = c,
                                 .opaque_background = false};
    (void)psre_m033_draw_string(buf, &st);
}

/* A path, cut at the front ("...\Downloads\file.exe") so the file name stays visible. */
static void text_tail(const char *s, int32_t x, int32_t y, int32_t width, psre_m032_color_t c) {
    if (width < CHAR_W || !s) {
        return;
    }
    uint32_t max = (uint32_t)((width + 1) / CHAR_W);
    uint32_t n = slen(s);
    if (n <= max || max < 8u) {
        text(s, x, y, width, c);
        return;
    }
    char buf[PSRE_SCAN_PATH_MAX + 8] = "...";
    sappend(buf, sizeof(buf), s + (n - (max - 3u)));
    text(buf, x, y, width, c);
}

static bool alive(psre_m034_window_info_t *wi, int32_t *cw, int32_t *ch) {
    psre_m038_container_info_t ci;
    if (!state.initialized || !psre_m038_get_container(state.container, &ci) || !ci.used ||
        ci.generation != container_generation) {
        return false;
    }
    if (!psre_m034_get_window(ci.window, wi) || !wi->visible) {
        return false;
    }
    return psre_m038_get_client_size(state.container, cw, ch);
}

static psre_m032_color_t severity_color(psre_severity_t s) {
    switch (s) {
        case PSRE_SEV_HIGH:
            return C_HIGH;
        case PSRE_SEV_MEDIUM:
            return C_MEDIUM;
        case PSRE_SEV_LOW:
            return C_LOW;
        default:
            return C_INFO;
    }
}

/* ---- layout --------------------------------------------------------------- */

static void compute_layout(int32_t cw, int32_t ch, layout_t *L) {
    int32_t lh = line_height();
    L->cw = cw;
    L->ch = ch;
    L->lh = lh;
    L->row = lh + 8;
    L->compact = ch < 470;
    int32_t bh = lh + 12;
    L->header = (box_t){0, 0, cw, L->compact ? lh + 18 : 2 * lh + 24};
    int32_t y = L->header.h + 8, x = 12;
    for (uint32_t i = 0; i < 4u; ++i) {
        int32_t w = text_width(button_names[i]) + 26;
        L->buttons[i] = (box_t){x, y, w, bh};
        x += w + 8;
    }
    L->all_drives = (box_t){x + 6, y, text_width("All drives") + 24, bh};
    y += bh + 8;
    L->folder_label = (box_t){12, y, text_width("Folder:") + 10, bh};
    int32_t fx = L->folder_label.x + L->folder_label.w;
    L->folder = (box_t){fx, y, cw - fx - 12, bh};
    y += bh + 10;
    int32_t pw = cw / 3 < 140 ? 140 : (cw / 3 > 320 ? 320 : cw / 3);
    L->progress = (box_t){12, y + (lh - 10) / 2, pw, 12};
    L->counters = (box_t){12 + pw + 12, y, cw - pw - 36, lh};
    y += lh + 6;
    L->current = (box_t){12, y, cw - 24, lh};
    y += lh + 10;
    L->footer = (box_t){0, ch - (lh + 14), cw, lh + 14};
    L->show_all = (box_t){12, L->footer.y + 3, text_width("Show low and info findings") + 24, lh + 8};
    int32_t dh = (L->compact ? 2 : 3) * (lh + 4) + 12;
    L->details = (box_t){0, L->footer.y - dh, cw, dh};
    L->list_header = (box_t){0, y, cw, L->row};
    L->list = (box_t){0, y + L->row, cw, L->details.y - (y + L->row)};
    if (L->list.h < L->row) {
        L->list.h = L->row;
    }
    L->col_sev = 12;
    L->col_det = 12 + 10 * CHAR_W;
    int32_t rest = cw - L->col_det - 12;
    L->col_loc = L->col_det + rest * 42 / 100;
}

/* ---- visible findings ----------------------------------------------------- */

static void rebuild_visible(void) {
    visible_total = 0;
    uint32_t n = psre_scan_finding_count();
    /* most severe first, then in the order found */
    for (int32_t sev = PSRE_SEV_HIGH; sev >= PSRE_SEV_INFO; --sev) {
        if (!state.show_all && sev < PSRE_SEV_MEDIUM) {
            break;
        }
        for (uint32_t i = 0; i < n && visible_total < PSRE_SCAN_MAX_FINDINGS; ++i) {
            const psre_scan_finding_t *f = psre_scan_get_finding(i);
            if (f && (int32_t)f->severity == sev) {
                visible[visible_total++] = (uint16_t)i;
            }
        }
    }
    if (state.selected != UINT32_MAX && state.selected >= visible_total) {
        state.selected = visible_total ? visible_total - 1u : UINT32_MAX;
    }
}

uint32_t psre_m074_visible_count(void) {
    rebuild_visible();
    return visible_total;
}

static void clamp_scroll(void) {
    uint32_t rows = state.visible_rows ? state.visible_rows : 1u;
    if (visible_total <= rows) {
        state.scroll = 0;
    } else if (state.scroll > visible_total - rows) {
        state.scroll = visible_total - rows;
    }
    if (state.selected != UINT32_MAX) {
        if (state.selected < state.scroll) {
            state.scroll = state.selected;
        } else if (state.selected >= state.scroll + rows) {
            state.scroll = state.selected - rows + 1u;
        }
    }
}

/* ---- drawing -------------------------------------------------------------- */

static void draw_shield(int32_t x, int32_t y, int32_t s, psre_m032_color_t c) {
    int32_t top = s * 55 / 100;
    fill(x, y + s / 10, s, top - s / 10, c);
    fill(x + s / 10, y, s - s / 5, s / 10 + 1, c);
    (void)psre_m032_fill_triangle(ox + x, oy + y + top, ox + x + s, oy + y + top, ox + x + s / 2, oy + y + s,
                                  c);
    /* check mark */
    psre_m032_color_t w = RGB(255, 255, 255);
    for (int32_t t = 0; t < 3; ++t) {
        (void)psre_m032_draw_line(ox + x + s * 25 / 100, oy + y + s * 45 / 100 + t, ox + x + s * 43 / 100,
                                  oy + y + s * 63 / 100 + t, w);
        (void)psre_m032_draw_line(ox + x + s * 43 / 100, oy + y + s * 63 / 100 + t, ox + x + s * 75 / 100,
                                  oy + y + s * 30 / 100 + t, w);
    }
}

static void draw_button(const box_t *b, const char *caption, bool enabled, bool primary, int32_t mx,
                        int32_t my) {
    bool hot = enabled && in_box(b, mx, my);
    psre_m032_color_t bg =
        primary ? (hot ? RGB(0, 90, 170) : C_ACCENT) : (hot ? RGB(229, 229, 229) : C_CHROME);
    if (!enabled) {
        bg = RGB(245, 245, 245);
    }
    fill(b->x, b->y, b->w, b->h, bg);
    frame(b->x, b->y, b->w, b->h, primary && enabled ? RGB(0, 84, 160) : C_BORDER);
    psre_m032_color_t fg = !enabled ? C_DISABLED : (primary ? RGB(255, 255, 255) : C_TEXT);
    text(caption, b->x + (b->w - text_width(caption)) / 2, b->y + (b->h - line_height()) / 2 + 1, b->w - 4,
         fg);
}

static void draw_checkbox(const box_t *b, const char *caption, bool checked) {
    int32_t s = 12, cy = b->y + (b->h - s) / 2;
    fill(b->x, cy, s, s, checked ? C_ACCENT : C_WINDOW);
    frame(b->x, cy, s, s, checked ? C_ACCENT : RGB(120, 120, 120));
    if (checked) {
        psre_m032_color_t w = RGB(255, 255, 255);
        (void)psre_m032_draw_line(ox + b->x + 3, oy + cy + 6, ox + b->x + 5, oy + cy + 8, w);
        (void)psre_m032_draw_line(ox + b->x + 5, oy + cy + 8, ox + b->x + 9, oy + cy + 3, w);
    }
    text(caption, b->x + s + 8, b->y + (b->h - line_height()) / 2 + 1, b->w - s - 8, C_TEXT);
}

static void status_line(char *out, uint32_t cap) {
    const psre_scan_status_t *s = psre_scan_get_status();
    out[0] = 0;
    switch (s->state) {
        case PSRE_SCAN_LOADING:
            scopy(out, cap, "Preparing the signature database...");
            return;
        case PSRE_SCAN_RUNNING: {
            scopy(out, cap,
                  s->mode == PSRE_SCAN_QUICK ? "Quick scan"
                                             : (s->mode == PSRE_SCAN_FULL ? "Full scan" : "Folder scan"));
            sappend(out, cap, " of drive ");
            char d[3] = {s->drive ? s->drive : '?', ':', 0};
            sappend(out, cap, d);
            if (s->drives_total > 1u) {
                sappend(out, cap, " (");
                sappend_num(out, cap, s->drives_done + 1u);
                sappend(out, cap, " of ");
                sappend_num(out, cap, s->drives_total);
                sappend(out, cap, ")");
            }
            sappend(out, cap, "... The drive is only read, never changed.");
            return;
        }
        case PSRE_SCAN_DONE:
            if (s->by_severity[PSRE_SEV_HIGH]) {
                scopy(out, cap, "Threats found: ");
                sappend_num(out, cap, s->by_severity[PSRE_SEV_HIGH]);
                sappend(out, cap, " high, ");
                sappend_num(out, cap, s->by_severity[PSRE_SEV_MEDIUM]);
                sappend(out, cap, " medium. Nothing on the drive was changed.");
            } else if (s->by_severity[PSRE_SEV_MEDIUM]) {
                scopy(out, cap, "No known malware. ");
                sappend_num(out, cap, s->by_severity[PSRE_SEV_MEDIUM]);
                sappend(out, cap, " suspicious item(s) worth a look.");
            } else {
                scopy(out, cap, "No threats found.");
            }
            return;
        case PSRE_SCAN_CANCELLED:
        case PSRE_SCAN_FAILED:
            scopy(out, cap, s->message[0] ? s->message : "Scan stopped.");
            return;
        default:
            break;
    }
    uint32_t extra = 0;
    for (uint32_t i = 0; i < psre_sigdb_source_count(); ++i) {
        const psre_sigdb_source_t *src = psre_sigdb_get_source(i);
        extra += (src && !src->builtin) ? 1u : 0u;
    }
    scopy(out, cap, "Ready. ");
    if (!extra) {
        sappend(out, cap, "Built-in test signatures + heuristics; add ClamAV files for known malware.");
        return;
    }
    sappend_num(out, cap, extra);
    sappend(out, cap, " signature file(s) + heuristics. The scanned drive is never changed.");
}

static void draw_header(const layout_t *L) {
    fill(0, 0, L->cw, L->header.h, RGB(240, 245, 251));
    fill(0, L->header.h - 1, L->cw, 1, C_LINE);
    const psre_scan_status_t *s = psre_scan_get_status();
    psre_m032_color_t shield = C_ACCENT;
    if (s->state == PSRE_SCAN_DONE) {
        shield = s->by_severity[PSRE_SEV_HIGH] ? C_HIGH : (s->by_severity[PSRE_SEV_MEDIUM] ? C_MEDIUM : C_OK);
    }
    int32_t size = L->header.h - (L->compact ? 8 : 16);
    if (size > 40) {
        size = 40;
    }
    draw_shield(14, (L->header.h - size) / 2, size, shield);
    int32_t tx = 14 + size + 14;
    char line[200];
    status_line(line, sizeof(line));
    psre_m032_color_t sc = s->state == PSRE_SCAN_DONE && s->by_severity[PSRE_SEV_HIGH] ? C_HIGH : C_TEXT_2;
    if (L->compact) { /* the title bar already says "Malware Scan" */
        text(line, tx, (L->header.h - L->lh) / 2 + 1, L->cw - tx - 12, sc);
        return;
    }
    text("Malware Scan", tx, 9, L->cw - tx - 12, C_TEXT);
    text(line, tx, 9 + L->lh + 6, L->cw - tx - 12, sc);
}

static void draw_commands(const layout_t *L, int32_t mx, int32_t my) {
    bool busy = psre_scan_busy();
    for (uint32_t i = 0; i < 4u; ++i) {
        bool enabled = i == 3u ? busy : !busy;
        draw_button(&L->buttons[i], button_names[i], enabled, i == 0u, mx, my);
    }
    draw_checkbox(&L->all_drives, "All drives", state.all_drives);
    text("Folder:", L->folder_label.x, L->folder_label.y + (L->folder_label.h - L->lh) / 2 + 1,
         L->folder_label.w, C_TEXT_2);
    fill(L->folder.x, L->folder.y, L->folder.w, L->folder.h, C_WINDOW);
    frame(L->folder.x, L->folder.y, L->folder.w, L->folder.h, state.folder_focus ? C_ACCENT : C_BORDER);
    if (state.folder_focus) {
        fill(L->folder.x + 1, L->folder.y + L->folder.h - 2, L->folder.w - 2, 1, C_ACCENT);
    }
    int32_t ty = L->folder.y + (L->folder.h - L->lh) / 2 + 1;
    text(state.folder, L->folder.x + 8, ty, L->folder.w - 16, C_TEXT);
    if (state.folder_focus && (psre_pit_ticks() / 50u) % 2u == 0u) {
        int32_t cx = L->folder.x + 8 + text_width(state.folder) + 2;
        if (cx < L->folder.x + L->folder.w - 4) {
            fill(cx, ty - 1, 1, L->lh, C_TEXT);
        }
    }
}

static void draw_progress(const layout_t *L) {
    const psre_scan_status_t *s = psre_scan_get_status();
    const box_t *p = &L->progress;
    fill(p->x, p->y, p->w, p->h, RGB(230, 230, 230));
    if (psre_scan_busy()) {
        int32_t seg = p->w / 4;
        int32_t span = p->w + seg;
        int32_t pos = (int32_t)((psre_pit_ticks() * 3u) % (uint64_t)span) - seg;
        int32_t x0 = pos < 0 ? 0 : pos, x1 = pos + seg > p->w ? p->w : pos + seg;
        fill(p->x + x0, p->y, x1 - x0, p->h, C_ACCENT);
    } else if (s->state == PSRE_SCAN_DONE) {
        fill(p->x, p->y, p->w, p->h, s->by_severity[PSRE_SEV_HIGH] ? C_HIGH : C_OK);
    }
    frame(p->x, p->y, p->w, p->h, C_BORDER);
    char line[200] = "";
    if (s->state != PSRE_SCAN_IDLE) {
        scopy(line, sizeof(line), "Files ");
        sappend_num(line, sizeof(line), s->files);
        sappend(line, sizeof(line), "   Folders ");
        sappend_num(line, sizeof(line), s->folders);
        sappend(line, sizeof(line), "   Read ");
        if (s->bytes < 1024u * 1024u) {
            sappend_num(line, sizeof(line), (s->bytes + 1023u) / 1024u);
            sappend(line, sizeof(line), " KiB   Time ");
        } else {
            sappend_num(line, sizeof(line), s->bytes / (1024u * 1024u));
            sappend(line, sizeof(line), " MiB   Time ");
        }
        uint64_t end = psre_scan_busy() ? psre_pit_ticks() : s->end_ticks;
        uint64_t secs = end >= s->start_ticks ? (end - s->start_ticks) / 100u : 0u;
        sappend_num(line, sizeof(line), secs / 60u);
        sappend(line, sizeof(line), secs % 60u < 10u ? ":0" : ":");
        sappend_num(line, sizeof(line), secs % 60u);
    } else {
        scopy(line, sizeof(line),
              "Quick scan: autostart entries and the folders malware uses. Full scan: every file.");
    }
    text(line, L->counters.x, L->counters.y, L->counters.w, C_TEXT_2);
    if (psre_scan_busy()) {
        text_tail(s->current, L->current.x, L->current.y, L->current.w, C_TEXT_2);
    } else if (s->state != PSRE_SCAN_IDLE) {
        char extra[200] = "Only name/hash checked (too big): ";
        sappend_num(extra, sizeof(extra), s->skipped_large);
        sappend(extra, sizeof(extra), "   Unreadable: ");
        sappend_num(extra, sizeof(extra), s->unreadable);
        sappend(extra, sizeof(extra), "   Folder errors: ");
        sappend_num(extra, sizeof(extra), s->errors);
        text(extra, L->current.x, L->current.y, L->current.w, C_TEXT_2);
    }
}

static void draw_list(const layout_t *L, int32_t mx, int32_t my) {
    const box_t *h = &L->list_header;
    fill(0, h->y, L->cw, h->h, C_CHROME);
    fill(0, h->y + h->h - 1, L->cw, 1, C_LINE);
    int32_t ty = h->y + (h->h - L->lh) / 2 + 1;
    text("Severity", L->col_sev, ty, L->col_det - L->col_sev - 6, C_TEXT_2);
    text("Detection", L->col_det, ty, L->col_loc - L->col_det - 6, C_TEXT_2);
    text("Location", L->col_loc, ty, L->cw - L->col_loc - 12, C_TEXT_2);
    rebuild_visible();
    state.visible_rows = (uint32_t)(L->list.h / L->row);
    clamp_scroll();
    if (!visible_total) {
        const psre_scan_status_t *s = psre_scan_get_status();
        const char *msg =
            s->state == PSRE_SCAN_IDLE
                ? "Choose a scan above. Results appear here."
                : (psre_scan_busy() ? "Nothing found so far."
                                    : (psre_scan_finding_count()
                                           ? "Only low/info items: tick 'Show low and info findings'."
                                           : "Nothing found."));
        text(msg, 12, L->list.y + 10, L->cw - 24, C_TEXT_2);
        return;
    }
    for (uint32_t r = 0; r < state.visible_rows; ++r) {
        uint32_t vi = state.scroll + r;
        if (vi >= visible_total) {
            break;
        }
        const psre_scan_finding_t *f = psre_scan_get_finding(visible[vi]);
        if (!f) {
            continue;
        }
        int32_t y = L->list.y + (int32_t)r * L->row;
        box_t row = {0, y, L->cw, L->row};
        if (vi == state.selected) {
            fill(0, y, L->cw, L->row, C_SELECT);
        } else if (in_box(&row, mx, my)) {
            fill(0, y, L->cw, L->row, C_HOVER);
        }
        int32_t cy = y + (L->row - L->lh) / 2 + 1;
        psre_m032_color_t sc = severity_color(f->severity);
        fill(L->col_sev, y + L->row / 2 - 4, 8, 8, sc);
        text(psre_severity_name(f->severity), L->col_sev + 14, cy, L->col_det - L->col_sev - 20, sc);
        text(f->name, L->col_det, cy, L->col_loc - L->col_det - 8, C_TEXT);
        text_tail(f->path, L->col_loc, cy, L->cw - L->col_loc - 12, C_TEXT_2);
    }
    /* scroll position */
    if (visible_total > state.visible_rows && state.visible_rows) {
        int32_t th = L->list.h * (int32_t)state.visible_rows / (int32_t)visible_total;
        if (th < 12) {
            th = 12;
        }
        int32_t ty2 = L->list.y + (L->list.h - th) * (int32_t)state.scroll /
                                      (int32_t)(visible_total - state.visible_rows);
        fill(L->cw - 6, ty2, 4, th, RGB(160, 160, 160));
    }
}

static void draw_details(const layout_t *L) {
    const box_t *d = &L->details;
    fill(0, d->y, L->cw, d->h, RGB(250, 250, 250));
    fill(0, d->y, L->cw, 1, C_LINE);
    int32_t y = d->y + 6, step = L->lh + 4;
    if (state.selected == UINT32_MAX || state.selected >= visible_total) {
        text("Select a finding to see why it was reported.", 12, y, L->cw - 24, C_TEXT_2);
        text("Signature = known malware. Heuristic = suspicious place, name or structure. Autostart = starts "
             "with Windows.",
             12, y + step, L->cw - 24, C_TEXT_2);
        (void)L->compact;
        return;
    }
    const psre_scan_finding_t *f = psre_scan_get_finding(visible[state.selected]);
    if (!f) {
        return;
    }
    char line[PSRE_SCAN_PATH_MAX + 32];
    scopy(line, sizeof(line),
          f->kind == PSRE_FIND_SIGNATURE ? "Signature: "
                                         : (f->kind == PSRE_FIND_AUTOSTART ? "Autostart: " : "Heuristic: "));
    sappend(line, sizeof(line), f->detail[0] ? f->detail : f->name);
    text(line, 12, y, L->cw - 24, C_TEXT);
    text_tail(f->path, 12, y + step, L->cw - 24, C_TEXT_2);
    if (L->compact) {
        return; /* two lines only */
    }
    if (f->has_sha256) {
        char hex[65];
        psre_hash_hex(f->sha256, 32, hex);
        scopy(line, sizeof(line), "SHA-256 ");
        sappend(line, sizeof(line), hex);
        sappend(line, sizeof(line), "   Size ");
        sappend_num(line, sizeof(line), f->size);
        sappend(line, sizeof(line), " bytes");
        text(line, 12, y + 2 * step, L->cw - 24, C_TEXT_2);
    } else if (f->size) {
        scopy(line, sizeof(line), "Size ");
        sappend_num(line, sizeof(line), f->size);
        sappend(line, sizeof(line), " bytes");
        text(line, 12, y + 2 * step, L->cw - 24, C_TEXT_2);
    }
}

static void draw_footer(const layout_t *L) {
    fill(0, L->footer.y, L->cw, L->footer.h, C_CHROME);
    fill(0, L->footer.y, L->cw, 1, C_LINE);
    draw_checkbox(&L->show_all, "Show low and info findings", state.show_all);
    const psre_scan_status_t *s = psre_scan_get_status();
    char line[120] = "";
    sappend_num(line, sizeof(line), s->by_severity[PSRE_SEV_HIGH]);
    sappend(line, sizeof(line), " high, ");
    sappend_num(line, sizeof(line), s->by_severity[PSRE_SEV_MEDIUM]);
    sappend(line, sizeof(line), " medium, ");
    sappend_num(line, sizeof(line), (uint64_t)s->by_severity[PSRE_SEV_LOW] + s->by_severity[PSRE_SEV_INFO]);
    sappend(line, sizeof(line), " low/info");
    int32_t w = text_width(line);
    int32_t x = L->cw - w - 12;
    if (x > L->show_all.x + L->show_all.w + 12) {
        text(line, x, L->footer.y + (L->footer.h - L->lh) / 2 + 1, w + 2, C_TEXT_2);
    }
}

bool psre_m074_render_window(psre_m034_window_id_t window) {
    psre_m034_window_info_t wi;
    int32_t cw, ch;
    if (!alive(&wi, &cw, &ch) || wi.id != window) {
        return true;
    }
    layout_t L;
    compute_layout(cw, ch, &L);
    ox = wi.x + CLIENT_LEFT;
    oy = wi.y + CLIENT_TOP;
    int32_t mx = -1, my = -1;
    const psre_m034_status_t *wm = psre_m034_get_status();
    if (wm && wi.focused) {
        mx = wm->cursor_x - ox;
        my = wm->cursor_y - oy;
    }
    fill(0, 0, cw, ch, C_WINDOW);
    draw_header(&L);
    draw_commands(&L, mx, my);
    draw_progress(&L);
    draw_list(&L, mx, my);
    draw_details(&L);
    draw_footer(&L);
    ++state.renders;
    last_findings = psre_scan_get_status()->findings;
    last_state = psre_scan_get_status()->state;
    return true;
}

/* ---- actions -------------------------------------------------------------- */

bool psre_m074_run(psre_m074_action_t action) {
    bool ok = false;
    switch (action) {
        case PSRE_M074_QUICK:
            ok = psre_scan_start(PSRE_SCAN_QUICK, 0, state.all_drives);
            break;
        case PSRE_M074_FULL:
            ok = psre_scan_start(PSRE_SCAN_FULL, 0, state.all_drives);
            break;
        case PSRE_M074_FOLDER:
            ok = psre_scan_start(PSRE_SCAN_FOLDER, state.folder, false);
            break;
        case PSRE_M074_STOP:
            ok = psre_scan_busy();
            psre_scan_cancel();
            break;
    }
    if (ok && action != PSRE_M074_STOP) {
        state.selected = UINT32_MAX;
        state.scroll = 0;
    }
    state.folder_focus = false;
    (void)psre_m034_render();
    return ok;
}

/* ---- input ---------------------------------------------------------------- */

static bool handle_click(const layout_t *L, int32_t x, int32_t y) {
    ++state.clicks;
    bool busy = psre_scan_busy();
    for (uint32_t i = 0; i < 4u; ++i) {
        if (in_box(&L->buttons[i], x, y)) {
            bool enabled = i == 3u ? busy : !busy;
            if (enabled) {
                (void)psre_m074_run((psre_m074_action_t)i);
            }
            return true;
        }
    }
    if (in_box(&L->all_drives, x, y)) {
        state.all_drives = !state.all_drives;
        (void)psre_m034_render();
        return true;
    }
    if (in_box(&L->folder, x, y)) {
        state.folder_focus = true;
        (void)psre_m034_render();
        return true;
    }
    state.folder_focus = false;
    if (in_box(&L->show_all, x, y)) {
        state.show_all = !state.show_all;
        state.selected = UINT32_MAX;
        state.scroll = 0;
        (void)psre_m034_render();
        return true;
    }
    if (in_box(&L->list, x, y)) {
        rebuild_visible();
        uint32_t vi = state.scroll + (uint32_t)((y - L->list.y) / L->row);
        state.selected = vi < visible_total ? vi : UINT32_MAX;
    }
    (void)psre_m034_render();
    return true;
}

static bool handle_key(const psre_input_event_t *e) {
    if (state.folder_focus) {
        uint32_t n = slen(state.folder);
        if (e->code == KEY_ENTER) {
            (void)psre_m074_run(PSRE_M074_FOLDER);
            return true;
        }
        if (e->code == KEY_ESC) {
            state.folder_focus = false;
        } else if (e->code == KEY_BACKSPACE) {
            if (n) {
                state.folder[n - 1u] = 0;
            }
        } else if (e->character >= 0x20 && e->character < 0x7F && n + 1u < sizeof(state.folder)) {
            state.folder[n] = e->character;
            state.folder[n + 1u] = 0;
        } else {
            return false;
        }
        (void)psre_m034_render();
        return true;
    }
    rebuild_visible();
    if (!visible_total) {
        return false;
    }
    uint32_t page = state.visible_rows > 1u ? state.visible_rows - 1u : 1u;
    uint32_t sel = state.selected == UINT32_MAX ? 0u : state.selected;
    switch (e->code) {
        case KEY_DOWN:
            sel = state.selected == UINT32_MAX ? 0u : (sel + 1u < visible_total ? sel + 1u : sel);
            break;
        case KEY_UP:
            sel = sel ? sel - 1u : 0u;
            break;
        case KEY_PGDN:
            sel = sel + page < visible_total ? sel + page : visible_total - 1u;
            break;
        case KEY_PGUP:
            sel = sel > page ? sel - page : 0u;
            break;
        case KEY_HOME:
            sel = 0;
            break;
        case KEY_END:
            sel = visible_total - 1u;
            break;
        default:
            return false;
    }
    state.selected = sel;
    clamp_scroll();
    (void)psre_m034_render();
    return true;
}

bool psre_m074_handle_event(const psre_input_event_t *e) {
    psre_m034_window_info_t wi;
    int32_t cw, ch;
    if (!e || !alive(&wi, &cw, &ch)) {
        return false;
    }
    if (!wi.focused) {
        state.folder_focus = false;
        return false;
    }
    layout_t L;
    compute_layout(cw, ch, &L);
    state.visible_rows = (uint32_t)(L.list.h / L.row);
    const psre_m034_status_t *wm = psre_m034_get_status();
    int32_t x = wm ? wm->cursor_x - (wi.x + CLIENT_LEFT) : -1;
    int32_t y = wm ? wm->cursor_y - (wi.y + CLIENT_TOP) : -1;
    bool inside = x >= 0 && y >= 0 && x < cw && y < ch;
    switch (e->type) {
        case PSRE_INPUT_MOUSE_BUTTON_DOWN:
            if (inside && e->code == 1u) {
                return handle_click(&L, x, y);
            }
            return false;
        case PSRE_INPUT_MOUSE_WHEEL:
            if (inside) {
                rebuild_visible();
                if (e->wheel > 0) {
                    state.scroll = state.scroll > 3u ? state.scroll - 3u : 0u;
                } else if (e->wheel < 0) {
                    state.scroll += 3u;
                }
                uint32_t keep = state.selected;
                state.selected = UINT32_MAX;
                clamp_scroll();
                state.selected = keep;
                (void)psre_m034_render();
                return true;
            }
            return false;
        case PSRE_INPUT_MOUSE_MOVE:
            return false;
        case PSRE_INPUT_KEY_DOWN:
        case PSRE_INPUT_KEY_REPEAT:
            return handle_key(e);
        default:
            return false;
    }
}

/* ---- life cycle ----------------------------------------------------------- */

static void tick_task(void *context) {
    (void)context;
    psre_m074_tick();
}

void psre_m074_tick(void) {
    psre_m034_window_info_t wi;
    int32_t cw, ch;
    if (!alive(&wi, &cw, &ch)) {
        return;
    }
    const psre_scan_status_t *s = psre_scan_get_status();
    if (psre_scan_busy() || s->state != last_state || s->findings != last_findings || state.folder_focus) {
        (void)psre_m034_render();
    }
}

bool psre_m074_preferred_window_size(uint32_t screen_w, uint32_t screen_h, int32_t avail_h, int32_t *w,
                                     int32_t *h) {
    if (!w || !h || screen_w < 100u || screen_h < 100u) {
        return false;
    }
    int32_t ww = (int32_t)(screen_w * 75u / 100u);
    if (ww < 620) {
        ww = 620;
    }
    if (ww > 1100) {
        ww = 1100;
    }
    if (ww > (int32_t)screen_w - 20) {
        ww = (int32_t)screen_w - 20;
    }
    int32_t wh = screen_h < 700u ? avail_h : avail_h * 85 / 100; /* small screens: use the full height */
    if (wh < 380) {
        wh = 380;
    }
    if (wh > 760) {
        wh = 760;
    }
    if (wh > avail_h) {
        wh = avail_h;
    }
    *w = ww;
    *h = wh;
    return true;
}

bool psre_m074_initialize(psre_m038_container_id_t container) {
    psre_m038_container_info_t ci;
    if (!psre_m038_get_container(container, &ci) || !ci.used) {
        return false;
    }
    bool show_all = state.initialized ? state.show_all : false;
    bool all_drives = state.initialized ? state.all_drives : false;
    char folder[128];
    scopy(folder, sizeof(folder), state.folder);
    state = (psre_m074_status_t){0};
    state.initialized = true;
    state.container = container;
    state.selected = UINT32_MAX;
    state.show_all = show_all;
    state.all_drives = all_drives;
    container_generation = ci.generation;
    if (folder[0]) {
        scopy(state.folder, sizeof(state.folder), folder);
    } else {
        char letter = psre_fs_mounted_letter();
        char d[3] = {letter ? letter : 'C', ':', 0};
        scopy(state.folder, sizeof(state.folder), d);
        sappend(state.folder, sizeof(state.folder), "\\Users");
    }
    if (!task_registered) {
        psre_m050_task_id_t id;
        task_registered = psre_m050_register(tick_task, 0, 25u, &id);
    }
    last_state = psre_scan_get_status()->state;
    last_findings = psre_scan_get_status()->findings;
    serial_write("[M074] Malware Scan window opened.\n");
    return true;
}

bool psre_m074_get_box(psre_m074_box_t which, int32_t out[4]) {
    psre_m034_window_info_t wi;
    int32_t cw, ch;
    if (!out || !alive(&wi, &cw, &ch)) {
        return false;
    }
    layout_t L;
    compute_layout(cw, ch, &L);
    const box_t *b;
    switch (which) {
        case PSRE_M074_BOX_QUICK:
        case PSRE_M074_BOX_FULL:
        case PSRE_M074_BOX_FOLDER_BUTTON:
        case PSRE_M074_BOX_STOP:
            b = &L.buttons[which];
            break;
        case PSRE_M074_BOX_ALL_DRIVES:
            b = &L.all_drives;
            break;
        case PSRE_M074_BOX_FOLDER:
            b = &L.folder;
            break;
        case PSRE_M074_BOX_SHOW_ALL:
            b = &L.show_all;
            break;
        default:
            b = &L.list;
            break;
    }
    out[0] = wi.x + CLIENT_LEFT + b->x;
    out[1] = wi.y + CLIENT_TOP + b->y;
    out[2] = b->w;
    out[3] = b->h;
    return true;
}

const psre_m074_status_t *psre_m074_get_status(void) {
    return &state;
}
