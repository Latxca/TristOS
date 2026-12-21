// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// Freestanding NTFS reader & volume inspector with layout/MST/runlist specs
// referenced from DevToolsandStuff/ntfs-3g-edge.

#include "ntfs.hpp"
#include "partitions.hpp"

namespace trist::ntfs {
namespace {

inline constexpr uint64_t kNtfsOemMagic = 0x202020205346544EULL; // "NTFS    "
inline constexpr uint32_t kMagicFile = 0x454C4946u;            // "FILE"
inline constexpr uint32_t kMagicIndx = 0x58444E49u;            // "INDX"

inline constexpr uint32_t kAttrStdInfo       = 0x10u;
inline constexpr uint32_t kAttrFileName      = 0x30u;
inline constexpr uint32_t kAttrSecDesc       = 0x50u;
inline constexpr uint32_t kAttrVolumeName    = 0x60u;
inline constexpr uint32_t kAttrVolumeInfo    = 0x70u;
inline constexpr uint32_t kAttrData          = 0x80u;
inline constexpr uint32_t kAttrIndexRoot     = 0x90u;
inline constexpr uint32_t kAttrIndexAlloc    = 0xA0u;
inline constexpr uint32_t kAttrEnd           = 0xFFFFFFFFu;

inline constexpr uint64_t kMftRootDir        = 5ULL;
inline constexpr uint64_t kMftVolume         = 3ULL;
inline constexpr uint64_t kMftRefMask        = 0x0000FFFFFFFFFFFFULL;

inline constexpr size_t kMaxMftRecBytes   = 4096;
inline constexpr size_t kMaxIndexBlkBytes = 8192;
inline constexpr size_t kMaxClusterBytes  = 65536;
inline constexpr size_t kMaxRuns          = 64;

struct __attribute__((packed)) NtfsBootSector {
    uint8_t  jump[3];
    uint64_t oem_id;
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  fats;
    uint16_t root_entries;
    uint16_t sectors;
    uint8_t  media_type;
    uint16_t sectors_per_fat;
    uint16_t sectors_per_track;
    uint16_t heads;
    uint32_t hidden_sectors;
    uint32_t large_sectors;
    uint8_t  physical_drive;
    uint8_t  current_head;
    uint8_t  extended_boot_sig;
    uint8_t  reserved2;
    int64_t  number_of_sectors;
    int64_t  mft_lcn;
    int64_t  mftmirr_lcn;
    int8_t   clusters_per_mft_record;
    uint8_t  reserved0[3];
    int8_t   clusters_per_index_record;
    uint8_t  reserved1[3];
    uint64_t volume_serial_number;
    uint32_t checksum;
    uint8_t  bootstrap[426];
    uint16_t end_marker;
};
static_assert(sizeof(NtfsBootSector) == 512, "NTFS boot sector must be 512 bytes");

struct DataRun {
    int64_t lcn;     // -1 = sparse
    uint64_t len_clusters;
};

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t rd64(const uint8_t* p) {
    return static_cast<uint64_t>(rd32(p)) | (static_cast<uint64_t>(rd32(p + 4)) << 32);
}

char lower_ascii(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

bool cstr_eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (lower_ascii(a[i]) != lower_ascii(b[i])) return false;
        ++i;
    }
    return a[i] == b[i];
}

void utf16le_to_ascii(const uint8_t* src, size_t char_count, char* dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return;
    size_t out = 0;
    for (size_t i = 0; i < char_count && out + 1 < dst_cap; ++i) {
        const uint16_t ch = rd16(src + i * 2);
        if (ch == 0) break;
        dst[out++] = (ch >= 0x20u && ch <= 0x7Eu) ? static_cast<char>(ch) : '_';
    }
    dst[out] = '\0';
}

uint32_t decode_record_size(int8_t raw, uint32_t cluster_size) {
    if (raw > 0) return static_cast<uint32_t>(raw) * cluster_size;
    if (raw < 0 && raw >= -30) return 1u << static_cast<uint32_t>(-raw);
    return 0;
}

bool apply_mst_fixup(uint8_t* rec, size_t size, uint32_t expected_magic) {
    if (!rec || size < 512 || (size % 512u) != 0) return false;
    if (rd32(rec) != expected_magic) return false;

    const uint16_t usa_ofs = rd16(rec + 4);
    const uint16_t usa_cnt = rd16(rec + 6);
    if ((usa_ofs & 1u) != 0 || usa_ofs < 16 || usa_cnt != 1u + (size / 512u)) return false;
    if (static_cast<uint32_t>(usa_ofs) + static_cast<uint32_t>(usa_cnt) * 2u > 510u) return false;

    const uint16_t usn = rd16(rec + usa_ofs);
    for (uint16_t sec = 1; sec < usa_cnt; ++sec) {
        const size_t fix_off = static_cast<size_t>(sec) * 512u - 2u;
        if (rd16(rec + fix_off) != usn) return false;
        const uint16_t orig = rd16(rec + usa_ofs + static_cast<size_t>(sec) * 2u);
        rec[fix_off] = static_cast<uint8_t>(orig & 0xFFu);
        rec[fix_off + 1] = static_cast<uint8_t>((orig >> 8) & 0xFFu);
    }
    return true;
}

size_t decode_runlist(const uint8_t* mp, size_t mp_max, DataRun* out_runs, size_t max_runs) {
    size_t pos = 0;
    size_t count = 0;
    int64_t cur_lcn = 0;

    while (pos < mp_max && count < max_runs) {
        const uint8_t hdr = mp[pos++];
        if (hdr == 0) break;
        const uint8_t len_bytes = hdr & 0x0Fu;
        const uint8_t off_bytes = (hdr >> 4) & 0x0Fu;
        if (len_bytes == 0 || len_bytes > 8 || off_bytes > 8) break;
        if (pos + len_bytes + off_bytes > mp_max) break;

        uint64_t run_len = 0;
        for (uint8_t i = 0; i < len_bytes; ++i) {
            run_len |= static_cast<uint64_t>(mp[pos++]) << (i * 8u);
        }

        if (off_bytes == 0) {
            out_runs[count++] = {-1, run_len}; // Sparse run
        } else {
            uint64_t delta_u = 0;
            for (uint8_t i = 0; i < off_bytes; ++i) {
                delta_u |= static_cast<uint64_t>(mp[pos++]) << (i * 8u);
            }
            // Sign-extend off_bytes
            if (off_bytes < 8 && (mp[pos - 1] & 0x80u) != 0) {
                delta_u |= (~0ULL) << (off_bytes * 8u);
            }
            cur_lcn += static_cast<int64_t>(delta_u);
            out_runs[count++] = {cur_lcn, run_len};
        }
    }
    return count;
}

bool read_runs(const Volume* vol,
               const DataRun* runs,
               size_t run_count,
               uint64_t byte_offset,
               size_t size,
               void* out_buf,
               size_t* out_read) {
    if (out_read) *out_read = 0;
    if (!vol || !vol->device || !out_buf || vol->info.cluster_size == 0) return false;
    if (size == 0) return true;

    const uint64_t cs = vol->info.cluster_size;
    auto* dst = static_cast<uint8_t*>(out_buf);
    size_t done = 0;
    uint64_t run_start_byte = 0;

    for (size_t r = 0; r < run_count && done < size; ++r) {
        const uint64_t run_bytes = runs[r].len_clusters * cs;
        const uint64_t run_end_byte = run_start_byte + run_bytes;
        const uint64_t req_start = byte_offset + done;

        if (req_start < run_end_byte) {
            const uint64_t in_run = req_start - run_start_byte;
            const uint64_t avail = run_bytes - in_run;
            const size_t chunk = (size - done < avail) ? (size - done) : static_cast<size_t>(avail);

            if (runs[r].lcn < 0) {
                for (size_t i = 0; i < chunk; ++i) dst[done + i] = 0;
            } else {
                const uint64_t disk_off = vol->partition_offset_bytes +
                                          static_cast<uint64_t>(runs[r].lcn) * cs + in_run;
                if (vol->device->read_bytes(disk_off, chunk, dst + done) != trist::storage::Status::Ok) {
                    return false;
                }
            }
            done += chunk;
        }
        run_start_byte = run_end_byte;
    }

    if (out_read) *out_read = done;
    return done == size;
}

const uint8_t* find_attribute(const uint8_t* mft_rec, size_t rec_size, uint32_t attr_type, uint32_t start_off = 0) {
    if (!mft_rec || rec_size < 48) return nullptr;
    uint32_t off = (start_off > 0) ? start_off : rd16(mft_rec + 20);
    const uint32_t used = rd32(mft_rec + 24);
    const uint32_t limit = (used > 0 && used <= rec_size) ? used : static_cast<uint32_t>(rec_size);

    while (off + 8 <= limit) {
        const uint32_t type = rd32(mft_rec + off);
        if (type == kAttrEnd || type == 0) break;
        const uint32_t len = rd32(mft_rec + off + 4);
        if (len < 16 || off + len > limit) break;
        if (type == attr_type) return mft_rec + off;
        off += len;
    }
    return nullptr;
}

bool read_attr_data(const Volume* vol,
                    const uint8_t* attr,
                    uint64_t offset,
                    size_t max_bytes,
                    void* out_buf,
                    size_t* out_read,
                    uint64_t* out_total_size = nullptr) {
    if (out_read) *out_read = 0;
    if (!attr) return false;
    const uint32_t attr_len = rd32(attr + 4);
    const uint8_t non_res = attr[8];

    if (non_res == 0) {
        const uint32_t val_len = rd32(attr + 16);
        const uint16_t val_ofs = rd16(attr + 20);
        if (out_total_size) *out_total_size = val_len;
        if (val_ofs + val_len > attr_len) return false;
        if (offset >= val_len) return true;
        const size_t avail = static_cast<size_t>(val_len - offset);
        const size_t n = (max_bytes < avail) ? max_bytes : avail;
        auto* dst = static_cast<uint8_t*>(out_buf);
        for (size_t i = 0; i < n; ++i) dst[i] = attr[val_ofs + offset + i];
        if (out_read) *out_read = n;
        return true;
    }

    if (attr_len < 64) return false;
    const uint64_t data_size = rd64(attr + 48);
    if (out_total_size) *out_total_size = data_size;
    if (offset >= data_size) return true;
    const uint16_t mp_ofs = rd16(attr + 32);
    if (mp_ofs >= attr_len) return false;

    DataRun runs[kMaxRuns]{};
    const size_t n_runs = decode_runlist(attr + mp_ofs, attr_len - mp_ofs, runs, kMaxRuns);
    if (n_runs == 0) return false;

    const uint64_t avail = data_size - offset;
    const size_t want = (max_bytes < avail) ? max_bytes : static_cast<size_t>(avail);
    return read_runs(vol, runs, n_runs, offset, want, out_buf, out_read);
}

bool read_mft_record(const Volume* vol, uint64_t mft_idx, uint8_t out_rec[kMaxMftRecBytes]) {
    if (!vol || !vol->device || vol->info.mft_record_size == 0 || vol->info.mft_record_size > kMaxMftRecBytes) {
        return false;
    }
    const uint32_t rsz = vol->info.mft_record_size;

    // For record 0 ($MFT itself), read directly from mft_lcn
    const uint64_t mft0_off = vol->partition_offset_bytes + vol->info.mft_lcn * vol->info.cluster_size;
    if (mft_idx == 0) {
        if (vol->device->read_bytes(mft0_off, rsz, out_rec) != trist::storage::Status::Ok) return false;
        return apply_mst_fixup(out_rec, rsz, kMagicFile);
    }

    // Read $MFT record 0 to decode $MFT's own $DATA runlist so non-contiguous MFTs work
    uint8_t mft0[kMaxMftRecBytes]{};
    if (vol->device->read_bytes(mft0_off, rsz, mft0) != trist::storage::Status::Ok ||
        !apply_mst_fixup(mft0, rsz, kMagicFile)) {
        return false;
    }

    const uint8_t* mft_data = find_attribute(mft0, rsz, kAttrData);
    size_t rd = 0;
    if (mft_data && read_attr_data(vol, mft_data, mft_idx * rsz, rsz, out_rec, &rd) && rd == rsz) {
        return apply_mst_fixup(out_rec, rsz, kMagicFile);
    }

    // Direct linear fallback within first run
    const uint64_t fallback_off = mft0_off + mft_idx * rsz;
    if (vol->device->read_bytes(fallback_off, rsz, out_rec) != trist::storage::Status::Ok) return false;
    return apply_mst_fixup(out_rec, rsz, kMagicFile);
}

void parse_index_entries(const Volume* vol,
                         const uint8_t* ih_ptr,
                         size_t max_bytes,
                         DirEntry* out_entries,
                         size_t max_entries,
                         size_t* io_count,
                         const uint8_t* index_alloc_attr,
                         uint8_t depth) {
    if (!ih_ptr || max_bytes < 16 || !io_count || depth > 4) return;
    const uint32_t ent_ofs = rd32(ih_ptr + 0);
    const uint32_t idx_len = rd32(ih_ptr + 4);
    if (ent_ofs < 16 || ent_ofs >= max_bytes) return;
    const uint32_t end_lim = (idx_len <= max_bytes) ? idx_len : static_cast<uint32_t>(max_bytes);

    uint32_t pos = ent_ofs;
    while (pos + 16 <= end_lim) {
        const uint8_t* ie = ih_ptr + pos;
        const uint64_t mref = rd64(ie + 0) & kMftRefMask;
        const uint16_t ie_len = rd16(ie + 8);
        const uint16_t key_len = rd16(ie + 10);
        const uint16_t ie_flags = rd16(ie + 12);
        if (ie_len < 16 || pos + ie_len > end_lim) break;

        // If INDEX_ENTRY_NODE (0x01), descend sub-node VCN stored in last 8 bytes of entry
        if ((ie_flags & 0x01u) != 0 && index_alloc_attr != nullptr && ie_len >= 24 &&
            vol->info.index_block_size > 0 && vol->info.index_block_size <= kMaxIndexBlkBytes) {
            const uint64_t sub_vcn = rd64(ie + ie_len - 8);
            const uint64_t vcn_bytes = sub_vcn * vol->info.cluster_size;
            uint8_t blk[kMaxIndexBlkBytes]{};
            size_t rd = 0;
            if (read_attr_data(vol, index_alloc_attr, vcn_bytes, vol->info.index_block_size, blk, &rd) &&
                rd == vol->info.index_block_size &&
                apply_mst_fixup(blk, vol->info.index_block_size, kMagicIndx)) {
                parse_index_entries(vol, blk + 24, vol->info.index_block_size - 24,
                                    out_entries, max_entries, io_count, index_alloc_attr,
                                    static_cast<uint8_t>(depth + 1));
            }
        }

        if ((ie_flags & 0x02u) != 0) break; // INDEX_ENTRY_END

        // Parse embedded FILE_NAME_ATTR key (size >= 66 bytes header)
        if (key_len >= 66 && pos + 16 + key_len <= end_lim) {
            const uint8_t* fn = ie + 16;
            const uint64_t file_size = rd64(fn + 0x30);
            const uint32_t fattrs = rd32(fn + 0x38);
            const uint8_t name_len = fn[0x40];
            const uint8_t name_ns = fn[0x41];
            // Skip pure DOS 8.3 short alias (namespace 2) if possible; include POSIX(0), Win32(1), Win32&DOS(3)
            if (name_ns != 2u && name_len > 0 && 0x42u + static_cast<size_t>(name_len) * 2u <= key_len &&
                *io_count < max_entries) {
                char decoded[kMaxNameLen]{};
                utf16le_to_ascii(fn + 0x42, name_len, decoded, sizeof(decoded));
                if (decoded[0] != '\0' && decoded[0] != '$') {
                    DirEntry& de = out_entries[(*io_count)++];
                    de = DirEntry{};
                    for (size_t k = 0; k < kMaxNameLen; ++k) de.name[k] = decoded[k];
                    de.mft_record = mref;
                    de.file_size = file_size;
                    de.is_directory = (fattrs & 0x10000000u) != 0; // FILE_ATTR_DUP_FILE_NAME_INDEX_PRESENT
                    de.hidden_or_system = (fattrs & 0x06u) != 0;
                }
            }
        }
        pos += ie_len;
    }
}

bool resolve_path_mft(Volume* vol, const char* path, uint64_t* out_mft_rec) {
    if (!vol || !vol->mounted || !out_mft_rec) return false;
    if (!path || path[0] == '\0' || (path[0] == '/' && path[1] == '\0')) {
        *out_mft_rec = kMftRootDir;
        return true;
    }

    uint64_t cur_mft = kMftRootDir;
    size_t i = (path[0] == '/' || path[0] == '\\') ? 1 : 0;

    while (path[i] != '\0') {
        char comp[kMaxNameLen]{};
        size_t c = 0;
        while (path[i] != '\0' && path[i] != '/' && path[i] != '\\' && c + 1 < sizeof(comp)) {
            comp[c++] = path[i++];
        }
        comp[c] = '\0';
        while (path[i] == '/' || path[i] == '\\') ++i;
        if (comp[0] == '\0') continue;

        uint8_t rec[kMaxMftRecBytes]{};
        if (!read_mft_record(vol, cur_mft, rec)) return false;

        const uint8_t* ir = find_attribute(rec, vol->info.mft_record_size, kAttrIndexRoot);
        if (!ir) return false;
        const uint8_t* ia = find_attribute(rec, vol->info.mft_record_size, kAttrIndexAlloc);

        const uint32_t ir_val_len = rd32(ir + 16);
        const uint16_t ir_val_ofs = rd16(ir + 20);
        if (ir_val_ofs + ir_val_len > rd32(ir + 4) || ir_val_len <= 16) return false;

        DirEntry entries[kMaxDirEntries]{};
        size_t count = 0;
        parse_index_entries(vol, ir + ir_val_ofs + 16, ir_val_len - 16, entries, kMaxDirEntries, &count, ia, 0);

        // If INDEX_ROOT small leaf didn't contain entries and INDEX_ALLOCATION exists, scan VCN blocks too
        if (count == 0 && ia != nullptr && vol->info.index_block_size > 0 && vol->info.index_block_size <= kMaxIndexBlkBytes) {
            uint64_t ia_total = 0;
            uint8_t blk[kMaxIndexBlkBytes]{};
            size_t rd = 0;
            if (read_attr_data(vol, ia, 0, vol->info.index_block_size, blk, &rd, &ia_total)) {
                for (uint64_t boff = 0; boff + vol->info.index_block_size <= ia_total && count < kMaxDirEntries;
                     boff += vol->info.index_block_size) {
                    if (boff > 0 && !(read_attr_data(vol, ia, boff, vol->info.index_block_size, blk, &rd) &&
                                      rd == vol->info.index_block_size)) {
                        break;
                    }
                    if (apply_mst_fixup(blk, vol->info.index_block_size, kMagicIndx)) {
                        parse_index_entries(vol, blk + 24, vol->info.index_block_size - 24,
                                            entries, kMaxDirEntries, &count, nullptr, 1);
                    }
                }
            }
        }

        bool found = false;
        for (size_t k = 0; k < count; ++k) {
            if (cstr_eq_ci(entries[k].name, comp)) {
                cur_mft = entries[k].mft_record;
                found = true;
                break;
            }
        }
        if (!found) return false;
    }

    *out_mft_rec = cur_mft;
    return true;
}

} // namespace

