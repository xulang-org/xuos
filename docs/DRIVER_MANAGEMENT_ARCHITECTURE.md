# XuOS 统一驱动管理框架架构规范（XuDF: Xu Driver Framework）

> **定位声明**：`XuDF` 是 XuOS 跨架构硬件驱动管理框架（位于 `#xuos/drivers`），负责把底层总线发现、硬件设备树拓扑、驱动生命周期回调、MMIO/IOPort/IRQ/DMA 资源仲裁、多实例设备类接口（`ClassOps`）、以及面向 `XuCore` 能力微内核的 `DriverHost` 沙箱隔离统一起来，彻底终结“真实硬件驱动各自扫描初始化、驱动注册表只做静态记账”的两张皮现状。

---

## 1. 现状问题与演进目标

| 维度 | 演进前现状 | XuDF 系统化规划 |
| :--- | :--- | :--- |
| **设备发现与驱动绑定** | PCI/MMIO 驱动各自扫描总线并手工调用 `global_register()` 补录元数据；`DriverMatchRule` 未在启动期生效 | 统一 `Bus -> DeviceNode -> MatchScore -> probe()` 流程；按总线枚举生成父子设备树并由评分最高的 `DriverModule` 绑定 |
| **驱动生命周期与回调** | `DriverRegistry` 仅维护计数器，无 `probe`/`remove`/`suspend`/`resume`/`reset`/`irq` 回调指针 | `DriverModule` 携带标准化 C/Xu 回调指针，`DevMgr` 在探测、挂起、恢复、复位、卸载及硬件中断时真实调度硬件驱动 |
| **硬件中断分发** | `hal/cpu/idt.xu` 等硬编码分支直接调用 `input_on_kbd_irq` / `serial_on_irq` | `HwIrqBinding` 维护 `(domain, vec) -> dev_id -> irq_fn`，支持共享中断与 D2 `IRQ_FLAG_WAKE_SOURCE` 唤醒并回落兼容早期启动 |
| **多实例设备类接口** | 上层 VFS/块缓存直接绑定单实例 `blk_state`，`nvme`/`ahci`/多 VirtIO 盘无法统一接入 | `ClassOpsTable`（`drivers/class_ops.xu`）统一注册 `Block`/`Net`/`Display`/`Input`/`Audio`/`Rng`/`Char` 多实例回调与故障隔离位 |
| **故障隔离与能力安全** | 驱动异常只能靠状态位标记；驱动直接持有裸物理地址 | `DriverHost`（`drivers/drvhost.xu`）校验并授予受限 MMIO/IRQ/DMA 能力，看门狗超时或崩溃时自动隔离 `ClassOps` 并按预算退避重启 |
| **观测与跨生态视图** | `drvinfo`、`iokit.xu`、`/proc/driver/*` 各自维护或重复扫描 | 以 `DevMgr` 的 `DeviceNode` 树为唯一事实来源，统一投影到 `drvinfo`、`drvctl`、`/sys/devices` 及 `bridge/macos/iokit.xu` |

---

## 2. 六大正交子系统架构

