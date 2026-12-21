#!/usr/bin/env python3
"""
Cross-platform (Windows / Linux / macOS) Interactive Auto-Installer & Partitioner
for Nubia Z60 Ultra (cerro / NX721J) — EDK2 UEFI + Android + Arch Linux ARM.

Supports ALL UFS storage capacities automatically (256 GB, 512 GB, 1 TB, or custom)
with no hardcoded partition sizes.

Modes:
  1. Dual-Boot WITH full userdata backup & restore (apps, data, settings)
  2. Dual-Boot WITHOUT backup (clean wipe of userdata, custom GB split)
  3. Full-Disk Arch Linux ARM (reclaims entire userdata for ESP + Arch ARM)
  4. Flash / Sync UEFI only (no repartitioning)

Requirements on PC:
  - Python 3.8+
  - Android platform-tools (adb, fastboot) in PATH
Requirements on Phone (for Modes 1–3):
  - Booted into custom Recovery (AERA / TWRP / OrangeFox) with adb root.
  - Static aarch64 `sgdisk` is bundled in tools/bin/sgdisk-aarch64 and pushed
    automatically to /tmp/sgdisk (no `parted` required in Recovery).
"""

import json
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

UEFI_REPO = "param0/Nubia-Z60-Ultra-UEFI"
ARCH_REPO = "param0/Nubia-Z60-Ultra-ArchLinuxARM"
SGDISK_RAW_URL = f"https://raw.githubusercontent.com/{UEFI_REPO}/main/tools/bin/sgdisk-aarch64"
ESP_SIZE_MIB = 512
MIN_ANDROID_GIB = 16
MIN_ARCH_GIB = 16
DEFAULT_USERDATA_GUID = "1B81E7E6-F50D-419B-A739-2AEEF8DA3335"


def download_file(url: str, dest: Path) -> Path:
    print(f"Downloading {dest.name} ...")
    req = urllib.request.Request(url, headers={"User-Agent": "cerro-installer/2.1"})
    with urllib.request.urlopen(req) as resp, open(dest, "wb") as out:
        total = int(resp.headers.get("Content-Length") or 0)
        done = 0
        last_pct = -1
        while True:
            chunk = resp.read(1024 * 1024)
            if not chunk:
                break
            out.write(chunk)
            done += len(chunk)
            if total > 0:
                pct = int(done * 100 / total)
                if pct != last_pct:
                    print(
                        f"\r  {dest.name}: {done / (1024*1024):.1f} / {total / (1024*1024):.1f} MiB ({pct}%)",
                        end="",
                        flush=True,
                    )
                    last_pct = pct
            else:
                print(f"\r  {dest.name}: {done / (1024*1024):.1f} MiB", end="", flush=True)
    print()
    return dest


def fetch_latest_assets(repo: str, name_regex: str, dest_dir: Path) -> list[Path]:
    api_url = f"https://api.github.com/repos/{repo}/releases/latest"
    req = urllib.request.Request(api_url, headers={"User-Agent": "cerro-installer/2.1"})
    with urllib.request.urlopen(req, timeout=20) as resp:
        rel = json.loads(resp.read().decode("utf-8"))
    tag = rel.get("tag_name", "latest")
    assets = [a for a in rel.get("assets", []) if re.search(name_regex, a["name"])]
    if not assets:
        die(f"No matching assets ({name_regex}) found in {repo} release {tag}.")
    print(f"Found {repo} release {tag} ({len(assets)} file(s)):")
    dest_dir.mkdir(parents=True, exist_ok=True)
    downloaded = []
    for a in sorted(assets, key=lambda x: x["name"]):
        target = dest_dir / a["name"]
        if target.is_file() and target.stat().st_size == a.get("size", -1):
            print(f"  Using cached {target.name}")
            downloaded.append(target)
        else:
            downloaded.append(download_file(a["browser_download_url"], target))
    return downloaded


def die(msg: str) -> None:
    print(f"\n[ERROR] {msg}")
    sys.exit(1)


def run(cmd, check=True, capture=False, text=True):
    return subprocess.run(cmd, check=check, capture_output=capture, text=text)


def adb_shell(cmd: str, check=True) -> str:
    res = run(["adb", "shell", cmd], check=False, capture=True, text=True)
    if check and res.returncode != 0:
        out = (res.stdout or "").strip()
        err = (res.stderr or "").strip()
        details = "\n".join(x for x in (out, err) if x)
        die(f"adb shell command failed (exit {res.returncode}):\n  {cmd}\n{details}")
    return (res.stdout or "").strip()


def require_tools() -> None:
    for tool in ("adb", "fastboot"):
        if not shutil.which(tool):
            die(f"'{tool}' not found in PATH. Install Android platform-tools first.")


def wait_for_adb_recovery() -> None:
    print("\nWaiting for phone in Recovery mode (adb)...")
    while True:
        res = run(["adb", "devices"], check=False, capture=True, text=True)
        for line in res.stdout.splitlines()[1:]:
            parts = line.split()
            if len(parts) >= 2 and parts[1] in ("recovery", "device"):
                print(f"Connected: {parts[0]} ({parts[1]})")
                return
        time.sleep(2)


