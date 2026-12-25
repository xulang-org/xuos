# XUOS Native Executable Specification (`.xex` and `.xapp`)

> **Scope Statement**: This specification defines **`.xex` (XuCore Executable)**—the first-class native executable format for XUOS's **XuCore** kernel—the upper desktop application bundle format **`.xapp`**, and the end-to-end toolchain integration with the Xu compiler targets **`--target=xuos-x64`** and **`--target=xuos-arm64`**. Unlike ELF64, Mach-O 64, and PE32+ hosted under `bridge/linux`, `bridge/macos`, and `bridge/windows`, `.xex` is designed directly around XuCore primitives (Zero-GC RAII `Vmo`/`AddressSpace`, capability `HandleTable`, `XuChannel` + `WaitSet` CSP IPC, and `0x03000000+` native syscalls), eliminating POSIX stack marshaling and `/dev/cmd` string glue.

---

## 1. Design Goals & Kernel Alignment

| Design Dimension | Foreign Bridge Formats (ELF / Mach-O / PE) | XuCore Native `.xex` / `.xapp` | Corresponding XuCore / Compiler Modules |
| :--- | :--- | :--- | :--- |
| **Compiler Target** | Borrows `--target=linux-x64` / `macos-x64` / `windows-x64` | Native `--target=xuos-x64` (`code=61`) & `--target=xuos-arm64` (`code=60`), `OS_XUOS = 6` | `xu/src/xu/target/target.xu`, `xu/src/xu/obj/xex.xu` |
| **Process Personality** | Guessed via magic bytes and routed through compat layers (`PERSONALITY_LINUX/MACOS/WINDOWS`) | Explicitly declares `PERSONALITY_XUCORE (0)` and `XU_SYS_CLASS (0x03000000)` | `xkernel/process.xu`, `xkernel/syscall.xu` |
| **Memory & Segments** | Legacy segment mapping lacking cross-process zero-copy sharing semantics | 4 KiB page-aligned `XexSegment` mapped onto `Vmo` / `AddressSpace` with hardware-enforced `W^X` and `RELRO` | `xkernel/owned.xu`, `vmm.xu` |
| **Permissions & Devices** | Relies on global POSIX paths or hardcoded `VFD_10..27` | Built-in declarative `XexCapRequest[]` injected with least privilege into `HandleTable` at load time | `xkernel/handle.xu` |
| **Code Integrity** | Unsigned or relies on Apple `CS_SuperBlob` XML plists | Built-in 4 KiB per-page SHA-256 digest table reusing the kernel `cs_sha256` engine | `codesign.xu` |
| **Startup Argument ABI** | Pushes `argc`/`argv`/`envp`/`auxv` on the POSIX stack | Passes read-only `XexStartInfo*` in `RDI` (x64) / `X0` (ARM64) plus bootstrap `XuChannel` for args & services | `user.xu`, `xkernel/channel.xu` |
| **Desktop Launch Consistency** | Mixes in-process window slots with `/dev/cmd` string triggers | Launches uniformly via `/apps/<Name>.xapp` + `xu_proc_spawn` across Dock, Menu, Spotlight, and Terminal | `docs/XU_KERNEL_ARCHITECTURE.en.md` |

---

## 2. `.xex` On-Disk Binary Layout

`.xex` is a little-endian single-file native executable image with fixed 8-byte struct alignment and strictly page-aligned segment payloads (`1 << page_shift`, defaulting to `page_shift = 12`, i.e., 4 KiB on both x64 and ARM64):

```text
+---------------------------------------------------------------+ offset 0x0000
| XexHeader (128 B)                                             |
|   magic = "XEX\0" (0x00584558), version, arch (x64/arm64),    |
|   abi_class, flags, entry_rva, stack_pages, tls_size, offsets |
+---------------------------------------------------------------+ seg_off (8 B aligned)
| XexSegment[seg_count] (48 B each, up to 8 entries)            |
+---------------------------------------------------------------+ cap_off (8 B aligned)
| XexCapRequest[cap_count] (32 B each, up to 16 entries)        |
+---------------------------------------------------------------+ reloc_off (8 B aligned)
| XexReloc[reloc_count] (16 B each, BASE_RELATIVE only)         |
+---------------------------------------------------------------+ hash_off (32 B aligned)
| PageHashes[hash_page_count] (32 B SHA-256 digest per page)    |
+---------------------------------------------------------------+ 4096 B page-aligned
| Segment Payloads (.text / .rodata / .relro / .data / .tls ...) |
+---------------------------------------------------------------+ EOF
```