bool probe(trist::storage::BlockDevice* dev, uint64_t partition_offset_bytes, VolumeInfo* out_info) {
    if (!dev || !out_info) return false;
    *out_info = VolumeInfo{};

    NtfsBootSector bs{};
    if (dev->read_bytes(partition_offset_bytes, sizeof(bs), &bs) != trist::storage::Status::Ok) {
        return false;
    }
    if (bs.oem_id != kNtfsOemMagic || bs.end_marker != 0xAA55u) return false;
    if (bs.bytes_per_sector < 256 || bs.bytes_per_sector > 4096 || (bs.bytes_per_sector & (bs.bytes_per_sector - 1)) != 0) {
        return false;
    }

    uint32_t spc = bs.sectors_per_cluster;
    if (spc > 128 && bs.sectors_per_cluster >= 240 && bs.sectors_per_cluster <= 253) {
        spc = 1u << (256u - bs.sectors_per_cluster);
    }
    if (spc == 0 || (spc & (spc - 1)) != 0) return false;

    const uint32_t cs = static_cast<uint32_t>(bs.bytes_per_sector) * spc;
    if (cs > kMaxClusterBytes) return false;

    const uint32_t mft_rsz = decode_record_size(bs.clusters_per_mft_record, cs);
    const uint32_t idx_bsz = decode_record_size(bs.clusters_per_index_record, cs);
    if (mft_rsz == 0 || mft_rsz > kMaxMftRecBytes || bs.mft_lcn <= 0 || bs.number_of_sectors <= 0) {
        return false;
    }

    out_info->valid = true;
    out_info->bytes_per_sector = bs.bytes_per_sector;
    out_info->cluster_size = cs;
    out_info->mft_record_size = mft_rsz;
    out_info->index_block_size = idx_bsz;
    out_info->total_sectors = static_cast<uint64_t>(bs.number_of_sectors);
    out_info->total_bytes = out_info->total_sectors * bs.bytes_per_sector;
    out_info->mft_lcn = static_cast<uint64_t>(bs.mft_lcn);
    out_info->volume_serial = bs.volume_serial_number;
    out_info->major_ver = 3;
    out_info->minor_ver = 1;
    out_info->label[0] = '\0';
    return true;
}