def wait_for_fastboot() -> None:
    print("\nWaiting for phone in Fastboot mode...")
    while True:
        res = run(["fastboot", "devices"], check=False, capture=True, text=True)
        if "fastboot" in res.stdout:
            print("Fastboot connected:", res.stdout.strip().splitlines()[0])
            return
        time.sleep(2)


def detect_active_slot_adb() -> str:
    slot = adb_shell("getprop ro.boot.slot_suffix", check=False).strip()
    if slot in ("_a", "_b"):
        return slot
    return "_a"


def ensure_sgdisk(tools_dir: Path) -> str:
    """Ensures a working 64-bit aarch64 sgdisk exists on the phone and returns its path."""
    existing = adb_shell("command -v sgdisk 2>/dev/null || true", check=False).strip()
    if existing:
        ver = adb_shell(f"{existing} --version 2>/dev/null || true", check=False)
        if "GPT fdisk" in ver or "sgdisk" in ver.lower():
            return existing

    local_bin = tools_dir / "bin" / "sgdisk-aarch64"
    if not local_bin.is_file():
        local_bin.parent.mkdir(parents=True, exist_ok=True)
        print("Bundled sgdisk-aarch64 not found locally; downloading from GitHub...")
        download_file(SGDISK_RAW_URL, local_bin)

    remote_bin = "/tmp/sgdisk"
    print("Pushing static aarch64 sgdisk to phone (/tmp/sgdisk)...")
    run(["adb", "push", str(local_bin), remote_bin], check=True)
    adb_shell(f"chmod 0755 {remote_bin}", check=True)
    ver = adb_shell(f"{remote_bin} --version 2>&1 || true", check=False)
    if "GPT fdisk" not in ver and "sgdisk" not in ver.lower():
        die(f"Failed to run {remote_bin} in Recovery. Output:\n{ver}")
    return remote_bin


def parse_sgdisk_print(out: str) -> dict:
    """Parses `sgdisk -p /dev/block/sda` into exact sector geometry (works for 256GB/512GB/1TB/any)."""
    sector_size = 4096
    total_sectors = 0
    last_usable = 0
    parts = {}

    m_sec = re.search(r"Logical sector size:\s*(\d+)\s*bytes", out, re.I)
    if m_sec:
        sector_size = int(m_sec.group(1))

    m_tot = re.search(r"Disk\s+\S+:\s*(\d+)\s*sectors", out, re.I)
    if m_tot:
        total_sectors = int(m_tot.group(1))

    m_last = re.search(r"last usable sector is\s*(\d+)", out, re.I)
    if m_last:
        last_usable = int(m_last.group(1))

    part_re = re.compile(r"^\s*(\d+)\s+(\d+)\s+(\d+)\s+\S+\s+\S+\s+([0-9A-Fa-f]{4})\s*(.*)$")
    for line in out.splitlines():
        m = part_re.match(line)
        if not m:
            continue
        pnum = int(m.group(1))
        pstart = int(m.group(2))
        pend = int(m.group(3))
        pcode = m.group(4).upper()
        pname = m.group(5).strip().lower()
        parts[pnum] = {
            "num": pnum,
            "start": pstart,
            "end": pend,
            "code": pcode,
            "name": pname,
        }

    return {
        "sector_size": sector_size,
        "total_sectors": total_sectors,
        "last_usable": last_usable,
        "parts": parts,
    }


def get_userdata_info(sgdisk: str) -> dict:
    """Reads exact UFS LU0 geometry via sgdisk."""
    disk = "/dev/block/sda"
    out = adb_shell(f"{sgdisk} -p {disk}", check=True)
    info = parse_sgdisk_print(out)
    parts = info["parts"]

    ud = esp = arch = None
    for p in parts.values():
        if p["name"] == "userdata":
            ud = p
        elif p["name"] in ("esp", "efi"):
            esp = p
        elif p["name"] in ("archroot", "arch", "linux", "archlinux"):
            arch = p

    if ud is None and arch is None and esp is None:
        die("Could not locate 'userdata' (or existing esp/archroot) on /dev/block/sda.\nRaw sgdisk output:\n" + out)

    ud_guid = DEFAULT_USERDATA_GUID
    if ud is not None:
        detail = adb_shell(f"{sgdisk} -i {ud['num']} {disk}", check=False)
        m_guid = re.search(r"Partition GUID code:\s*([0-9A-Fa-f-]+)", detail)
        if m_guid:
            ud_guid = m_guid.group(1).upper()

    region_parts = [x for x in (ud, esp, arch) if x is not None]
    region_start = min(x["start"] for x in region_parts)
    region_end = max([x["end"] for x in region_parts] + ([info["last_usable"]] if info["last_usable"] else []))
    first_part_num = min(x["num"] for x in region_parts)

    # Sanity check: make sure no unrelated partition sits inside [region_start, region_end]
    reclaim_nums = {x["num"] for x in region_parts}
    for p in parts.values():
        if p["num"] not in reclaim_nums and p["end"] >= region_start and p["start"] <= region_end:
            die(
                f"Unexpected partition #{p['num']} ({p['name']}) overlaps reclaimable userdata region! "
                "Aborting to protect your partition table."
            )

    return {
        "disk": disk,
        "sector_size": info["sector_size"],
        "total_sectors": info["total_sectors"],
        "last_usable": info["last_usable"],
        "ud": ud,
        "esp": esp,
        "arch": arch,
        "ud_guid": ud_guid,
        "region_start": region_start,
        "region_end": region_end,
        "first_part_num": first_part_num,
        "reclaim_nums": sorted(reclaim_nums, reverse=True),
    }


