/* Freestanding AArch64 UEFI Bootloader (BOOTAA64.EFI) for XUOS Live ISO */

#include <stdint.h>
#include <stddef.h>

typedef uint64_t UINTN;
typedef uint64_t EFI_STATUS;
typedef void *EFI_HANDLE;
typedef uint16_t CHAR16;

#define EFIAPI
#define EFI_SUCCESS 0ULL
#define EFI_BUFFER_TOO_SMALL 0x8000000000000005ULL
#define EFI_ERROR(st) (((int64_t)(st)) < 0)

#define EFI_FILE_MODE_READ 0x0000000000000001ULL

#define ALLOCATE_ANY_PAGES 0
#define ALLOCATE_MAX_ADDRESS 1
#define ALLOCATE_ADDRESS 2
#define EFI_LOADER_DATA 2
#define EFI_CONVENTIONAL_MEMORY 7

typedef struct {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t Data4[8];
} EFI_GUID;

typedef struct {
    uint64_t Signature;
    uint32_t Revision;
    uint32_t HeaderSize;
    uint32_t CRC32;
    uint32_t Reserved;
} EFI_TABLE_HEADER;

typedef struct {
    uint16_t ScanCode;
    CHAR16 UnicodeChar;
} EFI_INPUT_KEY;

typedef struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
    EFI_STATUS(EFIAPI *Reset)(struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, uint8_t ExtendedVerification);
    EFI_STATUS(EFIAPI *ReadKeyStroke)(struct _EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, EFI_INPUT_KEY *Key);
    void *WaitForKey;
} EFI_SIMPLE_TEXT_INPUT_PROTOCOL;

typedef struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    EFI_STATUS(EFIAPI *Reset)(struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, uint8_t ExtendedVerification);
    EFI_STATUS(EFIAPI *OutputString)(struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, const CHAR16 *String);
    void *TestString;
    void *QueryMode;
    void *SetMode;
    EFI_STATUS(EFIAPI *SetAttribute)(struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Attribute);
    EFI_STATUS(EFIAPI *ClearScreen)(struct _EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This);
    void *SetCursorPosition;
    void *EnableCursor;
    void *Mode;
} EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

typedef struct {
    uint32_t Type;
    uint32_t Pad;
    uint64_t PhysicalStart;
    uint64_t VirtualStart;
    uint64_t NumberOfPages;
    uint64_t Attribute;
} EFI_MEMORY_DESCRIPTOR;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    void *RaiseTPL;
    void *RestoreTPL;
    EFI_STATUS(EFIAPI *AllocatePages)(int Type, int MemoryType, UINTN Pages, uint64_t *Memory);
    EFI_STATUS(EFIAPI *FreePages)(uint64_t Memory, UINTN Pages);
    EFI_STATUS(EFIAPI *GetMemoryMap)(UINTN *MemoryMapSize, EFI_MEMORY_DESCRIPTOR *MemoryMap, UINTN *MapKey, UINTN *DescriptorSize, uint32_t *DescriptorVersion);
    EFI_STATUS(EFIAPI *AllocatePool)(int PoolType, UINTN Size, void **Buffer);
    EFI_STATUS(EFIAPI *FreePool)(void *Buffer);
    void *CreateEvent;
    void *SetTimer;
    void *WaitForEvent;
    void *SignalEvent;
    void *CloseEvent;
    void *CheckEvent;
    void *InstallProtocolInterface;
    void *ReinstallProtocolInterface;
    void *UninstallProtocolInterface;
    EFI_STATUS(EFIAPI *HandleProtocol)(EFI_HANDLE Handle, const EFI_GUID *Protocol, void **Interface);
    void *Reserved;
    void *RegisterProtocolNotify;
    void *LocateHandle;
    void *LocateDevicePath;
    void *InstallConfigurationTable;
    void *LoadImage;
    void *StartImage;
    void *Exit;
    void *UnloadImage;
    EFI_STATUS(EFIAPI *ExitBootServices)(EFI_HANDLE ImageHandle, UINTN MapKey);
    void *GetNextMonotonicCount;
    EFI_STATUS(EFIAPI *Stall)(UINTN Microseconds);
    EFI_STATUS(EFIAPI *SetWatchdogTimer)(UINTN Timeout, uint64_t WatchdogCode, UINTN DataSize, CHAR16 *WatchdogData);
    void *ConnectController;
    void *DisconnectController;
    void *OpenProtocol;
    void *CloseProtocol;
    void *OpenProtocolInformation;
    void *ProtocolsPerHandle;
    EFI_STATUS(EFIAPI *LocateHandleBuffer)(int SearchType, const EFI_GUID *Protocol, void *SearchKey, UINTN *NoHandles, EFI_HANDLE **Buffer);
    EFI_STATUS(EFIAPI *LocateProtocol)(const EFI_GUID *Protocol, void *Registration, void **Interface);
} EFI_BOOT_SERVICES;

typedef struct {
    EFI_GUID VendorGuid;
    void *VendorTable;
} EFI_CONFIGURATION_TABLE;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    CHAR16 *FirmwareVendor;
    uint32_t FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL *ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr;
    void *RuntimeServices;
    EFI_BOOT_SERVICES *BootServices;
    UINTN NumberOfTableEntries;
    EFI_CONFIGURATION_TABLE *ConfigurationTable;
} EFI_SYSTEM_TABLE;

typedef struct {
    uint32_t Revision;
    EFI_HANDLE ParentHandle;
    EFI_SYSTEM_TABLE *SystemTable;
    EFI_HANDLE DeviceHandle;
    void *FilePath;
    void *Reserved;
    uint32_t LoadOptionsSize;
    void *LoadOptions;
    void *ImageBase;
    uint64_t ImageSize;
    int ImageCodeType;
    int ImageDataType;
    void *Unload;
} EFI_LOADED_IMAGE_PROTOCOL;

