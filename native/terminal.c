#define _DARWIN_C_SOURCE
#include "terminal.h"

#include <ghostty/vt.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

#define MAX_TERMS 8
#define MAX_COLS 500
#define MAX_ROWS 200
#define TITLE_CAP 256
#define CLIP_CAP (256 * 1024)

typedef struct {
    int in_use;
    int fd;
    pid_t pid;
    int state; // 1 running, 2 exited
    int exit_code;
    int cols, rows, cell_w, cell_h;
    int bell;
    int dirty;
    int mouse_tracking;
    int dragging;
    int sel_on;
    int sel_r0, sel_c0, sel_r1, sel_c1;
    int last_click_r, last_click_c;
    uint64_t last_click_ns;
    char title[TITLE_CAP];
    int title_len;
    uint8_t *wq;
    size_t wq_len, wq_cap;
    const uint8_t *paste_ptr;
    int paste_len;
    GhosttyTerminal terminal;
    GhosttyRenderState render;
    GhosttyRenderStateRowIterator rows_iter;
    GhosttyRenderStateRowCells row_cells;
    GhosttyKeyEncoder key_enc;
    GhosttyKeyEvent key_ev;
    GhosttyMouseEncoder mouse_enc;
    GhosttyMouseEvent mouse_ev;
    int mouse_ready;
    uint32_t theme_rgba[19];
    int theme_ready;
} Term;

static Term g_terms[MAX_TERMS];
static uint8_t *g_host_clip = NULL;
static int g_host_clip_len = 0;
static uint8_t *g_osc_clip = NULL;
static int g_osc_clip_len = 0;
static int g_osc_pending = 0;

static Term *term_get(uint32_t handle) {
    if (handle == 0 || handle > MAX_TERMS) return NULL;
    Term *t = &g_terms[handle - 1];
    if (!t->in_use) return NULL;
    return t;
}

static uint32_t pack_rgb(GhosttyColorRgb c) {
    return ((uint32_t)c.r << 24) | ((uint32_t)c.g << 16) | ((uint32_t)c.b << 8) | 0xFFu;
}

static GhosttyColorRgb unpack_rgb(uint32_t c) {
    GhosttyColorRgb out;
    out.r = (uint8_t)((c >> 24) & 0xFF);
    out.g = (uint8_t)((c >> 16) & 0xFF);
    out.b = (uint8_t)((c >> 8) & 0xFF);
    return out;
}

static void fill_xterm_palette(GhosttyColorRgb pal[256], const GhosttyColorRgb ansi[16]) {
    for (int i = 0; i < 16; i++) pal[i] = ansi[i];
    static const int level[6] = {0, 95, 135, 175, 215, 255};
    int i = 16;
    for (int r = 0; r < 6; r++) {
        for (int g = 0; g < 6; g++) {
            for (int b = 0; b < 6; b++) {
                pal[i].r = (uint8_t)level[r];
                pal[i].g = (uint8_t)level[g];
                pal[i].b = (uint8_t)level[b];
                i++;
            }
        }
    }
    for (int g = 0; g < 24; g++) {
        uint8_t v = (uint8_t)(8 + g * 10);
        pal[232 + g].r = v;
        pal[232 + g].g = v;
        pal[232 + g].b = v;
    }
}

static void pty_send(Term *t, const uint8_t *data, size_t len) {
    if (!t || t->fd < 0 || !data || len == 0) return;
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(t->fd, data + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        return;
    }
    if (off >= len) return;
    size_t rest = len - off;
    if (t->wq_len + rest > t->wq_cap) {
        size_t cap = t->wq_cap ? t->wq_cap * 2 : 4096;
        while (cap < t->wq_len + rest) cap *= 2;
        uint8_t *nbuf = (uint8_t *)realloc(t->wq, cap);
        if (!nbuf) return;
        t->wq = nbuf;
        t->wq_cap = cap;
    }
    memcpy(t->wq + t->wq_len, data + off, rest);
    t->wq_len += rest;
}

static void pty_flush(Term *t) {
    if (!t || t->fd < 0 || t->wq_len == 0) return;
    size_t off = 0;
    while (off < t->wq_len) {
        ssize_t n = write(t->fd, t->wq + off, t->wq_len - off);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        break;
    }
    if (off > 0 && off < t->wq_len) memmove(t->wq, t->wq + off, t->wq_len - off);
    if (off > 0) t->wq_len -= off;
}

static void on_write_pty(GhosttyTerminal terminal, void *ud, const uint8_t *data, size_t len) {
    (void)terminal;
    pty_send((Term *)ud, data, len);
}

static void on_bell(GhosttyTerminal terminal, void *ud) {
    (void)terminal;
    ((Term *)ud)->bell = 1;
}

static void on_title(GhosttyTerminal terminal, void *ud) {
    Term *t = (Term *)ud;
    GhosttyString s = {0};
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_TITLE, &s) != GHOSTTY_SUCCESS || !s.ptr) return;
    size_t n = s.len;
    if (n >= TITLE_CAP) n = TITLE_CAP - 1;
    memcpy(t->title, s.ptr, n);
    t->title[n] = 0;
    t->title_len = (int)n;
}

static bool on_size(GhosttyTerminal terminal, void *ud, GhosttySizeReportSize *out) {
    (void)terminal;
    Term *t = (Term *)ud;
    if (!out) return false;
    out->rows = (uint16_t)(t->rows > 0 ? t->rows : 1);
    out->columns = (uint16_t)(t->cols > 0 ? t->cols : 1);
    out->cell_width = (uint32_t)(t->cell_w > 0 ? t->cell_w : 8);
    out->cell_height = (uint32_t)(t->cell_h > 0 ? t->cell_h : 16);
    return true;
}

