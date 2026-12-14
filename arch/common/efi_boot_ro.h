/* Freestanding Shared UEFI BlockIO + DevicePath + Native XuFS/ISO9660/Gzip Helpers.
 * Zero system headers. Included by both bootx64.c and bootaa64.c after EFI base typedefs.
 */
#ifndef XUOS_ARCH_COMMON_EFI_BOOT_RO_H
#define XUOS_ARCH_COMMON_EFI_BOOT_RO_H

#include "xufs_ro.h"
#include "iso9660_ro.h"
#include "inflate_ro.h"

#pragma pack(push, 1)
typedef struct {
    uint8_t Type;
    uint8_t SubType;
    uint16_t Length;
} EFI_DEVICE_PATH_PROTOCOL;
#pragma pack(pop)

static const EFI_GUID gEfiBlockIoProtocolGuid = {
    0x964E5B21, 0x6459, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};
static const EFI_GUID gEfiDevicePathProtocolGuid = {
    0x09576E91, 0x6D3F, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}
};

typedef struct {
    uint32_t blk_sz;
    uint32_t media_id;
    EFI_BLOCK_IO_PROTOCOL *bio;
    uint8_t *bounce64k;
} UefiBlkCtx;

static inline UINTN uefi_dp_total_len(const EFI_DEVICE_PATH_PROTOCOL *dp) {
    if (!dp) return 0U;
    UINTN off = 0U;
    const uint8_t *raw = (const uint8_t *)dp;
    for (int guard = 0; guard < 64; guard++) {
        const EFI_DEVICE_PATH_PROTOCOL *node = (const EFI_DEVICE_PATH_PROTOCOL *)(raw + off);
        uint16_t len = node->Length;
        if (len < 4U || off + len > 2048U) break;
        off += len;
        if (node->Type == 0x7FU && node->SubType == 0xFFU) {
            return off;
        }
    }
    return 0U;
}

static inline UINTN uefi_dp_prefix_before_media(const EFI_DEVICE_PATH_PROTOCOL *dp, uint8_t *out_media_sub) {
    if (out_media_sub) *out_media_sub = 0U;
    if (!dp) return 0U;
    UINTN off = 0U;
    const uint8_t *raw = (const uint8_t *)dp;
    for (int guard = 0; guard < 64; guard++) {
        const EFI_DEVICE_PATH_PROTOCOL *node = (const EFI_DEVICE_PATH_PROTOCOL *)(raw + off);
        uint16_t len = node->Length;
        if (len < 4U || off + len > 2048U) break;
        if (node->Type == 0x7FU) break;
        if (node->Type == 4U && (node->SubType == 1U || node->SubType == 2U)) {
            if (out_media_sub) *out_media_sub = node->SubType;
            return off;
        }
        off += len;
    }
    return 0U;
}

static inline int uefi_dp_bytes_eq(const EFI_DEVICE_PATH_PROTOCOL *a, const EFI_DEVICE_PATH_PROTOCOL *b, UINTN len) {
    if (!a || !b || len == 0U) return 0;
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (UINTN i = 0U; i < len; i++) {
        if (pa[i] != pb[i]) return 0;
    }
    return 1;
}

static inline int uefi_dp_parent_matches(const EFI_DEVICE_PATH_PROTOCOL *cand_dp, const EFI_DEVICE_PATH_PROTOCOL *loaded_dp, UINTN loaded_pfx_len) {
    if (!cand_dp || !loaded_dp || loaded_pfx_len == 0U) return 0;
    UINTN cand_tot = uefi_dp_total_len(cand_dp);
    if (cand_tot < loaded_pfx_len + 4U) return 0;
    if (!uefi_dp_bytes_eq(cand_dp, loaded_dp, loaded_pfx_len)) return 0;
    const EFI_DEVICE_PATH_PROTOCOL *next = (const EFI_DEVICE_PATH_PROTOCOL *)((const uint8_t *)cand_dp + loaded_pfx_len);
    return (next->Type == 0x7FU) || (next->Type == 4U);
}

static inline int uefi_blk_read512(void *vctx, uint64_t abs_lba, uint32_t count, uint8_t *dst) {
    UefiBlkCtx *c = (UefiBlkCtx *)vctx;
    if (!c || !c->bio || !c->bio->Media || !c->bounce64k || c->blk_sz != 512U) return -1;
    uint32_t done = 0U;
    while (done < count) {
        uint32_t batch = count - done;
        if (batch > 128U) batch = 128U;
        uint32_t bytes = batch * 512U;
        EFI_STATUS st = c->bio->ReadBlocks(c->bio, c->media_id, abs_lba + (uint64_t)done, (UINTN)bytes, c->bounce64k);
        if (EFI_ERROR(st)) return -1;
        xufs_ro_copy(dst + done * 512U, c->bounce64k, bytes);
        done += batch;
    }
    return 0;
}

