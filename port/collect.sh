#!/usr/bin/env bash
# Сбор того, что нужно для порта UEFI, с самого телефона.
#
# Выдумать эти числа нельзя: карта памяти, адрес фреймбуфера и адрес
# загрузки ядра у каждого аппарата свои, и ошибка в них даёт чёрный экран
# без единого сообщения.
#
# Запускать с телефоном в recovery: там есть root и доступ к разделам.
set -euo pipefail
OUT="${1:-$(dirname "$0")/dump}"
mkdir -p "$OUT"

say() { printf '  %-34s %s\n' "$1" "$2"; }

state=$(adb get-state 2>/dev/null || true)
[ "$state" = "recovery" ] || [ "$state" = "device" ] || {
    echo "нужен телефон в recovery (сейчас: ${state:-нет})"; exit 1; }

echo "== дерево устройства =="
# Живое дерево — самый точный источник: именно его получило ядро от XBL.
if adb shell "test -r /sys/firmware/fdt" 2>/dev/null; then
    adb shell "base64 /sys/firmware/fdt" 2>/dev/null | base64 -d > "$OUT/live.dtb"
    say "/sys/firmware/fdt" "$(stat -c%s "$OUT/live.dtb") байт"
else
    say "/sys/firmware/fdt" "недоступно"
fi

echo "== заголовок boot-образа =="
# Адрес загрузки ядра из него станет FD_BASE: именно туда ABL положит UEFI.
for p in boot init_boot vendor_boot; do
    if adb shell "test -e /dev/block/by-name/$p" 2>/dev/null; then
        adb shell "dd if=/dev/block/by-name/$p bs=4096 count=4 2>/dev/null | base64" \
            | base64 -d > "$OUT/$p.hdr" 2>/dev/null || true
        say "$p" "$(stat -c%s "$OUT/$p.hdr" 2>/dev/null || echo 0) байт"
    fi
done

echo "== память и разделы =="
adb shell "cat /proc/meminfo" > "$OUT/meminfo.txt" 2>/dev/null || true
adb shell "cat /proc/iomem" > "$OUT/iomem.txt" 2>/dev/null || true
adb shell "ls -l /dev/block/by-name/" > "$OUT/by-name.txt" 2>/dev/null || true
adb shell "cat /proc/cmdline" > "$OUT/cmdline.txt" 2>/dev/null || true
for f in meminfo iomem by-name cmdline; do
    say "$f.txt" "$(wc -l < "$OUT/$f.txt" 2>/dev/null || echo 0) строк"
done

echo "== свойства =="
adb shell "getprop" > "$OUT/getprop.txt" 2>/dev/null || true
say "getprop.txt" "$(wc -l < "$OUT/getprop.txt" 2>/dev/null || echo 0) строк"

echo
echo "собрано в $OUT"
