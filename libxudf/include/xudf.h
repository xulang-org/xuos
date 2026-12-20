#ifndef XUDF_H
#define XUDF_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* XuCore Native Syscall Numbers used by freestanding Ring-3 DriverHosts */
#define XU_SYS_EXIT           0x03000000ULL
#define XU_SYS_DEBUG_WRITE    0x03000003ULL
#define XU_SYS_HANDLE_DUP     0x03000010ULL
#define XU_SYS_HANDLE_CLOSE   0x03000011ULL
#define XU_SYS_CHAN_CREATE    0x03000030ULL
#define XU_SYS_CHAN_SEND      0x03000031ULL
#define XU_SYS_CHAN_RECV      0x03000032ULL
#define XU_SYS_WAITSET_CREATE 0x03000040ULL
#define XU_SYS_WAITSET_BIND   0x03000041ULL
#define XU_SYS_WAITSET_POLL   0x03000042ULL
#define XU_SYS_WAITSET_WAIT   0x03000043ULL

/* WaitSet Signal Masks (matches xkernel/waitset.xu) */
#define XUDF_SIG_READABLE     1U
#define XUDF_SIG_WRITABLE     2U
#define XUDF_SIG_PEER_CLOSED  4U
#define XUDF_SIG_IRQ          8U

/* Driver Class Constants (matches drivers/mod.xu) */
#define XUDF_CLASS_STORAGE    2U
#define XUDF_CLASS_DISPLAY    3U
#define XUDF_CLASS_INPUT      4U
#define XUDF_CLASS_NET        5U
#define XUDF_CLASS_AUDIO      6U
#define XUDF_CLASS_CRYPTO_RNG 7U

#define XU_SYS_DRV_MAP_MMIO   0x030000A0ULL
#define XU_SYS_DRV_ALLOC_DMA  0x030000A1ULL
#define XU_SYS_DRV_PCI_CFG    0x030000A2ULL
#define XU_SYS_DRV_IRQ_ACK    0x030000A3ULL
#define XU_SYS_DRV_HEARTBEAT  0x030000A4ULL
#define XU_SYS_DRV_INFO       0x030000A5ULL
#define XU_SYS_DRV_FREE_DMA   0x030000A6ULL
#define XU_SYS_DRV_DMA_SYNC   0x030000A7ULL
#define XU_SYS_DRV_UNMAP_MMIO 0x030000A8ULL
#define XU_SYS_DRV_PROXY_REG  0x030000A9ULL
#define XU_SYS_DRV_IRQ_BIND   0x030000AAULL

/* Capability Rights (matches xkernel/handle.xu) */
#define XUDF_RIGHT_READ       1U
#define XUDF_RIGHT_WRITE      2U
#define XUDF_RIGHT_TRANSFER   4U
#define XUDF_RIGHT_WAIT       8U
#define XUDF_RIGHT_MAP        16U
#define XUDF_RIGHT_DUP        32U
#define XUDF_RIGHT_ALL        63U

/* DMA Mapping Permission Flags & Bounce-Buffer Sync Directions */
#define XUDF_DMA_RW               0U
#define XUDF_DMA_RO               1U
#define XUDF_DMA_WO               2U
#define XUDF_DMA_BUS_DIRECT       0x10U
#define XUDF_DMA_SYNC_TO_DEVICE   1U
#define XUDF_DMA_SYNC_FROM_DEVICE 2U

/* KERR_* Return Codes (matches xkernel/error.xu) */
#define XUDF_OK                 0
#define XUDF_ERR_NO_MEM        (-1)
#define XUDF_ERR_INVALID_ARG   (-2)
#define XUDF_ERR_BAD_HANDLE    (-3)
#define XUDF_ERR_ACCESS_DENIED (-4)
#define XUDF_ERR_NOT_FOUND     (-5)
#define XUDF_ERR_WOULD_BLOCK   (-7)
#define XUDF_ERR_PEER_CLOSED   (-8)
#define XUDF_ERR_BAD_ADDRESS   (-9)
#define XUDF_ERR_NOT_SUPPORTED (-11)
#define XUDF_ERR_NO_SPACE      (-12)

typedef struct xu_drv_host_info {
    uint64_t mmio_base;
    uint64_t mmio_size;
    uint32_t rights;
    uint32_t pci_bdf;
    uint16_t host_id;
    uint16_t dev_id;
    uint16_t irq_vec;
    uint8_t  state;
    uint8_t  isolation;
} xu_drv_host_info_t;

typedef struct xu_wait_event {
    uint64_t key;
    uint32_t signals;
    uint32_t pending;
} xu_wait_event_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(xu_drv_host_info_t) == 32, "xu_drv_host_info_t ABI size mismatch");
_Static_assert(sizeof(xu_wait_event_t) == 16, "xu_wait_event_t ABI size mismatch");
#endif

/* DriverHost Capability Handle & IOMMU/DMA C ABI */
int32_t xudf_get_info(int32_t drv_h, xu_drv_host_info_t *out_info);
void *  xudf_map_mmio(int32_t drv_h, uint64_t phys_addr, size_t len, uint32_t flags);
int32_t xudf_unmap_mmio(int32_t drv_h, void *va, size_t len);
void *  xudf_alloc_dma(int32_t drv_h, size_t len, uint64_t *out_iova);
void *  xudf_alloc_dma_ex(int32_t drv_h, size_t len, uint32_t flags, uint64_t *out_iova);
int32_t xudf_free_dma(int32_t drv_h, void *va, size_t len);
int32_t xudf_dma_sync(int32_t drv_h, uint64_t iova, void *buf, size_t len, uint32_t direction);
int32_t xudf_pci_cfg_read32(int32_t drv_h, uint32_t bdf, uint16_t off, uint32_t *out_val);
int32_t xudf_pci_cfg_write32(int32_t drv_h, uint32_t bdf, uint16_t off, uint32_t val);
int32_t xudf_irq_bind(int32_t drv_h, int32_t waitset_h, uint16_t vec, uint64_t key);
int32_t xudf_irq_ack(int32_t drv_h, uint16_t vec, uint64_t *out_seq);
int32_t xudf_waitset_create(void);
int32_t xudf_waitset_bind(int32_t waitset_h, int32_t target_h, uint32_t interest, uint64_t key);
int32_t xudf_waitset_poll(int32_t waitset_h, xu_wait_event_t *events, int32_t max_events, uint64_t timeout_ns);
int32_t xudf_heartbeat(int32_t drv_h);
int32_t xudf_proxy_register(int32_t drv_h, uint8_t dev_class, int32_t chan_h, const char *name);
int32_t xudf_handle_dup(int32_t h, uint8_t new_rights);
int32_t xudf_handle_close(int32_t h);
int32_t xudf_chan_create(int32_t out_pair[2]);
int32_t xudf_chan_send(int32_t chan_h, const void *buf, size_t len);
int32_t xudf_chan_send_cap(int32_t chan_h, uint32_t tag, const void *buf, size_t len, int32_t attach_cap_h);
int32_t xudf_chan_recv(int32_t chan_h, void *buf, size_t cap, size_t *out_len);
int32_t xudf_chan_recv_cap(int32_t chan_h, void *buf, size_t cap, uint32_t *out_tag, size_t *out_len, int32_t *out_cap_h);
void    xudf_log(uint32_t level, const char *msg, size_t len);
__attribute__((noreturn)) void xudf_exit(uint64_t code);

#ifdef __cplusplus
}
#endif

#endif
