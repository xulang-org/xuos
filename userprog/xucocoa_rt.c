#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "xurt_font8x8.h"
#include "xurt_math.h"
#include "xurt_alloc.h"

/* ---------- Low-level Darwin x86_64 BSD syscalls ---------- */
#define DARWIN_EXIT    0x02000001ULL
#define DARWIN_READ    0x02000003ULL
#define DARWIN_WRITE   0x02000004ULL
#define DARWIN_OPEN    0x02000005ULL
#define DARWIN_CLOSE   0x02000006ULL
#define DARWIN_UNLINK  0x0200000AULL
#define DARWIN_RECVFROM   0x0200001DULL
#define DARWIN_ACCEPT     0x0200001EULL
#define DARWIN_GETPEERNAME 0x0200001FULL
#define DARWIN_GETSOCKNAME 0x02000020ULL
#define DARWIN_MUNMAP  0x02000049ULL
#define DARWIN_SOCKET     0x02000061ULL
#define DARWIN_CONNECT    0x02000062ULL
#define DARWIN_BIND       0x02000068ULL
#define DARWIN_LISTEN     0x0200006AULL
#define DARWIN_GETTIMEOFDAY 0x02000074ULL
#define DARWIN_RENAME  0x02000080ULL
#define DARWIN_SENDTO     0x02000085ULL
#define DARWIN_SOCKETPAIR 0x02000087ULL
#define DARWIN_PWRITE  0x0200009AULL
#define DARWIN_MMAP    0x020000C5ULL
#define DARWIN_LSEEK   0x020000C7ULL
#define DARWIN_POLL    0x020000E6ULL
#define DARWIN_BSDTHREAD_CREATE    0x02000168ULL
#define DARWIN_BSDTHREAD_TERMINATE 0x02000169ULL
#define DARWIN_THREAD_SELFID       0x02000174ULL
#define DARWIN_ULOCK_WAIT          0x02000203ULL
#define DARWIN_ULOCK_WAKE          0x02000204ULL
#define DARWIN_XU_SURF_CREATE      0x02000208ULL
#define DARWIN_XU_SURF_COMMIT      0x02000209ULL
#define DARWIN_XU_SURF_POLL        0x0200020AULL
#define DARWIN_XU_SURF_DESTROY     0x0200020BULL
#define DARWIN_XU_AUDIO_WRITE      0x0200020CULL
#define DARWIN_XU_DLOPEN           0x0200020DULL
#define DARWIN_XU_DLSYM            0x0200020EULL
#define DARWIN_XU_DLCLOSE          0x0200020FULL
#define DARWIN_XU_GPU3D_OP         0x02000210ULL

extern void xucocoa_thread_tramp(void) __attribute__((visibility("hidden")));

extern int xucocoa_setjmp(void *buf);
extern void xucocoa_longjmp(void *buf, int val);
extern void xucocoa_chkstk_darwin(void);

#define FB_W 1280
#define FB_H 800
#define FB_BYTES (FB_W * FB_H * 4)

extern int64_t xucocoa_syscall6(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5);
extern uint64_t xucocoa_objc_msgSend_asm(void);
extern uint64_t xucocoa_objc_msgSend_stret_asm(void);
extern uint64_t xucocoa_objc_msgSendSuper2_asm(void);

static inline int64_t sys_write(int fd, const void *buf, size_t len) {
    return xucocoa_syscall6(DARWIN_WRITE, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)len, 0, 0, 0);
}
static inline int64_t sys_read(int fd, void *buf, size_t len) {
    return xucocoa_syscall6(DARWIN_READ, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)len, 0, 0, 0);
}
static inline int sys_open(const char *path, int flags) {
    return (int)xucocoa_syscall6(DARWIN_OPEN, (uint64_t)(uintptr_t)path, (uint64_t)flags, 0, 0, 0, 0);
}
static inline int sys_close(int fd) {
    return (int)xucocoa_syscall6(DARWIN_CLOSE, (uint64_t)fd, 0, 0, 0, 0, 0);
}
static inline int64_t sys_pwrite(int fd, const void *buf, size_t len, uint64_t off) {
    return xucocoa_syscall6(DARWIN_PWRITE, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)len, off, 0, 0);
}
static inline void *sys_mmap_anon(size_t len) {
    int64_t r = xucocoa_syscall6(DARWIN_MMAP, 0, (uint64_t)len, 3, 0x1002, (uint64_t)-1, 0);
    if (r <= 0 || (uint64_t)r >= (uint64_t)-4096LL) return NULL;
    return (void *)(uintptr_t)r;
}
static inline void sys_exit(int code) {
    xucocoa_syscall6(DARWIN_EXIT, (uint64_t)code, 0, 0, 0, 0, 0);
    for (;;) {}
}

/* ---------- Minimal libc helpers ---------- */
static size_t c_strlen(const char *s) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
static int c_strcmp(const char *a, const char *b) {
    if (a == b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}
static int c_strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t ca = (uint8_t)a[i], cb = (uint8_t)b[i];
        if (ca != cb) return (int)ca - (int)cb;
        if (!ca) return 0;
    }
    return 0;
}
static void *c_memset(void *dst, int v, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)v;
    return dst;
}
static void *c_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}
static void *c_memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];
    } else if (d > s) {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
    }
    return dst;
}
static int c_memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a, *pb = (const uint8_t *)b;
    for (size_t i = 0; i < n; i++) {
        if (pa[i] != pb[i]) return (int)pa[i] - (int)pb[i];
    }
    return 0;
}
static char *c_strcpy(char *dst, const char *src) {
    char *r = dst;
    while ((*dst++ = *src++)) {}
    return r;
}
static char *c_strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}
static void out_str(const char *s) {
    if (!s) return;
    sys_write(1, s, c_strlen(s));
}
static void out_u64(uint64_t v) {
    char buf[24];
    int i = 0;
    if (v == 0) { sys_write(1, "0", 1); return; }
    while (v > 0 && i < 23) { buf[i++] = (char)('0' + (v % 10)); v /= 10; }
    char rev[24];
    for (int j = 0; j < i; j++) rev[j] = buf[i - 1 - j];
    sys_write(1, rev, (size_t)i);
}
static void append_ch(char *dst, size_t cap, size_t *pos, char c) {
    if (*pos + 1 < cap) dst[(*pos)++] = c;
}
static void append_str(char *dst, size_t cap, size_t *pos, const char *s) {
    if (!s) s = "(null)";
    while (*s) append_ch(dst, cap, pos, *s++);
}
static void append_i64(char *dst, size_t cap, size_t *pos, int64_t v) {
    if (v < 0) { append_ch(dst, cap, pos, '-'); v = -v; }
    char tmp[24];
    int i = 0;
    uint64_t u = (uint64_t)v;
    if (u == 0) { append_ch(dst, cap, pos, '0'); return; }
    while (u > 0 && i < 23) { tmp[i++] = (char)('0' + (u % 10)); u /= 10; }
    while (i > 0) append_ch(dst, cap, pos, tmp[--i]);
}
static void append_u64_hex(char *dst, size_t cap, size_t *pos, uint64_t u) {
    static const char hx[] = "0123456789abcdef";
    char tmp[20];
    int i = 0;
    if (u == 0) { append_ch(dst, cap, pos, '0'); return; }
    while (u > 0 && i < 18) { tmp[i++] = hx[u & 15]; u >>= 4; }
    while (i > 0) append_ch(dst, cap, pos, tmp[--i]);
}

/* ---------- Thread-safe coalescing allocator backed by SYS_mmap ---------- */
static XurtHeap g_cocoa_heap = { 0, NULL, sys_mmap_anon };

static void *rt_malloc(size_t sz) { return xurt_malloc(&g_cocoa_heap, sz); }
static void *rt_calloc(size_t n, size_t sz) { return xurt_calloc(&g_cocoa_heap, n, sz); }
static void *rt_realloc(void *ptr, size_t sz) { return xurt_realloc(&g_cocoa_heap, ptr, sz); }
static void rt_free(void *ptr) { xurt_free(&g_cocoa_heap, ptr); }

/* ---------- Objective-C 2.0 ABI structures ---------- */
typedef struct {
    double x, y, w, h;
} NSRect;

typedef struct {
    uint64_t rdi, rsi, rdx, rcx, r8, r9;
    double xmm[8];
    uint64_t caller_stack;
    double ret_f0;
} ObjcCallFrame;

typedef struct {
    uint64_t isa;
    uint64_t superclass;
    uint64_t cache_ptr;
    uint64_t cache_vtable;
    uint64_t bits; /* class_ro_t* in low bits */
} ObjcClass;

typedef struct {
    uint32_t flags;
    uint32_t instanceStart;
    uint32_t instanceSize;
    uint32_t reserved;
    uint64_t ivarLayout;
    const char *name;
    uint64_t baseMethods;
} ObjcClassRO;

typedef struct {
    uint32_t entsizeAndFlags;
    uint32_t count;
} ObjcMethodList;

typedef struct {
    const char *name;
    const char *types;
    void *imp;
} ObjcMethodClassic;

typedef struct {
    int32_t name_off;
    int32_t types_off;
    int32_t imp_off;
} ObjcMethodSmall;

typedef struct {
    uint64_t isa;
    uint64_t flags;
    const char *data;
    uint64_t length;
} CFConstString;

typedef struct {
    uint64_t receiver;
    uint64_t super_class;
} ObjcSuper2;

/* ---------- Side-table metadata (never touches guest ivars!) ---------- */
enum {
    KIND_NONE = 0,
    KIND_OBJECT,
    KIND_STRING,
    KIND_APP,
    KIND_WINDOW,
    KIND_VIEW,
    KIND_LABEL,
    KIND_BUTTON,
    KIND_COLOR,
    KIND_FONT,
    KIND_GCTX
};

#define MAX_META 256
#define MAX_CHILDREN 32
#define MAX_WINDOWS 8

typedef struct {
    uint64_t obj;
    int kind;
    int is_custom_view;
    NSRect frame;
    char text[160];
    uint32_t bg_color;
    uint32_t fg_color;
    double font_size;
    int bold;
    uint64_t target;
    const char *action;
    uint64_t delegate;
    uint64_t content_view;
    uint64_t parent;
    uint64_t children[MAX_CHILDREN];
    int nchildren;
    int visible;
    int closed;
    uint64_t surf_h;
    uint32_t *surf_va;
    int surf_w;
    int surf_h_px;
} XuMeta;

static XuMeta g_meta[MAX_META];
static int g_meta_count = 0;
static uint64_t g_windows[MAX_WINDOWS];
static int g_win_count = 0;

/* Exported built-in class symbols */
uint64_t g_stack_chk_guard = 0x5855434F434F4100ULL;
uint64_t g_stdin_dummy = 1;
uint64_t g_stdout_dummy = 2;
uint64_t g_stderr_dummy = 3;
static int g_errno = 0;
static struct {
    char *decimal_point; char *thousands_sep; char *grouping;
    char *int_curr_symbol; char *currency_symbol; char *mon_decimal_point;
    char *mon_thousands_sep; char *mon_grouping; char *positive_sign; char *negative_sign;
} g_c_lconv = { ".", "", "", "", "", "", "", "", "", "" };
typedef struct {
    uint8_t  hdr[60];
    uint32_t runetype[256];
    int32_t  maplower[256];
    int32_t  mapupper[256];
    uint8_t  tail[76];
} DarwinRuneLocale;
_Static_assert(sizeof(DarwinRuneLocale) == 3208, "DarwinRuneLocale size");
_Static_assert(__builtin_offsetof(DarwinRuneLocale, runetype) == 60, "runetype off");
_Static_assert(__builtin_offsetof(DarwinRuneLocale, maplower) == 1084, "maplower off");
_Static_assert(__builtin_offsetof(DarwinRuneLocale, mapupper) == 2108, "mapupper off");

#define ML_ROW(b) \
    (b)+0,(b)+1,(b)+2,(b)+3,(b)+4,(b)+5,(b)+6,(b)+7, \
    (b)+8,(b)+9,(b)+10,(b)+11,(b)+12,(b)+13,(b)+14,(b)+15
#define ML_UPPER_ROW(b) \
    (b)+32,(b)+33,(b)+34,(b)+35,(b)+36,(b)+37,(b)+38,(b)+39, \
    (b)+40,(b)+41,(b)+42,(b)+43,(b)+44,(b)+45,(b)+46,(b)+47
#define MU_LOWER_ROW(b) \
    (b)-32,(b)-31,(b)-30,(b)-29,(b)-28,(b)-27,(b)-26,(b)-25, \
    (b)-24,(b)-23,(b)-22,(b)-21,(b)-20,(b)-19,(b)-18,(b)-17

static const DarwinRuneLocale g_rune_locale = {
    .hdr = { 'R','u','n','e','M','a','g','A','N','O','N','E' },
    .runetype = {
        0x200,0x200,0x200,0x200,0x200,0x200,0x200,0x200,
        0x200,0x24200,0x4200,0x4200,0x4200,0x4200,0x200,0x200,
        0x200,0x200,0x200,0x200,0x200,0x200,0x200,0x200,
        0x200,0x200,0x200,0x200,0x200,0x200,0x200,0x200,
        0x64000,0x42800,0x42800,0x42800,0x42800,0x42800,0x42800,0x42800,
        0x42800,0x42800,0x42800,0x42800,0x42800,0x42800,0x42800,0x42800,
        0x50c00,0x50c01,0x50c02,0x50c03,0x50c04,0x50c05,0x50c06,0x50c07,
        0x50c08,0x50c09,0x42800,0x42800,0x42800,0x42800,0x42800,0x42800,
        0x42800,0x5890a,0x5890b,0x5890c,0x5890d,0x5890e,0x5890f,0x48900,
        0x48900,0x48900,0x48900,0x48900,0x48900,0x48900,0x48900,0x48900,
        0x48900,0x48900,0x48900,0x48900,0x48900,0x48900,0x48900,0x48900,
        0x48900,0x48900,0x48900,0x42800,0x42800,0x42800,0x42800,0x42800,
        0x42800,0x5190a,0x5190b,0x5190c,0x5190d,0x5190e,0x5190f,0x41900,
        0x41900,0x41900,0x41900,0x41900,0x41900,0x41900,0x41900,0x41900,
        0x41900,0x41900,0x41900,0x41900,0x41900,0x41900,0x41900,0x41900,
        0x41900,0x41900,0x41900,0x42800,0x42800,0x42800,0x42800,0x200,
    },
    .maplower = {
        ML_ROW(0x00), ML_ROW(0x10), ML_ROW(0x20), ML_ROW(0x30),
        0x40, 0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x6b,0x6c,0x6d,0x6e,0x6f,
        0x70,0x71,0x72,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a, 0x5b,0x5c,0x5d,0x5e,0x5f,
        ML_ROW(0x60), ML_ROW(0x70),
        ML_ROW(0x80), ML_ROW(0x90), ML_ROW(0xa0), ML_ROW(0xb0),
        ML_ROW(0xc0), ML_ROW(0xd0), ML_ROW(0xe0), ML_ROW(0xf0),
    },
    .mapupper = {
        ML_ROW(0x00), ML_ROW(0x10), ML_ROW(0x20), ML_ROW(0x30),
        ML_ROW(0x40), ML_ROW(0x50),
        0x60, 0x41,0x42,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x4f,
        0x50,0x51,0x52,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a, 0x7b,0x7c,0x7d,0x7e,0x7f,
        ML_ROW(0x80), ML_ROW(0x90), ML_ROW(0xa0), ML_ROW(0xb0),
        ML_ROW(0xc0), ML_ROW(0xd0), ML_ROW(0xe0), ML_ROW(0xf0),
    },
};
#undef ML_ROW
#undef ML_UPPER_ROW
#undef MU_LOWER_ROW
uint64_t g_objc_empty_cache[2] = {0, 0};
uint64_t g_cfstring_isa = 0;
uint64_t g_nsapp = 0;

static ObjcClass g_meta_NSObject;
static ObjcClass g_cls_NSObject;
static ObjcClass g_cls_NSString;
static ObjcClass g_cls_NSAutoreleasePool;
static ObjcClass g_cls_NSApplication;
static ObjcClass g_cls_NSWindow;
static ObjcClass g_meta_NSView;
static ObjcClass g_cls_NSView;
static ObjcClass g_cls_NSTextField;
static ObjcClass g_cls_NSButton;
static ObjcClass g_cls_NSColor;
static ObjcClass g_cls_NSFont;
static ObjcClass g_cls_NSGraphicsContext;
static uint64_t g_gctx_singleton = 0;

/* Telemetry */
static uint64_t g_objc_calls = 0;
static uint64_t g_fb_presents = 0;
static int g_pool_depth = 0;
static int g_app_running = 0;
static uint32_t *g_backbuf = NULL;
static int g_cur_fb_w = FB_W;
static int g_cur_fb_h = FB_H;
static uint32_t *g_backdrop = NULL;
static int g_backdrop_captured = 0;
static int g_rootless = 0;
static uint32_t g_fill_color = 0xFFFFFF;
static uint32_t g_cg_fill_color = 0xFFFFFF;
static uint32_t g_cg_stroke_color = 0xFFFFFF;
static int g_active_vx = 0, g_active_vy = 0, g_active_vw = 0, g_active_vh = 0;
static int g_clip_x0 = 0, g_clip_y0 = 0, g_clip_x1 = FB_W, g_clip_y1 = FB_H;
typedef struct {
    int x0, y0, x1, y1;
    uint32_t fill, cg_fill, cg_stroke;
} CgSaveState;
static CgSaveState g_cg_stack[16];
static int g_cg_sp = 0;
static int g_active_win_ox = 0, g_active_win_oy = 0, g_active_win_h = 0;
static uint64_t g_active_window = 0;

static int is_builtin_class(uint64_t p) {
    return p == (uint64_t)(uintptr_t)&g_cls_NSObject ||
           p == (uint64_t)(uintptr_t)&g_meta_NSObject ||
           p == (uint64_t)(uintptr_t)&g_cls_NSString ||
           p == (uint64_t)(uintptr_t)&g_cls_NSAutoreleasePool ||
           p == (uint64_t)(uintptr_t)&g_cls_NSApplication ||
           p == (uint64_t)(uintptr_t)&g_cls_NSWindow ||
           p == (uint64_t)(uintptr_t)&g_cls_NSView ||
           p == (uint64_t)(uintptr_t)&g_meta_NSView ||
           p == (uint64_t)(uintptr_t)&g_cls_NSTextField ||
           p == (uint64_t)(uintptr_t)&g_cls_NSButton ||
           p == (uint64_t)(uintptr_t)&g_cls_NSColor ||
           p == (uint64_t)(uintptr_t)&g_cls_NSFont ||
           p == (uint64_t)(uintptr_t)&g_cls_NSGraphicsContext;
}

