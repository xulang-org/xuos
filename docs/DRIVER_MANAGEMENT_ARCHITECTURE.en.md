# XuOS Unified Driver Management Architecture (XuDF: Xu Driver Framework)

> **Scope Statement**: `XuDF` is the cross-architecture hardware driver management framework for XuOS (located in `#xuos/drivers`). It unifies low-level bus discovery, hardware device-tree topology, driver lifecycle callbacks, MMIO/IOPort/IRQ/DMA resource arbitration, multi-instance device class interfaces (`ClassOps`), and `DriverHost` sandbox isolation for the `XuCore` capability microkernel—ending the split where real hardware drivers each scanned buses independently while the driver registry only kept passive static counters.

---

## 1. Legacy Gaps & XuDF Design Goals

| Dimension | Legacy Pre-XuDF State | Systematic XuDF Design |
| :--- | :--- | :--- |
| **Device Discovery & Driver Binding** | PCI/MMIO drivers scanned buses individually and manually invoked `global_register()` for metadata bookkeeping; `DriverMatchRule` was inactive at boot | Unified `Bus -> DeviceNode -> MatchScore -> probe()` pipeline; bus enumeration constructs a parent-child device tree and binds the highest-scoring `DriverModule` |
| **Driver Lifecycle & Callbacks** | `DriverRegistry` only tracked counters without `probe`/`remove`/`suspend`/`resume`/`reset`/`irq` callback pointers | `DriverModule` carries standardized C/Xu callback pointers; `DevMgr` actively dispatches hardware drivers during probe, suspend, resume, reset, unload, and hardware IRQs |
| **Hardware Interrupt Dispatch** | `hal/cpu/idt.xu` and similar hardcoded branches directly called `input_on_kbd_irq` / `serial_on_irq` | `HwIrqBinding` maintains `(domain, vec) -> dev_id -> irq_fn`, supporting shared interrupts and D2 `IRQ_FLAG_WAKE_SOURCE` wakeups with early-boot fallback compatibility |
| **Multi-Instance Device Class Interfaces** | Upper VFS/block cache bound directly to a single `blk_state` instance; `nvme`/`ahci`/multiple VirtIO disks could not plug in uniformly | `ClassOpsTable` (`drivers/class_ops.xu`) uniformly registers multi-instance callbacks and fault-quarantine bits for `Block`/`Net`/`Display`/`Input`/`Audio`/`Rng`/`Char` |
| **Fault Isolation & Capability Safety** | Driver faults were only flagged via status bits; drivers held raw physical addresses directly | `DriverHost` (`drivers/drvhost.xu`) validates and grants bounded MMIO/IRQ/DMA capabilities, automatically quarantines `ClassOps` on watchdog timeout or crash, and performs budgeted backoff restarts |
| **Observability & Cross-Ecosystem Views** | `drvinfo`, `iokit.xu`, and `/proc/driver/*` each maintained state or re-scanned hardware independently | `DevMgr`'s `DeviceNode` tree serves as the single source of truth, projecting uniformly to `drvinfo`, `drvctl`, `/sys/devices`, and `bridge/macos/iokit.xu` |

---

## 2. Six Orthogonal Subsystems

