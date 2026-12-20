#include "xudf.h"

#define MDRV_MAGIC_RESP   0x4D445250U /* "MDRP" */
#define MDRV_TAG_ARMED    0x4D445241U /* "MDRA" */
#define MDRV_TAG_GO       0x4D44474FU /* "MDGO" */
#define MDRV_TAG_RESP     0x4D445250U /* "MDRP" */

#define MDRV_MODE_NET     1U
#define MDRV_MODE_BLK     2U
#define MDRV_MODE_GPU     3U
#define MDRV_MODE_TOUCH   4U
#define MDRV_MODE_NVME    5U

#define PCI_CAP_ID_VENDOR 0x09U
#define VIRTIO_CAP_COMMON 1U
#define VIRTIO_CAP_NOTIFY 2U
#define VIRTIO_CAP_ISR    3U
#define VIRTIO_CAP_DEVICE 4U

#define VIO_COMMON_DEV_FEAT_SEL 0x00U
#define VIO_COMMON_DEV_FEAT     0x04U
#define VIO_COMMON_DRV_FEAT_SEL 0x08U
#define VIO_COMMON_DRV_FEAT     0x0CU
#define VIO_COMMON_MSIX_VEC     0x10U
#define VIO_COMMON_STATUS       0x14U
#define VIO_COMMON_Q_SELECT     0x16U
#define VIO_COMMON_Q_SIZE       0x18U
#define VIO_COMMON_Q_MSIX       0x1AU
#define VIO_COMMON_Q_ENABLE     0x1CU
#define VIO_COMMON_Q_NOTIFY_OFF 0x1EU
#define VIO_COMMON_Q_DESC_LO    0x20U
#define VIO_COMMON_Q_DESC_HI    0x24U
#define VIO_COMMON_Q_AVAIL_LO   0x28U
#define VIO_COMMON_Q_AVAIL_HI   0x2CU
#define VIO_COMMON_Q_USED_LO    0x30U
#define VIO_COMMON_Q_USED_HI    0x34U

#define VIO_STATUS_ACK          1U
#define VIO_STATUS_DRIVER       2U
#define VIO_STATUS_DRIVER_OK    4U
#define VIO_STATUS_FEATURES_OK  8U

#define VIRTQ_DESC_F_NEXT       1U
#define VIRTQ_DESC_F_WRITE      2U

typedef struct __attribute__((packed)) virtq_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} virtq_desc_t;

typedef struct __attribute__((packed)) virtq_used_elem {
    uint32_t id;
    uint32_t len;
} virtq_used_elem_t;

typedef struct __attribute__((packed)) multi_drv_resp {
    uint32_t magic;
    uint32_t cpl;
    uint32_t mode;
    int32_t  status;
    uint64_t val0;
    uint64_t val1;
} multi_drv_resp_t;

_Static_assert(sizeof(multi_drv_resp_t) == 32, "multi_drv_resp_t size mismatch");

typedef struct vio_pci_caps {
    volatile uint8_t *mmio_va;
    volatile uint8_t *common_va;
    volatile uint8_t *notify_va;
    volatile uint8_t *isr_va;
    volatile uint8_t *dev_va;
    uint32_t notify_mult;
} vio_pci_caps_t;

static inline uint16_t read_cs_cpl(void) {
    uint16_t cs = 0;
    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    return (uint16_t)(cs & 3U);
}

static inline void cpu_mb(void) { __asm__ volatile("mfence" ::: "memory"); }
static inline void cpu_rmb(void) { __asm__ volatile("lfence" ::: "memory"); }
static inline void cpu_wmb(void) { __asm__ volatile("sfence" ::: "memory"); }

static inline uint8_t rd8(volatile uint8_t *b, uint32_t o) { return *(volatile uint8_t *)(b + o); }
static inline void wr8(volatile uint8_t *b, uint32_t o, uint8_t v) { *(volatile uint8_t *)(b + o) = v; }
static inline uint16_t rd16(volatile uint8_t *b, uint32_t o) { return *(volatile uint16_t *)(b + o); }
static inline void wr16(volatile uint8_t *b, uint32_t o, uint16_t v) { *(volatile uint16_t *)(b + o) = v; }
static inline uint32_t rd32(volatile uint8_t *b, uint32_t o) { return *(volatile uint32_t *)(b + o); }
static inline void wr32(volatile uint8_t *b, uint32_t o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; }

static inline uint64_t rd64(volatile uint8_t *b, uint32_t o) {
    uint64_t lo = (uint64_t)rd32(b, o);
    uint64_t hi = (uint64_t)rd32(b, o + 4U);
    return lo | (hi << 32);
}
static inline void wr64(volatile uint8_t *b, uint32_t o, uint64_t v) {
    wr32(b, o, (uint32_t)(v & 0xFFFFFFFFULL));
    wr32(b, o + 4U, (uint32_t)(v >> 32));
}

static void mem_zero_v(void *dst, size_t n) {
    volatile uint8_t *d = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; i++) { d[i] = 0U; }
}

static int32_t pci_rd_u8(int32_t drv_h, uint32_t bdf, uint16_t off, uint8_t *out) {
    uint32_t dw = 0;
    int32_t rc = xudf_pci_cfg_read32(drv_h, bdf, (uint16_t)(off & 0xFFFCU), &dw);
    if (rc != XUDF_OK) { return rc; }
    *out = (uint8_t)((dw >> ((off & 3U) * 8U)) & 0xFFU);
    return XUDF_OK;
}

static int32_t pci_rd_u16(int32_t drv_h, uint32_t bdf, uint16_t off, uint16_t *out) {
    uint32_t dw = 0;
    int32_t rc = xudf_pci_cfg_read32(drv_h, bdf, (uint16_t)(off & 0xFFFCU), &dw);
    if (rc != XUDF_OK) { return rc; }
    *out = (uint16_t)((dw >> ((off & 2U) * 8U)) & 0xFFFFU);
    return XUDF_OK;
}