static void reply_clip_write(const GhosttyClipboardWrite *write, GhosttyClipboardWriteResult result) {
    GhosttyClipboardWriteReply reply = GHOSTTY_INIT_SIZED(GhosttyClipboardWriteReply);
    reply.result = result;
    reply.remember = false;
    if (write && write->reply) write->reply(write, &reply);
}

static void on_clip_write(GhosttyTerminal terminal, void *ud, const GhosttyClipboardWrite *write) {
    (void)terminal;
    (void)ud;
    if (!write) return;
    const GhosttyClipboardContent *pick = NULL;
    for (size_t i = 0; i < write->contents_len; i++) {
        GhosttyString mime = write->contents[i].mime;
        if (mime.len == 10 && mime.ptr && memcmp(mime.ptr, "text/plain", 10) == 0) {
            pick = &write->contents[i];
            break;
        }
    }
    if (!pick && write->contents_len > 0) pick = &write->contents[0];
    if (pick && pick->data.ptr && pick->data.len > 0) {
        size_t n = pick->data.len;
        if (n > CLIP_CAP) n = CLIP_CAP;
        if (!g_osc_clip) g_osc_clip = (uint8_t *)malloc(CLIP_CAP);
        if (g_osc_clip) {
            memcpy(g_osc_clip, pick->data.ptr, n);
            g_osc_clip_len = (int)n;
            g_osc_pending = 1;
        }
    }
    reply_clip_write(write, GHOSTTY_CLIPBOARD_WRITE_RESULT_SUCCESS);
}

static void on_clip_read(GhosttyTerminal terminal, void *ud, const GhosttyClipboardRead *read) {
    (void)terminal;
    (void)ud;
    if (!read || !read->reply) return;
    GhosttyClipboardContent content;
    memset(&content, 0, sizeof(content));
    content.mime.ptr = (const uint8_t *)"text/plain";
    content.mime.len = 10;
    content.data.ptr = g_host_clip ? g_host_clip : (const uint8_t *)"";
    content.data.len = g_host_clip_len > 0 ? (size_t)g_host_clip_len : 0;
    GhosttyClipboardReadReply reply = GHOSTTY_INIT_SIZED(GhosttyClipboardReadReply);
    reply.result = GHOSTTY_CLIPBOARD_READ_RESULT_SUCCESS;
    reply.contents = &content;
    reply.contents_len = 1;
    read->reply(read, &reply);
}

static bool paste_read(void *ud, GhosttyString mime, GhosttyWriter writer) {
    (void)mime;
    Term *t = (Term *)ud;
    if (!t || !t->paste_ptr || t->paste_len <= 0 || !writer.write) return false;
    return writer.write(writer.userdata, t->paste_ptr, (size_t)t->paste_len);
}

static void term_apply_winsize(Term *t) {
    if (!t || t->fd < 0) return;
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col = (unsigned short)(t->cols > 0 ? t->cols : 1);
    ws.ws_row = (unsigned short)(t->rows > 0 ? t->rows : 1);
    ws.ws_xpixel = (unsigned short)(t->cols * (t->cell_w > 0 ? t->cell_w : 8));
    ws.ws_ypixel = (unsigned short)(t->rows * (t->cell_h > 0 ? t->cell_h : 16));
    ioctl(t->fd, TIOCSWINSZ, &ws);
}

static int clamp_dim(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void sync_key_encoder(Term *t) {
    ghostty_key_encoder_set_from_terminal(t->key_enc, t->terminal);
    uint8_t opt = GHOSTTY_OPTION_AS_ALT_TRUE;
    ghostty_key_encoder_set(t->key_enc, GHOSTTY_KEY_ENCODER_OPT_MACOS_OPTION_AS_ALT, &opt);
}

static GhosttyKey raylib_to_ghostty(int key) {
    if (key >= 65 && key <= 90) return (GhosttyKey)(GHOSTTY_KEY_A + (key - 65));
    if (key >= 48 && key <= 57) return (GhosttyKey)(GHOSTTY_KEY_DIGIT_0 + (key - 48));
    if (key >= 290 && key <= 301) return (GhosttyKey)(GHOSTTY_KEY_F1 + (key - 290));
    if (key >= 320 && key <= 329) return (GhosttyKey)(GHOSTTY_KEY_NUMPAD_0 + (key - 320));
    switch (key) {
        case 32: return GHOSTTY_KEY_SPACE;
        case 39: return GHOSTTY_KEY_QUOTE;
        case 44: return GHOSTTY_KEY_COMMA;
        case 45: return GHOSTTY_KEY_MINUS;
        case 46: return GHOSTTY_KEY_PERIOD;
        case 47: return GHOSTTY_KEY_SLASH;
        case 59: return GHOSTTY_KEY_SEMICOLON;
        case 61: return GHOSTTY_KEY_EQUAL;
        case 91: return GHOSTTY_KEY_BRACKET_LEFT;
        case 92: return GHOSTTY_KEY_BACKSLASH;
        case 93: return GHOSTTY_KEY_BRACKET_RIGHT;
        case 96: return GHOSTTY_KEY_BACKQUOTE;
        case 256: return GHOSTTY_KEY_ESCAPE;
        case 257: return GHOSTTY_KEY_ENTER;
        case 258: return GHOSTTY_KEY_TAB;
        case 259: return GHOSTTY_KEY_BACKSPACE;
        case 260: return GHOSTTY_KEY_INSERT;
        case 261: return GHOSTTY_KEY_DELETE;
        case 262: return GHOSTTY_KEY_ARROW_RIGHT;
        case 263: return GHOSTTY_KEY_ARROW_LEFT;
        case 264: return GHOSTTY_KEY_ARROW_DOWN;
        case 265: return GHOSTTY_KEY_ARROW_UP;
        case 266: return GHOSTTY_KEY_PAGE_UP;
        case 267: return GHOSTTY_KEY_PAGE_DOWN;
        case 268: return GHOSTTY_KEY_HOME;
        case 269: return GHOSTTY_KEY_END;
        case 330: return GHOSTTY_KEY_NUMPAD_DECIMAL;
        case 331: return GHOSTTY_KEY_NUMPAD_DIVIDE;
        case 332: return GHOSTTY_KEY_NUMPAD_MULTIPLY;
        case 333: return GHOSTTY_KEY_NUMPAD_SUBTRACT;
        case 334: return GHOSTTY_KEY_NUMPAD_ADD;
        case 335: return GHOSTTY_KEY_NUMPAD_ENTER;
        case 336: return GHOSTTY_KEY_NUMPAD_EQUAL;
        case 340: return GHOSTTY_KEY_SHIFT_LEFT;
        case 344: return GHOSTTY_KEY_SHIFT_RIGHT;
        case 341: return GHOSTTY_KEY_CONTROL_LEFT;
        case 345: return GHOSTTY_KEY_CONTROL_RIGHT;
        case 342: return GHOSTTY_KEY_ALT_LEFT;
        case 346: return GHOSTTY_KEY_ALT_RIGHT;
        case 343: return GHOSTTY_KEY_META_LEFT;
        case 347: return GHOSTTY_KEY_META_RIGHT;
        default: return GHOSTTY_KEY_UNIDENTIFIED;
    }
}

static uint32_t unshifted_cp(int key) {
    if (key >= 65 && key <= 90) return (uint32_t)('a' + (key - 65));
    if (key >= 48 && key <= 57) return (uint32_t)key;
    switch (key) {
        case 32: return ' ';
        case 39: return '\'';
        case 44: return ',';
        case 45: return '-';
        case 46: return '.';
        case 47: return '/';
        case 59: return ';';
        case 61: return '=';
        case 91: return '[';
        case 92: return '\\';
        case 93: return ']';
        case 96: return '`';
        default: return 0;
    }
}

static void reap_term(Term *t) {
    if (!t || t->state != 1 || t->pid <= 0) return;
    int status = 0;
    pid_t r = waitpid(t->pid, &status, WNOHANG);
    if (r == 0) return;
    t->state = 2;
    if (r < 0) t->exit_code = -1;
    else if (WIFEXITED(status)) t->exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) t->exit_code = -WTERMSIG(status);
    else t->exit_code = 0;
    if (t->fd >= 0) {
        close(t->fd);
        t->fd = -1;
    }
}

