<p align="center">
  <a href="https://os.xulang.org"><img src="https://xulang.org/xu_classic.svg" alt="XUOS Logo" width="88" height="88"></a>
</p>

<h1 align="center">XUOS</h1>

<p align="center">
  <b>基于 Xu 语言编写的无 GC（Zero-GC）独立编译多架构能力微内核操作系统</b><br>
  <sub>以一套 6 层隔离架构代码库同时覆盖桌面、移动终端、服务器与嵌入式微控制器（x86_64、AArch64、RISC-V 64、ESP32-P4、RISC-V 32、Cortex-M4）。</sub>
</p>

<p align="center">
  <a href="README.md">English</a> | <b>简体中文</b>
</p>

<p align="center">
  <a href="https://github.com/xulang-org/xuos/releases"><img src="https://img.shields.io/github/v/release/xulang-org/xuos?label=Release&color=0284c7" alt="Release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Xu_Commercial_1.0-blue.svg" alt="License"></a>
  <a href="https://os.xulang.org"><img src="https://img.shields.io/badge/Homepage-os.xulang.org-rose" alt="Homepage"></a>
  <a href="https://github.com/xulang-org/xu"><img src="https://img.shields.io/badge/Toolchain-Xu%20v0.20.28%2B-amber" alt="Xu v0.20.28+"></a>
  <a href="#支持架构与运行形态"><img src="https://img.shields.io/badge/Targets-x86__64%20%C2%B7%20AArch64%20%C2%B7%20RV64%20%C2%B7%20ESP32--P4%20%C2%B7%20RV32%20%C2%B7%20Cortex--M4-6366f1" alt="Targets"></a>
</p>

---

**XUOS**（`xuos`，`v0.81.0`）是使用 **Xu（`Xu v0.20.28+`，`--profile=freestanding`）** 构建的多架构能力微内核操作系统：无垃圾回收器、无外部内核运行时依赖，并在全仓 319 个 `.xu` 源文件、51 个物理包之间由编译器与门禁脚本强制执行分层隔离边界。

内核核心（`@xuos/xkernel`、`@xuos/proc`、`@xuos/hal`、`@xuos/drivers`）负责能力对象治理（`HandleTable`、三级 `256 MiB` Radix `Vmo`、`XuChannel`、`WaitSet`、`XuRing` SQPOLL、`DmaFence`、`IommuDomain`）；图形合成、网络协议栈、跨端 XUNP 传输、混合签名包管理、密钥链/安全代理、音频混音、电源与门户策略则由 **PID-1 `XuHerald`** 监管的 11 个用户态 `.xapp` 系统守护进程隔离承担，彻底迁出 Ring 0 / EL1 特权边界。

## 支持架构与运行形态

| 目标架构 | 运行模式与平台配置 | 核心能力概要 | 验证命令 |
| :--- | :--- | :--- | :--- |
| **`x64-none`** | x86_64 长模式（SMP 双核，`128M`） | 14 MiB 独立内核窗口（`[18M, 32M)`）、SMEP/SMAP/UMIP/PKU/XSAVE、MSI-X、VirtIO 1.0 + e1000e/VMXNET3 + NVMe + AHCI + xHCI、60 子系统 QEMU 全量套件与 Release 裁剪版 | `make verify` / `make verify-release` |
| **`arm64-none`** | AArch64 EL1/EL0（`virt` SMP 双核，`512M`） | 48-bit 4 KiB MMU、GICv2/GICv3 抢占调度、每核独立 `TTBR0` 与内核栈、SMMUv3 代理、PCIe xHCI/SVGA3/e1000e/VMXNET3、EL0 `.xex`/`.xapp` 及 Linux/macOS/Windows ARM64 客体应用（`desktop` / `mobile` 双形态） | `make verify-arm64` / `make verify-arm64-release` / `make verify-arm64-mobile` |
| **`riscv64-none`** | RISC-V 64 Sv39 S-mode/U-mode（`virt` SMP 双核，`256M`） | OpenSBI 引导、FDT 发现、`4 GiB` PMM + 64 位动态内核 Arena、Sv39 `W^X`/`SUM=0`/`RO_LOCKED`/`DMA_PINNED`、HSM 双核 SMP + SBI IPI/RFENCE + PLIC 外部中断 + Hart 1 零系统调用 `XuRing` `SQPOLL`、VirtIO-MMIO Blk/RNG/Net（`XuFS v4` + WAL + CoW 克隆 + FAT32 + ext2 + SLIRP DHCP/ICMP + RFC 8446 TLS 1.3）、原生 `XEX_ARCH_RISCV64` `.xapp` 10 守护进程 `XuHerald` 集群与 Linux ELF64 客体 | `make verify-riscv64` / `make verify-riscv64-release` |
| **`esp32p4`** | 双核 RISC-V（`esp32p4` rev 3.x） | CLIC 中断、1 ms `SYSTIMER` 抢占调度、CPU1 SMP 启动，提供 ESP-IDF `xuos_kernel` 与 `freertos` 替换组件 | `make check-esp32p4` / `make esp32p4` |
| **`rv32-none`** | 32 位 RISC-V（`virt`） | 协作/抢占调度、PMP 硬件域表编译与 `xkernel` 核心自检 | `make verify-embedded` |
| **`thumb-none`** | ARM Cortex-M4（`mps2-an386`） | MPU 硬件域表编译（`<= 8` 区域）与 `xkernel` 核心自检 | `make verify-embedded` |

