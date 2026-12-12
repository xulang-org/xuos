#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XUOS_PRIO_BG   0U
#define XUOS_PRIO_UTIL 1U
#define XUOS_PRIO_NORM 2U
#define XUOS_PRIO_UI   3U

#define XUOS_CORE_ANY  0xFFU

#define XUOS_TASK_UNUSED        0U
#define XUOS_TASK_READY         1U
#define XUOS_TASK_RUNNING       2U
#define XUOS_TASK_BLOCKED_CHAN  3U
#define XUOS_TASK_BLOCKED_SLEEP 4U
#define XUOS_TASK_EXITED        5U
#define XUOS_TASK_BLOCKED_WAIT  6U
#define XUOS_TASK_SUSPENDED     7U

#define XUOS_KERR_OK            0
#define XUOS_KERR_NO_MEM        (-1)
#define XUOS_KERR_INVALID_ARG   (-2)
#define XUOS_KERR_BAD_HANDLE    (-3)
#define XUOS_KERR_ACCESS_DENIED (-4)
#define XUOS_KERR_NOT_FOUND     (-5)
#define XUOS_KERR_ALREADY_EXISTS (-6)
#define XUOS_KERR_WOULD_BLOCK   (-7)
#define XUOS_KERR_PEER_CLOSED   (-8)
#define XUOS_KERR_NO_SPACE      (-12)

#define XUOS_CHAN_SIG_READABLE    1U
#define XUOS_CHAN_SIG_WRITABLE    2U
#define XUOS_CHAN_SIG_PEER_CLOSED 4U

bool xuos_k_init(void);
bool xuos_k_selftest(void);

int xuos_k_task_spawn_pinned(uint8_t prio_band, uint8_t prio_sub, uint8_t core_affinity,
                             uint64_t entry_pc, uintptr_t stack_top, uint32_t *out_tid);
int xuos_k_task_exit(uint32_t tid);
int xuos_k_task_yield(uint32_t tid);
int xuos_k_task_sleep_until(uint32_t tid, uint64_t wake_tick);
int xuos_k_task_block_wait(uint32_t tid, uint32_t wait_tag, uint64_t wake_tick);
bool xuos_k_task_unblock(uint32_t tid);
int xuos_k_task_wake_wait(uint32_t wait_tag, bool wake_all);
int xuos_k_task_suspend(uint32_t tid);
int xuos_k_task_resume(uint32_t tid);
int xuos_k_task_set_affinity(uint32_t tid, uint8_t core_affinity);
uint8_t xuos_k_task_get_affinity(uint32_t tid);
int xuos_k_task_set_priority(uint32_t tid, uint8_t prio_band, uint8_t prio_sub);
uint32_t xuos_k_task_pick_next(uint8_t cpu_id);
uint32_t xuos_k_task_pick_next_excluding(uint8_t cpu_id, uint32_t exclude_tid);
bool xuos_k_task_tick_preempt(uint8_t cpu_id, uint64_t now_tick, uint32_t current_tid);
bool xuos_k_task_has_higher_ready(uint8_t cpu_id, uint32_t current_tid);
int xuos_k_task_requeue_running(uint32_t tid);
uint8_t xuos_k_task_state(uint32_t tid);
uint32_t xuos_k_task_active_count(void);

int xuos_k_chan_create_pair(uint32_t *out_a, uint32_t *out_b);
int xuos_k_chan_send(uint32_t ep_id, uint32_t tag, const void *data, uint32_t len);
int xuos_k_chan_recv(uint32_t ep_id, uint32_t *out_tag, void *out_buf, uint32_t cap, uint32_t *out_len);
void xuos_k_chan_release(uint32_t ep_id);
uint32_t xuos_k_chan_signals(uint32_t ep_id, uint32_t *out_pending);

uint32_t xuos_k_proc_active_count(void);
int xuos_k_proc_spawn(const char *name, uint32_t name_len, uint32_t *out_pid);
int xuos_k_proc_exit(uint32_t pid, int32_t exit_code);
int xuos_k_proc_grant_chan(uint32_t pid, uint32_t ep_id);
int xuos_k_xex_validate_header(const void *buf, uint32_t buf_len, uint32_t expect_abi, uint32_t out8[8]);
bool xuos_k_xex_verify_page(const void *buf, uint32_t page_off, uint32_t digest_off);
int xuos_k_mpu_check_wx(uint32_t text_base, uint32_t text_size, uint32_t data_base, uint32_t data_size);

/* Hook provided by the OS layer (xuos_tasks.c) or default esp_timer fallback. */
void xuos_k_set_tick_provider(uint64_t (*fn)(void));

#ifdef __cplusplus
}
#endif