static uint64_t pci_read_mmio_bar_pa(int32_t drv_h, uint32_t bdf, uint8_t bar_idx) {
    if (bar_idx >= 6U) { return 0ULL; }
    uint32_t lo = 0;
    if (xudf_pci_cfg_read32(drv_h, bdf, (uint16_t)(0x10U + (uint16_t)bar_idx * 4U), &lo) != XUDF_OK) { return 0ULL; }
    if ((lo & 1U) != 0U) { return 0ULL; }
    uint64_t pa = (uint64_t)(lo & 0xFFFFFFF0U);
    if ((lo & 6U) == 4U && bar_idx < 5U) {
        uint32_t hi = 0;
        if (xudf_pci_cfg_read32(drv_h, bdf, (uint16_t)(0x10U + (uint16_t)(bar_idx + 1U) * 4U), &hi) == XUDF_OK) {
            pa |= ((uint64_t)hi << 32);
        }
    }
    return pa;
}

static int vio_map_modern(int32_t drv_h, const xu_drv_host_info_t *info, vio_pci_caps_t *out) {
    mem_zero_v(out, sizeof(*out));
    uint16_t pci_sts = 0;
    uint8_t cap_off = 0;
    if (pci_rd_u16(drv_h, info->pci_bdf, 0x06U, &pci_sts) != XUDF_OK ||
        (pci_sts & 0x0010U) == 0U ||
        pci_rd_u8(drv_h, info->pci_bdf, 0x34U, &cap_off) != XUDF_OK) {
        return -1;
    }
    cap_off &= 0xFCU;
    uint64_t common_pa = 0, notify_pa = 0, isr_pa = 0, dev_pa = 0;
    uint32_t notify_mult = 0;
    for (uint32_t steps = 0; cap_off >= 0x40U && steps < 48U; steps++) {
        uint32_t d0 = 0;
        if (xudf_pci_cfg_read32(drv_h, info->pci_bdf, cap_off, &d0) != XUDF_OK) { break; }
        uint8_t cap_id = (uint8_t)(d0 & 0xFFU);
        uint8_t next_off = (uint8_t)((d0 >> 8) & 0xFCU);
        if (cap_id == PCI_CAP_ID_VENDOR) {
            uint8_t cfg_type = (uint8_t)((d0 >> 24) & 0xFFU);
            uint32_t d1 = 0, bar_off = 0;
            if (xudf_pci_cfg_read32(drv_h, info->pci_bdf, (uint16_t)(cap_off + 4U), &d1) == XUDF_OK &&
                xudf_pci_cfg_read32(drv_h, info->pci_bdf, (uint16_t)(cap_off + 8U), &bar_off) == XUDF_OK) {
                uint64_t bar_pa = pci_read_mmio_bar_pa(drv_h, info->pci_bdf, (uint8_t)(d1 & 0xFFU));
                if (bar_pa != 0ULL) {
                    uint64_t pa = bar_pa + (uint64_t)bar_off;
                    if (cfg_type == VIRTIO_CAP_COMMON && common_pa == 0ULL) { common_pa = pa; }
                    else if (cfg_type == VIRTIO_CAP_NOTIFY && notify_pa == 0ULL) {
                        notify_pa = pa;
                        (void)xudf_pci_cfg_read32(drv_h, info->pci_bdf, (uint16_t)(cap_off + 16U), &notify_mult);
                    } else if (cfg_type == VIRTIO_CAP_ISR && isr_pa == 0ULL) { isr_pa = pa; }
                    else if (cfg_type == VIRTIO_CAP_DEVICE && dev_pa == 0ULL) { dev_pa = pa; }
                }
            }
        }
        if (next_off == cap_off) { break; }
        cap_off = next_off;
    }
    uint64_t end = info->mmio_base + info->mmio_size;
    if (common_pa < info->mmio_base || common_pa + 64ULL > end ||
        notify_pa < info->mmio_base || notify_pa + 4ULL > end || notify_mult == 0U) {
        return -2;
    }
    volatile uint8_t *va = (volatile uint8_t *)xudf_map_mmio(drv_h, info->mmio_base, (size_t)info->mmio_size, 0);
    if (!va) { return -3; }

    uint32_t cmd_reg = 0;
    if (xudf_pci_cfg_read32(drv_h, info->pci_bdf, 0x04U, &cmd_reg) != XUDF_OK ||
        xudf_pci_cfg_write32(drv_h, info->pci_bdf, 0x04U, (cmd_reg & 0xFFFFU) | 0x0406U) != XUDF_OK) {
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)va, (size_t)info->mmio_size);
        return -4;
    }
    out->mmio_va = va;
    out->common_va = va + (common_pa - info->mmio_base);
    out->notify_va = va + (notify_pa - info->mmio_base);
    out->isr_va = (isr_pa >= info->mmio_base && isr_pa < end) ? (va + (isr_pa - info->mmio_base)) : (volatile uint8_t *)0;
    out->dev_va = (dev_pa >= info->mmio_base && dev_pa < end) ? (va + (dev_pa - info->mmio_base)) : (volatile uint8_t *)0;
    out->notify_mult = notify_mult;
    return 0;
}