static XuMeta *meta_get(uint64_t obj) {
    if (!obj) return NULL;
    for (int i = 0; i < g_meta_count; i++) {
        if (g_meta[i].obj == obj) return &g_meta[i];
    }
    return NULL;
}

static XuMeta *meta_ensure(uint64_t obj, int kind) {
    XuMeta *m = meta_get(obj);
    if (m) return m;
    if (g_meta_count >= MAX_META) return NULL;
    m = &g_meta[g_meta_count++];
    c_memset(m, 0, sizeof(*m));
    m->obj = obj;
    m->kind = kind;
    m->bg_color = 0x1E2533;
    m->fg_color = 0xFFFFFF;
    m->font_size = 13.0;
    return m;
}

static const char *str_cstr(uint64_t obj) {
    if (!obj) return "";
    uint64_t isa = *(uint64_t *)(uintptr_t)obj;
    if (isa == (uint64_t)(uintptr_t)&g_cfstring_isa) {
        const CFConstString *cf = (const CFConstString *)(uintptr_t)obj;
        return cf->data ? cf->data : "";
    }
    XuMeta *m = meta_get(obj);
    if (m && m->kind == KIND_STRING) return m->text;
    return "";
}

static uint64_t make_nsstring(const char *s) {
    uint64_t *obj = (uint64_t *)rt_malloc(16);
    if (!obj) return 0;
    obj[0] = (uint64_t)(uintptr_t)&g_cls_NSString;
    XuMeta *m = meta_ensure((uint64_t)(uintptr_t)obj, KIND_STRING);
    if (m && s) c_strncpy(m->text, s, sizeof(m->text) - 1);
    return (uint64_t)(uintptr_t)obj;
}

static uint64_t make_color(uint32_t rgb) {
    uint64_t *obj = (uint64_t *)rt_malloc(16);
    if (!obj) return 0;
    obj[0] = (uint64_t)(uintptr_t)&g_cls_NSColor;
    XuMeta *m = meta_ensure((uint64_t)(uintptr_t)obj, KIND_COLOR);
    if (m) m->bg_color = rgb & 0xFFFFFFu;
    return (uint64_t)(uintptr_t)obj;
}

static uint64_t make_font(double size, int bold) {
    uint64_t *obj = (uint64_t *)rt_malloc(16);
    if (!obj) return 0;
    obj[0] = (uint64_t)(uintptr_t)&g_cls_NSFont;
    XuMeta *m = meta_ensure((uint64_t)(uintptr_t)obj, KIND_FONT);
    if (m) { m->font_size = size; m->bold = bold; }
    return (uint64_t)(uintptr_t)obj;
}

static int color_u8(double v) {
    if (v <= 0.0) return 0;
    if (v >= 1.0) return 255;
    return (int)(v * 255.0 + 0.5);
}

static uint32_t rgba_to_u32(double r, double g, double b) {
    return ((uint32_t)color_u8(r) << 16) | ((uint32_t)color_u8(g) << 8) | (uint32_t)color_u8(b);
}

static int is_descendant_of(uint64_t cls, uint64_t target) {
    uint64_t cur = cls;
    for (int depth = 0; depth < 16 && cur; depth++) {
        if (cur == target) return 1;
        if (is_builtin_class(cur)) {
            if (cur == (uint64_t)(uintptr_t)&g_cls_NSView && target == (uint64_t)(uintptr_t)&g_cls_NSObject) return 1;
            return 0;
        }
        ObjcClass *c = (ObjcClass *)(uintptr_t)cur;
        cur = c->superclass;
    }
    return 0;
}

static void *lookup_guest_method(uint64_t cls, const char *sel) {
    if (!cls || !sel || is_builtin_class(cls)) return NULL;
    uint64_t cur = cls;
    for (int depth = 0; depth < 8 && cur && !is_builtin_class(cur); depth++) {
        ObjcClass *c = (ObjcClass *)(uintptr_t)cur;
        uint64_t ro_ptr = c->bits & ~7ULL;
        if (ro_ptr) {
            ObjcClassRO *ro = (ObjcClassRO *)(uintptr_t)ro_ptr;
            if (ro->baseMethods) {
                ObjcMethodList *ml = (ObjcMethodList *)(uintptr_t)ro->baseMethods;
                uint32_t ef = ml->entsizeAndFlags;
                uint32_t cnt = ml->count;
                if (cnt <= 256) {
                    if (ef & 0x80000000u) {
                        uint8_t *base = (uint8_t *)ml + 8;
                        for (uint32_t i = 0; i < cnt; i++) {
                            ObjcMethodSmall *sm = (ObjcMethodSmall *)(base + (size_t)i * 12);
                            const char *mname = NULL;
                            uintptr_t np = (uintptr_t)&sm->name_off + (intptr_t)sm->name_off;
                            if (ef & 0x40000000u) {
                                mname = (const char *)np;
                            } else {
                                mname = *(const char **)np;
                            }
                            if (mname && c_strcmp(mname, sel) == 0) {
                                uintptr_t ip = (uintptr_t)&sm->imp_off + (intptr_t)sm->imp_off;
                                return (void *)ip;
                            }
                        }
                    } else {
                        uint32_t esz = ef & 0xFFFFu;
                        if (esz < 24) esz = 24;
                        uint8_t *base = (uint8_t *)ml + 8;
                        for (uint32_t i = 0; i < cnt; i++) {
                            ObjcMethodClassic *cm = (ObjcMethodClassic *)(base + (size_t)i * esz);
                            if (cm->name && c_strcmp(cm->name, sel) == 0) {
                                return cm->imp;
                            }
                        }
                    }
                }
            }
        }
        cur = c->superclass;
    }
    return NULL;
}

static size_t class_instance_size(uint64_t cls) {
    if (!cls || is_builtin_class(cls)) return 32;
    ObjcClass *c = (ObjcClass *)(uintptr_t)cls;
    uint64_t ro_ptr = c->bits & ~7ULL;
    if (ro_ptr) {
        ObjcClassRO *ro = (ObjcClassRO *)(uintptr_t)ro_ptr;
        if (ro->instanceSize >= 8 && ro->instanceSize <= 4096) {
            return ro->instanceSize < 32 ? 32 : (size_t)ro->instanceSize;
        }
    }
    return 64;
}

static int class_kind(uint64_t cls) {
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSApplication) return KIND_APP;
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSWindow) return KIND_WINDOW;
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSTextField) return KIND_LABEL;
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSButton) return KIND_BUTTON;
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSColor) return KIND_COLOR;
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSFont) return KIND_FONT;
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSString) return KIND_STRING;
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSGraphicsContext) return KIND_GCTX;
    if (cls == (uint64_t)(uintptr_t)&g_cls_NSView || is_descendant_of(cls, (uint64_t)(uintptr_t)&g_cls_NSView)) return KIND_VIEW;
    return KIND_OBJECT;
}

static uint64_t objc_alloc_obj(uint64_t cls) {
    if (!cls) return 0;
    size_t sz = class_instance_size(cls);
    uint64_t *obj = (uint64_t *)rt_malloc(sz);
    if (!obj) return 0;
    obj[0] = cls;
    int k = class_kind(cls);
    XuMeta *m = meta_ensure((uint64_t)(uintptr_t)obj, k);
    if (m && k == KIND_VIEW && !is_builtin_class(cls)) {
        m->is_custom_view = 1;
    }
    return (uint64_t)(uintptr_t)obj;
}

static void format_simple(char *out, size_t cap, const char *fmt, uint64_t a0, uint64_t a1, uint64_t a2) {
    size_t pos = 0;
    uint64_t args[3] = {a0, a1, a2};
    int ai = 0;
    for (int i = 0; fmt && fmt[i]; i++) {
        if (fmt[i] != '%') {
            append_ch(out, cap, &pos, fmt[i]);
            continue;
        }
        i++;
        if (!fmt[i]) break;
        if (fmt[i] == '%') { append_ch(out, cap, &pos, '%'); continue; }
        while (fmt[i] == '0' || fmt[i] == '-' || fmt[i] == '.' || (fmt[i] >= '1' && fmt[i] <= '9')) i++;
        if (!fmt[i]) break;
        int is_long = 0;
        if (fmt[i] == 'l') { is_long = 1; i++; }
        if (fmt[i] == 'l') { is_long = 1; i++; }
        (void)is_long;
        uint64_t av = (ai < 3) ? args[ai++] : 0;
        if (fmt[i] == '@') {
            append_str(out, cap, &pos, str_cstr(av));
        } else if (fmt[i] == 's') {
            append_str(out, cap, &pos, (const char *)(uintptr_t)av);
        } else if (fmt[i] == 'd' || fmt[i] == 'i') {
            append_i64(out, cap, &pos, (int64_t)av);
        } else if (fmt[i] == 'u') {
            append_i64(out, cap, &pos, (int64_t)av);
        } else if (fmt[i] == 'x' || fmt[i] == 'X') {
            append_u64_hex(out, cap, &pos, av);
        } else {
            append_ch(out, cap, &pos, fmt[i]);
        }
    }
    out[pos] = '\0';
}

/* ---------- CoreGraphics / AppKit drawing into backbuffer ---------- */
static void draw_cocoa_rect(double rx, double ry, double rw, double rh, uint32_t col) {
    if (!g_backbuf) return;
    int sx = g_active_vx + (int)(rx + 0.5);
    int sy = g_active_vy + g_active_vh - (int)(ry + rh + 0.5);
    int sw = (int)(rw + 0.5);
    int sh = (int)(rh + 0.5);
    int x0 = sx, y0 = sy, x1 = sx + sw, y1 = sy + sh;
    if (x0 < g_clip_x0) x0 = g_clip_x0;
    if (y0 < g_clip_y0) y0 = g_clip_y0;
    if (x1 > g_clip_x1) x1 = g_clip_x1;
    if (y1 > g_clip_y1) y1 = g_clip_y1;
    if (x1 <= x0 || y1 <= y0) return;
    xurt_fill_rect(g_backbuf, g_cur_fb_w, g_cur_fb_h, x0, y0, x1 - x0, y1 - y0, col);
}

static void rt_NSRectFill(NSRect r) {
    draw_cocoa_rect(r.x, r.y, r.w, r.h, g_fill_color);
}
static void rt_NSFrameRect(NSRect r) {
    draw_cocoa_rect(r.x, r.y, r.w, 1.0, g_fill_color);
    draw_cocoa_rect(r.x, r.y + r.h - 1.0, r.w, 1.0, g_fill_color);
    draw_cocoa_rect(r.x, r.y, 1.0, r.h, g_fill_color);
    draw_cocoa_rect(r.x + r.w - 1.0, r.y, 1.0, r.h, g_fill_color);
}
static void rt_CGContextSaveGState(void *ctx) {
    (void)ctx;
    if (g_cg_sp < 16) {
        g_cg_stack[g_cg_sp].x0 = g_clip_x0;
        g_cg_stack[g_cg_sp].y0 = g_clip_y0;
        g_cg_stack[g_cg_sp].x1 = g_clip_x1;
        g_cg_stack[g_cg_sp].y1 = g_clip_y1;
        g_cg_stack[g_cg_sp].fill = g_fill_color;
        g_cg_stack[g_cg_sp].cg_fill = g_cg_fill_color;
        g_cg_stack[g_cg_sp].cg_stroke = g_cg_stroke_color;
        g_cg_sp++;
    }
}
static void rt_CGContextRestoreGState(void *ctx) {
    (void)ctx;
    if (g_cg_sp > 0) {
        g_cg_sp--;
        g_clip_x0 = g_cg_stack[g_cg_sp].x0;
        g_clip_y0 = g_cg_stack[g_cg_sp].y0;
        g_clip_x1 = g_cg_stack[g_cg_sp].x1;
        g_clip_y1 = g_cg_stack[g_cg_sp].y1;
        g_fill_color = g_cg_stack[g_cg_sp].fill;
        g_cg_fill_color = g_cg_stack[g_cg_sp].cg_fill;
        g_cg_stroke_color = g_cg_stack[g_cg_sp].cg_stroke;
    }
}
static void rt_CGContextSetRGBFillColor(void *ctx, double r, double g, double b, double a) {
    (void)ctx; (void)a;
    g_cg_fill_color = rgba_to_u32(r, g, b);
}
static void rt_CGContextSetRGBStrokeColor(void *ctx, double r, double g, double b, double a) {
    (void)ctx; (void)a;
    g_cg_stroke_color = rgba_to_u32(r, g, b);
}
static void rt_CGContextFillRect(void *ctx, NSRect r) {
    (void)ctx;
    draw_cocoa_rect(r.x, r.y, r.w, r.h, g_cg_fill_color);
}
static void rt_CGContextStrokeRect(void *ctx, NSRect r) {
    (void)ctx;
    draw_cocoa_rect(r.x, r.y, r.w, 1.0, g_cg_stroke_color);
    draw_cocoa_rect(r.x, r.y + r.h - 1.0, r.w, 1.0, g_cg_stroke_color);
    draw_cocoa_rect(r.x, r.y, 1.0, r.h, g_cg_stroke_color);
    draw_cocoa_rect(r.x + r.w - 1.0, r.y, 1.0, r.h, g_cg_stroke_color);
}
static void rt_CGContextClipToRect(void *ctx, NSRect r) {
    (void)ctx;
    int sx = g_active_vx + (int)(r.x + 0.5);
    int sy = g_active_vy + g_active_vh - (int)(r.y + r.h + 0.5);
    int ex = sx + (int)(r.w + 0.5);
    int ey = sy + (int)(r.h + 0.5);
    if (sx > g_clip_x0) g_clip_x0 = sx;
    if (sy > g_clip_y0) g_clip_y0 = sy;
    if (ex < g_clip_x1) g_clip_x1 = ex;
    if (ey < g_clip_y1) g_clip_y1 = ey;
}

static int is_smoke_mode_cached(void) {
    static int checked = 0;
    static int smoke = 0;
    if (checked) return smoke;
    checked = 1;
    char buf[64];
    c_memset(buf, 0, sizeof(buf));
    int fd = sys_open("/proc/mode", 0);
    if (fd < 0) return 0;
    int64_t n = sys_read(fd, buf, sizeof(buf) - 1);
    sys_close(fd);
    if (n > 0 && c_strncmp(buf, "smoke", 5) == 0) smoke = 1;
    return smoke;
}

static void capture_live_backdrop(void) {
    if (g_backdrop_captured) return;
    g_backdrop_captured = 1;
    if (is_smoke_mode_cached()) return;
    if (!g_backdrop) {
        g_backdrop = (uint32_t *)sys_mmap_anon(FB_BYTES);
        if (!g_backdrop) return;
    }
    int fd = sys_open("/dev/fb0", 0);
    if (fd >= 0) {
        int64_t n = sys_read(fd, g_backdrop, FB_BYTES);
        sys_close(fd);
        if (n == FB_BYTES && xurt_has_live_backdrop(g_backdrop, FB_W, FB_H)) {
            g_rootless = 1;
        }
    }
}

static int compute_win_x(XuMeta *wm, int ww) {
    if (g_rootless && wm->frame.x >= 200.0 && wm->frame.x <= 320.0 && wm->frame.y >= 100.0) {
        return 36;
    }
    int wx = (int)wm->frame.x;
    if (wx < 12 || wx + ww > FB_W - 12) wx = (FB_W - ww) / 2;
    return wx;
}

static int compute_win_y(XuMeta *wm, int wh) {
    if (g_rootless && wm->frame.x >= 200.0 && wm->frame.x <= 320.0 && wm->frame.y >= 100.0) {
        return 56;
    }
    int wy = (int)wm->frame.y;
    if (wy < 36 || wy + wh + 34 > FB_H - 12) {
        wy = (FB_H - wh) / 2;
        if (wy < 42) wy = 42;
    }
    return wy;
}

static void render_window_contents(XuMeta *wm, int wx, int wy, int ww, int wh, int title_h) {
    xurt_draw_xuos_window_chrome(
        g_backbuf, g_cur_fb_w, g_cur_fb_h, wx, wy, ww, wh, title_h,
        wm->bg_color, wm->text, "macOS Cocoa", XURT_BRAND_500
    );

    g_active_win_ox = wx;
    g_active_win_oy = wy + title_h;
    g_active_win_h = wh;

    XuMeta *cv = meta_get(wm->content_view);
    if (!cv) return;

    if (cv->is_custom_view) {
        uint64_t cls = *(uint64_t *)(uintptr_t)cv->obj;
        void *imp = lookup_guest_method(cls, "drawRect:");
        if (imp) {
            g_active_vx = g_active_win_ox;
            g_active_vy = g_active_win_oy;
            g_active_vw = ww;
            g_active_vh = wh;
            g_clip_x0 = g_active_win_ox;
            g_clip_y0 = g_active_win_oy;
            g_clip_x1 = g_active_win_ox + ww;
            g_clip_y1 = g_active_win_oy + wh;
            g_cg_sp = 0;
            g_fill_color = cv->bg_color;
            g_cg_fill_color = cv->fg_color;
            typedef void (*DrawRectImp)(uint64_t, const char *, NSRect);
            NSRect dr = {0, 0, cv->frame.w > 0 ? cv->frame.w : (double)ww, cv->frame.h > 0 ? cv->frame.h : (double)wh};
            ((DrawRectImp)imp)(cv->obj, "drawRect:", dr);
        }
    }

    for (int ci = 0; ci < cv->nchildren; ci++) {
        XuMeta *cm = meta_get(cv->children[ci]);
        if (!cm) continue;
        int sx = g_active_win_ox + (int)(cm->frame.x + 0.5);
        int sy = g_active_win_oy + wh - (int)(cm->frame.y + cm->frame.h + 0.5);
        int sw = (int)(cm->frame.w + 0.5);
        int sh = (int)(cm->frame.h + 0.5);

        if (cm->is_custom_view) {
            uint64_t cls = *(uint64_t *)(uintptr_t)cm->obj;
            void *imp = lookup_guest_method(cls, "drawRect:");
            if (imp) {
                g_active_vx = sx;
                g_active_vy = sy;
                g_active_vw = sw;
                g_active_vh = sh;
                g_clip_x0 = sx;
                g_clip_y0 = sy;
                g_clip_x1 = sx + sw;
                g_clip_y1 = sy + sh;
                g_cg_sp = 0;
                g_fill_color = cm->bg_color;
                g_cg_fill_color = cm->fg_color;
                typedef void (*DrawRectImp)(uint64_t, const char *, NSRect);
                NSRect dr = {0, 0, cm->frame.w, cm->frame.h};
                ((DrawRectImp)imp)(cm->obj, "drawRect:", dr);
            } else {
                xurt_fill_rect(g_backbuf, g_cur_fb_w, g_cur_fb_h, sx, sy, sw, sh, cm->bg_color);
            }
        } else if (cm->kind == KIND_LABEL) {
            int scale = (cm->font_size >= 20.0) ? 2 : 1;
            int ty = sy + (sh - 8 * scale) / 2;
            if (ty < sy) ty = sy;
            xurt_draw_text(g_backbuf, g_cur_fb_w, g_cur_fb_h, sx, ty, cm->text, scale, cm->fg_color);
        } else if (cm->kind == KIND_BUTTON) {
            uint32_t btn_bg = (ci == cv->nchildren - 2) ? XURT_BRAND_500 : XURT_DARK_ELEVATED;
            uint32_t btn_bd = (ci == cv->nchildren - 2) ? XURT_BRAND_GLOW : XURT_DARK_BORDER;
            xurt_fill_rect(g_backbuf, g_cur_fb_w, g_cur_fb_h, sx, sy, sw, sh, btn_bg);
            xurt_draw_rect_border(g_backbuf, g_cur_fb_w, g_cur_fb_h, sx, sy, sw, sh, 1, btn_bd);
            int blen = (int)c_strlen(cm->text);
            int bx = sx + (sw - blen * 8) / 2;
            int by = sy + (sh - 8) / 2;
            xurt_draw_text(g_backbuf, g_cur_fb_w, g_cur_fb_h, bx, by, cm->text, 1, XURT_DARK_TEXT);
        } else {
            xurt_fill_rect(g_backbuf, g_cur_fb_w, g_cur_fb_h, sx, sy, sw, sh, cm->bg_color);
        }
    }
}

