# XuOS Cross-Ecosystem Driver Compatibility & Bottom-Up Windows Environment Architecture

> **Scope Statement**: Together with [DRIVER_MANAGEMENT_ARCHITECTURE.en.md](DRIVER_MANAGEMENT_ARCHITECTURE.en.md), this specification defines the **Linux / Windows / macOS tri-ecosystem driver compatibility model** layered atop `XuDF` and the **bottom-up Windows execution environment (NT Object Manager / DosDevices drive-letter mapping / Registry / PE32+ user-mode and `.sys` miniport driver host)**.

---

## 1. Cross-Ecosystem Driver Compatibility Analysis & Tiered Strategy

To maximize reuse of existing Linux, Windows, and macOS driver assets on XuOS while minimizing duplicated implementation, heterogeneous monolithic-kernel Ring-0 ABIs must not be forced directly into the XuOS kernel:

| Ecosystem | Native Driver Model | Direct Ring-0 Execution Viable? | XuOS Compatibility Positioning & Optimal Path |
| :--- | :--- | :--- | :--- |
| **Linux** | `.ko` (LKM; no stable internal ABI; tightly coupled to kernel-version struct offsets, RCU, and softirqs) | No (binary-fragile and directly pollutes the kernel) | **Source-level LinuxKPI + Ring-3 `DriverHost` (`libxudf_abi`)**: Abstracts Linux internal layout churn and reuses source drivers calling `pci_iomap` / `dma_alloc_coherent` / `request_irq` / `blk_mq` / `net_device` |
| **Windows** | `.sys` (WDM / KMDF / NDIS / StorPort; PE32+ format with `ntoskrnl.exe` IAT) | Not recommended in Ring-0 (WDM assumes Windows virtual memory and IRQL models) | **PE32+ `.sys` Miniport / UMDF-like Ring-3 `WinDrvHost` + IAT Bridge**: Intercepts `IoCreateDevice` / `IoCreateSymbolicLink` / `MmMapIoSpace` / `MmAllocateContiguousMemory`, confining hardware access inside `DriverHost` Ring-3 capability boundaries |
| **macOS** | IOKit KEXT (legacy) / DriverKit `.dext` (modern; Mach IPC user-mode drivers) | `.dext` aligns naturally | **Ring-3 DriverKit Host + Synchronized IOKit View**: Natively maps onto `XuChannel` / `MachPort` + `WaitSet` interrupts while physical topology remains registered by `XuDF` and projected into the `IOKit` registry |

### Unified Three-Tier Compatibility Architecture

