#!/usr/bin/env python3
"""Перевести адреса из журнала UEFI в «модуль + смещение».

Карта берётся из самого журнала: DxeCore печатает строку вида

  Loading driver at 0x000AAF36000 EntryPoint=0x000AAF37000 UFSDxe.efi

и этого достаточно, чтобы отнести любой адрес к модулю. Смещение потом
подставляется прямо в дизассемблер блоба.

  ./map-pc.py ufs.log            — заменить адреса и показать сводку
  ./map-pc.py ufs.log --top 20   — только кто чаще всех вызывает
"""
import argparse
import re
import sys
from collections import Counter

# Имя модуля печатается только при наличии отладочных данных: у части
# блобов их нет, и строка обрывается после EntryPoint. Такие модули тоже
# нужны в карте, иначе их адреса остаются неопознанными.
LOAD = re.compile(r"Loading driver at 0x0*([0-9A-Fa-f]+)\s+EntryPoint=0x0*"
                  r"([0-9A-Fa-f]+)\s*(\S+)?")
# Ядро печатается другой строкой, а грузится выше драйверов: без него его
# адреса приписываются ближайшему модулю снизу и выглядят как нелепые
# смещения в полтора мегабайта.
CORE = re.compile(r"Loading DxeCore at 0x0*([0-9A-Fa-f]+)")
SITE = re.compile(r"<- 0x0*([0-9A-Fa-f]+)")


def build_map(lines):
    mods = []
    for line in lines:
        m = LOAD.search(line)
        if m:
            base = int(m.group(1), 16)
            name = m.group(3) or f"безымянный@0x{base:X}"
            mods.append((base, name))
            continue
        m = CORE.search(line)
        if m:
            mods.append((int(m.group(1), 16), "DxeCore"))
    mods.sort()
    return mods


def where(mods, addr):
    """Ближайший модуль, начинающийся не позже адреса."""
    best = None
    for base, name in mods:
        if base <= addr:
            best = (base, name)
        else:
            break
    if best is None:
        return f"0x{addr:X}"
    return f"{best[1]}+0x{addr - best[0]:X}"


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file")
    ap.add_argument("--top", type=int, default=15)
    ap.add_argument("--tail", type=int, default=14,
                    help="сколько последних снимков показать")
    ap.add_argument("--quiet", action="store_true",
                    help="только сводка, без самих строк")
    args = ap.parse_args()

    lines = open(args.file, encoding="utf-8", errors="replace").read().splitlines()
    mods = build_map(lines)
    print(f"  модулей в карте: {len(mods)}", file=sys.stderr)

    sites = Counter()
    ticks = Counter()
    last = []
    for line in lines:
        is_tick = line.lstrip().startswith("tick #")

        def sub(m):
            addr = int(m.group(1), 16)
            name = where(mods, addr)
            # Снимки таймера считаем отдельно: по ним видно место
            # застревания, а вызовы служб ядра — совсем другая картина.
            (ticks if is_tick else sites)[name] += 1
            return f"<- {name}"

        out = SITE.sub(sub, line)
        # Хвост снимков важнее самых частых: зависание — это последнее, что
        # происходит, а частое может быть просто горячей функцией.
        if is_tick or out.lstrip().startswith("залип"):
            last.append(out)
        if not args.quiet:
            print(out)

    if last:
        print(f"\n  последние снимки ({len(last)} всего):", file=sys.stderr)
        for line in last[-args.tail:]:
            print(f"    {line}", file=sys.stderr)

    if ticks:
        print(f"\n  снимки таймера (из {sum(ticks.values())}):", file=sys.stderr)
        for name, count in ticks.most_common(args.top):
            print(f"    {count:7}  {name}", file=sys.stderr)
    else:
        print("\n  снимков таймера нет: прерывание так и не приходит",
              file=sys.stderr)

    print(f"\n  чаще всего вызывают (из {sum(sites.values())}):", file=sys.stderr)
    for name, count in sites.most_common(args.top):
        print(f"    {count:7}  {name}", file=sys.stderr)


if __name__ == "__main__":
    main()
