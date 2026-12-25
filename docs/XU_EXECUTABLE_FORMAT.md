# XUOS 原生可执行程序规范（`.xex` 与 `.xapp`）

> **定位声明**：本文档定义 XUOS 原生内核 **XuCore** 的一等可执行程序格式 **`.xex`（XuCore Executable）**、上层桌面应用包格式 **`.xapp`**，以及与 Xu 编译器 **`--target=xuos-x64`** / **`--target=xuos-arm64`** 的全链路挂钩方案。与挂载在 `bridge/linux`、`bridge/macos`、`bridge/windows` 的 ELF64、Mach-O 64 和 PE32+ 不同，`.xex` 直接围绕 XuCore 的核心原语（Zero-GC RAII `Vmo`/`AddressSpace`、能力句柄表 `HandleTable`、`XuChannel` + `WaitSet` CSP 通信、`0x03000000+` 原生 Syscall 类）设计，避免 POSIX 栈拼接与 `/dev/cmd` 字符串胶水。

---

## 1. 设计目标与内核对齐关系

| 设计维度 | 现有跨平台桥接格式（ELF / Mach-O / PE） | XuCore 原生 `.xex` / `.xapp` | 对应 XuCore / 编译器模块 |
| :--- | :--- | :--- | :--- |
| **编译器目标** | 借用 `--target=linux-x64` / `macos-x64` / `windows-x64` | 原生 `--target=xuos-x64`（`code=61`）与 `--target=xuos-arm64`（`code=60`），`OS_XUOS = 6` | `xu/src/xu/target/target.xu`、`xu/src/xu/obj/xex.xu` |
| **进程人格** | 依赖魔数猜测并走兼容层（`PERSONALITY_LINUX/MACOS/WINDOWS`） | 显式声明 `PERSONALITY_XUCORE (0)` 与 `XU_SYS_CLASS (0x03000000)` | `xkernel/process.xu`、`xkernel/syscall.xu` |
| **内存与段映射** | 传统段加载，缺乏跨进程零拷贝共享语义 | 4 KiB 页对齐 `XexSegment`，原生对接 `Vmo` / `AddressSpace`，强制硬件 `W^X` 与 `RELRO` | `xkernel/owned.xu`、`vmm.xu` |
| **权限与设备访问** | 依赖 POSIX 全局路径或硬编码 `VFD_10..27` | 内置声明式 `XexCapRequest[]`，加载期最小权限注入 `HandleTable` | `xkernel/handle.xu` |
| **代码完整性校验** | 无原生验签或依赖 Apple `CS_SuperBlob` XML plist | 内置 4 KiB 逐页 SHA-256 摘要表，直接复用内核 `cs_sha256` 引擎 | `codesign.xu` |
| **启动传参 ABI** | POSIX 栈压入 `argc`/`argv`/`envp`/`auxv` | x64 通过 `RDI`、ARM64 通过 `X0` 传入只读 `XexStartInfo`，经引导 `XuChannel` 传递参数与服务句柄 | `user.xu`、`xkernel/channel.xu` |
| **桌面启动一致性** | 混用进程内窗口槽位与 `/dev/cmd` 字符串触发 | 统一通过 `/apps/<Name>.xapp` + `xu_proc_spawn` 启动，Dock/菜单/Spotlight/终端完全一致 | `docs/XU_KERNEL_ARCHITECTURE.md` |

---

## 2. `.xex` 磁盘二进制布局

`.xex` 为小端序（Little-Endian）、固定 8 字节结构对齐、载荷严格按页对齐（`1 << page_shift`，x64 与 ARM64 均默认 `page_shift = 12` 即 4 KiB）的单文件原生可执行镜像：

