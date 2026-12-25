#include <stdint.h>
#include <stddef.h>
#include "xurt_font8x8.h"

/* ---------- Windows Personality syscalls (WIN_SYS_CLASS = 0x04000000+, native inside guest_abi == 3) ---------- */
#define WIN_SYS_WRITE_FILE    0x04000003ULL
#define WIN_SYS_READ_FILE     0x04000004ULL
#define WIN_SYS_VIRTUAL_ALLOC 0x04000005ULL
#define WIN_SYS_CREATE_FILE_A 0x0400000AULL
#define WIN_SYS_CLOSE_HANDLE  0x0400000BULL
#define WIN_SYS_SLEEP         0x04000011ULL

#define FB_W 1280
#define FB_H 800
#define FB_BYTES (FB_W * FB_H * 4)

#define WM_CREATE      0x0001
#define WM_DESTROY     0x0002
#define WM_PAINT       0x000F
#define WM_CLOSE       0x0010
#define WM_QUIT        0x0012
#define WM_LBUTTONDOWN 0x0201

extern int64_t xuwin_syscall6(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5);

static inline int64_t l_write(int fd, const void *buf, size_t n) {
    uint32_t wrote = 0;
    int64_t ok = xuwin_syscall6(WIN_SYS_WRITE_FILE, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)n, (uint64_t)(uintptr_t)&wrote, 0, 0);
    return ok ? (int64_t)wrote : -1;
}
static inline int64_t l_read(int fd, void *buf, size_t n) {
    uint32_t got = 0;
    int64_t ok = xuwin_syscall6(WIN_SYS_READ_FILE, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)n, (uint64_t)(uintptr_t)&got, 0, 0);
    return ok ? (int64_t)got : -1;
}
static inline int l_open(const char *path, int flags) {
    uint32_t access = (flags & 2) ? 0xC0000000u : 0x80000000u;
    int64_t h = xuwin_syscall6(WIN_SYS_CREATE_FILE_A, (uint64_t)(uintptr_t)path, (uint64_t)access, 3, 0, 3, 0);
    if (h == -1LL) return -1;
    return (int)h;
}
static inline int l_close(int fd) {
    return (int)xuwin_syscall6(WIN_SYS_CLOSE_HANDLE, (uint64_t)fd, 0, 0, 0, 0, 0);
}
static inline int64_t l_pwrite(int fd, const void *buf, size_t n, uint64_t off) {
    (void)off;
    return l_write(fd, buf, n);
}
static inline void *l_mmap(size_t n) {
    int64_t r = xuwin_syscall6(WIN_SYS_VIRTUAL_ALLOC, 0, (uint64_t)n, 0x3000, 0x04, 0, 0);
    if (r == 0 || (uint64_t)r >= (uint64_t)-4096LL) return NULL;
    return (void *)(uintptr_t)r;
}

static size_t w_strlen(const char *s) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
static int w_strcmp(const char *a, const char *b) {
    if (a == b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}
static void w_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}
static void w_memset(void *dst, int v, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)v;
}
static void w_strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
}
static void w_puts(const char *s) { l_write(1, s, w_strlen(s)); }
static void w_put_u64(uint64_t v) {
    char b[24], r[24];
    int i = 0;
    if (v == 0) { l_write(1, "0", 1); return; }
    while (v > 0 && i < 23) { b[i++] = (char)('0' + (v % 10)); v /= 10; }
    for (int j = 0; j < i; j++) r[j] = b[i - 1 - j];
    l_write(1, r, (size_t)i);
}

/* ---------- Win32 ABI types (all callbacks use ms_abi!) ---------- */
#define MSAPI __attribute__((ms_abi))

typedef struct { int32_t left, top, right, bottom; } WRECT;
typedef struct { int32_t x, y; } WPOINT;
typedef struct {
    void *hwnd;
    uint32_t message;
    uint32_t _pad;
    uint64_t wParam;
    int64_t lParam;
    uint32_t time;
    WPOINT pt;
} WMSG;

typedef struct {
    void *hdc;
    int32_t fErase;
    WRECT rcPaint;
    int32_t fRestore;
    int32_t fIncUpdate;
    uint8_t rgbReserved[32];
} WPAINTSTRUCT;

typedef int64_t (MSAPI *WNDPROC_MS)(void *hwnd, uint32_t msg, uint64_t wp, int64_t lp);

typedef struct {
    uint32_t cbSize;
    uint32_t style;
    WNDPROC_MS lpfnWndProc;
    int32_t cbClsExtra;
    int32_t cbWndExtra;
    void *hInstance;
    void *hIcon;
    void *hCursor;
    void *hbrBackground;
    const char *lpszMenuName;
    const char *lpszClassName;
    void *hIconSm;
} WWNDCLASSEXA;

typedef struct {
    uint32_t style;
    uint32_t _pad;
    WNDPROC_MS lpfnWndProc;
    int32_t cbClsExtra;
    int32_t cbWndExtra;
    void *hInstance;
    void *hIcon;
    void *hCursor;
    void *hbrBackground;
    const char *lpszMenuName;
    const char *lpszClassName;
} WWNDCLASSA;

static inline uint32_t colorref_to_argb(uint32_t cr) {
    uint32_t r = cr & 0xFFu;
    uint32_t g = (cr >> 8) & 0xFFu;
    uint32_t b = (cr >> 16) & 0xFFu;
    return (r << 16) | (g << 8) | b;
}

/* ---------- Runtime state ---------- */
#define MAX_CLASSES 16
#define MAX_WINS     8
#define MAX_GDI     64

typedef struct {
    int used;
    char name[64];
    WNDPROC_MS wndproc;
    uint32_t bg_argb;
} WinClass;

typedef struct {
    int used;
    int visible;
    int needs_paint;
    int x, y, w, h;
    char title[128];
    WNDPROC_MS wndproc;
    uint32_t bg_argb;
    uint32_t text_argb;
    uint32_t brush_argb;
    uint32_t pen_argb;
    int cur_x, cur_y;
    int clip_x0, clip_y0, clip_x1, clip_y1;
    uint64_t surf_h;
    uint32_t *surf_va;
    int surf_w, surf_h_px;
} WinObj;

typedef struct {
    int used;
    int kind; /* 1=brush, 2=pen, 3=font */
    uint32_t argb;
} GdiObj;

static WinClass g_classes[MAX_CLASSES];
static WinObj g_wins[MAX_WINS];
static GdiObj g_gdi[MAX_GDI];
static int check_smoke(void);
#define WIN_SYS_SURF_CREATE     0x04000030ULL
#define WIN_SYS_SURF_COMMIT     0x04000031ULL
#define WIN_SYS_SURF_POLL       0x04000032ULL
#define WIN_SYS_SURF_DESTROY    0x04000033ULL
static uint32_t *g_fb = NULL;
static uint32_t *win_buf(WinObj *wo) { return (wo && wo->surf_va) ? wo->surf_va : g_fb; }
static int win_bw(WinObj *wo) { return (wo && wo->surf_va) ? wo->surf_w : FB_W; }
static int win_bh(WinObj *wo) { return (wo && wo->surf_va) ? wo->surf_h_px : FB_H; }
static int win_ox(WinObj *wo) { return (wo && wo->surf_va) ? 0 : wo->x; }
static int win_oy(WinObj *wo) { return (wo && wo->surf_va) ? 0 : wo->y; }
static int g_zorder[MAX_WINS];
static int g_zcount = 0;
static void zorder_add(int idx) {
    for (int i = 0; i < g_zcount; i++) if (g_zorder[i] == idx) return;
    if (g_zcount < MAX_WINS) g_zorder[g_zcount++] = idx;
}
static void zorder_raise(int idx) {
    int pos = -1;
    for (int i = 0; i < g_zcount; i++) if (g_zorder[i] == idx) { pos = i; break; }
    if (pos < 0 || pos == g_zcount - 1) return;
    for (int i = pos; i < g_zcount - 1; i++) g_zorder[i] = g_zorder[i + 1];
    g_zorder[g_zcount - 1] = idx;
}
static void win_ensure_surface(WinObj *wo, int z) {
    if (!wo || wo->surf_h || check_smoke()) return;
    int title_h = 34;
    uint64_t sva = 0;
    int64_t sh = xuwin_syscall6(
        WIN_SYS_SURF_CREATE,
        ((uint64_t)(uint32_t)wo->x) | (((uint64_t)(uint32_t)wo->y) << 32),
        ((uint64_t)(uint32_t)wo->w) | (((uint64_t)(uint32_t)(wo->h + title_h)) << 32),
        (uint64_t)z,
        (uint64_t)(uintptr_t)&sva, 0, 0
    );
    if (sh > 0 && sva) {
        wo->surf_h = (uint64_t)sh;
        wo->surf_va = (uint32_t *)(uintptr_t)sva;
        wo->surf_w = wo->w;
        wo->surf_h_px = wo->h + title_h;
    }
}
static void win_destroy_all_surfaces(void) {
    for (int i = 0; i < MAX_WINS; i++) {
        if (g_wins[i].surf_h) {
            xuwin_syscall6(WIN_SYS_SURF_DESTROY, g_wins[i].surf_h, 0, 0, 0, 0, 0);
            g_wins[i].surf_h = 0; g_wins[i].surf_va = NULL;
        }
    }
}
static uint32_t *g_backdrop = NULL;
static int g_backdrop_captured = 0;
static int g_rootless = 0;
static uint64_t g_fb_presents = 0;
static uint64_t g_win32_calls = 0;
static uint64_t g_paint_calls = 0;
static int g_quit = 0;
static int g_quit_code = 0;
static int g_smoke_checked = 0;
static int g_smoke = 0;
static int g_smoke_presented = 0;
static int g_in_fd = -1;