## 6 层架构与物理包布局

依赖严格单向向下（`Layer 5 -> Layer 0`），由 [`scripts/check_layering.py`](scripts/check_layering.py) 强制检查（`0` 环依赖、`0` 跨层逆向、`0` 跨架构泄漏、`0` Shell 泄漏）：

| 层级 | 目录与物理包 | 核心职责 |
| :--- | :--- | :--- |
| **Layer 0：启动与入口** | `main.xu`、`arch/{x86_64,arm64,esp32p4,qemu32,embedded}/` | 各架构裸机启动入口、链接脚本、汇编陷阱向量、AArch64 EL1/EL0 与嵌入式板级运行器 |
| **Layer 1：HAL 硬件抽象底座** | `hal/{arch.xu,pmm/,x64/}` | `ArchPlatformOps`/`ArchUserOps` 契约、跨架构 4 GiB 物理帧分配器（`pmm`）、x64 IDT/APIC/VMM/XSAVE/PKU/WKdm |
| **Layer 2：统一驱动框架（`XuDF`）** | `drivers/`、`libxudf/` | 42 个无堆 freestanding `.xu` 模块（`0` 处 `#hal` 逆向导入）：`DevMgr`、`ClassOps`、`DriverHost` 注册表与 VirtIO 1.0/1.2/1.3、NVMe、AHCI、xHCI、IOMMU/SMMU、CXL、SR-IOV；`libxudf` 冻结 C ABI 支撑 Ring 3 / EL0 驱动宿主 |
| **Layer 3：微内核与进程执行** | `xkernel/`、`fs/`、`net/`、`xucore/`、`proc/` | 能力原语（`OwnedFrame`、三级 `256 MiB` Radix `Vmo`、`HandleTable`、`XuChannel`、`WaitSet`、`XuRing`、`DmaFence`）、`XuFS` CRC32C/WAL 文件系统（`64 MiB` 文件）、Socket 抽象、跨架构 `#xuos/xucore` 分发与多核抢占 Ring 3 加载调度 |
| **Layer 4：桥接层与用户态 SDK** | `bridge/{macos,windows}/`、`surfaces/`、`sys/`、`sysd/`、`xdf/`、`compositor/`、`netstack/`、`pkg/`、`audio/`、`xunp/` | Darwin/XNU 与 Windows/NT 兼容桥接、开发期交互契约（`surfaces/` 在 Release 构建中完全剥离）以及各领域用户态运行包 |
| **Layer 5：守护进程、形态壳与应用** | `services/`、`shells/`、`apps/`、`shell/` | 11 个 `.xapp` 守护进程、`XuMobile` / `XuEmbedded` 形态壳、原生桌面 `.xapp` 应用套件与 Ring 0/EL1 命令行终端 |

## 用户态服务治理、多端形态与兼容层

