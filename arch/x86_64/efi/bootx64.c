/* Freestanding x86_64 UEFI Bootloader (BOOTX64.EFI) for XUOS Live/Installer ISO & Installed GPT Disk */

#include <stdint.h>
#include <stddef.h>

typedef uint64_t UINTN;
typedef uint64_t EFI_STATUS;
typedef void *EFI_HANDLE;
typedef uint16_t CHAR16;

#define EFIAPI __attribute__((ms_abi))
#define EFI_SUCCESS 0ULL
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
    void *ConfigurationTable;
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
typedef struct {
    EFI_GUID VendorGuid;
    void *VendorTable;
} EFI_CONFIGURATION_TABLE;

static const EFI_GUID gEfiGraphicsOutputProtocolGuid = {
    0x9042A9DE, 0x23DC, 0x4A38, {0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A}
};
static const EFI_GUID gEfiAcpi20TableGuid = {
    0x8868E871, 0xE4F1, 0x11D3, {0xBC, 0x22, 0x00, 0x80, 0xC7, 0x3C, 0x88, 0x81}
};
static const EFI_GUID gEfiAcpi10TableGuid = {
    0xEB9D2D30, 0x2D88, 0x11D3, {0x9A, 0x16, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D}
};

static int guid_eq(const EFI_GUID *a, const EFI_GUID *b) {
    if (a->Data1 != b->Data1 || a->Data2 != b->Data2 || a->Data3 != b->Data3) return 0;
    for (int i = 0; i < 8; i++) {
        if (a->Data4[i] != b->Data4[i]) return 0;
    }
    return 1;
}

static uint64_t find_efi_acpi_rsdp(EFI_SYSTEM_TABLE *st) {
    if (!st || !st->ConfigurationTable) return 0ULL;
    const EFI_CONFIGURATION_TABLE *tbl = (const EFI_CONFIGURATION_TABLE *)st->ConfigurationTable;
    uint64_t rsdp_v1 = 0ULL;
    for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
        if (guid_eq(&tbl[i].VendorGuid, &gEfiAcpi20TableGuid) && tbl[i].VendorTable) {
            return (uint64_t)(uintptr_t)tbl[i].VendorTable;
        }
        if (rsdp_v1 == 0ULL && guid_eq(&tbl[i].VendorGuid, &gEfiAcpi10TableGuid) && tbl[i].VendorTable) {
            rsdp_v1 = (uint64_t)(uintptr_t)tbl[i].VendorTable;
        }
    }
    return rsdp_v1;
}

#include "../../common/efi_boot_ro.h"

typedef struct __attribute__((packed)) {
    uint8_t magic[8];
    uint64_t total_size;
    uint32_t block_size;
    uint32_t num_entries;
} XuSparseHdr;

