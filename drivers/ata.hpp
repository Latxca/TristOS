// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "../storage.hpp"

namespace trist::drivers::ata {

// Probes primary/secondary ATA channels and registers detected non-ATAPI disks
// into trist::storage. Returns count of detected ATA disks.
size_t probe_and_register();

// Returns primary writable ATA disk if detected, or nullptr.
trist::storage::BlockDevice* primary_disk();

} // namespace trist::drivers::ata
