<p align="center">
  <a href="https://os.xulang.org"><img src="https://xulang.org/xu_classic.svg" alt="XUOS Logo" width="88" height="88"></a>
</p>

<h1 align="center">XUOS</h1>

<p align="center">
  <b>Freestanding Zero-GC Capability Microkernel Operating System Written in Xu</b><br>
  <sub>One 6-layer codebase targeting Desktop, Mobile, Server, and Embedded hardware — x86_64, AArch64, ESP32-P4, RISC-V 32, and Cortex-M4.</sub>
</p>

<p align="center">
  <b>English</b> | <a href="README.zh-CN.md">简体中文</a>
</p>

<p align="center">
  <a href="https://github.com/xulang-org/xuos/releases"><img src="https://img.shields.io/github/v/release/xulang-org/xuos?label=Release&color=0284c7" alt="Release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Xu_Commercial_1.0-blue.svg" alt="License"></a>
  <a href="https://os.xulang.org"><img src="https://img.shields.io/badge/Homepage-os.xulang.org-rose" alt="Homepage"></a>
  <a href="https://github.com/xulang-org/xu"><img src="https://img.shields.io/badge/Toolchain-Xu%20v0.19.0%2B-amber" alt="Xu v0.19.0+"></a>
  <a href="#supported-targets--profiles"><img src="https://img.shields.io/badge/Targets-x86__64%20%C2%B7%20AArch64%20%C2%B7%20ESP32--P4%20%C2%B7%20RV32%20%C2%B7%20Cortex--M4-6366f1" alt="Targets"></a>
</p>

---

**XUOS** (`xuos`, `v0.65.2`) is a multi-architecture capability microkernel operating system built in **Xu (`Xu v0.19.0+`, `--profile=freestanding`)** with no garbage collector, no external kernel runtime dependencies, and strict compiler-enforced package boundaries across 261 `.xu` source files and 46 physical packages.

The kernel (`@xuos/xkernel`, `@xuos/proc`, `@xuos/hal`, `@xuos/drivers`) provides capability-scoped objects (`HandleTable`, `Vmo`, `XuChannel`, `WaitSet`, `XuRing` SQPOLL, `DmaFence`, `IommuDomain`), while 9 isolated userspace `.xapp` system daemons governed by **PID-1 `XuHerald`** host compositing, networking, cross-device XUNP transport, package lifecycle, audio mixing, power, and portal policy enforcement outside Ring 0 / EL1.

## Supported Targets & Profiles

| Target | Architecture & Mode | Runtime Highlights | Verification Command |
| :--- | :--- | :--- | :--- |
| **`x64-none`** | x86_64 Long Mode (SMP 2, `128M`) | 14 MiB kernel window (`[18M, 32M)`), SMEP/SMAP/UMIP/PKU/XSAVE, MSI-X, VirtIO 1.0 + e1000e/VMXNET3 + NVMe + AHCI + xHCI, 60-subsystem QEMU suite + release build | `make verify` / `make verify-release` |
| **`arm64-none`** | AArch64 EL1/EL0 (`virt`, SMP 2, `512M`) | 48-bit 4 KiB MMU, GICv2/GICv3 preemption, per-CPU `TTBR0` & kernel stack, SMMUv3 proxy, PCIe xHCI/SVGA3/e1000e/VMXNET3, EL0 `.xex`/`.xapp` + Linux/macOS/Windows ARM64 guests (`desktop` & `mobile` profiles) | `make verify-arm64` / `make verify-arm64-release` / `make verify-arm64-mobile` |
| **`esp32p4`** | Dual-Core RISC-V (`esp32p4`, rev 3.x) | CLIC interrupts, 1 ms `SYSTIMER` preemption, CPU1 SMP wakeup, optional ESP-IDF `xuos_kernel` + `freertos` replacement components | `make check-esp32p4` / `make esp32p4` |
| **`rv32-none`** | 32-bit RISC-V (`virt`) | Cooperative & preemptive scheduler, PMP hardware domain table compilation, `xkernel` core self-tests | `make verify-embedded` |
| **`thumb-none`** | ARM Cortex-M4 (`mps2-an386`) | MPU domain compilation (`<= 8` regions), `xkernel` core self-tests | `make verify-embedded` |

