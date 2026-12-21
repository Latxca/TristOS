// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "partitions.hpp"
#include "fs.hpp"
#include "kernel.hpp"

namespace trist::partitions {
namespace {

void zero_bytes(void* dst, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) d[i] = 0;
}

void copy_bytes(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

bool cstr_eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] + 32) : a[i];
        char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] + 32) : b[i];
        if (ca != cb) return false;
        ++i;
    }
    return a[i] == b[i];
}

uint32_t parse_u32(const char* s, bool* ok = nullptr) {
    if (ok) *ok = false;
    if (!s || s[0] < '0' || s[0] > '9') return 0;
    uint32_t v = 0;
    for (size_t i = 0; s[i] != '\0'; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10u + static_cast<uint32_t>(s[i] - '0');
    }
    if (ok) *ok = true;
    return v;
}

uint8_t parse_hex_byte(const char* s, uint8_t fallback) {
    if (!s || s[0] == '\0') return fallback;
    uint8_t val = 0;
    for (size_t i = 0; i < 2 && s[i] != '\0'; ++i) {
        char c = s[i];
        uint8_t nib = 0;
        if (c >= '0' && c <= '9') nib = static_cast<uint8_t>(c - '0');
        else if (c >= 'a' && c <= 'f') nib = static_cast<uint8_t>(10 + (c - 'a'));
        else if (c >= 'A' && c <= 'F') nib = static_cast<uint8_t>(10 + (c - 'A'));
        else return fallback;
        val = static_cast<uint8_t>((val << 4) | nib);
    }
    return val;
}

void encode_chs_sentinel(uint8_t chs[3]) {
    chs[0] = 0xFEu;
    chs[1] = 0xFFu;
    chs[2] = 0xFFu;
}

bool spans_overlap(uint64_t a_start, uint64_t a_len, uint64_t b_start, uint64_t b_len) {
    if (a_len == 0 || b_len == 0) return false;
    const uint64_t a_end = a_start + a_len;
    const uint64_t b_end = b_start + b_len;
    return (a_start < b_end) && (b_start < a_end);
}

bool match_sig8(const char* a, const char* b) {
    for (int i = 0; i < 8; ++i) if (a[i] != b[i]) return false;
    return true;
}

struct __attribute__((packed)) GptDiskEntry {
    uint8_t  type_guid[16];
    uint8_t  unique_guid[16];
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t attributes;
    uint16_t name_utf16[36];
};
static_assert(sizeof(GptDiskEntry) == 128, "GPT entry must be 128 bytes");

uint32_t crc32_update(uint32_t crc, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc;
}

void fill_guid_variant(uint8_t out[16], uint32_t seed) {
    for (int i = 0; i < 16; ++i) {
        seed = seed * 1664525u + 1013904223u;
        out[i] = static_cast<uint8_t>((seed >> 24) & 0xFFu);
    }
    out[6] = static_cast<uint8_t>((out[6] & 0x0Fu) | 0x40u);
    out[8] = static_cast<uint8_t>((out[8] & 0x3Fu) | 0x80u);
}

void set_utf16_name(uint16_t dst[36], const char* ascii) {
    size_t i = 0;
    for (; i < 35 && ascii && ascii[i] != '\0'; ++i) {
        dst[i] = static_cast<uint8_t>(ascii[i]);
    }
    for (; i < 36; ++i) dst[i] = 0;
}

} // namespace

Status read_mbr(trist::storage::BlockDevice* dev, MbrSector* out_mbr) {
    if (!dev || !out_mbr) return Status::InvalidArg;
    if (dev->read_blocks(0, 1, out_mbr) != trist::storage::Status::Ok) {
        return Status::IoError;
    }
    if (out_mbr->signature != kMbrSignature) {
        return Status::NoMbr;
    }
    return Status::Ok;
}

Status write_mbr(trist::storage::BlockDevice* dev, const MbrSector& mbr) {
    if (!dev) return Status::InvalidArg;
    MbrSector sector = mbr;
    sector.signature = kMbrSignature;
    if (dev->write_blocks(0, 1, &sector) != trist::storage::Status::Ok) {
        return Status::IoError;
    }
    (void)dev->flush();
    return Status::Ok;
}

