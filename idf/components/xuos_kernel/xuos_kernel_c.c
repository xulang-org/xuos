#include "xuos_kernel.h"
#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "spinlock.h"
#include <stddef.h>
#include <string.h>

typedef struct {
    uint64_t a64;
    uint64_t ret64;
    uint32_t op;
    uint32_t a0;
    uint32_t a1;
    uint32_t a2;
    uint32_t a3;
    uint32_t ret;
    uintptr_t ptr0;
    uintptr_t ptr1;
} xuos_call_args_t;

_Static_assert(sizeof(xuos_call_args_t) == 48, "xuos_call_args_t ABI mismatch");
_Static_assert(offsetof(xuos_call_args_t, op) == 16, "xuos_call_args_t op offset mismatch");
_Static_assert(offsetof(xuos_call_args_t, ptr0) == 40, "xuos_call_args_t ptr0 offset mismatch");

enum {
    KOP_INIT = 1,
    KOP_SELFTEST = 2,
    KOP_TASK_SPAWN = 3,
    KOP_TASK_EXIT = 4,
    KOP_TASK_YIELD = 5,
    KOP_TASK_SLEEP_UNTIL = 6,
    KOP_TASK_BLOCK_WAIT = 7,
    KOP_TASK_UNBLOCK = 8,
    KOP_TASK_WAKE_WAIT = 9,
    KOP_TASK_SUSPEND = 10,
    KOP_TASK_RESUME = 11,
    KOP_TASK_SET_AFF = 12,
    KOP_TASK_GET_AFF = 13,
    KOP_TASK_SET_PRIO = 14,
    KOP_TASK_PICK_NEXT = 15,
    KOP_TASK_TICK_PREEMPT = 16,
    KOP_TASK_REQUEUE = 17,
    KOP_TASK_STATE = 18,
    KOP_TASK_ACTIVE_CNT = 19,
    KOP_CHAN_CREATE_PAIR = 20,
    KOP_CHAN_SEND = 21,
    KOP_CHAN_RECV = 22,
    KOP_CHAN_RELEASE = 23,
    KOP_CHAN_SIGNALS = 24,
    KOP_TASK_HIGHER_READY = 25,
    KOP_PROC_ACTIVE_CNT = 26,
    KOP_PROC_SPAWN = 27,
    KOP_PROC_EXIT = 28,
    KOP_PROC_GRANT_CHAN = 29,
    KOP_XEX_VALIDATE_HDR = 30,
    KOP_XEX_VERIFY_PAGE = 31,
    KOP_MPU_CHECK_WX = 32,
};

extern void xuos_k_rt_init_sized(void *heap, uint32_t size);
extern int xuos_k_call_on_stack(int args_ptr, uintptr_t kstack_bot, uintptr_t kstack_top);

#define XUOS_KERNEL_HEAP_BYTES (32U * 1024U)
#define XUOS_KSTACK_BYTES      (16U * 1024U)
#define XUOS_FRAME_POOL_BYTES  (16U * 4096U)

static _Alignas(16) uint8_t s_kstack[2][XUOS_KSTACK_BYTES];
#if CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY
static _Alignas(16) EXT_RAM_BSS_ATTR uint8_t s_kernel_heap[XUOS_KERNEL_HEAP_BYTES];
static _Alignas(4096) EXT_RAM_BSS_ATTR uint8_t s_frame_pool[XUOS_FRAME_POOL_BYTES];
#else
static _Alignas(16) uint8_t s_kernel_heap[XUOS_KERNEL_HEAP_BYTES];
static _Alignas(4096) uint8_t s_frame_pool[XUOS_FRAME_POOL_BYTES];
#endif
static bool s_kernel_inited = false;
static DRAM_ATTR spinlock_t s_k_lock = SPINLOCK_INITIALIZER;
static uint64_t (*s_tick_provider)(void) = NULL;
static uint64_t s_cached_ticks[2] = {0, 0};

static inline uint32_t current_hart_idx(void)
{
    uint32_t cid = 0;
    __asm__ volatile ("csrr %0, mhartid" : "=r"(cid));
    return cid & 1U;
}

int IRAM_ATTR xuos_k_host_log(const char *buf, int len)
{
    if (buf && len > 0) {
        ESP_EARLY_LOGI("xuos_k", "%.*s", len, buf);
    }
    return 1;
}

uint32_t IRAM_ATTR xuos_k_host_ticks_hi(void)
{
    uint64_t t = s_tick_provider ? s_tick_provider() : (uint64_t)esp_timer_get_time();
    uint32_t cid = current_hart_idx();
    s_cached_ticks[cid] = t;
    return (uint32_t)(t >> 32);
}

uint32_t IRAM_ATTR xuos_k_host_ticks_lo(void)
{
    return (uint32_t)(s_cached_ticks[current_hart_idx()] & 0xFFFFFFFFU);
}

void xuos_k_set_tick_provider(uint64_t (*fn)(void))
{
    s_tick_provider = fn;
}