static inline int uefi_blk_read2048(void *vctx, uint32_t lba2048, uint32_t count, uint8_t *dst) {
    UefiBlkCtx *c = (UefiBlkCtx *)vctx;
    if (!c || !c->bio || !c->bio->Media || !c->bounce64k) return -1;
    if (c->blk_sz == 2048U) {
        uint32_t done = 0U;
        while (done < count) {
            uint32_t batch = count - done;
            if (batch > 32U) batch = 32U;
            uint32_t bytes = batch * 2048U;
            EFI_STATUS st = c->bio->ReadBlocks(c->bio, c->media_id, (uint64_t)(lba2048 + done), (UINTN)bytes, c->bounce64k);
            if (EFI_ERROR(st)) return -1;
            xufs_ro_copy(dst + done * 2048U, c->bounce64k, bytes);
            done += batch;
        }
        return 0;
    }
    if (c->blk_sz == 512U) {
        uint32_t done = 0U;
        while (done < count) {
            uint32_t batch = count - done;
            if (batch > 32U) batch = 32U;
            uint32_t bytes = batch * 2048U;
            EFI_STATUS st = c->bio->ReadBlocks(c->bio, c->media_id, (uint64_t)(lba2048 + done) * 4ULL, (UINTN)bytes, c->bounce64k);
            if (EFI_ERROR(st)) return -1;
            xufs_ro_copy(dst + done * 2048U, c->bounce64k, bytes);
            done += batch;
        }
        return 0;
    }
    return -1;
}

static inline int uefi_find_live_iso(
    EFI_BOOT_SERVICES *bs,
    const EFI_DEVICE_PATH_PROTOCOL *loaded_dp,
    UINTN loaded_pfx_len,
    uint8_t *bounce64k,
    UefiBlkCtx *out_ctx,
    IsoRoVol *out_iso
) {
    EFI_HANDLE *handles = NULL;
    UINTN hcount = 0U;
    if (EFI_ERROR(bs->LocateHandleBuffer(2, &gEfiBlockIoProtocolGuid, NULL, &hcount, &handles)) || !handles) {
        return -1;
    }

    int found = 0;
    for (int pass = 0; pass < 2 && !found; pass++) {
        for (UINTN i = 0U; i < hcount; i++) {
            EFI_BLOCK_IO_PROTOCOL *bio = NULL;
            if (EFI_ERROR(bs->HandleProtocol(handles[i], &gEfiBlockIoProtocolGuid, (void **)&bio)) || !bio || !bio->Media) {
                continue;
            }
            if (!bio->Media->MediaPresent) continue;
            uint32_t bsz = bio->Media->BlockSize;
            if (bsz != 2048U && bsz != 512U) continue;
            if (pass == 0) {
                if (bio->Media->LogicalPartition) continue;
                EFI_DEVICE_PATH_PROTOCOL *cdp = NULL;
                if (EFI_ERROR(bs->HandleProtocol(handles[i], &gEfiDevicePathProtocolGuid, (void **)&cdp)) || !cdp) continue;
                if (loaded_pfx_len > 0U && !uefi_dp_parent_matches(cdp, loaded_dp, loaded_pfx_len)) continue;
            }
            out_ctx->blk_sz = bsz;
            out_ctx->media_id = bio->Media->MediaId;
            out_ctx->bio = bio;
            out_ctx->bounce64k = bounce64k;
            if (iso_ro_mount(out_iso, uefi_blk_read2048, out_ctx) == 0 &&
                iso_ro_stat(out_iso, "/BOOT/DISK.GZ", NULL, NULL) == 0) {
                found = 1;
                break;
            }
        }
    }
    bs->FreePool(handles);
    return found ? 0 : -1;
}