static int vio_begin(volatile uint8_t *cva, uint32_t feat_lo_mask) {
    wr8(cva, VIO_COMMON_STATUS, 0U);
    cpu_mb();
    for (uint32_t w = 0; w < 100000U; w++) {
        if (rd8(cva, VIO_COMMON_STATUS) == 0U) { break; }
    }
    wr8(cva, VIO_COMMON_STATUS, VIO_STATUS_ACK);
    wr8(cva, VIO_COMMON_STATUS, (uint8_t)(VIO_STATUS_ACK | VIO_STATUS_DRIVER));
    wr32(cva, VIO_COMMON_DEV_FEAT_SEL, 0U);
    uint32_t flo = rd32(cva, VIO_COMMON_DEV_FEAT);
    wr32(cva, VIO_COMMON_DRV_FEAT_SEL, 0U);
    wr32(cva, VIO_COMMON_DRV_FEAT, flo & feat_lo_mask);
    wr32(cva, VIO_COMMON_DEV_FEAT_SEL, 1U);
    if ((rd32(cva, VIO_COMMON_DEV_FEAT) & 1U) == 0U) { return -1; }
    wr32(cva, VIO_COMMON_DRV_FEAT_SEL, 1U);
    wr32(cva, VIO_COMMON_DRV_FEAT, 1U);
    wr8(cva, VIO_COMMON_STATUS, (uint8_t)(VIO_STATUS_ACK | VIO_STATUS_DRIVER | VIO_STATUS_FEATURES_OK));
    if ((rd8(cva, VIO_COMMON_STATUS) & VIO_STATUS_FEATURES_OK) == 0U) { return -2; }
    return 0;
}

static uint16_t vio_setup_q(const vio_pci_caps_t *c, uint16_t qidx, uint16_t req_sz,
                            uint64_t desc_bus, uint64_t avail_bus, uint64_t used_bus,
                            volatile uint8_t **out_notify) {
    wr16(c->common_va, VIO_COMMON_Q_SELECT, qidx);
    uint16_t qmax = rd16(c->common_va, VIO_COMMON_Q_SIZE);
    if (qmax < req_sz) { return 0U; }
    wr16(c->common_va, VIO_COMMON_Q_SIZE, req_sz);
    wr16(c->common_va, VIO_COMMON_Q_MSIX, 0xFFFFU);
    wr32(c->common_va, VIO_COMMON_Q_DESC_LO, (uint32_t)(desc_bus & 0xFFFFFFFFULL));
    wr32(c->common_va, VIO_COMMON_Q_DESC_HI, (uint32_t)(desc_bus >> 32));
    wr32(c->common_va, VIO_COMMON_Q_AVAIL_LO, (uint32_t)(avail_bus & 0xFFFFFFFFULL));
    wr32(c->common_va, VIO_COMMON_Q_AVAIL_HI, (uint32_t)(avail_bus >> 32));
    wr32(c->common_va, VIO_COMMON_Q_USED_LO, (uint32_t)(used_bus & 0xFFFFFFFFULL));
    wr32(c->common_va, VIO_COMMON_Q_USED_HI, (uint32_t)(used_bus >> 32));
    uint16_t noff = rd16(c->common_va, VIO_COMMON_Q_NOTIFY_OFF);
    wr16(c->common_va, VIO_COMMON_Q_ENABLE, 1U);
    cpu_mb();
    *out_notify = c->notify_va + (uint64_t)noff * (uint64_t)c->notify_mult;
    return req_sz;
}

static void vio_driver_ok(volatile uint8_t *cva) {
    wr8(cva, VIO_COMMON_STATUS, (uint8_t)(VIO_STATUS_ACK | VIO_STATUS_DRIVER | VIO_STATUS_FEATURES_OK | VIO_STATUS_DRIVER_OK));
    cpu_mb();
}