static int read_pty(Term *t) {
    if (!t || t->fd < 0 || !t->terminal) return 0;
    pty_flush(t);
    int changed = 0;
    uint8_t buf[8192];
    for (;;) {
        ssize_t n = read(t->fd, buf, sizeof(buf));
        if (n > 0) {
            ghostty_terminal_vt_write(t->terminal, buf, (size_t)n);
            changed = 1;
            continue;
        }
        if (n == 0) {
            reap_term(t);
            break;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        break;
    }
    reap_term(t);
    if (changed) t->dirty = 1;
    return changed;
}

static int cell_in_selection(Term *t, int row, int col) {
    if (!t->sel_on) return 0;
    int r0 = t->sel_r0, c0 = t->sel_c0, r1 = t->sel_r1, c1 = t->sel_c1;
    if (r0 > r1 || (r0 == r1 && c0 > c1)) {
        int tr = r0, tc = c0;
        r0 = r1; c0 = c1;
        r1 = tr; c1 = tc;
    }
    if (row < r0 || row > r1) return 0;
    if (r0 == r1) return col >= c0 && col <= c1;
    if (row == r0) return col >= c0;
    if (row == r1) return col <= c1;
    return 1;
}

static void fill_cells(Term *t, OditTermCell *dst, int cap, int *out_count) {
    *out_count = 0;
    if (!t->terminal || !t->render) return;
    ghostty_render_state_update(t->render, t->terminal);
    GhosttyColorRgb def_fg = {192, 202, 245};
    GhosttyColorRgb def_bg = {26, 27, 38};
    GhosttyColorRgb def_cur = {192, 202, 245};
    ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_COLOR_FOREGROUND, &def_fg);
    ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_COLOR_BACKGROUND, &def_bg);
    if (ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_COLOR_CURSOR, &def_cur) != GHOSTTY_SUCCESS) {
        def_cur = def_fg;
    }
    bool tracking = false;
    ghostty_terminal_get(t->terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    t->mouse_tracking = tracking ? 1 : 0;
    if (t->mouse_tracking) t->sel_on = 0;

    uint16_t cols = 0, rows = 0;
    ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_COLS, &cols);
    ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_ROWS, &rows);
    if (cols == 0 || rows == 0) return;
    int total = (int)cols * (int)rows;
    *out_count = total;
    if (!dst || cap <= 0) return;
    int limit = cap < total ? cap : total;
    uint32_t fg_packed = pack_rgb(def_fg);
    uint32_t bg_packed = pack_rgb(def_bg);
    for (int i = 0; i < limit; i++) {
        memset(&dst[i], 0, sizeof(dst[i]));
        dst[i].fg = fg_packed;
        dst[i].bg = bg_packed;
    }

    if (ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &t->rows_iter) != GHOSTTY_SUCCESS) {
        return;
    }
    int written = 0;
    while (ghostty_render_state_row_iterator_next(t->rows_iter) && written < limit) {
        int32_t vy = 0;
        ghostty_render_state_row_get(t->rows_iter, GHOSTTY_RENDER_STATE_ROW_DATA_VIEWPORT_Y, &vy);
        if (ghostty_render_state_row_get(t->rows_iter, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &t->row_cells) != GHOSTTY_SUCCESS) {
            break;
        }
        int col = 0;
        while (ghostty_render_state_row_cells_next(t->row_cells) && written < limit) {
            OditTermCell cell;
            memset(&cell, 0, sizeof(cell));
            GhosttyCell raw = 0;
            ghostty_render_state_row_cells_get(t->row_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &raw);
            GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
            ghostty_cell_get(raw, GHOSTTY_CELL_DATA_WIDE, &wide);
            uint32_t flags = 0;
            if (wide == GHOSTTY_CELL_WIDE_WIDE) flags |= ODIT_CELL_WIDE;
            if (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL || wide == GHOSTTY_CELL_WIDE_SPACER_HEAD) flags |= ODIT_CELL_SPACER;

            GhosttyStyle style;
            memset(&style, 0, sizeof(style));
            if (ghostty_render_state_row_cells_get(t->row_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &style) == GHOSTTY_SUCCESS) {
                if (style.flags & GHOSTTY_STYLE_FLAG_BOLD) flags |= ODIT_CELL_BOLD;
                if (style.flags & GHOSTTY_STYLE_FLAG_ITALIC) flags |= ODIT_CELL_ITALIC;
                if (style.flags & GHOSTTY_STYLE_FLAG_FAINT) flags |= ODIT_CELL_FAINT;
                if (style.flags & GHOSTTY_STYLE_FLAG_INVERSE) flags |= ODIT_CELL_INVERSE;
                if (style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE) flags |= ODIT_CELL_INVISIBLE;
                if (style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH) flags |= ODIT_CELL_STRIKE;
                if (GHOSTTY_STYLE_UNDERLINE(style) != 0) flags |= ODIT_CELL_UNDERLINE;
            }
            if (cell_in_selection(t, (int)vy, col)) flags |= ODIT_CELL_SELECTED;

            GhosttyColorRgb fg = def_fg, bg = def_bg;
            if (ghostty_render_state_row_cells_get(t->row_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_FG_COLOR, &fg) != GHOSTTY_SUCCESS) fg = def_fg;
            if (ghostty_render_state_row_cells_get(t->row_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_BG_COLOR, &bg) != GHOSTTY_SUCCESS) bg = def_bg;
            cell.fg = pack_rgb(fg);
            cell.bg = pack_rgb(bg);
            cell.flags = flags;

            if ((flags & ODIT_CELL_SPACER) == 0) {
                uint8_t tmp[32];
                GhosttyBuffer gb;
                memset(&gb, 0, sizeof(gb));
                gb.ptr = tmp;
                gb.cap = sizeof(tmp);
                if (ghostty_render_state_row_cells_get(t->row_cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8, &gb) == GHOSTTY_SUCCESS && gb.len > 0) {
                    size_t n = gb.len > 16 ? 16 : gb.len;
                    memcpy(cell.utf8_words, tmp, n);
                    cell.utf8_len = (uint32_t)n;
                }
            }
            dst[written] = cell;
            written += 1;
            col += 1;
        }
    }
}

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void select_word(Term *t, int row, int col) {
    if (!t->render) return;
    OditTermCell *cells = (OditTermCell *)malloc(sizeof(OditTermCell) * (size_t)(t->cols * t->rows));
    if (!cells) return;
    int count = 0;
    t->sel_on = 0;
    fill_cells(t, cells, t->cols * t->rows, &count);
    if (row < 0 || row >= t->rows || col < 0 || col >= t->cols) {
        free(cells);
        return;
    }
    int i0 = row * t->cols + col;
    if (i0 >= count) {
        free(cells);
        return;
    }
    int c0 = col, c1 = col;
    while (c0 > 0) {
        OditTermCell *c = &cells[row * t->cols + (c0 - 1)];
        if (c->utf8_len == 0 || c->utf8_words[0] == ' ' || (c->flags & ODIT_CELL_SPACER)) break;
        uint8_t b = (uint8_t)(c->utf8_words[0] & 0xFF);
        if (b == ' ' || b == '\t') break;
        c0 -= 1;
    }
    while (c1 + 1 < t->cols) {
        OditTermCell *c = &cells[row * t->cols + (c1 + 1)];
        if (c->utf8_len == 0 || (c->flags & ODIT_CELL_SPACER)) break;
        uint8_t b = (uint8_t)(c->utf8_words[0] & 0xFF);
        if (b == ' ' || b == '\t') break;
        c1 += 1;
    }
    t->sel_on = 1;
    t->sel_r0 = t->sel_r1 = row;
    t->sel_c0 = c0;
    t->sel_c1 = c1;
    free(cells);
}

