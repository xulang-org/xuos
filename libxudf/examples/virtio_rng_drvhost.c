#include "xudf.h"

#define RNG_IPC_MAGIC_READY 0x524E4733U /* "RNG3" */
#define RNG_IPC_TAG_READY   0x524E4752U /* "RNGR" */
#define RNG_IPC_TAG_REQ     0x524E4751U /* "RNGQ" */
#define RNG_IPC_TAG_RESP    0x524E4753U /* "RNGS" */

#define RNG_OP_GET_ENTROPY  1U
#define RNG_OP_CRASH_TEST   2U
#define RNG_OP_SHUTDOWN     3U

#define PCI_CAP_ID_VENDOR   0x09U
#define PCI_CAP_ID_MSIX     0x11U

#define VIRTIO_CAP_COMMON   1U
#define VIRTIO_CAP_NOTIFY   2U
#define VIRTIO_CAP_ISR      3U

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

#define VIRTQ_DESC_F_WRITE      2U
#define RNG_Q_MAX               16U
#define RNG_DMA_BYTES           8192U
#define KEY_IRQ                 0x1001ULL
#define KEY_CHAN                0x1002ULL

typedef struct __attribute__((packed)) virtq_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} virtq_desc_t;

typedef struct __attribute__((packed)) virtq_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[RNG_Q_MAX];
    uint16_t used_event;
} virtq_avail_t;

typedef struct __attribute__((packed)) virtq_used_elem {
    uint32_t id;
    uint32_t len;
} virtq_used_elem_t;

typedef struct __attribute__((packed)) virtq_used {
    uint16_t flags;
    uint16_t idx;
    virtq_used_elem_t ring[RNG_Q_MAX];
    uint16_t avail_event;
} virtq_used_t;

typedef struct __attribute__((packed)) rng_ipc_ready {
    uint32_t magic;
    uint32_t cpl;
    uint32_t pci_bdf;
    uint16_t irq_vec;
    uint16_t q_size;
    uint64_t bar_phys;
    uint64_t dma_bus;
} rng_ipc_ready_t;

typedef struct __attribute__((packed)) rng_ipc_req {
    uint32_t op;
    uint32_t req_len;
    uint64_t seq;
} rng_ipc_req_t;

typedef struct __attribute__((packed)) rng_ipc_resp {
    int32_t status;
    uint32_t got_len;
    uint64_t irq_seq;
    uint8_t data[64];
} rng_ipc_resp_t;

_Static_assert(sizeof(virtq_desc_t) == 16, "virtq_desc size mismatch");
_Static_assert(sizeof(virtq_used_elem_t) == 8, "virtq_used_elem size mismatch");
_Static_assert(sizeof(rng_ipc_ready_t) == 32, "rng_ipc_ready size mismatch");
_Static_assert(sizeof(rng_ipc_req_t) == 16, "rng_ipc_req size mismatch");
_Static_assert(sizeof(rng_ipc_resp_t) == 80, "rng_ipc_resp size mismatch");

static inline uint16_t read_cs_cpl(void) {
    uint16_t cs = 0;
    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    return (uint16_t)(cs & 3U);
}

static inline void cpu_mb(void) {
    __asm__ volatile("mfence" ::: "memory");
}

static inline void cpu_rmb(void) {
    __asm__ volatile("lfence" ::: "memory");
}

static inline void cpu_wmb(void) {
    __asm__ volatile("sfence" ::: "memory");
}

static inline uint8_t mmio_rd8(volatile uint8_t *base, uint32_t off) {
    return *(volatile uint8_t *)(base + off);
}

static inline void mmio_wr8(volatile uint8_t *base, uint32_t off, uint8_t val) {
    *(volatile uint8_t *)(base + off) = val;
}

static inline uint16_t mmio_rd16(volatile uint8_t *base, uint32_t off) {
    return *(volatile uint16_t *)(base + off);
}

static inline void mmio_wr16(volatile uint8_t *base, uint32_t off, uint16_t val) {
    *(volatile uint16_t *)(base + off) = val;
}

static inline uint32_t mmio_rd32(volatile uint8_t *base, uint32_t off) {
    return *(volatile uint32_t *)(base + off);
}

static inline void mmio_wr32(volatile uint8_t *base, uint32_t off, uint32_t val) {
    *(volatile uint32_t *)(base + off) = val;
}