def backup_userdata(backup_file: Path) -> None:
    print("\n=== Step 1: Backing up /data (apps, settings, internal storage) ===")
    mounted = adb_shell("mount | grep ' /data '", check=False)
    if not mounted:
        adb_shell("mount /data 2>/dev/null || true", check=False)
    check_app = adb_shell("ls /data/app 2>/dev/null | head -n 1", check=False)
    if not check_app:
        print("[WARN] /data/app looks empty — make sure /data is decrypted in Recovery!")
        if input("Continue anyway? [y/N]: ").strip().lower() not in ("y", "yes", "д", "да"):
            die("Aborted by user.")

    print(f"Streaming tar archive to: {backup_file}")
    print("This may take several minutes depending on how much data you have...")
    # Preserve apps, app data, settings, permissions, xattrs, SELinux contexts, and internal storage.
    # Exclude caches + FBE key metadata (/data/unencrypted) and lockscreen DB so restored /data
    # boots cleanly under newly initialized FBE encryption without locking you out.
    tar_cmd = (
        "tar --xattrs --selinux -cpf - -C /data "
        "--exclude='./dalvik-cache' "
        "--exclude='./cache' "
        "--exclude='./tombstones' "
        "--exclude='./unencrypted' "
        "--exclude='./misc/vold/user_keys' "
        "--exclude='./system_de/0/spblob' "
        "--exclude='./misc/keystore' "
        "--exclude='./system/locksettings.db*' "
        "--exclude='./system/gatekeeper.*' "
        "--exclude='./media/0/Android/data/*/cache' "
        "."
    )
    with open(backup_file, "wb") as out_f:
        proc = subprocess.Popen(["adb", "exec-out", tar_cmd], stdout=out_f)
        ret = proc.wait()
    if ret != 0 or not backup_file.is_file() or backup_file.stat().st_size < 1024 * 1024:
        die(f"Backup failed (exit={ret}). Your phone was NOT modified.")
    size_gib = backup_file.stat().st_size / (1024 ** 3)
    print(f"Backup complete: {backup_file} ({size_gib:.2f} GiB)")


def restore_userdata(backup_file: Path) -> None:
    print("\n=== Restoring /data backup onto resized userdata ===")
    print("1. Boot into Android now and complete initial setup WITHOUT setting any PIN/password/pattern.")
    print("2. Reboot back into Recovery (make sure /data is mounted & decrypted).")
    input("Press Enter when the phone is back in Recovery...")
    wait_for_adb_recovery()
    adb_shell("mount /data 2>/dev/null || true", check=False)

    print(f"Streaming {backup_file} back into /data ...")
    with open(backup_file, "rb") as in_f:
        proc = subprocess.Popen(
            ["adb", "shell", "tar --xattrs --selinux -xpf - -C /data"],
            stdin=in_f,
        )
        ret = proc.wait()
    if ret != 0:
        die(f"Restore failed with exit code {ret}. Backup is still safe at {backup_file}.")

    print("Fixing SELinux contexts & clearing dalvik-cache...")
    adb_shell("rm -rf /data/dalvik-cache/* && restorecon -RF /data 2>/dev/null || true", check=False)
    adb_shell("sync", check=False)
    print("Restore complete! You can now reboot into Android with your apps and data intact.")


def is_uefi_boot_image(img_path: Path) -> bool:
    """Returns True if img_path looks like our EDK2 UEFI image (kernel_size < 16 MiB) rather than Android GKI boot.img."""
    try:
        hdr = img_path.read_bytes()[:64]
        if len(hdr) < 44 or hdr[:8] != b"ANDROID!":
            return False
        import struct
        ksize = struct.unpack("<I", hdr[8:12])[0]
        return 0 < ksize < 16 * 1024 * 1024
    except Exception:
        return False