Status init_blank_mbr(trist::storage::BlockDevice* dev, bool preserve_bootstrap) {
    if (!dev) return Status::InvalidArg;
    MbrSector mbr{};
    if (preserve_bootstrap) {
        MbrSector existing{};
        if (dev->read_blocks(0, 1, &existing) == trist::storage::Status::Ok) {
            copy_bytes(mbr.bootstrap, existing.bootstrap, kMbrBootstrapBytes);
        }
    }
    zero_bytes(mbr.entries, sizeof(mbr.entries));
    mbr.signature = kMbrSignature;
    return write_mbr(dev, mbr);
}

bool is_gpt_protective_mbr(const MbrSector& mbr) {
    for (size_t i = 0; i < kMaxMbrPartitions; ++i) {
        if (mbr.entries[i].type == kTypeGptProtect && mbr.entries[i].sector_count > 0) {
            return true;
        }
    }
    return false;
}

Status create_mbr_partition(trist::storage::BlockDevice* dev,
                            uint8_t slot,
                            uint8_t type,
                            uint64_t start_lba,
                            uint64_t sector_count,
                            bool bootable) {
    if (!dev || type == kTypeEmpty || sector_count == 0) return Status::InvalidArg;
    if (slot >= kMaxMbrPartitions) return Status::InvalidSlot;

    const uint64_t total_sectors = dev->info().block_count;
    if (start_lba == 0 || start_lba >= total_sectors || sector_count > (total_sectors - start_lba)) {
        return Status::OverlapOrOutOfRange;
    }
    if (start_lba > 0xFFFFFFFFULL || sector_count > 0xFFFFFFFFULL) {
        return Status::OverlapOrOutOfRange;
    }

    MbrSector mbr{};
    const Status st = read_mbr(dev, &mbr);
    if (st == Status::NoMbr) {
        zero_bytes(&mbr, sizeof(mbr));
        mbr.signature = kMbrSignature;
    } else if (st != Status::Ok) {
        return st;
    }

    if (is_gpt_protective_mbr(mbr)) {
        return Status::GptDetected;
    }
    if (mbr.entries[slot].type != kTypeEmpty && mbr.entries[slot].sector_count > 0) {
        return Status::SlotOccupied;
    }

    for (size_t i = 0; i < kMaxMbrPartitions; ++i) {
        if (i == slot || mbr.entries[i].type == kTypeEmpty || mbr.entries[i].sector_count == 0) continue;
        if (spans_overlap(start_lba, sector_count, mbr.entries[i].start_lba, mbr.entries[i].sector_count)) {
            return Status::OverlapOrOutOfRange;
        }
    }

    if (bootable) {
        for (size_t i = 0; i < kMaxMbrPartitions; ++i) mbr.entries[i].boot_indicator = 0;
    }

    MbrEntry& e = mbr.entries[slot];
    e.boot_indicator = bootable ? 0x80u : 0x00u;
    encode_chs_sentinel(e.start_chs);
    e.type = type;
    encode_chs_sentinel(e.end_chs);
    e.start_lba = static_cast<uint32_t>(start_lba);
    e.sector_count = static_cast<uint32_t>(sector_count);

    return write_mbr(dev, mbr);
}

Status delete_mbr_partition(trist::storage::BlockDevice* dev, uint8_t slot) {
    if (!dev) return Status::InvalidArg;
    if (slot >= kMaxMbrPartitions) return Status::InvalidSlot;

    MbrSector mbr{};
    Status st = read_mbr(dev, &mbr);
    if (st != Status::Ok) return st;
    if (is_gpt_protective_mbr(mbr)) return Status::GptDetected;
    if (mbr.entries[slot].type == kTypeEmpty && mbr.entries[slot].sector_count == 0) return Status::SlotEmpty;

    zero_bytes(&mbr.entries[slot], sizeof(MbrEntry));
    return write_mbr(dev, mbr);
}

Status set_active_partition(trist::storage::BlockDevice* dev, uint8_t slot) {
    if (!dev) return Status::InvalidArg;
    if (slot >= kMaxMbrPartitions) return Status::InvalidSlot;

    MbrSector mbr{};
    Status st = read_mbr(dev, &mbr);
    if (st != Status::Ok) return st;
    if (mbr.entries[slot].type == kTypeEmpty || mbr.entries[slot].sector_count == 0) return Status::SlotEmpty;

    for (size_t i = 0; i < kMaxMbrPartitions; ++i) {
        mbr.entries[i].boot_indicator = (i == slot) ? 0x80u : 0x00u;
    }
    return write_mbr(dev, mbr);
}

