XU ?= xu
CROSS_AS ?= x86_64-elf-as
CROSS_LD ?= x86_64-elf-ld
CROSS_OBJCOPY ?= x86_64-elf-objcopy
QEMU ?= qemu-system-x86_64
PYTHON ?= python3

# Layered Kernel Subsystems (Phase 3 Architectural Organization)
KERNEL_ARCH_SRCS   := main.xu serial.xu idt.xu smp.xu xsave.xu harden.xu substrate.xu kmeta/mod.xu
KERNEL_XCORE_SRCS  := xkernel/error.xu xkernel/owned.xu xkernel/handle.xu xkernel/channel.xu xkernel/waitset.xu xkernel/process.xu xkernel/task.xu xkernel/syscall.xu xkernel/selftest.xu
KERNEL_MM_SRCS     := pmm.xu vmm.xu heap.xu slab.xu vm_compress.xu
KERNEL_SCHED_SRCS  := sched.xu ipc.xu user.xu exec_vfs.xu
KERNEL_DRV_SRCS    := pci.xu blk.xu nvme.xu ahci.xu rng.xu rtc.xu fb.xu vgpu.xu input.xu xhci.xu font.xu
KERNEL_FS_NET_SRCS := fs.xu v9p.xu net.xu
KERNEL_DARWIN_SRCS := commpage.xu mach.xu kqueue.xu gcd.xu iokit.xu apfs.xu codesign.xu sandbox.xu launchd.xu darwin_notify.xu oslog.xu
KERNEL_BRIDGE_SRCS := win_bridge.xu
KERNEL_SHELL_SRCS  := shell.xu gui.xu
XU_SRCS := $(KERNEL_ARCH_SRCS) $(KERNEL_XCORE_SRCS) $(KERNEL_MM_SRCS) $(KERNEL_SCHED_SRCS) $(KERNEL_DRV_SRCS) $(KERNEL_FS_NET_SRCS) $(KERNEL_DARWIN_SRCS) $(KERNEL_BRIDGE_SRCS) $(KERNEL_SHELL_SRCS)
DESKTOP_SRCS := apps/desktop/main.xu apps/desktop/xdf_sw.xu apps/desktop/fb_xuos.xu apps/desktop/fb_linux.xu apps/desktop/fb_macos.xu apps/desktop/aqua_wm.xu apps/desktop/aqua_ux.xu apps/desktop/aqua_browser_launcher.xu apps/desktop/i18n.xu apps/desktop/xu.xun
BROWSER_SRCS := apps/browser/main.xu apps/browser/xdf_sw.xu apps/browser/fb_xuos.xu apps/browser/fb_linux.xu apps/browser/fb_macos.xu apps/browser/gfx_host.xu apps/browser/aqua_browser.xu apps/browser/aqua_browser_img.xu apps/browser/aqua_browser_wasm.xu apps/browser/aqua_browser_js_dom.xu apps/browser/aqua_browser_js_parse.xu apps/browser/aqua_browser_js.xu apps/browser/i18n.xu apps/browser/xu.xun
SCOPE_SRCS := apps/scope/main.xu apps/scope/fb_xuos.xu apps/scope/i18n.xu apps/scope/xu.xun
FORGE_SRCS := apps/forge/main.xu apps/forge/fb_xuos.xu apps/forge/i18n.xu apps/forge/xu.xun
PROMPT_SRCS := apps/prompt/main.xu apps/prompt/fb_xuos.xu apps/prompt/i18n.xu apps/prompt/xu.xun
FOLIO_SRCS := apps/folio/main.xu apps/folio/fb_xuos.xu apps/folio/i18n.xu apps/folio/xu.xun
ATELIER_SRCS := apps/atelier/main.xu apps/atelier/xdf_sw.xu apps/atelier/fb_xuos.xu apps/atelier/i18n.xu apps/atelier/xu.xun
HALLMARK_SRCS := apps/hallmark/main.xu apps/hallmark/fb_xuos.xu apps/hallmark/i18n.xu apps/hallmark/xu.xun
CPU_FLAGS := max