static uint32_t gdi_argb(void *h, uint32_t fallback) {
    uintptr_t v = (uintptr_t)h;
    if (v >= 0x100 && v < 0x100 + MAX_GDI && g_gdi[v - 0x100].used) {
        return g_gdi[v - 0x100].argb;
    }
    if (v < 20) {
        if (v == 0) return 0xFFFFFF;
        if (v == 4) return 0x000000;
        if (v == 2) return 0x808080;
        if (v == 1) return 0xC0C0C0;
        if (v == 3) return 0x404040;
    }
    return fallback;
}

static WinObj *win_from_h(void *h) {
    uintptr_t v = (uintptr_t)h;
    if (v >= 0x1000 && v < 0x1000 + MAX_WINS && g_wins[v - 0x1000].used) {
        return &g_wins[v - 0x1000];
    }
    return NULL;
}

static int check_smoke(void) {
    if (g_smoke_checked) return g_smoke;
    g_smoke_checked = 1;
    char buf[32];
    w_memset(buf, 0, sizeof(buf));
    int fd = l_open("/proc/mode", 0);
    if (fd >= 0) {
        int64_t n = l_read(fd, buf, sizeof(buf) - 1);
        l_close(fd);
        if (n >= 5 && buf[0] == 's' && buf[1] == 'm' && buf[2] == 'o' && buf[3] == 'k' && buf[4] == 'e') {
            g_smoke = 1;
        }
    }
    return g_smoke;
}

static void capture_win32_backdrop(void) {
    if (g_backdrop_captured) return;
    g_backdrop_captured = 1;
    if (check_smoke()) return;
    if (!g_backdrop) {
        g_backdrop = (uint32_t *)l_mmap(FB_BYTES);
        if (!g_backdrop) return;
    }
    int fd = l_open("/dev/fb0", 0);
    if (fd >= 0) {
        int64_t n = l_read(fd, g_backdrop, FB_BYTES);
        l_close(fd);
        if (n == FB_BYTES && xurt_has_live_backdrop(g_backdrop, FB_W, FB_H)) {
            g_rootless = 1;
        }
    }
}

static void render_win11_chrome(WinObj *wo) {
    int title_h = 34;
    win_ensure_surface(wo, 20);
    if (wo->surf_va && wo->surf_h) {
        xurt_draw_xuos_window_chrome(
            wo->surf_va, wo->surf_w, wo->surf_h_px, 0, 0, wo->w, wo->h, title_h,
            wo->bg_argb, wo->title, "Win32 PE32+", XURT_INFO_CYAN
        );
        return;
    }
    if (!g_fb) {
        g_fb = (uint32_t *)l_mmap(FB_BYTES);
        if (!g_fb) return;
    }
    capture_win32_backdrop();

    if (g_rootless && g_backdrop) {
        w_memcpy(g_fb, g_backdrop, FB_BYTES);
        if (wo->x >= 200 && wo->x <= 320 && wo->y >= 100 && wo->y <= 220) {
            wo->x = FB_W - wo->w - 36;
            wo->y = FB_H - wo->h - 74;
            if (wo->x < 24) wo->x = 24;
            if (wo->y < 42) wo->y = 42;
        }
    } else {
        xurt_draw_xuos_standalone_backdrop(g_fb, FB_W, FB_H, "XuWin32", "Win32 PE32+");
    }

    xurt_draw_xuos_window_chrome(
        g_fb, FB_W, FB_H, wo->x, wo->y, wo->w, wo->h, title_h,
        wo->bg_argb, wo->title, "Win32 PE32+", XURT_INFO_CYAN
    );
}

static void present_fb_win(WinObj *wo) {
    if (wo && wo->surf_h && wo->surf_va) {
        int64_t pr = xuwin_syscall6(
            WIN_SYS_SURF_COMMIT, wo->surf_h, 0,
            ((uint64_t)(uint32_t)wo->surf_w) | (((uint64_t)(uint32_t)wo->surf_h_px) << 32),
            0, 0, 0
        );
        if (pr > 0) g_fb_presents++;
        return;
    }
    if (!g_fb) return;
    int fd = l_open("/dev/fb0", 2);
    if (fd >= 0) {
        int64_t wr = l_pwrite(fd, g_fb, FB_BYTES, 0);
        if (wr > 0) g_fb_presents++;
        l_close(fd);
    }
}

/* ---------- GDI32 exports (ms_abi) ---------- */
static MSAPI void *w_CreateSolidBrush(uint32_t color) {
    g_win32_calls++;
    for (int i = 0; i < MAX_GDI; i++) {
        if (!g_gdi[i].used) {
            g_gdi[i].used = 1;
            g_gdi[i].kind = 1;
            g_gdi[i].argb = colorref_to_argb(color);
            return (void *)(uintptr_t)(0x100 + i);
        }
    }
    return NULL;
}
static MSAPI void *w_CreatePen(int style, int width, uint32_t color) {
    (void)style; (void)width;
    g_win32_calls++;
    for (int i = 0; i < MAX_GDI; i++) {
        if (!g_gdi[i].used) {
            g_gdi[i].used = 1;
            g_gdi[i].kind = 2;
            g_gdi[i].argb = colorref_to_argb(color);
            return (void *)(uintptr_t)(0x100 + i);
        }
    }
    return NULL;
}
static MSAPI void *w_CreateFontA(int h, int w, int esc, int ori, int wt, uint32_t it, uint32_t un, uint32_t st, uint32_t cs, uint32_t op, uint32_t cp, uint32_t q, uint32_t pf, const char *face) {
    (void)h; (void)w; (void)esc; (void)ori; (void)wt; (void)it; (void)un; (void)st; (void)cs; (void)op; (void)cp; (void)q; (void)pf; (void)face;
    g_win32_calls++;
    return (void *)(uintptr_t)5;
}
static MSAPI int w_DeleteObject(void *h) {
    g_win32_calls++;
    uintptr_t v = (uintptr_t)h;
    if (v >= 0x100 && v < 0x100 + MAX_GDI) g_gdi[v - 0x100].used = 0;
    return 1;
}
static MSAPI void *w_GetStockObject(int id) {
    g_win32_calls++;
    return (void *)(uintptr_t)id;
}
static MSAPI void *w_SelectObject(void *hdc, void *obj) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hdc);
    if (wo) {
        uintptr_t v = (uintptr_t)obj;
        if (v >= 0x100 && v < 0x100 + MAX_GDI && g_gdi[v - 0x100].used) {
            if (g_gdi[v - 0x100].kind == 1) wo->brush_argb = g_gdi[v - 0x100].argb;
            else if (g_gdi[v - 0x100].kind == 2) wo->pen_argb = g_gdi[v - 0x100].argb;
        }
    }
    return obj;
}
static MSAPI uint32_t w_SetTextColor(void *hdc, uint32_t cr) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hdc);
    if (wo) wo->text_argb = colorref_to_argb(cr);
    return cr;
}
static MSAPI int w_SetBkMode(void *hdc, int mode) { (void)hdc; (void)mode; g_win32_calls++; return 1; }
static MSAPI uint32_t w_SetBkColor(void *hdc, uint32_t cr) { (void)hdc; g_win32_calls++; return cr; }

