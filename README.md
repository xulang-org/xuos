<p align="center">
  <a href="https://os.xulang.org"><img src="https://xulang.org/xu_classic.svg" alt="XUOS Logo" width="88" height="88"></a>
</p>

<h1 align="center">XUOS</h1>

<p align="center">
  <b>Freestanding Zero-GC Capability Microkernel Operating System Written in Xu</b><br>
  <sub>One 6-layer codebase targeting Desktop, Mobile, Server, and Embedded hardware — x86_64, AArch64, RISC-V 64, ESP32-P4, RISC-V 32, and Cortex-M4.</sub>
</p>

<p align="center">
  <b>English</b> | <a href="README.zh-CN.md">简体中文</a>
</p>

<p align="center">
  <a href="https://github.com/xulang-org/xuos/releases"><img src="https://img.shields.io/github/v/release/xulang-org/xuos?label=Release&color=0284c7" alt="Release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Xu_Commercial_1.0-blue.svg" alt="License"></a>
  <a href="https://os.xulang.org"><img src="https://img.shields.io/badge/Homepage-os.xulang.org-rose" alt="Homepage"></a>
  <a href="https://github.com/xulang-org/xu"><img src="https://img.shields.io/badge/Toolchain-Xu%20v0.20.28%2B-amber" alt="Xu v0.20.28+"></a>
  <a href="#supported-targets--profiles"><img src="https://img.shields.io/badge/Targets-x86__64%20%C2%B7%20AArch64%20%C2%B7%20RV64%20%C2%B7%20ESP32--P4%20%C2%B7%20RV32%20%C2%B7%20Cortex--M4-6366f1" alt="Targets"></a>
</p>

---

**XUOS** (`xuos`, `v0.81.0`) is a multi-architecture capability microkernel operating system built in **Xu (`Xu v0.20.28+`, `--profile=freestanding`)** with no garbage collector, no external kernel runtime dependencies, and strict compiler-enforced package boundaries across 319 `.xu` source files and 51 physical packages.

The kernel (`@xuos/xkernel`, `@xuos/proc`, `@xuos/hal`, `@xuos/drivers`) provides capability-scoped objects (`HandleTable`, 3-tier `256 MiB` Radix `Vmo`, `XuChannel`, `WaitSet`, `XuRing` SQPOLL, `DmaFence`, `IommuDomain`), while 11 isolated userspace `.xapp` system daemons governed by **PID-1 `XuHerald`** host compositing, networking, cross-device XUNP transport, hybrid-signed package lifecycle, keychain/security agent services, audio mixing, power, and portal policy enforcement outside Ring 0 / EL1.

## Supported Targets & Profiles

| Target | Architecture & Mode | Runtime Highlights | Verification Command |
| :--- | :--- | :--- | :--- |
| **`x64-none`** | x86_64 Long Mode (SMP 2, `128M`) | 14 MiB kernel window (`[18M, 32M)`), SMEP/SMAP/UMIP/PKU/XSAVE, MSI-X, VirtIO 1.0 + e1000e/VMXNET3 + NVMe + AHCI + xHCI, 60-subsystem QEMU suite + release build | `make verify` / `make verify-release` |
| **`arm64-none`** | AArch64 EL1/EL0 (`virt`, SMP 2, `512M`) | 48-bit 4 KiB MMU, GICv2/GICv3 preemption, per-CPU `TTBR0` & kernel stack, SMMUv3 proxy, PCIe xHCI/SVGA3/e1000e/VMXNET3, EL0 `.xex`/`.xapp` + Linux/macOS/Windows ARM64 guests (`desktop` & `mobile` profiles) | `make verify-arm64` / `make verify-arm64-release` / `make verify-arm64-mobile` |
| **`riscv64-none`** | RISC-V 64 Sv39 S-mode/U-mode (`virt`, SMP 2, `256M`) | OpenSBI boot, FDT discovery, `4 GiB` PMM + 64-bit dynamic arenas, Sv39 `W^X`/`SUM=0`/`RO_LOCKED`/`DMA_PINNED`, HSM Dual-Hart SMP + SBI IPI/RFENCE + PLIC external IRQs + Hart 1 0-syscall `XuRing` `SQPOLL`, VirtIO-MMIO Blk/RNG/Net (`XuFS v4` + WAL + CoW clones + FAT32 + ext2 + SLIRP DHCP/ICMP + RFC 8446 TLS 1.3), native `XEX_ARCH_RISCV64` `.xapp` 10-daemon `XuHerald` cluster & Linux ELF64 guest | `make verify-riscv64` / `make verify-riscv64-release` |
| **`esp32p4`** | Dual-Core RISC-V (`esp32p4`, rev 3.x) | CLIC interrupts, 1 ms `SYSTIMER` preemption, CPU1 SMP wakeup, optional ESP-IDF `xuos_kernel` + `freertos` replacement components | `make check-esp32p4` / `make esp32p4` |
| **`rv32-none`** | 32-bit RISC-V (`virt`) | Cooperative & preemptive scheduler, PMP hardware domain table compilation, `xkernel` core self-tests | `make verify-embedded` |
| **`thumb-none`** | ARM Cortex-M4 (`mps2-an386`) | MPU domain compilation (`<= 8` regions), `xkernel` core self-tests | `make verify-embedded` |