bool mount(Volume* vol, trist::storage::BlockDevice* dev, uint64_t partition_offset_bytes) {
    if (!vol || !dev) return false;
    *vol = Volume{};
    if (!probe(dev, partition_offset_bytes, &vol->info)) return false;

    vol->mounted = true;
    vol->device = dev;
    vol->partition_offset_bytes = partition_offset_bytes;

    // Inspect $Volume (MFT #3) for label + version if readable
    uint8_t rec3[kMaxMftRecBytes]{};
    if (read_mft_record(vol, kMftVolume, rec3)) {
        const uint8_t* vname = find_attribute(rec3, vol->info.mft_record_size, kAttrVolumeName);
        if (vname && vname[8] == 0) {
            const uint32_t len = rd32(vname + 16);
            const uint16_t ofs = rd16(vname + 20);
            if (ofs + len <= rd32(vname + 4) && len >= 2) {
                utf16le_to_ascii(vname + ofs, len / 2, vol->info.label, sizeof(vol->info.label));
            }
        }
        const uint8_t* vinfo = find_attribute(rec3, vol->info.mft_record_size, kAttrVolumeInfo);
        if (vinfo && vinfo[8] == 0) {
            const uint32_t len = rd32(vinfo + 16);
            const uint16_t ofs = rd16(vinfo + 20);
            if (ofs + len <= rd32(vinfo + 4) && len >= 10) {
                vol->info.major_ver = vinfo[ofs + 8];
                vol->info.minor_ver = vinfo[ofs + 9];
            }
        }
    }
    if (vol->info.label[0] == '\0') {
        const char* def_lbl = "NTFS";
        for (int i = 0; i < 5; ++i) vol->info.label[i] = def_lbl[i];
    }
    return true;
}