def dump_android_images_to_esp(esp_dev: str, slot: str) -> Path:
    """Copies current boot_<slot> and recovery_<slot> to ESP and pulls boot.img locally for os_ver sync."""
    print(f"\nCopying Android boot{slot} and recovery{slot} to ESP...")
    adb_shell("mkdir -p /tmp/cerro_esp", check=False)
    adb_shell(f"mount -t vfat {esp_dev} /tmp/cerro_esp", check=True)
    adb_shell(
        "mkdir -p /tmp/cerro_esp/EFI/android /tmp/cerro_esp/EFI/recovery "
        "/tmp/cerro_esp/EFI/linux /tmp/cerro_esp/EFI/bootmenu",
        check=True,
    )
    adb_shell(f"dd if=/dev/block/by-name/boot{slot} of=/tmp/cerro_esp/EFI/android/boot.img bs=1M", check=True)
    adb_shell(
        f"dd if=/dev/block/by-name/recovery{slot} of=/tmp/cerro_esp/EFI/recovery/recovery.img bs=1M 2>/dev/null || true",
        check=False,
    )

    local_boot = Path.cwd() / "android-boot-backup.img"
    run(["adb", "pull", "/tmp/cerro_esp/EFI/android/boot.img", str(local_boot)], check=True)

    # Guard against re-running the installer when UEFI is already flashed in boot_<slot>:
    # copying UEFI into \EFI\android\boot.img would cause Android/Recovery menu items to loop back to UEFI!
    if is_uefi_boot_image(local_boot):
        print(f"\n[WARN] boot{slot} already contains EDK2 UEFI (not Android boot.img)!")
        print("       Copying UEFI into \\EFI\\android\\boot.img would cause a boot loop back to UEFI.")
        adb_shell("rm -f /tmp/cerro_esp/EFI/android/boot.img", check=False)
        entered = input("Enter path to your original Android ROM boot.img (or Enter to copy it manually later): ").strip().strip('"')
        if entered and Path(entered).is_file():
            local_boot = Path(entered)
            run(["adb", "push", str(local_boot), "/tmp/cerro_esp/EFI/android/boot.img"], check=True)
            print("Copied original Android boot.img -> \\EFI\\android\\boot.img")
        else:
            local_boot = Path("")

    adb_shell("sync && umount /tmp/cerro_esp", check=False)
    return local_boot


