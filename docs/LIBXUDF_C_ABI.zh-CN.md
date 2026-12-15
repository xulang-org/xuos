# `libxudf` C ABI 与跨系统驱动兼容契约（XUOS v0.57+）

> 原生 XuCore 驱动宿主（`XuDF`）、LinuxKPI（`libxudf_linuxkpi`）、Windows WDM/NDIS/StorPort（`libxudf_windrv`）与 macOS DriverKit/IOKit（`libxudf_dkit`）用户态宿主共同遵循的权威冻结 Ring-3 驱动 ABI。
>
> **实现状态（P8.2 / P9.3）**：
> - **内核态已实现并经 QEMU 验证**：`OBJ_DRVHOST` 代数能力句柄（`xkernel/handle.xu`）、软件强制的每宿主 `DrvHostIommuTable` IOVA 孔径与 DMA 字节预算记账（`drivers/iommu_msix.xu`、`drivers/drvhost.xu`）、`XU_SYS_DRV_*` 能力系统调用（`0x030000A0..0x030000AA`，拒绝原始 `host_id`）、受能力门控的 `DRV_CAP_RIGHT_DMA_BUS_DIRECT` 恒等映射 PCI 总线主控 DMA（在故障/退出/吊销时强制清除 PCI Command Bus-Master 静默硬件，`proc/user_syscall.xu`）、带 `mfence` 的弹跳缓冲（bounce-buffer）DMA 同步，以及 Windows PE32+ `.sys` IAT/MMIO 能力桥接（`bridge/windows/win_drvhost.xu`，通过 `windrvtest` 验证）。
> - **Ring-3 `libxudf` 驱动宿主已实现并经 QEMU 验证**：独立 freestanding C 静态库 [`build/libxudf.a`](../libxudf/src/xudf_x64.c)（[`libxudf/include/xudf.h`](../libxudf/include/xudf.h)）、Ring-3 ELF64 能力验证器 [`/bin/drvhost_c.elf`](../libxudf/examples/drvhost_c.c)（`drvhosttest`），以及 **真实 PCI VirtIO-RNG 硬件 Ring-3 驱动宿主 [`/bin/virtio_rng_drv.elf`](../libxudf/examples/virtio_rng_drvhost.c)**（`hwdrvtest`）——遍历真实 PCI 能力链表、映射有界 Modern MMIO BAR4（同时拒绝 MSI-X BAR1 / 越界 MMIO / BAR 写入）、通过 `WaitSet` + 真实 MSI-X 向量 `0x52` 执行真实 PCI 总线主控 DMA 虚拟队列描述符、服务 `UserClassProxy` `"hwrng0-r3"`，并验证 Ring-3 `#PF` 崩溃隔离 -> PCI 总线主控静默 -> 内核回退收回闭环。外部 LinuxKPI（`.ko`）与 macOS DriverKit（`.dext`）用户态垫片作为仓库外目标复用同一套 ABI。

---

## 1. 架构摘要

```
  +----------------------+  +----------------------+  +----------------------+
  | Linux 驱动 (.ko)     |  | Windows 驱动 (.sys)  |  | macOS Dext (.dext)   |
  | (LinuxKPI / VirtIO / |  | (PE32+ 原生 IAT ->   |  | (DriverKit / Mach /  |
  |  VFIO / UIO 垫片)    |  |  WINDRV_SYS_CLASS)   |  |  IODataQueue 垫片)   |
  +----------+-----------+  +----------+-----------+  +----------+-----------+
             |                         |                         |
             +-------------------------+-------------------------+
                                       v
                 libxudf.a（15+ 函数的冻结 Ring-3 C ABI）
                                       |
      XU_SYS_DRV_* (0x030000A0..0x030000AA) + XU_SYS_WAITSET / CHANNEL / RING
                                       v
  +--------------------------------------------------------------------------+
  | XUOS 内核：DevMgr + DriverHost 能力监督器 + 借用 MMIO                    |
  | (VMM_PAGE_MMIO_BORROWED UC、连续 DMA、BDF 限域 PCI、WaitSet IRQ)         |
  +--------------------------------------------------------------------------+
```

---

## 2. 内核能力系统调用（`#xuos/xkernel`）