void unmount(Volume* vol) {
    if (vol) *vol = Volume{};
}

bool list_directory(Volume* vol, const char* path, DirEntry* out_entries, size_t max_entries, size_t* out_count) {
    if (out_count) *out_count = 0;
    if (!vol || !vol->mounted || !out_entries || max_entries == 0) return false;

    uint64_t dir_mft = kMftRootDir;
    if (!resolve_path_mft(vol, path, &dir_mft)) return false;

    uint8_t rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, dir_mft, rec)) return false;

    const uint8_t* ir = find_attribute(rec, vol->info.mft_record_size, kAttrIndexRoot);
    if (!ir || ir[8] != 0) return false;
    const uint8_t* ia = find_attribute(rec, vol->info.mft_record_size, kAttrIndexAlloc);

    const uint32_t ir_len = rd32(ir + 16);
    const uint16_t ir_ofs = rd16(ir + 20);
    if (ir_ofs + ir_len > rd32(ir + 4) || ir_len <= 16) return false;

    size_t count = 0;
    parse_index_entries(vol, ir + ir_ofs + 16, ir_len - 16, out_entries, max_entries, &count, ia, 0);

    // Also scan sequential blocks in $INDEX_ALLOCATION if present and index root returned empty
    if (count == 0 && ia != nullptr && vol->info.index_block_size > 0 && vol->info.index_block_size <= kMaxIndexBlkBytes) {
        uint64_t ia_total = 0;
        uint8_t blk[kMaxIndexBlkBytes]{};
        size_t rd = 0;
        if (read_attr_data(vol, ia, 0, vol->info.index_block_size, blk, &rd, &ia_total)) {
            for (uint64_t boff = 0; boff + vol->info.index_block_size <= ia_total && count < max_entries;
                 boff += vol->info.index_block_size) {
                if (boff > 0 && !(read_attr_data(vol, ia, boff, vol->info.index_block_size, blk, &rd) &&
                                  rd == vol->info.index_block_size)) {
                    break;
                }
                if (apply_mst_fixup(blk, vol->info.index_block_size, kMagicIndx)) {
                    parse_index_entries(vol, blk + 24, vol->info.index_block_size - 24,
                                        out_entries, max_entries, &count, nullptr, 1);
                }
            }
        }
    }

    if (out_count) *out_count = count;
    return true;
}

