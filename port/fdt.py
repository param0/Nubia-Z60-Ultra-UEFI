#!/usr/bin/env python3
"""Разбор дерева устройства и черновик карты памяти для порта UEFI.

Читает живое дерево, снятое с телефона, и достаёт из него то, что нужно
заполнить в Silicon/Qualcomm/sm8650: банки памяти, зарезервированные
области, фреймбуфер заставки, разрешение панели, базы GIC и UART.

Карта памяти в edk2-msm — это разбор того, что XBL оставляет устройству.
Выдумать её нельзя: ошибка даёт чёрный экран без единого сообщения.
"""
import struct, sys, os

MAGIC = 0xD00DFEED
BEGIN, END, PROP, NOP, FDT_END = 1, 2, 3, 4, 9

class Node:
    def __init__(self, name, parent=None):
        self.name, self.parent = name, parent
        self.props, self.kids = {}, []
    def path(self):
        p, n = [], self
        while n is not None and n.name != "":
            p.append(n.name); n = n.parent
        return "/" + "/".join(reversed(p))
    def find(self, name):
        for k in self.kids:
            if k.name == name or k.name.startswith(name + "@"): return k
        return None

def parse(buf):
    magic, total, off_s, off_str, off_rsv, ver, last, boot, size_str, size_s = \
        struct.unpack_from(">10I", buf, 0)
    if magic != MAGIC:
        raise ValueError("не дерево устройства: magic %#x" % magic)
    strings = buf[off_str:off_str+size_str]
    pos = off_s
    root = cur = None
    while pos < off_s + size_s:
        tok = struct.unpack_from(">I", buf, pos)[0]; pos += 4
        if tok == BEGIN:
            end = buf.index(b"\0", pos)
            name = buf[pos:end].decode("utf-8", "replace")
            pos = (end + 4) & ~3
            n = Node(name, cur)
            if cur is None: root = n
            else: cur.kids.append(n)
            cur = n
        elif tok == END:
            cur = cur.parent
        elif tok == PROP:
            ln, nameoff = struct.unpack_from(">II", buf, pos); pos += 8
            e = strings.index(b"\0", nameoff)
            pname = strings[nameoff:e].decode()
            cur.props[pname] = buf[pos:pos+ln]
            pos = (pos + ln + 3) & ~3
        elif tok in (NOP,):
            pass
        elif tok == FDT_END:
            break
        else:
            raise ValueError("неизвестный маркер %#x" % tok)
    return root, buf[off_rsv:off_s]

def cells(data, n):
    return [struct.unpack_from(">I", data, i*4)[0] for i in range(n)]

def cell_count(node, prop, default):
    """Число ячеек берётся у РОДИТЕЛЯ, а не угадывается.

    Ошибка здесь сдвигает всю карту памяти, а проявляется это чёрным
    экраном без единого сообщения — поэтому никаких умолчаний наугад."""
    p = node.parent
    while p is not None:
        if prop in p.props:
            return struct.unpack(">I", p.props[prop])[0]
        p = p.parent
    return default

def reg_pairs(node, ac=None, sc=None):
    d = node.props.get("reg")
    if not d: return []
    if ac is None: ac = cell_count(node, "#address-cells", 2)
    if sc is None: sc = cell_count(node, "#size-cells", 2)
    if ac == 0 or (ac + sc) == 0: return []
    step = (ac + sc) * 4
    out = []
    for i in range(0, len(d) - step + 1, step):
        a = 0
        for k in range(ac): a = (a << 32) | struct.unpack_from(">I", d, i + k*4)[0]
        s = 0
        for k in range(sc): s = (s << 32) | struct.unpack_from(">I", d, i + (ac+k)*4)[0]
        out.append((a, s))
    return out

def human(n):
    for u, d in (("ГиБ", 1<<30), ("МиБ", 1<<20), ("КиБ", 1<<10)):
        if n >= d and n % d == 0: return f"{n//d} {u}"
    for u, d in (("ГиБ", 1<<30), ("МиБ", 1<<20), ("КиБ", 1<<10)):
        if n >= d: return f"{n/d:.2f} {u}"
    return f"{n} Б"

def walk(n, fn, depth=0):
    fn(n, depth)
    for k in n.kids: walk(k, fn, depth+1)

