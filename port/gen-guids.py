#!/usr/bin/env python3
"""Пересобрать таблицу GUID → имя для fv.py.

Два источника:

* `FILE DRIVER = <guid>` из fdf-файлов edk2-msm. У Qualcomm FILE_GUID
  драйвера не меняется от поколения к поколению, поэтому блоб из `uefi_a`
  cerro опознаётся по блобу прежнего SoC. Закомментированные записи тоже
  годятся — в шаблоне sm8550 весь список блобов как раз закомментирован.
* `FILE_GUID` из всех `.inf` дерева — для модулей самого edk2.
"""
import re, sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
MSM = HERE.parent / "edk2-msm"
OUT = HERE / "guids.txt"

FILE_RE = re.compile(r"FILE\s+\w+\s*=\s*([0-9A-Fa-f-]{36})\s*\{(.*?)\n\s*#?\s*\}", re.S)
UI_RE   = re.compile(r'SECTION\s+UI\s*=\s*"([^"]+)"')
DIR_RE  = re.compile(r"Drivers/[^/]+/([^/]+)/")


def main():
    if not MSM.is_dir():
        sys.exit(f"нет {MSM}")
    names, n_blob = {}, 0

    for f in (MSM / "Platform").rglob("*"):
        if f.suffix not in (".fdf", ".inc") or not f.is_file():
            continue
        for m in FILE_RE.finditer(f.read_text(errors="replace")):
            body = m.group(2)
            ui, d = UI_RE.search(body), DIR_RE.search(body)
            name = ui.group(1) if ui else (d.group(1) if d else None)
            if name and m.group(1).lower() not in names:
                names[m.group(1).lower()] = name
                n_blob += 1

    for root in ("Common/edk2", "Common/edk2-platforms", "Silicon", "Platform",
                 "GPLDrivers"):
        p = MSM / root
        if not p.is_dir():
            continue
        for f in p.rglob("*.inf"):
            try:
                txt = f.read_text(errors="replace")
            except OSError:
                continue
            g = re.search(r"^\s*FILE_GUID\s*=\s*([0-9A-Fa-f-]{36})", txt, re.M)
            b = re.search(r"^\s*BASE_NAME\s*=\s*(\S+)", txt, re.M)
            if g and b:
                names.setdefault(g.group(1).lower(), b.group(1))

    OUT.write_text(
        "# GUID → имя модуля. Пересобирается ./gen-guids.py, руками не правится.\n"
        "# Первая часть — из fdf edk2-msm (блобы Qualcomm), вторая — FILE_GUID\n"
        "# из .inf всего дерева (модули edk2).\n"
        + "".join(f"{g} {n}\n" for g, n in sorted(names.items(), key=lambda kv: kv[1].lower())))
    print(f"{OUT}: {len(names)} записей, из них от блобов Qualcomm {n_blob}")


if __name__ == "__main__":
    main()