static inline int IRAM_ATTR dispatch(xuos_call_args_t *args)
{
    uint32_t mstatus = 0;
    __asm__ volatile ("csrrci %0, mstatus, 8" : "=r"(mstatus));
    spinlock_acquire(&s_k_lock, SPINLOCK_WAIT_FOREVER);
    uint32_t cid = current_hart_idx();
    uintptr_t bot = (uintptr_t)&s_kstack[cid][0];
    uintptr_t top = (uintptr_t)&s_kstack[cid][XUOS_KSTACK_BYTES];
    int rc = xuos_k_call_on_stack((int)(uintptr_t)args, bot, top);
    spinlock_release(&s_k_lock);
    if (mstatus & 8U) {
        __asm__ volatile ("csrsi mstatus, 8");
    }
    return rc;
}

bool xuos_k_init(void)
{
    if (s_kernel_inited) {
        return true;
    }
    xuos_k_rt_init_sized(s_kernel_heap, sizeof(s_kernel_heap));
    xuos_call_args_t args = {0};
    args.op = KOP_INIT;
    args.ptr0 = (uintptr_t)s_frame_pool;
    dispatch(&args);
    s_kernel_inited = (args.ret != 0U);
    return s_kernel_inited;
}

bool xuos_k_selftest(void)
{
    if (!xuos_k_init()) {
        return false;
    }
    xuos_call_args_t args = {0};
    args.op = KOP_SELFTEST;
    dispatch(&args);
    return args.ret != 0U;
}

