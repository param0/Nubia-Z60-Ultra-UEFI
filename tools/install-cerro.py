#!/usr/bin/env python3
"""
Installer of Arch Linux ARM + EDK2 UEFI for Nubia Z60 Ultra (cerro / NX721J).
Runs on Windows, Linux and macOS; needs only Python 3.8+ and a USB cable.

How it is built to succeed on the first run:
  * everything is downloaded, verified (SHA-256) and prepared BEFORE the phone
    is touched; adb is downloaded automatically when it is missing;
  * no zstd / openssl / fastboot / Windows fastboot driver is needed: static
    aarch64 tools are pushed to Recovery and UEFI is written from Recovery;
  * a test reboot proves that Recovery comes back before anything is erased;
  * every image written to the phone is read back and compared;
  * if something breaks half-way, the next run continues from that point.

Everything (downloads, logs, backups) is kept in ~/cerro-install.
"""

from __future__ import annotations

import argparse
import hashlib
import http.client
import json
import locale
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import urllib.error
import urllib.request
import zipfile
import zlib
from datetime import datetime
from pathlib import Path

VERSION = "3.0"
UEFI_REPO = "param0/Nubia-Z60-Ultra-UEFI"
ARCH_REPO = "param0/Nubia-Z60-Ultra-ArchLinuxARM"
RAW_URL = f"https://raw.githubusercontent.com/{ARCH_REPO}/main/tools/"
PLATFORM_TOOLS_URL = "https://dl.google.com/android/repository/platform-tools-latest-{}.zip"

# Helpers next to this script. Whatever is missing is downloaded and checked against these sums.
HELPERS = {
    "bin/sgdisk-aarch64": "1ac8c34aa39a53b3f5062bf5e181b5969ca2020104f9bff2c977728b284307b5",
    "bin/tar-aarch64": "c5b1eb4e81d833f8033a0954d20a2b6f6c2f673be2c91f416b244e9367e1fe9f",
    "bin/zstd-aarch64": "9fbbff4751ab09bc5801b4711b00aa41658f4fb7dffd15da78fd729dc25312b9",
    "avbtool.py": "61dd40f10bd30ed4ca9562e77d53b46d960e0f79b57486a26f6863bb0a45404f",
    "sync-patchlevel.py": "d1c460bab55cb8adc34fba36def4a3df7c096616b0abd12fb23610cf9e96812c",
    "testkey_rsa2048.pem": "f1d5765a2bdfb92fb08aee021107c7ac1a7a3f590dafd853771c85375ef0fbd7",
}

DISK = "/dev/block/sda"
T = "/tmp/cerro"  # working directory in Recovery (tmpfs)
ESP_MIB = 512
MIN_ANDROID_GIB = 16
MIN_ARCH_GIB = 16
BOOT_SIZE = 96 * 1024 * 1024
USERDATA_GUID = "1B81E7E6-F50D-419B-A739-2AEEF8DA3335"
DEVICE_NAMES = ("cerro", "nx721j", "pq83a01")
SKIP_APPS = ("com.google.android.gms", "com.google.android.gsf", "com.android.vending")  # tied to the old installation
KEEP_APPS = ("com.android.providers.contacts", "com.android.providers.telephony", "com.android.providers.calendar")
MIB, GIB = 1024 ** 2, 1024 ** 3

RU = True
LOG = None


# --------------------------------------------------------------------------- output

def tr(ru: str, en: str) -> str:
    return ru if RU else en


def log(text: str) -> None:
    if LOG:
        LOG.write(f"{datetime.now():%H:%M:%S} {text}\n")
        LOG.flush()


def say(text: str = "") -> None:
    print(text, flush=True)
    log(text)


def step(text: str) -> None:
    say(f"\n=== {text}")


def progress(text: str, last: bool = False) -> None:
    if sys.stdout.isatty():
        print("\r" + text.ljust(76), end="\n" if last else "", flush=True)
    elif last:
        print(text, flush=True)
    if last:
        log(text)


class Fail(Exception):
    """An expected problem with a message for the user."""


def ask(prompt: str, default: str = "") -> str:
    try:
        ans = input(prompt).strip().strip('"').strip("'")
    except EOFError:
        ans = ""
    log(f"{prompt}{ans}")
    return ans or default


def yes(prompt: str, default: bool = True) -> bool:
    hint = "[Y/n]" if default else "[y/N]"
    ans = ask(f"{prompt} {hint}: ").lower()
    return default if not ans else ans in ("y", "yes", "д", "да")


# --------------------------------------------------------------------------- files and downloads

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(4 * MIB), b""):
            h.update(chunk)
    return h.hexdigest()


def need_space(path: Path, size: int) -> None:
    free = shutil.disk_usage(path).free
    if free < size:
        raise Fail(tr(f"Мало места на диске ({path}): нужно {size / GIB:.1f} ГБ, свободно {free / GIB:.1f} ГБ. "
                      "Другую папку можно указать так: --workdir ПУТЬ",
                      f"Not enough disk space in {path}: need {size / GIB:.1f} GB, free {free / GIB:.1f} GB. "
                      "Use --workdir PATH for another folder."))


def http_get(url: str, timeout: int = 30) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": f"cerro-installer/{VERSION}"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def download(url: str, dest: Path, size: int = 0, sha: str = "") -> Path:
    """Resumable download with retries; the file appears under its name only after the checksum matched."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    part = dest.with_name(dest.name + ".download")
    error = ""
    for attempt in range(1, 9):
        have = part.stat().st_size if part.exists() else 0
        if size and have > size:
            part.unlink()
            have = 0
        try:
            if not size or have < size:
                headers = {"User-Agent": f"cerro-installer/{VERSION}"}
                if have:
                    headers["Range"] = f"bytes={have}-"
                with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=60) as r:
                    if have and r.status != 206:
                        have = 0
                    total = size or have + int(r.headers.get("Content-Length") or 0)
                    start, began, shown = have, time.time(), 0.0
                    with open(part, "ab" if have else "wb") as out:
                        for chunk in iter(lambda: r.read(MIB), b""):
                            out.write(chunk)
                            have += len(chunk)
                            if time.time() - shown > 0.5:
                                shown = time.time()
                                speed = (have - start) / max(shown - began, 0.1)
                                pct = f"{have * 100 // total}%" if total else ""
                                progress(f"  {dest.name}: {have / MIB:.0f} / {total / MIB:.0f} MiB {pct}, {speed / MIB:.1f} MiB/s")
        except (OSError, http.client.HTTPException) as e:  # URLError and SSLError are OSError too
            error = str(e) or type(e).__name__
            log(f"download attempt {attempt}: {e!r}")
            if getattr(e, "code", 0) == 404:
                break
            # Python without root certificates (python.org build on macOS): curl has its own.
            if "CERTIFICATE" in error.upper() and shutil.which("curl"):
                subprocess.run(["curl", "-fL", "--retry", "5", "-C", "-", "-o", str(part), url])
        have = part.stat().st_size if part.exists() else 0
        if have and (not size or have == size):
            if sha and sha256_file(part) != sha:
                error = tr("не сошлась контрольная сумма", "checksum mismatch")
                part.unlink()
            else:
                os.replace(part, dest)
                progress(f"  {dest.name}: {have / MIB:.1f} MiB, OK", last=True)
                return dest
        if attempt < 8:
            progress(tr(f"  {dest.name}: обрыв ({error}), продолжаю…", f"  {dest.name}: interrupted ({error}), resuming…"), last=True)
            time.sleep(min(2 ** attempt, 20))
    raise Fail(tr(f"Не удалось скачать {url}\n  {error}\nЕсли GitHub не открывается, скачайте файл браузером "
                  f"(или через VPN) и положите в {dest.parent}",
                  f"Could not download {url}\n  {error}\nDownload it with a browser and put it into {dest.parent}"))


def release_files(repo: str, pattern: str) -> list[dict]:
    """Files of the latest release with checksums. Falls back to SHA256SUMS.txt when the API is limited."""
    try:
        rel = json.loads(http_get(f"https://api.github.com/repos/{repo}/releases/latest"))
        found = [{"name": a["name"], "url": a["browser_download_url"], "size": a.get("size") or 0,
                  "sha": (a.get("digest") or "").replace("sha256:", "")} for a in rel.get("assets", [])]
    except (OSError, ValueError) as e:
        log(f"release api: {e!r}")
        base = f"https://github.com/{repo}/releases/latest/download/"
        try:
            sums = http_get(base + "SHA256SUMS.txt").decode()
        except OSError as e2:
            raise Fail(tr(f"GitHub недоступен: {e2}\nПроверьте интернет или VPN и запустите ещё раз.",
                          f"GitHub is not reachable: {e2}\nCheck the connection and run again."))
        found = [{"name": n, "url": base + n, "size": 0, "sha": s}
                 for s, n in re.findall(r"^([0-9a-f]{64})\s+\*?(\S+)", sums, re.M)]
    found = sorted((f for f in found if re.search(pattern, f["name"])), key=lambda f: f["name"])
    if not found:
        raise Fail(tr(f"В последнем релизе {repo} нет нужного файла ({pattern}).",
                      f"The latest {repo} release has no file matching {pattern}."))
    return found


class Files:
    """Finds what is already on the computer and downloads the rest."""

    def __init__(self, work: Path, tools: Path):
        self.work, self.tools, self.dl = work, tools, work / "downloads"
        home = Path.home()
        self.places = [self.dl, Path.cwd(), Path.cwd() / "downloads", tools, tools.parent, work,
                       home / "Downloads", home / "Загрузки"]

    def get(self, f: dict) -> Path:
        for d in self.places:
            p = d / f["name"]
            try:
                if p.is_file() and (not f["size"] or p.stat().st_size == f["size"]):
                    if not f["sha"] or sha256_file(p) == f["sha"]:
                        say(tr(f"  {p.name}: уже есть ({p.parent})", f"  {p.name}: already here ({p.parent})"))
                        return p
            except OSError:
                pass
        need_space(self.work, f["size"] + 200 * MIB)
        return download(f["url"], self.dl / f["name"], f["size"], f["sha"])

    def helper(self, name: str) -> Path:
        """A file of tools/: the copy next to the script, otherwise a verified download."""
        want = HELPERS[name]
        near = [p for p in (self.tools / name, self.work / "tools" / name) if p.is_file()]
        for p in near:
            data = p.read_bytes()
            if not name.startswith("bin/"):
                data = data.replace(b"\r\n", b"\n")  # git autocrlf
            if hashlib.sha256(data).hexdigest() == want:
                return p
        try:
            return download(RAW_URL + name, self.work / "tools" / name, 0, want)
        except Fail:
            if near and not name.startswith("bin/"):  # edited by hand
                say(tr(f"  {near[0]}: файл изменён, беру как есть", f"  {near[0]}: modified, using it as is"))
                return near[0]
            raise

    def adb(self, given: str | None) -> str:
        exe = "adb.exe" if os.name == "nt" else "adb"
        spots = [given, shutil.which("adb")]
        for var in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
            if os.environ.get(var):
                spots.append(str(Path(os.environ[var]) / "platform-tools" / exe))
        home = Path.home()
        spots += [str(self.work / "platform-tools" / exe), str(home / "Android/Sdk/platform-tools" / exe),
                  str(home / "Library/Android/sdk/platform-tools" / exe),
                  str(home / "AppData/Local/Android/Sdk/platform-tools" / exe), "/opt/android-sdk/platform-tools/adb"]
        for s in spots:
            if s and Path(s).is_file():
                try:
                    out = subprocess.run([s, "version"], capture_output=True, text=True, timeout=20).stdout
                except (OSError, subprocess.SubprocessError):
                    continue
                m = re.search(r"^Version (\d+)", out, re.M)
                if m and int(m.group(1)) >= 30:
                    log(f"adb: {s} {m.group(0)}")
                    return s
        say(tr("adb не найден, скачиваю официальный пакет Google…", "adb not found, downloading the official Google package…"))
        system = {"nt": "windows"}.get(os.name) or ("darwin" if sys.platform == "darwin" else "linux")
        if system == "linux" and platform.machine() not in ("x86_64", "AMD64"):
            raise Fail(tr("Для этого процессора нет готового adb: установите пакет android-tools (adb).",
                          "Google has no adb for this CPU: install the android-tools (adb) package."))
        z = download(PLATFORM_TOOLS_URL.format(system), self.dl / f"platform-tools-{system}.zip")
        with zipfile.ZipFile(z) as f:
            f.extractall(self.work)
        adb = self.work / "platform-tools" / exe
        if os.name != "nt":
            adb.chmod(0o755)
        return str(adb)


# --------------------------------------------------------------------------- the part that runs on the phone

PHONE_SH = r"""#!/system/bin/sh
# Runs in Recovery. Every command ends with exit code 0 or prints FAIL: reason.
export PATH=/tmp/cerro/bin:/sbin:/system/bin:/vendor/bin:$PATH LC_ALL=C
T=/tmp/cerro; A=$T/arch; E=$T/esp; D=/dev/block/sda; B=/dev/block/by-name; S=$A/.cerro-install
die() { echo "FAIL: $*"; exit 1; }
zero() { dd if=/dev/zero of=$1 bs=1048576 count=$2 conv=notrunc 2>/dev/null; sync; }

