#include "xudf.h"

#define A64_DRV_TAG_RESP 0x4136344FU /* "A64O" */

#define A64_MODE_NET     1U
#define A64_MODE_BLK     2U
#define A64_MODE_GPU     3U
#define A64_MODE_TOUCH   4U
#define A64_MODE_RNG     5U
#define A64_MODE_CRASH   6U

#define VMMIO_MAGIC      0x000U
#define VMMIO_VERSION    0x004U
#define VMMIO_DEV_ID     0x008U
#define VMMIO_DEV_FEAT   0x010U
#define VMMIO_DEV_FSEL   0x014U
#define VMMIO_DRV_FEAT   0x020U
#define VMMIO_DRV_FSEL   0x024U
#define VMMIO_Q_SEL      0x030U
#define VMMIO_Q_MAX      0x034U
#define VMMIO_Q_NUM      0x038U
#define VMMIO_Q_READY    0x044U
#define VMMIO_Q_NOTIFY   0x050U
#define VMMIO_INT_STS    0x060U
#define VMMIO_INT_ACK    0x064U
#define VMMIO_STATUS     0x070U
#define VMMIO_DESC_LO    0x080U
#define VMMIO_DESC_HI    0x084U
#define VMMIO_AVAIL_LO   0x090U
#define VMMIO_AVAIL_HI   0x094U
#define VMMIO_USED_LO    0x0A0U
#define VMMIO_USED_HI    0x0A4U
#define VMMIO_CFG        0x100U

#define VIRTQ_DESC_F_NEXT  1U
#define VIRTQ_DESC_F_WRITE 2U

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

typedef struct __attribute__((packed)) a64_drv_resp {
    uint32_t magic;
    uint32_t el;
    uint32_t mode;
    int32_t  status;
    uint64_t val0;
    uint64_t val1;
} a64_drv_resp_t;

_Static_assert(sizeof(a64_drv_resp_t) == 32, "a64_drv_resp_t size mismatch");

static inline uint64_t read_tpidr_el0(void) {
    uint64_t v = 0;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(v));
    return v;
}

static inline void cpu_mb(void) { __asm__ volatile("dmb sy" ::: "memory"); }
static inline void cpu_rmb(void) { __asm__ volatile("dmb ld" ::: "memory"); }
static inline void cpu_wmb(void) { __asm__ volatile("dmb st" ::: "memory"); }

static inline uint8_t rd8(volatile uint8_t *b, uint32_t o) { return *(volatile uint8_t *)(b + o); }
static inline uint32_t rd32(volatile uint8_t *b, uint32_t o) { return *(volatile uint32_t *)(b + o); }
static inline void wr32(volatile uint8_t *b, uint32_t o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; }
static inline void wr8(volatile uint8_t *b, uint32_t o, uint8_t v) { *(volatile uint8_t *)(b + o) = v; }

static void mem_zero_v(void *dst, size_t n) {
    volatile uint8_t *d = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; i++) { d[i] = 0U; }
}