```text
+---------------------------------------------------------------+ offset 0x0000
| XexHeader (128 B)                                             |
|   magic = "XEX\0" (0x00584558), version, arch (x64/arm64),    |
|   abi_class, flags, entry_rva, stack_pages, tls_size, 各表偏移  |
+---------------------------------------------------------------+ seg_off (8 B 对齐)
| XexSegment[seg_count] (每项 48 B，最多 8 项)                    |
+---------------------------------------------------------------+ cap_off (8 B 对齐)
| XexCapRequest[cap_count] (每项 32 B，最多 16 项)                |
+---------------------------------------------------------------+ reloc_off (8 B 对齐)
| XexReloc[reloc_count] (每项 16 B，仅 BASE_RELATIVE)            |
+---------------------------------------------------------------+ hash_off (32 B 对齐)
| PageHashes[hash_page_count] (每页 32 B SHA-256 摘要)            |
+---------------------------------------------------------------+ 4096 B 页对齐
| Segment Payloads (.text / .rodata / .relro / .data / .tls ...) |
+---------------------------------------------------------------+ EOF
```

### 2.1 核心数据结构（Xu `@repr("C")` 定义）

以下结构同时作为 `xuos/xkernel/xex.xu`（加载器）与 `xu/src/xu/obj/xex.xu`（编译器输出器）的单一真源：