### 2.1 Core Data Structures (Xu `@repr("C")` Definitions)

The definitions below serve as the single source of truth shared between `xuos/xkernel/xex.xu` (loader) and `xu/src/xu/obj/xex.xu` (compiler emitter):

```xu
@xuos/xkernel
$freestanding

pub const XEX_MAGIC       = 0x00584558u32 // "XEX\0" (little-endian)
pub const XEX_VERSION     = u16(1)

// XexHeader.arch (multi-architecture support)
pub const XEX_ARCH_X86_64  = u16(1)       // --target=xuos-x64
pub const XEX_ARCH_ARM64   = u16(2)       // --target=xuos-arm64
pub const XEX_ARCH_RISCV32 = u16(3)       // RV32 embedded target
pub const XEX_ARCH_ARM32   = u16(4)       // ARMv7-M (Cortex-M4) embedded target
pub const XEX_ARCH_RISCV64 = u16(5)       // RISC-V 64 Sv39 target

pub const XEX_MAX_SEGS    = 16
pub const XEX_MAX_CAPS    = 16            // Fits HANDLE_SLOTS = 32, leaving room for runtime handles

// XexHeader.flags
pub const XEX_FLAG_PIE         = u32(1)   // Enable 20-bit ASLR random base slide
pub const XEX_FLAG_WX_STRICT   = u32(2)   // Enforce hardware W^X (reject any W|X segment)
pub const XEX_FLAG_SIGNED      = u32(4)   // Enforce per-page SHA-256 verification
pub const XEX_FLAG_GUI_APP     = u32(8)   // Mark as GUI app (eligible for compositor display/input channels)
pub const XEX_FLAG_ASYM_SIGNED = u32(16)  // Enable RFC 8032 Ed25519 asymmetric signature trailer (XexSigTrailer)

// Asymmetric signature trailer constants ("XSIG", produced offline by scripts/xuos_sign.py)
pub const XEX_SIG_MAGIC       = u32(0x47495358) // "XSIG" (little-endian)
pub const XEX_SIG_VERSION     = u16(1)
pub const XEX_SIG_ALG_ED25519 = u16(1)
pub const XEX_SIG_KEY_ROOT_V2 = u16(2)
pub const XEX_SIG_KEY_ROOT_V3 = u16(3)
pub const XEX_SIG_BYTES       = 80

// XexSegment.kind
pub const XEX_SEG_TEXT   = u32(1)         // Read-only executable code segment (R|X)
pub const XEX_SEG_RODATA = u32(2)         // Read-only constants segment (R + NX/PXN/UXN)
pub const XEX_SEG_DATA   = u32(3)         // Read-write data and .bss (R|W + NX)
pub const XEX_SEG_RELRO  = u32(4)         // RW during relocation, then immediately locked to R + NX
pub const XEX_SEG_TLS    = u32(5)         // Thread-local storage initialization template
pub const XEX_SEG_RSRC   = u32(6)         // Embedded read-only resource segment (mappable as RO VMO)

// XexSegment.flags
pub const XEX_PERM_R         = u32(1)
pub const XEX_PERM_W         = u32(2)
pub const XEX_PERM_X         = u32(4)
pub const XEX_SEG_COW_SHARED = u32(8)     // Allow multi-process physical page sharing via Vmo.clone_cow()

// XexCapRequest.service_id (reserved system service identifiers)
pub const XEX_SVC_BOOTSTRAP = u32(1)      // Process bootstrap & service discovery channel (always granted)
pub const XEX_SVC_VFS       = u32(2)      // Filesystem service channel
pub const XEX_SVC_DISPLAY   = u32(3)      // Compositor / shared framebuffer VMO
pub const XEX_SVC_INPUT     = u32(4)      // Keyboard / mouse event channel
pub const XEX_SVC_NET       = u32(5)      // Network stack channel
pub const XEX_SVC_AUDIO     = u32(6)      // Audio output channel

@repr("C")
pub struct XexHeader {
    pub magic           u32     // XEX_MAGIC
    pub version         u16     // XEX_VERSION (1)
    pub arch            u16     // XEX_ARCH_X86_64 (1) or XEX_ARCH_ARM64 (2)
    pub abi_class       u32     // 0x03000000 (XU_SYS_CLASS)
    pub flags           u32     // XEX_FLAG_*
    pub entry_rva       u64     // Virtual offset of _start relative to ASLR load_bias
    pub stack_pages     u32     // Pre-mapped user stack pages (0 = default 64 pages = 256 KiB)
    pub tls_size        u32     // Total TLS bytes (.tdata + .tbss)
    pub tls_align       u32     // TLS alignment in bytes (default 16)
    pub min_xucore_ver  u32     // Minimum XuCore kernel ABI version (currently 1)
    pub seg_off         u32     // File offset of XexSegment[]
    pub seg_count       u16     // Segment count (1 .. XEX_MAX_SEGS)
    pub cap_count       u16     // Capability request count (0 .. XEX_MAX_CAPS)
    pub cap_off         u32     // File offset of XexCapRequest[]
    pub reloc_off       u32     // File offset of XexReloc[]
    pub reloc_count     u32     // Number of base relocation entries
    pub hash_off        u32     // File offset of per-page SHA-256 digest table
    pub hash_page_count u32     // Total verified RX / RO page count
    pub page_shift      u8      // Page granularity shift (12 = 4 KiB; 14 = 16 KiB reserved)
    pub pad_hdr         [3]u8   // Alignment padding, offsets 69..71
    pub sig_off         u32     // offset 72: XexSigTrailer file offset (4-byte aligned; 0 when unsigned)
    pub sig_alg         u16     // offset 76: signature algorithm (XEX_SIG_ALG_ED25519 = 1)
    pub sig_kid         u16     // offset 78: root public key ID (ROOT_V2 = 2 / ROOT_V3 = 3)
    pub reserved        [48]u8  // offsets 80..127: zero-padded to 128 B
}

// 80-byte XexSigTrailer located at sig_off (4-byte aligned after segment payloads & page hashes):
// magic="XSIG" (4B), version=1 (2B), alg_id=1 (2B), key_id=2|3 (2B),
// reserved0 (2B), reserved1 (4B), sig[64] (Ed25519).
// Signed message (48 B) = "XUOS-XEX-SIG-V1:" || SHA256("XUOS-XEX-ASYM-V1\0" || hdr[0..72 with ASYM_SIGNED cleared] || buf[128..hash_end]).
// Runtime kernels embed public keys only (root-v2 / root-v3); private seeds live solely on the
// host under scripts/xuos_sign.py. TRUST_SYSTEM binaries require XEX_FLAG_ASYM_SIGNED + valid Ed25519.

@repr("C")
pub struct XexSegment {
    pub kind      u32           // XEX_SEG_*
    pub flags     u32           // XEX_PERM_* | XEX_SEG_COW_SHARED
    pub vaddr_rva u64           // Virtual offset relative to load_bias (page-aligned)
    pub memsz     u64           // Memory footprint in bytes (memsz >= filesz, tail zero-filled)
    pub file_off  u64           // File payload offset (page-aligned)
    pub filesz    u64           // Actual payload bytes in file
    pub align     u64           // Alignment (must be >= (1 << page_shift) and a power of 2)
}

@repr("C")
pub struct XexCapRequest {
    pub slot_hint  u8           // Preferred handle slot hint (0 = kernel auto-assign)
    pub obj_kind   u8           // OBJ_VMO=1, OBJ_CHANNEL=2, OBJ_WAITSET=3
    pub req_rights u8           // RIGHT_READ|WRITE|TRANSFER|WAIT|MAP|DUP
    pub required   u8           // 1=abort launch if denied by policy; 0=optional (-1 if ungranted)
    pub service_id u32          // XEX_SVC_*
    pub name       [24]u8       // UTF-8 service name (zero-padded), e.g., "xuos.display.fb0"
}

@repr("C")
pub struct XexReloc {
    pub rva    u64              // Virtual offset of 8-byte target slot to patch
    pub addend i64              // Patched value = load_bias + addend
}

static_assert(sizeof(XexHeader) == 128 && sizeof(XexSegment) == 48 && sizeof(XexCapRequest) == 32 && sizeof(XexReloc) == 16, "XEX ABI size mismatch")
```

