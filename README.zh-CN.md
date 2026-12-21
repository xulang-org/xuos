<p align="center">
  <a href="https://os.xulang.org"><img src="https://xulang.org/xu_classic.svg" alt="XUOS Logo" width="88" height="88"></a>
</p>

<h1 align="center">XUOS</h1>

<p align="center">
  <b>基于 Xu 语言编写的无 GC（Zero-GC）独立编译多架构能力微内核操作系统</b><br>
  <sub>以一套 6 层隔离架构代码库同时覆盖桌面、移动终端、服务器与嵌入式微控制器（x86_64、AArch64、ESP32-P4、RISC-V 32、Cortex-M4）。</sub>
</p>

<p align="center">
  <a href="README.md">English</a> | <b>简体中文</b>
</p>

<p align="center">
  <a href="https://github.com/xulang-org/xuos/releases"><img src="https://img.shields.io/github/v/release/xulang-org/xuos?label=Release&color=0284c7" alt="Release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Xu_Commercial_1.0-blue.svg" alt="License"></a>
  <a href="https://os.xulang.org"><img src="https://img.shields.io/badge/Homepage-os.xulang.org-rose" alt="Homepage"></a>
  <a href="https://github.com/xulang-org/xu"><img src="https://img.shields.io/badge/Toolchain-Xu%20v0.19.0%2B-amber" alt="Xu v0.19.0+"></a>
  <a href="#支持架构与运行形态"><img src="https://img.shields.io/badge/Targets-x86__64%20%C2%B7%20AArch64%20%C2%B7%20ESP32--P4%20%C2%B7%20RV32%20%C2%B7%20Cortex--M4-6366f1" alt="Targets"></a>
</p>

---

**XUOS**（`xuos`，`v0.65.2`）是使用 **Xu（`Xu v0.19.0+`，`--profile=freestanding`）** 构建的多架构能力微内核操作系统：无垃圾回收器、无外部内核运行时依赖，并在全仓 261 个 `.xu` 源文件、46 个物理包之间由编译器与门禁脚本强制执行分层隔离边界。

内核核心（`@xuos/xkernel`、`@xuos/proc`、`@xuos/hal`、`@xuos/drivers`）负责能力对象治理（`HandleTable`、`Vmo`、`XuChannel`、`WaitSet`、`XuRing` SQPOLL、`DmaFence`、`IommuDomain`）；图形合成、网络协议栈、跨端 XUNP 传输、包管理、音频混音、电源与门户策略则由 **PID-1 `XuHerald`** 监管的 9 个用户态 `.xapp` 系统守护进程隔离承担，彻底迁出 Ring 0 / EL1 特权边界。

## 支持架构与运行形态

| 目标架构 | 运行模式与平台配置 | 核心能力概要 | 验证命令 |
| :--- | :--- | :--- | :--- |
| **`x64-none`** | x86_64 长模式（SMP 双核，`128M`） | 14 MiB 独立内核窗口（`[18M, 32M)`）、SMEP/SMAP/UMIP/PKU/XSAVE、MSI-X、VirtIO 1.0 + e1000e/VMXNET3 + NVMe + AHCI + xHCI、60 子系统 QEMU 全量套件与 Release 裁剪版 | `make verify` / `make verify-release` |
| **`arm64-none`** | AArch64 EL1/EL0（`virt` SMP 双核，`512M`） | 48-bit 4 KiB MMU、GICv2/GICv3 抢占调度、每核独立 `TTBR0` 与内核栈、SMMUv3 代理、PCIe xHCI/SVGA3/e1000e/VMXNET3、EL0 `.xex`/`.xapp` 及 Linux/macOS/Windows ARM64 客体应用（`desktop` / `mobile` 双形态） | `make verify-arm64` / `make verify-arm64-release` / `make verify-arm64-mobile` |
| **`esp32p4`** | 双核 RISC-V（`esp32p4` rev 3.x） | CLIC 中断、1 ms `SYSTIMER` 抢占调度、CPU1 SMP 启动，提供 ESP-IDF `xuos_kernel` 与 `freertos` 替换组件 | `make check-esp32p4` / `make esp32p4` |
| **`rv32-none`** | 32 位 RISC-V（`virt`） | 协作/抢占调度、PMP 硬件域表编译与 `xkernel` 核心自检 | `make verify-embedded` |
| **`thumb-none`** | ARM Cortex-M4（`mps2-an386`） | MPU 硬件域表编译（`<= 8` 区域）与 `xkernel` 核心自检 | `make verify-embedded` |

