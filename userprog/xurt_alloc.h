#ifndef XURT_ALLOC_H
#define XURT_ALLOC_H

#include <stddef.h>
#include <stdint.h>

/* Thread-safe freestanding coalescing freelist allocator shared by libxucocoa
 * and libxuwin32. Uses a 32-byte header (16-byte aligned payloads), physical
 * backward links for O(1) immediate coalescing on free, block splitting,
 * in-place realloc when shrinking/fitting, and a spinlock for SMP safety. */

#define XURT_BLK_FREE 1ULL
#define XURT_BLK_LAST 2ULL
#define XURT_SIZE_MASK (~15ULL)
#define XURT_HEAP_CHUNK (4ULL * 1024ULL * 1024ULL)
#define XURT_MIN_SPLIT 64ULL

typedef struct XurtBlk {
    size_t size_flags;
    struct XurtBlk *prev_phys;
    struct XurtBlk *next_free;
    struct XurtBlk *prev_free;
} XurtBlk;

typedef struct XurtHeap {
    volatile int lock;
    XurtBlk *free_head;
    void *(*mmap_fn)(size_t);
} XurtHeap;

static inline void xurt_lock(XurtHeap *h) {
    while (__atomic_test_and_set(&h->lock, __ATOMIC_ACQUIRE)) {
        __asm__ volatile("pause");
    }
}

static inline void xurt_unlock(XurtHeap *h) {
    __atomic_clear(&h->lock, __ATOMIC_RELEASE);
}

static inline void xurt_fl_push(XurtHeap *h, XurtBlk *b) {
    b->size_flags |= XURT_BLK_FREE;
    b->prev_free = NULL;
    b->next_free = h->free_head;
    if (h->free_head) h->free_head->prev_free = b;
    h->free_head = b;
}

static inline void xurt_fl_remove(XurtHeap *h, XurtBlk *b) {
    if (b->prev_free) b->prev_free->next_free = b->next_free;
    else h->free_head = b->next_free;
    if (b->next_free) b->next_free->prev_free = b->prev_free;
    b->prev_free = NULL;
    b->next_free = NULL;
    b->size_flags &= ~XURT_BLK_FREE;
}

static inline XurtBlk *xurt_next_phys(XurtBlk *b) {
    if (b->size_flags & XURT_BLK_LAST) return NULL;
    return (XurtBlk *)((uint8_t *)b + (b->size_flags & XURT_SIZE_MASK));
}

static inline void *xurt_malloc(XurtHeap *h, size_t sz) {
    if (sz == 0) sz = 16;
    if (sz > (size_t)-1 - 64) return NULL;
    size_t body = (sz + 15ULL) & ~15ULL;
    size_t total = body + sizeof(XurtBlk);

    xurt_lock(h);
    XurtBlk *cur = h->free_head;
    while (cur) {
        size_t csz = cur->size_flags & XURT_SIZE_MASK;
        if (csz >= total) {
            size_t was_last = cur->size_flags & XURT_BLK_LAST;
            xurt_fl_remove(h, cur);
            if (csz - total >= XURT_MIN_SPLIT) {
                XurtBlk *rem = (XurtBlk *)((uint8_t *)cur + total);
                rem->size_flags = (csz - total) | was_last;
                rem->prev_phys = cur;
                rem->next_free = NULL;
                rem->prev_free = NULL;
                cur->size_flags = total;
                if (!was_last) {
                    XurtBlk *after = xurt_next_phys(rem);
                    if (after) after->prev_phys = rem;
                }
                xurt_fl_push(h, rem);
            } else {
                cur->size_flags = csz | was_last;
            }
            xurt_unlock(h);
            return (uint8_t *)cur + sizeof(XurtBlk);
        }
        cur = cur->next_free;
    }

    size_t req = (total > XURT_HEAP_CHUNK) ? ((total + 4095ULL) & ~4095ULL) : XURT_HEAP_CHUNK;
    uint8_t *chunk = (uint8_t *)h->mmap_fn(req);
    if (!chunk) {
        xurt_unlock(h);
        return NULL;
    }
    XurtBlk *blk = (XurtBlk *)chunk;
    blk->prev_phys = NULL;
    blk->next_free = NULL;
    blk->prev_free = NULL;
    if (req - total >= XURT_MIN_SPLIT) {
        XurtBlk *rem = (XurtBlk *)(chunk + total);
        rem->size_flags = (req - total) | XURT_BLK_LAST;
        rem->prev_phys = blk;
        rem->next_free = NULL;
        rem->prev_free = NULL;
        blk->size_flags = total;
        xurt_fl_push(h, rem);
    } else {
        blk->size_flags = req | XURT_BLK_LAST;
    }
    xurt_unlock(h);
    return chunk + sizeof(XurtBlk);
}

static inline void xurt_free(XurtHeap *h, void *ptr) {
    if (!ptr) return;
    XurtBlk *b = (XurtBlk *)((uint8_t *)ptr - sizeof(XurtBlk));
    xurt_lock(h);
    if (b->size_flags & XURT_BLK_FREE) {
        xurt_unlock(h);
        return;
    }

    size_t bsz = b->size_flags & XURT_SIZE_MASK;
    size_t blast = b->size_flags & XURT_BLK_LAST;

    /* Coalesce forward */
    if (!blast) {
        XurtBlk *nxt = (XurtBlk *)((uint8_t *)b + bsz);
        if (nxt->size_flags & XURT_BLK_FREE) {
            size_t nsz = nxt->size_flags & XURT_SIZE_MASK;
            size_t nlast = nxt->size_flags & XURT_BLK_LAST;
            xurt_fl_remove(h, nxt);
            bsz += nsz;
            blast = nlast;
            b->size_flags = bsz | blast;
            if (!blast) {
                XurtBlk *after = (XurtBlk *)((uint8_t *)b + bsz);
                after->prev_phys = b;
            }
        }
    }

    /* Coalesce backward */
    XurtBlk *prv = b->prev_phys;
    if (prv && (prv->size_flags & XURT_BLK_FREE)) {
        size_t psz = prv->size_flags & XURT_SIZE_MASK;
        xurt_fl_remove(h, prv);
        psz += bsz;
        prv->size_flags = psz | blast;
        if (!blast) {
            XurtBlk *after = (XurtBlk *)((uint8_t *)prv + psz);
            after->prev_phys = prv;
        }
        b = prv;
    }

    xurt_fl_push(h, b);
    xurt_unlock(h);
}

static inline void *xurt_calloc(XurtHeap *h, size_t n, size_t sz) {
    if (n && sz > ((size_t)-1) / n) return NULL;
    size_t total = n * sz;
    void *p = xurt_malloc(h, total);
    if (p) {
        uint8_t *d = (uint8_t *)p;
        for (size_t i = 0; i < total; i++) d[i] = 0;
    }
    return p;
}

static inline void *xurt_realloc(XurtHeap *h, void *ptr, size_t sz) {
    if (!ptr) return xurt_malloc(h, sz);
    if (sz == 0) {
        xurt_free(h, ptr);
        return NULL;
    }
    XurtBlk *b = (XurtBlk *)((uint8_t *)ptr - sizeof(XurtBlk));
    size_t old_cap = (b->size_flags & XURT_SIZE_MASK) - sizeof(XurtBlk);
    if (old_cap >= sz) return ptr;
    void *np = xurt_malloc(h, sz);
    if (!np) return NULL;
    uint8_t *d = (uint8_t *)np;
    const uint8_t *s = (const uint8_t *)ptr;
    for (size_t i = 0; i < old_cap; i++) d[i] = s[i];
    xurt_free(h, ptr);
    return np;
}

#endif