static MSAPI int w_FillRect(void *hdc, const WRECT *rc, void *hbr) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hdc);
    if (!wo || !rc || !win_buf(wo)) return 0;
    uint32_t col = gdi_argb(hbr, wo->bg_argb);
    int x0 = rc->left, y0 = rc->top, x1 = rc->right, y1 = rc->bottom;
    if (x0 < wo->clip_x0) x0 = wo->clip_x0;
    if (y0 < wo->clip_y0) y0 = wo->clip_y0;
    if (x1 > wo->clip_x1) x1 = wo->clip_x1;
    if (y1 > wo->clip_y1) y1 = wo->clip_y1;
    if (x1 <= x0 || y1 <= y0) return 1;
    xurt_fill_rect(win_buf(wo), win_bw(wo), win_bh(wo), win_ox(wo) + x0, win_oy(wo) + 34 + y0, x1 - x0, y1 - y0, col);
    return 1;
}
static MSAPI uint32_t w_SetPixel(void *hdc, int x, int y, uint32_t cr) {
    WinObj *wo = win_from_h(hdc);
    if (!wo || !win_buf(wo)) return cr;
    if (x < wo->clip_x0 || y < wo->clip_y0 || x >= wo->clip_x1 || y >= wo->clip_y1) return cr;
    int sx = win_ox(wo) + x, sy = win_oy(wo) + 34 + y;
    int bw = win_bw(wo), bh = win_bh(wo);
    if (sx >= 0 && sy >= 0 && sx < bw && sy < bh) {
        win_buf(wo)[sy * bw + sx] = colorref_to_argb(cr);
    }
    return cr;
}
static MSAPI int w_Ellipse(void *hdc, int l, int t, int r, int b) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hdc);
    uint32_t *fb = win_buf(wo);
    if (!wo || !fb || r <= l || b <= t) return 0;
    int bw = win_bw(wo), bh = win_bh(wo), ox = win_ox(wo), oy = win_oy(wo);
    int cx = (l + r) / 2, cy = (t + b) / 2;
    int rx = (r - l) / 2, ry = (b - t) / 2;
    if (rx <= 0 || ry <= 0) return 0;
    int64_t rx2 = (int64_t)rx * rx, ry2 = (int64_t)ry * ry;
    int64_t lim = rx2 * ry2;
    for (int py = t; py < b; py++) {
        if (py < wo->clip_y0 || py >= wo->clip_y1) continue;
        int sy = oy + 34 + py;
        if (sy < 0 || sy >= bh) continue;
        int64_t dy = (int64_t)(py - cy);
        for (int px = l; px < r; px++) {
            if (px < wo->clip_x0 || px >= wo->clip_x1) continue;
            int sx = ox + px;
            if (sx < 0 || sx >= bw) continue;
            int64_t dx = (int64_t)(px - cx);
            int64_t d = dx * dx * ry2 + dy * dy * rx2;
            if (d <= lim) {
                fb[sy * bw + sx] = wo->brush_argb;
            }
        }
    }
    return 1;
}
static MSAPI int w_IntersectClipRect(void *hdc, int l, int t, int r, int b) {
    WinObj *wo = win_from_h(hdc);
    if (!wo) return 0;
    if (l > wo->clip_x0) wo->clip_x0 = l;
    if (t > wo->clip_y0) wo->clip_y0 = t;
    if (r < wo->clip_x1) wo->clip_x1 = r;
    if (b < wo->clip_y1) wo->clip_y1 = b;
    return 2;
}
static MSAPI int w_SelectClipRgn(void *hdc, void *hrgn) {
    (void)hrgn;
    WinObj *wo = win_from_h(hdc);
    if (!wo) return 0;
    wo->clip_x0 = 0; wo->clip_y0 = 0;
    wo->clip_x1 = wo->w; wo->clip_y1 = wo->h;
    return 2;
}
static MSAPI int w_Rectangle(void *hdc, int l, int t, int r, int b) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hdc);
    if (!wo || !win_buf(wo)) return 0;
    xurt_fill_rect(win_buf(wo), win_bw(wo), win_bh(wo), win_ox(wo) + l, win_oy(wo) + 34 + t, r - l, b - t, wo->brush_argb);
    xurt_draw_rect_border(win_buf(wo), win_bw(wo), win_bh(wo), win_ox(wo) + l, win_oy(wo) + 34 + t, r - l, b - t, 1, wo->pen_argb);
    return 1;
}
static MSAPI int w_TextOutA(void *hdc, int x, int y, const char *s, int len) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hdc);
    if (!wo || !s || !win_buf(wo) || len <= 0) return 0;
    if (y + 8 <= wo->clip_y0 || y >= wo->clip_y1) return 1;
    int sx0 = win_ox(wo) + x;
    int sy0 = win_oy(wo) + 34 + y;
    int n = len > 159 ? 159 : len;
    int cx = 0;
    for (int i = 0; i < n; i++) {
        int gx = x + cx;
        if (gx + 8 > wo->clip_x0 && gx < wo->clip_x1) {
            char one[2] = { s[i], '\0' };
            xurt_draw_text(win_buf(wo), win_bw(wo), win_bh(wo), sx0 + cx, sy0, one, 1, wo->text_argb);
        }
        cx += 8;
    }
    return 1;
}
static MSAPI int w_DrawTextA(void *hdc, const char *s, int len, WRECT *rc, uint32_t fmt) {
    (void)fmt;
    g_win32_calls++;
    WinObj *wo = win_from_h(hdc);
    if (!wo || !s || !rc || !win_buf(wo)) return 0;
    int n = (len < 0) ? (int)w_strlen(s) : len;
    return w_TextOutA(hdc, rc->left + 4, rc->top + 6, s, n);
}
static MSAPI int w_MoveToEx(void *hdc, int x, int y, WPOINT *pt) {
    WinObj *wo = win_from_h(hdc);
    if (wo) { if (pt) { pt->x = wo->cur_x; pt->y = wo->cur_y; } wo->cur_x = x; wo->cur_y = y; }
    return 1;
}
static MSAPI int w_LineTo(void *hdc, int x, int y) {
    WinObj *wo = win_from_h(hdc);
    if (!wo || !win_buf(wo)) return 0;
    int x0 = wo->cur_x, y0 = wo->cur_y;
    int sx = x0 < x ? x0 : x, ex = x0 > x ? x0 : x;
    int sy = y0 < y ? y0 : y, ey = y0 > y ? y0 : y;
    int w = ex - sx; if (w < 2) w = 2;
    int h = ey - sy; if (h < 2) h = 2;
    xurt_fill_rect(win_buf(wo), win_bw(wo), win_bh(wo), win_ox(wo) + sx, win_oy(wo) + 34 + sy, w, h, wo->pen_argb);
    wo->cur_x = x; wo->cur_y = y;
    return 1;
}