## 6 层架构与物理包布局

依赖严格单向向下（`Layer 5 -> Layer 0`），由 [`scripts/check_layering.py`](scripts/check_layering.py) 强制检查（`0` 环依赖、`0` 跨层逆向、`0` 跨架构泄漏、`0` Shell 泄漏）：

| 层级 | 目录与物理包 | 核心职责 |
| :--- | :--- | :--- |
| **Layer 0：启动与入口** | `main.xu`、`arch/{x86_64,arm64,esp32p4,qemu32,embedded}/` | 各架构裸机启动入口、链接脚本、汇编陷阱向量、AArch64 EL1/EL0 与嵌入式板级运行器 |
| **Layer 1：HAL 硬件抽象底座** | `hal/{arch.xu,pmm/,x64/}` | `ArchPlatformOps`/`ArchUserOps` 契约、跨架构 2 GiB 物理帧分配器（`pmm`）、x64 IDT/APIC/VMM/XSAVE/PKU/WKdm |
| **Layer 2：统一驱动框架（`XuDF`）** | `drivers/`、`libxudf/` | 42 个无堆 freestanding `.xu` 模块（`0` 处 `#hal` 逆向导入）：`DevMgr`、`ClassOps`、`DriverHost` 注册表与 VirtIO 1.0/1.2/1.3、NVMe、AHCI、xHCI、IOMMU/SMMU、CXL、SR-IOV；`libxudf` 冻结 C ABI 支撑 Ring 3 / EL0 驱动宿主 |
| **Layer 3：微内核与进程执行** | `xkernel/`、`fs/`、`net/`、`xucore/`、`proc/` | 能力原语（`OwnedFrame`、`Vmo`、`HandleTable`、`XuChannel`、`WaitSet`、`XuRing`、`DmaFence`）、`XuFS` CRC32C 文件系统、Socket 抽象、跨架构 `#xuos/xucore` 分发与多核抢占 Ring 3 加载调度 |
| **Layer 4：桥接层与用户态 SDK** | `bridge/{macos,windows}/`、`surfaces/`、`sys/`、`sysd/`、`xdf/`、`compositor/`、`netstack/`、`pkg/`、`audio/`、`xunp/` | Darwin/XNU 与 Windows/NT 兼容桥接、开发期交互契约（`surfaces/` 在 Release 构建中完全剥离）以及各领域用户态运行包 |
| **Layer 5：守护进程、形态壳与应用** | `services/`、`shells/`、`apps/`、`shell/` | 9 个 `.xapp` 守护进程、`XuMobile` / `XuEmbedded` 形态壳、原生桌面 `.xapp` 应用套件与 Ring 0/EL1 命令行终端 |

## 用户态服务治理、多端形态与兼容层

### 9 大隔离 `.xapp` 系统守护进程（`services/`）

统一由 **PID-1 `XuHerald`**（`services/herald/`）按依赖拓扑拉起并监管，内置 Service Bus 最小权限 ACL、退避重启策略以及崩溃后的资源与主控权自动回收：

