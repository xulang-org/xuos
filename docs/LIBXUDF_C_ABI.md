# `libxudf` C ABI & Cross-OS Driver Compatibility Contract (XUOS v0.57+)

> Authoritative frozen Ring-3 driver ABI shared by Native XuCore DriverHosts (`XuDF`), LinuxKPI (`libxudf_linuxkpi`), Windows WDM/NDIS/StorPort (`libxudf_windrv`), and macOS DriverKit/IOKit (`libxudf_dkit`) user-space hosts.
>
> **Implementation Status (P8.2 / P9.3)**:
> - **Implemented & QEMU-verified in-kernel**: `OBJ_DRVHOST` generational capability handles (`xkernel/handle.xu`), software-enforced per-host `DrvHostIommuTable` IOVA apertures & DMA byte-budget accounting (`drivers/iommu_msix.xu`, `drivers/drvhost.xu`), `XU_SYS_DRV_*` capability syscalls (`0x030000A0..0x030000AA`, rejecting raw `host_id`), capability-gated `DRV_CAP_RIGHT_DMA_BUS_DIRECT` identity-mapped PCI bus-master DMA with mandatory PCI Command Bus-Master quiesce on fault/exit/revocation (`proc/user_syscall.xu`), bounce-buffer DMA sync with `mfence`, and Windows PE32+ `.sys` IAT/MMIO capability bridge (`bridge/windows/win_drvhost.xu`, verified via `windrvtest`).
> - **Implemented & QEMU-verified Ring-3 `libxudf` DriverHosts**: Standalone freestanding C static archive [`build/libxudf.a`](../libxudf/src/xudf_x64.c) ([`libxudf/include/xudf.h`](../libxudf/include/xudf.h)), Ring-3 ELF64 capability verifier [`/bin/drvhost_c.elf`](../libxudf/examples/drvhost_c.c) (`drvhosttest`), and **real PCI VirtIO-RNG hardware Ring-3 DriverHost [`/bin/virtio_rng_drv.elf`](../libxudf/examples/virtio_rng_drvhost.c)** (`hwdrvtest`), which walks real PCI capabilities, maps bounded Modern MMIO BAR4 (while denied MSI-X BAR1 / OOB MMIO / BAR writes), executes real PCI Bus-Master DMA virtqueue descriptors over `WaitSet` + real MSI-X vector `0x52`, serves `UserClassProxy` `"hwrng0-r3"`, and verifies Ring-3 `#PF` crash containment -> PCI Bus-Master quiesce -> kernel fallback reclaim. External LinuxKPI (`.ko`) / macOS DriverKit (`.dext`) user-space shims remain out-of-tree targets consuming this same ABI.

---

## 1. Architecture Summary

```
  +----------------------+  +----------------------+  +----------------------+
  | Linux Driver (.ko)   |  | Windows Driver (.sys)|  | macOS Dext (.dext)   |
  | (LinuxKPI / VirtIO / |  | (PE32+ NATIVE IAT -> |  | (DriverKit / Mach /  |
  |  VFIO / UIO shims)   |  |  WINDRV_SYS_CLASS)   |  |  IODataQueue shims)  |
  +----------+-----------+  +----------+-----------+  +----------+-----------+
             |                         |                         |
             +-------------------------+-------------------------+
                                       v
                 libxudf.a (15-function frozen Ring-3 C ABI)
                                       |
      XU_SYS_DRV_* (0x030000A0..0x030000A5) + XU_SYS_WAITSET / CHANNEL / RING
                                       v
  +--------------------------------------------------------------------------+
  | XUOS Kernel: DevMgr + DriverHost Capability Supervisor + Borrowed MMIO   |
  | (VMM_PAGE_MMIO_BORROWED UC, Contiguous DMA, BDF-Scoped PCI, WaitSet IRQ) |
  +--------------------------------------------------------------------------+
```

---

## 2. Kernel Capability Syscalls (`#xuos/xkernel`)