static int32_t pci_rd_u8(int32_t drv_h, uint32_t bdf, uint16_t off, uint8_t *out) {
    uint32_t dw = 0;
    int32_t rc = xudf_pci_cfg_read32(drv_h, bdf, (uint16_t)(off & 0xFFFCU), &dw);
    if (rc != XUDF_OK) {
        return rc;
    }
    *out = (uint8_t)((dw >> ((off & 3U) * 8U)) & 0xFFU);
    return XUDF_OK;
}

static int32_t pci_rd_u16(int32_t drv_h, uint32_t bdf, uint16_t off, uint16_t *out) {
    uint32_t dw = 0;
    int32_t rc = xudf_pci_cfg_read32(drv_h, bdf, (uint16_t)(off & 0xFFFCU), &dw);
    if (rc != XUDF_OK) {
        return rc;
    }
    *out = (uint16_t)((dw >> ((off & 2U) * 8U)) & 0xFFFFU);
    return XUDF_OK;
}

static uint64_t pci_read_mmio_bar_pa(int32_t drv_h, uint32_t bdf, uint8_t bar_idx) {
    if (bar_idx >= 6U) {
        return 0ULL;
    }
    uint32_t lo = 0;
    if (xudf_pci_cfg_read32(drv_h, bdf, (uint16_t)(0x10U + (uint16_t)bar_idx * 4U), &lo) != XUDF_OK) {
        return 0ULL;
    }
    if ((lo & 1U) != 0U) {
        return 0ULL;
    }
    uint64_t pa = (uint64_t)(lo & 0xFFFFFFF0U);
    if ((lo & 6U) == 4U && bar_idx < 5U) {
        uint32_t hi = 0;
        if (xudf_pci_cfg_read32(drv_h, bdf, (uint16_t)(0x10U + (uint16_t)(bar_idx + 1U) * 4U), &hi) == XUDF_OK) {
            pa |= ((uint64_t)hi << 32);
        }
    }
    return pa;
}

