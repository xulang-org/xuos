# XUOS 原生内核架构规划（XuCore）与跨平台功能桥接方案

> **定位声明**：XUOS 不是“用 Xu 语言重写一遍 XNU/Darwin 或 Linux”，而是拥有独立架构与原生 ABI 的 **XuCore** 内核——把 Xu 语言的核心特长（零 GC 编译期所有权、原生 CSP 协程与强类型通道、符号化错误流、严格隔离的 `unsafe` 边界）直接转化为操作系统内核机制；Linux、macOS、Windows 应用支持则统一降级为薄的**功能桥接层（Functional Bridges）**。
>
> **实现状态说明（v0.76.0，P1–P7 及 Wave 15 安全加固与去伪造完成）**：第 1 节表格记录的是 P1 改造前的历史基线诊断；当前代码已完成 P1–P7 全阶段落地，关键重构进展如下：`unsafe` 边界收敛并集中至 HAL/MM/Syscall 底层、原生 `XU_SYS_*` 错误码归一化为 `KERR_*`、系统调用经 `proc/personality.xu` 按进程 Personality 隔离分发、每进程动态 `ProcContext`（独立 8 页内核栈）与真实 PID/PPID、`xkernel/task.xu` + `xkernel/vnode.xu` + `hal/arch.xu` 跨架构抽象统一、`#xuos/sys` 与 `#xuos/xdf` 用户态包去重提取，以及由根目录 `xu.xun` 驱动的单一版本门禁。

---

## 1. 现状诊断：为什么当前 XUOS 还没发挥 Xu 的特长

| 问题维度 | 当前代码现状 | 根因 |
| :--- | :--- | :--- |
| **内核身份错位** | `KERNEL_DARWIN_SRCS` 占 11 个核心文件，`mach.xu` 直接标称 `XNU-Hybrid-24.0.0`；自研桌面与浏览器需编译成 `--target=linux-x64` / `macos-x64` 才能运行 | 借用了 Darwin/Linux 的抽象作为内核骨架，没有定义 XUOS 自己的内核对象模型与原生 ABI |
| **“用 Xu 语法写 C”** | 满屏全局静态数组、`*raw T` 指针偏移算术、数百处 `unsafe` 块、手工配对 `pmm_free_frame`、魔数错误码 `0xFFFFFFFFFFFFFFF2u64` | 仅把 Xu 当成带语法糖的 C，未启用所有权 RAII、安全借用与 `>>`/`>>>` 错误流 |
| **进程与 IPC 割裂** | `user.xu` 通过单槽 `CpuLocal` + `saved_cl`/`saved_ufd_table` 同步嵌套跑子程序；桌面与内核靠 `/dev/cmd` 字符串与 `/proc/app_out` 交互；同时并存 Mach Port、Pipe、kqueue、GCD 四套机制 | 缺少统一的原生 `Process`/`Task`/`Handle`/`Channel` 核心抽象 |

好消息是：底层 **PMM、4 级 VMM（含 CoW/W^X/SMEP/SMAP/PKU）、SMP、IDT、VirtIO/NVMe/AHCI/xHCI/Net 驱动** 与 60 项 QEMU 硬件验证基座已经跑通，可以完整保留为 **HAL（硬件抽象层）**，无需推倒重来。

---

## 2. XuCore 原生内核：把 Xu 的 5 大特长做成内核灵魂

### 2.1 零 GC 编译期所有权 → 物理页与内核对象 RAII
- 将 `pmm.xu` / `vmm.xu` 的裸 `u64` 物理地址封装为所有权值类型：
  - `OwnedFrame`：持有 1 个 4 KiB 物理页帧（含引用计数语义），作用域退出或出错早退时由 `drop()` 确定性归还 PMM，杜绝失败分支漏释放。
  - `Vmo`（Virtual Memory Object）：管理一组物理页，支持零拷贝 CoW 克隆、跨进程通道传递与帧缓冲共享映射。
  - `AddressSpace`：封装用户态 4 级页表（PML4），销毁时自动回收全部用户页表与页帧。
  - `Handle`（Capability）：带权限位（`READ | WRITE | TRANSFER | WAIT | MAP`）的内核对象句柄，进程退出时 `HandleTable` 确定性释放所有引用。

### 2.2 原生 CSP 并发（`xu` + `chan`）→ 内核原生 `Channel` 与 `Task`
- **统一 IPC 原语 `XuChannel`**：双向/单向强类型消息通道，支持：
  - 小消息内联零分配传输（`<= 256 B`）；
  - **句柄与 `Vmo` 所有权转移（Zero-Copy Transfer）**，直接覆盖大块数据、帧缓冲、网络包和图形合成需求；
  - 原生阻塞/唤醒与多路复用 `WaitSet`（对应 Xu 语言的 `select` 语义）。
- **统一调度模型 `XuTask`**：
  - 取代 `sched.xu` 16 槽轮询和 `user.xu` 单槽同步 `enter_ring3`；
  - 内核任务与 Ring 3 用户线程共享同一套可抢占 SMP 调度器（支持优先级/QoS 提示 + Channel 等待队列唤醒），彻底消除 `saved_cl` / `saved_ufd_table` 嵌套保存。
- **消灭 `/dev/cmd` 字符串胶水**：桌面合成器、浏览器、终端、文件系统服务、网络服务全部通过标准 `XuChannel` + 共享 `Vmo` 通信。

### 2.3 符号化错误流（`>>` / `>>>`）→ 内核统一 `KernelError`
- 定义统一强类型错误枚举 `KernelError`：
  `Ok | NoMem | InvalidArg | BadHandle | AccessDenied | NotFound | AlreadyExists | WouldBlock | PeerClosed | BadAddress | IoError | NotSupported`。
- `xkernel/` 内部函数统一用 `>> KernelError.xxx` 抛错、调用方用 `>>>` 传播或就地处理；**仅在 `bridge/*` 边界层**翻译成 Linux `-errno`、Darwin `errno`/`kern_return_t` 或 Windows `NTSTATUS`。

### 2.4 安全借用（`&T` / `$&T`）→ `unsafe` 严格锁死在 `hal/`
- **硬边界规范**：
  - `hal/`（启动、IDT/GDT/TSS、SMP、PMM/VMM 底层页表、MMIO 驱动、`copy_from_user`/`copy_to_user`、上下文切换）：允许 `unsafe` 与 `*raw T`。
  - `xkernel/`（对象管理、调度、Channel、Vmo、VFS、网络协议栈）与 `bridge/`：**默认零 `unsafe`**，通过安全切片、借用引用和所有权句柄操作数据。

### 2.5 原生 ABI（`--target=xuos-x64`）与精简原生 Syscall 集
原生系统调用采用 `syscall` 指令（`RAX` 为调用号，最高位标识命名空间：`0x0000_xxxx` 为 XuCore 原生，`bridge/*` 通过进程所属 Personality 自动路由，不再混用魔数前缀）。

| 类别 | 原生 Syscall（草案，~22 个） | 说明 |
| :--- | :--- | :--- |
| **进程与任务** | `xu_proc_spawn`, `xu_proc_exit`, `xu_task_spawn`, `xu_task_yield`, `xu_task_exit`, `xu_task_sleep` | 真正的多进程与多线程/协程载体 |
| **句柄与能力** | `xu_handle_dup`, `xu_handle_close`, `xu_handle_rights` | 最小权限能力传递与回收 |
| **通道与等待** | `xu_chan_create`, `xu_chan_send`, `xu_chan_recv`, `xu_waitset_create`, `xu_waitset_ctl`, `xu_waitset_wait` | 原生 CSP 通信与 `select` 多路复用（同时支持带 `Handle`/`Vmo` 转移） |
| **内存与映射** | `xu_vmo_create`, `xu_vmo_clone_cow`, `xu_vmar_map`, `xu_vmar_unmap`, `xu_vmar_protect` | 统一替代 `mmap`/`munmap`/`mprotect`/OOL CoW/共享帧缓冲 |
| **时钟与系统** | `xu_clock_now`, `xu_entropy`, `xu_sys_info` | 高精度单调/墙钟时间、硬件熵源、系统状态只读查询 |

> **关键设计**：文件系统（XuFS/9P/FAT32/ext2）、网络（TCP/UDP/DNS）、图形显示（Display/Input）在 XuCore 中均表现为**可打开/绑定的 `Handle`（底层走 `XuChannel` + 共享 `Vmo`）**，无需为每个设备新增大量特化 syscall 或硬编码 `VFD_10..27`。

---

## 3. Linux / macOS / Windows 应用适配：纯功能桥接层

三大外部生态**不参与内核核心设计**，统一作为可插拔的 **Personality Bridge（功能桥接层）** 挂载在 XuCore 之上。每个桥接层只做两件事：
1. **可执行文件加载器（Loader）**：解析二进制格式、设置目标平台 TLS/栈/寄存器约定、绑定对应 Personality；
2. **功能翻译器（Translator）**：将目标平台的 syscall 或系统 DLL 调用，直接映射为 XuCore 原生对象调用与错误码翻译。

| 维度 | `bridge/linux`（Linux x86_64） | `bridge/macos`（macOS x86_64） | `bridge/windows`（Windows x86_64） |
| :--- | :--- | :--- | :--- |
| **二进制格式** | ELF64 (`ET_EXEC` / Static-PIE `ET_DYN` + RELRO) | Mach-O 64 (`LC_SEGMENT_64` + `__DATA_CONST`) | PE32+ (`IMAGE_NT_HEADERS64` + `.reloc` + IAT) |
| **TLS / 线程块** | `FS_BASE` (`arch_prctl`) | `GS_BASE` + 只读 CommPage VMO | `GS_BASE` → 合成 `TEB` / `PEB` 页（标准偏移） |
| **调用入口** | Linux `syscall`（`RAX = 0..335`） | Darwin BSD (`0x2000000+`) & Mach (`0x1000000+`) | **IAT 桥接桩（Thunk）**：加载 PE 时将 `kernel32.dll` / `ntdll.dll` / `ucrtbase.dll` 导入表直接绑定到内核/用户态桥接桩（无需重实现完整 NT 内核） |
| **内存映射桥接** | `mmap`/`munmap`/`mprotect` → `Vmo` + `AddressSpace` | `mmap`/OOL CoW → `Vmo` (`clone_cow`) | `VirtualAlloc`/`VirtualFree`/`VirtualProtect` → `Vmo` + `AddressSpace` |
| **文件与 I/O 桥接** | `openat`/`read`/`write`/`stat`/`getdents64`/`pipe2` → `VfsNode` / `XuChannel` | `open`/`read`/`write`/`kqueue` → `VfsNode` / `WaitSet` | `CreateFileW`/`ReadFile`/`WriteFile`/`CloseHandle`/`GetStdHandle` → `VfsNode` / `Handle` |
| **并发与 IPC 桥接** | `clone`/`futex`/`rt_sig*` → `XuTask` / `WaitSet` | Mach Port → `XuChannel`；GCD → `XuTask` 池；`libnotify` → 共享只读 `Vmo` | `CreateThread`/`WaitForSingleObject`/`Sleep`/`ExitProcess` → `XuTask` / `WaitSet` |
| **代码来源与瘦身** | 复用现有 `user.xu` + `exec_vfs.xu` 中 Linux 部分并改调 `xkernel` | 将现有 11 个 `KERNEL_DARWIN_SRCS` 瘦身收口为桥接实现，移除“内核即 XNU”耦合 | 新增轻量 `pe_loader.xu` + `win32_bridge.xu`（聚焦 CLI/文件/内存/网络/图形核心 API 桥接） |

> **为什么 Windows 采用 IAT 桥接桩而不是模拟完整 NT Syscall？**
> Windows 的 `ntdll` syscall 号跨版本不稳定，而几乎所有 Windows x64 程序（包括 Xu 编译器生成的 `--target=windows-x64` 程序）都通过 PE 的 Import Address Table（IAT）调用 `kernel32.dll` / `ntdll.dll` / `ws2_32.dll`。在 PE 加载期把常用导出函数直接解析到 XUOS 桥接桩，实现成本不到完整 NT 内核的 1/10，且能直接复用 XuCore 原生对象。

---

## 4. 目标目录结构（4 层清晰解耦）

```text
xuos/
├── arch/x86_64/          # 引导汇编 boot.S 与 linker.ld
├── hal/                  # [Layer 1: 硬件抽象与驱动 — 唯一允许 unsafe 的底层]
│   ├── cpu/              # idt.xu, smp.xu, xsave.xu, harden.xu, serial.xu, rtc.xu
│   ├── mm/               # pmm.xu, vmm.xu, heap.xu, slab.xu, vm_compress.xu
│   └── drv/              # pci.xu, blk.xu, nvme.xu, ahci.xu, rng.xu, fb.xu, vgpu.xu, input.xu, xhci.xu, v9p.xu, net.xu
├── xkernel/              # [Layer 2: XuCore 原生内核 — 安全 Xu + 所有权 + Channel]
│   ├── error.xu          # KernelError 统一错误类型
│   ├── owned.xu          # OwnedFrame, Vmo, AddressSpace (Zero-GC RAII)
│   ├── handle.xu         # Capability Handle & HandleTable
│   ├── channel.xu        # XuChannel (内联消息 + 零拷贝 Handle/Vmo 转移)
│   ├── waitset.xu        # 原生多路复用 WaitSet (对齐 Xu select)
│   ├── task.xu           # XuTask & SMP 抢占/阻塞调度器
│   ├── process.xu        # XuProcess (多进程隔离、Personality 绑定)
│   ├── vfs.xu            # 统一对象/文件命名空间 (挂载 XuFS/9P/FAT32/ext2/设备)
│   └── syscall.xu        # XuCore 原生 ~22 个 syscall 分发器
├── bridge/               # [Layer 3: 三大生态薄功能桥接层]
│   ├── linux/            # elf_loader.xu, linux_syscall.xu, linux_signal.xu
│   ├── macos/            # macho_loader.xu, darwin_bsd.xu, mach_bridge.xu, commpage_bridge.xu
│   └── windows/          # pe_loader.xu, teb_peb.xu, win32_bridge.xu
├── shell/                # Ring 0 诊断 Shell 与自检入口
├── userprog/             # [Layer 4: XUOS 原生用户态与三平台桥接验证程序]
│   ├── desktop/          # XUOS Studio（从 linux/macos 迁移为 --target=xuos-x64 原生）
│   ├── browser/          # XuBrowser（迁移为 --target=xuos-x64 原生）
│   └── compat_tests/     # linux_app, macos_app, windows_app 三端桥接回归测试
└── docs/
    └── XU_KERNEL_ARCHITECTURE.md
```

---

## 5. 分阶段实施路线图（每阶段保持 `make verify` 全绿）

### Phase 1：XuCore 地基与所有权封装（零破坏）
- **目标**：建立 `xkernel/` 核心原语，让 Xu 的所有权和错误流先在内核落地。
- **交付**：
  1. 新增 `xkernel/error.xu`（`KernelError`）、`xkernel/owned.xu`（`OwnedFrame` / `Vmo` / `AddressSpace` RAII 包装）；
  2. 新增 `xkernel/handle.xu`（`HandleTable` + 权限位）与 `xkernel/channel.xu`（`XuChannel` + 零拷贝 `Vmo` 转移）及 `xkernel/waitset.xu`；
  3. 增加对应 QEMU 自检项（`xucore_own_test`、`xucore_chan_test`），原有 60 项测试 100% 保持通过。

### Phase 2：真正的多进程模型与统一调度器
- **目标**：干掉 `user.xu` 里的单槽 `CpuLocal` 嵌套执行（`saved_cl`/`saved_ufd_table`），让 Ring 3 进程成为调度器一等公民。
- **交付**：
  1. 新增 `xkernel/process.xu` 与 `xkernel/task.xu`，每个进程独立拥有 `AddressSpace`、`HandleTable`、Personality 标识（`Native` / `Linux` / `MacOS` / `Windows`）；
  2. 调度器支持真正的 Ring 0 / Ring 3 并发任务切换与 `XuChannel` 阻塞唤醒；
  3. `userprog/desktop` 与 `userprog/browser` 可作为真正并发的独立进程运行（不再阻塞父进程栈）。

### Phase 3：XuCore 原生 Syscall 与图形/输入通道化
- **目标**：上线 ~22 个原生 syscall，淘汰 `/dev/cmd` 字符串通道和 `/dev/fb0` 整帧拷贝。
- **交付**：
  1. 实现 `xkernel/syscall.xu`；
  2. 帧缓冲改用共享 `Vmo`（零拷贝映射 + 脏矩形提交消息走 `XuChannel`），键盘鼠标事件走原生 `XuChannel` + `WaitSet`；
  3. 目录整理：将底层驱动归入 `hal/`，将现有 Linux/Darwin 代码迁入 `bridge/linux/` 与 `bridge/macos/`，并把 `mach_bridge` / `kqueue` / `gcd` 改写为调用 `XuChannel` / `WaitSet` / `XuTask`。

### Phase 4：Windows 功能桥接层（`bridge/windows`）
- **目标**：补齐 Linux + macOS + Windows 三端应用桥接闭环。
- **交付**：
  1. 实现 `bridge/windows/pe_loader.xu`（解析 PE32+ 头、节表 W^X 映射、基址重定位、IAT 解析）；
  2. 实现 `bridge/windows/teb_peb.xu`（`GS_BASE` TEB/PEB 初始化）与 `bridge/windows/win32_bridge.xu`（桥接 `kernel32.dll`/`ntdll.dll` 核心文件、控制台、内存、线程、时钟 API 到 XuCore）；
  3. 用 `xu build --target=windows-x64` 编译 `userprog/guest_cli.xu` 为 `/bin/windows_app.exe`，加入 `make verify` 自动化验证。

### Phase 5：`xu` 编译器与运行时接入 `--target=xuos-x64`
- **目标**：让 XUOS 成为 Xu 语言的一等原生目标平台。
- **交付**（联动 `xulang-org/xu` 仓库）：
  1. 在编译器 `driver` / `codegen` 增加 `--target=xuos-x64`（生成静态 PIE ELF64，标记 XUOS 原生 ABI）；
  2. 在 `xu/src/runtime/core/` 新增 `os_xuos.xu`，将 Xu 运行时的内存分配、文件/网络、时钟以及 `xu`/`chan` 调度直接对接 `xkernel/syscall.xu`；
  3. 将 `userprog/desktop`（XUOS Studio）和 `userprog/browser`（XuBrowser）切换为 `--target=xuos-x64` 原生构建；Linux / macOS / Windows 仅保留作为应用兼容桥接层运行外部程序。

---

## 6. 关键架构红线（后续开发约束）

1. **核心不反向依赖桥接**：`hal/` 和 `xkernel/` 禁止引用 `bridge/*` 的任何类型或常量。
2. **新增内核能力先做原生，再做桥接**：新功能（如音频、GPU 合成、多进程剪贴板、安全沙箱）一律先设计为 XuCore 原生对象与 `XuChannel` 协议，三大桥接层按需映射。
3. **`unsafe` 只减不增**：`xkernel/` 与 `bridge/` 新代码默认禁止裸指针算术；需要跨 Ring 3 拷贝或硬件操作时，统一调用 `hal/` 提供的安全封装。
4. **测试门禁不退化**：每个 Phase 合入 `dev` 前必须通过 `make check`、`make all` 与 `make verify`。

---

## 7. 当前安全模型（P1）

在全面迁入每进程 `XuProcess`（P4）之前，现有会话级隔离遵循以下安全边界：

1. **沙箱继承与衰减**：`syscall_session_inherit` 确保沙箱父进程通过 `user_exec_with_argv` 拉起的子进程继续保持沙箱身份且能力不超出父进程；只有位于 `/apps/` 根目录且不含 `..` 路径穿越的可信 `.xapp` bundle 允许使用自身 `manifest.xun` 权限，其他路径对父沙箱能力取交集；所有 `.xapp` 在 seed 失败或非 XEX 时仍强制进入沙箱兜底，绝不以非沙箱身份运行。
2. **策略按进程/会话生效**：`user_vfs_check_ro`、`user_vfs_check_tmp_write` 与网络能力检查同时约束原生 `.xex` 与沙箱内非原生 guest（ELF/Mach-O/PE），并禁止任何沙箱会话打开或写入 `/dev/cmd`。
3. **XuRing 裸块访问**：`xuring_exec_blk_io`（包括 AP 核 SQPOLL 路径）在沙箱环下禁止所有裸扇区写操作，裸扇区读操作必须持有 `XAPP_CAP_VFS_RO`。
4. **驱动宿主与诊断 Syscall**：在 P4 引入 `DriverHost` capability handle 之前，`XU_SYS_DRV_MAP_MMIO..XU_SYS_DRV_INFO` 仅开放给由内核直接拉起的非沙箱宿主；`drv_sys_pci_cfg` 禁止 Ring 3 写入 VID/DID、BAR、ROM BAR (`0x30..0x33`) 及 PCI-to-PCI 桥窗口寄存器 (`0x18..0x3C`)；`XU_SYS_DIAG_RUN` 对沙箱会话要求 `XAPP_CAP_POWER`。
5. **遗留 Syscall 隔离**：`SYS_GETINFO` (`2`) 与 `SYS_FS_READ` (`3`) 仅对 native 裸 ELF（`guest_abi == 0`）生效，避免与 Linux `open`/`close` 冲突，且 `SYS_FS_READ` 同样受 `user_vfs_check_ro` 策略约束。

---

## 8. 构建配置（P2）

1. **`KERNEL_DIAG` 开关**：通过文件选择机制区分诊断构建与发布构建——`KERNEL_MAIN_SRCS` 链接 `kconfig/diag_on.xu`（`const KERNEL_DIAG = true`），`KERNEL_RELEASE_SRCS` 替换为 `kconfig/diag_off.xu`（`const KERNEL_DIAG = false`）。
2. **Release 构建与验证（`make release` / `make verify-release`）**：生成 `build/os_release.elf` 并通过 `scripts/verify_release.py` 验证。当 `KERNEL_DIAG = false` 时，关闭启动期合作调度自检与 `worker_a`/`worker_b` 演示任务，shell `help` 与调度分发仅保留核心命令白名单（`help`/`info`/`mem`/`ps`/`uptime`/`ls`/`cat`/`clear`/`sync`/`poweroff`/`lspci`），并关闭 `XU_SYS_DIAG_RUN` 与 `/dev/cmd` 的 `run_*` 诊断入口（返回 `-ENOSYS`）。
3. **模拟设备惰性 Fixture**：纯内存协议/硬件仿真模型（SR-IOV、CXL、UFS、ZNS、virtio-* 等）已从 `main.xu` 启动路径移出，改为在 `shell/sim_fixture.xu` 中由 `sim_fixture_ensure()` 于首次执行诊断 shell 命令时惰性加载。

