// Host PTY sessions. The VT parser is the committed ghostty-vt.o object,
// linked into the Onyx host. This file only owns the operating-system pty.
#ifndef ODIT_TERMINAL_H
#define ODIT_TERMINAL_H

#include <stdint.h>

// Returns a 1-based handle, or 0 on failure.
uint32_t odit_pty_open(const char *cwd, int cwd_len, const char *shell, int shell_len, int cols, int rows);
int odit_pty_write(uint32_t handle, const uint8_t *data, int len);
// One non-blocking read. >0 bytes, 0 if nothing is waiting, -1 if the pty closed.
int odit_pty_read(uint32_t handle, uint8_t *buf, int cap);
int odit_pty_resize(uint32_t handle, int cols, int rows, int cell_w, int cell_h);
int odit_pty_close(uint32_t handle);
// 0 invalid, 1 running, 2 exited.
uint32_t odit_pty_state(uint32_t handle, int32_t *out_exit);
int odit_pty_wait(int timeout_ms);
int odit_pty_count(void);

void odit_clip_set(const uint8_t *text, int len);
// Copies up to cap bytes. Returns the stored length. out may be NULL to query.
int odit_clip_copy(uint8_t *out, int cap);
void odit_osc_set(const uint8_t *text, int len);
// If out is NULL, returns the pending length without clearing. Otherwise copies
// and clears. Returns 0 when nothing is pending.
int odit_osc_take(uint8_t *out, int cap);

#endif
