#include "xudf.h"

static inline uint64_t xu_svc5(
    uint64_t nr,
    uint64_t a0,
    uint64_t a1,
    uint64_t a2,
    uint64_t a3,
    uint64_t a4
) {
    register uint64_t x8 __asm__("x8") = nr;
    register uint64_t x0 __asm__("x0") = a0;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    register uint64_t x4 __asm__("x4") = a4;
    __asm__ volatile(
        "svc #0"
        : "+r"(x0)
        : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4)
        : "memory"
    );
    return x0;
}

static inline int32_t xu_is_err_u64(uint64_t raw) {
    return raw >= 0xFFFFFFFFFFFFF000ULL;
}

static size_t cstr_len_bounded(const char *s, size_t max_len) {
    size_t n = 0;
    if (!s) {
        return 0;
    }
    while (n < max_len && s[n] != '\0') {
        n++;
    }
    return n;
}

int32_t xudf_get_info(int32_t drv_h, xu_drv_host_info_t *out_info) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_INFO,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)(uintptr_t)out_info,
        0, 0, 0
    );
    return (int32_t)(int64_t)rc;
}

void *xudf_map_mmio(int32_t drv_h, uint64_t phys_addr, size_t len, uint32_t flags) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_MAP_MMIO,
        (uint64_t)(int64_t)drv_h,
        phys_addr,
        (uint64_t)len,
        (uint64_t)flags,
        0
    );
    if (xu_is_err_u64(rc)) {
        return (void *)0;
    }
    return (void *)(uintptr_t)rc;
}

int32_t xudf_unmap_mmio(int32_t drv_h, void *va, size_t len) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_UNMAP_MMIO,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)(uintptr_t)va,
        (uint64_t)len,
        0, 0
    );
    return (int32_t)(int64_t)rc;
}

void *xudf_alloc_dma_ex(int32_t drv_h, size_t len, uint32_t flags, uint64_t *out_iova) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_ALLOC_DMA,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)len,
        (uint64_t)(uintptr_t)out_iova,
        (uint64_t)flags,
        0
    );
    if (xu_is_err_u64(rc)) {
        return (void *)0;
    }
    return (void *)(uintptr_t)rc;
}

void *xudf_alloc_dma(int32_t drv_h, size_t len, uint64_t *out_iova) {
    return xudf_alloc_dma_ex(drv_h, len, XUDF_DMA_RW, out_iova);
}

int32_t xudf_free_dma(int32_t drv_h, void *va, size_t len) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_FREE_DMA,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)(uintptr_t)va,
        (uint64_t)len,
        0, 0
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_dma_sync(int32_t drv_h, uint64_t iova, void *buf, size_t len, uint32_t direction) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_DMA_SYNC,
        (uint64_t)(int64_t)drv_h,
        iova,
        (uint64_t)(uintptr_t)buf,
        (uint64_t)len,
        (uint64_t)direction
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_pci_cfg_read32(int32_t drv_h, uint32_t bdf, uint16_t off, uint32_t *out_val) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_PCI_CFG,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)bdf,
        (uint64_t)off,
        0, 0
    );
    if (xu_is_err_u64(rc)) {
        return (int32_t)(int64_t)rc;
    }
    if (out_val) {
        *out_val = (uint32_t)rc;
    }
    return XUDF_OK;
}

int32_t xudf_pci_cfg_write32(int32_t drv_h, uint32_t bdf, uint16_t off, uint32_t val) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_PCI_CFG,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)bdf,
        (uint64_t)off,
        1,
        (uint64_t)val
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_irq_bind(int32_t drv_h, int32_t waitset_h, uint16_t vec, uint64_t key) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_IRQ_BIND,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)(int64_t)waitset_h,
        (uint64_t)vec,
        key,
        0
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_irq_ack(int32_t drv_h, uint16_t vec, uint64_t *out_seq) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_IRQ_ACK,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)vec,
        0, 0, 0
    );
    if (xu_is_err_u64(rc)) {
        return (int32_t)(int64_t)rc;
    }
    if (out_seq) {
        *out_seq = rc;
    }
    return XUDF_OK;
}

int32_t xudf_waitset_create(void) {
    uint64_t rc = xu_svc5(XU_SYS_WAITSET_CREATE, 0, 0, 0, 0, 0);
    return (int32_t)(int64_t)rc;
}