---

## 9. 构建期分层与 Release 裁剪（P3）

1. **目录职责纠偏**：将原误置于 `hal/` 下的文件系统、VirtIO-9P 驱动与网络协议栈迁出至对应层：`fs/xufs.xu`（XuFS）、`drivers/fs/v9p.xu`（VirtIO-9P PCI 驱动）、`net/{dhcp_dns,http_client,socket}.xu`（网络协议栈）。
2. **`HalOps` 与 `KernelServiceOps` 拆分**：`xkernel.HalOps` 收敛为 14 个纯硬件/MMU/块设备原语，`vfs_read_at`/`vfs_write_at`/`net_tcp_io`/`ui_step` 移入 `xkernel.KernelServiceOps`，通过 `xkernel.register_services()` 在高层服务就绪后注册；嵌入式 `arch/embedded/hal.xu` 不再需要提供空服务桩。
3. **底层反向依赖钩子化**：通过 `IdtTrapHooks`、`smp_register_ap_cmd` / `smp_register_sqpoll_exit_hook`、`vmm_register_shared_user_page`、`vm_compress_register_log_hook`、`fb_register_cursor_suppress_hook`、`rng_register_entropy_sink` 及 `sched_start(entry)` 等回调注入机制，消除 `hal/cpu`、`hal/mm`、`drivers`、`proc -> shell`、`bridge -> shell` 与 `shell -> main` 的全部下层向上引用，并把 `kernel_halt_forever`、`harden_umip_pku_self_test`、`user_darwin_xnu_self_test`、`vfs_verify_guest_file_and_clean` 与 `board_x64_boot_ids` 归位至所属层。
4. **`surfaces` 策略抽离与 Shell 拆分**：将极简的形态策略匹配逻辑（`surface_negotiate_profile` / `surface_is_manifest_compatible`）抽离至 `xkernel/surface_policy.xu`，使内核加载器与 ARM64 宿主零依赖 `#xuos/surfaces`；同时将 Shell 拆分为核心态 `shell/shell.xu`、诊断命令集 `shell/diag_cmds.xu` 与发布桩 `shell/diag_stub.xu`，使 `make release`（`build/os_release.elf`）彻底不编译、不链接 `surfaces/*`、`shell/diag_cmds.xu`、`shell/user_selftest.xu` 与 `shell/sim_fixture.xu`（镜像体积由 `2.6M` 降至 `1.4M`），并在 `scripts/verify_release.py` 中校验 `.symmap` 无诊断/surfaces 残留符号。
5. **构建期分层门禁**：`scripts/check_layering.py` 已接入 `make check`，持续阻断任何新的下层向上引用、`#xuos/surfaces` 核心泄露、`hal/{fs,net}` 回流、Release 诊断源码包含以及新增 `proc -> bridge` 债务。

---

## 10. 进程模型、系统调用隔离与统一调度器（P4）

1. **硬件异常表保护的用户态拷贝（`.ex_table`）**：在 `arch/x86_64/{linker.ld,boot.S}` 与 `hal/cpu/idt.xu` 引入内核态 `os_copy_user_raw` / `os_copy_cstr_user_raw` 与 `_extable_start.._extable_end` 修复表，内核拷贝命中未映射或异常用户 VA 时安全恢复并清除 `RFLAGS.AC`，彻底移除 SMAP 裸指针直读。
2. **能力移动语义与 XuRing VFS v2 去重编码**：`XU_SYS_CHAN_SEND` 与 `XURING_OP_CHAN_SEND` 在句柄传输成功后原子关闭发送端句柄（仅语义移动）；XuRing VFS 操作编码引入 `arg0[39:32]` 子操作码字段（`XURING_VFS_OP_{DATA,STAT,LISTDIR,UNLINK,MKDIR,RENAME,SYNC,WRITE_NOTRUNC}`）并拒绝跨类型参数混淆。
3. **Personality 隔离、原生错误归一化与 `proc -> bridge` 清零**：新增 `proc/personality.xu` 注册 macOS/Windows 桥接函数表与诊断钩子，`scripts/check_layering.py` 门禁严格强制 `tracked_p4_proc_bridge=0/0`；`syscall_dispatch` 按进程 Personality 严格隔离分发范围，原生 `XU_SYS_*`（除 `host_xuos_fs.xu` 兼容的 VFS 入口外）统一返回 `KERR_*`。
4. **每进程动态 `ProcContext` 与真实 PID/PPID**：`proc/proc_ctx.xu` 与 `xkernel/process.xu`（`proc_attach_existing` / `proc_detach_and_reap`）为每个进入 Ring 3 的进程分配独立 8 页内核栈与上下文快照并维护父子 `pid`/`parent_pid` 链，移除 `saved_ufd_table` 等静态备份与固定 `0x010C8000` 子进程内核栈，并向 Linux / macOS / Windows 与 XEX 暴露真实 PID。
5. **统一 `xkernel/task.xu` 调度器与阻塞式 `WaitSet`**：`proc/sched.xu` 统一对接 `xkernel/task.xu` 的 4 频段优先级调度、无滴答休眠截止期与任务生命周期，`hal/cpu/idt.xu` IRQ0 经 `IdtTrapHooks.xtask_on_tick` 驱动定时唤醒，`XU_SYS_WAITSET_WAIT` 基于 `xtask_block_wait` 与 `ws.notify_count()` 丢唤醒防护实现真实阻塞等待。

---

## 11. 跨架构抽象与启动卫生（P5）

1. **统一架构契约 `hal/arch.xu` 与跨架构 PMM 复用**：引入 `ArchPlatformOps`（平台 ID、页大小、核号、时钟、熵源、电源/重启、串口输出）与 `ArchUserOps`（用户地址空间、安全拷贝、VMAR、MMU 映射/转换/NX 位、帧缓冲/输入/音频/RNG、`xapp`/子应用/telemetry/VFS 挂载与 SQPOLL 钩子），集中定义共享 `FB_*`、`ARCH_ID_*` 与 `ARCH_PTE_*` 常量；`hal/mm/pmm.xu` 通过 `PmmRegionConfig` 与 `pmm_init_region()` 支持动态基址、帧数、保留区与页引用计数组，`arch/arm64/uart_mmu.xu` 删除自建 `g_pmm_refs` 与分叉分配器后直接复用 `hal/mm/pmm.xu`。
2. **共享 XuCore 核心服务与原生系统调用层（`proc/xucore_vfs.xu` / `proc/xucore_sys.xu`）**：
   - `proc/xucore_vfs.xu` 统一 x86_64 与 ARM64 的无状态 VFS 核心操作、XuFS/FAT32/ext2/绑定路径解析、`KernelServiceOps` 导出（`xucore_export_blk_io`、`xucore_export_vfs_read_at`、`xucore_export_vfs_write_at`、`xucore_export_net_tcp_io`、`xucore_export_ui_step`）、`xucore_list_xapps` 与 `xucore_dispatch_stateless_vfs_sys`，移除 `arch/arm64/vfs_arm64.xu` 与 `proc/user_vfs_mm.xu` 中的重复实现。
   - `proc/xucore_sys.xu` 统一共享 `.xapp` 可信路径校验与 manifest 解析（`xapp_bundle_is_trusted` / `xucore_parse_xapp_bundle`）、VMAR/VMO 映射（`xucore_export_map_vmo_page` / `xucore_export_vmar_ctl`）、合并环与会话预热（`xucore_map_coalesced_ring` / `xucore_prewarm_xex_session`）以及共享 `xucore_dispatch_native_sys`；同时在 ARM64 补齐与 P1 一致的不可信 `.xapp` 沙箱权限交集继承与兜底沙箱附着。
3. **ARM64 / ESP32-P4 启动路径净化与 Release 构建验证**：
   - ARM64 从硬件探测路径 `arch/arm64/virtio_arm64.xu` 移除伪 `drvhost`（`host-vblk0`/`host-vnet0`/`host-vrng0`/`host-vgpu0`）注册，拆分 `arch/arm64/diag_arm64.xu`（惰性 `arm64_sim_fixture_ensure` 与诊断测试）与 `arch/arm64/diag_stub_arm64.xu`，新增 `make arm64-release`、`make verify-arm64-release` 与 `scripts/verify_arm64_release.py`（验证无自检、无 `[SIM]`、`hosts=0` 并直达交互壳）。
   - `arch/embedded/hal.xu` 提供 `init_static` 承载 16 页静止帧池；ESP32-P4 拆分 `arch/esp32p4/diag_p4.xu` 与 `arch/esp32p4/diag_stub_p4.xu`，剥离 `#xuos/surfaces*`、模拟驱动宿主/IOMMU/OPP 登记及启动自检出 Release 路径，并新增 `make check-esp32p4` 同时校验调试与发布配置。
4. **跨架构构建门禁**：`scripts/check_layering.py` 扩展校验 `hal/arch`、`arm64` / `esp32p4` 核内零 `#xuos/surfaces` / `#xuos/embedded` 与零伪设备调用、禁止 PMM/VFS/系统调用分叉符号回流，以及三平台 Release 构建源码白名单合规。

---

## 12. 底层深度：中断、SMP、内存与 Vnode 层（P6）

1. **Multiboot1 e820 全内存发现、2 GiB PMM/VMM 与动态 Slab 堆**：
   - `arch/x86_64/boot.S` 与 `hal/cpu/idt.xu` 解析 Multiboot1 `mb_info->mmap` e820 区域表；`hal/mm/pmm.xu` 提升至 `PMM_MAX_FRAMES = 524288`（2 GiB），并将位图从静态 `.bss` 迁至 PMM 动态预留帧，按 `start_all_used=1` 两阶段释放可用区并保留固件/内核/PCI/ACPI 空洞，`hal/mm/vmm.xu` 在 `pmm_total_frames() > 262144` 时动态分配 `pd1` 将直接映射扩展至 `[1 GiB, 2 GiB)`。
   - `hal/mm/heap.xu` 接入 `#core/alloc` 8 级固定块 `SlabAllocator`（64 KiB arena，处理 `<= 2048 B` 小对象与 double-free 保护）与多段动态扩堆（`HEAP_MAX_SEGMENTS = 16`，`HEAP_GROW_MIN_PAGES = 64`），`kfree()` 合并前校验物理相邻性，`cmd_mem` 输出 `e820_regions=`、`slab=`、`segs=`、`grows=`。
2. **APIC / IOAPIC 与真实 MSI-X 设备中断分发**：
   - 新增 `hal/cpu/apic.xu`：解析 ACPI MADT 注册 BSP LAPIC/IOAPIC 与 Interrupt Source Override（`IRQ 0 -> GSI 2`），屏蔽 8259 PIC 并通过 IOAPIC 重定向表使能 `IRQ 0/1/4/12`，提供 `apic_eoi_if_active()` 与 `0xFF` 伪中断处理；同时在 `drivers/bus/pci.xu`、`drivers/net/virtio_net.xu` 与 `drivers/bus/board_x64.xu` 为 VirtIO-Blk（向量 `0x50`）与 VirtIO-Net RX（向量 `0x51`）启用并路由 MSI-X 队列中断，保留无 MSI-X 时的 PIC 回退。
3. **Per-CPU 隔离与核心并发锁加固**：
   - `hal/cpu/smp.xu` 将 `PerCpu` 扩充并 `@align(64)` 对齐，`SMP_MAX_CPUS = 8` 且通过 `g_apic_to_cpu[256]` 映射真实 APIC ID，多核 `smp_tlb_shootdown_peer_range` 与中断统计按当前 CPU 更新；`proc/user_core.xu` 将 `CpuLocal` 对齐扩容至 `@align(64) [SMP_MAX_CPUS]CpuLocal`，通过 `user_init_ap()` 为 AP 核配置独立 `MSR_IA32_KERNEL_GS_BASE`。
   - `xkernel/handle.xu` 修复 `dup_with_rights()` 持锁窗口内的 TOCTOU 竞态；`xkernel/block_fs.xu` 引入 `g_bcache_lock sync.IrqSpinlock` 与内部 `*_locked` 路径，全面保护块缓存与多块设备注册状态。
4. **跨架构 `xkernel` Vnode 层与 XuFS `BlkDevOps` 解耦**：
   - 新增 `xkernel/vnode.xu`：定义后端无关的 `Vnode` / `VnodeOps`（`VNODE_POOL_CAP = 32`、代数句柄 `vid`、引用计数、零引用 LRU 驱逐、RO/RW 挂载强制与绝不持 `g_vnode_lock` 执行磁盘 I/O）及内置 FAT32/EXT2 适配器与跨架构自检 `vnode_selftest()`。
   - `fs/xufs.xu` 移除静态 `.bss` 位图并改用 `fs_bind_block_dev(ops xkernel.BlkDevOps)` / `fs_mount_dev(ops)`，彻底脱离对 VirtIO-Blk 单例的硬编码依赖；`proc/xucore_vfs.xu` 接入 `VFS_BACKEND_XUFS3` VnodeOps 并经由 `xkernel.vnode_*` 统一驱动全架构 `stat`/`read`/`write`/`unlink`/`mkdir`/`rename`。

---

## 13. 工程收尾与单一真相源（P7）

1. **共享用户态基础包 `#xuos/sys` 与 `#xuos/xdf` 去重**：
   - 在 `sys/`（`abi.xu`、`xuos.xu`、`ring.xu`、`host_linux.xu`、`host_macos.xu`、`host_windows.xu`）与 `xdf/`（`sw.xu`）抽出统一定制系统调用封装、XuRing/VMO/TCP/VFS/Audio 共享客户端与软件光栅化画布，所有 7 个 GUI `.xapp`（`atelier`、`desktop`、`folio`、`forge`、`hallmark`、`prompt`、`scope`）通过 `apps/*/xu.xun` 的 `require: { xuos: "file:../.." }` 依赖本地包引入 `#xuos/sys` 与 `#xuos/xdf`，消除 8 份重复的 `fb_xuos.xu` / `xdf_sw.xu` 拷贝；`apps/desktop/fb_xuos.xu` 与同级 `../horizon`（`XuBrowser`）共同复用 `#xuos/sys`（`sys/ring.xu`）的 XuRing/VMO/音频客户端。
   - `scripts/check_layering.py` 禁止内核层级反向导入 `#xuos/sys` 或 `#xuos/xdf`，并拦截重复副本回流。
2. **版本单一真相源门禁 (`scripts/check_versions.py`)**：
   - 以仓库根目录 `xu.xun`（`version: !ver 0.64.0`、`xu: !ver 0.18.4`）为唯一版本源，接入 `make check` 流水线：校验所有 `apps/*/xu.xun` 的 `version`、匹配工具链 `xu: !ver` 与 `require.xuos == "file:../.."`，拒绝 `README.md` 残留过时编译器版本号，并提供可选 `--check-tag` 校验发布标签。
3. **计算式校验与验证门禁**：
   - `scripts/verify_qemu.py` 引入 `must_parse_int` / `must_parse_hex` 计算式/范围断言，覆盖引导参数、PMM 页帧守恒、`selftest`（122 项 `[SELFTEST-SUMMARY]`）、SMP/HPET/ASLR/WKdm/GCD/Vnode/P6 实时指标；`scripts/audit_verify_literals.py` 同步统计 `computed_checks` 并支持 `--max-literal-hits` 阈值门禁。
4. **文档与代码现状对齐**：
   - 同步更新 `README.md`、`docs/XU_KERNEL_ARCHITECTURE.md`、`docs/LIBXUDF_C_ABI.md` 与 `docs/DRIVER_AND_SURFACE_ARCHITECTURE.md`，明确标注历史背景、核内已验证能力与远期外置目标。

---

## 14. 深度架构演进与构建期物理包隔离（P8）

1. **零字面量验证门禁与 `.bss` 空间回收（P8.1）**：
   - 将 `app_cap_buf`（48 KiB）迁出 `.bss` 至启动期连续 PMM 页帧，在 `shell/diag_cmds.xu` 引入统一 `diag_report()`，并将 `scripts/verify_qemu.py` 全部字符串字面量断言重构为 `must_pass` / `must_parse_kv` / 计算式校验，`Makefile` `check:` 接入 `audit_verify_literals.py --max-literal-hits 0`（0 条静态字面量命中）。
2. **`DriverHost` 能力句柄、`IOMMU`/Bounce DMA 隔离与 Ring-3 `libxudf`（P8.2）**：
   - `xkernel/handle.xu` 新增 `OBJ_DRVHOST` 代数句柄（取代裸 `host_id`，支持右值衰减转交与吊销）；`drivers/iommu_msix.xu` 接入 `IommuDomain` 有界 bounce buffer 与崩溃撤销；构建独立 C 静态库 `libxudf/libxudf.a` 与 Ring-3 DriverHost 并在 QEMU CPL=3 下实测闭环。
3. **真正的多核抢占式 Ring-3 进程调度（P8.3）**：
   - 为每核配置独立 GDT/TSS/`RSP0`/IST1/`SYSCALL` MSR、`UserProcState`、`SyscallSessionState`、`ProcContext` 与 Personality 路由（同时保留 AP SQPOLL 到 BSP 状态的一致回退）；AP LAPIC 周期定时器向量 `0x83` 与 `isr_common` `xu_sched_post_switch` 实现跨核多 CR3 Ring-3 并发抢占、延迟栈释放与 `smpusertest` 验证。
4. **构建期物理包隔离与编译器强制 DAG（P8.4）**：
   - 消除扁平 `@main` 共享命名空间，仅 `main.xu` 保留 `@main`（`main_files=1`），其余内核源码按域物理拆分为 `@xuos/kconfig`（`$!cfg(release)` / `$cfg(release)` + `--cfg=release`）、跨架构共享包（`@xuos/kmeta`、`@xuos/hal`、`@xuos/hal/pmm`、`@xuos/xkernel`、`@xuos/drivers`、`@xuos/drivers/net`、`@xuos/fs`、`@xuos/net`、`@xuos/xucore`）与 x64 独占包（`@xuos/hal/x64`、`@xuos/drivers/{bus,storage,input,display,audio,entropy,fs,board_x64}`、`@xuos/proc`、`@xuos/bridge/{macos,windows}`、`@xuos/shell`）。
   - `hal/pmm/pmm.xu`（自 `hal/mm/pmm.xu` 迁入）、`hal/x64/*.xu`（自 `hal/{cpu,mm}` 整合）、`drivers/board_x64/board_x64.xu`（自 `drivers/bus/` 迁出并承载 `pci_msix_self_test()`）、`xucore/xucore_{vfs,sys}.xu`（自 `proc/` 迁入）与 `proc/core_user.xu` 按包拓扑单向依赖布局；`scripts/check_layering.py` 升级为校验 `@xuos/*` 与 `#xuos/*` 编译图无环（Tarjan SCC）、零跨架构泄漏与 Release `--cfg=release` 隔离的包级别门禁。

---

## 15. Release 裁剪与 `.bss` 对象池解放（P9.1）

1. **模拟驱动与核内自检从 `--cfg=release` 剥离**：
   - 将 `@xuos/drivers` 下 22 个硬件模拟模型（`dma_fence`、`suspend_dirty`、`qos_telemetry`、`clk_ras`、`pmu_opp`、`pcie_sriov`、`cxl_mem`、`ufshci_mcq`、`nvme_zns`、`virtio_*`）与核内自检（`drivers/z_sim_hooks_on.xu`、`xkernel/selftest.xu`、`xkernel/z_selftest_subsys.xu`）统一标注 `$!cfg(release)`，Release 模式仅保留空桩 `drivers/z_sim_hooks_off.xu`（`$cfg(release)`）。
   - `Makefile` 将 `KERNEL_CORE_PKG_SRCS` / `EMBEDDED_CORE_XU_SRCS` 与 `DRIVER_SIM_PKG_SRCS` / `XKERNEL_DIAG_PKG_SRCS` 物理分离，`scripts/check_layering.py` 门禁确保 x86_64、ARM64 与 ESP32-P4 Release 目标零模拟与自检残留。
2. **XuCore 核心对象池迁出 `.bss` 至启动期 PMM 连续页帧**：
   - 将 `xkernel/channel.xu`（`ChanPairSlot[32]`）、`xkernel/owned.xu`（`VmoSlot[64]`）与 `xkernel/waitset.xu`（`WaitSetSlot[64]`）改造成指针视图，通过 `xkernel/z_pool_storage.xu` 提供 `xucore_pool_storage_bytes()` 与 `xucore_bind_pool_storage()`。
   - x86_64（`main.xu`）与 ARM64（`arch/arm64/proc_arm64.xu`）通过 `z_pool_storage_{x64,arm64}.xu` 在启动期 `xkernel.init()` 前向 PMM 申请连续页帧绑定，释放约 `91 KiB` 内核 `.bss` 空间（`os64.elf` `_kernel_end` 远离 `0x00400000` 上限）；32 位嵌入式目标经 `z_pool_storage_static.xu`（`$!x64` `$!arm64`）保持静态后备不变。

---

## 16. 异步多进程生命周期与能力句柄化（P9.2）

1. **`OBJ_PROC` / `OBJ_VNODE` 代数能力句柄与 `WaitSet` 进程事件复用（`@xuos/xkernel`）**：
   - `xkernel/handle.xu` 与 `xkernel/process.xu` 将进程与文件节点统一纳入 `HandleTable` 能力模型：`OBJ_PROC = 6`（挂载 `proc_retain_pid` / `proc_release_pid` 引用计数与 `reap_mode=1` 自动回收，直到最后一个句柄关闭才释放 `ProcessSlot`）、`OBJ_VNODE = 7`（挂载 `vnode_retain` / `vnode_release`、`vnode_open` 与 `VNODE_IO_CAP_BYPASS` 能力授权写路径）。
   - `xkernel/waitset.xu` 新增 `WAIT_SRC_PROC = 4` 与 `SIG_PROC_EXITED = 16`，`proc_exit()` / `proc_mark_exited()` 释放 `g_proc_lock` 后主动推送 `waitset_notify_proc()` 与 `xtask_wake_wait(proc_wait_tag(pid))`，支持同一 `WaitSet` 并发复用 `XuChannel`、`XuRing`、`MSI-X IRQ` 与 `OBJ_PROC` 退出事件。
   - `xkernel/syscall.xu` 提供跨架构（x86_64 与 ARM64 共享）系统调用：`XU_SYS_VNODE_OPEN/READ/WRITE/STAT`（`0x030000B0..0x030000B3`，打开时校验路径沙箱权限，持衰减只读句柄后读写/统计仅核验句柄权限位并可跨进程经 `XuChannel` 移交）与 `XU_SYS_PROC_SPAWN/WAIT/KILL/INFO`（`0x030000B8..0x030000BB`）。