| Syscall Constant | Number | Arguments `(a0, a1, a2, a3, a4)` | Capability Required |
|---|---|---|---|
| `XU_SYS_DRV_MAP_MMIO` | `0x030000A0` | `(drv_h, phys_addr, len, flags, 0)` | `OBJ_DRVHOST(RIGHT_MAP)` + `DRV_CAP_RIGHT_MMIO_RW` + `[mmio_base, mmio_base + mmio_size)` |
| `XU_SYS_DRV_ALLOC_DMA` | `0x030000A1` | `(drv_h, len, out_iova_uptr, flags, 0)` | `OBJ_DRVHOST(RIGHT_MAP \| RIGHT_WRITE)` + `DRV_CAP_RIGHT_DMA_MAP` (+ `DRV_CAP_RIGHT_DMA_BUS_DIRECT` if `XUDF_DMA_BUS_DIRECT`) + `IommuDomain` aperture (`0 < len <= 1 MiB`) |
| `XU_SYS_DRV_PCI_CFG` | `0x030000A2` | `(drv_h, bdf, reg_off, is_write, val)` | `OBJ_DRVHOST(RIGHT_READ [\| RIGHT_WRITE])` + `DRV_CAP_RIGHT_PCI_CFG` + exact `DeviceNode.bus_addr == bdf` |
| `XU_SYS_DRV_IRQ_ACK` | `0x030000A3` | `(drv_h, irq_vec, 0, 0, 0)` | `OBJ_DRVHOST(RIGHT_WAIT)` + `DRV_CAP_RIGHT_IRQ_WAIT` + `grant.irq_vec == irq_vec` |
| `XU_SYS_DRV_HEARTBEAT` | `0x030000A4` | `(drv_h, 0, 0, 0, 0)` | `OBJ_DRVHOST(RIGHT_WRITE)` + active `DriverHost` (`HOST_RUNNING`) |
| `XU_SYS_DRV_INFO` | `0x030000A5` | `(drv_h, out_info_uptr, 0, 0, 0)` | `OBJ_DRVHOST(RIGHT_READ)` on non-revoked `DriverHost` |
| `XU_SYS_DRV_FREE_DMA` | `0x030000A6` | `(drv_h, va, len, 0, 0)` | `OBJ_DRVHOST(RIGHT_MAP \| RIGHT_WRITE)` + matching active `DrvDmaBuf` (`iommu_unmap` + `vmm_unmap`) |
| `XU_SYS_DRV_DMA_SYNC` | `0x030000A7` | `(drv_h, iova, user_buf, len, dir)` | `OBJ_DRVHOST(RIGHT_WRITE/READ)` + `global_drvhost_iommu_translate(RW)` + `mfence` |
| `XU_SYS_DRV_UNMAP_MMIO` | `0x030000A8` | `(drv_h, va, len, 0, 0)` | `OBJ_DRVHOST(RIGHT_MAP)` + all PTEs carry `VMM_PAGE_MMIO_BORROWED` |
| `XU_SYS_DRV_PROXY_REG` | `0x030000A9` | `(drv_h, dev_class, chan_h, name_ptr, name_len)` | `OBJ_DRVHOST(RIGHT_WRITE)` + `OBJ_CHANNEL(RIGHT_READ\|RIGHT_WRITE)` + `DRV_CAP_RIGHT_IPC_SERVE` |
| `XU_SYS_DRV_IRQ_BIND` | `0x030000AA` | `(drv_h, ws_h, irq_vec, key, 0)` | `OBJ_DRVHOST(RIGHT_WAIT)` + `OBJ_WAITSET(RIGHT_WRITE)` + `grant.irq_vec == irq_vec` |

### `XuDrvHostInfo` (`@repr("C")`, 32 bytes)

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

### Page Ownership & Crash Containment Invariants

1. **Borrowed MMIO PTEs (`VMM_PAGE_MMIO_BORROWED = 0x400`)**: `XU_SYS_DRV_MAP_MMIO` maps hardware BAR frames with `VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER | VMM_PAGE_PCD | VMM_PAGE_PWT | VMM_PAGE_MMIO_BORROWED | NX`. `vmm_destroy_user_pml4`, `vmm_unmap_and_free_range`, `vmm_move_user_range`, and `vmm_clone_pt_cow` never call `pmm_free_frame` or `pmm_ref_inc` on borrowed hardware MMIO pages.
2. **PCI Config Write Guard**: Ring-3 writes to offset `0x00` (Vendor/Device ID) and offsets `0x10..0x24` (BAR0..BAR5) return `KERR_ACCESS_DENIED` (`-4`), preventing user-space drivers from reprogramming physical BAR apertures.
3. **Quarantine Revocation**: When `global_drvhost_report_crash` transitions a host to `HOST_QUARANTINED` (or `drvhost_revoke_and_cleanup` / watchdog trips), `revoked` is set, `grant.active` is cleared, `grant.rights` becomes `0`, the host's `DrvHostIommuTable` domain and all IOVA mappings are destroyed, every bound `UserClassProxy` is marked `active = false, quarantined = true`, and raw integer `host_id` values are rejected with `KERR_BAD_HANDLE` across all `XU_SYS_DRV_*` syscalls.