```xu
@xuos/xkernel
$freestanding

pub const XEX_MAGIC       = 0x00584558u32 // "XEX\0" (little-endian)
pub const XEX_VERSION     = u16(1)

// XexHeader.arch（多架构支持）
pub const XEX_ARCH_X86_64  = u16(1)       // --target=xuos-x64
pub const XEX_ARCH_ARM64   = u16(2)       // --target=xuos-arm64
pub const XEX_ARCH_RISCV32 = u16(3)       // RV32 嵌入式目标
pub const XEX_ARCH_ARM32   = u16(4)       // ARMv7-M (Cortex-M4) 嵌入式目标
pub const XEX_ARCH_RISCV64 = u16(5)       // RISC-V 64 Sv39 目标

pub const XEX_MAX_SEGS    = 16
pub const XEX_MAX_CAPS    = 16            // 适配 HANDLE_SLOTS = 32，保留运行时动态句柄空间

// XexHeader.flags
pub const XEX_FLAG_PIE         = u32(1)   // 启用 20-bit ASLR 随机基址滑移
pub const XEX_FLAG_WX_STRICT   = u32(2)   // 强制硬件 W^X（加载器拒绝任意 W|X 段）
pub const XEX_FLAG_SIGNED      = u32(4)   // 强制执行逐页 SHA-256 校验
pub const XEX_FLAG_GUI_APP     = u32(8)   // 声明为图形应用（可向合成器请求显示/输入通道）
pub const XEX_FLAG_ASYM_SIGNED = u32(16)  // 启用 RFC 8032 Ed25519 非对称签名尾块（XexSigTrailer）

// 非对称签名尾块常量（"XSIG"，离线签名工具 scripts/xuos_sign.py 生成）
pub const XEX_SIG_MAGIC       = u32(0x47495358) // "XSIG" (little-endian)
pub const XEX_SIG_VERSION     = u16(1)
pub const XEX_SIG_ALG_ED25519 = u16(1)
pub const XEX_SIG_KEY_ROOT_V2 = u16(2)
pub const XEX_SIG_KEY_ROOT_V3 = u16(3)
pub const XEX_SIG_BYTES       = 80

// XexSegment.kind
pub const XEX_SEG_TEXT   = u32(1)         // 只读可执行代码段（R|X）
pub const XEX_SEG_RODATA = u32(2)         // 只读常量段（R + NX/PXN/UXN）
pub const XEX_SEG_DATA   = u32(3)         // 可读写数据与 .bss（R|W + NX）
pub const XEX_SEG_RELRO  = u32(4)         // 重定位期 RW，重定位完成后立即锁定为 R + NX
pub const XEX_SEG_TLS    = u32(5)         // 线程局部存储初始化模板
pub const XEX_SEG_RSRC   = u32(6)         // 内嵌只读资源段（可直接映射为只读 VMO）

// XexSegment.flags
pub const XEX_PERM_R         = u32(1)
pub const XEX_PERM_W         = u32(2)
pub const XEX_PERM_X         = u32(4)
pub const XEX_SEG_COW_SHARED = u32(8)     // 允许同镜像多进程通过 Vmo.clone_cow() 共享物理页

// XexCapRequest.service_id（保留系统服务标识）
pub const XEX_SVC_BOOTSTRAP = u32(1)      // 进程引导与服务发现通道（必授）
pub const XEX_SVC_VFS       = u32(2)      // 文件系统通道
pub const XEX_SVC_DISPLAY   = u32(3)      // 图形合成器 / 共享帧缓冲 VMO
pub const XEX_SVC_INPUT     = u32(4)      // 键盘 / 鼠标事件通道
pub const XEX_SVC_NET       = u32(5)      // 网络协议栈通道
pub const XEX_SVC_AUDIO     = u32(6)      // 音频输出通道

@repr("C")
pub struct XexHeader {
    pub magic           u32     // XEX_MAGIC
    pub version         u16     // XEX_VERSION (1)
    pub arch            u16     // XEX_ARCH_X86_64 (1) 或 XEX_ARCH_ARM64 (2)
    pub abi_class       u32     // 0x03000000 (XU_SYS_CLASS)
    pub flags           u32     // XEX_FLAG_*
    pub entry_rva       u64     // 相对 ASLR load_bias 的 _start 虚拟偏移
    pub stack_pages     u32     // 预映射用户栈页数（0 表示默认 64 页 = 256 KiB）
    pub tls_size        u32     // TLS 总字节数（含 .tdata + .tbss）
    pub tls_align       u32     // TLS 对齐字节数（默认 16）
    pub min_xucore_ver  u32     // 最低 XuCore 内核 ABI 版本（当前为 1）
    pub seg_off         u32     // XexSegment[] 文件偏移
    pub seg_count       u16     // 段数量（1 .. XEX_MAX_SEGS）
    pub cap_count       u16     // 能力声明数量（0 .. XEX_MAX_CAPS）
    pub cap_off         u32     // XexCapRequest[] 文件偏移
    pub reloc_off       u32     // XexReloc[] 文件偏移
    pub reloc_count     u32     // 基址重定位条目数
    pub hash_off        u32     // 逐页 SHA-256 摘要表偏移
    pub hash_page_count u32     // 参与验签的 RX / RO 总页数
    pub page_shift      u8      // 页粒度位移（12 = 4 KiB，预留 14 = 16 KiB）
    pub pad_hdr         [3]u8   // 对齐填充，offset 69..71
    pub sig_off         u32     // offset 72: XexSigTrailer 文件偏移（4 B 对齐，未签名时为 0）
    pub sig_alg         u16     // offset 76: 签名算法（XEX_SIG_ALG_ED25519 = 1）
    pub sig_kid         u16     // offset 78: 根公钥编号（ROOT_V2 = 2 / ROOT_V3 = 3）
    pub reserved        [48]u8  // offset 80..127: 保留置零，补齐至 128 B
}

// 位于 sig_off（紧随段载荷与哈希表之后，4 B 对齐）的 80 字节签名尾块：
// magic="XSIG" (4B), version=1 (2B), alg_id=1 (2B), key_id=2|3 (2B),
// reserved0 (2B), reserved1 (4B), sig[64] (Ed25519)。
// 签名消息（48 B）= "XUOS-XEX-SIG-V1:" || SHA256("XUOS-XEX-ASYM-V1\0" || hdr[0..72 清除 ASYM_SIGNED] || buf[128..hash_end])。
// 运行时内核仅内置公钥（root-v2 / root-v3），私钥种子仅存于宿主机 scripts/xuos_sign.py；
// TRUST_SYSTEM 系统镜像强制要求 XEX_FLAG_ASYM_SIGNED 与有效 Ed25519 验签通过。

@repr("C")
pub struct XexSegment {
    pub kind      u32           // XEX_SEG_*
    pub flags     u32           // XEX_PERM_* | XEX_SEG_COW_SHARED
    pub vaddr_rva u64           // 相对 load_bias 的虚拟偏移（页对齐）
    pub memsz     u64           // 内存占用字节数（memsz >= filesz，超出部分零填充）
    pub file_off  u64           // 文件载荷偏移（页对齐）
    pub filesz    u64           // 文件内实际字节数
    pub align     u64           // 对齐粒度（必须 >= (1 << page_shift) 且为 2 的幂）
}

@repr("C")
pub struct XexCapRequest {
    pub slot_hint  u8           // 期望句柄槽位提示（0 表示由内核自动分配）
    pub obj_kind   u8           // OBJ_VMO=1, OBJ_CHANNEL=2, OBJ_WAITSET=3
    pub req_rights u8           // RIGHT_READ|WRITE|TRANSFER|WAIT|MAP|DUP
    pub required   u8           // 1=策略拒绝时中止启动；0=可选能力（未授权时填 -1）
    pub service_id u32          // XEX_SVC_*
    pub name       [24]u8       // UTF-8 服务名（零填充），如 "xuos.display.fb0"
}

@repr("C")
pub struct XexReloc {
    pub rva    u64              // 需修补的 8 字节目标虚拟偏移
    pub addend i64              // 重定位结果 = load_bias + addend
}

static_assert(sizeof(XexHeader) == 128 && sizeof(XexSegment) == 48 && sizeof(XexCapRequest) == 32 && sizeof(XexReloc) == 16, "XEX ABI size mismatch")
```

