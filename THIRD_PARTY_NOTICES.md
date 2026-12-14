# Third-Party Open-Source Notices

In accordance with Section 3 of the TristOS Proprietary Source-Available License (`LICENSE`), all pre-existing third-party open-source components referenced or derived from `DevToolsandStuff/` remain the property of their respective copyright holders and are governed by their original open-source licenses:

1. **ChromiumOS `cros-codecs`** (`DevToolsandStuff/cros-codecs-main/`)  
   - **License:** BSD-3-Clause (`DevToolsandStuff/cros-codecs-main/LICENSE`)  
   - **Copyright:** Copyright 2022–2024 The ChromiumOS Authors  
   - **Used in:** `rust/trist_codecs/src/lib.rs` and `kernel/codecs_cpp.cpp` (Annex-B NAL unit scanning, emulation-prevention bit reader, Exp-Golomb parsing, codec frame inspection, and I420-to-BGRA conversion).

2. **Smallstep `certificates` / `step-ca`** (`DevToolsandStuff/certificates-master/`)  
   - **License:** Apache License 2.0 (`DevToolsandStuff/certificates-master/LICENSE`)  
   - **Copyright:** Smallstep Labs  
   - **Used in:** `kernel/certs.cpp` (embedded development intermediate CA), `rust/trist_codecs/src/lib.rs`, `kernel/codecs_cpp.cpp` (X.509 DER inspection), and `tools/TristStudio/Program.cs` (PEM/X.509 certificate inspection).