static int cell_at(Term *t, int x, int y, int *col, int *row) {
    if (t->cell_w <= 0 || t->cell_h <= 0) return 0;
    int c = x / t->cell_w;
    int r = y / t->cell_h;
    if (c < 0) c = 0;
    if (r < 0) r = 0;
    if (c >= t->cols) c = t->cols - 1;
    if (r >= t->rows) r = t->rows - 1;
    *col = c;
    *row = r;
    return 1;
}

static void encode_mouse(Term *t, GhosttyMouseAction action, GhosttyMouseButton button, int mods, float x, float y) {
    if (!t->mouse_ready) return;
    ghostty_mouse_encoder_set_from_terminal(t->mouse_enc, t->terminal);
    GhosttyMouseEncoderSize sz = GHOSTTY_INIT_SIZED(GhosttyMouseEncoderSize);
    sz.screen_width = (uint32_t)(t->cols * t->cell_w);
    sz.screen_height = (uint32_t)(t->rows * t->cell_h);
    sz.cell_width = (uint32_t)t->cell_w;
    sz.cell_height = (uint32_t)t->cell_h;
    ghostty_mouse_encoder_set(t->mouse_enc, GHOSTTY_MOUSE_ENCODER_OPT_SIZE, &sz);
    bool held = (button != GHOSTTY_MOUSE_BUTTON_UNKNOWN);
    ghostty_mouse_encoder_set(t->mouse_enc, GHOSTTY_MOUSE_ENCODER_OPT_ANY_BUTTON_PRESSED, &held);
    ghostty_mouse_event_set_action(t->mouse_ev, action);
    ghostty_mouse_event_set_button(t->mouse_ev, button);
    ghostty_mouse_event_set_mods(t->mouse_ev, (GhosttyMods)mods);
    GhosttyMousePosition pos;
    pos.x = x;
    pos.y = y;
    ghostty_mouse_event_set_position(t->mouse_ev, pos);
    uint8_t buf[128];
    size_t written = 0;
    if (ghostty_mouse_encoder_encode(t->mouse_enc, t->mouse_ev, buf, sizeof(buf), &written) == GHOSTTY_SUCCESS && written > 0) {
        pty_send(t, buf, written);
    }
}