### 2.2 静态安全不变量（加载前强制校验）

1. **架构匹配**：x86_64 内核仅接受 `XEX_ARCH_X86_64`，ARM64 内核仅接受 `XEX_ARCH_ARM64`，不匹配立即返回 `KERR_NOT_SUPPORTED`。
2. **严格 W^X**：任意 `XexSegment` 若同时设置 `XEX_PERM_W` 与 `XEX_PERM_X`，直接返回 `KERR_INVALID_ARG` 拒绝加载。
3. **段边界不重叠、不越界**：所有段满足 `file_off + filesz <= total_file_size`、`filesz <= memsz`、虚拟地址范围严格落在 `[USER_PIE_BASE, USER_PIE_LIMIT)` 且段间无虚拟页重叠。
4. **重定位仅写可写页**：`XexReloc.rva` 必须落在 `XEX_SEG_DATA` 或 `XEX_SEG_RELRO` 段内，禁止改写 `XEX_SEG_TEXT` 代码页。
5. **逐页摘要覆盖**：开启 `XEX_FLAG_SIGNED` 时，`hash_page_count` 必须等于所有 `XEX_SEG_TEXT`、`XEX_SEG_RODATA` 与 `XEX_SEG_RELRO`（重定位前）页数之和，每页均使用内核 `cs_sha256` 校验 32 字节摘要。

---

## 3. 虚拟地址空间布局与双架构用户态 ABI

### 3.1 统一虚拟地址空间分区（x64 & ARM64 一致）

| 虚拟地址区间 | 内核常量 | 页表权限 | 用途说明 |
| :--- | :--- | :--- | :--- |
| `0x0000_5555_0000_0000` .. `0x0000_5556_0000_0000` | `USER_PIE_BASE` .. `USER_PIE_LIMIT` | `TEXT` RX；`RODATA`/`RELRO` R+NX；`DATA` RW+NX | `.xex` 镜像映射区，启用 20-bit ASLR 随机滑移 |
| `0x0000_0080_0EE0_0000` | `USER_TLS_VA` | TLS 页 RW+NX；`+0x1000` 启动信息页 R+NX | TLS 基址；紧邻只读页存放 `XexStartInfo` |
| `0x0000_0080_0F00_0000` .. `0x0000_0080_0FF0_0000` | `USER_ELF_STACK_BASE` .. `USER_ELF_STACK_TOP` | RW+NX | 15 MiB 主线程栈；顶部 `stack_pages`（默认 256 KiB）预映射，其余按需缺页 |
| `0x0000_0080_1000_0000` .. `0x0000_0081_0000_0000` | `PROC_DEFAULT_MMAP_BASE` .. `USER_MMAP_LIMIT` | 由 `Vmo` 句柄 `RIGHT_*` 决定 | `XU_SYS_VMAR_MAP` 动态映射区（堆、共享帧缓冲 VMO、IPC 共享内存） |