### 11 大隔离 `.xapp` 系统守护进程（`services/`）

统一由 **PID-1 `XuHerald`**（`services/herald/`）按依赖拓扑拉起并监管，内置 Service Bus 最小权限 ACL、退避重启策略以及崩溃后的资源与主控权自动回收：

- **`XuDisplayD`**（`services/displayd/`）：独占 Display Master 与 Input Master，经由共享 VMO（最高 `32 MiB` / `8192` 页）与显式 `DmaFence` 完成多进程合成输出，并按 Z 序焦点路由 RFC 8439 `ChaCha20-Poly1305` 加密认证输入事件。
- **`XuNetD`**（`services/netd/`）：独占 Net Master 接管 VirtIO-Net 二层帧面，向用户态提供 ARP、ICMP、DHCPv4 租约与续租、RFC 1035 DNS 缓存、TCP/UDP 与 RFC 8446 TLS 1.3（`TLS_CHACHA20_POLY1305_SHA256`、`TLS_AES_128_GCM_SHA256`、X25519、Ed25519/ECDSA-P256 X.509 SAN 校验、`KeyUpdate`、真实 `https://` 重定向升级与 `NETD_OP_TLS13_XUNP_LOOP`）。
- **`XuXunpD`**（`services/xunpd/`）：跨端 XUNP v1 传输守护进程，支持帧级 CRC-16 校验、跨设备输入/存储/网络转发与 ML-KEM-768 + ChaCha20-Poly1305 加密认证隧道。
- **`XuPkgD`**（`services/pkgd/`）：校验 `Ed25519`（RFC 8032）+ `ML-DSA-65`（NIST FIPS 204）混合签名 `.xapp` 包清单与 SHA-256 完整性，管理按 AppID 隔离的可写持久化 `/data/apps/<id>/` 目录，并在 `XAPP_CAP_CRASH_ADMIN` 权限下回收崩溃转储。
- **`XuAudioD`**（`services/audiod/`）：独占 Audio Master（`XU_SYS_AUD_CTL`），对只读 VMO PCM 音频流执行 CRC 校验与饱和混音，输出至 AC97 / VirtIO-Snd 硬件。
- **`XuKeychainD`、`XuSecAgentD`、`XuLifecycleD`、`XuPowerD`、`XuPortalD`**：负责密钥链/凭据代理、安全策略校验、应用内存压力生命周期治理、热限制/OPP 休眠仲裁及会话级存储/设备能力门户代理。

### 原生 `.xapp` 应用与跨生态客体兼容

- **原生应用套件（`apps/`、`shells/`）**：`XuDesktop`（自适应分辨率 Ring 3 合成桌面：左侧自动隐藏与拖拽重排 Dock、底部自动隐藏三工作区切换条、可自由拖拽桌面图标、Aero Snap 与六分类系统设置）、`XuInstaller`（GPT + FAT32 + XuFS v4 分层目录 inode 图形磁盘安装器）、`XuBrowser`（`Horizon v0.16.1` 零警告集成）、`XuAtelier`（`#ui/widgets` 组件工作室）、`XuFolio`、`XuForge`、`XuHallmark`、统一 `XuPrompt`（内置原生 `/bin/xu` 编译器与标准库）、`XuScope`、`XuNative`、`XuHosted`，以及手机壳 `XuMobile` 与扫描线 DMA 嵌入式壳 `XuEmbedded`。
- **多生态客体运行（`proc/`、`bridge/`）**：隔离运行未修改 Static-PIE **Linux ELF64**（`x86_64`/`arm64`）、**macOS Mach-O**（`__DATA_CONST`、XNU Mach IPC、BSD `kqueue`/`kevent64`、GCD、CommPage、APFS、Seatbelt、代码签名与 `launchd`）及 **Windows PE32+** 程序与 `.sys` `WinDrvHost` 驱动宿主。

## 安全与内存隔离机制

