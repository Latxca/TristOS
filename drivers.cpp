// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers.hpp"
#include "drivers/ata.hpp"
#include "drivers/bluetooth.hpp"
#include "drivers/camera.hpp"
#include "drivers/e1000.hpp"
#include "drivers/fb_console.hpp"
#include "drivers/hda.hpp"
#include "drivers/hp_stream.hpp"
#include "drivers/intel_uhd.hpp"
#include "drivers/intel_wifi.hpp"
#include "drivers/mic.hpp"
#include "drivers/mouse.hpp"
#include "drivers/pci.hpp"
#include "drivers/platform_intel_dell.hpp"
#include "drivers/power.hpp"
#include "drivers/rtl8822be.hpp"
#include "drivers/sdhci.hpp"
#include "drivers/serial.hpp"
#include "drivers/xhci.hpp"
#include "kernel.hpp"

namespace trist::drivers {

void initialize(DriverTable* table) {
    const bool has_usb = xhci::status().present || (pci::find_by_class(0x0C, 0x03) != nullptr);
    const bool has_wifi = rtl8822be::is_initialized() || (pci::find_by_class(0x02, 0x80) != nullptr);
    const bool has_bt = bluetooth::status().present || rtl8822be::state().bt_combo_present || (pci::find_by_class(0xE0, 0x01) != nullptr);
    const bool has_cam = camera::status().present;
    const bool has_mic = mic::status().present;
    const bool has_ata = (ata::primary_disk() != nullptr);
    const bool has_emmc = (sdhci::primary_emmc() != nullptr);
    const bool has_sd = (sdhci::controller_count() > 0);
    const bool has_net = e1000::is_initialized();
    const bool has_hda = hda::status().present;
    const bool has_uhd = intel_uhd::state().present;
    const bool has_arc = intel_uhd::state().present && intel_uhd::state().is_discrete_gpu;
    const bool has_intel_wifi = intel_wifi::is_initialized();
    const bool is_intel_board = platform_intel_dell::info().is_intel_board_or_pch;
    const bool is_dell_pc = platform_intel_dell::info().is_dell_pc;
    const bool has_gop = fb_console::is_active();
    const bool has_acpi_pwr = power::status().acpi_fadt_found || power::status().ec_present;
    const bool is_hp14 = hp_stream::profile().is_hp_stream_14;
    const bool has_mouse = mouse().state().ps2_present || xhci::status().hid_polling_ready;

    table->count = 24;
    table->entries[0]  = {"uefi-gop-fb", has_gop, false};
    table->entries[1]  = {"vga-text-80x25", true, true};
    table->entries[2]  = {"ps2-keyboard-irq1", true, false};
    table->entries[3]  = {"uart-com1-serial", serial::is_ready(), false};
    table->entries[4]  = {"xhci-usb3-hc", has_usb, false};
    table->entries[5]  = {"sdhci-emmc-32gb", has_emmc, false};
    table->entries[6]  = {"sdhci-sd-reader", has_sd, false};
    table->entries[7]  = {"intel-uhd-600", has_uhd, false};
    table->entries[8]  = {"realtek-rtl8822be", has_wifi, false};
    table->entries[9]  = {"bluetooth-4.2-combo", has_bt, false};
    table->entries[10] = {"intel-hda-audio", has_hda, false};
    table->entries[11] = {"acpi-power-battery", has_acpi_pwr, false};
    table->entries[12] = {"ata-pio-disk", has_ata, false};
    table->entries[13] = {"intel-e1000-nic", has_net, false};
    table->entries[14] = {"hp-stream-14-profile", is_hp14, false};
    table->entries[15] = {"ps2-usb-mouse", has_mouse, false};
    table->entries[16] = {"intel-gpu-arc-igpu", has_uhd || has_arc, false};
    table->entries[17] = {"intel-wifi-cnvi", has_intel_wifi, false};
    table->entries[18] = {"intel-pch-chipset", is_intel_board, false};
    table->entries[19] = {"dell-pc-hardware", is_dell_pc, false};
    table->entries[20] = {"uvc-generic-camera", has_cam, true};
    table->entries[21] = {"audio-mic-input", has_mic, mic::status().is_generic_uac};
    table->entries[22] = {"bluetooth-hci-driver", has_bt, bluetooth::status().is_generic_hci};
    table->entries[23] = {"generic-gpu-fallback", has_uhd && (intel_uhd::state().generation == intel_uhd::GpuGen::Generic), true};
}

void show(const DriverTable* table) {
    console_write_line("Hardware driver registry:");
    for (uint32_t i = 0; i < table->count; ++i) {
        console_write("  ");
        console_write(table->entries[i].name);
        console_write_line(table->entries[i].present ? " [active]" : " [not detected]");
    }
}

} // namespace trist::drivers