### 3.2 `xuos-x64` 与 `xuos-arm64` 寄存器与系统调用 ABI 对照

| ABI 要素 | `xuos-x64`（`XEX_ARCH_X86_64 = 1`） | `xuos-arm64`（`XEX_ARCH_ARM64 = 2`） |
| :--- | :--- | :--- |
| **入口 PC** | `RIP = load_bias + entry_rva` | `PC = load_bias + entry_rva` |
| **入口栈指针** | `RSP = USER_ELF_STACK_TOP - 8`（SysV 16n+8） | `SP = USER_ELF_STACK_TOP`（16 字节对齐） |
| **`XexStartInfo*` 传参** | `RDI = USER_TLS_VA + 0x1000` | `X0 = USER_TLS_VA + 0x1000` |
| **TLS 基址寄存器** | `MSR_IA32_FS_BASE = USER_TLS_VA` | `TPIDR_EL0 = USER_TLS_VA` |
| **系统调用指令** | `syscall` | `svc #0` |
| **系统调用号寄存器** | `RAX`（`0x03000000 + nr`） | `X8`（`0x03000000 + nr`） |
| **参数寄存器（a0..a5）** | `RDI, RSI, RDX, R10, R8, R9` | `X0, X1, X2, X3, X4, X5` |
| **返回值寄存器** | `RAX`（负值为 `KernelError`） | `X0`（负值为 `KernelError`） |
| **用户态硬件页保护** | `NX` + `SMEP` + `SMAP` + `PKU` | `UXN`/`PXN` + `PAN` |

### 3.3 `XexStartInfo` 结构定义

```xu
pub const XEX_START_MAGIC = 0x5452415453584558u64 // "XEXSTART" (little-endian)

@repr("C")
pub struct XexStartInfo {
    pub magic            u64        // XEX_START_MAGIC
    pub abi_version      u32        // 1
    pub pid              u32        // XuProcess.pid
    pub load_bias        u64        // ASLR 基址
    pub tls_base         u64        // USER_TLS_VA
    pub bootstrap_chan_h i32        // 预授权引导 XuChannel 句柄（用于接收命令行参数、环境变量及动态服务）
    pub cap_count        u32        // 与 XexCapRequest[] 一一对应的能力数量
    pub cap_handles      [16]i32    // 实际授予的句柄值（策略未授予的可选能力填 -1）
    pub sysinfo_ro_va    u64        // 可选只读共享 XuSysInfo 页（支持 0-syscall 读取 ticks）
}

// 原生用户程序入口签名（x64: info 在 RDI；arm64: info 在 X0）
@export("_start")
@noreturn
pub fn _start(info &XexStartInfo) { ... }
```

---

## 4. 内核加载与生命周期流程

在 `user.xu` 的 `prepare_user_binary_argv` 中增加 `magic == XEX_MAGIC` 分支，交由 `xkernel/xex.xu` 执行：

1. **魔数识别与静态验证**：读取前 4 KiB 验证 `XexHeader`、`arch` 匹配、段表边界、W^X 规则与表偏移，零物理页分配即可拒绝畸形文件。
2. **创建 `XuProcess` 与 RAII 托管**：调用 `proc_spawn(parent_pid, PERSONALITY_XUCORE, ...)` 获取独立 `AddressSpace` 与 `HandleTable`，并用 `OwnedProcess` 守卫托管；后续任一步失败均由 Zero-GC `drop()` 确定性回收全部物理页与句柄，杜绝泄漏。
3. **ASLR 映射与逐页 SHA-256 验签**：生成 20-bit 页对齐 `load_bias`；按段映射物理页并零填充 `.bss`；若启用 `XEX_FLAG_SIGNED`，逐页调用 `cs_sha256` 比对 `PageHashes`。
4. **基址重定位与 RELRO 冻结**：按 `XexReloc[]` 执行 `*(load_bias + rva) = load_bias + addend`；完成后立即对 `XEX_SEG_RELRO` 调用页表降权移除写权限并置 `NX`/`UXN`。
5. **能力表预授权**：按 `XexCapRequest[]` 结合父进程/系统策略执行权限衰减（`RIGHT_*` 只减不增），调用 `proc_grant_handle` 写入子进程 `HandleTable`；创建引导 `XuChannel` 并将子端句柄写入 `XexStartInfo.bootstrap_chan_h`。
6. **进入用户态与退出回收**：初始化主栈与 `USER_TLS_VA`，将 `XexStartInfo` 指针写入入口参数寄存器（x64 `RDI` / ARM64 `X0`）并跳转至 `load_bias + entry_rva`。进程调用 `XU_SYS_EXIT`（`0x03000000`）或发生未处理异常时，自动触发 `HandleTable.drop()` 与 `AddressSpace.drop()` 归还所有内核对象与物理页。