static inline int uefi_find_installed_xufs(
    EFI_BOOT_SERVICES *bs,
    const EFI_DEVICE_PATH_PROTOCOL *loaded_dp,
    UINTN loaded_pfx_len,
    uint8_t *bounce64k,
    const char *default_kernel_path,
    UefiBlkCtx *out_ctx,
    XuFsRoVol *out_xufs
) {
    EFI_HANDLE *handles = NULL;
    UINTN hcount = 0U;
    if (EFI_ERROR(bs->LocateHandleBuffer(2, &gEfiBlockIoProtocolGuid, NULL, &hcount, &handles)) || !handles) {
        return -1;
    }

    int found = 0;
    /* pass 0: matching parent device (partition first, then raw GPT)
     * pass 1: any BlockIO partition or raw GPT disk containing XuFS /boot/ */
    for (int pass = 0; pass < 2 && !found; pass++) {
        for (int want_part = 1; want_part >= 0 && !found; want_part--) {
            for (UINTN i = 0U; i < hcount; i++) {
                EFI_BLOCK_IO_PROTOCOL *bio = NULL;
                if (EFI_ERROR(bs->HandleProtocol(handles[i], &gEfiBlockIoProtocolGuid, (void **)&bio)) || !bio || !bio->Media) {
                    continue;
                }
                if (!bio->Media->MediaPresent || bio->Media->BlockSize != 512U) continue;
                if ((int)(bio->Media->LogicalPartition ? 1 : 0) != want_part) continue;
                if (pass == 0) {
                    EFI_DEVICE_PATH_PROTOCOL *cdp = NULL;
                    if (EFI_ERROR(bs->HandleProtocol(handles[i], &gEfiDevicePathProtocolGuid, (void **)&cdp)) || !cdp) continue;
                    if (loaded_pfx_len > 0U && !uefi_dp_parent_matches(cdp, loaded_dp, loaded_pfx_len)) continue;
                }
                out_ctx->blk_sz = 512U;
                out_ctx->media_id = bio->Media->MediaId;
                out_ctx->bio = bio;
                out_ctx->bounce64k = bounce64k;
                uint64_t part_lba = 0ULL;
                if (!bio->Media->LogicalPartition) {
                    uint64_t rl = 0ULL;
                    if (xufs_ro_gpt_find_root(uefi_blk_read512, out_ctx, &part_lba, &rl) != 0) {
                        continue;
                    }
                }
                if (xufs_ro_mount(out_xufs, uefi_blk_read512, out_ctx, part_lba) == 0) {
                    if (xufs_ro_stat(out_xufs, "/boot/BOOT.CFG", NULL) == 0 ||
                        xufs_ro_stat(out_xufs, default_kernel_path, NULL) == 0) {
                        found = 1;
                        break;
                    }
                }
            }
        }
    }
    bs->FreePool(handles);
    return found ? 0 : -1;
}

static inline void uefi_copy_ascii(char *dst, const char *src, int cap) {
    int i = 0;
    for (; src[i] && i + 1 < cap; i++) dst[i] = src[i];
    dst[i] = 0;
}

static inline int uefi_parse_boot_cfg_mem(
    const char *p,
    UINTN cfg_sz,
    int *out_installed,
    char *out_kernel,
    int max_kernel,
    char *out_bootargs,
    int max_args
) {
    if (!p || cfg_sz == 0U) return 0;
    UINTN pos = 0U;
    while (pos < cfg_sz) {
        char line[160];
        int l = 0;
        while (pos < cfg_sz && p[pos] != '\n' && p[pos] != '\r') {
            if (l + 1 < (int)sizeof(line)) line[l++] = p[pos];
            pos++;
        }
        while (pos < cfg_sz && (p[pos] == '\n' || p[pos] == '\r')) pos++;
        line[l] = 0;

        if (line[0] == 'm' && line[1] == 'o' && line[2] == 'd' && line[3] == 'e' && line[4] == '=') {
            const char *v = line + 5;
            if (v[0] == 'i' && v[1] == 'n' && v[2] == 's' && v[3] == 't' && v[4] == 'a' &&
                v[5] == 'l' && v[6] == 'l' && v[7] == 'e' && v[8] == 'd' && v[9] == 0) {
                *out_installed = 1;
            }
        } else if (line[0] == 'k' && line[1] == 'e' && line[2] == 'r' && line[3] == 'n' &&
                   line[4] == 'e' && line[5] == 'l' && line[6] == '=' && line[7] != 0) {
            int i = 0;
            for (; line[7 + i] && i + 1 < max_kernel; i++) {
                char ch = line[7 + i];
                out_kernel[i] = (ch == '\\') ? '/' : ch;
            }
            out_kernel[i] = 0;
        } else if (line[0] == 'b' && line[1] == 'o' && line[2] == 'o' && line[3] == 't' &&
                   line[4] == 'a' && line[5] == 'r' && line[6] == 'g' && line[7] == 's' && line[8] == '=') {
            uefi_copy_ascii(out_bootargs, line + 9, max_args);
        }
    }
    return 1;
}

#endif
