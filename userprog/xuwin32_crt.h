#ifndef XUWIN32_CRT_H
#define XUWIN32_CRT_H

#include "xurt_math.h"
#include "xurt_alloc.h"

/* Extended Windows UCRT (api-ms-win-crt-* / msvcrt), KERNEL32, and SHLWAPI
 * translator routines mapped onto XuOS native syscalls.
 * All exported functions use MSAPI (__attribute__((ms_abi))).
 */

#define WIN_SYS_EXIT_PROCESS    0x04000001ULL
#define WIN_SYS_VIRTUAL_FREE    0x04000006ULL
#define WIN_SYS_GET_CMD_LINE_A  0x04000008ULL
#define WIN_SYS_SET_FILE_PTR_EX 0x0400000CULL
#define WIN_SYS_GET_FILE_SIZE_EX 0x0400000DULL
#define WIN_SYS_QPC             0x0400000EULL
#define WIN_SYS_GET_SYS_TIME_FT 0x04000010ULL
#define WIN_SYS_GET_CUR_PID     0x04000012ULL
#define WIN_SYS_DELETE_FILE_A   0x04000020ULL
#define WIN_SYS_GET_CMD_LINE_W  0x04000029ULL
#define WIN_SYS_MOVE_FILE_A     0x0400002AULL
#define WIN_SYS_CREATE_THREAD   0x0400002BULL
#define WIN_SYS_EXIT_THREAD     0x0400002CULL
#define WIN_SYS_FUTEX_WAIT      0x0400002DULL
#define WIN_SYS_FUTEX_WAKE      0x0400002EULL
#define WIN_SYS_GET_CUR_TID     0x0400002FULL
#define WIN_SYS_SURF_CREATE     0x04000030ULL
#define WIN_SYS_SURF_COMMIT     0x04000031ULL
#define WIN_SYS_SURF_POLL       0x04000032ULL
#define WIN_SYS_SURF_DESTROY    0x04000033ULL
#define WIN_SYS_SOCK_OP         0x04000034ULL
#define WIN_SYS_AUDIO_WRITE     0x04000035ULL
#define WIN_SYS_LOAD_LIBRARY    0x04000036ULL
#define WIN_SYS_GET_PROC_ADDR   0x04000037ULL
#define WIN_SYS_FREE_LIBRARY    0x04000038ULL
#define WIN_SYS_GPU3D_OP        0x04000039ULL

extern int xuwin_setjmp(void *buf, void *frame);
extern void xuwin_longjmp(void *buf, int val);
extern void xuwin_thread_tramp(void) __attribute__((visibility("hidden")));

/* ---------- Thread-safe coalescing allocator backed by VirtualAlloc ---------- */
static XurtHeap g_win_heap = { 0, NULL, l_mmap };

static MSAPI void *wc_malloc(size_t sz) { return xurt_malloc(&g_win_heap, sz); }
static MSAPI void *wc_calloc(size_t n, size_t sz) { return xurt_calloc(&g_win_heap, n, sz); }
static MSAPI void *wc_realloc(void *ptr, size_t sz) { return xurt_realloc(&g_win_heap, ptr, sz); }
static MSAPI void wc_free(void *ptr) { xurt_free(&g_win_heap, ptr); }

/* ---------- Argv / Environment ---------- */
#define WCRT_MAX_ARGS 32
static int g_wcrt_argv_init = 0;
static int g_wcrt_argc = 0;
static char g_wcrt_rawcmd[512];
static char g_wcrt_cmdbuf[512];
static char *g_wcrt_argv[WCRT_MAX_ARGS];
static uint16_t g_wcrt_wcmdbuf[512];
static uint16_t *g_wcrt_wargv[WCRT_MAX_ARGS];
static char *g_wcrt_envp[] = { "HOME=/", "PATH=/bin", "TEMP=/tmp", "TMP=/tmp", NULL };
static uint16_t g_wcrt_wenv_0[] = { 'H','O','M','E','=','/',0 };
static uint16_t *g_wcrt_wenvp[] = { g_wcrt_wenv_0, NULL };
static int g_wcrt_errno = 0;
static int g_wcrt_commode = 0;
static int g_wcrt_fmode = 0x8000; /* _O_BINARY */
static int g_wcrt_daylight = 0;
static long g_wcrt_timezone = 0;
static char g_wcrt_tz0[] = "UTC";
static char *g_wcrt_tzname[2] = { g_wcrt_tz0, g_wcrt_tz0 };

static void wc_ensure_argv(void) {
    if (g_wcrt_argv_init) return;
    g_wcrt_argv_init = 1;
    const char *cl = (const char *)(uintptr_t)xuwin_syscall6(WIN_SYS_GET_CMD_LINE_A, 0, 0, 0, 0, 0, 0);
    if (!cl || !cl[0]) cl = "windows_app.exe";
    w_strncpy(g_wcrt_rawcmd, cl, sizeof(g_wcrt_rawcmd) - 1);
    g_wcrt_rawcmd[sizeof(g_wcrt_rawcmd) - 1] = 0;
    size_t out = 0, wout = 0;
    g_wcrt_argc = 0;
    while (*cl && g_wcrt_argc < WCRT_MAX_ARGS - 1) {
        while (*cl == ' ' || *cl == '\t') cl++;
        if (!*cl) break;
        g_wcrt_argv[g_wcrt_argc] = &g_wcrt_cmdbuf[out];
        g_wcrt_wargv[g_wcrt_argc] = &g_wcrt_wcmdbuf[wout];
        int inq = 0;
        while (*cl && (inq || (*cl != ' ' && *cl != '\t'))) {
            if (*cl == '\\' && cl[1] == '"') {
                if (out + 1 < sizeof(g_wcrt_cmdbuf)) { g_wcrt_cmdbuf[out++] = '"'; g_wcrt_wcmdbuf[wout++] = '"'; }
                cl += 2;
            } else if (*cl == '"') {
                inq = !inq; cl++;
            } else {
                if (out + 1 < sizeof(g_wcrt_cmdbuf)) { g_wcrt_cmdbuf[out++] = *cl; g_wcrt_wcmdbuf[wout++] = (uint8_t)*cl; }
                cl++;
            }
        }
        g_wcrt_cmdbuf[out++] = '\0';
        g_wcrt_wcmdbuf[wout++] = 0;
        g_wcrt_argc++;
    }
    if (g_wcrt_argc == 0) {
        w_strncpy(g_wcrt_cmdbuf, "windows_app.exe", sizeof(g_wcrt_cmdbuf) - 1);
        g_wcrt_argv[0] = g_wcrt_cmdbuf;
        for (int i = 0; g_wcrt_cmdbuf[i]; i++) g_wcrt_wcmdbuf[i] = (uint8_t)g_wcrt_cmdbuf[i];
        g_wcrt_wargv[0] = g_wcrt_wcmdbuf;
        g_wcrt_argc = 1;
    }
    g_wcrt_argv[g_wcrt_argc] = NULL;
    g_wcrt_wargv[g_wcrt_argc] = NULL;
}

static MSAPI char **wc_p_acmdln(void) { wc_ensure_argv(); static char *p = g_wcrt_rawcmd; return &p; }
static MSAPI int *wc_p_argc(void) { wc_ensure_argv(); return &g_wcrt_argc; }
static MSAPI char ***wc_p_argv(void) { wc_ensure_argv(); static char **p = g_wcrt_argv; return &p; }
static MSAPI uint16_t ***wc_p_wargv(void) { wc_ensure_argv(); static uint16_t **p = g_wcrt_wargv; return &p; }
static MSAPI char ***wc_p_environ(void) { static char **p = g_wcrt_envp; return &p; }
static MSAPI uint16_t ***wc_p_wenviron(void) { static uint16_t **p = g_wcrt_wenvp; return &p; }
static MSAPI int *wc_p_commode(void) { return &g_wcrt_commode; }
static MSAPI int *wc_p_fmode(void) { return &g_wcrt_fmode; }
static MSAPI int *wc_errno(void) { return &g_wcrt_errno; }
static MSAPI int *wc_daylight(void) { return &g_wcrt_daylight; }
static MSAPI long *wc_timezone(void) { return &g_wcrt_timezone; }
static MSAPI char **wc_tzname(void) { return g_wcrt_tzname; }
static MSAPI int wc_ret0(void) { return 0; }
static MSAPI int wc_ret1(void) { return 1; }
static MSAPI void wc_nop(void) {}
typedef void (MSAPI *WcrtInitFn)(void);
typedef int  (MSAPI *WcrtInitEFn)(void);
static MSAPI void wc_initterm(WcrtInitFn *a, WcrtInitFn *b) {
    if (!a || !b) return;
    while (a < b) { if (*a) (*a)(); a++; }
}
static MSAPI int wc_initterm_e(WcrtInitEFn *a, WcrtInitEFn *b) {
    if (!a || !b) return 0;
    while (a < b) { if (*a) { int r = (*a)(); if (r != 0) return r; } a++; }
    return 0;
}
static MSAPI void wc_exit(int code) {
    xuwin_syscall6(WIN_SYS_EXIT_PROCESS, (uint64_t)(uint32_t)code, 0, 0, 0, 0, 0);
    for (;;) {}
}
static MSAPI void wc_abort(void) { w_puts("[XUWIN32] abort()\n"); wc_exit(134); }
static MSAPI void wc_assert_fn(const char *expr, const char *file, unsigned line) {
    (void)line;
    w_puts("[XUWIN32] assert failed: ");
    if (expr) w_puts(expr);
    if (file) { w_puts(" @ "); w_puts(file); }
    w_puts("\n");
    wc_abort();
}
static MSAPI void wk_GetStartupInfoA(void *si) {
    if (si) { w_memset(si, 0, 104); *(uint32_t *)si = 104; }
}
static MSAPI double wc_atof(const char *s) {
    if (!s) return 0.0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    double sign = 1.0;
    if (*s == '-') { sign = -1.0; s++; }
    else if (*s == '+') s++;
    double v = 0.0;
    while (*s >= '0' && *s <= '9') { v = v * 10.0 + (double)(*s - '0'); s++; }
    if (*s == '.') {
        s++;
        double f = 0.1;
        while (*s >= '0' && *s <= '9') { v += (double)(*s - '0') * f; f *= 0.1; s++; }
    }
    if (*s == 'e' || *s == 'E') {
        s++;
        int es = 1;
        if (*s == '-') { es = -1; s++; }
        else if (*s == '+') s++;
        int e = 0;
        while (*s >= '0' && *s <= '9') { e = e * 10 + (*s - '0'); s++; }
        double p = 1.0;
        for (int i = 0; i < e && i < 308; i++) p *= 10.0;
        v = (es > 0) ? (v * p) : (v / p);
    }
    return sign * v;
}
static MSAPI int wc_c_specific_handler(void *a, void *b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; return 1; }
static MSAPI void *wc_signal(int sig, void *fn) { (void)sig; (void)fn; return NULL; }
static MSAPI int wc_raise(int sig) { (void)sig; return 0; }
static MSAPI char *wc_getenv(const char *k) {
    if (!k) return NULL;
    if (w_strcmp(k, "HOME") == 0) return "/";
    if (w_strcmp(k, "PATH") == 0) return "/bin";
    if (w_strcmp(k, "TEMP") == 0 || w_strcmp(k, "TMP") == 0) return "/tmp";
    return NULL;
}