static int run_virtio_net(int32_t drv_h, const xu_drv_host_info_t *info, multi_drv_resp_t *resp) {
    vio_pci_caps_t c;
    if (vio_map_modern(drv_h, info, &c) != 0 || !c.dev_va) { return -1; }
    if (vio_begin(c.common_va, 0x20U) != 0) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -2;
    }
    uint64_t dma_bus = 0ULL;
    size_t dma_sz = 32768U;
    uint8_t *dma_va = (uint8_t *)xudf_alloc_dma_ex(drv_h, dma_sz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dma_bus);
    if (!dma_va) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -3;
    }
    mem_zero_v(dma_va, dma_sz);
    volatile uint8_t *rx_n = 0, *tx_n = 0;
    const uint16_t QN = 8U;
    if (vio_setup_q(&c, 0U, QN, dma_bus + 0x0000ULL, dma_bus + 0x0400ULL, dma_bus + 0x0800ULL, &rx_n) == 0U ||
        vio_setup_q(&c, 1U, QN, dma_bus + 0x1000ULL, dma_bus + 0x1400ULL, dma_bus + 0x1800ULL, &tx_n) == 0U) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_free_dma(drv_h, dma_va, dma_sz);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -4;
    }
    uint8_t mac[6];
    uint64_t mac_u64 = 0ULL;
    for (uint32_t i = 0; i < 6U; i++) {
        mac[i] = rd8(c.dev_va, i);
        mac_u64 |= ((uint64_t)mac[i] << (i * 8U));
    }

    /* Post 8 RX buffers at dma_va + 0x2000 (1024B stride) */
    volatile virtq_desc_t *rxd = (volatile virtq_desc_t *)(dma_va + 0x0000U);
    volatile uint16_t *rx_av = (volatile uint16_t *)(dma_va + 0x0400U);
    volatile uint16_t *rx_used_idx = (volatile uint16_t *)(dma_va + 0x0802U);
    volatile virtq_used_elem_t *rx_uring = (volatile virtq_used_elem_t *)(dma_va + 0x0804ULL);
    for (uint16_t i = 0; i < QN; i++) {
        rxd[i].addr = dma_bus + 0x2000ULL + (uint64_t)i * 1024ULL;
        rxd[i].len = 1024U;
        rxd[i].flags = VIRTQ_DESC_F_WRITE;
        rxd[i].next = 0U;
        rx_av[2U + i] = i;
    }
    cpu_wmb();
    rx_av[1] = QN;
    vio_driver_ok(c.common_va);
    wr16(rx_n, 0U, 0U);

    int prx_ch[2] = { 0, 0 };
    int prx_ok = 0;
    if (xudf_chan_create(prx_ch) == XUDF_OK &&
        xudf_proxy_register(drv_h, (uint8_t)XUDF_CLASS_NET, prx_ch[0], "eth0-r3") >= 0) {
        prx_ok = 1;
    }

    /* Craft 12B modern virtio_net_hdr + 42B ARP request (10.0.2.15 -> 10.0.2.2) */
    uint8_t *txbuf = dma_va + 0x4000U;
    uint8_t *pkt = txbuf + 12U;
    for (int i = 0; i < 6; i++) { pkt[i] = 0xFFU; pkt[6 + i] = mac[i]; pkt[22 + i] = mac[i]; }
    pkt[12] = 0x08U; pkt[13] = 0x06U; /* ARP */
    pkt[14] = 0x00U; pkt[15] = 0x01U; /* HTYPE=1 */
    pkt[16] = 0x08U; pkt[17] = 0x00U; /* PTYPE=IPv4 */
    pkt[18] = 6U; pkt[19] = 4U;
    pkt[20] = 0x00U; pkt[21] = 0x01U; /* REQUEST */
    pkt[28] = 10U; pkt[29] = 0U; pkt[30] = 2U; pkt[31] = 15U;
    pkt[38] = 10U; pkt[39] = 0U; pkt[40] = 2U; pkt[41] = 2U;

    volatile virtq_desc_t *txd = (volatile virtq_desc_t *)(dma_va + 0x1000U);
    volatile uint16_t *tx_av = (volatile uint16_t *)(dma_va + 0x1400U);
    txd[0].addr = dma_bus + 0x4000ULL;
    txd[0].len = 12U + 42U;
    txd[0].flags = 0U;
    txd[0].next = 0U;
    tx_av[2] = 0U;
    cpu_wmb();
    tx_av[1] = 1U;
    cpu_mb();
    wr16(tx_n, 0U, 1U);

    uint16_t last_rx = 0U;
    uint64_t gw_mac = 0ULL;
    int ws = xudf_waitset_create();
    xu_wait_event_t ev;
    for (uint32_t t = 0; t < 200U && gw_mac == 0ULL; t++) {
        for (uint32_t sp = 0; sp < 50000U; sp++) {
            cpu_rmb();
            if (*rx_used_idx != last_rx) { break; }
        }
        while (*rx_used_idx != last_rx) {
            uint16_t slot = (uint16_t)(last_rx % QN);
            uint32_t did = rx_uring[slot].id;
            uint32_t rlen = rx_uring[slot].len;
            last_rx++;
            if (did < QN && rlen >= 12U + 42U) {
                const uint8_t *rp = dma_va + 0x2000U + did * 1024U + 12U;
                if (rp[12] == 0x08U && rp[13] == 0x06U && rp[20] == 0x00U && rp[21] == 0x02U &&
                    rp[28] == 10U && rp[29] == 0U && rp[30] == 2U && rp[31] == 2U) {
                    for (uint32_t m = 0; m < 6U; m++) {
                        gw_mac |= ((uint64_t)rp[22U + m] << (m * 8U));
                    }
                    break;
                }
            }
        }
        if (gw_mac == 0ULL && ws > 0) {
            (void)xudf_waitset_poll(ws, &ev, 1, 2000000ULL);
        }
    }
    if (ws > 0) { (void)xudf_handle_close(ws); }

    wr8(c.common_va, VIO_COMMON_STATUS, 0U);
    cpu_mb();
    (void)xudf_free_dma(drv_h, dma_va, dma_sz);
    (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
    if (prx_ch[0] > 0) { (void)xudf_handle_close(prx_ch[0]); }
    if (prx_ch[1] > 0) { (void)xudf_handle_close(prx_ch[1]); }

    if (!prx_ok || gw_mac == 0ULL || mac_u64 == 0ULL) { return -5; }
    resp->val0 = mac_u64;
    resp->val1 = gw_mac;
    return 0;
}