typedef struct {
    uint64_t Size;
    uint64_t FileSize;
    uint64_t PhysicalSize;
    uint64_t CreateTime[2];
    uint64_t LastAccessTime[2];
    uint64_t ModificationTime[2];
    uint64_t Attribute;
    CHAR16 FileName[64];
} EFI_FILE_INFO;

typedef struct _EFI_FILE_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS(EFIAPI *Open)(struct _EFI_FILE_PROTOCOL *This, struct _EFI_FILE_PROTOCOL **NewHandle, const CHAR16 *FileName, uint64_t OpenMode, uint64_t Attributes);
    EFI_STATUS(EFIAPI *Close)(struct _EFI_FILE_PROTOCOL *This);
    void *Delete;
    EFI_STATUS(EFIAPI *Read)(struct _EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer);
    void *Write;
    void *GetPosition;
    void *SetPosition;
    EFI_STATUS(EFIAPI *GetInfo)(struct _EFI_FILE_PROTOCOL *This, const EFI_GUID *InformationType, UINTN *BufferSize, void *Buffer);
} EFI_FILE_PROTOCOL;

typedef struct {
    uint32_t MediaId;
    uint8_t RemovableMedia;
    uint8_t MediaPresent;
    uint8_t LogicalPartition;
    uint8_t ReadOnly;
    uint8_t WriteCaching;
    uint8_t Pad[3];
    uint32_t BlockSize;
    uint32_t IoAlign;
    uint64_t LastBlock;
} EFI_BLOCK_IO_MEDIA;

typedef struct _EFI_BLOCK_IO_PROTOCOL {
    uint64_t Revision;
    EFI_BLOCK_IO_MEDIA *Media;
    void *Reset;
    EFI_STATUS(EFIAPI *ReadBlocks)(struct _EFI_BLOCK_IO_PROTOCOL *This, uint32_t MediaId, uint64_t LBA, UINTN BufferSize, void *Buffer);
    void *WriteBlocks;
    void *FlushBlocks;
} EFI_BLOCK_IO_PROTOCOL;

typedef struct _EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS(EFIAPI *OpenVolume)(struct _EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root);
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