int32_t xudf_waitset_bind(int32_t waitset_h, int32_t target_h, uint32_t interest, uint64_t key) {
    uint64_t rc = xu_svc5(
        XU_SYS_WAITSET_BIND,
        (uint64_t)(int64_t)waitset_h,
        (uint64_t)(int64_t)target_h,
        (uint64_t)interest,
        key,
        0
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_waitset_poll(int32_t waitset_h, xu_wait_event_t *events, int32_t max_events, uint64_t timeout_ns) {
    if (timeout_ns == 0) {
        uint64_t rc = xu_svc5(
            XU_SYS_WAITSET_POLL,
            (uint64_t)(int64_t)waitset_h,
            (uint64_t)(uintptr_t)events,
            (uint64_t)(int64_t)max_events,
            0, 0
        );
        return (int32_t)(int64_t)rc;
    }
    uint64_t ticks = timeout_ns / 1000000ULL;
    if (ticks == 0) {
        ticks = 1;
    }
    uint64_t rc = xu_svc5(
        XU_SYS_WAITSET_WAIT,
        (uint64_t)(int64_t)waitset_h,
        (uint64_t)(uintptr_t)events,
        (uint64_t)(int64_t)max_events,
        ticks,
        0
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_heartbeat(int32_t drv_h) {
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_HEARTBEAT,
        (uint64_t)(int64_t)drv_h,
        0, 0, 0, 0
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_proxy_register(int32_t drv_h, uint8_t dev_class, int32_t chan_h, const char *name) {
    size_t nlen = cstr_len_bounded(name, 24);
    uint64_t rc = xu_svc5(
        XU_SYS_DRV_PROXY_REG,
        (uint64_t)(int64_t)drv_h,
        (uint64_t)dev_class,
        (uint64_t)(int64_t)chan_h,
        (uint64_t)(uintptr_t)name,
        (uint64_t)nlen
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_handle_dup(int32_t h, uint8_t new_rights) {
    uint64_t rc = xu_svc5(
        XU_SYS_HANDLE_DUP,
        (uint64_t)(int64_t)h,
        (uint64_t)new_rights,
        0, 0, 0
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_handle_close(int32_t h) {
    uint64_t rc = xu_svc5(
        XU_SYS_HANDLE_CLOSE,
        (uint64_t)(int64_t)h,
        0, 0, 0, 0
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_chan_create(int32_t out_pair[2]) {
    uint64_t rc = xu_svc5(
        XU_SYS_CHAN_CREATE,
        (uint64_t)(uintptr_t)out_pair,
        0, 0, 0, 0
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_chan_send_cap(int32_t chan_h, uint32_t tag, const void *buf, size_t len, int32_t attach_cap_h) {
    uint64_t rc = xu_svc5(
        XU_SYS_CHAN_SEND,
        (uint64_t)(int64_t)chan_h,
        (uint64_t)tag,
        (uint64_t)(uintptr_t)buf,
        (uint64_t)len,
        (uint64_t)(int64_t)attach_cap_h
    );
    return (int32_t)(int64_t)rc;
}

int32_t xudf_chan_send(int32_t chan_h, const void *buf, size_t len) {
    return xudf_chan_send_cap(chan_h, 0x58444631U, buf, len, 0);
}

int32_t xudf_chan_recv_cap(int32_t chan_h, void *buf, size_t cap, uint32_t *out_tag, size_t *out_len, int32_t *out_cap_h) {
    uint64_t meta[3] = { 0, 0, 0 };
    uint64_t rc = xu_svc5(
        XU_SYS_CHAN_RECV,
        (uint64_t)(int64_t)chan_h,
        (uint64_t)(uintptr_t)buf,
        (uint64_t)cap,
        (uint64_t)(uintptr_t)meta,
        0
    );
    if (xu_is_err_u64(rc)) {
        return (int32_t)(int64_t)rc;
    }
    if (out_tag) {
        *out_tag = (uint32_t)meta[0];
    }
    if (out_len) {
        *out_len = (size_t)meta[1];
    }
    if (out_cap_h) {
        *out_cap_h = (int32_t)(int64_t)meta[2];
    }
    return XUDF_OK;
}

int32_t xudf_chan_recv(int32_t chan_h, void *buf, size_t cap, size_t *out_len) {
    return xudf_chan_recv_cap(chan_h, buf, cap, (uint32_t *)0, out_len, (int32_t *)0);
}

void xudf_log(uint32_t level, const char *msg, size_t len) {
    (void)xu_svc5(
        XU_SYS_DEBUG_WRITE,
        (uint64_t)level,
        (uint64_t)(uintptr_t)msg,
        (uint64_t)len,
        0, 0
    );
}

__attribute__((noreturn)) void xudf_exit(uint64_t code) {
    (void)xu_svc5(XU_SYS_EXIT, code, 0, 0, 0, 0);
    for (;;) {
        __asm__ volatile("wfi");
    }
}
