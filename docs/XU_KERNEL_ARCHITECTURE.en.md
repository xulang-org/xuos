# XUOS Native Kernel Architecture (XuCore) & Cross-Platform Functional Bridges

> **Scope Statement**: XUOS is not "XNU/Darwin or Linux rewritten in Xu"—it is the **XuCore** kernel with an independent architecture and native ABI, turning Xu's core strengths (Zero-GC compile-time ownership, native CSP coroutines & typed channels, symbolic error flows, and strictly isolated `unsafe` boundaries) directly into OS kernel mechanisms; Linux, macOS, and Windows application support are demoted uniformly to thin **Functional Bridges**.
>
> **Implementation Status (v0.64.0, P1–P7 Architectural Overhaul Complete)**: Section 1's table records the historical baseline diagnosis prior to P1 refactoring. All P1–P7 phases have since landed in code: `unsafe` boundaries are consolidated into HAL/MM/Syscall substrates, native `XU_SYS_*` error codes are normalized to `KERR_*`, syscalls dispatch per-process Personality via `proc/personality.xu`, each process carries a dynamic `ProcContext` (dedicated 8-page kernel stack) and real PID/PPID, cross-arch abstractions are unified across `xkernel/task.xu` + `xkernel/vnode.xu` + `hal/arch.xu`, userspace packages `#xuos/sys` and `#xuos/xdf` are deduplicated, and a single version gate is driven by root `xu.xun`.

---

## 1. Historical Baseline Diagnosis: Why Legacy XUOS Underutilized Xu

| Problem Area | Legacy Baseline State | Root Cause |
| :--- | :--- | :--- |
| **Kernel Identity Mismatch** | `KERNEL_DARWIN_SRCS` comprised 11 core files, and `mach.xu` declared `XNU-Hybrid-24.0.0`; the native desktop and browser had to compile with `--target=linux-x64` / `macos-x64` to run | Borrowed Darwin/Linux abstractions as the kernel skeleton instead of defining XUOS's own kernel object model and native ABI |
| **"Writing C in Xu Syntax"** | Global static arrays, `*raw T` pointer arithmetic, hundreds of `unsafe` blocks, manual `pmm_free_frame` pairing, and magic error codes like `0xFFFFFFFFFFFFFFF2u64` | Used Xu merely as syntactic sugar over C without enabling ownership RAII, safe borrows, or `>>`/`>>>` error flows |
| **Fragmented Process & IPC** | `user.xu` ran nested child programs synchronously via single-slot `CpuLocal` + `saved_cl`/`saved_ufd_table`; desktop and kernel communicated over `/dev/cmd` strings and `/proc/app_out`; Mach Port, Pipe, kqueue, and GCD all coexisted | Lacked unified native `Process`/`Task`/`Handle`/`Channel` core abstractions |

The good news: the underlying **PMM, 4-level VMM (with CoW/W^X/SMEP/SMAP/PKU), SMP, IDT, VirtIO/NVMe/AHCI/xHCI/Net drivers**, and 60-subsystem QEMU hardware verification base were already operational and could be preserved cleanly as the **HAL (Hardware Abstraction Layer)** without starting over.

---

## 2. XuCore Native Kernel: Turning Xu's 5 Strengths into Kernel Primitives

### 2.1 Zero-GC Compile-Time Ownership -> Physical Pages & Kernel Object RAII
- Wrap raw `u64` physical addresses from `pmm.xu` / `vmm.xu` into owned value types:
  - `OwnedFrame`: owns a single 4 KiB physical page frame (with refcount semantics); deterministically returns the frame to PMM via `drop()` on scope exit or early error return, eliminating leak-on-error paths.
  - `Vmo` (Virtual Memory Object): manages a set of physical frames with zero-copy CoW cloning, cross-process channel transfer, and shared framebuffer mapping.
  - `AddressSpace`: wraps user-mode 4-level page tables (PML4) and automatically reclaims all user page tables and frames upon destruction.
  - `Handle` (Capability): kernel object handle carrying rights bits (`READ | WRITE | TRANSFER | WAIT | MAP`); `HandleTable` deterministically drops all references on process exit.