probe() {
    echo "uid=$(id -u)"
    echo "names=$(getprop ro.product.device) $(getprop ro.build.product) $(getprop ro.product.vendor.device) $(getprop ro.product.model) $(getprop ro.product.board)"
    echo "booted=$(getprop sys.boot_completed)"
    s=$(getprop ro.boot.slot_suffix)
    [ -n "$s" ] || s=$(cat /proc/cmdline /proc/bootconfig 2>/dev/null | tr ' ' '\n' | sed -n 's/.*androidboot.slot_suffix *= *"*\(_[ab]\).*/\1/p' | head -n 1)
    echo "slot=$s"
    echo "ram_kb=$(sed -n 's/^MemTotal: *\([0-9]*\).*/\1/p' /proc/meminfo)"
    echo "battery=$(cat /sys/class/power_supply/battery/capacity 2>/dev/null)"
    echo "disk=$([ -b $D ] && blockdev --getsize64 $D)"
    echo "boot_size=$(blockdev --getsize64 $B/boot$s 2>/dev/null)"
    m=; for c in dd mount umount mountpoint blockdev readlink sha256sum mke2fs stat find chown chmod setsid mkfifo tee od cmp sort head cut; do command -v $c >/dev/null || m="$m $c"; done
    command -v mkfs.fat >/dev/null || command -v mkfs.vfat >/dev/null || command -v newfs_msdos >/dev/null || m="$m mkfs.fat"
    for f in ext4 vfat; do grep -qw $f /proc/filesystems || m="$m $f-driver"; done
    echo "missing=$m"
    mountpoint -q /metadata || { mkdir -p /metadata; mount -t f2fs $B/metadata /metadata || mount -t ext4 $B/metadata /metadata; } 2>/dev/null
    echo "snapshots=$(ls /metadata/ota/snapshots 2>/dev/null | wc -l | tr -d ' ')"
    echo "boot_id=$(cat /proc/sys/kernel/random/boot_id)"
}

# Whatever sits on a partition: itself, device-mapper and loop devices above it.
above() {
    n=${1##*/}; echo $1
    for h in /sys/class/block/$n/holders/*; do [ -e $h ] && above /dev/block/${h##*/}; done
    for l in /sys/block/loop*/loop/backing_file; do
        [ -e $l ] || continue
        [ "$(readlink -f "$(cat $l)")" = "$1" ] && { l=${l#/sys/block/}; echo /dev/block/${l%%/*}; }
    done
}

release() {  # release sdaN... : unmount and detach everything that uses these partitions
    sync; cd /
    for p in "$@"; do
        for d in $(above $D$p); do
            r=$(readlink -f $d)
            for try in 1 2 3; do
                while read -r src dst rest; do [ "$(readlink -f "$src" 2>/dev/null)" = "$r" ] && echo "$dst"; done < /proc/mounts > $T/m
                [ -s $T/m ] || break
                sort -r $T/m | while read -r m; do umount "$m" 2>/dev/null || { [ $try = 3 ] && umount -l "$m" 2>/dev/null; }; done
            done
            case $r in *loop*) losetup -d $r 2>/dev/null;; esac
        done
    done
    command -v dmctl >/dev/null && dmctl delete userdata 2>/dev/null
    return 0
}

ktable() {  # partitions as the kernel sees them, in 512-byte units
    for d in /sys/class/block/sda[0-9]*; do echo "${d##*/} $(cat $d/start) $(cat $d/size)"; done
}

ready() {  # ready N START SIZE ... : the kernel uses the new table and nothing holds the partitions
    while [ $# -gt 0 ]; do
        d=/sys/class/block/sda$1
        [ "$(cat $d/start 2>/dev/null) $(cat $d/size 2>/dev/null)" = "$2 $3" ] || return 1
        [ -b $D$1 ] || return 1
        [ "$(above $D$1 | wc -l)" -eq 1 ] || return 1
        shift 3
    done
}

forget_data() {  # forget_data [sdaN] : drop the old /data together with its metadata key
    rm -rf /metadata/vold/metadata_encryption 2>/dev/null; sync
    [ -z "$1" ] || zero $D$1 16
}

# EDK2 refuses FAT32 with fewer than 65525 clusters. By default mkfs.fat makes 32 KiB clusters on UFS (sector 4096),
# so UEFI could not read a 512 MiB ESP at all: neither Linux nor Android nor Recovery appeared in its menu.
bpb() { od -An -tu$2 -j $1 -N $2 $D$p | tr -d ' '; }
esp_ok() {
    p=$1; [ "$(bpb 510 2)" = 43605 ] || return 1
    [ "$(bpb 22 2)" = 0 ] || return 0  # FAT16
    [ $(( ($(bpb 32 4) - $(bpb 14 2) - $(bpb 16 1) * $(bpb 36 4)) / $(bpb 13 1) )) -ge 65525 ]
}

fmt_esp() {
    release $1; zero $D$1 4; c=$((4096 / $(blockdev --getss $D)))
    { mkfs.fat -F 32 -s $c -n ESP $D$1 || mkfs.vfat -F 32 -s $c -n ESP $D$1 || newfs_msdos -F 32 -c $c -L ESP $D$1; } >$T/log 2>&1 ||
        { cat $T/log; die "mkfs.fat $D$1"; }
    sync; esp_ok $1 || die "UEFI would not read this ESP"
}

sums() { (cd $1 && find . -type f -exec sha256sum {} + | sort); }

fix_esp() {  # the same files on a file system that UEFI can read
    mnt esp $1; rm -rf $T/keep; cp -r $E $T/keep && sums $E > $T/s1 && sums $T/keep | cmp - $T/s1 || die "copy of ESP"
    umnt; fmt_esp $1; mnt esp $1; cp -r $T/keep/. $E/; umnt; mnt esp $1
    sums $E | cmp - $T/s1 || die "ESP was written with errors, its files are in $T/keep"
    rm -rf $T/keep; umnt
}

fmt_arch() {
    unpacking && { kill -9 -$(cat $T/unpack.pid); sleep 1; }  # left by an interrupted run
    release $1; zero $D$1 4
    mke2fs -F -t ext4 -b 4096 -O ^orphan_file,^metadata_csum_seed -L archroot $D$1 >$T/log 2>&1 ||
    mke2fs -F -t ext4 -b 4096 -L archroot $D$1 >$T/log 2>&1 || { cat $T/log; die "mke2fs $D$1"; }
}

mnt() {  # mnt esp|arch N
    case $1 in esp) p=$E; t=vfat;; *) p=$A; t=ext4;; esac
    mkdir -p $p; mountpoint -q $p && return 0
    mount -t $t -o noatime $D$2 $p 2>$T/log || { cat $T/log; die "mount $D$2"; }
}

umnt() { cd /; sync; for p in $E $A; do mountpoint -q $p && { umount $p || die "umount $p"; }; done; return 0; }

sum() { [ -e "$1" ] || die "no $1"; if [ -n "$2" ]; then head -c $2 "$1"; else cat "$1"; fi | sha256sum | cut -c1-64; }