---

## 3. Frozen `libxudf` C ABI (`libxudf/include/xudf.h`)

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

## 4. Cross-OS Driver Mapping Tables

### 4.1 Linux (`LinuxKPI` + VirtIO/VFIO/UIO) -> `libxudf`

| Linux Kernel API | XUOS `libxudf` Mapping | Notes |
|---|---|---|
| `pci_iomap` / `ioremap` | `xudf_map_mmio(host_id, bar_pa, len, 0)` | UC (`PCD|PWT`) + `MMIO_BORROWED` |
| `iounmap` | `xudf_unmap_mmio(host_id, va, len)` | Unmaps PTEs without freeing BAR PA |
| `dma_alloc_coherent` | `xudf_alloc_dma(host_id, len, &dma_handle)` | Zeroed contiguous frames via `pmm_alloc_contiguous` |
| `dma_free_coherent` | `xudf_free_dma(host_id, cpu_addr, len)` | Returns owned DMA frames to PMM |
| `pci_read_config_dword` | `xudf_pci_cfg_read32` | Scoped to host `DeviceNode.bus_addr` |
| `pci_write_config_dword` | `xudf_pci_cfg_write32` | Command/status/MSI OK; VID/DID/BARs denied |
| `request_irq` / MSI-X wait | `xudf_irq_bind` + `xudf_waitset_poll` | Top-half / WaitSet `SIG_IRQ` + `xudf_irq_ack` |
| `readl` / `writel` | Direct volatile MMIO access on `xudf_map_mmio` VA | Zero-syscall fast path after BAR map |
| `struct block_device` / `net_device` | `xudf_proxy_register` -> `UserClassProxy` + `XuChannel` | Quarantined automatically on host fault |

### 4.2 Windows (`WinDrvHost`: PE32+ `.sys` `WINDRV_SYS_CLASS = 0x05000000`) -> `libxudf` + `nt_env`

| Windows `.sys` Import (`ntoskrnl.exe` / `hal.dll` / `ndis.sys` / `storport.sys`) | XUOS Kernel Bridge | Behavior |
|---|---|---|
| `DbgPrint` | `windrv_syscall_dispatch` (`serial_puts`) | Prints bounded format string to kernel console |
| `RtlInitUnicodeString` | In-place `UNICODE_STRING` helper / syscall | Populates `Length`/`MaximumLength`/`Buffer` |
| `IoCreateDevice` | `nt_env` `\Device\<Name>` registration | Exposes device object in NT namespace (`dosdev`) |
| `IoCreateSymbolicLink` | `nt_env` `\??\<SymName>` symlink registration | Exposes Win32 `\\.\<SymName>` path |
| `IoDeleteDevice` / `IoDeleteSymbolicLink` | `nt_env` removal | Cleans up test/driver NT namespace entries |
| `ExAllocatePool2` / `ExAllocatePoolWithTag` | `sys_mmap_anon` + demand-zero pages | Allocates RW+NX user heap pages |
| `ExFreePoolWithTag` | `sys_munmap_anon` | Unmaps pool allocation cleanly |
| `MmMapIoSpace` | `drv_sys_map_mmio` | Capability-checked UC+`MMIO_BORROWED` BAR mapping |
| `MmUnmapIoSpace` | `vmm_unmap_and_free_range` | Safe unmap without freeing BAR frame |
| `MmAllocateContiguousMemory` | `drv_sys_alloc_dma` | Contiguous zeroed DMA pages (`DRV_CAP_RIGHT_DMA_MAP`) |
| `KeStallExecutionProcessor` | `arch.tsc_pause` / PIT tick wait | Microsecond spin delay |
| `NdisMRegisterMiniportDriver` | Registers `UserClassProxy` (`DRV_CLASS_NET`) or WinDrv miniport slot | Bridges NDIS 6 miniport into `ClassOps` / `DrvHost` |
| `StorPortInitialize` | Registers `UserClassProxy` (`DRV_CLASS_STORAGE`) / WinDrv storport slot | Bridges StorPort miniport into `ClassOps` / `nt_env` |