---

## 5. 与 Xu 编译器（`--target=xuos-x64` / `--target=xuos-arm64`）的挂钩设计

为了实现 `xu build --target=xuos-x64` 与 `xu build --target=xuos-arm64` 直接输出原生 `.xex` 可执行文件，在 `xulang-org/xu` 仓库中按以下 5 个挂钩点对接：

| 层次 | `xulang-org/xu` 目标文件 | 具体改动 |
| :--- | :--- | :--- |
| **1. 目标平台定义** | `src/xu/target/target.xu` | 新增 `pub const OS_XUOS = 6`；扩展 `TARGET_OS_NAMES`（新增 `"xuos"`）与 `TARGET_NAMES`（`60 = "xuos-arm64"`、`61 = "xuos-x64"`）；在 `parse_target` 中解析 `xuos-x64` / `xuos-amd64` / `xuos` → `61`、`xuos-arm64` / `xuos-aarch64` → `60`；默认页大小 `4096`，x64 默认芯片 `CHIP_X86_64_GENERIC`（或 `V3`），ARM64 默认 `CHIP_ARM_A76`。 |
| **2. `.xex` 二进制输出器** | `src/xu/obj/xex.xu`（新增） | 对标 `elf.xu` / `macho.xu` / `pe.xu`，实现 `xex_write_executable(code, data, reloc_rvas, caps, xex_arch, entry_off, flags)`：生成 `XexHeader (128 B)`、`XexSegment[]`（`.text` RX、`.rodata` R、`.data` RW）、`XexCapRequest[]`、`XexReloc[]` 及 4 KiB 逐页 SHA-256 摘要表，载荷严格 4 KiB 页对齐。 |
| **3. 编译器驱动接入** | `src/xu/driver/driver.xu` | 将 `tgt_os == target.OS_XUOS && (tgt_arch == ARCH_X64 \|\| tgt_arch == ARCH_ARM64)` 加入 `tgt_ok`；缺省输出文件名设为 `a.xex`；在最终写出分支调用 `obj.xex_write_executable(...)`；允许 `--emit-obj` 与 `-g` 调试符号导出。 |
| **4. 架构启动桩与 Syscall 桩** | `src/xu/codegen/x64_base.xu`<br>`src/xu/codegen/arm64_base.xu` | 新增 `OS_XUOS` 的 `__xu_start` 与 `__xu_syscall` 桩：x64 从 `RDI` 保存 `XexStartInfo*`、经 `syscall` 发起 `0x03000000+` 调用；ARM64 从 `X0` 保存 `XexStartInfo*`、经 `svc #0`（`X8 = 0x03000000+nr`）发起调用；`main` 返回后统一调用 `XU_SYS_EXIT`。 |
| **5. XuCore 运行时适配** | `src/runtime/core/host_xuos.xu`（新增）<br>`src/runtime/core/host.xu`、`sched_os.xu` | 实现 `OS_XUOS` 宿主机接口：堆页申请走 `XU_SYS_VMO_CREATE` + `XU_SYS_VMAR_MAP`，单调时钟走 `XU_SYS_CLOCK_NOW` / `sysinfo_ro_va`，标准输入输出/文件/网络走 `bootstrap_chan_h` + `XU_SYS_CHAN_SEND`/`RECV`，协程多路复用直接绑定 `XU_SYS_WAITSET_POLL`。 |

