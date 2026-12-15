#!/usr/bin/env bash
set -euo pipefail
# Auto-mount Nubia Z60 Ultra (cerro) ESP partition exposed via UEFI USB Mass Storage (Linux)

MOUNT_DIR="${1:-/mnt/cerro-esp}"

if [ "${1:-}" = "--unmount" ] || [ "${1:-}" = "-u" ]; then
    echo "Syncing and unmounting $MOUNT_DIR ..."
    sync
    sudo umount "$MOUNT_DIR"
    echo "Done! You can now safely exit USB Mass Storage on the phone."
    exit 0
fi

echo "Searching for Nubia Z60 Ultra ESP partition (FAT32, label 'esp' or ~512M)..."
DEV=""
# 1. Prefer partition named 'esp' on a USB disk
DEV="$(lsblk -rnpo NAME,TRAN,PARTLABEL,FSTYPE | awk '$2=="usb" && tolower($3)=="esp" {print $1; exit}')"
# 2. Fallback: look for vfat partition on USB disk around 256M..1024M
if [ -z "$DEV" ]; then
    for d in $(lsblk -rnpo NAME,TRAN | awk '$2=="usb" {print $1}'); do
        cand="$(lsblk -rnpo NAME,FSTYPE,PARTLABEL "$d" | awk '$2=="vfat" && (tolower($3)=="esp" || tolower($3)=="efi") {print $1; exit}')"
        if [ -n "$cand" ]; then DEV="$cand"; break; fi
    done
fi

if [ -z "$DEV" ]; then
    echo "Could not auto-detect ESP partition. Connected USB block devices:"
    lsblk -o NAME,SIZE,FSTYPE,PARTLABEL,TRAN | grep -E "NAME|usb|sd"
    echo ""
    read -rp "Enter ESP device path (e.g. /dev/sdb13): " DEV
fi

sudo mkdir -p "$MOUNT_DIR"
sudo mount -o uid="$(id -u)",gid="$(id -g)",umask=0022 "$DEV" "$MOUNT_DIR"
echo ""
echo "Mounted $DEV -> $MOUNT_DIR"
ls -la "$MOUNT_DIR/EFI" 2>/dev/null || ls -la "$MOUNT_DIR"
echo ""
echo "When finished, ALWAYS safely unmount before exiting Mass Storage on the phone:"
echo "  $0 --unmount"