copy() {  # copy SRC DST : dd and compare what was really written
    mkdir -p "${2%/*}"; dd if="$1" of="$2" bs=1048576 2>$T/log || { cat $T/log; die "copy $1"; }
    sync; echo 3 > /proc/sys/vm/drop_caches
    [ "$(sum "$1")" = "$(sum "$2")" ] || die "$2 differs from $1"
}

flash() {  # flash FILE PARTITION
    n=$(stat -c %s "$1"); [ $n -le $(blockdev --getsize64 $B/$2) ] || die "$1 is larger than $2"
    blockdev --setrw $B/$2 2>/dev/null
    dd if="$1" of=$B/$2 bs=1048576 conv=notrunc 2>$T/log || { cat $T/log; die "write $2"; }
    sync; echo 3 > /proc/sys/vm/drop_caches
    [ "$(sum "$1")" = "$(sum $B/$2 $n)" ] || die "$2 was written with errors"
}

slot_ok() {  # is the slot marked successful? (bit 54 of the GPT attributes, only read here)
    p=$(readlink -f $B/boot$1); d=${p%%[0-9]*}
    f=$(sgdisk -i ${p#$d} $d | sed -n 's/^Attribute flags: *//p' | cut -c3-4)
    [ -n "$f" ] && [ $((0x$f & 0x40)) -ne 0 ]
}

unpacking() { [ -s $T/unpack.pid ] && kill -0 $(cat $T/unpack.pid) 2>/dev/null; }

start() {  # detached from adb: a loose cable does not break it; a second call does no harm
    unpacking && return 0
    rm -f $T/unpack.*; setsid sh $T/phone.sh unpack </dev/null >$T/unpack.log 2>&1 &
    sleep 1; [ -s $T/unpack.pid ] || die "unpack did not start"
}

status() { unpacking && echo busy || echo idle; cat $T/unpack.rc 2>/dev/null || echo none; df -k $A | tail -n 1; }

unpack() {  # the result goes to $T/unpack.rc
    echo $$ > $T/unpack.pid; set -o pipefail
    case "$(head -c 4 $S/part000 | od -An -tx1 | tr -d ' \n')" in
        28b52ffd) z="zstd -dc --long=31";; 1f8b*) z="gzip -dc";; *) z=cat;;
    esac
    cat $S/part* | $z | tar -xpf - -C $A --numeric-owner --xattrs --xattrs-include='*' --exclude='./.cerro-install'
    r=$?; sync; echo $r > $T/unpack.rc
}

id_of() { sed -n "s/^$2:[^:]*:\([0-9]*\):.*/\1/p" $A/etc/$1 | head -n 1; }

own() {  # own USER GROUP MODE PATH [-R]
    [ -e "$A/$4" ] || return 0
    u=$(id_of passwd $1); g=$(id_of group $2); [ -n "$u" ] && [ -n "$g" ] || return 0
    chown -h $5 $u:$g "$A/$4"
    [ "$3" = - ] || chmod $3 "$A/$4"  # after chown: it drops setuid
}

fixup() {
    [ -x $A/usr/lib/systemd/systemd ] && [ -s $A/etc/passwd ] || die "this archive is not an Arch root filesystem"
    rm -rf $S
    for d in proc sys dev run tmp mnt boot/efi; do mkdir -p $A/$d; done; chmod 1777 $A/tmp
    # v2.0.0 was packed with every file owned by root: no session could write to its home.
    if [ -d $A/home/alarm ] && [ "$(stat -c %u $A/home/alarm)" = 0 ]; then
        echo "owners=fixed"
        own alarm alarm - home/alarm -R
        own root dbus 4110 usr/lib/dbus-daemon-launch-helper
        own root polkitd 750 etc/polkit-1/rules.d
        own root tty 2755 usr/bin/wall
        own root tty 2755 usr/bin/write
        own root ftp 555 srv/ftp
        own root games 775 var/games
        own root utmp 664 var/log/wtmp
        own root utmp 664 var/log/lastlog
        own root utmp 660 var/log/btmp
        own root systemd-journal 2755 var/log/journal
        own sddm sddm - var/lib/sddm -R
        own colord colord - var/lib/colord -R
        own geoclue geoclue - var/lib/geoclue -R
        own uuidd uuidd 2775 var/lib/libuuid
        own tss tss 2775 var/lib/tpm2-tss/system/keystore
        own systemd-timesync systemd-timesync - var/lib/systemd/timesync -R
        own systemd-network systemd-network - var/lib/systemd/network -R
        for c in "cap_setuid+ep newuidmap" "cap_setgid+ep newgidmap"; do
            set -- $c; [ -e $A/usr/bin/$2 ] && chroot $A /usr/bin/setcap $1 /usr/bin/$2 2>/dev/null
        done
    fi
    # Leftovers of the phone the image was taken from.
    rm -rf $A/var/lib/systemd/coredump/* $A/var/lib/NetworkManager/seen-bssids $A/var/lib/NetworkManager/timestamps \
        $A/var/lib/NetworkManager/secret_key $A/var/lib/NetworkManager/*.lease
    grep -q 'PARTLABEL=archroot' $A/etc/fstab 2>/dev/null || printf 'PARTLABEL=archroot / ext4 rw,relatime 0 1\nPARTLABEL=esp /boot/efi vfat rw,relatime,umask=0077,nofail 0 2\n' > $A/etc/fstab
    return 0
}

esp_linux() {  # boot loader, kernel, device tree and boot entry
    src=$A/boot/efi; l=$E/EFI/linux; mkdir -p $l $E/loader/entries
    if ls $src/EFI/linux/* >/dev/null 2>&1; then
        for f in $src/EFI/linux/*; do copy $f $l/${f##*/}; done
    fi
    [ -s $l/bootaa64.efi ] || [ -s $l/grubaa64.efi ] || copy $A/usr/lib/systemd/boot/efi/systemd-bootaa64.efi $l/bootaa64.efi
    ls $src/loader/entries/*.conf >/dev/null 2>&1 && cp -r $src/loader/. $E/loader/
    if [ ! -s $l/grubaa64.efi ] && ! ls $E/loader/entries/*.conf >/dev/null 2>&1; then
        # v2.0.0 has no entry at all: systemd-boot had nothing to start.
        o="root=PARTLABEL=archroot rw rootwait efi=noruntime pd_ignore_unused clk_ignore_unused fw_devlink=on deferred_probe_timeout=60 console=tty0 fbcon=font:TER16x32"
        printf 'default arch.conf\ntimeout 3\nconsole-mode keep\neditor no\n' > $E/loader/loader.conf
        printf 'title      Arch Linux ARM (Nubia Z60 Ultra)\nlinux      /EFI/linux/Image\ndevicetree /EFI/linux/sm8650-nubia-cerro.dtb\noptions    %s\n' "$o msm.fbdev=0 consoleblank=0 usbcore.autosuspend=-1" > $E/loader/entries/arch.conf
        printf 'title      Arch Linux ARM (debug)\nlinux      /EFI/linux/Image\ndevicetree /EFI/linux/sm8650-nubia-cerro.dtb\noptions    %s\n' "$o ignore_loglevel loglevel=7" > $E/loader/entries/arch-debug.conf
        echo "entry=created"
    fi
    for c in $E/loader/entries/*.conf; do
        [ -e $c ] || continue
        for f in $(sed -n 's/^\(linux\|initrd\|devicetree\|efi\)[ \t][ \t]*\([^ \t\r]*\).*/\2/p' $c); do [ -s $E$f ] || die "${c##*/}: no $f on ESP"; done
    done
    rm -rf $src/EFI $src/loader; sync
}

check_fs() {  # check_fs ESP ARCH
    fsck.fat -n $D$1 >$T/log 2>&1 || [ $? -eq 127 ] || { cat $T/log; die "ESP check"; }
    e2fsck -fp $D$2 >$T/log 2>&1; [ $? -le 1 ] || { cat $T/log; die "archroot check"; }
}

# --- Android data -----------------------------------------------------------------------------
appdir() { for d in data user/0; do [ -d /data/$d/com.android.settings ] && { echo $d; return; }; done; }

data_info() {
    a=$(appdir); echo "apps=$a"; echo "media=$([ -d /data/media/0/Android ] && echo 1)"
    echo "used_kb=$(df -k /data 2>/dev/null | tail -n 1 | tr -s ' ' | cut -d' ' -f3)"
}

backup() {  # tar to stdout; exit code and checksum are left in $T
    a=$(appdir); rm -f $T/h $T/bk.*; mkfifo $T/h; sha256sum < $T/h > $T/bk.sha & j=$!
    set --; for d in app $a user_de/0 adb media/0; do [ -d /data/$d ] && set -- "$@" $d; done
    { tar -cf - -C /data --numeric-owner --exclude="$a/*/cache" --exclude="$a/*/code_cache" --exclude='user_de/0/*/cache' \
        --exclude='user_de/0/*/code_cache' --exclude='media/0/Android/data/*/cache' "$@" 2>$T/bk.err; echo $? > $T/bk.rc; } | tee $T/h
    wait $j
}

restore_prep() {  # folders in $T/want -> $T/list (what to unpack) and $T/own (whom it belongs to)
    a=$(appdir); [ -n "$a" ] || die "/data is locked"
    : > $T/list; : > $T/own
    while read -r d; do
        [ -n "$d" ] && [ -d /data/$d ] || continue  # the app was not installed
        echo "$d" >> $T/list; echo "$d $(stat -c '%u %C' /data/$d)" >> $T/own
    done < $T/want
    echo "appdir=$a"; echo "count=$(grep -c "^$a/" $T/list)"
}