uint32_t odit_term_spawn(const char *cwd, int cwd_len, const char *shell, int shell_len, int cols, int rows) {
    signal(SIGPIPE, SIG_IGN);
    uint32_t handle = 0;
    for (uint32_t i = 0; i < MAX_TERMS; i++) {
        if (!g_terms[i].in_use) { handle = i + 1; break; }
    }
    if (handle == 0) return 0;

    char shell_buf[512];
    if (shell && shell_len > 0 && shell_len < (int)sizeof(shell_buf)) {
        memcpy(shell_buf, shell, (size_t)shell_len);
        shell_buf[shell_len] = 0;
    } else {
        const char *env = getenv("SHELL");
        if (!env || !env[0]) env = "/bin/zsh";
        snprintf(shell_buf, sizeof(shell_buf), "%s", env);
    }
    char cwd_buf[1024];
    cwd_buf[0] = 0;
    if (cwd && cwd_len > 0 && cwd_len < (int)sizeof(cwd_buf)) {
        memcpy(cwd_buf, cwd, (size_t)cwd_len);
        cwd_buf[cwd_len] = 0;
    }

    cols = clamp_dim(cols, 2, MAX_COLS);
    rows = clamp_dim(rows, 2, MAX_ROWS);

    Term *t = &g_terms[handle - 1];
    memset(t, 0, sizeof(*t));
    t->fd = -1;
    t->cols = cols;
    t->rows = rows;
    t->cell_w = 8;
    t->cell_h = 16;

    if (ghostty_terminal_new(NULL, &t->terminal, (uint16_t)cols, (uint16_t)rows) != GHOSTTY_SUCCESS) return 0;
    if (ghostty_render_state_new(NULL, &t->render) != GHOSTTY_SUCCESS) {
        ghostty_terminal_free(t->terminal);
        return 0;
    }
    ghostty_render_state_row_iterator_new(NULL, &t->rows_iter);
    ghostty_render_state_row_cells_new(NULL, &t->row_cells);
    ghostty_key_encoder_new(NULL, &t->key_enc);
    ghostty_key_event_new(NULL, &t->key_ev);
    if (ghostty_mouse_encoder_new(NULL, &t->mouse_enc) == GHOSTTY_SUCCESS &&
        ghostty_mouse_event_new(NULL, &t->mouse_ev) == GHOSTTY_SUCCESS) {
        t->mouse_ready = 1;
        bool track = true;
        ghostty_mouse_encoder_set(t->mouse_enc, GHOSTTY_MOUSE_ENCODER_OPT_TRACK_LAST_CELL, &track);
    }

    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_USERDATA, t);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_WRITE_PTY, (void *)on_write_pty);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_BELL, (void *)on_bell);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED, (void *)on_title);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_SIZE, (void *)on_size);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_CLIPBOARD_WRITE, (void *)on_clip_write);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_CLIPBOARD_READ, (void *)on_clip_read);
    ghostty_terminal_resize(t->terminal, (uint16_t)cols, (uint16_t)rows, 8, 16);

    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    int fd = -1;
    pid_t pid = forkpty(&fd, NULL, NULL, &ws);
    if (pid < 0) {
        ghostty_terminal_free(t->terminal);
        ghostty_render_state_free(t->render);
        memset(t, 0, sizeof(*t));
        return 0;
    }
    if (pid == 0) {
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, NULL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        const char *lang = getenv("LANG");
        if (!lang || !lang[0]) setenv("LANG", "en_US.UTF-8", 1);
        if (cwd_buf[0] && chdir(cwd_buf) != 0) _exit(126);
        execlp(shell_buf, shell_buf, (char *)NULL);
        _exit(127);
    }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    t->in_use = 1;
    t->fd = fd;
    t->pid = pid;
    t->state = 1;
    return handle;
}

int odit_term_set_colors(uint32_t handle, const uint32_t *rgba, int count) {
    Term *t = term_get(handle);
    if (!t || !rgba || count < 19) return -1;
    if (t->theme_ready && memcmp(t->theme_rgba, rgba, sizeof(t->theme_rgba)) == 0) return 0;
    memcpy(t->theme_rgba, rgba, sizeof(t->theme_rgba));
    t->theme_ready = 1;
    GhosttyColorRgb fg = unpack_rgb(rgba[0]);
    GhosttyColorRgb bg = unpack_rgb(rgba[1]);
    GhosttyColorRgb cursor = unpack_rgb(rgba[2]);
    GhosttyColorRgb ansi[16];
    for (int i = 0; i < 16; i++) ansi[i] = unpack_rgb(rgba[3 + i]);
    GhosttyColorRgb pal[256];
    fill_xterm_palette(pal, ansi);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_COLOR_FOREGROUND, &fg);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_COLOR_BACKGROUND, &bg);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_COLOR_CURSOR, &cursor);
    ghostty_terminal_set(t->terminal, GHOSTTY_TERMINAL_OPT_COLOR_PALETTE, pal);
    t->dirty = 1;
    return 1;
}