- **`XuDisplayD`**（`services/displayd/`）：独占 Display Master 与 Input Master，经由共享 VMO 与显式 `DmaFence` 完成多进程合成输出，并按 Z 序焦点路由加密签名输入事件。
- **`XuNetD`**（`services/netd/`）：独占 Net Master 接管 VirtIO-Net 二层帧面，向用户态提供 ARP、ICMP、DHCPv4 租约与续租、RFC 1035 DNS 缓存及 TCP/UDP Socket 服务。
- **`XuXunpD`**（`services/xunpd/`）：跨端 XUNP v1 传输守护进程，支持帧级 CRC-16 校验、跨设备输入/存储/网络转发与 ML-KEM-768 + ChaCha20-Poly1305 加密认证隧道。
- **`XuPkgD`**（`services/pkgd/`）：校验签名 `.xapp` 包清单与 SHA-256 完整性，管理按 AppID 隔离的可写持久化 `/data/apps/<id>/` 目录，并在 `XAPP_CAP_CRASH_ADMIN` 权限下回收崩溃转储。
- **`XuAudioD`**（`services/audiod/`）：独占 Audio Master（`XU_SYS_AUD_CTL`），对只读 VMO PCM 音频流执行 CRC 校验与饱和混音，输出至 AC97 / VirtIO-Snd 硬件。
- **`XuLifecycleD`、`XuPowerD`、`XuPortalD`**：负责应用内存压力生命周期治理、热限制/OPP 休眠仲裁及会话级存储/设备能力门户代理。

### 原生 `.xapp` 应用与跨生态客体兼容

- **原生应用套件（`apps/`、`shells/`）**：`XuDesktop`（自适应分辨率 Ring 3 合成桌面：左侧自动隐藏与拖拽重排 Dock、底部自动隐藏三工作区切换条、可自由拖拽桌面图标、Aero Snap 与六分类系统设置）、`XuInstaller`（GPT + FAT32 + XuFS v3 图形磁盘安装器）、`XuAtelier`（`#ui/widgets` 组件工作室）、`XuFolio`、`XuForge`、`XuHallmark`、统一 `XuPrompt`（内置原生 `/bin/xu` 编译器与标准库）、`XuScope`、`XuNative`、`XuHosted`，以及手机壳 `XuMobile` 与扫描线 DMA 嵌入式壳 `XuEmbedded`。
- **多生态客体运行（`proc/`、`bridge/`）**：隔离运行未修改 Static-PIE **Linux ELF64**（`x86_64`/`arm64`）、**macOS Mach-O**（`__DATA_CONST`、XNU Mach IPC、BSD `kqueue`/`kevent64`、GCD、CommPage、APFS、Seatbelt、代码签名与 `launchd`）及 **Windows PE32+** 程序与 `.sys` `WinDrvHost` 驱动宿主。

## 安全与内存隔离机制

- **内核与硬件加固**：严格 4 KiB `W^X`（`CR0.WP`）、`CR4.SMEP`、`CR4.SMAP`（`STAC`/`CLAC`）、`CR4.UMIP`、`CR4.PKU`/`PKRU`、`CR4.OSXSAVE`（256-bit AVX/AVX2）、TSS `IST1` 保护页；AArch64 EL1/EL0 48-bit 地址空间隔离及 `RO_LOCKED` / `DMA_PINNED` PTE 不变量守卫。
- **句柄与并发安全**：原子 `HandleTable` 槽位/代数校验配合阻塞系统调用路径（`WaitSet`、`Proc`、`DrvHost`）全路径 `resolve_and_retain` / `cap_release_object` 强引用计数防 UAF、SMP 中断自旋锁保护以及 ARM64 页表批量销毁边界保护（`l3_batch_64`）。
- **用户态最小权限**：签名 `.xex` 逐页 SHA-256 校验（`CS_HARD | CS_KILL`）、能力位 VFS 与 Service Bus ACL 审计环、独占式硬件主控权隔离以及基于 `libxudf` + IOMMU/SMMUv3 的用户态驱动宿主隔离。

## 快速开始

### 依赖环境

- **Xu 编译器工具链**：`Xu v0.19.0+`（默认位于 `../xu`，或通过 `XU=/path/to/xu`、`XU_ROOT=/path/to/xu` 指定）
- **QEMU**：`qemu-system-x86_64`、`qemu-system-aarch64`、`qemu-system-riscv32`、`qemu-system-arm`
- **交叉工具链与 Python**：`x86_64-elf-ld`、`x86_64-elf-objcopy`、`aarch64-elf-ld`、`riscv32-esp-elf-*` / `clang`（嵌入式）、Python 3.10+

