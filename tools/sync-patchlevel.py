#!/usr/bin/env python3
"""
Cross-platform (Windows / Linux / macOS) security patch level (os_ver) sync
and AVB re-signer for Nubia Z60 Ultra (cerro / NX721J) EDK2 UEFI.

No Linux or EDK2 rebuild required! Patches 4 bytes of os_version in the
ANDROID! header of boot-cerro.img and signs it with the bundled AOSP
avbtool.py + testkey_rsa2048.pem so TrustZone KeyMint accepts /data keys.
Works without openssl.

Usage:
  python3 sync-patchlevel.py --boot path/to/android_boot.img [--flash]
  python3 sync-patchlevel.py --date 2027-01 --android 17 [--flash]
  python3 sync-patchlevel.py   (interactive mode)
"""

import argparse
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

PARTITION_SIZE = 100663296  # 96 MiB (boot_a / boot_b on Nubia Z60 Ultra)


def encode_os_version(android_ver: str, patch_date: str) -> int:
    parts = [int(x) for x in android_ver.strip().split(".")]
    while len(parts) < 3:
        parts.append(0)
    maj, min_, pat = parts[0], parts[1], parts[2]
    yr_s, mo_s = patch_date.strip().split("-")
    yr = int(yr_s) - 2000
    mo = int(mo_s)
    if not (0 <= yr <= 127 and 1 <= mo <= 12):
        raise ValueError(f"Invalid patch date: {patch_date} (expected YYYY-MM)")
    return ((maj & 0x7F) << 25) | ((min_ & 0x7F) << 18) | ((pat & 0x7F) << 11) | ((yr & 0x7F) << 4) | (mo & 0xF)


def fmt_os_version(osv: int) -> str:
    maj = (osv >> 25) & 0x7F
    min_ = (osv >> 18) & 0x7F
    pat = (osv >> 11) & 0x7F
    yr = 2000 + ((osv >> 4) & 0x7F)
    mo = osv & 0xF
    return f"Android {maj}.{min_}.{pat}, patch {yr}-{mo:02d} (0x{osv:08x})"


def read_os_version(img_path: Path) -> int:
    with open(img_path, "rb") as f:
        hdr = f.read(64)
    if len(hdr) < 48 or hdr[:8] != b"ANDROID!":
        raise ValueError(f"Not a valid ANDROID! boot image: {img_path}")
    hdr_ver = struct.unpack("<I", hdr[40:44])[0]
    if hdr_ver >= 3:
        return struct.unpack("<I", hdr[16:20])[0]
    return struct.unpack("<I", hdr[44:48])[0]


def run_fastboot_flash(out_img: Path) -> None:
    fb = shutil.which("fastboot")
    if not fb:
        print("Error: 'fastboot' not found in PATH. Install Android platform-tools.")
        sys.exit(1)
    slot = "a"
    try:
        res = subprocess.run([fb, "getvar", "current-slot"], capture_output=True, text=True, timeout=10)
        for line in (res.stdout + "\n" + res.stderr).splitlines():
            if "current-slot:" in line:
                val = line.split("current-slot:")[-1].strip().lstrip("_")
                if val in ("a", "b"):
                    slot = val
    except Exception:
        pass
    print(f"Flashing {out_img} to boot_{slot} ...")
    subprocess.run([fb, "flash", f"boot_{slot}", str(out_img)], check=True)
    print("Flash complete!")


def main() -> None:
    tools_dir = Path(__file__).resolve().parent
    repo_dir = tools_dir.parent

    parser = argparse.ArgumentParser(description="Sync Android security patch level into Nubia Z60 Ultra UEFI image.")
    parser.add_argument("--base", type=Path, default=None, help="Path to unsigned boot-cerro.img")
    parser.add_argument("--out", type=Path, default=None, help="Output signed boot-uefi-cerro.img path")
    parser.add_argument("--boot", type=Path, default=None, help="Reference Android boot.img to copy os_ver from")
    parser.add_argument("--date", type=str, default=None, help="Target security patch date YYYY-MM (e.g. 2027-01)")
    parser.add_argument("--android", type=str, default="17.0.0", help="Target Android version (default: 17.0.0)")
    parser.add_argument("--keep", action="store_true", help="Keep os_ver of the base image, only sign it")
    parser.add_argument("--flash", action="store_true", help="Flash output image to active boot slot via fastboot")
    args = parser.parse_args()

    # Locate base boot-cerro.img
    base_candidates = [
        args.base,
        Path.cwd() / "boot-cerro.img",
        repo_dir / "boot-cerro.img",
        tools_dir / "boot-cerro.img",
    ]
    base_img = next((p for p in base_candidates if p and p.is_file()), None)
    if not base_img:
        print("boot-cerro.img not found automatically.")
        entered = input("Enter path to boot-cerro.img: ").strip().strip('"')
        base_img = Path(entered)
        if not base_img.is_file():
            sys.exit(f"File not found: {base_img}")

    out_img = args.out or (base_img.parent / "boot-uefi-cerro.img")
    avbtool = tools_dir / "avbtool.py"
    avbkey = tools_dir / "testkey_rsa2048.pem"
    for req in (avbtool, avbkey):
        if not req.is_file():
            sys.exit(f"Required file missing: {req}")

    # Determine target os_ver
    if args.boot:
        target_osv = read_os_version(args.boot)
    elif args.date:
        target_osv = encode_os_version(args.android, args.date)
    elif args.keep:
        target_osv = read_os_version(base_img)
    else:
        print("=== Nubia Z60 Ultra UEFI Patch-Level Sync ===")
        print(f"Base UEFI: {base_img}  [{fmt_os_version(read_os_version(base_img))}]")
        print("1) Copy os_ver from an Android boot.img")
        print("2) Enter security patch date manually (YYYY-MM)")
        choice = input("Select [1/2]: ").strip()
        if choice == "1":
            p = Path(input("Path to Android boot.img: ").strip().strip('"'))
            target_osv = read_os_version(p)
        else:
            dt = input("Security patch date (YYYY-MM, e.g. 2027-01): ").strip()
            av = input("Android version [17.0.0]: ").strip() or "17.0.0"
            target_osv = encode_os_version(av, dt)

    old_osv = read_os_version(base_img)
    print(f"Base UEFI: {fmt_os_version(old_osv)}")
    print(f"Target:    {fmt_os_version(target_osv)}")

    tmp_img = out_img.with_suffix(".img.tmp")
    data = bytearray(base_img.read_bytes())
    data[16:20] = struct.pack("<I", target_osv)
    tmp_img.write_bytes(data)

    cmd = [
        sys.executable,
        str(avbtool),
        "add_hash_footer",
        "--image", str(tmp_img),
        "--partition_name", "boot",
        "--partition_size", str(PARTITION_SIZE),
        "--algorithm", "SHA256_RSA2048",
        "--key", str(avbkey),
        "--salt", os.urandom(32).hex(),
    ]
    subprocess.run(cmd, check=True)
    shutil.move(str(tmp_img), str(out_img))
    print(f"Done! Signed UEFI saved to: {out_img}")

    do_flash = args.flash
    if not do_flash and not (args.boot or args.date or args.keep):
        ans = input("Flash to phone now via fastboot? [y/N]: ").strip().lower()
        do_flash = ans in ("y", "yes", "д", "да")

    if do_flash:
        run_fastboot_flash(out_img)


if __name__ == "__main__":
    main()