int IRAM_ATTR xuos_k_task_spawn_pinned(uint8_t prio_band, uint8_t prio_sub, uint8_t core_affinity,
                                       uint64_t entry_pc, uintptr_t stack_top, uint32_t *out_tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_SPAWN;
    args.a0 = prio_band;
    args.a1 = prio_sub;
    args.a2 = core_affinity;
    args.a64 = entry_pc;
    args.ptr0 = stack_top;
    dispatch(&args);
    if (out_tid) {
        *out_tid = args.a0;
    }
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_task_exit(uint32_t tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_EXIT;
    args.a0 = tid;
    dispatch(&args);
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_task_yield(uint32_t tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_YIELD;
    args.a0 = tid;
    dispatch(&args);
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_task_sleep_until(uint32_t tid, uint64_t wake_tick)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_SLEEP_UNTIL;
    args.a0 = tid;
    args.a64 = wake_tick;
    dispatch(&args);
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_task_block_wait(uint32_t tid, uint32_t wait_tag, uint64_t wake_tick)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_BLOCK_WAIT;
    args.a0 = tid;
    args.a1 = wait_tag;
    args.a64 = wake_tick;
    dispatch(&args);
    return (int32_t)args.ret;
}

bool IRAM_ATTR xuos_k_task_unblock(uint32_t tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_UNBLOCK;
    args.a0 = tid;
    dispatch(&args);
    return args.ret != 0U;
}

int IRAM_ATTR xuos_k_task_wake_wait(uint32_t wait_tag, bool wake_all)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_WAKE_WAIT;
    args.a0 = wait_tag;
    args.a1 = wake_all ? 1U : 0U;
    dispatch(&args);
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_task_suspend(uint32_t tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_SUSPEND;
    args.a0 = tid;
    dispatch(&args);
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_task_resume(uint32_t tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_RESUME;
    args.a0 = tid;
    dispatch(&args);
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_task_set_affinity(uint32_t tid, uint8_t core_affinity)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_SET_AFF;
    args.a0 = tid;
    args.a1 = core_affinity;
    dispatch(&args);
    return (int32_t)args.ret;
}

uint8_t IRAM_ATTR xuos_k_task_get_affinity(uint32_t tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_GET_AFF;
    args.a0 = tid;
    dispatch(&args);
    return (uint8_t)args.ret;
}

int IRAM_ATTR xuos_k_task_set_priority(uint32_t tid, uint8_t prio_band, uint8_t prio_sub)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_SET_PRIO;
    args.a0 = tid;
    args.a1 = prio_band;
    args.a2 = prio_sub;
    dispatch(&args);
    return (int32_t)args.ret;
}

uint32_t IRAM_ATTR xuos_k_task_pick_next(uint8_t cpu_id)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_PICK_NEXT;
    args.a0 = cpu_id;
    args.a1 = 0U;
    dispatch(&args);
    return args.ret;
}

uint32_t IRAM_ATTR xuos_k_task_pick_next_excluding(uint8_t cpu_id, uint32_t exclude_tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_PICK_NEXT;
    args.a0 = cpu_id;
    args.a1 = exclude_tid;
    dispatch(&args);
    return args.ret;
}

bool IRAM_ATTR xuos_k_task_tick_preempt(uint8_t cpu_id, uint64_t now_tick, uint32_t current_tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_TICK_PREEMPT;
    args.a0 = cpu_id;
    args.a1 = current_tid;
    args.a64 = now_tick;
    dispatch(&args);
    return args.ret != 0U;
}

bool IRAM_ATTR xuos_k_task_has_higher_ready(uint8_t cpu_id, uint32_t current_tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_HIGHER_READY;
    args.a0 = cpu_id;
    args.a1 = current_tid;
    dispatch(&args);
    return args.ret != 0U;
}

int IRAM_ATTR xuos_k_task_requeue_running(uint32_t tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_REQUEUE;
    args.a0 = tid;
    dispatch(&args);
    return (int32_t)args.ret;
}

uint8_t IRAM_ATTR xuos_k_task_state(uint32_t tid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_STATE;
    args.a0 = tid;
    dispatch(&args);
    return (uint8_t)args.ret;
}

uint32_t IRAM_ATTR xuos_k_task_active_count(void)
{
    xuos_call_args_t args = {0};
    args.op = KOP_TASK_ACTIVE_CNT;
    dispatch(&args);
    return args.ret;
}

int IRAM_ATTR xuos_k_chan_create_pair(uint32_t *out_a, uint32_t *out_b)
{
    xuos_call_args_t args = {0};
    args.op = KOP_CHAN_CREATE_PAIR;
    dispatch(&args);
    if (out_a) *out_a = args.a0;
    if (out_b) *out_b = args.a1;
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_chan_send(uint32_t ep_id, uint32_t tag, const void *data, uint32_t len)
{
    xuos_call_args_t args = {0};
    args.op = KOP_CHAN_SEND;
    args.a0 = ep_id;
    args.a1 = tag;
    args.a2 = len;
    args.ptr0 = (uintptr_t)data;
    dispatch(&args);
    return (int32_t)args.ret;
}

int IRAM_ATTR xuos_k_chan_recv(uint32_t ep_id, uint32_t *out_tag, void *out_buf, uint32_t cap, uint32_t *out_len)
{
    xuos_call_args_t args = {0};
    args.op = KOP_CHAN_RECV;
    args.a0 = ep_id;
    args.a2 = cap;
    args.ptr0 = (uintptr_t)out_buf;
    dispatch(&args);
    if (out_tag) *out_tag = args.a1;
    if (out_len) *out_len = args.a3;
    return (int32_t)args.ret;
}

void IRAM_ATTR xuos_k_chan_release(uint32_t ep_id)
{
    xuos_call_args_t args = {0};
    args.op = KOP_CHAN_RELEASE;
    args.a0 = ep_id;
    dispatch(&args);
}

uint32_t IRAM_ATTR xuos_k_chan_signals(uint32_t ep_id, uint32_t *out_pending)
{
    xuos_call_args_t args = {0};
    args.op = KOP_CHAN_SIGNALS;
    args.a0 = ep_id;
    dispatch(&args);
    if (out_pending) *out_pending = args.a1;
    return args.ret;
}

uint32_t xuos_k_proc_active_count(void)
{
    xuos_call_args_t args = {0};
    args.op = KOP_PROC_ACTIVE_CNT;
    dispatch(&args);
    return args.ret;
}

int xuos_k_proc_spawn(const char *name, uint32_t name_len, uint32_t *out_pid)
{
    xuos_call_args_t args = {0};
    args.op = KOP_PROC_SPAWN;
    args.a0 = name_len;
    args.ptr0 = (uintptr_t)name;
    dispatch(&args);
    if (out_pid) *out_pid = args.a0;
    return (int32_t)args.ret;
}

int xuos_k_proc_exit(uint32_t pid, int32_t exit_code)
{
    xuos_call_args_t args = {0};
    args.op = KOP_PROC_EXIT;
    args.a0 = pid;
    args.a1 = (uint32_t)exit_code;
    dispatch(&args);
    return (int32_t)args.ret;
}

int xuos_k_proc_grant_chan(uint32_t pid, uint32_t ep_id)
{
    xuos_call_args_t args = {0};
    args.op = KOP_PROC_GRANT_CHAN;
    args.a0 = pid;
    args.a1 = ep_id;
    dispatch(&args);
    return (int32_t)args.ret;
}

int xuos_k_xex_validate_header(const void *buf, uint32_t buf_len, uint32_t expect_abi, uint32_t out8[8])
{
    xuos_call_args_t args = {0};
    args.op = KOP_XEX_VALIDATE_HDR;
    args.a0 = buf_len;
    args.a1 = expect_abi;
    args.ptr0 = (uintptr_t)buf;
    args.ptr1 = (uintptr_t)out8;
    dispatch(&args);
    return (int32_t)args.ret;
}

bool xuos_k_xex_verify_page(const void *buf, uint32_t page_off, uint32_t digest_off)
{
    xuos_call_args_t args = {0};
    args.op = KOP_XEX_VERIFY_PAGE;
    args.a0 = page_off;
    args.a1 = digest_off;
    args.ptr0 = (uintptr_t)buf;
    dispatch(&args);
    return args.ret != 0U;
}

int xuos_k_mpu_check_wx(uint32_t text_base, uint32_t text_size, uint32_t data_base, uint32_t data_size)
{
    xuos_call_args_t args = {0};
    args.op = KOP_MPU_CHECK_WX;
    args.a0 = text_base;
    args.a1 = text_size;
    args.a2 = data_base;
    args.a3 = data_size;
    dispatch(&args);
    return (int32_t)args.ret;
}