static void render_desktop_and_windows(void) {
    int used_displayd = 0;
    int title_h = 34;

    if (!is_smoke_mode_cached()) {
        for (int wi = 0; wi < g_win_count; wi++) {
            XuMeta *wm = meta_get(g_windows[wi]);
            if (!wm || !wm->visible || wm->closed) continue;
            int ww = (int)wm->frame.w;
            int wh = (int)wm->frame.h;
            if (ww <= 0) ww = 720;
            if (wh <= 0) wh = 460;
            int wx = compute_win_x(wm, ww);
            int wy = compute_win_y(wm, wh);
            if (!wm->surf_h) {
                uint64_t sva = 0;
                int64_t sh = xucocoa_syscall6(
                    DARWIN_XU_SURF_CREATE,
                    ((uint64_t)(uint32_t)wx) | (((uint64_t)(uint32_t)wy) << 32),
                    ((uint64_t)(uint32_t)ww) | (((uint64_t)(uint32_t)(wh + title_h)) << 32),
                    (uint64_t)(wi + 10),
                    (uint64_t)(uintptr_t)&sva, 0, 0
                );
                if (sh > 0 && sva) {
                    wm->surf_h = (uint64_t)sh;
                    wm->surf_va = (uint32_t *)(uintptr_t)sva;
                    wm->surf_w = ww;
                    wm->surf_h_px = wh + title_h;
                }
            }
            if (wm->surf_h && wm->surf_va) {
                uint32_t *saved_bb = g_backbuf;
                int saved_w = g_cur_fb_w, saved_h = g_cur_fb_h;
                g_backbuf = wm->surf_va;
                g_cur_fb_w = wm->surf_w;
                g_cur_fb_h = wm->surf_h_px;
                render_window_contents(wm, 0, 0, ww, wh, title_h);
                g_backbuf = saved_bb;
                g_cur_fb_w = saved_w;
                g_cur_fb_h = saved_h;
                int64_t pr = xucocoa_syscall6(
                    DARWIN_XU_SURF_COMMIT, wm->surf_h,
                    0,
                    ((uint64_t)(uint32_t)wm->surf_w) | (((uint64_t)(uint32_t)wm->surf_h_px) << 32),
                    0, 0, 0
                );
                if (pr > 0) g_fb_presents++;
                used_displayd = 1;
            }
        }
        if (used_displayd) return;
    }

    if (!g_backbuf) {
        g_backbuf = (uint32_t *)sys_mmap_anon(FB_BYTES);
        if (!g_backbuf) return;
    }
    g_cur_fb_w = FB_W;
    g_cur_fb_h = FB_H;
    capture_live_backdrop();

    if (g_rootless && g_backdrop) {
        c_memcpy(g_backbuf, g_backdrop, FB_BYTES);
    } else {
        xurt_draw_xuos_standalone_backdrop(g_backbuf, FB_W, FB_H, "XuCocoa", "macOS Cocoa");
    }

    for (int wi = 0; wi < g_win_count; wi++) {
        XuMeta *wm = meta_get(g_windows[wi]);
        if (!wm || !wm->visible || wm->closed) continue;
        int ww = (int)wm->frame.w;
        int wh = (int)wm->frame.h;
        if (ww <= 0) ww = 720;
        if (wh <= 0) wh = 460;
        int wx = compute_win_x(wm, ww);
        int wy = compute_win_y(wm, wh);
        render_window_contents(wm, wx, wy, ww, wh, title_h);
    }

    int fb_fd = sys_open("/dev/fb0", 2);
    if (fb_fd >= 0) {
        int64_t wr = sys_pwrite(fb_fd, g_backbuf, FB_BYTES, 0);
        if (wr > 0) g_fb_presents++;
        sys_close(fb_fd);
    }
}

static int is_smoke_mode(void) {
    return is_smoke_mode_cached();
}

static int count_total_subviews(void) {
    int total = 0;
    for (int wi = 0; wi < g_win_count; wi++) {
        XuMeta *wm = meta_get(g_windows[wi]);
        if (!wm) continue;
        XuMeta *cv = meta_get(wm->content_view);
        if (cv) total += cv->nchildren;
    }
    return total;
}

static uint64_t xucocoa_send_action(uint64_t target, const char *sel, uint64_t sender) {
    if (!target || !sel) return 0;
    uint64_t cls = *(uint64_t *)(uintptr_t)target;
    void *imp = lookup_guest_method(cls, sel);
    if (!imp) return 0;
    typedef uint64_t (*ActImp)(uint64_t, const char *, uint64_t);
    return ((ActImp)imp)(target, sel, sender);
}

static void run_event_loop(void) {
    g_app_running = 1;
    render_desktop_and_windows();

    if (is_smoke_mode()) {
        out_str("[XUCOCOA] objc_calls=");
        out_u64(g_objc_calls);
        out_str(" windows=");
        out_u64((uint64_t)g_win_count);
        out_str(" subviews=");
        out_u64((uint64_t)count_total_subviews());
        out_str(" fb_presents=");
        out_u64(g_fb_presents);
        out_str("\n");
        g_app_running = 0;
        return;
    }

    int in_fd = sys_open("/dev/input", 0);
    int cur_mx = FB_W / 2, cur_my = FB_H / 2;
    int drag_wi = -1, drag_dx = 0, drag_dy = 0;
    uint8_t evbuf[128];
    while (g_app_running) {
        if (in_fd >= 0) {
            int64_t n = sys_read(in_fd, evbuf, sizeof(evbuf));
            for (int off = 0; off + 16 <= n; off += 16) {
                uint32_t kind = *(uint32_t *)(evbuf + off);
                int32_t x = *(int32_t *)(evbuf + off + 4);
                int32_t y = *(int32_t *)(evbuf + off + 8);
                uint32_t val = *(uint32_t *)(evbuf + off + 12);
                if (kind == 1 || kind == 6) {
                    uint32_t key = val & 0xFFFFu;
                    if (key == 27 || key == 'q' || key == 'Q') { g_app_running = 0; break; }
                } else if (kind == 2) {
                    cur_mx = x; cur_my = y;
                    if (drag_wi >= 0 && drag_wi < g_win_count) {
                        XuMeta *dwm = meta_get(g_windows[drag_wi]);
                        if (dwm) {
                            int nx = cur_mx - drag_dx;
                            int ny = cur_my - drag_dy;
                            if (nx < 8) nx = 8;
                            if (ny < 30) ny = 30;
                            dwm->frame.x = (double)nx;
                            dwm->frame.y = (double)ny;
                            render_desktop_and_windows();
                        }
                    }
                } else if (kind == 3 && val == 0) {
                    drag_wi = -1;
                } else if (kind == 3 && val != 0) {
                    if (x != 0 || y != 0) { cur_mx = x; cur_my = y; }
                    for (int wi = g_win_count - 1; wi >= 0; wi--) {
                        XuMeta *wm = meta_get(g_windows[wi]);
                        if (!wm || !wm->visible || wm->closed) continue;
                        int ww = (int)wm->frame.w, wh = (int)wm->frame.h;
                        int wx = compute_win_x(wm, ww);
                        int wy = compute_win_y(wm, wh);
                        /* XUOS squared [x] close button hit-test */
                        if (cur_mx >= wx + 10 && cur_mx <= wx + 30 && cur_my >= wy + 7 && cur_my <= wy + 27) {
                            g_app_running = 0;
                            break;
                        }
                        /* Titlebar drag + click-to-raise Z-order */
                        if (wi != g_win_count - 1) {
                            uint64_t top_w = g_windows[wi];
                            for (int k = wi; k < g_win_count - 1; k++) g_windows[k] = g_windows[k + 1];
                            g_windows[g_win_count - 1] = top_w;
                            wi = g_win_count - 1;
                            render_desktop_and_windows();
                        }
                        if (cur_mx >= wx + 76 && cur_mx <= wx + ww && cur_my >= wy && cur_my <= wy + 34) {
                            wm->frame.x = (double)wx;
                            wm->frame.y = (double)wy;
                            drag_wi = wi;
                            drag_dx = cur_mx - wx;
                            drag_dy = cur_my - wy;
                            break;
                        }
                        XuMeta *cv = meta_get(wm->content_view);
                        if (!cv) continue;
                        for (int ci = 0; ci < cv->nchildren; ci++) {
                            XuMeta *cm = meta_get(cv->children[ci]);
                            if (!cm || cm->kind != KIND_BUTTON) continue;
                            int sx = wx + (int)cm->frame.x;
                            int sy = wy + 34 + wh - (int)(cm->frame.y + cm->frame.h);
                            int sw = (int)cm->frame.w, sh = (int)cm->frame.h;
                            if (cur_mx >= sx && cur_mx <= sx + sw && cur_my >= sy && cur_my <= sy + sh) {
                                xucocoa_send_action(cm->target, cm->action, cm->obj);
                                render_desktop_and_windows();
                                break;
                            }
                        }
                    }
                }
            }
        }
        xucocoa_syscall6(DARWIN_POLL, 0, 0, 10, 0, 0, 0);
    }
    if (in_fd >= 0) sys_close(in_fd);
    for (int wi = 0; wi < g_win_count; wi++) {
        XuMeta *wm = meta_get(g_windows[wi]);
        if (wm && wm->surf_h) {
            xucocoa_syscall6(DARWIN_XU_SURF_DESTROY, wm->surf_h, 0, 0, 0, 0, 0);
            wm->surf_h = 0; wm->surf_va = NULL;
        }
    }
}

/* ---------- Central Objective-C Dispatcher ---------- */
uint64_t xucocoa_objc_dispatch(ObjcCallFrame *f) {
    g_objc_calls++;
    uint64_t self = f->rdi;
    const char *sel = (const char *)(uintptr_t)f->rsi;
    if (!self || !sel) return 0;

    /* 1. Check guest @implementation method override first */
    if (!is_builtin_class(self)) {
        uint64_t isa = *(uint64_t *)(uintptr_t)self;
        if (isa && !is_builtin_class(isa)) {
            void *imp = lookup_guest_method(isa, sel);
            if (imp) {
                typedef uint64_t (*GenericImp)(uint64_t, const char *, uint64_t, uint64_t, uint64_t, uint64_t);
                return ((GenericImp)imp)(self, sel, f->rdx, f->rcx, f->r8, f->r9);
            }
        }
    }

    /* 2. Common class/object lifecycle */
    if (c_strcmp(sel, "alloc") == 0) return objc_alloc_obj(self);
    if (c_strcmp(sel, "new") == 0) {
        uint64_t o = objc_alloc_obj(self);
        XuMeta *m = meta_get(o);
        if (m && m->kind == KIND_APP) g_nsapp = o;
        return o;
    }
    if (c_strcmp(sel, "init") == 0) return self;
    if (c_strcmp(sel, "retain") == 0 || c_strcmp(sel, "autorelease") == 0 || c_strcmp(sel, "self") == 0) return self;
    if (c_strcmp(sel, "release") == 0) return 0;
    if (c_strcmp(sel, "class") == 0) return is_builtin_class(self) ? self : *(uint64_t *)(uintptr_t)self;

    /* 3. NSString / CFString */
    if (self == (uint64_t)(uintptr_t)&g_cls_NSString) {
        if (c_strcmp(sel, "stringWithUTF8String:") == 0) {
            return make_nsstring((const char *)(uintptr_t)f->rdx);
        }
        if (c_strcmp(sel, "stringWithFormat:") == 0) {
            char buf[160];
            format_simple(buf, sizeof(buf), str_cstr(f->rdx), f->rcx, f->r8, f->r9);
            return make_nsstring(buf);
        }
        return 0;
    }
    if (c_strcmp(sel, "UTF8String") == 0) return (uint64_t)(uintptr_t)str_cstr(self);
    if (c_strcmp(sel, "length") == 0) return (uint64_t)c_strlen(str_cstr(self));
    if (c_strcmp(sel, "drawAtPoint:withAttributes:") == 0) {
        if (g_backbuf) {
            const char *txt = str_cstr(self);
            int sx = g_active_vx + (int)(f->xmm[0] + 0.5);
            int sy = g_active_vy + g_active_vh - (int)(f->xmm[1] + 0.5) - 10;
            if (sy + 8 > g_clip_y0 && sy < g_clip_y1) {
                int cx = 0;
                for (int i = 0; txt && txt[i] && i < 160; i++) {
                    if (sx + cx + 8 > g_clip_x0 && sx + cx < g_clip_x1) {
                        char one[2] = { txt[i], '\0' };
                        xurt_draw_text(g_backbuf, g_cur_fb_w, g_cur_fb_h, sx + cx, sy, one, 1, g_cg_fill_color);
                    }
                    cx += 8;
                }
            }
        }
        return 0;
    }

    /* 4. NSApplication */
    if (self == (uint64_t)(uintptr_t)&g_cls_NSApplication && c_strcmp(sel, "sharedApplication") == 0) {
        if (!g_nsapp) g_nsapp = objc_alloc_obj((uint64_t)(uintptr_t)&g_cls_NSApplication);
        return g_nsapp;
    }
    XuMeta *m = meta_get(self);
    if (m && m->kind == KIND_APP) {
        if (c_strcmp(sel, "setDelegate:") == 0) { m->delegate = f->rdx; return 0; }
        if (c_strcmp(sel, "run") == 0) { run_event_loop(); return 0; }
        if (c_strcmp(sel, "terminate:") == 0 || c_strcmp(sel, "stop:") == 0) { g_app_running = 0; return 0; }
        return 0;
    }

    /* 5. NSColor */
    if (self == (uint64_t)(uintptr_t)&g_cls_NSColor) {
        if (c_strcmp(sel, "colorWithRed:green:blue:alpha:") == 0 ||
            c_strcmp(sel, "colorWithSRGBRed:green:blue:alpha:") == 0) {
            return make_color(rgba_to_u32(f->xmm[0], f->xmm[1], f->xmm[2]));
        }
        if (c_strcmp(sel, "whiteColor") == 0) return make_color(0xFFFFFF);
        if (c_strcmp(sel, "blackColor") == 0) return make_color(0x000000);
        if (c_strcmp(sel, "redColor") == 0) return make_color(0xFF453A);
        if (c_strcmp(sel, "greenColor") == 0) return make_color(0x30D158);
        if (c_strcmp(sel, "blueColor") == 0 || c_strcmp(sel, "systemBlueColor") == 0) return make_color(0x0A84FF);
        if (c_strcmp(sel, "windowBackgroundColor") == 0) return make_color(0x1E222D);
        if (c_strcmp(sel, "labelColor") == 0) return make_color(0xF3F4F6);
        if (c_strcmp(sel, "secondaryLabelColor") == 0) return make_color(0x9CA3AF);
        if (c_strcmp(sel, "clearColor") == 0) return make_color(0x000000);
        return make_color(0xFFFFFF);
    }
    if (m && m->kind == KIND_COLOR) {
        if (c_strcmp(sel, "setFill") == 0 || c_strcmp(sel, "set") == 0) {
            g_fill_color = m->bg_color;
            g_cg_fill_color = m->bg_color;
            return 0;
        }
    }

    /* 6. NSFont */
    if (self == (uint64_t)(uintptr_t)&g_cls_NSFont) {
        if (c_strcmp(sel, "boldSystemFontOfSize:") == 0) return make_font(f->xmm[0], 1);
        if (c_strcmp(sel, "systemFontOfSize:") == 0 || c_strcmp(sel, "monospacedSystemFontOfSize:weight:") == 0) {
            return make_font(f->xmm[0], 0);
        }
        return make_font(13.0, 0);
    }

    /* 7. NSGraphicsContext */
    if (self == (uint64_t)(uintptr_t)&g_cls_NSGraphicsContext && c_strcmp(sel, "currentContext") == 0) {
        if (!g_gctx_singleton) g_gctx_singleton = objc_alloc_obj((uint64_t)(uintptr_t)&g_cls_NSGraphicsContext);
        return g_gctx_singleton;
    }
    if (m && m->kind == KIND_GCTX && c_strcmp(sel, "CGContext") == 0) {
        return self;
    }

    /* 8. NSTextField class factories */
    if (self == (uint64_t)(uintptr_t)&g_cls_NSTextField && c_strcmp(sel, "labelWithString:") == 0) {
        uint64_t o = objc_alloc_obj((uint64_t)(uintptr_t)&g_cls_NSTextField);
        XuMeta *lm = meta_get(o);
        if (lm) {
            c_strncpy(lm->text, str_cstr(f->rdx), sizeof(lm->text) - 1);
            lm->fg_color = 0xFFFFFF;
        }
        return o;
    }

    /* 9. NSButton class factory */
    if (self == (uint64_t)(uintptr_t)&g_cls_NSButton && c_strcmp(sel, "buttonWithTitle:target:action:") == 0) {
        uint64_t o = objc_alloc_obj((uint64_t)(uintptr_t)&g_cls_NSButton);
        XuMeta *bm = meta_get(o);
        if (bm) {
            c_strncpy(bm->text, str_cstr(f->rdx), sizeof(bm->text) - 1);
            bm->target = f->rcx;
            bm->action = (const char *)(uintptr_t)f->r8;
        }
        return o;
    }

    /* 10. NSWindow methods */
    if (m && m->kind == KIND_WINDOW) {
        if (c_strcmp(sel, "initWithContentRect:styleMask:backing:defer:") == 0) {
            NSRect r = *(const NSRect *)(uintptr_t)f->caller_stack;
            m->frame = r;
            m->bg_color = 0x1A1F2E;
            m->content_view = objc_alloc_obj((uint64_t)(uintptr_t)&g_cls_NSView);
            XuMeta *cv = meta_get(m->content_view);
            if (cv) cv->frame = (NSRect){0, 0, r.w, r.h};
            if (g_win_count < MAX_WINDOWS) g_windows[g_win_count++] = self;
            g_active_window = self;
            return self;
        }
        if (c_strcmp(sel, "setTitle:") == 0) { c_strncpy(m->text, str_cstr(f->rdx), sizeof(m->text) - 1); return 0; }
        if (c_strcmp(sel, "title") == 0) return make_nsstring(m->text);
        if (c_strcmp(sel, "setBackgroundColor:") == 0) {
            XuMeta *cm = meta_get(f->rdx);
            if (cm && cm->kind == KIND_COLOR) m->bg_color = cm->bg_color;
            return 0;
        }
        if (c_strcmp(sel, "contentView") == 0) return m->content_view;
        if (c_strcmp(sel, "setContentView:") == 0) { m->content_view = f->rdx; return 0; }
        if (c_strcmp(sel, "center") == 0) {
            m->frame.x = (double)(FB_W - (int)m->frame.w) * 0.5;
            m->frame.y = (double)(FB_H - (int)m->frame.h) * 0.5;
            return 0;
        }
        if (c_strcmp(sel, "makeKeyAndOrderFront:") == 0 || c_strcmp(sel, "orderFrontRegardless") == 0) {
            m->visible = 1;
            return 0;
        }
        if (c_strcmp(sel, "display") == 0) { render_desktop_and_windows(); return 0; }
        if (c_strcmp(sel, "close") == 0) { m->closed = 1; return 0; }
    }

    /* 11. NSView / NSTextField / NSButton methods */
    if (m && (m->kind == KIND_VIEW || m->kind == KIND_LABEL || m->kind == KIND_BUTTON)) {
        if (c_strcmp(sel, "initWithFrame:") == 0) {
            m->frame = *(const NSRect *)(uintptr_t)f->caller_stack;
            return self;
        }
        if (c_strcmp(sel, "setFrame:") == 0) {
            m->frame = *(const NSRect *)(uintptr_t)f->caller_stack;
            return 0;
        }
        if (c_strcmp(sel, "addSubview:") == 0) {
            if (f->rdx && m->nchildren < MAX_CHILDREN) {
                m->children[m->nchildren++] = f->rdx;
                XuMeta *ch = meta_get(f->rdx);
                if (ch) ch->parent = self;
            }
            return 0;
        }
        if (c_strcmp(sel, "setStringValue:") == 0) { c_strncpy(m->text, str_cstr(f->rdx), sizeof(m->text) - 1); return 0; }
        if (c_strcmp(sel, "stringValue") == 0) return make_nsstring(m->text);
        if (c_strcmp(sel, "setTitle:") == 0) { c_strncpy(m->text, str_cstr(f->rdx), sizeof(m->text) - 1); return 0; }
        if (c_strcmp(sel, "setFont:") == 0) {
            XuMeta *fm = meta_get(f->rdx);
            if (fm && fm->kind == KIND_FONT) { m->font_size = fm->font_size; m->bold = fm->bold; }
            return 0;
        }
        if (c_strcmp(sel, "setTextColor:") == 0) {
            XuMeta *cm = meta_get(f->rdx);
            if (cm && cm->kind == KIND_COLOR) m->fg_color = cm->bg_color;
            return 0;
        }
        if (c_strcmp(sel, "setTarget:") == 0) { m->target = f->rdx; return 0; }
        if (c_strcmp(sel, "setAction:") == 0) { m->action = (const char *)(uintptr_t)f->rdx; return 0; }
        if (c_strcmp(sel, "performClick:") == 0) {
            return xucocoa_send_action(m->target, m->action, self);
        }
        if (c_strcmp(sel, "setNeedsDisplay:") == 0) {
            if (f->rdx) render_desktop_and_windows();
            return 0;
        }
        return 0;
    }

    return 0;
}