Status find_free_span(trist::storage::BlockDevice* dev,
                      uint64_t min_start_lba,
                      uint64_t* out_start_lba,
                      uint64_t* out_sector_count) {
    if (!dev || !out_start_lba || !out_sector_count) return Status::InvalidArg;
    const uint64_t total = dev->info().block_count;
    if (min_start_lba >= total) return Status::OverlapOrOutOfRange;

    MbrSector mbr{};
    const Status st = read_mbr(dev, &mbr);
    if (st == Status::NoMbr) {
        *out_start_lba = min_start_lba;
        *out_sector_count = total - min_start_lba;
        return Status::Ok;
    }
    if (st != Status::Ok) return st;
    if (is_gpt_protective_mbr(mbr)) return Status::GptDetected;

    // Sort existing occupied ranges by start_lba
    uint64_t starts[4]{};
    uint64_t ends[4]{};
    size_t cnt = 0;
    for (size_t i = 0; i < kMaxMbrPartitions; ++i) {
        if (mbr.entries[i].type != kTypeEmpty && mbr.entries[i].sector_count > 0) {
            starts[cnt] = mbr.entries[i].start_lba;
            ends[cnt] = static_cast<uint64_t>(mbr.entries[i].start_lba) + mbr.entries[i].sector_count;
            ++cnt;
        }
    }
    for (size_t i = 0; i < cnt; ++i) {
        for (size_t j = i + 1; j < cnt; ++j) {
            if (starts[j] < starts[i]) {
                const uint64_t ts = starts[i], te = ends[i];
                starts[i] = starts[j]; ends[i] = ends[j];
                starts[j] = ts; ends[j] = te;
            }
        }
    }

    uint64_t cursor = min_start_lba;
    uint64_t best_start = 0;
    uint64_t best_len = 0;
    for (size_t i = 0; i < cnt; ++i) {
        if (starts[i] > cursor) {
            const uint64_t gap = starts[i] - cursor;
            if (gap > best_len) { best_start = cursor; best_len = gap; }
        }
        if (ends[i] > cursor) cursor = ends[i];
    }
    if (total > cursor) {
        const uint64_t gap = total - cursor;
        if (gap > best_len) { best_start = cursor; best_len = gap; }
    }

    if (best_len == 0) return Status::OverlapOrOutOfRange;
    *out_start_lba = best_start;
    *out_sector_count = best_len;
    return Status::Ok;
}

Status format_mbr_partition_tristfs(trist::storage::BlockDevice* dev, uint8_t slot) {
    if (!dev || slot >= kMaxMbrPartitions) return Status::InvalidSlot;
    MbrSector mbr{};
    Status st = read_mbr(dev, &mbr);
    if (st != Status::Ok) return st;
    const MbrEntry& e = mbr.entries[slot];
    if (e.type == kTypeEmpty || e.sector_count == 0) return Status::SlotEmpty;

    const uint64_t offset_bytes = static_cast<uint64_t>(e.start_lba) * 512ULL;
    static trist::fs::Volume fmt_vol;
    if (trist::fs::format(&fmt_vol, dev, offset_bytes) != trist::fs::Status::Ok) {
        return Status::IoError;
    }
    (void)trist::fs::unmount(&fmt_vol);
    return Status::Ok;
}

Status format_gpt_partition_tristfs(trist::storage::BlockDevice* dev, uint32_t gpt_index) {
    if (!dev || gpt_index == 0) return Status::InvalidSlot;
    GptPartitionInfo gpt[16]{};
    size_t gcnt = 0;
    const Status st = read_gpt_partitions(dev, gpt, 16, &gcnt);
    if (st != Status::Ok) return st;
    for (size_t i = 0; i < gcnt; ++i) {
        if (gpt[i].index == gpt_index) {
            const uint64_t offset_bytes = gpt[i].first_lba * 512ULL;
            static trist::fs::Volume fmt_vol;
            if (trist::fs::format(&fmt_vol, dev, offset_bytes) != trist::fs::Status::Ok) {
                return Status::IoError;
            }
            (void)trist::fs::unmount(&fmt_vol);
            return Status::Ok;
        }
    }
    return Status::SlotEmpty;
}