### 2.2 Static Security Invariants (Verified Before Mapping)

1. **Architecture Match**: The x86_64 kernel accepts only `XEX_ARCH_X86_64`, and the ARM64 kernel accepts only `XEX_ARCH_ARM64`; mismatches immediately return `KERR_NOT_SUPPORTED`.
2. **Strict W^X**: Any `XexSegment` specifying both `XEX_PERM_W` and `XEX_PERM_X` is immediately rejected with `KERR_INVALID_ARG`.
3. **Non-Overlapping & In-Bounds Segments**: Every segment must satisfy `file_off + filesz <= total_file_size`, `filesz <= memsz`, virtual address range strictly inside `[USER_PIE_BASE, USER_PIE_LIMIT)`, and zero virtual page overlap across segments.
4. **Relocations Restricted to Writable Pages**: Every `XexReloc.rva` must fall inside an `XEX_SEG_DATA` or `XEX_SEG_RELRO` segment; patching `XEX_SEG_TEXT` code pages is forbidden.
5. **Complete Per-Page Digest Coverage**: When `XEX_FLAG_SIGNED` is set, `hash_page_count` must equal the sum of pages across all `XEX_SEG_TEXT`, `XEX_SEG_RODATA`, and pre-relocation `XEX_SEG_RELRO` segments, and every page is checked against its 32-byte digest via `cs_sha256`.

