// Host-side terminal sessions: PTY + libghostty-vt. The Onyx host draws cells
// and feeds Raylib key events; plugins only hold a session handle.
#ifndef ODIT_TERMINAL_H
#define ODIT_TERMINAL_H

#include <stdint.h>

#define ODIT_CELL_BOLD       (1u << 0)
#define ODIT_CELL_ITALIC     (1u << 1)
#define ODIT_CELL_FAINT      (1u << 2)
#define ODIT_CELL_INVERSE    (1u << 3)
#define ODIT_CELL_UNDERLINE  (1u << 4)
#define ODIT_CELL_STRIKE     (1u << 5)
#define ODIT_CELL_WIDE       (1u << 6)
#define ODIT_CELL_SPACER     (1u << 7)
#define ODIT_CELL_SELECTED   (1u << 8)
#define ODIT_CELL_INVISIBLE  (1u << 9)

// 8 x u32. utf8 bytes live in utf8_words, little-endian, utf8_len bytes.
typedef struct {
    uint32_t fg;
    uint32_t bg;
    uint32_t flags;
    uint32_t utf8_len;
    uint32_t utf8_words[4];
} OditTermCell;

typedef struct {
    uint32_t cols;
    uint32_t rows;
    uint32_t cursor_x;
    uint32_t cursor_y;
    uint32_t cursor_visible;
    uint32_t cursor_blink;
    uint32_t mouse_tracking;
    uint32_t fg;
    uint32_t bg;
    uint32_t cursor_color;
    uint32_t bell;   // 1 if a BEL arrived since the previous info call
    uint32_t dirty;  // 1 if PTY output was applied since the previous info call
} OditTermInfo;

// Returns a 1-based handle, or 0 on failure.
uint32_t odit_term_spawn(const char *cwd, int cwd_len, const char *shell, int shell_len, int cols, int rows);
int odit_term_resize(uint32_t handle, int cols, int rows, int cell_w, int cell_h);
int odit_term_kill(uint32_t handle);
// ProcState-style: 0 invalid, 1 running, 2 exited.
uint32_t odit_term_poll(uint32_t handle, int32_t *out_exit);
int odit_term_paste(uint32_t handle, const uint8_t *text, int len);
int odit_term_write(uint32_t handle, const uint8_t *text, int len);
// action: 0 release, 1 press, 2 repeat. mods match GhosttyMods / abi.KeyMod.
// Returns 1 if utf8 was consumed.
int odit_term_key(uint32_t handle, int rl_key, int action, int mods, const uint8_t *utf8, int utf8_len);
// wheel is +1/-1/0. flags bit0 = pointer inside grid, bit1 = pane focused.
int odit_term_pointer(uint32_t handle, int x, int y, int cell_w, int cell_h, int grid_w, int grid_h,
                      int down_mask, int pressed_mask, int released_mask, int wheel, int mods, int flags);
int odit_term_info(uint32_t handle, OditTermInfo *out);
// Writes up to cap cells. Returns the cell count (cols * rows), or -1.
int odit_term_cells(uint32_t handle, OditTermCell *out, int cap);
int odit_term_title(uint32_t handle, char *out, int cap);
int odit_term_copy(uint32_t handle, char *out, int cap);
// Read every session. Returns 1 if any screen changed or a bell fired.
int odit_term_pump(void);
int odit_term_count(void);
// Block until a PTY is readable or timeout_ms elapses. Returns 1 if readable.
int odit_term_wait(int timeout_ms);
// rgba length 19: fg, bg, cursor, then ANSI 0..15. No-op when unchanged.
int odit_term_set_colors(uint32_t handle, const uint32_t *rgba, int count);
void odit_term_set_clipboard(const uint8_t *text, int len);
// Copies a pending OSC 52 write into out and clears it. Returns length, or 0.
int odit_term_take_clipboard(char *out, int cap);
// 0 if libghostty can parse a plain string into a grid.
int odit_term_vt_selftest(void);

#endif
