// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers.hpp"
#include "drivers/ata.hpp"
#include "drivers/e1000.hpp"
#include "drivers/pci.hpp"
#include "drivers/serial.hpp"
#include "kernel.hpp"

namespace trist::drivers {

void initialize(DriverTable* table) {
    const bool has_usb = (pci::find_by_class(0x0C, 0x03) != nullptr);
    const bool has_wifi = (pci::find_by_class(0x02, 0x80) != nullptr);
    const bool has_bt = false;
    const bool has_ata = (ata::primary_disk() != nullptr);
    const bool has_net = e1000::is_initialized();
    const bool has_audio_in = (pci::find_by_class(0x04, 0x01) != nullptr || pci::find_by_class(0x04, 0x03) != nullptr);

    table->count = 10;
    table->entries[0] = {"vga-text-80x25", true, true};
    table->entries[1] = {"ps2-keyboard-irq1", true, false};
    table->entries[2] = {"uart-com1-serial", serial::is_ready(), false};
    table->entries[3] = {"pci-usb-hc", has_usb, true};
    table->entries[4] = {"pci-wifi", has_wifi, true};
    table->entries[5] = {"pci-bluetooth", has_bt, true};
    table->entries[6] = {"ata-pio-disk", has_ata, false};
    table->entries[7] = {"intel-e1000-nic", has_net, false};
    table->entries[8] = {"pc-speaker-audio", true, false};
    table->entries[9] = {"pci-audio-capture", has_audio_in, true};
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