2. **对称异步抢占式 Ring-3 多进程调度、阻塞上下文切换与强杀终止（`@xuos/proc`）**：
   - `proc/sched.xu` 新增 `sched_spawn_user_async`、`sched_reap_user_by_pid` 与 `sched_gc_dead_users`，使父进程与子进程均为独立 `is_user == 1`、`SchedUserState` + 32 KiB 内核栈 + 独立 `HandleTable` 与 `CR3` 的可抢占内核任务。
   - `sched_on_tick_cpu()` 支持用户态阻塞系统调用（`XU_SYS_WAITSET_WAIT` / `XU_SYS_PROC_WAIT` `XTASK_BLOCKED_WAIT`）的 `swapgs` 感知 `GS_BASE`/`KERNEL_GS_BASE` 保存恢复与核间唤醒，并在 `((*tf).cs & 3) == 3` 时检查 `proc_take_kill()`，通过 `user_prepare_kill_trap()` 经 `user_fault_return_asm` 无竞态终止失控 Ring-3 进程；`sched_user_task_trampoline()` 退出时先行调用 `syscall_session_cleanup()` 释放子进程全部句柄，再执行 `proc_mark_exited()`。
3. **Ring-3 端到端实测（`/bin/proccap.elf` 与 `proccaptest`）**：
   - 新增 Ring-3 原生 XuCore 程序 `userprog/proccap.xu`（`/bin/proccap.elf`）：沙箱父进程创建 `/tmp/p92_cap.txt`、衰减 `vf_ro`、异步派生零环境权限 Child 1（随 `ch_c` 句柄原子移交）与 AP 自旋 Child 2，通过 `XuChannel` 将 `vf_ro` 委派给 Child 1（验证其无环境路径权限仍可读写能力允许部分且写操作被拒），单 `WaitSet` 复用 `ch_p` 与两个 `OBJ_PROC`，验证只读 `OBJ_PROC` 拒绝 `KILL` 后强杀 Child 2（退出码 `0x77`）并全量回收零泄漏，`scripts/verify_qemu.py` 以 `must_parse_kv` 门禁纳管（维持 0 字面量命中）。

---

## 17. 真实硬件 Ring-3 `libxudf` DriverHost 接管与崩溃回退（P9.3）

1. **硬件 MSI-X `0x52` 路由与真实 PCI 设备接管闭环**：
   - `hal/x64/apic.xu` 注册 IDT 向量 `0x52`（`apic_msix52_isr` -> `xkernel.waitset_notify_irq(0x52)`），`drivers/bus/pci.xu` 新增 `pci_disable_msix()` 与 `pci_is_bus_master_enabled()`，`drivers/board_x64/board_x64.xu` 为 `virtio-rng-pci` 登记 VirtIO 1.0 Modern MMIO BAR4 资源窗及 MSI-X 向量 `0x52`，`drivers/entropy/rng.xu` 提供内核侧安全让渡 `rng_quiesce_for_user_host()` 与崩溃回退接管 `rng_reclaim_kernel()`。
2. **能力授权物理总线 DMA 隔离与故障硬件静默**：
   - `drivers/drvhost.xu` 新增 `DRV_CAP_RIGHT_DMA_BUS_DIRECT` 权利位与身份映射 `[1 MiB, 2 GiB)` 总线主控 `IommuDomain` 孔径；`xkernel/syscall.xu` 与 `proc/user_syscall.xu` 支持 `DRV_DMA_FLAG_BUS_DIRECT`（未授权句柄严格返回 `KERR_ACCESS_DENIED`），并在进程退出/崩溃或 `drvhost_revoke_and_cleanup()` 时先行清除 PCI Command Bus-Master 位（`PCI_CMD &= ~0x04`）静默硬件 DMA 后再回收物理页帧。
   - `proc/user_loader.xu` 提供 `user_spawn_drvhost_async()`，在独立可抢占 Ring-3 进程句柄表中注入 `OBJ_DRVHOST` 与 `OBJ_CHANNEL` 能力句柄。
3. **Ring-3 真实硬件 C DriverHost（`/bin/virtio_rng_drv.elf`）与端到端核验（`hwdrvtest`）**：
   - `libxudf` 扩展 `xudf_waitset_bind()` 与 `XUDF_DMA_BUS_DIRECT`；`libxudf/examples/virtio_rng_drvhost.c` 在 CPL=3 下遍历真实 PCI 能力链表、校验 MSI-X BAR1 / 越界 MMIO / BAR 写入均被内核拒绝、映射有界 Modern BAR4 并完整初始化 `virtio-rng-pci` virtqueue，经 `WaitSet` 同步接收 `XuChannel` 请求与真实硬件 MSI-X `0x52` 中断，向 `"hwrng0-r3"` 代理返回 128 B 真实硬件熵；随后验证 Ring-3 写非法页触发 `#PF (vec=14)` 崩溃后的 PCI Bus-Master 自动静默、通道对端 `SIG_PEER_CLOSED` 通知、代理隔离、内核 RNG 回退恢复与 0 泄漏回收（`verify_qemu.py` 零字面量 `must_parse_kv` 纳管）。

## 18. 全架构物理包隔离与跨平台零字面量核验（P9.4）

1. **ARM64 / QEMU32 / ESP32-P4 全架构物理包隔离**：
   - **ARM64（`arch/arm64/`）**：将原先平铺的 10 个 `@main` 文件按依赖分层拆分为 `@xuos/arch/arm64/hal`（L2）、`@xuos/arch/arm64/drivers`（L5，解除 `#xuos/fs` 逆向依赖改由 `main.xu` 绑定块设备）、`@xuos/arch/arm64/proc`（L8，通过 `proc_arm64_set_diag_hook` 解除 `proc -> shell` 上向依赖）与 `@xuos/arch/arm64/shell`（L11，含 `$!cfg(release)`/`$cfg(release)` 裁剪桩），全架构仅保留 `arch/arm64/main.xu` 唯一 `@main` 入口，`scripts/embed_xex32.py` 支持 `--pkg`/`--tag` 生成 `@xuos/arch/arm64/shell` 的 `$!cfg(release)` XEX 载荷包。
   - **QEMU32 & Embedded（`arch/qemu32/`、`arch/embedded/`）**：将 `xex_runner.xu`、`xex_exec_rv32.xu`、`xex_exec_thumb.xu` 独立为 `arch/qemu32/xex/`（`@xuos/arch/qemu32/xex`，L8）并注入 `op_ticks` 回调；将 `arch/embedded/selftest.xu`（L2）中对 `#xuos/drivers`、`#xuos/surfaces`、`#xuos/surfaces/embedded_ui` 的上向依赖下移至 `arch/qemu32/main.xu`。
   - **ESP32-P4（`arch/esp32p4/`）**：拆分 `nvs_sdio_dma_p4.xu` 为 `hal/util_p4.xu`、`bus/sdmmc_nvs_p4.xu`、`wireless/hosted_sdio_p4.xu`，重组为 `hal`（L2）、`bus`/`input`（L3）、`disp`/`storage`/`wireless`/`xunp`（L4）、`usb`（L5）、`bridge`（L9）、`legacy`（L10）、`diag`（L11）物理包及唯一 `@main`（`arch/esp32p4/main.xu`）；保持 `arch/esp32p4/exports.syms` 全部 155 个 `_rom_cb_*` C-ABI 符号 100% 重命名导出。
   - **分层门禁收口（`scripts/check_layering.py`）**：移除 `arch/` 跳过规则，将 46 个物理包纳入 DAG 无环检查、`LAYERS` 单向依赖检查、每架构仅 1 个 `@main` 检查、跨架构零泄漏与 `release` 裁剪检查，并校验 ARM64 / ESP32-P4 `Makefile` 单入口规则。
2. **全平台零字面量核验体系（`scripts/audit_verify_literals.py` & `scripts/verify_helpers.py`）**：
   - 将原 `verify_qemu.py` 的断言工具统一抽离至 `scripts/verify_helpers.py`（`must_match_regex`、`must_parse_int`、`must_parse_hex`、`parse_kv_tokens`、`must_pass`、`must_parse_kv`）。
   - 将 `scripts/audit_verify_literals.py` 扩展覆盖全部 6 个 `scripts/verify_*.py` 脚本（`verify_qemu.py`、`verify_release.py`、`verify_arm64.py`、`verify_arm64_release.py`、`verify_embedded.py`、`verify_esp32p4.py`），并将 `verify_release.py`、`verify_arm64_release.py`、`verify_embedded.py`、`verify_arm64.py` 与 `verify_esp32p4.py`（新增 `verify_esp32p4_serial_log()`）全部迁移为结构化/正则/数值计算核验，`--max-literal-hits 0` 达成 0 处字面量断言与 322 项结构化核验。

## 19. 三端形态 2D 编译 Profile 矩阵与平台单仓解耦（P10.1）

1. **2D 编译期 Profile 矩阵（`Profile × BuildMode`）**：
   - `@xuos/kconfig` 新增三个互斥编译期 Profile：`kconfig/profile_desktop.xu`（`$!cfg(profile_mobile) $!cfg(profile_embedded)`，默认桌面工作站）、`kconfig/profile_mobile.xu`（`$cfg(profile_mobile) $!cfg(profile_embedded)`，开启 Jetsam 与严格应用容器、关闭外源兼容桥接）与 `kconfig/profile_embedded.xu`（`$cfg(profile_embedded) $!cfg(profile_mobile)`），与 `diag_on.xu` / `diag_off.xu`（`$!cfg(release)` / `$cfg(release)`）正交组合。
   - **ARM64 Mobile 编译裁剪与运行时拒绝（`arm64-mobile-release`）**：为 `arch/arm64/proc/guest_arm64.xu` 添加 `$!cfg(profile_mobile)`，并以 `$cfg(profile_mobile)` 桩模块 `arch/arm64/proc/guest_stub_arm64.xu` 在手机构建中编译期剥离 Linux/macOS/Windows 异构运行引擎；`Makefile` 新增 `arm64-mobile-release`、`verify-arm64-mobile`（`scripts/verify_arm64_mobile.py`）；`xucore/xucore_sys.xu` 改为通过 `kconfig.OS_PROFILE_ID` 严格校验 `.xapp` `surfaces` 掩码，由 `scripts/check_layering.py` 强制 2D tag 约束。
   - **ESP32-P4 / QEMU32 嵌入式锁定**：`check-esp32p4`、`build/esp32p4/kernel_raw.o`、`build/qemu32/{rv32,thumb}.elf` 与 `verify_esp32p4.py` 统一传入 `--cfg=profile_embedded`，`arch/qemu32/main.xu` 与 `arch/esp32p4/diag/diag_stub_p4.xu` 校验 `kconfig.OS_PROFILE_ID == xkernel.SURFACE_PROFILE_EMBEDDED`。
2. **多形态 `.xapp` 清单扩展与平台单仓自包含边界（`WITH_HORIZON ?= 0`）**：
   - `xkernel/xapp.xu` 为 `XappManifest` 新增 `bg_policy`（`XAPP_BG_{NONE,AUDIO,LOCATION,UNRESTRICTED}`，未知值 fail-closed）、`min_ram_kib` 与 `mem_budget_kib`，`xucore_parse_xapp_bundle()` 校验硬件物理 RAM 满足 `min_ram_kib`。
   - **单仓/分仓单向依赖边界**：`Makefile`、`scripts/verify_qemu.py`、`scripts/verify_arm64.py`、`shell/user_selftest.xu` 与 `arch/arm64/shell/diag_arm64.xu` 默认以 `WITH_HORIZON=0` 实现平台单仓 100% 自包含构建与测试（缺失外部 `/apps/XuBrowser.xapp` 时输出 `[XUBROWSER] external=absent SKIP` 并校验内置 6/7 个 GUI `.xapp`），传入 `WITH_HORIZON=1` 可按需装配外部 `../horizon` 发行版浏览器。

## 20. 用户态合成器契约（`#xuos/compositor`）、独立 `displayd` 与三端独立用户态壳层（P10.2）

1. **共享用户态合成器包 `#xuos/compositor`（`compositor/`）**：
   - 将合成协议、几何安全区、脏矩形追踪、旋钮模态焦点环、触摸手势/惯性阻尼物理与跨端连续性快照从内核态 `surfaces/*` 规范上收至纯用户态包 `@xuos/compositor`（`protocol.xu`、`layout.xu`、`displayd_xuos.xu` `$xuos`、`displayd_host.xu` `$!xuos`），可同时在 `xuos-x64`、`xuos-arm64` 与宿主机目标上编译复用，不引入任何内核私有包。
   - **关键契约**：`SurfaceCommitMsg` 48 字节定长小端编解码与坏魔数拒收；`ContinuitySnapshot` Castagnoli `CRC-32C` 密封与 1-bit 篡改 fail-closed 拒收；`compute_work_area()`（桌面菜单栏/Dock、手机刘海/手势条/软键盘安全区、嵌入式面板安全区）；`SCANOUT_STRIP_DMA` 条带切片与双缓冲 RGB565 SRAM 预算计算（`480×320@32rows = 10 strips, 60 KiB`）。
2. **独立用户态服务 `services/displayd` 与零交叉三端独立壳层**：
   - **`services/displayd/`（`/apps/XuDisplayD.xapp`）**：多端共享（`surfaces = ["embedded", "mobile", "desktop"]`）独立合成服务进程，验证 3 层 `CompositorScene` Z 序命中、`SurfaceCommitMsg` 线缆往返、跨端状态快照与局部脏矩形提交（`[DISPLAYD]`）。
   - **`shells/mobile/`（`/apps/XuMobile.xapp`）**：仅限手机端（`surfaces = ["mobile"]`），实现竖屏 `1080×2322` 安全工作区与 IME 抬起裁剪（`1080×1680`）、底边上滑回主页/顶栏下滑通知手势及 Q8.8 动量衰减、双窗格分屏 + 右下角磁吸画中画、锁屏 OTP 通知脱敏与双帧三缓冲呈现（`[MOBILE-SHELL]`）。
   - **`shells/embedded/`（`/apps/XuEmbedded.xapp`）**：面向微控制器与面板（`surfaces = ["embedded", "mobile", "desktop"]`），验证 `32` 行条带 DMA 扫描（`60 KiB` SRAM）、旋钮环形焦点环绕与模态报警焦点陷阱（`[EMBEDDED-HMI]`）。
   - **`apps/desktop/main.xu`**：原生接入 `#xuos/compositor` 输出 `[DESKTOP-COMP]`；**内核与对称隔离**：`proc/user_vfs_mm.xu` 与 `arch/arm64/proc/vfs_arm64.xu` 在无硬件帧缓冲时返回 `"headless\n"` telemetry 模式；`scripts/check_layering.py` 新增用户态跨壳层与防返核门禁（`shell_leaks=0`），`scripts/check_versions.py` 扩展校验全部 10 份 `apps|services|shells/*/xu.xun`；桌面 `uitest` 与 ARM64 实测 `[PROFILE-ISO] desktop_deny_mobile=OK`，手机 `arm64-mobile-release` 实测拒绝 `XuDesktop.xapp` 与外源 ELF 并完整跑通 `XuMobile.xapp` / `XuDisplayD.xapp` / `XuEmbedded.xapp`。

## 21. 三端差异化用户态系统守护进程（`#xuos/sysd`、`herald`、`lifecycled`、`powerd`、`portald`，P10.3）

1. **最小化内核原语与 `#xuos/sys` 能力底座**：
   - 策略与调度规则不上收外核污染内核主路径：仅在 `proc/user_vfs_mm.xu` 与 `arch/arm64/proc/vfs_arm64.xu` 新增 `kind == 7` 只读画像/内存遥测（`profile`/`free_kib`/`total_kib`/`tasks`/`fb`），在 `xucore/xucore_vfs.xu` 的 `xucore_list_xapps()` 末尾追加 `bg_policy`、`mem_budget_kib`、`surface_mask` 3 列，并在 `arch/arm64/proc/proc_arm64.xu` 补齐 `XU_SYS_VNODE_OPEN` 惰性初始化。
   - `sys/{abi,xuos}.xu` 公开用户态 `vnode_open`/`vnode_stat`/`vnode_read`/`vnode_write_try`、`handle_dup`/`handle_close` 与 `chan_create`/`chan_send`/`chan_recv`。
2. **共享纯 Xu 策略与协议包 `#xuos/sysd`（`sysd/`）**：
   - `sysd/{protocol,policy,runtime_xuos,runtime_host}.xu` 提供 Castagnoli `CRC-32C` 密封的 32 字节 `SysdMsg` 线缆协议、`Herald` DAG 拓扑编排与指数退避重启预算、`LifecycleD` 三端差异化生命周期与 Jetsam 驱逐引擎、`PowerD` Wakelock/热节流 DVFS OPP 策略，以及 `PortalD` 能力衰减仲裁策略；由 `scripts/check_layering.py` 强制禁止内核引用 `#xuos/sysd` 且保持 `services/*` 与 `shells/*` 间零交叉依赖（`shell_leaks=0`）。
3. **四个独立用户态系统守护进程（`services/{herald,lifecycled,powerd,portald}/`）**：
   - **`XuHerald.xapp`（`[HERALD]`）**：按运行形态过滤 7 项服务并拓扑排序（桌面/手机启动 `5`、跳过 `2`；嵌入式跨检 `4`/`3`），校验成环拒收、`100/200/400` 退避与预算上限熔断。
   - **`XuLifecycleD.xapp`（`[LIFECYCLED]`）**：读取实时空闲内存与 `.xapp` 清单，在桌面运行 `advisory` 模式（保留后台、`frozen=0`/`evicted=0`），在手机运行 `freeze_jetsam` 模式（冻结后台并按预算超限优先级逐出回收、绝不误杀 `pinned` 守护进程及 `bg_policy=audio`），并跨检嵌入式 `static_budget`。
   - **`XuPowerD.xapp`（`[POWERD]`）**：调用 `XU_SYS_POWER_CTRL(0)` 验证电源控制权，实测 Wakelock 持有阻断休眠、释放后桌面进入 `s3`（OPP `3200`/`1800` MHz）、手机进入 `s2idle`（OPP `2400`/`900` MHz），并跨检嵌入式 `wfi_retention`。
   - **`XuPortalD.xapp`（`[PORTALD]`）**：创建真实 `/tmp/p103_portal.txt` 与内核 `OBJ_VNODE` 读写句柄，按形态裁决授权语义（桌面 `session` / 手机 `once` / 嵌入式 `static`，拒绝未授权及手机后台敏感传感器）；将句柄严格衰减为 `RIGHT_READ | RIGHT_TRANSFER` 并经真实内核 `XuChannel` 原子转移，实测接收端可读、禁写（`-4`）、禁重复制提权与 `/etc/motd` 只读保护且零帧泄漏。

## 22. 全驱动 Ring-3/EL0 宿主化与 XUNP 跨端协同（`#xuos/xunp`、`XuXunpD.xapp`，P10.4）

1. **多类真实驱动内核退避与收回（Quiesce / Reclaim Protocol）**：
   - `drivers/net/virtio_net.xu`（PCI Modern/Legacy + ARM64 MMIO）、`drivers/storage/blk.xu`、`drivers/storage/nvme.xu`、`arch/arm64/drivers/virtio_arm64.xu`（`blk_quiesce_mmio_for_user_host`、`gpu_quiesce_for_user_host`、`vinp_quiesce_mmio_for_user_host`、`rng_quiesce_for_user_host`）以及 `drivers/board_x64/board_x64.xu`（现代 PCI BAR 解析与 `0x1AF4:0x1052` `virtio-tablet-pci` 懒绑定发现）均实现无漏帧、无状态残留的 `quiesce_for_user_host()` / `reclaim_kernel()` 交接对；对于挂载 `XuFS` 根盘的 `virtio-blk-pci`，采用 ELF 加载完成后的 `ARMED`/`GO` 频道握手在安全点刷新脏页并静默队列，确保零文件系统损坏。
   - **验证通道（`multidrvtest` + `/bin/virtio_drvhost.elf`）**：x86_64 实测在 CPL=3 下顺序接管 `virtio-net-pci`（真实 SLIRP ARP）、`virtio-blk-pci`（`ARMED`/`GO` + sector-0 `"XUFS"`）、`nvme-pcie`（Identify `"xuos0"` + sector-0 `0xAA55`）、`virtio-gpu-pci`（2D 扫描输出）与 `virtio-tablet-pci`（`EV_ABS` 量程探测），并完整交还内核接管，`[MULTIDRV] hosts=5/5 cpl=3 ... reclaim=OK leak=0 PASS`。
2. **ARM64 EL0 `libxudf` 完整对等与 SMMUv3 隔离（`arch/arm64/proc/drvhost_arm64.xu`）**：
   - 新增 `a64_drv_sys_*` 系统调用分发（`0x030000A0..0x030000AA`）、`a64_exec_drvhost_elf`（原生 EL0 `ET_EXEC` ELF64 加载器）与 `a64_drvhost_run_device` / `drvhost <dev_name>` Shell 命令。
   - `arch/arm64/hal/uart_mmu.xu` 引入 `PTE_SW_MMIO_BORROWED`（bit 56）与 `Device-nGnRE`（`MAIR AttrIndx=1` + `UXN`）页表编码及安全释放保护，支持 QEMU `virt` 平台 `0x200` 子页对齐 VirtIO-MMIO 槽位的零越界映射；`drivers/iommu_msix.xu` 与 `drivers/drvhost.xu` 为 `IRQ_DOMAIN_ARM_GICV3` 自动绑定 `IOMMU_BACKEND_ARM_SMMU_V3` 域。
   - 在 QEMU `aarch64`（Desktop、Desktop Release 与 Mobile Release）实测 5 类真实 `virtio-mmio-*` 设备（`rng`/`blk1`/`net`/`gpu2d`/`touch`），并在 `virtio-mmio-rng` 触发真实 EL0 Data Abort（`ec=0x24`）验证强制 MMIO reset（`STATUS=0`）、代理隔离、SMMUv3 域销毁与零帧泄漏内核收回（`[A64-DRVHOST] ... el=0 iommu=smmuv3 ... crash_quiesce=OK reclaim=OK leak=0 PASS`）。