static int run_virtio_blk(int32_t drv_h, int32_t srv_chan_h, const xu_drv_host_info_t *info, multi_drv_resp_t *resp) {
    /* Handshake so kernel flushes XuFS and quiesces virtio-blk after ELF loading finishes */
    uint32_t armed = 1U;
    if (xudf_chan_send_cap(srv_chan_h, MDRV_TAG_ARMED, &armed, sizeof(armed), 0) < 0) { return -10; }
    int ws = xudf_waitset_create();
    if (ws <= 0 || xudf_waitset_bind(ws, srv_chan_h, XUDF_SIG_READABLE, 1ULL) != XUDF_OK) { return -11; }
    xu_wait_event_t ev;
    uint32_t go_buf = 0, go_tag = 0;
    size_t go_len = 0;
    for (uint32_t w = 0; w < 200U; w++) {
        if (xudf_waitset_poll(ws, &ev, 1, 20000000ULL) > 0 &&
            xudf_chan_recv_cap(srv_chan_h, &go_buf, sizeof(go_buf), &go_tag, &go_len, (int32_t *)0) == XUDF_OK &&
            go_tag == MDRV_TAG_GO) {
            break;
        }
    }
    (void)xudf_handle_close(ws);
    if (go_tag != MDRV_TAG_GO) { return -12; }

    vio_pci_caps_t c;
    if (vio_map_modern(drv_h, info, &c) != 0 || !c.dev_va) { return -1; }
    if (vio_begin(c.common_va, 0U) != 0) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -2;
    }
    uint64_t dma_bus = 0ULL;
    size_t dma_sz = 16384U;
    uint8_t *dma_va = (uint8_t *)xudf_alloc_dma_ex(drv_h, dma_sz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dma_bus);
    if (!dma_va) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -3;
    }
    mem_zero_v(dma_va, dma_sz);
    volatile uint8_t *qn = 0;
    if (vio_setup_q(&c, 0U, 8U, dma_bus, dma_bus + 0x400ULL, dma_bus + 0x800ULL, &qn) == 0U) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_free_dma(drv_h, dma_va, dma_sz);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -4;
    }
    uint64_t cap_secs = rd64(c.dev_va, 0U);
    vio_driver_ok(c.common_va);

    int prx_ch[2] = { 0, 0 };
    int prx_ok = 0;
    if (xudf_chan_create(prx_ch) == XUDF_OK &&
        xudf_proxy_register(drv_h, (uint8_t)XUDF_CLASS_STORAGE, prx_ch[0], "vda-r3") >= 0) {
        prx_ok = 1;
    }

    /* virtio_blk_req at +0x2000 (16B), sector data at +0x2400 (512B), status byte at +0x2800 (sector 3 = XuFS v3 Superblock A) */
    volatile uint32_t *req_hdr = (volatile uint32_t *)(dma_va + 0x2000U);
    volatile uint64_t *req_sec = (volatile uint64_t *)(dma_va + 0x2008U);
    req_hdr[0] = 0U; req_hdr[1] = 0U; *req_sec = 3ULL;
    dma_va[0x2800U] = 0xFFU;

    volatile virtq_desc_t *d = (volatile virtq_desc_t *)dma_va;
    d[0].addr = dma_bus + 0x2000ULL; d[0].len = 16U; d[0].flags = VIRTQ_DESC_F_NEXT; d[0].next = 1U;
    d[1].addr = dma_bus + 0x2400ULL; d[1].len = 512U; d[1].flags = VIRTQ_DESC_F_NEXT | VIRTQ_DESC_F_WRITE; d[1].next = 2U;
    d[2].addr = dma_bus + 0x2800ULL; d[2].len = 1U; d[2].flags = VIRTQ_DESC_F_WRITE; d[2].next = 0U;

    volatile uint16_t *av = (volatile uint16_t *)(dma_va + 0x400U);
    volatile uint16_t *uidx = (volatile uint16_t *)(dma_va + 0x802U);
    av[2] = 0U;
    cpu_wmb();
    av[1] = 1U;
    cpu_mb();
    wr16(qn, 0U, 0U);

    for (uint32_t sp = 0; sp < 5000000U; sp++) {
        cpu_rmb();
        if (*uidx != 0U) { break; }
    }
    uint16_t uval = *uidx;
    uint64_t sec3_magic = *(volatile uint64_t *)(dma_va + 0x2400U);
    uint8_t blk_st = dma_va[0x2800U];

    wr8(c.common_va, VIO_COMMON_STATUS, 0U);
    cpu_mb();
    (void)xudf_free_dma(drv_h, dma_va, dma_sz);
    (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
    if (prx_ch[0] > 0) { (void)xudf_handle_close(prx_ch[0]); }
    if (prx_ch[1] > 0) { (void)xudf_handle_close(prx_ch[1]); }

    if (!prx_ok || uval == 0U || blk_st != 0U || cap_secs == 0ULL || sec3_magic != 0x5346555830303330ULL) { return -5; }
    resp->val0 = cap_secs;
    resp->val1 = sec3_magic >> 32;
    return 0;
}

typedef struct __attribute__((packed)) vgpu_hdr {
    uint32_t type, flags;
    uint64_t fence;
    uint32_t ctx, pad;
} vgpu_hdr_t;

static int vgpu_exec(volatile uint8_t *qn, uint8_t *dma, uint64_t dbus, uint16_t *av_i, uint16_t *lu, uint32_t rlen, uint32_t plen) {
    volatile virtq_desc_t *d = (volatile virtq_desc_t *)dma;
    uint16_t di = (uint16_t)((*av_i * 2U) % 16U);
    d[di].addr = dbus + 0x1000ULL; d[di].len = rlen; d[di].flags = VIRTQ_DESC_F_NEXT; d[di].next = (uint16_t)(di + 1U);
    d[di + 1U].addr = dbus + 0x1800ULL; d[di + 1U].len = plen; d[di + 1U].flags = VIRTQ_DESC_F_WRITE; d[di + 1U].next = 0U;
    volatile uint16_t *av = (volatile uint16_t *)(dma + 0x400U);
    volatile uint16_t *uidx = (volatile uint16_t *)(dma + 0x802U);
    av[2U + (*av_i % 16U)] = di;
    cpu_wmb();
    (*av_i)++;
    av[1] = *av_i;
    cpu_mb();
    wr16(qn, 0U, 0U);
    for (uint32_t sp = 0; sp < 5000000U; sp++) {
        cpu_rmb();
        if (*uidx != *lu) { break; }
    }
    if (*uidx == *lu) { return -1; }
    *lu = *uidx;
    return 0;
}