/* ---------- USER32 exports (ms_abi) ---------- */
static MSAPI uint16_t w_RegisterClassExA(const WWNDCLASSEXA *wc) {
    g_win32_calls++;
    if (!wc || !wc->lpszClassName) return 0;
    for (int i = 0; i < MAX_CLASSES; i++) {
        if (!g_classes[i].used) {
            g_classes[i].used = 1;
            w_strncpy(g_classes[i].name, wc->lpszClassName, sizeof(g_classes[i].name) - 1);
            g_classes[i].wndproc = wc->lpfnWndProc;
            g_classes[i].bg_argb = gdi_argb(wc->hbrBackground, 0x181E2C);
            return (uint16_t)(i + 1);
        }
    }
    return 0;
}
static MSAPI uint16_t w_RegisterClassA(const WWNDCLASSA *wc) {
    if (!wc) return 0;
    WWNDCLASSEXA ex;
    w_memset(&ex, 0, sizeof(ex));
    ex.cbSize = sizeof(ex);
    ex.style = wc->style;
    ex.lpfnWndProc = wc->lpfnWndProc;
    ex.hbrBackground = wc->hbrBackground;
    ex.lpszClassName = wc->lpszClassName;
    return w_RegisterClassExA(&ex);
}
static MSAPI void *w_CreateWindowExA(uint32_t exStyle, const char *clsName, const char *winName, uint32_t style, int x, int y, int w, int h, void *parent, void *menu, void *inst, void *param) {
    (void)exStyle; (void)style; (void)parent; (void)menu; (void)inst; (void)param;
    g_win32_calls++;
    WinClass *wc = NULL;
    for (int i = 0; i < MAX_CLASSES; i++) {
        if (g_classes[i].used && clsName && w_strcmp(g_classes[i].name, clsName) == 0) { wc = &g_classes[i]; break; }
    }
    if (!wc) return NULL;
    for (int i = 0; i < MAX_WINS; i++) {
        if (!g_wins[i].used) {
            WinObj *wo = &g_wins[i];
            w_memset(wo, 0, sizeof(*wo));
            wo->used = 1;
            wo->w = (w > 120 && w <= 1160) ? w : 760;
            wo->h = (h > 100 && h <= 660) ? h : 460;
            wo->x = (x >= 20 && x + wo->w <= FB_W - 20) ? x : (FB_W - wo->w) / 2;
            wo->y = (y >= 20 && y + wo->h + 34 <= FB_H - 52) ? y : (FB_H - 44 - wo->h - 34) / 2;
            w_strncpy(wo->title, winName ? winName : "Win32 Application", sizeof(wo->title) - 1);
            wo->wndproc = wc->wndproc;
            wo->bg_argb = wc->bg_argb;
            wo->text_argb = 0xFFFFFF;
            wo->brush_argb = 0x253048;
            wo->pen_argb = 0x4C6B9E;
            wo->clip_x0 = 0; wo->clip_y0 = 0;
            wo->clip_x1 = wo->w; wo->clip_y1 = wo->h;
            void *hwnd = (void *)(uintptr_t)(0x1000 + i);
            zorder_add(i);
            if (wo->wndproc) wo->wndproc(hwnd, WM_CREATE, 0, 0);
            return hwnd;
        }
    }
    return NULL;
}
static MSAPI int w_ShowWindow(void *hwnd, int cmd) {
    (void)cmd;
    g_win32_calls++;
    WinObj *wo = win_from_h(hwnd);
    if (wo) { wo->visible = 1; wo->needs_paint = 1; }
    return 1;
}
static MSAPI int w_UpdateWindow(void *hwnd) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hwnd);
    if (!wo || !wo->visible) return 0;
    render_win11_chrome(wo);
    wo->needs_paint = 0;
    if (wo->wndproc) {
        g_paint_calls++;
        wo->wndproc(hwnd, WM_PAINT, 0, 0);
    }
    present_fb_win(wo);
    if (check_smoke()) g_smoke_presented = 1;
    return 1;
}
static MSAPI int w_GetClientRect(void *hwnd, WRECT *rc) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hwnd);
    if (!wo || !rc) return 0;
    rc->left = 0; rc->top = 0; rc->right = wo->w; rc->bottom = wo->h;
    return 1;
}
static MSAPI int w_InvalidateRect(void *hwnd, const WRECT *rc, int erase) {
    (void)rc; (void)erase;
    WinObj *wo = win_from_h(hwnd);
    if (wo) wo->needs_paint = 1;
    return 1;
}
static MSAPI void *w_BeginPaint(void *hwnd, WPAINTSTRUCT *ps) {
    g_win32_calls++;
    WinObj *wo = win_from_h(hwnd);
    if (!wo) return NULL;
    wo->clip_x0 = 0; wo->clip_y0 = 0;
    wo->clip_x1 = wo->w; wo->clip_y1 = wo->h;
    if (ps) {
        w_memset(ps, 0, sizeof(*ps));
        ps->hdc = hwnd;
        ps->fErase = 1;
        ps->rcPaint.left = 0; ps->rcPaint.top = 0;
        ps->rcPaint.right = wo->w; ps->rcPaint.bottom = wo->h;
    }
    return hwnd;
}
static MSAPI int w_EndPaint(void *hwnd, const WPAINTSTRUCT *ps) { (void)hwnd; (void)ps; g_win32_calls++; return 1; }
static MSAPI int w_GetMessageA(WMSG *msg, void *hwnd, uint32_t mn, uint32_t mx) {
    (void)hwnd; (void)mn; (void)mx;
    g_win32_calls++;
    if (!msg) return 0;
    w_memset(msg, 0, sizeof(*msg));
    if (g_quit) {
        msg->message = WM_QUIT;
        msg->wParam = (uint64_t)g_quit_code;
        return 0;
    }
    if (check_smoke() && g_smoke_presented) {
        w_puts("[XUWIN32] calls=");
        w_put_u64(g_win32_calls);
        w_puts(" paints=");
        w_put_u64(g_paint_calls);
        w_puts(" fb_presents=");
        w_put_u64(g_fb_presents);
        w_puts("\n");
        msg->message = WM_QUIT;
        return 0;
    }
    if (g_in_fd < 0) g_in_fd = l_open("/dev/input", 0);
    static int drag_wi = -1, drag_dx = 0, drag_dy = 0;
    for (;;) {
        if (g_in_fd >= 0) {
            uint8_t ev[64];
            int64_t n = l_read(g_in_fd, ev, sizeof(ev));
            for (int off = 0; off + 16 <= n; off += 16) {
                uint32_t kind = *(uint32_t *)(ev + off);
                int32_t x = *(int32_t *)(ev + off + 4);
                int32_t y = *(int32_t *)(ev + off + 8);
                uint32_t val = *(uint32_t *)(ev + off + 12);
                if (kind == 1 || kind == 6) {
                    uint32_t k = val & 0xFFFFu;
                    if (k == 27 || k == 'q' || k == 'Q') {
                        msg->message = WM_QUIT;
                        l_close(g_in_fd); g_in_fd = -1;
                        win_destroy_all_surfaces();
                        return 0;
                    }
                } else if (kind == 2 && drag_wi >= 0 && drag_wi < MAX_WINS && g_wins[drag_wi].used) {
                    int nx = x - drag_dx, ny = y - drag_dy;
                    if (nx < 8) nx = 8;
                    if (ny < 30) ny = 30;
                    g_wins[drag_wi].x = nx;
                    g_wins[drag_wi].y = ny;
                    w_UpdateWindow((void *)(uintptr_t)(0x1000 + drag_wi));
                } else if (kind == 3 && val == 0) {
                    drag_wi = -1;
                } else if (kind == 3 && val != 0) {
                    for (int zi = g_zcount - 1; zi >= 0; zi--) {
                        int i = g_zorder[zi];
                        if (!g_wins[i].used || !g_wins[i].visible) continue;
                        if (x >= g_wins[i].x + 10 && x <= g_wins[i].x + 30 &&
                            y >= g_wins[i].y + 7 && y <= g_wins[i].y + 27) {
                            msg->message = WM_QUIT;
                            l_close(g_in_fd); g_in_fd = -1;
                            win_destroy_all_surfaces();
                            return 0;
                        }
                        if (x >= g_wins[i].x && x <= g_wins[i].x + g_wins[i].w &&
                            y >= g_wins[i].y && y <= g_wins[i].y + g_wins[i].h + 34) {
                            zorder_raise(i);
                            if (y <= g_wins[i].y + 34) {
                                drag_wi = i;
                                drag_dx = x - g_wins[i].x;
                                drag_dy = y - g_wins[i].y;
                            }
                            w_UpdateWindow((void *)(uintptr_t)(0x1000 + i));
                            break;
                        }
                    }
                }
            }
        }
        xuwin_syscall6(WIN_SYS_SLEEP, 10, 0, 0, 0, 0, 0);
    }
}
static MSAPI int w_PeekMessageA(WMSG *msg, void *hwnd, uint32_t mn, uint32_t mx, uint32_t rem) {
    (void)msg; (void)hwnd; (void)mn; (void)mx; (void)rem;
    return 0;
}
static MSAPI int w_TranslateMessage(const WMSG *msg) { (void)msg; return 1; }
static MSAPI int64_t w_DispatchMessageA(const WMSG *msg) {
    g_win32_calls++;
    if (!msg) return 0;
    WinObj *wo = win_from_h(msg->hwnd);
    if (wo && wo->wndproc) return wo->wndproc(msg->hwnd, msg->message, msg->wParam, msg->lParam);
    return 0;
}
static MSAPI int64_t w_DefWindowProcA(void *hwnd, uint32_t msg, uint64_t wp, int64_t lp) {
    (void)hwnd; (void)wp; (void)lp;
    if (msg == WM_CLOSE || msg == WM_DESTROY) { g_quit = 1; }
    return 0;
}
static MSAPI void w_PostQuitMessage(int code) { g_quit = 1; g_quit_code = code; }
static MSAPI int w_DestroyWindow(void *hwnd) {
    WinObj *wo = win_from_h(hwnd);
    if (wo) {
        if (wo->surf_h) {
            xuwin_syscall6(WIN_SYS_SURF_DESTROY, wo->surf_h, 0, 0, 0, 0, 0);
            wo->surf_h = 0; wo->surf_va = NULL;
        }
        wo->used = 0;
    }
    return 1;
}
static MSAPI void *w_LoadCursorA(void *inst, const char *name) { (void)inst; (void)name; return (void *)1; }
static MSAPI void *w_LoadIconA(void *inst, const char *name) { (void)inst; (void)name; return (void *)1; }
static MSAPI int w_SetWindowTextA(void *hwnd, const char *s) {
    WinObj *wo = win_from_h(hwnd);
    if (wo && s) w_strncpy(wo->title, s, sizeof(wo->title) - 1);
    return 1;
}
static MSAPI int w_GetSystemMetrics(int idx) { return (idx == 0) ? FB_W : FB_H; }
static MSAPI int w_lstrlenA(const char *s) { return (int)w_strlen(s); }
static MSAPI char *w_lstrcpyA(char *d, const char *s) {
    char *r = d;
    if (d && s) { while ((*d++ = *s++)) {} }
    return r;
}
static MSAPI int w_lstrcmpA(const char *a, const char *b) { return w_strcmp(a, b); }