### 2.2 Native CSP Concurrency (`xu` + `chan`) -> Kernel `Channel` & `Task`
- **Unified IPC Primitive `XuChannel`**: bidirectional/unidirectional strongly typed message channel supporting:
  - Zero-allocation inline transfer for small messages (`<= 256 B`);
  - **Zero-Copy `Handle` and `Vmo` Ownership Transfer**, directly covering bulk data, framebuffers, network packets, and graphics compositing;
  - Native blocking/wakeup and `WaitSet` multiplexing (matching Xu's `select` semantics).
- **Unified Scheduling Model `XuTask`**:
  - Replaces `sched.xu`'s 16-slot polling and `user.xu`'s single-slot synchronous `enter_ring3`;
  - Kernel tasks and Ring 3 user threads share one preemptive SMP scheduler (supporting priority/QoS hints + Channel wait-queue wakeups), completely eliminating `saved_cl` / `saved_ufd_table` nesting backups.
- **Eliminating `/dev/cmd` String Glue**: The desktop compositor, browser, terminal, filesystem service, and network service all communicate over standard `XuChannel` + shared `Vmo`.

### 2.3 Symbolic Error Flows (`>>` / `>>>`) -> Unified `KernelError`
- Defines a single strongly typed error enum `KernelError`:
  `Ok | NoMem | InvalidArg | BadHandle | AccessDenied | NotFound | AlreadyExists | WouldBlock | PeerClosed | BadAddress | IoError | NotSupported`.
- Functions inside `xkernel/` fail via `>> KernelError.xxx` and callers propagate or handle via `>>>`; **only at `bridge/*` boundaries** are errors translated into Linux `-errno`, Darwin `errno`/`kern_return_t`, or Windows `NTSTATUS`.

### 2.4 Safe Borrows (`&T` / `$&T`) -> `unsafe` Confined Strictly to `hal/`
- **Hard Boundary Rule**:
  - `hal/` (boot, IDT/GDT/TSS, SMP, low-level PMM/VMM page tables, MMIO drivers, `copy_from_user`/`copy_to_user`, context switch): permits `unsafe` and `*raw T`.
  - `xkernel/` (object management, scheduling, Channel, Vmo, VFS, network stack) and `bridge/`: **zero `unsafe` by default**, operating through safe slices, borrowed references, and owned handles.

### 2.5 Native ABI (`--target=xuos-x64`) & Minimal Native Syscall Set
Native syscalls use the `syscall` instruction (`RAX` carries the call number, with the upper bits denoting namespace: `0x0000_xxxx` for XuCore native, while `bridge/*` routes automatically by process Personality without mixing magic prefixes).

| Category | Native Syscalls (Draft, ~22 calls) | Purpose |
| :--- | :--- | :--- |
| **Process & Task** | `xu_proc_spawn`, `xu_proc_exit`, `xu_task_spawn`, `xu_task_yield`, `xu_task_exit`, `xu_task_sleep` | True multi-process and multi-thread/coroutine execution |
| **Handles & Capabilities** | `xu_handle_dup`, `xu_handle_close`, `xu_handle_rights` | Least-privilege capability transfer and revocation |
| **Channels & Waiting** | `xu_chan_create`, `xu_chan_send`, `xu_chan_recv`, `xu_waitset_create`, `xu_waitset_ctl`, `xu_waitset_wait` | Native CSP communication and `select` multiplexing (including `Handle`/`Vmo` transfer) |
| **Memory & Mapping** | `xu_vmo_create`, `xu_vmo_clone_cow`, `xu_vmar_map`, `xu_vmar_unmap`, `xu_vmar_protect` | Unified replacement for `mmap`/`munmap`/`mprotect`/OOL CoW/shared framebuffers |
| **Clock & System** | `xu_clock_now`, `xu_entropy`, `xu_sys_info` | High-res monotonic/wall clock, hardware entropy, read-only system status |

> **Key Design**: Filesystems (XuFS/9P/FAT32/ext2), networking (TCP/UDP/DNS), and graphics/display (Display/Input) all appear in XuCore as **openable/bindable `Handle`s backed by `XuChannel` + shared `Vmo`**, avoiding per-device syscall proliferation and hardcoded `VFD_10..27`.

---

## 3. Linux / macOS / Windows App Adaptation: Pure Functional Bridges

All three external ecosystems **do not participate in core kernel design** and attach atop XuCore uniformly as pluggable **Personality Bridges**, each doing only two things:
1. **Executable Loader**: parses the binary format, configures target TLS/stack/register conventions, and binds the corresponding Personality;
2. **Functional Translator**: maps target-OS syscalls or system DLL calls directly onto XuCore native object calls and error translations.

| Dimension | `bridge/linux` (Linux x86_64) | `bridge/macos` (macOS x86_64) | `bridge/windows` (Windows x86_64) |
| :--- | :--- | :--- | :--- |
| **Binary Format** | ELF64 (`ET_EXEC` / Static-PIE `ET_DYN` + RELRO) | Mach-O 64 (`LC_SEGMENT_64` + `__DATA_CONST`) | PE32+ (`IMAGE_NT_HEADERS64` + `.reloc` + IAT) |
| **TLS / Thread Block** | `FS_BASE` (`arch_prctl`) | `GS_BASE` + read-only CommPage VMO | `GS_BASE` -> synthesized `TEB` / `PEB` pages (standard offsets) |
| **Call Entry** | Linux `syscall` (`RAX = 0..335`) | Darwin BSD (`0x2000000+`) & Mach (`0x1000000+`) | **IAT Thunks**: binds `kernel32.dll` / `ntdll.dll` / `ucrtbase.dll` imports to kernel/user bridge thunks at PE load time (no full NT kernel reimplementation) |
| **Memory Mapping Bridge** | `mmap`/`munmap`/`mprotect` -> `Vmo` + `AddressSpace` | `mmap`/OOL CoW -> `Vmo` (`clone_cow`) | `VirtualAlloc`/`VirtualFree`/`VirtualProtect` -> `Vmo` + `AddressSpace` |
| **File & I/O Bridge** | `openat`/`read`/`write`/`stat`/`getdents64`/`pipe2` -> `VfsNode` / `XuChannel` | `open`/`read`/`write`/`kqueue` -> `VfsNode` / `WaitSet` | `CreateFileW`/`ReadFile`/`WriteFile`/`CloseHandle`/`GetStdHandle` -> `VfsNode` / `Handle` |
| **Concurrency & IPC Bridge** | `clone`/`futex`/`rt_sig*` -> `XuTask` / `WaitSet` | Mach Port -> `XuChannel`; GCD -> `XuTask` pool; `libnotify` -> shared RO `Vmo` | `CreateThread`/`WaitForSingleObject`/`Sleep`/`ExitProcess` -> `XuTask` / `WaitSet` |
| **Code Consolidation** | Reuses Linux paths from `user.xu` + `exec_vfs.xu` routed through `xkernel` | Consolidates the 11 `KERNEL_DARWIN_SRCS` into a bridge, removing "kernel-is-XNU" coupling | Adds lightweight `pe_loader.xu` + `win32_bridge.xu` (CLI/file/memory/net/GUI core APIs) |

> **Why does Windows use IAT thunks instead of emulating full NT syscalls?**
> Windows `ntdll` syscall numbers change across releases, whereas virtually all Windows x64 binaries (including `--target=windows-x64` binaries built by the Xu compiler) call `kernel32.dll` / `ntdll.dll` / `ws2_32.dll` through the PE Import Address Table (IAT). Resolving common exports to XUOS thunks at PE load time costs under 1/10 of implementing a full NT kernel while directly reusing XuCore native objects.

---

## 4. Target Directory Layout (4 Cleanly Decoupled Layers)

```text
xuos/
├── arch/x86_64/          # Boot assembly boot.S & linker.ld
├── hal/                  # [Layer 1: HAL & Drivers — only layer permitting unsafe]
│   ├── cpu/              # idt.xu, smp.xu, xsave.xu, harden.xu, serial.xu, rtc.xu
│   ├── mm/               # pmm.xu, vmm.xu, heap.xu, slab.xu, vm_compress.xu
│   └── drv/              # pci.xu, blk.xu, nvme.xu, ahci.xu, rng.xu, fb.xu, vgpu.xu, input.xu, xhci.xu, v9p.xu, net.xu
├── xkernel/              # [Layer 2: XuCore Native Kernel — Safe Xu + Ownership + Channel]
│   ├── error.xu          # KernelError unified error type
│   ├── owned.xu          # OwnedFrame, Vmo, AddressSpace (Zero-GC RAII)
│   ├── handle.xu         # Capability Handle & HandleTable
│   ├── channel.xu        # XuChannel (inline messages + zero-copy Handle/Vmo transfer)
│   ├── waitset.xu        # Native WaitSet multiplexer (aligned with Xu select)
│   ├── task.xu           # XuTask & preemptive/blocking SMP scheduler
│   ├── process.xu        # XuProcess (process isolation, Personality binding)
│   ├── vfs.xu            # Unified object/file namespace (XuFS/9P/FAT32/ext2/devices)
│   └── syscall.xu        # XuCore native ~22-call syscall dispatcher
├── bridge/               # [Layer 3: Thin Tri-Ecosystem Functional Bridges]
│   ├── linux/            # elf_loader.xu, linux_syscall.xu, linux_signal.xu
│   ├── macos/            # macho_loader.xu, darwin_bsd.xu, mach_bridge.xu, commpage_bridge.xu
│   └── windows/          # pe_loader.xu, teb_peb.xu, win32_bridge.xu
├── shell/                # Ring 0 diagnostic Shell & self-test entrypoints
├── userprog/             # [Layer 4: Native XUOS Userland & Tri-OS Bridge Test Apps]
│   ├── desktop/          # XUOS Studio (migrated from linux/macos to --target=xuos-x64 native)
│   ├── browser/          # XuBrowser (migrated to --target=xuos-x64 native)
│   └── compat_tests/     # linux_app, macos_app, windows_app bridge regression tests
└── docs/
    └── XU_KERNEL_ARCHITECTURE.md
```

---

## 5. Phased Implementation Roadmap (Keeping `make verify` Green at Every Step)

### Phase 1: XuCore Foundation & Ownership Wrappers (Zero Breakage)
- **Goal**: Establish `xkernel/` core primitives so Xu ownership and error flows land in the kernel first.
- **Deliverables**:
  1. Add `xkernel/error.xu` (`KernelError`) and `xkernel/owned.xu` (`OwnedFrame` / `Vmo` / `AddressSpace` RAII wrappers);
  2. Add `xkernel/handle.xu` (`HandleTable` + rights bits), `xkernel/channel.xu` (`XuChannel` + zero-copy `Vmo` transfer), and `xkernel/waitset.xu`;
  3. Add QEMU self-tests (`xucore_own_test`, `xucore_chan_test`) while keeping all 60 existing tests 100% passing.

### Phase 2: True Multi-Process Model & Unified Scheduler
- **Goal**: Eliminate single-slot `CpuLocal` nested execution (`saved_cl`/`saved_ufd_table`) in `user.xu` so Ring 3 processes become first-class scheduler citizens.
- **Deliverables**:
  1. Add `xkernel/process.xu` and `xkernel/task.xu`, giving each process its own `AddressSpace`, `HandleTable`, and Personality (`Native` / `Linux` / `MacOS` / `Windows`);
  2. Support true concurrent Ring 0 / Ring 3 task switching and `XuChannel` blocking wakeups in the scheduler;
  3. Run `userprog/desktop` and `userprog/browser` as genuinely concurrent independent processes (no longer blocking the parent stack).

### Phase 3: XuCore Native Syscalls & Channelized Graphics/Input
- **Goal**: Ship the ~22 native syscalls and retire `/dev/cmd` string channels and full-frame `/dev/fb0` copies.
- **Deliverables**:
  1. Implement `xkernel/syscall.xu`;
  2. Move framebuffers onto shared `Vmo` (zero-copy mapping + dirty-rect commit messages over `XuChannel`), and route keyboard/mouse events via `XuChannel` + `WaitSet`;
  3. Reorganize directories: move low-level drivers into `hal/`, move Linux/Darwin code into `bridge/linux/` and `bridge/macos/`, and rewrite `mach_bridge` / `kqueue` / `gcd` atop `XuChannel` / `WaitSet` / `XuTask`.

### Phase 4: Windows Functional Bridge (`bridge/windows`)
- **Goal**: Complete the Linux + macOS + Windows tri-platform app compatibility loop.
- **Deliverables**:
  1. Implement `bridge/windows/pe_loader.xu` (PE32+ header parsing, W^X section mapping, base relocations, IAT resolution);
  2. Implement `bridge/windows/teb_peb.xu` (`GS_BASE` TEB/PEB initialization) and `bridge/windows/win32_bridge.xu` (bridging core `kernel32.dll`/`ntdll.dll` file, console, memory, thread, and clock APIs to XuCore);
  3. Compile `userprog/guest_cli.xu` with `xu build --target=windows-x64` into `/bin/windows_app.exe` and gate it in `make verify`.

### Phase 5: `xu` Compiler & Runtime Support for `--target=xuos-x64`
- **Goal**: Make XUOS a first-class native target of the Xu language.
- **Deliverables** (coordinated with `xulang-org/xu`):
  1. Add `--target=xuos-x64` in compiler `driver` / `codegen` (emitting static PIE executables tagged with the XUOS native ABI);
  2. Add `os_xuos.xu` in `xu/src/runtime/core/`, wiring Xu runtime memory allocation, file/net I/O, clocks, and `xu`/`chan` scheduling directly to `xkernel/syscall.xu`;
  3. Switch `userprog/desktop` (XUOS Studio) and `userprog/browser` (XuBrowser) to native `--target=xuos-x64` builds, leaving Linux / macOS / Windows strictly as compatibility bridges for foreign binaries.

---

## 6. Architectural Red Lines (Development Constraints)

1. **Core Never Depends on Bridges**: `hal/` and `xkernel/` must never reference any type or constant from `bridge/*`.
2. **Native First, Bridge Second**: New capabilities (audio, GPU compositing, multi-process clipboard, sandboxing) are always designed first as XuCore native objects and `XuChannel` protocols, then adapted into the three bridges on demand.
3. **`unsafe` Only Decreases**: New code in `xkernel/` and `bridge/` forbids raw pointer arithmetic by default; cross-Ring-3 copies or hardware access must go through safe wrappers provided by `hal/`.
4. **Zero Test Regression**: Every phase must pass `make check`, `make all`, and `make verify` before merging into `dev`.

---

## 7. Security Model (P1)

Prior to full migration onto per-process `XuProcess` (P4), session-level isolation enforces the following boundaries:

1. **Sandbox Inheritance & Attenuation**: `syscall_session_inherit` guarantees that child processes spawned by a sandboxed parent via `user_exec_with_argv` remain sandboxed with capabilities bounded by the parent; only trusted `.xapp` bundles located directly under `/apps/` without `..` traversal may use their own `manifest.xun` permissions, while other paths intersect with parent sandbox capabilities; any `.xapp` failing seed validation or non-XEX images still falls back into a sandbox and never runs unsandboxed.
2. **Per-Process / Per-Session Policy Enforcement**: `user_vfs_check_ro`, `user_vfs_check_tmp_write`, and network capability checks govern both native `.xex` and sandboxed foreign guests (ELF/Mach-O/PE), forbidding any sandboxed session from opening or writing `/dev/cmd`.
3. **XuRing Raw Block Access**: `xuring_exec_blk_io` (including AP SQPOLL paths) forbids all raw sector writes inside a sandbox ring; raw sector reads require `XAPP_CAP_VFS_RO`.
4. **DriverHost & Diagnostic Syscalls**: Prior to introducing `DriverHost` capability handles in P4, `XU_SYS_DRV_MAP_MMIO..XU_SYS_DRV_INFO` are open only to unsandboxed hosts spawned directly by the kernel; `drv_sys_pci_cfg` blocks Ring 3 writes to VID/DID, BARs, ROM BAR (`0x30..0x33`), and PCI-to-PCI bridge window registers (`0x18..0x3C`); `XU_SYS_DIAG_RUN` requires `XAPP_CAP_POWER` for sandboxed sessions.
5. **Legacy Syscall Isolation**: `SYS_GETINFO` (`2`) and `SYS_FS_READ` (`3`) apply only to native bare ELF (`guest_abi == 0`) to avoid colliding with Linux `open`/`close`, and `SYS_FS_READ` remains constrained by `user_vfs_check_ro`.

---

## 8. Build Configuration (P2)

1. **`KERNEL_DIAG` Switch**: Distinguishes diagnostic vs release builds via source selection—`KERNEL_MAIN_SRCS` links `kconfig/diag_on.xu` (`const KERNEL_DIAG = true`), while `KERNEL_RELEASE_SRCS` substitutes `kconfig/diag_off.xu` (`const KERNEL_DIAG = false`).
2. **Release Build & Verification (`make release` / `make verify-release`)**: Produces `build/os_release.elf` verified by `scripts/verify_release.py`. When `KERNEL_DIAG = false`, boot-time cooperative scheduler self-tests and `worker_a`/`worker_b` demo tasks are disabled, shell `help` and dispatch retain only the core command allowlist (`help`/`info`/`mem`/`ps`/`uptime`/`ls`/`cat`/`clear`/`sync`/`poweroff`/`lspci`), and `XU_SYS_DIAG_RUN` plus `/dev/cmd` `run_*` diagnostic entrypoints are disabled (returning `-ENOSYS`).
3. **Lazy Simulated Device Fixtures**: Pure in-memory protocol/hardware simulation models (SR-IOV, CXL, UFS, ZNS, `virtio-*`, etc.) are removed from the `main.xu` boot path and lazily initialized in `shell/sim_fixture.xu` via `sim_fixture_ensure()` upon the first diagnostic shell command.

---

## 9. Build-Time Layering & Release Stripping (P3)

1. **Directory Responsibility Cleanup**: Moved filesystems, VirtIO-9P driver, and network stack out of `hal/` into their proper layers: `fs/xufs.xu` (XuFS), `drivers/fs/v9p.xu` (VirtIO-9P PCI driver), and `net/{dhcp_dns,http_client,socket}.xu` (network stack).
2. **`HalOps` & `KernelServiceOps` Split**: `xkernel.HalOps` narrows to 14 pure hardware/MMU/block primitives, while `vfs_read_at`/`vfs_write_at`/`net_tcp_io`/`ui_step` move into `xkernel.KernelServiceOps`, registered via `xkernel.register_services()` once higher-layer services initialize; embedded `arch/embedded/hal.xu` no longer needs stub service implementations.
3. **Callback Hooks for Lower-Layer Reverse Dependencies**: Eliminates all upward references from `hal/cpu`, `hal/mm`, `drivers`, `proc -> shell`, `bridge -> shell`, and `shell -> main` via callback injection (`IdtTrapHooks`, `smp_register_ap_cmd` / `smp_register_sqpoll_exit_hook`, `vmm_register_shared_user_page`, `vm_compress_register_log_hook`, `fb_register_cursor_suppress_hook`, `rng_register_entropy_sink`, `sched_start(entry)`), and relocates `kernel_halt_forever`, `harden_umip_pku_self_test`, `user_darwin_xnu_self_test`, `vfs_verify_guest_file_and_clean`, and `board_x64_boot_ids` into their owning layers.
4. **`surfaces` Policy Extraction & Shell Split**: Extracts minimal form-factor policy matching (`surface_negotiate_profile` / `surface_is_manifest_compatible`) into `xkernel/surface_policy.xu`, giving the kernel loader and ARM64 host zero dependency on `#xuos/surfaces`; splits the shell into core `shell/shell.xu`, diagnostic commands `shell/diag_cmds.xu`, and release stub `shell/diag_stub.xu`, so `make release` (`build/os_release.elf`) neither compiles nor links `surfaces/*`, `shell/diag_cmds.xu`, `shell/user_selftest.xu`, or `shell/sim_fixture.xu` (shrinking image size from `2.6M` to `1.4M`), verified by `.symmap` inspection in `scripts/verify_release.py`.
5. **Build-Time Layering Gate**: `scripts/check_layering.py` is wired into `make check`, continuously blocking new upward references, `#xuos/surfaces` core leaks, `hal/{fs,net}` regressions, release diagnostic source inclusion, and new `proc -> bridge` coupling.

---

## 10. Process Model, Syscall Isolation & Unified Scheduler (P4)

1. **Hardware Exception-Table Protected User Copies (`.ex_table`)**: Introduces `os_copy_user_raw` / `os_copy_cstr_user_raw` and the `_extable_start.._extable_end` fixup table across `arch/x86_64/{linker.ld,boot.S}` and `hal/cpu/idt.xu`; faults on unmapped or invalid user VAs recover safely and clear `RFLAGS.AC`, completely eliminating raw SMAP pointer dereferences.
2. **Capability Move Semantics & XuRing VFS v2 Deduplicated Encoding**: `XU_SYS_CHAN_SEND` and `XURING_OP_CHAN_SEND` atomically close the sender handle upon successful handle transfer (strict move semantics); XuRing VFS encoding introduces the `arg0[39:32]` sub-opcode field (`XURING_VFS_OP_{DATA,STAT,LISTDIR,UNLINK,MKDIR,RENAME,SYNC,WRITE_NOTRUNC}`) and rejects cross-type parameter confusion.
3. **Personality Isolation, Native Error Normalization & Zero `proc -> bridge`**: Adds `proc/personality.xu` to register macOS/Windows bridge vtables and diagnostic hooks (`scripts/check_layering.py` enforces `tracked_p4_proc_bridge=0/0`); `syscall_dispatch` isolates dispatch scope by process Personality, and native `XU_SYS_*` (aside from VFS entrypoints compatible with `host_xuos_fs.xu`) return `KERR_*` uniformly.
4. **Per-Process Dynamic `ProcContext` & Real PID/PPID**: `proc/proc_ctx.xu` and `xkernel/process.xu` (`proc_attach_existing` / `proc_detach_and_reap`) allocate a dedicated 8-page kernel stack and context snapshot per Ring 3 process and maintain parent-child `pid`/`parent_pid` chains, removing static `saved_ufd_table` backups and the fixed `0x010C8000` child kernel stack while exposing real PIDs to Linux, macOS, Windows, and XEX guests.
5. **Unified `xkernel/task.xu` Scheduler & Blocking `WaitSet`**: `proc/sched.xu` unifies onto `xkernel/task.xu`'s 4-band priority scheduling, tickless sleep deadlines, and task lifecycle; `hal/cpu/idt.xu` IRQ0 drives timed wakeups via `IdtTrapHooks.xtask_on_tick`, and `XU_SYS_WAITSET_WAIT` implements genuine blocking waits via `xtask_block_wait` with `ws.notify_count()` lost-wakeup protection.

---

## 11. Cross-Arch Abstraction & Boot Hygiene (P5)

1. **Unified Arch Contract `hal/arch.xu` & Cross-Arch PMM Reuse**: Introduces `ArchPlatformOps` (platform ID, page size, core ID, clock, entropy, power/reboot, serial output) and `ArchUserOps` (user address space, safe copy, VMAR, MMU map/translate/NX bit, framebuffer/input/audio/RNG, `xapp`/sub-app/telemetry/VFS mounts, and SQPOLL hooks), centralizing shared `FB_*`, `ARCH_ID_*`, and `ARCH_PTE_*` constants; `hal/mm/pmm.xu` supports dynamic base, frame count, reserved zones, and refcount arrays via `PmmRegionConfig` and `pmm_init_region()`, allowing `arch/arm64/uart_mmu.xu` to drop its forked `g_pmm_refs` and allocator and reuse `hal/mm/pmm.xu` directly.
2. **Shared XuCore Core Services & Native Syscall Layer (`proc/xucore_vfs.xu` / `proc/xucore_sys.xu`)**:
   - `proc/xucore_vfs.xu` unifies x86_64 and ARM64 stateless VFS operations, XuFS/FAT32/ext2/bind path resolution, `KernelServiceOps` exports (`xucore_export_blk_io`, `xucore_export_vfs_read_at`, `xucore_export_vfs_write_at`, `xucore_export_net_tcp_io`, `xucore_export_ui_step`), `xucore_list_xapps`, and `xucore_dispatch_stateless_vfs_sys`, deleting duplicated implementations in `arch/arm64/vfs_arm64.xu` and `proc/user_vfs_mm.xu`.
   - `proc/xucore_sys.xu` unifies trusted `.xapp` path validation and manifest parsing (`xapp_bundle_is_trusted` / `xucore_parse_xapp_bundle`), VMAR/VMO mapping (`xucore_export_map_vmo_page` / `xucore_export_vmar_ctl`), coalesced rings and session prewarming (`xucore_map_coalesced_ring` / `xucore_prewarm_xex_session`), and shared `xucore_dispatch_native_sys`, while bringing ARM64 into parity with P1 untrusted `.xapp` sandbox intersection inheritance and fallback sandboxing.
3. **ARM64 / ESP32-P4 Boot Path Purification & Release Build Verification**:
   - ARM64 removes fake `drvhost` registrations (`host-vblk0`/`host-vnet0`/`host-vrng0`/`host-vgpu0`) from `arch/arm64/virtio_arm64.xu`, splits `arch/arm64/diag_arm64.xu` (lazy `arm64_sim_fixture_ensure` and diagnostics) from `arch/arm64/diag_stub_arm64.xu`, and adds `make arm64-release`, `make verify-arm64-release`, and `scripts/verify_arm64_release.py` (verifying zero self-tests, zero `[SIM]`, `hosts=0`, and direct interactive shell boot).
   - `arch/embedded/hal.xu` provides `init_static` hosting a 16-page static frame pool; ESP32-P4 splits `arch/esp32p4/diag_p4.xu` and `arch/esp32p4/diag_stub_p4.xu`, stripping `#xuos/surfaces*`, simulated DriverHost/IOMMU/OPP registrations, and boot self-tests from the Release path, with `make check-esp32p4` validating both debug and release configurations.
4. **Cross-Arch Build Gate**: `scripts/check_layering.py` checks `hal/arch`, zero `#xuos/surfaces` / `#xuos/embedded` and zero fake device calls in `arm64` / `esp32p4` kernels, zero PMM/VFS/syscall fork symbol regressions, and strict Release source allowlist compliance across all three platforms.

---

## 12. Low-Level Depth: Interrupts, SMP, Memory & Vnode Layer (P6)

1. **Multiboot1 e820 Full Memory Discovery, 2 GiB PMM/VMM & Dynamic Slab Heap**:
   - `arch/x86_64/boot.S` and `hal/cpu/idt.xu` parse the Multiboot1 `mb_info->mmap` e820 region table; `hal/mm/pmm.xu` scales to `PMM_MAX_FRAMES = 524288` (2 GiB), moves the bitmap out of static `.bss` into PMM dynamically reserved frames, frees usable RAM in two passes from `start_all_used=1` while preserving firmware/kernel/PCI/ACPI holes, and `hal/mm/vmm.xu` dynamically allocates `pd1` when `pmm_total_frames() > 262144` to extend direct mapping across `[1 GiB, 2 GiB)`.
   - `hal/mm/heap.xu` integrates `#core/alloc`'s 8-tier fixed-block `SlabAllocator` (64 KiB arenas handling `<= 2048 B` small objects with double-free protection) and multi-segment dynamic heap growth (`HEAP_MAX_SEGMENTS = 16`, `HEAP_GROW_MIN_PAGES = 64`), checking physical contiguity prior to `kfree()` coalescing; `cmd_mem` reports `e820_regions=`, `slab=`, `segs=`, and `grows=`.
2. **APIC / IOAPIC & Real MSI-X Device Interrupt Dispatch**:
   - Adds `hal/cpu/apic.xu`: parses ACPI MADT to register BSP LAPIC/IOAPIC and Interrupt Source Overrides (`IRQ 0 -> GSI 2`), masks the 8259 PIC, enables `IRQ 0/1/4/12` via IOAPIC redirection entries, and provides `apic_eoi_if_active()` plus `0xFF` spurious vector handling; enables and routes MSI-X queue interrupts across `drivers/bus/pci.xu`, `drivers/net/virtio_net.xu`, and `drivers/bus/board_x64.xu` for VirtIO-Blk (vector `0x50`) and VirtIO-Net RX (vector `0x51`), preserving PIC fallback when MSI-X is absent.
3. **Per-CPU Isolation & Core Concurrency Lock Hardening**:
   - `hal/cpu/smp.xu` expands and `@align(64)`-aligns `PerCpu` (`SMP_MAX_CPUS = 8`) with `g_apic_to_cpu[256]` mapping real APIC IDs, updating `smp_tlb_shootdown_peer_range` and interrupt stats per CPU; `proc/user_core.xu` expands `CpuLocal` to `@align(64) [SMP_MAX_CPUS]CpuLocal` and configures per-AP `MSR_IA32_KERNEL_GS_BASE` via `user_init_ap()`.
   - `xkernel/handle.xu` fixes a lock-window TOCTOU race in `dup_with_rights()`; `xkernel/block_fs.xu` adds `g_bcache_lock sync.IrqSpinlock` and internal `*_locked` helpers protecting the block cache and multi-block-device registry.
4. **Cross-Arch `xkernel` Vnode Layer & XuFS `BlkDevOps` Decoupling**:
   - Adds `xkernel/vnode.xu`: defines backend-agnostic `Vnode` / `VnodeOps` (`VNODE_POOL_CAP = 32`, generational `vid` handles, refcounting, zero-ref LRU eviction, RO/RW mount enforcement, never holding `g_vnode_lock` across disk I/O), built-in FAT32/EXT2 adapters, and cross-arch `vnode_selftest()`.
   - `fs/xufs.xu` removes its static `.bss` bitmap and adopts `fs_bind_block_dev(ops xkernel.BlkDevOps)` / `fs_mount_dev(ops)`, severing hardcoded reliance on the VirtIO-Blk singleton; `proc/xucore_vfs.xu` wires `VFS_BACKEND_XUFS3` VnodeOps and drives `stat`/`read`/`write`/`unlink`/`mkdir`/`rename` uniformly via `xkernel.vnode_*` across architectures.

---

## 13. Engineering Consolidation & Single Source of Truth (P7)

1. **Shared Userspace Packages `#xuos/sys` & `#xuos/xdf` Deduplication**:
   - Extracts unified syscall wrappers, shared XuRing/VMO/TCP/VFS/Audio clients, and software rasterization canvas into `sys/` (`abi.xu`, `xuos.xu`, `ring.xu`, `host_linux.xu`, `host_macos.xu`, `host_windows.xu`) and `xdf/` (`sw.xu`); all 7 GUI `.xapp` packages (`atelier`, `desktop`, `folio`, `forge`, `hallmark`, `prompt`, `scope`) import `#xuos/sys` and `#xuos/xdf` via `require: { xuos: "file:../.." }` in `apps/*/xu.xun`, removing 8 duplicated copies of `fb_xuos.xu` / `xdf_sw.xu`; `apps/desktop/fb_xuos.xu` and sibling `../horizon` (`XuBrowser`) share `#xuos/sys` (`sys/ring.xu`).
   - `scripts/check_layering.py` blocks kernel layers from reverse-importing `#xuos/sys` or `#xuos/xdf` and prevents duplicate copy regressions.
2. **Single-Source Version Gate (`scripts/check_versions.py`)**:
   - Uses repository root `xu.xun` (`version: !ver 0.64.0`, `xu: !ver 0.18.4`) as the single source of truth wired into `make check`: verifies `version`, toolchain `xu: !ver`, and `require.xuos == "file:../.."` across all `apps/*/xu.xun`, rejects stale compiler versions in `README.md`, and supports optional `--check-tag` release checks.
3. **Computed Verification & Literal Audit Gate**:
   - `scripts/verify_qemu.py` introduces computed/range assertions (`must_parse_int` / `must_parse_hex`) covering boot parameters, PMM frame conservation, `selftest` (122 `[SELFTEST-SUMMARY]` checks), and live SMP/HPET/ASLR/WKdm/GCD/Vnode/P6 metrics; `scripts/audit_verify_literals.py` counts `computed_checks` and enforces `--max-literal-hits`.
4. **Docs-to-Code Alignment**:
   - Synchronizes `README.md`, `docs/XU_KERNEL_ARCHITECTURE.md`, `docs/LIBXUDF_C_ABI.md`, and `docs/DRIVER_AND_SURFACE_ARCHITECTURE.md`, clearly distinguishing historical baseline context, verified in-kernel capabilities, and out-of-tree targets.

---

## 14. Deep Architectural Evolution & Build-Time Physical Package Isolation (P8)

1. **Zero-Literal Verification Gate & `.bss` Reclamation (P8.1)**:
   - Moves `app_cap_buf` (48 KiB) out of `.bss` into contiguous boot-time PMM frames, introduces unified `diag_report()` in `shell/diag_cmds.xu`, and refactors all string-literal checks in `scripts/verify_qemu.py` into `must_pass` / `must_parse_kv` / computed assertions, wiring `audit_verify_literals.py --max-literal-hits 0` into `Makefile` `check:`.
2. **`DriverHost` Capability Handles, `IOMMU`/Bounce DMA Isolation & Ring-3 `libxudf` (P8.2)**:
   - Adds generational `OBJ_DRVHOST` handles in `xkernel/handle.xu` (replacing raw `host_id` with rights-attenuating transfer and revocation); wires `IommuDomain` bounded bounce buffers and crash teardown into `drivers/iommu_msix.xu`; builds standalone C archive `libxudf/libxudf.a` and Ring-3 DriverHost verified end-to-end under QEMU CPL=3.
3. **True Multi-Core Preemptive Ring-3 Scheduling (P8.3)**:
   - Provisions per-CPU GDT/TSS/`RSP0`/IST1/`SYSCALL` MSR, `UserProcState`, `SyscallSessionState`, `ProcContext`, and Personality routing (while retaining consistent AP SQPOLL fallback to BSP state); AP LAPIC periodic timer vector `0x83` and `isr_common` `xu_sched_post_switch` enable cross-core multi-CR3 Ring-3 preemption, deferred stack reclamation, and `smpusertest`.
4. **Build-Time Physical Package Isolation & Compiler-Enforced DAG (P8.4)**:
   - Eliminates the flat shared `@main` namespace so only `main.xu` remains `@main` (`main_files=1`), partitioning kernel sources by domain into `@xuos/kconfig` (`$!cfg(release)` / `$cfg(release)` + `--cfg=release`), cross-arch shared packages (`@xuos/kmeta`, `@xuos/hal`, `@xuos/hal/pmm`, `@xuos/xkernel`, `@xuos/drivers`, `@xuos/drivers/net`, `@xuos/fs`, `@xuos/net`, `@xuos/xucore`), and x64-exclusive packages (`@xuos/hal/x64`, `@xuos/drivers/{bus,storage,input,display,audio,entropy,fs,board_x64}`, `@xuos/proc`, `@xuos/bridge/{macos,windows}`, `@xuos/shell`).
   - `hal/pmm/pmm.xu` (from `hal/mm/pmm.xu`), `hal/x64/*.xu` (consolidated from `hal/{cpu,mm}`), `drivers/board_x64/board_x64.xu` (hosting `pci_msix_self_test()`), `xucore/xucore_{vfs,sys}.xu` (from `proc/`), and `proc/core_user.xu` follow a strict unidirectional package DAG; `scripts/check_layering.py` enforces an acyclic `@xuos/*` / `#xuos/*` compile graph (Tarjan SCC), zero cross-arch leaks, and `--cfg=release` isolation.

---

## 15. Release Stripping & `.bss` Object Pool Offloading (P9.1)

1. **Stripping Simulated Drivers & Kernel Self-Tests from `--cfg=release`**:
   - Tags 22 hardware simulation models under `@xuos/drivers` (`dma_fence`, `suspend_dirty`, `qos_telemetry`, `clk_ras`, `pmu_opp`, `pcie_sriov`, `cxl_mem`, `ufshci_mcq`, `nvme_zns`, `virtio_*`) and kernel self-tests (`drivers/z_sim_hooks_on.xu`, `xkernel/selftest.xu`, `xkernel/z_selftest_subsys.xu`) with `$!cfg(release)`, leaving only the empty stub `drivers/z_sim_hooks_off.xu` (`$cfg(release)`) in Release mode.
   - `Makefile` physically separates `KERNEL_CORE_PKG_SRCS` / `EMBEDDED_CORE_XU_SRCS` from `DRIVER_SIM_PKG_SRCS` / `XKERNEL_DIAG_PKG_SRCS`; `scripts/check_layering.py` enforces zero simulation/self-test leakage across x86_64, ARM64, and ESP32-P4 Release targets.
2. **Offloading XuCore Core Object Pools from `.bss` to Contiguous Boot PMM Frames**:
   - Converts `xkernel/channel.xu` (`ChanPairSlot[32]`), `xkernel/owned.xu` (`VmoSlot[64]`), and `xkernel/waitset.xu` (`WaitSetSlot[64]`) into pointer views backed by `xucore_pool_storage_bytes()` and `xucore_bind_pool_storage()` in `xkernel/z_pool_storage.xu`.
   - x86_64 (`main.xu`) and ARM64 (`arch/arm64/proc_arm64.xu`) allocate contiguous PMM frames before `xkernel.init()` via `z_pool_storage_{x64,arm64}.xu`, reclaiming ~`91 KiB` of kernel `.bss` (keeping `os64.elf` `_kernel_end` well below `0x00400000`), while 32-bit embedded targets keep static backing via `z_pool_storage_static.xu` (`$!x64` `$!arm64`).

---

## 16. Asynchronous Multi-Process Lifecycle & Capability Handles (P9.2)

1. **Generational `OBJ_PROC` / `OBJ_VNODE` Handles & `WaitSet` Process Event Multiplexing (`@xuos/xkernel`)**:
   - `xkernel/handle.xu` and `xkernel/process.xu` bring processes and file nodes into the `HandleTable` capability model: `OBJ_PROC = 6` (`proc_retain_pid` / `proc_release_pid` refcounting and `reap_mode=1` auto-reap holding `ProcessSlot` until the last handle closes) and `OBJ_VNODE = 7` (`vnode_retain` / `vnode_release`, `vnode_open`, and `VNODE_IO_CAP_BYPASS` capability-authorized write path).
   - `xkernel/waitset.xu` adds `WAIT_SRC_PROC = 4` and `SIG_PROC_EXITED = 16`; `proc_exit()` / `proc_mark_exited()` drop `g_proc_lock` before pushing `waitset_notify_proc()` and `xtask_wake_wait(proc_wait_tag(pid))`, multiplexing `XuChannel`, `XuRing`, `MSI-X IRQ`, and `OBJ_PROC` exit events in a single `WaitSet`.
   - `xkernel/syscall.xu` exposes cross-arch (shared x86_64 & ARM64) syscalls: `XU_SYS_VNODE_OPEN/READ/WRITE/STAT` (`0x030000B0..0x030000B3`, enforcing path sandbox checks on open, validating only handle rights on read/write/stat, and allowing cross-process transfer over `XuChannel`) and `XU_SYS_PROC_SPAWN/WAIT/KILL/INFO` (`0x030000B8..0x030000BB`).
2. **Symmetric Preemptive Ring-3 Multi-Process Scheduling, Blocking Context Switches & Force Kill (`@xuos/proc`)**:
   - `proc/sched.xu` adds `sched_spawn_user_async`, `sched_reap_user_by_pid`, and `sched_gc_dead_users`, giving both parent and child processes independent `is_user == 1` preemptive kernel tasks with `SchedUserState`, 32 KiB kernel stacks, and dedicated `HandleTable` + `CR3`.
   - `sched_on_tick_cpu()` supports `swapgs`-aware `GS_BASE`/`KERNEL_GS_BASE` save/restore and cross-core wakeups across blocking user syscalls (`XU_SYS_WAITSET_WAIT` / `XU_SYS_PROC_WAIT` `XTASK_BLOCKED_WAIT`), inspects `proc_take_kill()` when `((*tf).cs & 3) == 3` to terminate runaway Ring-3 processes race-free via `user_prepare_kill_trap()` -> `user_fault_return_asm`, and calls `syscall_session_cleanup()` in `sched_user_task_trampoline()` before `proc_mark_exited()` to release all child handles.
3. **Ring-3 End-to-End Verification (`/bin/proccap.elf` & `proccaptest`)**:
   - Adds native Ring-3 XuCore program `userprog/proccap.xu` (`/bin/proccap.elf`): a sandboxed parent creates `/tmp/p92_cap.txt`, attenuates `vf_ro`, spawns zero-ambient Child 1 (with atomic `ch_c` handle transfer) and AP-spinning Child 2 asynchronously, delegates `vf_ro` to Child 1 via `XuChannel` (confirming read succeeds and write is denied without ambient path rights), multiplexes `ch_p` and both `OBJ_PROC` handles on a single `WaitSet`, verifies `KILL` is denied on a read-only `OBJ_PROC` before force-killing Child 2 (exit code `0x77`), and reclaims everything with zero leaks (`scripts/verify_qemu.py` enforced via `must_parse_kv` with 0 literal hits).

---

## 17. Real-Hardware Ring-3 `libxudf` DriverHost Takeover & Crash Fallback (P9.3)

1. **Hardware MSI-X `0x52` Routing & Real PCI Device Takeover Loop**:
   - `hal/x64/apic.xu` registers IDT vector `0x52` (`apic_msix52_isr` -> `xkernel.waitset_notify_irq(0x52)`); `drivers/bus/pci.xu` adds `pci_disable_msix()` and `pci_is_bus_master_enabled()`; `drivers/board_x64/board_x64.xu` registers VirtIO 1.0 Modern MMIO BAR4 resources and MSI-X vector `0x52` for `virtio-rng-pci`; `drivers/entropy/rng.xu` provides clean kernel handoff `rng_quiesce_for_user_host()` and crash fallback `rng_reclaim_kernel()`.
2. **Capability-Gated Physical Bus-Master DMA Isolation & Fault Quiesce**:
   - `drivers/drvhost.xu` adds `DRV_CAP_RIGHT_DMA_BUS_DIRECT` and an identity-mapped `[1 MiB, 2 GiB)` bus-master `IommuDomain` aperture; `xkernel/syscall.xu` and `proc/user_syscall.xu` enforce `DRV_DMA_FLAG_BUS_DIRECT` (unauthorized handles return `KERR_ACCESS_DENIED`), clearing PCI Command Bus-Master (`PCI_CMD &= ~0x04`) to quiesce hardware DMA on exit/crash or `drvhost_revoke_and_cleanup()` prior to freeing physical frames.
   - `proc/user_loader.xu` adds `user_spawn_drvhost_async()` injecting `OBJ_DRVHOST` and `OBJ_CHANNEL` capability handles into an independent preemptive Ring-3 process.
3. **Ring-3 Real-Hardware C DriverHost (`/bin/virtio_rng_drv.elf`) & End-to-End Check (`hwdrvtest`)**:
   - `libxudf` adds `xudf_waitset_bind()` and `XUDF_DMA_BUS_DIRECT`; `libxudf/examples/virtio_rng_drvhost.c` walks real PCI capability lists at CPL=3, verifies kernel rejection of MSI-X BAR1 / OOB MMIO / BAR writes, maps bounded Modern BAR4, initializes the `virtio-rng-pci` virtqueue, receives `XuChannel` requests and real hardware MSI-X `0x52` interrupts synchronously via `WaitSet`, and serves 128 B of real hardware entropy to `"hwrng0-r3"`, then triggers a deliberate illegal-page write (`#PF (vec=14)`) to verify automatic PCI Bus-Master quiesce, peer `SIG_PEER_CLOSED` notification, proxy quarantine, kernel RNG reclamation, and 0-leak cleanup (`must_parse_kv` in `verify_qemu.py`).

## 18. Cross-Arch Physical Package Isolation & Zero-Literal Verification (P9.4)

1. **Physical Package Isolation Across ARM64 / QEMU32 / ESP32-P4**:
   - **ARM64 (`arch/arm64/`)**: Splits 10 formerly flat `@main` files by dependency tier into `@xuos/arch/arm64/hal` (L2), `@xuos/arch/arm64/drivers` (L5, breaking `#xuos/fs` inversion by binding block devices from `main.xu`), `@xuos/arch/arm64/proc` (L8, removing `proc -> shell` upward dependency via `proc_arm64_set_diag_hook`), and `@xuos/arch/arm64/shell` (L11, with `$!cfg(release)`/`$cfg(release)` stubs), leaving `arch/arm64/main.xu` as the sole `@main` entrypoint; `scripts/embed_xex32.py` supports `--pkg`/`--tag` to emit a `$!cfg(release)` XEX payload package for `@xuos/arch/arm64/shell`.
   - **QEMU32 & Embedded (`arch/qemu32/`, `arch/embedded/`)**: Isolates `xex_runner.xu`, `xex_exec_rv32.xu`, and `xex_exec_thumb.xu` into `arch/qemu32/xex/` (`@xuos/arch/qemu32/xex`, L8) with injected `op_ticks` callback; moves upward imports of `#xuos/drivers`, `#xuos/surfaces`, and `#xuos/surfaces/embedded_ui` out of `arch/embedded/selftest.xu` (L2) up to `arch/qemu32/main.xu`.
   - **ESP32-P4 (`arch/esp32p4/`)**: Splits `nvs_sdio_dma_p4.xu` into `hal/util_p4.xu`, `bus/sdmmc_nvs_p4.xu`, and `wireless/hosted_sdio_p4.xu`, reorganizing into `hal` (L2), `bus`/`input` (L3), `disp`/`storage`/`wireless`/`xunp` (L4), `usb` (L5), `bridge` (L9), `legacy` (L10), and `diag` (L11) physical packages plus sole `@main` (`arch/esp32p4/main.xu`), preserving all 155 `_rom_cb_*` C-ABI symbol exports in `arch/esp32p4/exports.syms`.
   - **Layering Gate Tightening (`scripts/check_layering.py`)**: Removes `arch/` exemptions, enforces acyclic DAG, `LAYERS` unidirectional dependency, single `@main` per arch, zero cross-arch leaks, and `release` stripping across 46 physical packages, plus single-entry `Makefile` checks for ARM64 / ESP32-P4.
2. **Cross-Platform Zero-Literal Verification (`scripts/audit_verify_literals.py` & `scripts/verify_helpers.py`)**:
   - Extracts assertion helpers (`must_match_regex`, `must_parse_int`, `must_parse_hex`, `parse_kv_tokens`, `must_pass`, `must_parse_kv`) from `verify_qemu.py` into `scripts/verify_helpers.py`.
   - Extends `scripts/audit_verify_literals.py` across all 6 `scripts/verify_*.py` scripts (`verify_qemu.py`, `verify_release.py`, `verify_arm64.py`, `verify_arm64_release.py`, `verify_embedded.py`, `verify_esp32p4.py`), migrating all 6 to structured/regex/numeric verification (`verify_esp32p4_serial_log()` added) and achieving 0 literal assertion hits (`--max-literal-hits 0`) across 322 structured checks.

## 19. 2D Compile-Time Profile Matrix & Monorepo Self-Containment (P10.1)

1. **2D Compile-Time Profile Matrix (`Profile x BuildMode`)**:
   - `@xuos/kconfig` adds three mutually exclusive compile-time profiles: `kconfig/profile_desktop.xu` (`$!cfg(profile_mobile) $!cfg(profile_embedded)`, default workstation), `kconfig/profile_mobile.xu` (`$cfg(profile_mobile) $!cfg(profile_embedded)`, enabling Jetsam, strict app containers, and disabling foreign compat bridges), and `kconfig/profile_embedded.xu` (`$cfg(profile_embedded) $!cfg(profile_mobile)`), orthogonal to `diag_on.xu` / `diag_off.xu` (`$!cfg(release)` / `$cfg(release)`).
   - **ARM64 Mobile Compile Stripping & Runtime Denial (`arm64-mobile-release`)**: Tags `arch/arm64/proc/guest_arm64.xu` with `$!cfg(profile_mobile)` and adds `$cfg(profile_mobile)` stub `arch/arm64/proc/guest_stub_arm64.xu` to compile out Linux/macOS/Windows guest engines on mobile; `Makefile` adds `arm64-mobile-release` and `verify-arm64-mobile` (`scripts/verify_arm64_mobile.py`); `xucore/xucore_sys.xu` validates `.xapp` `surfaces` masks strictly against `kconfig.OS_PROFILE_ID`, with `scripts/check_layering.py` enforcing 2D tag constraints.
   - **ESP32-P4 / QEMU32 Embedded Lock**: `check-esp32p4`, `build/esp32p4/kernel_raw.o`, `build/qemu32/{rv32,thumb}.elf`, and `verify_esp32p4.py` uniformly pass `--cfg=profile_embedded`; `arch/qemu32/main.xu` and `arch/esp32p4/diag/diag_stub_p4.xu` assert `kconfig.OS_PROFILE_ID == xkernel.SURFACE_PROFILE_EMBEDDED`.
2. **Multi-Form-Factor `.xapp` Manifest Extensions & Repo Boundary (`WITH_HORIZON ?= 0`)**:
   - `xkernel/xapp.xu` extends `XappManifest` with `bg_policy` (`XAPP_BG_{NONE,AUDIO,LOCATION,UNRESTRICTED}`, fail-closed on unknown values), `min_ram_kib`, and `mem_budget_kib`; `xucore_parse_xapp_bundle()` verifies physical RAM satisfies `min_ram_kib`.
   - **Self-Contained Monorepo Boundary**: `Makefile`, `scripts/verify_qemu.py`, `scripts/verify_arm64.py`, `shell/user_selftest.xu`, and `arch/arm64/shell/diag_arm64.xu` default to `WITH_HORIZON=0` for 100% self-contained platform builds and tests (logging `[XUBROWSER] external=absent SKIP` when external `/apps/XuBrowser.xapp` is absent and verifying the 6/7 built-in GUI `.xapp` bundles), while `WITH_HORIZON=1` bundles the external `../horizon` browser on demand.

## 20. Userspace Compositor Contract (`#xuos/compositor`), Standalone `displayd` & Three Independent Shells (P10.2)

1. **Shared Userspace Compositor Package `#xuos/compositor` (`compositor/`)**:
   - Elevates compositing protocol, geometric safe areas, dirty-rect tracking, rotary modal focus rings, touch gesture/inertial damping physics, and cross-device continuity snapshots from kernel `surfaces/*` into pure userspace package `@xuos/compositor` (`protocol.xu`, `layout.xu`, `displayd_xuos.xu` `$xuos`, `displayd_host.xu` `$!xuos`), compilable across `xuos-x64`, `xuos-arm64`, and host targets with zero private kernel imports.
   - **Core Contracts**: 48-byte little-endian `SurfaceCommitMsg` codec rejecting invalid magic; `ContinuitySnapshot` Castagnoli `CRC-32C` sealing with fail-closed 1-bit tamper rejection; `compute_work_area()` (desktop menubar/Dock, mobile notch/home-bar/IME safe areas, embedded panel insets); and `SCANOUT_STRIP_DMA` strip slicing with double-buffered RGB565 SRAM budget calculation (`480x320@32rows = 10 strips, 60 KiB`).
2. **Standalone Userspace `services/displayd` & Zero-Cross-Import Form-Factor Shells**:
   - **`services/displayd/` (`/apps/XuDisplayD.xapp`)**: Cross-form-factor (`surfaces = ["embedded", "mobile", "desktop"]`) standalone compositor service verifying 3-layer `CompositorScene` Z-order hit testing, `SurfaceCommitMsg` wire round-trips, continuity snapshots, and partial dirty-rect commits (`[DISPLAYD]`).
   - **`shells/mobile/` (`/apps/XuMobile.xapp`)**: Mobile-only (`surfaces = ["mobile"]`), implementing portrait `1080x2322` safe work area with IME lift clipping (`1080x1680`), bottom-edge home swipe / top-bar notification pull gestures with Q8.8 momentum decay, dual-pane split + bottom-right magnetic PiP, lockscreen OTP notification redaction, and dual-frame triple-buffered presentation (`[MOBILE-SHELL]`).
   - **`shells/embedded/` (`/apps/XuEmbedded.xapp`)**: Targets MCUs and panels (`surfaces = ["embedded", "mobile", "desktop"]`), verifying `32`-row strip DMA scanout (`60 KiB` SRAM), rotary ring focus wraparound, and modal alarm focus traps (`[EMBEDDED-HMI]`).
   - **`apps/desktop/main.xu`**: Integrates `#xuos/compositor` natively (`[DESKTOP-COMP]`). **Kernel & Symmetric Isolation**: `proc/user_vfs_mm.xu` and `arch/arm64/proc/vfs_arm64.xu` return `"headless\n"` telemetry mode when no hardware framebuffer is present; `scripts/check_layering.py` enforces userspace cross-shell and anti-kernel-backflow gates (`shell_leaks=0`), `scripts/check_versions.py` validates all 10 `apps|services|shells/*/xu.xun` manifests, desktop `uitest` and ARM64 verify `[PROFILE-ISO] desktop_deny_mobile=OK`, and `arm64-mobile-release` rejects `XuDesktop.xapp` and foreign ELFs while passing `XuMobile.xapp` / `XuDisplayD.xapp` / `XuEmbedded.xapp`.

## 21. Differentiated Userspace System Daemons (`#xuos/sysd`, `herald`, `lifecycled`, `powerd`, `portald`, P10.3)

1. **Minimal Kernel Primitives & `#xuos/sys` Capability Base**:
   - Keeps policy and scheduling logic out of the kernel main path: adds only `kind == 7` read-only profile/memory telemetry (`profile`/`free_kib`/`total_kib`/`tasks`/`fb`) in `proc/user_vfs_mm.xu` and `arch/arm64/proc/vfs_arm64.xu`, appends `bg_policy`, `mem_budget_kib`, and `surface_mask` columns to `xucore_list_xapps()` in `xucore/xucore_vfs.xu`, and completes `XU_SYS_VNODE_OPEN` lazy init in `arch/arm64/proc/proc_arm64.xu`.
   - `sys/{abi,xuos}.xu` exposes userspace `vnode_open`/`vnode_stat`/`vnode_read`/`vnode_write_try`, `handle_dup`/`handle_close`, and `chan_create`/`chan_send`/`chan_recv`.
2. **Shared Pure-Xu Policy & Protocol Package `#xuos/sysd` (`sysd/`)**:
   - `sysd/{protocol,policy,runtime_xuos,runtime_host}.xu` implements the Castagnoli `CRC-32C`-sealed 32-byte `SysdMsg` wire protocol, `Herald` DAG topological orchestration with exponential backoff restart budgets, `LifecycleD` tri-target lifecycle and Jetsam eviction engine, `PowerD` Wakelock/thermal-throttling DVFS OPP policies, and `PortalD` capability attenuation arbitration; `scripts/check_layering.py` blocks kernel imports of `#xuos/sysd` and enforces zero cross-dependencies between `services/*` and `shells/*` (`shell_leaks=0`).
3. **Four Standalone Userspace System Daemons (`services/{herald,lifecycled,powerd,portald}/`)**:
   - **`XuHerald.xapp` (`[HERALD]`)**: Filters 7 services by active profile and topologically sorts them (starts `5`, skips `2` on desktop/mobile; cross-checks `4`/`3` for embedded), verifying cycle rejection, `100/200/400` backoff, and restart-budget circuit breaking.
   - **`XuLifecycleD.xapp` (`[LIFECYCLED]`)**: Reads live free memory and `.xapp` manifests, running `advisory` mode on desktop (retaining background, `frozen=0`/`evicted=0`), `freeze_jetsam` mode on mobile (freezing background apps and evicting over-budget apps by priority without touching `pinned` daemons or `bg_policy=audio`), and cross-checking embedded `static_budget`.
   - **`XuPowerD.xapp` (`[POWERD]`)**: Validates power control authority via `XU_SYS_POWER_CTRL(0)`, verifying Wakelock hold blocks sleep, releasing enters `s3` (OPP `3200`/`1800` MHz) on desktop and `s2idle` (OPP `2400`/`900` MHz) on mobile, and cross-checking embedded `wfi_retention`.
   - **`XuPortalD.xapp` (`[PORTALD]`)**: Creates `/tmp/p103_portal.txt` and kernel `OBJ_VNODE` R/W handles, adjudicates grant semantics per profile (desktop `session` / mobile `once` / embedded `static`, denying unauthorized requests and mobile background sensitive sensors), attenuates handles strictly to `RIGHT_READ | RIGHT_TRANSFER`, and atomically transfers them over a real kernel `XuChannel`—verifying receiver read succeeds, write fails (`-4`), re-dup escalation fails, `/etc/motd` stays read-only, and zero frames leak.

## 22. Full-Driver Ring-3/EL0 Hosting & XUNP Continuity (`#xuos/xunp`, `XuXunpD.xapp`, P10.4)

1. **Multi-Class Real Driver Quiesce / Reclaim Protocol**:
   - `drivers/net/virtio_net.xu` (PCI Modern/Legacy + ARM64 MMIO), `drivers/storage/blk.xu`, `drivers/storage/nvme.xu`, `arch/arm64/drivers/virtio_arm64.xu` (`blk_quiesce_mmio_for_user_host`, `gpu_quiesce_for_user_host`, `vinp_quiesce_mmio_for_user_host`, `rng_quiesce_for_user_host`), and `drivers/board_x64/board_x64.xu` (Modern PCI BAR parsing & lazy `0x1AF4:0x1052` `virtio-tablet-pci` discovery) all implement leak-free, stateless `quiesce_for_user_host()` / `reclaim_kernel()` handoff pairs; for `virtio-blk-pci` backing the `XuFS` root disk, an `ARMED`/`GO` channel handshake after ELF load flushes dirty pages at a safe point and quiesces queues without filesystem corruption.
   - **Verification Path (`multidrvtest` + `/bin/virtio_drvhost.elf`)**: On x86_64 at CPL=3, sequentially takes over `virtio-net-pci` (real SLIRP ARP), `virtio-blk-pci` (`ARMED`/`GO` + sector-0 `"XUFS"`), `nvme-pcie` (Identify `"xuos0"` + sector-0 `0xAA55`), `virtio-gpu-pci` (2D scanout), and `virtio-tablet-pci` (`EV_ABS` range probe), then cleanly returns ownership to the kernel: `[MULTIDRV] hosts=5/5 cpl=3 ... reclaim=OK leak=0 PASS`.
2. **ARM64 EL0 `libxudf` Full Parity & SMMUv3 Isolation (`arch/arm64/proc/drvhost_arm64.xu`)**:
   - Adds `a64_drv_sys_*` syscall dispatch (`0x030000A0..0x030000AA`), `a64_exec_drvhost_elf` (native EL0 `ET_EXEC` ELF64 loader), and `a64_drvhost_run_device` / `drvhost <dev_name>` shell commands.
   - `arch/arm64/hal/uart_mmu.xu` introduces `PTE_SW_MMIO_BORROWED` (bit 56) and `Device-nGnRE` (`MAIR AttrIndx=1` + `UXN`) page-table encoding with safe unmap guards for QEMU `virt` `0x200`-aligned sub-page VirtIO-MMIO BAR slots; `drivers/iommu_msix.xu` and `drivers/drvhost.xu` automatically bind `IOMMU_BACKEND_ARM_SMMU_V3` domains for `IRQ_DOMAIN_ARM_GICV3`.
   - Tested on QEMU `aarch64` (Desktop, Desktop Release, and Mobile Release) across 5 real `virtio-mmio-*` devices (`rng`/`blk1`/`net`/`gpu2d`/`touch`), plus deliberate EL0 Data Abort (`ec=0x24`) on `virtio-mmio-rng` verifying forced MMIO reset (`STATUS=0`), proxy quarantine, SMMUv3 domain destruction, and zero-leak kernel reclaim (`[A64-DRVHOST] ... el=0 iommu=smmuv3 ... crash_quiesce=OK reclaim=OK leak=0 PASS`).
3. **Cross-Three-Tier Shared Protocol `#xuos/xunp` & Daemon `services/xunpd/` (`/apps/XuXunpD.xapp`)**:
   - Aligns `XUNP_OP_{DRV_DISCOVER..CONTINUITY}` (`0x60..0x65`) across `xkernel/channel.xu`, `arch/esp32p4/xunp/xunp.xu`, and `arch/embedded/selftest.xu` (embedded self-test #36 CRC-16 tamper rejection contract check).
   - `xunp/{protocol,frontend,transport_xuos,transport_host}.xu` provides bounded 128 B wire frames (matching kernel `XuChannel`'s 128 B cap), dual CRC-16/CCITT + Castagnoli CRC-32C validation, `profile_embedded` 32-row strip DMA budget enforcement, and cross-device raw block write rejection (`XUNP_ERR_DENIED`); `scripts/check_layering.py` enforces zero kernel imports of `#xuos/xunp` and zero cross-imports among `services/xunpd`, other daemons, and shells (`packages=46, shell_leaks=0`).

## 23. Kernel Capability Service Bus & Live Multi-Process Daemon Cluster (P11.1)

1. **Cross-Arch Kernel Capability Service Registry (`xkernel/service.xu`, `XU_SYS_SVC_*` `0x030000C0..C3`)**:
   - Adds zero-heap `#xuos/xkernel` capability service bus (`SVC_MAX = 16`, 24 B C-ABI `XuSvcInfo`): service processes call `XU_SYS_SVC_REGISTER` (gated by `xuos.sys.service` / `XAPP_CAP_SVC_ADMIN`) binding service name, allowed form-factor mask (`XAPP_SURF_*`), and minimum client capability bits (`XAPP_CAP_*`), receiving a server `accept` `XuChannel` (`RIGHT_READ | RIGHT_WAIT`).
   - Clients initiate handshakes via `XU_SYS_SVC_CONNECT`; the kernel verifies target surface compatibility and client capability subset (denying excess requests and logging `cap_deny` audit events), creates a fresh 1-to-1 `XuChannel` pair, and atomically delivers the server endpoint tagged with trusted caller `app_id` as an `OBJ_CHANNEL` handle over the registration channel (strict lock order: never calls channel primitives while holding `g_svc_lock`).
   - **Automatic Unregister on Exit & Dead-Slot Eviction**: `xkernel/process.xu:proc_exit_internal` cleans up all services registered by the exiting PID (`svc_unregister_by_pid`) before emitting `SIG_PROC_EXITED` WaitSet notifications; `HandleTable.drop()` sweeps remaining registered services; `KERR_PEER_CLOSED` evicts dead slots and returns `KERR_NOT_FOUND`.
2. **Async `.xapp` Multi-Process Spawn & Preemptible Exit Signals**:
   - Extends `proc/user_syscall.xu:proc_sys_spawn` to parse `.xapp` bundle directories directly (enforcing `surface` mask, `min_ram_kib` check, and trust-bundle capability intersection via `xuos.sys.service`), configuring `USER_XEX_STARTINFO_VA` for async `.xex` tasks and backfilling real `pid` and `bootstrap_chan_h` in `sched_user_task_trampoline`.
   - `XU_SYS_WAITSET_WAIT` checks `proc_is_kill_pending()` before blocking and after wakeup, returning `KERR_CANCELED` so daemons inside `WaitSet` event loops terminate immediately on `proc_kill`.
3. **Live 6-PID Resident Multi-Daemon Cluster (`XuHerald` + 5 Concurrent Services, `svcbustest`)**:
   - Upgrades `services/{powerd,portald,lifecycled,displayd,xunpd}/` to dual-mode `.xapp`s: running standalone one-shot self-tests without a `"SERVE"` bootstrap message, or entering a `WaitSet`-driven multi-client loop registering `org.xulang.*` (including privileged endpoint `org.xulang.powerd.ctl` requiring `xuos.sys.power`).
   - `services/herald/` in `"CLUSTER"` mode spawns 5 independent-PID userspace daemons concurrently, verifying `distinct_pids=5`, unauthorized rejection (`-4`) on `org.xulang.powerd.ctl`, 5/5 cross-PID wire round-trips (`SysdMsg` / `SurfaceCommitMsg` / `XunpFrame`), followed by force `proc_kill(powerd, -9)` testing `WaitSet SIG_PROC_EXITED` capture, automatic service unregistration, backoff respawn to a new PID (`new_pid != old_pid`), post-restart RPC recovery, and graceful `"STOP"` zero-leak shutdown.
4. **Static `.bss` Headroom Reclamation (`drivers/z_sim_arena_*.xu`)**:
   - Following `xkernel/z_pool_storage_*.xu`, moves `drv_virtio_st_buf`, driver self-test tables, and 6 large VirtIO simulation tables inside `@xuos/drivers` into a contiguous boot-time PMM arena (`drivers_bind_sim_arena`), reclaiming ~32–40 KiB of static `.bss` for `build/os.elf` (keeping `_kernel_end` under `0x003f4000`) without altering ARM64 or 32-bit target behavior.

## 24. P11.2 Hardware Scanout Compositor Loop: `OBJ_FENCE` + Display Master + RO VMO Zero-Copy

P11.2 upgrades `displayd` from a single-process prototype smoke test into a live multi-process hardware scanout compositor loop backed by explicit kernel Fence synchronization and exclusive Display Master arbitration:

1. **Kernel Sync Object `OBJ_FENCE` (`xkernel/fence.xu`, `FENCE_MAX=32`)**:
   - Adds syscalls `XU_SYS_FENCE_CREATE (0x030000C4)`, `XU_SYS_FENCE_SIGNAL (0x030000C5)`, and `XU_SYS_FENCE_QUERY (0x030000C6)`.
   - **Monotonic Rights Attenuation**: Creators hold `RIGHT_READ | RIGHT_WRITE | RIGHT_WAIT | RIGHT_TRANSFER`; acquire fences sent to `displayd` over `chan_send` and release fences returned to clients are attenuated to read/wait-only handles (no `RIGHT_WRITE`; calling `fence_signal` returns `KERR_ACCESS_DENIED`).
   - **WaitSet Integration**: `xkernel/waitset.xu` adds `WAIT_SRC_FENCE` and signal `SIG_FENCE_SIGNALED (32)`, pushing edge events directly to bound WaitSets when signaled or aborted.
   - **Crash Auto-Abort**: `proc_exit_internal` and `HandleTable.drop()` invoke `fence_abort_by_pid` / `fence_abort_by_ht`, marking unsignaled fences `FENCE_ABORTED` (`error_code = KERR_PEER_CLOSED`) and waking waiters to prevent compositor deadlocks.
2. **Exclusive Display Master (`xkernel/display.xu`, `XU_SYS_DISP_CTL 0x030000C7`)**:
   - Provides `DISP_CTL_ACQUIRE / RELEASE / QUERY` (`XuDisplayInfo` 48 B containing `master_pid`, `master_ht`, `presents`, `dirty_rows`, `scanout_hash`) and initializes mode metadata at boot on x64 (`DISP_BACKEND_LFB_VBE`) and ARM64 (`DISP_BACKEND_VIRTIO_GPU_MMIO`).
   - **Hardware Bypass Blocking**: Whenever `master_ht != 0` and the caller does not match the active master handle table, `XU_SYS_FB_MAP / FB_VMO_CREATE / FB_PRESENT / FB_CURSOR` in `xucore_sys.xu` and `XURING_UI_PRESENT` in `xuring.xu` return `KERR_ACCESS_DENIED`. Mastership releases automatically on `HandleTable.drop()` or process exit.
3. **Multi-PID Hardware Compositing & `comptest` Verification**:
   - `services/displayd/main.xu` (`"SERVE"` mode) acquires Display Master, registers `org.xulang.displayd`, multiplexes up to 8 client connections via `WaitSet`, enforces "forbid RW mapping + read-only RO zero-copy mapping" on client `OBJ_VMO` submissions, executes `fb_blit_vmo_rect` in `z` order, flushes the hardware backbuffer via `display_commit_direct`, and signals read-only `release_fence`s.
   - `shells/embedded/main.xu` runs `COMP-CLI:1` (Cobalt -> Emerald, `Z=1`), `COMP-CLI:2` (Crimson, `Z=5`, overlapping Client 1), and `COMP-CRASH` (deliberately exiting with an unsignaled fence to verify auto-abort and surface cleanup).
   - Kernel command `comptest` (`comp_self_test()` + `XuHerald.xapp "COMP"`) verifies tri-platform core self-tests (including ARM64 `<< 31` and Embedded `<< 38`), reads `display.fb_back_addr()` directly to confirm real hardware pixel Z-order blending (overlap exact pixel `0xFFE11D48`, uncommitted crash client pixels absent), and verifies zero PMM/kernel object leaks.

## 25. P11.3 Persistent Storage, Signed Package Management (`XuPkgD`) & Real Hardware Crash Dumps

1. **AppID-Isolated Persistent VFS & Privileged Mount Scopes (`xkernel/xapp.xu`, `xkernel/vfs.xu`, `xucore/xucore_vfs.xu`)**:
   - Adds fine-grained capability bits: `XAPP_CAP_APP_DATA (1024 / "xuos.vfs.appdata")`, `XAPP_CAP_PKG_ADMIN (2048 / "xuos.pkg.admin")`, and `XAPP_CAP_CRASH_ADMIN (4096 / "xuos.sys.crash")`.
   - Adds three scoped XuFS v3 mounts: `VFS_MNT_APP_SCOPE` (`/data/apps`), `VFS_MNT_CRASH_SCOPE` (`/var/crash`), and `VFS_MNT_PKG_SCOPE` (`/apps`), raising the `xucore_xufs_write` max write offset to 1 MiB (`u64(1048576)`).
   - `vfs_check_path_access` enforces least privilege and path isolation: sandboxed apps holding `xuos.vfs.appdata` may read/write only `/data/apps/<own_app_id>/...` and are denied cross-app reads/writes/deletes; `/apps` writes/deletes require `xuos.pkg.admin` (`xuos.vfs.ro` gets read-only, and `xuos.vfs.rw:/tmp` cannot escape into `/apps`, `/data/apps`, or `/var/crash`); `/var/crash` access and `XU_SYS_CRASH_READ` require `xuos.sys.crash`.
2. **Cross-Arch Hardware Exception Crash Telemetry Ring (`xkernel/crash.xu`, `XU_SYS_CRASH_READ 0x030000C8`, `XU_SYS_VNODE_UNLINK 0x030000B4`)**:
   - Establishes an 8-slot spinlock-protected `XuCrashRecord` (128 B `@repr("C")`) ring buffer in `@xuos/xkernel`, automatically capturing x86_64 (`#PF/#GP/#UD` in `proc/sched.xu` and `proc/user_loader.xu`) and ARM64 (EL0 Data/Instruction Abort in `arch/arm64/proc/proc_arm64.xu`) trap context (PID, arch, vector, RIP/ELR, CR2/FAR, error code, exit code, syscall count, and trusted `app_id`).
   - Unified regression across all three platforms via `xkernel.pkg_and_crash_self_test()` (x64, ARM64 `<< 32`, Embedded `<< 39`), adding only ~1 KiB to kernel `.bss`.
3. **Pure-Xu `#xuos/pkg` Library & Least-Privilege Package Daemon `XuPkgD.xapp`**:
   - Adds platform-independent `@xuos/pkg` (`pkg/{crypto,protocol,runtime_xuos,runtime_host}.xu`), providing pure-Xu FIPS 180-4 SHA-256, Castagnoli CRC-32C, `.xex` header validation, keyed package signing (`SHA256("XUOS-PKG-TRUST-V1:" + ...)`), 64 B `PkgRpcMsg` (`PKG_MAGIC = 0x58504B47`), and checksummed crash-report formatting; `scripts/check_layering.py` enforces zero kernel imports of `#xuos/pkg` and zero cross-daemon coupling.
   - `/apps/XuPkgD.xapp` strictly follows least privilege (declaring only `xuos.vfs.ro`, `xuos.pkg.admin`, `xuos.sys.crash`, and `xuos.sys.service`, deliberately omitting `xuos.vfs.rw:/tmp` and `xuos.vfs.appdata`), providing standalone smoke tests (`[PKGD]`) and `"SERVE"` RPC handling (`INSTALL / VERIFY / RECORD_CRASH / REMOVE / QUERY / SHUTDOWN`).
4. **End-to-End Multi-PID Live Verification (`pkgtest`)**:
   - `XuHerald.xapp` `"PKG"` mode drives `XuPkgD.xapp` through tampered-bundle rejection, signed `/apps/XuPkgDemo.xapp` installation and re-verification, cross-PID `/data/apps/org.xulang.pkgdemo` persistent R/W with cross-app denial, deliberate real `#PF` (`0xDEAD`) crash archival into `/var/crash/pkgd-last.crash` (verifying `XuHerald` without `xuos.sys.crash` is denied with `-4`), clean removal, and zero-file/zero-frame leak teardown.

## 26. P11.4 Real Userspace Network Stack (`XuNetD`) & Cross-Device XUNP Hardware Transport

1. **Exclusive Net Master & Controlled VirtIO-Net L2 Frame Plane (`xkernel/net_master.xu`, `XU_SYS_NET_CTL 0x030000C9`)**:
   - Introduces `XAPP_CAP_NET_ADMIN` (`8192` / `"xuos.net.admin"`) and 48 B `XuNetInfo` C-ABI struct; only daemons holding both `xuos.net.admin` and `xuos.sys.service` may claim hardware NIC mastership (`NET_CTL_ACQUIRE / RELEASE / QUERY / TX_FRAME / RX_FRAME`) for direct VirtIO-Net PCI (x86_64) and VirtIO-Net MMIO (ARM64) L2 frame I/O.
   - **Bypass Blocking & Crash Auto-Release**: Once Net Master is claimed, direct kernel network calls from non-master handle tables (`XU_SYS_NET_TCP_*` / `UDP_*` / `DNS_RESOLVE`, `XURING_OP_NET_TCP`, and POSIX/VFD 25) return `KERR_ACCESS_DENIED (-4)`; `HandleTable.drop()` and `proc_exit_internal()` automatically release mastership on termination.
2. **Pure-Xu Ring-3 Protocol Stack `#xuos/netstack` & Daemon `services/netd/` (`/apps/XuNetD.xapp`)**:
   - Adds platform-independent userspace stack `#xuos/netstack` (`netstack/{protocol,wire,runtime_xuos,runtime_host}.xu`), implementing Ethernet framing, ARP request/reply, ICMP Echo/Reply, RFC 768 UDPv4 checksums, RFC 793 TCPv4 3-way handshake (SYN/SYN-ACK/ACK), segmented TX/RX, ACK advancement, and FIN teardown, plus the 128 B Castagnoli CRC-32C-authenticated `NetdMsg` control protocol.
   - `/apps/XuNetD.xapp` supports standalone smoke testing (`[NETD]`) and `"SERVE"` daemon mode (registering `org.xulang.netd`, requiring `xuos.net.tcp` from clients) while maintaining zero kernel-to-user imports under `check_layering.py` (`shell_leaks=0, cycles=0`).
3. **Real Cross-PID XUNP Network Continuity (`XuHerald -> XuXunpD -> XuNetD -> VirtIO-Net SLIRP`, `netdtest`)**:
   - `xunp/protocol.xu` adds `XUNP_OP_NET_RELAY (0x66)`; `XuXunpD` (holding `xuos.net.tcp` without `xuos.net.admin`) confirms direct `XU_SYS_NET_TCP_HANDLE` is blocked by Net Master and `XU_SYS_NET_CTL` is denied by capability checks, then relays real `XUNP_OP_CONTINUITY` and `XUNP_OP_DISP_STRIP` frames through `XuNetD` over VirtIO-Net L2 (ARP `10.0.2.2`, ICMP, SLIRP `10.0.2.100:8082` TCP loopback, and RFC 768 UDP + 1-bit tamper rejection).
   - `XuHerald.xapp` `"NET"` cluster mode verifies `distinct_pids=3`, unauthorized denial without `xuos.net.tcp`, force-kill of `XuNetD` #1 triggering immediate kernel Net Master + Service Bus cleanup, respawn of `XuNetD` #2 resuming relay, and graceful `"STOP"` zero-leak shutdown (passing on both x86_64 `netdtest` and ARM64 `SYSD (6/6)`).

## 27. P12.1 x86_64 14 MiB Independent Kernel Window & Dynamic W^X / PMM Layout

1. **Physical Address Space Decoupling (`arch/x86_64/linker.ld`)**:
   - Relocates the x86_64 kernel link base from `0x00100000` to 2 MiB-aligned `0x01200000` (`PD0[9]`) and raises the ceiling from `0x00400000` to `0x02000000`, opening a full **14 MiB independent kernel window** (`[0x01200000, 0x02000000)`) and eliminating the 3 MiB ceiling imposed by Linux ELF64 base `[0x00400000, 0x01000000)`.
   - Zero-collision partitioning across `[0x00100000, 0x01200000)`:
     - `[0x00000000, 0x00100000)`: low 1 MiB BIOS/SMP AP trampoline (`0x8000`);
     - `[0x00400000, 0x01000000)`: 12 MiB userspace hole carved in each User PML4 (`user_pd0[2..7]`) for Linux ELF64;
     - `[0x01000000, 0x01040000)`: PMM `refcnt` table for `<= 512 MiB` RAM configs (256 KiB);
     - `[0x01040000, 0x01100000)`: fixed kernel metadata and per-CPU stacks/channels/WinBridge reserved zone (768 KiB);
     - `[0x01100000, 0x01110000)`: PMM bitmap (up to 2 GiB RAM / `524,288` frames = 64 KiB);
     - `[0x01200000, 0x02000000)`: 14 MiB kernel image & static `.bss` window (`KEEP(*(.multiboot))` at file offset `0x1000 < 8192` B).
2. **Dynamic Multi-PD 4 KiB W^X+NX Page Splitting (`hal/x64/vmm.xu`)**:
   - `vmm_init()` no longer hardcodes `pt0`/`pt1`; instead it computes the spanned `k_pd_lo ..= k_pd_hi` range from `_text_start`..`_kernel_end` (up to 16 x 2 MiB `PD`s / 32 MiB), maps `[0, 1 GiB)` initially as Supervisor 2 MiB large pages, then allocates dedicated 4 KiB `PT`s for every kernel-occupied `PD` and enforces exact section permissions via `vmm_kernel_page_flags` (`.text` = RX, `rodata` = RO+NX, `.data`..`_kernel_end` = RW+NX, zero `VMM_PAGE_USER`).
3. **Dynamic PMM Kernel-End & `refcnt` Protection (`hal/x64/idt.xu`)**:
   - `pmm_init()` rounds up `boot_info().xu_kernel_end` to `kernel_end_frame`, enforcing `rsvd >= max(4352 + bitmap_pages, kernel_end_frame)` so E820 `type==1` RAM freeing never touches the high-address kernel image; when RAM exceeds `512 MiB` (`frames > 131072`), `refcnt_base` is placed dynamically page-aligned after `_kernel_end` and included in `rsvd`.
4. **Enhanced Verification (`kwxtest`, `smaptest`, `p6test`)**:
   - `vmm_hardening_self_test()` checks `kbase == 0x01200000`, tail `.bss` page is RW+NX without `USER`, and reports `kwin_free_kib`; `smaptest` and `p6test` respectively check Ring-3 `copy_from_user(0x01200000)` rejection and PMM lock protection of `[0x01200000, _kernel_end)`.
5. **Unified x86_64 Monotonic Timebase (`hal/x64/idt.xu`, `bridge/macos/commpage.xu`, `main.xu`)**:
   - Adds `x64.idt_register_tsc_timebase()` and `x64.mono_ticks_ms()` synced to `commpage_init()`'s calibrated RDTSC base, moving `ArchPlatformOps.op_ticks` / `HalOps.ticks` (`xkernel.hal_ticks()`, `XuRing` `XURING_OP_TIMEOUT`, `vfs_writeback_tick`) onto the same monotonic clock domain as userspace `time.now()` (matching ARM64 `CNTPCT_EL0`), while preserving raw PIT IRQ0 counter `x64.trap_ticks()` for hardware interrupt checks.

## 28. P12.2 ARM64 Preemptive Async Multi-PID Scheduling & Live Daemon Cluster Parity

1. **GICv2 + CNTV EL1 Preemption Timer & Dedicated IRQ Vector (`arch/arm64/hal/uart_mmu.xu`, `arch/arm64/proc/sched_arm64.xu`)**:
   - Retains `VBAR_EL1` synchronous trap entry (`[tpidr_el1, #0]` -> `a64_os_sync_handler`) and adds dedicated `@naked a64_irq_trap_entry` (dispatching via `[tpidr_el1, #8]` -> `a64_os_irq_handler`) and IRQ-enabled EL0 entry path `a64_os_enter_el0_preempt` (`SPSR_EL1 = 0x40`).
   - Configures QEMU `virt` GICv2 (`GICD=0x08000000`, `GICC=0x08010000`) and virtual generic timer `CNTV` (`A64_IRQ_CNTV_PPI = 27`, `A64_TICK_MS = 2`, SGI `A64_IRQ_SGI_RESCHED = 0`), performing context switches only after `gicv2_eoi` and timeslice reload to avoid masking subsequent cross-core/cross-task interrupts.
2. **Per-CPU `TTBR0_EL1` & 24-Slot Async Multi-PID Scheduler (`arch/arm64/hal/uart_mmu.xu`, `arch/arm64/hal/smp_arm64.xu`, `arch/arm64/proc/sched_arm64.xu`)**:
   - Upgrades `g_vmm_active_l0` to per-CPU `[2]u64` slots so CPU0 and CPU1 maintain independent `TTBR0_EL1`, `A64ProcCtx` (`a64_cur_proc()`), and `xkernel.SyscallSessionState` once MMU and PSCI secondary bring-up complete.
   - `sched_arm64.xu` manages 24 `A64AsyncTask` slots (64 KiB PMM EL1 kernel stack per task + `on_cpu` SMP free guard), scheduling async EL0 processes across CPU0+CPU1 via `a64_ap_cpu_init` / `a64_ap_sched_step` and clearing `XEX_CO_FLAG_SQPOLL` on async `.xapp`s to wake directly via SGI/timer.
3. **Event-Driven Blocking Wakeups & `XU_SYS_PROC_*` Parity (`arch/arm64/proc/proc_arm64.xu`, `arch/arm64/proc/vfs_arm64.xu`)**:
   - Implements full `XU_SYS_PROC_SPAWN` / `XU_SYS_PROC_WAIT` / `XU_SYS_PROC_KILL` (including cross-core SGI wakeups and `proc_take_kill` termination redirection) on the async multi-PID path, upgrades `XU_SYS_WAITSET_WAIT` and `XU_SYS_SLEEP_NS` to event-driven blocking via `xkernel.xtask_block_wait`, and guards VMAR allocation and serial/telemetry output with `IrqSpinlock`.
4. **Dual-Core EL0 Preemption & 4 Live `XuHerald` Clusters (`arch/arm64/shell/diag_arm64.xu`, `arch/arm64/shell/diag_stub_arm64.xu`, `scripts/verify_arm64.py`)**:
   - Adds `arm64_run_smp_user_test()` (`[A64-SMP-USER]`: 4 independent `TTBR0_EL1` EL0 workers preempting across CPU0+CPU1 with verified preemption counts and zero PMM leaks) plus 4 live daemon clusters (`CLUSTER` -> `[A64-SVCBUS]`, `COMP` -> `[A64-COMPTEST]` + VirtIO-GPU pixel/Z-order verification, `PKG` -> `[A64-PKGTEST]` + EL0 Data Abort `crash_vec=36` archival, `NET` -> `[A64-NETDTEST]` + `XuXunpD`/`XuNetD` cross-PID restart & TX/RX verification).
   - Preserves clean release stripping via `diag_stub_arm64.xu` and `verify_arm64_release.py` / `verify_arm64_mobile.py` `forbidden_syms`, while `verify_arm64.py` uses pure structured `must_parse_kv` / `must_match_regex` checks (`audit_verify_literals.py --max-literal-hits 0`).

## 29. P12.3 Exclusive Input Master, Authenticated Focused Routing & PID-1 Interactive Session

1. **Exclusive Input Master & HID Bypass Blocking (`xkernel/input_master.xu`, `XU_SYS_INPUT_CTL 0x030000CA`)**:
   - Adds 48 B `XuInputInfo` and 16 B `XuInputEvent` C-ABI structs plus a 32-slot kernel input injection ring with `INPUT_CTL_ACQUIRE / RELEASE / QUERY / INJECT`: `ACQUIRE / RELEASE` checks `XAPP_CAP_INPUT`, while `INJECT` on sandboxed processes requires `XAPP_CAP_SVC_ADMIN` (restricted to privileged supervisors like PID-1 `XuHerald` or unsandboxed self-tests).
   - Once compositor `XuDisplayD` holds Input Master, `XU_SYS_INPUT_POLL`, `XURING_UI_INPUT_POLL` (`xkernel/xuring.xu`), and `/dev/input` (`proc/user_vfs_mm.xu` `VFD_INPUT`) from any other process or handle table return `KERR_ACCESS_DENIED (-4)` and increment `denied_count`; `HandleTable.drop()` and `proc_exit_internal()` release mastership automatically on exit or crash.
2. **Per-Surface Keyed MAC + Encrypted Focused Input Protocol (`#xuos/compositor`, `services/displayd/`)**:
   - `compositor/protocol.xu` adds `COMP_OP_SUBSCRIBE_INPUT (10)`, `COMP_OP_QUERY_INPUT (11)`, and 48 B `InputEventMsg` (12 words), deriving a non-zero 64-bit session key `input_session_key()` per subscribed surface; senders encrypt `[20..40]` (type, surface-local `local_x/y`, key/button, flags) with a SplitMix64 keystream and append a 64-bit MAC (`mac0/mac1`) over `[0..40]` and the session key, while receivers strictly check monotonic `seq` and MAC—rejecting any 1-bit ciphertext flip or wrong key.
   - `XuDisplayD`'s event loop holds both Display Master and Input Master, hit-tests visible surfaces by `Z`-order to compute pointer/touch targets and surface-local coordinates, sends encrypted `COMP_IN_FOCUS_LOST` / `COMP_IN_FOCUS_GAINED` on focus changes, routes `KEY_DOWN/UP` exclusively to the currently focused surface, and clears focus on surface disconnect/destruction or fence abort to prevent keystroke leakage.
3. **PID-1 `XuHerald` Supervised Sessions & Tri-Platform Diagnostics (`shells/embedded/`, `services/herald/`, `inputtest`)**:
   - `XuEmbedded.xapp` adds interactive session roles `SESS-BG`, `SESS-SHELL1`, and `SESS-SHELL2`; `XuHerald.xapp` `"SESSION"` orchestrates 4 independent PIDs (`XuDisplayD` + `SESS-BG` + `SESS-SHELL1` -> `boom\n` triggering exit code `88`, caught via `WaitSet SIG_PROC_EXITED`, spawning `SESS-SHELL2`), verifying full HID bypass denial, Z-order focus switching, exact local coordinate projection, keyboard/mouse isolation, 1-bit tamper & wrong-key rejection, and zero-leak shutdown.
   - Adds kernel command `inputtest` (`input_session_self_test()`, `NUM_DIAG_SHELL_CMDS = 148`), ARM64 `arm64_input_session_live_test()` (`LIVE-CLUSTERS (5/5): PASS`), and tri-platform `input_master_self_test()` (ARM64 `<< 34`, Embedded `<< 41`), gated by pure structured KV/regex checks in `verify_qemu.py` / `verify_arm64.py` and stripped in release builds.

## 30. P12.4 Full-Featured Userspace Network (DHCPv4/DNS/Encrypted XUNP) & Exclusive XuAudioD Mixing

1. **Exclusive Audio Master & Kernel Bypass Blocking (`xkernel/audio_master.xu`, `XU_SYS_AUD_CTL 0x030000CB`)**:
   - Adds 48 B `XuAudioInfo` C-ABI struct and `AUD_CTL_ACQUIRE / RELEASE / QUERY / WRITE_PCM / HW_CTL` gated by `XAPP_CAP_AUDIO_ADMIN` (`xuos.audio.admin`, `"1 << 14"`); once `XuAudioD` claims exclusive Audio Master, even processes holding `xuos.audio.out` are blocked from direct `XU_SYS_AUDIO_WRITE` / `XU_SYS_AUDIO_CTL` (`KERR_ACCESS_DENIED (-4)` + `denied_count++`), with automatic release on process exit or `HandleTable.drop()`. `AUD_CTL_WRITE_PCM` records an FNV-1a 64-bit `pcm_hash` and write stats.
2. **`#xuos/audio` & `XuAudioD` Multi-Stream RO-VMO Mixing Daemon (`audio/`, `services/audiod/`)**:
   - 128 B `@repr("C") AudMsg` protocol carries Castagnoli CRC-32C with 1-bit tamper rejection; clients submit read-only audio VMOs (`Right::READ | MAP | TRANSFER`), which `XuAudioD` verifies are non-writable, maps, mixes with per-stream gain and master volume in an `i32` accumulator with saturation clamping (`-32768..32767`), and outputs to AC97 PCI / VirtIO-Snd hardware via `AUD_CTL_WRITE_PCM`. `XuHerald` `"AUDIO"` orchestrates `XuAudioD` + 2 independent clients verifying bypass denial, RO-VMO enforcement, master volume control, and saturated hardware mix hashing.
3. **Full-Featured Userspace Networking (RFC 2131 DHCPv4, RFC 1035 DNS Cache, ML-KEM-768 + ChaCha20-Poly1305 XUNP Tunnel)**:
   - `netstack/wire.xu` adds a real RFC 2131 DHCP Discover/Offer/Request/Ack + renewal FSM and RFC 1035 DNS query/response codec (supporting `0xC0 0x0C` pointer compression, negative RCODE rejection, and a 4-slot local cache in `XuNetD`).
   - `netstack/crypto_tunnel.xu` negotiates session keys via `#crypto/mlkem` ML-KEM-768 (with implicit-rejection probes) + `#crypto/sha256` `sum256_bytes`, and encrypts/authenticates every `XUNP` payload with `#crypto/chacha20poly1305` AEAD carrying a 24 B `XSEC` AAD and monotonic anti-replay sequence numbers—rejecting any 1-bit ciphertext tamper or replayed packet.
4. **Cross-Arch Builds, Static Gates & QEMU End-to-End Verification**:
   - Adds kernel command `audiotest` (`audio_daemon_self_test()`, `NUM_DIAG_SHELL_CMDS = 149`), ARM64 `arm64_audio_daemon_live_test()` (`LIVE-CLUSTERS (6/6): PASS`), and tri-platform `audio_master_self_test()` (ARM64 `<< 35`, Embedded `<< 42`), attaches `AC97` audio in x64 QEMU, and passes all static gates (`check_layering.py`, `check_versions.py`, `audit_verify_literals.py --max-literal-hits 0`, `module_versions.py`, `check_git_hygiene.py`) plus all 6 QEMU end-to-end suites.

## 31. Full-Stack Memory Safety & Isolation Hardening (P0/P1/P2)

1. **Lock-Order DAG & Deadlock-Free Concurrency Invariants**:
   - Establishes a kernel-wide monotonic lock-order DAG: `Driver/Object -> HandleTable -> VMM -> PMM` (strictly forbidding reverse-order acquisition, and forbidding holding any spinlock across SMP TLB shootdown IPIs or blocking waits). Both ARM64 (`g_vmm_lock`) and x86_64 (`VmmState.lock` / `g_pmm_lock`) unlink/clear PTEs first, drop locks, and then execute cross-core TLB invalidation and deferred frame reclamation.
   - `drivers/storage/blk.xu`, `drivers/storage/nvme.xu`, `drivers/entropy/rng.xu`, `drivers/net/virtio_net.xu`, `drivers/display/vgpu.xu`, `drivers/fs/v9p.xu`, and `arch/arm64/drivers/virtio_arm64.xu` add lock protection, bounds clamping (`used.len <= chunk`), BAR/MMIO physical window validation, and pre-teardown DMA quiescing across MMIO transfers, descriptor rings, and status queries.
2. **Dual-Arch Page-Table Hardening & Software PTE Protection Bits**:
   - **x86_64 (`hal/x64/vmm.xu`, `proc/core_user.xu`, `hal/x64/harden.xu`)**:
     - Enables `VMM_PAGE_RO_LOCKED (bit 11)` (forbidding `vmm_protect_page` from upgrading to writable), `VMM_PAGE_DMA_PINNED (bit 52)` (preventing ordinary `vmm_unmap_and_free_range` from freeing DMA-pinned pages, allowing reclamation only via `vmm_unmap_and_free_range_force`), and `VMM_PAGE_MMIO_BORROWED`;
     - Marks low 2 MiB (including page 0) Supervisor + `VMM_PAGE_NX` by default, and locks `0x8000` `NX` via `vmm_lock_ap_trampoline_nx()` once AP bring-up completes;
     - Enforces `(err & 0x3B) != 3` on `#PF` CoW splits to reject `PK`/`ID`/`RSVD` violations while preserving PKU keys (`0x7800000000000000`) on PTE updates; `harden_rdpkru` / `harden_wrpkru` check `vmm_pku_enabled()` first.
   - **ARM64 (`arch/arm64/hal/uart_mmu.xu`, `arch/arm64/shell/xex_arm64.xu`)**:
     - Switches user processes via `L2_KERN_ONLY_PA` devoid of legacy L3 tables, isolating boot page tables from EL0 private `L0[1..511]`;
     - Enforces software bits `PTE_SW_RO_LOCKED (bit 58)` and `PTE_SW_DMA_PINNED (bit 57)` with `protect`/`unmap` parity to x64;
     - `is_valid_user_buf_ex(addr, len, for_write)` validates active TTBR0 PTE presence, EL0 permissions, and writable flags page by page.
3. **Batched TLB Shootdown & Deferred PMM Frame Reclamation**:
   - `vmm_unmap_take_batch` + `vmm_flush_tlb_and_free_batch` strictly execute the three-phase protocol ("clear PTE -> local `invlpg`/ASID flush + SMP TLB shootdown IPI -> return frames to `pmm_free_frame`"), eliminating dangling physical frame reuse while still cached in local or remote TLBs.
4. **SQPOLL Cross-Core Context Isolation & Handle Lifetime Hardening**:
   - `XuRingSlot` snapshots the bound process's `owner_aspace` and `owner_session` (`syscall_session_snapshot`); `xuring_poll_sqpoll_once` validates and switches/restores the target address space (`user_arch_enter_target_aspace` / `a64_enter_target_aspace` returning `KERR_ACCESS_DENIED` on unknown physical addresses) and capability session before AP polling, while `xuring_drain_claimed` copies SQEs onto the kernel stack before validating opcodes and reserved fields to close TOCTOU windows.
   - `xkernel/syscall.xu` uses atomic `HandleTable` `retain`/`release` refcounting across all paths (preventing concurrent-close UAF); `xucore_export_vmar_ctl_for`, `xuring`, `nt_env`, `block_fs`, `http_client`, `commpage`, and `esp32p4` (`psram_p4`, `hw_sys_psram_p4`, `util_p4`) add `u64`/`i32` overflow, truncation, and buffer bounds checks.
5. **Regression Tests & Static Gate Closure**:
   - x86_64 `sechardentest` expands to 14 checks (`[SECHARDEN-MM] klow_nx=OK ro_lock=OK dma_pin=OK aspace_iso=OK leak=0` and `[SECHARDEN] checks=14/14`); ARM64 adds `arm64_sec_harden_test()` (`[A64-SECHARDEN] konly_l2=OK ro_lock=OK dma_pin=OK aspace_iso=OK ubuf_pte=OK leak=0`);
   - `verify_qemu.py` and `verify_arm64.py` validate via pure structured `must_parse_kv`, maintaining `audit_verify_literals.py --max-literal-hits 0` and all 7 static gates passing.
6. **Round-2 SMP Concurrency & Bounds Hardening (R2-01..R2-05)**:
   - **ARM64 `L3` Batch-Free OOB Panic Root-Cause Fix (`arch/arm64/hal/uart_mmu.xu`)**: Adds `vmm_destroy_push_free()` flushing immediately with `dsb sy + isb` when `fcnt == 64`, eliminating the intermittent `_runtime_core_missing_index_panic (kind=1)` caused when `vmm_destroy_user_pml4()` reached `fcnt == 63 -> 64` at an `L3` boundary and wrote the next leaf into `free_pas[64]`.
   - **Handle Retention Across Blocking & DriverHost Syscalls (`xkernel/syscall.xu`, `proc/user_syscall.xu`, `arch/arm64/proc/proc_arm64.xu`, `arch/arm64/proc/drvhost_arm64.xu`)**: Adds `syscall_resolve_{waitset,waitset_write,proc,drvhost}_retain`, ensuring `XU_SYS_PROC_WAIT`, `XU_SYS_WAITSET_WAIT`, and all `drv_sys_*`/`a64_drv_sys_*` hold strong references across sleeps and every return path with paired `cap_release_object`.
   - **ARM64 Scheduler Reap / Lock Protocol & Bounds Clamping (`arch/arm64/proc/{sched,proc,guest,vfs}_arm64.xu`, `proc/user_vfs_mm.xu`, `fs/xufs.xu`)**: Unifies `a64_sched_reap_user_by_pid` and `a64_sched_wait_user` to verify `pid/owns_l0/done/on_cpu` and unlink slots atomically under `g_a64_sched_lock`, upgrades `g_vmar_lock` to `sync.IrqSpinlock`, and adds IRQ-safe locks plus `47B`/`XUFS_MAX_NAME` bounds clamping across `a64_demand_page_allowed`, `g_a64_app_cap_buf`, `g_xur_tmp_dirs`, `g_last_ipc_reply`/`g_sys_locale`, and `XuFS` metadata stats.
   - **`NET-LIVE` Restart Transient Tolerance & Round-2 Regressions (`netstack/runtime_xuos.xu`, `services/{netd,herald}/main.xu`)**: Adds RX queue draining + 3 retries to `netstack_icmp_ping`, lazy re-probe in `NETD_OP_PING` when `arp_ok`/`icmp_ok` are unready, and `2500`-tick wait window in `herald_xunp_net_relay`; `arm64_sec_harden_test()` adds deterministic `63+2`-page cross-`L3` `l3_batch_64=OK` regression, and `sechardentest` expands to `checks=15/15` (verifying `48B+` `app_id` clamping and `WaitSet` `retain/close/release` zero-leak invariants).
