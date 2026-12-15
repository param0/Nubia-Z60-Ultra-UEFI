<div align="center">

<img src="assets/cerro-uefi.svg" width="96" height="96" alt="Cerro UEFI Icon"/>

# Nubia Z60 Ultra — EDK2 UEFI

**Native-touch EDK2 UEFI & Multiboot Manager for Nubia Z60 Ultra (`cerro` / `NX721J`, Snapdragon 8 Gen 3 / SM8650).**

Boot **Android**, **Arch Linux ARM**, **Windows ARM**, and drop-in custom OSes with a clean OLED dashboard, native Goodix GT9916 touchscreen, unlimited-duration USB Mass Storage, and cross-platform Windows / Linux / macOS tools.

![Device](https://img.shields.io/badge/Device-Nubia%20Z60%20Ultra%20(SM8650)-283852?style=flat-square)
![Touch](https://img.shields.io/badge/Touch-Goodix%20GT9916%20(RPMh%20%2B%20SPI4)-191D24?style=flat-square)
![RAM](https://img.shields.io/badge/RAM-10%20GiB%20Exposed-283852?style=flat-square)
![Tools](https://img.shields.io/badge/Tools-Windows%20%7C%20Linux%20%7C%20macOS-191D24?style=flat-square)
![License](https://img.shields.io/badge/License-BSD--2--Clause--Patent-283852?style=flat-square)

[English](README.md) · [Русский](README.ru.md) · [Releases](https://github.com/param0/Nubia-Z60-Ultra-UEFI/releases)

</div>

---

## Highlights (v2.0)

| Feature | Status | Details |
| :--- | :---: | :--- |
| **Native Touchscreen** | Working | Goodix GT9916 (`brl-d`) driven natively via `CmdDbDxe` + `RpmhDxe` (`ldob12` 1.8V) + `DALTLMM` (`GPIO28` 3.0V + SPI4) |
| **3-Zone OLED Dashboard** | Working | Hero OS tiles (2-column), Tools row, Service dock, 4×4 anti-aliased corners, vertical gradients, 5 dark palettes |
| **Drop-in Multiboot** | Working | Drop any `.efi` or Android `.img` into `\EFI\<os_name>\` — auto-discovered on boot |
| **Default OS & Boot Order** | Working | Configurable directly in Settings (`\EFI\bootmenu\settings.conf`), `DEFAULT` badge on main screen |
| **USB Mass Storage (UFS)** | Working | Watchdog disabled (`SetWatchdogTimer(0)`) for multi-GB transfers without reboots; re-entry bug fixed |
| **Direct Android & Recovery Boot** | Working | Boots GKI v3/v4 `boot.img` & `recovery.img` straight from ESP without flashing partitions |
| **Cross-Platform Tools** | Working | Interactive installer, `userdata` backup/restore, ESP mount helpers & AVB patch-level sync for **Windows / Linux / macOS** |
| **Hardware Telemetry** | Working | RAM, UFS LU0/LU4, ESP free space, ARM uptime, Watchdog, RPMh rail & Goodix touch status |

---

## Quick Start — Auto-Installer (Windows / Linux / macOS)

No manual `parted` commands required. Download the latest release (`boot-cerro.img`) and run the interactive installer from `tools/`:

| OS | Run |
| :--- | :--- |
| **Linux** | `./tools/install-cerro.sh` (or `python3 tools/install-cerro.py`) |
| **Windows** | Double-click `tools\install-cerro.cmd` |
| **macOS** | Double-click `tools/install-cerro.command` |

### Supported Installation Modes

1. **Dual-Boot with Full `userdata` Backup & Restore**:
   - Connects to custom Recovery (AERA / TWRP / OrangeFox) via `adb`.
   - Backs up `/data` (apps, settings, keys, internal storage with `xattrs` + SELinux contexts) to your PC.
   - Resizes `userdata` to allocate your chosen size (e.g. `64 GB` / `100 GB`) for **Arch Linux ARM** + `512 MB` **ESP**.
   - Formats partitions, installs Arch rootfs (optional), copies Android `boot.img`/`recovery.img` to ESP, syncs `os_ver`, and flashes UEFI.
   - Guides you to complete Android initial setup **without PIN/password**, then automatically restores your entire `/data` backup onto the resized `userdata`.
2. **Dual-Boot (Clean Wipe, Custom GB Split)**:
   - Allocates `512 MB` ESP + your chosen GB for Arch Linux ARM without backing up `/data`.
3. **Full-Disk Arch Linux ARM**:
   - Reclaims the entire `userdata` (~230+ GB) for `512 MB` ESP + full-disk Arch Linux ARM.
4. **Flash / Sync UEFI Only**:
   - Updates `boot_a`/`boot_b` with your ROM's security patch level without touching partitions.

---

## Updating Android ROMs (No EDK2 Rebuild Needed!)

Qualcomm ABL reads `os_version` (Android version + security patch level, e.g. `2026-12`) from the `boot_a` header **before** UEFI starts and locks it in TrustZone KeyMint.

- **Non-Android OSes** (Arch Linux, Windows ARM, etc.) ignore `os_ver` and always boot immediately.
- **Android ROM updates with a new security patch month**: no Linux or UEFI rebuild needed! Just run the bundled 2-second patcher (uses included AOSP `avbtool.py` + `testkey_rsa2048.pem`):

```bash
# Linux / macOS (copy os_ver directly from your ROM's boot.img and flash)
python3 tools/sync-patchlevel.py --boot /path/to/new_boot.img --flash

# Or specify the patch date manually
python3 tools/sync-patchlevel.py --date 2027-01 --android 17.0.0 --flash
```

On **Windows**, double-click `tools\sync-patchlevel.cmd`; on **macOS**, double-click `tools/sync-patchlevel.command`.

---

## Mounting ESP via USB Mass Storage (Easiest Way)

Tap **USB Mass Storage** in BootMenu and connect the phone via USB-C. The watchdog is disabled, so you can copy tens of gigabytes safely.

### Linux (automatic)
```bash
./tools/mount-esp.sh            # mounts ESP to /mnt/cerro-esp
# ... copy files to /mnt/cerro-esp/EFI/<os_name>/ ...
./tools/mount-esp.sh --unmount  # ALWAYS sync & unmount before exiting Mass Storage
```

### Windows (automatic)
Right-click **`tools\mount-esp.cmd`** → **Run as Administrator**:
- Lists connected USB disks, assigns a drive letter (`Z:`) to the 512 MB FAT32 ESP partition (usually partition 13), opens Explorer, and removes the letter cleanly when you press a key.
- Use **"Safely Remove Hardware"** in the Windows tray before exiting Mass Storage on the phone.

### macOS (automatic)
Double-click **`tools/mount-esp.command`**:
- Lists external disks via `diskutil`, mounts the ESP partition, opens Finder, and safely runs `sync && diskutil unmount` when you press Enter.

### ESP Directory Layout
```text
/EFI/
├── android/boot.img          # Android GKI boot image (auto-booted directly from UEFI)
├── recovery/recovery.img     # Custom Recovery (AERA / TWRP)
├── linux/grubaa64.efi        # Arch Linux ARM / GRUB / systemd-boot
├── windows/bootmgfw.efi      # Optional: Windows ARM64
├── <custom_os>/*.efi|.img    # Drop-in custom OS — auto-detected in BootMenu!
└── bootmenu/
    ├── settings.conf         # Saved default OS, boot order, theme, language, timeout
    └── icons/*.png           # Optional custom PNG icons
```

---

## Controls

- **Touchscreen (Goodix GT9916)**: 1st tap selects a tile, 2nd tap launches it (prevents accidental EDL/Recovery taps).
- **Hardware Buttons**: `Vol+` / `Vol-` navigate, `Power` selects / confirms.

---

## Repository Structure

```text
├── assets/cerro-uefi.svg       # Project icon
├── BootMenu/                   # UEFI BootMenu C sources (Touch, Draw, Config, Extras, AndroidBoot)
├── edk2-msm-cerro/             # SM8650 / cerro EDK2 platform configuration
├── tools/
│   ├── install-cerro.{py,sh,cmd,command}    # Cross-platform multiboot auto-installer
│   ├── sync-patchlevel.{py,sh,cmd,command}  # Cross-platform os_ver + AVB re-signer
│   ├── mount-esp.{sh,cmd,command}           # One-click ESP mount helpers
│   ├── avbtool.py                           # Bundled AOSP AVB signing tool
│   └── testkey_rsa2048.pem                  # Standard AOSP public test key
├── make-font.py                # Noto Sans Bold/Medium + CJK bitmap font generator
└── build.sh                    # Full EDK2 build helper
```
