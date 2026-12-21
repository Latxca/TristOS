// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "boot_logo.hpp"
#include "boot_logo_data.hpp"
#include "uefi_boot.hpp"
#include <stddef.h>

namespace trist::bootlogo {
namespace {

struct AcpiRsdp {
    char signature[8]; // "RSD PTR "
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt_addr;
    uint32_t length;
    uint64_t xsdt_addr;
    uint8_t ext_checksum;
    uint8_t reserved[3];
} __attribute__((packed));

struct AcpiSdtHeader {
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

struct AcpiBgrt {
    AcpiSdtHeader header;
    uint16_t version;
    uint8_t status;
    uint8_t image_type; // 0 = BMP
    uint64_t image_address;
    uint32_t image_offset_x;
    uint32_t image_offset_y;
} __attribute__((packed));

struct BmpFileHeader {
    uint16_t type; // "BM" = 0x4D42
    uint32_t size;
    uint16_t res1;
    uint16_t res2;
    uint32_t off_bits;
} __attribute__((packed));

struct BmpInfoHeader {
    uint32_t size;
    int32_t width;
    int32_t height;
    uint16_t planes;
    uint16_t bit_count;
    uint32_t compression;
} __attribute__((packed));

BgrtStatus g_status{};
trist::uefi::FramebufferInfo g_fb{};
uint32_t g_spin_step = 0;

volatile uint16_t* const g_vga = reinterpret_cast<volatile uint16_t*>(0xB8000);

bool match4(const char* a, const char* b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

bool match8(const char* a, const char* b) {
    for (int i = 0; i < 8; ++i) if (a[i] != b[i]) return false;
    return true;
}

bool checksum_ok(const uint8_t* ptr, size_t len) {
    uint8_t sum = 0;
    for (size_t i = 0; i < len; ++i) sum = static_cast<uint8_t>(sum + ptr[i]);
    return sum == 0;
}

const AcpiRsdp* find_rsdp(uint64_t hint_addr) {
    if (hint_addr != 0) {
        const auto* r = reinterpret_cast<const AcpiRsdp*>(hint_addr);
        if (match8(r->signature, "RSD PTR ") && checksum_ok(reinterpret_cast<const uint8_t*>(r), 20)) {
            return r;
        }
    }

    // EBDA segment pointer at 0x040E
    const uint16_t ebda_seg = *reinterpret_cast<const volatile uint16_t*>(0x040E);
    const uintptr_t ebda = static_cast<uintptr_t>(ebda_seg) << 4;
    if (ebda >= 0x80000 && ebda < 0xA0000) {
        for (uintptr_t p = ebda; p + 20 <= ebda + 1024; p += 16) {
            const auto* r = reinterpret_cast<const AcpiRsdp*>(p);
            if (match8(r->signature, "RSD PTR ") && checksum_ok(reinterpret_cast<const uint8_t*>(r), 20)) {
                return r;
            }
        }
    }

    // Standard BIOS ROM area 0xE0000..0xFFFFF
    for (uintptr_t p = 0xE0000; p < 0x100000; p += 16) {
        const auto* r = reinterpret_cast<const AcpiRsdp*>(p);
        if (match8(r->signature, "RSD PTR ") && checksum_ok(reinterpret_cast<const uint8_t*>(r), 20)) {
            return r;
        }
    }
    return nullptr;
}

const AcpiBgrt* find_bgrt(const AcpiRsdp* rsdp) {
    if (!rsdp) return nullptr;
    if (rsdp->revision >= 2 && rsdp->xsdt_addr != 0) {
        const auto* xsdt = reinterpret_cast<const AcpiSdtHeader*>(rsdp->xsdt_addr);
        if (match4(xsdt->signature, "XSDT") && xsdt->length >= sizeof(AcpiSdtHeader)) {
            const size_t entries = (xsdt->length - sizeof(AcpiSdtHeader)) / 8;
            const auto* ptrs = reinterpret_cast<const uint64_t*>(rsdp->xsdt_addr + sizeof(AcpiSdtHeader));
            for (size_t i = 0; i < entries; ++i) {
                if (ptrs[i] == 0) continue;
                const auto* sdt = reinterpret_cast<const AcpiSdtHeader*>(ptrs[i]);
                if (match4(sdt->signature, "BGRT") && sdt->length >= sizeof(AcpiBgrt)) {
                    return reinterpret_cast<const AcpiBgrt*>(sdt);
                }
            }
        }
    }
    if (rsdp->rsdt_addr != 0) {
        const auto* rsdt = reinterpret_cast<const AcpiSdtHeader*>(static_cast<uintptr_t>(rsdp->rsdt_addr));
        if (match4(rsdt->signature, "RSDT") && rsdt->length >= sizeof(AcpiSdtHeader)) {
            const size_t entries = (rsdt->length - sizeof(AcpiSdtHeader)) / 4;
            const auto* ptrs = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(rsdp->rsdt_addr) + sizeof(AcpiSdtHeader));
            for (size_t i = 0; i < entries; ++i) {
                if (ptrs[i] == 0) continue;
                const auto* sdt = reinterpret_cast<const AcpiSdtHeader*>(static_cast<uintptr_t>(ptrs[i]));
                if (match4(sdt->signature, "BGRT") && sdt->length >= sizeof(AcpiBgrt)) {
                    return reinterpret_cast<const AcpiBgrt*>(sdt);
                }
            }
        }
    }
    return nullptr;
}

void probe_bgrt(uint64_t rsdp_hint) {
    g_status = BgrtStatus{};
    g_status.using_tristosbootimg = true;

    const AcpiRsdp* rsdp = find_rsdp(rsdp_hint);
    if (!rsdp) return;
    g_status.acpi_found = true;

    const AcpiBgrt* bgrt = find_bgrt(rsdp);
    if (!bgrt || bgrt->image_type != 0 || bgrt->image_address == 0) return;

    const auto* fh = reinterpret_cast<const BmpFileHeader*>(bgrt->image_address);
    if (fh->type != 0x4D42u) return; // "BM"

    const auto* ih = reinterpret_cast<const BmpInfoHeader*>(bgrt->image_address + sizeof(BmpFileHeader));
    const int32_t w = ih->width;
    const int32_t h = (ih->height < 0) ? -ih->height : ih->height;
    if (w <= 0 || h <= 0 || w > 1920 || h > 1080) return;
    if (ih->compression != 0 || (ih->bit_count != 24 && ih->bit_count != 32)) return;

    g_status.oem_bgrt_present = true;
    g_status.using_tristosbootimg = false;
    g_status.bmp_addr = bgrt->image_address;
    g_status.bmp_width = static_cast<uint32_t>(w);
    g_status.bmp_height = static_cast<uint32_t>(h);
    g_status.offset_x = bgrt->image_offset_x;
    g_status.offset_y = bgrt->image_offset_y;
}

// ---------- GOP 32-bit Linear Framebuffer Rendering ----------

void fb_put_pixel(uint32_t x, uint32_t y, uint32_t argb) {
    if (g_fb.base_addr == 0 || x >= g_fb.width || y >= g_fb.height) return;
    auto* fb = reinterpret_cast<volatile uint32_t*>(g_fb.base_addr);
    const uint32_t r = (argb >> 16) & 0xFFu;
    const uint32_t g = (argb >> 8) & 0xFFu;
    const uint32_t b = argb & 0xFFu;
    // PixelFormat 0 = RGBX, 1 = BGRX (default GOP)
    const uint32_t px = (g_fb.pixel_format == 0)
                            ? ((b << 16) | (g << 8) | r)
                            : ((r << 16) | (g << 8) | b);
    fb[y * g_fb.pixels_per_scanline + x] = px;
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb) {
    for (uint32_t row = y; row < y + h && row < g_fb.height; ++row) {
        for (uint32_t col = x; col < x + w && col < g_fb.width; ++col) {
            fb_put_pixel(col, row, rgb);
        }
    }
}

void fb_draw_oem_bgrt() {
    const auto* fh = reinterpret_cast<const BmpFileHeader*>(g_status.bmp_addr);
    const auto* ih = reinterpret_cast<const BmpInfoHeader*>(g_status.bmp_addr + sizeof(BmpFileHeader));
    const bool top_down = (ih->height < 0);
    const uint32_t w = g_status.bmp_width;
    const uint32_t h = g_status.bmp_height;
    const uint32_t bpp_bytes = ih->bit_count / 8u;
    const uint32_t row_stride = ((w * bpp_bytes + 3u) / 4u) * 4u;
    const uint8_t* pixels = reinterpret_cast<const uint8_t*>(g_status.bmp_addr + fh->off_bits);

    const uint32_t dst_x = (g_status.offset_x < g_fb.width)
                               ? g_status.offset_x
                               : (g_fb.width > w ? (g_fb.width - w) / 2 : 0);
    const uint32_t dst_y = (g_status.offset_y < g_fb.height)
                               ? g_status.offset_y
                               : (g_fb.height > h ? (g_fb.height - h) / 3 : 0);

    for (uint32_t yy = 0; yy < h; ++yy) {
        const uint32_t sy = top_down ? yy : (h - 1u - yy);
        const uint8_t* row = pixels + sy * row_stride;
        for (uint32_t xx = 0; xx < w; ++xx) {
            const uint8_t b = row[xx * bpp_bytes + 0];
            const uint8_t g = row[xx * bpp_bytes + 1];
            const uint8_t r = row[xx * bpp_bytes + 2];
            const uint32_t rgb = (static_cast<uint32_t>(r) << 16) |
                                 (static_cast<uint32_t>(g) << 8) |
                                 static_cast<uint32_t>(b);
            fb_put_pixel(dst_x + xx, dst_y + yy, rgb);
        }
    }
}

void fb_draw_tristosbootimg() {
    const uint32_t start_x = (g_fb.width > kLogoWidth) ? (g_fb.width - kLogoWidth) / 2 : 0;
    const uint32_t start_y = (g_fb.height > kLogoHeight + 90) ? (g_fb.height - kLogoHeight) / 3 : 16;

    uint32_t px_idx = 0;
    const uint32_t total = kLogoWidth * kLogoHeight;
    size_t i = 0;
    while (i + 2 < kLogoRleBytes && px_idx < total) {
        const uint8_t count = kLogoRle[i];
        const uint16_t rgb565 = static_cast<uint16_t>(kLogoRle[i + 1]) |
                                (static_cast<uint16_t>(kLogoRle[i + 2]) << 8);
        i += 3;

        const uint32_t r = ((rgb565 >> 11) & 0x1Fu) * 255u / 31u;
        const uint32_t g = ((rgb565 >> 5) & 0x3Fu) * 255u / 63u;
        const uint32_t b = (rgb565 & 0x1Fu) * 255u / 31u;
        const uint32_t rgb = (r << 16) | (g << 8) | b;

        for (uint8_t c = 0; c < count && px_idx < total; ++c) {
            const uint32_t x = px_idx % kLogoWidth;
            const uint32_t y = px_idx / kLogoWidth;
            fb_put_pixel(start_x + x, start_y + y, rgb);
            ++px_idx;
        }
    }
}

void fb_draw_spinner(uint32_t step) {
    // 8-dot circular ring below the boot image
    static constexpr int8_t kDx[8] = { 0,  11,  16,  11,  0, -11, -16, -11};
    static constexpr int8_t kDy[8] = {-16, -11,   0,  11, 16,  11,   0, -11};

    const uint32_t cx = g_fb.width / 2;
    const uint32_t logo_h = g_status.oem_bgrt_present ? g_status.bmp_height : kLogoHeight;
    const uint32_t logo_y = g_status.oem_bgrt_present
                                ? ((g_status.offset_y < g_fb.height) ? g_status.offset_y : g_fb.height / 3)
                                : ((g_fb.height > kLogoHeight + 90) ? (g_fb.height - kLogoHeight) / 3 : 16);
    const uint32_t cy = (logo_y + logo_h + 36 < g_fb.height) ? (logo_y + logo_h + 36) : (g_fb.height - 24);

    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t dist = (i - (step % 8u) + 8u) % 8u;
        const uint32_t color = (dist == 0) ? 0x0088FFu : (dist == 1 ? 0x00AA66u : (dist == 2 ? 0xFF8800u : 0xB8C0C8u));
        const int32_t px = static_cast<int32_t>(cx) + kDx[i];
        const int32_t py = static_cast<int32_t>(cy) + kDy[i];
        if (px >= 3 && py >= 3) {
            fb_fill_rect(static_cast<uint32_t>(px - 3), static_cast<uint32_t>(py - 3), 6, 6, color);
        }
    }
}

// ---------- BIOS 80x25 VGA Text Mode Splash + Loading Circle ----------

void vga_put(int x, int y, uint16_t cell) {
    if (x >= 0 && x < 80 && y >= 0 && y < 25) {
        g_vga[y * 80 + x] = cell;
    }
}

void vga_text(int x, int y, const char* s, uint8_t attr) {
    for (int i = 0; s && s[i] != '\0' && (x + i) < 80; ++i) {
        vga_put(x + i, y, static_cast<uint16_t>((static_cast<uint16_t>(attr) << 8) | static_cast<uint8_t>(s[i])));
    }
}

void vga_clear(uint8_t attr) {
    const uint16_t blank = static_cast<uint16_t>((static_cast<uint16_t>(attr) << 8) | ' ');
    for (int i = 0; i < 80 * 25; ++i) g_vga[i] = blank;
}

void vga_draw_splash_logo() {
    // Light background matching tristosbootimg.jpeg (#F5F6F7 -> VGA light gray 0x70)
    vga_clear(0x70);

    if (g_status.oem_bgrt_present) {
        vga_text(24, 6, "+------------------------------+", 0x70);
        vga_text(24, 7, "|  OEM Firmware Boot Logo      |", 0x70);
        vga_text(24, 8, "|  (ACPI BGRT Present)         |", 0x70);
        vga_text(24, 9, "+------------------------------+", 0x70);
        return;
    }

    const int start_x = (80 - kVgaLogoCols) / 2;
    const int start_y = 2;
    for (int r = 0; r < kVgaLogoRows; ++r) {
        for (int c = 0; c < kVgaLogoCols; ++c) {
            vga_put(start_x + c, start_y + r, kVgaLogoCells[r][c]);
        }
    }
    vga_text(36, 14, "Trist", 0x70);
    vga_text(41, 14, "OS", 0x79);
    vga_text(31, 15, "OPERATING SYSTEM", 0x78);
}

void vga_draw_spinner(uint32_t step, const char* label) {
    // 8-point loading circle centered below the boot logo at rows 17..19
    static constexpr int8_t kColOff[8] = { 0,  2,  3,  2,  0, -2, -3, -2};
    static constexpr int8_t kRowOff[8] = {-1, -1,  0,  1,  1,  1,  0, -1};
    const int cx = 39;
    const int cy = 18;

    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t dist = (i - (step % 8u) + 8u) % 8u;
        const char glyph = (dist == 0) ? 'O' : ((dist <= 2) ? 'o' : '.');
        const uint8_t attr = (dist == 0) ? 0x79 : ((dist == 1) ? 0x72 : ((dist == 2) ? 0x76 : 0x78));
        vga_put(cx + kColOff[i], cy + kRowOff[i],
                static_cast<uint16_t>((static_cast<uint16_t>(attr) << 8) | static_cast<uint8_t>(glyph)));
    }