Status format_drive_raw_tristfs(trist::storage::BlockDevice* dev) {
    if (!dev) return Status::InvalidArg;
    static trist::fs::Volume fmt_vol;
    if (trist::fs::format(&fmt_vol, dev, 0) != trist::fs::Status::Ok) {
        return Status::IoError;
    }
    (void)trist::fs::unmount(&fmt_vol);
    return Status::Ok;
}

Status create_partition_and_format_tristfs(trist::storage::BlockDevice* dev,
                                           uint8_t slot,
                                           uint64_t size_mb,
                                           bool bootable,
                                           bool init_if_no_mbr) {
    if (!dev || slot >= kMaxMbrPartitions) return Status::InvalidArg;
    MbrSector mbr{};
    Status mst = read_mbr(dev, &mbr);
    if (mst == Status::NoMbr && init_if_no_mbr) {
        mst = init_blank_mbr(dev, true);
        if (mst != Status::Ok) return mst;
    } else if (mst != Status::Ok) {
        return mst;
    }

    uint64_t start_lba = 0, max_sec = 0;
    const Status fst = find_free_span(dev, kDefaultBootReserveSectors, &start_lba, &max_sec);
    if (fst != Status::Ok) return fst;
    uint64_t req_sec = max_sec;
    if (size_mb > 0 && size_mb * 2048ULL < max_sec) {
        req_sec = size_mb * 2048ULL;
    }
    const Status cst = create_mbr_partition(dev, slot, kTypeNtfsTristFs, start_lba, req_sec, bootable);
    if (cst != Status::Ok) return cst;
    return format_mbr_partition_tristfs(dev, slot);
}

Status create_gpt_tristfs_drive(trist::storage::BlockDevice* dev, uint64_t esp_mb) {
    if (!dev) return Status::InvalidArg;
    uint64_t esp_lba = 0, tr_lba = 0, tr_sec = 0;
    const uint64_t esp_sec = (esp_mb > 0) ? (esp_mb * 2048ULL) : (64ULL * 2048ULL);
    const Status gst = create_gpt_dual_layout(dev, esp_sec, &esp_lba, &tr_lba, &tr_sec);
    if (gst != Status::Ok) return gst;
    static trist::fs::Volume fmt_vol;
    if (trist::fs::format(&fmt_vol, dev, tr_lba * 512ULL) != trist::fs::Status::Ok) {
        return Status::IoError;
    }
    (void)trist::fs::unmount(&fmt_vol);
    return Status::Ok;
}

Status read_gpt_partitions(trist::storage::BlockDevice* dev,
                           GptPartitionInfo* out_list,
                           size_t max_entries,
                           size_t* out_count) {
    if (out_count) *out_count = 0;
    if (!dev || !out_list || max_entries == 0) return Status::InvalidArg;

    uint8_t sec1[512]{};
    if (dev->read_blocks(1, 1, sec1) != trist::storage::Status::Ok) {
        return Status::IoError;
    }
    const auto* hdr = reinterpret_cast<const GptHeader*>(sec1);
    if (!match_sig8(hdr->signature, "EFI PART")) {
        return Status::NoMbr;
    }
    if (hdr->sizeof_partition_entry < 128 || hdr->num_partition_entries == 0) {
        return Status::Unsupported;
    }

    const uint32_t entry_sz = hdr->sizeof_partition_entry;
    const uint32_t total = (hdr->num_partition_entries > 128) ? 128 : hdr->num_partition_entries;
    uint8_t sector[512]{};
    uint64_t loaded_lba = ~0ULL;
    size_t found = 0;

    for (uint32_t i = 0; i < total && found < max_entries; ++i) {
        const uint64_t byte_off = static_cast<uint64_t>(i) * entry_sz;
        const uint64_t lba = hdr->partition_entry_lba + (byte_off / 512ULL);
        const size_t in_sec = static_cast<size_t>(byte_off % 512ULL);
        if (in_sec + 128 > 512) continue;

        if (lba != loaded_lba) {
            if (dev->read_blocks(lba, 1, sector) != trist::storage::Status::Ok) break;
            loaded_lba = lba;
        }

        const uint8_t* ent = sector + in_sec;
        bool all_zero = true;
        for (int g = 0; g < 16; ++g) {
            if (ent[g] != 0) { all_zero = false; break; }
        }
        if (all_zero) continue;

        uint64_t first_lba = 0, last_lba = 0;
        copy_bytes(&first_lba, ent + 32, 8);
        copy_bytes(&last_lba, ent + 40, 8);

        GptPartitionInfo& info = out_list[found++];
        info = GptPartitionInfo{};
        info.in_use = true;
        info.index = i + 1;
        info.first_lba = first_lba;
        info.last_lba = last_lba;
        for (size_t c = 0; c < 35; ++c) {
            const uint16_t ch16 = static_cast<uint16_t>(ent[56 + c * 2]) |
                                  (static_cast<uint16_t>(ent[56 + c * 2 + 1]) << 8);
            if (ch16 == 0) break;
            info.name[c] = (ch16 >= 32 && ch16 < 127) ? static_cast<char>(ch16) : '?';
        }
    }

    if (out_count) *out_count = found;
    return Status::Ok;
}