---

## 3. Virtual Address Space Layout & Dual-Arch User ABI

### 3.1 Unified Virtual Address Partition (Identical Across x64 & ARM64)

| Virtual Address Range | Kernel Constant | Page Permissions | Purpose |
| :--- | :--- | :--- | :--- |
| `0x0000_5555_0000_0000` .. `0x0000_5556_0000_0000` | `USER_PIE_BASE` .. `USER_PIE_LIMIT` | `TEXT` RX; `RODATA`/`RELRO` R+NX; `DATA` RW+NX | `.xex` image mapping region with 20-bit ASLR slide |
| `0x0000_0080_0EE0_0000` | `USER_TLS_VA` | TLS page RW+NX; `+0x1000` startup info page R+NX | TLS base; immediately followed by read-only `XexStartInfo` page |
| `0x0000_0080_0F00_0000` .. `0x0000_0080_0FF0_0000` | `USER_ELF_STACK_BASE` .. `USER_ELF_STACK_TOP` | RW+NX | 15 MiB main thread stack; top `stack_pages` (default 256 KiB) pre-mapped, remainder demand-paged |
| `0x0000_0080_1000_0000` .. `0x0000_0081_0000_0000` | `PROC_DEFAULT_MMAP_BASE` .. `USER_MMAP_LIMIT` | Derived from `Vmo` handle `RIGHT_*` | `XU_SYS_VMAR_MAP` dynamic mapping arena (heap, shared framebuffer VMO, IPC shared memory) |

### 3.2 `xuos-x64` vs `xuos-arm64` Register & Syscall ABI

| ABI Element | `xuos-x64` (`XEX_ARCH_X86_64 = 1`) | `xuos-arm64` (`XEX_ARCH_ARM64 = 2`) |
| :--- | :--- | :--- |
| **Entry PC** | `RIP = load_bias + entry_rva` | `PC = load_bias + entry_rva` |
| **Entry Stack Pointer** | `RSP = USER_ELF_STACK_TOP - 8` (SysV 16n+8) | `SP = USER_ELF_STACK_TOP` (16-byte aligned) |
| **`XexStartInfo*` Arg** | `RDI = USER_TLS_VA + 0x1000` | `X0 = USER_TLS_VA + 0x1000` |
| **TLS Base Register** | `MSR_IA32_FS_BASE = USER_TLS_VA` | `TPIDR_EL0 = USER_TLS_VA` |
| **Syscall Instruction** | `syscall` | `svc #0` |
| **Syscall Number Register** | `RAX` (`0x03000000 + nr`) | `X8` (`0x03000000 + nr`) |
| **Arg Registers (`a0..a5`)** | `RDI, RSI, RDX, R10, R8, R9` | `X0, X1, X2, X3, X4, X5` |
| **Return Register** | `RAX` (negative = `KernelError`) | `X0` (negative = `KernelError`) |
| **User HW Page Hardening** | `NX` + `SMEP` + `SMAP` + `PKU` | `UXN`/`PXN` + `PAN` |

### 3.3 `XexStartInfo` Structure Definition

```xu
pub const XEX_START_MAGIC = 0x5452415453584558u64 // "XEXSTART" (little-endian)

@repr("C")
pub struct XexStartInfo {
    pub magic            u64        // XEX_START_MAGIC
    pub abi_version      u32        // 1
    pub pid              u32        // XuProcess.pid
    pub load_bias        u64        // ASLR base address
    pub tls_base         u64        // USER_TLS_VA
    pub bootstrap_chan_h i32        // Pre-granted bootstrap XuChannel handle (argv, envp & dynamic services)
    pub cap_count        u32        // Capability count matching XexCapRequest[]
    pub cap_handles      [16]i32    // Granted handle values (-1 for optional caps denied by policy)
    pub sysinfo_ro_va    u64        // Optional read-only shared XuSysInfo page (0-syscall ticks read)
}

// Native user entry signature (x64: info in RDI; arm64: info in X0)
@export("_start")
@noreturn
pub fn _start(info &XexStartInfo) { ... }
```