### 构建、检查与全量验证

```bash
# 静态语法/借用检查、分层 DAG 审计、单一版本门禁与零字面量验证审计
make check
python3 scripts/check_layering.py
python3 scripts/check_versions.py
python3 scripts/audit_verify_literals.py --max-literal-hits 0

# 构建 x86_64 内核与 VirtIO/NVMe/AHCI 磁盘镜像
make

# 运行多架构自动化 QEMU 验证套件
make verify                  # x86_64 SMP + 60 子系统 + Live 守护进程 + sechardentest
make verify-release          # x86_64 Release 裁剪版验证
make verify-arm64            # AArch64 virt SMP + Live 守护进程集群 + A64-SECHARDEN
make verify-arm64-release    # AArch64 Release 裁剪版验证
make verify-arm64-mobile     # AArch64 Mobile 形态 Release 验证
make verify-embedded         # RV32 virt + Cortex-M4 mps2-an386
make check-esp32p4           # ESP32-P4 双核 RISC-V 静态检查

# 启动交互环境（x86_64）
make gui                     # 1280x800 120Hz Cocoa 图形桌面（Ring 3 XUOS Studio）
make qemu                    # 无头 UART 命令行 Shell
```

### 预构建可启动 ISO 与 QEMU 镜像

每次标签发布均由 GitHub Actions CI 自动构建并验证可启动光盘镜像（`xuos-<tag>-x86_64.iso` 支持 BIOS + UEFI，`xuos-<tag>-arm64.iso` 支持 AArch64 UEFI — 可直接挂载到 UTM Apple Silicon、VMware Fusion ARM、Parallels、Proxmox ARM64 或 QEMU 启动）以及各架构 QEMU 镜像包（`xuos-<tag>-{x86_64,arm64,embedded}-qemu.tar.gz` 与 `SHA256SUMS`），可直接在 [GitHub Releases](https://github.com/xulang-org/xuos/releases) 下载运行：

```bash
# x86_64 通用可启动光盘镜像（支持 BIOS 与 UEFI，GRUB 提供图形桌面与串口控制台入口）
qemu-system-x86_64 -cdrom xuos-v0.65.2-x86_64.iso -m 512M -smp 2 -vga std
# 也可直接在 VMware / VirtualBox / UTM / Proxmox 中作为 CD/DVD 光驱挂载启动（建议内存 512 MiB，最低 256 MiB）。

# AArch64 UEFI 可启动光盘镜像（自带 BOOTAA64.EFI + 稀疏 XuFS 内存盘 + UEFI GOP / ramfb）
qemu-system-aarch64 -M virt -cpu max -m 512M -smp 2 -bios AAVMF_CODE.fd \
  -device ramfb -device virtio-scsi-pci -device scsi-cd,drive=cd0 \
  -drive if=none,id=cd0,media=cdrom,readonly=on,file=xuos-v0.65.2-arm64.iso
# 也可直接在 UTM / VMware Fusion ARM / Parallels / Proxmox ARM64 中通过 UEFI 光驱启动。

# 多架构 QEMU 直启镜像包（嵌入式均通过 QEMU 直启）
tar -xzf xuos-v0.65.2-x86_64-qemu.tar.gz && cd xuos-v0.65.2-x86_64-qemu
./run-qemu.sh          # shell | release | gui

tar -xzf xuos-v0.65.2-arm64-qemu.tar.gz && cd xuos-v0.65.2-arm64-qemu
./run-qemu-arm64.sh    # shell | release | mobile | gui

tar -xzf xuos-v0.65.2-embedded-qemu.tar.gz && cd xuos-v0.65.2-embedded-qemu
./run-qemu-embedded.sh # rv32 | thumb
```

## 嵌入式与 ESP-IDF 集成

- `make verify-embedded` 在 `RV32` QEMU `virt` 与 `Cortex-M4` `mps2-an386` 上验证 `@xuos/xkernel`、协作式任务调度器（`arch/embedded/scheduler.xu`）与抢占式调度器（`arch/embedded/preempt_sched.xu`）。
- 激活 ESP-IDF 6.1.1 工具链后，执行 `make esp32p4` 可直接生成 ESP32-P4 rev 3.x 裸机双核镜像 `build/esp32p4/xuos.bin`。
- `idf/components/` 提供即插即用的 `xuos_kernel` 与 `freertos` 替换组件（见示例 [`idf/examples/p4_xuos_idf`](idf/examples/p4_xuos_idf)）。

## 架构文档

- [内核架构总览](docs/XU_KERNEL_ARCHITECTURE.md)
- [可执行格式（`.xex`）](docs/XU_EXECUTABLE_FORMAT.md)
- [应用命名与能力清单](docs/APP_NAMING.md)
- [统一驱动与多端界面层规范](docs/DRIVER_AND_SURFACE_ARCHITECTURE.md)
- [驱动管理架构规范](docs/DRIVER_MANAGEMENT_ARCHITECTURE.md)
- [`libxudf` C ABI 契约](docs/LIBXUDF_C_ABI.md)
- [跨生态驱动与 Windows 运行环境规范](docs/FOREIGN_DRIVER_AND_WIN_ENV_ARCHITECTURE.md)

## 参考文献与致谢

XuOS 的能力微内核、异步 I/O 环形队列、可扩展物理/虚拟内存分配器、虚拟文件系统、网络协议栈、后量子隧道与跨系统兼容桥接站在操作系统、计算机体系结构、网络与密码学领域众多开创性研究与开放规范之上。谨向以下论文与标准规范的作者，以及更广泛的系统研究与标准社区（ACM SOSP、USENIX ATC / OSDI / FREENIX、IETF、NIST、OASIS、UEFI Forum、RISC-V International、ARM 等）致以诚挚感谢；除下文学术文献外，XuOS 的句柄能力模型与异步 I/O 工程实践亦受益于 [Fuchsia / Zircon](https://fuchsia.dev/fuchsia-src/concepts/kernel/handles) 内核文档与 Linux [`io_uring`](https://kernel.dk/io_uring.pdf)。

### 微内核能力模型、IPC 与异步 I/O

- **对象能力安全模型（Object-Capability Model）**：Jack B. Dennis & Earl C. Van Horn (CACM, 1966), [*Programming Semantics for Multiprogrammed Computations*](https://doi.org/10.1145/365230.365252) — 对应 `xkernel/handle.xu`、`xkernel/syscall.xu` 与 `xkernel/owned.xu` 中的单调权限衰减、代际句柄表与写时复制 VMO。
- **通信顺序进程（CSP）与类型化通道**：C. A. R. Hoare (CACM, 1978), [*Communicating Sequential Processes*](https://doi.org/10.1145/359576.359585) — 对应 `xkernel/channel.xu`、`xkernel/waitset.xu` 与 `xkernel/fence.xu` 中的类型化 IPC 通道、缓存行隔离无锁 SPSC 共享内存环、`WaitSet` 多路复用与显式同步栅栏。
- **数据面异步 I/O 环（Demikernel PDPIX & `SQPOLL`）**：Irene Zhang, Amanda Raybuck, Pratyush Patel, et al. (ACM SOSP 2021), [*The Demikernel Datapath OS Architecture for Microsecond-scale Datacenter Systems*](https://doi.org/10.1145/3477132.3483569) — 对应 `xkernel/xuring.xu`、`hal/x64/smp.xu` 与 `arch/arm64/hal/smp_arm64.xu` 中的共享内存 `XuRing` 提交/完成队列与 `SQPOLL` 轮询工作线程。
- **硬件内存保护综合（PMP / MPU）**：RISC-V International, *The RISC-V Instruction Set Manual, Volume II: Privileged Architecture*（§3.7.1 Physical Memory Protection）；ARM, *ARMv7-M Architecture Reference Manual*（§B3.5 PMSAv7 MPU） — 对应 `xkernel/mpu.xu`、`arch/embedded/pmp_rv32.xu` 与 `arch/embedded/pmp_thumb.xu` 的能力到 PMP/MPU 区域综合。

### 内存管理、压缩虚拟内存与硬件加固

- **可扩展多核内核设计与每核弹匣缓存（Magazines）**：Austin T. Clements, M. Frans Kaashoek, Nickolai Zeldovich, Robert T. Morris, Eddie Kohler (ACM SOSP 2013), [*The Scalable Commutativity Rule: Designing Scalable Software for Multicore Processors*](https://doi.org/10.1145/2517349.2522712)；Jeff Bonwick & Jonathan Adams (USENIX ATC 2001), [*Magazines and Vmem: Extending the Slab Allocator to Many CPUs and Arbitrary Resources*](https://www.usenix.org/publications/library/proceedings/usenix01/full_papers/bonwick/bonwick.pdf) — 对应 `hal/pmm/pmm.xu` 中的每 CPU 页框弹匣缓存。
- **伙伴分配器与 Slab 对象缓存分配器**：Kenneth C. Knowlton (CACM, 1965), [*A Fast Storage Allocator*](https://doi.org/10.1145/365628.365655)；Jeff Bonwick (USENIX Summer 1994), [*The Slab Allocator: An Object-Caching Kernel Memory Allocator*](https://www.usenix.org/publications/library/proceedings/usenix94/bonwick.html) — 对应 `hal/x64/slab.xu` 与 `hal/x64/heap.xu` 中的 2 的幂次伙伴页与带 SeqLock 保护的 8 档 Slab 缓存。
- **WKdm 压缩虚拟内存**：Paul R. Wilson, Scott F. Kaplan, Yannis Smaragdakis (USENIX ATC 1999), [*The Case for Compressed Caching in Virtual Memory Systems*](https://www.usenix.org/conference/1999-usenix-annual-technical-conference/case-compressed-caching-virtual-memory-systems) — 对应 `hal/x64/vm_compress.xu` 中的 WKdm 4 KiB 内存页压缩与压缩池淘汰。
- **虚拟内存、硬件加固与引导标准**：四级页表、CoW、批量 TLB Shootdown、PCID/PKU/SMEP/SMAP `.ex_table` 异常修复、UEFI / Multiboot、ISO 9660（ECMA-119）与 IETF [*RFC 1951 (DEFLATE)*](https://www.rfc-editor.org/rfc/rfc1951) — 对应 `hal/x64/vmm.xu`、`hal/x64/harden.xu`、`hal/x64/xsave.xu`、`arch/x86_64/boot.S`、`arch/arm64/hal/uart_mmu.xu`、`arch/common/efi_boot_ro.h`、`arch/common/iso9660_ro.h` 与 `arch/common/inflate_ro.h`。

### 调度、虚拟文件系统与存储

- **SunOS VFS / Vnode 抽象**：S. R. Kleiman (USENIX Summer 1986), *Vnodes: An Architecture for Multiple File System Types in Sun UNIX* — 对应 `xkernel/vnode.xu` 中的统一 vnode 分发与挂载表。
- **XuFS、校验和与块文件系统**：IETF [*RFC 3720 (Castagnoli CRC-32C)*](https://www.rfc-editor.org/rfc/rfc3720)、UEFI GPT 1.0、FAT32 与 ext2 — 对应 `fs/xufs.xu` 中的双超级块代际乒乓提交与区段（Extent）存储、`xkernel/block_fs.xu` 与 `fs/installer.xu` 中的块/FAT32/ext2 回写 LRU 缓存，以及 `xkernel/task.xu`、`proc/sched.xu`、`arch/arm64/proc/sched_arm64.xu` 与 `arch/embedded/preempt_sched.xu` 中的 4 频带 O(1) 位图抢占式 SMP 调度器。

### 驱动、设备协议与用户态隔离

- **用户态驱动隔离（`XuDF`）与硬件总线规范**：OASIS [*Virtual I/O Device (VirtIO) Specification*](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html)、NVM Express（NVMe 1.x / 2.0 ZNS）、Serial ATA AHCI 1.3、Intel xHCI 1.0、PCIe SR-IOV、CXL 3.0、UFS 4.0 MCQ 与 Plan 9 `9P2000.L` — 对应 `drivers/devmgr.xu`、`drivers/drvhost.xu` 与 `drivers/iommu_msix.xu` 中的微内核 `DriverHost` 隔离与软件强制 IOVA 弹跳窗口，以及 `drivers/cxl_mem.xu`、`drivers/pcie_sriov.xu`、`drivers/nvme_zns.xu` 与 `drivers/ufshci_mcq.xu` 中的协议仿真模型（`$!cfg(release)`）。

### 网络协议栈、后量子隧道与跨生态桥接

- **IETF TCP/IP 与核心互联网协议**：IETF [*RFC 791 (IPv4)*](https://www.rfc-editor.org/rfc/rfc791)、[*RFC 792 (ICMP)*](https://www.rfc-editor.org/rfc/rfc792)、[*RFC 793 (TCP)*](https://www.rfc-editor.org/rfc/rfc793)、[*RFC 768 (UDP)*](https://www.rfc-editor.org/rfc/rfc768)、[*RFC 826 (ARP)*](https://www.rfc-editor.org/rfc/rfc826)、[*RFC 1035 (DNS)*](https://www.rfc-editor.org/rfc/rfc1035)、[*RFC 2131 (DHCP)*](https://www.rfc-editor.org/rfc/rfc2131) 与 [*RFC 4330 (SNTP)*](https://www.rfc-editor.org/rfc/rfc4330) — 对应 `netstack/wire.xu` 与 `services/netd/main.xu`。
- **后量子隧道（`XUNP`）与软件包签名校验**：NIST [*FIPS 203 (ML-KEM)*](https://doi.org/10.6028/NIST.FIPS.203)、IETF [*RFC 8439 (ChaCha20-Poly1305)*](https://www.rfc-editor.org/rfc/rfc8439) 与 NIST [*FIPS 180-4 (SHA-256)*](https://doi.org/10.6028/NIST.FIPS.180-4) — 对应 `netstack/crypto_tunnel.xu`、`proc/personality.xu` 与 `pkg/crypto.xu`。
- **Mach IPC、BSD `kqueue` 与 TrustedBSD MAC 兼容桥接**：Mike Accetta, Robert Baron, William Bolosky, David Golub, Richard Rashid, Avadis Tevanian, Michael Young (USENIX Summer 1986), *Mach: A New Kernel Foundation for UNIX Development*；Jonathan Lemon (USENIX ATC 2001, FREENIX Track), [*Kqueue: A Generic and Scalable Event Notification Facility*](https://www.usenix.org/publications/library/proceedings/usenix01/freenix01/full_papers/lemon/lemon.pdf)；Robert N. M. Watson (USENIX ATC 2001, FREENIX Track), [*TrustedBSD: Adding Trusted Operating System Features to FreeBSD*](https://www.usenix.org/publications/library/proceedings/usenix01/freenix01/full_papers/watson/watson.pdf) — 对应 `bridge/macos/mach.xu`、`bridge/macos/kqueue.xu`、`bridge/macos/sandbox.xu`、`bridge/macos/apfs.xu` 与 `bridge/macos/oslog.xu`，以及 `services/herald/main.xu`、`services/displayd/main.xu` 与 `compositor/protocol.xu` 中的 PID-1 服务监督与 VMO+Fence 合成协议。

## 开源许可与字体资源

- **代码许可**：采用 [Xu Commercial License 1.0](LICENSE) 商业授权协议（个人学习、非商业与评估用途免费；任何商业、企业、生产环境使用及 AI/ML 训练与数据挖掘均需获取书面商业授权，详见 [xulang.org](https://xulang.org)）。
- **字体说明**：`assets/font.ttf` 包含 Łukasz Dziedzic 创作的 **Lato Regular**，遵循 SIL Open Font License 1.1（详见 [`assets/FONT_LICENSE.txt`](assets/FONT_LICENSE.txt)）。