bool read_file(Volume* vol, const char* path, uint64_t offset, size_t max_bytes, void* out_buf, size_t* out_read) {
    if (out_read) *out_read = 0;
    if (!vol || !vol->mounted || !path || !out_buf) return false;

    // Support Alternate Data Streams: "path:StreamName"
    char clean_path[256]{};
    char stream_name[64]{};
    bool has_stream = false;
    size_t colon_pos = 0;
    for (size_t i = 0; path[i] != '\0'; ++i) {
        if (path[i] == ':' && i > 1) {
            has_stream = true;
            colon_pos = i;
            break;
        }
    }
    if (has_stream) {
        size_t pi = 0;
        for (; pi < colon_pos && pi + 1 < sizeof(clean_path); ++pi) clean_path[pi] = path[pi];
        clean_path[pi] = '\0';
        size_t si = 0;
        for (size_t j = colon_pos + 1; path[j] != '\0' && si + 1 < sizeof(stream_name); ++j) {
            stream_name[si++] = path[j];
        }
        stream_name[si] = '\0';
    } else {
        size_t pi = 0;
        while (path[pi] != '\0' && pi + 1 < sizeof(clean_path)) { clean_path[pi] = path[pi]; ++pi; }
        clean_path[pi] = '\0';
    }

    uint64_t file_mft = 0;
    if (!resolve_path_mft(vol, clean_path, &file_mft)) return false;

    uint8_t rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, file_mft, rec)) return false;

    uint32_t off = rd16(rec + 20);
    const uint32_t limit = rd32(rec + 24);
    while (off + 16 <= limit && off + 16 <= vol->info.mft_record_size) {
        const uint32_t type = rd32(rec + off);
        if (type == kAttrEnd || type == 0) break;
        const uint32_t len = rd32(rec + off + 4);
        if (len < 16 || off + len > vol->info.mft_record_size) break;
        if (type == kAttrData) {
            const uint8_t nlen = rec[off + 9];
            if (!has_stream && nlen == 0) {
                return read_attr_data(vol, rec + off, offset, max_bytes, out_buf, out_read);
            }
            if (has_stream && nlen > 0) {
                const uint16_t noff = rd16(rec + off + 10);
                if (off + noff + nlen * 2u <= off + len) {
                    char aname[64]{};
                    utf16le_to_ascii(rec + off + noff, nlen, aname, sizeof(aname));
                    if (cstr_eq_ci(aname, stream_name)) {
                        return read_attr_data(vol, rec + off, offset, max_bytes, out_buf, out_read);
                    }
                }
            }
        }
        off += len;
    }
    return false;
}

bool stat_file(Volume* vol, const char* path, StatInfo* out_stat) {
    if (!vol || !vol->mounted || !path || !out_stat) return false;
    *out_stat = StatInfo{};
    uint64_t file_mft = 0;
    if (!resolve_path_mft(vol, path, &file_mft)) return false;

    uint8_t rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, file_mft, rec)) return false;

    out_stat->valid = true;
    out_stat->mft_record = file_mft;
    out_stat->is_directory = (rd16(rec + 22) & 0x02u) != 0;

    uint32_t off = rd16(rec + 20);
    const uint32_t limit = rd32(rec + 24);
    while (off + 16 <= limit && off + 16 <= vol->info.mft_record_size) {
        const uint32_t type = rd32(rec + off);
        if (type == kAttrEnd || type == 0) break;
        const uint32_t len = rd32(rec + off + 4);
        if (len < 16 || off + len > vol->info.mft_record_size) break;

        if (type == kAttrStdInfo && rec[off + 8] == 0) {
            const uint16_t val_off = rd16(rec + off + 20);
            if (val_off + 36 <= len) {
                const uint8_t* si = rec + off + val_off;
                out_stat->created_filetime = rd64(si + 0);
                out_stat->modified_filetime = rd64(si + 8);
                out_stat->dos_attributes = rd32(si + 32);
            }
        } else if (type == kAttrSecDesc) {
            out_stat->has_security_descriptor = true;
        } else if (type == kAttrData) {
            ++out_stat->stream_count;
            if (rec[off + 9] == 0) {
                out_stat->is_resident = (rec[off + 8] == 0);
                if (out_stat->is_resident) {
                    out_stat->file_size = rd32(rec + off + 16);
                } else if (len >= 56) {
                    out_stat->file_size = rd64(rec + off + 48);
                }
            }
        }
        off += len;
    }
    return true;
}

bool count_free_clusters(Volume* vol, uint64_t* out_free_clusters) {
    if (!vol || !vol->mounted || !out_free_clusters) return false;
    *out_free_clusters = 0;
    uint8_t rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, 6ULL, rec)) return false; // MFT 6 = $Bitmap

    uint32_t off = rd16(rec + 20);
    const uint32_t limit = rd32(rec + 24);
    while (off + 16 <= limit && off + 16 <= vol->info.mft_record_size) {
        const uint32_t type = rd32(rec + off);
        if (type == kAttrEnd || type == 0) break;
        const uint32_t len = rd32(rec + off + 4);
        if (len < 16 || off + len > vol->info.mft_record_size) break;
        if (type == kAttrData && rec[off + 9] == 0) {
            const uint64_t total_clusters =
                (vol->info.cluster_size > 0) ? (vol->info.total_bytes / vol->info.cluster_size) : 0;
            uint8_t blk[4096]{};
            uint64_t cluster_idx = 0;
            uint64_t free_cnt = 0;
            uint64_t byte_off = 0;
            while (cluster_idx < total_clusters) {
                size_t rd = 0;
                if (!read_attr_data(vol, rec + off, byte_off, sizeof(blk), blk, &rd) || rd == 0) break;
                for (size_t i = 0; i < rd && cluster_idx < total_clusters; ++i) {
                    const uint8_t b = blk[i];
                    for (uint8_t bit = 0; bit < 8 && cluster_idx < total_clusters; ++bit, ++cluster_idx) {
                        if ((b & (1u << bit)) == 0) ++free_cnt;
                    }
                }
                byte_off += rd;
            }
            *out_free_clusters = free_cnt;
            return true;
        }
        off += len;
    }
    return false;
}