static int verify_smmu_and_cap_isolation(int32_t drv_h, const xu_drv_host_info_t *info) {
    /* 1. OOB MMIO denial */
    if (xudf_map_mmio(drv_h, info->mmio_base + info->mmio_size, 0x200U, 0U) != (void *)0) {
        return -1;
    }
    /* 2. SMMUv3 bounce-buffer isolation (RW, RO, OOB fault trap, permission fault) */
    uint64_t iova_rw = 0ULL, iova_ro = 0ULL;
    uint8_t *dma_rw = (uint8_t *)xudf_alloc_dma(drv_h, 4096U, &iova_rw);
    void *dma_ro = xudf_alloc_dma_ex(drv_h, 4096U, XUDF_DMA_RO, &iova_ro);
    if (!dma_rw || !dma_ro || iova_rw == 0ULL || iova_ro == iova_rw) { return -2; }
    uint8_t tx[32], rx[32];
    for (size_t i = 0; i < 32U; i++) { tx[i] = (uint8_t)(i * 7U + 3U); rx[i] = 0U; }
    int32_t s1 = xudf_dma_sync(drv_h, iova_rw, tx, 32U, XUDF_DMA_SYNC_TO_DEVICE);
    int32_t s2 = xudf_dma_sync(drv_h, iova_rw, rx, 32U, XUDF_DMA_SYNC_FROM_DEVICE);
    int32_t s_oob = xudf_dma_sync(drv_h, iova_rw + 4096ULL, tx, 32U, XUDF_DMA_SYNC_TO_DEVICE);
    int32_t s_ro = xudf_dma_sync(drv_h, iova_ro, rx, 32U, XUDF_DMA_SYNC_FROM_DEVICE);
    (void)xudf_free_dma(drv_h, dma_rw, 4096U);
    (void)xudf_free_dma(drv_h, dma_ro, 4096U);
    if (s1 != XUDF_OK || s2 != XUDF_OK || s_oob != XUDF_ERR_BAD_ADDRESS || s_ro != XUDF_ERR_ACCESS_DENIED) {
        return -3;
    }
    for (size_t i = 0; i < 32U; i++) {
        if (rx[i] != tx[i]) { return -4; }
    }
    /* 3. Monotonic attenuation + XuChannel transfer */
    int32_t att = xudf_handle_dup(drv_h, (uint8_t)(XUDF_RIGHT_READ | XUDF_RIGHT_TRANSFER));
    int32_t ch[2] = { 0, 0 };
    if (att <= 0 || xudf_chan_create(ch) != XUDF_OK) { return -5; }
    xu_drv_host_info_t ai;
    int ok_att = (xudf_get_info(att, &ai) == XUDF_OK &&
                  xudf_heartbeat(att) == XUDF_ERR_ACCESS_DENIED &&
                  xudf_chan_send_cap(ch[0], 0x534D4D55U, "ok", 2U, att) >= 0);
    int32_t rx_h = 0;
    char rb[8];
    uint32_t rt = 0;
    size_t rl = 0;
    if (!ok_att || xudf_get_info(att, &ai) != XUDF_ERR_BAD_HANDLE ||
        xudf_chan_recv_cap(ch[1], rb, sizeof(rb), &rt, &rl, &rx_h) != XUDF_OK || rx_h <= 0) {
        (void)xudf_handle_close(ch[0]); (void)xudf_handle_close(ch[1]);
        return -6;
    }
    (void)xudf_handle_close(rx_h);
    (void)xudf_handle_close(ch[0]);
    (void)xudf_handle_close(ch[1]);
    return 0;
}

static int vmmio_begin(volatile uint8_t *m, uint32_t expected_dev, uint32_t feat_lo_mask) {
    if (rd32(m, VMMIO_MAGIC) != 0x74726976U || rd32(m, VMMIO_VERSION) != 2U || rd32(m, VMMIO_DEV_ID) != expected_dev) {
        return -1;
    }
    wr32(m, VMMIO_STATUS, 0U);
    cpu_mb();
    wr32(m, VMMIO_STATUS, 1U);
    wr32(m, VMMIO_STATUS, 3U);
    wr32(m, VMMIO_DEV_FSEL, 0U);
    uint32_t flo = rd32(m, VMMIO_DEV_FEAT);
    wr32(m, VMMIO_DRV_FSEL, 0U);
    wr32(m, VMMIO_DRV_FEAT, flo & feat_lo_mask);
    wr32(m, VMMIO_DEV_FSEL, 1U);
    uint32_t fhi = rd32(m, VMMIO_DEV_FEAT);
    wr32(m, VMMIO_DRV_FSEL, 1U);
    wr32(m, VMMIO_DRV_FEAT, fhi & 1U);
    wr32(m, VMMIO_STATUS, 11U); /* ACK|DRIVER|FEATURES_OK */
    if ((rd32(m, VMMIO_STATUS) & 8U) == 0U) { return -2; }
    return 0;
}

