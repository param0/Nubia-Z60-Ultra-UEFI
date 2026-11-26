#!/usr/bin/env bash
# Один круг отладки без участия человека.
#
# Аппарат после зависания сидит в режиме дампа, и выйти из него можно
# командой сброса Sahara — после неё он поднимается в Android, оттуда
# adb переводит в fastboot, и образ загружается снова.
#
# Чтение ставится в ожидание ДО загрузки: сессия Sahara живёт недолго, и
# подключаться надо в тот же миг, как аппарат ушёл в дамп.
#
#   ./cycle.sh [образ] [куда-положить-журнал]
set -u
cd "$(dirname "$0")/.."

IMG="${1:-boot-cerro-giulia.img}"
OUT="${2:-/tmp/cerro-cycle}"
PY=port/.venv/bin/python
mkdir -p "$OUT"

say() { echo "== $*"; }

# Аппарат может уже быть в fastboot — тогда ни сброс, ни adb не нужны.
if [ -n "$(fastboot devices 2>/dev/null)" ]; then
    say "аппарат уже в fastboot, перевод не нужен"
    SKIP_TO_BOOT=1
else
    SKIP_TO_BOOT=0
fi

if [ "$SKIP_TO_BOOT" = 0 ] && lsusb | grep -q "19d2:0112"; then
    say "аппарат в режиме дампа, сбрасываю"
    $PY port/edl-dump.py reset || true
fi

if [ "$SKIP_TO_BOOT" = 0 ]; then

# Если аппарат не виден вовсе, он висит в UEFI: USB там ещё не поднят, и
# достать его программно нечем — нужна кнопка питания.
if ! lsusb | grep -qE "19d2:0112|18d1:|05c6:"; then
    if [ -z "$(adb devices | sed -n '2p')" ] && [ -z "$(fastboot devices 2>/dev/null)" ]; then
        say "аппарат на USB не виден: висит в UEFI, подержи кнопку питания"
    fi
fi

say "жду adb"
for i in $(seq 1 60); do
    [ -n "$(adb devices | sed -n '2p')" ] && break
    sleep 2
done
[ -z "$(adb devices | sed -n '2p')" ] && { say "adb не поднялся"; exit 1; }

say "перевожу в fastboot"
adb reboot bootloader >/dev/null 2>&1
for i in $(seq 1 45); do
    [ -n "$(fastboot devices 2>/dev/null)" ] && break
    sleep 2
done
[ -z "$(fastboot devices 2>/dev/null)" ] && { say "fastboot не поднялся"; exit 1; }

fi

say "ставлю чтение в ожидание"
rm -f "$OUT/box.txt" "$OUT/uefi.log"
$PY port/edl-dump.py --wait 180 all "$OUT/uefi.log" ${PEEK:-} > "$OUT/box.txt" 2>&1 &
READER=$!
sleep 2

say "загружаю $IMG ($(md5sum "$IMG" | cut -c1-12))"
T0=$(date +%s.%N)
fastboot boot "$IMG" 2>&1 | tail -2
say "fastboot вернулся через $(echo "$(date +%s.%N) - $T0" | bc) с"

say "жду, пока чтение закончится"
wait $READER
say "готово"
echo
cat "$OUT/box.txt" | head -14