## 6-Layer Architecture & Package Layout

Dependency direction flows strictly top-down (`Layer 5 -> Layer 0`) and is enforced at build time by [`scripts/check_layering.py`](scripts/check_layering.py) (`0` cycles, `0` lower-layer inversions, `0` cross-arch leaks, `0` shell leaks):

| Layer | Paths & Packages | Responsibilities |
| :--- | :--- | :--- |
| **Layer 0: Boot & Entry** | `main.xu`, `arch/{x86_64,arm64,esp32p4,qemu32,embedded}/` | Architecture boot glue, linker scripts, assembly traps, AArch64 EL1/EL0 & embedded board runners |
| **Layer 1: HAL Substrate** | `hal/{arch.xu,pmm/,x64/}` | `ArchPlatformOps`/`ArchUserOps` contract, shared 2 GiB frame allocator (`pmm`), x64 IDT/APIC/VMM/XSAVE/PKU/WKdm |
| **Layer 2: Unified Drivers (`XuDF`)** | `drivers/`, `libxudf/` | 42 freestanding zero-heap modules (`0` `#hal` imports): `DevMgr`, `ClassOps`, `DriverHost` registry, VirtIO 1.0/1.2/1.3, NVMe, AHCI, xHCI, IOMMU/SMMU, CXL, SR-IOV; C ABI `libxudf` for Ring 3 / EL0 DriverHosts |
| **Layer 3: Microkernel & Process** | `xkernel/`, `fs/`, `net/`, `xucore/`, `proc/` | Capability objects (`OwnedFrame`, `Vmo`, `HandleTable`, `XuChannel`, `WaitSet`, `XuRing`, `DmaFence`), `XuFS` CRC32C FS, sockets, cross-arch syscall dispatch (`#xuos/xucore`), SMP Ring 3 scheduler & loaders |
| **Layer 4: Bridges & Userspace SDKs** | `bridge/{macos,windows}/`, `surfaces/`, `sys/`, `sysd/`, `xdf/`, `compositor/`, `netstack/`, `pkg/`, `audio/`, `xunp/` | Darwin/XNU & Windows/NT execution bridges, test/negotiation surface contract (`surfaces/` stripped in release builds), and domain userspace packages (`#xuos/sys`, `#xuos/xdf`, `#xuos/netstack`, `#xuos/xunp`, etc.) |
| **Layer 5: Daemons, Shells & Apps** | `services/`, `shells/`, `apps/`, `shell/` | 9 `.xapp` system daemons, `XuMobile` & `XuEmbedded` form-factor shells, native desktop `.xapp` studio apps, and Ring 0/EL1 diagnostic shell (`shell/diag_cmds.xu` stripped in release builds) |

## Userspace Services, Shells & Compatibility

### 9 Isolated `.xapp` Daemons (`services/`)

Supervised by **PID-1 `XuHerald`** (`services/herald/`) with ACL-enforced Service Bus lookups, backoff restart supervision, and automatic resource/mastership reclamation on crash:

- **`XuDisplayD`** (`services/displayd/`): Holds the exclusive Display Master and exclusive Input Master, composites multi-client VMO surfaces synchronized via `DmaFence`, and routes encrypted/MAC-authenticated keyboard, mouse, and touch events by visible Z-order focus.
- **`XuNetD`** (`services/netd/`): Holds the exclusive Net Master over raw VirtIO-Net frames, providing ARP, ICMP, DHCPv4 lease/renewal, RFC 1035 DNS caching, TCPv4, and UDPv4 sockets for userspace clients.
- **`XuXunpD`** (`services/xunpd/`): Cross-device XUNP v1 transport daemon supporting frame CRC-16 validation, device capability routing, and authenticated/encrypted tunnels (ML-KEM-768 + ChaCha20-Poly1305 AEAD).
- **`XuPkgD`** (`services/pkgd/`): Verifies signed `.xapp` bundles (`manifest.xun` + SHA-256), manages AppID-isolated persistent `/data/apps/<id>/` storage, and collects hardware crash dumps under `XAPP_CAP_CRASH_ADMIN`.
- **`XuAudioD`** (`services/audiod/`): Holds the exclusive Audio Master (`XU_SYS_AUD_CTL`), mixes per-client Read-Only VMO PCM streams with CRC verification, and drives AC97 / VirtIO-Snd hardware output.
- **`XuLifecycleD`**, **`XuPowerD`**, **`XuPortalD`**: Advisory memory/pressure lifecycle governance, thermal/OPP sleep state arbitration, and session-scoped storage/hardware capability portal brokerage.

### Native `.xapp` Applications & Guest Personalities

- **Native `.xapp` Suite (`apps/`, `shells/`)**: `XuDesktop` (adaptive-resolution Ring 3 compositor with auto-hide & drag-reorder Left Dock, auto-hide bottom 3-workspace switcher, draggable desktop icons, Aero Snap, and 6-tab System Settings), `XuInstaller` (graphical GPT + FAT32 + XuFS v3 disk installer), `XuAtelier` (`#ui/widgets` showcase), `XuFolio`, `XuForge`, `XuHallmark`, unified `XuPrompt` (with bundled native `/bin/xu` + stdlib), `XuScope`, `XuNative`, `XuHosted`, plus mobile (`XuMobile`) and scanline-DMA embedded (`XuEmbedded`) shells.
- **Cross-OS Guest Execution (`proc/`, `bridge/`)**: Runs unmodified Static-PIE **Linux ELF64** binaries (`x86_64` and `arm64`), **macOS Mach-O** (`__DATA_CONST`, XNU Mach IPC, BSD `kqueue`/`kevent64`, GCD, CommPage, APFS, Seatbelt, Code Signing, `launchd`), and **Windows PE32+** apps & `.sys` miniport `WinDrvHost` drivers inside isolated per-OS/per-arch roots with capability-enforced VFS scopes.

## Security & Isolation

- **Kernel & Hardware Hardening**: Strict 4 KiB `W^X` (`CR0.WP`), `CR4.SMEP`, `CR4.SMAP` (`STAC`/`CLAC`), `CR4.UMIP`, `CR4.PKU`/`PKRU`, `CR4.OSXSAVE` (256-bit AVX/AVX2), TSS `IST1` guard pages, and AArch64 EL1/EL0 48-bit page table separation with `RO_LOCKED` and `DMA_PINNED` PTE invariants.
- **Atomic Handle & Concurrency Safety**: Lock-protected `HandleTable` slot/generation validation paired with atomic `resolve_and_retain` / `cap_release_object` object lifetime retention across blocking syscalls (`WaitSet`, `Proc`, `DrvHost`), IRQ-safe spinlocks across SMP cores, and batched page-table teardown bounds guards (`l3_batch_64`).
- **Userspace Least Privilege**: Signed `.xex` per-page SHA-256 integrity (`CS_HARD | CS_KILL`), capability-bit VFS & Service Bus ACLs with audit ring logging, exclusive mastership objects (`Display`/`Net`/`Input`/`Audio`), and isolated Ring 3 / EL0 DriverHosts via `libxudf` + IOMMU/SMMUv3 boundaries.

## Quick Start

### Prerequisites

- **Xu compiler toolchain**: `Xu v0.19.0+` checked out at `../xu` (or set `XU=/path/to/xu` and `XU_ROOT=/path/to/xu`)
- **QEMU**: `qemu-system-x86_64`, `qemu-system-aarch64`, `qemu-system-riscv32`, `qemu-system-arm`
- **Cross binutils & tools**: `x86_64-elf-ld`, `x86_64-elf-objcopy`, `aarch64-elf-ld`, `riscv32-esp-elf-*` / `clang` (embedded), Python 3.10+