int odit_term_resize(uint32_t handle, int cols, int rows, int cell_w, int cell_h) {
    Term *t = term_get(handle);
    if (!t) return -1;
    cols = clamp_dim(cols, 2, MAX_COLS);
    rows = clamp_dim(rows, 2, MAX_ROWS);
    if (cell_w < 1) cell_w = 1;
    if (cell_h < 1) cell_h = 1;
    if (t->cols == cols && t->rows == rows && t->cell_w == cell_w && t->cell_h == cell_h) return 0;
    t->cols = cols;
    t->rows = rows;
    t->cell_w = cell_w;
    t->cell_h = cell_h;
    t->sel_on = 0;
    ghostty_terminal_resize(t->terminal, (uint16_t)cols, (uint16_t)rows, (uint32_t)cell_w, (uint32_t)cell_h);
    term_apply_winsize(t);
    t->dirty = 1;
    return 0;
}

int odit_term_kill(uint32_t handle) {
    Term *t = term_get(handle);
    if (!t) return -1;
    if (t->state == 1 && t->pid > 0) {
        kill(-t->pid, SIGHUP);
        kill(t->pid, SIGHUP);
        int status = 0;
        for (int i = 0; i < 20; i++) {
            if (waitpid(t->pid, &status, WNOHANG) != 0) break;
            usleep(5000);
        }
        if (waitpid(t->pid, &status, WNOHANG) == 0) {
            kill(-t->pid, SIGKILL);
            kill(t->pid, SIGKILL);
            waitpid(t->pid, &status, 0);
        }
    }
    if (t->fd >= 0) close(t->fd);
    if (t->terminal) ghostty_terminal_free(t->terminal);
    if (t->render) ghostty_render_state_free(t->render);
    if (t->rows_iter) ghostty_render_state_row_iterator_free(t->rows_iter);
    if (t->row_cells) ghostty_render_state_row_cells_free(t->row_cells);
    if (t->key_enc) ghostty_key_encoder_free(t->key_enc);
    if (t->key_ev) ghostty_key_event_free(t->key_ev);
    if (t->mouse_enc) ghostty_mouse_encoder_free(t->mouse_enc);
    if (t->mouse_ev) ghostty_mouse_event_free(t->mouse_ev);
    free(t->wq);
    memset(t, 0, sizeof(*t));
    return 0;
}

uint32_t odit_term_poll(uint32_t handle, int32_t *out_exit) {
    Term *t = term_get(handle);
    if (!t) return 0;
    reap_term(t);
    if (out_exit) *out_exit = t->exit_code;
    return (uint32_t)t->state;
}

int odit_term_write(uint32_t handle, const uint8_t *text, int len) {
    Term *t = term_get(handle);
    if (!t || !text || len <= 0) return -1;
    pty_send(t, text, (size_t)len);
    return len;
}

int odit_term_paste(uint32_t handle, const uint8_t *text, int len) {
    Term *t = term_get(handle);
    if (!t || !text || len <= 0) return -1;
    GhosttyString mime;
    mime.ptr = (const uint8_t *)"text/plain";
    mime.len = 10;
    GhosttyPaste paste = GHOSTTY_INIT_SIZED(GhosttyPaste);
    paste.location = GHOSTTY_CLIPBOARD_LOCATION_STANDARD;
    paste.source = GHOSTTY_PASTE_SOURCE_CLIPBOARD;
    paste.mimes = &mime;
    paste.mimes_len = 1;
    paste.reader.read = paste_read;
    paste.reader.userdata = t;
    paste.allow_unsafe = true;
    t->paste_ptr = text;
    t->paste_len = len;
    bool pasted = false;
    GhosttyResult rc = ghostty_terminal_paste(t->terminal, &paste, &pasted);
    t->paste_ptr = NULL;
    t->paste_len = 0;
    return rc == GHOSTTY_SUCCESS ? len : -1;
}

int odit_term_key(uint32_t handle, int rl_key, int action, int mods, const uint8_t *utf8, int utf8_len) {
    Term *t = term_get(handle);
    if (!t || !t->key_enc || !t->key_ev) return 0;
    if (mods & GHOSTTY_MODS_SUPER) return 0;
    sync_key_encoder(t);
    GhosttyKey gkey = raylib_to_ghostty(rl_key);
    GhosttyKeyAction act = GHOSTTY_KEY_ACTION_RELEASE;
    if (action == 1) act = GHOSTTY_KEY_ACTION_PRESS;
    else if (action == 2) act = GHOSTTY_KEY_ACTION_REPEAT;

    int consumed = 0;
    if (gkey != GHOSTTY_KEY_UNIDENTIFIED) {
        ghostty_key_event_set_key(t->key_ev, gkey);
        ghostty_key_event_set_action(t->key_ev, act);
        ghostty_key_event_set_mods(t->key_ev, (GhosttyMods)mods);
        uint32_t ucp = unshifted_cp(rl_key);
        ghostty_key_event_set_unshifted_codepoint(t->key_ev, ucp);
        GhosttyMods consumed_mods = 0;
        if (ucp != 0 && (mods & GHOSTTY_MODS_SHIFT)) consumed_mods |= GHOSTTY_MODS_SHIFT;
        ghostty_key_event_set_consumed_mods(t->key_ev, consumed_mods);
        int use_text = act != GHOSTTY_KEY_ACTION_RELEASE && utf8 && utf8_len > 0 &&
                       (mods & (GHOSTTY_MODS_CTRL | GHOSTTY_MODS_ALT | GHOSTTY_MODS_SUPER)) == 0;
        if (use_text) {
            GhosttyString s;
            s.ptr = utf8;
            s.len = (size_t)utf8_len;
            ghostty_key_event_set_utf8(t->key_ev, s);
        } else {
            GhosttyString empty = {0};
            ghostty_key_event_set_utf8(t->key_ev, empty);
        }
        uint8_t buf[128];
        size_t written = 0;
        if (ghostty_key_encoder_encode(t->key_enc, t->key_ev, buf, sizeof(buf), &written) == GHOSTTY_SUCCESS && written > 0) {
            pty_send(t, buf, written);
            if (use_text) consumed = 1;
        }
    } else if (act != GHOSTTY_KEY_ACTION_RELEASE && utf8 && utf8_len > 0 &&
               (mods & (GHOSTTY_MODS_CTRL | GHOSTTY_MODS_ALT | GHOSTTY_MODS_SUPER)) == 0) {
        pty_send(t, utf8, (size_t)utf8_len);
        consumed = 1;
    }
    return consumed;
}