.PHONY: all qemu gui gui-console verify clean check debug

all: build/os.elf build/disk.img build/nvme.img build/sata.img

debug: build/os64_dbg.elf

build/kernel_xu_dbg.o: $(XU_SRCS) xu.xun | build
	$(XU) build --profile=freestanding --target=x64-none --no-sse -g --emit-obj . -o build/kernel_xu_dbg.o

build/os64_dbg.elf: build/boot.o build/kernel_xu_dbg.o arch/x86_64/linker.ld
	$(CROSS_LD) -T arch/x86_64/linker.ld -z max-page-size=0x1000 -nostdlib build/boot.o build/kernel_xu_dbg.o -o build/os64_dbg.elf

build:
	mkdir -p build

HOST_XU_ROOT ?= $(abspath ../xu)
HOST_XU_LINUX_BIN ?= $(HOST_XU_ROOT)/bin/platform/linux-x64/xu

build/hostshare/hello_host.txt: build/hostshare/bin/xu | build
	mkdir -p build/hostshare/bin build/hostshare/cache build/hostshare/tmp
	printf 'XUOS-9P2000L-HOST-SEED!\n' > build/hostshare/hello_host.txt

build/hostshare/bin/xu: $(HOST_XU_LINUX_BIN) | build
	mkdir -p build/hostshare/bin build/hostshare/cache build/hostshare/tmp
	cp -f "$(HOST_XU_LINUX_BIN)" build/hostshare/bin/xu && chmod 755 build/hostshare/bin/xu
	@if [ -d "$(HOST_XU_ROOT)/src" ]; then \
		rsync -a --delete "$(HOST_XU_ROOT)/src/" build/hostshare/src/; \
	fi

build/kernel_xu.o: $(XU_SRCS) xu.xun | build
	XU_SYMMAP=build/kernel_xu.symmap $(XU) build --profile=freestanding --target=x64-none --chip=x86-64-generic --no-sse --emit-obj . -o build/kernel_xu.o

build/user_hello.o: userprog/hello.xu | build
	$(XU) build --profile=freestanding --target=x64-none --chip=x86-64-generic --emit-obj userprog/hello.xu -o build/user_hello.o

build/hello.elf: build/user_hello.o userprog/linker.ld
	$(CROSS_LD) -T userprog/linker.ld -z max-page-size=0x1000 -nostdlib build/user_hello.o -o build/hello.elf

build/user_fault.o: userprog/fault.xu | build
	$(XU) build --profile=freestanding --target=x64-none --chip=x86-64-generic --emit-obj userprog/fault.xu -o build/user_fault.o

build/fault.elf: build/user_fault.o userprog/linker.ld
	$(CROSS_LD) -T userprog/linker.ld -z max-page-size=0x1000 -nostdlib build/user_fault.o -o build/fault.elf

build/user_vfs_ipc.o: userprog/vfs_ipc.xu | build
	$(XU) build --profile=freestanding --target=x64-none --chip=x86-64-generic --emit-obj userprog/vfs_ipc.xu -o build/user_vfs_ipc.o

build/vfs_ipc.elf: build/user_vfs_ipc.o userprog/linker.ld
	$(CROSS_LD) -T userprog/linker.ld -z max-page-size=0x1000 -nostdlib build/user_vfs_ipc.o -o build/vfs_ipc.elf

build/user_darwin_xnu.o: userprog/darwin_xnu.xu | build
	$(XU) build --profile=freestanding --target=x64-none --chip=x86-64-generic --emit-obj userprog/darwin_xnu.xu -o build/user_darwin_xnu.o

build/darwin_xnu.elf: build/user_darwin_xnu.o userprog/linker.ld
	$(CROSS_LD) -T userprog/linker.ld -z max-page-size=0x1000 -nostdlib build/user_darwin_xnu.o -o build/darwin_xnu.elf