typedef struct __attribute__((packed)) {
    uint8_t e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf64_Ehdr;

typedef struct __attribute__((packed)) {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} Elf64_Phdr;

typedef struct __attribute__((packed)) {
    uint8_t e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint32_t e_entry;
    uint32_t e_phoff;
    uint32_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf32_Ehdr;

typedef struct __attribute__((packed)) {
    uint32_t p_type;
    uint32_t p_offset;
    uint32_t p_vaddr;
    uint32_t p_paddr;
    uint32_t p_filesz;
    uint32_t p_memsz;
    uint32_t p_flags;
    uint32_t p_align;
} Elf32_Phdr;

typedef struct __attribute__((packed)) {
    uint32_t size;
    uint64_t base;
    uint64_t length;
    uint32_t type;
} MbMmapEntry;

typedef struct __attribute__((packed)) {
    uint32_t mod_start;
    uint32_t mod_end;
    uint32_t cmdline;
    uint32_t reserved;
} MbModule;

typedef struct {
    uint64_t dst;
    uint64_t src;
    uint64_t file_sz;
    uint64_t mem_sz;
} X64LoadSeg;

typedef struct {
    uint64_t entry64;
    uint64_t mb_magic;
    uint64_t mb_info_pa;
    uint64_t seg_count;
    X64LoadSeg segs[8];
} X64HandoffInfo;

extern void EFIAPI x64_efi_handoff(const X64HandoffInfo *info);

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

static int file_exists(EFI_FILE_PROTOCOL *root, const CHAR16 *path) {
    EFI_FILE_PROTOCOL *fh = NULL;
    if (EFI_ERROR(root->Open(root, &fh, path, EFI_FILE_MODE_READ, 0)) || !fh) {
        return 0;
    }
    fh->Close(fh);
    return 1;
}

static EFI_STATUS load_file_below_1g(
    EFI_BOOT_SERVICES *bs,
    EFI_FILE_PROTOCOL *root,
    const CHAR16 *path,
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
    uint64_t addr = 0x3FFFFFFFULL;
    st = bs->AllocatePages(ALLOCATE_MAX_ADDRESS, EFI_LOADER_DATA, pages, &addr);
    if (EFI_ERROR(st)) {
        fh->Close(fh);
        return st;
    }
    /* Avoid low kernel window [0x01000000, 0x02400000) */
    if (addr < 0x02400000ULL && (addr + pages * 4096ULL) > 0x01000000ULL) {
        uint64_t keep_old = addr;
        uint64_t alt = 0x3FFFFFFFULL;
        if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_MAX_ADDRESS, EFI_LOADER_DATA, pages, &alt)) &&
            alt >= 0x02400000ULL) {
            addr = alt;
            bs->FreePages(keep_old, pages);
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

static uint64_t alloc_below_1g_safe(EFI_BOOT_SERVICES *bs, UINTN pages) {
    uint64_t pa = 0x3FFFFFFFULL;
    if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_MAX_ADDRESS, EFI_LOADER_DATA, pages, &pa))) {
        if (pa < 0x02400000ULL && (pa + pages * 4096ULL) > 0x01000000ULL) {
            uint64_t alt = 0x3FFFFFFFULL;
            if (!EFI_ERROR(bs->AllocatePages(ALLOCATE_MAX_ADDRESS, EFI_LOADER_DATA, pages, &alt)) &&
                alt >= 0x02400000ULL) {
                bs->FreePages(pa, pages);
                return alt;
            }
        }
        return pa;
    }
    return 0;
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
    if (EFI_ERROR(load_file_below_1g(bs, root, u"\\boot\\BOOT.CFG", &cfg_pa, &cfg_sz)) || cfg_sz == 0) {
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

static EFI_STATUS load_bytes_to_pages_x64(
    EFI_BOOT_SERVICES *bs,
    int use_iso,
    const IsoRoVol *iso,
    int use_xufs,
    const XuFsRoVol *xufs,
    EFI_FILE_PROTOCOL *root,
    const char *path,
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
        return load_file_below_1g(bs, root, wpath, out_pa, out_size);
    } else {
        return 0x800000000000000EULL;
    }

    UINTN raw_pages = (UINTN)((raw_sz + 4095U) / 4096U);
    uint64_t raw_pa = 0ULL;
    if (EFI_ERROR(bs->AllocatePages(ALLOCATE_ANY_PAGES, EFI_LOADER_DATA, raw_pages, &raw_pa)) || raw_pa == 0ULL) {
        return 0x8000000000000009ULL;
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
        uint64_t dst_pa = alloc_below_1g_safe(bs, dst_pages);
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

    uint64_t dst_pa = alloc_below_1g_safe(bs, raw_pages);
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

typedef struct {
    const char *label;
    const char *kernel_path;
    const char *bootargs;
} BootEntry;

EFI_STATUS EFIAPI efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
    EFI_BOOT_SERVICES *bs = SystemTable->BootServices;
    bs->SetWatchdogTimer(0, 0, 0, NULL);

    /* Reserve kernel early scratch arena [0x01040000, 0x01100000) before UEFI allocates loader buffers. */
    for (uint64_t sa = 0x01040000ULL; sa < 0x01100000ULL; sa += 0x10000ULL) {
        uint64_t req_pa = sa;
        (void)bs->AllocatePages(ALLOCATE_ADDRESS, EFI_LOADER_DATA, 16, &req_pa);
    }
    uint64_t acpi_rsdp_pa = find_efi_acpi_rsdp(SystemTable);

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
        uefi_find_installed_xufs(bs, loaded_dp, loaded_pfx_len, bounce64k, "/boot/OS.ELF", &blk_ctx, &xufs_vol) == 0) {
        use_xufs = 1;
    } else if (uefi_find_live_iso(bs, loaded_dp, loaded_pfx_len, bounce64k, &blk_ctx, &iso_vol) == 0) {
        use_iso = 1;
    } else if (uefi_find_installed_xufs(bs, loaded_dp, loaded_pfx_len, bounce64k, "/boot/OS.ELF", &blk_ctx, &xufs_vol) == 0) {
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
    char cfg_kernel[64] = "/boot/OS.ELF";
    char cfg_bootargs[128] = "ui root=gpt";
    if (use_xufs) {
        uint32_t cfg_sz = 0U;
        char cfg_buf[512];
        if (xufs_ro_read_file(&xufs_vol, "/boot/BOOT.CFG", (uint8_t *)cfg_buf, (uint32_t)(sizeof(cfg_buf) - 1U), &cfg_sz) == 0 && cfg_sz > 0U) {
            uefi_parse_boot_cfg_mem(cfg_buf, cfg_sz, &cfg_installed, cfg_kernel, 64, cfg_bootargs, 128);
        }
        cfg_installed = 1;
    } else if (!use_iso && root) {
        CHAR16 cfg_k16[64] = u"\\boot\\OS.ELF";
        parse_boot_cfg(bs, root, &cfg_installed, cfg_k16, 64, cfg_bootargs, 128);
        for (int i = 0; i < 63 && cfg_k16[i]; i++) {
            cfg_kernel[i] = (cfg_k16[i] == u'\\') ? '/' : (char)cfg_k16[i];
            cfg_kernel[i + 1] = 0;
        }
    }

    int has_ramdisk_file = (!use_iso && !use_xufs && root) ? file_exists(root, u"\\boot\\DISK.XUS") : 0;
    int installed_mode = use_xufs ? 1 : (use_iso ? 0 : (cfg_installed || !has_ramdisk_file));

    static BootEntry live_entries[5] = {
        {"1. XUOS Desktop (Graphical Auto)", "/BOOT/OS.GZ", "ui"},
        {"2. XUOS Serial Console / Installer", "/BOOT/OS.GZ", ""},
        {"3. XUOS Release Desktop (Production)", "/BOOT/OS_REL.GZ", "ui"},
        {"4. XUOS Release Console (Production)", "/BOOT/OS_REL.GZ", ""},
        {"5. Install XUOS to Disk (Graphical Installer)", "/BOOT/OS.GZ", "ui installer"},
    };
    static BootEntry inst_entries[2] = {
        {"1. XUOS Installed (Persistent GPT XuFS)", "/boot/OS.ELF", "ui root=gpt"},
        {"2. XUOS Installed Console (Shell)", "/boot/OS.ELF", "root=gpt"},
    };
    if (!use_iso && !use_xufs) {
        live_entries[0].kernel_path = "\\boot\\OS.ELF";
        live_entries[1].kernel_path = "\\boot\\OS.ELF";
        live_entries[2].kernel_path = "\\boot\\OS_REL.ELF";
        live_entries[3].kernel_path = "\\boot\\OS_REL.ELF";
        live_entries[4].kernel_path = "\\boot\\OS.ELF";
    }
    inst_entries[0].kernel_path = cfg_kernel;
    inst_entries[0].bootargs = cfg_bootargs;
    inst_entries[1].kernel_path = cfg_kernel;

    BootEntry *entries = installed_mode ? inst_entries : live_entries;
    int entry_count = installed_mode ? 2 : 5;
    int timeout_ticks = installed_mode ? 20 : 50;

    con_puts(SystemTable, "\n====================================================\n");
    con_puts(SystemTable, "  XUOS x86_64 UEFI Bootloader (BOOTX64.EFI)\n");
    con_puts(SystemTable, "====================================================\n");
    if (use_xufs) {
        con_puts(SystemTable, "[UEFI] Boot source: Native XuFS v4 (GPT XUOS_ROOT)\n");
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
        : "\nPress 1-4, or 5/I to Install XUOS (Enter for default [1] in 5s): ");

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
                if (!installed_mode && (key.UnicodeChar == u'i' || key.UnicodeChar == u'I')) {
                    choice = 4;
                    con_puts(SystemTable, "5\n");
                    break;
                }
                if (key.UnicodeChar == u'\r' || key.UnicodeChar == u'\n') {
                    con_puts(SystemTable, "1\n");
                    choice = 0;
                    break;
                }
            }
            bs->Stall(100000);
        }
    }

    con_puts(SystemTable, "\n[UEFI] Selected: ");
    con_puts(SystemTable, entries[choice].label);
    con_puts(SystemTable, "\n");

    uint64_t elf_pa = 0, elf_sz = 0;
    st = load_bytes_to_pages_x64(
        bs, use_iso, &iso_vol, use_xufs, &xufs_vol, root,
        entries[choice].kernel_path, &elf_pa, &elf_sz
    );
    if (EFI_ERROR(st) || elf_sz < sizeof(Elf64_Ehdr)) {
        bs->FreePages(bounce_pa, 16);
        con_puts(SystemTable, "[UEFI] FATAL: failed to load kernel ELF.\n");
        if (root) root->Close(root);
        return EFI_ERROR(st) ? st : 0x8000000000000007ULL;
    }

    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)(uintptr_t)elf_pa;
    const Elf32_Ehdr *eh32 = (const Elf32_Ehdr *)(uintptr_t)elf_pa;
    int is_elf64 = (eh->e_ident[0] == 0x7F && eh->e_ident[1] == 'E' && eh->e_ident[2] == 'L' && eh->e_ident[3] == 'F' &&
                    eh->e_ident[4] == 2 && eh->e_machine == 62 && eh->e_phnum > 0 && eh->e_phnum <= 8 &&
                    eh->e_phoff + (uint64_t)eh->e_phnum * sizeof(Elf64_Phdr) <= elf_sz);
    int is_elf32 = (eh32->e_ident[0] == 0x7F && eh32->e_ident[1] == 'E' && eh32->e_ident[2] == 'L' && eh32->e_ident[3] == 'F' &&
                    eh32->e_ident[4] == 1 && eh32->e_machine == 3 && eh32->e_phnum > 0 && eh32->e_phnum <= 8 &&
                    (uint64_t)eh32->e_phoff + (uint64_t)eh32->e_phnum * sizeof(Elf32_Phdr) <= elf_sz);
    if (!is_elf64 && !is_elf32) {
        con_puts(SystemTable, "[UEFI] FATAL: invalid x86_64 kernel ELF header.\n");
        root->Close(root);
        return 0x8000000000000007ULL;
    }

    static X64HandoffInfo handoff;
    mem_zero(&handoff, sizeof(handoff));
    const Elf64_Phdr *phs64 = (const Elf64_Phdr *)(uintptr_t)(elf_pa + eh->e_phoff);
    const Elf32_Phdr *phs32 = (const Elf32_Phdr *)(uintptr_t)(elf_pa + eh32->e_phoff);
    uint16_t phnum = is_elf64 ? eh->e_phnum : eh32->e_phnum;
    uint64_t efi_entry64 = 0;
    for (uint16_t i = 0; i < phnum; i++) {
        uint32_t p_type = is_elf64 ? phs64[i].p_type : phs32[i].p_type;
        uint64_t p_offset = is_elf64 ? phs64[i].p_offset : (uint64_t)phs32[i].p_offset;
        uint64_t p_vaddr = is_elf64 ? phs64[i].p_vaddr : (uint64_t)phs32[i].p_vaddr;
        uint64_t p_paddr = is_elf64 ? phs64[i].p_paddr : (uint64_t)phs32[i].p_paddr;
        uint64_t p_filesz = is_elf64 ? phs64[i].p_filesz : (uint64_t)phs32[i].p_filesz;
        uint64_t p_memsz = is_elf64 ? phs64[i].p_memsz : (uint64_t)phs32[i].p_memsz;
        if (p_type != 1 || p_memsz == 0) continue;
        if (p_offset + p_filesz > elf_sz || p_filesz > p_memsz) {
            con_puts(SystemTable, "[UEFI] FATAL: corrupt ELF PT_LOAD.\n");
            root->Close(root);
            return 0x8000000000000007ULL;
        }
        uint64_t dst = (p_paddr != 0) ? p_paddr : p_vaddr;
        if (handoff.seg_count >= 8) break;
        X64LoadSeg *sg = &handoff.segs[handoff.seg_count++];
        sg->dst = dst;
        sg->src = elf_pa + p_offset;
        sg->file_sz = p_filesz;
        sg->mem_sz = p_memsz;

        if (efi_entry64 == 0 && p_filesz >= 64) {
            const uint8_t *segp = (const uint8_t *)(uintptr_t)sg->src;
            uint64_t lim = (p_filesz > 4096) ? 4096 : p_filesz;
            for (uint64_t off = 0; off + 16 <= lim; off += 4) {
                if (segp[off] == 'X' && segp[off + 1] == 'U' && segp[off + 2] == '6' && segp[off + 3] == '4' &&
                    segp[off + 4] == 'E' && segp[off + 5] == 'F' && segp[off + 6] == 'I' && segp[off + 7] == 0) {
                    efi_entry64 = *(const uint64_t *)(segp + off + 8);
                    break;
                }
            }
        }
    }
    if (handoff.seg_count == 0 || efi_entry64 == 0) {
        bs->FreePages(bounce_pa, 16);
        con_puts(SystemTable, "[UEFI] FATAL: missing XU64EFI entrypoint in kernel ELF.\n");
        if (root) root->Close(root);
        return 0x8000000000000007ULL;
    }

    con_puts(SystemTable, "[UEFI] ELF staged at ");
    con_put_hex(SystemTable, elf_pa);
    con_puts(SystemTable, " entry64=");
    con_put_hex(SystemTable, efi_entry64);
    con_puts(SystemTable, " segs=");
    con_put_dec(SystemTable, handoff.seg_count);
    con_puts(SystemTable, "\n");

    uint64_t ramdisk_pa = 0, ramdisk_sz = 0;
    if (!installed_mode && use_iso) {
        if (!EFI_ERROR(load_bytes_to_pages_x64(
            bs, 1, &iso_vol, 0, &xufs_vol, NULL,
            "/BOOT/DISK.GZ", &ramdisk_pa, &ramdisk_sz
        ))) {
            con_puts(SystemTable, "[UEFI] Expanded XuFS RAM-disk at ");
            con_put_hex(SystemTable, ramdisk_pa);
            con_puts(SystemTable, " (");
            con_put_dec(SystemTable, ramdisk_sz / 1048576ULL);
            con_puts(SystemTable, " MiB)\n");
        }
    } else if (!installed_mode && has_ramdisk_file && root) {
        uint64_t sparse_pa = 0, sparse_sz = 0;
        if (!EFI_ERROR(load_file_below_1g(bs, root, u"\\boot\\DISK.XUS", &sparse_pa, &sparse_sz)) &&
            sparse_sz >= sizeof(XuSparseHdr)) {
            const XuSparseHdr *hdr = (const XuSparseHdr *)(uintptr_t)sparse_pa;
            if (hdr->magic[0] == 'X' && hdr->magic[1] == 'U' && hdr->magic[2] == 'S' && hdr->magic[3] == 'P' &&
                hdr->magic[4] == 'A' && hdr->magic[5] == 'R' && hdr->magic[6] == 'S' && hdr->magic[7] == 'E' &&
                hdr->block_size == 4096U && hdr->total_size >= 512ULL &&
                (uint64_t)hdr->num_entries * 4100ULL + sizeof(XuSparseHdr) <= sparse_sz) {
                UINTN rd_pages = (UINTN)((hdr->total_size + 4095ULL) / 4096ULL);
                ramdisk_pa = alloc_below_1g_safe(bs, rd_pages);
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

    /* Query UEFI GOP framebuffer: keep native >=1024x720 mode, else pick 1280x800 or best 32bpp mode. */
    uint64_t fb_pa = 0;
    uint32_t fb_w = 0, fb_h = 0, fb_pitch = 0, fb_bpp = 0, fb_fmt = 1U;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    if (!EFI_ERROR(bs->LocateProtocol(&gEfiGraphicsOutputProtocolGuid, NULL, (void **)&gop)) &&
        gop && gop->Mode && gop->Mode->Info) {
        uint32_t cur_w = gop->Mode->Info->HorizontalResolution;
        uint32_t cur_h = gop->Mode->Info->VerticalResolution;
        int cur_fmt = gop->Mode->Info->PixelFormat;
        int keep_cur = (cur_fmt == 0 || cur_fmt == 1) &&
                       cur_w >= 1280U && cur_h >= 800U &&
                       cur_w <= 3840U && cur_h <= 2160U;
        if (!keep_cur) {
            uint32_t best_mode = 0xFFFFFFFFU;
            uint64_t best_area = 0ULL;
            for (uint32_t m = 0; m < gop->Mode->MaxMode; m++) {
                EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *mi = NULL;
                UINTN msz = 0;
                if (!EFI_ERROR(gop->QueryMode(gop, m, &msz, &mi)) && mi) {
                    if (mi->PixelFormat != 0 && mi->PixelFormat != 1) continue;
                    if (mi->HorizontalResolution == 1440U && mi->VerticalResolution == 900U) {
                        best_mode = m;
                        best_area = 0xFFFFFFFFFFFFULL;
                        break;
                    }
                    if (mi->HorizontalResolution == 1280U && mi->VerticalResolution == 800U && best_area < 1280ULL * 800ULL) {
                        best_area = 1280ULL * 800ULL;
                        best_mode = m;
                    }
                    if (mi->HorizontalResolution >= 800U && mi->VerticalResolution >= 600U &&
                        mi->HorizontalResolution <= 1920U && mi->VerticalResolution <= 1200U) {
                        uint64_t area = (uint64_t)mi->HorizontalResolution * (uint64_t)mi->VerticalResolution;
                        if (area > best_area) {
                            best_area = area;
                            best_mode = m;
                        }
                    }
                }
            }
            if (best_mode != 0xFFFFFFFFU) {
                gop->SetMode(gop, best_mode);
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
        }
    }

    /* Stage Multiboot1 struct + cmdline + mod + E820 mmap in < 1 GiB page-safe arena */
    uint64_t mb_arena = alloc_below_1g_safe(bs, 4);
    if (mb_arena == 0) {
        con_puts(SystemTable, "[UEFI] FATAL: failed to allocate Multiboot1 handoff arena.\n");
        return 0x8000000000000009ULL;
    }
    mem_zero((void *)(uintptr_t)mb_arena, 16384);
    uint8_t *mb_raw = (uint8_t *)(uintptr_t)mb_arena;
    uint8_t *cmd_buf = mb_raw + 256;
    MbModule *mod_buf = (MbModule *)(mb_raw + 512);
    uint8_t *mmap_mb = mb_raw + 1024;

    const char *ba = entries[choice].bootargs;
    for (int i = 0; ba[i] && i < 200; i++) cmd_buf[i] = (uint8_t)ba[i];

    if (ramdisk_pa != 0 && ramdisk_sz > 0) {
        mod_buf->mod_start = (uint32_t)ramdisk_pa;
        mod_buf->mod_end = (uint32_t)(ramdisk_pa + ramdisk_sz);
        mod_buf->cmdline = (uint32_t)(mb_arena + 256);
    }

    static uint8_t efi_mmap[32768] __attribute__((aligned(16)));
    UINTN mmap_sz = sizeof(efi_mmap);
    UINTN map_key = 0, desc_sz = 0;
    uint32_t desc_ver = 0;
    uint32_t mb_mmap_len = 0;
    uint64_t max_usable_end = 0;

    for (int attempt = 0; attempt < 2; attempt++) {
        mmap_sz = sizeof(efi_mmap);
        st = bs->GetMemoryMap(&mmap_sz, (EFI_MEMORY_DESCRIPTOR *)efi_mmap, &map_key, &desc_sz, &desc_ver);
        if (EFI_ERROR(st) || desc_sz == 0) {
            con_puts(SystemTable, "[UEFI] FATAL: GetMemoryMap failed.\n");
            return st;
        }
        uint32_t e820_cnt = 0;
        uint64_t prev_base = 0, prev_len = 0;
        uint32_t prev_type = 0;
        max_usable_end = 0;

        for (UINTN off = 0; off + desc_sz <= mmap_sz; off += desc_sz) {
            const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(efi_mmap + off);
            uint64_t seg_start = d->PhysicalStart;
            uint64_t seg_len = d->NumberOfPages * 4096ULL;
            if (seg_len == 0) continue;
            uint32_t t = (d->Type == 1 || d->Type == 2 || d->Type == 3 || d->Type == 4 || d->Type == 7) ? 1U : 2U;
            if (t == 1U && seg_start < 0x80000000ULL) {
                uint64_t end = seg_start + seg_len;
                if (end > 0x80000000ULL) end = 0x80000000ULL;
                if (end > max_usable_end) max_usable_end = end;
            }
            if (e820_cnt > 0 && t == prev_type && seg_start == prev_base + prev_len) {
                prev_len += seg_len;
                MbMmapEntry *pe = (MbMmapEntry *)(mmap_mb + (e820_cnt - 1) * sizeof(MbMmapEntry));
                pe->length = prev_len;
            } else if (e820_cnt < 250) {
                MbMmapEntry *pe = (MbMmapEntry *)(mmap_mb + e820_cnt * sizeof(MbMmapEntry));
                pe->size = 20U;
                pe->base = seg_start;
                pe->length = seg_len;
                pe->type = t;
                prev_base = seg_start;
                prev_len = seg_len;
                prev_type = t;
                e820_cnt++;
            }
        }
        mb_mmap_len = e820_cnt * (uint32_t)sizeof(MbMmapEntry);

        uint32_t mb_flags = 0x01U | 0x04U | 0x40U;
        if (ramdisk_pa != 0 && ramdisk_sz > 0) mb_flags |= 0x08U;
        if (fb_pa != 0 && fb_w > 0 && fb_h > 0) mb_flags |= 0x1000U;

        uint32_t mem_upper_kb = 130048U;
        if (max_usable_end > 0x00100000ULL) {
            mem_upper_kb = (uint32_t)((max_usable_end - 0x00100000ULL) / 1024ULL);
        }

        *(uint32_t *)(mb_raw + 0) = mb_flags;
        *(uint32_t *)(mb_raw + 4) = 640U;
        *(uint32_t *)(mb_raw + 8) = mem_upper_kb;
        *(uint32_t *)(mb_raw + 16) = (uint32_t)(mb_arena + 256);
        *(uint32_t *)(mb_raw + 20) = (ramdisk_pa != 0) ? 1U : 0U;
        *(uint32_t *)(mb_raw + 24) = (ramdisk_pa != 0) ? (uint32_t)(mb_arena + 512) : 0U;
        *(uint32_t *)(mb_raw + 44) = mb_mmap_len;
        *(uint32_t *)(mb_raw + 48) = (uint32_t)(mb_arena + 1024);
        *(uint64_t *)(mb_raw + 88) = fb_pa;
        *(uint32_t *)(mb_raw + 96) = fb_pitch;
        *(uint32_t *)(mb_raw + 100) = fb_w;
        *(uint32_t *)(mb_raw + 104) = fb_h;
        *(uint8_t *)(mb_raw + 108) = (uint8_t)fb_bpp;
        *(uint8_t *)(mb_raw + 109) = 1U;
        *(uint8_t *)(mb_raw + 110) = (fb_fmt == 0U) ? 0U : 16U;
        *(uint8_t *)(mb_raw + 111) = 8U;
        *(uint8_t *)(mb_raw + 112) = 8U;
        *(uint8_t *)(mb_raw + 113) = 8U;
        *(uint8_t *)(mb_raw + 114) = (fb_fmt == 0U) ? 16U : 0U;
        *(uint8_t *)(mb_raw + 115) = 8U;
        if (acpi_rsdp_pa != 0ULL) {
            *(uint64_t *)(mb_raw + 120) = 0x58554F5352534450ULL; /* "XUOSRSDP" */
            *(uint64_t *)(mb_raw + 128) = acpi_rsdp_pa;
        }

        st = bs->ExitBootServices(ImageHandle, map_key);
        if (!EFI_ERROR(st)) break;
    }
    if (EFI_ERROR(st)) {
        con_puts(SystemTable, "[UEFI] FATAL: ExitBootServices failed.\n");
        return st;
    }

    handoff.entry64 = efi_entry64;
    handoff.mb_magic = 0x2BADB002ULL;
    handoff.mb_info_pa = mb_arena;
    x64_efi_handoff(&handoff);
    return EFI_SUCCESS;
}
