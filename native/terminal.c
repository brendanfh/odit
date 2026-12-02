#define _DARWIN_C_SOURCE
#include "terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif

#define MAX_TERMS 8
#define MAX_COLS 500
#define MAX_ROWS 200
#define CLIP_CAP (256 * 1024)

typedef struct {
    int in_use;
    int fd;
    pid_t pid;
    int state;
    int exit_code;
    int cols, rows, cell_w, cell_h;
    uint8_t *wq;
    size_t wq_len, wq_cap;
} Pty;

static Pty g_ptys[MAX_TERMS];
static uint8_t *g_host_clip = NULL;
static int g_host_clip_len = 0;
static uint8_t *g_osc_clip = NULL;
static int g_osc_clip_len = 0;
static int g_osc_pending = 0;

static Pty *pty_get(uint32_t handle) {
    if (handle == 0 || handle > MAX_TERMS) return NULL;
    Pty *t = &g_ptys[handle - 1];
    if (!t->in_use) return NULL;
    return t;
}

static int clamp_dim(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void pty_flush(Pty *t) {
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

static void apply_winsize(Pty *t) {
    if (!t || t->fd < 0) return;
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col = (unsigned short)(t->cols > 0 ? t->cols : 1);
    ws.ws_row = (unsigned short)(t->rows > 0 ? t->rows : 1);
    int cw = t->cell_w > 0 ? t->cell_w : 8;
    int ch = t->cell_h > 0 ? t->cell_h : 16;
    ws.ws_xpixel = (unsigned short)(t->cols * cw);
    ws.ws_ypixel = (unsigned short)(t->rows * ch);
    ioctl(t->fd, TIOCSWINSZ, &ws);
}

static void reap_pty(Pty *t) {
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

uint32_t odit_pty_open(const char *cwd, int cwd_len, const char *shell, int shell_len, int cols, int rows) {
    signal(SIGPIPE, SIG_IGN);
    uint32_t handle = 0;
    for (uint32_t i = 0; i < MAX_TERMS; i++) {
        if (!g_ptys[i].in_use) {
            handle = i + 1;
            break;
        }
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

    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    int fd = -1;
    pid_t pid = forkpty(&fd, NULL, NULL, &ws);
    if (pid < 0) return 0;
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

    Pty *t = &g_ptys[handle - 1];
    memset(t, 0, sizeof(*t));
    t->in_use = 1;
    t->fd = fd;
    t->pid = pid;
    t->state = 1;
    t->cols = cols;
    t->rows = rows;
    t->cell_w = 8;
    t->cell_h = 16;
    return handle;
}

int odit_pty_write(uint32_t handle, const uint8_t *data, int len) {
    Pty *t = pty_get(handle);
    if (!t || t->fd < 0 || !data || len <= 0) return -1;
    size_t off = 0;
    size_t total = (size_t)len;
    while (off < total) {
        ssize_t n = write(t->fd, data + off, total - off);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        return -1;
    }
    if (off >= total) return len;
    size_t rest = total - off;
    if (t->wq_len + rest > t->wq_cap) {
        size_t cap = t->wq_cap ? t->wq_cap * 2 : 4096;
        while (cap < t->wq_len + rest) cap *= 2;
        uint8_t *nbuf = (uint8_t *)realloc(t->wq, cap);
        if (!nbuf) return -1;
        t->wq = nbuf;
        t->wq_cap = cap;
    }
    memcpy(t->wq + t->wq_len, data + off, rest);
    t->wq_len += rest;
    return len;
}

int odit_pty_read(uint32_t handle, uint8_t *buf, int cap) {
    Pty *t = pty_get(handle);
    if (!t || !buf || cap <= 0) return -1;
    pty_flush(t);
    if (t->fd < 0) {
        reap_pty(t);
        return -1;
    }
    ssize_t n = read(t->fd, buf, (size_t)cap);
    if (n > 0) return (int)n;
    if (n == 0) {
        reap_pty(t);
        return -1;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
    reap_pty(t);
    return -1;
}

int odit_pty_resize(uint32_t handle, int cols, int rows, int cell_w, int cell_h) {
    Pty *t = pty_get(handle);
    if (!t) return -1;
    cols = clamp_dim(cols, 2, MAX_COLS);
    rows = clamp_dim(rows, 2, MAX_ROWS);
    if (cell_w < 1) cell_w = 1;
    if (cell_h < 1) cell_h = 1;
    t->cols = cols;
    t->rows = rows;
    t->cell_w = cell_w;
    t->cell_h = cell_h;
    apply_winsize(t);
    return 0;
}

int odit_pty_close(uint32_t handle) {
    Pty *t = pty_get(handle);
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
    free(t->wq);
    memset(t, 0, sizeof(*t));
    return 0;
}

uint32_t odit_pty_state(uint32_t handle, int32_t *out_exit) {
    Pty *t = pty_get(handle);
    if (!t) return 0;
    reap_pty(t);
    if (out_exit) *out_exit = t->exit_code;
    return (uint32_t)t->state;
}

int odit_pty_wait(int timeout_ms) {
    struct pollfd fds[MAX_TERMS];
    int nf = 0;
    for (int i = 0; i < MAX_TERMS; i++) {
        if (!g_ptys[i].in_use || g_ptys[i].fd < 0) continue;
        fds[nf].fd = g_ptys[i].fd;
        fds[nf].events = POLLIN;
        fds[nf].revents = 0;
        nf += 1;
    }
    if (nf == 0) return 0;
    if (timeout_ms < 0) timeout_ms = 0;
    int rc = poll(fds, (nfds_t)nf, timeout_ms);
    return rc > 0 ? 1 : 0;
}

int odit_pty_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_TERMS; i++) if (g_ptys[i].in_use) n += 1;
    return n;
}

void odit_clip_set(const uint8_t *text, int len) {
    if (len < 0) len = 0;
    if (len > CLIP_CAP) len = CLIP_CAP;
    if (!g_host_clip) g_host_clip = (uint8_t *)malloc(CLIP_CAP);
    if (!g_host_clip) return;
    if (text && len > 0) memcpy(g_host_clip, text, (size_t)len);
    g_host_clip_len = len;
}

int odit_clip_copy(uint8_t *out, int cap) {
    if (g_host_clip_len <= 0) return 0;
    if (!out || cap <= 0) return g_host_clip_len;
    int n = g_host_clip_len;
    if (n > cap) n = cap;
    memcpy(out, g_host_clip, (size_t)n);
    return n;
}

void odit_osc_set(const uint8_t *text, int len) {
    if (len < 0) len = 0;
    if (len > CLIP_CAP) len = CLIP_CAP;
    if (!g_osc_clip) g_osc_clip = (uint8_t *)malloc(CLIP_CAP);
    if (!g_osc_clip) return;
    if (text && len > 0) memcpy(g_osc_clip, text, (size_t)len);
    g_osc_clip_len = len;
    g_osc_pending = len > 0 ? 1 : 0;
}

int odit_osc_take(uint8_t *out, int cap) {
    if (!g_osc_pending || g_osc_clip_len <= 0) return 0;
    if (!out || cap <= 0) return g_osc_clip_len;
    int n = g_osc_clip_len;
    if (n > cap) n = cap;
    memcpy(out, g_osc_clip, (size_t)n);
    g_osc_pending = 0;
    g_osc_clip_len = 0;
    return n;
}