build/user_xucore_native.o: apps/native/main.xu | build
	$(XU) build --profile=freestanding --target=x64-none --chip=x86-64-generic --emit-obj apps/native/main.xu -o build/user_xucore_native.o

build/xucore_native.elf: build/user_xucore_native.o userprog/linker.ld
	$(CROSS_LD) -T userprog/linker.ld -z max-page-size=0x1000 -nostdlib build/user_xucore_native.o -o build/xucore_native.elf

build/xucore_native.xex: apps/native/main.xu | build
	$(XU) build --target=xuos-x64 apps/native/main.xu -o build/xucore_native.xex

build/xuos_hosted_app.xex: apps/hosted/main.xu | build
	$(XU) build --target=xuos-x64 apps/hosted/main.xu -o build/xuos_hosted_app.xex

build/linux_app: userprog/guest_cli.xu | build
	$(XU) build --target=linux-x64 userprog/guest_cli.xu -o build/linux_app

build/macos_app: userprog/guest_cli.xu | build
	$(XU) build --target=macos-x64 userprog/guest_cli.xu -o build/macos_app

build/windows_app.exe: userprog/guest_cli.xu | build
	$(XU) build --target=windows-x64 userprog/guest_cli.xu -o build/windows_app.exe

build/desktop_linux: $(DESKTOP_SRCS) | build
	$(XU) build --target=linux-x64 apps/desktop -o build/desktop_linux

build/desktop_macos: $(DESKTOP_SRCS) | build
	$(XU) build --target=macos-x64 apps/desktop -o build/desktop_macos

build/xudesktop.xex: $(DESKTOP_SRCS) | build
	$(XU) build --target=xuos-x64 apps/desktop -o build/xudesktop.xex

build/xubrowser.xex: $(BROWSER_SRCS) | build
	$(XU) build --target=xuos-x64 apps/browser -o build/xubrowser.xex

build/xuscope.xex: $(SCOPE_SRCS) | build
	$(XU) build --target=xuos-x64 apps/scope -o build/xuscope.xex

build/xuforge.xex: $(FORGE_SRCS) | build
	$(XU) build --target=xuos-x64 apps/forge -o build/xuforge.xex

build/xuprompt.xex: $(PROMPT_SRCS) | build
	$(XU) build --target=xuos-x64 apps/prompt -o build/xuprompt.xex

build/xufolio.xex: $(FOLIO_SRCS) | build
	$(XU) build --target=xuos-x64 apps/folio -o build/xufolio.xex

build/xuatelier.xex: $(ATELIER_SRCS) | build
	$(XU) build --target=xuos-x64 apps/atelier -o build/xuatelier.xex

build/xuhallmark.xex: $(HALLMARK_SRCS) | build
	$(XU) build --target=xuos-x64 apps/hallmark -o build/xuhallmark.xex

build/boot.o: arch/x86_64/boot.S | build
	$(CROSS_AS) --64 arch/x86_64/boot.S -o build/boot.o

build/os64.elf: build/boot.o build/kernel_xu.o arch/x86_64/linker.ld
	$(CROSS_LD) -T arch/x86_64/linker.ld -z max-page-size=0x1000 -nostdlib build/boot.o build/kernel_xu.o -o build/os64.elf

build/os.elf: build/os64.elf
	$(CROSS_OBJCOPY) -O elf32-i386 build/os64.elf build/os.elf