int odit_term_pointer(uint32_t handle, int x, int y, int cell_w, int cell_h, int grid_w, int grid_h,
                      int down_mask, int pressed_mask, int released_mask, int wheel, int mods, int flags) {
    (void)grid_w;
    (void)grid_h;
    Term *t = term_get(handle);
    if (!t) return -1;
    if (cell_w > 0) t->cell_w = cell_w;
    if (cell_h > 0) t->cell_h = cell_h;
    int inside = flags & 1;
    int focused = flags & 2;
    if (!focused && !t->dragging) return 0;

    bool tracking = false;
    ghostty_terminal_get(t->terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    t->mouse_tracking = tracking ? 1 : 0;

    if (t->mouse_tracking && t->mouse_ready) {
        GhosttyMouseButton buttons[3] = { GHOSTTY_MOUSE_BUTTON_LEFT, GHOSTTY_MOUSE_BUTTON_RIGHT, GHOSTTY_MOUSE_BUTTON_MIDDLE };
        for (int i = 0; i < 3; i++) {
            int bit = 1 << i;
            if (pressed_mask & bit) encode_mouse(t, GHOSTTY_MOUSE_ACTION_PRESS, buttons[i], mods, (float)x, (float)y);
            if (released_mask & bit) encode_mouse(t, GHOSTTY_MOUSE_ACTION_RELEASE, buttons[i], mods, (float)x, (float)y);
        }
        if (down_mask && inside) encode_mouse(t, GHOSTTY_MOUSE_ACTION_MOTION, GHOSTTY_MOUSE_BUTTON_LEFT, mods, (float)x, (float)y);
        if (wheel != 0 && inside) {
            GhosttyMouseButton b = wheel > 0 ? GHOSTTY_MOUSE_BUTTON_FOUR : GHOSTTY_MOUSE_BUTTON_FIVE;
            encode_mouse(t, GHOSTTY_MOUSE_ACTION_PRESS, b, mods, (float)x, (float)y);
            encode_mouse(t, GHOSTTY_MOUSE_ACTION_RELEASE, b, mods, (float)x, (float)y);
        }
        return 1;
    }

    if (wheel != 0 && inside) {
        GhosttyTerminalScrollViewport sv;
        memset(&sv, 0, sizeof(sv));
        sv.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA;
        sv.value.delta = (intptr_t)(-3 * wheel);
        ghostty_terminal_scroll_viewport(t->terminal, sv);
        t->sel_on = 0;
        t->dirty = 1;
    }

    int col = 0, row = 0;
    int have = cell_at(t, x, y, &col, &row);
    if ((pressed_mask & 1) && inside && have) {
        uint64_t now = mono_ns();
        int dbl = t->last_click_r == row && t->last_click_c == col && (now - t->last_click_ns) < 400000000ull;
        t->last_click_ns = now;
        t->last_click_r = row;
        t->last_click_c = col;
        t->dragging = 1;
        if (dbl) {
            select_word(t, row, col);
        } else {
            t->sel_on = 1;
            t->sel_r0 = t->sel_r1 = row;
            t->sel_c0 = t->sel_c1 = col;
        }
        t->dirty = 1;
    } else if (t->dragging && (down_mask & 1) && have) {
        t->sel_r1 = row;
        t->sel_c1 = col;
        t->sel_on = 1;
        t->dirty = 1;
    }
    if (released_mask & 1) t->dragging = 0;
    return 0;
}

int odit_term_info(uint32_t handle, OditTermInfo *out) {
    Term *t = term_get(handle);
    if (!t || !out) return -1;
    memset(out, 0, sizeof(*out));
    out->cols = (uint32_t)t->cols;
    out->rows = (uint32_t)t->rows;
    out->bell = (uint32_t)t->bell;
    out->dirty = (uint32_t)t->dirty;
    t->bell = 0;
    t->dirty = 0;
    uint16_t cx = 0, cy = 0;
    bool vis = true, blink = true, tracking = false;
    ghostty_terminal_get(t->terminal, GHOSTTY_TERMINAL_DATA_CURSOR_X, &cx);
    ghostty_terminal_get(t->terminal, GHOSTTY_TERMINAL_DATA_CURSOR_Y, &cy);
    ghostty_terminal_get(t->terminal, GHOSTTY_TERMINAL_DATA_CURSOR_VISIBLE, &vis);
    ghostty_terminal_get(t->terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    if (t->render) {
        ghostty_render_state_update(t->render, t->terminal);
        bool has = false;
        ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_CURSOR_VIEWPORT_HAS_VALUE, &has);
        if (has) {
            ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_CURSOR_VIEWPORT_X, &cx);
            ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_CURSOR_VIEWPORT_Y, &cy);
        }
        ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_CURSOR_VISIBLE, &vis);
        ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_CURSOR_BLINKING, &blink);
        GhosttyColorRgb fg = {192, 202, 245};
        GhosttyColorRgb bg = {26, 27, 38};
        GhosttyColorRgb cur = {192, 202, 245};
        ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_COLOR_FOREGROUND, &fg);
        ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_COLOR_BACKGROUND, &bg);
        if (ghostty_render_state_get(t->render, GHOSTTY_RENDER_STATE_DATA_COLOR_CURSOR, &cur) != GHOSTTY_SUCCESS) cur = fg;
        out->fg = pack_rgb(fg);
        out->bg = pack_rgb(bg);
        out->cursor_color = pack_rgb(cur);
    }
    out->cursor_x = cx;
    out->cursor_y = cy;
    out->cursor_visible = vis ? 1u : 0u;
    out->cursor_blink = blink ? 1u : 0u;
    out->mouse_tracking = tracking ? 1u : 0u;
    t->mouse_tracking = tracking ? 1 : 0;
    return 0;
}