3. **跨三端共享协议 `#xuos/xunp` 与独立守护进程 `services/xunpd/`（`/apps/XuXunpD.xapp`）**：
   - 将 `XUNP_OP_{DRV_DISCOVER..CONTINUITY}`（`0x60..0x65`）对齐至 `xkernel/channel.xu`、`arch/esp32p4/xunp/xunp.xu` 及 `arch/embedded/selftest.xu`（嵌入式自检第 36 项 CRC-16 篡改拒收契约校验）。
   - `xunp/{protocol,frontend,transport_xuos,transport_host}.xu` 提供受控 128B 线缆帧（契合内核 `XuChannel` 128B 上限）、CRC-16/CCITT + Castagnoli CRC-32C 双重校验、嵌入式 `profile_embedded` 32 行条带 DMA 预算上限拦截、以及跨端原始块写权限拒收（`XUNP_ERR_DENIED`）；`scripts/check_layering.py` 强制内核零引用 `#xuos/xunp` 且 `services/xunpd` 与其余守护进程/壳层零交叉（`packages=46, shell_leaks=0`）。


## 23. 内核能力服务总线与真实多进程常驻服务集群（P11.1）

1. **跨架构内核能力服务注册表（`xkernel/service.xu`、`XU_SYS_SVC_*` `0x030000C0..C3`）**：
   - 新增 `#xuos/xkernel` 零堆能力服务总线（`SVC_MAX = 16`、`XuSvcInfo` 24 B C-ABI）：服务进程以 `XU_SYS_SVC_REGISTER`（受 `xuos.sys.service` / `XAPP_CAP_SVC_ADMIN` 能力门控）绑定服务名、允许硬件形态掩码（`XAPP_SURF_*`）与客户端最低权限位（`XAPP_CAP_*`），返回内核服务端 `accept` `XuChannel`（`RIGHT_READ | RIGHT_WAIT`）。
   - 客户端通过 `XU_SYS_SVC_CONNECT` 发起握手，内核校验目标运行形态兼容性与客户端能力子集（越权拒绝并计入 `cap_deny` 审计日志），创建一对新的 1-to-1 `XuChannel` 会话端点，并将带有可信调用方 `app_id` 的服务端端点作为 `OBJ_CHANNEL` 能力句柄通过服务注册通道原子投递至服务端（遵循严格锁序：绝不持有 `g_svc_lock` 调用通道原语）。
   - **进程退出自动注销与失活驱逐**：`xkernel/process.xu:proc_exit_internal` 在发出 `SIG_PROC_EXITED` WaitSet 通知前自动清理该 PID 注册的所有服务（`svc_unregister_by_pid`）；`HandleTable.drop()` 同步清扫句柄表残留服务；对端关闭导致的 `KERR_PEER_CLOSED` 自动驱逐失效槽位并返回 `KERR_NOT_FOUND`。
2. **异步 `.xapp` 多进程拉起与可抢占退出信号**：
   - 扩展 `proc/user_syscall.xu:proc_sys_spawn` 支持直接解析 `.xapp` 包目录（强制 `surface` 形态掩码、`min_ram_kib` 校验与基于 `xuos.sys.service` 信任包交集赋权），为 `.xex` 异步任务配置 `USER_XEX_STARTINFO_VA` 并在 `sched_user_task_trampoline` 回填真实 `pid` 与 `bootstrap_chan_h`。
   - `XU_SYS_WAITSET_WAIT` 在阻塞前与唤醒后检查 `proc_is_kill_pending()` 并返回 `KERR_CANCELED`，使 `WaitSet` 事件循环内的守护进程可在 `proc_kill` 下立即触发用户态抢占终止。
3. **实时 6-PID 多守护进程常驻集群（`XuHerald` + 5 并发服务、`svcbustest`）**：
   - 将 `services/{powerd,portald,lifecycled,displayd,xunpd}/` 升级为双模 `.xapp`：无 `"SERVE"` 引导消息时保持原有单次自检，收到 `"SERVE"` 时进入 `WaitSet` 事件驱动多客户端循环并分别注册 `org.xulang.*`（含需 `xuos.sys.power` 才能连接的特权端点 `org.xulang.powerd.ctl`）。
   - `services/herald/` 在 `"CLUSTER"` 模式下并发拉起 5 个独立 PID 的用户态守护进程，验证 `distinct_pids=5`、`org.xulang.powerd.ctl` 越权连接被拒（`-4`）、5/5 跨 PID 线缆帧实发实收（`SysdMsg` / `SurfaceCommitMsg` / `XunpFrame`），随后强制 `proc_kill(powerd, -9)` 实测 `WaitSet SIG_PROC_EXITED` 捕获、服务自动注销、退避重启新 PID（`new_pid != old_pid`）、重启后 RPC 恢复以及 `"STOP"` 优雅停机零泄漏回收。
4. **静态 `.bss` 裕量回收（`drivers/z_sim_arena_*.xu`）**：
   - 仿照 `xkernel/z_pool_storage_*.xu` 模式将 `@xuos/drivers` 内 `drv_virtio_st_buf`、驱动自检表及 6 张大容量 VirtIO 仿真表迁移至启动期连续 PMM 物理竞技场（`drivers_bind_sim_arena`），在不改变 ARM64/32-bit 目标行为的前提下为 `build/os.elf` 回收约 32–40 KiB 静态 `.bss` 空间，`_kernel_end` 维持在 `0x003f4000` 以内。


## 24. P11.2 硬件 Scanout Compositor 闭环：`OBJ_FENCE` + Display Master + RO VMO 零拷贝合成

P11.2 将 `displayd` 从单进程原型烟雾测试升级为真实的多进程硬件 Scanout 合成闭环，并在内核层建立显式 Fence 同步与独占显示主控仲裁机制：

1. **内核同步对象 `OBJ_FENCE` (`xkernel/fence.xu`, `FENCE_MAX=32`)**：
   - 新增系统调用 `XU_SYS_FENCE_CREATE (0x030000C4)`、`XU_SYS_FENCE_SIGNAL (0x030000C5)` 与 `XU_SYS_FENCE_QUERY (0x030000C6)`。
   - **单调权限衰减**：创建者持有 `RIGHT_READ | RIGHT_WRITE | RIGHT_WAIT | RIGHT_TRANSFER`；通过 `chan_send` 传递给 `displayd` 的 acquire fence 与返还给客户端的 release fence 均衰减为只读等待句柄（无 `RIGHT_WRITE`，调用 `fence_signal` 返回 `KERR_ACCESS_DENIED`）。
   - **WaitSet 集成**：`xkernel/waitset.xu` 新增 `WAIT_SRC_FENCE` 与信号 `SIG_FENCE_SIGNALED (32)`；Fence 被 signal 或 abort 时直接向绑定 WaitSet 推送边沿事件。
   - **崩溃自动 Abort**：进程退出 (`proc_exit_internal`) 或 `HandleTable.drop()` 调用 `fence_abort_by_pid` / `fence_abort_by_ht`，将未触发的 fence 标记为 `FENCE_ABORTED`（`error_code = KERR_PEER_CLOSED`）并唤醒等待者，杜绝合成器死锁。
2. **独占 Display Master (`xkernel/display.xu`, `XU_SYS_DISP_CTL 0x030000C7`)**：
   - 提供 `DISP_CTL_ACQUIRE / RELEASE / QUERY`（`XuDisplayInfo` 48B 含 `master_pid`、`master_ht`、`presents`、`dirty_rows`、`scanout_hash`），并在 x64 (`DISP_BACKEND_LFB_VBE`) 与 ARM64 (`DISP_BACKEND_VIRTIO_GPU_MMIO`) 启动时初始化模式元数据。
   - **硬件旁路拒绝**：当 `master_ht != 0` 且调用方并非当前主控句柄表时，`xucore_sys.xu` 中 `XU_SYS_FB_MAP / FB_VMO_CREATE / FB_PRESENT / FB_CURSOR` 以及 `xuring.xu` 中 `XURING_UI_PRESENT` 一律拒绝并返回 `KERR_ACCESS_DENIED`。`HandleTable.drop()` 或进程退出自动释放主控权。
3. **多 PID 硬件合成与 `comptest` 验证**：
   - `services/displayd/main.xu`（`"SERVE"` 模式）持有 Display Master，注册 `org.xulang.displayd`，通过 `WaitSet` 多路复用最多 8 个客户端连接，强制对客户端提交的 `OBJ_VMO` 执行“禁止 RW 映射 + 只读 RO zero-copy 映射”，按 `z` 序执行 `fb_blit_vmo_rect` 并 `display_commit_direct` 刷新物理后备帧缓冲，再签发只读 `release_fence`。
   - `shells/embedded/main.xu` 运行 `COMP-CLI:1`（Cobalt -> Emerald，`Z=1`）、`COMP-CLI:2`（Crimson，`Z=5`，与 Client 1 重叠）以及刻意持未触发 fence 退出的 `COMP-CRASH`（验证崩溃自动 abort 与表面回收）。
   - 内核诊断命令 `comptest`（`comp_self_test()` + `XuHerald.xapp "COMP"`）验证三平台内核心自检（含 ARM64 `<< 31` 与 Embedded `<< 38`）、直接读取 `display.fb_back_addr()` 验证真实硬件像素 Z-order 叠加（重叠区精确为 `0xFFE11D48`，未 commit 的崩溃客户端像素未写入）及零 PMM / 内核对象泄漏。


## 25. P11.3 持久化存储、签名包管理（`XuPkgD`）与真实硬件异常 Crash Dump 闭环

1. **按 AppID 隔离的持久化 VFS 与特权挂载作用域（`xkernel/xapp.xu`, `xkernel/vfs.xu`, `xucore/xucore_vfs.xu`）**：
   - 新增细粒度能力位：`XAPP_CAP_APP_DATA (1024 / "xuos.vfs.appdata")`、`XAPP_CAP_PKG_ADMIN (2048 / "xuos.pkg.admin")` 与 `XAPP_CAP_CRASH_ADMIN (4096 / "xuos.sys.crash")`。
   - 新增基于 XuFS v3 的三个受控挂载作用域：`VFS_MNT_APP_SCOPE`（`/data/apps`）、`VFS_MNT_CRASH_SCOPE`（`/var/crash`）与 `VFS_MNT_PKG_SCOPE`（`/apps`），并将 `xucore_xufs_write` 最大写入偏移上限提升至 1 MiB (`u64(1048576)`)。
   - `vfs_check_path_access` 强制实施最小权限与路径隔离：持有 `xuos.vfs.appdata` 的沙箱应用仅可读写 `/data/apps/<own_app_id>/...` 并跨应用拒绝读写与删除；`/apps` 仅允许 `xuos.pkg.admin` 写入/删除（普通应用 `xuos.vfs.ro` 只读，且 `xuos.vfs.rw:/tmp` 无法越权写入 `/apps`、`/data/apps` 或 `/var/crash`）；`/var/crash` 读写与 `XU_SYS_CRASH_READ` 系统调用仅对 `xuos.sys.crash` 开放。
2. **跨架构硬件异常 Crash Telemetry 环形缓冲区（`xkernel/crash.xu`, `XU_SYS_CRASH_READ 0x030000C8`, `XU_SYS_VNODE_UNLINK 0x030000B4`）**：
   - 在 `@xuos/xkernel` 建立 8 槽位自旋锁保护 `XuCrashRecord` (128 B `@repr("C")`) 环形缓冲区，自动捕获 x86_64（`#PF/#GP/#UD`，`proc/sched.xu` 与 `proc/user_loader.xu`）及 ARM64（EL0 Data/Instruction Abort，`arch/arm64/proc/proc_arm64.xu`）异常现场（PID、架构、异常向量、RIP/ELR、CR2/FAR、错误码、退出码、系统调用计数与可信 `app_id`）。
   - 三平台内核自检（x64、ARM64 `<< 32`、Embedded `<< 39`）通过 `xkernel.pkg_and_crash_self_test()` 统一回归，内核 `.bss` 增量仅约 1 KiB。
3. **纯 Xu `#xuos/pkg` 库与最小特权包守护进程 `XuPkgD.xapp`**：
   - 新增平台无关包库 `@xuos/pkg`（`pkg/{crypto,protocol,runtime_xuos,runtime_host}.xu`），提供纯 Xu FIPS 180-4 SHA-256、Castagnoli CRC-32C、`.xex` 头部校验、键控包签名（`SHA256("XUOS-PKG-TRUST-V1:" + ...)`）、64 B `PkgRpcMsg`（`PKG_MAGIC = 0x58504B47`）以及含校验和的 Crash 报告格式化器；`scripts/check_layering.py` 强制内核零引用 `#xuos/pkg` 且各守护进程零交叉。
   - `/apps/XuPkgD.xapp` 严格遵循最小特权原则（仅声明 `xuos.vfs.ro`、`xuos.pkg.admin`、`xuos.sys.crash`、`xuos.sys.service`，刻意不授予 `xuos.vfs.rw:/tmp` 与 `xuos.vfs.appdata`），提供独立烟雾自检（`[PKGD]`）及 `"SERVE"` 守护模式下的 `INSTALL / VERIFY / RECORD_CRASH / REMOVE / QUERY / SHUTDOWN` RPC 闭环。
4. **端到端多 PID 实时验证（`pkgtest`）**：
   - `XuHerald.xapp` `"PKG"` 模式调度 `XuPkgD.xapp` 完成：篡改签名包拒收、真实签名包 `/apps/XuPkgDemo.xapp` 安装与重读校验、跨 PID `/data/apps/org.xulang.pkgdemo` 持久化读写与跨应用越权拦截、故意触发真实 `#PF` (`0xDEAD`) 异常后由 `XuPkgD` 采集写入 `/var/crash/pkgd-last.crash`（验证无 `xuos.sys.crash` 权限的 `XuHerald` 读取被拒 `-4`）、干净卸载与零文件/帧泄漏回收。


## 26. P11.4 真实用户态网络栈（`XuNetD`）与跨端 XUNP 硬件传输闭环

1. **独占 Net Master 与受控 VirtIO-Net L2 硬件收发面（`xkernel/net_master.xu`, `XU_SYS_NET_CTL 0x030000C9`）**：
   - 引入细粒度权限 `XAPP_CAP_NET_ADMIN`（`8192` / `"xuos.net.admin"`）与 48 B `XuNetInfo` C-ABI 结构体；仅同时拥有 `xuos.net.admin` 与 `xuos.sys.service` 的守护进程可抢占硬件 NIC 主控权（`NET_CTL_ACQUIRE / RELEASE / QUERY / TX_FRAME / RX_FRAME`），直通底层 VirtIO-Net PCI（x86_64）与 VirtIO-Net MMIO（ARM64）L2 帧收发。
   - **旁路封锁与崩溃自动释放**：当 Net Master 被认领后，来自非主控句柄表的内核直连网络调用（`XU_SYS_NET_TCP_*` / `UDP_*` / `DNS_RESOLVE`、`XURING_OP_NET_TCP` 与 POSIX/VFD 25）一律返回 `KERR_ACCESS_DENIED (-4)`；`HandleTable.drop()` 与 `proc_exit_internal()` 在进程终止时自动销毁主控占领并解除注册。
2. **纯 Xu Ring-3 协议栈 `#xuos/netstack` 与守护进程 `services/netd/`（`/apps/XuNetD.xapp`）**：
   - 新增平台无关用户态网络栈 `#xuos/netstack`（`netstack/{protocol,wire,runtime_xuos,runtime_host}.xu`），完整实现以太网帧、ARP 请求/应答、ICMP Echo/Reply、RFC 768 UDPv4 校验和及 RFC 793 TCPv4 三次握手（SYN/SYN-ACK/ACK）、分片收发、ACK 推进与 FIN 挥手状态机，并引入 128 B Castagnoli CRC-32C 校准的控制协议 `NetdMsg`。
   - `/apps/XuNetD.xapp` 支持独立烟雾自检（`[NETD]`）与 `"SERVE"` 守护模式（注册 `org.xulang.netd`，要求客户端持有 `xuos.net.tcp` 权限），并在三端内核自检与 `check_layering.py` DAG 门禁下维持内核零引用用户包（`shell_leaks=0, cycles=0`）。
3. **真实跨 PID XUNP 网络协同闭环（`XuHerald -> XuXunpD -> XuNetD -> VirtIO-Net SLIRP`, `netdtest`）**：
   - `xunp/protocol.xu` 新增 `XUNP_OP_NET_RELAY (0x66)`；`XuXunpD` 在持 `xuos.net.tcp`（无 `xuos.net.admin`）时验证直调内核 `XU_SYS_NET_TCP_HANDLE` 被 Net Master 拒收、直调 `XU_SYS_NET_CTL` 被内核能力拒收，随后通过服务总线将真实 `XUNP_OP_CONTINUITY` 与 `XUNP_OP_DISP_STRIP` 帧委托 `XuNetD` 经 VirtIO-Net L2（ARP `10.0.2.2`、ICMP、SLIRP `10.0.2.100:8082` TCP 回环与 RFC 768 UDP + 1-bit 篡改拒收）往返传回并解包确认。
   - `XuHerald.xapp` `"NET"` 集群模式实测 `distinct_pids=3`、无 `xuos.net.tcp` 越权连接被拒、强杀 `XuNetD` #1 触发内核 Net Master + Service Bus 即时自动回收、拉起新 PID `XuNetD` #2 恢复中继及 `"STOP"` 优雅停机零泄漏回收（x86_64 `netdtest` 与 ARM64 `SYSD (6/6)` 全通）。


## 27. P12.1 x86_64 14 MiB 独立内核窗口与动态 W^X / PMM 布局

1. **物理地址布局解耦（`arch/x86_64/linker.ld`）**：
   - 将 x86_64 内核链接基址自 `0x00100000` 迁移至 2 MiB 对齐的 `0x01200000`（`PD0[9]`），并将上界由 `0x00400000` 放宽至 `0x02000000`，开辟完整的 **14 MiB 独立内核窗口**（`[0x01200000, 0x02000000)`），彻底消除 Linux ELF64 基址（`[0x00400000, 0x01000000)`）造成的 3 MiB 物理压顶瓶颈。
   - `[0x00100000, 0x01200000)` 分区保持零碰撞：
     - `[0x00000000, 0x00100000)`：低 1 MiB BIOS/SMP AP trampoline（`0x8000`）；
     - `[0x00400000, 0x01000000)`：每进程 User PML4 为 Linux ELF64 物理镂空的 12 MiB 用户空间（`user_pd0[2..7]`）；
     - `[0x01000000, 0x01040000)`：`<= 512 MiB` 物理内存配置下的 PMM `refcnt` 表（256 KiB）；
     - `[0x01040000, 0x01100000)`：固定内核元数据与每 CPU 栈/通道/WinBridge 保留区（768 KiB）；
     - `[0x01100000, 0x01110000)`：PMM 位图区（最高支持 2 GiB RAM / `524,288` 帧 = 64 KiB）；
     - `[0x01200000, 0x02000000)`：14 MiB 独立内核镜像与静态 `.bss` 窗口（`KEEP(*(.multiboot))` 位于文件偏移 `0x1000 < 8192` B）。
2. **动态多 PD 4 KiB W^X+NX 拆页（`hal/x64/vmm.xu`）**：
   - `vmm_init()` 不再写死固定页表 `pt0`/`pt1`，而是按链接符号 `_text_start`..`_kernel_end` 实时计算覆盖的页目录范围 `k_pd_lo ..= k_pd_hi`（支持跨多个 2 MiB `PD` 条目，最多 16 个 / 32 MiB），先将 `[0, 1 GiB)` 初始化为 Supervisor 2 MiB 大页，再为内核占用的每个 `PD` 分配独立 4 KiB `PT` 并调用 `vmm_kernel_page_flags` 实施精确段权限（`.text` = RX、`rodata` = RO+NX、`.data`..`_kernel_end` = RW+NX，零 `VMM_PAGE_USER`）。
3. **动态 PMM 内核尾端与 `refcnt` 保护（`hal/x64/idt.xu`）**：
   - `pmm_init()` 读取 `boot_info().xu_kernel_end` 上取整得到 `kernel_end_frame`，保证保留上界 `rsvd >= max(4352 + bitmap_pages, kernel_end_frame)`，彻底防止 E820 `type==1` RAM 释放回流误释放高地址内核镜像；当内存 `> 512 MiB`（`frames > 131072`）时，动态将 `refcnt_base` 安置于 `_kernel_end` 页对齐之后并计入 `rsvd`。
4. **验证增强（`kwxtest`, `smaptest`, `p6test`）**：
   - `vmm_hardening_self_test()` 校验 `kbase == 0x01200000`、`.bss` 尾页 RW+NX 且无 `USER` 位并输出 `kwin_free_kib`；`smaptest` 与 `p6test` 分别校验 Ring-3 `copy_from_user(0x01200000)` 拒绝与 PMM 对 `[0x01200000, _kernel_end)` 物理帧的锁定保护。
5. **x86_64 单调时钟域统一（`hal/x64/idt.xu`, `bridge/macos/commpage.xu`, `main.xu`）**：
   - 新增 `x64.idt_register_tsc_timebase()` 与 `x64.mono_ticks_ms()` 并同步至 `commpage_init()` 标定的 RDTSC 时基，将 `ArchPlatformOps.op_ticks` / `HalOps.ticks`（即 `xkernel.hal_ticks()`、`XuRing` `XURING_OP_TIMEOUT` 绝对超时与 `vfs_writeback_tick`）切至与用户态 `time.now()` 同源的单调时间域（与 ARM64 `CNTPCT_EL0` 对齐），同时保留纯 PIT IRQ0 计数 `x64.trap_ticks()` 用于硬件中断检验。

## 28. P12.2 ARM64 抢占式异步多 PID 调度与 Live 守护进程集群对等

1. **GICv2 + CNTV EL1 抢占定时器与独立 IRQ 向量（`arch/arm64/hal/uart_mmu.xu`, `arch/arm64/proc/sched_arm64.xu`）**：
   - 保持 `VBAR_EL1` 同步异常入口（`[tpidr_el1, #0]` -> `a64_os_sync_handler`），新增独立 `@naked a64_irq_trap_entry`（经 `[tpidr_el1, #8]` 分发至 `a64_os_irq_handler`）及 IRQ 开中断 EL0 进入路径 `a64_os_enter_el0_preempt`（`SPSR_EL1 = 0x40`）；
   - 配置 QEMU `virt` GICv2（`GICD=0x08000000`, `GICC=0x08010000`）与虚拟通用定时器 `CNTV`（`A64_IRQ_CNTV_PPI = 27`，`A64_TICK_MS = 2`，SGI `A64_IRQ_SGI_RESCHED = 0`），并在时钟中断处理完成 `gicv2_eoi` 与时间片重装之后再触发上下文切换，防止跨核/跨任务阻塞后续中断。