### Build, Inspect & Verify

```bash
# Static checks, layering DAG, single-source versions, and 0-literal verification audit
make check
python3 scripts/check_layering.py
python3 scripts/check_versions.py
python3 scripts/audit_verify_literals.py --max-literal-hits 0

# Build x86_64 kernel + VirtIO/NVMe/AHCI disk images
make

# Run full QEMU verification suites
make verify                  # x86_64 SMP + 60 subsystems + live daemons + sechardentest
make verify-release          # x86_64 stripped release kernel
make verify-arm64            # AArch64 virt SMP + live daemons + EL0 .xapp + A64-SECHARDEN
make verify-arm64-release    # AArch64 stripped release kernel
make verify-arm64-mobile     # AArch64 mobile profile release kernel
make verify-embedded         # RV32 virt + Cortex-M4 mps2-an386
make check-esp32p4           # ESP32-P4 dual-core RISC-V type/freestanding check

# Launch interactive environments (x86_64)
make gui                     # 1280x800 120Hz Cocoa GUI (Ring 3 XUOS Studio)
make qemu                    # Headless UART shell
```

### Prebuilt Bootable ISOs & QEMU Images

Every tagged release publishes verified bootable live ISOs (`xuos-<tag>-x86_64.iso` for BIOS + UEFI x86_64 VMs, and `xuos-<tag>-arm64.iso` for UEFI AArch64 VMs — UTM on Apple Silicon, VMware Fusion ARM, Parallels, Proxmox ARM64, and QEMU) along with QEMU image bundles (`xuos-<tag>-{x86_64,arm64,embedded}-qemu.tar.gz` + `SHA256SUMS`) on [GitHub Releases](https://github.com/xulang-org/xuos/releases):

```bash
# x86_64 Bootable Live ISO (BIOS + UEFI, Desktop GUI & Serial Console GRUB menu)
qemu-system-x86_64 -cdrom xuos-v0.65.2-x86_64.iso -m 512M -smp 2 -vga std
# Or attach xuos-v0.65.2-x86_64.iso directly as CD/DVD in VMware / VirtualBox / UTM / Proxmox (>= 256 MiB RAM, 512 MiB recommended).

# AArch64 UEFI Bootable Live ISO (BOOTAA64.EFI + sparse XuFS RAM-disk + UEFI GOP / ramfb)
qemu-system-aarch64 -M virt -cpu max -m 512M -smp 2 -bios AAVMF_CODE.fd \
  -device ramfb -device virtio-scsi-pci -device scsi-cd,drive=cd0 \
  -drive if=none,id=cd0,media=cdrom,readonly=on,file=xuos-v0.65.2-arm64.iso
# Or attach xuos-v0.65.2-arm64.iso directly in UTM / VMware Fusion ARM / Parallels / Proxmox ARM64 (UEFI boot).

# Direct QEMU multi-arch bundles (kernel + XuFS/NVMe/AHCI/9P images)
tar -xzf xuos-v0.65.2-x86_64-qemu.tar.gz && cd xuos-v0.65.2-x86_64-qemu
./run-qemu.sh          # shell | release | gui

tar -xzf xuos-v0.65.2-arm64-qemu.tar.gz && cd xuos-v0.65.2-arm64-qemu
./run-qemu-arm64.sh    # shell | release | mobile | gui

tar -xzf xuos-v0.65.2-embedded-qemu.tar.gz && cd xuos-v0.65.2-embedded-qemu
./run-qemu-embedded.sh # rv32 | thumb
```

## Embedded & ESP-IDF Integration

- `make verify-embedded` validates `@xuos/xkernel`, the cooperative task dispatcher (`arch/embedded/scheduler.xu`), and the preemptive scheduler (`arch/embedded/preempt_sched.xu`) on both `RV32` QEMU `virt` and `Cortex-M4` `mps2-an386`.
- `make esp32p4` builds standalone `build/esp32p4/xuos.bin` for ESP32-P4 rev. 3.x (with ESP-IDF 6.1.1 active).
- `idf/components/` provides drop-in `xuos_kernel` and FreeRTOS compatibility shim (`freertos`) components used by [`idf/examples/p4_xuos_idf`](idf/examples/p4_xuos_idf).

## Documentation

- [Kernel Architecture](docs/XU_KERNEL_ARCHITECTURE.md)
- [Executable Format (`.xex`)](docs/XU_EXECUTABLE_FORMAT.md)
- [Application Naming & Capabilities](docs/APP_NAMING.md)
- [Driver & Multi-Surface Architecture](docs/DRIVER_AND_SURFACE_ARCHITECTURE.md)
- [Driver Management Architecture](docs/DRIVER_MANAGEMENT_ARCHITECTURE.md)
- [`libxudf` C ABI Contract](docs/LIBXUDF_C_ABI.md)
- [Foreign Driver & Windows Environment Architecture](docs/FOREIGN_DRIVER_AND_WIN_ENV_ARCHITECTURE.md)

## References & Acknowledgments

XuOS's capability microkernel, asynchronous I/O rings, scalable physical/virtual memory allocators, virtual file system, networking stack, post-quantum tunneling, and cross-OS compatibility bridges stand on the shoulders of foundational research in operating systems, computer architecture, networking, and cryptography. We extend sincere thanks to the authors of the papers and open specifications below, as well as the broader systems research and standards communities (ACM SOSP, USENIX ATC / OSDI / FREENIX, IETF, NIST, OASIS, UEFI Forum, RISC-V International, ARM, and beyond). In addition to the academic literature below, XuOS's handle-based capability architecture and asynchronous I/O ergonomics also benefited from the [Fuchsia / Zircon](https://fuchsia.dev/fuchsia-src/concepts/kernel/handles) kernel documentation and Linux [`io_uring`](https://kernel.dk/io_uring.pdf).

### Microkernel Capabilities, IPC & Asynchronous I/O

- **Object-Capability Security Model**: Jack B. Dennis & Earl C. Van Horn (CACM, 1966), [*Programming Semantics for Multiprogrammed Computations*](https://doi.org/10.1145/365230.365252) — monotonic rights attenuation, generational handle tables, and CoW VMOs in `xkernel/handle.xu`, `xkernel/syscall.xu`, and `xkernel/owned.xu`.
- **Communicating Sequential Processes (CSP) & Typed Channels**: C. A. R. Hoare (CACM, 1978), [*Communicating Sequential Processes*](https://doi.org/10.1145/359576.359585) — typed IPC channels, cache-line-separated lock-free SPSC shared-memory rings, polymorphic `WaitSet` multiplexing, and explicit sync fences in `xkernel/channel.xu`, `xkernel/waitset.xu`, and `xkernel/fence.xu`.
- **Datapath Asynchronous I/O Rings (Demikernel PDPIX & `SQPOLL`)**: Irene Zhang, Amanda Raybuck, Pratyush Patel, et al. (ACM SOSP 2021), [*The Demikernel Datapath OS Architecture for Microsecond-scale Datacenter Systems*](https://doi.org/10.1145/3477132.3483569) — shared-memory `XuRing` submission/completion queues and `SQPOLL` workers in `xkernel/xuring.xu`, `hal/x64/smp.xu`, and `arch/arm64/hal/smp_arm64.xu`.
- **Hardware Memory Protection Synthesis (PMP / MPU)**: RISC-V International, *The RISC-V Instruction Set Manual, Volume II: Privileged Architecture* (§3.7.1 Physical Memory Protection); ARM, *ARMv7-M Architecture Reference Manual* (§B3.5 PMSAv7 MPU) — capability-to-PMP/MPU region synthesis in `xkernel/mpu.xu`, `arch/embedded/pmp_rv32.xu`, and `arch/embedded/pmp_thumb.xu`.

### Memory Management, Compressed VM & Hardware Hardening

- **Scalable Multicore Kernel Design & Per-CPU Magazines**: Austin T. Clements, M. Frans Kaashoek, Nickolai Zeldovich, Robert T. Morris, Eddie Kohler (ACM SOSP 2013), [*The Scalable Commutativity Rule: Designing Scalable Software for Multicore Processors*](https://doi.org/10.1145/2517349.2522712); Jeff Bonwick & Jonathan Adams (USENIX ATC 2001), [*Magazines and Vmem: Extending the Slab Allocator to Many CPUs and Arbitrary Resources*](https://www.usenix.org/publications/library/proceedings/usenix01/full_papers/bonwick/bonwick.pdf) — per-CPU page-frame magazine caching in `hal/pmm/pmm.xu`.
- **Binary Buddy & Slab Object-Caching Allocators**: Kenneth C. Knowlton (CACM, 1965), [*A Fast Storage Allocator*](https://doi.org/10.1145/365628.365655); Jeff Bonwick (USENIX Summer 1994), [*The Slab Allocator: An Object-Caching Kernel Memory Allocator*](https://www.usenix.org/publications/library/proceedings/usenix94/bonwick.html) — power-of-two buddy pages and 8-class slab caches with SeqLock protection in `hal/x64/slab.xu` and `hal/x64/heap.xu`.
- **WKdm Compressed Virtual Memory**: Paul R. Wilson, Scott F. Kaplan, Yannis Smaragdakis (USENIX ATC 1999), [*The Case for Compressed Caching in Virtual Memory Systems*](https://www.usenix.org/conference/1999-usenix-annual-technical-conference/case-compressed-caching-virtual-memory-systems) — WKdm 4 KiB page compression and pool eviction in `hal/x64/vm_compress.xu`.
- **Virtual Memory, Hardware Hardening & Boot Standards**: 4-level paging, CoW, batched TLB shootdown, PCID/PKU/SMEP/SMAP `.ex_table` fixups, UEFI / Multiboot, ISO 9660 (ECMA-119), and IETF [*RFC 1951 (DEFLATE)*](https://www.rfc-editor.org/rfc/rfc1951) — implemented in `hal/x64/vmm.xu`, `hal/x64/harden.xu`, `hal/x64/xsave.xu`, `arch/x86_64/boot.S`, `arch/arm64/hal/uart_mmu.xu`, `arch/common/efi_boot_ro.h`, `arch/common/iso9660_ro.h`, and `arch/common/inflate_ro.h`.

### Scheduling, Virtual File System & Storage

- **SunOS VFS / Vnode Abstraction**: S. R. Kleiman (USENIX Summer 1986), *Vnodes: An Architecture for Multiple File System Types in Sun UNIX* — unified vnode dispatch and mount table in `xkernel/vnode.xu`.
- **XuFS, Checksums & Block File Systems**: IETF [*RFC 3720 (Castagnoli CRC-32C)*](https://www.rfc-editor.org/rfc/rfc3720), UEFI GPT 1.0, FAT32, and ext2 — dual-superblock generation ping-pong and extent storage in `fs/xufs.xu`, block/FAT32/ext2 write-back LRU cache in `xkernel/block_fs.xu` and `fs/installer.xu`, and 4-band O(1)-bitmap preemptive SMP scheduling in `xkernel/task.xu`, `proc/sched.xu`, `arch/arm64/proc/sched_arm64.xu`, and `arch/embedded/preempt_sched.xu`.

### Drivers, Device Protocols & Userspace Isolation

- **Userspace Driver Isolation (`XuDF`) & Hardware Buses**: OASIS [*Virtual I/O Device (VirtIO) Specification*](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html), NVM Express (NVMe 1.x / 2.0 ZNS), Serial ATA AHCI 1.3, Intel xHCI 1.0, PCIe SR-IOV, CXL 3.0, UFS 4.0 MCQ, and Plan 9 `9P2000.L` — microkernel `DriverHost` isolation and software-enforced IOVA bounce apertures in `drivers/devmgr.xu`, `drivers/drvhost.xu`, and `drivers/iommu_msix.xu`, with protocol simulation models (`$!cfg(release)`) in `drivers/cxl_mem.xu`, `drivers/pcie_sriov.xu`, `drivers/nvme_zns.xu`, and `drivers/ufshci_mcq.xu`.

### Networking, Post-Quantum Tunneling & Cross-OS Bridges

- **IETF TCP/IP & Core Internet Protocols**: IETF [*RFC 791 (IPv4)*](https://www.rfc-editor.org/rfc/rfc791), [*RFC 792 (ICMP)*](https://www.rfc-editor.org/rfc/rfc792), [*RFC 793 (TCP)*](https://www.rfc-editor.org/rfc/rfc793), [*RFC 768 (UDP)*](https://www.rfc-editor.org/rfc/rfc768), [*RFC 826 (ARP)*](https://www.rfc-editor.org/rfc/rfc826), [*RFC 1035 (DNS)*](https://www.rfc-editor.org/rfc/rfc1035), [*RFC 2131 (DHCP)*](https://www.rfc-editor.org/rfc/rfc2131), and [*RFC 4330 (SNTP)*](https://www.rfc-editor.org/rfc/rfc4330) — implemented in `netstack/wire.xu` and `services/netd/main.xu`.
- **Post-Quantum Tunneling (`XUNP`) & Package Signing**: NIST [*FIPS 203 (ML-KEM)*](https://doi.org/10.6028/NIST.FIPS.203), IETF [*RFC 8439 (ChaCha20-Poly1305)*](https://www.rfc-editor.org/rfc/rfc8439), and NIST [*FIPS 180-4 (SHA-256)*](https://doi.org/10.6028/NIST.FIPS.180-4) — implemented in `netstack/crypto_tunnel.xu`, `proc/personality.xu`, and `pkg/crypto.xu`.
- **Mach IPC, BSD `kqueue` & TrustedBSD MAC Compatibility Bridges**: Mike Accetta, Robert Baron, William Bolosky, David Golub, Richard Rashid, Avadis Tevanian, Michael Young (USENIX Summer 1986), *Mach: A New Kernel Foundation for UNIX Development*; Jonathan Lemon (USENIX ATC 2001, FREENIX Track), [*Kqueue: A Generic and Scalable Event Notification Facility*](https://www.usenix.org/publications/library/proceedings/usenix01/freenix01/full_papers/lemon/lemon.pdf); Robert N. M. Watson (USENIX ATC 2001, FREENIX Track), [*TrustedBSD: Adding Trusted Operating System Features to FreeBSD*](https://www.usenix.org/publications/library/proceedings/usenix01/freenix01/full_papers/watson/watson.pdf) — implemented in `bridge/macos/mach.xu`, `bridge/macos/kqueue.xu`, `bridge/macos/sandbox.xu`, `bridge/macos/apfs.xu`, and `bridge/macos/oslog.xu`, alongside PID-1 service supervision and VMO+Fence compositing in `services/herald/main.xu`, `services/displayd/main.xu`, and `compositor/protocol.xu`.

## License & Assets

- **Code**: Licensed under the [Xu Commercial License 1.0](LICENSE) (free for personal, non-commercial, and evaluation use; commercial, production, and AI/ML training uses require a separate written commercial license — see [xulang.org](https://xulang.org)).
- **Fonts**: `assets/font.ttf` includes **Lato Regular** by Łukasz Dziedzic under the SIL Open Font License 1.1 (see [`assets/FONT_LICENSE.txt`](assets/FONT_LICENSE.txt)).
