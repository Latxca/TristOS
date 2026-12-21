// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "pe_loader.hpp"
#include "arch/x86_64/idt.hpp"
#include "kernel.hpp"
#include "pcb.hpp"
#include "pmm.hpp"
#include "vm.hpp"

namespace trist::pe {
namespace {

inline constexpr size_t kMaxPeBytes = 256u * 1024u;
inline constexpr uint64_t kDefaultPeBase = 0x0000000000400000ULL;
inline constexpr uint64_t kWin32StubVa   = 0x0000000000600000ULL;
inline constexpr uint64_t kPeStackTop    = 0x00007FFFFFFFE000ULL;
inline constexpr size_t kPeStackPages    = 4;

struct __attribute__((packed)) ImageDosHeader {
    uint16_t e_magic;
    uint8_t pad[58];
    uint32_t e_lfanew;
};

struct __attribute__((packed)) ImageFileHeader {
    uint16_t Machine;
    uint16_t NumberOfSections;
    uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable;
    uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader;
    uint16_t Characteristics;
};

struct __attribute__((packed)) ImageDataDirectory {
    uint32_t VirtualAddress;
    uint32_t Size;
};

struct __attribute__((packed)) ImageOptionalHeader64 {
    uint16_t Magic;
    uint8_t MajorLinkerVersion;
    uint8_t MinorLinkerVersion;
    uint32_t SizeOfCode;
    uint32_t SizeOfInitializedData;
    uint32_t SizeOfUninitializedData;
    uint32_t AddressOfEntryPoint;
    uint32_t BaseOfCode;
    uint64_t ImageBase;
    uint32_t SectionAlignment;
    uint32_t FileAlignment;
    uint16_t MajorOperatingSystemVersion;
    uint16_t MinorOperatingSystemVersion;
    uint16_t MajorImageVersion;
    uint16_t MinorImageVersion;
    uint16_t MajorSubsystemVersion;
    uint16_t MinorSubsystemVersion;
    uint32_t Win32VersionValue;
    uint32_t SizeOfImage;
    uint32_t SizeOfHeaders;
    uint32_t CheckSum;
    uint16_t Subsystem;
    uint16_t DllCharacteristics;
    uint64_t SizeOfStackReserve;
    uint64_t SizeOfStackCommit;
    uint64_t SizeOfHeapReserve;
    uint64_t SizeOfHeapCommit;
    uint32_t LoaderFlags;
    uint32_t NumberOfRvaAndSizes;
    ImageDataDirectory DataDirectory[16];
};

struct __attribute__((packed)) ImageSectionHeader {
    char Name[8];
    uint32_t VirtualSize;
    uint32_t VirtualAddress;
    uint32_t SizeOfRawData;
    uint32_t PointerToRawData;
    uint32_t PointerToRelocations;
    uint32_t PointerToLinenumbers;
    uint16_t NumberOfRelocations;
    uint16_t NumberOfLinenumbers;
    uint32_t Characteristics;
};

struct __attribute__((packed)) ImageImportDescriptor {
    uint32_t OriginalFirstThunk;
    uint32_t TimeDateStamp;
    uint32_t ForwarderChain;
    uint32_t Name;
    uint32_t FirstThunk;
};

uint8_t g_pe_staging[kMaxPeBytes]{};

void zero_mem(void* dst, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) d[i] = 0;
}

void copy_mem(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (to_lower(a[i]) != to_lower(b[i])) return false;
        ++i;
    }
    return a[i] == b[i];
}

// Machine-code Win32 ABI (rcx,rdx,r8,r9) -> TristOS int 0x80 stubs placed in one 4 KiB page
enum WinStubId : size_t {
    kStubExitProcess = 0,
    kStubGetStdHandle,
    kStubWriteConsole,
    kStubSleep,
    kStubGetTickCount,
    kStubVirtualAlloc,
    kStubCreateFileA,
    kStubCloseHandle,
    kStubPuts,
    kStubTristGetUserAge,
    kStubTristGetCompliance,
    kStubDefaultZero,
    kStubCount
};