static int run_virtio_gpu(int32_t drv_h, const xu_drv_host_info_t *info, multi_drv_resp_t *resp) {
    vio_pci_caps_t c;
    if (vio_map_modern(drv_h, info, &c) != 0) { return -1; }
    if (vio_begin(c.common_va, 0U) != 0) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -2;
    }
    uint64_t dma_bus = 0ULL;
    size_t dma_sz = 24576U;
    uint8_t *dma_va = (uint8_t *)xudf_alloc_dma_ex(drv_h, dma_sz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dma_bus);
    if (!dma_va) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -3;
    }
    mem_zero_v(dma_va, dma_sz);
    volatile uint8_t *qn = 0;
    if (vio_setup_q(&c, 0U, 16U, dma_bus, dma_bus + 0x400ULL, dma_bus + 0x800ULL, &qn) == 0U) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_free_dma(drv_h, dma_va, dma_sz);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -4;
    }
    vio_driver_ok(c.common_va);

    int prx_ch[2] = { 0, 0 };
    int prx_ok = 0;
    if (xudf_chan_create(prx_ch) == XUDF_OK &&
        xudf_proxy_register(drv_h, (uint8_t)XUDF_CLASS_DISPLAY, prx_ch[0], "vgpu0-r3") >= 0) {
        prx_ok = 1;
    }

    uint16_t av_i = 0U, lu = 0U;
    volatile uint32_t *req32 = (volatile uint32_t *)(dma_va + 0x1000U);
    volatile uint32_t *resp32 = (volatile uint32_t *)(dma_va + 0x1800U);
    uint32_t dw = 0, dh = 0;
    int gpu_ok = 1;

    /* 1. GET_DISPLAY_INFO */
    mem_zero_v(dma_va + 0x1000U, 256U);
    req32[0] = 0x0100U;
    if (vgpu_exec(qn, dma_va, dma_bus, &av_i, &lu, 24U, 24U + 16U * 24U) != 0 || resp32[0] != 0x1101U) {
        gpu_ok = 0;
    } else {
        dw = resp32[8]; dh = resp32[9];
    }
    /* 2. RESOURCE_CREATE_2D (res=1, fmt=2, 64x64) */
    if (gpu_ok) {
        mem_zero_v(dma_va + 0x1000U, 64U);
        req32[0] = 0x0101U; req32[6] = 1U; req32[7] = 2U; req32[8] = 64U; req32[9] = 64U;
        if (vgpu_exec(qn, dma_va, dma_bus, &av_i, &lu, 40U, 24U) != 0 || resp32[0] != 0x1100U) { gpu_ok = 0; }
    }
    /* 3. RESOURCE_ATTACH_BACKING (dma + 0x2000, 16384B) */
    if (gpu_ok) {
        for (uint32_t p = 0; p < 4096U; p++) { ((volatile uint32_t *)(dma_va + 0x2000U))[p] = 0xFF336699U; }
        mem_zero_v(dma_va + 0x1000U, 64U);
        req32[0] = 0x0106U; req32[6] = 1U; req32[7] = 1U;
        *(volatile uint64_t *)(dma_va + 0x1020U) = dma_bus + 0x2000ULL;
        req32[10] = 16384U;
        if (vgpu_exec(qn, dma_va, dma_bus, &av_i, &lu, 48U, 24U) != 0 || resp32[0] != 0x1100U) { gpu_ok = 0; }
    }
    /* 4. SET_SCANOUT */
    if (gpu_ok) {
        mem_zero_v(dma_va + 0x1000U, 64U);
        req32[0] = 0x0103U; req32[8] = 64U; req32[9] = 64U; req32[10] = 0U; req32[11] = 1U;
        if (vgpu_exec(qn, dma_va, dma_bus, &av_i, &lu, 48U, 24U) != 0 || resp32[0] != 0x1100U) { gpu_ok = 0; }
    }
    /* 5. TRANSFER_TO_HOST_2D + 6. RESOURCE_FLUSH */
    if (gpu_ok) {
        mem_zero_v(dma_va + 0x1000U, 64U);
        req32[0] = 0x0105U; req32[8] = 64U; req32[9] = 64U; req32[12] = 1U;
        if (vgpu_exec(qn, dma_va, dma_bus, &av_i, &lu, 56U, 24U) != 0 || resp32[0] != 0x1100U) { gpu_ok = 0; }
    }
    if (gpu_ok) {
        mem_zero_v(dma_va + 0x1000U, 64U);
        req32[0] = 0x0104U; req32[8] = 64U; req32[9] = 64U; req32[10] = 1U;
        if (vgpu_exec(qn, dma_va, dma_bus, &av_i, &lu, 48U, 24U) != 0 || resp32[0] != 0x1100U) { gpu_ok = 0; }
    }

    wr8(c.common_va, VIO_COMMON_STATUS, 0U);
    cpu_mb();
    (void)xudf_free_dma(drv_h, dma_va, dma_sz);
    (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
    if (prx_ch[0] > 0) { (void)xudf_handle_close(prx_ch[0]); }
    if (prx_ch[1] > 0) { (void)xudf_handle_close(prx_ch[1]); }

    if (!prx_ok || !gpu_ok || dw == 0U || dh == 0U) { return -5; }
    resp->val0 = dw;
    resp->val1 = dh;
    return 0;
}