---

## 4. Kernel Loading & Lifecycle Flow

A `magic == XEX_MAGIC` branch in `user.xu`'s `prepare_user_binary_argv` dispatches to `xkernel/xex.xu`:

1. **Magic Recognition & Static Validation**: Reads the initial 4 KiB to validate `XexHeader`, `arch` match, segment bounds, W^X rules, and table offsets—rejecting malformed files before allocating a single physical frame.
2. **`XuProcess` Creation & RAII Ownership**: Calls `proc_spawn(parent_pid, PERSONALITY_XUCORE, ...)` to allocate an isolated `AddressSpace` and `HandleTable` wrapped in an `OwnedProcess` guard; any failure along the path deterministically reclaims all frames and handles via Zero-GC `drop()`, preventing leaks.
3. **ASLR Mapping & Per-Page SHA-256 Verification**: Generates a 20-bit page-aligned `load_bias`, maps physical pages per segment while zero-filling `.bss`, and—when `XEX_FLAG_SIGNED` is set—verifies each page against `PageHashes` using `cs_sha256`.
4. **Base Relocation & RELRO Freeze**: Applies `*(load_bias + rva) = load_bias + addend` across `XexReloc[]`, then immediately downgrades `XEX_SEG_RELRO` page table entries to read-only + `NX`/`UXN`.
5. **Capability Pre-Granting**: Evaluates `XexCapRequest[]` against parent/system policy with monotonic attenuation (`RIGHT_*` can only shrink), populates the child's `HandleTable` via `proc_grant_handle`, creates the bootstrap `XuChannel`, and writes the child endpoint handle into `XexStartInfo.bootstrap_chan_h`.
6. **User-Mode Entry & Exit Reclamation**: Initializes the primary stack and `USER_TLS_VA`, passes `XexStartInfo*` in the entry argument register (x64 `RDI` / ARM64 `X0`), and transfers control to `load_bias + entry_rva`. Upon `XU_SYS_EXIT` (`0x03000000`) or an unhandled fault, `HandleTable.drop()` and `AddressSpace.drop()` automatically reclaim every kernel object and physical frame.

---

## 5. Xu Compiler Integration (`--target=xuos-x64` / `--target=xuos-arm64`)

To emit native `.xex` executables directly from `xu build --target=xuos-x64` and `xu build --target=xuos-arm64`, the `xulang-org/xu` repository integrates at 5 hook points:

| Layer | `xulang-org/xu` Target File | Concrete Changes |
| :--- | :--- | :--- |
| **1. Target Definition** | `src/xu/target/target.xu` | Add `pub const OS_XUOS = 6`; extend `TARGET_OS_NAMES` (`"xuos"`) and `TARGET_NAMES` (`60 = "xuos-arm64"`, `61 = "xuos-x64"`); parse `xuos-x64` / `xuos-amd64` / `xuos` -> `61` and `xuos-arm64` / `xuos-aarch64` -> `60` in `parse_target`; default page size `4096`, x64 chip `CHIP_X86_64_GENERIC` (or `V3`), ARM64 chip `CHIP_ARM_A76`. |
| **2. `.xex` Binary Emitter** | `src/xu/obj/xex.xu` (new) | Analogous to `elf.xu` / `macho.xu` / `pe.xu`, implement `xex_write_executable(code, data, reloc_rvas, caps, xex_arch, entry_off, flags)` to emit `XexHeader (128 B)`, `XexSegment[]` (`.text` RX, `.rodata` R, `.data` RW), `XexCapRequest[]`, `XexReloc[]`, and 4 KiB per-page SHA-256 hashes with strictly 4 KiB page-aligned payloads. |
| **3. Compiler Driver** | `src/xu/driver/driver.xu` | Add `tgt_os == target.OS_XUOS && (tgt_arch == ARCH_X64 \|\| tgt_arch == ARCH_ARM64)` to `tgt_ok`; set default output filename to `a.xex`; invoke `obj.xex_write_executable(...)` in the final emission branch; allow `--emit-obj` and `-g` debug symbol emission. |
| **4. Arch Startup & Syscall Stubs** | `src/xu/codegen/x64_base.xu`<br>`src/xu/codegen/arm64_base.xu` | Add `OS_XUOS` `__xu_start` and `__xu_syscall` stubs: x64 saves `XexStartInfo*` from `RDI` and issues `0x03000000+` calls via `syscall`; ARM64 saves `XexStartInfo*` from `X0` and issues calls via `svc #0` (`X8 = 0x03000000+nr`); call `XU_SYS_EXIT` when `main` returns. |
| **5. XuCore Runtime Adapter** | `src/runtime/core/host_xuos.xu` (new)<br>`src/runtime/core/host.xu`, `sched_os.xu` | Implement the `OS_XUOS` host backend: heap allocation via `XU_SYS_VMO_CREATE` + `XU_SYS_VMAR_MAP`, monotonic clock via `XU_SYS_CLOCK_NOW` / `sysinfo_ro_va`, stdio/file/net via `bootstrap_chan_h` + `XU_SYS_CHAN_SEND`/`RECV`, and coroutine multiplexing directly bound to `XU_SYS_WAITSET_POLL`. |