constexpr size_t kStubStride = 64u;

void populate_win32_stub_page(uint8_t* page) {
    zero_mem(page, trist::vm::kPageSize);

    // 0: ExitProcess(ecx) -> sys_exit(ecx)
    {
        static constexpr uint8_t s[] = {0x89, 0xCF, 0xB8, 0x02, 0x00, 0x00, 0x00, 0xCD, 0x80, 0xC3};
        copy_mem(page + kStubExitProcess * kStubStride, s, sizeof(s));
    }
    // 1: GetStdHandle(ecx) -> rax = 1
    {
        static constexpr uint8_t s[] = {0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3};
        copy_mem(page + kStubGetStdHandle * kStubStride, s, sizeof(s));
    }
    // 2: WriteConsoleA / WriteFile(rcx=handle, rdx=buf, r8=len, r9=lpWritten)
    {
        static constexpr uint8_t s[] = {
            0x48, 0x89, 0xD7,             // mov rdi, rdx
            0x4C, 0x89, 0xC6,             // mov rsi, r8
            0xB8, 0x01, 0x00, 0x00, 0x00, // mov eax, 1 (sys_write)
            0xCD, 0x80,                   // int 0x80
            0x4D, 0x85, 0xC9,             // test r9, r9
            0x74, 0x03,                   // jz +3
            0x41, 0x89, 0x01,             // mov dword [r9], eax
            0xB8, 0x01, 0x00, 0x00, 0x00, // mov eax, TRUE
            0xC3
        };
        copy_mem(page + kStubWriteConsole * kStubStride, s, sizeof(s));
    }
    // 3: Sleep(ecx ms) -> sys_sleep_ms
    {
        static constexpr uint8_t s[] = {0x89, 0xCF, 0xB8, 0x0B, 0x00, 0x00, 0x00, 0xCD, 0x80, 0xC3};
        copy_mem(page + kStubSleep * kStubStride, s, sizeof(s));
    }
    // 4: GetTickCount / GetTickCount64 -> sys_get_uptime_ms
    {
        static constexpr uint8_t s[] = {0xB8, 0x04, 0x00, 0x00, 0x00, 0xCD, 0x80, 0xC3};
        copy_mem(page + kStubGetTickCount * kStubStride, s, sizeof(s));
    }
    // 5: VirtualAlloc(rcx=addr, rdx=bytes) -> sys_alloc_pages
    {
        static constexpr uint8_t s[] = {
            0x48, 0x89, 0xCF,                         // mov rdi, rcx
            0x48, 0x8D, 0xB2, 0xFF, 0x0F, 0x00, 0x00, // lea rsi, [rdx+4095]
            0x48, 0xC1, 0xEE, 0x0C,                   // shr rsi, 12
            0xB8, 0x15, 0x00, 0x00, 0x00,             // mov eax, 21 (sys_alloc_pages)
            0xCD, 0x80,                               // int 0x80
            0xC3
        };
        copy_mem(page + kStubVirtualAlloc * kStubStride, s, sizeof(s));
    }
    // 6: CreateFileA(rcx=path) -> sys_open(path, Read|Write|Create)
    {
        static constexpr uint8_t s[] = {
            0x48, 0x89, 0xCF,
            0xBE, 0x07, 0x00, 0x00, 0x00,
            0xB8, 0x05, 0x00, 0x00, 0x00,
            0xCD, 0x80,
            0xC3
        };
        copy_mem(page + kStubCreateFileA * kStubStride, s, sizeof(s));
    }
    // 7: CloseHandle(ecx=fd) -> sys_close(fd)
    {
        static constexpr uint8_t s[] = {0x89, 0xCF, 0xB8, 0x07, 0x00, 0x00, 0x00, 0xCD, 0x80, 0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3};
        copy_mem(page + kStubCloseHandle * kStubStride, s, sizeof(s));
    }
    // 8: puts / MessageBox-text helper (rcx=str)
    {
        static constexpr uint8_t s[] = {
            0x48, 0x89, 0xCF,             // mov rdi, rcx
            0x48, 0x31, 0xF6,             // xor rsi, rsi
            0x80, 0x3C, 0x37, 0x00,       // cmp byte [rdi+rsi], 0
            0x74, 0x05,                   // je +5
            0x48, 0xFF, 0xC6,             // inc rsi
            0xEB, 0xF5,                   // jmp -11
            0xB8, 0x01, 0x00, 0x00, 0x00, // mov eax, 1
            0xCD, 0x80,                   // int 0x80
            0x31, 0xC0,                   // xor eax, eax
            0xC3
        };
        copy_mem(page + kStubPuts * kStubStride, s, sizeof(s));
    }
    // 9: TristGetUserAge(rcx=UserAgeInfo* out) -> sys_get_user_age (23)
    {
        static constexpr uint8_t s[] = {0x48, 0x89, 0xCF, 0xB8, 0x17, 0x00, 0x00, 0x00, 0xCD, 0x80, 0xC3};
        copy_mem(page + kStubTristGetUserAge * kStubStride, s, sizeof(s));
    }
    // 10: TristGetComplianceStatus(rcx=FederalComplianceStatus* out) -> sys_get_compliance_status (24)
    {
        static constexpr uint8_t s[] = {0x48, 0x89, 0xCF, 0xB8, 0x18, 0x00, 0x00, 0x00, 0xCD, 0x80, 0xC3};
        copy_mem(page + kStubTristGetCompliance * kStubStride, s, sizeof(s));
    }
    // 11: Default no-op stub returning 0
    {
        static constexpr uint8_t s[] = {0x31, 0xC0, 0xC3};
        copy_mem(page + kStubDefaultZero * kStubStride, s, sizeof(s));
    }
}