static int run_virtio_touch(int32_t drv_h, const xu_drv_host_info_t *info, multi_drv_resp_t *resp) {
    vio_pci_caps_t c;
    if (vio_map_modern(drv_h, info, &c) != 0 || !c.dev_va) { return -1; }
    if (vio_begin(c.common_va, 0U) != 0) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -2;
    }
    uint64_t dma_bus = 0ULL;
    size_t dma_sz = 8192U;
    uint8_t *dma_va = (uint8_t *)xudf_alloc_dma_ex(drv_h, dma_sz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dma_bus);
    if (!dma_va) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -3;
    }
    mem_zero_v(dma_va, dma_sz);
    volatile uint8_t *qn = 0;
    if (vio_setup_q(&c, 0U, 8U, dma_bus, dma_bus + 0x400ULL, dma_bus + 0x800ULL, &qn) == 0U) {
        wr8(c.common_va, VIO_COMMON_STATUS, 0U);
        (void)xudf_free_dma(drv_h, dma_va, dma_sz);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
        return -4;
    }

    wr8(c.dev_va, 0U, 0x01U); wr8(c.dev_va, 1U, 0x00U); cpu_mb();
    uint8_t name_sz = rd8(c.dev_va, 2U);
    wr8(c.dev_va, 0U, 0x12U); wr8(c.dev_va, 1U, 0x00U); cpu_mb();
    uint8_t absx_sz = rd8(c.dev_va, 2U);
    uint32_t abs_xmax = (absx_sz >= 8U) ? rd32(c.dev_va, 12U) : 0U;
    wr8(c.dev_va, 0U, 0x12U); wr8(c.dev_va, 1U, 0x01U); cpu_mb();
    uint8_t absy_sz = rd8(c.dev_va, 2U);
    uint32_t abs_ymax = (absy_sz >= 8U) ? rd32(c.dev_va, 12U) : 0U;
    wr8(c.dev_va, 0U, 0U); wr8(c.dev_va, 1U, 0U);

    volatile virtq_desc_t *d = (volatile virtq_desc_t *)dma_va;
    volatile uint16_t *av = (volatile uint16_t *)(dma_va + 0x400U);
    for (uint16_t i = 0; i < 8U; i++) {
        d[i].addr = dma_bus + 0x1000ULL + (uint64_t)i * 8ULL;
        d[i].len = 8U; d[i].flags = VIRTQ_DESC_F_WRITE; d[i].next = 0U;
        av[2U + i] = i;
    }
    cpu_wmb();
    av[1] = 8U;
    vio_driver_ok(c.common_va);
    wr16(qn, 0U, 0U);

    int prx_ch[2] = { 0, 0 };
    int prx_ok = 0;
    if (xudf_chan_create(prx_ch) == XUDF_OK &&
        xudf_proxy_register(drv_h, (uint8_t)XUDF_CLASS_INPUT, prx_ch[0], "touch0-r3") >= 0) {
        prx_ok = 1;
    }

    wr8(c.common_va, VIO_COMMON_STATUS, 0U);
    cpu_mb();
    (void)xudf_free_dma(drv_h, dma_va, dma_sz);
    (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)c.mmio_va, (size_t)info->mmio_size);
    if (prx_ch[0] > 0) { (void)xudf_handle_close(prx_ch[0]); }
    if (prx_ch[1] > 0) { (void)xudf_handle_close(prx_ch[1]); }

    if (!prx_ok || name_sz == 0U || abs_xmax == 0U || abs_ymax == 0U) { return -5; }
    resp->val0 = abs_xmax;
    resp->val1 = abs_ymax;
    return 0;
}

typedef struct nvme_q {
    volatile uint8_t *sq, *cq, *sq_db, *cq_db;
    uint16_t tail, head, phase, cid;
} nvme_q_t;

static int nvme_cmd(nvme_q_t *q, uint32_t cdw0, uint32_t nsid, uint64_t prp1, uint32_t cdw10, uint32_t cdw11) {
    volatile uint32_t *s = (volatile uint32_t *)(q->sq + (uint32_t)q->tail * 64U);
    for (uint32_t i = 0; i < 16U; i++) { s[i] = 0U; }
    s[0] = cdw0 | ((uint32_t)q->cid << 16);
    s[1] = nsid;
    s[6] = (uint32_t)(prp1 & 0xFFFFFFFFULL);
    s[7] = (uint32_t)(prp1 >> 32);
    s[10] = cdw10;
    s[11] = cdw11;
    q->cid++;
    q->tail = (uint16_t)((q->tail + 1U) & 15U);
    cpu_wmb();
    wr32(q->sq_db, 0U, q->tail);
    volatile uint32_t *c = (volatile uint32_t *)(q->cq + (uint32_t)q->head * 16U);
    for (uint32_t sp = 0; sp < 5000000U; sp++) {
        cpu_rmb();
        uint32_t cs = c[3];
        if (((cs >> 16) & 1U) == q->phase) {
            uint16_t sc = (uint16_t)((cs >> 17) & 0xFFU);
            q->head = (uint16_t)((q->head + 1U) & 15U);
            if (q->head == 0U) { q->phase ^= 1U; }
            wr32(q->cq_db, 0U, q->head);
            return (sc == 0U) ? 0 : -1;
        }
    }
    return -2;
}