static int vmmio_q(volatile uint8_t *m, uint32_t qi, uint32_t qsz, uint64_t d_pa, uint64_t a_pa, uint64_t u_pa) {
    wr32(m, VMMIO_Q_SEL, qi);
    if (rd32(m, VMMIO_Q_MAX) < qsz) { return -1; }
    wr32(m, VMMIO_Q_NUM, qsz);
    wr32(m, VMMIO_DESC_LO, (uint32_t)(d_pa & 0xFFFFFFFFULL)); wr32(m, VMMIO_DESC_HI, (uint32_t)(d_pa >> 32));
    wr32(m, VMMIO_AVAIL_LO, (uint32_t)(a_pa & 0xFFFFFFFFULL)); wr32(m, VMMIO_AVAIL_HI, (uint32_t)(a_pa >> 32));
    wr32(m, VMMIO_USED_LO, (uint32_t)(u_pa & 0xFFFFFFFFULL)); wr32(m, VMMIO_USED_HI, (uint32_t)(u_pa >> 32));
    wr32(m, VMMIO_Q_READY, 1U);
    cpu_mb();
    return 0;
}

static void vmmio_ok(volatile uint8_t *m) {
    wr32(m, VMMIO_STATUS, 15U); /* ACK|DRIVER|FEATURES_OK|DRIVER_OK */
    cpu_mb();
}

static int run_a64_net(int32_t drv_h, volatile uint8_t *m, a64_drv_resp_t *resp) {
    if (vmmio_begin(m, 1U, 0x20U) != 0) { return -1; }
    uint64_t dbus = 0ULL;
    size_t dsz = 32768U;
    uint8_t *dva = (uint8_t *)xudf_alloc_dma_ex(drv_h, dsz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dbus);
    if (!dva) { wr32(m, VMMIO_STATUS, 0U); return -2; }
    mem_zero_v(dva, dsz);
    const uint16_t QN = 8U;
    if (vmmio_q(m, 0U, QN, dbus, dbus + 0x400ULL, dbus + 0x800ULL) != 0 ||
        vmmio_q(m, 1U, QN, dbus + 0x1000ULL, dbus + 0x1400ULL, dbus + 0x1800ULL) != 0) {
        wr32(m, VMMIO_STATUS, 0U);
        (void)xudf_free_dma(drv_h, dva, dsz);
        return -3;
    }
    uint8_t mac[6];
    uint64_t mac_u64 = 0ULL;
    for (uint32_t i = 0; i < 6U; i++) {
        mac[i] = rd8(m, VMMIO_CFG + i);
        mac_u64 |= ((uint64_t)mac[i] << (i * 8U));
    }
    volatile virtq_desc_t *rxd = (volatile virtq_desc_t *)dva;
    volatile uint16_t *rx_av = (volatile uint16_t *)(dva + 0x400U);
    volatile uint16_t *rx_uidx = (volatile uint16_t *)(dva + 0x802U);
    volatile virtq_used_elem_t *rx_ur = (volatile virtq_used_elem_t *)(dva + 0x804U);
    for (uint16_t i = 0; i < QN; i++) {
        rxd[i].addr = dbus + 0x2000ULL + (uint64_t)i * 1024ULL;
        rxd[i].len = 1024U; rxd[i].flags = VIRTQ_DESC_F_WRITE; rxd[i].next = 0U;
        rx_av[2U + i] = i;
    }
    cpu_wmb(); rx_av[1] = QN;
    vmmio_ok(m);
    wr32(m, VMMIO_Q_NOTIFY, 0U);

    int prx[2] = { 0, 0 };
    int prx_ok = (xudf_chan_create(prx) == XUDF_OK && xudf_proxy_register(drv_h, XUDF_CLASS_NET, prx[0], "eth0-el0") >= 0);

    uint8_t *pkt = dva + 0x4000U + 12U;
    for (int i = 0; i < 6; i++) { pkt[i] = 0xFFU; pkt[6 + i] = mac[i]; pkt[22 + i] = mac[i]; }
    pkt[12] = 0x08U; pkt[13] = 0x06U; pkt[14] = 0U; pkt[15] = 1U;
    pkt[16] = 0x08U; pkt[17] = 0U; pkt[18] = 6U; pkt[19] = 4U; pkt[21] = 1U;
    pkt[28] = 10U; pkt[29] = 0U; pkt[30] = 2U; pkt[31] = 15U;
    pkt[38] = 10U; pkt[39] = 0U; pkt[40] = 2U; pkt[41] = 2U;

    volatile virtq_desc_t *txd = (volatile virtq_desc_t *)(dva + 0x1000U);
    volatile uint16_t *tx_av = (volatile uint16_t *)(dva + 0x1400U);
    txd[0].addr = dbus + 0x4000ULL; txd[0].len = 54U; txd[0].flags = 0U; txd[0].next = 0U;
    tx_av[2] = 0U; cpu_wmb(); tx_av[1] = 1U; cpu_mb();
    wr32(m, VMMIO_Q_NOTIFY, 1U);

    uint16_t lrx = 0U;
    uint64_t gw_mac = 0ULL;
    int ws = xudf_waitset_create();
    xu_wait_event_t ev;
    for (uint32_t t = 0; t < 200U && gw_mac == 0ULL; t++) {
        for (uint32_t sp = 0; sp < 50000U; sp++) {
            cpu_rmb(); if (*rx_uidx != lrx) { break; }
        }
        while (*rx_uidx != lrx) {
            uint16_t slot = (uint16_t)(lrx % QN);
            uint32_t did = rx_ur[slot].id;
            uint32_t rlen = rx_ur[slot].len;
            lrx++;
            if (did < QN && rlen >= 54U) {
                const uint8_t *rp = dva + 0x2000U + did * 1024U + 12U;
                if (rp[12] == 0x08U && rp[13] == 0x06U && rp[20] == 0U && rp[21] == 2U && rp[28] == 10U && rp[31] == 2U) {
                    for (uint32_t k = 0; k < 6U; k++) { gw_mac |= ((uint64_t)rp[22U + k] << (k * 8U)); }
                    break;
                }
            }
        }
        if (gw_mac == 0ULL && ws > 0) { (void)xudf_waitset_poll(ws, &ev, 1, 2000000ULL); }
    }
    if (ws > 0) { (void)xudf_handle_close(ws); }

    wr32(m, VMMIO_STATUS, 0U); cpu_mb();
    (void)xudf_free_dma(drv_h, dva, dsz);
    if (prx[0] > 0) { (void)xudf_handle_close(prx[0]); }
    if (prx[1] > 0) { (void)xudf_handle_close(prx[1]); }
    if (!prx_ok || gw_mac == 0ULL || mac_u64 == 0ULL) { return -4; }
    resp->val0 = mac_u64; resp->val1 = gw_mac;
    return 0;
}