| 系统调用常量 | 调用号 | 参数 `(a0, a1, a2, a3, a4)` | 所需能力 |
|---|---|---|---|
| `XU_SYS_DRV_MAP_MMIO` | `0x030000A0` | `(drv_h, phys_addr, len, flags, 0)` | `OBJ_DRVHOST(RIGHT_MAP)` + `DRV_CAP_RIGHT_MMIO_RW` + `[mmio_base, mmio_base + mmio_size)` |
| `XU_SYS_DRV_ALLOC_DMA` | `0x030000A1` | `(drv_h, len, out_iova_uptr, flags, 0)` | `OBJ_DRVHOST(RIGHT_MAP \| RIGHT_WRITE)` + `DRV_CAP_RIGHT_DMA_MAP`（若指定 `XUDF_DMA_BUS_DIRECT` 还需 `DRV_CAP_RIGHT_DMA_BUS_DIRECT`）+ `IommuDomain` 孔径（`0 < len <= 1 MiB`） |
| `XU_SYS_DRV_PCI_CFG` | `0x030000A2` | `(drv_h, bdf, reg_off, is_write, val)` | `OBJ_DRVHOST(RIGHT_READ [\| RIGHT_WRITE])` + `DRV_CAP_RIGHT_PCI_CFG` + 精确匹配 `DeviceNode.bus_addr == bdf` |
| `XU_SYS_DRV_IRQ_ACK` | `0x030000A3` | `(drv_h, irq_vec, 0, 0, 0)` | `OBJ_DRVHOST(RIGHT_WAIT)` + `DRV_CAP_RIGHT_IRQ_WAIT` + `grant.irq_vec == irq_vec` |
| `XU_SYS_DRV_HEARTBEAT` | `0x030000A4` | `(drv_h, 0, 0, 0, 0)` | `OBJ_DRVHOST(RIGHT_WRITE)` + 活跃 `DriverHost`（`HOST_RUNNING`） |
| `XU_SYS_DRV_INFO` | `0x030000A5` | `(drv_h, out_info_uptr, 0, 0, 0)` | 非吊销 `DriverHost` 上的 `OBJ_DRVHOST(RIGHT_READ)` |
| `XU_SYS_DRV_FREE_DMA` | `0x030000A6` | `(drv_h, va, len, 0, 0)` | `OBJ_DRVHOST(RIGHT_MAP \| RIGHT_WRITE)` + 匹配的活跃 `DrvDmaBuf`（`iommu_unmap` + `vmm_unmap`） |
| `XU_SYS_DRV_DMA_SYNC` | `0x030000A7` | `(drv_h, iova, user_buf, len, dir)` | `OBJ_DRVHOST(RIGHT_WRITE/READ)` + `global_drvhost_iommu_translate(RW)` + `mfence` |
| `XU_SYS_DRV_UNMAP_MMIO` | `0x030000A8` | `(drv_h, va, len, 0, 0)` | `OBJ_DRVHOST(RIGHT_MAP)` + 全部 PTE 均带有 `VMM_PAGE_MMIO_BORROWED` |
| `XU_SYS_DRV_PROXY_REG` | `0x030000A9` | `(drv_h, dev_class, chan_h, name_ptr, name_len)` | `OBJ_DRVHOST(RIGHT_WRITE)` + `OBJ_CHANNEL(RIGHT_READ\|RIGHT_WRITE)` + `DRV_CAP_RIGHT_IPC_SERVE` |
| `XU_SYS_DRV_IRQ_BIND` | `0x030000AA` | `(drv_h, ws_h, irq_vec, key, 0)` | `OBJ_DRVHOST(RIGHT_WAIT)` + `OBJ_WAITSET(RIGHT_WRITE)` + `grant.irq_vec == irq_vec` |

### `XuDrvHostInfo`（`@repr("C")`，32 字节）

```c
typedef struct xu_drv_host_info {
    uint64_t mmio_base;
    uint64_t mmio_size;
    uint32_t rights;
    uint32_t pci_bdf;    /* (bus << 16) | (dev << 8) | func */
    uint16_t host_id;
    uint16_t dev_id;
    uint16_t irq_vec;
    uint8_t  state;      /* HOST_STOPPED=0..HOST_QUARANTINED=4 */
    uint8_t  isolation;  /* INPROC=0, PMP=1, USER_HOST=2 */
} xu_drv_host_info_t;
```

### 页所有权与崩溃隔离不变量

1. **借用 MMIO 页表项（`VMM_PAGE_MMIO_BORROWED = 0x400`）**：`XU_SYS_DRV_MAP_MMIO` 使用 `VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER | VMM_PAGE_PCD | VMM_PAGE_PWT | VMM_PAGE_MMIO_BORROWED | NX` 映射硬件 BAR 页帧。`vmm_destroy_user_pml4`、`vmm_unmap_and_free_range`、`vmm_move_user_range` 与 `vmm_clone_pt_cow` 绝不会对借用的硬件 MMIO 页调用 `pmm_free_frame` 或 `pmm_ref_inc`。
2. **PCI 配置空间写守卫**：Ring-3 向偏移 `0x00`（Vendor/Device ID）与偏移 `0x10..0x24`（BAR0..BAR5）执行写操作时返回 `KERR_ACCESS_DENIED`（`-4`），防止用户态驱动篡改物理 BAR 孔径。
3. **故障隔离吊销（Quarantine Revocation）**：当 `global_drvhost_report_crash` 将宿主切换至 `HOST_QUARANTINED`（或触发 `drvhost_revoke_and_cleanup` / 看门狗超时）时，内核置位 `revoked`、清除 `grant.active`、将 `grant.rights` 归 `0`、销毁该宿主的 `DrvHostIommuTable` 域及全部 IOVA 映射、将所有已绑定的 `UserClassProxy` 标记为 `active = false, quarantined = true`，并在全部 `XU_SYS_DRV_*` 系统调用中以 `KERR_BAD_HANDLE` 拒绝原始整数 `host_id` 访问。