> **Cross-Repository Contract**: `xu/src/xu/obj/xex.xu` and `xuos/xkernel/xex.xu` must keep identical field layouts and `static_assert` invariants for `XexHeader` (128 B), `XexSegment` (48 B), `XexCapRequest` (32 B), `XexReloc` (16 B), and `XexStartInfo`.

---

## 6. Desktop Application Bundle Specification (`.xapp`)

To keep application launch and lifecycle semantics uniform across the entire XUOS desktop (Dock, Top Menu Bar, Spotlight, Terminal, and Shortcuts):
- **CLI Tools & System Daemons**: Single-file `.xex` binaries stored under `/bin/` (e.g., `/bin/xucore_native.xex`).
- **GUI Desktop Applications**: Packaged as `.xapp` directories under `/apps/`, launched uniformly by the desktop launcher via `xu_proc_spawn`, supporting per-architecture executables:

```text
/apps/XuBrowser.xapp/
├── manifest.xun         # App manifest: bundle id, display name, version, entry paths, icon, capability policy
├── bin/
│   ├── main-x64.xex     # Output of `xu build --target=xuos-x64`
│   └── main-arm64.xex   # Output of `xu build --target=xuos-arm64` (or single-arch main.xex)
└── assets/
    ├── icon.png         # Dock / Spotlight / window title-bar icon
    └── ...              # Read-only app assets (fonts, static media, etc.)
```

Minimum `manifest.xun` field contract:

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

## 7. Phased Implementation Plan

### Phase A: XUOS Kernel `.xex` Loader Loop (`xuos` repo)
1. Add `xkernel/xex.xu` implementing `.xex` parsing, W^X/RELRO/per-page SHA-256 verification, capability pre-granting, and `XexStartInfo` construction, and wire `XEX_MAGIC` dispatch in `user.xu`.
2. Add `scripts/mkxex.py` to wrap static-PIE ELF64 output from `userprog/xucore_native.xu` into `/bin/xucore_native.xex` for transitional verification.
3. Add `xextest` regression checks in `Makefile` and `scripts/verify_qemu.py` verifying `.xex` loading, capability denial, per-page tamper rejection, and zero physical frame leaks.

### Phase B: Xu Compiler Support for `--target=xuos-x64` & `--target=xuos-arm64` (`xu` repo)
1. Add `OS_XUOS = 6` and target codes `60` (`xuos-arm64`) and `61` (`xuos-x64`) in `xu/src/xu/target/target.xu`.
2. Add the `xu/src/xu/obj/xex.xu` emitter and wire `OS_XUOS` startup stubs and native syscall ABI into `driver.xu`, `codegen/x64_base.xu`, and `codegen/arm64_base.xu`.
3. Add `xu/src/runtime/core/host_xuos.xu`, compile `/bin/xucore_native.xex` directly via `xu build --target=xuos-x64` to replace `mkxex.py`, and verify `xu build --target=xuos-arm64` emits valid ARM64 `.xex` binaries.

### Phase C: Native Desktop & Browser (`xuos` repo)
1. Switch `userprog/desktop` (XUOS Studio) and `userprog/browser` (XuBrowser) to native `--target=xuos-x64` `.xapp` builds.
2. Retire `/dev/cmd` string glue and hardcoded `VFD_10..27`, migrating completely to `XuChannel` + shared `Vmo` compositing.