```text
+-------------------------------------------------------------------------+
|  Layer 5/4: shell (`drvinfo`, `drvctl`) / bridge/macos (`iokit.xu`)     |
|             procfs & sysfs (`/proc/driver/*`, `/sys/devices/*`)         |
+-------------------------------------------------------------------------+
|  Layer 3:   xkernel (`Vmo`, `XuChannel`, `WaitSet`, `BlkDevOps`, VFS)   |
+-------------------------------------------------------------------------+
|  Layer 2:   #xuos/drivers (XuDF 统一驱动管理核心 — 零堆 / 零 #hal 导入)  |
|    ├── devmgr.xu     : DeviceNode 设备树 + DriverModule 回调 + HwIrqBinding|
|    ├── class_ops.xu  : 7 大多实例设备类回调分发 & 故障隔离 (quarantine)   |
|    ├── drvhost.xu    : 能力边界校验、看门狗心跳、崩溃隔离与重启预算       |
|    ├── power_match.xu: 电源域拓扑 (D0..D3)、孔径冲突仲裁、总线匹配辅助   |
|    ├── mod.xu        : 跨架构兼容注册表、DMA 环、热插拔事件环           |
|    └── dma_fence / iommu_msix / suspend_dirty / qos_telemetry / clk_ras |
+-------------------------------------------------------------------------+
|  Layer 2/1: 板级总线枚举与真实硬件驱动 (`drivers/bus/board_*.xu`,       |
|             `drivers/{bus,storage,display,input,net,audio,entropy}/*`,  |
|             `arch/arm64/virtio_arm64.xu`, `arch/esp32p4/*`)             |
+-------------------------------------------------------------------------+
```

### 2.1 Bus 与 DeviceNode 父子设备树（`drivers/devmgr.xu`）
- **唯一拓扑模型**：以 `DeviceNode`（上限 `MAX_DEV_NODES = 32`）构成真正的树状拓扑（如 `x86_64-pc -> pci-host-bridge -> virtio-blk-pci`、`arm64-virt -> virtio-mmio-bus -> virtio-mmio-blk`、`esp32p4-soc -> soc-periph-bus -> mipi-dsi`）。
- **状态机**：`DISCOVERED -> BOUND -> ACTIVE <-> SUSPENDED`，异常进入 `FAULTED`，卸载进入 `REMOVED`。
- **拓扑约束**：
  - `suspend` 严格遵循 **子设备先于父总线挂起**；`resume` 遵循 **父总线先于子设备恢复**；
  - `remove` 拒绝卸载仍挂有活跃子设备的父总线节点，并在清理时同步吊销 IRQ、注销 `ClassOps`、释放资源孔径与 DMA 围栏。

### 2.2 DriverModule 生命周期与打分匹配
- **精确优先匹配**：
  1. `MATCH_PCI_VEN_DEV`（`1000 + priority`）
  2. `MATCH_VIRTIO_MMIO_ID` / `MATCH_DT_COMPAT` / `MATCH_ACPI_HID`（`800 + priority`）
  3. `MATCH_PCI_CLASS`（带 ProgIF：`600 + priority`；仅 Class+Subclass：`400 + priority`）
  4. `MATCH_PLATFORM_NAME`（`300 + priority`）
- **生命周期回调契约**（跨 32/64 位架构在结构体中以 `*raw u8` 存储，调用时强转为强类型函数签名）：
  - `probe(dev *raw DeviceNode) int`：成功返回 `>= 0`（作为 `private_id`），失败返回 `< 0` 并触发回滚尝试次优驱动；
  - `remove(dev *raw DeviceNode) bool`
  - `suspend(dev *raw DeviceNode, target_pwr u8) bool`
  - `resume(dev *raw DeviceNode) bool`
  - `reset(dev *raw DeviceNode) bool`
  - `irq(dev *raw DeviceNode, vec u16) bool`
- **`LAZY_BIND` 标记**：支持部分需在特定自检按需激活的设备（如 `virtio-gpu-pci`、`pci-xhci-usb3`）在设备树先完成资源归属与 `BOUND` 状态绑定，不干扰既有按需自检流程。

### 2.3 ResourceSet 资源仲裁与真实硬件 IRQ 分发
- **绑定前仲裁**：`devmgr_probe_device` 在调用 `probe_fn` 前先检查非零 MMIO/IOPort 区间是否与已有活跃设备重叠，并自动同步登记到 `DriverRegistry` 与 `BusApertureTable`。
- **真实 IRQ 路由**：`HwIrqBinding`（`MAX_HW_IRQS = 24`）将 `(IRQ_DOMAIN_*, vec)` 映射到对应 `dev_id` 与 `irq_fn`。支持同一向量共享绑定，以及挂起态（D2）携带 `IRQ_FLAG_WAKE_SOURCE` 时自动触发 `resume_fn` 并恢复至 `ACTIVE`。

### 2.4 多实例设备类接口（`drivers/class_ops.xu`）
提供 7 大与总线/架构解耦的设备类接口表，均支持多实例注册、按索引/名称路由以及故障隔离（`quarantined`）：
- **Block (`BlockDevEntry`, 8 槽)**：`sector_bytes`、`total_sectors`、`flags`、`read_fn` / `write_fn` / `flush_fn`，兼容 `xkernel.BlkDevOps` 签名，支撑 `vda`（VirtIO-Blk）、`nvme0n1`（NVMe）、`sda`（AHCI）以及 ARM64 多块设备并存。
- **Net (`NetDevEntry`, 4 槽)**：`mtu`、`mac`、`link_up`、`tx_fn` / `rx_fn`。
- **Display (`DisplayDevEntry`, 4 槽)**：`width`、`height`、`stride`、`bpp`、`fb_phys`、`flush_fn`。
- **Input (`InputDevEntry`, 8 槽)**：`kind`（键盘/鼠标/触摸/数位板/复合）、`read_events_fn`。
- **Audio (`AudioDevEntry`, 4 槽)**：`sample_rate`、`channels`、`bits`、`write_pcm_fn`。
- **Rng (`RngDevEntry`, 4 槽)**：`read_rng_fn`、`bytes_served`。
- **Char (`CharDevEntry`, 4 槽)**：`baud`、`write_fn` / `read_fn`。

### 2.5 DriverHost 能力隔离与崩溃自愈（`drivers/drvhost.xu`）
对齐 `docs/XU_KERNEL_ARCHITECTURE.md` 的能力微内核设计，定义三种运行模式：
- `DRV_ISOLATION_KERNEL_INPROC`（内核直驱，适用基础总线、早期串口与紧凑实时外设）
- `DRV_ISOLATION_PMP_SANDBOX`（PMP/MPU 区域受限沙箱，适用 ESP32-P4 / RV32 / Cortex-M4）
- `DRV_ISOLATION_USER_HOST`（用户态进程宿主，依托 `MmioVmoHandle` + `IrqHandle` + `XuChannel` 运行）

`DriverHost` 对每次能力授予强制执行 **Fail-Closed** 校验（MMIO 区间必须完全落于设备节点 `[res_base, res_base + res_size)` 内且 IRQ 一致）；当看门狗心跳超时或报告崩溃时，自动隔离该设备的所有 `ClassOps`（`quarantine = true`）防止脏 I/O，按 `max_restarts` 预算重启并经 `reset_fn` 恢复放行，超预算则永久锁定为 `HOST_QUARANTINED`。

---

## 3. 三类硬件形态运行模式与资源预算

| 平台形态 | 典型目标 | 运行模式 | 内存与裁剪策略 |
| :--- | :--- | :--- | :--- |
| **MCU / 嵌入式** | ESP32-P4, RV32, Cortex-M4 | `KERNEL_INPROC` + `PMP_SANDBOX` | 零堆、静态分配；新增核心 `.bss` 控制在 `< 14 KiB`；自测使用独立小体积静态表且栈帧 `< 1 KiB` |
| **桌面 / 移动** | x86_64 PC, ARM64 `virt`/平板 | 混合态（核心直驱 + `USER_HOST` 渐进外迁） | 统一走 `board_*` 枚举 + `ClassOps`；IOMMU/DMA 脏页与电源域协同管理 |
| **无头服务器** | x86_64 / ARM64 高吞吐节点 | 多队列直通 + `USER_HOST` 故障隔离 | 结合 MSI-X 亲和、SR-IOV、IOMMU 隔离与看门狗退避重启 |

---

## 4. 真实硬件驱动 vs 协议仿真状态机模块边界

当前 `drivers/` 根目录下包含 23 个纯内存协议验证模块（如 `cxl_mem.xu`、`ufshci_mcq.xu`、`nvme_zns.xu`、`pcie_sriov.xu`、`virtio_fs/vsock/iommu/crypto/mem/pmem/snd/gpio/i2c/can/spi/rtc.xu`）。

- **定位区分**：
  - **真实硬件层**：`drivers/{devmgr,class_ops,drvhost,power_match,mod}.xu` + `drivers/{bus,storage,display,input,net,audio,entropy}/*.xu` + 各架构板级枚举（`board_x64.xu`、`arch/arm64/virtio_arm64.xu`、`arch/esp32p4/*`）。
  - **协议验证与仿真模型**：上述 23 个纯状态机模块属于软件协议契约与自测模型。
- **渐进裁剪路线**：
  - 短期：这些协议模型仅用于诊断，启动阶段（`main.xu`）不再登记，改由 `shell/sim_fixture.xu` 的 `sim_fixture_ensure()` 在第一条 shell 命令时惰性加载，保持全量 `drvinfo` / `/proc/driver/*` / 122 项自检 100% 向后兼容；
  - 后续：通过板级构建清单（`BOARD_SIM_DRIVERS=0/1`）将其迁入 `drivers/sim/`，使真实 MCU（如 ESP32-P4）发行固件可彻底剔除无真实硬件对应的仿真状态机以节省 SRAM/Flash。

---

## 5. 统一观测与控制面

以 `DevMgr` 设备树为唯一事实来源，同时驱动以下界面：
1. **Ring-0 诊断与控制命令**：
   - `drvinfo`：保留全部既有统计字段并附加 `[DRV-MGR]` 真实设备树/设备类/IRQ/Host 实时计数；
   - `drvctl <tree|drivers|classes|irqs|hosts|test>`：交互式检查真实设备树拓扑、驱动回调能力、多实例设备类、真实 IRQ 计数、`DriverHost` 隔离状态，并执行端到端 `ClassOps` 读写与熵源实测。
2. **Darwin IOKit 视图（`bridge/macos/iokit.xu`）**：与 `#xuos/drivers` 设备树同步联动，作为兼容层的只读平面展示而非独立信息孤岛。
3. **VFS 虚拟节点**：`/proc/driver/*` 与 `/sys/class/drivers/*` 持续反映统一驱动层状态。

---

## 6. 跨生态驱动兼容与 Windows 底层环境扩展

- 详见 [FOREIGN_DRIVER_AND_WIN_ENV_ARCHITECTURE.md](file:///Users/dmy/work/xulang-org/xuos/docs/FOREIGN_DRIVER_AND_WIN_ENV_ARCHITECTURE.md)：在 `XuDF`、`ClassOps` 与 `DriverHost` 之上构建冻结 C-ABI（`XU_SYS_DRV_*`）支撑 `LinuxKPI` / `WinDrvHost` / `DriverKit`，并自底向上实现 NT Object Manager (`\Device\*`)、DosDevices 盘符映射 (`C:`, `D:`, `E:`, `H:`, `Z:`, `\\.\PhysicalDriveN`) 与 Windows 运行环境模拟。


---

## 6. 分阶段实施路线图

- **Stage 0（架构定稿）**：完成本规范文档并与 [DRIVER_AND_SURFACE_ARCHITECTURE.md](file:///Users/dmy/work/xulang-org/xuos/docs/DRIVER_AND_SURFACE_ARCHITECTURE.md) 互链对齐。
- **Stage 1（管理核心落地）**：实现 `drivers/class_ops.xu`、`drivers/devmgr.xu`、`drivers/drvhost.xu`，集成至 `drivers/mod.xu` 并通过全平台编译与嵌入式自检。
- **Stage 2（x86_64 全量接入）**：新增 `drivers/bus/board_x64.xu` 统一 PCI/Platform 枚举与探针，`main.xu` 接入统一启动，`hal/cpu/idt.xu` 切入真实 IRQ 分发，`proc/user_vfs_mm.xu` 切入 `ClassOps` 块读写。
- **Stage 3（跨架构与桥接收敛）**：重构 `arch/arm64/virtio_arm64.xu`、`arch/esp32p4/main.xu` 接入 `DevMgr` 与 `ClassOps`（修正 ARM64 `caps` 误传设备 ID 问题），同步 `bridge/macos/iokit.xu`。
- **Stage 4（控制面与全量回归）**：上线 x86_64 与 ARM64 `drvctl`、更新自动化验证脚本，保持 `make check`、`make check-arm64`、`make verify-embedded`、`make verify-arm64`、`make verify` 全绿。