int odit_term_cells(uint32_t handle, OditTermCell *out, int cap) {
    Term *t = term_get(handle);
    if (!t) return -1;
    int count = 0;
    fill_cells(t, out, cap, &count);
    return count;
}

int odit_term_title(uint32_t handle, char *out, int cap) {
    Term *t = term_get(handle);
    if (!t) return -1;
    if (!out || cap <= 0) return t->title_len;
    int n = t->title_len;
    if (n > cap) n = cap;
    if (n > 0) memcpy(out, t->title, (size_t)n);
    return n;
}

int odit_term_copy(uint32_t handle, char *out, int cap) {
    Term *t = term_get(handle);
    if (!t || !t->sel_on || t->cols <= 0 || t->rows <= 0) return 0;
    int total = t->cols * t->rows;
    OditTermCell *cells = (OditTermCell *)malloc(sizeof(OditTermCell) * (size_t)total);
    if (!cells) return -1;
    int count = 0;
    fill_cells(t, cells, total, &count);
    int r0 = t->sel_r0, c0 = t->sel_c0, r1 = t->sel_r1, c1 = t->sel_c1;
    if (r0 > r1 || (r0 == r1 && c0 > c1)) {
        int tr = r0, tc = c0;
        r0 = r1; c0 = c1;
        r1 = tr; c1 = tc;
    }
    char *tmp = (char *)malloc((size_t)count * 16 + (size_t)t->rows + 1);
    if (!tmp) { free(cells); return -1; }
    int n = 0;
    for (int r = r0; r <= r1 && r < t->rows; r++) {
        int from = (r == r0) ? c0 : 0;
        int to = (r == r1) ? c1 : t->cols - 1;
        for (int c = from; c <= to && c < t->cols; c++) {
            int idx = r * t->cols + c;
            if (idx < 0 || idx >= count) continue;
            OditTermCell *cell = &cells[idx];
            if (cell->flags & ODIT_CELL_SPACER) continue;
            if (cell->utf8_len == 0) {
                if (n < (int)(count * 16)) tmp[n++] = ' ';
                continue;
            }
            int take = (int)cell->utf8_len;
            if (take > 16) take = 16;
            if (n + take < (int)(count * 16)) {
                memcpy(tmp + n, cell->utf8_words, (size_t)take);
                n += take;
            }
        }
        if (r < r1) tmp[n++] = '\n';
    }
    free(cells);
    if (!out || cap <= 0) { free(tmp); return n; }
    int copy = n < cap ? n : cap;
    if (copy > 0) memcpy(out, tmp, (size_t)copy);
    free(tmp);
    return copy;
}

int odit_term_pump(void) {
    int changed = 0;
    for (int i = 0; i < MAX_TERMS; i++) {
        if (!g_terms[i].in_use) continue;
        if (read_pty(&g_terms[i])) changed = 1;
        if (g_terms[i].bell || g_terms[i].dirty) changed = 1;
    }
    return changed;
}

int odit_term_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_TERMS; i++) if (g_terms[i].in_use) n += 1;
    return n;
}

int odit_term_wait(int timeout_ms) {
    struct pollfd fds[MAX_TERMS];
    int nf = 0;
    for (int i = 0; i < MAX_TERMS; i++) {
        if (!g_terms[i].in_use || g_terms[i].fd < 0) continue;
        fds[nf].fd = g_terms[i].fd;
        fds[nf].events = POLLIN;
        fds[nf].revents = 0;
        nf += 1;
    }
    if (nf == 0) return 0;
    if (timeout_ms < 0) timeout_ms = 0;
    int rc = poll(fds, (nfds_t)nf, timeout_ms);
    return rc > 0 ? 1 : 0;
}

void odit_term_set_clipboard(const uint8_t *text, int len) {
    if (len < 0) len = 0;
    if (len > CLIP_CAP) len = CLIP_CAP;
    if (!g_host_clip) g_host_clip = (uint8_t *)malloc(CLIP_CAP);
    if (!g_host_clip) return;
    if (text && len > 0) memcpy(g_host_clip, text, (size_t)len);
    g_host_clip_len = len;
}

int odit_term_take_clipboard(char *out, int cap) {
    if (!g_osc_pending) return 0;
    int n = g_osc_clip_len;
    if (!out || cap <= 0) return n;
    g_osc_pending = 0;
    if (n > cap) n = cap;
    if (n > 0 && g_osc_clip) memcpy(out, g_osc_clip, (size_t)n);
    return n;
}

int odit_term_vt_selftest(void) {
    GhosttyTerminal terminal = NULL;
    if (ghostty_terminal_new(NULL, &terminal, 80, 24) != GHOSTTY_SUCCESS) return 1;
    const char *text = "Hello\r\n";
    ghostty_terminal_vt_write(terminal, (const uint8_t *)text, strlen(text));
    GhosttyFormatter formatter = NULL;
    if (ghostty_formatter_terminal_new(NULL, &formatter, terminal) != GHOSTTY_SUCCESS) {
        ghostty_terminal_free(terminal);
        return 2;
    }
    uint8_t *buf = NULL;
    size_t len = 0;
    GhosttyResult rc = ghostty_formatter_format_alloc(formatter, NULL, &buf, &len);
    int ok = rc == GHOSTTY_SUCCESS && buf && len >= 5 && memcmp(buf, "Hello", 5) == 0;
    if (buf) ghostty_free(NULL, buf, len);
    ghostty_formatter_free(formatter);
    ghostty_terminal_free(terminal);
    return ok ? 0 : 3;
}