uint64_t resolve_win32_stub_va(const char* func_name) {
    WinStubId id = kStubDefaultZero;
    if (eq_ci(func_name, "ExitProcess")) id = kStubExitProcess;
    else if (eq_ci(func_name, "GetStdHandle")) id = kStubGetStdHandle;
    else if (eq_ci(func_name, "WriteConsoleA") || eq_ci(func_name, "WriteFile")) id = kStubWriteConsole;
    else if (eq_ci(func_name, "Sleep")) id = kStubSleep;
    else if (eq_ci(func_name, "GetTickCount") || eq_ci(func_name, "GetTickCount64")) id = kStubGetTickCount;
    else if (eq_ci(func_name, "VirtualAlloc")) id = kStubVirtualAlloc;
    else if (eq_ci(func_name, "CreateFileA")) id = kStubCreateFileA;
    else if (eq_ci(func_name, "CloseHandle")) id = kStubCloseHandle;
    else if (eq_ci(func_name, "puts")) id = kStubPuts;
    else if (eq_ci(func_name, "TristGetUserAge") || eq_ci(func_name, "GetUserAgeInfo") || eq_ci(func_name, "GetUserAgeBracket")) id = kStubTristGetUserAge;
    else if (eq_ci(func_name, "TristGetComplianceStatus")) id = kStubTristGetCompliance;
    return kWin32StubVa + static_cast<uint64_t>(id) * kStubStride;
}

bool read_guest_va(uint64_t cr3, uint64_t va, void* out_buf, size_t len) {
    auto* dst = static_cast<uint8_t*>(out_buf);
    for (size_t i = 0; i < len; ++i) {
        uint64_t phys = 0;
        if (!trist::vm::translate(cr3, va + i, &phys)) return false;
        dst[i] = *reinterpret_cast<const uint8_t*>(trist::vm::phys_to_virt(phys));
    }
    return true;
}

bool write_guest_va(uint64_t cr3, uint64_t va, const void* in_buf, size_t len) {
    const auto* src = static_cast<const uint8_t*>(in_buf);
    for (size_t i = 0; i < len; ++i) {
        uint64_t phys = 0;
        if (!trist::vm::translate(cr3, va + i, &phys)) return false;
        *reinterpret_cast<uint8_t*>(trist::vm::phys_to_virt(phys)) = src[i];
    }
    return true;
}

