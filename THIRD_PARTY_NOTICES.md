# Third-Party Open-Source Notices

In accordance with Section 3 of the TristOS Proprietary Source-Available License (`LICENSE`), all pre-existing third-party open-source components referenced or derived from `DevToolsandStuff/` remain the property of their respective copyright holders and are governed by their original open-source licenses:

1. **ChromiumOS `cros-codecs`** (`DevToolsandStuff/cros-codecs-main/`)  
   - **License:** BSD-3-Clause ([`licenses/BSD-3-Clause-cros-codecs.txt`](licenses/BSD-3-Clause-cros-codecs.txt) / `DevToolsandStuff/cros-codecs-main/LICENSE`)  
   - **Copyright:** Copyright 2022–2024 The ChromiumOS Authors  
   - **Used in:** `rust/trist_codecs/src/lib.rs` and `kernel/codecs_cpp.cpp` (Annex-B NAL unit scanning, emulation-prevention bit reader, Exp-Golomb parsing, codec frame inspection, and I420-to-BGRA conversion).

2. **Smallstep `certificates` / `step-ca`** (`DevToolsandStuff/certificates-master/`)  
   - **License:** Apache License 2.0 ([`licenses/Apache-2.0-smallstep.txt`](licenses/Apache-2.0-smallstep.txt) / `DevToolsandStuff/certificates-master/LICENSE`)  
   - **Copyright:** Smallstep Labs  
   - **Used in:** `kernel/certs.cpp` (embedded development intermediate CA), `rust/trist_codecs/src/lib.rs`, `kernel/codecs_cpp.cpp` (X.509 DER inspection), and `tools/TristStudio/Program.cs` (PEM/X.509 certificate inspection).

3. **Tuxera / Linux-NTFS `ntfs-3g-edge`** (`DevToolsandStuff/ntfs-3g-edge/`)  
   - **License:** GPL-2.0 ([`licenses/GPL-2.0-ntfs-3g.txt`](licenses/GPL-2.0-ntfs-3g.txt) / `DevToolsandStuff/ntfs-3g-edge/COPYING`) and LGPL-2.0 (`fuse-lite`, [`licenses/LGPL-2.0-ntfs-3g.txt`](licenses/LGPL-2.0-ntfs-3g.txt) / `DevToolsandStuff/ntfs-3g-edge/COPYING.LIB`)  
   - **Copyright:** The Linux-NTFS Project / Tuxera (Anton Altaparmakov, Szabolcs Szakacsits, Jean-Pierre Andre, Yura Pakhuchiy, et al.)  
   - **Referenced for:** NTFS on-disk layout constants, MFT/INDX Multi-Sector Transfer (USA) fixup, and mapping-pairs runlist encoding used to guide the freestanding reader in `kernel/ntfs.hpp` and `kernel/ntfs.cpp` (no `ntfs-3g-edge` sources are compiled or linked into TristOS).