---

## 3. 冻结 `libxudf` C ABI（`libxudf/include/xudf.h`）

```c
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
void    xudf_exit(uint64_t code);
```

---

## 4. 跨生态驱动映射表

### 4.1 Linux（`LinuxKPI` + VirtIO/VFIO/UIO）-> `libxudf`

| Linux 内核 API | XUOS `libxudf` 映射 | 说明 |
|---|---|---|
| `pci_iomap` / `ioremap` | `xudf_map_mmio(host_id, bar_pa, len, 0)` | 非缓存 UC（`PCD\|PWT`）+ `MMIO_BORROWED` |
| `iounmap` | `xudf_unmap_mmio(host_id, va, len)` | 仅解除 PTE 映射，不释放 BAR 物理地址 |
| `dma_alloc_coherent` | `xudf_alloc_dma(host_id, len, &dma_handle)` | 通过 `pmm_alloc_contiguous` 分配清零连续物理帧 |
| `dma_free_coherent` | `xudf_free_dma(host_id, cpu_addr, len)` | 将自有 DMA 物理帧归还 PMM |
| `pci_read_config_dword` | `xudf_pci_cfg_read32` | 限域至宿主 `DeviceNode.bus_addr` |
| `pci_write_config_dword` | `xudf_pci_cfg_write32` | 允许命令/状态/MSI 寄存器；禁止写 VID/DID/BAR |
| `request_irq` / MSI-X 等待 | `xudf_irq_bind` + `xudf_waitset_poll` | 上半部 / WaitSet `SIG_IRQ` + `xudf_irq_ack` |
| `readl` / `writel` | 在 `xudf_map_mmio` 返回的 VA 上直接 volatile 访问 | 完成 BAR 映射后实现零系统调用快路径 |
| `struct block_device` / `net_device` | `xudf_proxy_register` -> `UserClassProxy` + `XuChannel` | 宿主发生故障时自动隔离（Quarantine） |

### 4.2 Windows（`WinDrvHost`：PE32+ `.sys` `WINDRV_SYS_CLASS = 0x05000000`）-> `libxudf` + `nt_env`

| Windows `.sys` 导入（`ntoskrnl.exe` / `hal.dll` / `ndis.sys` / `storport.sys`） | XUOS 内核桥接 | 行为说明 |
|---|---|---|
| `DbgPrint` | `windrv_syscall_dispatch`（`serial_puts`） | 向内核控制台打印受限长度格式化字符串 |
| `RtlInitUnicodeString` | 原地 `UNICODE_STRING` 辅助函数 / 系统调用 | 填充 `Length` / `MaximumLength` / `Buffer` |
| `IoCreateDevice` | `nt_env` `\Device\<Name>` 注册 | 在 NT 命名空间（`dosdev`）暴露设备对象 |
| `IoCreateSymbolicLink` | `nt_env` `\??\<SymName>` 符号链接注册 | 暴露 Win32 `\\.\<SymName>` 路径 |
| `IoDeleteDevice` / `IoDeleteSymbolicLink` | `nt_env` 移除 | 清理测试/驱动的 NT 命名空间条目 |
| `ExAllocatePool2` / `ExAllocatePoolWithTag` | `sys_mmap_anon` + 按需清零页 | 分配 RW+NX 用户态堆页 |
| `ExFreePoolWithTag` | `sys_munmap_anon` | 干净解除池内存映射 |
| `MmMapIoSpace` | `drv_sys_map_mmio` | 经能力校验的 UC + `MMIO_BORROWED` BAR 映射 |
| `MmUnmapIoSpace` | `vmm_unmap_and_free_range` | 安全解除映射而不释放 BAR 物理帧 |
| `MmAllocateContiguousMemory` | `drv_sys_alloc_dma` | 连续清零 DMA 页（`DRV_CAP_RIGHT_DMA_MAP`） |
| `KeStallExecutionProcessor` | `arch.tsc_pause` / PIT 滴答等待 | 微秒级自旋延时 |
| `NdisMRegisterMiniportDriver` | 注册 `UserClassProxy`（`DRV_CLASS_NET`）或 WinDrv 微端口槽位 | 将 NDIS 6 微端口桥接至 `ClassOps` / `DrvHost` |
| `StorPortInitialize` | 注册 `UserClassProxy`（`DRV_CLASS_STORAGE`）或 WinDrv StorPort 槽位 | 将 StorPort 微端口桥接至 `ClassOps` / `nt_env` |