static int a64_wait_used(volatile uint16_t *uidx, uint16_t old_val) {
    for (uint32_t sp = 0; sp < 200000U; sp++) {
        cpu_rmb();
        if (*uidx != old_val) { return 0; }
    }
    int ws = xudf_waitset_create();
    xu_wait_event_t ev;
    for (uint32_t t = 0; t < 200U; t++) {
        for (uint32_t sp = 0; sp < 50000U; sp++) {
            cpu_rmb();
            if (*uidx != old_val) {
                if (ws > 0) { (void)xudf_handle_close(ws); }
                return 0;
            }
        }
        if (ws > 0) { (void)xudf_waitset_poll(ws, &ev, 1, 2000000ULL); }
    }
    if (ws > 0) { (void)xudf_handle_close(ws); }
    cpu_rmb();
    return (*uidx != old_val) ? 0 : -1;
}

static int run_a64_blk(int32_t drv_h, volatile uint8_t *m, a64_drv_resp_t *resp) {
    if (vmmio_begin(m, 2U, 0U) != 0) { return -1; }
    uint64_t dbus = 0ULL;
    size_t dsz = 16384U;
    uint8_t *dva = (uint8_t *)xudf_alloc_dma_ex(drv_h, dsz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dbus);
    if (!dva) { wr32(m, VMMIO_STATUS, 0U); return -2; }
    mem_zero_v(dva, dsz);
    if (vmmio_q(m, 0U, 8U, dbus, dbus + 0x400ULL, dbus + 0x800ULL) != 0) {
        wr32(m, VMMIO_STATUS, 0U); (void)xudf_free_dma(drv_h, dva, dsz); return -3;
    }
    uint64_t secs = (uint64_t)rd32(m, VMMIO_CFG) | ((uint64_t)rd32(m, VMMIO_CFG + 4U) << 32);
    vmmio_ok(m);

    int prx[2] = { 0, 0 };
    int prx_ok = (xudf_chan_create(prx) == XUDF_OK && xudf_proxy_register(drv_h, XUDF_CLASS_STORAGE, prx[0], "vdb-el0") >= 0);

    *(volatile uint32_t *)(dva + 0x2000U) = 0U;
    *(volatile uint64_t *)(dva + 0x2008U) = 0ULL;
    dva[0x2800U] = 0xFFU;
    volatile virtq_desc_t *d = (volatile virtq_desc_t *)dva;
    d[0].addr = dbus + 0x2000ULL; d[0].len = 16U; d[0].flags = VIRTQ_DESC_F_NEXT; d[0].next = 1U;
    d[1].addr = dbus + 0x2400ULL; d[1].len = 512U; d[1].flags = VIRTQ_DESC_F_NEXT | VIRTQ_DESC_F_WRITE; d[1].next = 2U;
    d[2].addr = dbus + 0x2800ULL; d[2].len = 1U; d[2].flags = VIRTQ_DESC_F_WRITE; d[2].next = 0U;
    volatile uint16_t *av = (volatile uint16_t *)(dva + 0x400U);
    volatile uint16_t *uidx = (volatile uint16_t *)(dva + 0x802U);
    av[2] = 0U; cpu_wmb(); av[1] = 1U; cpu_mb();
    wr32(m, VMMIO_Q_NOTIFY, 0U);
    (void)a64_wait_used(uidx, 0U);

    uint16_t uval = *uidx;
    uint16_t sig = (uint16_t)dva[0x2400U + 510U] | ((uint16_t)dva[0x2400U + 511U] << 8);
    uint8_t bst = dva[0x2800U];
    wr32(m, VMMIO_STATUS, 0U); cpu_mb();
    (void)xudf_free_dma(drv_h, dva, dsz);
    if (prx[0] > 0) { (void)xudf_handle_close(prx[0]); }
    if (prx[1] > 0) { (void)xudf_handle_close(prx[1]); }
    if (!prx_ok || uval == 0U || bst != 0U || secs == 0ULL || sig != 0xAA55U) { return -4; }
    resp->val0 = secs; resp->val1 = (uint64_t)sig;
    return 0;
}