typedef struct {
    uint32_t Version;
    uint32_t HorizontalResolution;
    uint32_t VerticalResolution;
    int PixelFormat;
    uint32_t PixelInformation[4];
    uint32_t PixelsPerScanLine;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    uint32_t MaxMode;
    uint32_t Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
    UINTN SizeOfInfo;
    uint64_t FrameBufferBase;
    UINTN FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct _EFI_GRAPHICS_OUTPUT_PROTOCOL {
    EFI_STATUS(EFIAPI *QueryMode)(struct _EFI_GRAPHICS_OUTPUT_PROTOCOL *This, uint32_t ModeNumber, UINTN *SizeOfInfo, EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **Info);
    EFI_STATUS(EFIAPI *SetMode)(struct _EFI_GRAPHICS_OUTPUT_PROTOCOL *This, uint32_t ModeNumber);
    void *Blt;
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

static const EFI_GUID gEfiLoadedImageProtocolGuid = {
    0x5B1B31A1, 0x9562, 0x11D2, {0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static const EFI_GUID gEfiSimpleFileSystemProtocolGuid = {
    0x964E5B22, 0x6459, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static const EFI_GUID gEfiFileInfoGuid = {
    0x09576E92, 0x6D3F, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static const EFI_GUID gEfiGraphicsOutputProtocolGuid = {
    0x9042A9DE, 0x23DC, 0x4A38, {0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A}
};
static const EFI_GUID gEfiDtbTableGuid = {
    0xB1B621D5, 0xF19C, 0x41A5, {0x83, 0x0B, 0xD9, 0x15, 0x2C, 0x69, 0xAA, 0xE0}
};

#include "../../common/efi_boot_ro.h"

#define A64_EFI_BOOTINFO_MAGIC 0x5855413634454649ULL /* "XUA64EFI" */

typedef struct __attribute__((packed, aligned(8))) {
    uint64_t magic;
    uint64_t ram_end_pa;
    uint64_t ramdisk_pa;
    uint64_t ramdisk_size;
    uint64_t fb_pa;
    uint32_t fb_width;
    uint32_t fb_height;
    uint32_t fb_pitch;
    uint32_t fb_bpp;
    uint32_t fb_pixel_fmt; /* 0 = BGRX, 1 = RGBX */
    uint32_t flags;
    uint64_t dtb_pa;
    uint8_t bootargs[128];
} Arm64EfiBootInfo;

_Static_assert(sizeof(Arm64EfiBootInfo) == 200, "Arm64EfiBootInfo size mismatch");

typedef struct __attribute__((packed)) {
    uint8_t magic[8]; /* "XUSPARSE" */
    uint64_t total_size;
    uint32_t block_size;
    uint32_t num_entries;
} XuSparseHdr;

extern void a64_efi_handoff(
    uint64_t kernel_src,
    uint64_t kernel_size,
    uint64_t ramdisk_pa,
    uint64_t ramdisk_size,
    uint64_t dtb_src,
    uint64_t dtb_size,
    uint64_t bootinfo_src
);

__attribute__((used)) void *memset(void *dst, int c, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)c;
    return dst;
}

__attribute__((used)) void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

static void mem_zero(void *dst, size_t n) {
    memset(dst, 0, n);
}

static void mem_copy(void *dst, const void *src, size_t n) {
    memcpy(dst, src, n);
}

static int guid_eq(const EFI_GUID *a, const EFI_GUID *b) {
    if (a->Data1 != b->Data1 || a->Data2 != b->Data2 || a->Data3 != b->Data3) return 0;
    for (int i = 0; i < 8; i++) {
        if (a->Data4[i] != b->Data4[i]) return 0;
    }
    return 1;
}

static uint32_t be32(const void *p) {
    const uint8_t *b = (const uint8_t *)p;
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

static void con_puts(EFI_SYSTEM_TABLE *st, const char *s) {
    if (!st || !st->ConOut) return;
    CHAR16 buf[128];
    int k = 0;
    for (int i = 0; s[i]; i++) {
        if (s[i] == '\n') {
            if (k >= 125) {
                buf[k] = 0;
                st->ConOut->OutputString(st->ConOut, buf);
                k = 0;
            }
            buf[k++] = u'\r';
            buf[k++] = u'\n';
        } else {
            buf[k++] = (CHAR16)(uint8_t)s[i];
            if (k >= 126) {
                buf[k] = 0;
                st->ConOut->OutputString(st->ConOut, buf);
                k = 0;
            }
        }
    }
    if (k > 0) {
        buf[k] = 0;
        st->ConOut->OutputString(st->ConOut, buf);
    }
}

static void con_put_hex(EFI_SYSTEM_TABLE *st, uint64_t val) {
    const char *hex = "0123456789ABCDEF";
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; i++) {
        buf[2 + i] = hex[(val >> ((15 - i) * 4)) & 0xF];
    }
    buf[18] = 0;
    con_puts(st, buf);
}

static void con_put_dec(EFI_SYSTEM_TABLE *st, uint64_t val) {
    char tmp[24];
    int n = 0;
    if (val == 0) {
        con_puts(st, "0");
        return;
    }
    while (val > 0 && n < 22) {
        tmp[n++] = (char)('0' + (val % 10));
        val /= 10;
    }
    char out[24];
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
    con_puts(st, out);
}

static EFI_STATUS load_file_high(
    EFI_BOOT_SERVICES *bs,
    EFI_FILE_PROTOCOL *root,
    const CHAR16 *path,
    uint64_t min_safe_pa,
    uint64_t preferred_pa,
    uint64_t *out_pa,
    uint64_t *out_size
) {
    EFI_FILE_PROTOCOL *fh = NULL;
    EFI_STATUS st = root->Open(root, &fh, path, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(st)) return st;

    uint8_t info_buf[256];
    UINTN info_sz = sizeof(info_buf);
    st = fh->GetInfo(fh, &gEfiFileInfoGuid, &info_sz, info_buf);
    if (EFI_ERROR(st)) {
        fh->Close(fh);
        return st;
    }
    uint64_t fsize = ((EFI_FILE_INFO *)info_buf)->FileSize;
    if (fsize == 0) {
        fh->Close(fh);
        return 0x8000000000000007ULL;
    }

    UINTN pages = (UINTN)((fsize + 4095ULL) / 4096ULL);
    uint64_t addr = 0;
    if (preferred_pa != 0) {
        addr = preferred_pa;
        st = bs->AllocatePages(ALLOCATE_ADDRESS, EFI_LOADER_DATA, pages, &addr);
        if (EFI_ERROR(st)) addr = 0;
    }
    if (addr == 0) {
        st = bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, pages, &addr);
        if (EFI_ERROR(st)) {
            fh->Close(fh);
            return st;
        }
        /* Keep kernel/sparse temp outside [0x40000000, min_safe_pa) if requested */
        if (min_safe_pa != 0 && addr < min_safe_pa && (addr + pages * 4096ULL) > 0x40000000ULL) {
            uint64_t alt = 0;
            uint64_t keep_old = addr;
            EFI_STATUS st2 = bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, pages, &alt);
            if (!EFI_ERROR(st2) && (alt >= min_safe_pa || (alt + pages * 4096ULL) <= 0x40000000ULL)) {
                addr = alt;
                bs->FreePages(keep_old, pages);
            } else if (!EFI_ERROR(st2)) {
                bs->FreePages(alt, pages);
            }
        }
    }

    UINTN to_read = (UINTN)fsize;
    st = fh->Read(fh, &to_read, (void *)(uintptr_t)addr);
    fh->Close(fh);
    if (EFI_ERROR(st) || to_read != fsize) {
        bs->FreePages(addr, pages);
        return EFI_ERROR(st) ? st : 0x8000000000000007ULL;
    }
    *out_pa = addr;
    *out_size = fsize;
    return EFI_SUCCESS;
}

static uint64_t alloc_ramdisk_region(EFI_BOOT_SERVICES *bs, UINTN pages) {
    static const uint64_t candidates[] = {
        0x50000000ULL, 0x54000000ULL, 0x4C000000ULL, 0x48000000ULL,
        0x46000000ULL, 0x58000000ULL, 0ULL
    };
    for (int i = 0; candidates[i] != 0; i++) {
        uint64_t pa = candidates[i];
        if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_ADDRESS, EFI_LOADER_DATA, pages, &pa))) {
            return pa;
        }
    }
    uint64_t pa = 0x5FFFFFFFULL;
    if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_MAX_ADDRESS, EFI_LOADER_DATA, pages, &pa))) {
        return pa;
    }
    if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, pages, &pa))) {
        return pa;
    }
    return 0;
}

static int file_exists(EFI_FILE_PROTOCOL *root, const CHAR16 *path) {
    EFI_FILE_PROTOCOL *fh = NULL;
    if (EFI_ERROR(root->Open(root, &fh, path, EFI_FILE_MODE_READ, 0)) || !fh) {
        return 0;
    }
    fh->Close(fh);
    return 1;
}