namespace {

void wr16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void wr32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void wr64(uint8_t* p, uint64_t v) {
    wr32(p, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    wr32(p + 4, static_cast<uint32_t>(v >> 32));
}

void apply_outgoing_mst_fixup(uint8_t* rec, size_t rsz) {
    const uint16_t usa_ofs = rd16(rec + 4);
    const uint16_t usa_cnt = rd16(rec + 6);
    if (usa_ofs + usa_cnt * 2u > rsz || usa_cnt < 2) return;
    const uint16_t usn = static_cast<uint16_t>(rd16(rec + usa_ofs) + 1u);
    wr16(rec + usa_ofs, usn);
    for (uint16_t sec = 1; sec < usa_cnt; ++sec) {
        const size_t fix_off = static_cast<size_t>(sec) * 512u - 2u;
        if (fix_off + 2 > rsz) break;
        rec[usa_ofs + sec * 2u] = rec[fix_off];
        rec[usa_ofs + sec * 2u + 1] = rec[fix_off + 1];
        wr16(rec + fix_off, usn);
    }
}

bool write_mft_record(Volume* vol, uint64_t record_num, uint8_t rec[kMaxMftRecBytes]) {
    if (!vol || !vol->device || vol->device->info().is_read_only()) return false;
    const uint32_t rsz = vol->info.mft_record_size;
    if (rsz == 0 || rsz > kMaxMftRecBytes) return false;

    uint8_t out_rec[kMaxMftRecBytes]{};
    for (size_t i = 0; i < rsz; ++i) out_rec[i] = rec[i];
    apply_outgoing_mst_fixup(out_rec, rsz);

    const uint64_t mft0_off = vol->partition_offset_bytes + vol->info.mft_lcn * vol->info.cluster_size;
    if (record_num == 0) {
        return vol->device->write_bytes(mft0_off, rsz, out_rec) == trist::storage::Status::Ok &&
               vol->device->flush() == trist::storage::Status::Ok;
    }

    uint8_t mft0[kMaxMftRecBytes]{};
    if (vol->device->read_bytes(mft0_off, rsz, mft0) != trist::storage::Status::Ok ||
        !apply_mst_fixup(mft0, rsz, kMagicFile)) {
        return false;
    }
    const uint8_t* mft_data = find_attribute(mft0, rsz, kAttrData);
    if (mft_data && mft_data[8] != 0) {
        const uint16_t mp_ofs = rd16(mft_data + 32);
        const uint32_t mlen = rd32(mft_data + 4);
        if (mp_ofs < mlen) {
            DataRun runs[kMaxRuns]{};
            const size_t rc = decode_runlist(mft_data + mp_ofs, mlen - mp_ofs, runs, kMaxRuns);
            const uint64_t target_off = record_num * rsz;
            uint64_t vcn_bytes = 0;
            for (size_t r = 0; r < rc; ++r) {
                const uint64_t rbytes = runs[r].len_clusters * vol->info.cluster_size;
                if (target_off < vcn_bytes + rbytes && runs[r].lcn >= 0) {
                    const uint64_t disk_off = vol->partition_offset_bytes +
                                              static_cast<uint64_t>(runs[r].lcn) * vol->info.cluster_size +
                                              (target_off - vcn_bytes);
                    return vol->device->write_bytes(disk_off, rsz, out_rec) == trist::storage::Status::Ok &&
                           vol->device->flush() == trist::storage::Status::Ok;
                }
                vcn_bytes += rbytes;
            }
        }
    }
    const uint64_t fallback_off = mft0_off + record_num * rsz;
    return vol->device->write_bytes(fallback_off, rsz, out_rec) == trist::storage::Status::Ok &&
           vol->device->flush() == trist::storage::Status::Ok;
}

bool write_runs(const Volume* vol,
                const DataRun* runs,
                size_t run_count,
                uint64_t byte_offset,
                size_t size,
                const void* in_buf,
                size_t* out_written) {
    if (out_written) *out_written = 0;
    if (!vol || !vol->device || !in_buf || vol->info.cluster_size == 0) return false;
    if (size == 0) return true;
    const uint64_t cs = vol->info.cluster_size;
    const auto* src = static_cast<const uint8_t*>(in_buf);
    size_t done = 0;
    uint64_t run_start_byte = 0;

    for (size_t r = 0; r < run_count && done < size; ++r) {
        const uint64_t run_bytes = runs[r].len_clusters * cs;
        const uint64_t run_end_byte = run_start_byte + run_bytes;
        const uint64_t req_start = byte_offset + done;
        if (req_start < run_end_byte) {
            const uint64_t in_run = req_start - run_start_byte;
            const uint64_t avail = run_bytes - in_run;
            const size_t chunk = (size - done < avail) ? (size - done) : static_cast<size_t>(avail);
            if (runs[r].lcn < 0) return false;
            const uint64_t disk_off = vol->partition_offset_bytes +
                                      static_cast<uint64_t>(runs[r].lcn) * cs + in_run;
            if (vol->device->write_bytes(disk_off, chunk, src + done) != trist::storage::Status::Ok) {
                return false;
            }
            done += chunk;
        }
        run_start_byte = run_end_byte;
    }
    if (out_written) *out_written = done;
    return done == size && vol->device->flush() == trist::storage::Status::Ok;
}

bool set_bitmap_cluster(Volume* vol, uint64_t lcn, bool used) {
    if (!vol || !vol->mounted || !vol->device) return false;
    uint8_t bmp_rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, 6ULL, bmp_rec)) return false;
    uint8_t* data_attr = const_cast<uint8_t*>(find_attribute(bmp_rec, vol->info.mft_record_size, kAttrData));
    if (!data_attr || data_attr[8] == 0) return false;
    const uint16_t mp_ofs = rd16(data_attr + 32);
    const uint32_t mlen = rd32(data_attr + 4);
    if (mp_ofs >= mlen) return false;
    DataRun runs[kMaxRuns]{};
    const size_t rc = decode_runlist(data_attr + mp_ofs, mlen - mp_ofs, runs, kMaxRuns);
    const uint64_t byte_idx = lcn / 8ULL;
    const uint8_t bit_mask = static_cast<uint8_t>(1u << (lcn % 8ULL));
    uint8_t b = 0;
    size_t rd = 0;
    if (!read_runs(vol, runs, rc, byte_idx, 1, &b, &rd) || rd != 1) return false;
    if (used) b |= bit_mask;
    else b &= static_cast<uint8_t>(~bit_mask);
    size_t wr = 0;
    return write_runs(vol, runs, rc, byte_idx, 1, &b, &wr) && wr == 1;
}

bool alloc_bitmap_cluster(Volume* vol, uint64_t* out_lcn) {
    if (!vol || !vol->mounted || !out_lcn) return false;
    uint8_t bmp_rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, 6ULL, bmp_rec)) return false;
    const uint8_t* data_attr = find_attribute(bmp_rec, vol->info.mft_record_size, kAttrData);
    if (!data_attr || data_attr[8] == 0) return false;
    const uint64_t total_clusters = (vol->info.cluster_size > 0) ? (vol->info.total_bytes / vol->info.cluster_size) : 0;
    uint8_t blk[512]{};
    uint64_t lcn = 16; // Skip very first boot/MFT area clusters cleanly
    uint64_t byte_off = lcn / 8ULL;
    while (lcn < total_clusters) {
        size_t rd = 0;
        if (!read_attr_data(vol, data_attr, byte_off, sizeof(blk), blk, &rd) || rd == 0) break;
        for (size_t i = 0; i < rd && lcn < total_clusters; ++i) {
            if (blk[i] != 0xFFu) {
                for (uint8_t bit = 0; bit < 8 && (byte_off + i) * 8ULL + bit < total_clusters; ++bit) {
                    const uint64_t cand = (byte_off + i) * 8ULL + bit;
                    if (cand >= 16 && (blk[i] & (1u << bit)) == 0) {
                        if (set_bitmap_cluster(vol, cand, true)) {
                            *out_lcn = cand;
                            return true;
                        }
                    }
                }
            }
            lcn = (byte_off + i + 1) * 8ULL;
        }
        byte_off += rd;
    }
    return false;
}

} // namespace

