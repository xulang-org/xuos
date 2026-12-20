#include "xudf.h"

static uint16_t read_cs_cpl(void) {
    uint16_t cs = 0;
    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    return (uint16_t)(cs & 3U);
}

static size_t c_strlen(const char *s) {
    size_t n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static void log_lit(const char *s) {
    xudf_log(0, s, c_strlen(s));
}

__attribute__((noreturn))
void _start(int32_t drv_h, uint64_t expected_vid_did, uint64_t expected_bar_pa) {
    int cpl_ok = (read_cs_cpl() == 3U);
    if (!cpl_ok) {
        xudf_exit(10);
    }

    /* 1. Raw integer host_id must be rejected by capability HandleTable */
    xu_drv_host_info_t bad_info;
    int32_t raw_rc = xudf_get_info(1, &bad_info);
    int raw_deny_ok = (raw_rc == XUDF_ERR_BAD_HANDLE);
    if (!raw_deny_ok) {
        xudf_exit(11);
    }

    /* 2. Valid capability handle metadata check */
    xu_drv_host_info_t info;
    if (xudf_get_info(drv_h, &info) != XUDF_OK) {
        xudf_exit(12);
    }
    if (info.mmio_base != expected_bar_pa || info.mmio_size < 4096ULL || info.pci_bdf == 0U) {
        xudf_exit(13);
    }

    /* 3. Borrowed UC MMIO map + volatile BAR read from CPL=3 + safe unmap */
    void *oob_va = xudf_map_mmio(drv_h, info.mmio_base + 4096ULL, 4096, 0);
    void *mmio_va = xudf_map_mmio(drv_h, info.mmio_base, 4096, 0);
    int mmio_ok = 0;
    if (oob_va == (void *)0 && mmio_va != (void *)0) {
        volatile uint32_t *bar32 = (volatile uint32_t *)mmio_va;
        uint32_t bar_sample = *bar32;
        (void)bar_sample;
        if (xudf_unmap_mmio(drv_h, mmio_va, 4096) == XUDF_OK) {
            mmio_ok = 1;
        }
    }
    if (!mmio_ok) {
        xudf_exit(14);
    }

    /* 4. Per-host IOMMU domain DMA allocation & bounce-buffer permission checks */
    uint64_t iova_rw = 0;
    uint8_t *dma_rw = (uint8_t *)xudf_alloc_dma(drv_h, 8192, &iova_rw);
    uint64_t iova_ro = 0;
    void *dma_ro = xudf_alloc_dma_ex(drv_h, 4096, XUDF_DMA_RO, &iova_ro);
    int iommu_dma_ok = 0;
    int bounce_ok = 0;
    if (dma_rw != (uint8_t *)0 && iova_rw >= 0x10000000ULL &&
        dma_ro != (void *)0 && iova_ro >= 0x10000000ULL && iova_ro != iova_rw) {
        uint8_t tx_buf[64];
        uint8_t rx_buf[64];
        for (size_t i = 0; i < 64; i++) {
            tx_buf[i] = (uint8_t)((i * 11U + 0x3CU) & 0xFFU);
            rx_buf[i] = 0U;
            dma_rw[i] = 0U;
        }
        int32_t rc_to = xudf_dma_sync(drv_h, iova_rw, tx_buf, 64, XUDF_DMA_SYNC_TO_DEVICE);
        int32_t rc_from = xudf_dma_sync(drv_h, iova_rw, rx_buf, 64, XUDF_DMA_SYNC_FROM_DEVICE);
        int32_t rc_oob = xudf_dma_sync(drv_h, iova_rw + 8192ULL, tx_buf, 64, XUDF_DMA_SYNC_TO_DEVICE);

        int match = (rc_to == XUDF_OK && rc_from == XUDF_OK && rc_oob == XUDF_ERR_BAD_ADDRESS);
        for (size_t i = 0; i < 64 && match; i++) {
            if (rx_buf[i] != tx_buf[i] || dma_rw[i] != tx_buf[i]) {
                match = 0;
            }
        }

        int32_t ro_to = xudf_dma_sync(drv_h, iova_ro, tx_buf, 64, XUDF_DMA_SYNC_TO_DEVICE);
        int32_t ro_from_deny = xudf_dma_sync(drv_h, iova_ro, rx_buf, 64, XUDF_DMA_SYNC_FROM_DEVICE);
        if (ro_to == XUDF_OK && ro_from_deny == XUDF_ERR_ACCESS_DENIED &&
            xudf_free_dma(drv_h, dma_rw, 8192) == XUDF_OK &&
            xudf_free_dma(drv_h, dma_ro, 4096) == XUDF_OK) {
            iommu_dma_ok = 1;
            bounce_ok = match;
        }
    }
    if (!iommu_dma_ok || !bounce_ok) {
        xudf_exit(15);
    }

    /* 5. BDF-scoped PCI configuration space & protected BAR write denial */
    uint32_t id_reg = 0;
    uint32_t dummy = 0;
    int pci_ok = 0;
    if (xudf_pci_cfg_read32(drv_h, info.pci_bdf, 0x00, &id_reg) == XUDF_OK &&
        (uint64_t)id_reg == expected_vid_did &&
        xudf_pci_cfg_read32(drv_h, info.pci_bdf ^ 0x100U, 0x00, &dummy) == XUDF_ERR_ACCESS_DENIED &&
        xudf_pci_cfg_write32(drv_h, info.pci_bdf, 0x10, 0x12345678U) == XUDF_ERR_ACCESS_DENIED) {
        pci_ok = 1;
    }
    if (!pci_ok) {
        xudf_exit(16);
    }

    /* 6. Monotonic attenuation + XuChannel transfer (move semantics) + close revocation */
    int atten_ipc_ok = 0;
    int32_t att_h = xudf_handle_dup(drv_h, (uint8_t)(XUDF_RIGHT_READ | XUDF_RIGHT_TRANSFER));
    int32_t ch[2] = { 0, 0 };
    if (att_h > 0 && xudf_chan_create(ch) == XUDF_OK) {
        xu_drv_host_info_t att_info;
        int pre_ok = (xudf_get_info(att_h, &att_info) == XUDF_OK) &&
                     (xudf_heartbeat(att_h) == XUDF_ERR_ACCESS_DENIED) &&
                     (xudf_map_mmio(att_h, info.mmio_base, 4096, 0) == (void *)0);
        const char msg[] = "cap-xfer";
        if (pre_ok && xudf_chan_send_cap(ch[0], 0x44525631U, msg, 8, att_h) == XUDF_OK) {
            /* Sender's att_h must be invalidated atomically by transfer move semantics */
            int moved_invalid = (xudf_get_info(att_h, &att_info) == XUDF_ERR_BAD_HANDLE);
            char rx_msg[16];
            uint32_t rx_tag = 0;
            size_t rx_len = 0;
            int32_t rx_h = 0;
            if (moved_invalid &&
                xudf_chan_recv_cap(ch[1], rx_msg, sizeof(rx_msg), &rx_tag, &rx_len, &rx_h) == XUDF_OK &&
                rx_h > 0 && rx_tag == 0x44525631U && rx_len == 8) {
                int rx_ok = (xudf_get_info(rx_h, &att_info) == XUDF_OK) &&
                            (xudf_heartbeat(rx_h) == XUDF_ERR_ACCESS_DENIED);
                int closed_ok = (xudf_handle_close(rx_h) == XUDF_OK) &&
                                (xudf_get_info(rx_h, &att_info) == XUDF_ERR_BAD_HANDLE);
                if (rx_ok && closed_ok) {
                    atten_ipc_ok = 1;
                }
            }
        }
    }
    if (!atten_ipc_ok) {
        xudf_exit(17);
    }

    /* 7. Scoped IRQ WaitSet binding, wrong-vec denial, heartbeat & proxy registration */
    int irq_bind_ok = 0;
    int32_t ws_h = xudf_waitset_create();
    if (ws_h > 0 &&
        xudf_irq_bind(drv_h, ws_h, info.irq_vec, 0x55AAULL) == XUDF_OK &&
        xudf_irq_bind(drv_h, ws_h, (uint16_t)(info.irq_vec + 1U), 0x55ABULL) == XUDF_ERR_ACCESS_DENIED &&
        xudf_heartbeat(drv_h) == XUDF_OK &&
        xudf_proxy_register(drv_h, 2U, ch[0], "c-ring3-drv") >= 0) {
        irq_bind_ok = 1;
    }

    if (ws_h > 0) {
        (void)xudf_handle_close(ws_h);
    }
    if (ch[0] > 0) {
        (void)xudf_handle_close(ch[0]);
    }
    if (ch[1] > 0) {
        (void)xudf_handle_close(ch[1]);
    }

    if (!irq_bind_ok) {
        xudf_exit(18);
    }

    log_lit("[LIBXUDF-RING3] cpl=3 raw_deny=OK mmio=OK iommu_dma=OK bounce=OK pci=OK atten_ipc=OK irq_bind=OK\n");
    xudf_exit(0);
}
