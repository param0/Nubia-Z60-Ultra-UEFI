#!/bin/sh
# Пересборка ACPI-таблиц sm8650 и DSDT устройства.
#
# iasl в Arch лежит в пакете acpica; если ставить его не хочется, годится
# распакованный пакет - путь задаётся переменной IASL.
#
#   ./Silicon/Qualcomm/sm8650/AcpiTables/build-acpi.sh
#
set -e

SILICON=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$SILICON/../../../.." && pwd)
DEVICE=${DEVICE:-cerro}
VENDOR=${VENDOR:-Nubia}
DSDT_DIR="$ROOT/Platform/$VENDOR/sm8650/AcpiTables/$DEVICE"

IASL=${IASL:-$(command -v iasl || echo /home/sasha/cerro/tools/acpica/usr/bin/iasl)}
[ -x "$IASL" ] || { echo "iasl не найден, поставьте пакет acpica или задайте IASL="; exit 1; }

cd "$SILICON"
for t in Facp Madt Gtdt; do
    "$IASL" "$t.dsl" >/dev/null
    echo "  $t.aml  $(stat -c%s "$t.aml") байт"
done

cd "$DSDT_DIR"
"$IASL" -I "$SILICON" Dsdt.asl >/dev/null
echo "  DSDT.aml $(stat -c%s DSDT.aml) байт  ($DEVICE)"