## 6-Layer Architecture & Package Layout

Dependency direction flows strictly top-down (`Layer 5 -> Layer 0`) and is enforced at build time by [`scripts/check_layering.py`](scripts/check_layering.py) (`0` cycles, `0` lower-layer inversions, `0` cross-arch leaks, `0` shell leaks):

| Layer | Paths & Packages | Responsibilities |
| :--- | :--- | :--- |
| **Layer 0: Boot & Entry** | `main.xu`, `arch/{x86_64,arm64,esp32p4,qemu32,embedded}/` | Architecture boot glue, linker scripts, assembly traps, AArch64 EL1/EL0 & embedded board runners |
| **Layer 1: HAL Substrate** | `hal/{arch.xu,pmm/,x64/}` | `ArchPlatformOps`/`ArchUserOps` contract, shared 4 GiB frame allocator (`pmm`), x64 IDT/APIC/VMM/XSAVE/PKU/WKdm |
| **Layer 2: Unified Drivers (`XuDF`)** | `drivers/`, `libxudf/` | 42 freestanding zero-heap modules (`0` `#hal` imports): `DevMgr`, `ClassOps`, `DriverHost` registry, VirtIO 1.0/1.2/1.3, NVMe, AHCI, xHCI, IOMMU/SMMU, CXL, SR-IOV; C ABI `libxudf` for Ring 3 / EL0 DriverHosts |
| **Layer 3: Microkernel & Process** | `xkernel/`, `fs/`, `net/`, `xucore/`, `proc/` | Capability objects (`OwnedFrame`, 3-tier `256 MiB` Radix `Vmo`, `HandleTable`, `XuChannel`, `WaitSet`, `XuRing`, `DmaFence`), `XuFS` CRC32C/WAL FS (`64 MiB` files), sockets, cross-arch syscall dispatch (`#xuos/xucore`), SMP Ring 3 scheduler & loaders |
| **Layer 4: Bridges & Userspace SDKs** | `bridge/{macos,windows}/`, `surfaces/`, `sys/`, `sysd/`, `xdf/`, `compositor/`, `netstack/`, `pkg/`, `audio/`, `xunp/` | Darwin/XNU & Windows/NT execution bridges, test/negotiation surface contract (`surfaces/` stripped in release builds), and domain userspace packages (`#xuos/sys`, `#xuos/xdf`, `#xuos/netstack`, `#xuos/xunp`, etc.) |
| **Layer 5: Daemons, Shells & Apps** | `services/`, `shells/`, `apps/`, `shell/` | 11 `.xapp` system daemons, `XuMobile` & `XuEmbedded` form-factor shells, native desktop `.xapp` studio apps, and Ring 0/EL1 diagnostic shell (`shell/diag_cmds.xu` stripped in release builds) |

## Userspace Services, Shells & Compatibility

### 11 Isolated `.xapp` Daemons (`services/`)

Supervised by **PID-1 `XuHerald`** (`services/herald/`) with ACL-enforced Service Bus lookups, backoff restart supervision, and automatic resource/mastership reclamation on crash:

- **`XuDisplayD`** (`services/displayd/`): Holds the exclusive Display Master and exclusive Input Master, composites multi-client VMO surfaces (up to `32 MiB` / `8192` pages) synchronized via `DmaFence`, and routes RFC 8439 `ChaCha20-Poly1305` authenticated keyboard, mouse, and touch events by visible Z-order focus.
- **`XuNetD`** (`services/netd/`): Holds the exclusive Net Master over raw VirtIO-Net frames, providing ARP, ICMP, DHCPv4 lease/renewal, RFC 1035 DNS caching, TCPv4/v6, UDPv4/v6, and RFC 8446 TLS 1.3 (`TLS_CHACHA20_POLY1305_SHA256`, `TLS_AES_128_GCM_SHA256`, X25519, Ed25519/ECDSA-P256 X.509 SAN validation, `KeyUpdate`, real `https://` redirect upgrade & `NETD_OP_TLS13_XUNP_LOOP`) for userspace clients.
- **`XuXunpD`** (`services/xunpd/`): Cross-device XUNP v1 transport daemon supporting frame CRC-16 validation, device capability routing, and authenticated/encrypted tunnels (ML-KEM-768 + ChaCha20-Poly1305 AEAD).
- **`XuPkgD`** (`services/pkgd/`): Verifies hybrid `Ed25519` (RFC 8032) + `ML-DSA-65` (NIST FIPS 204) signed `.xapp` bundles (`manifest.xun` + SHA-256), manages AppID-isolated persistent `/data/apps/<id>/` storage, and collects hardware crash dumps under `XAPP_CAP_CRASH_ADMIN`.
- **`XuAudioD`** (`services/audiod/`): Holds the exclusive Audio Master (`XU_SYS_AUD_CTL`), mixes per-client Read-Only VMO PCM streams with CRC verification, and drives AC97 / VirtIO-Snd hardware output.
- **`XuKeychainD`**, **`XuSecAgentD`**, **`XuLifecycleD`**, **`XuPowerD`**, **`XuPortalD`**: Keychain/credential brokerage, security-agent policy attestation, advisory memory/pressure lifecycle governance, thermal/OPP sleep state arbitration, and session-scoped storage/hardware capability portal brokerage.

### Native `.xapp` Applications & Guest Personalities

- **Native `.xapp` Suite (`apps/`, `shells/`)**: `XuDesktop` (adaptive-resolution Ring 3 compositor with auto-hide & drag-reorder Left Dock, auto-hide bottom 3-workspace switcher, draggable desktop icons, Aero Snap, and 6-tab System Settings), `XuInstaller` (graphical GPT + FAT32 + XuFS v4 hierarchical directory-inode disk installer), `XuBrowser` (`Horizon v0.16.1` zero-warning integration), `XuAtelier` (`#ui/widgets` showcase), `XuFolio`, `XuForge`, `XuHallmark`, unified `XuPrompt` (with bundled native `/bin/xu` + stdlib), `XuScope`, `XuNative`, `XuHosted`, plus mobile (`XuMobile`) and scanline-DMA embedded (`XuEmbedded`) shells.
- **Cross-OS Guest Execution (`proc/`, `bridge/`)**: Runs unmodified Static-PIE **Linux ELF64** binaries (`x86_64` and `arm64`), **macOS Mach-O** (`__DATA_CONST`, XNU Mach IPC, BSD `kqueue`/`kevent64`, GCD, CommPage, APFS, Seatbelt, Code Signing, `launchd`), and **Windows PE32+** apps & `.sys` miniport `WinDrvHost` drivers inside isolated per-OS/per-arch roots with capability-enforced VFS scopes.

## Security & Isolation

- **Kernel & Hardware Hardening**: Strict 4 KiB `W^X` (`CR0.WP`), `CR4.SMEP`, `CR4.SMAP` (`STAC`/`CLAC`), `CR4.UMIP`, `CR4.PKU`/`PKRU`, `CR4.OSXSAVE` (256-bit AVX/AVX2), TSS `IST1` guard pages, and AArch64 EL1/EL0 48-bit page table separation with `RO_LOCKED` and `DMA_PINNED` PTE invariants.
- **Atomic Handle & Concurrency Safety**: Lock-protected `HandleTable` slot/generation validation paired with atomic `resolve_and_retain` / `cap_release_object` object lifetime retention across blocking syscalls (`WaitSet`, `Proc`, `DrvHost`), IRQ-safe spinlocks across SMP cores, and batched page-table teardown bounds guards (`l3_batch_64`).
- **Userspace Least Privilege & Tri-OS Translation Spine**: Signed `.xex` per-page SHA-256 integrity (`CS_HARD | CS_KILL`), capability-bit VFS & Service Bus ACLs with audit ring logging, exclusive mastership objects (`Display`/`Net`/`Input`/`Audio`), and isolated Ring 3 / EL0 DriverHosts via `libxudf` + IOMMU/SMMUv3 boundaries. A unified Tri-OS translation spine runs Linux ELF64, macOS Mach-O (multi-`.dylib`, ObjC Blocks), and Windows PE32+ (multi-`.dll`, `DllMain`) applications alongside resident Ring-3 `.ko`/`.dext`/`.sys` foreign drivers over shared `XuDisplayD` (incl. Virgl 3D), `XuAudioD`, `XuNetD`, `ExecGuard`, and `PermMgr` enforcement.