bool read_guest_cstr(uint64_t cr3, uint64_t va, char* out, size_t cap) {
    if (!out || cap == 0) return false;
    size_t i = 0;
    for (; i + 1 < cap; ++i) {
        uint8_t ch = 0;
        if (!read_guest_va(cr3, va + i, &ch, 1)) break;
        out[i] = static_cast<char>(ch);
        if (ch == 0) return true;
    }
    out[i] = '\0';
    return i > 0;
}

Status load_raw_file(trist::fs::Volume* vol, const char* path, size_t* out_size) {
    if (!vol || !vol->mounted || !path || !out_size) return Status::InvalidArg;
    const trist::fs::FileRecord* rec = trist::fs::find_path(vol, path);
    if (!rec) return Status::NotFound;
    if (rec->size_bytes == 0 || rec->size_bytes > kMaxPeBytes) return Status::TooLarge;

    size_t rd = 0;
    const auto fst = trist::fs::read_file_bytes(vol, path, 0, static_cast<size_t>(rec->size_bytes), g_pe_staging, &rd);
    if (fst == trist::fs::Status::KeyLocked) return Status::KeyLocked;
    if (fst != trist::fs::Status::Ok || rd != rec->size_bytes) return Status::BadPeHeader;
    *out_size = rd;
    return Status::Ok;
}

Status parse_pe_headers(const uint8_t* raw,
                        size_t size,
                        const ImageFileHeader** out_fh,
                        const ImageOptionalHeader64** out_oh,
                        const ImageSectionHeader** out_secs) {
    if (!raw || size < sizeof(ImageDosHeader)) return Status::BadDosHeader;
    const auto* dos = reinterpret_cast<const ImageDosHeader*>(raw);
    if (dos->e_magic != kDosMagic) return Status::BadDosHeader;
    if (dos->e_lfanew < sizeof(ImageDosHeader) ||
        dos->e_lfanew + 4 + sizeof(ImageFileHeader) > size) {
        return Status::BadPeHeader;
    }
    const uint32_t pe_sig = *reinterpret_cast<const uint32_t*>(raw + dos->e_lfanew);
    if (pe_sig != kNtMagic) return Status::BadPeHeader;

    const auto* fh = reinterpret_cast<const ImageFileHeader*>(raw + dos->e_lfanew + 4);
    if (fh->Machine != kMachineAmd64) return Status::UnsupportedMachine;
    if (fh->SizeOfOptionalHeader < sizeof(ImageOptionalHeader64) - sizeof(ImageDataDirectory) * 16u ||
        dos->e_lfanew + 4 + sizeof(ImageFileHeader) + fh->SizeOfOptionalHeader > size) {
        return Status::BadPeHeader;
    }
    const auto* oh = reinterpret_cast<const ImageOptionalHeader64*>(
        raw + dos->e_lfanew + 4 + sizeof(ImageFileHeader));
    if (oh->Magic != kOptMagicPe64) return Status::UnsupportedMachine;

    const size_t sec_off = dos->e_lfanew + 4 + sizeof(ImageFileHeader) + fh->SizeOfOptionalHeader;
    if (sec_off + static_cast<size_t>(fh->NumberOfSections) * sizeof(ImageSectionHeader) > size) {
        return Status::BadPeHeader;
    }
    *out_fh = fh;
    *out_oh = oh;
    *out_secs = reinterpret_cast<const ImageSectionHeader*>(raw + sec_off);
    return Status::Ok;
}

} // namespace

bool is_pe_buffer(const uint8_t* data, size_t size) {
    if (!data || size < 64) return false;
    const auto* dos = reinterpret_cast<const ImageDosHeader*>(data);
    if (dos->e_magic != kDosMagic) return false;
    if (dos->e_lfanew + 4 > size) return false;
    return *reinterpret_cast<const uint32_t*>(data + dos->e_lfanew) == kNtMagic;
}