2. **每 CPU 独立 `TTBR0_EL1` 与 24 槽异步多 PID 调度器（`arch/arm64/hal/uart_mmu.xu`, `arch/arm64/hal/smp_arm64.xu`, `arch/arm64/proc/sched_arm64.xu`）**：
   - `g_vmm_active_l0` 升级为每 CPU `[2]u64` 槽位，CPU0 与 CPU1 在开启 MMU 与 PSCI 从核上线后各自维护独立的 `TTBR0_EL1`、`A64ProcCtx`（`a64_cur_proc()`）及 `xkernel.SyscallSessionState`；
   - `sched_arm64.xu` 维护 24 槽 `A64AsyncTask`（每任务 64 KiB PMM 独立 EL1 内核栈 + `on_cpu` SMP 释放保护），将异步 EL0 进程经 `a64_ap_cpu_init` / `a64_ap_sched_step` 接入 CPU0+CPU1 双核调度，并清除异步 `.xapp` 的 `XEX_CO_FLAG_SQPOLL` 标志以通过 SGI/定时器直接唤醒协作。
3. **事件驱动阻塞唤醒与 `XU_SYS_PROC_*` 对等（`arch/arm64/proc/proc_arm64.xu`, `arch/arm64/proc/vfs_arm64.xu`）**：
   - 异步多 PID 路径实现完整 `XU_SYS_PROC_SPAWN` / `XU_SYS_PROC_WAIT` / `XU_SYS_PROC_KILL`（含跨核 SGI 唤醒与 `proc_take_kill` 强杀重定向），并将 `XU_SYS_WAITSET_WAIT` 与 `XU_SYS_SLEEP_NS` 升级为基于 `xkernel.xtask_block_wait` 的事件驱动休眠，配合 `IrqSpinlock` 保护 VMAR 分配与串口/遥测输出。
4. **双核 EL0 抢占验证与 4 大 Live `XuHerald` 集群对等（`arch/arm64/shell/diag_arm64.xu`, `arch/arm64/shell/diag_stub_arm64.xu`, `scripts/verify_arm64.py`）**：
   - 新增 `arm64_run_smp_user_test()`（`[A64-SMP-USER]`，4 个独立 `TTBR0_EL1` EL0 worker 在 CPU0+CPU1 上并发抢占执行、检验双核抢占次数与零 PMM 泄漏）及 4 个 Live 守护进程集群自检（`CLUSTER` -> `[A64-SVCBUS]`、`COMP` -> `[A64-COMPTEST]` + VirtIO-GPU 像素/Z 序校验、`PKG` -> `[A64-PKGTEST]` + EL0 Data Abort `crash_vec=36` 归档、`NET` -> `[A64-NETDTEST]` + `XuXunpD`/`XuNetD` 跨 PID 重启与收发验证）；
   - 通过 `diag_stub_arm64.xu` 与 `verify_arm64_release.py` / `verify_arm64_mobile.py` `forbidden_syms` 保持 release 裁剪零泄露，并在 `verify_arm64.py` 使用纯结构化 `must_parse_kv` / `must_match_regex` 校验维持 `audit_verify_literals.py --max-literal-hits 0`。

## 29. P12.3 独占 Input Master、签名焦点路由与 PID-1 交互会话闭环

1. **独占 Input Master 与 HID 旁路封锁（`xkernel/input_master.xu`, `XU_SYS_INPUT_CTL 0x030000CA`）**：
   - 新增 48 B `XuInputInfo` 与 16 B `XuInputEvent` C-ABI 结构体及 32 槽内核输入注入环，支持 `INPUT_CTL_ACQUIRE / RELEASE / QUERY / INJECT` 控制字；`INPUT_CTL_ACQUIRE / RELEASE` 校验 `XAPP_CAP_INPUT`，`INPUT_CTL_INJECT` 对沙盒进程要求 `XAPP_CAP_SVC_ADMIN`（仅 PID-1 `XuHerald` 等特权监督者或非沙盒自检可注入）。
   - 一旦合成器 `XuDisplayD` 认领 Input Master，来自其他进程或句柄表的 `XU_SYS_INPUT_POLL`、`XURING_UI_INPUT_POLL`（`xkernel/xuring.xu`）及 `/dev/input`（`proc/user_vfs_mm.xu` `VFD_INPUT`）一律返回 `KERR_ACCESS_DENIED (-4)` 并累加 `denied_count`；`HandleTable.drop()` 与 `proc_exit_internal()` 在进程退出或崩溃时自动释放 Input Master 席位。
2. **每表面密钥签名+加密焦点输入协议（`#xuos/compositor`, `services/displayd/`）**：
   - `compositor/protocol.xu` 扩展 `COMP_OP_SUBSCRIBE_INPUT (10)`、`COMP_OP_QUERY_INPUT (11)` 与 48 B `InputEventMsg`（12 词），为每个订阅表面派生非零 64 位会话密钥 `input_session_key()`；发送端使用 SplitMix64 密钥流对 `[20..40]`（类型、表面局部坐标 `local_x/y`、键值/按钮、标志）加密并附加基于完整消息 `[0..40]` 与会话密钥的 64 位认证标签（`mac0/mac1`），接收端严格校验单调递增 `seq` 与 MAC，1-bit 密文篡改或错误密钥一律拒收。
   - `XuDisplayD` 事件循环同步持有 Display Master 与 Input Master，依据各活跃可见表面的 `Z` 序命中测试计算点击/触摸落点与表面局部坐标，在焦点变更时先后下发加密 `COMP_IN_FOCUS_LOST` / `COMP_IN_FOCUS_GAINED`，仅将键盘事件 `KEY_DOWN/UP` 定向路由至当前焦点表面，并在焦点表面断开/销毁或 fence 中止时清空焦点状态以防击键泄露。
3. **PID-1 `XuHerald` 监督会话与三端诊断验证（`shells/embedded/`, `services/herald/`, `inputtest`）**：
   - `XuEmbedded.xapp` 新增交互会话角色 `SESS-BG`、`SESS-SHELL1`、`SESS-SHELL2`；`XuHerald.xapp` `"SESSION"` 模式编排 4 个独立 PID（`XuDisplayD` + `SESS-BG` + `SESS-SHELL1` -> `boom\n` 触发退出码 `88`、`WaitSet SIG_PROC_EXITED` 捕获并拉起 `SESS-SHELL2`），实测 HID 旁路全拒、Z 序焦点切换、局部坐标精确投影、键鼠隔离、`1-bit` 篡改与错密钥拒收以及停机零泄漏回收。
   - 新增内核诊断命令 `inputtest`（`input_session_self_test()`，`NUM_DIAG_SHELL_CMDS = 148`）、ARM64 `arm64_input_session_live_test()`（`LIVE-CLUSTERS (5/5): PASS`）与三端 `input_master_self_test()`（ARM64 `<< 34`、Embedded `<< 41`），并在 `verify_qemu.py` / `verify_arm64.py` 通过纯结构化 KV/正则检验维持零字面量门禁，在 release 构建裁剪诊断路径。

## 30. P12.4 全功能用户态网络（DHCPv4/DNS/加密 XUNP）与独占 XuAudioD 混音闭环

1. **独占 Audio Master 与内核旁路封锁（`xkernel/audio_master.xu`, `XU_SYS_AUD_CTL 0x030000CB`）**：
   - 新增 48 B `XuAudioInfo` C-ABI 结构体与 `AUD_CTL_ACQUIRE / RELEASE / QUERY / WRITE_PCM / HW_CTL` 控制字，校验 `XAPP_CAP_AUDIO_ADMIN`（`xuos.audio.admin`, `"1 << 14"`）；一旦 `XuAudioD` 认领独占 Audio Master，其他进程即使持有 `xuos.audio.out` 也无法直接调用 `XU_SYS_AUDIO_WRITE` / `XU_SYS_AUDIO_CTL`（返回 `KERR_ACCESS_DENIED (-4)` 并累加 `denied_count`），进程退出或 `HandleTable.drop()` 自动释放席位；`AUD_CTL_WRITE_PCM` 同步记录输出 PCM 的 FNV-1a 64 位摘要 `pcm_hash` 与写入统计。
2. **`#xuos/audio` 与 `XuAudioD` 多流 RO-VMO 混音守护进程（`audio/`, `services/audiod/`）**：
   - 128 B `@repr("C") AudMsg` 协议附带 Castagnoli CRC-32C 校验与 1-bit 篡改拒绝；客户端通过 `Right::READ | MAP | TRANSFER` 提交只读音频 VMO，由 `XuAudioD` 验证不可写后映射并按流增益与主音量在 `i32` 累加器中执行饱和截断混音（`-32768..32767`），最终经 `AUD_CTL_WRITE_PCM` 下发 AC97 PCI / VirtIO-Snd 硬件输出；`XuHerald` `"AUDIO"` 编排 `XuAudioD` + 2 个独立客户端并发验证旁路拒绝、RO-VMO 校验、主音量调控及饱和混音硬件哈希闭环。
3. **全功能用户态网络（RFC 2131 DHCPv4、RFC 1035 DNS 缓存、ML-KEM-768 + ChaCha20-Poly1305 XUNP 加密隧道）**：
   - `netstack/wire.xu` 新增真实 RFC 2131 DHCP Discover/Offer/Request/Ack + 续租状态机与 RFC 1035 DNS 查询/响应编解码（支持 `0xC0 0x0C` 指针压缩、负 RCODE 拒绝及 `XuNetD` 4 槽本地缓存）；
   - `netstack/crypto_tunnel.xu` 基于 `#crypto/mlkem` ML-KEM-768（含隐式拒绝探针）与 `#crypto/sha256` `sum256_bytes` 完成会谈密钥协商，并由 `#crypto/chacha20poly1305` 对每个 `XUNP` 负载实施带 `XSEC` 24 B AAD 与单调防重放序号的 AEAD 加密认证，1-bit 密文篡改或重放包一律拒收。
4. **跨架构构建、静态门禁与 QEMU 闭环验证**：
   - 新增内核诊断命令 `audiotest`（`audio_daemon_self_test()`，`NUM_DIAG_SHELL_CMDS = 149`）、ARM64 `arm64_audio_daemon_live_test()`（`LIVE-CLUSTERS (6/6): PASS`）与三端 `audio_master_self_test()`（ARM64 `<< 35`、Embedded `<< 42`），x64 QEMU 自动挂载 `AC97` 声卡，全部静态门禁（`check_layering.py`、`check_versions.py`、`audit_verify_literals.py --max-literal-hits 0`、`module_versions.py`、`check_git_hygiene.py`）与 6 套 QEMU 端到端验证通过。

## 31. 全栈内存安全与隔离加固（P0/P1/P2）

1. **锁序 DAG 与并发无死锁不变量**：
   - 建立全内核单调锁序有向无环图：`Driver/Object -> HandleTable -> VMM -> PMM`（严禁逆序获取，严禁持有自旋锁发起跨核 SMP TLB shootdown IPI 或阻塞等待），并在 ARM64（`g_vmm_lock`）与 x86_64（`VmmState.lock` / `g_pmm_lock`）统一采用先摘链/清 PTE、解锁后再执行核间 TLB 失效与延迟帧释放。
   - `drivers/storage/blk.xu`、`drivers/storage/nvme.xu`、`drivers/entropy/rng.xu`、`drivers/net/virtio_net.xu`、`drivers/display/vgpu.xu`、`drivers/fs/v9p.xu` 与 `arch/arm64/drivers/virtio_arm64.xu` 对 MMIO 传输、描述符环与状态查询补齐锁保护、范围裁剪（`used.len <= chunk`）、BAR/MMIO 物理窗口边界校验以及销毁前 DMA 静默（quiesce）。
2. **双架构页表硬约束与 PTE 软件保护位**：
   - **x86_64（`hal/x64/vmm.xu`, `proc/core_user.xu`, `hal/x64/harden.xu`）**：
     - 启用 `VMM_PAGE_RO_LOCKED (bit 11)`（禁止经 `vmm_protect_page` 提权为可写）、`VMM_PAGE_DMA_PINNED (bit 52)`（阻止普通 `vmm_unmap_and_free_range` 释放正在 DMA 的物理页，仅允许清理路径 `vmm_unmap_and_free_range_force` 回收）与 `VMM_PAGE_MMIO_BORROWED`；
     - 低 2 MiB（含页 0）默认置 Supervisor + `VMM_PAGE_NX`，AP 启动完成后立即调用 `vmm_lock_ap_trampoline_nx()` 将 `0x8000` 锁为 `NX`；
     - `#PF` CoW 分裂严格按 `(err & 0x3B) != 3` 拒绝 `PK`/`ID`/`RSVD` 违规并在页表项更新时保留 PKU 键位（`0x7800000000000000`）；`harden_rdpkru` / `harden_wrpkru` 先检查 `vmm_pku_enabled()`。
   - **ARM64（`arch/arm64/hal/uart_mmu.xu`, `arch/arm64/shell/xex_arm64.xu`）**：
     - 用户态进程页表切换使用不含遗留 L3 表的 `L2_KERN_ONLY_PA`，隔离引导期页表与 EL0 私有 `L0[1..511]`；
     - 软件位 `PTE_SW_RO_LOCKED (bit 58)` 与 `PTE_SW_DMA_PINNED (bit 57)` 实施与 x64 对等的 `protect`/`unmap` 防护；
     - `is_valid_user_buf_ex(addr, len, for_write)` 逐页校验 active TTBR0 PTE 存在位、EL0 权限与可写标志。
3. **批处理 TLB Shootdown 与延迟 PMM 物理帧回收**：
   - `vmm_unmap_take_batch` + `vmm_flush_tlb_and_free_batch` 严格执行“清空 PTE -> 本核 `invlpg`/ASID 刷新 + SMP 核间 TLB shootdown IPI -> 归还 `pmm_free_frame`”三段式协议，消除释放后仍被核内或他核 TLB 缓存的悬空物理帧风险。
4. **SQPOLL 跨核上下文隔离与句柄生命周期加固**：
   - `XuRingSlot` 快照记录绑定进程的 `owner_aspace` 与 `owner_session`（`syscall_session_snapshot`），`xuring_poll_sqpoll_once` 在 AP 轮询前校验并切换/恢复目标地址空间（`user_arch_enter_target_aspace` / `a64_enter_target_aspace` 对未知物理地址返回 `KERR_ACCESS_DENIED`）与 capability 会话，`xuring_drain_claimed` 先拷贝 SQE 至内核栈再校验操作码与保留字段以消除 TOCTOU；
   - `xkernel/syscall.xu` 全路径采用 `HandleTable` 原子 `retain`/`release` 引用计数（防止并发关闭引起 UAF），`xucore_export_vmar_ctl_for` / `xuring` / `nt_env` / `block_fs` / `http_client` / `commpage` / `esp32p4`（`psram_p4`、`hw_sys_psram_p4`、`util_p4`）均补齐 `u64`/`i32` 算术溢出、截断与缓冲区边界检查。
5. **回归测试与静态门禁闭环**：
   - x86_64 `sechardentest` 扩展至 14 项（输出 `[SECHARDEN-MM] klow_nx=OK ro_lock=OK dma_pin=OK aspace_iso=OK leak=0` 与 `[SECHARDEN] checks=14/14`）；ARM64 新增 `arm64_sec_harden_test()`（输出 `[A64-SECHARDEN] konly_l2=OK ro_lock=OK dma_pin=OK aspace_iso=OK ubuf_pte=OK leak=0`）；
   - `verify_qemu.py` 与 `verify_arm64.py` 使用纯结构化 `must_parse_kv` 校验，维持 `audit_verify_literals.py --max-literal-hits 0` 零字面量命中及 7 项全量门禁通过。
6. **二轮 SMP 并发与边界检查加固（R2-01..R2-05）**：
   - **ARM64 `L3` 批释放越界 panic 根因修复（`arch/arm64/hal/uart_mmu.xu`）**：新增 `vmm_destroy_push_free()` 在 `fcnt == 64` 时立即执行 `dsb sy + isb` 刷批释放，消除 `vmm_destroy_user_pml4()` 在 `L3` 边界 `fcnt == 63 -> 64` 处未刷批导致下一叶子页写入 `free_pas[64]` 触发 `_runtime_core_missing_index_panic (kind=1)` 的偶现内核崩溃；
   - **阻塞与 DriverHost 系统调用句柄引用保留（`xkernel/syscall.xu`, `proc/user_syscall.xu`, `arch/arm64/proc/proc_arm64.xu`, `arch/arm64/proc/drvhost_arm64.xu`）**：新增 `syscall_resolve_{waitset,waitset_write,proc,drvhost}_retain`，确保 `XU_SYS_PROC_WAIT`、`XU_SYS_WAITSET_WAIT` 及全部 `drv_sys_*`/`a64_drv_sys_*` 在跨休眠与多返回路径全程持有强引用并在退出时成对 `cap_release_object`；
   - **ARM64 调度回收/锁协议与边界保护（`arch/arm64/proc/{sched,proc,guest,vfs}_arm64.xu`, `proc/user_vfs_mm.xu`, `fs/xufs.xu`）**：`a64_sched_reap_user_by_pid` 与 `a64_sched_wait_user` 统一在 `g_a64_sched_lock` 内核实 `pid/owns_l0/done/on_cpu` 并原子摘除槽位，`g_vmar_lock` 升级为 `sync.IrqSpinlock`，`a64_demand_page_allowed`、`g_a64_app_cap_buf`、`g_xur_tmp_dirs`、`g_last_ipc_reply`/`g_sys_locale` 及 `XuFS` 元数据统计补齐关中断锁与 `47B`/`XUFS_MAX_NAME` 边界钳位；
   - **`NET-LIVE` 重启瞬态容错与二轮回归验证（`netstack/runtime_xuos.xu`, `services/{netd,herald}/main.xu`）**：`netstack_icmp_ping` 补齐清空接收队列与 3 次重试、`NETD_OP_PING` 在 `arp_ok`/`icmp_ok` 未就绪时惰性重探、`herald_xunp_net_relay` 等待窗增至 `2500` tick；`arm64_sec_harden_test()` 新增跨两张 `L3` 表的 `63+2` 页 `l3_batch_64=OK` 确定性回归，`sechardentest` 增至 `checks=15/15`（检验 `48B+` `app_id` 钳位及 `WaitSet` `retain/close/release` 零泄漏）。

## 32. Wave 1：`v0.66.0` 容量扩展、混合后量子签名、XuFS WAL 与 11 守护进程 PID-1 闭环（`P13.1`–`P15.1`）

1. **64 位内核对象 Arena 扩容、三级 Radix `Vmo`、`4 GiB` PMM/VMM 与 16 核 SMP 就绪（`P13.1`）**：
   - 将 `xkernel/{z_pool_storage,handle,process,fence,service,vnode,channel,waitset}.xu` 迁移至指针背书的 64 位独立 Arena（`PROC_MAX=128`、`VMO_MAX=256`、`CHAN_MAX_PAIRS=96`、`HANDLE_TABLE_MAX=64`、`HANDLE_SLOTS=64`、`FENCE_MAX=128`、`SVC_MAX=32`、`VNODE_POOL_CAP=64`、`XTASK_MAX=128`），32 位嵌入式 MCU（`$!x64 $!arm64`）维持原静态 `.bss` 容量零 SRAM 增长；同步修复 `handle_table_destroy_id` 销毁回收数组至 `HANDLE_SLOTS`；
   - `xkernel/owned.xu` 升级为三级 Radix `Vmo`（L0 内联 `<=16` 页、L1 叶子 `<=8192` 页 / `32 MiB`、L2 二级目录 `<=65536` 页 / `256 MiB`），支持跨层级 CoW 写时分裂；
   - `hal/pmm/pmm.xu` 与 `hal/x64/{idt,vmm,smp}.xu`、`xkernel/{syscall,exec_guard}.xu`、`proc/core_user.xu` 扩展至 `PMM_MAX_FRAMES=1,048,576`（`4 GiB` 物理内存、`PDPT[1..3]` 2 MiB 大页恒等映射）与 `16-Core` SMP 每核结构。
2. **混合 `Ed25519` + `ML-DSA-65` `.xapp` 签名与 RFC 8439 `ChaCha20-Poly1305` 合成焦点输入（`P14.2`）**：
   - `pkg/crypto.xu`、`services/pkgd/main.xu` 与 `services/herald/main.xu` 接入 RFC 8032 `Ed25519`（强制 `sig_ed25519`）与 NIST FIPS 204 `ML-DSA-65`（可选分离签名 `sig_mldsa` / 3309 B）混合包签名验证与 1-bit 篡改拒绝；
   - `compositor/protocol.xu` 在保持 48 B `WirePacket48` 布局不变的前提下，以 RFC 8439 `ChaCha20-Poly1305` 替换焦点输入流混淆与认证 MAC，并使用 `subtle.constant_time_byte_eq` 恒定时间比较。
3. **`XuFS` `64 MiB` 文件上限、`4096` Inode、元数据 WAL 日志与 `256 KiB` 包暂存（`P15.1`）**：
   - `xucore/xucore_vfs.xu` 将 `xucore_xufs_write` 上限从 `1 MiB` 提升至 `64 MiB`（`67108864` B）；`services/{pkgd,herald}/main.xu` 暂存缓冲扩容至 `256 KiB`；
   - `fs/xufs.xu` 扩展上限至 `4096` inode（`8192` 槽哈希表、`inode_sectors <= 2048`），引入 384 B `XuFsWalRecord`（`XWAL0010`）崩溃安全元数据暂存日志与挂载期幂等重放（`fs_wal_recover_on_mount_locked` / `fs_wal_self_test`）。
4. **`XuDisplayD` 大 VMO 合成与 11 守护进程 PID-1 `XuHerald` 全量监管（`P14.1`）**：
   - `services/displayd/main.xu` 将客户端 VMO 上限提升至 `8192` 页（`32 MiB`），`compositor/displayd_{xuos,host}.xu` 提供透明 `comp_client_*` 适配器并接入 `apps/desktop/fb_xuos.xu`（回退至 `sys.ring_*`）；
   - `sysd/policy.xu` 新增 `HeraldFullPlan`、`services/herald/main.xu` 实现 `"PID1"` / `"PID1_UI"` 全量 11 守护进程（`XuHerald` + 10 个隔离服务，纳入 `XuKeychainD`、`XuSecAgentD`）拓扑拉起、4 大主控席位校验、实时 `comp_client_*` + `ChaCha20-Poly1305` 输入验证、崩后 WaitSet 捕获重启与 `master_release` 回收；`scripts/check_layering.py` 补充 `keychaind`/`secagentd` 跨服务隔离门禁；
   - x86_64 新增 `p13test`、`pid1test`（`NUM_DIAG_SHELL_CMDS = 155`）与 `pid1ui` 命令；ARM64 新增 `arm64_p13_scale_test()`、`arm64_pid1_full_live_test()`（`LIVE-CLUSTERS (7/7): PASS`）与 `pid1` 启动参数。