bool write_resident_file(Volume* vol, const char* path, const void* in_buf, size_t size) {
    if (!vol || !vol->mounted || !vol->device || !path || (!in_buf && size > 0)) return false;
    if (vol->device->info().is_read_only()) return false;

    uint64_t file_mft = 0;
    if (!resolve_path_mft(vol, path, &file_mft)) return false;

    uint8_t rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, file_mft, rec)) return false;

    uint32_t off = rd16(rec + 20);
    const uint32_t limit = rd32(rec + 24);
    while (off + 16 <= limit && off + 16 <= vol->info.mft_record_size) {
        const uint32_t type = rd32(rec + off);
        if (type == kAttrEnd || type == 0) break;
        const uint32_t len = rd32(rec + off + 4);
        if (len < 16 || off + len > vol->info.mft_record_size) break;
        if (type == kAttrData && rec[off + 9] == 0 && rec[off + 8] == 0) {
            const uint32_t cur_len = rd32(rec + off + 16);
            const uint16_t val_off = rd16(rec + off + 20);
            if (size > cur_len || off + val_off + size > vol->info.mft_record_size) {
                return false;
            }
            const auto* src = static_cast<const uint8_t*>(in_buf);
            for (size_t i = 0; i < size; ++i) rec[off + val_off + i] = src[i];
            for (size_t i = size; i < cur_len; ++i) rec[off + val_off + i] = 0;
            wr32(rec + off + 16, static_cast<uint32_t>(size));
            return write_mft_record(vol, file_mft, rec);
        }
        off += len;
    }
    return false;
}

bool write_file(Volume* vol, const char* path, uint64_t offset, const void* in_buf, size_t size) {
    if (!vol || !vol->mounted || !vol->device || !path || (!in_buf && size > 0)) return false;
    if (vol->device->info().is_read_only()) return false;
    uint64_t file_mft = 0;
    if (!resolve_path_mft(vol, path, &file_mft)) return false;

    uint8_t rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, file_mft, rec)) return false;

    uint32_t off = rd16(rec + 20);
    const uint32_t limit = rd32(rec + 24);
    while (off + 16 <= limit && off + 16 <= vol->info.mft_record_size) {
        const uint32_t type = rd32(rec + off);
        if (type == kAttrEnd || type == 0) break;
        const uint32_t len = rd32(rec + off + 4);
        if (len < 16 || off + len > vol->info.mft_record_size) break;
        if (type == kAttrData && rec[off + 9] == 0) {
            if (rec[off + 8] == 0) {
                if (offset == 0) return write_resident_file(vol, path, in_buf, size);
                return false;
            }
            const uint16_t mp_ofs = rd16(rec + off + 32);
            if (mp_ofs >= len) return false;
            DataRun runs[kMaxRuns]{};
            const size_t rc = decode_runlist(rec + off + mp_ofs, len - mp_ofs, runs, kMaxRuns);
            if (rc == 0) return false;
            uint64_t total_alloc_bytes = 0;
            for (size_t r = 0; r < rc; ++r) total_alloc_bytes += runs[r].len_clusters * vol->info.cluster_size;
            if (offset + size > total_alloc_bytes) return false;
            size_t wr = 0;
            if (!write_runs(vol, runs, rc, offset, size, in_buf, &wr)) return false;
            const uint64_t cur_sz = rd64(rec + off + 48);
            if (offset + size > cur_sz) {
                wr64(rec + off + 48, offset + size);
                wr64(rec + off + 56, offset + size);
                return write_mft_record(vol, file_mft, rec);
            }
            return true;
        }
        off += len;
    }
    return false;
}