def install_arch_rootfs(arch_dev: str, esp_dev: str | None, rootfs_path: Path) -> None:
    print(f"\n=== Installing Arch Linux ARM rootfs ({rootfs_path.name}) ===")
    adb_shell("mkdir -p /tmp/cerro_arch /tmp/cerro_esp", check=False)
    adb_shell(f"mount {arch_dev} /tmp/cerro_arch", check=True)
    if esp_dev:
        adb_shell(f"mount -t vfat {esp_dev} /tmp/cerro_esp", check=True)

    name = rootfs_path.name.lower()
    if name.endswith(".img"):
        adb_shell("umount /tmp/cerro_arch", check=False)
        print("Streaming raw ext4 image to Arch partition...")
        with open(rootfs_path, "rb") as f:
            proc = subprocess.Popen(["adb", "shell", f"dd of={arch_dev} bs=4M"], stdin=f)
            if proc.wait() != 0:
                die("Failed to stream raw image to Arch partition.")
        adb_shell(f"e2fsck -fy {arch_dev} || true; resize2fs {arch_dev} || true", check=False)
        adb_shell(f"mount {arch_dev} /tmp/cerro_arch", check=True)
    else:
        parts = [rootfs_path]
        if re.search(r"\.part\d+$", name):
            prefix = re.sub(r"\.part\d+$", "", str(rootfs_path))
            parts = sorted(rootfs_path.parent.glob(Path(prefix).name + ".part*"))
            print(f"Streaming {len(parts)} split rootfs parts to /tmp/cerro_arch ...")
        else:
            print("Streaming rootfs tarball to /tmp/cerro_arch ...")

        is_zst = ".zst" in name
        has_phone_zstd = bool(adb_shell("command -v zstd 2>/dev/null || true", check=False).strip())
        pc_zstd = shutil.which("zstd")

        if is_zst and not has_phone_zstd:
            if not pc_zstd:
                die(
                    "Recovery does not have 'zstd' and 'zstd' was not found on PC.\n"
                    "Please install 'zstd' on your PC (e.g. dnf/apt/pacman/brew install zstd) and retry."
                )
            print("Decompressing zstd on PC and streaming raw tar to phone...")
            decomp = subprocess.Popen([pc_zstd, "-dc"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
            tar_proc = subprocess.Popen(["adb", "shell", "tar -xpf - -C /tmp/cerro_arch"], stdin=decomp.stdout)
            assert decomp.stdin is not None and decomp.stdout is not None
            decomp.stdout.close()
            for p in parts:
                with open(p, "rb") as f:
                    shutil.copyfileobj(f, decomp.stdin, length=4 * 1024 * 1024)
            decomp.stdin.close()
            r1 = decomp.wait()
            r2 = tar_proc.wait()
            if r1 != 0 or r2 != 0:
                die(f"Failed to extract rootfs tarball (zstd={r1}, tar={r2}).")
        else:
            tar_flag = "-I zstd" if is_zst else ("-z" if (".gz" in name) else "")
            proc = subprocess.Popen(["adb", "shell", f"tar {tar_flag} -xpf - -C /tmp/cerro_arch"], stdin=subprocess.PIPE)
            assert proc.stdin is not None
            for p in parts:
                with open(p, "rb") as f:
                    shutil.copyfileobj(f, proc.stdin, length=4 * 1024 * 1024)
            proc.stdin.close()
            if proc.wait() != 0:
                die("Failed to extract rootfs tarball.")

    # Copy EFI bootloader from /boot/efi if present inside rootfs and ESP is mounted
    if esp_dev:
        adb_shell(
            "mkdir -p /tmp/cerro_esp/EFI/linux && "
            "if [ -d /tmp/cerro_arch/boot/efi/EFI ]; then cp -rf /tmp/cerro_arch/boot/efi/EFI/* /tmp/cerro_esp/EFI/; fi",
            check=True,
        )
        efi_check = adb_shell(
            "ls -lh /tmp/cerro_esp/EFI/linux/ 2>/dev/null || echo EMPTY",
            check=False,
        )
        print("ESP \\EFI\\linux\\ contents:\n" + efi_check)
        if "bootaa64.efi" not in efi_check and "grubaa64.efi" not in efi_check:
            print("[WARN] Neither bootaa64.efi nor grubaa64.efi found in \\EFI\\linux\\ on ESP!")
        adb_shell("sync && umount /tmp/cerro_arch && umount /tmp/cerro_esp", check=False)
    else:
        adb_shell("sync && umount /tmp/cerro_arch", check=False)
        print("[NOTE] No ESP partition was created/mounted; /boot/efi files remain inside rootfs.")
    print("Arch Linux ARM rootfs installed!")


def detect_phone_is_8gb() -> bool:
    """Checks /proc/meminfo via adb to detect 8 GB RAM Nubia Z60 Ultra models."""
    out = adb_shell("awk '/MemTotal/ {print $2}' /proc/meminfo 2>/dev/null || true", check=False)
    try:
        kb = int(out.strip())
        if 0 < kb < 9000000:
            print(f"[INFO] Detected 8 GB RAM model (MemTotal={kb // 1024} MiB) -> using boot-cerro-8gb.img")
            return True
    except ValueError:
        pass
    return False


def sync_and_flash_uefi(tools_dir: Path, android_boot_img: Path | None, is_8gb: bool = False, ask_date: bool = True) -> None:
    sync_py = tools_dir / "sync-patchlevel.py"
    img_name = "boot-cerro-8gb.img" if is_8gb else "boot-cerro.img"
    base_uefi = next(
        (p for p in (Path.cwd() / img_name, tools_dir.parent / img_name, tools_dir / img_name) if p.is_file()),
        None,
    )
    if not base_uefi:
        ans = input(f"\n{img_name} not found locally. Download latest UEFI ({'8 GB' if is_8gb else '12/16/24 GB'}) from GitHub? [Y/n]: ").strip().lower()
        if ans in ("", "y", "yes", "д", "да"):
            pattern = r"^boot-cerro-8gb\.img$" if is_8gb else r"^boot-cerro\.img$"
            files = fetch_latest_assets(UEFI_REPO, pattern, Path.cwd() / "downloads")
            base_uefi = files[0]
        else:
            entered = input(f"Path to {img_name}: ").strip().strip('"')
            base_uefi = Path(entered)
            if not base_uefi.is_file():
                die(f"File not found: {base_uefi}")

    out_uefi = Path.cwd() / ("boot-uefi-cerro-8gb.img" if is_8gb else "boot-uefi-cerro.img")
    cmd = [sys.executable, str(sync_py), "--base", str(base_uefi), "--out", str(out_uefi)]
    if android_boot_img and android_boot_img.is_file():
        cmd += ["--boot", str(android_boot_img)]
    elif ask_date:
        dt = input("Target Android security patch date (YYYY-MM, e.g. 2026-12): ").strip() or "2026-12"
        cmd += ["--date", dt]
    else:
        cmd += ["--date", "2026-12"]

    run(cmd, check=True)

    print("\nRebooting phone to Fastboot to flash UEFI...")
    run(["adb", "reboot", "bootloader"], check=False)
    wait_for_fastboot()

    slot = "a"
    res = run(["fastboot", "getvar", "current-slot"], check=False, capture=True, text=True)
    for line in (res.stdout + "\n" + res.stderr).splitlines():
        if "current-slot:" in line:
            v = line.split("current-slot:")[-1].strip().lstrip("_")
            if v in ("a", "b"):
                slot = v
    run(["fastboot", "flash", f"boot_{slot}", str(out_uefi)], check=True)
    run(["fastboot", "reboot"], check=True)
    print(f"\nUEFI flashed to boot_{slot} and phone rebooted!")


def choose_arch_size_gib(avail_gib: int) -> int:
    """Interactive size picker that adapts to 256 GB, 512 GB, 1 TB, or any custom UFS capacity."""
    max_arch = avail_gib - MIN_ANDROID_GIB - 1
    if max_arch < MIN_ARCH_GIB:
        die(f"Not enough free space on userdata ({avail_gib} GiB) for dual-boot.")

    # Build sensible presets for 256 GB / 512 GB / 1 TB devices
    candidates = [32, 64, 128, 256, 512]
    presets = [g for g in candidates if MIN_ARCH_GIB <= g <= max_arch]
    half_split = max(MIN_ARCH_GIB, min(max_arch, avail_gib // 2))
    if half_split not in presets:
        presets.append(half_split)
    presets = sorted(set(presets))

    default_gib = 64 if 64 <= max_arch else half_split
    print(f"\nChoose space for Arch Linux ARM (available userdata: ~{avail_gib} GiB, range {MIN_ARCH_GIB}..{max_arch} GiB):")
    for idx, g in enumerate(presets, 1):
        tag = " (50/50 split)" if g == half_split else ""
        print(f"  {idx}) {g} GiB  (leaves ~{avail_gib - g} GiB for Android){tag}")
    print(f"  Or type ANY custom size in GiB (e.g. 80, 150, 300, ...)")

    raw = input(f"Select preset [1-{len(presets)}] or enter custom GiB [{default_gib}]: ").strip()
    if not raw:
        return default_gib
    if not raw.isdigit():
        die(f"Invalid input: '{raw}'. Enter a number.")
    val = int(raw)
    if 1 <= val <= len(presets):
        return presets[val - 1]
    if MIN_ARCH_GIB <= val <= max_arch:
        return val
    die(f"Invalid size: {val} GiB (must be between {MIN_ARCH_GIB} and {max_arch} GiB).")


def main() -> None:
    tools_dir = Path(__file__).resolve().parent
    require_tools()

    print("================================================================")
    print("  Nubia Z60 Ultra (cerro / NX721J) — Multiboot Auto-Installer")
    print("  Supports 256 GB / 512 GB / 1 TB / any UFS size (sgdisk 64-bit)")
    print("================================================================")
    print("  1) Dual-Boot WITH full userdata backup & restore (apps + data)")
    print("  2) Dual-Boot WITHOUT backup (clean wipe, choose GiB for Arch)")
    print("  3) Full-Disk Arch Linux ARM (reclaim entire userdata)")
    print("  4) Sync patch-level & flash UEFI only (no repartitioning)")
    print("================================================================")
    mode = input("Select mode [1-4]: ").strip()
    if mode not in ("1", "2", "3", "4"):
        die("Invalid selection.")

    if mode == "4":
        ram_c = input("Phone RAM variant: [1] 12/16/24 GB (default)  [2] 8 GB: ").strip()
        boot_p = input("Path to Android boot.img (or leave empty to enter YYYY-MM): ").strip().strip('"')
        sync_and_flash_uefi(tools_dir, Path(boot_p) if boot_p else None, is_8gb=(ram_c == "2"))
        return

    wait_for_adb_recovery()
    is_8gb = detect_phone_is_8gb()
    slot = detect_active_slot_adb()
    sgdisk = ensure_sgdisk(tools_dir)
    geo = get_userdata_info(sgdisk)

    disk = geo["disk"]
    sec_sz = geo["sector_size"]
    region_start = geo["region_start"]
    region_end = geo["region_end"]
    total_gib = (geo["total_sectors"] * sec_sz) / (1024 ** 3)
    avail_gib = int(((region_end - region_start + 1) * sec_sz) / (1024 ** 3))

    # 1 MiB alignment in sectors (256 sectors on 4096-byte UFS)
    align_sec = max(1, (1024 * 1024) // sec_sz)
    esp_sec = (ESP_SIZE_MIB * 1024 * 1024) // sec_sz

    print(f"\nDetected UFS LU0: {disk} ({total_gib:.1f} GiB total, sector={sec_sz}B)")
    print(f"  Reclaimable region: sectors {region_start}..{region_end} (~{avail_gib} GiB)")
    if geo["esp"] or geo["arch"]:
        print(
            f"  Existing partitions: userdata=#{geo['ud']['num'] if geo['ud'] else None}, "
            f"esp=#{geo['esp']['num'] if geo['esp'] else None}, "
            f"archroot=#{geo['arch']['num'] if geo['arch'] else None}"
        )

    full_disk_with_esp = True
    if mode in ("1", "2"):
        arch_gib = choose_arch_size_gib(avail_gib)
        arch_sec = (arch_gib * 1024 * 1024 * 1024) // sec_sz

        # Place archroot at end of disk, esp right before archroot, userdata before esp (1 MiB aligned)
        arch_start = ((region_end - arch_sec + 1) // align_sec) * align_sec
        arch_end = region_end
        esp_end = arch_start - 1
        esp_start = esp_end - esp_sec + 1
        new_ud_end = esp_start - 1

        if new_ud_end <= region_start:
            die("Calculated userdata partition size is invalid.")

        ud_gib_new = ((new_ud_end - region_start + 1) * sec_sz) / (1024 ** 3)
        arch_gib_new = ((arch_end - arch_start + 1) * sec_sz) / (1024 ** 3)
        print("\nPlanned partition layout:")
        print(f"  userdata : sectors {region_start}..{new_ud_end} (~{ud_gib_new:.1f} GiB, f2fs)")
        print(f"  esp      : sectors {esp_start}..{esp_end} ({ESP_SIZE_MIB} MiB, FAT32)")
        print(f"  archroot : sectors {arch_start}..{arch_end} (~{arch_gib_new:.1f} GiB, ext4)")
    else:
        print("\nFull-Disk Arch Linux ARM — ESP partition option:")
        print(f"  1) Create {ESP_SIZE_MIB} MiB ESP + archroot (recommended — stores UEFI bootloader, kernel & settings)")
        print("  2) WITHOUT creating ESP — format entire userdata as archroot (keeps existing ESP if present, no GPT split)")
        esp_choice = input("Select [1-2] [1]: ").strip() or "1"
        if esp_choice not in ("1", "2"):
            die("Invalid selection.")
        full_disk_with_esp = (esp_choice == "1")

        if full_disk_with_esp:
            esp_start = ((region_start + align_sec - 1) // align_sec) * align_sec
            esp_end = esp_start + esp_sec - 1
            arch_start = esp_end + 1
            arch_end = region_end
            arch_gib_new = ((arch_end - arch_start + 1) * sec_sz) / (1024 ** 3)
            print("\nPlanned FULL-DISK Arch ARM layout (Android userdata will be removed!):")
            print(f"  esp      : sectors {esp_start}..{esp_end} ({ESP_SIZE_MIB} MiB, FAT32)")
            print(f"  archroot : sectors {arch_start}..{arch_end} (~{arch_gib_new:.1f} GiB, ext4)")
        else:
            arch_start = region_start
            arch_end = region_end
            arch_gib_new = ((arch_end - arch_start + 1) * sec_sz) / (1024 ** 3)
            print("\nPlanned FULL-DISK Arch ARM layout WITHOUT new ESP:")
            if geo["esp"]:
                print(f"  esp      : keeping existing partition #{geo['esp']['num']} untouched")
            else:
                print("  [WARN] No ESP partition exists on disk — EDK2 UEFI requires a FAT32 ESP for \\EFI\\linux\\.")
            print(f"  archroot : entire userdata (~{arch_gib_new:.1f} GiB, ext4)")

    print("\nArch Linux ARM rootfs image:")
    print("  1) Download latest release automatically from GitHub (recommended)")
    print("  2) Use local .tar.zst / .part00 / .img file")
    print("  3) Skip rootfs install (partition + UEFI only)")
    rc = input("Select [1-3] [1]: ").strip() or "1"
    rootfs_path = None
    if rc == "1":
        files = fetch_latest_assets(ARCH_REPO, r"cerro-arch-rootfs.*\.tar\.zst", Path.cwd() / "downloads")
        rootfs_path = files[0]
    elif rc == "2":
        rootfs_s = input("Path to local rootfs (.tar.zst / .part00 / .img): ").strip().strip('"')
        rootfs_path = Path(rootfs_s) if rootfs_s else None
        if rootfs_path and not rootfs_path.is_file():
            die(f"Rootfs file not found: {rootfs_path}")

    print("\nWARNING: Partition table on /dev/block/sda will be modified!")
    if input("Type YES to proceed: ").strip() != "YES":
        die("Aborted.")

    backup_file = Path.cwd() / "cerro-userdata-backup.tar"
    if mode == "1":
        backup_userdata(backup_file)

    # Save binary GPT backup before touching the partition table
    print("\n=== Saving GPT backup (cerro-gpt-backup.bin) ===")
    adb_shell(f"{sgdisk} --backup=/tmp/cerro-gpt-backup.bin {disk}", check=True)
    run(["adb", "pull", "/tmp/cerro-gpt-backup.bin", str(Path.cwd() / "cerro-gpt-backup.bin")], check=False)

    # Unmount everything and detach any dm-default-key / dm-crypt holders on userdata before repartitioning
    print("\n=== Repartitioning UFS LU0 with sgdisk ===")
    adb_shell(
        "umount -lf /sdcard /data/media /data /mnt/esp /tmp/cerro_esp /tmp/cerro_arch 2>/dev/null || true; "
        "dmctl delete userdata 2>/dev/null || true; "
        "for h in /sys/block/sda/sda*/holders/dm-*; do "
        "  [ -e \"$h\" ] && dmsetup remove \"/dev/block/$(basename \"$h\")\" 2>/dev/null || true; "
        "done",
        check=False,
    )

    next_num = geo["first_part_num"]
    if mode in ("1", "2"):
        for pnum in geo["reclaim_nums"]:
            adb_shell(f"{sgdisk} -d {pnum} {disk}", check=True)
        ud_pnum = next_num
        esp_pnum = next_num + 1
        arch_pnum = next_num + 2
        adb_shell(
            f"{sgdisk} "
            f"-n {ud_pnum}:{region_start}:{new_ud_end} -c {ud_pnum}:userdata -t {ud_pnum}:{geo['ud_guid']} "
            f"-n {esp_pnum}:{esp_start}:{esp_end} -c {esp_pnum}:esp -t {esp_pnum}:EF00 "
            f"-n {arch_pnum}:{arch_start}:{arch_end} -c {arch_pnum}:archroot -t {arch_pnum}:8305 "
            f"{disk}",
            check=True,
        )
        ud_dev = f"{disk}{ud_pnum}"
        esp_dev = f"{disk}{esp_pnum}"
        arch_dev = f"{disk}{arch_pnum}"
    elif full_disk_with_esp:
        for pnum in geo["reclaim_nums"]:
            adb_shell(f"{sgdisk} -d {pnum} {disk}", check=True)
        esp_pnum = next_num
        arch_pnum = next_num + 1
        adb_shell(
            f"{sgdisk} "
            f"-n {esp_pnum}:{esp_start}:{esp_end} -c {esp_pnum}:esp -t {esp_pnum}:EF00 "
            f"-n {arch_pnum}:{arch_start}:{arch_end} -c {arch_pnum}:archroot -t {arch_pnum}:8305 "
            f"{disk}",
            check=True,
        )
        ud_dev = None
        esp_dev = f"{disk}{esp_pnum}"
        arch_dev = f"{disk}{arch_pnum}"
    else:
        # Full-Disk WITHOUT creating a new ESP: keep existing ESP if present, rename userdata/arch to archroot
        ud_dev = None
        if geo["esp"]:
            esp_dev = f"{disk}{geo['esp']['num']}"
            target_part = geo["arch"] or geo["ud"]
            if target_part is None:
                die("No userdata or archroot partition available to format.")
            adb_shell(f"{sgdisk} -c {target_part['num']}:archroot -t {target_part['num']}:8305 {disk}", check=True)
            arch_dev = f"{disk}{target_part['num']}"
        else:
            esp_dev = None
            target_part = geo["ud"] or geo["arch"]
            if target_part is None:
                die("No userdata or archroot partition available to format.")
            adb_shell(f"{sgdisk} -c {target_part['num']}:archroot -t {target_part['num']}:8305 {disk}", check=True)
            arch_dev = f"{disk}{target_part['num']}"

    # Clear stale metadata_encryption keys BEFORE reloading partition table / rebooting recovery,
    # so Recovery does not re-attach dm-default-key to the resized userdata partition.
    if ud_dev is not None:
        meta_out = adb_shell(
            "mkdir -p /metadata && "
            "(mountpoint -q /metadata || mount /metadata 2>/dev/null || mount /dev/block/by-name/metadata /metadata 2>/dev/null) && "
            "rm -rf /metadata/vold/metadata_encryption/* 2>/dev/null && "
            "sync && umount /metadata 2>/dev/null; echo META_OK",
            check=False,
        )
        if "META_OK" not in meta_out:
            print("[WARN] Could not clear /metadata/vold/metadata_encryption (check if /metadata is mounted in Recovery).")

    # Refresh kernel partition table and check if userdata is still held by dm-default-key (EBUSY)
    adb_shell(f"partprobe {disk} 2>/dev/null || blockdev --rereadpt {disk} 2>/dev/null || true", check=False)
    time.sleep(2)

    need_recovery_reboot = False
    check_devs = [d for d in (ud_dev, esp_dev, arch_dev) if d is not None]
    for d in check_devs:
        if adb_shell(f"[ -b {d} ] && echo OK || echo MISS", check=False) != "OK":
            need_recovery_reboot = True
            break
    if not need_recovery_reboot and ud_dev is not None:
        ud_base = Path(ud_dev).name
        holders = adb_shell(f"ls /sys/block/sda/{ud_base}/holders 2>/dev/null || true", check=False)
        if holders:
            print(f"[INFO] {ud_dev} is still held by device-mapper ({holders}).")
            need_recovery_reboot = True

    if need_recovery_reboot:
        print("\n=== Rebooting into Recovery so the kernel reloads the new GPT cleanly ===")
        print("(On Android 14+, dm-default-key holds sda12 until Recovery reloads with the new partition table.)")
        run(["adb", "reboot", "recovery"], check=False)
        time.sleep(5)
        wait_for_adb_recovery()
        adb_shell(
            "umount -lf /sdcard /data/media /data /mnt/esp /tmp/cerro_esp /tmp/cerro_arch 2>/dev/null || true; "
            "dmctl delete userdata 2>/dev/null || true",
            check=False,
        )
        time.sleep(1)

    print("\n=== Formatting partitions ===")
    if ud_dev is not None:
        # Android SM8650 fstab expects f2fs (inlinecrypt + metadata_encryption), NOT ext4!
        adb_shell(
            f"PATH=/sbin:/system/bin:/vendor/bin:$PATH; "
            f"make_f2fs -f -g android {ud_dev} || make_f2fs -f {ud_dev} || mke2fs -t ext4 -F {ud_dev}",
            check=True,
        )

    if esp_dev is not None and (mode in ("1", "2") or full_disk_with_esp):
        adb_shell(
            f"PATH=/sbin:/system/bin:/vendor/bin:$PATH; "
            f"mkfs.vfat -F 32 -n ESP {esp_dev} || mkfs.fat -F 32 -n ESP {esp_dev} || newfs_msdos -F 32 -L ESP {esp_dev}",
            check=True,
        )
    adb_shell(
        f"PATH=/sbin:/system/bin:/vendor/bin:$PATH; "
        f"mke2fs -t ext4 -O ^orphan_file -L archroot -F {arch_dev} || mke2fs -t ext4 -L archroot -F {arch_dev}",
        check=True,
    )

    android_boot_img = dump_android_images_to_esp(esp_dev, slot) if mode in ("1", "2") else None

    if rootfs_path:
        install_arch_rootfs(arch_dev, esp_dev, rootfs_path)

    sync_and_flash_uefi(tools_dir, android_boot_img, is_8gb=is_8gb, ask_date=(mode != "3"))

    if mode == "1":
        restore_userdata(backup_file)


if __name__ == "__main__":
    main()