```text
+-----------------------------------------------------------------------------+
| Tier 3: Cross-Ecosystem Runtime & Environment Layer                         |
|   - Linux  : /dev/*, /sys/devices/*, ELF64 + musl                           |
|   - macOS  : IOKit Registry, Mach Port / Kqueue / APFS, Mach-O              |
|   - Windows: \Device\*, \??\C:..Z:, Registry, Win64 PE32+ (.exe/.sys)       |
+-----------------------------------------------------------------------------+
| Tier 2: User-Mode Ecosystem DriverHosts (`DriverHost` + Frozen `libxudf_abi`)|
|   - `LinuxKPI` Shim   | `WinDrvHost` (.sys Miniport IAT) | `DriverKit`      |
|   - `MmioVmoHandle`(UC) + `DmaVmoHandle` + `WaitSet.bind_irq` + `ClassProxy`|
+-----------------------------------------------------------------------------+
| Tier 1: `#xuos/drivers` (XuDF) + `#xuos/xkernel` (VFS / Vmo / WaitSet)      |
|   - `DevMgr` (DeviceTree / Bus / IRQ) + `ClassOps` (Blk/Net/Disp/...)       |
|   - `DriverHost` Fail-Closed Boundary Arbitration, Watchdog, Crash Isolation|
+-----------------------------------------------------------------------------+
```

---

## 2. Bottom-Up Simulated Windows Environment Architecture

Windows compatibility goes beyond high-level string substitution and is wired **genuinely end-to-end from the bottom up**:

1. **Hardware Driver Class Layer (`XuDF ClassOps`)**:
   - `blk[0]` = `vda` (VirtIO-Blk / XuFS)
   - `blk[1]` = `nvme0n1` (NVMe / FAT32)
   - `blk[2]` = `sda` (AHCI / ext2)
   - `char[0]` = `ttyS0` (UART 16550)
2. **Cross-Architecture Unified Volume Table (`xkernel/vfs.xu` `VfsVolumeDesc`)**:
   - Binds each `XuDF` block device index, mount prefix, filesystem backend type (FAT32/ext2/XuFS/9P), total sector count, read-only/read-write attributes, and volume serial number together.
3. **Per-OS, Per-Architecture Isolated Container Roots (Windows / Linux / macOS) & NT DosDevices**:
   - Each guest OS receives a dedicated per-architecture root container so writes or runtime state cannot pollute the XuOS host `/` (ARM64 reserves `/windows/arm64`, `/linux/arm64`, and `/macos/arm64`):
     - **Windows**: `/windows/<arch>/<letter>` (on x86_64: `/windows/x64/<letter>`)
     - **Linux**: `/linux/<arch>` (on x86_64, guests see `/linux/x64` as `/`; all writes stay within `/linux/x64/...`, read-only `/etc/*` and `/bin/*` fall back to the host when not overridden in the container, and `/dev`, `/proc`, `/Volumes`, `/hostshare`, `/windows`, `/linux`, and `/macos` namespaces pass through directly)
     - **macOS**: `/macos/<arch>` (on x86_64, guests see `/macos/x64` as `/`; likewise follows container write isolation and read-only `/etc`/`/bin` fallback)
   - `\Device\Harddisk0\DR0` -> `\\.\PhysicalDrive0` -> `XuDF blk[0]`
   - `\Device\Harddisk1\DR1` -> `\\.\PhysicalDrive1` -> `XuDF blk[1]`
   - `\Device\Harddisk2\DR2` -> `\\.\PhysicalDrive2` -> `XuDF blk[2]`
   - `\Device\HarddiskVolume1` -> `\??\C:` -> `/windows/x64/c` (writable NTFS system drive container view backed persistently by XuFS, `C:\Temp -> /windows/x64/c/Temp`; `C:\Windows\System32\etc\*` falls back read-only to `/etc/*` and must never pollute the read-only XuOS `/`)
   - `\Device\HarddiskVolume2` -> `\??\D:` -> `/windows/x64/d` (directly backed by real NVMe FAT32 partition via `VFS_BACKEND_FAT32`)
   - `\Device\HarddiskVolume3` -> `\??\E:` -> `/windows/x64/e` (directly backed by real AHCI ext2 partition via `VFS_BACKEND_EXT2`)
   - `\Device\Xu9PShare` -> `\??\H:` -> `/windows/x64/h` (directly backed by VirtIO-9P host share via `VFS_BACKEND_V9P`)
   - `\Device\XuRootFs` -> `\??\Z:` -> `/windows/x64/z` (read-only `VFS_BACKEND_BIND -> "/"`, exposing the full XuOS POSIX root view)
   - Dynamic drive letters (e.g. `DefineDosDeviceA("M:", "/dir")` / `winmount M: /dir`) automatically register `/windows/x64/m` with `VFS_BACKEND_BIND -> /dir`, keeping Windows and POSIX `ls /windows/x64` views fully consistent
   - `\Device\Null` -> `\\.\NUL`; `\Device\ConDrv` -> `\\.\CON`; `\Device\Serial0` -> `\\.\COM1`
4. **Windows Semantic Alignment**:
   - Uniformly parses 6 path forms (`C:\...`, `D:rel` per-drive working directory, `\abs`, `rel`, `\\.\PhysicalDriveN` / `\\?\C:\...`, `\??\*` / `\Device\*`), clamping `..` strictly within the drive root to prevent traversal escapes while preserving `/` prefix pass-through for backward compatibility with mixed-path binaries.
   - Performs on-demand ASCII case-folding directory lookups on case-sensitive underlying filesystems (ext2 / XuFS), e.g., `E:\HELLO.TXT` -> `/windows/x64/e/hello.txt`.
   - Provides zero-heap UTF-16LE (`*W`) <-> UTF-8 conversion, a Windows environment block (`SystemDrive=C:`, `SystemRoot=C:\Windows`, `TEMP=C:\Temp`, `PATH=...`), and a lightweight registry (`HKLM\SYSTEM\MountedDevices`, etc.).
5. **Ring-3 Driver Integration**:
   - The PE32+ `.sys` miniport host (`bridge/windows/win_drvhost.xu`) can register device objects and symbolic links directly into `\Device\*` and `\??\*` via `IoCreateDevice` and `IoCreateSymbolicLink`, while remaining constrained by `DriverHost` MMIO, DMA, PCI config, and IRQ capability boundaries.

---

## 3. x86_64 Fixed Kernel Supervisor Table Layout (`[0x0100_0000, 0x0110_0000)`)

To ensure the x86_64 link assertion `_kernel_end <= 0x00400000` retains ample static headroom, `hal/mm/pmm.xu` sets `PMM_RESERVED_FRAMES` to `4352` (reserving `[0x0000_0000, 0x0110_0000)`, where `0x0100_0000..0x0110_0000` is zero-initialized by `pmm_init()` and mapped supervisor-only by `vmm.xu`):

| Physical Address Range | Size | Purpose |
| :--- | :--- | :--- |
| `0x0100_0000 .. 0x0104_0000` | 256 KiB | `PMM` page frame reference counts (`pmm_refcnt_ptr`) |
| `0x0104_0000 .. 0x0105_0000` | 64 KiB | `VMM` PCID/ASID generation table (`vmm_asid_gen_ptr`) |
| `0x0105_0000 .. 0x0105_E000` | 56 KiB | `proc` VFS telemetry/IO scratch buffer (`vproc_buf_ptr`) |
| `0x0105_E000 .. 0x0108_0000` | 136 KiB | `exec_vfs` directory enumeration slots (`dir_slot_at`) |
| `0x0108_0000 .. 0x0109_0000` | 64 KiB | Mach Port table (`mach_port_at`, ~41 KiB) |
| `0x0109_0000 .. 0x0109_8000` | 32 KiB | 9P2000.L open file slots (`v9p_slot_at`, ~16.5 KiB) |
| `0x0109_8000 .. 0x010A_0000` | 32 KiB | User pipe pool (`user_pipe_at`, ~16 KiB) |
| `0x010A_0000 .. 0x010B_0000` | 64 KiB | Windows NT Object Manager / DosDevices / Registry (`nt_env.xu`) |
| `0x010B_0000 .. 0x010C_0000` | 64 KiB | Windows `.sys` Miniport DriverHost state table (`win_drvhost.xu`) |
| `0x010C_0000 .. 0x010D_0000` | 64 KiB | Ring-0 user-trap kernel stack & child process stack (`user_kstack` + `child_kstack`) |
| `0x010D_0000 .. 0x010D_4000` | 16 KiB | IST1 double-fault kernel stack (`DF_IST1_STACK_BASE`, `proc/user_core.xu`) |
| `0x010D_4000 .. 0x010D_8000` | 16 KiB | SMP scheduler task stacks (`SMP_SCHED_STACKS_BASE`, `hal/cpu/smp.xu`) |
| `0x010D_8000 .. 0x010E_0000` | 32 KiB | USB xHCI ring & context DMA pages (`XHCI_*_PHYS`, `drivers/bus/xhci.xu`) |
| `0x010E_0000 .. 0x010E_4000` | 16 KiB | SMP AP boot kernel stack (`AP_STACK_BASE`, `hal/cpu/smp.xu`) |
| `0x010E_4000 .. 0x010E_8000` | 16 KiB | VirtIO-GPU scanout framebuffer (`VGPU_FB_PHYS_BASE`, `drivers/display/vgpu.xu`) |
| `0x010E_8000 .. 0x0110_0000` | 96 KiB | Reserved expansion region |

---

## 4. AArch64 Multi-Ecosystem Guest Execution & Native `.xex` Isolation Model

`arch/arm64/guest_arm64.xu` and `arch/arm64/uart_mmu.xu` provide AArch64 parity with x86_64 for cross-ecosystem binary loading and container root isolation while strictly preserving host pass-through semantics for native XuOS `.xex`/`.xapp` binaries:

1. **Native `.xex`/`.xapp` (`guest_abi = 0`)**:
   - Continues to be loaded and scheduled by `arch/arm64/proc_arm64.xu` with direct access to XuOS host `/tmp`, `/etc`, `/Volumes`, `/windows/arm64/*`, `/linux/arm64/*`, and `/macos/arm64/*`, without coupling to any foreign drive-letter mapping or `chroot`.
2. **Linux ARM64 ELF64 (`guest_abi = 1`)**:
   - Loads `EM_AARCH64` `ET_EXEC`/`ET_DYN` (64 KiB ASLR + `PT_GNU_RELRO` RO+NX) and bridges generic `x8` Linux AArch64 syscalls; root is isolated at `/linux/arm64`, writes stay strictly inside the container, and `/etc/*` and `/bin/*` fall back read-only to the host with container-first precedence.
3. **macOS Apple Silicon Mach-O (`guest_abi = 2`)**:
   - Allocates dedicated `L1_0[2..511]` page-table entries per process in `vmm_create_user_pml4()` to map `0x100000000+` Mach-O segments, resolves `LC_DYLD_CHAINED_FIXUPS`, locks `__DATA_CONST` RO+NX, and bridges BSD syscalls via `svc #0x80` (`x16` syscall number + `SPSR_EL1.C` carry error reporting); root is isolated at `/macos/arm64`.
4. **Windows ARM64 PE32+ (`guest_abi = 3`)**:
   - Loads `0xAA64` PE32+ binaries (64 KiB ASLR + `.reloc` `DIR64` relocations + `USER_WIN_TRAMP_VA` 16B `svc #0` trampolines + `kernel32.dll` RO-IAT freeze) and maps drive letters to `/windows/arm64/{c,d,e,z}` (`C:` writable XuFS container, `D:` writable FAT32 `/Volumes/NVMe`, `E:` writable ext2 `/Volumes/SATA` with case-folding reads, `Z:` read-only host `/`).