bool create_file(Volume* vol, const char* path, bool is_directory) {
    if (!vol || !vol->mounted || !vol->device || !path) return false;
    if (vol->device->info().is_read_only()) return false;
    uint64_t existing = 0;
    if (resolve_path_mft(vol, path, &existing)) return false;

    // Split parent path & basename
    char parent_path[256]{};
    const char* name = path;
    size_t last_slash = 0;
    bool has_slash = false;
    for (size_t i = 0; path[i] != '\0'; ++i) {
        if (path[i] == '/' || path[i] == '\\') { last_slash = i; has_slash = true; }
    }
    if (has_slash && last_slash > 0) {
        for (size_t i = 0; i < last_slash && i + 1 < sizeof(parent_path); ++i) parent_path[i] = path[i];
        parent_path[last_slash] = '\0';
        name = path + last_slash + 1;
    } else {
        parent_path[0] = '/'; parent_path[1] = '\0';
        if (has_slash) name = path + last_slash + 1;
    }
    if (name[0] == '\0') return false;

    uint64_t parent_mft = kMftRootDir;
    if (!resolve_path_mft(vol, parent_path, &parent_mft)) return false;

    // Find a free MFT record (>= 24)
    uint64_t free_mft = 0;
    uint8_t cand[kMaxMftRecBytes]{};
    for (uint64_t m = 24; m < 512; ++m) {
        if (!read_mft_record(vol, m, cand)) continue;
        if ((rd16(cand + 22) & 1u) == 0) { free_mft = m; break; }
    }
    if (free_mft == 0) return false;

    uint8_t new_rec[kMaxMftRecBytes]{};
    const uint32_t rsz = vol->info.mft_record_size;
    wr32(new_rec + 0, kMagicFile);
    wr16(new_rec + 4, 48u); // USA offset
    wr16(new_rec + 6, static_cast<uint16_t>(rsz / 512u + 1u));
    wr16(new_rec + 16, 1u); // seq
    wr16(new_rec + 18, 1u); // link count
    wr16(new_rec + 20, 56u); // first attr offset
    wr16(new_rec + 22, is_directory ? 3u : 1u); // IN_USE | DIR
    wr32(new_rec + 28, rsz);
    wr32(new_rec + 44, static_cast<uint32_t>(free_mft));

    uint32_t pos = 56u;
    // $STANDARD_INFORMATION (0x10)
    wr32(new_rec + pos, kAttrStdInfo);
    wr32(new_rec + pos + 4, 72u);
    new_rec[pos + 8] = 0;
    wr32(new_rec + pos + 16, 48u);
    wr16(new_rec + pos + 20, 24u);
    wr32(new_rec + pos + 24 + 32, is_directory ? 0x10u : 0x20u);
    pos += 72u;

    // $FILE_NAME (0x30)
    size_t nlen = 0;
    while (name[nlen] != '\0' && nlen < 60) ++nlen;
    const uint32_t fn_val_len = static_cast<uint32_t>(66u + nlen * 2u);
    const uint32_t fn_attr_len = (24u + fn_val_len + 7u) & ~7u;
    wr32(new_rec + pos, kAttrFileName);
    wr32(new_rec + pos + 4, fn_attr_len);
    wr32(new_rec + pos + 16, fn_val_len);
    wr16(new_rec + pos + 20, 24u);
    wr64(new_rec + pos + 24, parent_mft);
    new_rec[pos + 24 + 64] = static_cast<uint8_t>(nlen);
    new_rec[pos + 24 + 65] = 3u; // Win32 + DOS namespace
    for (size_t i = 0; i < nlen; ++i) wr16(new_rec + pos + 24 + 66 + i * 2u, static_cast<uint8_t>(name[i]));
    pos += fn_attr_len;

    if (!is_directory) {
        uint64_t lcn = 0;
        if (alloc_bitmap_cluster(vol, &lcn)) {
            // Allocate 1 cluster non-resident $DATA so write_file works up to cluster_size
            wr32(new_rec + pos, kAttrData);
            wr32(new_rec + pos + 4, 72u);
            new_rec[pos + 8] = 1u; // non-resident
            wr16(new_rec + pos + 32, 64u); // runlist offset
            wr64(new_rec + pos + 24, vol->info.cluster_size); // alloc size -> LastVCN
            wr64(new_rec + pos + 40, vol->info.cluster_size); // allocated size
            // Encode simple 1-run 1-cluster mapping: header (off_bytes=4<<4 | len_bytes=1 = 0x41), len=1, lcn
            new_rec[pos + 64] = 0x41u;
            new_rec[pos + 65] = 0x01u;
            wr32(new_rec + pos + 66, static_cast<uint32_t>(lcn & 0xFFFFFFFFULL));
            new_rec[pos + 70] = 0x00u;
            pos += 72u;
        }
    }
    wr32(new_rec + pos, kAttrEnd);
    wr32(new_rec + 24, pos + 8u);
    return write_mft_record(vol, free_mft, new_rec);
}

bool delete_file(Volume* vol, const char* path) {
    if (!vol || !vol->mounted || !vol->device || !path) return false;
    if (vol->device->info().is_read_only()) return false;
    uint64_t file_mft = 0;
    if (!resolve_path_mft(vol, path, &file_mft) || file_mft < 24) return false;

    uint8_t rec[kMaxMftRecBytes]{};
    if (!read_mft_record(vol, file_mft, rec)) return false;

    const uint8_t* data_attr = find_attribute(rec, vol->info.mft_record_size, kAttrData);
    if (data_attr && data_attr[8] != 0) {
        const uint16_t mp_ofs = rd16(data_attr + 32);
        const uint32_t mlen = rd32(data_attr + 4);
        if (mp_ofs < mlen) {
            DataRun runs[kMaxRuns]{};
            const size_t rc = decode_runlist(data_attr + mp_ofs, mlen - mp_ofs, runs, kMaxRuns);
            for (size_t r = 0; r < rc; ++r) {
                if (runs[r].lcn >= 0) {
                    for (uint64_t k = 0; k < runs[r].len_clusters; ++k) {
                        (void)set_bitmap_cluster(vol, static_cast<uint64_t>(runs[r].lcn) + k, false);
                    }
                }
            }
        }
    }
    wr16(rec + 22, static_cast<uint16_t>(rd16(rec + 22) & ~1u)); // Clear IN_USE bit
    return write_mft_record(vol, file_mft, rec);
}

size_t scan_partitions(PartitionProbe out[kMaxProbeTargets]) {
    size_t found = 0;
    const size_t total = trist::storage::device_count();

    for (size_t i = 0; i < total && found < kMaxProbeTargets; ++i) {
        trist::storage::BlockDevice* dev = trist::storage::get_device_by_index(i);
        if (!dev) continue;
        if (dev->info().kind == trist::storage::DeviceKind::RamDisk ||
            dev->info().kind == trist::storage::DeviceKind::InitrdImage) {
            continue;
        }

        // Check GPT first, then MBR, then raw superfloppy offset 0
        trist::partitions::MbrSector mbr{};
        if (trist::partitions::read_mbr(dev, &mbr) == trist::partitions::Status::Ok) {
            if (trist::partitions::is_gpt_protective_mbr(mbr)) {
                trist::partitions::GptPartitionInfo gpt[8]{};
                size_t gcnt = 0;
                if (trist::partitions::read_gpt_partitions(dev, gpt, 8, &gcnt) == trist::partitions::Status::Ok) {
                    for (size_t g = 0; g < gcnt && found < kMaxProbeTargets; ++g) {
                        const uint64_t off_b = gpt[g].first_lba * 512ULL;
                        static Volume tmp_vol;
                        if (mount(&tmp_vol, dev, off_b)) {
                            out[found++] = {dev, off_b, gpt[g].sector_count() * 512ULL, 0xFFu, tmp_vol.info};
                            unmount(&tmp_vol);
                        }
                    }
                }
            } else {
                for (uint8_t s = 0; s < 4 && found < kMaxProbeTargets; ++s) {
                    if (mbr.entries[s].type == trist::partitions::kTypeEmpty || mbr.entries[s].sector_count == 0) continue;
                    const uint64_t off_b = static_cast<uint64_t>(mbr.entries[s].start_lba) * 512ULL;
                    static Volume tmp_vol;
                    if (mount(&tmp_vol, dev, off_b)) {
                        out[found++] = {dev, off_b, static_cast<uint64_t>(mbr.entries[s].sector_count) * 512ULL, s, tmp_vol.info};
                        unmount(&tmp_vol);
                    }
                }
            }
        }

        if (found < kMaxProbeTargets) {
            static Volume tmp_vol;
            if (mount(&tmp_vol, dev, 0)) {
                out[found++] = {dev, 0, dev->info().total_bytes(), 0xFFu, tmp_vol.info};
                unmount(&tmp_vol);
            }
        }
    }
    return found;
}

} // namespace trist::ntfs