## 33. Wave 2：`v0.67.0` RISC-V 64 裸机移植、多根吊销与加密存储、IPv6/RO-VMO 与默认 PID-1 图形启动（`P13.2`–`P15.2`）

1. **`riscv64-none` 64 位裸机移植与 Sv39 S-mode/U-mode 全栈闭环（`P13.2`）**：
   - 新增 `arch/riscv64/{hal,drivers,proc,shell}/` 与 `arch/riscv64/main.xu`、`xkernel/z_pool_storage_riscv64.xu`（32 位 MCU 零 SRAM 增长）：支持 OpenSBI 引导、FDT 发现、`4 GiB` PMM 与 64 位动态内核对象 Arena、Sv39 三级页表（`W^X`、`SUM=0`、`PTE_RSW_RO_LOCKED`/`PTE_RSW_DMA_PINNED`、U-mode 地址空间隔离与远程 `sfence.vma`）、OpenSBI HSM 双核 SMP（1000 轮原子屏障、SBI IPI、协作切换）、VirtIO-MMIO Blk/RNG/Net（`XuFS` 自动探测挂载 + `XWAL0010` WAL + GPT/FAT32 + ext2）、U-mode `ecall` 能力系统调用与内核指针拦截（`XU_SYS_INFO(0x80200000)` -> `KERR_BAD_ADDRESS`）、CoW `#PF` 写时分裂与异常隔离，以及 `verify_riscv64.py` / `verify_riscv64_release.py`（Release 诊断剥离）门禁。
2. **多根混合包信任轮换、持久化 CRL 与 `XENC0010` 应用数据 AEAD（`P14.2b`）**：
   - `pkg/{protocol,crypto}.xu`、`services/pkgd/{manifest.xun,main.xu}` 与 `services/herald/main.xu` 扩展支持多根密钥（默认 `"root-v2"` 与轮换 `"root-v3"`，覆盖 `Ed25519` 与 `ML-DSA-65`，跨根错配拒绝）、持久化吊销列表 `/data/apps/org.xulang.pkgd/crl.txt`（`PKG_OP_REVOKE`、`PKG_OP_TRUST_STATUS`、`PKG_STATUS_REVOKED`）以及基于 RFC 5869 `HKDF-SHA256` + RFC 8439 `ChaCha20-Poly1305` 的 `XENC0010` 应用数据静态加密（AAD 绑定 `(uid, app_id, rel_path)`）。
3. **`XuNetD` v2 IPv6/ICMPv6/NDP/UDPv6、零拷贝 RO-VMO 发送与桌面适配器（`P15.2`）**：
   - `netstack/{protocol,wire,runtime_xuos,runtime_host}.xu`、`services/netd/main.xu`、`xunp/protocol.xu` 与 `services/xunpd/main.xu` 新增 RFC 8200 IPv6（`0x86DD`）、RFC 4861 NDP NS/NA、RFC 4443 ICMPv6 Echo 与 UDPv6（强制非零校验和与篡改拒绝），以及 `NETD_OP_SEND_RO_VMO` 零拷贝只读 VMO 校验与 `1200 B` MTU 分片发送（拒绝未降权 RW VMO，通过 `XuXunpD` 转发位 `XUNP_RELAY_BIT_IPV6_NDP` / `XUNP_RELAY_BIT_ZC_RO_VMO` 验证）；`apps/desktop/fb_xuos.xu` 接入 `netstack.netd_client_*` 适配器。
4. **`XuDisplayD` 单表面键盘路由与默认 PID-1 `XuHerald` 图形启动（`P14.1b`）**：
   - `services/displayd/main.xu` 修复退出时 `fb_pages * 4096` VMAR 释放，并新增无焦点且仅有一个可见已订阅表面时的键盘事件路由回退（不篡改 `focus_sidx`/`focus_switches`）；
   - `arch/x86_64/boot.S`、`proc/{core_user,user_loader}.xu` 与 `arch/arm64/main.xu` 将 `PID1_UI`（`/apps/XuHerald.xapp` 11 守护进程监管会话）提升为默认图形启动路径，保留 `nopid1` 回退及 `verify_iso.py` 兼容横幅。

## 34. Wave 3：`v0.68.0` RISC-V 64 抢占调度与 Linux 客体、XuFS 单间接区段、防回滚与钥匙串 v2、剪裁合成与 TCPv6（`P13.3`–`P16.4`）

1. **RISC-V 64 抢占式双核 SMP 调度与 Linux RISC-V 64 ELF64 U-mode 客体引擎（`P13.3` + `P16.4`）**：
   - 新增 `arch/riscv64/proc/sched_rv64.xu`：16 槽位 `Rv64SchedTask` 任务池（16 KiB 连续 PMM 内核栈），严格绑定 `cpu_affinity`（避免跨核迁移破坏 `sscratch`/`[sp+280]` 陷阱帧不变量），基于 S-mode 定时器时间片（`RV64_QUANTUM_TICKS = 2`）与 `task.switch_context` 实现双核抢占调度与 `ps` 命令。
   - 新增 `arch/riscv64/proc/guest_rv64.xu`：升级 `rv64_mmap_anon` 为真实物理页帧映射，开启 `SSTATUS_FS_CLEAN` 支持 RV64GC 双精度浮点 ABI；实现 `EM_RISCV = 243` Static-PIE（`ET_DYN`）装载、ASLR 滑动、`W^X`、`PT_GNU_RELRO`、`R_RISCV_RELATIVE` 重定位、`fence.i` 指令缓存同步、`ExecGuard` 隔离校验、`/linux/riscv64` 根容器隔离（注意 `O_DIRECTORY = 0x10000` 与 `renameat2 = 276`），以及独立 `build/riscv64/disk.img` 与 `exec <path>` shell 命令。
2. **`XuFS` 单间接区段块（`P15.3`）**：
   - 在严格保持 `sizeof(XuFsInode) == 256` 与 `XUFS0030` 兼容性的前提下，于 `fs/xufs.xu` 新增 `XUFS_FLAG_INDIRECT_EXT` 与 512 B CRC-32C 保护的 `"XIND"` `XuFsIndirectSector`（`14` 直接 + `62` 间接 = `76` 区段上限）及 4 槽位 LRU 缓存，覆盖 `fs_extent_map_run`、`fs_trim_inode_extents_locked`、`fs_grow_inode_sectors_locked`、`fs_unlink_idx_locked` 与 WAL 重放，并在三架构 `P13-SCALE` 接入 `fs_indirect_extent_self_test()`（`xufs_ind_ext=OK`）。
3. **持久化单调防回滚账本与 `XuKeychainD` v2（`P14.3`）**：
   - `pkg/{protocol,crypto}.xu`、`services/pkgd/main.xu` 与 `services/herald/main.xu` 新增 `PKG_STATUS_ROLLBACK`、`pkg_semver_cmp` 与持久化账本 `/data/apps/org.xulang.pkgd/versions.txt`（升级 `0.1.0 -> 0.2.0` 通过、降级 `0.1.0` 拒绝，`anti_rollback=ok`）；
   - `services/keychaind/main.xu` 升级为 RFC 5869 `HKDF-SHA256` + RFC 8439 `ChaCha20-Poly1305`（`"XKV2"` 记录、AAD 绑定 `(uid, app_hash, epoch, key_name)`、纪元轮换隔离，`hkdf_aead=OK epoch_rot=OK`）。
4. **`XuDisplayD` v2 剪裁脏矩形合成/软件光标与 `XuNetD` v2 TCPv6（`P15.4` + `P16.2`）**：
   - `compositor/{protocol,layout}.xu`、`services/displayd/main.xu` 与 `services/herald/main.xu` 新增 `rect_intersect`、`fb_blit_vmo_clipped`、`fb_draw_cursor_clipped`、`COMP_OP_SET_CURSOR` 与按 `clip` 剪裁的局部扫描输出（默认隐藏光标保持 `COMPTEST` 像素一致，`dirty_clip=OK cursor_plane=OK`）；
   - `netstack/{protocol,wire,runtime_xuos,runtime_host}.xu`、`services/netd/main.xu`、`xunp/protocol.xu`、`services/xunpd/main.xu` 与 `services/herald/main.xu` 新增 RFC 8200 §8.1 / RFC 9293 TCPv6 编解码与三握手 XUNP 回环/篡改拒绝（`NETD_OP_TCPV6_XUNP_LOOP`、`XUNP_RELAY_BIT_TCPV6_XUNP`，`tcpv6_xunp=OK`）。

## 35. Wave 4：`v0.69.0` RISC-V 64 PLIC/SQPOLL/SLIRP、XuFS CoW 克隆、安全代理哈希链与后量子证明、XUNP-SEC v2 与 Alpha 合成（`P13.4`–`P16.4b`）

1. **RISC-V 64 PLIC 外部中断、Hart 1 U-mode 0 系统调用 `XuRing` `SQPOLL` 与实时 SLIRP 网络（`P13.4` + `P16.4b`）**：
   - `arch/riscv64/hal/uart_mmu.xu` 与 `arch/riscv64/main.xu` 实现 BSP S-mode PLIC 上下文初始化（VirtIO-MMIO IRQ `1..8` 电平触发 `InterruptACK` 确认与 UART0 IRQ `10` 中断接收环形缓冲），`serial_try_getc()` 切换为关中断锁保护的环形队列读取。
   - `arch/riscv64/hal/smp_rv64.xu` 与 `arch/riscv64/proc/proc_rv64.xu` 接入 Hart 1 `xkernel.xuring_poll_sqpoll_once()` 后台轮询与真实 per-hart `satp` 切换/恢复；新增 `rv64_umode_sqpoll_self_test()`（U-mode 0 系统调用提交 `NOP + VFS_READ`，Hart 1 直接写入共享 `io_vmo` 返回 `"Welc"`）。
   - `arch/riscv64/shell/{shell_rv64,diag_rv64}.xu` 新增 `ifconfig` / `dhcp` / `ping` 命令与 `[RV64-PLIC-NET]` 验证（`dhcp=OK arp_icmp=OK sqpoll_ap=OK sqpoll_cqe=2 syscalls=0 leak=0`）。
2. **`XuFS` O(1) Copy-on-Write (CoW) Reflink 文件克隆（`P15.3b`）**：
   - 在严格保持 `XuFsSuper (64B)`、`XuFsExtent (8B)`、`XuFsInode (256B)` 与 `XUFS0030` 兼容且仅增加 4 字节 `.bss`（`g_fs_cow_inodes`）的前提下，于 `fs/xufs.xu` 新增 `XUFS_FLAG_COW_SHARED`、`fs_clone_cow`（0 数据扇区拷贝）、`fs_cow_unshare_log_range_locked`（子区段 CoW 切分）及共享扇区安全回收；接入三架构 `P13-SCALE` 的 `fs_cow_clone_self_test()`（`xufs_cow_clone=OK`）。
3. **`XuSecAgentD` v2 SHA-256 审计哈希链与混合后量子远程证明（`P14.4`）**：
   - `services/secagentd/main.xu` 新增从旧到新的 SHA-256 审计哈希链（`sec_compute_audit_chain`，1-bit 篡改必拒）以及 RFC 9334 混合 `Ed25519` + `ML-DSA-65` 远程证明引用（`SEC_OP_ATTEST_QUOTE`，HKDF 派生种子、Nonce 强绑定与双签名 1-bit 篡改拒绝）。
   - `services/herald/main.xu` 在 `PID1-FULL` 中通过 `herald_sysd_rpc_arg` 实时发送两组不同 Nonce 并验证返回不同的非零证明摘要（`pq_attest=OK`）。
4. **`XuNetD` `XUNP-SEC` v2 与 `XuDisplayD` v2 Porter-Duff `SRC_OVER` Alpha 混合（`P15.2b` + `P15.4b`）**：
   - `netstack/{crypto_tunnel,protocol,runtime_xuos,runtime_host}.xu`、`services/{netd,xunpd,herald}/main.xu` 与 `xunp/protocol.xu` 升级 `XUNP-SEC` 为 RFC 5869 `HKDF-SHA256` + RFC 8446 §4.6.3 前向安全 `KeyUpdate` 棘轮 + RFC 6479 64 包滑动防重放窗口（乱序 `2,3,1` 接受、重放及越界拒绝、跨 epoch 密文拒绝），并在 UDPv6 隧道验证（`NETD_OP_XUNP_SEC_V6`、`XUNP_RELAY_BIT_SEC_V6`，`sec_v6=OK`）。
   - `compositor/{protocol,layout}.xu`、`services/displayd/main.xu` 与 `services/herald/main.xu` 新增 `COMP_OP_SET_ALPHA`、`fb_blend_argb32_over` 与 `fb_blit_vmo_clipped_alpha`（保持不透明快速路径），校验跨客户端表面归属拒绝与实时 `0xFF8C6DA0` 像素混合（`alpha_blend=OK`）。

## 36. Wave 5：`v0.70.0` RV64 内存加固与 DriverHost/IOPMP、XuFS 透明加密、XuAudioD v2 环形缓冲混音与有状态 PID-1 策略协调（`P13.4b`–`P16.4c`）

1. **RISC-V 64 Sv39 内存安全加固与 U-mode `DriverHost`（`P13.4b` + `P16.4c`）**：
   - `arch/riscv64/hal/uart_mmu.xu` 新增 `rv64_is_ram_frame()`、`vmm_range_has_special_pages()`、`vmm_unmap_and_free_range()`、`vmm_unmap_and_free_range_force()` 与 `rv64_is_valid_user_buf_ex()`；严格禁止在 Sv39 PTE 写入保留位 `[63:54]`，禁止对 `PTE_RSW_DMA_PINNED` 页面改写权限或普通回收，并在销毁用户页表时跳过借用 MMIO 物理地址。
   - 新增 `arch/riscv64/proc/drvhost_rv64.xu` 并接入 `arch/riscv64/proc/proc_rv64.xu` 的 `XU_SYS_DRV_*` 系统调用分发（含 `IOMMU_BACKEND_RISCV_IOPMP` 域隔离、借用 MMIO 映射、DMA 钉扎与越界/无效句柄拒绝）；`arch/riscv64/shell/diag_rv64.xu` 扩展 `[RV64-SECHARDEN]`（`mmio_borrow=OK ubuf_pte=OK l0_batch_64=OK`）并新增 `[RV64-DRVHOST]`（`iommu=riscv-iopmp mmio_magic=0x74726976`）。
2. **`XuFS` 单文件透明落盘加密（`P15.3c`）**：
   - 在严格保持 `XuFsSuper (64B)`、`XuFsExtent (8B)`、`XuFsInode (256B)` 与 `XUFS0030` 兼容且仅新增 40 字节 `.bss` 的前提下，于 `fs/xufs.xu` 新增 `XUFS_FLAG_ENCRYPTED`、`fs_write_encrypted()`、`fs_set_fscrypt_master_key()` 与 `fs_verify_file_integrity()`。
   - 采用 RFC 5869 `HKDF-SHA256` 每 inode 派生子密钥 + RFC 8439 §2.3 20 轮 `ChaCha20` 512 B 扇区流密码（Nonce 绑定 `(inode_idx, log_sec, phys_lba)`），透明覆盖缓存/直读/大文件绕过/写入/局部 `fs_write_at`/截断/清零空洞与磁盘明文 CRC-32C 校验，并拒绝加密文件的 CoW 共享；三架构 `P13-SCALE` 均接入 `fs_fscrypt_self_test()`（`xufs_fscrypt=OK`）。
3. **`XuAudioD` v2 每流增益/静音/立体声声像与环形缓冲游标（`P15.5`）**：
   - `audio/{protocol,mixer}.xu` 与 `services/audiod/main.xu` 保持 `sizeof(AudMsg) == 128`，新增 `AUD_OP_SET_STREAM_CTL`、`AUD_OP_ADVANCE_CURSOR`、`AUD_FLAG_MUTED` 与 `mix_pcm16_accumulate_ring_pan()`（强制 4 B 立体声帧对齐与跨客户端归属 `AUD_ERR_PERM` 拒绝）。
   - `services/herald/main.xu` 在 `AUDIO-LIVE` 中验证跨客户端劫持拒绝、游标回绕 `[192..256)->[0..64)` 右声像 `+100` 混音 FNV-1a 哈希与静音归零（`stream_ctl=OK ring_pan=OK`）。
4. **有状态 PID-1 策略协调（`P14.5`）**：
   - `sysd/protocol.xu`、`services/{powerd,lifecycled,herald}/main.xu` 新增 `SYSD_OP_PWR_WL_ACQUIRE`、`SYSD_OP_PWR_WL_RELEASE`、`SYSD_OP_PWR_TRY_SUSPEND`、`SYSD_OP_PWR_THERMAL_OPP` 与 `SYSD_OP_LC_PRESSURE`。
   - `PID1-FULL` 实时验证多域唤醒锁阻断休眠/释放后允许休眠、高温 OPP 降频及内存压力 Jetsam 冻结回收且保护置顶与音频后台服务（`pwr_gov=OK jetsam_coord=OK`）。

## 37. Wave 6：`v0.71.0` 三平台桌面应用兼容栈（macOS `LC_DYLD_CHAINED_FIXUPS` + Ring-3 `XuCocoa` + Ring-3 `XuWin32`）

1. **通用按需 Ring-3 运行时加载器与完整 x86_64 `LC_DYLD_CHAINED_FIXUPS`**：
   - `proc/core_user.xu` 划分 `[0x0000008001000000, 0x000000800E000000)` 作为严格 W^X 的按需运行时映射区间；`proc/user_loader.xu` 导出 `load_user_rt_elf()` 与 `lookup_user_rt_export()`（统一 `XUCOCOA1` 导出表），并在 `apply_macho_chained_fixups()` 中完整解析 `DYLD_CHAINED_PTR_64` / `DYLD_CHAINED_PTR_64_OFFSET`、`DYLD_CHAINED_IMPORT`（含 `_ADDEND`/`_ADDEND64`）与 `DYLD_CHAINED_PTR_START_MULTI`，在锁定 `__DATA_CONST` `SG_READ_ONLY` 前完成全部 rebase 与符号绑定；`USER_MACHO_TRAMP_VA` 同时提供 `_clock_gettime`（`+0x00`）、`LC_MAIN` 返回即 `SYS_exit(eax)` 栈蹦床（`+0x10`）、安全零桩（`+0x20`）与 `___chkstk_darwin`（`+0x30`）。
2. **Ring-3 `XuCocoa` 运行时（`/lib/libxucocoa.elf`）**：
   - `userprog/xucocoa_entry.S` 与 `userprog/xucocoa_rt.c` 在用户态实现 `libSystem`/`dyld`（`dlopen`/`dlsym`/堆/字符串/stdio）、Objective-C 2.0 运行时（完整保留整数与 `xmm` 与栈 `NSRect` 参数的 `objc_msgSend`/`objc_msgSend_stret`/`objc_msgSendSuper2`、经典 24B 与相对 12B 方法列表查询、侧表元数据零 ivar 冲突）、`CFConstantString` 与 `AppKit`/`CoreGraphics`（`NSApplication`、`NSWindow`、`NSView.drawRect:`、`NSTextField`、`NSButton`、`NSColor`、`NSFont`、`NSRectFill`、`CGContextFillRect`），经 `/dev/fb0`、`/dev/input` 与 `/proc/mode` 渲染 macOS Aqua 桌面与交互窗口；原生 `clang -arch x86_64 -framework Cocoa` 编译的 `userprog/cocoa_demo.m` 通过 `cocoatest`（`binds=39 rebases=94 rt=1 unresolved=0 ro_got=1 fb_presents=1 rc=0 leak=0 PASS`）。
3. **Ring-3 `XuWin32` GUI 运行时（`/lib/libxuwin32.elf`）与 PE32+ `.rdata` 重定位**：
   - `bridge/windows/win_bridge.xu` 修复只读 `.rdata` 段内的 `DIR64` 基址重定位（内核经物理地址写入，Ring-3 仍保持 RO+NX），并在导入 `USER32`/`GDI32` 函数时按需加载 `/lib/libxuwin32.elf` 并保持 `PE-RELRO`；`userprog/xuwin32_rt.c` 以 Microsoft x64 `ms_abi` 导出窗口与绘图 API 并经 `WIN_SYS_CLASS`（`0x04000000+`）回调客户程序 `WndProc(WM_PAINT)` 渲染 Windows 11 风格界面；`proc/exec_vfs.xu` 的 `sys_openat_kpath()` 补齐 `/dev/fb0`、`/dev/input`、`/proc/mode`；原生 `x86_64-w64-mingw32-gcc` 编译的 `userprog/win32_gui_demo.c` 通过 `win32guitest`（`gui_binds=23 rt=1 ro_iat=1 fb_presents=1 rc=0 leak=0 PASS`）。
4. **Rootless XUOS 桌面同屏合成与 Shell 集成**：
   - `proc/user_vfs_mm.xu` 为 `VFD_FB0` 补齐 `sys_pread64`/`sys_read_fd` 后备缓冲回读（`ui_smoke_mode` 下跳过）；`userprog/xurt_font8x8.h` 统一提供 XUOS Cyber-Oracle 主题装饰（2 px `#E11D48` 顶线、方形 `[x][-][o]` 按钮、`macOS Cocoa` / `Win32 PE32+` 徽章与无背景独立回退）；`libxucocoa.elf` 与 `libxuwin32.elf` 在检测到实时桌面时以 Rootless 浮窗直接叠加于 `XuDesktop` 之上（支持标题栏拖拽与关闭），`apps/desktop/main.xu` 与 `VFD_CMD` 接入 `run_cocoa` / `run_win32`。
   - `shell/diag_cmds.xu` 新增 `cocoa`、`cocoatest`、`win32gui`、`win32guitest` 与通用 `run <path>` 命令；`scripts/verify_qemu.py` 接入 `COCOA-MACOS` 与 `WIN32-GUI` 结构化校验。

## 38. Wave 7–12：`v0.72.0` 三平台统一转译主干、常驻外来驱动、Virgl 3D 与权限闭环规整