static int run_nvme(int32_t drv_h, const xu_drv_host_info_t *info, multi_drv_resp_t *resp) {
    volatile uint8_t *bar0 = (volatile uint8_t *)xudf_map_mmio(drv_h, info->mmio_base, (size_t)info->mmio_size, 0);
    if (!bar0) { return -1; }
    uint32_t cmd_reg = 0;
    if (xudf_pci_cfg_read32(drv_h, info->pci_bdf, 0x04U, &cmd_reg) != XUDF_OK ||
        xudf_pci_cfg_write32(drv_h, info->pci_bdf, 0x04U, (cmd_reg & 0xFFFFU) | 0x0406U) != XUDF_OK) {
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)bar0, (size_t)info->mmio_size);
        return -2;
    }
    uint64_t dma_bus = 0ULL;
    size_t dma_sz = 20480U;
    uint8_t *dma_va = (uint8_t *)xudf_alloc_dma_ex(drv_h, dma_sz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dma_bus);
    if (!dma_va) {
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)bar0, (size_t)info->mmio_size);
        return -3;
    }
    mem_zero_v(dma_va, dma_sz);

    uint64_t cap = rd64(bar0, 0x00U);
    uint32_t dstrd = (uint32_t)((cap >> 32) & 0xFU);
    uint32_t db_step = 4U << dstrd;
    wr32(bar0, 0x14U, 0U);
    for (uint32_t w = 0; w < 500000U && (rd32(bar0, 0x1CU) & 1U) != 0U; w++) {}
    if ((rd32(bar0, 0x1CU) & 1U) != 0U) {
        (void)xudf_free_dma(drv_h, dma_va, dma_sz);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)bar0, (size_t)info->mmio_size);
        return -4;
    }
    wr32(bar0, 0x24U, (15U << 16) | 15U);
    wr64(bar0, 0x28U, dma_bus);
    wr64(bar0, 0x30U, dma_bus + 0x1000ULL);
    wr32(bar0, 0x0CU, 0xFFFFFFFFU);
    wr32(bar0, 0x14U, (6U << 16) | (4U << 20) | 1U);
    for (uint32_t w = 0; w < 500000U && (rd32(bar0, 0x1CU) & 1U) == 0U; w++) {}

    nvme_q_t adm = { dma_va, dma_va + 0x1000U, bar0 + 0x1000U, bar0 + 0x1000U + db_step, 0U, 0U, 1U, 1U };
    nvme_q_t ioq = { dma_va + 0x2000U, dma_va + 0x3000U, bar0 + 0x1000U + 2U * db_step, bar0 + 0x1000U + 3U * db_step, 0U, 0U, 1U, 100U };

    int nvme_ok = 1;
    uint32_t ser0 = 0U;
    uint16_t sig = 0U;
    if ((rd32(bar0, 0x1CU) & 1U) == 0U ||
        nvme_cmd(&adm, 0x06U, 0U, dma_bus + 0x4000ULL, 1U, 0U) != 0) {
        nvme_ok = 0;
    } else {
        const uint8_t *id = dma_va + 0x4000U;
        if (id[4] != 'x' || id[5] != 'u' || id[6] != 'o' || id[7] != 's' || id[8] != '0') {
            nvme_ok = 0;
        }
        ser0 = *(const volatile uint32_t *)(dma_va + 0x4004U);
    }
    if (nvme_ok && (nvme_cmd(&adm, 0x05U, 0U, dma_bus + 0x3000ULL, (15U << 16) | 1U, 1U) != 0 ||
                    nvme_cmd(&adm, 0x01U, 0U, dma_bus + 0x2000ULL, (15U << 16) | 1U, (1U << 16) | 1U) != 0)) {
        nvme_ok = 0;
    }
    if (nvme_ok) {
        mem_zero_v(dma_va + 0x4000U, 4096U);
        if (nvme_cmd(&ioq, 0x02U, 1U, dma_bus + 0x4000ULL, 0U, 0U) != 0) {
            nvme_ok = 0;
        } else {
            sig = (uint16_t)dma_va[0x4000U + 510U] | ((uint16_t)dma_va[0x4000U + 511U] << 8);
        }
    }

    int prx_ch[2] = { 0, 0 };
    int prx_ok = 0;
    if (xudf_chan_create(prx_ch) == XUDF_OK &&
        xudf_proxy_register(drv_h, (uint8_t)XUDF_CLASS_STORAGE, prx_ch[0], "nvme0-r3") >= 0) {
        prx_ok = 1;
    }

    wr32(bar0, 0x14U, 0U);
    for (uint32_t w = 0; w < 500000U && (rd32(bar0, 0x1CU) & 1U) != 0U; w++) {}
    (void)xudf_free_dma(drv_h, dma_va, dma_sz);
    (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)bar0, (size_t)info->mmio_size);
    if (prx_ch[0] > 0) { (void)xudf_handle_close(prx_ch[0]); }
    if (prx_ch[1] > 0) { (void)xudf_handle_close(prx_ch[1]); }

    if (!prx_ok || !nvme_ok || sig != 0xAA55U) { return -5; }
    resp->val0 = (uint64_t)ser0;
    resp->val1 = (uint64_t)sig;
    return 0;
}

__attribute__((noreturn))
void _start(int32_t drv_h, int32_t srv_chan_h, uint64_t mode) {
    uint16_t cpl = read_cs_cpl();
    if (cpl != 3U || drv_h <= 0 || srv_chan_h <= 0) { xudf_exit(10); }

    xu_drv_host_info_t info;
    xu_drv_host_info_t bad_info;
    if (xudf_get_info(drv_h, &info) != XUDF_OK ||
        xudf_get_info((int32_t)info.host_id, &bad_info) != XUDF_ERR_BAD_HANDLE) {
        xudf_exit(11);
    }
    if (info.mmio_base == 0ULL || info.mmio_size < 4096ULL || info.pci_bdf == 0U) {
        xudf_exit(12);
    }
    uint32_t dummy_dw = 0;
    if (xudf_pci_cfg_read32(drv_h, info.pci_bdf ^ 0x100U, 0x00U, &dummy_dw) != XUDF_ERR_ACCESS_DENIED ||
        xudf_pci_cfg_write32(drv_h, info.pci_bdf, 0x10U, 0x12345678U) != XUDF_ERR_ACCESS_DENIED ||
        xudf_map_mmio(drv_h, info.mmio_base + info.mmio_size, 4096, 0) != (void *)0) {
        xudf_exit(13);
    }

    multi_drv_resp_t resp;
    mem_zero_v(&resp, sizeof(resp));
    resp.magic = MDRV_MAGIC_RESP;
    resp.cpl = (uint32_t)cpl;
    resp.mode = (uint32_t)mode;
    resp.status = -99;

    if (mode == MDRV_MODE_NET) { resp.status = run_virtio_net(drv_h, &info, &resp); }
    else if (mode == MDRV_MODE_BLK) { resp.status = run_virtio_blk(drv_h, srv_chan_h, &info, &resp); }
    else if (mode == MDRV_MODE_GPU) { resp.status = run_virtio_gpu(drv_h, &info, &resp); }
    else if (mode == MDRV_MODE_TOUCH) { resp.status = run_virtio_touch(drv_h, &info, &resp); }
    else if (mode == MDRV_MODE_NVME) { resp.status = run_nvme(drv_h, &info, &resp); }

    (void)xudf_chan_send_cap(srv_chan_h, MDRV_TAG_RESP, &resp, sizeof(resp), 0);
    xudf_exit(resp.status == 0 ? 0ULL : 20ULL);
}