### 4.3 macOS（`DriverKit` / `IOKit` `.dext`）-> `libxudf` + `bridge/macos/iokit.xu`

| DriverKit / IOKit 类 API | XUOS `libxudf` / `iokit.xu` 映射 | 说明 |
|---|---|---|
| `IOPCIDevice::MemoryAccess` / `IOMemoryDescriptor` | `xudf_map_mmio` + `xudf_alloc_dma` | 共用 `VMM_PAGE_MMIO_BORROWED` 与 DMA 契约 |
| `IOPCIDevice::ConfigurationRead32` | `xudf_pci_cfg_read32` | 共用 `XU_SYS_DRV_PCI_CFG` 限域校验 |
| `IOInterruptDispatchSource` | `xudf_irq_bind` + `xudf_waitset_poll` + `xudf_irq_ack` | 对齐 XNU `kqueue` / XuCore `WaitSet` |
| `IOUserClient` / `IODataQueue` | `xudf_proxy_register` + `iokit.xu` `IOService` 平面 | 统一 `ioreg` 与 `drvctl` 状态流转 |

## 5. 多类 Ring-3 / EL0 驱动宿主、ARM64 对等与 XUNP（`P10.4`）

1. **设备类代理常量（`XUDF_CLASS_*`）**：
   - `libxudf/include/xudf.h` 导出 `XUDF_CLASS_STORAGE=2`、`XUDF_CLASS_DISPLAY=3`、`XUDF_CLASS_INPUT=4`、`XUDF_CLASS_NET=5`、`XUDF_CLASS_AUDIO=6`、`XUDF_CLASS_CRYPTO_RNG=7`，与 `#xuos/drivers` 的 `DRV_CLASS_*` 精确对齐（用于 `xudf_proxy_register()`）。
2. **AArch64 EL0 `libxudf` 实现（`libxudf/src/xudf_arm64.c` -> `build/arm64/libxudf_arm64.a`）**：
   - 使用 `aarch64-linux-gnu-gcc`（`-ffreestanding -nostdlib`）配合 AArch64 `svc #0` 系统调用 ABI（`x8` 为系统调用号，`x0..x4` 为参数，返回值位于 `x0`）。
   - 由 EL1 侧 `arch/arm64/proc/drvhost_arm64.xu`（`XU_SYS_DRV_MAP_MMIO..XU_SYS_DRV_IRQ_BIND`）提供支撑，支持 QEMU `virt` 平台 `0x200` 子页对齐的 VirtIO-MMIO BAR，以 `MAIR AttrIndx=1`（`Device-nGnRE` + `UXN` + `PTE_SW_MMIO_BORROWED`）映射进私有 EL0 页表，并经 `IOMMU_BACKEND_ARM_SMMU_V3`（`global_drvhost_iommu_create_domain_ex`）执行弹跳缓冲与总线直通 DMA 隔离。
   - `a64_os_trap_handler` 捕获 EL0 数据中止（`ec=0x24`），静默 VirtIO-MMIO（`STATUS=0`）、隔离代理、关闭通道对端、销毁 SMMUv3 域、解除借用 MMIO/DMA 映射而不重复释放 MMIO 物理帧，并干净收回内核驱动（`leak=0`）。
3. **参考多类驱动宿主二进制程序**：
   - **x86_64（`libxudf/examples/virtio_multi_drvhost.c` -> `/bin/virtio_drvhost.elf`）**：在 CPL=3 下实测运行 `virtio-net-pci`（SLIRP ARP `10.0.2.15 -> 10.0.2.2`）、`virtio-blk-pci`（`MDRV_TAG_ARMED`/`MDRV_TAG_GO` XuFS 同步握手 + 扇区 0 `"XUFS"` 校验）、`nvme-pcie`（Admin Identify `"xuos0"` + I/O 读取 MBR `0xAA55`）、`virtio-gpu-pci`（2D 资源 + 扫描输出刷新）以及 `virtio-tablet-pci`（`EV_ABS` 配置探测）。
   - **AArch64（`libxudf/examples/virtio_arm64_drvhost.c` -> `/bin/virtio_drvhost_arm64.elf`）**：在 EL0 下实测运行 `virtio-mmio-net`、`virtio-mmio-blk1`、`virtio-mmio-gpu2d`、`virtio-mmio-touch` 与 `virtio-mmio-rng`（外加主动触发的 EL0 崩溃隔离测试），并通过 SMMUv3 边界检查（`OOB` / `RO` 故障捕获 + 能力衰减）。
