# `libxudf` C ABI & Cross-OS Driver Compatibility Contract (XUOS v0.57+)

> Authoritative frozen Ring-3 driver ABI shared by Native XuCore DriverHosts (`XuDF`), LinuxKPI (`libxudf_linuxkpi`), Windows WDM/NDIS/StorPort (`libxudf_windrv`), and macOS DriverKit/IOKit (`libxudf_dkit`) user-space hosts.
>
> **Implementation Status (`v0.63.0`)**:
> - **Implemented & QEMU-verified in-kernel**: `XU_SYS_DRV_*` capability syscalls (`0x030000A0..0x030000A5`), `DevMgr` device tree & lifecycle callbacks (`drivers/devmgr.xu`), `DriverHost` supervision & restart backoff (`drivers/drvhost.xu`), and Windows PE32+ `.sys` IAT/MMIO capability bridge (`bridge/windows/win_drvhost.xu`, verified via `windrvtest` in `verify_qemu.py`).
> - **Planned / External User-Space Targets**: Standalone `libxudf.a` static C archive and external LinuxKPI (`.ko`) / macOS DriverKit (`.dext`) user-space host shims live outside the kernel build and are not yet linked into this repository.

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
| `XU_SYS_DRV_MAP_MMIO` | `0x030000A0` | `(host_id, phys_addr, len, flags)` | `DRV_CAP_RIGHT_MMIO_RW` + `[mmio_base, mmio_base + mmio_size)` |
| `XU_SYS_DRV_ALLOC_DMA` | `0x030000A1` | `(host_id, len, out_paddr_uptr, 0, 0)` | `DRV_CAP_RIGHT_DMA_MAP` (`0 < len <= 1 MiB`) |
| `XU_SYS_DRV_PCI_CFG` | `0x030000A2` | `(host_id, bdf, reg_off, is_write, val)` | `DRV_CAP_RIGHT_PCI_CFG` + exact `DeviceNode.bus_addr == bdf` |
| `XU_SYS_DRV_IRQ_ACK` | `0x030000A3` | `(host_id, irq_vec, 0, 0, 0)` | `DRV_CAP_RIGHT_IRQ_WAIT` + `grant.irq_vec == irq_vec` |
| `XU_SYS_DRV_HEARTBEAT` | `0x030000A4` | `(host_id, 0, 0, 0, 0)` | Active `DriverHost` (`HOST_RUNNING`) |
| `XU_SYS_DRV_INFO` | `0x030000A5` | `(host_id, out_info_uptr, 0, 0, 0)` | Valid registered `DriverHost` |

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
3. **Quarantine Revocation**: When `global_drvhost_report_crash` transitions a host to `HOST_QUARANTINED` (or trips watchdog budget), `grant.active` is cleared, `grant.rights` becomes `0`, and every bound `UserClassProxy` is marked `active = false, quarantined = true`.

---

## 3. Frozen 15-Function `libxudf` C ABI (`xudf.h`)

```c
int32_t xudf_get_info(uint16_t host_id, xu_drv_host_info_t *out_info);
void *  xudf_map_mmio(uint16_t host_id, uint64_t phys_addr, size_t len, uint32_t flags);
int32_t xudf_unmap_mmio(uint16_t host_id, void *va, size_t len);
void *  xudf_alloc_dma(uint16_t host_id, size_t len, uint64_t *out_paddr);
int32_t xudf_free_dma(uint16_t host_id, void *va, size_t len);
int32_t xudf_pci_cfg_read32(uint16_t host_id, uint32_t bdf, uint16_t off, uint32_t *out_val);
int32_t xudf_pci_cfg_write32(uint16_t host_id, uint32_t bdf, uint16_t off, uint32_t val);
int32_t xudf_irq_bind(uint16_t host_id, uint32_t waitset_h, uint16_t vec, uint64_t key);
int32_t xudf_irq_ack(uint16_t host_id, uint16_t vec, uint64_t *out_seq);
int32_t xudf_waitset_poll(uint32_t waitset_h, void *events, int32_t max_events, uint64_t timeout_ns);
int32_t xudf_heartbeat(uint16_t host_id);
int32_t xudf_proxy_register(uint16_t host_id, uint8_t dev_class, uint32_t chan_h, const char *name);
int32_t xudf_chan_send(uint32_t chan_h, const void *buf, size_t len);
int32_t xudf_chan_recv(uint32_t chan_h, void *buf, size_t cap, size_t *out_len);
void    xudf_log(uint32_t level, const char *msg, size_t len);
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
