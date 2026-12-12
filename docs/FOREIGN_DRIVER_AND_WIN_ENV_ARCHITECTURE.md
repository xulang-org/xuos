# XuOS 跨生态驱动兼容与 Windows 底层环境模拟架构规范

> **定位声明**：本文档配合 [DRIVER_MANAGEMENT_ARCHITECTURE.md](file:///Users/dmy/work/xulang-org/xuos/docs/DRIVER_MANAGEMENT_ARCHITECTURE.md) 阐述 `XuDF` 之上的 **Linux / Windows / macOS 三大生态驱动兼容模型** 与 **从底层向上构建的 Windows 运行环境（NT Object Manager / DosDevices 盘符映射 / 注册表 / PE32+ 用户态与 `.sys` 微端口驱动宿主）**。

---

## 1. 跨生态驱动兼容性分析与分层策略

要在 XuOS 上最大程度复用 Linux、Windows、macOS 现有驱动资产并减少重复编写，必须避免将异构宏内核的 Ring-0 ABI 强行塞进 XuOS 内核：

| 生态 | 原生驱动模型 | 能否直接 Ring-0 运行 | XuOS 兼容定位与最优路径 |
| :--- | :--- | :--- | :--- |
| **Linux** | `.ko`（LKM，无稳定内部 ABI，强依赖特定内核版本结构体偏移与 RCU/softirq） | 否（二进制脆弱且直接污染内核） | **源码级 LinuxKPI + Ring-3 `DriverHost` (`libxudf_abi`)**：屏蔽 Linux 内部结构变动，复用 `pci_iomap` / `dma_alloc_coherent` / `request_irq` / `blk_mq` / `net_device` 源码驱动 |
| **Windows** | `.sys`（WDM / KMDF / NDIS / StorPort，PE32+ 格式、`ntoskrnl.exe` IAT） | 不建议直接 Ring-0（WDM 假定 Windows 虚拟内存与 IRQL 模型） | **PE32+ `.sys` Miniport/用户态 UMDF-like `WinDrvHost` + IAT 桥接**：拦截 `IoCreateDevice` / `IoCreateSymbolicLink` / `MmMapIoSpace` / `MmAllocateContiguousMemory`，把硬件访问锁定在 `DriverHost` Ring-3 能力边界内 |
| **macOS** | IOKit KEXT（旧） / DriverKit `.dext`（新，Mach IPC 用户态驱动） | `.dext` 天然匹配 | **Ring-3 DriverKit 宿主 + IOKit 同步视图**：原生适配 `XuChannel` / `MachPort` + `WaitSet` 中断，物理拓扑继续由 `XuDF` 统一注册并同步投影至 `IOKit` 注册表 |

### 统一三层兼容架构

```text
+-----------------------------------------------------------------------------+
| Tier 3: 跨生态运行时与环境层                                                |
|   - Linux  : /dev/*, /sys/devices/*, ELF64 + musl                           |
|   - macOS  : IOKit Registry, Mach Port / Kqueue / APFS, Mach-O              |
|   - Windows: \Device\*, \??\C:..Z:, Registry, Win64 PE32+ (.exe/.sys)       |
+-----------------------------------------------------------------------------+
| Tier 2: 用户态生态驱动宿主 (`DriverHost` + 冻结 C-ABI `libxudf_abi`)        |
|   - `LinuxKPI` Shim   | `WinDrvHost` (.sys Miniport IAT) | `DriverKit`      |
|   - `MmioVmoHandle`(UC) + `DmaVmoHandle` + `WaitSet.bind_irq` + `ClassProxy`|
+-----------------------------------------------------------------------------+
| Tier 1: `#xuos/drivers` (XuDF) + `#xuos/xkernel` (VFS / Vmo / WaitSet)      |
|   - `DevMgr` (DeviceTree / Bus / IRQ) + `ClassOps` (Blk/Net/Disp/...)       |
|   - `DriverHost` Fail-Closed 边界仲裁、心跳看门狗、崩溃隔离与重启预算      |
+-----------------------------------------------------------------------------+
```

---

## 2. 从底层向上模拟的 Windows 环境架构

Windows 兼容不局限于高层字符串替换，而是 **自底向上逐层真实打通**：

1. **硬件驱动类层（`XuDF ClassOps`）**：
   - `blk[0]` = `vda`（VirtIO-Blk / XuFS）
   - `blk[1]` = `nvme0n1`（NVMe / FAT32）
   - `blk[2]` = `sda`（AHCI / ext2）
   - `char[0]` = `ttyS0`（UART 16550）
2. **跨架构统一卷表（`xkernel/vfs.xu` `VfsVolumeDesc`）**：
   - 将 `XuDF` 块设备索引、挂载前缀、文件系统后端类型（FAT32/ext2/XuFS/9P）、总扇区数、只读/读写属性与卷序列号绑定在一起。
3. **分系统分平台隔离容器根目录（Windows / Linux / macOS）与 NT DosDevices**：
   - 每个 guest OS 拥有按架构隔离的独立根容器，防止写入或环境状态污染 XuOS 宿主 `/`（ARM64 预留 `/windows/arm64`、`/linux/arm64`、`/macos/arm64`）：
     - **Windows**：`/windows/<arch>/<letter>`（x86_64 为 `/windows/x64/<letter>`）
     - **Linux**：`/linux/<arch>`（x86_64 guest 运行时将 `/linux/x64` 作为 `/`；写操作全部落入 `/linux/x64/...`，只读 `/etc/*` 与 `/bin/*` 在容器内未覆盖时只读回落宿主，`/dev`、`/proc`、`/Volumes`、`/hostshare`、`/windows`、`/linux`、`/macos` 命名空间直通）
     - **macOS**：`/macos/<arch>`（x86_64 guest 运行时将 `/macos/x64` 作为 `/`；同样遵循容器写隔离与 `/etc`/`/bin` 只读回落）
   - `\Device\Harddisk0\DR0` -> `\\.\PhysicalDrive0` -> `XuDF blk[0]`
   - `\Device\Harddisk1\DR1` -> `\\.\PhysicalDrive1` -> `XuDF blk[1]`
   - `\Device\Harddisk2\DR2` -> `\\.\PhysicalDrive2` -> `XuDF blk[2]`
   - `\Device\HarddiskVolume1` -> `\??\C:` -> `/windows/x64/c`（可写 NTFS 系统盘容器视图，底层由 XuFS 持久化，`C:\Temp -> /windows/x64/c/Temp`；`C:\Windows\System32\etc\*` 只读回落 `/etc/*`，严禁污染 XuOS 只读 `/`）
   - `\Device\HarddiskVolume2` -> `\??\D:` -> `/windows/x64/d`（直挂 `VFS_BACKEND_FAT32` 真实 NVMe FAT32 分区）
   - `\Device\HarddiskVolume3` -> `\??\E:` -> `/windows/x64/e`（直挂 `VFS_BACKEND_EXT2` 真实 AHCI ext2 分区）
   - `\Device\Xu9PShare` -> `\??\H:` -> `/windows/x64/h`（直挂 `VFS_BACKEND_V9P` VirtIO-9P 宿主机共享）
   - `\Device\XuRootFs` -> `\??\Z:` -> `/windows/x64/z`（只读 `VFS_BACKEND_BIND -> "/"`，暴露完整 XuOS POSIX 根视图）
   - 动态盘符（如 `DefineDosDeviceA("M:", "/dir")` / `winmount M: /dir`）自动注册 `/windows/x64/m` `VFS_BACKEND_BIND -> /dir`，Windows 端与 POSIX `ls /windows/x64` 视图完全一致
   - `\Device\Null` -> `\\.\NUL`；`\Device\ConDrv` -> `\\.\CON`；`\Device\Serial0` -> `\\.\COM1`
4. **Windows 语义对齐**：
   - 统一解析 6 种路径格式（`C:\...`、`D:rel` 分盘符工作目录、`\abs`、`rel`、`\\.\PhysicalDriveN` / `\\?\C:\...`、`\??\*` / `\Device\*`），`..` 严格钳制在盘符根目录内防止越权穿越；同时保留 `/` 前缀直通以向后兼容现有混合路径 binary。
   - 对大小写敏感的底层文件系统（ext2 / XuFS）按需执行目录项 ASCII 大小写折叠查找（如 `E:\HELLO.TXT` -> `/windows/x64/e/hello.txt`）。
   - 提供零堆 UTF-16LE (`*W`) <-> UTF-8 转换、Windows 环境块（`SystemDrive=C:`、`SystemRoot=C:\Windows`、`TEMP=C:\Temp`、`PATH=...`）与轻量注册表（`HKLM\SYSTEM\MountedDevices` 等）。
5. **Ring-3 驱动接入**：
   - PE32+ `.sys` 微端口宿主（`bridge/windows/win_drvhost.xu`）可通过 `IoCreateDevice` 与 `IoCreateSymbolicLink` 直接向 `\Device\*` 和 `\??\*` 注册设备对象及符号链接，同时受 `DriverHost` 的 MMIO / DMA / PCI 配置 / IRQ 能力边界约束。

---

## 3. x86_64 固定内核监护表布局（`[0x0100_0000, 0x0110_0000)`）

为确保 x86_64 链接断言 `_kernel_end <= 0x00400000` 保持充足静态余量，`hal/mm/pmm.xu` 将 `PMM_RESERVED_FRAMES` 设至 `4352`（保留 `[0x0000_0000, 0x0110_0000)`，其中 `0x0100_0000..0x0110_0000` 由 `pmm_init()` 统一清零并通过 `vmm.xu` 设为 supervisor-only 映射）：

| 物理地址范围 | 大小 | 用途 |
| :--- | :--- | :--- |
| `0x0100_0000 .. 0x0104_0000` | 256 KiB | `PMM` 页帧引用计数 (`pmm_refcnt_ptr`) |
| `0x0104_0000 .. 0x0105_0000` | 64 KiB | `VMM` PCID/ASID 代际表 (`vmm_asid_gen_ptr`) |
| `0x0105_0000 .. 0x0105_E000` | 56 KiB | `proc` VFS telemetry/IO 临时缓冲 (`vproc_buf_ptr`) |
| `0x0105_E000 .. 0x0108_0000` | 136 KiB | `exec_vfs` 目录枚举槽 (`dir_slot_at`) |
| `0x0108_0000 .. 0x0109_0000` | 64 KiB | Mach Port 表 (`mach_port_at`, ~41 KiB) |
| `0x0109_0000 .. 0x0109_8000` | 32 KiB | 9P2000.L 打开槽 (`v9p_slot_at`, ~16.5 KiB) |
| `0x0109_8000 .. 0x010A_0000` | 32 KiB | 用户态管道池 (`user_pipe_at`, ~16 KiB) |
| `0x010A_0000 .. 0x010B_0000` | 64 KiB | Windows NT 对象管理器 / DosDevices / 注册表 (`nt_env.xu`) |
| `0x010B_0000 .. 0x010C_0000` | 64 KiB | Windows `.sys` Miniport DriverHost 状态表 (`win_drvhost.xu`) |
| `0x010C_0000 .. 0x010D_0000` | 64 KiB | Ring-0 用户陷阱内核栈与子进程栈 (`user_kstack` + `child_kstack`) |
| `0x010D_0000 .. 0x010D_4000` | 16 KiB | IST1 双重故障内核栈 (`DF_IST1_STACK_BASE`, `proc/user_core.xu`) |
| `0x010D_4000 .. 0x010D_8000` | 16 KiB | SMP 调度任务栈 (`SMP_SCHED_STACKS_BASE`, `hal/cpu/smp.xu`) |
| `0x010D_8000 .. 0x010E_0000` | 32 KiB | USB xHCI 环与上下文 DMA 页 (`XHCI_*_PHYS`, `drivers/bus/xhci.xu`) |
| `0x010E_0000 .. 0x010E_4000` | 16 KiB | SMP AP 启动内核栈 (`AP_STACK_BASE`, `hal/cpu/smp.xu`) |
| `0x010E_4000 .. 0x010E_8000` | 16 KiB | VirtIO-GPU 扫描输出帧缓冲 (`VGPU_FB_PHYS_BASE`, `drivers/display/vgpu.xu`) |
| `0x010E_8000 .. 0x0110_0000` | 96 KiB | 预留扩展区 |

---

## 4. AArch64 多生态 Guest 执行与原生 `.xex` 隔离模型

在 `arch/arm64/guest_arm64.xu` 与 `arch/arm64/uart_mmu.xu` 中为 ARM64 提供与 x86_64 对称的跨生态二进制加载与容器根目录隔离，同时严格保持原生 XuOS `.xex`/`.xapp` 的宿主直通语义：

1. **原生 `.xex`/`.xapp`（`guest_abi = 0`）**：
   - 继续由 `arch/arm64/proc_arm64.xu` 加载与调度，直接操作 XuOS 宿主 `/tmp`、`/etc`、`/Volumes`、`/windows/arm64/*`、`/linux/arm64/*`、`/macos/arm64/*`，不与任何异构盘符映射或 `chroot` 挂钩。
2. **Linux ARM64 ELF64（`guest_abi = 1`）**：
   - 加载 `EM_AARCH64` `ET_EXEC`/`ET_DYN`（64 KiB ASLR + `PT_GNU_RELRO` RO+NX），桥接 `x8` 通用 Linux AArch64 系统调用；根目录隔离在 `/linux/arm64`，写操作严格停留在容器内部，`/etc/*` 与 `/bin/*` 按容器优先只读回落宿主。
3. **macOS Apple Silicon Mach-O（`guest_abi = 2`）**：
   - 在 `vmm_create_user_pml4()` 为每个进程分配独立 `L1_0[2..511]` 页表项以映射 `0x100000000+` Mach-O 段，解析 `LC_DYLD_CHAINED_FIXUPS` 并锁定 `__DATA_CONST` RO+NX，通过 `svc #0x80`（`x16` 调用号 + `SPSR_EL1.C` 进位报错）桥接 BSD 系统调用；根目录隔离在 `/macos/arm64`。
4. **Windows ARM64 PE32+（`guest_abi = 3`）**：
   - 加载 `0xAA64` PE32+（64 KiB ASLR + `.reloc` `DIR64` 重定位 + `USER_WIN_TRAMP_VA` 16B `svc #0` 跳板 + `kernel32.dll` RO-IAT 冻结），并将盘符映射到 `/windows/arm64/{c,d,e,z}`（`C:` 可写 XuFS 容器、`D:` 可写 FAT32 `/Volumes/NVMe`、`E:` 可写 ext2 `/Volumes/SATA` 与读大小写折叠、`Z:` 只读宿主 `/`）。