static int a64_gpu_cmd(volatile uint8_t *m, uint8_t *dma, uint64_t dbus, uint16_t *av_i, uint16_t *lu, uint32_t rlen, uint32_t plen) {
    volatile virtq_desc_t *d = (volatile virtq_desc_t *)dma;
    uint16_t di = (uint16_t)((*av_i * 2U) % 16U);
    d[di].addr = dbus + 0x1000ULL; d[di].len = rlen; d[di].flags = VIRTQ_DESC_F_NEXT; d[di].next = (uint16_t)(di + 1U);
    d[di + 1U].addr = dbus + 0x1800ULL; d[di + 1U].len = plen; d[di + 1U].flags = VIRTQ_DESC_F_WRITE; d[di + 1U].next = 0U;
    volatile uint16_t *av = (volatile uint16_t *)(dma + 0x400U);
    volatile uint16_t *uidx = (volatile uint16_t *)(dma + 0x802U);
    av[2U + (*av_i % 16U)] = di;
    cpu_wmb(); (*av_i)++; av[1] = *av_i; cpu_mb();
    wr32(m, VMMIO_Q_NOTIFY, 0U);
    if (a64_wait_used(uidx, *lu) != 0) { return -1; }
    *lu = *uidx;
    return 0;
}

static int run_a64_gpu(int32_t drv_h, volatile uint8_t *m, a64_drv_resp_t *resp) {
    if (vmmio_begin(m, 16U, 0U) != 0) { return -1; }
    uint64_t dbus = 0ULL;
    size_t dsz = 24576U;
    uint8_t *dva = (uint8_t *)xudf_alloc_dma_ex(drv_h, dsz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dbus);
    if (!dva) { wr32(m, VMMIO_STATUS, 0U); return -2; }
    mem_zero_v(dva, dsz);
    if (vmmio_q(m, 0U, 16U, dbus, dbus + 0x400ULL, dbus + 0x800ULL) != 0) {
        wr32(m, VMMIO_STATUS, 0U); (void)xudf_free_dma(drv_h, dva, dsz); return -3;
    }
    vmmio_ok(m);

    int prx[2] = { 0, 0 };
    int prx_ok = (xudf_chan_create(prx) == XUDF_OK && xudf_proxy_register(drv_h, XUDF_CLASS_DISPLAY, prx[0], "gpu0-el0") >= 0);

    uint16_t av_i = 0U, lu = 0U;
    volatile uint32_t *rq = (volatile uint32_t *)(dva + 0x1000U);
    volatile uint32_t *rp = (volatile uint32_t *)(dva + 0x1800U);
    uint32_t dw = 0U, dh = 0U;
    int gok = 1;

    mem_zero_v(dva + 0x1000U, 256U); rq[0] = 0x0100U;
    if (a64_gpu_cmd(m, dva, dbus, &av_i, &lu, 24U, 24U + 16U * 24U) != 0 || rp[0] != 0x1101U) { gok = 0; }
    else { dw = rp[8]; dh = rp[9]; }

    if (gok) {
        mem_zero_v(dva + 0x1000U, 64U); rq[0] = 0x0101U; rq[6] = 1U; rq[7] = 2U; rq[8] = 64U; rq[9] = 64U;
        if (a64_gpu_cmd(m, dva, dbus, &av_i, &lu, 40U, 24U) != 0 || rp[0] != 0x1100U) { gok = 0; }
    }
    if (gok) {
        mem_zero_v(dva + 0x1000U, 64U); rq[0] = 0x0106U; rq[6] = 1U; rq[7] = 1U;
        *(volatile uint64_t *)(dva + 0x1020U) = dbus + 0x2000ULL; rq[10] = 16384U;
        if (a64_gpu_cmd(m, dva, dbus, &av_i, &lu, 48U, 24U) != 0 || rp[0] != 0x1100U) { gok = 0; }
    }
    if (gok) {
        mem_zero_v(dva + 0x1000U, 64U); rq[0] = 0x0103U; rq[8] = 64U; rq[9] = 64U; rq[11] = 1U;
        if (a64_gpu_cmd(m, dva, dbus, &av_i, &lu, 48U, 24U) != 0 || rp[0] != 0x1100U) { gok = 0; }
    }
    if (gok) {
        mem_zero_v(dva + 0x1000U, 64U); rq[0] = 0x0105U; rq[8] = 64U; rq[9] = 64U; rq[12] = 1U;
        if (a64_gpu_cmd(m, dva, dbus, &av_i, &lu, 56U, 24U) != 0 || rp[0] != 0x1100U) { gok = 0; }
    }
    if (gok) {
        mem_zero_v(dva + 0x1000U, 64U); rq[0] = 0x0104U; rq[8] = 64U; rq[9] = 64U; rq[10] = 1U;
        if (a64_gpu_cmd(m, dva, dbus, &av_i, &lu, 48U, 24U) != 0 || rp[0] != 0x1100U) { gok = 0; }
    }

    wr32(m, VMMIO_STATUS, 0U); cpu_mb();
    (void)xudf_free_dma(drv_h, dva, dsz);
    if (prx[0] > 0) { (void)xudf_handle_close(prx[0]); }
    if (prx[1] > 0) { (void)xudf_handle_close(prx[1]); }
    if (!prx_ok || !gok || dw == 0U || dh == 0U) { return -4; }
    resp->val0 = dw; resp->val1 = dh;
    return 0;
}

