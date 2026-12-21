# Security Policy

## Supported Versions

Security updates and kernel/subsystem patches are provided for the active development branch and the latest release of **TristOS (x86-64)**. Older experimental builds do not receive backported fixes.

| Version / Branch | Architecture | Supported |
| :--- | :--- | :--- |
| `main` (Active Development) | x86-64 (Intel / AMD) | :white_check_mark: |
| Latest Release (`v4.1.5`) | x86-64 (Intel / AMD) | :white_check_mark: |
| `v4.0` and Older Releases / Legacy | All | :x: |

---

## Scope & Threat Model

Because **TristOS** separates Ring 0 kernel execution from Ring 3 user-mode applications, security reports are prioritized based on boundary impact:

### In Scope
* **Kernel & Ring 0 Isolation (`T:\TristOS\System504\`):** Privilege escalation from Ring 3 to Ring 0, arbitrary kernel memory read/write, `SYSCALL`/`SYSRET` MSR & `int 0x80` syscall (`1..26`, including spawn/kill/graphics/mouse/file write/vault/user age & compliance syscalls) pointer/bounds validation (`validate_user_ptr`) bypasses, per-process PML4 isolation leaks, and kernel panics triggered by unprivileged user-mode code.
* **BFU / AFU Filesystem Key Vault & Transparent Encryption (`security_vault.cpp`, `crypto.cpp`, `fs.cpp`):** Failures to purge the 256-bit `FMEK` from RAM on boot, reboot, ACPI S5 power-off, or `BFU` purge; bypasses of `Status::KeyLocked` checks during `BFU` mode; weaknesses in `PBKDF2-HMAC-SHA256` KEK derivation, constant-time `keybag.dat` MAC verification, or per-inode `ChaCha20` nonce/offset keystream encryption.
* **Network Safety (Anti-DDoS & Anti-Worm Auto-Disconnect):** Bypasses of per-second flood thresholds (packet, SYN, ICMP, UDP, ARP), port-sweep / exploit-payload / SMB-worm detection, or failures to sever `e1000` RX/TX link state and lock out traffic when tripped.
* **Executable Loaders (`.texe` and `.exe`):** Buffer overflows, integer overflows, malformed header parsing bugs, or signature-verification bypasses in the native `.texe` loader (`texe.cpp` / `invoker.cpp`) or `.exe` compatibility metadata.
* **Trist Store & Over-the-Air (OTA) Updates (`store.texe` / `otaupdate.texe` / `updated.texe`):** SHA-256 package/kernel verification bypasses, HTTP path-traversal, or unauthorized unsigned installation when `allow_unsigned` is disabled.
* **Federal Law & Regional Age Assurance Compliance (`users.cpp`, `api.cpp`, `idt.cpp`):** Bypasses of OOBE Country/State collection, mandatory age verification for California (`AB 1043`) and United Kingdom (`Online Safety Act 2023`) accounts, COPPA Under-13 telemetry lockouts (`15 U.S.C. § 6501`), or signed-in user Age API pointer validation (`int 0x80` #23/#24).
* **Certificate & Crypto Parsing (`certmgr.texe` / `trist_codecs` / ChaCha20 / SHA-256):** Out-of-bounds reads or crashes in ASN.1 DER / X.509 parsing, PEM decoding, or trust-store validation.
* **Filesystem, Integrity & Access Control (`T:\`):** Bypasses of directory ownership, `system_sealed` protections, integrity-signature verification, or unauthorized writes to `T:\TristOS\System504\`, `T:\TristOS\Config\`, or another user's `T:\Users\<Username>\` profile (including `users.db`).
* **Installer, Boot & Privacy Controls (`setup.texe` / UEFI / Settings):** Unintended internal-drive modification in Lite Mode without explicit user confirmation, UEFI Secure Boot image-policy bypasses, or camera/microphone privacy cutoff bypasses.
* **Core System Services & Drivers (`T:\TristOS\Drivers\`):** Vulnerabilities in bundled system services (`defenderd`, `firewalld`, `securityd`, `eventlogd`, `netd`, `cmdhost.texe`, `tristcmd.texe`, etc.) or kernel-mode drivers (`e1000`, `rtl8822be`, `intel_wifi`, `bluetooth`, `camera`, `mic`, `sdhci`, `xhci`, `intel_uhd`, `hda`, `power`, `ata`, `pci`, `keyboard`, `mouse`, `serial`, `fb_console`).

### Out of Scope
* Standard Ring 3 application crashes (e.g., null pointer dereference or page/protection fault inside a user-mode `.texe` app) that are properly caught by the IDT fault handler and terminated without affecting the kernel or other processes.
* Expected network disconnection caused by Network Safety tripping under high-rate traffic or `NETSAFETY test-ddos` / `NETSAFETY test-worm` diagnostics.
* Issues requiring physical hardware access or administrative (`admins` / `TristOS_TrustedKernel`) privileges already obtained.
* Third-party `.exe` binaries run under the compatibility layer where the bug originates in the third-party software rather than TristOS.

---

## Reporting a Vulnerability

**Please do not report security vulnerabilities through public GitHub Issues, Discussions, or Pull Requests.**

### Preferred Method: GitHub Private Vulnerability Reporting
1. Navigate to the **Security** tab of the official TristOS repository.
2. Click **Report a vulnerability** to open a private security advisory draft.
3. Provide as much detail as possible so the issue can be reproduced and patched quickly.

*(Note: If private reporting is temporarily unavailable, open a minimal issue asking a maintainer for a private contact channel—do not include exploit details in the public issue.)*

### What to Include in Your Report
* **Component affected:** Kernel (`tristoskrnl.texe`), syscall interface, `.texe`/`.exe` loader, driver, or user-mode system service.
* **Build / Commit:** The branch, release tag, or commit hash tested.
* **Environment:** CPU family (Intel x86-64 / AMD x86-64), emulator/hypervisor (e.g., QEMU, VirtualBox, VMware), or bare-metal hardware details.
* **Reproduction steps / Proof of Concept (PoC):** Minimal C++ source code, `.texe` binary steps, or exact syscall sequence that triggers the issue.
* **Impact assessment:** What an attacker or unprivileged process can achieve (e.g., Ring 0 code execution, kernel crash/DoS, unauthorized file read/write).

---

## Response & Disclosure Timeline

* **Initial Acknowledgment:** Within **3 business days** of receiving your report.
* **Triage & Severity Assessment:** Within **7 days**, including confirmation of whether the issue reproduces on `main`.
* **Patch & Coordinated Disclosure:** Once a fix is verified and merged into `main`, a public GitHub Security Advisory will be published crediting the reporter (unless anonymity is requested). We ask that you hold off on public disclosure until a patch is released or **90 days** have passed since initial report.

---

## Source & Release Verification

Official TristOS source manifests (`CHECKSUMS.sha256`), build checksums (`build/SHA256SUMS`), and signed Git commits/tags are verified against the trusted maintainer key listed in [allowed_signers](allowed_signers):

* **Signer Identity:** `latxca-tristos`
* **Key Type / Fingerprint:** `ssh-ed25519` — `SHA256:kCEfpq1Sv4JnWi0RWTh5lImoHv805ul+WL0PLnewcXw`

To verify a signed source manifest or ISO checksum:
```sh
ssh-keygen -Y verify -f allowed_signers -I latxca-tristos -n file -s CHECKSUMS.sha256.sig < CHECKSUMS.sha256
# or via Makefile:
make verify-source
make verify
```