build/disk.img: build/hello.elf build/fault.elf build/vfs_ipc.elf build/darwin_xnu.elf build/xucore_native.elf build/xucore_native.xex build/xuos_hosted_app.xex build/xubrowser.xex build/xuscope.xex build/xuforge.xex build/xuprompt.xex build/xufolio.xex build/xuatelier.xex build/xuhallmark.xex build/xudesktop.xex apps/native/manifest.xun apps/hosted/manifest.xun apps/browser/manifest.xun apps/scope/manifest.xun apps/forge/manifest.xun apps/prompt/manifest.xun apps/folio/manifest.xun apps/atelier/manifest.xun apps/hallmark/manifest.xun apps/desktop/manifest.xun build/linux_app build/macos_app build/windows_app.exe build/desktop_linux build/desktop_macos assets/font.ttf assets/mono.ttf assets/cjk.ttf assets/icons.ttf scripts/mkdisk.py | build
	$(PYTHON) scripts/mkdisk.py build/disk.img \
		/bin/hello.elf=build/hello.elf \
		/bin/fault.elf=build/fault.elf \
		/bin/vfs_ipc.elf=build/vfs_ipc.elf \
		/bin/darwin_xnu.elf=build/darwin_xnu.elf \
		/bin/xucore_native.elf=build/xucore_native.elf \
		/bin/xucore_native.xex=build/xucore_native.xex \
		/apps/XuNative.xapp/manifest.xun=apps/native/manifest.xun \
		/apps/XuNative.xapp/bin/main-x64.xex=build/xucore_native.xex \
		/apps/XuHosted.xapp/manifest.xun=apps/hosted/manifest.xun \
		/apps/XuHosted.xapp/bin/main-x64.xex=build/xuos_hosted_app.xex \
		/apps/XuBrowser.xapp/manifest.xun=apps/browser/manifest.xun \
		/apps/XuBrowser.xapp/bin/main-x64.xex=build/xubrowser.xex \
		/apps/XuScope.xapp/manifest.xun=apps/scope/manifest.xun \
		/apps/XuScope.xapp/bin/main-x64.xex=build/xuscope.xex \
		/apps/XuForge.xapp/manifest.xun=apps/forge/manifest.xun \
		/apps/XuForge.xapp/bin/main-x64.xex=build/xuforge.xex \
		/apps/XuPrompt.xapp/manifest.xun=apps/prompt/manifest.xun \
		/apps/XuPrompt.xapp/bin/main-x64.xex=build/xuprompt.xex \
		/apps/XuFolio.xapp/manifest.xun=apps/folio/manifest.xun \
		/apps/XuFolio.xapp/bin/main-x64.xex=build/xufolio.xex \
		/apps/XuAtelier.xapp/manifest.xun=apps/atelier/manifest.xun \
		/apps/XuAtelier.xapp/bin/main-x64.xex=build/xuatelier.xex \
		/apps/XuHallmark.xapp/manifest.xun=apps/hallmark/manifest.xun \
		/apps/XuHallmark.xapp/bin/main-x64.xex=build/xuhallmark.xex \
		/apps/XuDesktop.xapp/manifest.xun=apps/desktop/manifest.xun \
		/apps/XuDesktop.xapp/bin/main-x64.xex=build/xudesktop.xex \
		/bin/linux_app=build/linux_app \
		/bin/macos_app=build/macos_app \
		/bin/windows_app.exe=build/windows_app.exe \
		/bin/desktop_linux=build/desktop_linux \
		/bin/desktop_macos=build/desktop_macos \
		/etc/font.ttf=assets/font.ttf \
		/etc/mono.ttf=assets/mono.ttf \
		/etc/cjk.ttf=assets/cjk.ttf \
		/etc/icons.ttf=assets/icons.ttf

build/nvme.img: scripts/mkfat32.py | build
	$(PYTHON) scripts/mkfat32.py build/nvme.img

build/sata.img: scripts/mkext2.py | build
	$(PYTHON) scripts/mkext2.py build/sata.img