## Quick Start

### Prerequisites

- **Xu compiler toolchain**: `Xu v0.20.28+` checked out at `../xu` (or set `XU=/path/to/xu` and `XU_ROOT=/path/to/xu`)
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
qemu-system-x86_64 -cdrom xuos-v0.81.0-x86_64.iso -m 512M -smp 2 -vga std
# Or attach xuos-v0.81.0-x86_64.iso directly as CD/DVD in VMware / VirtualBox / UTM / Proxmox (>= 256 MiB RAM, 512 MiB recommended).

# AArch64 UEFI Bootable Live ISO (BOOTAA64.EFI + sparse XuFS RAM-disk + UEFI GOP / ramfb)
qemu-system-aarch64 -M virt -cpu max -m 512M -smp 2 -bios AAVMF_CODE.fd \
  -device ramfb -device virtio-scsi-pci -device scsi-cd,drive=cd0 \
  -drive if=none,id=cd0,media=cdrom,readonly=on,file=xuos-v0.81.0-arm64.iso
# Or attach xuos-v0.81.0-arm64.iso directly in UTM / VMware Fusion ARM / Parallels / Proxmox ARM64 (UEFI boot).

# Direct QEMU multi-arch bundles (kernel + XuFS/NVMe/AHCI/9P images)
tar -xzf xuos-v0.81.0-x86_64-qemu.tar.gz && cd xuos-v0.81.0-x86_64-qemu
./run-qemu.sh          # shell | release | gui

tar -xzf xuos-v0.81.0-arm64-qemu.tar.gz && cd xuos-v0.81.0-arm64-qemu
./run-qemu-arm64.sh    # shell | release | mobile | gui

tar -xzf xuos-v0.81.0-embedded-qemu.tar.gz && cd xuos-v0.81.0-embedded-qemu
./run-qemu-embedded.sh # rv32 | thumb
```

## Embedded & ESP-IDF Integration

- `make verify-embedded` validates `@xuos/xkernel`, the cooperative task dispatcher (`arch/embedded/scheduler.xu`), and the preemptive scheduler (`arch/embedded/preempt_sched.xu`) on both `RV32` QEMU `virt` and `Cortex-M4` `mps2-an386`.
- `make esp32p4` builds standalone `build/esp32p4/xuos.bin` for ESP32-P4 rev. 3.x (with ESP-IDF 6.1.1 active).
- `idf/components/` provides drop-in `xuos_kernel` and FreeRTOS compatibility shim (`freertos`) components used by [`idf/examples/p4_xuos_idf`](idf/examples/p4_xuos_idf).

## Documentation

- [Kernel Architecture](docs/XU_KERNEL_ARCHITECTURE.en.md)
- [Executable Format (`.xex`)](docs/XU_EXECUTABLE_FORMAT.en.md)
- [Application Naming & Capabilities](docs/APP_NAMING.en.md)
- [Driver & Multi-Surface Architecture](docs/DRIVER_AND_SURFACE_ARCHITECTURE.en.md)
- [Driver Management Architecture](docs/DRIVER_MANAGEMENT_ARCHITECTURE.en.md)
- [`libxudf` C ABI Contract](docs/LIBXUDF_C_ABI.md)
- [Foreign Driver & Windows Environment Architecture](docs/FOREIGN_DRIVER_AND_WIN_ENV_ARCHITECTURE.en.md)

## References & Acknowledgments

XuOS's capability microkernel, asynchronous I/O rings, scalable physical/virtual memory allocators, virtual file system, networking stack, post-quantum tunneling, and cross-OS compatibility bridges stand on foundational research in operating systems, computer architecture, networking, and cryptography. See [REFERENCES.md](REFERENCES.md) for the complete bibliography (audited and updated before every release).

## License & Assets

- **Code**: Licensed under the [Xu Commercial License 1.0](LICENSE) (free for personal, non-commercial, and evaluation use; commercial, production, and AI/ML training uses require a separate written commercial license — see [xulang.org](https://xulang.org)).
- **Fonts**: `assets/font.ttf` includes **Lato Regular** by Łukasz Dziedzic under the SIL Open Font License 1.1 (see [`assets/FONT_LICENSE.txt`](assets/FONT_LICENSE.txt)).