Status create_gpt_dual_layout(trist::storage::BlockDevice* dev,
                              uint64_t esp_sectors,
                              uint64_t* out_esp_start_lba,
                              uint64_t* out_tristfs_start_lba,
                              uint64_t* out_tristfs_sectors) {
    if (!dev || dev->info().block_count < 8192ULL) return Status::OverlapOrOutOfRange;

    const uint64_t total_lba = dev->info().block_count;
    const uint64_t first_usable = kDefaultBootReserveSectors; // LBA 2048
    const uint64_t last_usable = total_lba - 34ULL;          // Room for 32 backup entries + backup header

    if (esp_sectors == 0) {
        esp_sectors = (total_lba >= 163840ULL) ? 69632ULL : (last_usable - first_usable) / 3ULL;
    }
    if (first_usable + esp_sectors + 2048ULL > last_usable) {
        return Status::OverlapOrOutOfRange;
    }

    const uint64_t esp_first = first_usable;
    const uint64_t esp_last = esp_first + esp_sectors - 1ULL;
    const uint64_t tr_first = esp_last + 1ULL;
    const uint64_t tr_last = last_usable;

    // 1. Write Protective MBR (LBA 0)
    MbrSector pmbr{};
    pmbr.entries[0].boot_indicator = 0x00u;
    pmbr.entries[0].type = kTypeGptProtect;
    pmbr.entries[0].start_chs[0] = 0x00u; pmbr.entries[0].start_chs[1] = 0x02u; pmbr.entries[0].start_chs[2] = 0x00u;
    encode_chs_sentinel(pmbr.entries[0].end_chs);
    pmbr.entries[0].start_lba = 1u;
    pmbr.entries[0].sector_count = (total_lba - 1ULL > 0xFFFFFFFFULL)
                                       ? 0xFFFFFFFFu
                                       : static_cast<uint32_t>(total_lba - 1ULL);
    if (write_mbr(dev, pmbr) != Status::Ok) return Status::IoError;

    // 2. Build Partition 1 (ESP) + Partition 2 (TristFS T:) entries
    // EFI System GUID: {C12A7328-F81F-11D2-BA4B-00A0C93EC93B}
    static constexpr uint8_t kEspTypeGuid[16] = {
        0x28,0x73,0x2A,0xC1, 0x1F,0xF8, 0xD2,0x11, 0xBA,0x4B, 0x00,0xA0,0xC9,0x3E,0xC9,0x3B
    };
    // Microsoft Basic Data GUID: {EBD0A0A2-B9E5-4433-87C0-68B6B72699C7}
    static constexpr uint8_t kDataTypeGuid[16] = {
        0xA2,0xA0,0xD0,0xEB, 0xE5,0xB9, 0x33,0x44, 0x87,0xC0, 0x68,0xB6,0xB7,0x26,0x99,0xC7
    };

    GptDiskEntry ent0{};
    copy_bytes(ent0.type_guid, kEspTypeGuid, 16);
    fill_guid_variant(ent0.unique_guid, 0x54524553u);
    ent0.first_lba = esp_first;
    ent0.last_lba = esp_last;
    set_utf16_name(ent0.name_utf16, "TristOS ESP");

    GptDiskEntry ent1{};
    copy_bytes(ent1.type_guid, kDataTypeGuid, 16);
    fill_guid_variant(ent1.unique_guid, 0x54524653u);
    ent1.first_lba = tr_first;
    ent1.last_lba = tr_last;
    set_utf16_name(ent1.name_utf16, "TristOS T:");

    // 3. Write Primary (LBA 2..33) & Backup (total_lba-33 .. total_lba-2) partition entry arrays + CRC32
    uint32_t array_crc = 0xFFFFFFFFu;
    const uint64_t backup_arr_lba = total_lba - 33ULL;
    for (uint32_t sec_idx = 0; sec_idx < 32u; ++sec_idx) {
        uint8_t buf[512]{};
        if (sec_idx == 0) {
            copy_bytes(buf + 0, &ent0, sizeof(ent0));
            copy_bytes(buf + 128, &ent1, sizeof(ent1));
        }
        array_crc = crc32_update(array_crc, buf, sizeof(buf));
        if (dev->write_blocks(2ULL + sec_idx, 1, buf) != trist::storage::Status::Ok) return Status::IoError;
        if (dev->write_blocks(backup_arr_lba + sec_idx, 1, buf) != trist::storage::Status::Ok) return Status::IoError;
    }
    array_crc = ~array_crc;

    // 4. Write Primary GPT Header (LBA 1) and Backup GPT Header (total_lba - 1)
    auto write_gpt_hdr = [&](uint64_t self_lba, uint64_t alt_lba, uint64_t arr_lba) -> bool {
        uint8_t sec[512]{};
        auto* hdr = reinterpret_cast<GptHeader*>(sec);
        const char* sig = "EFI PART";
        for (int i = 0; i < 8; ++i) hdr->signature[i] = sig[i];
        hdr->revision = 0x00010000u;
        hdr->header_size = 92u;
        hdr->header_crc32 = 0u;
        hdr->reserved = 0u;
        hdr->current_lba = self_lba;
        hdr->backup_lba = alt_lba;
        hdr->first_usable_lba = first_usable;
        hdr->last_usable_lba = last_usable;
        fill_guid_variant(hdr->disk_guid, 0x54524750u);
        hdr->partition_entry_lba = arr_lba;
        hdr->num_partition_entries = 128u;
        hdr->sizeof_partition_entry = 128u;
        hdr->partition_array_crc32 = array_crc;
        hdr->header_crc32 = ~crc32_update(0xFFFFFFFFu, hdr, 92u);
        return dev->write_blocks(self_lba, 1, sec) == trist::storage::Status::Ok;
    };

    if (!write_gpt_hdr(1ULL, total_lba - 1ULL, 2ULL)) return Status::IoError;
    if (!write_gpt_hdr(total_lba - 1ULL, 1ULL, backup_arr_lba)) return Status::IoError;
    (void)dev->flush();

    if (out_esp_start_lba) *out_esp_start_lba = esp_first;
    if (out_tristfs_start_lba) *out_tristfs_start_lba = tr_first;
    if (out_tristfs_sectors) *out_tristfs_sectors = (tr_last - tr_first + 1ULL);
    return Status::Ok;
}