void xucocoa_objc_dispatch_stret(NSRect *out, uint64_t self, const char *sel) {
    if (!out) return;
    c_memset(out, 0, sizeof(*out));
    (void)sel;
    XuMeta *m = meta_get(self);
    if (m) *out = m->frame;
}

uint64_t xucocoa_objc_dispatch_super2(ObjcCallFrame *f) {
    ObjcSuper2 *sup = (ObjcSuper2 *)(uintptr_t)f->rdi;
    if (!sup) return 0;
    f->rdi = sup->receiver;
    return xucocoa_objc_dispatch(f);
}

/* ---------- Exported libobjc / Foundation / dyld / libc functions ---------- */
static void *rt_objc_autoreleasePoolPush(void) { g_pool_depth++; return (void *)(uintptr_t)g_pool_depth; }
static void rt_objc_autoreleasePoolPop(void *p) { (void)p; if (g_pool_depth > 0) g_pool_depth--; }
static uint64_t rt_objc_alloc(uint64_t cls) { return objc_alloc_obj(cls); }
static uint64_t rt_objc_alloc_init(uint64_t cls) { return objc_alloc_obj(cls); }
static uint64_t rt_objc_opt_new(uint64_t cls) { return objc_alloc_obj(cls); }
static uint64_t rt_objc_opt_class(uint64_t obj) { return obj ? *(uint64_t *)(uintptr_t)obj : 0; }
static uint64_t rt_objc_opt_self(uint64_t obj) { return obj; }
static uint64_t rt_objc_retain(uint64_t obj) { return obj; }
static void rt_objc_release(uint64_t obj) { (void)obj; }
static uint64_t rt_objc_autorelease(uint64_t obj) { return obj; }
static uint64_t rt_objc_retainAutoreleasedReturnValue(uint64_t obj) { return obj; }
static uint64_t rt_objc_retainAutorelease(uint64_t obj) { return obj; }
static uint64_t rt_objc_autoreleaseReturnValue(uint64_t obj) { return obj; }
static void rt_objc_storeStrong(uint64_t *slot, uint64_t val) { if (slot) *slot = val; }

static void rt_NSLog(uint64_t fmt, uint64_t a0, uint64_t a1, uint64_t a2) {
    char buf[192];
    format_simple(buf, sizeof(buf), str_cstr(fmt), a0, a1, a2);
    out_str("[NSLog] ");
    out_str(buf);
    out_str("\n");
}

static int rt_printf(const char *fmt, ...);
static int rt_fprintf(void *stream, const char *fmt, ...);
static int rt_snprintf(char *dst, size_t n, const char *fmt, ...);
static int rt_sprintf_chk(char *dst, int flag, size_t dstlen, const char *fmt, ...);
static int rt_vsnprintf(char *dst, size_t n, const char *fmt, va_list ap);

static int stream_to_fd(void *stream);
static int64_t rt_stream_write(void *stream, const void *buf, size_t len);
static int64_t rt_stream_read(void *stream, void *buf, size_t len);

/* ---------- Real FILE* stdio pool ---------- */
#define MAX_RT_FILES 32
typedef struct {
    int used;
    int fd;
    int eof;
    int err;
    int has_unget;
    uint8_t unget_ch;
} RtFile;

static RtFile g_rt_files[MAX_RT_FILES];
static int g_stdio_eof[4] = {0, 0, 0, 0};
static int g_stdio_err[4] = {0, 0, 0, 0};
static int g_stdio_has_unget[4] = {0, 0, 0, 0};
static uint8_t g_stdio_unget[4] = {0, 0, 0, 0};

static RtFile *as_rt_file(void *stream) {
    uintptr_t p = (uintptr_t)stream;
    uintptr_t b = (uintptr_t)&g_rt_files[0];
    if (p >= b && p < b + sizeof(g_rt_files)) return (RtFile *)stream;
    return NULL;
}
static int stream_to_fd(void *stream) {
    RtFile *f = as_rt_file(stream);
    if (f && f->used) return f->fd;
    uint64_t s = (uint64_t)(uintptr_t)stream;
    if (s == 1) return 0;
    if (s == 3) return 2;
    return 1;
}
static int64_t rt_stream_write(void *stream, const void *buf, size_t len) {
    if (!buf || len == 0) return 0;
    int fd = stream_to_fd(stream);
    int64_t n = sys_write(fd, buf, len);
    if (n < 0) {
        RtFile *f = as_rt_file(stream);
        if (f) f->err = 1;
        else if (fd <= 2) g_stdio_err[fd + 1] = 1;
    }
    return n;
}
static int64_t rt_stream_read(void *stream, void *buf, size_t len) {
    if (!buf || len == 0) return 0;
    uint8_t *dst = (uint8_t *)buf;
    size_t got = 0;
    RtFile *f = as_rt_file(stream);
    uint64_t s = (uint64_t)(uintptr_t)stream;
    if (f && f->used) {
        if (f->has_unget) { dst[got++] = f->unget_ch; f->has_unget = 0; }
        if (got < len) {
            int64_t n = sys_read(f->fd, dst + got, len - got);
            if (n > 0) got += (size_t)n;
            else if (n == 0) f->eof = 1;
            else f->err = 1;
        }
        return (int64_t)got;
    }
    if (s == 1) {
        if (g_stdio_has_unget[1]) { dst[got++] = g_stdio_unget[1]; g_stdio_has_unget[1] = 0; }
        if (got < len) {
            int64_t n = sys_read(0, dst + got, len - got);
            if (n > 0) got += (size_t)n;
            else g_stdio_eof[1] = 1;
        }
        return (int64_t)got;
    }
    return 0;
}

static void fmt_append_char(char *dst, size_t cap, size_t *pos, char c) {
    if (dst && cap > 0 && *pos + 1 < cap) dst[*pos] = c;
    (*pos)++;
}
static void fmt_append_buf(char *dst, size_t cap, size_t *pos, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) fmt_append_char(dst, cap, pos, s[i]);
}
static void fmt_double(char *out, size_t cap, double v, int prec, char spec) {
    size_t p = 0;
    if (xum_isnan(v)) { append_str(out, cap, &p, "nan"); out[p] = 0; return; }
    if (v < 0.0) { append_ch(out, cap, &p, '-'); v = -v; }
    if (xum_isinf(v)) { append_str(out, cap, &p, "inf"); out[p] = 0; return; }
    if (prec < 0) prec = 6;
    if (prec > 12) prec = 12;
    int exp10 = 0;
    int use_exp = (spec == 'e' || spec == 'E');
    if (spec == 'g' || spec == 'G') {
        if (v != 0.0) {
            double tmp = v;
            while (tmp >= 10.0) { tmp *= 0.1; exp10++; }
            while (tmp < 1.0) { tmp *= 10.0; exp10--; }
            if (exp10 < -4 || exp10 >= (prec == 0 ? 1 : prec)) use_exp = 1;
            else { prec = (prec == 0 ? 1 : prec) - 1 - exp10; if (prec < 0) prec = 0; }
        } else { prec = 0; }
    }
    if (use_exp && v != 0.0) {
        exp10 = 0;
        while (v >= 10.0) { v *= 0.1; exp10++; }
        while (v < 1.0) { v *= 10.0; exp10--; }
    }
    double scale = 1.0;
    for (int i = 0; i < prec; i++) scale *= 10.0;
    uint64_t ipart = (uint64_t)xum_floor(v);
    double frac = v - (double)ipart;
    uint64_t fpart = (uint64_t)xum_floor(frac * scale + 0.5);
    if ((double)fpart >= scale) { fpart = 0; ipart++; }
    if (use_exp && ipart >= 10) { ipart = 1; fpart = 0; exp10++; }
    char itmp[32]; int ii = 0;
    if (ipart == 0) itmp[ii++] = '0';
    else { uint64_t t = ipart; while (t > 0 && ii < 31) { itmp[ii++] = (char)('0' + (t % 10)); t /= 10; } }
    while (ii > 0) append_ch(out, cap, &p, itmp[--ii]);
    if (prec > 0) {
        char ftmp[16];
        for (int i = prec - 1; i >= 0; i--) { ftmp[i] = (char)('0' + (fpart % 10)); fpart /= 10; }
        int flen = prec;
        if (spec == 'g' || spec == 'G') { while (flen > 0 && ftmp[flen - 1] == '0') flen--; }
        if (flen > 0) {
            append_ch(out, cap, &p, '.');
            for (int i = 0; i < flen; i++) append_ch(out, cap, &p, ftmp[i]);
        }
    }
    if (use_exp) {
        append_ch(out, cap, &p, (spec == 'E' || spec == 'G') ? 'E' : 'e');
        if (exp10 < 0) { append_ch(out, cap, &p, '-'); exp10 = -exp10; }
        else append_ch(out, cap, &p, '+');
        if (exp10 < 10) append_ch(out, cap, &p, '0');
        append_i64(out, cap, &p, exp10);
    }
    out[p] = 0;
}

static int rt_vsnprintf(char *dst, size_t n, const char *fmt, va_list ap) {
    size_t pos = 0;
    if (!fmt) { if (dst && n) dst[0] = 0; return 0; }
    while (*fmt) {
        if (*fmt != '%') { fmt_append_char(dst, n, &pos, *fmt++); continue; }
        fmt++;
        int left = 0, zpad = 0, plus = 0, hash = 0;
        while (*fmt == '-' || *fmt == '0' || *fmt == '+' || *fmt == ' ' || *fmt == '#') {
            if (*fmt == '-') left = 1;
            else if (*fmt == '0') zpad = 1;
            else if (*fmt == '+') plus = 1;
            else if (*fmt == '#') hash = 1;
            fmt++;
        }
        (void)hash;
        int width = 0;
        if (*fmt == '*') { width = va_arg(ap, int); fmt++; if (width < 0) { left = 1; width = -width; } }
        else { while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt++ - '0'); } }
        int prec = -1;
        if (*fmt == '.') {
            fmt++; prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; if (prec < 0) prec = -1; }
            else { while (*fmt >= '0' && *fmt <= '9') { prec = prec * 10 + (*fmt++ - '0'); } }
        }
        int lmod = 0;
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z' || *fmt == 't' || *fmt == 'j') {
            if (*fmt == 'l') lmod++;
            else if (*fmt == 'z' || *fmt == 't' || *fmt == 'j') lmod = 2;
            fmt++;
        }
        char sp = *fmt ? *fmt++ : 0;
        char tmp[96]; size_t tlen = 0;
        const char *str = NULL;
        if (sp == '%') { tmp[0] = '%'; tlen = 1; str = tmp; }
        else if (sp == 'c') { tmp[0] = (char)va_arg(ap, int); tlen = 1; str = tmp; }
        else if (sp == 's') {
            str = va_arg(ap, const char *);
            if (!str) str = "(null)";
            tlen = c_strlen(str);
            if (prec >= 0 && (size_t)prec < tlen) tlen = (size_t)prec;
        } else if (sp == 'd' || sp == 'i') {
            int64_t v = (lmod >= 1) ? va_arg(ap, long long) : (int64_t)va_arg(ap, int);
            if (v < 0) { tmp[tlen++] = '-'; v = -v; }
            else if (plus) tmp[tlen++] = '+';
            char r[32]; int ri = 0; uint64_t u = (uint64_t)v;
            if (u == 0) r[ri++] = '0';
            else while (u > 0 && ri < 31) { r[ri++] = (char)('0' + (u % 10)); u /= 10; }
            while (ri > 0 && tlen < sizeof(tmp) - 1) tmp[tlen++] = r[--ri];
            str = tmp;
        } else if (sp == 'u' || sp == 'x' || sp == 'X' || sp == 'o' || sp == 'p') {
            uint64_t u = (sp == 'p') ? (uint64_t)(uintptr_t)va_arg(ap, void *)
                       : ((lmod >= 1) ? (uint64_t)va_arg(ap, unsigned long long) : (uint64_t)va_arg(ap, unsigned int));
            unsigned base = (sp == 'x' || sp == 'X' || sp == 'p') ? 16u : (sp == 'o' ? 8u : 10u);
            const char *dig = (sp == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (sp == 'p') { tmp[tlen++] = '0'; tmp[tlen++] = 'x'; }
            char r[32]; int ri = 0;
            if (u == 0) r[ri++] = '0';
            else while (u > 0 && ri < 31) { r[ri++] = dig[u % base]; u /= base; }
            while (ri > 0 && tlen < sizeof(tmp) - 1) tmp[tlen++] = r[--ri];
            str = tmp;
        } else if (sp == 'f' || sp == 'F' || sp == 'g' || sp == 'G' || sp == 'e' || sp == 'E' || sp == 'a' || sp == 'A') {
            double dv = va_arg(ap, double);
            fmt_double(tmp, sizeof(tmp), dv, prec, (sp == 'a' || sp == 'A') ? 'g' : sp);
            tlen = c_strlen(tmp);
            str = tmp;
        } else if (sp == 'n') {
            int *np = va_arg(ap, int *);
            if (np) *np = (int)pos;
            continue;
        } else if (sp) { tmp[0] = sp; tlen = 1; str = tmp; }
        int pad = (width > (int)tlen) ? (width - (int)tlen) : 0;
        if (!left) { for (int i = 0; i < pad; i++) fmt_append_char(dst, n, &pos, zpad ? '0' : ' '); }
        if (str) fmt_append_buf(dst, n, &pos, str, tlen);
        if (left) { for (int i = 0; i < pad; i++) fmt_append_char(dst, n, &pos, ' '); }
    }
    if (dst && n > 0) dst[(pos < n) ? pos : (n - 1)] = 0;
    return (int)pos;
}

