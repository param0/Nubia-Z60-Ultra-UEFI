#!/usr/bin/env bash
# Сборка меню загрузки как обычного UEFI-приложения.
#
# Зачем так: порта прошивки под SM8650 нет, а меню от него не зависит —
# это просто .efi, который кладётся на ESP. Значит его можно собирать и
# проверять в QEMU уже сейчас, не дожидаясь порта.
set -euo pipefail
cd "$(dirname "$0")"

ROOT="$PWD"
EDK2="${EDK2:-$ROOT/edk2}"
ARCH="${ARCH:-AARCH64}"
TARGET="${TARGET:-RELEASE}"
# clang собирает под aarch64 сам, поэтому кросс-gcc не нужен вовсе.
TOOLCHAIN="${TOOLCHAIN:-CLANGDWARF}"

if [ ! -d "$EDK2/.git" ]; then
    echo "== edk2 не найден, клонирую (нужен один раз) =="
    git clone --depth 1 --recurse-submodules --shallow-submodules \
        https://github.com/tianocore/edk2.git "$EDK2"
fi

# Пакет виден сборке как BootMenuPkg: кладём ссылку рядом с edk2.
mkdir -p "$ROOT/pkgroot"
ln -sfn "$ROOT" "$ROOT/pkgroot/BootMenuPkg"

export WORKSPACE="$EDK2"
export PACKAGES_PATH="$EDK2:$ROOT/pkgroot"
export CLANGDWARF_BIN="${CLANGDWARF_BIN:-/usr/bin/}"
export GCC5_AARCH64_PREFIX="${GCC5_AARCH64_PREFIX:-aarch64-linux-gnu-}"

cd "$EDK2"
if [ ! -x BaseTools/Source/C/bin/GenFw ]; then
    # Только C-часть: `make -C BaseTools` тянет за собой собственные тесты
    # edk2, а они падают на не связанной с нами ошибке импорта в FMMT.
    echo "== собираю BaseTools (один раз) =="
    make -C BaseTools/Source/C -j"$(nproc)"
fi
set +u
. ./edksetup.sh BaseTools
set -u

build -a "$ARCH" -t "$TOOLCHAIN" -b "$TARGET" \
      -p BootMenuPkg/BootMenuPkg.dsc \
      -m BootMenuPkg/BootMenu/BootMenu.inf

OUT="$EDK2/Build/BootMenuPkg/${TARGET}_${TOOLCHAIN}/$ARCH/BootMenu.efi"
cp -f "$OUT" "$ROOT/BootMenu.efi"
echo
echo "готово: $ROOT/BootMenu.efi"
ls -l "$ROOT/BootMenu.efi"
