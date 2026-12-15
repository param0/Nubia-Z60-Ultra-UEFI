#!/usr/bin/env python3
"""
Cross-platform (Windows / Linux / macOS) Interactive Auto-Installer & Partitioner
for Nubia Z60 Ultra (cerro / NX721J) — EDK2 UEFI + Android + Arch Linux ARM.

Modes:
  1. Dual-Boot WITH full userdata backup & restore (apps, data, settings, keys)
  2. Dual-Boot WITHOUT backup (clean wipe of userdata, custom GB split)
  3. Full-Disk Arch Linux ARM (reclaims entire userdata for ESP + Arch ARM)
  4. Flash / Sync UEFI only (no repartitioning)

Requirements on PC:
  - Python 3.8+
  - Android platform-tools (adb, fastboot) in PATH
Requirements on Phone (for Modes 1–3):
  - Booted into custom Recovery (AERA / TWRP / OrangeFox) with adb root & parted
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
ESP_SIZE_MB = 512
MIN_ANDROID_GB = 16
MIN_ARCH_GB = 16


def download_file(url: str, dest: Path) -> Path:
    print(f"Downloading {dest.name} ...")
    req = urllib.request.Request(url, headers={"User-Agent": "cerro-installer/2.0"})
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
                    print(f"\r  {dest.name}: {done / (1024*1024):.1f} / {total / (1024*1024):.1f} MiB ({pct}%)", end="", flush=True)
                    last_pct = pct
            else:
                print(f"\r  {dest.name}: {done / (1024*1024):.1f} MiB", end="", flush=True)
    print()
    return dest


def fetch_latest_assets(repo: str, name_regex: str, dest_dir: Path) -> list[Path]:
    api_url = f"https://api.github.com/repos/{repo}/releases/latest"
    req = urllib.request.Request(api_url, headers={"User-Agent": "cerro-installer/2.0"})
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
    res = run(["adb", "shell", cmd], check=check, capture=True, text=True)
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


def get_userdata_info():
    """Returns (disk_dev, part_num, start_mb, end_mb, total_disk_mb, existing_esp_num, existing_arch_num)."""
    disk = "/dev/block/sda"
    out = adb_shell(f"parted -m {disk} unit MB print", check=True)
    total_mb = 0.0
    ud_num = None
    ud_start = 0.0
    ud_end = 0.0
    esp_num = None
    arch_num = None

    for line in out.splitlines():
        line = line.strip()
        if line.startswith(disk):
            m = re.search(r":([0-9.]+)MB:", line)
            if m:
                total_mb = float(m.group(1))
        elif re.match(r"^\d+:", line):
            cols = line.split(":")
            if len(cols) >= 6:
                pnum = int(cols[0])
                pstart = float(cols[1].rstrip("MB"))
                pend = float(cols[2].rstrip("MB"))
                pname = cols[5].strip().lower()
                if pname == "userdata":
                    ud_num, ud_start, ud_end = pnum, pstart, pend
                elif pname in ("esp", "efi"):
                    esp_num = pnum
                elif pname in ("arch", "linux", "archlinux"):
                    arch_num = pnum

    if ud_num is None and arch_num is None:
        die("Could not locate 'userdata' partition on /dev/block/sda. Raw parted output:\n" + out)

    return disk, ud_num, ud_start, ud_end, total_mb, esp_num, arch_num


def backup_userdata(backup_file: Path) -> None:
    print("\n=== Step 1: Backing up /data (apps, settings, keys, internal storage) ===")
    mounted = adb_shell("mount | grep ' /data '", check=False)
    if not mounted:
        adb_shell("mount /data", check=False)
    check_app = adb_shell("ls /data/app 2>/dev/null | head -n 1", check=False)
    if not check_app:
        print("[WARN] /data/app looks empty — make sure /data is decrypted in Recovery!")
        if input("Continue anyway? [y/N]: ").strip().lower() not in ("y", "yes", "д", "да"):
            die("Aborted by user.")

    print(f"Streaming tar archive to: {backup_file}")
    print("This may take several minutes depending on how much data you have...")
    tar_cmd = (
        "tar --xattrs --selinux -cpf - -C /data "
        "--exclude='./dalvik-cache' "
        "--exclude='./cache' "
        "--exclude='./tombstones' "
        "--exclude='./media/0/Android/data/*/cache' "
        "."
    )
    with open(backup_file, "wb") as out_f:
        proc = subprocess.Popen(["adb", "exec-out", tar_cmd], stdout=out_f)
        ret = proc.wait()
    if ret != 0 or not backup_file.is_file() or backup_file.stat().st_size < 1024 * 1024:
        die(f"Backup failed (exit={ret}). Your phone was NOT modified.")
    size_gb = backup_file.stat().st_size / (1024 ** 3)
    print(f"Backup complete: {backup_file} ({size_gb:.2f} GiB)")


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
    print("Restore complete! You can now reboot into Android with all your apps and data intact.")


def dump_android_images_to_esp(esp_dev: str, slot: str) -> Path:
    """Copies current boot_<slot> and recovery_<slot> to ESP and pulls boot.img locally for os_ver sync."""
    print(f"\nCopying Android boot{slot} and recovery{slot} to ESP...")
    adb_shell("mkdir -p /tmp/cerro_esp", check=False)
    adb_shell(f"mount -t vfat {esp_dev} /tmp/cerro_esp", check=True)
    adb_shell("mkdir -p /tmp/cerro_esp/EFI/android /tmp/cerro_esp/EFI/recovery /tmp/cerro_esp/EFI/linux /tmp/cerro_esp/EFI/bootmenu", check=True)
    adb_shell(f"dd if=/dev/block/by-name/boot{slot} of=/tmp/cerro_esp/EFI/android/boot.img bs=1M", check=True)
    adb_shell(f"dd if=/dev/block/by-name/recovery{slot} of=/tmp/cerro_esp/EFI/recovery/recovery.img bs=1M 2>/dev/null || true", check=False)

    local_boot = Path.cwd() / "android-boot-backup.img"
    run(["adb", "pull", "/tmp/cerro_esp/EFI/android/boot.img", str(local_boot)], check=True)
    adb_shell("sync && umount /tmp/cerro_esp", check=False)
    return local_boot


def install_arch_rootfs(arch_dev: str, esp_dev: str, rootfs_path: Path) -> None:
    print(f"\n=== Installing Arch Linux ARM rootfs ({rootfs_path.name}) ===")
    adb_shell("mkdir -p /tmp/cerro_arch /tmp/cerro_esp", check=False)
    adb_shell(f"mount {arch_dev} /tmp/cerro_arch", check=True)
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
        tar_flag = "-I zstd" if (".zst" in name) else ("-z" if (".gz" in name) else "")
        # Support split release archives (e.g. cerro-arch-rootfs.tar.zst.part00, part01, ...)
        parts = [rootfs_path]
        if re.search(r"\.part\d+$", name):
            prefix = re.sub(r"\.part\d+$", "", str(rootfs_path))
            parts = sorted(rootfs_path.parent.glob(Path(prefix).name + ".part*"))
            print(f"Streaming {len(parts)} split rootfs parts to /tmp/cerro_arch ...")
        else:
            print("Streaming rootfs tarball to /tmp/cerro_arch ...")
        proc = subprocess.Popen(["adb", "shell", f"tar {tar_flag} -xpf - -C /tmp/cerro_arch"], stdin=subprocess.PIPE)
        assert proc.stdin is not None
        for p in parts:
            with open(p, "rb") as f:
                shutil.copyfileobj(f, proc.stdin, length=4 * 1024 * 1024)
        proc.stdin.close()
        if proc.wait() != 0:
            die("Failed to extract rootfs tarball.")

    # Copy EFI bootloader from /boot/efi if present inside rootfs
    adb_shell(
        "if [ -d /tmp/cerro_arch/boot/efi/EFI ]; then cp -rf /tmp/cerro_arch/boot/efi/EFI/* /tmp/cerro_esp/EFI/; fi",
        check=False,
    )
    adb_shell("sync && umount /tmp/cerro_arch && umount /tmp/cerro_esp", check=False)
    print("Arch Linux ARM rootfs installed!")


def sync_and_flash_uefi(tools_dir: Path, android_boot_img: Path | None) -> None:
    sync_py = tools_dir / "sync-patchlevel.py"
    base_uefi = next(
        (p for p in (Path.cwd() / "boot-cerro.img", tools_dir.parent / "boot-cerro.img", tools_dir / "boot-cerro.img") if p.is_file()),
        None,
    )
    if not base_uefi:
        ans = input("\nboot-cerro.img not found locally. Download latest UEFI from GitHub? [Y/n]: ").strip().lower()
        if ans in ("", "y", "yes", "д", "да"):
            files = fetch_latest_assets(UEFI_REPO, r"^boot-cerro\.img$", Path.cwd() / "downloads")
            base_uefi = files[0]
        else:
            entered = input("Path to boot-cerro.img: ").strip().strip('"')
            base_uefi = Path(entered)
            if not base_uefi.is_file():
                die(f"File not found: {base_uefi}")

    out_uefi = Path.cwd() / "boot-uefi-cerro.img"
    cmd = [sys.executable, str(sync_py), "--base", str(base_uefi), "--out", str(out_uefi)]
    if android_boot_img and android_boot_img.is_file():
        cmd += ["--boot", str(android_boot_img)]
    else:
        dt = input("Target Android security patch date (YYYY-MM, e.g. 2026-12): ").strip() or "2026-12"
        cmd += ["--date", dt]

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


def main() -> None:
    tools_dir = Path(__file__).resolve().parent
    require_tools()

    print("================================================================")
    print("  Nubia Z60 Ultra (cerro / NX721J) — Multiboot Auto-Installer")
    print("================================================================")
    print("  1) Dual-Boot WITH full userdata backup & restore (apps + data)")
    print("  2) Dual-Boot WITHOUT backup (clean wipe, choose GB for Arch)")
    print("  3) Full-Disk Arch Linux ARM (reclaim entire userdata)")
    print("  4) Sync patch-level & flash UEFI only (no repartitioning)")
    print("================================================================")
    mode = input("Select mode [1-4]: ").strip()
    if mode not in ("1", "2", "3", "4"):
        die("Invalid selection.")

    if mode == "4":
        boot_p = input("Path to Android boot.img (or leave empty to enter YYYY-MM): ").strip().strip('"')
        sync_and_flash_uefi(tools_dir, Path(boot_p) if boot_p else None)
        return

    wait_for_adb_recovery()
    slot = detect_active_slot_adb()
    disk, ud_num, ud_start, ud_end, total_mb, esp_num, arch_num = get_userdata_info()

    avail_gb = int((ud_end - ud_start) / 1000.0)
    print(f"\nDetected UFS LU0: {disk} ({total_mb/1000.0:.1f} GB total)")
    print(f"  userdata (#{ud_num}): {ud_start:.0f} MB .. {ud_end:.0f} MB (~{avail_gb} GB)")
    if esp_num or arch_num:
        print(f"  Existing extra partitions: esp=#{esp_num}, arch=#{arch_num}")

    if mode in ("1", "2"):
        arch_gb_s = input(f"\nHow many GB to allocate for Arch Linux ARM? (min {MIN_ARCH_GB}, max {avail_gb - MIN_ANDROID_GB - 1}) [64]: ").strip()
        arch_gb = int(arch_gb_s) if arch_gb_s else 64
        if arch_gb < MIN_ARCH_GB or arch_gb > avail_gb - MIN_ANDROID_GB - 1:
            die(f"Invalid size: {arch_gb} GB.")
        new_ud_end = ud_end - (arch_gb * 1000.0) - ESP_SIZE_MB
        esp_start = new_ud_end
        esp_end = esp_start + ESP_SIZE_MB
        arch_start = esp_end
        arch_end = ud_end
        print("\nPlanned partition layout:")
        print(f"  userdata : {ud_start:.0f} MB .. {new_ud_end:.0f} MB (~{(new_ud_end - ud_start)/1000.0:.1f} GB)")
        print(f"  esp      : {esp_start:.0f} MB .. {esp_end:.0f} MB ({ESP_SIZE_MB} MB FAT32)")
        print(f"  arch     : {arch_start:.0f} MB .. {arch_end:.0f} MB (~{arch_gb} GB ext4)")
    else:
        esp_start = ud_start
        esp_end = esp_start + ESP_SIZE_MB
        arch_start = esp_end
        arch_end = ud_end
        print("\nPlanned FULL-DISK Arch ARM layout (Android userdata will be removed!):")
        print(f"  esp      : {esp_start:.0f} MB .. {esp_end:.0f} MB ({ESP_SIZE_MB} MB FAT32)")
        print(f"  arch     : {arch_start:.0f} MB .. {arch_end:.0f} MB (~{(arch_end - arch_start)/1000.0:.1f} GB ext4)")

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

    # Unmount everything before repartitioning
    print("\n=== Repartitioning UFS LU0 ===")
    adb_shell("umount /data /sdcard /mnt/esp /tmp/cerro_esp /tmp/cerro_arch 2>/dev/null || true", check=False)

    # Remove old extra partitions if re-running
    for p in sorted([x for x in (arch_num, esp_num, ud_num) if x is not None], reverse=True):
        adb_shell(f"parted -s {disk} rm {p}", check=True)

    next_num = ud_num
    if mode in ("1", "2"):
        adb_shell(f"parted -s {disk} mkpart userdata ext4 {ud_start:.0f}MB {new_ud_end:.0f}MB", check=True)
        ud_dev = f"{disk}{next_num}"
        next_num += 1
        adb_shell(f"parted -s {disk} mkpart esp fat32 {esp_start:.0f}MB {esp_end:.0f}MB", check=True)
        adb_shell(f"parted -s {disk} set {next_num} esp on", check=True)
        esp_dev = f"{disk}{next_num}"
        next_num += 1
        adb_shell(f"parted -s {disk} mkpart arch ext4 {arch_start:.0f}MB {arch_end:.0f}MB", check=True)
        arch_dev = f"{disk}{next_num}"

        print("\n=== Formatting partitions ===")
        adb_shell(f"mke2fs -t ext4 -F {ud_dev} || make_f2fs -f {ud_dev}", check=True)
    else:
        adb_shell(f"parted -s {disk} mkpart esp fat32 {esp_start:.0f}MB {esp_end:.0f}MB", check=True)
        adb_shell(f"parted -s {disk} set {next_num} esp on", check=True)
        esp_dev = f"{disk}{next_num}"
        next_num += 1
        adb_shell(f"parted -s {disk} mkpart arch ext4 {arch_start:.0f}MB {arch_end:.0f}MB", check=True)
        arch_dev = f"{disk}{next_num}"
        print("\n=== Formatting partitions ===")

    adb_shell(f"mkfs.vfat -F 32 -n ESP {esp_dev}", check=True)
    adb_shell(f"mke2fs -t ext4 -L arch -F {arch_dev}", check=True)

    android_boot_img = dump_android_images_to_esp(esp_dev, slot) if mode in ("1", "2") else None

    if rootfs_path:
        install_arch_rootfs(arch_dev, esp_dev, rootfs_path)

    sync_and_flash_uefi(tools_dir, android_boot_img)

    if mode == "1":
        restore_userdata(backup_file)


if __name__ == "__main__":
    main()
