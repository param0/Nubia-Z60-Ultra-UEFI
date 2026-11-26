#!/usr/bin/env python3
"""Проверка готовой карты памяти.

Наложение областей или дыра в описании DDR дают чёрный экран без единого
сообщения — ровно так же, как неверный адрес. Поэтому таблица проверяется
отдельно от того, кто её сделал.
"""
import re, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fdt import parse, reg_pairs, human

LIMIT_4G = 0x100000000

def load(path):
    rows = []
    for ln, line in enumerate(open(path), 1):
        m = re.match(r'\s*\{"([^"]+)",\s*0x([0-9A-Fa-f]+),\s*0x([0-9A-Fa-f]+),\s*(.+)\},', line)
        if m:
            rows.append((int(m.group(2), 16), int(m.group(3), 16), m.group(1), m.group(4), ln))
    return rows

DDR_BASE = 0x80000000

def main():
    allrows = load(sys.argv[1] if len(sys.argv) > 1 else "memmap-cerro.inc")
    # Регистровые области живут ниже DDR и сплошными быть не обязаны —
    # проверяем только описание памяти.
    rows = [r for r in allrows if r[0] >= DDR_BASE]
    regs = [r for r in allrows if r[0] <  DDR_BASE]
    dtb  = sys.argv[2] if len(sys.argv) > 2 else "dump/live.dtb"
    fails = 0
    def bad(msg):
        nonlocal fails
        print("  FAIL", msg); fails += 1
    def ok(msg):
        print("  ok  ", msg)

    print(f"== таблица: {len(rows)} строк ==")

    # 1. Нулевых размеров быть не должно
    zero = [r for r in rows if r[1] == 0]
    if zero: bad(f"области нулевого размера: {[r[2] for r in zero]}")
    else:    ok("нет областей нулевого размера")

    # 2. Порядок и наложения
    s = sorted(rows)
    if [r[4] for r in s] != [r[4] for r in rows]:
        bad("строки не по возрастанию адреса")
    else:
        ok("строки по возрастанию адреса")
    over = []
    for a, b in zip(s, s[1:]):
        if a[0] + a[1] > b[0]:
            over.append(f"{a[2]}({a[0]:#x}+{a[1]:#x}) и {b[2]}({b[0]:#x})")
    if over: bad("наложения: " + "; ".join(over[:3]))
    else:    ok("наложений нет")

    # 3. Сплошное покрытие ниже 4 ГиБ
    low = [r for r in s if r[0] < LIMIT_4G]
    gaps = []
    for a, b in zip(low, low[1:]):
        if a[0] + a[1] != b[0]:
            gaps.append(f"{a[0]+a[1]:#x}..{b[0]:#x} ({human(b[0]-a[0]-a[1])})")
    if gaps: bad("дыры в описании: " + "; ".join(gaps[:3]))
    else:    ok("ниже 4 ГиБ описание сплошное")

    # 4. Все вырезки из дерева присутствуют с теми же адресами
    root, _ = parse(open(dtb, "rb").read())
    rm = root.find("reserved-memory")
    want = {}
    if rm:
        for k in rm.kids:
            for aa, ss in reg_pairs(k):
                if ss > 0 and aa < LIMIT_4G:
                    want[aa] = (ss, k.name)
    have = {r[0]: (r[1], r[2]) for r in rows}
    miss = [f"{a:#x} {n}" for a, (sz, n) in want.items() if a not in have]
    if miss: bad(f"вырезки XBL потеряны ({len(miss)}): " + ", ".join(miss[:3]))
    else:    ok(f"все {len(want)} вырезок XBL на месте")
    wrong = [f"{a:#x} {n}: {have[a][0]:#x} вместо {sz:#x}"
             for a, (sz, n) in want.items() if a in have and have[a][0] != sz]
    if wrong: bad("размеры не совпали: " + ", ".join(wrong[:3]))
    else:     ok("размеры вырезок совпадают")

    # 5. Вырезки не должны быть отмечены свободными
    mism = [r[2] for r in rows if r[0] in want and "Conv" in r[3]]
    if mism: bad(f"вырезка отмечена свободной: {mism[:3]}")
    else:    ok("вырезки не отмечены свободными")

    # 6. Блок UEFI сплошной
    names = ["UEFI FD", "SEC Heap", "CPU Vectors", "MMU PageTables", "UEFI Stack",
             "Log Buffer", "Info Blk", "Sched Heap", "FV Region", "DXE Heap"]
    idx = {r[2]: r for r in rows}
    if all(n in idx for n in names):
        pos = idx["UEFI FD"][0]
        broken = [n for n in names
                  if (idx[n][0] != pos) or not (pos := idx[n][0] + idx[n][1])]
        if broken: bad(f"блок UEFI разорван на {broken[0]}")
        else:      ok(f"блок UEFI сплошной: {idx['UEFI FD'][0]:#x}..{pos:#x}")
    else:
        bad("в блоке UEFI не хватает областей: " + ", ".join(n for n in names if n not in idx))

    # 7. Фреймбуфер заставки не должен попасть в свободные
    sp = [r for r in rows if "plash" in r[2]]
    if not sp: bad("области заставки нет")
    elif "Conv" in sp[0][3]: bad("заставка отмечена свободной памятью")
    else: ok(f"заставка {sp[0][0]:#x}, {human(sp[0][1])}, режим WRITE_THROUGH_XN"
             if "WRITE_THROUGH" in sp[0][3] else "заставка есть, но режим кэширования иной")

    # Регистровые области перенесены от sm8550. Проверяем ВХОЖДЕНИЕ, а не
    # точное совпадение: UART 0x89c000 лежит внутри области QUP, и требовать
    # отдельной строки на него неверно.
    def covered(addr):
        return any(r[0] <= addr < r[0] + r[1] for r in regs)

    def nodes(pred):
        from fdt import walk
        out = []
        def w(n, d):
            c = n.props.get("compatible", b"").decode("utf-8", "replace")
            if pred(n, c):
                out.append((n, reg_pairs(n)))
        walk(root, w)
        return out

    for label, pred in (("IMEM", lambda n, c: "imem" in n.name.lower()),
                        ("UART", lambda n, c: "geni" in c and "uart" in c)):
        found = nodes(pred)
        if not found:
            continue
        bad_ones = [f"{a:#x}" for _, regs2 in found for a, _ in regs2 if not covered(a)]
        if bad_ones:
            bad(f"{label}: не покрыто регистровыми областями: {bad_ones[:3]}")
        else:
            ok(f"{label}: все адреса из дерева покрыты")

    # GIC в карте памяти не описывают — он задаётся PCD в .dsc платформы.
    dsc = sys.argv[3] if len(sys.argv) > 3 else None
    if dsc and os.path.exists(dsc):
        txt = open(dsc).read()
        want = {}
        gic = [n for n, _ in nodes(lambda n, c: "arm,gic-v3" in c)
               and nodes(lambda n, c: "arm,gic-v3" in c) if "msi" not in n.name]
        if gic:
            rp = reg_pairs(gic[0])
            if len(rp) >= 2:
                want["PcdGicDistributorBase"]    = rp[0][0]
                want["PcdGicRedistributorsBase"] = rp[1][0]
        for pcd, addr in want.items():
            m = re.search(pcd + r"\|0x([0-9A-Fa-f]+)", txt)
            if not m:
                bad(f"{pcd} в .dsc не задан, в дереве {addr:#x}")
            elif int(m.group(1), 16) != addr:
                bad(f"{pcd}: в .dsc {int(m.group(1),16):#x}, в дереве {addr:#x}")
            else:
                ok(f"{pcd} совпал с деревом ({addr:#x})")

    print(f"\nитог: провалено {fails}")
    return 1 if fails else 0

sys.exit(main())
