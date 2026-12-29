<a href="https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=en"><img src="assets/banner.jpg" width="100%" alt="EDK2 UEFI & Boot Menu for nubia Z60 Ultra"></a>

# EDK2 UEFI & Boot Menu for nubia Z60 Ultra

Unified EDK2 UEFI v3.0.0 for nubia Z60 Ultra (SM8650-AB) and Leading Version (SM8650-AC): dynamic 8/12/16/24 GB RAM detection, native-touch OLED Boot Menu, Android, Arch Linux ARM, Windows 11 and USB drive boot.

**[Download release](../../releases/latest)** &nbsp;·&nbsp; **[Try the installer in your browser](https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=en#install)** &nbsp;·&nbsp; [Project page](https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=en) &nbsp;·&nbsp; [По-русски](README.ru.md)

## What works

<a href="https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=en#works"><picture><source media="(prefers-color-scheme: dark)" srcset="assets/status-en-dark.svg"><img src="assets/status-en-light.svg" width="100%" alt="EDK2 UEFI & Boot Menu for nubia Z60 Ultra"></picture></a>

A blue tile works, an outlined one works partly, a grey one is not supported yet. On the [project page](https://param0.github.io/Nubia-Z60-Ultra-UEFI/?lang=en#works) the tiles are clickable; the same details are listed below:

<details>
<summary><b>Detailed feature list</b></summary>
<br>

- **Z60U + Leading**. Single image for SM8650-AB and SM8650-AC with dynamic RAM detection from live ABL FDT.
- **Touch BootMenu**. Native RPMh + SPI4 touch driver, 3-zone OLED UI, volume-key nav and 5 dark themes.
- **Windows 11 ARM**. Complete SM8650 ACPI tables (UFS, USB, PCIe0/Wi-Fi, KEP) for booting Windows 11 26H2.
- **USB Drive Boot**. Boots \EFI\BOOT\BOOTAA64.EFI straight from USB-C flash drives, with Ventoy support.
- **USB Mass Storage**. Exposes UFS storage to your PC with watchdog disabled for multi-GB transfers.
- **In-menu charging**. Battery HUD, active ADSP charging inside BootMenu and offline charger mode.
- **Drop-in OSes**. Drop any .efi or Android GKI boot.img on ESP — BootMenu discovers it automatically.
- **Android patch sync**. Syncs os_version / Security Patch Level after Android OTAs without rebuilding EDK2.

</details>

## Browser-based auto-installer (Windows / Linux / macOS)

Installs cleanly over boot with an automatic backup of your Android boot image and security patch-level sync.

1. Download the [repository archive](https://github.com/param0/Nubia-Z60-Ultra-UEFI/archive/refs/heads/main.zip) and unpack all of it.
2. Run `install.cmd` on Windows (downloads Python and `adb`/`fastboot` automatically if missing), `./install.sh` on Linux, or `install.command` on macOS.
3. A step-by-step wizard opens in your browser: it detects the phone, downloads and verifies the latest GitHub release automatically, and runs the installation safely.

1. **Connect phone in Recovery.** Boot into AERA, TWRP or OrangeFox and connect via USB-C.
2. **Launch the auto-installer.** Run <code>install.cmd</code> (Windows), <code>./install.sh</code> (Linux) or <code>install.command</code> (macOS).
3. **Update UEFI in one click.** Choose “Install or update UEFI v3.0”: your stock Android boot is backed up and Boot Menu appears on next boot.

<details>
<summary><b>Command-line mode (without a browser)</b></summary>
<br>

```sh
./install.sh --console
```

Run `./install.sh --help` for all options.

</details>

<details>
<summary><b>Included tools</b></summary>
<br>

- `install.cmd` / `install.sh` / `install.command` — browser-based auto-installer.
- `tools/sync-patchlevel.py` — 2-second Android security patch-level sync.
- `tools/mount-esp.{cmd,sh,command}` — one-click ESP mounting over USB Mass Storage.
- `build.sh` & `edk2-msm-cerro/` — build EDK2 and BootMenu from source.

</details>

## Questions

<details>
<summary><b>Android updated and the boot menu disappeared — how do I fix it?</b></summary>
<br>

Android OTAs flash their own boot image over UEFI. Run the installer and pick “Install or update UEFI v3.0” — your data and other OSes remain untouched.

</details>

<details>
<summary><b>Does one image work on both Z60 Ultra and Leading Version?</b></summary>
<br>

Yes, since v3.0.0 the unified <code>boot-uefi-cerro.img</code> detects both variants and 8/12/16/24 GB RAM dynamically.

</details>

<details>
<summary><b>How do I mount the ESP partition on my PC?</b></summary>
<br>

Tap USB Mass Storage in BootMenu, connect USB-C, and run <code>tools/mount-esp.cmd</code> (Windows), <code>tools/mount-esp.sh</code> (Linux) or <code>tools/mount-esp.command</code> (macOS).

</details>

---

Other nubia Z60 Ultra (`cerro`) projects: [Windows 11](https://github.com/param0/Nubia-Z60-Ultra-Windows) · [Arch Linux ARM](https://github.com/param0/Nubia-Z60-Ultra-ArchLinuxARM) · [Infinity X 17](https://github.com/param0/infinity-x-cerro) · [uwuAOSP 17](https://github.com/param0/uwuaosp-cerro) · [AERA Recovery](https://github.com/param0/aera-cerro-build)