def main():
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "dump/live.dtb")
    buf = open(path, "rb").read()
    root, rsv = parse(buf)

    print("== модель ==")
    for p in ("model", "compatible"):
        if p in root.props:
            print(f"  {p}: {root.props[p].decode('utf-8','replace').replace(chr(0),' ').strip()}")

    print("\n== банки памяти ==")
    total = 0
    for k in root.kids:
        if k.name == "memory" or k.name.startswith("memory@"):
            for a, s in reg_pairs(k):
                total += s
                print(f"  {a:#014x} .. {a+s-1:#014x}  {human(s)}")
    print(f"  всего: {human(total)}")

    print("\n== зарезервированные области (основа карты памяти) ==")
    rm = root.find("reserved-memory")
    if rm:
        rows = []
        for k in rm.kids:
            regs = reg_pairs(k)
            if not regs:
                sz = k.props.get("size")
                rows.append((None, struct.unpack(">Q", sz)[0] if sz and len(sz)==8 else 0, k.name, "динамическая"))
                continue
            for a, s in regs:
                comp = k.props.get("compatible", b"").decode("utf-8","replace").replace("\0"," ").strip()
                rows.append((a, s, k.name, comp))
        for a, s, name, comp in sorted(rows, key=lambda r: (r[0] is None, r[0] or 0)):
            addr = f"{a:#014x}" if a is not None else "  (без адреса)"
            print(f"  {addr}  {human(s):>10}  {name:<34} {comp}")
        print(f"  всего областей: {len(rows)}")
    else:
        print("  узла reserved-memory нет")

    print("\n== кандидаты на фреймбуфер заставки ==")
    found = False
    def look_fb(n, d):
        nonlocal found
        nm = n.name.lower()
        if any(w in nm for w in ("splash", "framebuffer", "cont_splash", "fb_region", "display")):
            regs = reg_pairs(n)
            for a, s in regs:
                print(f"  {n.path():<52} {a:#012x}  {human(s)}")
                found = True
            if not regs:
                print(f"  {n.path():<52} (без reg)")
                found = True
    walk(root, look_fb)
    if not found: print("  не найдено")

    print("\n== панель ==")
    def look_panel(n, d):
        for key in ("qcom,mdss-dsi-panel-width", "qcom,mdss-dsi-panel-height"):
            if key in n.props:
                v = struct.unpack(">I", n.props[key])[0]
                print(f"  {n.name}: {key} = {v}")
        if "width-mm" in n.props and "height-mm" in n.props:
            print(f"  {n.name}: физический размер "
                  f"{struct.unpack('>I', n.props['width-mm'])[0]}x"
                  f"{struct.unpack('>I', n.props['height-mm'])[0]} мм")
    walk(root, look_panel)

    print("\n== GIC, таймер, UART ==")
    def look_hw(n, d):
        comp = n.props.get("compatible", b"").decode("utf-8","replace")
        if "arm,gic-v3" in comp:
            for a, s in reg_pairs(n):
                print(f"  GIC   {a:#012x}  {human(s)}")
        if "geni" in comp and "uart" in comp:
            for a, s in reg_pairs(n):
                print(f"  UART  {a:#012x}  {human(s)}  ({n.name})")
        if "arm,armv8-timer" in comp:
            print(f"  таймер: {n.name}")
    walk(root, look_hw)

    holes_report(root)

    print("\n== chosen ==")
    ch = root.find("chosen")
    if ch:
        for k, v in ch.props.items():
            if k in ("bootargs", "stdout-path"):
                print(f"  {k}: {v.decode('utf-8','replace').strip(chr(0))[:200]}")

def holes_report(root):
    """Свободные куски DDR — кандидаты под UEFI FD.

    FD_BASE в edk2-msm выбирает сам порт: это область, которую не занимает
    ни одна вырезка XBL. Берём объявленную память, вычитаем зарезервированное
    и смотрим, куда влезут 32 МиБ."""
    mem, rsv = [], []
    for k in root.kids:
        if k.name == "memory" or k.name.startswith("memory@"):
            mem += [(a, a+s) for a, s in reg_pairs(k) if s > 0]
    rm = root.find("reserved-memory")
    if rm:
        for k in rm.kids:
            rsv += [(a, a+s) for a, s in reg_pairs(k) if s > 0]
    mem.sort(); rsv.sort()

    print("\n== свободные куски ниже 4 ГиБ (кандидаты под UEFI FD) ==")
    best = []
    for lo, hi in mem:
        if lo >= 0x100000000: continue
        hi = min(hi, 0x100000000)
        cuts = [(max(a, lo), min(b, hi)) for a, b in rsv if b > lo and a < hi]
        cuts.sort()
        pos = lo
        for a, b in cuts:
            if a > pos:
                best.append((pos, a))
            pos = max(pos, b)
        if pos < hi:
            best.append((pos, hi))
    for a, b in sorted(best, key=lambda r: r[1]-r[0], reverse=True)[:8]:
        size = b - a
        mark = "  <= влезут 32 МиБ" if size >= 0x2000000 else ""
        print(f"  {a:#012x} .. {b-1:#012x}  {human(size):>10}{mark}")
    if not best:
        print("  не найдено")

if __name__ == "__main__":
    main()