    if (label) {
        vga_text(20, 21, "                                        ", 0x70);
        int len = 0;
        while (label[len] != '\0') ++len;
        const int lx = (80 - len) / 2;
        vga_text(lx > 0 ? lx : 0, 21, label, 0x78);
    }
}

} // namespace

void init_and_show(uint64_t boot_info_ptr) {
    static uint64_t s_rsdp_hint = 0;

    if (boot_info_ptr != 0) {
        const auto* bi = reinterpret_cast<const trist::uefi::BootInfo*>(boot_info_ptr);
        if (bi->magic == trist::uefi::kBootInfoMagic) {
            g_fb = bi->framebuffer;
            s_rsdp_hint = bi->acpi_rsdp_addr;
        }
    }

    probe_bgrt(s_rsdp_hint);
    g_spin_step = 0;

    if (g_fb.base_addr != 0 && g_fb.width > 0 && g_fb.height > 0) {
        fb_fill_rect(0, 0, g_fb.width, g_fb.height, 0xF5F6F7u);
        if (g_status.oem_bgrt_present) {
            fb_draw_oem_bgrt();
        } else {
            fb_draw_tristosbootimg();
        }
        fb_draw_spinner(g_spin_step);
    } else {
        vga_draw_splash_logo();
        vga_draw_spinner(g_spin_step, "Starting TristOS 4.1.5...");
    }
}

void advance_spinner(const char* status_label) {
    ++g_spin_step;
    if (g_fb.base_addr != 0 && g_fb.width > 0 && g_fb.height > 0) {
        fb_draw_spinner(g_spin_step);
    } else {
        vga_draw_spinner(g_spin_step, status_label);
    }
}

const BgrtStatus& status() {
    return g_status;
}

} // namespace trist::bootlogo