/* ---------- String / ctype / locale helpers ---------- */
static MSAPI void *wc_memcpy(void *d, const void *s, size_t n) { w_memcpy(d, s, n); return d; }
static MSAPI void *wc_memset(void *d, int v, size_t n) { w_memset(d, v, n); return d; }
static MSAPI void *wc_memmove(void *d, const void *s, size_t n) {
    uint8_t *dp = (uint8_t *)d; const uint8_t *sp = (const uint8_t *)s;
    if (dp < sp) { for (size_t i = 0; i < n; i++) dp[i] = sp[i]; }
    else if (dp > sp) { for (size_t i = n; i > 0; i--) dp[i - 1] = sp[i - 1]; }
    return d;
}
static MSAPI int wc_memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a, *pb = (const uint8_t *)b;
    for (size_t i = 0; i < n; i++) if (pa[i] != pb[i]) return (int)pa[i] - (int)pb[i];
    return 0;
}
static MSAPI void *wc_memchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < n; i++) if (p[i] == (uint8_t)c) return (void *)(p + i);
    return NULL;
}
static MSAPI size_t wc_strlen(const char *s) { return w_strlen(s); }
static MSAPI size_t wc_strnlen(const char *s, size_t m) { size_t n = 0; while (s && n < m && s[n]) n++; return n; }
static MSAPI size_t wc_wcslen(const uint16_t *s) { size_t n = 0; while (s && s[n]) n++; return n; }
static MSAPI size_t wc_wcsnlen(const uint16_t *s, size_t m) { size_t n = 0; while (s && n < m && s[n]) n++; return n; }
static MSAPI int wc_strcmp(const char *a, const char *b) { return w_strcmp(a, b); }
static MSAPI int wc_strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t ca = (uint8_t)a[i], cb = (uint8_t)b[i];
        if (ca != cb) return (int)ca - (int)cb;
        if (!ca) return 0;
    }
    return 0;
}
static MSAPI int wc_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static MSAPI int wc_toupper(int c) { return (c >= 'a' && c <= 'z') ? (c - 32) : c; }
static MSAPI int wc_strnicmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int ca = wc_tolower((uint8_t)a[i]), cb = wc_tolower((uint8_t)b[i]);
        if (ca != cb) return ca - cb;
        if (!ca) return 0;
    }
    return 0;
}
static MSAPI char *wc_strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) {} return r; }
static MSAPI char *wc_strncpy(char *d, const char *s, size_t n) {
    size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
static MSAPI char *wc_strchr(const char *s, int c) {
    while (s && *s) { if (*s == (char)c) return (char *)s; s++; }
    return (s && c == 0) ? (char *)s : NULL;
}
static MSAPI char *wc_strrchr(const char *s, int c) {
    const char *last = NULL;
    while (s && *s) { if (*s == (char)c) last = s; s++; }
    return (s && c == 0) ? (char *)s : (char *)last;
}
static MSAPI char *wc_strstr(const char *h, const char *n) {
    if (!h || !n) return NULL;
    size_t nl = w_strlen(n); if (nl == 0) return (char *)h;
    for (; *h; h++) if (wc_strncmp(h, n, nl) == 0) return (char *)h;
    return NULL;
}
static MSAPI size_t wc_strspn(const char *s, const char *acc) {
    size_t n = 0; while (s && s[n] && wc_strchr(acc, (uint8_t)s[n])) n++; return n;
}
static MSAPI char *wc_strpbrk(const char *s, const char *acc) {
    for (; s && *s; s++) if (wc_strchr(acc, (uint8_t)*s)) return (char *)s;
    return NULL;
}
static MSAPI char *wc_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = w_strlen(s) + 1;
    char *p = (char *)wc_malloc(n);
    if (p) w_memcpy(p, s, n);
    return p;
}
static MSAPI int wc_isalpha(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
static MSAPI int wc_isdigit(int c) { return c >= '0' && c <= '9'; }
static MSAPI int wc_isalnum(int c) { return wc_isalpha(c) || wc_isdigit(c); }
static MSAPI int wc_isxdigit(int c) { return wc_isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static MSAPI int wc_isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }
static MSAPI int wc_isupper(int c) { return c >= 'A' && c <= 'Z'; }
static MSAPI int wc_islower(int c) { return c >= 'a' && c <= 'z'; }
static MSAPI int wc_iscntrl(int c) { return (c >= 0 && c < 32) || c == 127; }
static MSAPI int wc_isprint(int c) { return c >= 32 && c < 127; }
static MSAPI int wc_isgraph(int c) { return c > 32 && c < 127; }
static MSAPI int wc_ispunct(int c) { return wc_isgraph(c) && !wc_isalnum(c); }
static MSAPI int wc_atoi(const char *s) {
    if (!s) return 0;
    while (wc_isspace((uint8_t)*s)) s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    int v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return neg ? -v : v;
}
static MSAPI char *wc_ultoa(unsigned long v, char *buf, int radix) {
    if (!buf || radix < 2 || radix > 36) return buf;
    static const char dig[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    char tmp[68]; int i = 0;
    if (v == 0) tmp[i++] = '0';
    else while (v > 0 && i < 66) { tmp[i++] = dig[v % (unsigned long)radix]; v /= (unsigned long)radix; }
    int o = 0; while (i > 0) buf[o++] = tmp[--i];
    buf[o] = 0; return buf;
}
static MSAPI size_t wc_mbrtowc(uint16_t *pwc, const char *s, size_t n, void *st) {
    (void)st; if (!s || n == 0) return 0;
    if (pwc) *pwc = (uint8_t)*s;
    return (*s == 0) ? 0 : 1;
}
static MSAPI size_t wc_wcrtomb(char *s, uint16_t wc, void *st) {
    (void)st; if (s) *s = (char)(wc & 0x7F); return 1;
}
static struct {
    char *decimal_point; char *thousands_sep; char *grouping;
    char *int_curr_symbol; char *currency_symbol; char *mon_decimal_point;
    char *mon_thousands_sep; char *mon_grouping; char *positive_sign; char *negative_sign;
} g_wc_lconv = { ".", "", "", "", "", "", "", "", "", "" };
static MSAPI void *wc_localeconv(void) { return &g_wc_lconv; }
static MSAPI char *wc_setlocale(int cat, const char *loc) { (void)cat; (void)loc; return "C"; }
static MSAPI char *wc_strerror(int e) { (void)e; return "XuOS error"; }
static MSAPI void wc_qsort(void *base, size_t nmemb, size_t size, int (MSAPI *cmp)(const void *, const void *)) {
    uint8_t *b = (uint8_t *)base; uint8_t tmp[256];
    if (!b || !cmp || size == 0 || size > sizeof(tmp)) return;
    for (size_t i = 1; i < nmemb; i++) {
        w_memcpy(tmp, b + i * size, size);
        size_t j = i;
        while (j > 0 && cmp(b + (j - 1) * size, tmp) > 0) {
            w_memcpy(b + j * size, b + (j - 1) * size, size);
            j--;
        }
        w_memcpy(b + j * size, tmp, size);
    }
}
static uint32_t g_wc_rand = 0x517CC1B7u;
static MSAPI int wc_rand(void) { g_wc_rand = g_wc_rand * 1103515245u + 12345u; return (int)((g_wc_rand >> 16) & 0x7FFF); }
static MSAPI int wc_rand_s(unsigned int *out) { if (out) *out = (unsigned int)wc_rand(); return 0; }

/* ---------- Win32 FILE* stdio pool ---------- */
#define MAX_WIN_FILES 32
typedef struct {
    int used;
    int fd;
    int eof;
    int err;
    int has_unget;
    uint8_t unget_ch;
} WinFile;
static WinFile g_win_files[MAX_WIN_FILES];

static MSAPI void *wc_iob_func(unsigned idx) {
    if (idx >= 3) return NULL;
    if (!g_win_files[idx].used) {
        g_win_files[idx].used = 1;
        g_win_files[idx].fd = (int)idx;
    }
    return &g_win_files[idx];
}
static WinFile *wc_as_file(void *s) {
    uintptr_t p = (uintptr_t)s, b = (uintptr_t)&g_win_files[0];
    if (p >= b && p < b + sizeof(g_win_files)) return (WinFile *)s;
    return NULL;
}
static int wc_file_fd(void *s) {
    WinFile *f = wc_as_file(s);
    if (f && f->used) return f->fd;
    return 1;
}
static MSAPI int wc_fileno(void *s) { return wc_file_fd(s); }
static MSAPI int wc_isatty(int fd) { (void)fd; return 0; }
static MSAPI int wc_get_osfhandle(int fd) { return fd; }
static MSAPI int wc_setmode(int fd, int mode) { (void)fd; (void)mode; return 0x8000; }
static MSAPI void wc_lock_file(void *s) { (void)s; }
static MSAPI void wc_unlock_file(void *s) { (void)s; }
static MSAPI int wc_setvbuf(void *s, char *b, int m, size_t sz) { (void)s; (void)b; (void)m; (void)sz; return 0; }
static MSAPI int wc_fflush(void *s) { (void)s; return 0; }
static MSAPI void wc_clearerr(void *s) { WinFile *f = wc_as_file(s); if (f) { f->eof = 0; f->err = 0; } }
static MSAPI int wc_feof(void *s) { WinFile *f = wc_as_file(s); return f ? f->eof : 0; }
static MSAPI int wc_ferror(void *s) { WinFile *f = wc_as_file(s); return f ? f->err : 0; }
static MSAPI void *wc_fopen(const char *path, const char *mode) {
    if (!path || !mode) return NULL;
    uint32_t access = 0x80000000u, disp = 3;
    int plus = (wc_strchr(mode, '+') != NULL);
    if (mode[0] == 'r') { access = plus ? 0xC0000000u : 0x80000000u; disp = 3; }
    else if (mode[0] == 'w') { access = 0xC0000000u; disp = 2; }
    else if (mode[0] == 'a') { access = 0xC0000000u; disp = 4; }
    int64_t h = xuwin_syscall6(WIN_SYS_CREATE_FILE_A, (uint64_t)(uintptr_t)path, access, 3, 0, disp, 0);
    if (h == -1LL) { g_wcrt_errno = 2; return NULL; }
    for (int i = 3; i < MAX_WIN_FILES; i++) {
        if (!g_win_files[i].used) {
            w_memset(&g_win_files[i], 0, sizeof(WinFile));
            g_win_files[i].used = 1;
            g_win_files[i].fd = (int)h;
            return &g_win_files[i];
        }
    }
    l_close((int)h);
    return NULL;
}
static MSAPI void *wc_wfopen(const uint16_t *wp, const uint16_t *wm) {
    char p[256], m[16]; int i = 0;
    while (wp && wp[i] && i < 255) { p[i] = (char)(wp[i] & 0x7F); i++; } p[i] = 0;
    i = 0; while (wm && wm[i] && i < 15) { m[i] = (char)(wm[i] & 0x7F); i++; } m[i] = 0;
    return wc_fopen(p, m);
}
static MSAPI void *wc_fdopen(int fd, const char *mode) {
    (void)mode;
    if (fd >= 0 && fd < 3) return wc_iob_func((unsigned)fd);
    if (fd < 0) return NULL;
    for (int i = 3; i < MAX_WIN_FILES; i++) {
        if (!g_win_files[i].used) {
            w_memset(&g_win_files[i], 0, sizeof(WinFile));
            g_win_files[i].used = 1; g_win_files[i].fd = fd;
            return &g_win_files[i];
        }
    }
    return NULL;
}
static MSAPI int wc_fclose(void *s) {
    WinFile *f = wc_as_file(s);
    if (!f || !f->used || f->fd < 3) return 0;
    l_close(f->fd); f->used = 0; return 0;
}
static MSAPI void *wc_freopen(const char *path, const char *mode, void *s) {
    if (!path || !mode) return s;
    wc_fclose(s);
    return wc_fopen(path, mode);
}
static MSAPI size_t wc_fwrite(const void *ptr, size_t size, size_t nmemb, void *s) {
    size_t tot = size * nmemb; if (!ptr || tot == 0) return 0;
    int64_t w = l_write(wc_file_fd(s), ptr, tot);
    return (w > 0 && size > 0) ? ((size_t)w / size) : 0;
}
static MSAPI size_t wc_fread(void *ptr, size_t size, size_t nmemb, void *s) {
    size_t tot = size * nmemb; if (!ptr || tot == 0) return 0;
    uint8_t *dst = (uint8_t *)ptr; size_t got = 0;
    WinFile *f = wc_as_file(s);
    if (f && f->has_unget) { dst[got++] = f->unget_ch; f->has_unget = 0; }
    if (got < tot) {
        int64_t r = l_read(wc_file_fd(s), dst + got, tot - got);
        if (r > 0) got += (size_t)r;
        else if (f) f->eof = 1;
    }
    return (size > 0) ? (got / size) : 0;
}
static MSAPI char *wc_fgets(char *buf, int n, void *s) {
    if (!buf || n <= 1) return NULL;
    int i = 0;
    while (i + 1 < n) {
        uint8_t ch = 0;
        if (wc_fread(&ch, 1, 1, s) != 1) break;
        buf[i++] = (char)ch;
        if (ch == '\n') break;
    }
    if (i == 0) return NULL;
    buf[i] = 0; return buf;
}
static MSAPI int wc_fputs(const char *str, void *s) {
    if (str) l_write(wc_file_fd(s), str, w_strlen(str));
    return 0;
}
static MSAPI int wc_puts(const char *str) {
    if (str) l_write(1, str, w_strlen(str));
    l_write(1, "\n", 1);
    return 0;
}
static MSAPI int wc_fputc(int c, void *s) { char ch = (char)c; l_write(wc_file_fd(s), &ch, 1); return c; }
static MSAPI int wc_getc(void *s) { uint8_t ch = 0; return (wc_fread(&ch, 1, 1, s) == 1) ? (int)ch : -1; }
static MSAPI int wc_ungetc(int c, void *s) {
    WinFile *f = wc_as_file(s);
    if (f && c >= 0) { f->has_unget = 1; f->unget_ch = (uint8_t)c; f->eof = 0; }
    return c;
}
static MSAPI int wc_fseek(void *s, long off, int whence) {
    WinFile *f = wc_as_file(s);
    if (!f || !f->used) return -1;
    uint64_t np = 0;
    int64_t ok = xuwin_syscall6(WIN_SYS_SET_FILE_PTR_EX, (uint64_t)f->fd, (uint64_t)(int64_t)off, (uint64_t)(uintptr_t)&np, (uint64_t)whence, 0, 0);
    if (ok) { f->eof = 0; f->has_unget = 0; return 0; }
    return -1;
}
static MSAPI long wc_ftell(void *s) {
    WinFile *f = wc_as_file(s);
    if (!f || !f->used) return -1;
    uint64_t np = 0;
    int64_t ok = xuwin_syscall6(WIN_SYS_SET_FILE_PTR_EX, (uint64_t)f->fd, 0, (uint64_t)(uintptr_t)&np, 1, 0, 0);
    return ok ? (long)np : -1;
}
static MSAPI int wc_remove(const char *p) {
    return (p && xuwin_syscall6(WIN_SYS_DELETE_FILE_A, (uint64_t)(uintptr_t)p, 0, 0, 0, 0, 0)) ? 0 : -1;
}
static MSAPI int wc_rename(const char *a, const char *b) {
    return (a && b && xuwin_syscall6(WIN_SYS_MOVE_FILE_A, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)b, 0, 0, 0, 0)) ? 0 : -1;
}
static int g_wc_tmp_seq = 0;
static MSAPI char *wc_tmpnam(char *buf) {
    static char sb[32]; char *d = buf ? buf : sb;
    int s = ++g_wc_tmp_seq;
    w_strncpy(d, "/tmp/xu_w_000000", 20);
    for (int i = 0; i < 6; i++) { d[15 - i] = (char)('0' + (s % 10)); s /= 10; }
    return d;
}
static MSAPI void *wc_tmpfile(void) { return wc_fopen(wc_tmpnam(NULL), "w+b"); }
static MSAPI int wc_open(const char *p, int of, int mode) {
    (void)mode;
    uint32_t acc = (of & 3) ? 0xC0000000u : 0x80000000u;
    uint32_t disp = (of & 0x0100) ? ((of & 0x0200) ? 2 : 4) : 3;
    return (int)xuwin_syscall6(WIN_SYS_CREATE_FILE_A, (uint64_t)(uintptr_t)p, acc, 3, 0, disp, 0);
}
static MSAPI int wc_close(int fd) { return (fd >= 3) ? l_close(fd) : 0; }
static MSAPI int wc_write_posix(int fd, const void *buf, unsigned int n) { return (int)l_write(fd, buf, n); }
static MSAPI int wc_stat64(const char *p, void *st) { (void)p; if (st) w_memset(st, 0, 56); return -1; }
static MSAPI int wc_fstat64(int fd, void *st) { (void)fd; if (st) w_memset(st, 0, 56); return -1; }
static MSAPI char *wc_fullpath(char *abs, const char *rel, size_t max) {
    if (!rel) return NULL;
    char *d = abs ? abs : (char *)wc_malloc(256);
    if (d) { w_strncpy(d, rel, max > 0 ? max - 1 : 255); d[max > 0 ? max - 1 : 255] = 0; }
    return d;
}
static MSAPI void wc_perror(const char *s) { if (s && *s) { w_puts(s); w_puts(": error\n"); } }
static MSAPI void *wc_popen(const char *c, const char *m) { (void)c; (void)m; return NULL; }
static MSAPI int wc_pclose(void *s) { (void)s; return -1; }
static MSAPI int wc_system(const char *c) { (void)c; return -1; }

/* ---------- Win64 va_list formatter (__stdio_common_v*) ---------- */
static void wc_fmt_ch(char *dst, size_t cap, size_t *pos, char c) {
    if (dst && cap > 0 && *pos + 1 < cap) dst[*pos] = c;
    (*pos)++;
}
static void wc_fmt_double(char *out, size_t cap, double v, int prec, char spec) {
    size_t p = 0;
    if (xum_isnan(v)) { const char *s = "nan"; while (*s && p + 1 < cap) out[p++] = *s++; out[p] = 0; return; }
    if (v < 0.0) { if (p + 1 < cap) out[p++] = '-'; v = -v; }
    if (xum_isinf(v)) { const char *s = "inf"; while (*s && p + 1 < cap) out[p++] = *s++; out[p] = 0; return; }
    if (prec < 0) prec = 6;
    if (prec > 12) prec = 12;
    int exp10 = 0, use_exp = (spec == 'e' || spec == 'E');
    if (spec == 'g' || spec == 'G') {
        if (v != 0.0) {
            double t = v;
            while (t >= 10.0) { t *= 0.1; exp10++; }
            while (t < 1.0) { t *= 10.0; exp10--; }
            if (exp10 < -4 || exp10 >= (prec == 0 ? 1 : prec)) use_exp = 1;
            else { prec = (prec == 0 ? 1 : prec) - 1 - exp10; if (prec < 0) prec = 0; }
        } else prec = 0;
    }
    if (use_exp && v != 0.0) {
        exp10 = 0;
        while (v >= 10.0) { v *= 0.1; exp10++; }
        while (v < 1.0) { v *= 10.0; exp10--; }
    }
    double scale = 1.0; for (int i = 0; i < prec; i++) scale *= 10.0;
    uint64_t ipart = (uint64_t)xum_floor(v);
    uint64_t fpart = (uint64_t)xum_floor((v - (double)ipart) * scale + 0.5);
    if ((double)fpart >= scale) { fpart = 0; ipart++; }
    if (use_exp && ipart >= 10) { ipart = 1; fpart = 0; exp10++; }
    char it[32]; int ii = 0;
    if (ipart == 0) it[ii++] = '0';
    else while (ipart > 0 && ii < 31) { it[ii++] = (char)('0' + (ipart % 10)); ipart /= 10; }
    while (ii > 0 && p + 1 < cap) out[p++] = it[--ii];
    if (prec > 0) {
        char ft[16]; for (int i = prec - 1; i >= 0; i--) { ft[i] = (char)('0' + (fpart % 10)); fpart /= 10; }
        int fl = prec; if (spec == 'g' || spec == 'G') while (fl > 0 && ft[fl - 1] == '0') fl--;
        if (fl > 0 && p + 1 < cap) { out[p++] = '.'; for (int i = 0; i < fl && p + 1 < cap; i++) out[p++] = ft[i]; }
    }
    if (use_exp && p + 4 < cap) {
        out[p++] = (spec == 'E' || spec == 'G') ? 'E' : 'e';
        out[p++] = (exp10 < 0) ? '-' : '+';
        if (exp10 < 0) exp10 = -exp10;
        if (exp10 < 10) out[p++] = '0';
        char et[8]; int ei = 0;
        if (exp10 == 0) et[ei++] = '0';
        else while (exp10 > 0 && ei < 7) { et[ei++] = (char)('0' + (exp10 % 10)); exp10 /= 10; }
        while (ei > 0 && p + 1 < cap) out[p++] = et[--ei];
    }
    if (cap > 0) out[p < cap ? p : cap - 1] = 0;
}

static int wc_format_va(char *dst, size_t n, const char *fmt, const uint64_t *ap) {
    size_t pos = 0, ai = 0;
    if (!fmt) { if (dst && n) dst[0] = 0; return 0; }
    while (*fmt) {
        if (*fmt != '%') { wc_fmt_ch(dst, n, &pos, *fmt++); continue; }
        fmt++;
        int left = 0, zpad = 0, plus = 0;
        while (*fmt == '-' || *fmt == '0' || *fmt == '+' || *fmt == ' ' || *fmt == '#') {
            if (*fmt == '-') left = 1; else if (*fmt == '0') zpad = 1; else if (*fmt == '+') plus = 1;
            fmt++;
        }
        int width = 0;
        if (*fmt == '*') { width = (int)(ap ? ap[ai++] : 0); fmt++; if (width < 0) { left = 1; width = -width; } }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        int prec = -1;
        if (*fmt == '.') {
            fmt++; prec = 0;
            if (*fmt == '*') { prec = (int)(ap ? ap[ai++] : 0); fmt++; if (prec < 0) prec = -1; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        int lmod = 0;
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z' || *fmt == 't' || *fmt == 'I' || *fmt == '6' || *fmt == '4') {
            if (*fmt == 'l' || *fmt == 'z' || *fmt == 'I') lmod++;
            fmt++;
        }
        char sp = *fmt ? *fmt++ : 0;
        char tmp[96]; size_t tlen = 0; const char *str = NULL;
        if (sp == '%') { tmp[0] = '%'; tlen = 1; str = tmp; }
        else if (sp == 'c') { tmp[0] = (char)(ap ? ap[ai++] : 0); tlen = 1; str = tmp; }
        else if (sp == 's') {
            str = (const char *)(uintptr_t)(ap ? ap[ai++] : 0);
            if (!str) str = "(null)";
            tlen = w_strlen(str);
            if (prec >= 0 && (size_t)prec < tlen) tlen = (size_t)prec;
        } else if (sp == 'd' || sp == 'i') {
            uint64_t raw = ap ? ap[ai++] : 0;
            int64_t v = (lmod >= 1) ? (int64_t)raw : (int64_t)(int32_t)raw;
            if (v < 0) { tmp[tlen++] = '-'; v = -v; } else if (plus) tmp[tlen++] = '+';
            char r[32]; int ri = 0; uint64_t u = (uint64_t)v;
            if (u == 0) r[ri++] = '0'; else while (u > 0 && ri < 31) { r[ri++] = (char)('0' + (u % 10)); u /= 10; }
            while (ri > 0 && tlen < sizeof(tmp) - 1) tmp[tlen++] = r[--ri];
            str = tmp;
        } else if (sp == 'u' || sp == 'x' || sp == 'X' || sp == 'o' || sp == 'p') {
            uint64_t raw = ap ? ap[ai++] : 0;
            uint64_t u = (sp == 'p' || lmod >= 1) ? raw : (uint64_t)(uint32_t)raw;
            unsigned base = (sp == 'x' || sp == 'X' || sp == 'p') ? 16u : (sp == 'o' ? 8u : 10u);
            const char *dig = (sp == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (sp == 'p') { tmp[tlen++] = '0'; tmp[tlen++] = 'x'; }
            char r[32]; int ri = 0;
            if (u == 0) r[ri++] = '0'; else while (u > 0 && ri < 31) { r[ri++] = dig[u % base]; u /= base; }
            while (ri > 0 && tlen < sizeof(tmp) - 1) tmp[tlen++] = r[--ri];
            str = tmp;
        } else if (sp == 'f' || sp == 'F' || sp == 'g' || sp == 'G' || sp == 'e' || sp == 'E' || sp == 'a' || sp == 'A') {
            union { uint64_t u; double d; } uv;
            uv.u = ap ? ap[ai++] : 0;
            wc_fmt_double(tmp, sizeof(tmp), uv.d, prec, (sp == 'a' || sp == 'A') ? 'g' : sp);
            tlen = w_strlen(tmp); str = tmp;
        } else if (sp) { tmp[0] = sp; tlen = 1; str = tmp; }
        int pad = (width > (int)tlen) ? (width - (int)tlen) : 0;
        if (!left) for (int i = 0; i < pad; i++) wc_fmt_ch(dst, n, &pos, zpad ? '0' : ' ');
        if (str) for (size_t i = 0; i < tlen; i++) wc_fmt_ch(dst, n, &pos, str[i]);
        if (left) for (int i = 0; i < pad; i++) wc_fmt_ch(dst, n, &pos, ' ');
    }
    if (dst && n > 0) dst[pos < n ? pos : n - 1] = 0;
    return (int)pos;
}

static MSAPI int wc_stdio_common_vfprintf(uint64_t opts, void *stream, const char *fmt, void *loc, const uint64_t *ap) {
    (void)opts; (void)loc;
    char buf[1024];
    int n = wc_format_va(buf, sizeof(buf), fmt, ap);
    size_t w = (n > 0 && (size_t)n < sizeof(buf)) ? (size_t)n : w_strlen(buf);
    if (w > 0) l_write(wc_file_fd(stream), buf, w);
    return n;
}
static MSAPI int wc_stdio_common_vsprintf(uint64_t opts, char *dst, size_t cnt, const char *fmt, void *loc, const uint64_t *ap) {
    (void)opts; (void)loc;
    return wc_format_va(dst, (dst && cnt == 0) ? 4096 : cnt, fmt, ap);
}
static MSAPI int wc_stdio_common_vfwprintf(uint64_t opts, void *stream, const uint16_t *wfmt, void *loc, const uint64_t *ap) {
    char fmt[256]; int i = 0;
    while (wfmt && wfmt[i] && i < 255) { fmt[i] = (char)(wfmt[i] & 0x7F); i++; } fmt[i] = 0;
    return wc_stdio_common_vfprintf(opts, stream, fmt, loc, ap);
}

/* ---------- Time ---------- */
struct WcrtTm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; };
static struct WcrtTm g_wc_tm;
static MSAPI int64_t wc_time64(int64_t *t) { int64_t now = 1798132190LL; if (t) *t = now; return now; }
static MSAPI double wc_difftime64(int64_t a, int64_t b) { return (double)(a - b); }
static MSAPI struct WcrtTm *wc_gmtime64(const int64_t *t) {
    int64_t s = t ? *t : 1798132190LL;
    g_wc_tm.tm_year = 126; g_wc_tm.tm_mon = 11; g_wc_tm.tm_mday = 24;
    g_wc_tm.tm_hour = (int)((s / 3600) % 24); g_wc_tm.tm_min = (int)((s / 60) % 60); g_wc_tm.tm_sec = (int)(s % 60);
    g_wc_tm.tm_wday = 4; g_wc_tm.tm_yday = 357; g_wc_tm.tm_isdst = 0;
    return &g_wc_tm;
}
static MSAPI struct WcrtTm *wc_localtime64(const int64_t *t) { return wc_gmtime64(t); }
static MSAPI int wc_localtime64_s(struct WcrtTm *out, const int64_t *t) { if (out) *out = *wc_gmtime64(t); return 0; }
static MSAPI int64_t wc_mktime64(struct WcrtTm *tm) { (void)tm; return 1798132190LL; }
static MSAPI long wc_clock(void) { return 1000L; }
static MSAPI size_t wc_strftime(char *buf, size_t max, const char *fmt, const struct WcrtTm *tm) {
    (void)tm; if (!buf || max == 0) return 0;
    w_strncpy(buf, fmt ? fmt : "", max - 1); buf[max - 1] = 0; return w_strlen(buf);
}

/* ---------- KERNEL32 & SHLWAPI helpers ---------- */
static void *g_wc_tls[64];
static uint32_t g_wc_tls_used[64];
static MSAPI uint32_t wk_TlsAlloc(void) {
    for (uint32_t i = 0; i < 64; i++) { if (!g_wc_tls_used[i]) { g_wc_tls_used[i] = 1; g_wc_tls[i] = NULL; return i; } }
    return 0xFFFFFFFFu;
}
static MSAPI void *wk_TlsGetValue(uint32_t idx) { return (idx < 64) ? g_wc_tls[idx] : NULL; }
static MSAPI int wk_TlsSetValue(uint32_t idx, void *v) { if (idx < 64) { g_wc_tls[idx] = v; return 1; } return 0; }
static MSAPI void *wk_GetModuleHandleA(const char *n) { (void)n; return (void *)0x140000000ULL; }
static MSAPI uint32_t wk_GetModuleFileNameA(void *m, char *buf, uint32_t sz) {
    (void)m; wc_ensure_argv();
    if (!buf || sz == 0) return 0;
    const char *src = (g_wcrt_argv[0] && g_wcrt_argv[0][0]) ? g_wcrt_argv[0] : "windows_app.exe";
    uint32_t i = 0;
    while (src[i] && i + 1 < sz) {
        buf[i] = (src[i] == '/') ? '\\' : src[i];
        i++;
    }
    if (i == 0 && sz > 1) buf[i++] = '\\';
    buf[i] = 0;
    return i;
}
typedef int (MSAPI *WinDllMainFn)(void *hinst, uint32_t reason, void *reserved);
typedef struct {
    uint64_t count;
    struct {
        uint64_t base;
        uint64_t entry;
    } items[8];
} WinDllInitList;

static MSAPI void *wk_LoadLibraryExA(const char *n, void *h, uint32_t f) {
    (void)h; (void)f;
    if (!n || !n[0]) return NULL;
    WinDllInitList inits;
    w_memset(&inits, 0, sizeof(inits));
    uint64_t hmod = (uint64_t)xuwin_syscall6(
        WIN_SYS_LOAD_LIBRARY,
        (uint64_t)(uintptr_t)n,
        (uint64_t)(uintptr_t)&inits,
        0, 0, 0, 0
    );
    if (!hmod) return NULL;
    if (hmod != 1ULL && inits.count > 0 && inits.count <= 8) {
        for (uint64_t i = 0; i < inits.count; i++) {
            if (inits.items[i].entry) {
                WinDllMainFn dm = (WinDllMainFn)(uintptr_t)inits.items[i].entry;
                dm((void *)(uintptr_t)inits.items[i].base, 1u /* DLL_PROCESS_ATTACH */, NULL);
            }
        }
    }
    return (void *)(uintptr_t)hmod;
}

static MSAPI int wk_FreeLibrary(void *mod) {
    if (!mod || mod == (void *)1) return 1;
    uint64_t info[2] = {0, 0};
    uint64_t ok = (uint64_t)xuwin_syscall6(
        WIN_SYS_FREE_LIBRARY,
        (uint64_t)(uintptr_t)mod,
        0,
        (uint64_t)(uintptr_t)info,
        0, 0, 0
    );
    if (!ok) return 0;
    if (info[0] == 1ULL) {
        if (info[1]) {
            WinDllMainFn dm = (WinDllMainFn)(uintptr_t)info[1];
            dm(mod, 0u /* DLL_PROCESS_DETACH */, NULL);
        }
        (void)xuwin_syscall6(WIN_SYS_FREE_LIBRARY, (uint64_t)(uintptr_t)mod, 1, 0, 0, 0, 0);
    }
    return 1;
}

static MSAPI uint64_t wk_XuGpu3dOp(uint64_t op, uint64_t a0, uint64_t a1, uint64_t a2) {
    return (uint64_t)xuwin_syscall6(WIN_SYS_GPU3D_OP, op, a0, a1, a2, 0, 0);
}
static MSAPI void *wk_GetCurrentProcess(void) { return (void *)(uintptr_t)-1; }
static MSAPI void *wk_GetCurrentThread(void) { return (void *)(uintptr_t)-2; }
static MSAPI uint32_t wk_GetCurrentThreadId(void) { return (uint32_t)xuwin_syscall6(WIN_SYS_GET_CUR_TID, 0, 0, 0, 0, 0, 0); }

/* ---------- Real SMP Win32 Threads & Recursive CRITICAL_SECTION ---------- */
#define WIN_THREAD_MAX 32
#define WIN_THREAD_HANDLE_BASE 0x70000000ULL
#define WIN_THREAD_STACK_SZ (64 * 1024)
#define WIN_WAIT_OBJECT_0 0u
#define WIN_WAIT_TIMEOUT 258u
#define WIN_WAIT_FAILED 0xFFFFFFFFu

typedef uint32_t (MSAPI *WinThreadFn)(void *);
typedef struct WinThreadSlot {
    volatile uint32_t in_use;
    volatile uint32_t alive; /* 1 while running; kernel clears to 0 + futex wakes on exit */
    uint32_t tid;
    uint32_t exit_code;
    WinThreadFn fn;
    void *arg;
    void *stack_base;
    size_t stack_len;
} WinThreadSlot;

static WinThreadSlot g_win_threads[WIN_THREAD_MAX];
static volatile int g_win_threads_lock = 0;

static void win_thr_lock(void) {
    while (__atomic_test_and_set(&g_win_threads_lock, __ATOMIC_ACQUIRE)) __asm__ volatile("pause");
}
static void win_thr_unlock(void) { __atomic_clear(&g_win_threads_lock, __ATOMIC_RELEASE); }

void xuwin_thread_entry(void *p) {
    WinThreadSlot *s = (WinThreadSlot *)p;
    uint32_t rc = 0u;
    if (s && s->fn) {
        rc = s->fn(s->arg);
        s->exit_code = rc;
    }
    xuwin_syscall6(WIN_SYS_EXIT_THREAD, (uint64_t)rc, 0, 0, 0, 0, 0);
    for (;;) {}
}

static WinThreadSlot *win_thr_from_handle(void *h) {
    uint64_t hv = (uint64_t)(uintptr_t)h;
    if (hv < WIN_THREAD_HANDLE_BASE || hv >= WIN_THREAD_HANDLE_BASE + WIN_THREAD_MAX) return NULL;
    return &g_win_threads[hv - WIN_THREAD_HANDLE_BASE];
}

static MSAPI void *wk_CreateThread(void *sec, size_t stack_sz, WinThreadFn fn, void *arg, uint32_t flags, uint32_t *out_tid) {
    (void)sec; (void)flags;
    if (!fn) return NULL;
    size_t ssz = stack_sz > WIN_THREAD_STACK_SZ ? ((stack_sz + 4095ULL) & ~4095ULL) : WIN_THREAD_STACK_SZ;
    win_thr_lock();
    int idx = -1;
    for (int i = 0; i < WIN_THREAD_MAX; i++) {
        if (!g_win_threads[i].in_use) { g_win_threads[i].in_use = 1u; idx = i; break; }
    }
    if (idx < 0) {
        for (int i = 0; i < WIN_THREAD_MAX; i++) {
            if (__atomic_load_n(&g_win_threads[i].alive, __ATOMIC_ACQUIRE) == 0u) {
                if (g_win_threads[i].stack_base) {
                    xuwin_syscall6(WIN_SYS_VIRTUAL_FREE, (uint64_t)(uintptr_t)g_win_threads[i].stack_base, g_win_threads[i].stack_len, 0x8000, 0, 0, 0);
                    g_win_threads[i].stack_base = NULL;
                }
                g_win_threads[i].in_use = 1u;
                idx = i;
                break;
            }
        }
    }
    win_thr_unlock();
    if (idx < 0) return NULL;
    void *stk = l_mmap(ssz);
    if (!stk) { g_win_threads[idx].in_use = 0u; return NULL; }
    WinThreadSlot *s = &g_win_threads[idx];
    s->alive = 1u;
    s->tid = 0u;
    s->exit_code = 259u; /* STILL_ACTIVE */
    s->fn = fn;
    s->arg = arg;
    s->stack_base = stk;
    s->stack_len = ssz;
    uint64_t sp = ((uint64_t)(uintptr_t)stk + ssz - 16ULL) & ~15ULL;
    int64_t tid = xuwin_syscall6(
        WIN_SYS_CREATE_THREAD,
        (uint64_t)(uintptr_t)&xuwin_thread_tramp,
        sp,
        (uint64_t)(uintptr_t)s,
        (uint64_t)(uintptr_t)&s->alive,
        0, 0
    );
    if (tid <= 0) {
        xuwin_syscall6(WIN_SYS_VIRTUAL_FREE, (uint64_t)(uintptr_t)stk, ssz, 0x8000, 0, 0, 0);
        s->in_use = 0u;
        return NULL;
    }
    s->tid = (uint32_t)tid;
    if (out_tid) *out_tid = s->tid;
    return (void *)(uintptr_t)(WIN_THREAD_HANDLE_BASE + (uint64_t)idx);
}

static MSAPI uintptr_t wc_beginthreadex(void *sec, unsigned ssz, WinThreadFn fn, void *arg, unsigned flags, unsigned *out_tid) {
    uint32_t tid = 0;
    void *h = wk_CreateThread(sec, (size_t)ssz, fn, arg, flags, &tid);
    if (out_tid) *out_tid = tid;
    return (uintptr_t)h;
}
static MSAPI void wk_ExitThread(uint32_t code) {
    xuwin_syscall6(WIN_SYS_EXIT_THREAD, (uint64_t)code, 0, 0, 0, 0, 0);
    for (;;) {}
}
static MSAPI void wc_endthreadex(unsigned code) { wk_ExitThread(code); }
static MSAPI int wk_GetExitCodeThread(void *h, uint32_t *out_code) {
    WinThreadSlot *s = win_thr_from_handle(h);
    if (!s || !out_code) return 0;
    *out_code = __atomic_load_n(&s->alive, __ATOMIC_ACQUIRE) ? 259u : s->exit_code;
    return 1;
}
static MSAPI uint32_t wk_WaitForSingleObject(void *h, uint32_t ms) {
    WinThreadSlot *s = win_thr_from_handle(h);
    if (!s) return WIN_WAIT_OBJECT_0;
    uint32_t waited = 0u;
    while (__atomic_load_n(&s->alive, __ATOMIC_ACQUIRE) != 0u) {
        if (ms != 0xFFFFFFFFu && waited >= ms) return WIN_WAIT_TIMEOUT;
        uint32_t step = (ms == 0xFFFFFFFFu || (ms - waited) > 50u) ? 50u : (ms - waited);
        if (step == 0u) step = 1u;
        xuwin_syscall6(WIN_SYS_FUTEX_WAIT, (uint64_t)(uintptr_t)&s->alive, 1u, (uint64_t)step, 0, 0, 0);
        if (ms != 0xFFFFFFFFu) waited += step;
    }
    return WIN_WAIT_OBJECT_0;
}
static MSAPI uint32_t wk_WaitForMultipleObjects(uint32_t count, void *const *handles, int wait_all, uint32_t ms) {
    if (!handles || count == 0u) return WIN_WAIT_FAILED;
    if (wait_all) {
        for (uint32_t i = 0; i < count; i++) {
            uint32_t r = wk_WaitForSingleObject(handles[i], ms);
            if (r != WIN_WAIT_OBJECT_0) return r;
        }
        return WIN_WAIT_OBJECT_0;
    }
    uint32_t waited = 0u;
    for (;;) {
        for (uint32_t i = 0; i < count; i++) {
            WinThreadSlot *s = win_thr_from_handle(handles[i]);
            if (!s || __atomic_load_n(&s->alive, __ATOMIC_ACQUIRE) == 0u) return WIN_WAIT_OBJECT_0 + i;
        }
        if (ms != 0xFFFFFFFFu && waited >= ms) return WIN_WAIT_TIMEOUT;
        xuwin_syscall6(WIN_SYS_SLEEP, 1, 0, 0, 0, 0, 0);
        if (ms != 0xFFFFFFFFu) waited += 1u;
    }
}
static MSAPI int wk_CloseHandle(void *h) {
    WinThreadSlot *s = win_thr_from_handle(h);
    if (s) {
        if (__atomic_load_n(&s->alive, __ATOMIC_ACQUIRE) == 0u) {
            if (s->stack_base) {
                xuwin_syscall6(WIN_SYS_VIRTUAL_FREE, (uint64_t)(uintptr_t)s->stack_base, s->stack_len, 0x8000, 0, 0, 0);
                s->stack_base = NULL;
            }
            __atomic_store_n(&s->in_use, 0u, __ATOMIC_RELEASE);
        }
        return 1;
    }
    return (int)xuwin_syscall6(WIN_SYS_CLOSE_HANDLE, (uint64_t)(uintptr_t)h, 0, 0, 0, 0, 0);
}
static MSAPI int wk_SwitchToThread(void) { xuwin_syscall6(WIN_SYS_SLEEP, 1, 0, 0, 0, 0, 0); return 1; }

/* Recursive Win32 CRITICAL_SECTION (40 bytes on Win64):
 * [0] = 3-state futex lock (0=free, 1=locked, 2=contended)
 * [1] = owner thread id
 * [2] = recursion depth */
static MSAPI void wk_InitializeCriticalSection(void *cs) {
    if (!cs) return;
    volatile uint32_t *w = (volatile uint32_t *)cs;
    w[0] = 0u; w[1] = 0u; w[2] = 0u;
}
static MSAPI int wk_InitializeCriticalSectionAndSpinCount(void *cs, uint32_t spin) {
    (void)spin; wk_InitializeCriticalSection(cs); return 1;
}
static MSAPI int wk_InitializeCriticalSectionEx(void *cs, uint32_t spin, uint32_t flags) {
    (void)spin; (void)flags; wk_InitializeCriticalSection(cs); return 1;
}
static MSAPI void wk_DeleteCriticalSection(void *cs) {
    if (!cs) return;
    volatile uint32_t *w = (volatile uint32_t *)cs;
    w[0] = 0u; w[1] = 0u; w[2] = 0u;
}
static MSAPI void wk_EnterCriticalSection(void *cs) {
    if (!cs) return;
    volatile uint32_t *w = (volatile uint32_t *)cs;
    uint32_t me = wk_GetCurrentThreadId();
    if (__atomic_load_n(&w[1], __ATOMIC_RELAXED) == me && __atomic_load_n(&w[2], __ATOMIC_RELAXED) > 0u) {
        w[2]++;
        return;
    }
    uint32_t exp = 0u;
    if (__atomic_compare_exchange_n(&w[0], &exp, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        __atomic_store_n(&w[1], me, __ATOMIC_RELEASE);
        w[2] = 1u;
        return;
    }
    for (;;) {
        uint32_t cur = __atomic_load_n(&w[0], __ATOMIC_RELAXED);
        if (cur == 0u) {
            exp = 0u;
            if (__atomic_compare_exchange_n(&w[0], &exp, 2u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                __atomic_store_n(&w[1], me, __ATOMIC_RELEASE);
                w[2] = 1u;
                return;
            }
            continue;
        }
        if (cur == 1u) {
            exp = 1u;
            if (!__atomic_compare_exchange_n(&w[0], &exp, 2u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) continue;
        }
        xuwin_syscall6(WIN_SYS_FUTEX_WAIT, (uint64_t)(uintptr_t)&w[0], 2u, 50u, 0, 0, 0);
    }
}
static MSAPI int wk_TryEnterCriticalSection(void *cs) {
    if (!cs) return 0;
    volatile uint32_t *w = (volatile uint32_t *)cs;
    uint32_t me = wk_GetCurrentThreadId();
    if (__atomic_load_n(&w[1], __ATOMIC_RELAXED) == me && __atomic_load_n(&w[2], __ATOMIC_RELAXED) > 0u) {
        w[2]++;
        return 1;
    }
    uint32_t exp = 0u;
    if (__atomic_compare_exchange_n(&w[0], &exp, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        __atomic_store_n(&w[1], me, __ATOMIC_RELEASE);
        w[2] = 1u;
        return 1;
    }
    return 0;
}
static MSAPI void wk_LeaveCriticalSection(void *cs) {
    if (!cs) return;
    volatile uint32_t *w = (volatile uint32_t *)cs;
    if (w[2] > 1u) {
        w[2]--;
        return;
    }
    w[2] = 0u;
    __atomic_store_n(&w[1], 0u, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&w[0], 0u, __ATOMIC_RELEASE) == 2u) {
        xuwin_syscall6(WIN_SYS_FUTEX_WAKE, (uint64_t)(uintptr_t)&w[0], 1u, 0, 0, 0, 0);
    }
}
static MSAPI uint32_t wk_GetTickCount(void) {
    uint64_t q = 0; xuwin_syscall6(WIN_SYS_QPC, (uint64_t)(uintptr_t)&q, 0, 0, 0, 0, 0);
    return (uint32_t)(q & 0xFFFFFFFFu);
}
static MSAPI int wk_VirtualProtect(void *addr, size_t sz, uint32_t np, uint32_t *op) { (void)addr; (void)sz; (void)np; if (op) *op = 4; return 1; }
static MSAPI size_t wk_VirtualQuery(const void *addr, void *buf, size_t len) { (void)addr; if (buf && len) w_memset(buf, 0, len); return len; }
static MSAPI int wk_MultiByteToWideChar(uint32_t cp, uint32_t fl, const char *src, int sl, uint16_t *dst, int dl) {
    (void)cp; (void)fl;
    if (!src) return 0;
    int n = (sl < 0) ? ((int)w_strlen(src) + 1) : sl;
    if (!dst || dl == 0) return n;
    int c = n < dl ? n : dl;
    for (int i = 0; i < c; i++) dst[i] = (uint8_t)src[i];
    return c;
}
static MSAPI int wk_WideCharToMultiByte(uint32_t cp, uint32_t fl, const uint16_t *src, int sl, char *dst, int dl, const char *def, int *used) {
    (void)cp; (void)fl; (void)def; if (used) *used = 0;
    if (!src) return 0;
    int n = (sl < 0) ? ((int)wc_wcslen(src) + 1) : sl;
    if (!dst || dl == 0) return n;
    int c = n < dl ? n : dl;
    for (int i = 0; i < c; i++) dst[i] = (char)(src[i] & 0x7F);
    return c;
}
static MSAPI int wk_WriteConsoleW(void *h, const uint16_t *wbuf, uint32_t n, uint32_t *wr, void *res) {
    (void)res; char tmp[256]; uint32_t done = 0;
    while (done < n) {
        uint32_t ch = n - done; if (ch > 256) ch = 256;
        for (uint32_t i = 0; i < ch; i++) tmp[i] = (char)(wbuf[done + i] & 0x7F);
        l_write((int)(uintptr_t)h, tmp, ch);
        done += ch;
    }
    if (wr) *wr = done;
    return 1;
}
static MSAPI uint32_t wk_FormatMessageA(uint32_t fl, const void *src, uint32_t id, uint32_t lang, char *buf, uint32_t sz, void *va) {
    (void)fl; (void)src; (void)id; (void)lang; (void)va;
    if (buf && sz > 12) { w_strncpy(buf, "XuOS error", sz - 1); return 10; }
    return 0;
}
static MSAPI int wk_PathIsRelativeA(const char *p) { return (!p || (p[0] != '/' && p[0] != '\\' && !(p[0] && p[1] == ':'))) ? 1 : 0; }
static MSAPI int wk_GetTimeZoneInformation(void *tz) { if (tz) w_memset(tz, 0, 172); return 0; }
static MSAPI void wk_GetProcessAffinityMask(void *p, uint64_t *pm, uint64_t *sm) { (void)p; if (pm) *pm = 3; if (sm) *sm = 3; }

/* Extra math MSAPI wrappers */
static MSAPI double wm_acos(double x) { return xum_acos(x); }
static MSAPI double wm_acosh(double x) { return xum_acosh(x); }
static MSAPI double wm_asin(double x) { return xum_asin(x); }
static MSAPI double wm_asinh(double x) { return xum_asinh(x); }
static MSAPI double wm_atan(double x) { return xum_atan(x); }
static MSAPI double wm_atan2(double y, double x) { return xum_atan2(y, x); }
static MSAPI double wm_atanh(double x) { return xum_atanh(x); }
static MSAPI double wm_cbrt(double x) { return xum_cbrt(x); }
static MSAPI double wm_ceil(double x) { return xum_ceil(x); }
static MSAPI double wm_cos(double x) { return xum_cos(x); }
static MSAPI double wm_cosh(double x) { return xum_cosh(x); }
static MSAPI double wm_erf(double x) { return xum_erf(x); }
static MSAPI double wm_erfc(double x) { return xum_erfc(x); }
static MSAPI double wm_exp(double x) { return xum_exp(x); }
static MSAPI double wm_exp2(double x) { return xum_exp2(x); }
static MSAPI double wm_expm1(double x) { return xum_expm1(x); }
static MSAPI double wm_fdim(double a, double b) { return xum_fdim(a, b); }
static MSAPI double wm_floor(double x) { return xum_floor(x); }
static MSAPI double wm_fma(double a, double b, double c) { return xum_fma(a, b, c); }
static MSAPI double wm_fmax(double a, double b) { return xum_fmax(a, b); }
static MSAPI double wm_fmin(double a, double b) { return xum_fmin(a, b); }
static MSAPI double wm_fmod(double a, double b) { return xum_fmod(a, b); }
static MSAPI double wm_frexp(double x, int *e) { return xum_frexp(x, e); }
static MSAPI double wm_hypot(double x, double y) { return xum_hypot(x, y); }
static MSAPI double wm_j0(double x) { return xum_j0(x); }
static MSAPI double wm_j1(double x) { return xum_j1(x); }
static MSAPI double wm_jn(int n, double x) { return xum_jn(n, x); }
static MSAPI double wm_ldexp(double x, int e) { return xum_ldexp(x, e); }
static MSAPI double wm_log(double x) { return xum_log(x); }
static MSAPI double wm_log10(double x) { return xum_log10(x); }
static MSAPI double wm_log1p(double x) { return xum_log1p(x); }
static MSAPI double wm_log2(double x) { return xum_log2(x); }
static MSAPI double wm_logb(double x) { return xum_logb(x); }
static MSAPI double wm_modf(double x, double *ip) { return xum_modf(x, ip); }
static MSAPI double wm_nearbyint(double x) { return xum_nearbyint(x); }
static MSAPI double wm_nextafter(double x, double y) { return xum_nextafter(x, y); }
static MSAPI double wm_pow(double x, double y) { return xum_pow(x, y); }
static MSAPI double wm_remainder(double x, double y) { return xum_remainder(x, y); }
static MSAPI double wm_round(double x) { return xum_round(x); }
static MSAPI double wm_sin(double x) { return xum_sin(x); }
static MSAPI double wm_sinh(double x) { return xum_sinh(x); }
static MSAPI double wm_sqrt(double x) { return xum_sqrt(x); }
static MSAPI double wm_tan(double x) { return xum_tan(x); }
static MSAPI double wm_tanh(double x) { return xum_tanh(x); }
static MSAPI double wm_tgamma(double x) { return xum_tgamma(x); }
static MSAPI double wm_trunc(double x) { return xum_trunc(x); }
static MSAPI double wm_y0(double x) { return xum_y0(x); }
static MSAPI double wm_y1(double x) { return xum_y1(x); }
static MSAPI double wm_yn(int n, double x) { return xum_yn(n, x); }

/* Extra GDI32 / USER32 helpers */
static MSAPI void *wg_GetDC(void *hwnd) { return hwnd ? hwnd : (void *)0x1000; }
static MSAPI int wg_ReleaseDC(void *hwnd, void *hdc) { (void)hwnd; (void)hdc; return 1; }
static MSAPI void *wg_CreateCompatibleDC(void *hdc) { return hdc ? hdc : (void *)0x1000; }
static MSAPI int wg_DeleteDC(void *hdc) { (void)hdc; return 1; }
static MSAPI int wg_RoundRect(void *hdc, int l, int t, int r, int b, int rw, int rh) {
    (void)rw; (void)rh; return w_Rectangle(hdc, l, t, r, b);
}

/* ---------- Wave 9: Winsock2 + WinMM waveOut ---------- */
static int g_wsa_err = 0;
static int64_t ws_call(uint64_t op, uint64_t p0, uint64_t p1, uint64_t p2, uint64_t p3, uint64_t p4, uint64_t p5) {
    uint64_t args[6] = { p0, p1, p2, p3, p4, p5 };
    int64_t r = xuwin_syscall6(WIN_SYS_SOCK_OP, op, (uint64_t)(uintptr_t)args, 0, 0, 0, 0);
    if (r < 0 && r > -4096) g_wsa_err = (int)(-r);
    return r;
}
static MSAPI int ws_WSAStartup(uint16_t ver, void *data) {
    (void)ver;
    if (data) { w_memset(data, 0, 408); *(uint16_t *)data = 0x0202; *((uint16_t *)data + 1) = 0x0202; }
    g_wsa_err = 0;
    return 0;
}
static MSAPI int ws_WSACleanup(void) { return 0; }
static MSAPI int ws_WSAGetLastError(void) { return g_wsa_err; }
static MSAPI void ws_WSASetLastError(int e) { g_wsa_err = e; }
static MSAPI uint64_t ws_socket(int af, int type, int proto) {
    int64_t r = ws_call(1, (uint64_t)af, (uint64_t)type, (uint64_t)proto, 0, 0, 0);
    return (r < 0) ? (uint64_t)-1 : (uint64_t)r;
}
static MSAPI int ws_bind(uint64_t s, const void *a, int l) { return (ws_call(2, s, (uint64_t)(uintptr_t)a, (uint64_t)l, 0, 0, 0) < 0) ? -1 : 0; }
static MSAPI int ws_listen(uint64_t s, int b) { return (ws_call(3, s, (uint64_t)b, 0, 0, 0, 0) < 0) ? -1 : 0; }
static MSAPI uint64_t ws_accept(uint64_t s, void *a, int *l) {
    int64_t r = ws_call(4, s, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)l, 0, 0, 0);
    return (r < 0) ? (uint64_t)-1 : (uint64_t)r;
}
static MSAPI int ws_connect(uint64_t s, const void *a, int l) { return (ws_call(5, s, (uint64_t)(uintptr_t)a, (uint64_t)l, 0, 0, 0) < 0) ? -1 : 0; }
static MSAPI int ws_sendto(uint64_t s, const char *b, int n, int f, const void *a, int l) {
    int64_t r = ws_call(6, s, (uint64_t)(uintptr_t)b, (uint64_t)n, (uint64_t)f, (uint64_t)(uintptr_t)a, (uint64_t)l);
    return (r < 0) ? -1 : (int)r;
}
static MSAPI int ws_send(uint64_t s, const char *b, int n, int f) { return ws_sendto(s, b, n, f, NULL, 0); }
static MSAPI int ws_recvfrom(uint64_t s, char *b, int n, int f, void *a, int *l) {
    int64_t r = ws_call(7, s, (uint64_t)(uintptr_t)b, (uint64_t)n, (uint64_t)f, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)l);
    return (r < 0) ? -1 : (int)r;
}
static MSAPI int ws_recv(uint64_t s, char *b, int n, int f) { return ws_recvfrom(s, b, n, f, NULL, NULL); }
static MSAPI int ws_getsockname(uint64_t s, void *a, int *l) { return (ws_call(8, s, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)l, 0, 0, 0) < 0) ? -1 : 0; }
static MSAPI int ws_getpeername(uint64_t s, void *a, int *l) { return (ws_call(9, s, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)l, 0, 0, 0) < 0) ? -1 : 0; }
static MSAPI int ws_getsockopt(uint64_t s, int lv, int op, char *v, int *l) { return (ws_call(10, s, (uint64_t)lv, (uint64_t)op, (uint64_t)(uintptr_t)v, (uint64_t)(uintptr_t)l, 0) < 0) ? -1 : 0; }
static MSAPI int ws_setsockopt(uint64_t s, int lv, int op, const char *v, int l) { (void)s; (void)lv; (void)op; (void)v; (void)l; return 0; }
static MSAPI int ws_closesocket(uint64_t s) { return (ws_call(11, s, 0, 0, 0, 0, 0) < 0) ? -1 : 0; }
static MSAPI int ws_shutdown(uint64_t s, int how) { return (ws_call(12, s, (uint64_t)how, 0, 0, 0, 0) < 0) ? -1 : 0; }
static MSAPI int ws_ioctlsocket(uint64_t s, long cmd, unsigned long *arg) { (void)s; (void)cmd; (void)arg; return 0; }
static MSAPI uint16_t ws_htons(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static MSAPI uint32_t ws_htonl(uint32_t v) {
    return ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | ((v >> 24) & 0xFFu);
}
static MSAPI uint32_t ws_inet_addr(const char *s) {
    if (!s) return 0xFFFFFFFFu;
    uint32_t oct[4] = {0, 0, 0, 0};
    int idx = 0;
    for (const char *p = s; *p && idx < 4; p++) {
        if (*p >= '0' && *p <= '9') oct[idx] = oct[idx] * 10u + (uint32_t)(*p - '0');
        else if (*p == '.') idx++;
        else break;
    }
    if (idx != 3) return 0xFFFFFFFFu;
    return oct[0] | (oct[1] << 8) | (oct[2] << 16) | (oct[3] << 24);
}
static MSAPI int ws_inet_pton(int af, const char *src, void *dst) {
    if (af != 2 || !src || !dst) return 0;
    uint32_t a = ws_inet_addr(src);
    if (a == 0xFFFFFFFFu && w_strcmp(src, "255.255.255.255") != 0) return 0;
    *(uint32_t *)dst = a;
    return 1;
}
static MSAPI const char *ws_inet_ntop(int af, const void *src, char *dst, size_t sz) {
    if (af != 2 || !src || !dst || sz < 16) return NULL;
    const uint8_t *b = (const uint8_t *)src;
    size_t pos = 0;
    for (int i = 0; i < 4; i++) {
        if (i > 0 && pos + 1 < sz) dst[pos++] = '.';
        uint32_t v = b[i]; char tmp[4]; int k = 0;
        if (v == 0) tmp[k++] = '0';
        else { while (v > 0) { tmp[k++] = (char)('0' + (v % 10)); v /= 10; } }
        while (k > 0 && pos + 1 < sz) dst[pos++] = tmp[--k];
    }
    dst[pos] = 0;
    return dst;
}

typedef struct WinWaveHdr {
    char *lpData;
    uint32_t dwBufferLength;
    uint32_t dwBytesRecorded;
    uintptr_t dwUser;
    uint32_t dwFlags;
    uint32_t dwLoops;
    void *lpNext;
    uintptr_t reserved;
} WinWaveHdr;
static uint32_t g_win_wave_vol = 0xFFFFFFFFu;
static MSAPI uint32_t wm_waveOutGetNumDevs(void) { return 1u; }
static MSAPI uint32_t wm_waveOutOpen(void **out_h, uint32_t dev, const void *fmt, uintptr_t cb, uintptr_t inst, uint32_t fl) {
    (void)dev; (void)fmt; (void)cb; (void)inst; (void)fl;
    if (out_h) *out_h = (void *)(uintptr_t)0x57415645u;
    return 0u;
}
static MSAPI uint32_t wm_waveOutPrepareHeader(void *h, WinWaveHdr *wh, uint32_t sz) {
    (void)h; (void)sz;
    if (wh) wh->dwFlags |= 2u; /* WHDR_PREPARED */
    return 0u;
}
static MSAPI uint32_t wm_waveOutWrite(void *h, WinWaveHdr *wh, uint32_t sz) {
    (void)h; (void)sz;
    if (!wh || !wh->lpData || wh->dwBufferLength == 0) return 0u;
    uint32_t lv = g_win_wave_vol & 0xFFFFu;
    uint32_t gain = (lv * 100u) / 65535u;
    if (gain > 100u) gain = 100u;
    int64_t r = xuwin_syscall6(WIN_SYS_AUDIO_WRITE, (uint64_t)(uintptr_t)wh->lpData, (uint64_t)wh->dwBufferLength, (uint64_t)gain, 0, 0, 0);
    wh->dwFlags |= 1u; /* WHDR_DONE */
    return (r >= 0) ? 0u : 1u;
}
static MSAPI uint32_t wm_waveOutUnprepareHeader(void *h, WinWaveHdr *wh, uint32_t sz) {
    (void)h; (void)sz;
    if (wh) wh->dwFlags &= ~2u;
    return 0u;
}
static MSAPI uint32_t wm_waveOutReset(void *h) { (void)h; return 0u; }
static MSAPI uint32_t wm_waveOutClose(void *h) { (void)h; return 0u; }
static MSAPI uint32_t wm_waveOutSetVolume(void *h, uint32_t vol) { (void)h; g_win_wave_vol = vol; return 0u; }
static MSAPI uint32_t wm_waveOutGetVolume(void *h, uint32_t *vol) { (void)h; if (vol) *vol = g_win_wave_vol; return 0u; }

#endif