__attribute__((noreturn))
void _start(int32_t drv_h, int32_t srv_chan_h, uint64_t init_mode) {
    (void)init_mode;
    uint16_t cpl = read_cs_cpl();
    if (cpl != 3U || drv_h <= 0 || srv_chan_h <= 0) {
        xudf_exit(10);
    }

    /* 1. Capability handle enforcement & bounded DriverHost metadata */
    xu_drv_host_info_t info;
    xu_drv_host_info_t bad_info;
    if (xudf_get_info(drv_h, &info) != XUDF_OK) {
        xudf_exit(11);
    }
    if (xudf_get_info((int32_t)info.host_id, &bad_info) != XUDF_ERR_BAD_HANDLE) {
        xudf_exit(12);
    }
    if (info.mmio_base == 0ULL || info.mmio_size < 4096ULL || info.pci_bdf == 0U || info.irq_vec == 0U) {
        xudf_exit(13);
    }

    /* 2. BDF-scoped PCI config verification + BAR write denial + OOB MMIO denial */
    uint32_t id_reg = 0;
    uint32_t dummy_dw = 0;
    if (xudf_pci_cfg_read32(drv_h, info.pci_bdf, 0x00U, &id_reg) != XUDF_OK ||
        (id_reg & 0xFFFFU) != 0x1AF4U ||
        xudf_pci_cfg_read32(drv_h, info.pci_bdf ^ 0x100U, 0x00U, &dummy_dw) != XUDF_ERR_ACCESS_DENIED ||
        xudf_pci_cfg_write32(drv_h, info.pci_bdf, 0x10U, 0x12345678U) != XUDF_ERR_ACCESS_DENIED ||
        xudf_pci_cfg_write32(drv_h, info.pci_bdf, 0x20U, 0x12345678U) != XUDF_ERR_ACCESS_DENIED ||
        xudf_map_mmio(drv_h, info.mmio_base + info.mmio_size, 4096, 0) != (void *)0) {
        xudf_exit(14);
    }

    /* 3. Walk real PCI capability list to discover VirtIO-Modern BAR & verify MSI-X isolation */
    uint16_t pci_sts = 0;
    uint8_t cap_off = 0;
    if (pci_rd_u16(drv_h, info.pci_bdf, 0x06U, &pci_sts) != XUDF_OK ||
        (pci_sts & 0x0010U) == 0U ||
        pci_rd_u8(drv_h, info.pci_bdf, 0x34U, &cap_off) != XUDF_OK) {
        xudf_exit(15);
    }
    cap_off &= 0xFCU;

    uint64_t common_pa = 0ULL;
    uint64_t notify_pa = 0ULL;
    uint64_t isr_pa = 0ULL;
    uint32_t notify_mult = 0U;
    uint64_t msix_bar_pa = 0ULL;
    int msix_enabled = 0;

    for (uint32_t steps = 0; cap_off >= 0x40U && steps < 48U; steps++) {
        uint32_t d0 = 0;
        if (xudf_pci_cfg_read32(drv_h, info.pci_bdf, cap_off, &d0) != XUDF_OK) {
            break;
        }
        uint8_t cap_id = (uint8_t)(d0 & 0xFFU);
        uint8_t next_off = (uint8_t)((d0 >> 8) & 0xFCU);

        if (cap_id == PCI_CAP_ID_MSIX) {
            uint16_t msg_ctrl = (uint16_t)((d0 >> 16) & 0xFFFFU);
            uint32_t tbl = 0;
            if (xudf_pci_cfg_read32(drv_h, info.pci_bdf, (uint16_t)(cap_off + 4U), &tbl) == XUDF_OK) {
                msix_enabled = ((msg_ctrl & 0x8000U) != 0U) ? 1 : 0;
                uint8_t bir = (uint8_t)(tbl & 7U);
                msix_bar_pa = pci_read_mmio_bar_pa(drv_h, info.pci_bdf, bir);
            }
        } else if (cap_id == PCI_CAP_ID_VENDOR) {
            uint8_t cfg_type = (uint8_t)((d0 >> 24) & 0xFFU);
            uint32_t d1 = 0, cap_bar_off = 0;
            if (xudf_pci_cfg_read32(drv_h, info.pci_bdf, (uint16_t)(cap_off + 4U), &d1) == XUDF_OK &&
                xudf_pci_cfg_read32(drv_h, info.pci_bdf, (uint16_t)(cap_off + 8U), &cap_bar_off) == XUDF_OK) {
                uint8_t bar_idx = (uint8_t)(d1 & 0xFFU);
                uint64_t bar_pa = pci_read_mmio_bar_pa(drv_h, info.pci_bdf, bar_idx);
                if (bar_pa != 0ULL) {
                    uint64_t pa = bar_pa + (uint64_t)cap_bar_off;
                    if (cfg_type == VIRTIO_CAP_COMMON && common_pa == 0ULL) {
                        common_pa = pa;
                    } else if (cfg_type == VIRTIO_CAP_NOTIFY && notify_pa == 0ULL) {
                        notify_pa = pa;
                        (void)xudf_pci_cfg_read32(drv_h, info.pci_bdf, (uint16_t)(cap_off + 16U), &notify_mult);
                    } else if (cfg_type == VIRTIO_CAP_ISR && isr_pa == 0ULL) {
                        isr_pa = pa;
                    }
                }
            }
        }
        if (next_off == cap_off) {
            break;
        }
        cap_off = next_off;
    }

    uint64_t mmio_end = info.mmio_base + info.mmio_size;
    if (!msix_enabled || common_pa < info.mmio_base || common_pa + 64ULL > mmio_end ||
        notify_pa < info.mmio_base || notify_pa + 4ULL > mmio_end || notify_mult == 0U) {
        xudf_exit(16);
    }
    if (msix_bar_pa != 0ULL && (msix_bar_pa < info.mmio_base || msix_bar_pa >= mmio_end)) {
        if (xudf_map_mmio(drv_h, msix_bar_pa, 4096, 0) != (void *)0) {
            xudf_exit(17);
        }
    }

    /* 4. Map bounded VirtIO Modern BAR into Ring-3 UC MMIO */
    volatile uint8_t *mmio_va = (volatile uint8_t *)xudf_map_mmio(drv_h, info.mmio_base, (size_t)info.mmio_size, 0);
    if (mmio_va == (volatile uint8_t *)0) {
        xudf_exit(18);
    }
    volatile uint8_t *common_va = mmio_va + (common_pa - info.mmio_base);
    volatile uint8_t *notify_base_va = mmio_va + (notify_pa - info.mmio_base);
    (void)isr_pa;

    /* 5. Enable PCI Memory Space + Bus Master via scoped PCI config write */
    uint32_t cmd_reg = 0;
    if (xudf_pci_cfg_read32(drv_h, info.pci_bdf, 0x04U, &cmd_reg) != XUDF_OK ||
        xudf_pci_cfg_write32(drv_h, info.pci_bdf, 0x04U, (cmd_reg & 0xFFFFU) | 0x0006U) != XUDF_OK) {
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
        xudf_exit(19);
    }

    /* 6. Allocate capability-gated direct PCI bus-master DMA buffer (rings + entropy page) */
    uint64_t dma_bus = 0ULL;
    uint8_t *dma_va = (uint8_t *)xudf_alloc_dma_ex(drv_h, RNG_DMA_BYTES, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dma_bus);
    if (dma_va == (uint8_t *)0 || dma_bus == 0ULL) {
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
        xudf_exit(20);
    }

    /* 7. Full VirtIO 1.0 Modern initialization from Ring 3 */
    mmio_wr8(common_va, VIO_COMMON_STATUS, 0U);
    cpu_mb();
    for (uint32_t w = 0; w < 100000U; w++) {
        if (mmio_rd8(common_va, VIO_COMMON_STATUS) == 0U) {
            break;
        }
    }
    mmio_wr8(common_va, VIO_COMMON_STATUS, VIO_STATUS_ACK);
    mmio_wr8(common_va, VIO_COMMON_STATUS, (uint8_t)(VIO_STATUS_ACK | VIO_STATUS_DRIVER));

    mmio_wr32(common_va, VIO_COMMON_DEV_FEAT_SEL, 0U);
    (void)mmio_rd32(common_va, VIO_COMMON_DEV_FEAT);
    mmio_wr32(common_va, VIO_COMMON_DRV_FEAT_SEL, 0U);
    mmio_wr32(common_va, VIO_COMMON_DRV_FEAT, 0U);

    mmio_wr32(common_va, VIO_COMMON_DEV_FEAT_SEL, 1U);
    uint32_t feat_hi = mmio_rd32(common_va, VIO_COMMON_DEV_FEAT);
    if ((feat_hi & 1U) == 0U) {
        (void)xudf_free_dma(drv_h, dma_va, RNG_DMA_BYTES);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
        xudf_exit(21);
    }
    mmio_wr32(common_va, VIO_COMMON_DRV_FEAT_SEL, 1U);
    mmio_wr32(common_va, VIO_COMMON_DRV_FEAT, 1U);

    uint8_t st_fok = (uint8_t)(VIO_STATUS_ACK | VIO_STATUS_DRIVER | VIO_STATUS_FEATURES_OK);
    mmio_wr8(common_va, VIO_COMMON_STATUS, st_fok);
    if ((mmio_rd8(common_va, VIO_COMMON_STATUS) & VIO_STATUS_FEATURES_OK) == 0U) {
        (void)xudf_free_dma(drv_h, dma_va, RNG_DMA_BYTES);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
        xudf_exit(22);
    }

    mmio_wr16(common_va, VIO_COMMON_MSIX_VEC, 0xFFFFU);
    mmio_wr16(common_va, VIO_COMMON_Q_SELECT, 0U);
    uint16_t qmax = mmio_rd16(common_va, VIO_COMMON_Q_SIZE);
    uint16_t q_sz = (qmax > RNG_Q_MAX) ? (uint16_t)RNG_Q_MAX : qmax;
    if (q_sz == 0U || (q_sz & (uint16_t)(q_sz - 1U)) != 0U) {
        (void)xudf_free_dma(drv_h, dma_va, RNG_DMA_BYTES);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
        xudf_exit(23);
    }
    mmio_wr16(common_va, VIO_COMMON_Q_SIZE, q_sz);
    mmio_wr16(common_va, VIO_COMMON_Q_MSIX, 0U);
    cpu_mb();
    if (mmio_rd16(common_va, VIO_COMMON_Q_MSIX) != 0U) {
        (void)xudf_free_dma(drv_h, dma_va, RNG_DMA_BYTES);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
        xudf_exit(24);
    }

    uint64_t desc_bus = dma_bus;
    uint64_t avail_bus = dma_bus + 512ULL;
    uint64_t used_bus = dma_bus + 1024ULL;
    uint64_t buf_bus = dma_bus + 4096ULL;

    volatile virtq_desc_t *desc = (volatile virtq_desc_t *)(dma_va + 0);
    volatile virtq_avail_t *avail = (volatile virtq_avail_t *)(dma_va + 512);
    volatile virtq_used_t *used = (volatile virtq_used_t *)(dma_va + 1024);

    mmio_wr32(common_va, VIO_COMMON_Q_DESC_LO, (uint32_t)(desc_bus & 0xFFFFFFFFULL));
    mmio_wr32(common_va, VIO_COMMON_Q_DESC_HI, (uint32_t)(desc_bus >> 32));
    mmio_wr32(common_va, VIO_COMMON_Q_AVAIL_LO, (uint32_t)(avail_bus & 0xFFFFFFFFULL));
    mmio_wr32(common_va, VIO_COMMON_Q_AVAIL_HI, (uint32_t)(avail_bus >> 32));
    mmio_wr32(common_va, VIO_COMMON_Q_USED_LO, (uint32_t)(used_bus & 0xFFFFFFFFULL));
    mmio_wr32(common_va, VIO_COMMON_Q_USED_HI, (uint32_t)(used_bus >> 32));

    uint16_t q_notify_off = mmio_rd16(common_va, VIO_COMMON_Q_NOTIFY_OFF);
    volatile uint16_t *notify_doorbell = (volatile uint16_t *)(notify_base_va + (uint64_t)q_notify_off * (uint64_t)notify_mult);
    mmio_wr16(common_va, VIO_COMMON_Q_ENABLE, 1U);
    mmio_wr8(common_va, VIO_COMMON_STATUS, (uint8_t)(st_fok | VIO_STATUS_DRIVER_OK));
    cpu_mb();

    /* 8. Bind WaitSet (IRQ + IPC channel) & register UserClassProxy before signaling readiness */
    int32_t ws_h = xudf_waitset_create();
    if (ws_h <= 0 ||
        xudf_irq_bind(drv_h, ws_h, info.irq_vec, KEY_IRQ) != XUDF_OK ||
        xudf_waitset_bind(ws_h, srv_chan_h, XUDF_SIG_READABLE | XUDF_SIG_PEER_CLOSED, KEY_CHAN) != XUDF_OK ||
        xudf_proxy_register(drv_h, XUDF_CLASS_CRYPTO_RNG, srv_chan_h, "hwrng0-r3") < 0 ||
        xudf_heartbeat(drv_h) != XUDF_OK) {
        if (ws_h > 0) {
            (void)xudf_handle_close(ws_h);
        }
        (void)xudf_free_dma(drv_h, dma_va, RNG_DMA_BYTES);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
        xudf_exit(25);
    }

    rng_ipc_ready_t rdy;
    rdy.magic = RNG_IPC_MAGIC_READY;
    rdy.cpl = (uint32_t)cpl;
    rdy.pci_bdf = info.pci_bdf;
    rdy.irq_vec = info.irq_vec;
    rdy.q_size = q_sz;
    rdy.bar_phys = info.mmio_base;
    rdy.dma_bus = dma_bus;
    if (xudf_chan_send_cap(srv_chan_h, RNG_IPC_TAG_READY, &rdy, sizeof(rdy), 0) != XUDF_OK) {
        (void)xudf_handle_close(ws_h);
        (void)xudf_free_dma(drv_h, dma_va, RNG_DMA_BYTES);
        (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
        xudf_exit(26);
    }

    /* 9. Event-driven Ring-3 service loop over WaitSet (Channel + Real MSI-X IRQ) */
    uint16_t avail_idx = 0U;
    uint16_t last_used = 0U;
    int running = 1;
    uint64_t exit_code = 0ULL;

    while (running) {
        xu_wait_event_t evs[4];
        int32_t nev = xudf_waitset_poll(ws_h, evs, 4, 2000000000ULL);
        if (nev < 0) {
            exit_code = 27ULL;
            break;
        }
        if (nev == 0) {
            continue;
        }

        for (int32_t ei = 0; ei < nev && running; ei++) {
            if (evs[ei].key != KEY_CHAN) {
                continue;
            }
            while (running) {
                rng_ipc_req_t req;
                uint32_t rtag = 0U;
                size_t rlen = 0U;
                int32_t rx_rc = xudf_chan_recv_cap(srv_chan_h, &req, sizeof(req), &rtag, &rlen, (int32_t *)0);
                if (rx_rc == XUDF_ERR_WOULD_BLOCK || rx_rc == XUDF_ERR_PEER_CLOSED) {
                    if ((evs[ei].signals & XUDF_SIG_PEER_CLOSED) != 0U || rx_rc == XUDF_ERR_PEER_CLOSED) {
                        running = 0;
                    }
                    break;
                }
                if (rx_rc != XUDF_OK || rlen < sizeof(req) || rtag != RNG_IPC_TAG_REQ) {
                    exit_code = 28ULL;
                    running = 0;
                    break;
                }

                if (req.op == RNG_OP_SHUTDOWN) {
                    running = 0;
                    break;
                }

                if (req.op == RNG_OP_CRASH_TEST) {
                    /* Deliberate invalid Ring-3 write to verify hardware quiesce & kernel containment */
                    *(volatile uint64_t *)(uintptr_t)0x1000ULL = 0xDEAD52ULL;
                    running = 0;
                    break;
                }

                if (req.op == RNG_OP_GET_ENTROPY) {
                    uint32_t want = req.req_len;
                    if (want == 0U || want > 64U) {
                        want = 64U;
                    }

                    rng_ipc_resp_t resp;
                    for (size_t k = 0; k < sizeof(resp); k++) {
                        ((uint8_t *)&resp)[k] = 0U;
                    }
                    resp.status = XUDF_OK;

                    desc[0].addr = buf_bus;
                    desc[0].len = want;
                    desc[0].flags = VIRTQ_DESC_F_WRITE;
                    desc[0].next = 0U;

                    uint16_t slot = (uint16_t)(avail_idx & (uint16_t)(q_sz - 1U));
                    avail->ring[slot] = 0U;
                    cpu_wmb();
                    avail_idx = (uint16_t)(avail_idx + 1U);
                    avail->idx = avail_idx;
                    cpu_mb();
                    *notify_doorbell = 0U;

                    int got_irq = 0;
                    for (int tries = 0; tries < 4; tries++) {
                        xu_wait_event_t iev;
                        int32_t in = xudf_waitset_poll(ws_h, &iev, 1, 1000000000ULL);
                        if (in > 0 && iev.key == KEY_IRQ && (iev.signals & XUDF_SIG_IRQ) != 0U) {
                            got_irq = 1;
                            break;
                        }
                    }

                    cpu_rmb();
                    uint16_t cur_used = used->idx;
                    if (!got_irq || cur_used == last_used) {
                        resp.status = XUDF_ERR_WOULD_BLOCK;
                    } else {
                        uint16_t u_slot = (uint16_t)(last_used & (uint16_t)(q_sz - 1U));
                        uint32_t u_len = used->ring[u_slot].len;
                        if (u_len > want) {
                            u_len = want;
                        }
                        last_used = cur_used;

                        uint64_t irq_seq = 0ULL;
                        int32_t ack_rc = xudf_irq_ack(drv_h, info.irq_vec, &irq_seq);
                        int32_t sync_rc = (u_len > 0U)
                            ? xudf_dma_sync(drv_h, buf_bus, resp.data, (size_t)u_len, XUDF_DMA_SYNC_FROM_DEVICE)
                            : XUDF_ERR_INVALID_ARG;
                        if (ack_rc != XUDF_OK || sync_rc != XUDF_OK) {
                            resp.status = (ack_rc != XUDF_OK) ? ack_rc : sync_rc;
                        } else {
                            resp.got_len = u_len;
                            resp.irq_seq = irq_seq;
                            (void)xudf_heartbeat(drv_h);
                        }
                    }

                    if (xudf_chan_send_cap(srv_chan_h, RNG_IPC_TAG_RESP, &resp, sizeof(resp), 0) != XUDF_OK) {
                        exit_code = 29ULL;
                        running = 0;
                        break;
                    }
                }
            }
        }
    }

    mmio_wr8(common_va, VIO_COMMON_STATUS, 0U);
    cpu_mb();
    (void)xudf_handle_close(ws_h);
    (void)xudf_free_dma(drv_h, dma_va, RNG_DMA_BYTES);
    (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio_va, (size_t)info.mmio_size);
    (void)xudf_handle_close(srv_chan_h);
    (void)xudf_handle_close(drv_h);
    xudf_exit(exit_code);
}
