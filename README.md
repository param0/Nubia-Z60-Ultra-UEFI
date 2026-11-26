# Nubia Z60 Ultra (`cerro` / `NX721J`) — EDK2 UEFI & Triple-Boot Menu

**[English](README.md) | [Русский](README.ru.md)**

> **Looking for Arch Linux ARM (120 Hz OLED, Adreno 750, Wi-Fi 7, 4G LTE, Stereo Speakers + Mic)?**
> See our companion repository: **[param0/Nubia-Z60-Ultra-ArchLinuxARM](https://github.com/param0/Nubia-Z60-Ultra-ArchLinuxARM)**

Custom **EDK2 / `edk2-msm`** UEFI firmware for **Nubia Z60 Ultra (`cerro` / `NX721J`, Qualcomm SM8650 / Snapdragon 8 Gen 3)** with a graphical triple-boot menu supporting:
- **Arch Linux ARM (`aarch64`)** via `systemd-boot` (`\EFI\linux\bootaa64.efi`)
- **Stock Android** (`\EFI\android\boot.img`)
- **[AERA Recovery](https://github.com/param0/aera-cerro-build)** (`\EFI\recovery\recovery.img`)

Prebuilt AVB-signed UEFI image (`boot-uefi-cerro.img`) is available in **[Releases](https://github.com/param0/Nubia-Z60-Ultra-UEFI/releases)**.

---

## What Was Done

1. **SM8650 (`cerro`) `edk2-msm` Port:**
   - Added `Platform/Nubia/sm8650`, `Platform/Qualcomm/sm8650`, `Silicon/Qualcomm/sm8650`, `configs/sm8650.conf`, and `configs/devices/cerro.conf`.
   - Added `ClockStubDxe` and `IortDtDxe` drivers and framebuffer serial diagnostics (`FrameBufferSerialPortLib.c`).
   - Built custom graphical **`BootMenu`** (`BootMenu/`) with hardware Volume/Power key navigation, countdown timer, and icons.
2. **10 GiB RAM Fix (`PlatformMemoryMapLib.c`):**
   - Initially Linux booted via UEFI only saw ~600 MiB RAM because high memory regions (`0x880000000+`) were marked `Reserv` in `Silicon/Qualcomm/sm8650/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c`.
   - Reclassified high RAM regions from `Reserv` to `Conv` so Linux sees the full **10 GiB (`9.8 GiB` usable)** RAM.
3. **AVB v2 Signing:**
   - Signed the resulting boot image with `avbtool` (`testkey_rsa2048.pem`, 96 MiB partition size) so the unlocked Nubia bootloader boots it cleanly from `boot_a`.

<details>
<summary><b>Technical Deep-Dive: Full Bring-up Log & Explanations (Click to expand)</b></summary>

### 1. Porting `edk2-msm` to Qualcomm SM8650 (`cerro` / `NX721J`)
- **Extracting Proprietary DXE/XBL Blobs:** Qualcomm SM8650 requires vendor DXE drivers (UFS, PMIC, display panel init, clocks, SMMU) from the stock firmware. Using `port/collect-fw.sh`, `port/import-blobs.py`, and `port/patch-blobs.py`, we extracted and integrated the required firmware binaries into `Platform/Nubia/sm8650` and `Platform/Qualcomm/sm8650`.
- **Early Boot Debugging (`FrameBufferSerialPortLib.c`):** Without UART access on a sealed phone, we extended `FrameBufferSerialPortLib.c` (+210 lines) to render real-time EDK2/DXE logs directly onto the `1116×2480` OLED framebuffer so every hang, exception, or driver failure could be diagnosed on-screen.
- **Custom DXE Drivers (`ClockStubDxe`, `IortDtDxe`) & Storage Workarounds:** Added `ClockStubDxe` and `IortDtDxe` under `Platform/RenegadePkg/Drivers/` and patched UFS/ICE init (`port/patch-ice-skip.py`, `port/patch-ufs-timeout.py`) so UEFI reliably enumerates UFS LUNs (`sda`, `sde`, etc.) and mounts the FAT32 `ESP` partition.

### 2. Fixing the 600 MiB RAM Bug → Full 10 GiB RAM (`PlatformMemoryMapLib.c`)
- **Problem:** When first booting mainline Linux `7.2` through UEFI, `free -h` reported only ~600 MiB of total RAM, causing immediate OOM kills when starting systemd/Phosh.
- **Root Cause:** In `Silicon/Qualcomm/sm8650/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c`, the high physical RAM regions (`0x880000000` and above) were marked as `Reserv` (EFI Reserved Memory) instead of `Conv` (EFI Conventional Memory), so the Linux EFI stub excluded 9+ GiB of RAM from the kernel memory map.
- **Fix:** Changed the high RAM regions from `Reserv` to `Conv` in `PlatformMemoryMapLib.c`, rebuilt `boot-cerro.img`, and re-signed with AVB v2. Linux now sees **`9.8 GiB` usable RAM (10 GiB)** cleanly.

### 3. Custom Graphical Triple-Boot Menu (`BootMenu/`)
- Built a standalone UEFI application (`BootMenu.c`, `Config.c`, `Draw.c`, `Png.c`, `Font.c`) configured via `menu.conf` on the ESP partition.
- Supports hardware Volume Up / Volume Down / Power button navigation, countdown auto-boot, and chainloading:
  - `\EFI\linux\bootaa64.efi` (`systemd-boot` → Arch Linux ARM)
  - `\EFI\android\boot.img` (Stock Android)
  - `\EFI\recovery\recovery.img` (AERA Recovery)

### 4. AVB v2 Signing & Qualcomm Watchdog Notes
- Nubia Z60 Ultra's `boot_a` partition is `100663296` bytes (96 MiB) and verifies an AVB hash footer even with an unlocked bootloader. Signing with `avbtool add_hash_footer --algorithm SHA256_RSA2048 --key testkey_rsa2048.pem` produces a clean bootable `boot-uefi-cerro.img`.
- **Why we recommend AERA Recovery instead of UEFI Mass Storage:** In UEFI Mass Storage mode, the Qualcomm hardware watchdog triggers a hard reset after ~90–120 seconds of sustained I/O. **AERA Recovery** runs a full Linux kernel that pets the watchdog and transfers images over ADB at ~230 MB/s.

</details>

---

## Status: What Works & What Doesn't

### Working
- Full UEFI boot on Nubia Z60 Ultra (`cerro` / `NX721J`, SM8650) from `boot_a`
- Native framebuffer (`1116×2480`) & graphical triple-boot menu (`BootMenu`)
- Full **10 GiB RAM** exposed to Linux UEFI (`systemd-boot` + mainline Linux 7.2)
- UFS storage access (`ESP` FAT32 partition detection & chainloading `bootaa64.efi`)
- Triple-booting **Arch Linux ARM**, **Android**, and **AERA Recovery**
- Hardware Volume Up / Down / Power buttons in UEFI menu

### Not Working / Known Limitations
- **UEFI USB Mass Storage mode** hits the Qualcomm ~90–120s hardware watchdog during large file transfers — use **AERA Recovery (ADB)** for flashing partitions and transferring large images instead.
- UEFI SMBIOS reports chassis as `laptop` (Linux overrides this via `hostnamectl`).
- Built for **12 GB / 16 GB RAM** SM8650 Nubia Z60 Ultra (`NX721J`); other SM8650 devices require their own memory map and panel/UFS binaries.

---

## Quick Installation (via AERA Recovery)

> **Warning:** Unlocked bootloader is required. **Always back up your original `boot_a` and `recovery_a` first!**

1. Download **`boot-uefi-cerro.img`** from **[Releases](https://github.com/param0/Nubia-Z60-Ultra-UEFI/releases)** and verify its SHA256 checksum (`SHA256SUMS.txt`).
2. Boot your phone into **AERA Recovery** and connect it to your PC via USB-C (ADB).
3. Back up your stock `boot_a` and `recovery_a` partitions:
   ```bash
   adb shell "dd if=/dev/block/by-name/boot_a of=/tmp/stock_boot_a.img bs=4M"
   adb shell "dd if=/dev/block/by-name/recovery_a of=/tmp/aera_recovery.img bs=4M"
   adb pull /tmp/stock_boot_a.img ./stock_boot_a.img
   adb pull /tmp/aera_recovery.img ./aera_recovery.img
   ```
4. Copy `stock_boot_a.img` to `\EFI\android\boot.img` and `aera_recovery.img` to `\EFI\recovery\recovery.img` on your FAT32 **ESP** partition (see **[Nubia-Z60-Ultra-ArchLinuxARM](https://github.com/param0/Nubia-Z60-Ultra-ArchLinuxARM)** for full partitioning & ESP setup instructions).
5. Flash UEFI to `boot_a` via AERA Recovery ADB (or `fastboot flash boot_a boot-uefi-cerro.img`):
   ```bash
   adb push boot-uefi-cerro.img /tmp/boot-uefi-cerro.img
   adb shell "dd if=/tmp/boot-uefi-cerro.img of=/dev/block/by-name/boot_a bs=4M && sync"
   adb reboot
   ```

### Rollback to Stock Android Boot
Boot into fastboot (`Vol-` + `Power`) or AERA Recovery and flash back your backup:
```bash
fastboot flash boot_a stock_boot_a.img
```

---

## How to Build From Source

### Prerequisites (Arch Linux / Ubuntu / Fedora)
- `aarch64-linux-gnu-gcc` (or `clang` + `lld`), `nasm`, `iasl`, `python3`, `git`, `uuid-dev` / `util-linux`, `avbtool`

### Build Steps
1. Clone upstream `edk2-porting/edk2-msm` (with submodules) and apply our `cerro` overlay & patch:
   ```bash
   git clone --recursive https://github.com/edk2-porting/edk2-msm.git
   cd edk2-msm
   git apply /path/to/Nubia-Z60-Ultra-UEFI/edk2-msm-cerro/edk2-msm-core.patch
   cp -r /path/to/Nubia-Z60-Ultra-UEFI/edk2-msm-cerro/overlay/* ./
   ```
2. Extract Qualcomm SM8650 XBL/UEFI DXE binaries from your device's `xbl_a` / `abl_a` into `Platform/EFI_Binaries/` (see `port/collect-fw.sh` and `port/import-blobs.py`).
3. Build `cerro`:
   ```bash
   ./build.sh -d cerro
   ```
4. Sign `boot-cerro.img` for Nubia Z60 Ultra's 96 MiB `boot_a` partition with `avbtool`:
   ```bash
   cp boot-cerro.img boot-uefi-cerro.img
   avbtool add_hash_footer \
     --image boot-uefi-cerro.img \
     --partition_name boot \
     --partition_size 100663296 \
     --key testkey_rsa2048.pem \
     --algorithm SHA256_RSA2048
   ```

---

## Next Step: Install Arch Linux ARM

Once UEFI is installed, follow the full partitioning, ESP mounting, and Arch Linux ARM + Phosh 120 Hz installation guide in:
👉 **[param0/Nubia-Z60-Ultra-ArchLinuxARM](https://github.com/param0/Nubia-Z60-Ultra-ArchLinuxARM)**

## Credits
- [edk2-porting/edk2-msm](https://github.com/edk2-porting/edk2-msm) & Renegade Project
- [LOA_Nubia_Z60U](https://github.com/ycrrongos/LOA_Nubia_Z60U)
- AERA Recovery
