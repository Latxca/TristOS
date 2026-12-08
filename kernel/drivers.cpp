// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers.hpp"
#include "kernel.hpp"

namespace trist::drivers {

void initialize(DriverTable* table) {
    table->count = 10;
    table->entries[0] = {"generic-vga", true, true};
    table->entries[1] = {"generic-ps2-keyboard", true, true};
    table->entries[2] = {"generic-bios-disk", true, true};
    table->entries[3] = {"generic-usb", false, true};
    table->entries[4] = {"generic-wifi", false, true};
    table->entries[5] = {"generic-bluetooth", false, true};
    table->entries[6] = {"generic-ata-storage", false, true};
    table->entries[7] = {"generic-network", false, true};
    table->entries[8] = {"generic-camera", false, true};
    table->entries[9] = {"generic-microphone", false, true};
}

void show(const DriverTable* table) {
    console_write_line("Generic driver registry:");
    for (uint32_t i = 0; i < table->count; ++i) {
        console_write("  ");
        console_write(table->entries[i].name);
        console_write_line(table->entries[i].present ? " [active]" : " [fallback/undetected]");
    }
}

}