static int run_a64_touch(int32_t drv_h, volatile uint8_t *m, a64_drv_resp_t *resp) {
    if (vmmio_begin(m, 18U, 0U) != 0) { return -1; }
    uint64_t dbus = 0ULL;
    size_t dsz = 8192U;
    uint8_t *dva = (uint8_t *)xudf_alloc_dma_ex(drv_h, dsz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dbus);
    if (!dva) { wr32(m, VMMIO_STATUS, 0U); return -2; }
    mem_zero_v(dva, dsz);
    if (vmmio_q(m, 0U, 8U, dbus, dbus + 0x400ULL, dbus + 0x800ULL) != 0) {
        wr32(m, VMMIO_STATUS, 0U); (void)xudf_free_dma(drv_h, dva, dsz); return -3;
    }

    wr32(m, VMMIO_CFG, 0x00000001U); cpu_mb();
    uint32_t ncfg = rd32(m, VMMIO_CFG);
    uint32_t nsz = (ncfg >> 16) & 0xFFU;
    wr32(m, VMMIO_CFG, 0x00000012U); cpu_mb();
    uint32_t xcfg = rd32(m, VMMIO_CFG);
    uint32_t xmax = (((xcfg >> 16) & 0xFFU) >= 8U) ? rd32(m, VMMIO_CFG + 12U) : 0U;
    wr32(m, VMMIO_CFG, 0x00000112U); cpu_mb();
    uint32_t ycfg = rd32(m, VMMIO_CFG);
    uint32_t ymax = (((ycfg >> 16) & 0xFFU) >= 8U) ? rd32(m, VMMIO_CFG + 12U) : 0U;
    wr32(m, VMMIO_CFG, 0U);

    volatile virtq_desc_t *d = (volatile virtq_desc_t *)dva;
    volatile uint16_t *av = (volatile uint16_t *)(dva + 0x400U);
    for (uint16_t i = 0; i < 8U; i++) {
        d[i].addr = dbus + 0x1000ULL + (uint64_t)i * 8ULL; d[i].len = 8U; d[i].flags = VIRTQ_DESC_F_WRITE; d[i].next = 0U;
        av[2U + i] = i;
    }
    cpu_wmb(); av[1] = 8U;
    vmmio_ok(m);
    wr32(m, VMMIO_Q_NOTIFY, 0U);

    int prx[2] = { 0, 0 };
    int prx_ok = (xudf_chan_create(prx) == XUDF_OK && xudf_proxy_register(drv_h, XUDF_CLASS_INPUT, prx[0], "touch0-el0") >= 0);

    wr32(m, VMMIO_STATUS, 0U); cpu_mb();
    (void)xudf_free_dma(drv_h, dva, dsz);
    if (prx[0] > 0) { (void)xudf_handle_close(prx[0]); }
    if (prx[1] > 0) { (void)xudf_handle_close(prx[1]); }
    if (!prx_ok || nsz == 0U || xmax == 0U || ymax == 0U) { return -4; }
    resp->val0 = xmax; resp->val1 = ymax;
    return 0;
}

