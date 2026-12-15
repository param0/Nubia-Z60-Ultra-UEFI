#!/usr/bin/env bash
set -euo pipefail
# Auto-mount Nubia Z60 Ultra (cerro) ESP partition exposed via UEFI USB Mass Storage (macOS)

echo "========================================================"
echo "  Nubia Z60 Ultra (cerro) - macOS ESP Mount Helper"
echo "========================================================"
echo ""
diskutil list external
echo ""
read -rp "Enter ESP partition identifier (e.g. disk4s13): " PART
if [ -z "$PART" ]; then exit 1; fi

sudo diskutil mount "/dev/$PART"
echo ""
echo "Mounted! Opening Finder..."
MNT="$(diskutil info "/dev/$PART" | awk -F': *' '/Mount Point/ {print $2}')"
[ -n "$MNT" ] && open "$MNT"
echo ""
read -rp "Press Enter AFTER copying files to safely unmount and eject..."
sync
diskutil unmount "/dev/$PART"
echo "Unmounted safely! You can now exit USB Mass Storage on the phone."
read -rp "Press Enter to close..."