restore() {  # restore SIZE : the archive comes to stdin; adb kills this script when stdin is closed, so count the bytes
    rm -f $T/h $T/rs.*; mkfifo $T/h; sha256sum < $T/h > $T/rs.sha & j=$!
    head -c $1 | tee $T/h | tar -xpf - -C /data --numeric-owner -T $T/list 2>$T/rs.err; echo $? > $T/rs.rc
    wait $j
    while read -r d u c; do
        find /data/$d -maxdepth 1 -mindepth 1 ! -name cache ! -name code_cache -exec chown -hR $u:$u {} + -exec chcon -hR $c {} +
        chown $u:$u /data/$d; chcon $c /data/$d
    done < $T/own
    while read -r d u c; do  # Android/data and Android/obb belong to the apps, not to media_rw
        [ $d = media/0 ] && continue
        for k in data:1078 obb:1079; do q=/data/media/0/Android/${k%:*}/${d##*/}; [ -d $q ] && chown -hR $u:${k#*:} $q; done
    done < $T/own
    sync; echo done > $T/rs.done
}

c=$1; shift; $c "$@"
"""


# --------------------------------------------------------------------------- adb

class Phone:
    def __init__(self, adb: str, files: Files, serial: str | None):
        self.adb, self.files, self.serial = adb, files, serial
        self.boot_id = ""

    def cmd(self, *args: str) -> list[str]:
        return [self.adb] + (["-s", self.serial] if self.serial else []) + list(args)

    def raw(self, *args: str, timeout: int = 60) -> subprocess.CompletedProcess:
        try:
            r = subprocess.run(self.cmd(*args), capture_output=True, stdin=subprocess.DEVNULL, timeout=timeout)
        except subprocess.TimeoutExpired:
            r = subprocess.CompletedProcess(args, 124, b"", b"timeout")
        r.stdout = r.stdout.decode("utf-8", "replace").replace("\r\n", "\n")
        r.stderr = r.stderr.decode("utf-8", "replace").replace("\r\n", "\n")
        log(f"adb {' '.join(args)[:300]} -> {r.returncode} {(r.stdout + r.stderr).strip()[-1500:]}")
        return r

    def sh(self, line: str, check: bool = True, timeout: int = 120) -> str:
        """Shell command; its exit code is printed by the phone, so old adbd versions work too."""
        for attempt in range(4):
            r = self.raw("shell", line + "; echo __rc=$?", timeout=timeout)
            m = re.search(r"__rc=(\d+)\s*$", r.stdout)
            if m:
                out = r.stdout[:m.start()].strip()
                if check and m.group(1) != "0":
                    raise Fail(tr("Ошибка на телефоне", "Phone reported an error") + f": {out[-800:] or line}")
                return out
            if r.returncode == 124:
                break
            time.sleep(3)  # USB hiccup: every command here may safely run twice
        raise Fail(tr("Связь с телефоном прервалась. Проверьте кабель и запустите установщик ещё раз.",
                      "Lost connection to the phone. Check the cable and run the installer again."))

    def do(self, line: str, check: bool = True, timeout: int = 300) -> str:
        """A command of PHONE_SH."""
        return self.sh(f"sh {T}/phone.sh {line}", check, timeout)

    def push(self, src: Path, dst: str, verify: bool = True, show: bool = False) -> None:
        size = src.stat().st_size
        local = sha256_file(src) if verify else ""
        for attempt in range(1, 4):
            stop = threading.Event()
            if show:
                threading.Thread(target=self._watch, args=(dst, size, src.name, stop), daemon=True).start()
            r = self.raw("push", str(src), dst, timeout=max(120, size // (MIB // 2)))
            stop.set()
            if r.returncode == 0 and (not verify or self.do(f"sum '{dst}' {size}", False, 600) == local):
                if show:
                    progress(f"  {src.name}: {size / MIB:.0f} MiB, OK", last=True)
                return
            say(tr(f"  {src.name}: передалось с ошибкой, повторяю ({attempt}/3)", f"  {src.name}: transfer error, retrying ({attempt}/3)"))
            time.sleep(3)
        raise Fail(tr(f"Не удалось передать {src.name}. Возьмите другой кабель или порт USB (лучше прямо в материнскую плату).",
                      f"Could not transfer {src.name}. Try another cable or USB port."))

    def _watch(self, dst: str, size: int, name: str, stop: threading.Event) -> None:
        while not stop.wait(3):
            r = self.raw("shell", f"stat -c %s '{dst}'", timeout=20)
            if r.stdout.strip().isdigit() and not stop.is_set():
                done = int(r.stdout)
                progress(f"  {name}: {done / MIB:.0f} / {size / MIB:.0f} MiB {done * 100 // size}%")

    def pull(self, src: str, dst: Path) -> Path:
        """Reads a file or a partition; the copy is compared with the phone."""
        dst.parent.mkdir(parents=True, exist_ok=True)
        want = self.do(f"sum '{src}'", timeout=300)
        for _ in range(3):
            with open(dst, "wb") as f:
                subprocess.run(self.cmd("exec-out", f"cat '{src}'"), stdout=f, stdin=subprocess.DEVNULL, timeout=600)
            if sha256_file(dst) == want:
                return dst
            time.sleep(2)
        raise Fail(tr(f"Не удалось прочитать {src} с телефона без ошибок.", f"Could not read {src} from the phone."))

    def state(self) -> tuple[str, str]:
        r = self.raw("devices", timeout=30) if not self.serial else None
        if self.serial:
            r = subprocess.run([self.adb, "devices"], capture_output=True, text=True, timeout=30)
        rows = [l.split(None, 1) for l in r.stdout.splitlines()[1:] if l.strip() and "\t" in l]
        rows = [(a, b.strip()) for a, b in rows if not self.serial or a == self.serial]
        if not rows:
            return "", ""
        if len(rows) > 1:
            say(tr("Подключено несколько устройств:", "Several devices are connected:"))
            for i, (a, b) in enumerate(rows, 1):
                say(f"  {i}) {a} ({b})")
            n = ask(tr("Номер телефона Z60 Ultra: ", "Number of the Z60 Ultra: "), "1")
            rows = [rows[int(n) - 1 if n.isdigit() and 0 < int(n) <= len(rows) else 0]]
        return rows[0]

    def wait(self, what: str = "recovery", timeout: int = 0, new_boot: bool = False) -> None:
        """Waits for the phone in Recovery (or Android) and explains what is wrong while waiting."""
        began, told, asked = time.time(), set(), False

        def tell(key: str, text: str) -> None:
            if key not in told:
                told.add(key)
                say(text)

        while True:
            serial, st = self.state()
            spent = time.time() - began
            if st == "unauthorized":
                tell(st, tr("  Разрешите отладку на экране телефона.", "  Allow USB debugging on the phone screen."))
            elif st.startswith("no permissions"):
                tell(st, tr("  Нет прав на USB. Установите пакет android-udev (android-sdk-platform-tools-common в Debian/Ubuntu) и переподключите кабель.",
                            "  No USB permissions. Install android-udev (android-sdk-platform-tools-common on Debian/Ubuntu) and reconnect the cable."))
            elif st == "sideload":
                tell(st, tr("  Телефон в режиме sideload: выйдите из него в главное меню Recovery.", "  The phone is in sideload mode: go back to the Recovery main menu."))
            elif st == "offline":
                self.raw("reconnect", "offline", timeout=20)
            elif st in ("recovery", "device"):
                self.serial = serial
                r = self.raw("shell", "cat /proc/sys/kernel/random/boot_id; if [ -e /system/bin/recovery ] || [ -e /sbin/recovery ]; then echo rec; elif [ \"$(getprop sys.boot_completed)\" = 1 ]; then echo android; fi", timeout=20)
                rows = r.stdout.split()
                if rows and not (new_boot and rows[0] == self.boot_id):
                    recovery, android = st == "recovery" or "rec" in rows, "android" in rows and st == "device"
                    if (what == "android" and android) or (what == "recovery" and recovery):
                        self.boot_id = rows[0]
                        return
                    if what == "recovery" and android and not asked:
                        asked = True
                        say(tr("  Телефон сейчас в Android, а нужен Recovery (AERA / TWRP / OrangeFox).",
                               "  The phone runs Android, but Recovery (AERA / TWRP / OrangeFox) is needed."))
                        if yes(tr("  Перезагрузить его в Recovery?", "  Reboot it to Recovery?")):
                            self.raw("reboot", "recovery")
            elif spent > 20 and not new_boot:
                tell("none", tr("  Телефон не виден. Загрузите его в Recovery (AERA / TWRP / OrangeFox) и подключите кабелем для передачи данных.\n"
                                "  Windows: в Диспетчере устройств он должен быть как «ADB Interface»; если нет — установите Google USB Driver.",
                                "  The phone is not visible. Boot it into Recovery (AERA / TWRP / OrangeFox) and use a data cable.\n"
                                "  Windows: Device Manager must show \"ADB Interface\"; otherwise install Google USB Driver."))
            if new_boot and spent > 75:
                tell("menu", tr("  Долго нет ответа. Если на экране меню UEFI — выберите Recovery, если просит пароль — нажмите «Отмена».",
                                "  Still waiting. If the UEFI menu is shown choose Recovery; if a password is asked press Cancel."))
            if timeout and spent > timeout:
                raise Fail(tr("Телефон не вернулся в Recovery.", "The phone did not come back to Recovery."))
            time.sleep(2)

    def toolkit(self) -> None:
        """Pushes PHONE_SH and the static tools (needed again after every reboot: /tmp is in RAM)."""
        self.sh(f"mkdir -p {T}/bin")
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "phone.sh"
            p.write_bytes(PHONE_SH.encode())
            self.push(p, f"{T}/phone.sh", verify=False)
        for name in ("sgdisk", "tar", "zstd"):
            self.push(self.files.helper(f"bin/{name}-aarch64"), f"{T}/bin/{name}")
        self.sh(f"chmod 755 {T}/bin/* && {T}/bin/sgdisk --version && {T}/bin/tar --version && {T}/bin/zstd --version")

    def reboot_recovery(self) -> None:
        self.raw("reboot", "recovery", timeout=30)
        time.sleep(5)
        self.wait("recovery", timeout=420, new_boot=True)
        self.sh("i=0; while [ ! -e /dev/block/by-name/super ] && [ $i -lt 60 ]; do sleep 1; i=$((i+1)); done; sleep 3", timeout=90)
        self.toolkit()

    def props(self, text: str) -> dict:
        return dict(l.split("=", 1) for l in text.splitlines() if "=" in l)


# --------------------------------------------------------------------------- partition table

def parse_gpt(out: str) -> dict:
    """`sgdisk -p` -> geometry; works for any capacity."""
    def num(rx: str, default: int = 0) -> int:
        m = re.search(rx, out, re.I)
        return int(m.group(1)) if m else default

    parts = {}
    for l in out.splitlines():
        m = re.match(r"^\s*(\d+)\s+(\d+)\s+(\d+)\s+\S+\s+\S+\s+[0-9A-F]{4}(?:\s+(.*))?$", l)
        if m:
            parts[int(m.group(1))] = {"num": int(m.group(1)), "start": int(m.group(2)), "end": int(m.group(3)),
                                      "name": (m.group(4) or "").strip()}
    return {"sector": num(r"sector size[^:]*:\s*(\d+)", 4096), "total": num(r"Disk \S+: (\d+) sectors"),
            "last": num(r"last usable sector is (\d+)"), "max": num(r"holds up to (\d+)", 128), "parts": parts}


def region(gpt: dict) -> dict:
    """The part of the disk that belongs to userdata / esp / archroot."""
    names = {"userdata": "userdata", "esp": "esp", "efi": "esp",
             "archroot": "arch", "arch": "arch", "linux": "arch", "archlinux": "arch"}
    own: dict = {}
    for p in gpt["parts"].values():
        k = names.get(p["name"].lower())
        if k:
            if k in own:
                raise Fail(tr(f"На диске два раздела «{p['name']}» — разметка изменена вручную, продолжать опасно.",
                              f"Two partitions named {p['name']}: the layout was changed by hand, refusing."))
            own[k] = p
    if not own or not gpt["last"]:
        raise Fail(tr("Не нашёл раздел userdata.", "userdata partition not found."))
    start, end = min(p["start"] for p in own.values()), gpt["last"]
    mine = {p["num"] for p in own.values()}
    for p in gpt["parts"].values():
        if p["num"] not in mine and p["end"] >= start:
            raise Fail(tr(f"Среди разделов установщика лежит посторонний раздел №{p['num']} «{p['name']}». "
                          "Удалите его сами, если он не нужен: автоматически чужое не стираю.",
                          f"An unknown partition #{p['num']} ({p['name']}) is inside the area to repartition. "
                          "Remove it yourself if you do not need it."))
    return {"own": own, "start": start, "end": end, "first": min(mine)}


def make_plan(gpt: dict, reg: dict, arch_gib: int) -> list[dict]:
    """New partitions, 1 MiB aligned. arch_gib == 0: no Android, everything goes to Arch."""
    sec = gpt["sector"]
    al = MIB // sec
    esp = ESP_MIB * al
    n, end = reg["first"], reg["end"]
    if arch_gib:
        a = (end + 1 - arch_gib * GIB // sec) // al * al
        rows = [("userdata", reg["start"], a - esp - 1), ("esp", a - esp, a - 1), ("archroot", a, end)]
    else:
        e = -(-reg["start"] // al) * al
        rows = [("esp", e, e + esp - 1), ("archroot", e + esp, end)]
    plan = [{"num": n + i, "name": r[0], "start": r[1], "end": r[2]} for i, r in enumerate(rows)]
    taken = {p["num"] for p in gpt["parts"].values()} - {p["num"] for p in reg["own"].values()}
    if any(p["num"] in taken or p["num"] > gpt["max"] for p in plan) or any(p["end"] <= p["start"] for p in plan):
        raise Fail(tr("Не получается уложить новую разметку в таблицу разделов.", "The new layout does not fit the partition table."))
    return plan


def same_layout(gpt: dict, plan: list[dict]) -> bool:
    return all(gpt["parts"].get(p["num"]) == p for p in plan)


# --------------------------------------------------------------------------- boot images

def image_kind(path: Path) -> str:
    """'android' (real boot.img), 'uefi' (our EDK2 image) or 'unknown'."""
    with open(path, "rb") as f:
        head = f.read(4096)
        if head[:8] != b"ANDROID!":
            return "unknown"
        ksize, version = struct.unpack("<I", head[8:12])[0], struct.unpack("<I", head[40:44])[0]
        kernel = f.read(min(ksize, 64 * MIB))
    if kernel[:2] == b"\x1f\x8b":
        try:
            kernel = zlib.decompressobj(31).decompress(kernel)
        except zlib.error:
            pass
    if b"_FVH" in kernel:  # EDK2 firmware volume
        return "uefi"
    return "android" if version >= 3 and ksize > 4 * MIB else "unknown"


# --------------------------------------------------------------------------- the installer

class Installer:
    def __init__(self, args: argparse.Namespace, work: Path):
        self.a, self.work = args, work
        self.files = Files(work, Path(__file__).resolve().parent)
        self.phone: Phone | None = None
        self.info: dict = {}
        self.erased = False

    # state of an unfinished installation
    @property
    def state_file(self) -> Path:
        return self.work / f"state-{re.sub(r'[^A-Za-z0-9]', '_', self.phone.serial)}.json"

    def save(self, state: dict) -> None:
        tmp = self.state_file.with_suffix(".tmp")
        tmp.write_text(json.dumps(state, indent=1), encoding="utf-8")
        os.replace(tmp, self.state_file)

    def connect(self) -> None:
        if not self.phone:
            self.phone = Phone(self.files.adb(self.a.adb), self.files, self.a.serial)
        step(tr("Жду телефон в Recovery", "Waiting for the phone in Recovery"))
        self.phone.wait("recovery")
        self.phone.toolkit()
        self.info = i = self.phone.props(self.phone.do("probe"))
        if i["uid"] != "0":
            raise Fail(tr("У adb нет прав root. Нужен AERA, TWRP или OrangeFox — штатный Recovery не подойдёт.",
                          "adb has no root. AERA, TWRP or OrangeFox is required, the stock Recovery will not do."))
        if not any(n in i["names"].lower() for n in DEVICE_NAMES):
            raise Fail(tr(f"Это не Nubia Z60 Ultra (телефон называет себя «{i['names'].strip()}»).",
                          f"This is not a Nubia Z60 Ultra (the phone says: {i['names'].strip()})."))
        if i["slot"] not in ("_a", "_b"):
            raise Fail(tr("Recovery не сообщает активный слот.", "Recovery does not report the active slot."))
        if i["missing"].strip():
            raise Fail(tr(f"В этом Recovery не хватает: {i['missing'].strip()}. Поставьте свежую AERA.",
                          f"This Recovery lacks: {i['missing'].strip()}. Install a recent AERA."))
        if int(i["boot_size"] or 0) != BOOT_SIZE:
            raise Fail(tr("Неожиданный размер раздела boot.", "Unexpected size of the boot partition."))
        ram = int(i["ram_kb"] or 0) / 1024 ** 2
        say(tr(f"  Nubia Z60 Ultra: ОЗУ {ram:.0f} ГБ, накопитель {int(i['disk']) / GIB:.0f} ГиБ, слот {i['slot'][1]}, "
               f"заряд {i['battery'] or '?'}%",
               f"  Nubia Z60 Ultra: RAM {ram:.0f} GB, storage {int(i['disk']) / GIB:.0f} GiB, slot {i['slot'][1]}, "
               f"battery {i['battery'] or '?'}%"))
        if i["battery"].isdigit() and int(i["battery"]) < 25:
            raise Fail(tr("Зарядите телефон хотя бы до 25% и запустите ещё раз.", "Charge the phone to at least 25% and run again."))

    def gpt(self) -> dict:
        return parse_gpt(self.phone.sh(f"{T}/bin/sgdisk -p {DISK}"))

    # ----- what must be ready before the phone is changed

    def get_rootfs(self) -> list[Path]:
        step(tr("Образ Arch Linux ARM", "Arch Linux ARM image"))
        given = self.a.rootfs
        if not given:
            return [self.files.get(f) for f in release_files(ARCH_REPO, r"rootfs.*\.tar\.zst(\.part\d+)?$")]
        p = Path(given).expanduser()
        if not p.is_file():
            raise Fail(tr(f"Файл не найден: {p}", f"File not found: {p}"))
        m = re.match(r"(.*\.part)\d+$", p.name)
        parts = sorted(p.parent.glob(m.group(1) + "*")) if m else [p]
        parts = [x for x in parts if re.search(r"\.part\d+$", x.name)] if m else parts
        nums = [int(x.name.rsplit("part", 1)[1]) for x in parts] if m else [0]
        if nums != list(range(len(nums))):
            raise Fail(tr(f"Не хватает частей архива, найдены только: {', '.join(x.name for x in parts)}",
                          f"Archive parts are missing, found only: {', '.join(x.name for x in parts)}"))
        return parts

    def get_uefi_base(self) -> Path:
        step(tr("Прошивка UEFI", "UEFI firmware"))
        if self.a.uefi:
            p = Path(self.a.uefi).expanduser()
            if not p.is_file():
                raise Fail(tr(f"Файл не найден: {p}", f"File not found: {p}"))
        else:
            p = self.files.get(release_files(UEFI_REPO, r"^boot-cerro\.img$")[0])
        if image_kind(p) != "uefi":
            raise Fail(tr(f"{p.name} — не образ UEFI.", f"{p.name} is not a UEFI image."))
        return p

    def android_boot(self, keep: Path) -> Path | None:
        """The original Android boot.img, even if UEFI is already in the boot partition."""
        ph, slot = self.phone, self.info["slot"]
        cur = ph.pull(f"/dev/block/by-name/boot{slot}", keep / f"boot{slot}-current.img")
        self.info["boot_kind"] = image_kind(cur)
        if self.a.android_boot:
            p = Path(self.a.android_boot).expanduser()
            if not p.is_file() or image_kind(p) != "android":
                raise Fail(tr(f"{p} — не boot.img от Android.", f"{p} is not an Android boot.img."))
            return p
        if self.info["boot_kind"] == "android":
            return cur.replace(keep / "android-boot.img")
        say(tr("  В разделе boot уже стоит UEFI, ищу исходный boot.img от Android…",
               "  UEFI is already in the boot partition, looking for the original Android boot.img…"))
        esp = next((p for p in self.gpt()["parts"].values() if p["name"].lower() in ("esp", "efi")), None)
        if esp:
            f = f"{T}/esp/EFI/android/boot.img"
            if ph.do(f"mnt esp {esp['num']}; [ -s {f} ] && echo yes", False).endswith("yes"):
                p = ph.pull(f, keep / "esp-boot.img")
                ph.do("umnt")
                if image_kind(p) == "android":
                    return p.replace(keep / "android-boot.img")
            ph.do("umnt", False)
        for p in sorted((self.work / "backup").glob("*/android-boot.img"), reverse=True):
            if p.parent.name.startswith(ph.serial.replace(":", "_")) and image_kind(p) == "android":
                say(tr(f"  Беру сохранённый раньше: {p}", f"  Using the one saved before: {p}"))
                return p
        while True:
            s = ask(tr("  Путь к boot.img вашей прошивки Android (Enter — нет такого): ",
                       "  Path to boot.img of your Android ROM (Enter if you have none): "))
            if not s:
                return None
            if Path(s).is_file() and image_kind(Path(s)) == "android":
                return Path(s)
            say(tr("  Это не boot.img от Android.", "  This is not an Android boot.img."))

    def build_uefi(self, base: Path, android: Path | None, out: Path) -> Path:
        """Signs UEFI with the Android patch level, otherwise KeyMint would refuse the /data keys."""
        with tempfile.TemporaryDirectory() as d:
            for name in ("avbtool.py", "testkey_rsa2048.pem", "sync-patchlevel.py"):
                shutil.copy(self.files.helper(name), d)
            cmd = [sys.executable, str(Path(d) / "sync-patchlevel.py"), "--base", str(base), "--out", str(out)]
            cmd += ["--boot", str(android)] if android else ["--keep"]
            env = dict(os.environ, PYTHONIOENCODING="utf-8")
            r = subprocess.run(cmd, capture_output=True, encoding="utf-8", errors="replace", stdin=subprocess.DEVNULL, env=env)
        log(r.stdout + r.stderr)
        if r.returncode or not out.is_file() or out.stat().st_size != BOOT_SIZE or image_kind(out) != "uefi":
            raise Fail(tr("Не удалось подготовить образ UEFI:\n", "Could not prepare the UEFI image:\n") + (r.stdout + r.stderr)[-800:])
        say(tr("  Образ UEFI собран и подписан.", "  UEFI image is built and signed."))
        return out

    def choose_size(self, avail: int) -> int:
        top = avail - MIN_ANDROID_GIB - 1
        if top < MIN_ARCH_GIB:
            raise Fail(tr("На накопителе мало места для двух систем.", "Not enough storage for two systems."))
        if self.a.size:
            n = str(self.a.size)
        else:
            d = 64 if top >= 64 else top // 2
            say(tr(f"\nСколько ГБ отдать Arch? Всего {avail}, можно от {MIN_ARCH_GIB} до {top}, остальное — Android.",
                   f"\nHow many GB for Arch? {avail} in total, from {MIN_ARCH_GIB} to {top}; Android gets the rest."))
            n = ask(f"  [{d}]: ", str(d))
        if not n.isdigit() or not MIN_ARCH_GIB <= int(n) <= top:
            raise Fail(tr(f"Нужно число от {MIN_ARCH_GIB} до {top}.", f"Enter a number from {MIN_ARCH_GIB} to {top}."))
        return int(n)

    def backup_dir(self) -> Path:
        d = self.work / "backup" / f"{self.phone.serial.replace(':', '_')}-{datetime.now():%Y%m%d-%H%M%S}"
        d.mkdir(parents=True, exist_ok=True)
        os.chmod(d.parent, 0o700)  # private data
        return d

    def confirm(self) -> None:
        if not self.a.yes and ask(tr("Введите YES, чтобы начать: ", "Type YES to start: ")).upper() != "YES":
            raise Fail(tr("Отменено, телефон не изменён.", "Cancelled, the phone was not changed."))

    # ----- modes 1-3

    def install(self, mode: int) -> None:
        ph = self.phone
        if mode != 3 and int(self.info["snapshots"] or 0):
            raise Fail(tr("Android не закончил установку обновления (OTA). Загрузите Android, дождитесь завершения и повторите: "
                          "иначе система перестанет загружаться.",
                          "Android has not finished merging an OTA update. Boot Android, let it finish and run again."))
        gpt = self.gpt()
        reg = region(gpt)
        avail = (reg["end"] - reg["start"] + 1) * gpt["sector"] // GIB
        plan = make_plan(gpt, reg, self.choose_size(avail) if mode != 3 else 0)

        rootfs = self.get_rootfs()
        base = self.get_uefi_base()
        keep = self.backup_dir()
        step(tr("Сохраняю загрузочные разделы и таблицу разделов", "Saving boot partitions and the partition table"))
        slot = self.info["slot"]
        android = self.android_boot(keep)
        if not android:
            raise Fail(tr("Без исходного boot.img не запустятся ни Android, ни Recovery: у Recovery нет своего ядра. "
                          "Возьмите boot.img из архива своей прошивки и повторите.",
                          "Neither Android nor Recovery can start without the original boot.img: Recovery has no kernel of its own. "
                          "Take boot.img from your ROM package and run again."))
        recovery = ph.pull(f"/dev/block/by-name/recovery{slot}", keep / "recovery.img")
        ph.sh(f"{T}/bin/sgdisk --backup={T}/gpt.bin {DISK}")
        ph.pull(f"{T}/gpt.bin", keep / "gpt-sda.bin")
        say(f"  {keep}")
        uefi = self.build_uefi(base, android, keep / "boot-uefi.img")

        data = None
        if mode == 1:
            data = self.backup_data(keep)

        step(tr("Что будет сделано", "What will be done"))
        for p in plan:
            say(f"  {p['name']:9} {(p['end'] - p['start'] + 1) * gpt['sector'] / GIB:7.1f} GiB")
        if mode == 3:
            say(tr("  Android и все его данные будут УДАЛЕНЫ.", "  Android and all its data will be REMOVED."))
        else:
            say(tr("  Все данные Android будут СТЁРТЫ" + (", копия уже лежит на компьютере." if mode == 1 else " (фото, приложения, настройки)."),
                   "  All Android data will be ERASED" + ("; the copy is on this computer." if mode == 1 else " (photos, apps, settings).")))
        if "esp" in reg["own"]:
            say(tr("  Старый раздел esp будет создан заново (загрузчики других систем с него пропадут).",
                   "  The existing esp will be recreated (boot loaders of other systems on it will be lost)."))
        self.confirm()

        step(tr("Проверяю, что Recovery возвращается после перезагрузки", "Checking that Recovery comes back after a reboot"))
        if self.info["boot_kind"] != "android":
            # Recovery takes its kernel from boot, so with UEFI there it would end up in the UEFI menu.
            ph.push(android, f"{T}/boot.img")
            ph.do(f"flash {T}/boot.img boot{slot}")
        try:
            ph.reboot_recovery()
        except Fail:
            raise Fail(tr("Телефон не вернулся в Recovery сам. Ничего не стёрто. Прошейте AERA в раздел recovery "
                          "(а не запускайте её через fastboot boot) и повторите.",
                          "The phone did not come back to Recovery. Nothing was erased. Flash AERA to the recovery partition "
                          "(do not just fastboot boot it) and run again."))

        state = {"mode": mode, "plan": plan, "slot": slot, "android": str(android), "recovery": str(recovery),
                 "uefi": str(uefi), "rootfs": [str(p) for p in rootfs], "data": str(data or "")}
        step(tr("Размечаю накопитель", "Repartitioning"))
        self.erased = True
        self.save(state)
        self.repartition(gpt, reg, plan)
        self.finish(state)

    def repartition(self, gpt: dict, reg: dict, plan: list[dict]) -> None:
        ph = self.phone
        old = [p["num"] for p in reg["own"].values()]
        ph.do(f"release {' '.join(map(str, old))}")
        ud = reg["own"].get("userdata")
        ph.do(f"forget_data {ud['num'] if ud else ''}", False)
        guid = USERDATA_GUID
        if ud:
            m = re.search(r"GUID code:\s*([0-9A-F-]{36})", ph.sh(f"{T}/bin/sgdisk -i {ud['num']} {DISK}"), re.I)
            guid = m.group(1) if m else guid
        types = {"userdata": guid, "esp": "EF00", "archroot": "8305"}
        # One sgdisk call: the table is replaced as a whole or not at all.
        args = [f"-d {n}" for n in old]
        for p in plan:
            args += [f"-n {p['num']}:{p['start']}:{p['end']}", f"-c {p['num']}:{p['name']}", f"-t {p['num']}:{types[p['name']]}"]
        out = ph.sh(f"{T}/bin/sgdisk {' '.join(args)} {DISK}", False)
        if not same_layout(self.gpt(), plan):
            raise Fail(tr("Таблица разделов не записалась:\n", "The partition table was not written:\n") + out[-600:])
        if not self.kernel_ready(gpt, plan):
            say(tr("  Перезагружаю Recovery, чтобы он увидел новые разделы…", "  Rebooting Recovery so that it sees the new partitions…"))
            ph.reboot_recovery()
            if not self.kernel_ready(gpt, plan):
                raise Fail(tr("Recovery не видит новую разметку. Перезагрузите его вручную и запустите установщик ещё раз.",
                              "Recovery does not see the new layout. Reboot it by hand and run the installer again."))

    def kernel_ready(self, gpt: dict, plan: list[dict]) -> bool:
        ph, k = self.phone, gpt["sector"] // 512
        want = " ".join(f"{p['num']} {p['start'] * k} {(p['end'] - p['start'] + 1) * k}" for p in plan)
        ph.do(f"release {' '.join(str(p['num']) for p in plan)}", False)
        ph.sh(f"blockdev --rereadpt {DISK} 2>/dev/null; sleep 2", False)
        return ph.do(f"ready {want} && echo ready", False).endswith("ready")

    def finish(self, st: dict) -> None:
        """Everything after repartitioning. Safe to run again from the beginning."""
        ph = self.phone
        num = {p["name"]: p["num"] for p in st["plan"]}
        esp, arch = num["esp"], num["archroot"]
        step(tr("Форматирую разделы", "Formatting"))
        if "userdata" in num:
            # Android formats an empty userdata itself, with its own encryption keys.
            ph.do(f"release {num['userdata']}")
            ph.do(f"forget_data {num['userdata']}")
        ph.do(f"fmt_esp {esp}")
        ph.do(f"fmt_arch {arch}", timeout=900)
        ph.do(f"mnt esp {esp}")
        ph.sh(f"mkdir -p {T}/esp/EFI/android {T}/esp/EFI/recovery {T}/esp/EFI/linux {T}/esp/EFI/bootmenu")
        # Recovery has no kernel of its own: it needs boot.img on ESP too, even without Android.
        ph.push(Path(st["android"]), f"{T}/esp/EFI/android/boot.img")
        ph.push(Path(st["recovery"]), f"{T}/esp/EFI/recovery/recovery.img")
        self.put_arch([Path(p) for p in st["rootfs"]], esp, arch)

        step(tr("Записываю UEFI", "Writing UEFI"))
        self.write_uefi(Path(st["uefi"]), st["slot"])
        self.state_file.unlink()
        self.erased = False

        step(tr("Готово", "Done"))
        say(tr("  Телефон перезагрузится в меню UEFI: там выбираются Linux, Android и Recovery.\n"
               "  Вход в Arch: alarm / alarm (root / root) — смените пароли.",
               "  The phone reboots into the UEFI menu with Linux, Android and Recovery.\n"
               "  Arch login: alarm / alarm (root / root) — change the passwords."))
        if "userdata" in num:
            say(tr("  Первый запуск Android дольше обычного: он сам отформатирует свой раздел.",
                   "  The first Android start takes longer: it formats its partition itself."))
        if st["data"]:
            say(tr("  Чтобы вернуть файлы и приложения: настройте Android, снова запустите установщик и выберите пункт 6.",
                   "  To get your files and apps back: set up Android, run the installer again and choose 6."))
        self.reboot()

    def put_arch(self, rootfs: list[Path], esp: int, arch: int) -> None:
        ph = self.phone
        step(tr("Передаю Arch на телефон", "Copying Arch to the phone"))
        if rootfs[0].name.endswith(".img"):
            ph.push(rootfs[0], f"{DISK}{arch}", show=True)
            ph.sh(f"e2fsck -fy {DISK}{arch}; [ $? -le 1 ] && resize2fs {DISK}{arch}", timeout=900)
            ph.do(f"mnt arch {arch}")
        else:
            ph.do(f"mnt arch {arch}")
            ph.sh(f"mkdir -p {T}/arch/.cerro-install")
            for i, p in enumerate(rootfs):
                ph.push(p, f"{T}/arch/.cerro-install/part{i:03d}", show=True)
            step(tr("Распаковываю (несколько минут)", "Unpacking (a few minutes)"))
            ph.do("start")
            packed = sum(p.stat().st_size for p in rootfs)
            while True:
                time.sleep(4)
                rows = ph.raw("shell", f"sh {T}/phone.sh status", timeout=60).stdout.splitlines()
                if len(rows) < 3:  # cable was unplugged: just wait for it
                    progress(tr("  жду телефон…", "  waiting for the phone…"))
                    ph.wait("recovery", timeout=600)
                    continue
                if rows[0] == "idle":
                    if rows[1] != "0":
                        raise Fail(tr("Архив не распаковался, запустите установщик ещё раз.\n", "Unpacking failed, run the installer again.\n")
                                   + ph.sh(f"tail -n 5 {T}/unpack.log", False))
                    break
                used = re.search(r"\s(\d+)\s+\d+\s+\d+%", rows[2])
                if used:
                    progress(f"  {max(0, int(used.group(1)) * 1024 - packed) / GIB:.1f} GiB")
            progress("  OK", last=True)
        ph.do("fixup", timeout=600)
        ph.do(f"mnt esp {esp}")
        ph.sh(f"rm -rf {T}/esp/EFI/linux {T}/esp/loader")
        ph.do("esp_linux")
        ph.do("umnt", timeout=600)
        ph.do(f"check_fs {esp} {arch}", timeout=900)
        say(tr("  Система и загрузчик на месте, файловые системы проверены.", "  System and boot loader are in place, file systems are clean."))

    def write_uefi(self, img: Path, slot: str) -> None:
        self.phone.push(img, f"{T}/uefi.img")
        self.phone.do(f"flash {T}/uefi.img boot{slot}")
        say(tr(f"  UEFI записан в boot{slot} и проверен.", f"  UEFI is written to boot{slot} and verified."))
        # Otherwise the boot loader gives up on this slot after seven starts.
        self.phone.sh("timeout 15 bootctl mark-boot-successful", False)
        if self.phone.do(f"slot_ok {slot} && echo good", False) != "good":
            say(tr(f"  Загрузчик телефона ещё не отметил слот {slot[1]} как рабочий и даёт ему 7 запусков. Метку поставит первый запуск "
                   f"Android. Если до этого меню UEFI перестанет появляться: fastboot set_active {slot[1]}",
                   f"  The phone has not marked slot {slot[1]} as good yet and gives it 7 starts. The first Android start marks it. "
                   f"If the UEFI menu stops appearing before that: fastboot set_active {slot[1]}"))

    def reboot(self) -> None:
        if not self.a.no_reboot:
            self.phone.raw("reboot", timeout=30)

    # ----- mode 4: UEFI only, mode 5: Arch only

    def check_esp(self, esp: int) -> None:
        """Repairs the ESP made by the previous versions of this installer."""
        if self.phone.do(f"esp_ok {esp} && echo good", False) != "good":
            say(tr("  Раздел esp отформатирован так, что UEFI его не видит. Переделываю, файлы сохраняются…",
                   "  UEFI cannot read this esp because of its format. Rebuilding it, the files are kept…"))
            self.phone.do(f"fix_esp {esp}", timeout=900)

    def uefi_only(self) -> None:
        base = self.get_uefi_base()
        keep = self.backup_dir()
        android = self.android_boot(keep)
        uefi = self.build_uefi(base, android, keep / "boot-uefi.img")
        esp = next((p["num"] for p in self.gpt()["parts"].values() if p["name"].lower() in ("esp", "efi")), None)
        if not esp:
            raise Fail(tr("На телефоне нет раздела esp — сначала выполните установку (пункты 1–3).",
                          "There is no esp partition: install first (1-3)."))
        self.confirm()
        self.check_esp(esp)
        if self.info["boot_kind"] == "android":  # UEFI replaces it, so the menu needs a copy
            self.phone.do(f"mnt esp {esp}")
            self.phone.push(android, f"{T}/esp/EFI/android/boot.img")
            self.phone.do("umnt")
        self.write_uefi(uefi, self.info["slot"])
        self.reboot()

    def arch_only(self) -> None:
        own = region(self.gpt())["own"]
        if "esp" not in own or "arch" not in own:
            raise Fail(tr("Разделов esp и archroot ещё нет — выберите пункт 1, 2 или 3.", "There are no esp and archroot yet: choose 1, 2 or 3."))
        if own["arch"]["name"] != "archroot":
            raise Fail(tr("Раздел Arch должен называться archroot.", "The Arch partition must be named archroot."))
        rootfs = self.get_rootfs()
        esp, arch = own["esp"]["num"], own["arch"]["num"]
        say(tr("\nРаздел archroot будет СТЁРТ и установлен заново. Android и его данные не затрагиваются.",
               "\narchroot will be ERASED and installed again. Android and its data stay."))
        self.confirm()
        self.check_esp(esp)
        self.phone.do(f"fmt_arch {arch}", timeout=900)
        self.put_arch(rootfs, esp, arch)
        step(tr("Готово", "Done"))
        self.reboot()

    # ----- Android data: mode 1 and mode 6

    def backup_data(self, keep: Path) -> Path:
        ph = self.phone
        step(tr("Копирую данные Android на компьютер", "Copying Android data to the computer"))
        while True:
            i = ph.props(ph.do("data_info"))
            if i["apps"] and i["media"]:
                break
            say(tr("  /data заблокирован. Введите на телефоне в Recovery свой PIN или графический ключ.",
                   "  /data is locked. Enter your PIN or pattern in Recovery on the phone."))
            if not yes(tr("  Готово, проверить ещё раз?", "  Done, check again?")):
                raise Fail(tr("Отменено, телефон не изменён.", "Cancelled, the phone was not changed."))
        need_space(keep, int(i["used_kb"] or 0) * 1024 + GIB)
        out = keep / "android-data.tar"
        h, size, shown = hashlib.sha256(), 0, 0.0
        with open(out, "wb") as f:
            p = subprocess.Popen(ph.cmd("exec-out", f"sh {T}/phone.sh backup"), stdout=subprocess.PIPE, stdin=subprocess.DEVNULL)
            for chunk in iter(lambda: p.stdout.read(MIB), b""):
                f.write(chunk)
                h.update(chunk)
                size += len(chunk)
                if time.time() - shown > 1:
                    shown = time.time()
                    progress(f"  {size / GIB:.1f} / ~{int(i['used_kb']) / MIB:.1f} GiB")
            p.wait()
        rc = ph.sh(f"cat {T}/bk.rc", False)
        good = ph.sh(f"cut -c1-64 {T}/bk.sha", False)
        if rc not in ("0", "1") or good != h.hexdigest():  # 1: a file changed while it was read
            raise Fail(tr("Копия данных получилась неполной. Телефон не изменён, повторите с другим кабелем.\n",
                          "The backup is incomplete. The phone was not changed, try another cable.\n") + ph.sh(f"tail -n 5 {T}/bk.err", False))
        (keep / "android-data.json").write_text(json.dumps({"sha256": good, "size": size, "apps": i["apps"]}), encoding="utf-8")
        progress(tr(f"  Копия проверена: {size / GIB:.1f} ГиБ, {out}", f"  Backup verified: {size / GIB:.1f} GiB, {out}"), last=True)
        return out

    def restore_data(self) -> None:
        found = sorted((self.work / "backup").glob("*/android-data.json"), reverse=True)
        if self.a.data:
            arc = Path(self.a.data).expanduser()
        elif found:
            arc = found[0].with_name("android-data.tar")
        else:
            raise Fail(tr("Копия данных не найдена. Укажите её так: --data ПУТЬ", "No backup found. Use --data PATH"))
        meta = json.loads(arc.with_suffix(".json").read_text(encoding="utf-8"))
        if arc.stat().st_size != meta["size"]:
            raise Fail(tr(f"Файл {arc} повреждён.", f"{arc} is damaged."))
        say(tr(f"Копия: {arc} ({meta['size'] / GIB:.1f} ГиБ)", f"Backup: {arc} ({meta['size'] / GIB:.1f} GiB)"))
        self.phone = ph = Phone(self.files.adb(self.a.adb), self.files, self.a.serial)

        # 1. Apps: Android creates their folders itself, with new owners and encryption keys.
        with tarfile.open(arc) as tf, tempfile.TemporaryDirectory(dir=self.work) as tmp:
            folders, apks = set(), {}
            for m in tf:
                q = m.name.split("/")
                for top in (meta["apps"], "user_de/0"):
                    n = top.count("/") + 1
                    if m.name.startswith(top + "/") and len(q) > n:
                        folders.add((top, q[n]))
                if q[0] == "app" and m.isfile() and q[-1].endswith(".apk"):
                    apks.setdefault(re.sub(r"-[^/]*$", "", q[-2]), []).append(m)
            for name in SKIP_APPS:
                apks.pop(name, None)
            if not self.a.skip_apps and yes(tr("Установить приложения из копии? (Android должен быть настроен, отладка по USB включена)",
                                               "Install apps from the backup? (Android must be set up with USB debugging on)")):
                ph.wait("android")
                have = set(re.findall(r"^package:/data/app/.*=([\w.]+)\s*$", ph.raw("shell", "pm list packages -f").stdout, re.M))
                todo = sorted(set(apks) - have)
                for n, name in enumerate(todo, 1):
                    files = []
                    for m in apks[name]:
                        p = Path(tmp) / Path(m.name).name
                        with tf.extractfile(m) as src, open(p, "wb") as dst:
                            shutil.copyfileobj(src, dst, MIB)
                        files.append(str(p))
                    r = ph.raw("install-multiple", "-r", *files, timeout=900)
                    say(f"  {n}/{len(todo)} {name}: " + ("OK" if r.returncode == 0 else (r.stderr or r.stdout).strip()[-120:]))
                    for p in files:
                        os.unlink(p)
                if yes(tr("Перезагрузить телефон в Recovery, чтобы вернуть файлы и данные приложений?",
                          "Reboot to Recovery to restore files and app data?")):
                    ph.raw("reboot", "recovery")
                    say(tr("  В меню UEFI на телефоне выберите Recovery.", "  Choose Recovery in the UEFI menu on the phone."))
                    time.sleep(5)
                    ph.wait("recovery", new_boot=True)

        # 2. Files and app data, written into the folders that Android has created.
        self.connect()
        while not ph.props(ph.do("data_info"))["apps"]:
            if not yes(tr("Введите PIN в Recovery на телефоне. Готово?", "Enter your PIN in Recovery on the phone. Done?")):
                raise Fail(tr("Отменено.", "Cancelled."))
        with tempfile.TemporaryDirectory() as d:
            # User apps, contacts, messages and calendar. System apps keep their fresh data: old settings could break Android.
            want = sorted(f"{top}/{name}" for top, name in folders if name in apks or name in KEEP_APPS)
            p = Path(d) / "want"
            p.write_bytes(("\n".join(want + ["media/0"]) + "\n").encode())
            ph.push(p, f"{T}/want")
        i = ph.props(ph.do("restore_prep"))
        if i["appdir"] != meta["apps"]:
            raise Fail(tr("Копия сделана в другом Recovery, папки приложений называются иначе. Используйте тот же Recovery.",
                          "The backup was made in another Recovery with a different folder layout. Use the same Recovery."))
        say(tr(f"Возвращаю внутреннюю память и данные приложений ({i['count']})…", f"Restoring internal storage and data of {i['count']} apps…"))
        with open(arc, "rb") as f:
            p = subprocess.Popen(ph.cmd("exec-in", f"sh {T}/phone.sh restore {meta['size']}"), stdin=subprocess.PIPE)
            done, shown = 0, 0.0
            try:
                for chunk in iter(lambda: f.read(MIB), b""):
                    p.stdin.write(chunk)
                    done += len(chunk)
                    if time.time() - shown > 1:
                        shown = time.time()
                        progress(f"  {done / GIB:.1f} / {meta['size'] / GIB:.1f} GiB")
                p.stdin.flush()
                while p.poll() is None and ph.sh(f"cat {T}/rs.done 2>/dev/null", False) != "done":
                    time.sleep(2)
            except OSError as e:  # the cable was unplugged
                log(repr(e))
            p.kill()
            p.wait()
        if ph.sh(f"cat {T}/rs.done 2>/dev/null", False) != "done" or ph.sh(f"cut -c1-64 {T}/rs.sha", False) != meta["sha256"] or ph.sh(f"cat {T}/rs.rc", False) != "0":
            raise Fail(tr("Восстановление прошло с ошибками, повторите пункт 6:\n", "Restore had errors, run 6 again:\n") + ph.sh(f"tail -n 5 {T}/rs.err", False))
        progress(tr("  Готово.", "  Done."), last=True)
        say(tr("Приложения с защищёнными ключами (банки, Signal, аутентификаторы) попросят войти заново: их ключи скопировать нельзя.",
               "Apps with hardware-protected keys (banks, Signal, authenticators) will ask you to sign in again."))
        self.reboot()

    # ----- menu

    def run(self) -> None:
        say(f"Nubia Z60 Ultra — Arch Linux ARM + UEFI, installer {VERSION}")
        say(tr(f"Файлы, копии и журнал: {self.work}", f"Files, backups and the log: {self.work}"))
        mode = self.a.mode
        if not mode:
            say(tr("""
  1) Android + Arch, с копией моих данных на компьютер
  2) Android + Arch, начисто
  3) Только Arch на весь накопитель
  4) Обновить только UEFI
  5) Переустановить только Arch (Android не трогать)
  6) Вернуть данные Android из копии""", """
  1) Android + Arch, back up my data to this computer
  2) Android + Arch, clean
  3) Arch only, whole storage
  4) Update UEFI only
  5) Reinstall Arch only (keep Android)
  6) Restore Android data from the backup"""))
            s = ask(tr("Номер: ", "Number: "))
            if s not in ("1", "2", "3", "4", "5", "6"):
                raise Fail(tr("Нужно число от 1 до 6.", "Enter 1 to 6."))
            mode = int(s)
        if mode == 6:
            return self.restore_data()
        self.connect()
        if mode in (1, 2, 3, 5) and self.state_file.exists():
            st = json.loads(self.state_file.read_text(encoding="utf-8"))
            files = [st["android"], st["recovery"], st["uefi"], *st["rootfs"]]
            if same_layout(self.gpt(), st["plan"]) and all(Path(f).is_file() for f in files):
                if st["mode"] == mode if self.a.yes else yes(tr("\nПрошлая установка не закончена. Продолжить её?", "\nThe previous installation is unfinished. Continue it?")):
                    self.erased = True
                    if not self.kernel_ready(self.gpt(), st["plan"]):
                        self.phone.reboot_recovery()
                    return self.finish(st)
        if mode == 4:
            return self.uefi_only()
        if mode == 5:
            return self.arch_only()
        return self.install(mode)


def main() -> int:
    global RU, LOG
    ap = argparse.ArgumentParser(description="Arch Linux ARM + UEFI installer for Nubia Z60 Ultra")
    ap.add_argument("--mode", type=int, choices=range(1, 7), help="menu item")
    ap.add_argument("--size", type=int, help="GiB for Arch (modes 1, 2)")
    ap.add_argument("--rootfs", help="local .tar.zst / .part00 / .img instead of the latest release")
    ap.add_argument("--uefi", help="local boot-cerro.img instead of the latest release")
    ap.add_argument("--android-boot", help="boot.img of the installed Android ROM")
    ap.add_argument("--data", help="android-data.tar to restore (mode 6)")
    ap.add_argument("--skip-apps", action="store_true", help="mode 6: do not install apps, restore files and app data only")
    ap.add_argument("--serial", help="adb serial number")
    ap.add_argument("--adb", help="path to adb")
    ap.add_argument("--workdir", help="folder for downloads, backups and logs (default: ~/cerro-install)")
    ap.add_argument("--lang", choices=("ru", "en"))
    ap.add_argument("--yes", action="store_true", help="do not ask for the final confirmation")
    ap.add_argument("--no-reboot", action="store_true", help="stay in Recovery at the end")
    a = ap.parse_args()

    for s in (sys.stdout, sys.stderr):
        try:
            s.reconfigure(encoding="utf-8", errors="replace")
        except (AttributeError, ValueError):
            pass
    lang = a.lang or os.environ.get("LC_ALL") or os.environ.get("LANG") or ""
    if not lang:
        try:
            lang = locale.getlocale()[0] or ""
        except ValueError:
            pass
        if os.name == "nt":
            import ctypes
            lang = "ru" if ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF == 0x19 else "en"
    RU = lang.lower().startswith(("ru", "russian"))

    work = Path(a.workdir).expanduser().resolve() if a.workdir else Path.home() / "cerro-install"
    work.mkdir(parents=True, exist_ok=True)
    log_path = work / f"install-{datetime.now():%Y%m%d-%H%M%S}.log"
    LOG = open(log_path, "w", encoding="utf-8")
    log(f"installer {VERSION}, python {sys.version}, {platform.platform()}, args {sys.argv[1:]}")
    inst = Installer(a, work)
    try:
        inst.run()
        return 0
    except (Fail, KeyboardInterrupt) as e:
        msg = str(e) or tr("Прервано.", "Interrupted.")
    except Exception as e:  # noqa: BLE001 - the user must get the log and the advice, not a traceback
        import traceback
        log(traceback.format_exc())
        msg = f"{type(e).__name__}: {e}"
    say("\n" + tr("ОШИБКА: ", "ERROR: ") + msg)
    if inst.erased:
        say(tr("Разметка уже изменена, но телефон цел. Оставьте его в Recovery и запустите установщик ещё раз с тем же пунктом: "
               "он продолжит с этого места.",
               "The layout has already been changed, but the phone is fine. Leave it in Recovery and run the installer again "
               "with the same item: it will continue from here."))
    say(tr(f"Журнал: {log_path}", f"Log: {log_path}"))
    return 1


if __name__ == "__main__":
    sys.exit(main())