```text
+-------------------------------------------------------------------------+
|  Layer 5/4: shell (`drvinfo`, `drvctl`) / bridge/macos (`iokit.xu`)     |
|             procfs & sysfs (`/proc/driver/*`, `/sys/devices/*`)         |
+-------------------------------------------------------------------------+
|  Layer 3:   xkernel (`Vmo`, `XuChannel`, `WaitSet`, `BlkDevOps`, VFS)   |
+-------------------------------------------------------------------------+
|  Layer 2:   #xuos/drivers (XuDF Core — Zero Heap / Zero #hal Imports)   |
|    ├── devmgr.xu     : DeviceNode tree + DriverModule callbacks + IRQ   |
|    ├── class_ops.xu  : 7 multi-instance device class dispatch & quarantine|
|    ├── drvhost.xu    : Capability bounds, watchdog heartbeat, restart   |
|    ├── power_match.xu: Power domain tree (D0..D3), aperture arbitration |
|    ├── mod.xu        : Cross-arch compat registry, DMA ring, hotplug    |
|    └── dma_fence / iommu_msix / suspend_dirty / qos_telemetry / clk_ras |
+-------------------------------------------------------------------------+
|  Layer 2/1: Board Bus Enumeration & Real Hardware Drivers               |
|             (`drivers/bus/board_*.xu`,                                  |
|              `drivers/{bus,storage,display,input,net,audio,entropy}/*`, |
|              `arch/arm64/virtio_arm64.xu`, `arch/esp32p4/*`)            |
+-------------------------------------------------------------------------+
```

### 2.1 Bus & Parent-Child `DeviceNode` Tree (`drivers/devmgr.xu`)
- **Single Topology Model**: Forms a true tree of `DeviceNode` entries (up to `MAX_DEV_NODES = 32`), such as `x86_64-pc -> pci-host-bridge -> virtio-blk-pci`, `arm64-virt -> virtio-mmio-bus -> virtio-mmio-blk`, and `esp32p4-soc -> soc-periph-bus -> mipi-dsi`.
- **State Machine**: `DISCOVERED -> BOUND -> ACTIVE <-> SUSPENDED`, transitioning to `FAULTED` on error and `REMOVED` on unload.
- **Topology Constraints**:
  - `suspend` strictly requires **children to suspend before parent buses**; `resume` requires **parent buses to resume before children**;
  - `remove` refuses to unload a parent bus node that still has active children, and upon cleanup revokes IRQs, unregisters `ClassOps`, and frees resource apertures and DMA fences.

### 2.2 `DriverModule` Lifecycle & Scored Matching
- **Exact-First Priority Scoring**:
  1. `MATCH_PCI_VEN_DEV` (`1000 + priority`)
  2. `MATCH_VIRTIO_MMIO_ID` / `MATCH_DT_COMPAT` / `MATCH_ACPI_HID` (`800 + priority`)
  3. `MATCH_PCI_CLASS` (with ProgIF: `600 + priority`; Class+Subclass only: `400 + priority`)
  4. `MATCH_PLATFORM_NAME` (`300 + priority`)
- **Lifecycle Callback Contract** (stored as `*raw u8` inside structs across 32/64-bit targets and cast to strongly typed function signatures on invocation):
  - `probe(dev *raw DeviceNode) int`: returns `>= 0` on success (stored as `private_id`), or `< 0` on failure to roll back and try the next best driver;
  - `remove(dev *raw DeviceNode) bool`
  - `suspend(dev *raw DeviceNode, target_pwr u8) bool`
  - `resume(dev *raw DeviceNode) bool`
  - `reset(dev *raw DeviceNode) bool`
  - `irq(dev *raw DeviceNode, vec u16) bool`
- **`LAZY_BIND` Flag**: Allows devices activated on demand during specific self-tests (such as `virtio-gpu-pci` and `pci-xhci-usb3`) to record resource ownership and enter the `BOUND` state in the device tree without disturbing existing on-demand self-test flows.

### 2.3 `ResourceSet` Arbitration & Real Hardware IRQ Dispatch
- **Pre-Bind Arbitration**: Before calling `probe_fn`, `devmgr_probe_device` checks that non-zero MMIO/IOPort ranges do not overlap any active device, and automatically registers them in `DriverRegistry` and `BusApertureTable`.
- **Real IRQ Routing**: `HwIrqBinding` (`MAX_HW_IRQS = 24`) maps `(IRQ_DOMAIN_*, vec)` to the corresponding `dev_id` and `irq_fn`. Supports shared bindings on the same vector and automatic wakeup via `resume_fn` back to `ACTIVE` when suspended in D2 with `IRQ_FLAG_WAKE_SOURCE`.

### 2.4 Multi-Instance Device Class Interfaces (`drivers/class_ops.xu`)
Provides 7 bus- and architecture-decoupled device class tables, each supporting multi-instance registration, index/name routing, and fault isolation (`quarantined`):
- **Block (`BlockDevEntry`, 8 slots)**: `sector_bytes`, `total_sectors`, `flags`, `read_fn` / `write_fn` / `flush_fn`, matching the `xkernel.BlkDevOps` signature to support `vda` (VirtIO-Blk), `nvme0n1` (NVMe), `sda` (AHCI), and multiple concurrent ARM64 block devices.
- **Net (`NetDevEntry`, 4 slots)**: `mtu`, `mac`, `link_up`, `tx_fn` / `rx_fn`.
- **Display (`DisplayDevEntry`, 4 slots)**: `width`, `height`, `stride`, `bpp`, `fb_phys`, `flush_fn`.
- **Input (`InputDevEntry`, 8 slots)**: `kind` (keyboard/mouse/touch/tablet/composite), `read_events_fn`.
- **Audio (`AudioDevEntry`, 4 slots)**: `sample_rate`, `channels`, `bits`, `write_pcm_fn`.
- **Rng (`RngDevEntry`, 4 slots)**: `read_rng_fn`, `bytes_served`.
- **Char (`CharDevEntry`, 4 slots)**: `baud`, `write_fn` / `read_fn`.

### 2.5 `DriverHost` Capability Isolation & Crash Self-Healing (`drivers/drvhost.xu`)
Aligned with the capability microkernel design in `docs/XU_KERNEL_ARCHITECTURE.en.md`, defines three execution modes:
- `DRV_ISOLATION_KERNEL_INPROC` (in-kernel direct driver, for foundational buses, early UART, and compact real-time peripherals)
- `DRV_ISOLATION_PMP_SANDBOX` (PMP/MPU region-confined sandbox, for ESP32-P4 / RV32 / Cortex-M4)
- `DRV_ISOLATION_USER_HOST` (user-mode process host running on `MmioVmoHandle` + `IrqHandle` + `XuChannel`)

`DriverHost` enforces **Fail-Closed** validation on every capability grant (MMIO ranges must fall strictly within the device node's `[res_base, res_base + res_size)` and match its IRQ). When a watchdog heartbeat times out or a crash is reported, it automatically quarantines all `ClassOps` for that device (`quarantine = true`) to prevent dirty I/O, restarts within the `max_restarts` budget via `reset_fn`, and permanently locks the host as `HOST_QUARANTINED` once the budget is exhausted.

---

## 3. Execution Modes & Resource Budgets Across Three Hardware Tiers

| Platform Tier | Representative Targets | Execution Mode | Memory & Stripping Strategy |
| :--- | :--- | :--- | :--- |
| **MCU / Embedded** | ESP32-P4, RV32, Cortex-M4 | `KERNEL_INPROC` + `PMP_SANDBOX` | Zero heap, static allocation; new core `.bss` kept `< 14 KiB`; self-tests use separate small static tables with `< 1 KiB` stack frames |
| **Desktop / Mobile** | x86_64 PC, ARM64 `virt`/tablet | Hybrid (core in-proc + gradual migration to `USER_HOST`) | Unified `board_*` enumeration + `ClassOps`; coordinated IOMMU/DMA dirty-page and power-domain management |
| **Headless Server** | High-throughput x86_64 / ARM64 nodes | Multi-queue pass-through + `USER_HOST` fault isolation | Combines MSI-X affinity, SR-IOV, IOMMU isolation, and watchdog backoff restarts |

---

## 4. Boundary Between Real Hardware Drivers & Protocol Simulation Modules

The `drivers/` root currently contains 23 pure in-memory protocol verification modules (such as `cxl_mem.xu`, `ufshci_mcq.xu`, `nvme_zns.xu`, `pcie_sriov.xu`, and `virtio_fs/vsock/iommu/crypto/mem/pmem/snd/gpio/i2c/can/spi/rtc.xu`).

- **Classification**:
  - **Real Hardware Layer**: `drivers/{devmgr,class_ops,drvhost,power_match,mod}.xu` + `drivers/{bus,storage,display,input,net,audio,entropy}/*.xu` + per-arch board enumeration (`board_x64.xu`, `arch/arm64/virtio_arm64.xu`, `arch/esp32p4/*`).
  - **Protocol Verification & Simulation Models**: The 23 pure state-machine modules above serve as software protocol contracts and self-test models.
- **Incremental Stripping Roadmap**:
  - Short-term: Used solely for diagnostics; no longer registered during boot (`main.xu`), instead lazily loaded on the first diagnostic shell command via `sim_fixture_ensure()` in `shell/sim_fixture.xu`, preserving 100% backward compatibility for `drvinfo` / `/proc/driver/*` / the 122 self-tests.
  - Long-term: Migrated into `drivers/sim/` behind board build flags (`BOARD_SIM_DRIVERS=0/1`) so real MCU release firmware (such as ESP32-P4) completely strips simulation state machines with no physical hardware backing to save SRAM and Flash.

---

## 5. Unified Observability & Control Plane

Backed by the `DevMgr` device tree as the single source of truth, driving:
1. **Ring-0 Diagnostic & Control Commands**:
   - `drvinfo`: preserves all existing statistical fields and appends `[DRV-MGR]` live counters for real device nodes, classes, IRQs, and hosts;
   - `drvctl <tree|drivers|classes|irqs|hosts|test>`: interactively inspects the real device tree topology, driver callback capabilities, multi-instance device classes, real IRQ counts, and `DriverHost` quarantine status, and executes end-to-end `ClassOps` read/write and entropy verification.
2. **Darwin IOKit View (`bridge/macos/iokit.xu`)**: stays synchronized with the `#xuos/drivers` device tree as a read-only compatibility projection rather than an isolated data silo.
3. **VFS Virtual Nodes**: `/proc/driver/*` and `/sys/class/drivers/*` continuously reflect the unified driver layer state.

---

## 6. Cross-Ecosystem Driver Compatibility & Windows Environment Extensions

- See [FOREIGN_DRIVER_AND_WIN_ENV_ARCHITECTURE.en.md](FOREIGN_DRIVER_AND_WIN_ENV_ARCHITECTURE.en.md): builds the frozen C-ABI (`XU_SYS_DRV_*`) atop `XuDF`, `ClassOps`, and `DriverHost` to support `LinuxKPI` / `WinDrvHost` / `DriverKit`, alongside bottom-up NT Object Manager (`\Device\*`), DosDevices drive-letter mapping (`C:`, `D:`, `E:`, `H:`, `Z:`, `\\.\PhysicalDriveN`), and Windows runtime environment emulation.

---

## 7. Phased Implementation Roadmap

- **Stage 0 (Architecture Finalization)**: Complete this specification and cross-link it with [DRIVER_AND_SURFACE_ARCHITECTURE.en.md](DRIVER_AND_SURFACE_ARCHITECTURE.en.md).
- **Stage 1 (Management Core)**: Implement `drivers/class_ops.xu`, `drivers/devmgr.xu`, and `drivers/drvhost.xu`, integrate them into `drivers/mod.xu`, and pass cross-platform builds and embedded self-tests.
- **Stage 2 (x86_64 Full Integration)**: Add `drivers/bus/board_x64.xu` to unify PCI/Platform enumeration and probing, wire `main.xu` into unified startup, switch `hal/cpu/idt.xu` to real IRQ dispatch, and switch `proc/user_vfs_mm.xu` to `ClassOps` block I/O.
- **Stage 3 (Cross-Arch & Bridge Convergence)**: Refactor `arch/arm64/virtio_arm64.xu` and `arch/esp32p4/main.xu` to connect to `DevMgr` and `ClassOps` (fixing the ARM64 `caps` device-ID mismatch) and synchronize `bridge/macos/iokit.xu`.
- **Stage 4 (Control Plane & Full Regression)**: Ship x86_64 and ARM64 `drvctl`, update automated verification scripts, and keep `make check`, `make check-arm64`, `make verify-embedded`, `make verify-arm64`, and `make verify` green.