1. **Wave 7–8（真实三平台生态、模块拆分与运行时地基）**：
   - 打通真实 Linux 动态链接（`ld-linux-x86-64.so.2`）、Wayland/XDG-Shell、DRM PRIME 与 TLS 1.3 应用；
   - 将巨型 `proc/user_vfs_mm.xu` 拆分为 `proc/user_mm.xu`、`proc/user_sock.xu`、`proc/user_media_drm.xu` 并抽出公共外来驱动监督器 `proc/foreign_drvhost.xu`；
   - `userprog/xucocoa_rt.c` 与 `userprog/xuwin32_crt.h` 升级为合并空闲链表分配器并接入真实 SMP 多线程（`clone`/`futex`）。
2. **Wave 9（单一主干汇聚：`XuDisplayD` / `XuAudioD` / 统一 Socket）**：
   - Linux / macOS / Windows 图形表面统一汇聚至 `XuDisplayD` VMO Surface，网络 Socket 统一汇聚至 `proc/user_sock.xu` 通道，音频（`/dev/dsp`、CoreAudio、WinMM）统一汇聚至 `XuAudioD` 混音器，保留跨平台零拷贝与并发窗口生命周期回收。
3. **Wave 10（常驻异步三平台外来驱动 + IOMMU）**：
   - `bridge/linux/linux_drvhost.xu`（`.ko`）、`bridge/macos/macos_drvhost.xu`（`.dext`）与 `bridge/windows/win_drvhost.xu`（`.sys`）统一通过 `user_spawn_drvhost_async` + `WaitSet` + MSI-X 中断唤醒常驻运行；
   - 接入 `RNG`/`NET`/`BLK` 设备类代理及 IOMMU 非恒等 IOVA 域隔离，驱动崩溃时自动关闭 PCI Bus Master、隔离代理并支持热重启。
4. **Wave 11（多模块动态加载、Virgl 3D GPU 与 ARM64 对齐）**：
   - Windows PE32+ 支持递归多 `.dll` 加载、按名/序号导出解析、`DllMain(DLL_PROCESS_ATTACH/DETACH)` 与 `LoadLibraryA`/`GetProcAddress`/`FreeLibrary`；
   - macOS Mach-O 支持递归 `LC_LOAD_DYLIB`、ULEB128 `LC_DYLD_EXPORTS_TRIE`、`__mod_init_func`/`__init_offsets`、ObjC Blocks 运行时与 `dlopen`/`dlsym`/`dlclose`；
   - `drivers/display/vgpu.xu` 与 `proc/user_media_drm.xu` 落地 `VGPU_F_VIRGL` 协商、软件 Gallium Virgl 3D 光栅器（镜像至真实 `virtio-gpu-pci`）、标准 Linux UAPI VirtIO-GPU DRM ioctl、`user_gpu3d_bridge_op` 与 `vgpu3dtest`（已接入 `scripts/verify_qemu.py`）；
   - `arch/arm64/proc/guest_arm64.xu` 对齐 ARM64 Mach-O chained fixups、多 `.dylib`、PE32+ 动态模块加载与销毁回收。
5. **Wave 12（三平台转译与外来驱动权限闭环规整）**：
   - `proc/user_vfs_mm.xu`、`proc/exec_vfs.xu`、`proc/user_sock.xu` 与 `proc/user_media_drm.xu` 统一通过 `user_require_cap` 强制校验 `XAPP_CAP_NET`/`DISPLAY`/`INPUT`/`AUDIO` 并记录 `AUDIT_EV_PERM_DENY`，Surface 服务连接改为透传真实 `syscall_session_get_app_id`；
   - x86_64/ARM64 动态库加载器（`macho_try_read_vfs_path`、`win_try_read_vfs_path`、`ga_try_read_vfs_mod`）与三平台 `*_drvhost` 加载入口均补齐 `user_vfs_check_ro` / `xucore_exec_guard_check_file`（显式绝对路径不再回退 `/lib/<basename>`）；
   - `bridge/windows/nt_env.xu` 补齐串口/裸盘/`DeviceIoControl`/`DefineDosDeviceA` 与 VFS 读写删能力检查；
   - 三个 `*_drvhost` 分发首部强制校验 `is_res` 或 `active_pml4 == cur_pml4`（非驱动越权返回 `-1` / `0xC0000022` 且不泄漏日志），`proc/foreign_drvhost.xu` 拆分 `fdrv_policy_rights(allow_bus_direct)` 支持最小权限 DMA 策略。

## 39. Wave 13：`v0.73.0` 真实硬件 IOMMU（Intel VT-d + ARM SMMUv3）与双架构 `/bin/xu` 自举闭环

1. **x86_64 真实硬件 Intel VT-d DMA 重映射（`hal/x64/vtd.xu` + `proc/user_syscall.xu`）**：
   - 解析 ACPI `DMAR`/`DRHD`，构建 legacy Root/Context 表（Bus 0 未纳管设备默认 Pass-Through 保障既有 `virtio-blk`/`e1000e`/`ahci` 正常 DMA），支持 3/4 级 SLPT 页表、Context-Cache / IOTLB 全局失效与 `FRCD` 硬件故障轮询；
   - `drivers/entropy/rng.xu` 协商 `VIRTIO_F_ACCESS_PLATFORM`，`proc/user_syscall.xu` 在 VT-d 可用时将 `DriverHost` DMA 域实时同步至硬件 SLPT；
   - `shell/diag_cmds.xu` 新增 `$!cfg(release)` `vtdtest`，在 QEMU `-M q35 -device intel-iommu,aw-bits=39 -device virtio-rng-pci,disable-legacy=on,iommu_platform=on` 上验证非恒等硬件翻译、未映射 IOVA 故障拦截与只读页写保护拦截（`hw_xlate=OK hw_unmap_fault=OK hw_ro_fault=OK leak=0 PASS`）。
2. **AArch64 真实硬件 ARM SMMUv3（`arch/arm64/hal/smmuv3.xu` + `arch/arm64/hal/uart_mmu.xu`）**：
   - FDT 自动发现 `arm,smmu-v3`（`smmuv3@`）MMIO 基址；配置线性 Stream Table（默认 Bypass）、Command Queue 与 Event Queue，支持每设备 Context Descriptor 与 4 级 Stage-1 页表；按 QEMU `IDR0.STALL_MODEL=1`（terminate-only）正确清除 `S1STALLD`；
   - `arch/arm64/shell/diag_arm64.xu` 新增 `$!cfg(release)` `smmutest`，在 QEMU HVF `-M virt,iommu=smmuv3 -device virtio-rng-pci,disable-legacy=on,iommu_platform=on` 上验证 `hw_xlate=OK`、`F_TRANSLATION (0x10)`、`F_PERMISSION (0x13)` 与 `leak=0 PASS`。
3. **双架构 `/bin/xu` 真自举编译运行闭环**：
   - 升级 `arch/arm64/shell/shell_arm64.xu` 的 `run` 命令支持 `<path> [args...]`（完整 `argv[0]` 与最多 15 个参数，并对 `/bin/xu` 启用 `host_fs=true`）；
   - x86_64 与 ARM64 均在 XuOS 内部用 `/bin/xu` 实测 `check` → `build` Linux ELF → `ExecGuard` 隔离拦下 → `appguard allow` → 运行输出 `6765` → `build --target=xuos-{x64,arm64}` `.xex` → `ExecGuard` 隔离拦下 → `appguard allow` → 运行输出 `6765`，全流程 PMM/PT/Heap 精确零泄漏。

## 40. Wave 14：`v0.74.0` 启动默认硬件 IOMMU、VT-d 约束下的外来 `.ko` 与三架构 `/bin/xu` 自举闭环

1. **启动默认硬件 IOMMU 与 ARM64 DriverHost SMMUv3 接通**：
   - `main.xu` 与 `arch/arm64/main.xu` 在设备探测完成后默认调用 `x64.vtd_init()` / `a64hal.smmu_init()`（硬件不存在时静默回退）；`cmd_vtdtest_h` 与 `arm64_smmu_hw_test` 在测试前记录 `was_active` 避免销毁启动期已激活的硬件 IOMMU；
   - `arch/arm64/proc/drvhost_arm64.xu` 对齐 x86_64，新增 `a64_smmu_ensure_dom` / `a64_smmu_sync_map` / `a64_smmu_sync_unmap` / `a64_smmu_maybe_destroy` 并扩展 `a64_drvhost_quiesce_mmio` 支持 `DRV_CAP_RIGHT_DMA_MAP`。
2. **真实硬件 Intel VT-d 强制约束下的常驻外来 Linux `.ko` 驱动**：
   - `proc/foreign_drvhost.xu` 的 `fdrv_resident_spawn` 按 `!x64.vtd_is_available()` 传入 `allow_bus_direct`，并修复 `fdrv_resident_trigger_crash` 代理扫描上限为 `drivers.MAX_USER_CLASS_PROXIES`（避免唯一代理被隔离后 `active` 计数归零漏判）；
   - `drivers/drvhost.xu` 将非直通隔离 IOVA 孔径基址从 `0x10000000` 提升至 `0x60000000`（彻底避开 512M 物理 RAM）；`proc/user_syscall.xu` 在 VT-d 激活且持有 `DRV_CAP_RIGHT_DMA_MAP` 时允许设置 `PCI_COMMAND_BUS_MASTER` 并在崩溃时强制关闭 Bus Master；
   - 三平台 `bridge/{linux,macos,windows}/*_drvhost.xu` 在 VT-d 激活时自动省略 `DRV_DMA_FLAG_BUS_DIRECT`；`virtio_rng_async_linux.ko` 协商 `VIRTIO_F_ACCESS_PLATFORM`，在 QEMU `intel-iommu` 下以非恒等 IOVA（`0x62003000` / `0x6200A000`）完成 MSI-X 中断驱动的真硬件熵读取、`fv=14` 崩溃隔离（`bus_master_off=1 quarantined=1`）、重启恢复与精确零泄漏停止。
3. **x86_64 自编译多函数原生 XuCore `.xex` 与三架构 `/bin/xu` 自举闭环（x86_64 + ARM64 + RISC-V 64）**：
   - x86_64 在 XuOS 内用 `/bin/xu build --target=xuos-x64` 编译多函数 `w14_self_app.xu` 为 `.xex`，验证 `ExecGuard` 隔离拦截 → `appguard allow` → 运行输出 `W14_SELF_APP_OK` 与 `96`（`rc=0`，精确零泄漏）；
   - 升级 `arch/riscv64/proc/guest_rv64.xu`（栈 `256 KiB`、ELF 上限 `20 MiB`、`host_fs`、完整多参数与编译器环境变量、`readlinkat("/proc/self/exe")`、`exec_guard_push_user_ctx`/`pop`、补充 `52/53/88/114/179/291` 系统调用并修复 64 位 `sizeof(int)` 步长）、`arch/riscv64/proc/proc_rv64.xu`（`mmap`/`mremap` 上限升至 `64 MiB`）与 `arch/riscv64/shell/shell_rv64.xu`（新增 `run`、`appguard list|allow|deny|revoke`）；RISC-V 64 实测 `/bin/xu --version` → `check` → `build` → `ExecGuard BLOCKED` → `appguard allow` → `SELFHOST_RV64_OK`、`6765`（`exit=0`，PMM `121689 -> 121689` 零泄漏）。

## 41. Wave 15：`v0.75.0` 全栈安全性、SMP、加密协议、存储/网络与裸机就绪加固

1. **版本/工具链对齐与零警告门禁**：
   - `xu.xun` 与全部 21 个用户态 `xu.xun` 同步升级至 `XuOS v0.75.0` / `Xu 0.20.26`，更新 `kmeta/mod.xu`、`shell_arm64.xu`、`shell_rv64.xu`、`apps/installer/main.xu`、`site/site.json` 与 `.github/workflows/release-images.yml`（新增 `build-riscv64`）并加固 `scripts/check_versions.py`；
   - 去重 `shell/diag_cmds.xu` 中 26 处冗余 `drv_surf_ok` 自检并清零全仓 `possible division by zero` 警告。
2. **P0 内核内存安全与 SMP 硬化**：
   - `hal/x64/vmm.xu` 与 `idt.xu`：物理页 `0` 设为 Supervisor RO+NX（保留 `0x40E` BDA 读取同时拦截 `*NULL` 写），引入 4 级权限与 CoW 感知的 `vmm_translate_user`、按需 2 MiB 大页拆分（`vmm_split_huge_pde_locked`）及 `vmm_map_page` 覆写 TLB shootdown；
   - `hal/x64/smp.xu`：无死锁 CAS TLB shootdown 与 `INVPCID` 局部刷新；`hal/x64/xsave.xu` / `boot.S` / `proc/sched.xu`：每任务 64B 对齐 `XSAVE64`/`FXSAVE64` + `PKRU` 抢占保存恢复与 `fork`/`clone` `syscall_session_snapshot`；
   - `xkernel/{owned,syscall,handle}.xu`：CoW `hal_ref_count` 判定（兼容零拷贝 `XuRing`）与 `max_handles` / `VMO_CLONE_COW` 配额审计；`arch/arm64/proc/proc_arm64.xu`：补齐 EL0 CoW 权限异常拆分；`proc/{core_user,exec_vfs}.xu`：进程级 `proc_cwd`/`proc_exe` 与 `g_exec_vfs_lock`。
3. **实时合成器、XuHerald 守护进程监管与密码学去戏剧化**：
   - `compositor/displayd_{xuos,host}.xu`、`xdf/sw.xu` 与全部独立 GUI `.xapp` 统一切换至 `comp_app_fb_*` / `comp_app_input_poll`；`services/herald/main.xu` 接入 `WaitSet` 守护进程崩溃自动拉起；消除 8 个守护进程中的 `KERR_CANCELED { while true {} }` 忙等；
   - `pkg/crypto.xu`、`services/pkgd/main.xu` 与 `xucore/xucore_vfs.xu`：公钥直验（无 `static` 全局，兼容宿主 `--lib`）、强制 `ML-DSA-65`、`256 KiB` → `16 MiB` VMO 流式读取；`netstack/crypto_tunnel.xu` 实现双方线缆 `ML-KEM-768`（`ek_wire`/`ct_wire`）握手；补全 `keychaind`/`portald`/`lifecycled`/`powerd` 有状态服务循环。
4. **VFS/XuFS/TCP/`epoll` 正确性**：
   - `fs/xufs.xu`：导出持久化 `fs_lookup_ino`（`idx + 1000`）与 FNV-1a `fs_synthetic_ino`，`xkernel/vfs.xu` 加入 `sync.IrqSpinlock`；加密文件覆写（`fs_write_ex` / `fs_write_at` / `fs_zero_inode_range_locked`）采用 allocate-before-free 异地新扇区分配，彻底消除 `ChaCha20` Two-Time-Pad 密钥流重用（`fs_fscrypt_self_test` 实证 `lba_a0_after != lba_a0 && lba_a5_after == lba_a5`）；
   - `net/http_client.xu` & `net/socket.xu`：跨架构 SplitMix64 不可预测 ISN、真实 `rwnd` 通告与 `peer_seq` 钳制、单飞 TX RTO 指数退避重传及入站线缆 `TCP_SYN` 被动监听接收；`proc/user_sock.xu` 修复 `epoll_wait(-1)` / `poll(-1)` 无限等待并在进程被杀时返回 `-EINTR`。
5. **裸机启动、多总线 IOMMU 与 Release Ring-3 验收**：
   - `arch/x86_64/efi/bootx64.c`、`boot.S` 与 `hal/x64/{idt,apic,smp,vtd}.xu`：UEFI `ConfigurationTable` ACPI 2.0/1.0 RSDP 透传（`mb_raw + 120/128` `"XUOSRSDP"`，保持 `sizeof(BootInfo) == 64`）、预保留 `[0x01040000, 0x01100000)` 早期工作区、VT-d `!ECAP.C` `clflush` 与 0..255 多总线 Context 表；
   - `drivers/{net/virtio_net,display/vgpu,fs/v9p,storage/blk}.xu` 统一按设备提供协商 `VIRTIO_F_ACCESS_PLATFORM`；`arch/arm64/hal/smmuv3.xu` 补齐 `arm64_map_mmio_region`、`arm64_kva_to_pa`/`pa_to_kva` 与 2 级 Stream Table（`sid < 65536`）；`arch/riscv64/proc/sched_rv64.xu` 每任务独立 `custom_fn_addr`；`scripts/verify_release.py` 增加 Release 内核真实 Ring-3 `exec /bin/hello.elf` 校验。

## 42. Wave 16：`v0.76.0` HHDM/KMMIO 大内存、xHCI USB 键盘、32 位硬件 U-mode 与 RV64 原生 `.xex` 抢占

1. **x86_64 Higher-Half Direct Map (`HHDM`) 与 64 位 Kernel MMIO/GOP 孔径 (`KMMIO`)**：
   - 在 `hal/x64/{idt,vmm}.xu` 保留仅内核态可见的 `PML4[256]`（`X64_HHDM_VA_BASE = 0xFFFF800000000000`，`512 GiB`）与 `PML4[510]`（`X64_KMMIO_VA_BASE = 0xFFFFFF0000000000`，`512 GiB`），物理页 0 在 HHDM 下同样保持 Supervisor RO+NX；在 `vmm_create_user_pml4` 共享两项并将 `vmm_destroy_user_pml4` / `vmm_clone_user_pml4_cow` 回收/克隆循环收敛至用户半区 `i4 < 256`；
   - 解析 E820 `>= 4 GiB` 可用内存段（上限 16 段、剔除重叠保留区），经 HHDM 2 MiB 大页映射并建立 HHDM 驻留位图分配器（`x64_highmem_*`）；`drivers/display/{fb,fb_console}.xu` 移除 GOP `< 4 GiB` 限制并通过 `vmm_map_mmio_region` 映射 `fb_virt`，`hal/x64/vtd.xu` 与 `drivers/bus/xhci.xu` 同步接入 KMMIO，`shell/diag_cmds.xu` 新增 `hhdmtest`。
2. **实时 xHCI 1.2 中断 IN 端点与 USB HID 1.11 Boot 键盘驱动**：
   - `drivers/bus/xhci.xu` 实现完整描述符解析（`3:1:1` 接口 + 中断 IN 端点）、`SET_PROTOCOL(Boot)` / `SET_IDLE(0)`、`CONFIGURE_ENDPOINT`（TRB Type 12）、`XHCI_DATA_BUF_PHYS+0x400` 64-TRB EP1 中断环与 8 槽报告缓冲，并提供非阻塞 `xhci_hid_poll_report`；
   - `drivers/input/input.xu` 新增 HID Usage Table（含字母、数字、符号、功能键、方向键及修饰键状态）转换器 `input_inject_usb_kbd_report` 与 `input_register_hw_poll_hook`，`main.xu` 启动时自动启用并在 `kbd_try_getc` / `input_read_events` 中轮询。
3. **32 位 `RV32` 与 `Cortex-M4` 真实硬件 U-mode + 负向 PMP/MPU 故障隔离**：
   - `arch/qemu32/xex/xex_exec_rv32.xu` 经 `mepc` + `mstatus.MPP=0` + `mret` 真正进入硬件 U-mode，仅接受 `mcause == 8` 作为系统调用，退出/故障时置 `MPP=3` 返回 M-mode，并新增读内核 `.bss` 触发 `mcause == 5` Load Access Fault 的隔离自检；
   - `arch/qemu32/xex/xex_exec_thumb.xu` 在特权 MSP 上构造 `PSP` 初始异常帧并经 `svc #0` + `CONTROL.nPRIV=1` + `EXC_RETURN=0xFFFFFFFD` 原子切入 Unprivileged Thread Mode（不向非特权代码暴露内核 Flash），`th_svc_vector` 改用 `mrs r0, psp` 并在 `VTOR` 挂载 `MemManage`（#4）与 `HardFault`（#3），新增读特权 SRAM（`0x20000100`）触发硬件 `MemManage` `DACCVIOL` 的隔离自检（临时挂起 `MPU_CTRL` 写入 4B 探针以遵守 `AP=P:RO/U:RO`）。
4. **RISC-V 64 原生 `XEX_ARCH_RISCV64` 加载器、每 Hart/每任务 U-mode 上下文与抢占式多任务**：
   - `xkernel/xex.xu` 新增 `XEX_ARCH_RISCV64 = u16(5)`；`arch/riscv64/hal/uart_mmu.xu` 将 U-mode 返回上下文改为每 Hart `Rv64UmodeCallCtx` 指针（栈上驻留）并放开 U-mode 定时器抢占，`umode_request_exit` 完整保留 `SIE`/`SPIE`；
   - `arch/riscv64/proc/sched_rv64.xu` 为每任务分配独立 32 KiB `kstack_pa`/`utrap_pa` 并在 IRQ 安全 `rv64_sched_switch_to`（`irq_save`/`irq_restore`）中保存/恢复 `satp`、`utrap_pa`、`umode_active`、`umode_ctx`、`active_user_root`、`guest_linux_mode` 与 `SyscallSessionState`；`arch/riscv64/proc/proc_rv64.xu` 实现签名 `.xex` 加载器 `rv64_exec_xex_bytes` 与双 Hart 4 任务抢占自检 `rv64_xex_preempt_self_test`（`[RV64-XEX-PREEMPT]`）。
5. **全 6 架构零除零警告闭环**：
   - 清零 `arch/esp32p4/`（`hw_disp_ppa_p4.xu`、`sdcard_p4.xu`、`usb_msc_p4.xu`、`usb_p4.xu`、`xumos_bridge.xu`、`xumos_gfx_p4.xu`）全部 30 处与 `hal/x64/vmm.xu` 1 处 `possible division by zero` 警告，`xuos` 全 6 架构（`x86_64`、`arm64`、`riscv64`、`rv32`、`thumb`、`esp32p4`）实现零编译警告。

## 43. Wave 17：`v0.77.0` XuFS v4 分层目录 inode、RFC 8446 TLS 1.3 全线缆协议栈、RV64 10 守护进程集群与 Horizon v0.16.1

1. **`XuFS v4` (`XUFS0040`) 分层目录树 inode**：
   - `fs/xufs.xu` 将原先 103 字节扁平全路径 inode 升级为分层 `(parent_ino, name_len, name[96])` 目录树结构（`XUFS_VERSION = 4`、`XUFS_INODE_SECTORS = 512`、`XUFS_MAX_INODES = 1024`、`XUFS_DATA_START = 549`、`XUFS_MAX_COMP = 95`、`XUFS_MAX_PATH = 255`），实现 O(1) 子树目录 `fs_rename` 与零堆分配 `fs_dir_v4_self_test()`；同步更新 `xkernel/vnode.xu`、`xucore/xucore_{vfs,sys}.xu`、`arch/common/xufs_ro.h`、UEFI/BIOS 引导器、`scripts/{mkdisk,package_images,verify_installer}.py` 及三处扇区 4 超块魔数断言（`0x5346555830303430`）。