> **跨仓库契约**：`xu/src/xu/obj/xex.xu` 与 `xuos/xkernel/xex.xu` 必须保持 `XexHeader`（128 B）、`XexSegment`（48 B）、`XexCapRequest`（32 B）、`XexReloc`（16 B）和 `XexStartInfo` 字段布局与 `static_assert` 完全一致。

---

## 6. 桌面应用包规范（`.xapp`）

为保持 XUOS 桌面（Dock、顶部菜单、Spotlight、终端、快捷键）应用启动与生命周期机制完全一致：
- **命令行工具与系统守护进程**：单文件 `.xex` 存放在 `/bin/`（如 `/bin/xucore_native.xex`）。
- **图形桌面应用**：以 `.xapp` 目录包存放在 `/apps/`，统一由桌面启动器通过 `xu_proc_spawn` 唤起，支持按架构放置可执行文件：

```text
/apps/XuBrowser.xapp/
├── manifest.xun         # 应用清单：包名、显示名、版本、入口路径、图标、能力策略声明
├── bin/
│   ├── main-x64.xex     # xu build --target=xuos-x64 产物
│   └── main-arm64.xex   # xu build --target=xuos-arm64 产物（或单架构 main.xex）
└── assets/
    ├── icon.png         # Dock / Spotlight / 窗口标题栏图标
    └── ...              # 应用只读资源（字体、静态素材等）
```

`manifest.xun` 最小字段约定：

```text
id = "org.xulang.xubrowser"
name = "XuBrowser"
version = "0.1.0"
entry_x64 = "bin/main-x64.xex"
entry_arm64 = "bin/main-arm64.xex"
icon = "assets/icon.png"
kind = "gui"
caps = ["xuos.display.fb0", "xuos.input.events", "xuos.net.tcp", "xuos.vfs.ro"]
```

---

## 7. 分阶段落地计划

### 阶段 A：XUOS 内核 `.xex` 加载器闭环（`xuos` 仓库）
1. 新增 `xkernel/xex.xu` 实现 `.xex` 解析、W^X/RELRO/逐页 SHA-256 校验、能力表预授权与 `XexStartInfo` 构造，并在 `user.xu` 接入 `XEX_MAGIC` 分发。
2. 新增 `scripts/mkxex.py`，将 `userprog/xucore_native.xu` 编译产出的静态 PIE ELF64 封装转换为 `/bin/xucore_native.xex` 作为过渡验证。
3. 在 `Makefile` 与 `scripts/verify_qemu.py` 中增加 `xextest` 回归检查，验证 `.xex` 加载、能力拒绝、逐页篡改拦截与零物理页帧泄漏。

### 阶段 B：Xu 编译器接入 `--target=xuos-x64` 与 `--target=xuos-arm64`（`xu` 仓库）
1. 在 `xu/src/xu/target/target.xu` 新增 `OS_XUOS = 6` 及目标码 `60`（`xuos-arm64`）、`61`（`xuos-x64`）。
2. 新增 `xu/src/xu/obj/xex.xu` 输出器并在 `driver.xu`、`codegen/x64_base.xu`、`codegen/arm64_base.xu` 接入 `OS_XUOS` 启动桩与原生 Syscall ABI。
3. 新增 `xu/src/runtime/core/host_xuos.xu`，用 `xu build --target=xuos-x64` 直接编译生成 `/bin/xucore_native.xex` 替代 `mkxex.py`，并验证 `xu build --target=xuos-arm64` 生成合法 ARM64 `.xex`。

### 阶段 C：桌面与浏览器原生化（`xuos` 仓库）
1. 将 `userprog/desktop`（XUOS Studio）与 `userprog/browser`（XuBrowser）切换为 `--target=xuos-x64` 原生 `.xapp` 构建。
2. 淘汰 `/dev/cmd` 字符串胶水与 `VFD_10..27` 硬编码，全面切至 `XuChannel` + 共享 `Vmo` 合成架构。