static int str_starts(const char *s, const char *pfx) {
    for (int i = 0; pfx[i]; i++) {
        if (s[i] != pfx[i]) return 0;
    }
    return 1;
}

static int str_eq(const char *a, const char *b) {
    int i = 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) return 0;
        i++;
    }
    return a[i] == 0 && b[i] == 0;
}

static void ascii_to_char16_path(const char *src, CHAR16 *dst, int max_chars) {
    int i = 0;
    for (; src[i] && i + 1 < max_chars; i++) {
        char c = src[i];
        dst[i] = (c == '/') ? u'\\' : (CHAR16)(uint8_t)c;
    }
    dst[i] = 0;
}

static int parse_boot_cfg(
    EFI_BOOT_SERVICES *bs,
    EFI_FILE_PROTOCOL *root,
    int *out_installed,
    CHAR16 *out_kernel,
    int max_kernel,
    char *out_bootargs,
    int max_args
) {
    uint64_t cfg_pa = 0, cfg_sz = 0;
    if (EFI_ERROR(load_file_high(bs, root, u"\\boot\\BOOT.CFG", 0, 0, &cfg_pa, &cfg_sz)) || cfg_sz == 0) {
        return 0;
    }
    const char *p = (const char *)(uintptr_t)cfg_pa;
    UINTN pos = 0;
    while (pos < (UINTN)cfg_sz) {
        char line[160];
        int l = 0;
        while (pos < (UINTN)cfg_sz && p[pos] != '\n' && p[pos] != '\r') {
            if (l + 1 < (int)sizeof(line)) line[l++] = p[pos];
            pos++;
        }
        while (pos < (UINTN)cfg_sz && (p[pos] == '\n' || p[pos] == '\r')) pos++;
        line[l] = 0;
        if (str_starts(line, "mode=") && str_eq(line + 5, "installed")) {
            *out_installed = 1;
        } else if (str_starts(line, "kernel=") && line[7]) {
            ascii_to_char16_path(line + 7, out_kernel, max_kernel);
        } else if (str_starts(line, "bootargs=")) {
            int i = 0;
            for (; line[9 + i] && i + 1 < max_args; i++) out_bootargs[i] = line[9 + i];
            out_bootargs[i] = 0;
        }
    }
    bs->FreePages(cfg_pa, (UINTN)((cfg_sz + 4095ULL) / 4096ULL));
    return 1;
}

