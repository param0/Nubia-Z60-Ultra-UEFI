#!/usr/bin/env bash
# Снятие стоковой прошивки с телефона: там лежит UEFI от Qualcomm для
# SM8650, а в нём — драйвер UFS и всё, на что он опирается.
#
# Своего драйвера хранилища у нас нет и быть не может: UFSDxe — двоичный
# модуль Qualcomm, и для SM8650 его нет ни в edk2-msm, ни где-либо ещё.
# Зато он есть в разделе `uefi_a` самого аппарата — ровно так в edk2-msm
# появились блобы для sdm845…sm8350.
#
# Читает, но ничего не пишет. Телефон в recovery: нужен root.
set -euo pipefail
OUT="${1:-$(dirname "$0")/fw}"
mkdir -p "$OUT"

say() { printf '  %-22s %s\n' "$1" "$2"; }
human() { numfmt --to=iec --suffix=Б "$1" 2>/dev/null || echo "$1 байт"; }

state=$(adb get-state 2>/dev/null || true)
[ "$state" = "recovery" ] || [ "$state" = "device" ] || {
    echo "нужен телефон в recovery (сейчас: ${state:-нет})"; exit 1; }

# uefi    — сам UEFI: том с драйверами DXE, то, что нам нужно.
# xbl     — загрузчик первой ступени, тоже на edk2; запас, если в uefi
#           драйвера окажутся не все.
# abl     — Android Bootloader, он грузит наш boot; для сверки.
# xbl_config, devcfg — конфигурация платформы, на будущее.
for p in uefi xbl abl xbl_config devcfg; do
    for s in _a ""; do
        dev="/dev/block/by-name/${p}${s}"
        if adb shell "test -e $dev" 2>/dev/null; then
            # base64 — потому что adb shell портит двоичный поток.
            adb shell "dd if=$dev bs=1M 2>/dev/null | base64" | base64 -d > "$OUT/$p.img"
            say "${p}${s}" "$(human "$(stat -c%s "$OUT/$p.img")")"
            break
        fi
    done
    [ -f "$OUT/$p.img" ] || say "$p" "нет такого раздела"
done

echo
echo "снято в $OUT"
echo "дальше:  ./fv.py list $OUT/uefi.img"