### 4.3 macOS (`DriverKit` / `IOKit` `.dext`) -> `libxudf` + `bridge/macos/iokit.xu`

| DriverKit / IOKit Class API | XUOS `libxudf` / `iokit.xu` Mapping | Notes |
|---|---|---|
| `IOPCIDevice::MemoryAccess` / `IOMemoryDescriptor` | `xudf_map_mmio` + `xudf_alloc_dma` | Shared `VMM_PAGE_MMIO_BORROWED` & DMA contract |
| `IOPCIDevice::ConfigurationRead32` | `xudf_pci_cfg_read32` | Same `XU_SYS_DRV_PCI_CFG` enforcement |
| `IOInterruptDispatchSource` | `xudf_irq_bind` + `xudf_waitset_poll` + `xudf_irq_ack` | Matches XNU `kqueue` / XuCore `WaitSet` |
| `IOUserClient` / `IODataQueue` | `xudf_proxy_register` + `iokit.xu` `IOService` plane | Unifies `ioreg` & `drvctl` state transitions |

## 5. Multi-Class Ring-3 / EL0 DriverHosts, ARM64 Parity & XUNP (`P10.4`)

1. **Class Proxy Constants (`XUDF_CLASS_*`)**:
   - `libxudf/include/xudf.h` exports `XUDF_CLASS_STORAGE=2`, `XUDF_CLASS_DISPLAY=3`, `XUDF_CLASS_INPUT=4`, `XUDF_CLASS_NET=5`, `XUDF_CLASS_AUDIO=6`, `XUDF_CLASS_CRYPTO_RNG=7` matching `#xuos/drivers` `DRV_CLASS_*` (`xudf_proxy_register()`).
2. **AArch64 EL0 `libxudf` Implementation (`libxudf/src/xudf_arm64.c` -> `build/arm64/libxudf_arm64.a`)**:
   - Uses `aarch64-linux-gnu-gcc` (`-ffreestanding -nostdlib`) with AArch64 `svc #0` syscall ABI (`x8` syscall number, `x0..x4` args, return in `x0`).
   - Backed in EL1 by `arch/arm64/proc/drvhost_arm64.xu` (`XU_SYS_DRV_MAP_MMIO..XU_SYS_DRV_IRQ_BIND`), supporting QEMU `virt` `0x200`-aligned VirtIO-MMIO sub-page BARs mapped into private EL0 pages as `MAIR AttrIndx=1` (`Device-nGnRE` + `UXN` + `PTE_SW_MMIO_BORROWED`) and `IOMMU_BACKEND_ARM_SMMU_V3` (`global_drvhost_iommu_create_domain_ex`) bounce-buffer & bus-direct DMA isolation.
   - `a64_os_trap_handler` contains EL0 Data Aborts (`ec=0x24`), quiesces VirtIO-MMIO (`STATUS=0`), quarantines the proxy, closes channel peer, destroys the SMMUv3 domain, unmaps borrowed MMIO/DMA without double-freeing MMIO frames, and cleanly reclaims kernel drivers (`leak=0`).
3. **Reference Multi-Class DriverHost Binaries**:
   - **x86_64 (`libxudf/examples/virtio_multi_drvhost.c` -> `/bin/virtio_drvhost.elf`)**: Exercises `virtio-net-pci` (SLIRP ARP `10.0.2.15 -> 10.0.2.2`), `virtio-blk-pci` (`MDRV_TAG_ARMED`/`MDRV_TAG_GO` XuFS sync handshake + sector-0 `"XUFS"` verify), `nvme-pcie` (Admin Identify `"xuos0"` + I/O read MBR `0xAA55`), `virtio-gpu-pci` (2D resource + scanout flush), and `virtio-tablet-pci` (`EV_ABS` config probe) at CPL=3.
   - **AArch64 (`libxudf/examples/virtio_arm64_drvhost.c` -> `/bin/virtio_drvhost_arm64.elf`)**: Exercises `virtio-mmio-net`, `virtio-mmio-blk1`, `virtio-mmio-gpu2d`, `virtio-mmio-touch`, and `virtio-mmio-rng` (plus deliberate EL0 crash containment) at EL0 with SMMUv3 bounce checks (`OOB` / `RO` fault trapping + capability attenuation).