const char* type_name(uint8_t type) {
    switch (type) {
        case kTypeEmpty:       return "Empty";
        case kTypeFat16:       return "FAT16";
        case kTypeNtfsTristFs: return "TristFS/NTFS";
        case kTypeFat32Lba:    return "FAT32 LBA";
        case kTypeLinux:       return "Linux";
        case kTypeGptProtect:  return "GPT Protective";
        case kTypeEfiSystem:   return "EFI System";
        default:               return "Custom";
    }
}

const char* status_to_string(Status st) {
    switch (st) {
        case Status::Ok:                  return "Ok";
        case Status::InvalidArg:          return "InvalidArg";
        case Status::IoError:             return "IoError";
        case Status::NoMbr:               return "NoMbr";
        case Status::GptDetected:         return "GptDetected";
        case Status::InvalidSlot:         return "InvalidSlot";
        case Status::OverlapOrOutOfRange: return "OverlapOrOutOfRange";
        case Status::SlotOccupied:        return "SlotOccupied";
        case Status::SlotEmpty:           return "SlotEmpty";
        case Status::Unsupported:         return "Unsupported";
        default:                          return "Unknown";
    }
}

void run_diskpart_cli() {
    console_write_line("TristOS DiskPart - Partition Manager (TristFS 2.0 FAT32+NTFS)");
    console_write_line("Commands: list disk | select disk <n> | list part | clean | create part <mb|max> [hex_type]");
    console_write_line("          delete part <1-4> | active <1-4> | format <1-4> | format-gpt <1-N>");
    console_write_line("          autopart [mbr|gpt] | format-drive [raw] | exit");

    trist::storage::BlockDevice* sel = nullptr;
    size_t sel_idx = 0;
    if (trist::storage::device_count() > 0) {
        sel = trist::storage::get_device_by_index(0);
    }

    for (;;) {
        console_write("DISKPART> ");
        char line[128]{};
        if (console_read_line(line, sizeof(line), true) < 0) continue;

        const char* argv[8]{};
        size_t argc = 0;
        size_t i = 0;
        while (line[i] != '\0' && argc < 8) {
            while (line[i] == ' ' || line[i] == '\t') ++i;
            if (line[i] == '\0') break;
            argv[argc++] = &line[i];
            while (line[i] != '\0' && line[i] != ' ' && line[i] != '\t') ++i;
            if (line[i] != '\0') line[i++] = '\0';
        }
        if (argc == 0) continue;

        if (cstr_eq_ci(argv[0], "exit") || cstr_eq_ci(argv[0], "quit")) {
            return;
        } else if (cstr_eq_ci(argv[0], "list") && argc >= 2 && cstr_eq_ci(argv[1], "disk")) {
            const size_t n = trist::storage::device_count();
            for (size_t d = 0; d < n; ++d) {
                const auto* dev = trist::storage::get_device_by_index(d);
                if (!dev) continue;
                console_write((dev == sel) ? "* Disk " : "  Disk ");
                console_write_dec(d);
                console_write("  "); console_write(dev->info().name);
                console_write("  "); console_write_dec(dev->info().total_bytes() / (1024 * 1024));
                console_write(" MiB ("); console_write_dec(dev->info().block_count);
                console_write_line(" sectors)");
            }
        } else if (cstr_eq_ci(argv[0], "select") && argc >= 3 && cstr_eq_ci(argv[1], "disk")) {
            bool ok = false;
            const uint32_t idx = parse_u32(argv[2], &ok);
            auto* d = ok ? trist::storage::get_device_by_index(idx) : nullptr;
            if (!d) {
                console_write_line("Invalid disk index.");
            } else {
                sel = d;
                sel_idx = idx;
                console_write("Disk "); console_write_dec(sel_idx);
                console_write(" ("); console_write(sel->info().name);
                console_write_line(") is now the selected disk.");
            }
        } else if (!sel) {
            console_write_line("No disk selected.");
        } else if (cstr_eq_ci(argv[0], "list") && argc >= 2 && cstr_eq_ci(argv[1], "part")) {
            MbrSector mbr{};
            const Status st = read_mbr(sel, &mbr);
            if (st == Status::NoMbr) {
                console_write_line("No MBR signature found on disk (raw/unpartitioned).");
            } else if (st != Status::Ok) {
                console_write("Read error: "); console_write_line(status_to_string(st));
            } else if (is_gpt_protective_mbr(mbr)) {
                GptPartitionInfo gpt[16]{};
                size_t cnt = 0;
                if (read_gpt_partitions(sel, gpt, 16, &cnt) == Status::Ok) {
                    console_write_line("GPT Partition Table:");
                    for (size_t p = 0; p < cnt; ++p) {
                        console_write("  Part "); console_write_dec(gpt[p].index);
                        console_write("  LBA "); console_write_dec(gpt[p].first_lba);
                        console_write(".."); console_write_dec(gpt[p].last_lba);
                        console_write("  "); console_write_line(gpt[p].name);
                    }
                }
            } else {
                console_write_line("MBR Partitions:");
                for (size_t p = 0; p < kMaxMbrPartitions; ++p) {
                    const auto& e = mbr.entries[p];
                    if (e.type == kTypeEmpty && e.sector_count == 0) continue;
                    console_write("  Partition "); console_write_dec(p + 1);
                    console_write(e.boot_indicator == 0x80 ? " [ACTIVE] " : "          ");
                    console_write(type_name(e.type));
                    console_write("  start="); console_write_dec(e.start_lba);
                    console_write("  size="); console_write_dec((static_cast<uint64_t>(e.sector_count) * 512ULL) / (1024 * 1024));
                    console_write_line(" MiB");
                }
            }
        } else if (cstr_eq_ci(argv[0], "clean")) {
            const Status st = init_blank_mbr(sel, true);
            console_write("Clean MBR -> "); console_write_line(status_to_string(st));
        } else if (cstr_eq_ci(argv[0], "create") && argc >= 3 && cstr_eq_ci(argv[1], "part")) {
            uint64_t start_lba = 0, max_sec = 0;
            Status fst = find_free_span(sel, kDefaultBootReserveSectors, &start_lba, &max_sec);
            if (fst != Status::Ok) {
                console_write("No free space: "); console_write_line(status_to_string(fst));
                continue;
            }
            uint64_t req_sec = max_sec;
            if (!cstr_eq_ci(argv[2], "max")) {
                bool ok = false;
                const uint32_t mb = parse_u32(argv[2], &ok);
                if (!ok || mb == 0) { console_write_line("Invalid size in MiB."); continue; }
                req_sec = static_cast<uint64_t>(mb) * 2048ULL;
                if (req_sec > max_sec) req_sec = max_sec;
            }
            const uint8_t ptype = (argc >= 4) ? parse_hex_byte(argv[3], kTypeNtfsTristFs) : kTypeNtfsTristFs;
            MbrSector mbr{};
            (void)read_mbr(sel, &mbr);
            uint8_t free_slot = 0xFF;
            for (uint8_t s = 0; s < kMaxMbrPartitions; ++s) {
                if (mbr.entries[s].type == kTypeEmpty && mbr.entries[s].sector_count == 0) {
                    free_slot = s;
                    break;
                }
            }
            if (free_slot == 0xFF) { console_write_line("All 4 MBR slots occupied."); continue; }
            const Status cst = create_mbr_partition(sel, free_slot, ptype, start_lba, req_sec, free_slot == 0);
            console_write("Create partition "); console_write_dec(free_slot + 1);
            console_write(" -> "); console_write_line(status_to_string(cst));
        } else if (cstr_eq_ci(argv[0], "delete") && argc >= 3 && cstr_eq_ci(argv[1], "part")) {
            bool ok = false;
            const uint32_t pnum = parse_u32(argv[2], &ok);
            if (!ok || pnum < 1 || pnum > 4) { console_write_line("Partition must be 1..4."); continue; }
            console_write("Delete -> "); console_write_line(status_to_string(delete_mbr_partition(sel, static_cast<uint8_t>(pnum - 1))));
        } else if (cstr_eq_ci(argv[0], "active") && argc >= 2) {
            bool ok = false;
            const uint32_t pnum = parse_u32(argv[1], &ok);
            if (!ok || pnum < 1 || pnum > 4) { console_write_line("Partition must be 1..4."); continue; }
            console_write("Set active -> "); console_write_line(status_to_string(set_active_partition(sel, static_cast<uint8_t>(pnum - 1))));
        } else if (cstr_eq_ci(argv[0], "format") && argc >= 2) {
            bool ok = false;
            const uint32_t pnum = parse_u32(argv[1], &ok);
            if (!ok || pnum < 1 || pnum > 4) { console_write_line("Partition must be 1..4."); continue; }
            console_write("Format TristFS -> "); console_write_line(status_to_string(format_mbr_partition_tristfs(sel, static_cast<uint8_t>(pnum - 1))));
        } else if (cstr_eq_ci(argv[0], "format-gpt") && argc >= 2) {
            bool ok = false;
            const uint32_t pnum = parse_u32(argv[1], &ok);
            if (!ok || pnum == 0) { console_write_line("GPT partition must be >= 1."); continue; }
            console_write("Format GPT TristFS -> "); console_write_line(status_to_string(format_gpt_partition_tristfs(sel, pnum)));
        } else if (cstr_eq_ci(argv[0], "autopart")) {
            const bool want_gpt = (argc >= 2 && cstr_eq_ci(argv[1], "gpt"));
            const Status ast = want_gpt
                                   ? create_gpt_tristfs_drive(sel, 64)
                                   : create_partition_and_format_tristfs(sel, 0, 0, true, true);
            console_write(want_gpt ? "GPT + TristFS -> " : "MBR + TristFS -> ");
            console_write_line(status_to_string(ast));
        } else if (cstr_eq_ci(argv[0], "format-drive")) {
            const bool raw = (argc >= 2 && cstr_eq_ci(argv[1], "raw"));
            const Status fst = raw
                                   ? format_drive_raw_tristfs(sel)
                                   : create_partition_and_format_tristfs(sel, 0, 0, true, true);
            console_write("Format Drive TristFS -> ");
            console_write_line(status_to_string(fst));
        } else {
            console_write_line("Unknown DiskPart command.");
        }
    }
}

} // namespace trist::partitions