2. **独立内核与用户态完整 RFC 8446 TLS 1.3 线缆协议栈**：
   - 新增 `net/tls13.xu`（SHA-256、HKDF-SHA256 `tls13 ` 密钥调度、ChaCha20-Poly1305、AES-128-GCM、X25519、Ed25519、ECDSA P-256、X.509 DER 与 SAN `dNSName`/`iPAddress` + CN 校验、`signature_algorithms_cert`、`KeyUpdate`、`close_notify` 与 6 用例 `net_tls13_wire_self_test()`）；
   - `net/http_client.xu` 移除合成 `"301 TLS Redirect"` HTML 回退，接入 `HttpTlsIoCtx` 与 `tls13_https_exchange`，实现真实 `https://` 与 `301 -> https://` 重定向升级；用户态新增 `netstack/tls13.xu` 与 `NETD_OP_TLS13_XUNP_LOOP`（`XUNP_RELAY_BIT_TLS13`），接入 `services/{netd,xunpd,herald}/main.xu` 及三架构诊断命令（`tls13test`、`[A64-TLS13]`、`[RV64-TLS13]`）。
3. **RISC-V 64 `.xex` / `.xapp` 多进程集群对等性与 `Horizon v0.16.1` 零警告集成**：
   - 在 `xkernel/xapp.xu`、`xucore/xucore_{sys,vfs}.xu`、`services/pkgd/main.xu` 与全部 23 个 `manifest.xun` 补齐 `entry_riscv64`；新增 `scripts/pack_xex_rv64.py`（ELF64 `EM_RISCV=243` → 签名 `XEX_ARCH_RISCV64=5` `.xex`）与 `apps/native/sys_rv64.xu`、`userprog/rv64_xapps/{common_rv64,daemon_rv64,herald_rv64,app_stub_rv64,cfg_*.xu}`；
   - `arch/riscv64/proc/proc_rv64.xu` 修复 `ArchUserOps` 的 `op_user_range_ok`/`op_user_read_range_ok` 三参数适配器与 `op_vmm_map_page` 占位页释放适配器，并在 `rv64_spawn_xapp_async_ex` 预置 `proc_enable_cap_managed(..., hold_cap_ref)` 消除退出竞态，实现 `XuNative.xapp` 与 `XuHerald.xapp` + 10 守护进程集群（跨核 RPC、`XuNetD` `NET_CTL_QUERY`、崩溃自动拉起与优雅退出，`leak=0`）全量通过；
   - `../horizon` 同步升级至 `v0.16.1`（补齐 `entry_riscv64` 并清零全部 12 处除零警告及 `webgl.xu` 截断缺陷），默认 `WITH_HORIZON=1` 构建并验证 `XuBrowser`。

## 44. Wave 18：`v0.78.0` 微内核桌面数据面打通、VFS `255B` 全栈对齐与 `XuFS v4` / NVMe 安全止血

1. **VFS 栈溢出根治、`255B` 路径统一与基础缺陷修复**：
   - 修复 `xkernel/vnode.xu` 全部 10 处 `[128]u8` 栈缓冲区溢出至 `[256]u8`（`VNODE_PATH_MAX`），并增加长度边界保护；
   - 统一提升 `fs/xufs.xu` `XUFS_MAX_NAME = 255`（保留 `fs_scan_quarantined_to_exec_guard` 的 `103B` ABI 约束）、`xkernel/syscall.xu`、`sys/{xuos,ring}.xu`、`proc/{core_user,user_vfs_mm}.xu`、`xucore/xucore_vfs.xu` 与 `arch/arm64/proc/vfs_arm64.xu` 的路径缓冲与校验上限；
   - 修复 `proc/exec_vfs.xu` `vfs_populate_xufs_children` 传入 `include_dirs=true` 使 `getdents64` 正常显示 `XuFS v4` 子目录，以及 `net/dhcp_dns.xu` `net_dns_resolve("localhost")` 正确返回 `127.0.0.1`（`NET_LOOPBACK_IP`）。
2. **微内核 `PID1_UI` 桌面数据面打通（保留 `*Master` 隔离负例）**：
   - `apps/desktop/manifest.xun` 补齐 `xuos.net.tcp` 与 `xuos.audio.out` 权限，解除桌面拉起子应用的能力降权；
   - `netstack/protocol.xu` 与 `services/netd/main.xu` 新增 8 槽位持久化 TCPv4 流表、4 槽位 UDPv4 接收队列及 L2 RX 多路复用分发器（`NETD_OP_SOCK_TCP_{OPEN,WRITE,READ,CLOSE}`、`NETD_OP_SOCK_UDP_{SENDTO,RECVFROM}`）；
   - `sys/ring.xu` 与 `../horizon/platform/xuos_abi.xu` 在保留内核直连 `*Master` 拒绝语义的前提下，透明接入 `XuDisplayD`（表面 VMO + Fence 提交 + ChaCha20-Poly1305 输入解密）、`XuNetD` 与 `XuAudioD`；
   - `proc/user_vfs_mm.xu`（`/dev/cmd`）补齐 `net_master_allows_ht` 仲裁，消除 Ring-0 与 `XuNetD` 的 VirtIO-Net RX 争抢；`proc/user_sock.xu` 在 `XuNetD` 持有 `NetMaster` 时将客体 TCPv4/UDPv4 透明路由至 `XuNetD`。
3. **`XuFS v4` 安全性加固、NVMe 批量 DMA 与缺失 SMP 锁补齐**：
   - `fs/xufs.xu` 新增 `XUFS_ORPHAN_PARENT` 与打开 inode 引用计数（`fs_open_pin_path` / `fs_open_release_idx` / `fs_read_by_idx_at` / `fs_write_by_idx_at`）实现 POSIX `unlink-while-open` 并接入 `UserXufsFile`；
   - 间接叶扇区改为分配后替换（CoW），`fs_write_ex` 移除破坏性预清空并支持完整 76 extent；检查 `fs_wal_stage_inode_locked` 返回值、在 WAL 回放前统计 `g_fs_cow_inodes` 并保护 CoW 共享块；支持 `".."` 父目录解析、`mtime_sec` 更新、纯追加写增量 `fs_crc32c_append` 与锁外 `fs_list` 串口输出；
   - `drivers/storage/nvme.xu` 扩容 `NVME_DMA_PAGES = 6` 实现单次持锁/切 CR3 的 16 扇区（`8 KiB`）批量 PRP1/PRP2 DMA；
   - 补齐 `xkernel/vfs.xu` `g_vfs_blkfs_lock`、`proc/exec_vfs.xu` `g_exec_vfs_lock`、`arch/riscv64/drivers/virtio_rv64.xu` 与 `guest_{arm64,rv64}.xu` FD 表 SMP 锁。

## 45. Wave 19：`v0.79.0` 零私钥信任根硬化、持久化 `XKV3` 密钥链、WebPKI TLS 1.3 与可靠 TCP 滑动窗口

1. **零私钥运行时信任根、离线签名器与 `.xex` RFC 8032 Ed25519 强校验**：
   - 新增纯宿主机离线签名工具 `scripts/xuos_sign.py`（零第三方 Python 依赖，基于 `build/host_signer/xuos_sign_bin` 调用 `#crypto/ed25519` 与 `#crypto/mldsa`），私钥种子严格隔离于 `build/signing_keys/`；`scripts/mkdisk.py` 自动打包离线 `XPKGF001` 包签名夹具（`/etc/pkg/xunative_fixtures.dat`）；
   - `pkg/crypto.xu`、`services/pkgd/main.xu` 与 `services/herald/main.xu` 彻底移除全部运行时根私钥种子与 `pkg_sign_bundle_*` 签名函数，仅保留 `root-v2` / `root-v3` 公钥；
   - `xkernel/xex.xu` 内置 freestanding RFC 8032 Ed25519 验签器与 `XEX_FLAG_ASYM_SIGNED` / `XexSigTrailer`（`"XSIG"`，头部偏移 `72..80`）校验，并接入 `proc/user_{xapp,loader}.xu`、`arch/arm64/proc/proc_arm64.xu` 与 `arch/riscv64/proc/proc_rv64.xu`：`TRUST_SYSTEM` 镜像强制要求有效 Ed25519 签名，无签名或篡改镜像立即拒绝（`ed25519_sig_deny=OK unsigned_sys_deny=OK`）。
2. **持久化 32 槽位 `"XKV3"` `XuKeychainD` 密钥链保险库**：
   - `services/keychaind/main.xu` 由单条覆盖/重置 `(1, 1)` 升级为 32 槽位 `"XKV3"` 多条目目录（`KC_VAULT_BYTES = 7720`），启用 CSPRNG `vault_salt`、重启严格单调递增 `next_nonce`（每次重载 `+1`）与持久化 `min_valid_epoch`（`multi_key=OK nonce_mono=OK`）。
3. **Fail-Closed 6 根 WebPKI TLS 1.3、RFC 5280 / RSA-PSS / HRR 与 HTTP 防御加固**：
   - `hal/arch.xu` 新增 `arch_unix_seconds()` 并在 x64 RTC 与 ARM64 挂钩；`net/tls13.xu` 内置 6 张真实 WebPKI 根证书（`ISRG Root X1`、`DigiCert Global Root G2`、`GTS Root R1`、`Amazon Root CA 1`、`Amazon Root CA 3`、`GlobalSign Root CA - R3`）并废除 fail-open 旁路；
   - 新增 2048..4096 位 Montgomery RSA（`rsa_pkcs1_sha256` 与 `rsa_pss_rsae_sha256` / RSASSA-PSS）、完整 RFC 5280 校验（有效期、`Issuer==Subject`、`BasicConstraints cA`、`KeyUsage`、`ExtendedKeyUsage`、未知关键扩展拒绝）、显式 P-256 曲线点验证 + P-256 ECDHE、RFC 8446 §4.1.4 `HelloRetryRequest`（`message_hash` + `cookie` + `secp256r1`）、`hs_buf` 驱动的后握手 `NewSessionTicket`/`KeyUpdate` 组帧与 ChaCha20 CSPRNG；`netstack/tls13.xu` 升级为真实 DER X.509 v3 CA+叶链校验；
   - `net/http_client.xu` 增加 `32 KiB` fail-closed 响应头上限（`-5`）、RFC 9112 §7.1 有状态 chunked EOF 扫描器与 `TcpRxInfo.window` 解析。
4. **可靠 TCP 滑动发送窗口、8 槽重传环与 4 槽 OOO 乱序重组**：
   - `net/socket.xu` 在原有 `16,384 B` `NET_TCP_TX_STAGE_OFF` 空间内（零额外 PMM 页）实现 8 槽 TX 在途重传环（`8 × 1400 B`）、对端 `rwnd` 流控、RFC 5681 Slow Start / AIMD `cwnd`/`ssthresh`、RFC 6298 `srtt_ms`/`rttvar_ms`/`rto_ms` 估计、部分 ACK 裁剪、3-dup-ACK Fast Retransmit、RTO 指数退避，以及 `net_tcp_window_retransmit_self_test()`（`[TCP-WINDOW]`）；
   - `services/netd/main.xu` 新增 4 槽乱序 RX 暂存与重叠裁剪、延迟 `FIN` 排空与 RFC 5681 §4.2 即时 dup-ACK，并在打开/关闭流槽位时清理 `ooo_used`/`ooo_fin`。

## 46. Wave 20：`v0.80.0` 硬件规模化 — 64 核 SMP、64 GiB 双区 PMM/HHDM、多 TiB XuFS v4/ext4 存储与 4K VirtIO-GPU 管线

1. **真 2..64 核 SMP（`x86_64` / `ARM64` / `RISC-V 64`）**：
   - `hal/pmm/pmm.xu` `PCP_MAX_CPUS = 64`，三架构任务池 `XTASK_MAX = 256`、`MAX_TASKS = 256`、`XTASK_WS_CPUS = 64`、`SYS_MAX_CPUS = 64`、`EXEC_GUARD_MAX_CPUS = 64`；
   - `hal/x64/smp.xu` 支持 MADT Type 0/1/5/9 遍历、x2APIC MSR (`0x802..0x83E`)、按需 PMM `16 KiB` AP 栈与 `u64` TLB shootdown 掩码，ASID 代际表移入 `.bss`；
   - `arch/arm64/hal/{uart_mmu,smp_arm64}.xu` 支持 `A64_MAX_CPUS = 64`、`arm,gic-v3` 发现、MPIDR 路由 SGI、`TPIDR_EL1` O(1) CPU 索引；
   - `arch/riscv64/hal/{uart_mmu,smp_rv64}.xu` 支持 `MAX_HARTS = 64`、hartid 映射修复 PLIC 上下文、PMM 陷阱栈与 OpenSBI `sbi_remote_sfence_vma` 多核启动。
2. **64 GiB 双区 PMM、三架构 HHDM、16 GiB VMO 与 191..511 GiB 惰性用户 VMAR**：
   - `hal/pmm/pmm.xu` 保持 `ZONE_DMA32` 服务内核结构/页表/32-bit DMA，新增注册制 `ZONE_HIGH`（最高 `16,777,216` 帧 = `64 GiB`），通过 `hal.arch_pa_to_kva` / `xkernel.hal_pa_to_kva` 统一翻译；
   - `VMO_MAX_PAGES = 4194304`（`16 GiB`），`x86_64` `PML4[256]`、`ARM64` `L0[510]` 与 `RISC-V 64` Sv39 `VPN[2]=256..321`（66 GiB gigapages，保留 `RV64_USER_PIE_BASE`）完整直映 64 GiB；
   - 用户 `USER_MMAP_LIMIT` 提至 `511.75 GiB`（`x86_64`/`ARM64`）与 `191.9 GiB`（`RISC-V 64`），`rv64_mmap_anon` 升级为 O(1) 惰性预留与缺页按需分配。
3. **多 TiB 磁盘、`> 4 GiB` 单文件、`XuFS v4` 集群扩展与 16 MiB `ZONE_HIGH` 双缓存**：
   - `drivers/storage/blk.xu` 提供 64 KiB 低 4 GiB DMA 弹跳缓冲；`xkernel/block_fs.xu` 支持 `ext4` `INCOMPAT_64BIT` / `0xF30A` extent 树 / 64 位 `i_size_high`、FAT32 游标缓存及 `> 1 GiB` RAM 下懒分配 16 MiB `ZONE_HIGH` L2 读缓存；
   - `fs/xufs.xu` 启用兼容 `[64..128)` `XuFsSuperExt`（`"XFSX0040"`，`cluster_shift` 在 8 TiB 卷上取 `11` = `1 MiB` 集群，`< 4 GiB` 卷保持 `0` 位级兼容）、最高 `65,535` 动态 inode、131,072 槽位动态 `i32` 哈希表、48 位文件大小、稀疏空洞 extent (`start_sector == 0`)、`XUFS_FLAG_CRC_SKIP`（`>= 16 MiB`）与 16 MiB `ZONE_HIGH` 页缓存（valid bit 置于 bit 63 支持 `>= 256 MiB` 偏移）；
   - `proc/user_vfs_mm.xu` 接入 `fs_stat_by_idx64` 消除 `> 4 GiB` 文件大小截断。
4. **原生 4K（`3840×2160`）GPU 管线、`VirtIO-GPU` `cursorq` 与 RISC-V 64 显示对齐**：
   - `FB_MAX_*` 提升至 `3840×2160`（`33,177,600 B`，`8,100` 页）；`drivers/display/vgpu.xu` 扩容 20 页 DMA 区（64 KiB 命令缓冲）、新增 Queue 1 `cursorq`（56B 单 OUT 描述符）、`RESOURCE_UNREF`、散聚 `RESOURCE_ATTACH_BACKING_SG`、双缓冲 `SET_SCANOUT` 翻页及 16-bit Z-buffer 深度剔除；
   - `drivers/display/fb.xu` 新增 `fb_set_mode`；`proc/user_media_drm.xu` 支持 4K `CREATE_DUMB` / VMO 支撑 3D 资源与 64 KiB PMM 暂存 `VIRTGPU_EXECBUFFER`；
   - `arch/arm64/drivers/virtio_arm64.xu` 与 `arch/riscv64/drivers/virtio_rv64.xu` 对齐 Queue 1 `cursorq` 与 4K SG 翻页 + 64×64 Pineda 16-bit Z-buffer 自检；`Makefile` 与 `scripts/verify_riscv64.py` 启用现代 `virtio-gpu-device`。
5. **端到端规模验证门禁 (`verify-scale`)**：
   - 新增诊断命令 `scaletest` 与 `scripts/verify_scale.py`（纯 `must_parse_kv`，`audit_verify_literals.py` 保持 `0` 命中），在三架构以 `-smp 8 -m 6G` + `8 TiB` 稀疏盘实测 `[SCALE-SMP]` / `[SCALE-MEM]` / `[SCALE-DISK]` / `[SCALE-GPU]` / `[SCALE-E2E]`。

## 47. Wave 21：`v0.81.0` 规模化深度加固 — `ZONE_HIGH` 全路径安全、`2..64` 核用户态抢占、`XuFS v4` 集群读写、NVMe PRP-List 与 4K Virgl Z-Buffer

1. **`ZONE_HIGH` 全路径 HHDM 安全与 `2..64` 核用户态抢占调度**：
   - 审计并修复 `xkernel/{syscall,channel,xuring,selftest}.xu`、`proc/{sched,user_mm,user_xapp,user_loader,user_syscall}.xu`、`hal/x64/idt.xu`、`bridge/macos/mach.xu`、`bridge/windows/win_bridge.xu`、`arch/riscv64/proc/proc_rv64.xu`、`arch/arm64/shell/xex_arm64.xu` 与 `shell/user_selftest.xu` 中所有对物理页直解引用的残留站点，统一经过 `hal_pa_to_kva` / `vmm_phys_to_hhdm` / `rv64_pa_to_kva` / `arm64_pa_to_kva` 翻译；非私有 `futex` 改按翻译后物理地址 `(1, fpa)` 建键；
   - `hal/x64/smp.xu` 扩宽 `g_apic_to_cpu` 为 `[256]i16` 并抽出 `smp_boot_all_aps()` 在 `main.xu` 调度前拉起 AP 且不覆盖 BSP `GS_BASE`/LAPIC 定时器；`hal/x64/vmm.xu` 修复 PCID/ASID 槽位索引 bug（按 `0..63` `slot_idx` 而非 `asid`）；
   - 解锁 `RISC-V 64` harts `2..63` 参与调度（`rv64_ap_sched_poll` 仅限 `cpu == 1` 轮询 SQPOLL）与 `CORE_ANY` 负载均衡；`ARM64` `arm64_ap_sched_ready()` 检查全部 `1..A64_MAX_CPUS-1`；`smpusertest` 动态按 `min(online_cpus, 16)` 扩缩 Ring-3 工作线程。
2. **`XuFS v4` 集群读写、流式安装、`ext4` extent 保护、引导器扩展与多页存储 DMA**：
   - `fs/xufs.xu` 全面打通 `cluster_shift > 0` 读写（`fs_ind_read/write_locked` 移位、`fs_extent_map_run` 委托 `fs_extent_map_sectors64`、`fs_write_contiguous_run` / `fs_write_extents_payload` / `fs_write_ex` 集群化、`fs_truncate64` 48 位稀疏扩容/截断、`fs_clone_cow` CoW 移位修正）并新增 `64 KiB` 流式 `xufs_writer_add_file_from_xufs` 接入 `fs/installer.xu`；
   - `xkernel/block_fs.xu` 将 `ext4_extent_lookup_node` 改为迭代（深度 `0..5`）并保护 `EXT4_EXTENTS_FL`（`0x80000`）避免释放/覆写破坏；
   - `arch/common/xufs_ro.h` 新增 `XuFsSuperExt`（`"XFSX0040"`）、`cluster_shift`、48 位长度及 `"XIND"` 间接 extent 解析（零 64 位乘除，兼容 32 位 BIOS `stage2.c`）；
   - `proc/user_vfs_mm.xu` 与 `arch/{arm64,riscv64}/proc/guest_*.xu` 放开 `> 16 MiB` / `48-bit` 文件写与 `ftruncate(46)` / `pwrite64(68)` / 文件映射 `mmap(222)`；
   - `drivers/storage/{nvme,blk}.xu` 与 `arch/arm64/drivers/pcie_blk_arm64.xu` 升级为 `21` 页 DMA + PRP-list + `128` 扇区（`64 KiB`）跨 4 GiB 守卫弹跳缓冲；`arch/riscv64/drivers/virtio_rv64.xu` 升至 `128` 扇区并用 `volatile_read` 读取 `used_idx`。
3. **原生 4K Virgl 全目标分页 Z-Buffer、`36 MiB` `ZONE_HIGH` `memfd`/DRM、安全模式切换与实时 `cursorq`**：
   - `drivers/display/vgpu.xu` 为 `virgl_pages_{write,read}_px` 补全 `vmm_phys_to_hhdm`，将固定 `64×64` Z-buffer 升级为按需分页 `16-bit` 全目标 Z-buffer（最高 `4,608` 页），在 `SUBMIT_3D` 前强制 `vgpu_ensure_virgl_ctx`，接入实时 `cursorq`（`vgpu_has_cursorq` / `vgpu_live_cursor_move`），并在 `vgpu_scale_self_test()` 增加 4K `(3200, 1800)` 深度遮挡自检；
   - `proc/user_mm.xu` 与 `services/displayd/main.xu` 将 `memfd` / `ATTACH_VMO` 上限提升至 `36 MiB`（`9,216` 页，走 `ZONE_HIGH`）；`proc/user_media_drm.xu` 动态上报当前 framebuffer 分辨率并修复 `user_surface_create` 高内存清零；
   - `drivers/display/fb.xu` 在 `fb_set_mode` 增加 Bochs VBE 显存校验与 `old_back` 引用计数安全释放，并将 `fb_sync_hw_cursor` 接入实时 `cursorq`；`ARM64` 仅在低内存下条件启用 `scale=2` 并在 `gpu_reclaim_kernel` 重武装 `cursorq`；`RISC-V 64` 接入 `VIRTIO_GPU_CMD_GET_DISPLAY_INFO`。
4. **端到端验证加固**：
   - 三架构 `scaletest` 与 `scripts/verify_scale.py` 新增 `xuring_high_ok=1`、`write_ex_ok=1`、`trunc64_ok=1` 与 4K `(3200, 1800)` Z-buffer 校验；`scripts/verify_installer.py` 新增 Phase 6（`6 GiB` 稀疏 GPT 盘 `cluster_shift=3` 安装、宿主机校验 `"XFSX0040"` 与双次 UEFI 冷启动持久化校验）。