Status inspect_file(trist::fs::Volume* vol, const char* path, PeImageInfo* out_info) {
    if (!out_info) return Status::InvalidArg;
    *out_info = PeImageInfo{};

    size_t sz = 0;
    const Status lst = load_raw_file(vol, path, &sz);
    if (lst != Status::Ok) return lst;

    const ImageFileHeader* fh = nullptr;
    const ImageOptionalHeader64* oh = nullptr;
    const ImageSectionHeader* secs = nullptr;
    const Status pst = parse_pe_headers(g_pe_staging, sz, &fh, &oh, &secs);
    if (pst != Status::Ok) return pst;

    out_info->valid = true;
    out_info->machine = fh->Machine;
    out_info->section_count = fh->NumberOfSections;
    out_info->image_base = oh->ImageBase;
    out_info->size_of_image = oh->SizeOfImage;
    out_info->entry_rva = oh->AddressOfEntryPoint;
    out_info->subsystem = oh->Subsystem;
    if (oh->NumberOfRvaAndSizes > 1) out_info->import_dir_rva = oh->DataDirectory[1].VirtualAddress;
    if (oh->NumberOfRvaAndSizes > 5) out_info->reloc_dir_rva = oh->DataDirectory[5].VirtualAddress;
    (void)secs;
    return Status::Ok;
}

