#!/usr/bin/env python3
"""Сборка PlatformMemoryMapLib.c из живого дерева устройства.

Таблица в edk2-msm — это разбор того, что XBL оставляет устройству. Для
cerro там сорок с лишним областей, и переписывать их руками значит
ошибиться. Ошибка даёт чёрный экран без единого сообщения: UART наружу не
выведен, отлаживать нечем. Поэтому таблица собирается кодом из дерева.

Что делает:
  * зарезервированные области становятся строками Reserv;
  * промежутки между ними — обычной памятью Conv;
  * под UEFI вырезается блок по FD_BASE со всем, что нужно самой прошивке;
  * память выше 4 ГиБ добавляется отдельными строками.

Регистровые области сюда не попадают: их адреса у SM8650 свои, и брать их
от sm8550 наугад нельзя. Они переносятся отдельно и помечаются.
"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fdt import parse, reg_pairs, human

# Начало свободной области сразу за вырезками прошивок (adspslpi кончается
# на 0xA1F00000). Блок UEFI целиком — это ~165 МиБ вместе с кучей DXE, и от
# 0xCE000000 он налезал на tz_merged_region@d8000000: проверка внизу поймала.
FD_BASE  = 0xA2000000
FD_SIZE  = 0x02000000
LIMIT_4G = 0x100000000

# Служебные области самой прошивки. Размеры — как у рабочих портов: они
# подобраны под edk2 и от аппарата не зависят.
UEFI_BLOCK = [
    ("UEFI FD",        FD_SIZE,    "AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK"),
    ("SEC Heap",       0x0008C000, "AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN"),
    ("CPU Vectors",    0x00001000, "AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK"),
    ("MMU PageTables", 0x00003000, "AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN"),
    ("UEFI Stack",     0x00040000, "AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN"),
    ("Log Buffer",     0x00008000, "AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN"),
    ("Info Blk",       0x00001000, "AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN"),
    ("Sched Heap",     0x00400000, "AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN"),
    ("FV Region",      0x00100000, "AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN"),
    # Между служебными областями прошивки и кодом стоковой UEFI остаётся
    # дыра. Отдавать её аллокатору нельзя — куча должна быть сплошной, а
    # по 0xA7000000 лежит чужой код, — поэтому просто помечаем занятой.
    ("UEFI Resv",      0xA7000000 - (FD_BASE + 0x25D9000),
                       "AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN"),
    # Код стоковой UEFI: её ELF грузится ровно сюда (видно в заголовке
    # раздела uefi_a). В нём живут интерфейсы планировщика и расширения
    # дерева устройства, которые ищет PlatformPeiLib. Имя важно — по нему
    # область и находится, как в порту SM8650 для OnePlus 13R.
    ("FD Reserved",    0x00100000, "AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN"),
    # Куча DXE целиком за кодом XBL, одним куском. На неё же опирается
    # стек: SEC кладёт его в конец этой области.
    ("DXE Heap",       0x08000000, "AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN"),
    # Страница под Apps HOB. В дереве устройства её нет: это область самой
    # прошивки, блобы Qualcomm читают её по адресу из таблицы
    # DeviceConfigurationMap (ключ APPS_HOB_ADDRESS). У образца она отдельной
    # строкой карты, а у нас без неё страница оставалась обычной свободной
    # памятью, и аллокатор мог её отдать. Идёт последней, чтобы не сдвигать
    # уже проверенные адреса блока.
    ("Apps Hob",       0x00001000, "AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN"),
]

RESERVED_ATTR = "AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN"
FREE_ATTR     = "AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN"
# Промежутки между вырезками помечаются занятыми, а не свободными.
#
# Сначала я объявил свободным всё, что не занято вырезками. Это оказалось
# слишком смело: то, что свободно для ядра Linux, не обязано быть свободным
# во время работы UEFI — там ещё живут XBL и TZ. Ядро DXE бралось строить
# службы памяти по такой карте и падало.
#
# Теперь единственная большая свободная область — куча DXE внутри блока
# UEFI, который мы сами и разместили в заведомо свободном месте.
GAP_ATTR      = "AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN"
SPLASH_ATTR   = "AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN"

def pretty(name):
    """Имя узла дерева -> имя для таблицы: без адреса и подчёркиваний."""
    n = name.split("@")[0].replace("_region", "").replace("_", " ").strip()
    return (n[:1].upper() + n[1:])[:19] or "Reserved"

def collect(root):
    res, mem = [], []
    rm = root.find("reserved-memory")
    if rm:
        for k in rm.kids:
            for a, s in reg_pairs(k):
                if s > 0:
                    res.append((a, s, pretty(k.name), k.name))
    for k in root.kids:
        if k.name == "memory" or k.name.startswith("memory@"):
            mem += [(a, s) for a, s in reg_pairs(k) if s > 0]
    res.sort(); mem.sort()
    return res, mem

def rows_for(res, mem):
    """Строки таблицы: зарезервированное как есть, промежутки — обычной памятью."""
    lo = min([a for a, _ in mem] + [a for a, _, _, _ in res])
    hi = max([a + s for a, s in mem if a < LIMIT_4G] +
             [a + s for a, s, _, _ in res if a < LIMIT_4G])
    lo = lo & ~0xFFFFF                      # вниз до мегабайта
    rows, pos = [], lo

    blocked = sorted([(a, a + s, n) for a, s, n, _ in res if a < LIMIT_4G])
    # Блок UEFI вставляется как обычная вырезка — он тоже занимает память.
    ub, off = [], FD_BASE
    for name, size, attr in UEFI_BLOCK:
        ub.append((off, off + size, name, attr))
        off += size
    uefi_end = off

    def overlaps(a, b):
        return any(not (b <= x or a >= y) for x, y, _ in blocked)
    if overlaps(FD_BASE, uefi_end):
        print(f"!! блок UEFI {FD_BASE:#x}..{uefi_end:#x} налезает на вырезку XBL", file=sys.stderr)
        sys.exit(1)

    marks = sorted(blocked + [(a, b, n) for a, b, n, _ in ub])
    uefi_attr = {n: a for _, _, n, a in ub}

    for a, b, name in marks:
        if a > pos:
            rows.append((pos, a - pos, "RAM Partition", GAP_ATTR))
        if name in uefi_attr:
            attr = uefi_attr[name]
        elif "plash" in name:
            attr = SPLASH_ATTR
        else:
            attr = RESERVED_ATTR
        rows.append((a, b - a, name, attr))
        pos = max(pos, b)
    if pos < hi:
        rows.append((pos, hi - pos, "RAM Partition", GAP_ATTR))

    # Память выше 4 ГиБ пока не отдаём: для меню загрузки её не нужно, а
    # лишние области только увеличивают таблицы трансляции.
    for a, s in mem:
        if a >= LIMIT_4G:
            rows.append((a, s, "RAM Partition", GAP_ATTR))
    return rows

def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "dump/live.dtb"
    root, _ = parse(open(path, "rb").read())
    res, mem = collect(root)
    rows = rows_for(res, mem)

    out = []
    out.append("    /* Name               Address     Length      HobOption        "
               "ResourceAttribute    ArmAttributes")
    out.append("                                                          ResourceType"
               "          MemoryType */")
    out.append("")
    out.append("    /* Собрано genmap.py из живого дерева устройства cerro. */")
    prev_hi = None
    for a, s, name, attr in rows:
        if prev_hi is not None and a >= LIMIT_4G > prev_hi:
            out.append("")
            out.append("    /* Память выше 4 ГиБ */")
        out.append(f'    {{"{name}",{" " * max(1, 20 - len(name))}'
                   f'0x{a:08X}, 0x{s:08X}, {attr}}},')
        prev_hi = a + s

    open("memmap-cerro.inc", "w").write("\n".join(out) + "\n")
    total_res = sum(s for _, s, n, at in rows if "Reserv" in at)
    total_free = sum(s for _, s, n, at in rows if "Conv" in at)
    print(f"строк: {len(rows)}")
    print(f"  зарезервировано: {human(total_res)}")
    print(f"  свободно:        {human(total_free)}")
    print(f"  блок UEFI:       {FD_BASE:#x}, {human(sum(x[1] for x in UEFI_BLOCK))}")
    print("записано: memmap-cerro.inc")

main()