- **内核与硬件加固**：严格 4 KiB `W^X`（`CR0.WP`）、`CR4.SMEP`、`CR4.SMAP`（`STAC`/`CLAC`）、`CR4.UMIP`、`CR4.PKU`/`PKRU`、`CR4.OSXSAVE`（256-bit AVX/AVX2）、TSS `IST1` 保护页；AArch64 EL1/EL0 48-bit 地址空间隔离及 `RO_LOCKED` / `DMA_PINNED` PTE 不变量守卫。
- **句柄与并发安全**：原子 `HandleTable` 槽位/代数校验配合阻塞系统调用路径（`WaitSet`、`Proc`、`DrvHost`）全路径 `resolve_and_retain` / `cap_release_object` 强引用计数防 UAF、SMP 中断自旋锁保护以及 ARM64 页表批量销毁边界保护（`l3_batch_64`）。
- **用户态最小权限与三平台统一转译主干**：签名 `.xex` 逐页 SHA-256 校验（`CS_HARD | CS_KILL`）、能力位 VFS 与 Service Bus ACL 审计环、独占式硬件主控权隔离以及基于 `libxudf` + IOMMU/SMMUv3 的用户态驱动宿主隔离。统一的三平台转译层可运行 Linux ELF64、macOS Mach-O（多 `.dylib`、ObjC Blocks）与 Windows PE32+（多 `.dll`、`DllMain`）应用及常驻 Ring-3 `.ko`/`.dext`/`.sys` 外来驱动，全部收口于 `XuDisplayD`（含 Virgl 3D）、`XuAudioD`、`XuNetD`、`ExecGuard` 与 `PermMgr`。

## 快速开始

### 依赖环境

- **Xu 编译器工具链**：`Xu v0.20.28+`（默认位于 `../xu`，或通过 `XU=/path/to/xu`、`XU_ROOT=/path/to/xu` 指定）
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
qemu-system-x86_64 -cdrom xuos-v0.81.0-x86_64.iso -m 512M -smp 2 -vga std
# 也可直接在 VMware / VirtualBox / UTM / Proxmox 中作为 CD/DVD 光驱挂载启动（建议内存 512 MiB，最低 256 MiB）。

# AArch64 UEFI 可启动光盘镜像（自带 BOOTAA64.EFI + 稀疏 XuFS 内存盘 + UEFI GOP / ramfb）
qemu-system-aarch64 -M virt -cpu max -m 512M -smp 2 -bios AAVMF_CODE.fd \
  -device ramfb -device virtio-scsi-pci -device scsi-cd,drive=cd0 \
  -drive if=none,id=cd0,media=cdrom,readonly=on,file=xuos-v0.81.0-arm64.iso
# 也可直接在 UTM / VMware Fusion ARM / Parallels / Proxmox ARM64 中通过 UEFI 光驱启动。

# 多架构 QEMU 直启镜像包（嵌入式均通过 QEMU 直启）
tar -xzf xuos-v0.81.0-x86_64-qemu.tar.gz && cd xuos-v0.81.0-x86_64-qemu
./run-qemu.sh          # shell | release | gui

tar -xzf xuos-v0.81.0-arm64-qemu.tar.gz && cd xuos-v0.81.0-arm64-qemu
./run-qemu-arm64.sh    # shell | release | mobile | gui

tar -xzf xuos-v0.81.0-embedded-qemu.tar.gz && cd xuos-v0.81.0-embedded-qemu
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

XuOS 的能力微内核、异步 I/O 环形队列、可扩展物理/虚拟内存分配器、虚拟文件系统、网络协议栈、后量子隧道与跨系统兼容桥接站在操作系统、计算机体系结构、网络与密码学领域众多开创性研究与开放规范之上。完整论文、标准规范与致谢清单见 [REFERENCES.md](REFERENCES.md)（每次正式发布前强制核对并更新）。

## 开源许可与字体资源

- **代码许可**：采用 [Xu Commercial License 1.0](LICENSE) 商业授权协议（个人学习、非商业与评估用途免费；任何商业、企业、生产环境使用及 AI/ML 训练与数据挖掘均需获取书面商业授权，详见 [xulang.org](https://xulang.org)）。
- **字体说明**：`assets/font.ttf` 包含 Łukasz Dziedzic 创作的 **Lato Regular**，遵循 SIL Open Font License 1.1（详见 [`assets/FONT_LICENSE.txt`](assets/FONT_LICENSE.txt)）。