static EFI_STATUS load_bytes_to_pages(
    EFI_BOOT_SERVICES *bs,
    int use_iso,
    const IsoRoVol *iso,
    int use_xufs,
    const XuFsRoVol *xufs,
    EFI_FILE_PROTOCOL *root,
    const char *path,
    uint64_t min_safe_pa,
    uint64_t preferred_pa,
    int is_ramdisk,
    uint64_t *out_pa,
    uint64_t *out_size
) {
    uint32_t raw_sz = 0U;
    if (use_iso) {
        if (iso_ro_stat(iso, path, NULL, &raw_sz) != 0 || raw_sz == 0U) return 0x800000000000000EULL;
    } else if (use_xufs) {
        if (xufs_ro_stat(xufs, path, &raw_sz) != 0 || raw_sz == 0U) return 0x800000000000000EULL;
    } else if (root) {
        CHAR16 wpath[96];
        ascii_to_char16_path(path, wpath, 96);
        return load_file_high(bs, root, wpath, is_ramdisk ? 0x40800000ULL : min_safe_pa, preferred_pa, out_pa, out_size);
    } else {
        return 0x800000000000000EULL;
    }

    UINTN raw_pages = (UINTN)((raw_sz + 4095U) / 4096U);
    uint64_t raw_pa = 0ULL;
    if (!use_iso && !is_ramdisk && preferred_pa != 0ULL) {
        raw_pa = preferred_pa;
        if (EFI_ERROR(bs->AllocatePages(ALLOCATE_ADDRESS, EFI_LOADER_DATA, raw_pages, &raw_pa))) {
            raw_pa = 0ULL;
        }
    }
    if (raw_pa == 0ULL) {
        if (EFI_ERROR(bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, raw_pages, &raw_pa))) {
            return 0x8000000000000009ULL;
        }
    }

    int rc = use_iso
        ? iso_ro_read_file(iso, path, (uint8_t *)(uintptr_t)raw_pa, raw_sz, &raw_sz)
        : xufs_ro_read_file(xufs, path, (uint8_t *)(uintptr_t)raw_pa, raw_sz, &raw_sz);
    if (rc != 0) {
        bs->FreePages(raw_pa, raw_pages);
        return 0x8000000000000007ULL;
    }

    const uint8_t *rb = (const uint8_t *)(uintptr_t)raw_pa;
    if (gz_ro_is_header(rb, raw_sz)) {
        uint32_t out_sz = gz_ro_uncompressed_size(rb, raw_sz);
        if (out_sz == 0U || out_sz > 96U * 1024U * 1024U) {
            bs->FreePages(raw_pa, raw_pages);
            return 0x8000000000000007ULL;
        }
        UINTN dst_pages = (UINTN)((out_sz + 4095U) / 4096U);
        uint64_t dst_pa = 0ULL;
        if (is_ramdisk) {
            dst_pa = alloc_ramdisk_region(bs, dst_pages);
        } else {
            if (preferred_pa != 0ULL && raw_pa != preferred_pa) {
                dst_pa = preferred_pa;
                if (EFI_ERROR(bs->AllocatePages(ALLOCATE_ADDRESS, EFI_LOADER_DATA, dst_pages, &dst_pa))) {
                    dst_pa = 0ULL;
                }
            }
            if (dst_pa == 0ULL) {
                if (EFI_ERROR(bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, dst_pages, &dst_pa))) {
                    bs->FreePages(raw_pa, raw_pages);
                    return 0x8000000000000009ULL;
                }
                if (min_safe_pa != 0ULL && dst_pa < min_safe_pa && (dst_pa + dst_pages * 4096ULL) > 0x40000000ULL) {
                    uint64_t alt = 0ULL;
                    if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, dst_pages, &alt)) &&
                        (alt >= min_safe_pa || (alt + dst_pages * 4096ULL) <= 0x40000000ULL)) {
                        bs->FreePages(dst_pa, dst_pages);
                        dst_pa = alt;
                    } else if (alt != 0ULL) {
                        bs->FreePages(alt, dst_pages);
                    }
                }
            }
        }
        if (dst_pa == 0ULL) {
            bs->FreePages(raw_pa, raw_pages);
            return 0x8000000000000009ULL;
        }
        uint64_t wk_pa = 0ULL;
        UINTN wk_pages = (UINTN)((sizeof(GzInflateWork) + 4095U) / 4096U);
        if (EFI_ERROR(bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, wk_pages, &wk_pa))) {
            bs->FreePages(dst_pa, dst_pages);
            bs->FreePages(raw_pa, raw_pages);
            return 0x8000000000000009ULL;
        }
        uint32_t inflated = 0U;
        int inf_rc = gz_ro_gzip_inflate_with_work(
            rb, raw_sz, (uint8_t *)(uintptr_t)dst_pa, out_sz, &inflated, (GzInflateWork *)(uintptr_t)wk_pa
        );
        bs->FreePages(wk_pa, wk_pages);
        bs->FreePages(raw_pa, raw_pages);
        if (inf_rc != 0 || inflated != out_sz) {
            bs->FreePages(dst_pa, dst_pages);
            return 0x8000000000000007ULL;
        }
        *out_pa = dst_pa;
        *out_size = (uint64_t)inflated;
        return EFI_SUCCESS;
    }

    if (is_ramdisk) {
        UINTN dst_pages = raw_pages;
        uint64_t dst_pa = alloc_ramdisk_region(bs, dst_pages);
        if (dst_pa == 0ULL) {
            bs->FreePages(raw_pa, raw_pages);
            return 0x8000000000000009ULL;
        }
        mem_copy((void *)(uintptr_t)dst_pa, rb, raw_sz);
        bs->FreePages(raw_pa, raw_pages);
        *out_pa = dst_pa;
        *out_size = raw_sz;
        return EFI_SUCCESS;
    }

    if (min_safe_pa != 0ULL && raw_pa != preferred_pa && raw_pa < min_safe_pa && (raw_pa + raw_pages * 4096ULL) > 0x40000000ULL) {
        uint64_t alt = 0ULL;
        if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, raw_pages, &alt))) {
            if (alt >= min_safe_pa || (alt + raw_pages * 4096ULL) <= 0x40000000ULL) {
                mem_copy((void *)(uintptr_t)alt, rb, raw_sz);
                bs->FreePages(raw_pa, raw_pages);
                raw_pa = alt;
            } else {
                bs->FreePages(alt, raw_pages);
            }
        }
    }
    *out_pa = raw_pa;
    *out_size = raw_sz;
    return EFI_SUCCESS;
}

typedef struct {
    const char *label;
    const char *kernel_path;
    const char *bootargs;
} BootEntry;