check:
	$(XU) check --target=x64-none .
	$(XU) check --target=x64-none userprog/vfs_ipc.xu
	$(XU) check --target=x64-none userprog/darwin_xnu.xu
	$(XU) check --target=x64-none apps/native/main.xu
	$(XU) check --target=xuos-x64 apps/native/main.xu
	$(XU) check --target=xuos-x64 apps/hosted/main.xu
	$(XU) check apps/desktop
	$(XU) check --target=xuos-x64 apps/desktop
	$(XU) check apps/browser
	$(XU) check --target=xuos-x64 apps/browser
	$(XU) check --target=xuos-x64 apps/scope
	$(XU) check --target=xuos-x64 apps/forge
	$(XU) check --target=xuos-x64 apps/prompt
	$(XU) check --target=xuos-x64 apps/folio
	$(XU) check --target=xuos-x64 apps/atelier
	$(XU) check --target=xuos-x64 apps/hallmark

qemu: build/os.elf build/disk.img build/nvme.img build/sata.img build/hostshare/hello_host.txt
	$(QEMU) -m 512M -cpu $(CPU_FLAGS) -smp 2 -kernel build/os.elf -drive file=build/disk.img,if=none,format=raw,id=hd0 -device virtio-blk-pci,drive=hd0 -drive file=build/nvme.img,if=none,format=raw,id=nvme0 -device nvme,serial=xuos0,drive=nvme0 -drive file=build/sata.img,if=none,format=raw,id=sata0 -device ich9-ahci,id=ahci -device ide-hd,drive=sata0,bus=ahci.0 -device virtio-rng-pci -device virtio-gpu-pci -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -fsdev local,id=fsdev0,path=build/hostshare,security_model=none -device virtio-9p-pci,fsdev=fsdev0,mount_tag=hostshare -netdev user,id=n0 -device virtio-net-pci,netdev=n0 -serial stdio -display none -no-reboot

gui: build/os.elf build/disk.img build/nvme.img build/sata.img build/hostshare/hello_host.txt
	$(QEMU) -accel tcg,thread=multi -M pc,vmport=on -m 512M -cpu $(CPU_FLAGS) -smp 2 -vga std -global VGA.refresh_rate=120 -display cocoa,show-cursor=off -kernel build/os.elf -append ui -drive file=build/disk.img,if=none,format=raw,id=hd0 -device virtio-blk-pci,drive=hd0 -drive file=build/nvme.img,if=none,format=raw,id=nvme0 -device nvme,serial=xuos0,drive=nvme0 -drive file=build/sata.img,if=none,format=raw,id=sata0 -device ich9-ahci,id=ahci -device ide-hd,drive=sata0,bus=ahci.0 -device virtio-rng-pci -device virtio-gpu-pci -device qemu-xhci,id=xhci -fsdev local,id=fsdev0,path=build/hostshare,security_model=none -device virtio-9p-pci,fsdev=fsdev0,mount_tag=hostshare -netdev user,id=n0 -device virtio-net-pci,netdev=n0 -serial stdio -no-reboot

gui-console: build/os.elf build/disk.img build/nvme.img build/sata.img build/hostshare/hello_host.txt
	$(QEMU) -accel tcg,thread=multi -M pc,vmport=on -m 512M -cpu $(CPU_FLAGS) -smp 2 -vga std -global VGA.refresh_rate=120 -display cocoa,show-cursor=off -kernel build/os.elf -drive file=build/disk.img,if=none,format=raw,id=hd0 -device virtio-blk-pci,drive=hd0 -drive file=build/nvme.img,if=none,format=raw,id=nvme0 -device nvme,serial=xuos0,drive=nvme0 -drive file=build/sata.img,if=none,format=raw,id=sata0 -device ich9-ahci,id=ahci -device ide-hd,drive=sata0,bus=ahci.0 -device virtio-rng-pci -device virtio-gpu-pci -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -fsdev local,id=fsdev0,path=build/hostshare,security_model=none -device virtio-9p-pci,fsdev=fsdev0,mount_tag=hostshare -netdev user,id=n0 -device virtio-net-pci,netdev=n0 -serial stdio -no-reboot

verify: build/os.elf build/disk.img build/nvme.img build/sata.img
	$(PYTHON) scripts/verify_qemu.py

clean:
	rm -rf build