static int run_a64_rng(int32_t drv_h, volatile uint8_t *m, a64_drv_resp_t *resp, int do_crash) {
    if (vmmio_begin(m, 4U, 0U) != 0) { return -1; }
    uint64_t dbus = 0ULL;
    size_t dsz = 12288U;
    uint8_t *dva = (uint8_t *)xudf_alloc_dma_ex(drv_h, dsz, XUDF_DMA_RW | XUDF_DMA_BUS_DIRECT, &dbus);
    if (!dva) { wr32(m, VMMIO_STATUS, 0U); return -2; }
    mem_zero_v(dva, dsz);
    if (vmmio_q(m, 0U, 8U, dbus, dbus + 0x400ULL, dbus + 0x800ULL) != 0) {
        wr32(m, VMMIO_STATUS, 0U); (void)xudf_free_dma(drv_h, dva, dsz); return -3;
    }
    vmmio_ok(m);

    int prx[2] = { 0, 0 };
    int prx_ok = (xudf_chan_create(prx) == XUDF_OK &&
                  xudf_proxy_register(drv_h, XUDF_CLASS_CRYPTO_RNG, prx[0], do_crash ? "hwrng-crash" : "hwrng0-el0") >= 0);

    volatile virtq_desc_t *d = (volatile virtq_desc_t *)dva;
    d[0].addr = dbus + 0x2000ULL; d[0].len = 64U; d[0].flags = VIRTQ_DESC_F_WRITE; d[0].next = 0U;
    volatile uint16_t *av = (volatile uint16_t *)(dva + 0x400U);
    volatile uint16_t *uidx = (volatile uint16_t *)(dva + 0x802U);
    av[2] = 0U; cpu_wmb(); av[1] = 1U; cpu_mb();
    wr32(m, VMMIO_Q_NOTIFY, 0U);
    (void)a64_wait_used(uidx, 0U);

    uint16_t uval = *uidx;
    uint64_t sample = *(const volatile uint64_t *)(dva + 0x2000U);
    if (do_crash) {
        /* Keep device ACTIVE so kernel fault containment demonstrates forced MMIO quiesce! */
        volatile uint64_t *bad = (volatile uint64_t *)(uintptr_t)0ULL;
        *bad = 0xDEADBEEFCAFEBABEULL;
    }

    wr32(m, VMMIO_STATUS, 0U); cpu_mb();
    (void)xudf_free_dma(drv_h, dva, dsz);
    if (prx[0] > 0) { (void)xudf_handle_close(prx[0]); }
    if (prx[1] > 0) { (void)xudf_handle_close(prx[1]); }
    if (!prx_ok || uval == 0U || sample == 0ULL) { return -4; }
    resp->val0 = 64ULL; resp->val1 = sample;
    return 0;
}