EFI_STATUS EFIAPI efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
    EFI_BOOT_SERVICES *bs = SystemTable->BootServices;
    bs->SetWatchdogTimer(0, 0, 0, NULL);

    EFI_LOADED_IMAGE_PROTOCOL *loaded = NULL;
    EFI_STATUS st = bs->HandleProtocol(ImageHandle, &gEfiLoadedImageProtocolGuid, (void **)&loaded);
    if (EFI_ERROR(st) || !loaded) {
        con_puts(SystemTable, "[UEFI] FATAL: LoadedImage protocol unavailable.\n");
        return st;
    }

    uint64_t bounce_pa = 0ULL;
    st = bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, 16, &bounce_pa);
    if (EFI_ERROR(st) || bounce_pa == 0ULL) {
        con_puts(SystemTable, "[UEFI] FATAL: failed allocating I/O bounce buffer.\n");
        return st;
    }
    uint8_t *bounce64k = (uint8_t *)(uintptr_t)bounce_pa;

    EFI_DEVICE_PATH_PROTOCOL *loaded_dp = NULL;
    bs->HandleProtocol(loaded->DeviceHandle, &gEfiDevicePathProtocolGuid, (void **)&loaded_dp);
    uint8_t media_sub = 0U;
    UINTN loaded_pfx_len = uefi_dp_prefix_before_media(loaded_dp, &media_sub);

    UefiBlkCtx blk_ctx;
    IsoRoVol iso_vol;
    XuFsRoVol xufs_vol;
    mem_zero(&blk_ctx, sizeof(blk_ctx));
    mem_zero(&iso_vol, sizeof(iso_vol));
    mem_zero(&xufs_vol, sizeof(xufs_vol));

    int use_iso = 0;
    int use_xufs = 0;
    EFI_FILE_PROTOCOL *root = NULL;

    if (media_sub == 1U &&
        uefi_find_installed_xufs(bs, loaded_dp, loaded_pfx_len, bounce64k, "/boot/ARM64.IMG", &blk_ctx, &xufs_vol) == 0) {
        use_xufs = 1;
    } else if (uefi_find_live_iso(bs, loaded_dp, loaded_pfx_len, bounce64k, &blk_ctx, &iso_vol) == 0) {
        use_iso = 1;
    } else if (uefi_find_installed_xufs(bs, loaded_dp, loaded_pfx_len, bounce64k, "/boot/ARM64.IMG", &blk_ctx, &xufs_vol) == 0) {
        use_xufs = 1;
    } else {
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *sfs = NULL;
        st = bs->HandleProtocol(loaded->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (void **)&sfs);
        if (!EFI_ERROR(st) && sfs) {
            sfs->OpenVolume(sfs, &root);
        }
    }

    if (!use_iso && !use_xufs && !root) {
        bs->FreePages(bounce_pa, 16);
        con_puts(SystemTable, "[UEFI] FATAL: No XuFS root or ISO9660 volume found.\n");
        return 0x800000000000000EULL;
    }

    int cfg_installed = 0;
    char cfg_kernel[64] = "/boot/ARM64.IMG";
    char cfg_bootargs[128] = "ui root=gpt";
    if (use_xufs) {
        uint32_t cfg_sz = 0U;
        char cfg_buf[512];
        if (xufs_ro_read_file(&xufs_vol, "/boot/BOOT.CFG", (uint8_t *)cfg_buf, (uint32_t)(sizeof(cfg_buf) - 1U), &cfg_sz) == 0 && cfg_sz > 0U) {
            uefi_parse_boot_cfg_mem(cfg_buf, cfg_sz, &cfg_installed, cfg_kernel, 64, cfg_bootargs, 128);
        }
        cfg_installed = 1;
    } else if (!use_iso && root) {
        CHAR16 cfg_k16[64] = u"\\boot\\ARM64.IMG";
        parse_boot_cfg(bs, root, &cfg_installed, cfg_k16, 64, cfg_bootargs, 128);
        for (int i = 0; i < 63 && cfg_k16[i]; i++) {
            cfg_kernel[i] = (cfg_k16[i] == u'\\') ? '/' : (char)cfg_k16[i];
            cfg_kernel[i + 1] = 0;
        }
    }

    int has_legacy_xus = (!use_iso && !use_xufs && root) ? file_exists(root, u"\\boot\\DISK.XUS") : 0;
    int installed_mode = use_xufs ? 1 : (use_iso ? 0 : (cfg_installed || !has_legacy_xus));

    static BootEntry live_entries[4] = {
        {"1. XUOS Desktop (Graphical 1280x800)", "/BOOT/ARM64.GZ", "ui"},
        {"2. XUOS Serial Console (Shell)", "/BOOT/ARM64.GZ", "shell"},
        {"3. XUOS Release Console (Production)", "/BOOT/RELEASE.GZ", "shell"},
        {"4. XUOS Mobile Shell (Production)", "/BOOT/MOBILE.GZ", "ui"},
    };
    static BootEntry inst_entries[2] = {
        {"1. XUOS Installed (Persistent GPT XuFS)", "/boot/ARM64.IMG", "ui root=gpt"},
        {"2. XUOS Installed Console (Shell)", "/boot/ARM64.IMG", "shell root=gpt"},
    };
    if (!use_iso && !use_xufs) {
        live_entries[0].kernel_path = "\\boot\\ARM64.IMG";
        live_entries[1].kernel_path = "\\boot\\ARM64.IMG";
        live_entries[2].kernel_path = "\\boot\\RELEASE.IMG";
        live_entries[3].kernel_path = "\\boot\\MOBILE.IMG";
    }
    inst_entries[0].kernel_path = cfg_kernel;
    inst_entries[0].bootargs = cfg_bootargs;
    inst_entries[1].kernel_path = cfg_kernel;

    BootEntry *entries = installed_mode ? inst_entries : live_entries;
    int entry_count = installed_mode ? 2 : 4;
    int timeout_ticks = installed_mode ? 20 : 50;

    con_puts(SystemTable, "\n====================================================\n");
    con_puts(SystemTable, "  XUOS AArch64 UEFI Bootloader (BOOTAA64.EFI)\n");
    con_puts(SystemTable, "====================================================\n");
    if (use_xufs) {
        con_puts(SystemTable, "[UEFI] Boot source: Native XuFS v3 (GPT XUOS_ROOT)\n");
    } else if (use_iso) {
        con_puts(SystemTable, "[UEFI] Boot source: Live ISO9660 (gzip RAM-disk)\n");
    }
    for (int i = 0; i < entry_count; i++) {
        con_puts(SystemTable, "  ");
        con_puts(SystemTable, entries[i].label);
        con_puts(SystemTable, "\n");
    }
    con_puts(SystemTable, installed_mode
        ? "\nPress 1-2 (or Enter for default [1] in 2s): "
        : "\nPress 1-4 (or Enter for default [1] in 5s): ");

    int choice = 0;
    if (SystemTable->ConIn) {
        EFI_INPUT_KEY dummy;
        while (!EFI_ERROR(SystemTable->ConIn->ReadKeyStroke(SystemTable->ConIn, &dummy))) {}
        for (int tick = 0; tick < timeout_ticks; tick++) {
            EFI_INPUT_KEY key;
            if (!EFI_ERROR(SystemTable->ConIn->ReadKeyStroke(SystemTable->ConIn, &key))) {
                if (key.UnicodeChar >= u'1' && key.UnicodeChar < (CHAR16)(u'1' + entry_count)) {
                    choice = (int)(key.UnicodeChar - u'1');
                    char chs[3] = {(char)key.UnicodeChar, '\n', 0};
                    con_puts(SystemTable, chs);
                    break;
                }
                if (key.UnicodeChar == u'\r' || key.UnicodeChar == u'\n') {
                    con_puts(SystemTable, "1\n");
                    choice = 0;
                    break;
                }
                if (key.ScanCode == 0x02 && choice + 1 < entry_count) {
                    choice++;
                } else if (key.ScanCode == 0x01 && choice > 0) {
                    choice--;
                }
            }
            bs->Stall(100000);
        }
    }

    con_puts(SystemTable, "\n[UEFI] Selected: ");
    con_puts(SystemTable, entries[choice].label);
    con_puts(SystemTable, "\n");

    uint64_t kern_pa = 0ULL, kern_sz = 0ULL;
    st = load_bytes_to_pages(
        bs, use_iso, &iso_vol, use_xufs, &xufs_vol, root,
        entries[choice].kernel_path, 0x40800000ULL, 0x40080000ULL, 0,
        &kern_pa, &kern_sz
    );
    if (EFI_ERROR(st)) {
        bs->FreePages(bounce_pa, 16);
        con_puts(SystemTable, "[UEFI] FATAL: failed to load kernel image status=");
        con_put_hex(SystemTable, st);
        con_puts(SystemTable, "\n");
        if (root) root->Close(root);
        return st;
    }
    con_puts(SystemTable, "[UEFI] Kernel loaded at ");
    con_put_hex(SystemTable, kern_pa);
    con_puts(SystemTable, " size=");
    con_put_dec(SystemTable, kern_sz);
    con_puts(SystemTable, " B\n");

    uint64_t ramdisk_pa = 0ULL, ramdisk_sz = 0ULL;
    if (!installed_mode && use_iso) {
        if (!EFI_ERROR(load_bytes_to_pages(
            bs, 1, &iso_vol, 0, &xufs_vol, NULL,
            "/BOOT/DISK.GZ", 0x40800000ULL, 0ULL, 1,
            &ramdisk_pa, &ramdisk_sz
        ))) {
            con_puts(SystemTable, "[UEFI] Expanded XuFS RAM-disk at ");
            con_put_hex(SystemTable, ramdisk_pa);
            con_puts(SystemTable, " (");
            con_put_dec(SystemTable, ramdisk_sz / 1048576ULL);
            con_puts(SystemTable, " MiB)\n");
        }
    } else if (!installed_mode && has_legacy_xus && root) {
        uint64_t sparse_pa = 0ULL, sparse_sz = 0ULL;
        if (!EFI_ERROR(load_file_high(bs, root, u"\\boot\\DISK.XUS", 0x40800000ULL, 0, &sparse_pa, &sparse_sz)) &&
            sparse_sz >= sizeof(XuSparseHdr)) {
        const XuSparseHdr *hdr = (const XuSparseHdr *)(uintptr_t)sparse_pa;
        if (hdr->magic[0] == 'X' && hdr->magic[1] == 'U' && hdr->magic[2] == 'S' && hdr->magic[3] == 'P' &&
            hdr->magic[4] == 'A' && hdr->magic[5] == 'R' && hdr->magic[6] == 'S' && hdr->magic[7] == 'E' &&
            hdr->block_size == 4096U && hdr->total_size >= 512ULL &&
            (uint64_t)hdr->num_entries * 4100ULL + sizeof(XuSparseHdr) <= sparse_sz) {
            UINTN rd_pages = (UINTN)((hdr->total_size + 4095ULL) / 4096ULL);
            ramdisk_pa = alloc_ramdisk_region(bs, rd_pages);
            if (ramdisk_pa != 0) {
                ramdisk_sz = hdr->total_size;
                mem_zero((void *)(uintptr_t)ramdisk_pa, (size_t)ramdisk_sz);
                const uint8_t *cur = (const uint8_t *)(uintptr_t)(sparse_pa + sizeof(XuSparseHdr));
                for (uint32_t i = 0; i < hdr->num_entries; i++) {
                    uint32_t blk_idx = (uint32_t)cur[0] | ((uint32_t)cur[1] << 8) |
                                       ((uint32_t)cur[2] << 16) | ((uint32_t)cur[3] << 24);
                    uint64_t off = (uint64_t)blk_idx * 4096ULL;
                    if (off + 4096ULL <= ramdisk_sz) {
                        mem_copy((void *)(uintptr_t)(ramdisk_pa + off), cur + 4, 4096);
                    }
                    cur += 4100;
                }
                con_puts(SystemTable, "[UEFI] Expanded XuFS RAM-disk at ");
                con_put_hex(SystemTable, ramdisk_pa);
                con_puts(SystemTable, " (");
                con_put_dec(SystemTable, ramdisk_sz / 1048576ULL);
                con_puts(SystemTable, " MiB)\n");
            }
        }
            bs->FreePages(sparse_pa, (UINTN)((sparse_sz + 4095ULL) / 4096ULL));
        }
    }
    if (root) root->Close(root);
    bs->FreePages(bounce_pa, 16);

    /* Query UEFI GOP framebuffer (prefer 1280x800 32bpp BGRX/RGBX when available). */
    uint64_t fb_pa = 0;
    uint32_t fb_w = 0, fb_h = 0, fb_pitch = 0, fb_bpp = 0, fb_fmt = 0;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    if (!EFI_ERROR(bs->LocateProtocol(&gEfiGraphicsOutputProtocolGuid, NULL, (void **)&gop)) &&
        gop && gop->Mode && gop->Mode->Info) {
        if (!(gop->Mode->Info->HorizontalResolution == 1280 &&
              gop->Mode->Info->VerticalResolution == 800 &&
              (gop->Mode->Info->PixelFormat == 0 || gop->Mode->Info->PixelFormat == 1))) {
            for (uint32_t m = 0; m < gop->Mode->MaxMode; m++) {
                EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *mi = NULL;
                UINTN msz = 0;
                if (!EFI_ERROR(gop->QueryMode(gop, m, &msz, &mi)) && mi) {
                    if (mi->HorizontalResolution == 1280 && mi->VerticalResolution == 800 &&
                        (mi->PixelFormat == 0 || mi->PixelFormat == 1)) {
                        gop->SetMode(gop, m);
                        break;
                    }
                }
            }
        }
        if (gop->Mode->FrameBufferBase != 0 &&
            (gop->Mode->Info->PixelFormat == 0 || gop->Mode->Info->PixelFormat == 1)) {
            fb_pa = gop->Mode->FrameBufferBase;
            fb_w = gop->Mode->Info->HorizontalResolution;
            fb_h = gop->Mode->Info->VerticalResolution;
            fb_pitch = gop->Mode->Info->PixelsPerScanLine * 4U;
            fb_bpp = 32U;
            fb_fmt = (uint32_t)gop->Mode->Info->PixelFormat;
            con_puts(SystemTable, "[UEFI] GOP framebuffer ");
            con_put_dec(SystemTable, fb_w);
            con_puts(SystemTable, "x");
            con_put_dec(SystemTable, fb_h);
            con_puts(SystemTable, "x32 @ ");
            con_put_hex(SystemTable, fb_pa);
            con_puts(SystemTable, "\n");
        }
    }

    /* Copy Firmware DTB from ConfigurationTable if present. */
    uint64_t dtb_src = 0, dtb_sz = 0;
    for (UINTN i = 0; i < SystemTable->NumberOfTableEntries; i++) {
        if (guid_eq(&SystemTable->ConfigurationTable[i].VendorGuid, &gEfiDtbTableGuid)) {
            const void *fdt = SystemTable->ConfigurationTable[i].VendorTable;
            if (fdt && be32(fdt) == 0xD00DFEEDU) {
                uint32_t tsz = be32((const uint8_t *)fdt + 4);
                if (tsz >= 64U && tsz <= 0x70000U) {
                    UINTN dpages = (UINTN)((tsz + 4095ULL) / 4096ULL);
                    uint64_t dpa = 0;
                    if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, dpages, &dpa))) {
                        mem_copy((void *)(uintptr_t)dpa, fdt, tsz);
                        dtb_src = dpa;
                        dtb_sz = tsz;
                    }
                }
            }
            break;
        }
    }

    /* Fetch UEFI Memory Map -> compute ram_end_pa -> ExitBootServices(). */
    static uint8_t mmap_buf[32768] __attribute__((aligned(16)));
    UINTN mmap_sz = sizeof(mmap_buf);
    UINTN map_key = 0, desc_sz = 0;
    uint32_t desc_ver = 0;
    uint64_t ram_end_pa = 0x50000000ULL;

    for (int attempt = 0; attempt < 2; attempt++) {
        mmap_sz = sizeof(mmap_buf);
        st = bs->GetMemoryMap(&mmap_sz, (EFI_MEMORY_DESCRIPTOR *)mmap_buf, &map_key, &desc_sz, &desc_ver);
        if (EFI_ERROR(st) || desc_sz == 0) {
            con_puts(SystemTable, "[UEFI] FATAL: GetMemoryMap failed.\n");
            return st;
        }
        uint64_t max_end = 0;
        for (UINTN off = 0; off + desc_sz <= mmap_sz; off += desc_sz) {
            const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(mmap_buf + off);
            uint64_t seg_start = d->PhysicalStart;
            uint64_t seg_end = seg_start + d->NumberOfPages * 4096ULL;
            if (d->Type <= 7 || d->Type == 9) {
                if (seg_start >= 0x40000000ULL && seg_start < 0x60000000ULL) {
                    if (seg_end > 0x60000000ULL) seg_end = 0x60000000ULL;
                    if (seg_end > max_end) max_end = seg_end;
                }
            }
        }
        if (max_end >= 0x50000000ULL) {
            ram_end_pa = max_end;
        }
        st = bs->ExitBootServices(ImageHandle, map_key);
        if (!EFI_ERROR(st)) {
            break;
        }
    }
    if (EFI_ERROR(st)) {
        con_puts(SystemTable, "[UEFI] FATAL: ExitBootServices failed.\n");
        return st;
    }

    static Arm64EfiBootInfo bi __attribute__((aligned(16)));
    mem_zero(&bi, sizeof(bi));
    bi.magic = A64_EFI_BOOTINFO_MAGIC;
    bi.ram_end_pa = ram_end_pa;
    bi.ramdisk_pa = ramdisk_pa;
    bi.ramdisk_size = ramdisk_sz;
    bi.fb_pa = fb_pa;
    bi.fb_width = fb_w;
    bi.fb_height = fb_h;
    bi.fb_pitch = fb_pitch;
    bi.fb_bpp = fb_bpp;
    bi.fb_pixel_fmt = fb_fmt;
    bi.flags = 1U;
    bi.dtb_pa = (dtb_sz != 0) ? 0x40000000ULL : 0ULL;

    const char *ba = entries[choice].bootargs;
    for (int i = 0; ba[i] && i < 127; i++) {
        bi.bootargs[i] = (uint8_t)ba[i];
    }

    a64_efi_handoff(
        kern_pa,
        kern_sz,
        ramdisk_pa,
        ramdisk_sz,
        dtb_src,
        dtb_sz,
        (uint64_t)(uintptr_t)&bi
    );
    return EFI_SUCCESS;
}