static int rt_printf(const char *fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    int n = rt_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    size_t w = (n > 0 && (size_t)n < sizeof(buf)) ? (size_t)n : c_strlen(buf);
    if (w > 0) sys_write(1, buf, w);
    return n;
}
static int rt_fprintf(void *stream, const char *fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    int n = rt_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    size_t w = (n > 0 && (size_t)n < sizeof(buf)) ? (size_t)n : c_strlen(buf);
    if (w > 0) rt_stream_write(stream, buf, w);
    return n;
}
static int rt_snprintf(char *dst, size_t n, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = rt_vsnprintf(dst, n, fmt, ap);
    va_end(ap);
    return r;
}
static int rt_sprintf_chk(char *dst, int flag, size_t dstlen, const char *fmt, ...) {
    (void)flag;
    size_t cap = (dstlen > 0 && dstlen < 4096) ? dstlen : 4096;
    va_list ap; va_start(ap, fmt);
    int r = rt_vsnprintf(dst, cap, fmt, ap);
    va_end(ap);
    return r;
}
static void rt_qsort(void *base, size_t nmemb, size_t size, int (*cmp)(const void *, const void *)) {
    uint8_t *b = (uint8_t *)base;
    uint8_t tmp[256];
    if (!b || !cmp || size == 0 || size > sizeof(tmp)) return;
    for (size_t i = 1; i < nmemb; i++) {
        c_memcpy(tmp, b + i * size, size);
        size_t j = i;
        while (j > 0 && cmp(b + (j - 1) * size, tmp) > 0) {
            c_memcpy(b + j * size, b + (j - 1) * size, size);
            j--;
        }
        c_memcpy(b + j * size, tmp, size);
    }
}
static int *rt_errno_ptr(void) { return &g_errno; }
static void rt_bzero(void *p, size_t n) { c_memset(p, 0, n); }
static void *rt_memcpy_chk(void *dst, const void *src, size_t n, size_t dstlen) { (void)dstlen; return c_memcpy(dst, src, n); }
static char *rt_strcpy_chk(char *dst, const char *src, size_t dstlen) { (void)dstlen; return c_strcpy(dst, src); }
static char *rt_strchr(const char *s, int c) {
    if (!s) return NULL;
    char ch = (char)c;
    while (*s) { if (*s == ch) return (char *)s; s++; }
    return ch == '\0' ? (char *)s : NULL;
}
static char *rt_strrchr(const char *s, int c) {
    if (!s) return NULL;
    char ch = (char)c;
    const char *last = NULL;
    while (*s) { if (*s == ch) last = s; s++; }
    return ch == '\0' ? (char *)s : (char *)last;
}
static void *rt_memchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    uint8_t ch = (uint8_t)c;
    for (size_t i = 0; i < n; i++) if (p[i] == ch) return (void *)(p + i);
    return NULL;
}
static char *rt_strstr(const char *h, const char *n) {
    if (!h || !n) return NULL;
    size_t nl = c_strlen(n);
    if (nl == 0) return (char *)h;
    for (; *h; h++) if (c_strncmp(h, n, nl) == 0) return (char *)h;
    return NULL;
}
static size_t rt_strspn(const char *s, const char *acc) {
    size_t n = 0;
    while (s && s[n] && rt_strchr(acc, (uint8_t)s[n])) n++;
    return n;
}
static char *rt_strpbrk(const char *s, const char *acc) {
    for (; s && *s; s++) if (rt_strchr(acc, (uint8_t)*s)) return (char *)s;
    return NULL;
}
static char *rt_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = c_strlen(s) + 1;
    char *p = (char *)rt_malloc(n);
    if (p) c_memcpy(p, s, n);
    return p;
}
static int rt_strcoll(const char *a, const char *b) { return c_strcmp(a, b); }
static int rt_atoi(const char *s) {
    if (!s) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    int v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return neg ? -v : v;
}
static long rt_strtol(const char *s, char **endp, int base) {
    if (!s) { if (endp) *endp = NULL; return 0; }
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') base = 8;
        else base = 10;
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }
    long v = 0;
    while (*s) {
        int d = -1;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'f') d = 10 + (*s - 'a');
        else if (*s >= 'A' && *s <= 'F') d = 10 + (*s - 'A');
        if (d < 0 || d >= base) break;
        v = v * base + d;
        s++;
    }
    if (endp) *endp = (char *)s;
    return neg ? -v : v;
}
static unsigned long rt_strtoul(const char *s, char **endp, int base) {
    return (unsigned long)rt_strtol(s, endp, base);
}
static double rt_strtod(const char *s, char **endp) {
    if (!s) { if (endp) *endp = NULL; return 0.0; }
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    double sign = 1.0;
    if (*s == '-') { sign = -1.0; s++; } else if (*s == '+') s++;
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
        if (*s == '-') { es = -1; s++; } else if (*s == '+') s++;
        int e = 0;
        while (*s >= '0' && *s <= '9') { e = e * 10 + (*s - '0'); s++; }
        double p = 1.0;
        for (int i = 0; i < e && i < 308; i++) p *= 10.0;
        v = (es > 0) ? (v * p) : (v / p);
    }
    if (endp) *endp = (char *)s;
    return sign * v;
}
static double rt_atof(const char *s) { return rt_strtod(s, NULL); }
static int rt_puts(const char *s) { out_str(s ? s : "(null)"); out_str("\n"); return 0; }
static int rt_putchar(int c) { char ch = (char)c; sys_write(1, &ch, 1); return c; }
static int rt_fflush(void *s) { (void)s; return 0; }
static size_t rt_fwrite(const void *ptr, size_t size, size_t nmemb, void *stream) {
    size_t total = size * nmemb;
    if (total == 0 || !ptr) return 0;
    int64_t w = rt_stream_write(stream, ptr, total);
    return (w > 0 && size > 0) ? ((size_t)w / size) : 0;
}
static size_t rt_fread(void *ptr, size_t size, size_t nmemb, void *stream) {
    size_t total = size * nmemb;
    if (total == 0 || !ptr) return 0;
    int64_t r = rt_stream_read(stream, ptr, total);
    return (r > 0 && size > 0) ? ((size_t)r / size) : 0;
}
static char *rt_fgets(char *s, int size, void *stream) {
    if (!s || size <= 1) return NULL;
    int i = 0;
    while (i + 1 < size) {
        uint8_t ch = 0;
        int64_t n = rt_stream_read(stream, &ch, 1);
        if (n <= 0) break;
        s[i++] = (char)ch;
        if (ch == '\n') break;
    }
    if (i == 0) return NULL;
    s[i] = 0;
    return s;
}
static int rt_fputs(const char *s, void *stream) {
    if (s) rt_stream_write(stream, s, c_strlen(s));
    return 0;
}
static int rt_fputc(int c, void *stream) {
    char ch = (char)c;
    rt_stream_write(stream, &ch, 1);
    return c;
}
static int rt_getc(void *stream) {
    uint8_t ch = 0;
    int64_t n = rt_stream_read(stream, &ch, 1);
    return (n > 0) ? (int)ch : -1;
}
static int rt_ungetc(int c, void *stream) {
    if (c < 0) return -1;
    RtFile *f = as_rt_file(stream);
    if (f) { f->has_unget = 1; f->unget_ch = (uint8_t)c; f->eof = 0; return c; }
    if ((uint64_t)(uintptr_t)stream == 1) { g_stdio_has_unget[1] = 1; g_stdio_unget[1] = (uint8_t)c; g_stdio_eof[1] = 0; return c; }
    return c;
}
static int rt_srget(void *stream) { return rt_getc(stream); }
static int rt_fileno(void *stream) { return stream_to_fd(stream); }
static int rt_isatty(int fd) { (void)fd; return 0; }
static void rt_clearerr(void *stream) {
    RtFile *f = as_rt_file(stream);
    if (f) { f->eof = 0; f->err = 0; return; }
    uint64_t s = (uint64_t)(uintptr_t)stream;
    if (s <= 3) { g_stdio_eof[s] = 0; g_stdio_err[s] = 0; }
}
static int rt_feof(void *stream) {
    RtFile *f = as_rt_file(stream);
    if (f) return f->eof;
    uint64_t s = (uint64_t)(uintptr_t)stream;
    if (s == 1) return g_stdio_eof[1];
    return 0;
}
static int rt_ferror(void *stream) {
    RtFile *f = as_rt_file(stream);
    if (f) return f->err;
    uint64_t s = (uint64_t)(uintptr_t)stream;
    if (s <= 3) return g_stdio_err[s];
    return 0;
}
static int rt_darwin_open_flags(const char *mode) {
    if (!mode || !mode[0]) return 0;
    int plus = (rt_strchr(mode, '+') != NULL);
    if (mode[0] == 'r') return plus ? 2 : 0;
    if (mode[0] == 'w') return (plus ? 2 : 1) | 0x0200 | 0x0400; /* O_CREAT | O_TRUNC */
    if (mode[0] == 'a') return (plus ? 2 : 1) | 0x0200 | 0x0008; /* O_CREAT | O_APPEND */
    return 0;
}
static void *rt_alloc_file(int fd) {
    for (int i = 0; i < MAX_RT_FILES; i++) {
        if (!g_rt_files[i].used) {
            c_memset(&g_rt_files[i], 0, sizeof(RtFile));
            g_rt_files[i].used = 1;
            g_rt_files[i].fd = fd;
            return &g_rt_files[i];
        }
    }
    return NULL;
}
static void *rt_fopen(const char *path, const char *mode) {
    if (!path || !mode) return NULL;
    int fd = sys_open(path, rt_darwin_open_flags(mode));
    if (fd < 0) { g_errno = -fd; return NULL; }
    void *f = rt_alloc_file(fd);
    if (!f) sys_close(fd);
    return f;
}
static void *rt_fdopen(int fd, const char *mode) {
    (void)mode;
    if (fd == 0) return (void *)1;
    if (fd == 1) return (void *)2;
    if (fd == 2) return (void *)3;
    return (fd >= 0) ? rt_alloc_file(fd) : NULL;
}
static int rt_fclose(void *stream) {
    RtFile *f = as_rt_file(stream);
    if (!f || !f->used) return 0;
    sys_close(f->fd);
    f->used = 0;
    return 0;
}
static void *rt_freopen(const char *path, const char *mode, void *stream) {
    if (!path || !mode) return stream;
    RtFile *f = as_rt_file(stream);
    if (f && f->used) {
        sys_close(f->fd);
        int nfd = sys_open(path, rt_darwin_open_flags(mode));
        if (nfd < 0) { f->used = 0; return NULL; }
        f->fd = nfd; f->eof = 0; f->err = 0; f->has_unget = 0;
        return f;
    }
    return rt_fopen(path, mode);
}
static int64_t rt_fseeko(void *stream, int64_t off, int whence) {
    RtFile *f = as_rt_file(stream);
    if (!f || !f->used) return -1;
    int64_t r = xucocoa_syscall6(DARWIN_LSEEK, (uint64_t)f->fd, (uint64_t)off, (uint64_t)whence, 0, 0, 0);
    if (r >= 0) { f->eof = 0; f->has_unget = 0; return 0; }
    return -1;
}
static int64_t rt_ftello(void *stream) {
    RtFile *f = as_rt_file(stream);
    if (!f || !f->used) return -1;
    return xucocoa_syscall6(DARWIN_LSEEK, (uint64_t)f->fd, 0, 1 /* SEEK_CUR */, 0, 0, 0);
}
static int rt_setvbuf(void *stream, char *buf, int mode, size_t size) {
    (void)stream; (void)buf; (void)mode; (void)size; return 0;
}
static void rt_flockfile(void *stream) { (void)stream; }
static void rt_funlockfile(void *stream) { (void)stream; }
static int rt_remove(const char *path) {
    if (!path) return -1;
    int64_t r = xucocoa_syscall6(DARWIN_UNLINK, (uint64_t)(uintptr_t)path, 0, 0, 0, 0, 0);
    return (r == 0) ? 0 : -1;
}
static int rt_rename(const char *a, const char *b) {
    if (!a || !b) return -1;
    int64_t r = xucocoa_syscall6(DARWIN_RENAME, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)b, 0, 0, 0, 0);
    return (r == 0) ? 0 : -1;
}
static int rt_tmp_seq = 0;
static int rt_mkstemp(char *tmpl) {
    if (!tmpl) return -1;
    size_t l = c_strlen(tmpl);
    if (l >= 6) {
        int s = ++rt_tmp_seq;
        for (int i = 0; i < 6; i++) { tmpl[l - 1 - i] = (char)('0' + (s % 10)); s /= 10; }
    }
    return sys_open(tmpl, 2 | 0x0200 | 0x0400);
}
static void *rt_tmpfile(void) {
    char p[32] = "/tmp/xu_mac_XXXXXX";
    int fd = rt_mkstemp(p);
    return (fd >= 0) ? rt_alloc_file(fd) : NULL;
}
static void rt_perror(const char *s) {
    if (s && *s) { out_str(s); out_str(": error\n"); }
}
static void *rt_popen(const char *cmd, const char *type) { (void)cmd; (void)type; g_errno = 12; return NULL; }
static int rt_pclose(void *s) { (void)s; return -1; }
static int rt_system(const char *cmd) { (void)cmd; return -1; }
static int rt_dlclose(void *h) {
    if (!h || h == (void *)1) return 0;
    return (int)xucocoa_syscall6(DARWIN_XU_DLCLOSE, (uint64_t)(uintptr_t)h, 0, 0, 0, 0, 0);
}
static char *rt_strerror(int e) { (void)e; return "XuOS error"; }
static int rt_sigaction(int sig, const void *act, void *old) { (void)sig; (void)act; (void)old; return 0; }
static int rt_raise(int sig) { (void)sig; return 0; }
static int rt_atexit(void (*fn)(void)) { (void)fn; return 0; }
static char *g_env_arr[] = { "HOME=/", "PATH=/bin", "TERM=xterm", NULL };
static char **g_environ_ptr = g_env_arr;
static void rt_assert_rtn(const char *fn, const char *file, int line, const char *expr) {
    out_str("[ASSERT] "); if (fn) out_str(fn); out_str(" "); if (file) out_str(file);
    out_str(":"); out_u64((uint64_t)line); out_str(" "); if (expr) out_str(expr); out_str("\n");
    sys_exit(134);
}
static int rt_gettimeofday(void *tv, void *tz) {
    (void)tz;
    if (tv) {
        int64_t r = xucocoa_syscall6(DARWIN_GETTIMEOFDAY, (uint64_t)(uintptr_t)tv, 0, 0, 0, 0, 0);
        if (r == 0) return 0;
        ((long *)tv)[0] = 1798132190L;
        ((long *)tv)[1] = 0;
    }
    return 0;
}
struct RtTm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; long tm_gmtoff; const char *tm_zone; };
static void *rt_gmtime_r(const long *t, struct RtTm *out) {
    long s = t ? *t : 1798132190L;
    if (out) {
        c_memset(out, 0, sizeof(*out));
        out->tm_year = 126; out->tm_mon = 11; out->tm_mday = 24;
        out->tm_hour = (int)((s / 3600) % 24);
        out->tm_min = (int)((s / 60) % 60);
        out->tm_sec = (int)(s % 60);
        out->tm_zone = "UTC";
    }
    return out;
}
static void *rt_localtime_r(const long *t, struct RtTm *out) { return rt_gmtime_r(t, out); }
static long rt_mktime(struct RtTm *tm) { (void)tm; return 1798132190L; }
static long rt_timegm(struct RtTm *tm) { (void)tm; return 1798132190L; }
static size_t rt_strftime(char *buf, size_t max, const char *fmt, const struct RtTm *tm) {
    (void)tm;
    if (!buf || max == 0) return 0;
    c_strncpy(buf, fmt ? fmt : "", max - 1);
    buf[max - 1] = 0;
    return c_strlen(buf);
}
static char *rt_strptime(const char *s, const char *fmt, struct RtTm *tm) {
    (void)fmt;
    if (tm) c_memset(tm, 0, sizeof(*tm));
    return (char *)s;
}
static char *rt_dirname(char *path) {
    if (!path || !*path) return ".";
    char *sl = rt_strrchr(path, '/');
    if (!sl) return ".";
    if (sl == path) { path[1] = 0; return path; }
    *sl = 0;
    return path;
}
static char *rt_realpath(const char *path, char *resolved) {
    if (!path) return NULL;
    char *dst = resolved ? resolved : (char *)rt_malloc(256);
    if (dst) { c_strncpy(dst, path, 255); dst[255] = 0; }
    return dst;
}
static int rt_stat_inode64(const char *path, void *buf) { (void)path; if (buf) c_memset(buf, 0, 144); return -1; }
static int rt_fstat_inode64(int fd, void *buf) { (void)fd; if (buf) c_memset(buf, 0, 144); return -1; }
static long rt_pathconf(const char *p, int name) { (void)p; (void)name; return 256; }
static void *rt_memmem(const void *h, size_t hl, const void *n, size_t nl) {
    if (nl == 0) return (void *)h;
    if (!h || !n || nl > hl) return NULL;
    const uint8_t *hp = (const uint8_t *)h;
    for (size_t i = 0; i + nl <= hl; i++) if (c_memcmp(hp + i, n, nl) == 0) return (void *)(hp + i);
    return NULL;
}
static void rt_memset_pattern16(void *b, const void *pat, size_t len) {
    uint8_t *d = (uint8_t *)b;
    const uint8_t *p = (const uint8_t *)pat;
    for (size_t i = 0; i < len; i++) d[i] = p[i & 15];
}
static uint32_t g_mac_rand = 0x12345678u;
static int rt_rand(void) { g_mac_rand = g_mac_rand * 1103515245u + 12345u; return (int)((g_mac_rand >> 16) & 0x7FFF); }
static void rt_srand(unsigned s) { g_mac_rand = s; }
static void *g_pthread_tls[64];
static int g_pthread_key_next = 1;
static int rt_pthread_once(long *once, void (*init)(void)) {
    if (!once) return 0;
    for (;;) {
        long cur = __atomic_load_n(once, __ATOMIC_ACQUIRE);
        if (cur == 0x30B1BCBBL) return 0;
        if (cur == 0x30B1BCBAL || cur == 0L) {
            long exp = cur;
            if (__atomic_compare_exchange_n(once, &exp, 0x30B1BCBCL, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                if (init) init();
                __atomic_store_n(once, 0x30B1BCBBL, __ATOMIC_RELEASE);
                return 0;
            }
            continue;
        }
        __asm__ volatile("pause");
    }
}
static int rt_pthread_key_create(unsigned long *key, void (*dtor)(void *)) {
    (void)dtor;
    int k = __atomic_fetch_add(&g_pthread_key_next, 1, __ATOMIC_RELAXED);
    if (key) *key = (k < 64) ? (unsigned long)k : 1UL;
    return 0;
}
static void *rt_pthread_getspecific(unsigned long key) { return (key < 64UL) ? g_pthread_tls[key] : NULL; }
static int rt_pthread_setspecific(unsigned long key, const void *v) { if (key < 64UL) g_pthread_tls[key] = (void *)v; return 0; }

#define MAC_THREAD_STACK_SZ (64 * 1024)
typedef struct MacThread {
    void *(*fn)(void *);
    void *arg;
    void *retval;
    volatile uint32_t done;
    uint32_t tid;
    void *stack_base;
    size_t stack_len;
} MacThread;

void xucocoa_thread_entry(void *p) {
    MacThread *t = (MacThread *)p;
    if (t && t->fn) {
        t->retval = t->fn(t->arg);
    }
    xucocoa_syscall6(DARWIN_BSDTHREAD_TERMINATE, 0, 0, 0, 0, 0, 0);
    for (;;) {}
}

static int rt_pthread_create(void **out_t, const void *attr, void *(*fn)(void *), void *arg) {
    (void)attr;
    if (!out_t || !fn) return 22; /* EINVAL */
    MacThread *t = (MacThread *)rt_malloc(sizeof(MacThread));
    if (!t) return 12; /* ENOMEM */
    void *stk = sys_mmap_anon(MAC_THREAD_STACK_SZ);
    if (!stk) { rt_free(t); return 12; }
    t->fn = fn;
    t->arg = arg;
    t->retval = NULL;
    t->done = 1u; /* kernel clears to 0 and wakes all waiters on thread exit */
    t->tid = 0u;
    t->stack_base = stk;
    t->stack_len = MAC_THREAD_STACK_SZ;
    uint64_t sp = ((uint64_t)(uintptr_t)stk + MAC_THREAD_STACK_SZ - 16ULL) & ~15ULL;
    int64_t tid = xucocoa_syscall6(
        DARWIN_BSDTHREAD_CREATE,
        (uint64_t)(uintptr_t)&xucocoa_thread_tramp,
        sp,
        (uint64_t)(uintptr_t)t,
        (uint64_t)(uintptr_t)&t->done,
        0, 0
    );
    if (tid <= 0) {
        xucocoa_syscall6(DARWIN_MUNMAP, (uint64_t)(uintptr_t)stk, MAC_THREAD_STACK_SZ, 0, 0, 0, 0);
        rt_free(t);
        return 35; /* EAGAIN */
    }
    t->tid = (uint32_t)tid;
    *out_t = t;
    return 0;
}

static int rt_pthread_join(void *ht, void **res) {
    MacThread *t = (MacThread *)ht;
    if (!t) return 22;
    while (__atomic_load_n(&t->done, __ATOMIC_ACQUIRE) != 0u) {
        xucocoa_syscall6(DARWIN_ULOCK_WAIT, 1, (uint64_t)(uintptr_t)&t->done, 1u, 100000u, 0, 0);
    }
    if (res) *res = t->retval;
    if (t->stack_base) {
        xucocoa_syscall6(DARWIN_MUNMAP, (uint64_t)(uintptr_t)t->stack_base, t->stack_len, 0, 0, 0, 0);
    }
    rt_free(t);
    return 0;
}
static int rt_pthread_detach(void *ht) { (void)ht; return 0; }
static void *rt_pthread_self(void) { return (void *)(uintptr_t)xucocoa_syscall6(DARWIN_THREAD_SELFID, 0, 0, 0, 0, 0, 0); }
static int rt_pthread_equal(void *a, void *b) { return a == b; }
static void rt_pthread_exit(void *val) { (void)val; xucocoa_syscall6(DARWIN_BSDTHREAD_TERMINATE, 0, 0, 0, 0, 0, 0); for (;;) {} }

/* Darwin pthread_mutex_t: offset 0..7 holds signature (0x32AAABA7); use offset +8 for 3-state futex word */
static inline volatile uint32_t *mac_mutex_word(void *m) { return ((volatile uint32_t *)m) + 2; }
static int rt_pthread_mutex_init(void *m, const void *attr) {
    (void)attr;
    if (!m) return 22;
    __atomic_store_n(mac_mutex_word(m), 0u, __ATOMIC_RELEASE);
    return 0;
}
static int rt_pthread_mutex_destroy(void *m) { (void)m; return 0; }
static int rt_pthread_mutex_trylock(void *m) {
    if (!m) return 22;
    uint32_t exp = 0u;
    return __atomic_compare_exchange_n(mac_mutex_word(m), &exp, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ? 0 : 16; /* EBUSY */
}
static int rt_pthread_mutex_lock(void *m) {
    if (!m) return 22;
    volatile uint32_t *w = mac_mutex_word(m);
    uint32_t exp = 0u;
    if (__atomic_compare_exchange_n(w, &exp, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 0;
    for (;;) {
        uint32_t cur = __atomic_load_n(w, __ATOMIC_RELAXED);
        if (cur == 0u) {
            exp = 0u;
            if (__atomic_compare_exchange_n(w, &exp, 2u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 0;
            continue;
        }
        if (cur == 1u) {
            exp = 1u;
            if (!__atomic_compare_exchange_n(w, &exp, 2u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) continue;
        }
        xucocoa_syscall6(DARWIN_ULOCK_WAIT, 1, (uint64_t)(uintptr_t)w, 2u, 50000u, 0, 0);
    }
}
static int rt_pthread_mutex_unlock(void *m) {
    if (!m) return 22;
    volatile uint32_t *w = mac_mutex_word(m);
    if (__atomic_exchange_n(w, 0u, __ATOMIC_RELEASE) == 2u) {
        xucocoa_syscall6(DARWIN_ULOCK_WAKE, 1, (uint64_t)(uintptr_t)w, 1u, 0, 0, 0);
    }
    return 0;
}

/* Darwin pthread_cond_t: use offset +8 for sequence counter */
static inline volatile uint32_t *mac_cond_seq(void *c) { return ((volatile uint32_t *)c) + 2; }
static int rt_pthread_cond_init(void *c, const void *attr) {
    (void)attr;
    if (!c) return 22;
    __atomic_store_n(mac_cond_seq(c), 0u, __ATOMIC_RELEASE);
    return 0;
}
static int rt_pthread_cond_destroy(void *c) { (void)c; return 0; }
static int rt_pthread_cond_wait(void *c, void *m) {
    if (!c || !m) return 22;
    volatile uint32_t *seq = mac_cond_seq(c);
    uint32_t s = __atomic_load_n(seq, __ATOMIC_ACQUIRE);
    rt_pthread_mutex_unlock(m);
    xucocoa_syscall6(DARWIN_ULOCK_WAIT, 1, (uint64_t)(uintptr_t)seq, s, 50000u, 0, 0);
    return rt_pthread_mutex_lock(m);
}
static int rt_pthread_cond_signal(void *c) {
    if (!c) return 22;
    volatile uint32_t *seq = mac_cond_seq(c);
    __atomic_fetch_add(seq, 1u, __ATOMIC_RELEASE);
    xucocoa_syscall6(DARWIN_ULOCK_WAKE, 1, (uint64_t)(uintptr_t)seq, 1u, 0, 0, 0);
    return 0;
}
static int rt_pthread_cond_broadcast(void *c) {
    if (!c) return 22;
    volatile uint32_t *seq = mac_cond_seq(c);
    __atomic_fetch_add(seq, 1u, __ATOMIC_RELEASE);
    xucocoa_syscall6(DARWIN_ULOCK_WAKE, 1, (uint64_t)(uintptr_t)seq, 64u, 0, 0, 0);
    return 0;
}

/* Extra CoreGraphics line/path/ellipse helpers */
static double g_cg_cx = 0, g_cg_cy = 0;
static void rt_CGContextBeginPath(uint64_t ctx) { (void)ctx; }
static void rt_CGContextSetLineWidth(uint64_t ctx, double w) { (void)ctx; (void)w; }
static void rt_CGContextMoveToPoint(uint64_t ctx, double x, double y) { (void)ctx; g_cg_cx = x; g_cg_cy = y; }
static void rt_CGContextAddLineToPoint(uint64_t ctx, double x, double y) {
    (void)ctx;
    int x0 = g_active_vx + (int)g_cg_cx, y0 = g_active_vy + g_active_vh - (int)g_cg_cy;
    int x1 = g_active_vx + (int)x, y1 = g_active_vy + g_active_vh - (int)y;
    int dx = x1 - x0; if (dx < 0) dx = -dx;
    int dy = y1 - y0; if (dy < 0) dy = -dy;
    int steps = dx > dy ? dx : dy;
    if (steps == 0) steps = 1;
    if (g_backbuf) {
        for (int i = 0; i <= steps; i++) {
            int px = x0 + ((x1 - x0) * i) / steps;
            int py = y0 + ((y1 - y0) * i) / steps;
            if (px >= g_clip_x0 && px < g_clip_x1 && py >= g_clip_y0 && py < g_clip_y1 &&
                px >= 0 && px < g_cur_fb_w && py >= 0 && py < g_cur_fb_h)
                g_backbuf[py * g_cur_fb_w + px] = g_cg_stroke_color;
        }
    }
    g_cg_cx = x; g_cg_cy = y;
}
static void rt_CGContextStrokePath(uint64_t ctx) { (void)ctx; }
static void rt_CGContextFillEllipseInRect(uint64_t ctx, NSRect r) {
    (void)ctx;
    if (!g_backbuf) return;
    int rx = (int)(r.w * 0.5), ry = (int)(r.h * 0.5);
    int cx = g_active_vx + (int)(r.x + r.w * 0.5);
    int cy = g_active_vy + g_active_vh - (int)(r.y + r.h * 0.5);
    if (rx <= 0 || ry <= 0) return;
    for (int dy = -ry; dy <= ry; dy++) {
        int py = cy + dy; if (py < g_clip_y0 || py >= g_clip_y1) continue;
        for (int dx = -rx; dx <= rx; dx++) {
            int px = cx + dx; if (px < g_clip_x0 || px >= g_clip_x1) continue;
            if ((dx * dx) * (ry * ry) + (dy * dy) * (rx * rx) <= rx * rx * ry * ry &&
                px >= 0 && px < g_cur_fb_w && py >= 0 && py < g_cur_fb_h)
                g_backbuf[py * g_cur_fb_w + px] = g_cg_fill_color;
        }
    }
}
static void rt_CGContextStrokeEllipseInRect(uint64_t ctx, NSRect r) {
    (void)ctx; (void)r;
}

/* Math wrappers matching macOS libSystem symbols */
static double m_acos(double x) { return xum_acos(x); }
static double m_acosh(double x) { return xum_acosh(x); }
static double m_asin(double x) { return xum_asin(x); }
static double m_asinh(double x) { return xum_asinh(x); }
static double m_atan(double x) { return xum_atan(x); }
static double m_atan2(double y, double x) { return xum_atan2(y, x); }
static double m_atanh(double x) { return xum_atanh(x); }
static double m_cbrt(double x) { return xum_cbrt(x); }
static double m_cos(double x) { return xum_cos(x); }
static double m_cosh(double x) { return xum_cosh(x); }
static double m_erf(double x) { return xum_erf(x); }
static double m_erfc(double x) { return xum_erfc(x); }
static double m_exp(double x) { return xum_exp(x); }
static double m_exp2(double x) { return xum_exp2(x); }
static double m_exp10(double x) { return xum_exp10(x); }
static double m_expm1(double x) { return xum_expm1(x); }
static double m_fdim(double a, double b) { return xum_fdim(a, b); }
static double m_fma(double a, double b, double c) { return xum_fma(a, b, c); }
static double m_fmod(double a, double b) { return xum_fmod(a, b); }
static double m_frexp(double x, int *e) { return xum_frexp(x, e); }
static double m_hypot(double x, double y) { return xum_hypot(x, y); }
static double m_j0(double x) { return xum_j0(x); }
static double m_j1(double x) { return xum_j1(x); }
static double m_jn(int n, double x) { return xum_jn(n, x); }
static double m_ldexp(double x, int e) { return xum_ldexp(x, e); }
static double m_lgamma(double x) { return xum_lgamma(x); }
static double m_lgamma_r(double x, int *s) { return xum_lgamma_r(x, s); }
static double m_log(double x) { return xum_log(x); }
static double m_log10(double x) { return xum_log10(x); }
static double m_log1p(double x) { return xum_log1p(x); }
static double m_log2(double x) { return xum_log2(x); }
static double m_logb(double x) { return xum_logb(x); }
static double m_modf(double x, double *ip) { return xum_modf(x, ip); }
static double m_nextafter(double x, double y) { return xum_nextafter(x, y); }
static double m_nexttoward(double x, long double y) { return xum_nextafter(x, (double)y); }
static double m_pow(double x, double y) { return xum_pow(x, y); }
static double m_remainder(double x, double y) { return xum_remainder(x, y); }
static double m_scalb(double x, double n) { return xum_scalbn(x, (int)n); }
static double m_scalbln(double x, long n) { return xum_scalbln(x, n); }
static double m_sin(double x) { return xum_sin(x); }
static double m_sinh(double x) { return xum_sinh(x); }
static double m_tan(double x) { return xum_tan(x); }
static double m_tanh(double x) { return xum_tanh(x); }
static double m_tgamma(double x) { return xum_tgamma(x); }
static double m_y0(double x) { return xum_y0(x); }
static double m_y1(double x) { return xum_y1(x); }
static double m_yn(int n, double x) { return xum_yn(n, x); }
static char *rt_setlocale(int cat, const char *loc) { (void)cat; (void)loc; return "C"; }
static void *rt_localeconv(void) { return &g_c_lconv; }
static int rt_tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
static int rt_toupper(int c) { return (c >= 'a' && c <= 'z') ? (c - 32) : c; }
static int rt_maskrune(int c, unsigned long f) {
    /* Darwin _CTYPE_* flags: A=0x100 C=0x200 D=0x400 G=0x800 L=0x1000 P=0x2000 S=0x4000 U=0x8000 X=0x10000 B=0x20000 R=0x40000 */
    if (c < 0 || c > 127) return 0;
    unsigned long m = 0;
    if ((c >= 0 && c < 32) || c == 127) m |= 0x200;
    if (c == ' ' || c == '\t') m |= 0x20000 | 0x4000;
    if (c == '\n' || c == '\r' || c == '\v' || c == '\f') m |= 0x4000;
    if (c >= '0' && c <= '9') m |= 0x400 | 0x10000 | 0x800 | 0x40000;
    if (c >= 'A' && c <= 'Z') m |= 0x100 | 0x8000 | 0x800 | 0x40000;
    if (c >= 'a' && c <= 'z') m |= 0x100 | 0x1000 | 0x800 | 0x40000;
    if ((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')) m |= 0x10000;
    if (c == ' ') m |= 0x40000;
    if (c > ' ' && c < 127 && !(m & (0x100 | 0x400))) m |= 0x2000 | 0x800 | 0x40000;
    return (int)(m & f);
}
static long rt_time(long *t) {
    long now = 1798132190L;
    if (t) *t = now;
    return now;
}
static unsigned long rt_clock(void) { return 1000UL; }
static double rt_difftime(long a, long b) { return (double)(a - b); }
static void rt_abort(void) { out_str("[XUCOCOA] abort()\n"); sys_exit(134); }
static void rt_stack_chk_fail(void) { out_str("[XUCOCOA] stack check failed\n"); sys_exit(127); }
static const char *rt_getenv(const char *k) { (void)k; return NULL; }
static int rt_usleep(uint32_t us) {
    int ms = (int)(us / 1000);
    if (ms <= 0) ms = 1;
    xucocoa_syscall6(DARWIN_POLL, 0, 0, (uint64_t)ms, 0, 0, 0);
    return 0;
}

static const char *g_dlerr_str = NULL;
typedef void (*MachoInitFn)(void);
typedef struct {
    uint64_t count;
    uint64_t fns[16];
} MachoInitList;

static void *rt_dlopen(const char *path, int mode) {
    (void)mode;
    g_dlerr_str = NULL;
    if (!path) return (void *)1;
    MachoInitList inits;
    c_memset(&inits, 0, sizeof(inits));
    int64_t h = xucocoa_syscall6(DARWIN_XU_DLOPEN, (uint64_t)(uintptr_t)path, (uint64_t)(uintptr_t)&inits, 0, 0, 0, 0);
    if (h <= 0) {
        g_dlerr_str = "dylib not found";
        return NULL;
    }
    if (h != 1 && inits.count > 0 && inits.count <= 16) {
        for (uint64_t i = 0; i < inits.count; i++) {
            if (inits.fns[i]) {
                ((MachoInitFn)(uintptr_t)inits.fns[i])();
            }
        }
    }
    return (void *)(uintptr_t)h;
}
static const char *rt_dlerror(void) {
    const char *e = g_dlerr_str;
    g_dlerr_str = NULL;
    return e;
}

static uint64_t rt_XuGpu3dOp(uint64_t op, uint64_t a0, uint64_t a1, uint64_t a2) {
    return (uint64_t)xucocoa_syscall6(DARWIN_XU_GPU3D_OP, op, a0, a1, a2, 0, 0);
}

/* ---------- Apple Clang ObjC Blocks Runtime ---------- */
#define BLOCK_REFCOUNT_MASK   0xFFFF
#define BLOCK_NEEDS_FREE      (1 << 24)
#define BLOCK_HAS_COPY_DISPOSE (1 << 25)
#define BLOCK_IS_GLOBAL       (1 << 28)
#define BLOCK_FIELD_IS_OBJECT 3
#define BLOCK_FIELD_IS_BLOCK  7
#define BLOCK_FIELD_IS_BYREF  8
#define BLOCK_BYREF_HAS_COPY_DISPOSE (1 << 25)
#define BLOCK_BYREF_SIZE(flags) ((flags) & 0xFFFF)

typedef struct Block_descriptor {
    unsigned long reserved;
    unsigned long size;
    void (*copy)(void *dst, const void *src);
    void (*dispose)(const void *src);
} Block_descriptor;

typedef struct Block_layout {
    void *isa;
    volatile int32_t flags;
    int32_t reserved;
    void (*invoke)(void *, ...);
    struct Block_descriptor *descriptor;
} Block_layout;

typedef struct Block_byref {
    void *isa;
    struct Block_byref *forwarding;
    volatile int32_t flags;
    uint32_t size;
} Block_byref;

typedef struct Block_byref_2 {
    void (*byref_keep)(struct Block_byref *dst, struct Block_byref *src);
    void (*byref_destroy)(struct Block_byref *src);
} Block_byref_2;

static void *g_NSConcreteStackBlock[32];
static void *g_NSConcreteGlobalBlock[32];
static void *g_NSConcreteMallocBlock[32];

static void *rt_Block_copy(const void *arg) {
    if (!arg) return NULL;
    struct Block_layout *aBlock = (struct Block_layout *)arg;
    if (aBlock->flags & BLOCK_NEEDS_FREE) {
        __sync_fetch_and_add(&aBlock->flags, 2);
        return aBlock;
    }
    if (aBlock->flags & BLOCK_IS_GLOBAL) {
        return aBlock;
    }
    size_t sz = aBlock->descriptor ? aBlock->descriptor->size : sizeof(struct Block_layout);
    if (sz < sizeof(struct Block_layout)) sz = sizeof(struct Block_layout);
    struct Block_layout *result = (struct Block_layout *)rt_malloc(sz);
    if (!result) return NULL;
    c_memcpy(result, aBlock, sz);
    result->isa = (void *)g_NSConcreteMallocBlock;
    result->flags &= ~(BLOCK_REFCOUNT_MASK | BLOCK_NEEDS_FREE);
    result->flags |= BLOCK_NEEDS_FREE | 2;
    if ((aBlock->flags & BLOCK_HAS_COPY_DISPOSE) && aBlock->descriptor && aBlock->descriptor->copy) {
        aBlock->descriptor->copy(result, aBlock);
    }
    return result;
}

static void rt_Block_release(const void *arg) {
    if (!arg) return;
    struct Block_layout *aBlock = (struct Block_layout *)arg;
    if ((aBlock->flags & BLOCK_IS_GLOBAL) || !(aBlock->flags & BLOCK_NEEDS_FREE)) return;
    int32_t old = __sync_fetch_and_sub(&aBlock->flags, 2);
    if ((old & BLOCK_REFCOUNT_MASK) <= 2) {
        if ((aBlock->flags & BLOCK_HAS_COPY_DISPOSE) && aBlock->descriptor && aBlock->descriptor->dispose) {
            aBlock->descriptor->dispose(aBlock);
        }
        rt_free(aBlock);
    }
}

static void rt_Block_object_assign(void *destAddr, const void *object, const int flags) {
    int kind = flags & 0x1F;
    if (kind == BLOCK_FIELD_IS_BLOCK) {
        *(void **)destAddr = rt_Block_copy(object);
    } else if (kind == BLOCK_FIELD_IS_BYREF) {
        struct Block_byref *src = (struct Block_byref *)object;
        if (!src) return;
        src = src->forwarding;
        if ((src->flags & BLOCK_REFCOUNT_MASK) == 0) {
            size_t sz = src->size ? (size_t)src->size : sizeof(struct Block_byref);
            struct Block_byref *copy = (struct Block_byref *)rt_malloc(sz);
            if (!copy) return;
            c_memcpy(copy, src, sz);
            copy->isa = NULL;
            copy->forwarding = copy;
            copy->flags = (src->flags & ~BLOCK_REFCOUNT_MASK) | BLOCK_NEEDS_FREE | 4;
            src->forwarding = copy;
            if (src->flags & BLOCK_BYREF_HAS_COPY_DISPOSE) {
                struct Block_byref_2 *b2 = (struct Block_byref_2 *)(copy + 1);
                if (b2->byref_keep) b2->byref_keep(copy, src);
            }
            *(void **)destAddr = copy;
        } else if (src->flags & BLOCK_NEEDS_FREE) {
            __sync_fetch_and_add(&src->flags, 2);
            *(void **)destAddr = src;
        } else {
            *(void **)destAddr = src;
        }
    } else {
        *(void **)destAddr = (void *)object;
    }
}

static void rt_Block_object_dispose(const void *object, const int flags) {
    if (!object) return;
    int kind = flags & 0x1F;
    if (kind == BLOCK_FIELD_IS_BLOCK) {
        rt_Block_release(object);
    } else if (kind == BLOCK_FIELD_IS_BYREF) {
        struct Block_byref *src = ((struct Block_byref *)object)->forwarding;
        if (src && (src->flags & BLOCK_NEEDS_FREE)) {
            int32_t old = __sync_fetch_and_sub(&src->flags, 2);
            if ((old & BLOCK_REFCOUNT_MASK) <= 2) {
                if (src->flags & BLOCK_BYREF_HAS_COPY_DISPOSE) {
                    struct Block_byref_2 *b2 = (struct Block_byref_2 *)(src + 1);
                    if (b2->byref_destroy) b2->byref_destroy(src);
                }
                rt_free(src);
            }
        }
    }
}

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

static void *rt_dlsym(void *handle, const char *sym);

static ObjcClass g_meta_NSObject = {0, 0, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSObject = {(uint64_t)(uintptr_t)&g_meta_NSObject, 0, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSString = {(uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_cls_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSAutoreleasePool = {(uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_cls_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSApplication = {(uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_cls_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSWindow = {(uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_cls_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_meta_NSView = {(uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSView = {(uint64_t)(uintptr_t)&g_meta_NSView, (uint64_t)(uintptr_t)&g_cls_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSTextField = {(uint64_t)(uintptr_t)&g_meta_NSView, (uint64_t)(uintptr_t)&g_cls_NSView, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSButton = {(uint64_t)(uintptr_t)&g_meta_NSView, (uint64_t)(uintptr_t)&g_cls_NSView, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSColor = {(uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_cls_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSFont = {(uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_cls_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};
static ObjcClass g_cls_NSGraphicsContext = {(uint64_t)(uintptr_t)&g_meta_NSObject, (uint64_t)(uintptr_t)&g_cls_NSObject, (uint64_t)(uintptr_t)&g_objc_empty_cache, 0, 0};

/* Wave 9: BSD sockets + CoreAudio AudioQueue */
static int rt_socket(int d, int t, int p) { return (int)xucocoa_syscall6(DARWIN_SOCKET, (uint64_t)d, (uint64_t)t, (uint64_t)p, 0, 0, 0); }
static int rt_bind(int s, const void *a, unsigned l) { return (int)xucocoa_syscall6(DARWIN_BIND, (uint64_t)s, (uint64_t)(uintptr_t)a, (uint64_t)l, 0, 0, 0); }
static int rt_listen(int s, int b) { return (int)xucocoa_syscall6(DARWIN_LISTEN, (uint64_t)s, (uint64_t)b, 0, 0, 0, 0); }
static int rt_accept(int s, void *a, unsigned *l) { return (int)xucocoa_syscall6(DARWIN_ACCEPT, (uint64_t)s, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)l, 0, 0, 0); }
static int rt_connect(int s, const void *a, unsigned l) { return (int)xucocoa_syscall6(DARWIN_CONNECT, (uint64_t)s, (uint64_t)(uintptr_t)a, (uint64_t)l, 0, 0, 0); }
static int64_t rt_sendto(int s, const void *b, size_t n, int f, const void *a, unsigned l) {
    return xucocoa_syscall6(DARWIN_SENDTO, (uint64_t)s, (uint64_t)(uintptr_t)b, (uint64_t)n, (uint64_t)f, (uint64_t)(uintptr_t)a, (uint64_t)l);
}
static int64_t rt_send(int s, const void *b, size_t n, int f) { return rt_sendto(s, b, n, f, NULL, 0); }
static int64_t rt_recvfrom(int s, void *b, size_t n, int f, void *a, unsigned *l) {
    return xucocoa_syscall6(DARWIN_RECVFROM, (uint64_t)s, (uint64_t)(uintptr_t)b, (uint64_t)n, (uint64_t)f, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)l);
}
static int64_t rt_recv(int s, void *b, size_t n, int f) { return rt_recvfrom(s, b, n, f, NULL, NULL); }
static int rt_getsockname(int s, void *a, unsigned *l) { return (int)xucocoa_syscall6(DARWIN_GETSOCKNAME, (uint64_t)s, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)l, 0, 0, 0); }
static int rt_getpeername(int s, void *a, unsigned *l) { return (int)xucocoa_syscall6(DARWIN_GETPEERNAME, (uint64_t)s, (uint64_t)(uintptr_t)a, (uint64_t)(uintptr_t)l, 0, 0, 0); }
static int rt_setsockopt(int s, int lv, int op, const void *v, unsigned l) { (void)s; (void)lv; (void)op; (void)v; (void)l; return 0; }
static int rt_getsockopt(int s, int lv, int op, void *v, unsigned *l) { (void)s; (void)lv; (void)op; if (v && l && *l >= 4) *(int *)v = 0; return 0; }
static int rt_shutdown(int s, int how) { (void)s; (void)how; return 0; }
static int rt_socketpair(int d, int t, int p, int sv[2]) { return (int)xucocoa_syscall6(DARWIN_SOCKETPAIR, (uint64_t)d, (uint64_t)t, (uint64_t)p, (uint64_t)(uintptr_t)sv, 0, 0); }
static uint16_t rt_htons(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static uint32_t rt_htonl(uint32_t v) {
    return ((v & 0xFFu) << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | ((v >> 24) & 0xFFu);
}
static uint32_t rt_inet_addr(const char *s) {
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
static int rt_inet_pton(int af, const char *src, void *dst) {
    if (af != 2 || !src || !dst) return 0;
    uint32_t a = rt_inet_addr(src);
    if (a == 0xFFFFFFFFu && c_strcmp(src, "255.255.255.255") != 0) return 0;
    *(uint32_t *)dst = a;
    return 1;
}
static const char *rt_inet_ntop(int af, const void *src, char *dst, unsigned sz) {
    if (af != 2 || !src || !dst || sz < 16) return NULL;
    const uint8_t *b = (const uint8_t *)src;
    size_t pos = 0;
    for (int i = 0; i < 4; i++) {
        if (i > 0) append_ch(dst, sz, &pos, '.');
        append_i64(dst, sz, &pos, (int64_t)b[i]);
    }
    dst[pos] = 0;
    return dst;
}
typedef struct MacAQState {
    uint8_t gain_pct;
    int started;
} MacAQState;
typedef struct MacAQBuf {
    uint32_t cap;
    void *data;
    uint32_t size;
    uint32_t pad;
    void *user_data;
} MacAQBuf;
static MacAQState g_mac_aq = { 100u, 0 };
static int rt_AQNewOutput(const void *fmt, void *cb, void *ud, void *rl, void *rlm, uint32_t fl, void **out_q) {
    (void)fmt; (void)cb; (void)ud; (void)rl; (void)rlm; (void)fl;
    g_mac_aq.gain_pct = 100u; g_mac_aq.started = 0;
    if (out_q) *out_q = &g_mac_aq;
    return 0;
}
static int rt_AQAllocateBuffer(void *q, uint32_t bytes, void **out_b) {
    (void)q;
    if (!out_b || bytes == 0 || bytes > 262144u) return -50;
    MacAQBuf *b = (MacAQBuf *)rt_malloc(sizeof(MacAQBuf));
    if (!b) return -108;
    b->data = rt_malloc(bytes);
    if (!b->data) { rt_free(b); return -108; }
    b->cap = bytes; b->size = 0; b->user_data = NULL;
    *out_b = b;
    return 0;
}
static int rt_AQFreeBuffer(void *q, void *buf) {
    (void)q;
    MacAQBuf *b = (MacAQBuf *)buf;
    if (b) { if (b->data) rt_free(b->data); rt_free(b); }
    return 0;
}
static int rt_AQEnqueueBuffer(void *q, void *buf, uint32_t n_pd, const void *pd) {
    (void)n_pd; (void)pd;
    MacAQState *st = q ? (MacAQState *)q : &g_mac_aq;
    MacAQBuf *b = (MacAQBuf *)buf;
    if (!b || !b->data || b->size == 0) return 0;
    int64_t wr = xucocoa_syscall6(DARWIN_XU_AUDIO_WRITE, (uint64_t)(uintptr_t)b->data, (uint64_t)b->size, (uint64_t)st->gain_pct, 0, 0, 0);
    return (wr >= 0) ? 0 : -1;
}
static int rt_AQStart(void *q, const void *ts) { (void)ts; ((MacAQState *)(q ? q : &g_mac_aq))->started = 1; return 0; }
static int rt_AQStop(void *q, int imm) { (void)imm; ((MacAQState *)(q ? q : &g_mac_aq))->started = 0; return 0; }
static int rt_AQFlush(void *q) { (void)q; return 0; }
static int rt_AQDispose(void *q, int imm) { (void)q; (void)imm; return 0; }
static int rt_AQSetParameter(void *q, uint32_t pid, float val) {
    MacAQState *st = q ? (MacAQState *)q : &g_mac_aq;
    if (pid == 1u) {
        if (val < 0.0f) val = 0.0f;
        if (val > 1.0f) val = 1.0f;
        st->gain_pct = (uint8_t)(val * 100.0f);
    }
    return 0;
}

static const XuCocoaExport g_exports[] = {
    /* CoreFoundation / Foundation */
    {"___CFConstantStringClassReference", (uint64_t)(uintptr_t)&g_cfstring_isa},
    {"_OBJC_CLASS_$_NSString", (uint64_t)(uintptr_t)&g_cls_NSString},
    {"_NSLog", (uint64_t)(uintptr_t)&rt_NSLog},
    /* libobjc */
    {"__objc_empty_cache", (uint64_t)(uintptr_t)&g_objc_empty_cache},
    {"_OBJC_CLASS_$_NSObject", (uint64_t)(uintptr_t)&g_cls_NSObject},
    {"_OBJC_METACLASS_$_NSObject", (uint64_t)(uintptr_t)&g_meta_NSObject},
    {"_objc_autoreleasePoolPush", (uint64_t)(uintptr_t)&rt_objc_autoreleasePoolPush},
    {"_objc_autoreleasePoolPop", (uint64_t)(uintptr_t)&rt_objc_autoreleasePoolPop},
    {"_objc_alloc", (uint64_t)(uintptr_t)&rt_objc_alloc},
    {"_objc_alloc_init", (uint64_t)(uintptr_t)&rt_objc_alloc_init},
    {"_objc_opt_new", (uint64_t)(uintptr_t)&rt_objc_opt_new},
    {"_objc_opt_class", (uint64_t)(uintptr_t)&rt_objc_opt_class},
    {"_objc_opt_self", (uint64_t)(uintptr_t)&rt_objc_opt_self},
    {"_objc_retain", (uint64_t)(uintptr_t)&rt_objc_retain},
    {"_objc_release", (uint64_t)(uintptr_t)&rt_objc_release},
    {"_objc_autorelease", (uint64_t)(uintptr_t)&rt_objc_autorelease},
    {"_objc_retainAutoreleasedReturnValue", (uint64_t)(uintptr_t)&rt_objc_retainAutoreleasedReturnValue},
    {"_objc_retainAutorelease", (uint64_t)(uintptr_t)&rt_objc_retainAutorelease},
    {"_objc_autoreleaseReturnValue", (uint64_t)(uintptr_t)&rt_objc_autoreleaseReturnValue},
    {"_objc_storeStrong", (uint64_t)(uintptr_t)&rt_objc_storeStrong},
    {"_objc_msgSend", (uint64_t)(uintptr_t)&xucocoa_objc_msgSend_asm},
    {"_objc_msgSend_stret", (uint64_t)(uintptr_t)&xucocoa_objc_msgSend_stret_asm},
    {"_objc_msgSendSuper2", (uint64_t)(uintptr_t)&xucocoa_objc_msgSendSuper2_asm},
    /* AppKit */
    {"_NSApp", (uint64_t)(uintptr_t)&g_nsapp},
    {"_OBJC_CLASS_$_NSAutoreleasePool", (uint64_t)(uintptr_t)&g_cls_NSAutoreleasePool},
    {"_OBJC_CLASS_$_NSApplication", (uint64_t)(uintptr_t)&g_cls_NSApplication},
    {"_OBJC_CLASS_$_NSWindow", (uint64_t)(uintptr_t)&g_cls_NSWindow},
    {"_OBJC_CLASS_$_NSView", (uint64_t)(uintptr_t)&g_cls_NSView},
    {"_OBJC_METACLASS_$_NSView", (uint64_t)(uintptr_t)&g_meta_NSView},
    {"_OBJC_CLASS_$_NSTextField", (uint64_t)(uintptr_t)&g_cls_NSTextField},
    {"_OBJC_CLASS_$_NSButton", (uint64_t)(uintptr_t)&g_cls_NSButton},
    {"_OBJC_CLASS_$_NSColor", (uint64_t)(uintptr_t)&g_cls_NSColor},
    {"_OBJC_CLASS_$_NSFont", (uint64_t)(uintptr_t)&g_cls_NSFont},
    {"_OBJC_CLASS_$_NSGraphicsContext", (uint64_t)(uintptr_t)&g_cls_NSGraphicsContext},
    {"_NSRectFill", (uint64_t)(uintptr_t)&rt_NSRectFill},
    {"_NSFrameRect", (uint64_t)(uintptr_t)&rt_NSFrameRect},
    /* CoreGraphics */
    {"_CGContextSaveGState", (uint64_t)(uintptr_t)&rt_CGContextSaveGState},
    {"_CGContextRestoreGState", (uint64_t)(uintptr_t)&rt_CGContextRestoreGState},
    {"_CGContextSetRGBFillColor", (uint64_t)(uintptr_t)&rt_CGContextSetRGBFillColor},
    {"_CGContextSetRGBStrokeColor", (uint64_t)(uintptr_t)&rt_CGContextSetRGBStrokeColor},
    {"_CGContextFillRect", (uint64_t)(uintptr_t)&rt_CGContextFillRect},
    {"_CGContextStrokeRect", (uint64_t)(uintptr_t)&rt_CGContextStrokeRect},
    {"_CGContextClipToRect", (uint64_t)(uintptr_t)&rt_CGContextClipToRect},
    {"_CGContextBeginPath", (uint64_t)(uintptr_t)&rt_CGContextBeginPath},
    {"_CGContextSetLineWidth", (uint64_t)(uintptr_t)&rt_CGContextSetLineWidth},
    {"_CGContextMoveToPoint", (uint64_t)(uintptr_t)&rt_CGContextMoveToPoint},
    {"_CGContextAddLineToPoint", (uint64_t)(uintptr_t)&rt_CGContextAddLineToPoint},
    {"_CGContextStrokePath", (uint64_t)(uintptr_t)&rt_CGContextStrokePath},
    {"_CGContextFillEllipseInRect", (uint64_t)(uintptr_t)&rt_CGContextFillEllipseInRect},
    {"_CGContextStrokeEllipseInRect", (uint64_t)(uintptr_t)&rt_CGContextStrokeEllipseInRect},
    /* libSystem / libc / dyld */
    {"_malloc", (uint64_t)(uintptr_t)&rt_malloc},
    {"_calloc", (uint64_t)(uintptr_t)&rt_calloc},
    {"_realloc", (uint64_t)(uintptr_t)&rt_realloc},
    {"_free", (uint64_t)(uintptr_t)&rt_free},
    {"_memcpy", (uint64_t)(uintptr_t)&c_memcpy},
    {"_memmove", (uint64_t)(uintptr_t)&c_memmove},
    {"_memset", (uint64_t)(uintptr_t)&c_memset},
    {"_memcmp", (uint64_t)(uintptr_t)&c_memcmp},
    {"_strlen", (uint64_t)(uintptr_t)&c_strlen},
    {"_strcmp", (uint64_t)(uintptr_t)&c_strcmp},
    {"_strncmp", (uint64_t)(uintptr_t)&c_strncmp},
    {"_strcpy", (uint64_t)(uintptr_t)&c_strcpy},
    {"_strncpy", (uint64_t)(uintptr_t)&c_strncpy},
    {"_snprintf", (uint64_t)(uintptr_t)&rt_snprintf},
    {"___sprintf_chk", (uint64_t)(uintptr_t)&rt_sprintf_chk},
    {"_qsort", (uint64_t)(uintptr_t)&rt_qsort},
    {"_puts", (uint64_t)(uintptr_t)&rt_puts},
    {"_printf", (uint64_t)(uintptr_t)&rt_printf},
    {"_fprintf", (uint64_t)(uintptr_t)&rt_fprintf},
    {"_putchar", (uint64_t)(uintptr_t)&rt_putchar},
    {"_fflush", (uint64_t)(uintptr_t)&rt_fflush},
    {"_write", (uint64_t)(uintptr_t)&sys_write},
    {"_read", (uint64_t)(uintptr_t)&sys_read},
    {"_open", (uint64_t)(uintptr_t)&sys_open},
    {"_close", (uint64_t)(uintptr_t)&sys_close},
    {"_exit", (uint64_t)(uintptr_t)&sys_exit},
    {"__exit", (uint64_t)(uintptr_t)&sys_exit},
    {"_usleep", (uint64_t)(uintptr_t)&rt_usleep},
    {"_abort", (uint64_t)(uintptr_t)&rt_abort},
    {"_getenv", (uint64_t)(uintptr_t)&rt_getenv},
    {"_dlopen", (uint64_t)(uintptr_t)&rt_dlopen},
    {"_dlsym", (uint64_t)(uintptr_t)&rt_dlsym},
    {"_dlerror", (uint64_t)(uintptr_t)&rt_dlerror},
    {"_XuGpu3dOp", (uint64_t)(uintptr_t)&rt_XuGpu3dOp},
    {"__NSConcreteStackBlock", (uint64_t)(uintptr_t)&g_NSConcreteStackBlock},
    {"__NSConcreteGlobalBlock", (uint64_t)(uintptr_t)&g_NSConcreteGlobalBlock},
    {"__NSConcreteMallocBlock", (uint64_t)(uintptr_t)&g_NSConcreteMallocBlock},
    {"__Block_copy", (uint64_t)(uintptr_t)&rt_Block_copy},
    {"__Block_release", (uint64_t)(uintptr_t)&rt_Block_release},
    {"__Block_object_assign", (uint64_t)(uintptr_t)&rt_Block_object_assign},
    {"__Block_object_dispose", (uint64_t)(uintptr_t)&rt_Block_object_dispose},
    {"___stack_chk_guard", (uint64_t)(uintptr_t)&g_stack_chk_guard},
    {"___stack_chk_fail", (uint64_t)(uintptr_t)&rt_stack_chk_fail},
    {"___stdinp", (uint64_t)(uintptr_t)&g_stdin_dummy},
    {"___stdoutp", (uint64_t)(uintptr_t)&g_stdout_dummy},
    {"___stderrp", (uint64_t)(uintptr_t)&g_stderr_dummy},
    {"___error", (uint64_t)(uintptr_t)&rt_errno_ptr},
    {"___bzero", (uint64_t)(uintptr_t)&rt_bzero},
    {"___memcpy_chk", (uint64_t)(uintptr_t)&rt_memcpy_chk},
    {"___strcpy_chk", (uint64_t)(uintptr_t)&rt_strcpy_chk},
    {"_strchr", (uint64_t)(uintptr_t)&rt_strchr},
    {"_strrchr", (uint64_t)(uintptr_t)&rt_strrchr},
    {"_memchr", (uint64_t)(uintptr_t)&rt_memchr},
    {"_strstr", (uint64_t)(uintptr_t)&rt_strstr},
    {"_strspn", (uint64_t)(uintptr_t)&rt_strspn},
    {"_strpbrk", (uint64_t)(uintptr_t)&rt_strpbrk},
    {"_strdup", (uint64_t)(uintptr_t)&rt_strdup},
    {"_strcoll", (uint64_t)(uintptr_t)&rt_strcoll},
    {"_atoi", (uint64_t)(uintptr_t)&rt_atoi},
    {"_strtol", (uint64_t)(uintptr_t)&rt_strtol},
    {"_strtoul", (uint64_t)(uintptr_t)&rt_strtoul},
    {"_strtod", (uint64_t)(uintptr_t)&rt_strtod},
    {"_atof", (uint64_t)(uintptr_t)&rt_atof},
    {"_fwrite", (uint64_t)(uintptr_t)&rt_fwrite},
    {"_fputs", (uint64_t)(uintptr_t)&rt_fputs},
    {"_fputc", (uint64_t)(uintptr_t)&rt_fputc},
    {"_getc", (uint64_t)(uintptr_t)&rt_getc},
    {"_ungetc", (uint64_t)(uintptr_t)&rt_ungetc},
    {"_fileno", (uint64_t)(uintptr_t)&rt_fileno},
    {"_isatty", (uint64_t)(uintptr_t)&rt_isatty},
    {"_clearerr", (uint64_t)(uintptr_t)&rt_clearerr},
    {"_feof", (uint64_t)(uintptr_t)&rt_feof},
    {"_ferror", (uint64_t)(uintptr_t)&rt_ferror},
    {"_setlocale", (uint64_t)(uintptr_t)&rt_setlocale},
    {"_localeconv", (uint64_t)(uintptr_t)&rt_localeconv},
    {"___tolower", (uint64_t)(uintptr_t)&rt_tolower},
    {"___toupper", (uint64_t)(uintptr_t)&rt_toupper},
    {"___maskrune", (uint64_t)(uintptr_t)&rt_maskrune},
    {"__DefaultRuneLocale", (uint64_t)(uintptr_t)&g_rune_locale},
    {"_time", (uint64_t)(uintptr_t)&rt_time},
    {"_clock", (uint64_t)(uintptr_t)&rt_clock},
    {"_difftime", (uint64_t)(uintptr_t)&rt_difftime},
    /* Extended POSIX / stdio / setjmp / math for unmodified macOS Mach-O apps */
    {"__setjmp", (uint64_t)(uintptr_t)&xucocoa_setjmp},
    {"_setjmp", (uint64_t)(uintptr_t)&xucocoa_setjmp},
    {"_sigsetjmp", (uint64_t)(uintptr_t)&xucocoa_setjmp},
    {"__longjmp", (uint64_t)(uintptr_t)&xucocoa_longjmp},
    {"_longjmp", (uint64_t)(uintptr_t)&xucocoa_longjmp},
    {"_siglongjmp", (uint64_t)(uintptr_t)&xucocoa_longjmp},
    {"____chkstk_darwin", (uint64_t)(uintptr_t)&xucocoa_chkstk_darwin},
    {"_fopen", (uint64_t)(uintptr_t)&rt_fopen},
    {"_fopen$DARWIN_EXTSN", (uint64_t)(uintptr_t)&rt_fopen},
    {"_fdopen", (uint64_t)(uintptr_t)&rt_fdopen},
    {"_fdopen$DARWIN_EXTSN", (uint64_t)(uintptr_t)&rt_fdopen},
    {"_freopen", (uint64_t)(uintptr_t)&rt_freopen},
    {"_fclose", (uint64_t)(uintptr_t)&rt_fclose},
    {"_fread", (uint64_t)(uintptr_t)&rt_fread},
    {"_fgets", (uint64_t)(uintptr_t)&rt_fgets},
    {"_fseeko", (uint64_t)(uintptr_t)&rt_fseeko},
    {"_ftello", (uint64_t)(uintptr_t)&rt_ftello},
    {"_fseek", (uint64_t)(uintptr_t)&rt_fseeko},
    {"_ftell", (uint64_t)(uintptr_t)&rt_ftello},
    {"_setvbuf", (uint64_t)(uintptr_t)&rt_setvbuf},
    {"_flockfile", (uint64_t)(uintptr_t)&rt_flockfile},
    {"_funlockfile", (uint64_t)(uintptr_t)&rt_funlockfile},
    {"___srget", (uint64_t)(uintptr_t)&rt_srget},
    {"_tmpfile", (uint64_t)(uintptr_t)&rt_tmpfile},
    {"_mkstemp", (uint64_t)(uintptr_t)&rt_mkstemp},
    {"_remove", (uint64_t)(uintptr_t)&rt_remove},
    {"_rename", (uint64_t)(uintptr_t)&rt_rename},
    {"_vsnprintf", (uint64_t)(uintptr_t)&rt_vsnprintf},
    {"_perror", (uint64_t)(uintptr_t)&rt_perror},
    {"_popen", (uint64_t)(uintptr_t)&rt_popen},
    {"_pclose", (uint64_t)(uintptr_t)&rt_pclose},
    {"_system", (uint64_t)(uintptr_t)&rt_system},
    {"_dlclose", (uint64_t)(uintptr_t)&rt_dlclose},
    {"_strerror", (uint64_t)(uintptr_t)&rt_strerror},
    {"_sigaction", (uint64_t)(uintptr_t)&rt_sigaction},
    {"_raise", (uint64_t)(uintptr_t)&rt_raise},
    {"_atexit", (uint64_t)(uintptr_t)&rt_atexit},
    {"_environ", (uint64_t)(uintptr_t)&g_environ_ptr},
    {"___assert_rtn", (uint64_t)(uintptr_t)&rt_assert_rtn},
    {"_gettimeofday", (uint64_t)(uintptr_t)&rt_gettimeofday},
    {"_gmtime_r", (uint64_t)(uintptr_t)&rt_gmtime_r},
    {"_localtime_r", (uint64_t)(uintptr_t)&rt_localtime_r},
    {"_mktime", (uint64_t)(uintptr_t)&rt_mktime},
    {"_timegm", (uint64_t)(uintptr_t)&rt_timegm},
    {"_strftime", (uint64_t)(uintptr_t)&rt_strftime},
    {"_strptime", (uint64_t)(uintptr_t)&rt_strptime},
    {"_dirname", (uint64_t)(uintptr_t)&rt_dirname},
    {"_realpath$DARWIN_EXTSN", (uint64_t)(uintptr_t)&rt_realpath},
    {"_stat$INODE64", (uint64_t)(uintptr_t)&rt_stat_inode64},
    {"_fstat$INODE64", (uint64_t)(uintptr_t)&rt_fstat_inode64},
    {"_pathconf", (uint64_t)(uintptr_t)&rt_pathconf},
    {"_memmem", (uint64_t)(uintptr_t)&rt_memmem},
    {"_memset_pattern16", (uint64_t)(uintptr_t)&rt_memset_pattern16},
    {"_rand", (uint64_t)(uintptr_t)&rt_rand},
    {"_srand", (uint64_t)(uintptr_t)&rt_srand},
    {"_pthread_once", (uint64_t)(uintptr_t)&rt_pthread_once},
    {"_pthread_key_create", (uint64_t)(uintptr_t)&rt_pthread_key_create},
    {"_pthread_getspecific", (uint64_t)(uintptr_t)&rt_pthread_getspecific},
    {"_pthread_setspecific", (uint64_t)(uintptr_t)&rt_pthread_setspecific},
    {"_pthread_create", (uint64_t)(uintptr_t)&rt_pthread_create},
    {"_pthread_join", (uint64_t)(uintptr_t)&rt_pthread_join},
    {"_pthread_detach", (uint64_t)(uintptr_t)&rt_pthread_detach},
    {"_pthread_self", (uint64_t)(uintptr_t)&rt_pthread_self},
    {"_pthread_equal", (uint64_t)(uintptr_t)&rt_pthread_equal},
    {"_pthread_exit", (uint64_t)(uintptr_t)&rt_pthread_exit},
    {"_pthread_mutex_init", (uint64_t)(uintptr_t)&rt_pthread_mutex_init},
    {"_pthread_mutex_destroy", (uint64_t)(uintptr_t)&rt_pthread_mutex_destroy},
    {"_pthread_mutex_lock", (uint64_t)(uintptr_t)&rt_pthread_mutex_lock},
    {"_pthread_mutex_trylock", (uint64_t)(uintptr_t)&rt_pthread_mutex_trylock},
    {"_pthread_mutex_unlock", (uint64_t)(uintptr_t)&rt_pthread_mutex_unlock},
    {"_pthread_cond_init", (uint64_t)(uintptr_t)&rt_pthread_cond_init},
    {"_pthread_cond_destroy", (uint64_t)(uintptr_t)&rt_pthread_cond_destroy},
    {"_pthread_cond_wait", (uint64_t)(uintptr_t)&rt_pthread_cond_wait},
    {"_pthread_cond_signal", (uint64_t)(uintptr_t)&rt_pthread_cond_signal},
    {"_pthread_cond_broadcast", (uint64_t)(uintptr_t)&rt_pthread_cond_broadcast},
    {"_acos", (uint64_t)(uintptr_t)&m_acos},
    {"_acosh", (uint64_t)(uintptr_t)&m_acosh},
    {"_asin", (uint64_t)(uintptr_t)&m_asin},
    {"_asinh", (uint64_t)(uintptr_t)&m_asinh},
    {"_atan", (uint64_t)(uintptr_t)&m_atan},
    {"_atan2", (uint64_t)(uintptr_t)&m_atan2},
    {"_atanh", (uint64_t)(uintptr_t)&m_atanh},
    {"_cbrt", (uint64_t)(uintptr_t)&m_cbrt},
    {"_cos", (uint64_t)(uintptr_t)&m_cos},
    {"_cosh", (uint64_t)(uintptr_t)&m_cosh},
    {"_erf", (uint64_t)(uintptr_t)&m_erf},
    {"_erfc", (uint64_t)(uintptr_t)&m_erfc},
    {"_exp", (uint64_t)(uintptr_t)&m_exp},
    {"_exp2", (uint64_t)(uintptr_t)&m_exp2},
    {"___exp10", (uint64_t)(uintptr_t)&m_exp10},
    {"_expm1", (uint64_t)(uintptr_t)&m_expm1},
    {"_fdim", (uint64_t)(uintptr_t)&m_fdim},
    {"_fma", (uint64_t)(uintptr_t)&m_fma},
    {"_fmod", (uint64_t)(uintptr_t)&m_fmod},
    {"_frexp", (uint64_t)(uintptr_t)&m_frexp},
    {"_hypot", (uint64_t)(uintptr_t)&m_hypot},
    {"_j0", (uint64_t)(uintptr_t)&m_j0},
    {"_j1", (uint64_t)(uintptr_t)&m_j1},
    {"_jn", (uint64_t)(uintptr_t)&m_jn},
    {"_ldexp", (uint64_t)(uintptr_t)&m_ldexp},
    {"_lgamma", (uint64_t)(uintptr_t)&m_lgamma},
    {"_lgamma_r", (uint64_t)(uintptr_t)&m_lgamma_r},
    {"_log", (uint64_t)(uintptr_t)&m_log},
    {"_log10", (uint64_t)(uintptr_t)&m_log10},
    {"_log1p", (uint64_t)(uintptr_t)&m_log1p},
    {"_log2", (uint64_t)(uintptr_t)&m_log2},
    {"_logb", (uint64_t)(uintptr_t)&m_logb},
    {"_modf", (uint64_t)(uintptr_t)&m_modf},
    {"_nextafter", (uint64_t)(uintptr_t)&m_nextafter},
    {"_nexttoward", (uint64_t)(uintptr_t)&m_nexttoward},
    {"_pow", (uint64_t)(uintptr_t)&m_pow},
    {"_remainder", (uint64_t)(uintptr_t)&m_remainder},
    {"_scalb", (uint64_t)(uintptr_t)&m_scalb},
    {"_scalbln", (uint64_t)(uintptr_t)&m_scalbln},
    {"_sin", (uint64_t)(uintptr_t)&m_sin},
    {"_sinh", (uint64_t)(uintptr_t)&m_sinh},
    {"_tan", (uint64_t)(uintptr_t)&m_tan},
    {"_tanh", (uint64_t)(uintptr_t)&m_tanh},
    {"_tgamma", (uint64_t)(uintptr_t)&m_tgamma},
    {"_y0", (uint64_t)(uintptr_t)&m_y0},
    {"_socket", (uint64_t)(uintptr_t)&rt_socket},
    {"_bind", (uint64_t)(uintptr_t)&rt_bind},
    {"_listen", (uint64_t)(uintptr_t)&rt_listen},
    {"_accept", (uint64_t)(uintptr_t)&rt_accept},
    {"_connect", (uint64_t)(uintptr_t)&rt_connect},
    {"_send", (uint64_t)(uintptr_t)&rt_send},
    {"_sendto", (uint64_t)(uintptr_t)&rt_sendto},
    {"_recv", (uint64_t)(uintptr_t)&rt_recv},
    {"_recvfrom", (uint64_t)(uintptr_t)&rt_recvfrom},
    {"_getsockname", (uint64_t)(uintptr_t)&rt_getsockname},
    {"_getpeername", (uint64_t)(uintptr_t)&rt_getpeername},
    {"_setsockopt", (uint64_t)(uintptr_t)&rt_setsockopt},
    {"_getsockopt", (uint64_t)(uintptr_t)&rt_getsockopt},
    {"_shutdown", (uint64_t)(uintptr_t)&rt_shutdown},
    {"_socketpair", (uint64_t)(uintptr_t)&rt_socketpair},
    {"_htons", (uint64_t)(uintptr_t)&rt_htons},
    {"_ntohs", (uint64_t)(uintptr_t)&rt_htons},
    {"_htonl", (uint64_t)(uintptr_t)&rt_htonl},
    {"_ntohl", (uint64_t)(uintptr_t)&rt_htonl},
    {"_inet_addr", (uint64_t)(uintptr_t)&rt_inet_addr},
    {"_inet_pton", (uint64_t)(uintptr_t)&rt_inet_pton},
    {"_inet_ntop", (uint64_t)(uintptr_t)&rt_inet_ntop},
    {"_AudioQueueNewOutput", (uint64_t)(uintptr_t)&rt_AQNewOutput},
    {"_AudioQueueAllocateBuffer", (uint64_t)(uintptr_t)&rt_AQAllocateBuffer},
    {"_AudioQueueFreeBuffer", (uint64_t)(uintptr_t)&rt_AQFreeBuffer},
    {"_AudioQueueEnqueueBuffer", (uint64_t)(uintptr_t)&rt_AQEnqueueBuffer},
    {"_AudioQueueStart", (uint64_t)(uintptr_t)&rt_AQStart},
    {"_AudioQueueStop", (uint64_t)(uintptr_t)&rt_AQStop},
    {"_AudioQueueFlush", (uint64_t)(uintptr_t)&rt_AQFlush},
    {"_AudioQueueDispose", (uint64_t)(uintptr_t)&rt_AQDispose},
    {"_AudioQueueSetParameter", (uint64_t)(uintptr_t)&rt_AQSetParameter},
    {"_y1", (uint64_t)(uintptr_t)&m_y1},
    {"_yn", (uint64_t)(uintptr_t)&m_yn},
};

static void *rt_dlsym(void *handle, const char *sym) {
    if (!sym) return NULL;
    if (handle && handle != (void *)1) {
        int64_t addr = xucocoa_syscall6(DARWIN_XU_DLSYM, (uint64_t)(uintptr_t)handle, (uint64_t)(uintptr_t)sym, 0, 0, 0, 0);
        if (addr > 0) return (void *)(uintptr_t)addr;
        if (handle != (void *)(uintptr_t)-2) {
            g_dlerr_str = "symbol not found";
            return NULL;
        }
    }
    size_t n = sizeof(g_exports) / sizeof(g_exports[0]);
    for (size_t i = 0; i < n; i++) {
        if (c_strcmp(g_exports[i].name, sym) == 0) return (void *)(uintptr_t)g_exports[i].addr;
        if (g_exports[i].name[0] == '_' && c_strcmp(g_exports[i].name + 1, sym) == 0) {
            return (void *)(uintptr_t)g_exports[i].addr;
        }
    }
    g_dlerr_str = "symbol not found";
    return NULL;
}

__attribute__((section(".xucocoa_hdr"), used))
const XuCocoaHeader g_xucocoa_hdr = {
    0x31414F434F435558ULL, /* "XUCOCOA1" */
    sizeof(g_exports) / sizeof(g_exports[0]),
    (uint64_t)(uintptr_t)&g_exports[0]
};