__attribute__((noreturn))
void _start(int32_t drv_h, int32_t srv_chan_h, uint64_t mode) {
    if (read_tpidr_el0() != 0x800EE00000ULL || drv_h <= 0 || srv_chan_h <= 0) { xudf_exit(10); }
    uint32_t el = 0U;

    xu_drv_host_info_t info, bad;
    if (xudf_get_info(drv_h, &info) != XUDF_OK ||
        xudf_get_info((int32_t)info.host_id, &bad) != XUDF_ERR_BAD_HANDLE ||
        info.mmio_base == 0ULL || info.mmio_size == 0ULL) {
        xudf_exit(11);
    }
    if (verify_smmu_and_cap_isolation(drv_h, &info) != 0) { xudf_exit(12); }

    volatile uint8_t *mmio = (volatile uint8_t *)xudf_map_mmio(drv_h, info.mmio_base, (size_t)info.mmio_size, 0U);
    if (!mmio) { xudf_exit(13); }

    a64_drv_resp_t resp;
    mem_zero_v(&resp, sizeof(resp));
    resp.magic = A64_DRV_TAG_RESP;
    resp.el = el;
    resp.mode = (uint32_t)mode;
    resp.status = -99;

    if (mode == A64_MODE_NET) { resp.status = run_a64_net(drv_h, mmio, &resp); }
    else if (mode == A64_MODE_BLK) { resp.status = run_a64_blk(drv_h, mmio, &resp); }
    else if (mode == A64_MODE_GPU) { resp.status = run_a64_gpu(drv_h, mmio, &resp); }
    else if (mode == A64_MODE_TOUCH) { resp.status = run_a64_touch(drv_h, mmio, &resp); }
    else if (mode == A64_MODE_RNG) { resp.status = run_a64_rng(drv_h, mmio, &resp, 0); }
    else if (mode == A64_MODE_CRASH) { resp.status = run_a64_rng(drv_h, mmio, &resp, 1); }

    (void)xudf_unmap_mmio(drv_h, (void *)(uintptr_t)mmio, (size_t)info.mmio_size);
    (void)xudf_chan_send_cap(srv_chan_h, A64_DRV_TAG_RESP, &resp, sizeof(resp), 0);
    xudf_exit(resp.status == 0 ? 0ULL : 20ULL);
}
