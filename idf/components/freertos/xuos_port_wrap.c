#include "xuos_freertos_priv.h"

extern void __real_vPortTaskPinToCore(StaticTask_t *task, int coreid);

void IRAM_ATTR __wrap_vPortTaskPinToCore(StaticTask_t *task, int coreid)
{
    __real_vPortTaskPinToCore(task, coreid);
    uint32_t tid = xuos_tcb_tid(task);
    if (tid != 0U) {
        uint8_t aff = (coreid >= 0 && coreid < configNUMBER_OF_CORES) ? (uint8_t)coreid : XUOS_CORE_ANY;
        xuos_k_task_set_affinity(tid, aff);
    }
}