static MSAPI int w_MessageBoxA(void *hwnd, const char *text, const char *caption, uint32_t type) {
    (void)hwnd; (void)type;
    w_puts("[MessageBoxA] ");
    if (caption) { w_puts(caption); w_puts(": "); }
    if (text) w_puts(text);
    w_puts("\n");
    return 1;
}

/* Forward decls for GDI32 used by xuwin32_crt.h */
static MSAPI int w_Rectangle(void *hdc, int l, int t, int r, int b);
#include "xuwin32_crt.h"

static MSAPI void *wk_GetProcAddress(void *mod, const char *name);

/* ---------- XUCOCOA1 Export Table ---------- */
typedef struct {
    const char *name;
    uint64_t addr;
} XuCocoaExport;

typedef struct {
    uint64_t magic;
    uint64_t count;
    uint64_t entries_va;
} XuCocoaHeader;

static const XuCocoaExport g_win32_exports[] = {
    /* USER32 */
    {"RegisterClassExA", (uint64_t)(uintptr_t)&w_RegisterClassExA},
    {"RegisterClassA", (uint64_t)(uintptr_t)&w_RegisterClassA},
    {"CreateWindowExA", (uint64_t)(uintptr_t)&w_CreateWindowExA},
    {"ShowWindow", (uint64_t)(uintptr_t)&w_ShowWindow},
    {"UpdateWindow", (uint64_t)(uintptr_t)&w_UpdateWindow},
    {"GetMessageA", (uint64_t)(uintptr_t)&w_GetMessageA},
    {"PeekMessageA", (uint64_t)(uintptr_t)&w_PeekMessageA},
    {"TranslateMessage", (uint64_t)(uintptr_t)&w_TranslateMessage},
    {"DispatchMessageA", (uint64_t)(uintptr_t)&w_DispatchMessageA},
    {"DefWindowProcA", (uint64_t)(uintptr_t)&w_DefWindowProcA},
    {"PostQuitMessage", (uint64_t)(uintptr_t)&w_PostQuitMessage},
    {"BeginPaint", (uint64_t)(uintptr_t)&w_BeginPaint},
    {"EndPaint", (uint64_t)(uintptr_t)&w_EndPaint},
    {"FillRect", (uint64_t)(uintptr_t)&w_FillRect},
    {"GetClientRect", (uint64_t)(uintptr_t)&w_GetClientRect},
    {"InvalidateRect", (uint64_t)(uintptr_t)&w_InvalidateRect},
    {"LoadCursorA", (uint64_t)(uintptr_t)&w_LoadCursorA},
    {"LoadIconA", (uint64_t)(uintptr_t)&w_LoadIconA},
    {"DestroyWindow", (uint64_t)(uintptr_t)&w_DestroyWindow},
    {"MessageBoxA", (uint64_t)(uintptr_t)&w_MessageBoxA},
    {"DrawTextA", (uint64_t)(uintptr_t)&w_DrawTextA},
    {"SetWindowTextA", (uint64_t)(uintptr_t)&w_SetWindowTextA},
    {"GetSystemMetrics", (uint64_t)(uintptr_t)&w_GetSystemMetrics},
    /* KERNEL32 string helpers */
    {"lstrlenA", (uint64_t)(uintptr_t)&w_lstrlenA},
    {"lstrcpyA", (uint64_t)(uintptr_t)&w_lstrcpyA},
    {"lstrcmpA", (uint64_t)(uintptr_t)&w_lstrcmpA},
    /* GDI32 */
    {"CreateSolidBrush", (uint64_t)(uintptr_t)&w_CreateSolidBrush},
    {"CreatePen", (uint64_t)(uintptr_t)&w_CreatePen},
    {"CreateFontA", (uint64_t)(uintptr_t)&w_CreateFontA},
    {"DeleteObject", (uint64_t)(uintptr_t)&w_DeleteObject},
    {"SelectObject", (uint64_t)(uintptr_t)&w_SelectObject},
    {"GetStockObject", (uint64_t)(uintptr_t)&w_GetStockObject},
    {"SetTextColor", (uint64_t)(uintptr_t)&w_SetTextColor},
    {"SetBkMode", (uint64_t)(uintptr_t)&w_SetBkMode},
    {"SetBkColor", (uint64_t)(uintptr_t)&w_SetBkColor},
    {"TextOutA", (uint64_t)(uintptr_t)&w_TextOutA},
    {"Rectangle", (uint64_t)(uintptr_t)&w_Rectangle},
    {"Ellipse", (uint64_t)(uintptr_t)&w_Ellipse},
    {"SetPixel", (uint64_t)(uintptr_t)&w_SetPixel},
    {"IntersectClipRect", (uint64_t)(uintptr_t)&w_IntersectClipRect},
    {"SelectClipRgn", (uint64_t)(uintptr_t)&w_SelectClipRgn},
    {"MoveToEx", (uint64_t)(uintptr_t)&w_MoveToEx},
    {"LineTo", (uint64_t)(uintptr_t)&w_LineTo},
    {"GetDC", (uint64_t)(uintptr_t)&wg_GetDC},
    {"ReleaseDC", (uint64_t)(uintptr_t)&wg_ReleaseDC},
    {"CreateCompatibleDC", (uint64_t)(uintptr_t)&wg_CreateCompatibleDC},
    {"DeleteDC", (uint64_t)(uintptr_t)&wg_DeleteDC},
    {"RoundRect", (uint64_t)(uintptr_t)&wg_RoundRect},
    /* KERNEL32 / SHLWAPI extended */
    {"DeleteCriticalSection", (uint64_t)(uintptr_t)&wk_DeleteCriticalSection},
    {"EnterCriticalSection", (uint64_t)(uintptr_t)&wk_EnterCriticalSection},
    {"LeaveCriticalSection", (uint64_t)(uintptr_t)&wk_LeaveCriticalSection},
    {"InitializeCriticalSection", (uint64_t)(uintptr_t)&wk_InitializeCriticalSection},
    {"InitializeCriticalSectionAndSpinCount", (uint64_t)(uintptr_t)&wk_InitializeCriticalSectionAndSpinCount},
    {"InitializeCriticalSectionEx", (uint64_t)(uintptr_t)&wk_InitializeCriticalSectionEx},
    {"TryEnterCriticalSection", (uint64_t)(uintptr_t)&wk_TryEnterCriticalSection},
    {"CreateThread", (uint64_t)(uintptr_t)&wk_CreateThread},
    {"ExitThread", (uint64_t)(uintptr_t)&wk_ExitThread},
    {"GetExitCodeThread", (uint64_t)(uintptr_t)&wk_GetExitCodeThread},
    {"CloseHandle", (uint64_t)(uintptr_t)&wk_CloseHandle},
    {"SwitchToThread", (uint64_t)(uintptr_t)&wk_SwitchToThread},
    {"TlsAlloc", (uint64_t)(uintptr_t)&wk_TlsAlloc},
    {"TlsGetValue", (uint64_t)(uintptr_t)&wk_TlsGetValue},
    {"TlsSetValue", (uint64_t)(uintptr_t)&wk_TlsSetValue},
    {"GetModuleHandleA", (uint64_t)(uintptr_t)&wk_GetModuleHandleA},
    {"GetModuleFileNameA", (uint64_t)(uintptr_t)&wk_GetModuleFileNameA},
    {"LoadLibraryA", (uint64_t)(uintptr_t)&wk_LoadLibraryExA},
    {"LoadLibraryExA", (uint64_t)(uintptr_t)&wk_LoadLibraryExA},
    {"FreeLibrary", (uint64_t)(uintptr_t)&wk_FreeLibrary},
    {"GetProcAddress", (uint64_t)(uintptr_t)&wk_GetProcAddress},
    {"XuGpu3dOp", (uint64_t)(uintptr_t)&wk_XuGpu3dOp},
    {"GetCurrentProcess", (uint64_t)(uintptr_t)&wk_GetCurrentProcess},
    {"GetCurrentThread", (uint64_t)(uintptr_t)&wk_GetCurrentThread},
    {"GetCurrentThreadId", (uint64_t)(uintptr_t)&wk_GetCurrentThreadId},
    {"GetTickCount", (uint64_t)(uintptr_t)&wk_GetTickCount},
    {"SetUnhandledExceptionFilter", (uint64_t)(uintptr_t)&wc_ret0},
    {"TerminateProcess", (uint64_t)(uintptr_t)&wc_exit},
    {"VirtualProtect", (uint64_t)(uintptr_t)&wk_VirtualProtect},
    {"VirtualQuery", (uint64_t)(uintptr_t)&wk_VirtualQuery},
    {"FormatMessageA", (uint64_t)(uintptr_t)&wk_FormatMessageA},
    {"OutputDebugStringA", (uint64_t)(uintptr_t)&wc_nop},
    {"IsDebuggerPresent", (uint64_t)(uintptr_t)&wc_ret0},
    {"MultiByteToWideChar", (uint64_t)(uintptr_t)&wk_MultiByteToWideChar},
    {"WideCharToMultiByte", (uint64_t)(uintptr_t)&wk_WideCharToMultiByte},
    {"GetConsoleMode", (uint64_t)(uintptr_t)&wc_ret0},
    {"SetConsoleMode", (uint64_t)(uintptr_t)&wc_ret0},
    {"WriteConsoleW", (uint64_t)(uintptr_t)&wk_WriteConsoleW},
    {"AreFileApisANSI", (uint64_t)(uintptr_t)&wc_ret1},
    {"IsDBCSLeadByteEx", (uint64_t)(uintptr_t)&wc_ret0},
    {"CreateEventA", (uint64_t)(uintptr_t)&wc_ret1},
    {"SetEvent", (uint64_t)(uintptr_t)&wc_ret1},
    {"ResetEvent", (uint64_t)(uintptr_t)&wc_ret1},
    {"CreateSemaphoreA", (uint64_t)(uintptr_t)&wc_ret1},
    {"ReleaseSemaphore", (uint64_t)(uintptr_t)&wc_ret1},
    {"WaitForSingleObject", (uint64_t)(uintptr_t)&wk_WaitForSingleObject},
    {"WaitForMultipleObjects", (uint64_t)(uintptr_t)&wk_WaitForMultipleObjects},
    {"DuplicateHandle", (uint64_t)(uintptr_t)&wc_ret1},
    {"GetHandleInformation", (uint64_t)(uintptr_t)&wc_ret0},
    {"OpenProcess", (uint64_t)(uintptr_t)&wc_ret0},
    {"GetProcessAffinityMask", (uint64_t)(uintptr_t)&wk_GetProcessAffinityMask},
    {"SetProcessAffinityMask", (uint64_t)(uintptr_t)&wc_ret1},
    {"GetThreadPriority", (uint64_t)(uintptr_t)&wc_ret0},
    {"SetThreadPriority", (uint64_t)(uintptr_t)&wc_ret1},
    {"GetThreadContext", (uint64_t)(uintptr_t)&wc_ret0},
    {"SetThreadContext", (uint64_t)(uintptr_t)&wc_ret0},
    {"SuspendThread", (uint64_t)(uintptr_t)&wc_ret0},
    {"ResumeThread", (uint64_t)(uintptr_t)&wc_ret0},
    {"RaiseException", (uint64_t)(uintptr_t)&wc_abort},
    {"GetTimeZoneInformation", (uint64_t)(uintptr_t)&wk_GetTimeZoneInformation},
    {"PathIsRelativeA", (uint64_t)(uintptr_t)&wk_PathIsRelativeA},
    /* UCRT runtime / argv / env / setjmp */
    {"__p__acmdln", (uint64_t)(uintptr_t)&wc_p_acmdln},
    {"__p___argc", (uint64_t)(uintptr_t)&wc_p_argc},
    {"GetStartupInfoA", (uint64_t)(uintptr_t)&wk_GetStartupInfoA},
    {"atof", (uint64_t)(uintptr_t)&wc_atof},
    {"_ismbblead", (uint64_t)(uintptr_t)&wc_ret0},
    {"_assert", (uint64_t)(uintptr_t)&wc_assert_fn},
    {"__p___argv", (uint64_t)(uintptr_t)&wc_p_argv},
    {"__p___wargv", (uint64_t)(uintptr_t)&wc_p_wargv},
    {"__p__environ", (uint64_t)(uintptr_t)&wc_p_environ},
    {"__p__wenviron", (uint64_t)(uintptr_t)&wc_p_wenviron},
    {"__p__commode", (uint64_t)(uintptr_t)&wc_p_commode},
    {"__p__fmode", (uint64_t)(uintptr_t)&wc_p_fmode},
    {"_errno", (uint64_t)(uintptr_t)&wc_errno},
    {"__daylight", (uint64_t)(uintptr_t)&wc_daylight},
    {"__timezone", (uint64_t)(uintptr_t)&wc_timezone},
    {"__tzname", (uint64_t)(uintptr_t)&wc_tzname},
    {"_tzset", (uint64_t)(uintptr_t)&wc_nop},
    {"_configure_narrow_argv", (uint64_t)(uintptr_t)&wc_ret0},
    {"_configure_wide_argv", (uint64_t)(uintptr_t)&wc_ret0},
    {"_initialize_narrow_environment", (uint64_t)(uintptr_t)&wc_ret0},
    {"_initialize_wide_environment", (uint64_t)(uintptr_t)&wc_ret0},
    {"_initterm", (uint64_t)(uintptr_t)&wc_initterm},
    {"_initterm_e", (uint64_t)(uintptr_t)&wc_initterm_e},
    {"_crt_atexit", (uint64_t)(uintptr_t)&wc_ret0},
    {"_crt_at_quick_exit", (uint64_t)(uintptr_t)&wc_ret0},
    {"_cexit", (uint64_t)(uintptr_t)&wc_nop},
    {"_exit", (uint64_t)(uintptr_t)&wc_exit},
    {"exit", (uint64_t)(uintptr_t)&wc_exit},
    {"abort", (uint64_t)(uintptr_t)&wc_abort},
    {"_set_app_type", (uint64_t)(uintptr_t)&wc_nop},
    {"_set_new_mode", (uint64_t)(uintptr_t)&wc_ret0},
    {"_set_invalid_parameter_handler", (uint64_t)(uintptr_t)&wc_ret0},
    {"__setusermatherr", (uint64_t)(uintptr_t)&wc_nop},
    {"_configthreadlocale", (uint64_t)(uintptr_t)&wc_ret0},
    {"__C_specific_handler", (uint64_t)(uintptr_t)&wc_c_specific_handler},
    {"__intrinsic_setjmpex", (uint64_t)(uintptr_t)&xuwin_setjmp},
    {"_setjmp", (uint64_t)(uintptr_t)&xuwin_setjmp},
    {"setjmp", (uint64_t)(uintptr_t)&xuwin_setjmp},
    {"longjmp", (uint64_t)(uintptr_t)&xuwin_longjmp},
    {"signal", (uint64_t)(uintptr_t)&wc_signal},
    {"raise", (uint64_t)(uintptr_t)&wc_raise},
    {"getenv", (uint64_t)(uintptr_t)&wc_getenv},
    {"_beginthreadex", (uint64_t)(uintptr_t)&wc_beginthreadex},
    {"_endthreadex", (uint64_t)(uintptr_t)&wc_endthreadex},
    {"_wassert", (uint64_t)(uintptr_t)&wc_abort},
    /* UCRT heap */
    {"malloc", (uint64_t)(uintptr_t)&wc_malloc},
    {"calloc", (uint64_t)(uintptr_t)&wc_calloc},
    {"realloc", (uint64_t)(uintptr_t)&wc_realloc},
    {"free", (uint64_t)(uintptr_t)&wc_free},
    /* UCRT stdio */
    {"__acrt_iob_func", (uint64_t)(uintptr_t)&wc_iob_func},
    {"__stdio_common_vfprintf", (uint64_t)(uintptr_t)&wc_stdio_common_vfprintf},
    {"__stdio_common_vsprintf", (uint64_t)(uintptr_t)&wc_stdio_common_vsprintf},
    {"__stdio_common_vfwprintf", (uint64_t)(uintptr_t)&wc_stdio_common_vfwprintf},
    {"fopen", (uint64_t)(uintptr_t)&wc_fopen},
    {"_wfopen", (uint64_t)(uintptr_t)&wc_wfopen},
    {"_fdopen", (uint64_t)(uintptr_t)&wc_fdopen},
    {"freopen", (uint64_t)(uintptr_t)&wc_freopen},
    {"fclose", (uint64_t)(uintptr_t)&wc_fclose},
    {"fread", (uint64_t)(uintptr_t)&wc_fread},
    {"fwrite", (uint64_t)(uintptr_t)&wc_fwrite},
    {"fgets", (uint64_t)(uintptr_t)&wc_fgets},
    {"fputs", (uint64_t)(uintptr_t)&wc_fputs},
    {"puts", (uint64_t)(uintptr_t)&wc_puts},
    {"fputc", (uint64_t)(uintptr_t)&wc_fputc},
    {"getc", (uint64_t)(uintptr_t)&wc_getc},
    {"ungetc", (uint64_t)(uintptr_t)&wc_ungetc},
    {"fflush", (uint64_t)(uintptr_t)&wc_fflush},
    {"feof", (uint64_t)(uintptr_t)&wc_feof},
    {"ferror", (uint64_t)(uintptr_t)&wc_ferror},
    {"clearerr", (uint64_t)(uintptr_t)&wc_clearerr},
    {"fseek", (uint64_t)(uintptr_t)&wc_fseek},
    {"ftell", (uint64_t)(uintptr_t)&wc_ftell},
    {"setvbuf", (uint64_t)(uintptr_t)&wc_setvbuf},
    {"_fileno", (uint64_t)(uintptr_t)&wc_fileno},
    {"_isatty", (uint64_t)(uintptr_t)&wc_isatty},
    {"_lock_file", (uint64_t)(uintptr_t)&wc_lock_file},
    {"_unlock_file", (uint64_t)(uintptr_t)&wc_unlock_file},
    {"remove", (uint64_t)(uintptr_t)&wc_remove},
    {"rename", (uint64_t)(uintptr_t)&wc_rename},
    {"tmpfile", (uint64_t)(uintptr_t)&wc_tmpfile},
    {"tmpnam", (uint64_t)(uintptr_t)&wc_tmpnam},
    {"_open", (uint64_t)(uintptr_t)&wc_open},
    {"_close", (uint64_t)(uintptr_t)&wc_close},
    {"_write", (uint64_t)(uintptr_t)&wc_write_posix},
    {"_setmode", (uint64_t)(uintptr_t)&wc_setmode},
    {"_get_osfhandle", (uint64_t)(uintptr_t)&wc_get_osfhandle},
    {"_stat64", (uint64_t)(uintptr_t)&wc_stat64},
    {"_fstat64", (uint64_t)(uintptr_t)&wc_fstat64},
    {"_fullpath", (uint64_t)(uintptr_t)&wc_fullpath},
    {"perror", (uint64_t)(uintptr_t)&wc_perror},
    {"_popen", (uint64_t)(uintptr_t)&wc_popen},
    {"_pclose", (uint64_t)(uintptr_t)&wc_pclose},
    {"system", (uint64_t)(uintptr_t)&wc_system},
    /* UCRT string / ctype / locale / time / utility */
    {"memcpy", (uint64_t)(uintptr_t)&wc_memcpy},
    {"memset", (uint64_t)(uintptr_t)&wc_memset},
    {"memmove", (uint64_t)(uintptr_t)&wc_memmove},
    {"memcmp", (uint64_t)(uintptr_t)&wc_memcmp},
    {"memchr", (uint64_t)(uintptr_t)&wc_memchr},
    {"strlen", (uint64_t)(uintptr_t)&wc_strlen},
    {"strnlen", (uint64_t)(uintptr_t)&wc_strnlen},
    {"wcslen", (uint64_t)(uintptr_t)&wc_wcslen},
    {"wcsnlen", (uint64_t)(uintptr_t)&wc_wcsnlen},
    {"strcmp", (uint64_t)(uintptr_t)&wc_strcmp},
    {"strcoll", (uint64_t)(uintptr_t)&wc_strcmp},
    {"strncmp", (uint64_t)(uintptr_t)&wc_strncmp},
    {"_strnicmp", (uint64_t)(uintptr_t)&wc_strnicmp},
    {"strcpy", (uint64_t)(uintptr_t)&wc_strcpy},
    {"strncpy", (uint64_t)(uintptr_t)&wc_strncpy},
    {"strchr", (uint64_t)(uintptr_t)&wc_strchr},
    {"strrchr", (uint64_t)(uintptr_t)&wc_strrchr},
    {"strstr", (uint64_t)(uintptr_t)&wc_strstr},
    {"strspn", (uint64_t)(uintptr_t)&wc_strspn},
    {"strpbrk", (uint64_t)(uintptr_t)&wc_strpbrk},
    {"_strdup", (uint64_t)(uintptr_t)&wc_strdup},
    {"tolower", (uint64_t)(uintptr_t)&wc_tolower},
    {"toupper", (uint64_t)(uintptr_t)&wc_toupper},
    {"isalpha", (uint64_t)(uintptr_t)&wc_isalpha},
    {"isdigit", (uint64_t)(uintptr_t)&wc_isdigit},
    {"isalnum", (uint64_t)(uintptr_t)&wc_isalnum},
    {"isxdigit", (uint64_t)(uintptr_t)&wc_isxdigit},
    {"isspace", (uint64_t)(uintptr_t)&wc_isspace},
    {"isupper", (uint64_t)(uintptr_t)&wc_isupper},
    {"islower", (uint64_t)(uintptr_t)&wc_islower},
    {"iscntrl", (uint64_t)(uintptr_t)&wc_iscntrl},
    {"isprint", (uint64_t)(uintptr_t)&wc_isprint},
    {"isgraph", (uint64_t)(uintptr_t)&wc_isgraph},
    {"ispunct", (uint64_t)(uintptr_t)&wc_ispunct},
    {"atoi", (uint64_t)(uintptr_t)&wc_atoi},
    {"_ultoa", (uint64_t)(uintptr_t)&wc_ultoa},
    {"mbrtowc", (uint64_t)(uintptr_t)&wc_mbrtowc},
    {"wcrtomb", (uint64_t)(uintptr_t)&wc_wcrtomb},
    {"localeconv", (uint64_t)(uintptr_t)&wc_localeconv},
    {"setlocale", (uint64_t)(uintptr_t)&wc_setlocale},
    {"strerror", (uint64_t)(uintptr_t)&wc_strerror},
    {"qsort", (uint64_t)(uintptr_t)&wc_qsort},
    {"rand", (uint64_t)(uintptr_t)&wc_rand},
    {"rand_s", (uint64_t)(uintptr_t)&wc_rand_s},
    {"_time64", (uint64_t)(uintptr_t)&wc_time64},
    {"_difftime64", (uint64_t)(uintptr_t)&wc_difftime64},
    {"_gmtime64", (uint64_t)(uintptr_t)&wc_gmtime64},
    {"_localtime64", (uint64_t)(uintptr_t)&wc_localtime64},
    {"_localtime64_s", (uint64_t)(uintptr_t)&wc_localtime64_s},
    {"_mktime64", (uint64_t)(uintptr_t)&wc_mktime64},
    {"_mkgmtime64", (uint64_t)(uintptr_t)&wc_mktime64},
    {"clock", (uint64_t)(uintptr_t)&wc_clock},
    {"strftime", (uint64_t)(uintptr_t)&wc_strftime},
    /* UCRT math */
    {"acos", (uint64_t)(uintptr_t)&wm_acos},
    {"acosh", (uint64_t)(uintptr_t)&wm_acosh},
    {"asin", (uint64_t)(uintptr_t)&wm_asin},
    {"asinh", (uint64_t)(uintptr_t)&wm_asinh},
    {"atan", (uint64_t)(uintptr_t)&wm_atan},
    {"atan2", (uint64_t)(uintptr_t)&wm_atan2},
    {"atanh", (uint64_t)(uintptr_t)&wm_atanh},
    {"cbrt", (uint64_t)(uintptr_t)&wm_cbrt},
    {"ceil", (uint64_t)(uintptr_t)&wm_ceil},
    {"cos", (uint64_t)(uintptr_t)&wm_cos},
    {"cosh", (uint64_t)(uintptr_t)&wm_cosh},
    {"erf", (uint64_t)(uintptr_t)&wm_erf},
    {"erfc", (uint64_t)(uintptr_t)&wm_erfc},
    {"exp", (uint64_t)(uintptr_t)&wm_exp},
    {"exp2", (uint64_t)(uintptr_t)&wm_exp2},
    {"expm1", (uint64_t)(uintptr_t)&wm_expm1},
    {"fdim", (uint64_t)(uintptr_t)&wm_fdim},
    {"floor", (uint64_t)(uintptr_t)&wm_floor},
    {"fma", (uint64_t)(uintptr_t)&wm_fma},
    {"fmax", (uint64_t)(uintptr_t)&wm_fmax},
    {"fmin", (uint64_t)(uintptr_t)&wm_fmin},
    {"fmod", (uint64_t)(uintptr_t)&wm_fmod},
    {"frexp", (uint64_t)(uintptr_t)&wm_frexp},
    {"hypot", (uint64_t)(uintptr_t)&wm_hypot},
    {"_j0", (uint64_t)(uintptr_t)&wm_j0},
    {"_j1", (uint64_t)(uintptr_t)&wm_j1},
    {"_jn", (uint64_t)(uintptr_t)&wm_jn},
    {"ldexp", (uint64_t)(uintptr_t)&wm_ldexp},
    {"log", (uint64_t)(uintptr_t)&wm_log},
    {"log10", (uint64_t)(uintptr_t)&wm_log10},
    {"log1p", (uint64_t)(uintptr_t)&wm_log1p},
    {"log2", (uint64_t)(uintptr_t)&wm_log2},
    {"logb", (uint64_t)(uintptr_t)&wm_logb},
    {"modf", (uint64_t)(uintptr_t)&wm_modf},
    {"nearbyint", (uint64_t)(uintptr_t)&wm_nearbyint},
    {"nextafter", (uint64_t)(uintptr_t)&wm_nextafter},
    {"pow", (uint64_t)(uintptr_t)&wm_pow},
    {"remainder", (uint64_t)(uintptr_t)&wm_remainder},
    {"round", (uint64_t)(uintptr_t)&wm_round},
    {"sin", (uint64_t)(uintptr_t)&wm_sin},
    {"sinh", (uint64_t)(uintptr_t)&wm_sinh},
    {"sqrt", (uint64_t)(uintptr_t)&wm_sqrt},
    {"tan", (uint64_t)(uintptr_t)&wm_tan},
    {"tanh", (uint64_t)(uintptr_t)&wm_tanh},
    {"tgamma", (uint64_t)(uintptr_t)&wm_tgamma},
    {"trunc", (uint64_t)(uintptr_t)&wm_trunc},
    {"_y0", (uint64_t)(uintptr_t)&wm_y0},
    /* Wave 9: Winsock2 + WinMM waveOut */
    {"WSAStartup", (uint64_t)(uintptr_t)&ws_WSAStartup},
    {"WSACleanup", (uint64_t)(uintptr_t)&ws_WSACleanup},
    {"WSAGetLastError", (uint64_t)(uintptr_t)&ws_WSAGetLastError},
    {"WSASetLastError", (uint64_t)(uintptr_t)&ws_WSASetLastError},
    {"socket", (uint64_t)(uintptr_t)&ws_socket},
    {"bind", (uint64_t)(uintptr_t)&ws_bind},
    {"listen", (uint64_t)(uintptr_t)&ws_listen},
    {"accept", (uint64_t)(uintptr_t)&ws_accept},
    {"connect", (uint64_t)(uintptr_t)&ws_connect},
    {"send", (uint64_t)(uintptr_t)&ws_send},
    {"sendto", (uint64_t)(uintptr_t)&ws_sendto},
    {"recv", (uint64_t)(uintptr_t)&ws_recv},
    {"recvfrom", (uint64_t)(uintptr_t)&ws_recvfrom},
    {"closesocket", (uint64_t)(uintptr_t)&ws_closesocket},
    {"shutdown", (uint64_t)(uintptr_t)&ws_shutdown},
    {"setsockopt", (uint64_t)(uintptr_t)&ws_setsockopt},
    {"getsockopt", (uint64_t)(uintptr_t)&ws_getsockopt},
    {"getsockname", (uint64_t)(uintptr_t)&ws_getsockname},
    {"getpeername", (uint64_t)(uintptr_t)&ws_getpeername},
    {"ioctlsocket", (uint64_t)(uintptr_t)&ws_ioctlsocket},
    {"htons", (uint64_t)(uintptr_t)&ws_htons},
    {"ntohs", (uint64_t)(uintptr_t)&ws_htons},
    {"htonl", (uint64_t)(uintptr_t)&ws_htonl},
    {"ntohl", (uint64_t)(uintptr_t)&ws_htonl},
    {"inet_addr", (uint64_t)(uintptr_t)&ws_inet_addr},
    {"inet_pton", (uint64_t)(uintptr_t)&ws_inet_pton},
    {"inet_ntop", (uint64_t)(uintptr_t)&ws_inet_ntop},
    {"waveOutGetNumDevs", (uint64_t)(uintptr_t)&wm_waveOutGetNumDevs},
    {"waveOutOpen", (uint64_t)(uintptr_t)&wm_waveOutOpen},
    {"waveOutPrepareHeader", (uint64_t)(uintptr_t)&wm_waveOutPrepareHeader},
    {"waveOutWrite", (uint64_t)(uintptr_t)&wm_waveOutWrite},
    {"waveOutUnprepareHeader", (uint64_t)(uintptr_t)&wm_waveOutUnprepareHeader},
    {"waveOutReset", (uint64_t)(uintptr_t)&wm_waveOutReset},
    {"waveOutClose", (uint64_t)(uintptr_t)&wm_waveOutClose},
    {"waveOutSetVolume", (uint64_t)(uintptr_t)&wm_waveOutSetVolume},
    {"waveOutGetVolume", (uint64_t)(uintptr_t)&wm_waveOutGetVolume},
    {"_y1", (uint64_t)(uintptr_t)&wm_y1},
    {"_yn", (uint64_t)(uintptr_t)&wm_yn},
};

static MSAPI void *wk_GetProcAddress(void *mod, const char *name) {
    if (!name) return NULL;
    if (mod && mod != (void *)1) {
        uint64_t addr = (uint64_t)xuwin_syscall6(
            WIN_SYS_GET_PROC_ADDR,
            (uint64_t)(uintptr_t)mod,
            (uint64_t)(uintptr_t)name,
            0, 0, 0, 0
        );
        if (addr) return (void *)(uintptr_t)addr;
    }
    if ((uintptr_t)name < 0x10000ULL) return NULL;
    size_t n = sizeof(g_win32_exports) / sizeof(g_win32_exports[0]);
    for (size_t i = 0; i < n; i++) {
        if (w_strcmp(g_win32_exports[i].name, name) == 0)
            return (void *)(uintptr_t)g_win32_exports[i].addr;
    }
    return NULL;
}

__attribute__((section(".xucocoa_hdr"), used))
const XuCocoaHeader g_xuwin32_hdr = {
    0x31414F434F435558ULL, /* "XUCOCOA1" shared RT export format */
    sizeof(g_win32_exports) / sizeof(g_win32_exports[0]),
    (uint64_t)(uintptr_t)&g_win32_exports[0]
};