Status execute_pe64(trist::fs::Volume* vol,
                    const char* path,
                    void* proc_table_ptr,
                    uint32_t uid,
                    uint32_t gid,
                    int32_t* out_exit_code) {
    if (!vol || !path || !trist::vm::is_initialized()) return Status::InvalidArg;

    size_t raw_size = 0;
    const Status lst = load_raw_file(vol, path, &raw_size);
    if (lst != Status::Ok) return lst;

    const ImageFileHeader* fh = nullptr;
    const ImageOptionalHeader64* oh = nullptr;
    const ImageSectionHeader* secs = nullptr;
    const Status pst = parse_pe_headers(g_pe_staging, raw_size, &fh, &oh, &secs);
    if (pst != Status::Ok) return pst;

    if (oh->SizeOfImage == 0 || oh->SizeOfImage > 2u * 1024u * 1024u || oh->AddressOfEntryPoint >= oh->SizeOfImage) {
        return Status::TooLarge;
    }

    uint64_t cr3_phys = 0;
    if (trist::vm::create_address_space(&cr3_phys) != trist::vm::Status::Ok || cr3_phys == 0) {
        return Status::MapFailed;
    }

    const uint64_t load_base = kDefaultPeBase;
    const size_t img_pages = (oh->SizeOfImage + trist::vm::kPageSize - 1u) / trist::vm::kPageSize;
    bool ok = true;

    for (size_t p = 0; p < img_pages; ++p) {
        const uint64_t phys = trist::pmm::alloc_frame();
        if (phys == 0) { ok = false; break; }
        zero_mem(trist::vm::phys_to_virt(phys), trist::vm::kPageSize);
        const auto flags = trist::proc::MapFlags::Read |
                           trist::proc::MapFlags::Write |
                           trist::proc::MapFlags::Execute |
                           trist::proc::MapFlags::UserAccessible;
        if (trist::vm::map_page(cr3_phys, load_base + p * trist::vm::kPageSize, phys, flags) != trist::vm::Status::Ok) {
            trist::pmm::free_frame(phys);
            ok = false;
            break;
        }
    }

    // Map Win32 ABI Shim Page at kWin32StubVa
    if (ok) {
        const uint64_t stub_phys = trist::pmm::alloc_frame();
        if (stub_phys == 0) {
            ok = false;
        } else {
            populate_win32_stub_page(static_cast<uint8_t*>(trist::vm::phys_to_virt(stub_phys)));
            const auto flags = trist::proc::MapFlags::Read |
                               trist::proc::MapFlags::Execute |
                               trist::proc::MapFlags::UserAccessible;
            if (trist::vm::map_page(cr3_phys, kWin32StubVa, stub_phys, flags) != trist::vm::Status::Ok) {
                trist::pmm::free_frame(stub_phys);
                ok = false;
            }
        }
    }

    // Map 16 KiB User Stack
    const uint64_t stack_base = kPeStackTop - kPeStackPages * trist::vm::kPageSize;
    if (ok) {
        for (size_t s = 0; s < kPeStackPages; ++s) {
            const uint64_t phys = trist::pmm::alloc_frame();
            if (phys == 0) { ok = false; break; }
            zero_mem(trist::vm::phys_to_virt(phys), trist::vm::kPageSize);
            const auto sflags = trist::proc::MapFlags::Read |
                                trist::proc::MapFlags::Write |
                                trist::proc::MapFlags::UserAccessible;
            if (trist::vm::map_page(cr3_phys, stack_base + s * trist::vm::kPageSize, phys, sflags) != trist::vm::Status::Ok) {
                trist::pmm::free_frame(phys);
                ok = false;
                break;
            }
        }
    }

    if (ok) {
        const size_t hdr_copy = (oh->SizeOfHeaders < raw_size) ? oh->SizeOfHeaders : raw_size;
        (void)write_guest_va(cr3_phys, load_base, g_pe_staging, hdr_copy);
        for (uint16_t s = 0; s < fh->NumberOfSections; ++s) {
            if (secs[s].SizeOfRawData == 0 || secs[s].PointerToRawData >= raw_size) continue;
            const size_t avail = raw_size - secs[s].PointerToRawData;
            const size_t to_copy = (secs[s].SizeOfRawData < avail) ? secs[s].SizeOfRawData : avail;
            if (secs[s].VirtualAddress + to_copy <= oh->SizeOfImage) {
                (void)write_guest_va(cr3_phys, load_base + secs[s].VirtualAddress, g_pe_staging + secs[s].PointerToRawData, to_copy);
            }
        }

        // Apply Base Relocations if loaded at different ImageBase
        const int64_t delta = static_cast<int64_t>(load_base) - static_cast<int64_t>(oh->ImageBase);
        if (delta != 0 && oh->NumberOfRvaAndSizes > 5 && oh->DataDirectory[5].VirtualAddress != 0 && oh->DataDirectory[5].Size >= 8) {
            uint32_t rva = oh->DataDirectory[5].VirtualAddress;
            const uint32_t end = rva + oh->DataDirectory[5].Size;
            while (rva + 8 <= end && rva + 8 <= oh->SizeOfImage) {
                uint32_t blk_hdr[2]{};
                if (!read_guest_va(cr3_phys, load_base + rva, blk_hdr, sizeof(blk_hdr))) break;
                if (blk_hdr[1] < 8) break;
                const uint32_t entries = (blk_hdr[1] - 8u) / 2u;
                for (uint32_t e = 0; e < entries; ++e) {
                    uint16_t item = 0;
                    if (!read_guest_va(cr3_phys, load_base + rva + 8u + e * 2u, &item, sizeof(item))) break;
                    const uint16_t type = item >> 12;
                    const uint32_t target_rva = blk_hdr[0] + (item & 0x0FFFu);
                    if (type == 10u && target_rva + 8u <= oh->SizeOfImage) { // IMAGE_REL_BASED_DIR64
                        uint64_t v = 0;
                        if (read_guest_va(cr3_phys, load_base + target_rva, &v, sizeof(v))) {
                            v = static_cast<uint64_t>(static_cast<int64_t>(v) + delta);
                            (void)write_guest_va(cr3_phys, load_base + target_rva, &v, sizeof(v));
                        }
                    }
                }
                rva += blk_hdr[1];
            }
        }

        // Resolve IAT (IMAGE_DIRECTORY_ENTRY_IMPORT) against Win32 Shim Thunks
        if (oh->NumberOfRvaAndSizes > 1 && oh->DataDirectory[1].VirtualAddress != 0) {
            uint32_t desc_rva = oh->DataDirectory[1].VirtualAddress;
            for (size_t di = 0; di < 32 && desc_rva + sizeof(ImageImportDescriptor) <= oh->SizeOfImage; ++di) {
                ImageImportDescriptor desc{};
                if (!read_guest_va(cr3_phys, load_base + desc_rva, &desc, sizeof(desc))) break;
                if (desc.Name == 0 && desc.FirstThunk == 0) break;

                uint32_t lookup_rva = (desc.OriginalFirstThunk != 0) ? desc.OriginalFirstThunk : desc.FirstThunk;
                uint32_t iat_rva = desc.FirstThunk;
                for (size_t ti = 0; ti < 128 && lookup_rva + 8 <= oh->SizeOfImage && iat_rva + 8 <= oh->SizeOfImage; ++ti) {
                    uint64_t thunk = 0;
                    if (!read_guest_va(cr3_phys, load_base + lookup_rva, &thunk, sizeof(thunk)) || thunk == 0) break;
                    uint64_t stub_va = kWin32StubVa + kStubDefaultZero * kStubStride;
                    if ((thunk & (1ULL << 63)) == 0 && thunk + 2 < oh->SizeOfImage) {
                        char fname[64]{};
                        if (read_guest_cstr(cr3_phys, load_base + thunk + 2u, fname, sizeof(fname))) {
                            stub_va = resolve_win32_stub_va(fname);
                        }
                    }
                    (void)write_guest_va(cr3_phys, load_base + iat_rva, &stub_va, sizeof(stub_va));
                    lookup_rva += 8;
                    iat_rva += 8;
                }
                desc_rva += sizeof(ImageImportDescriptor);
            }
        }
    }

    int32_t code = -1;
    if (ok) {
        auto* pt = static_cast<trist::proc::ProcessTable*>(proc_table_ptr);
        trist::proc::Pcb* pcb = nullptr;
        if (pt != nullptr) {
            pcb = pt->create_from_image(
                1, uid, gid, path, trist::proc::Privilege::User, false,
                load_base + oh->AddressOfEntryPoint, load_base, oh->SizeOfImage,
                kPeStackTop, kPeStackPages * trist::vm::kPageSize, cr3_phys);
            if (pcb != nullptr) {
                pcb->state = trist::proc::State::Running;
                pt->set_current(pcb);
            }
        }

        // Reserve top stack qword for return if main/CRT executes 'ret'
        code = trist::arch::x86_64::run_user_image_sync(
            load_base + oh->AddressOfEntryPoint, kPeStackTop, cr3_phys);
        if (pt != nullptr && pcb != nullptr) {
            pt->terminate(pcb->pid, code);
        }
    }

    (void)trist::vm::unmap_range(cr3_phys, load_base, img_pages * trist::vm::kPageSize, true);
    (void)trist::vm::unmap_page(cr3_phys, kWin32StubVa, true);
    (void)trist::vm::unmap_range(cr3_phys, stack_base, kPeStackPages * trist::vm::kPageSize, true);
    (void)trist::vm::destroy_address_space(cr3_phys);

    if (out_exit_code) *out_exit_code = code;
    return ok ? Status::Ok : Status::MapFailed;
}

const char* status_to_string(Status status) {
    switch (status) {
        case Status::Ok:                 return "Ok";
        case Status::InvalidArg:         return "InvalidArg";
        case Status::NotFound:           return "NotFound";
        case Status::KeyLocked:          return "KeyLocked";
        case Status::BadDosHeader:       return "BadDosHeader";
        case Status::BadPeHeader:        return "BadPeHeader";
        case Status::UnsupportedMachine: return "UnsupportedMachine";
        case Status::TooLarge:           return "TooLarge";
        case Status::MapFailed:          return "MapFailed";
        case Status::Faulted:            return "Faulted";
        default:                         return "Unknown";
    }
}

} // namespace trist::pe
