#!/usr/bin/env python3
"""Набор иконок по умолчанию.

Рисуются кодом, а не кладутся картинками: так их видно в истории правок,
и любую можно переделать, поменяв несколько чисел. Пользователь при этом
ничем не связан — любой PNG того же имени заменяет нашу.

Сглаживание сделано суперсэмплингом: рисуем вчетверо крупнее и усредняем.
В UEFI сглаживать нечем, а ступеньки на краях круга видно сразу.
"""
import struct, zlib, os, math

SIZE  = 192          # итоговый размер
SS    = 4            # кратность суперсэмплинга
S     = SIZE * SS

def new():
    return [[(0, 0, 0, 0)] * S for _ in range(S)]

def blend(dst, x, y, col):
    if 0 <= x < S and 0 <= y < S:
        dst[y][x] = col

def disc(img, cx, cy, r, col):
    for y in range(max(0, int(cy-r)), min(S, int(cy+r)+1)):
        dy = y - cy
        dx = math.sqrt(max(0.0, r*r - dy*dy))
        for x in range(max(0, int(cx-dx)), min(S, int(cx+dx)+1)):
            blend(img, x, y, col)

def ring(img, cx, cy, r, w, col, a0=0.0, a1=2*math.pi):
    steps = int(2 * math.pi * r * 1.5)
    for i in range(steps):
        a = a0 + (a1 - a0) * i / steps
        if a > a1: break
        disc(img, cx + r*math.cos(a), cy + r*math.sin(a), w/2, col)

def rrect(img, x0, y0, x1, y1, r, col):
    for y in range(max(0,int(y0)), min(S,int(y1)+1)):
        for x in range(max(0,int(x0)), min(S,int(x1)+1)):
            dx = max(x0 + r - x, 0, x - (x1 - r))
            dy = max(y0 + r - y, 0, y - (y1 - r))
            if dx*dx + dy*dy <= r*r:
                blend(img, x, y, col)

def tri(img, pts, col):
    xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
    def side(p, a, b):
        return (b[0]-a[0])*(p[1]-a[1]) - (b[1]-a[1])*(p[0]-a[0])
    for y in range(max(0,int(min(ys))), min(S,int(max(ys))+1)):
        for x in range(max(0,int(min(xs))), min(S,int(max(xs))+1)):
            p = (x, y)
            d1 = side(p, pts[0], pts[1]); d2 = side(p, pts[1], pts[2]); d3 = side(p, pts[2], pts[0])
            neg = (d1 < 0) or (d2 < 0) or (d3 < 0)
            pos = (d1 > 0) or (d2 > 0) or (d3 > 0)
            if not (neg and pos):
                blend(img, x, y, col)

def downsample(img):
    out = []
    for y in range(SIZE):
        row = []
        for x in range(SIZE):
            r=g=b=a=0
            for dy in range(SS):
                for dx in range(SS):
                    pr,pg,pb,pa = img[y*SS+dy][x*SS+dx]
                    r += pr*pa; g += pg*pa; b += pb*pa; a += pa
            n = SS*SS
            if a == 0:
                row.append((0,0,0,0))
            else:
                row.append((r//a, g//a, b//a, a//n))
        out.append(row)
    return out

def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag+data))

def save(path, px):
    raw = bytearray()
    for row in px:
        raw.append(0)
        for (r,g,b,a) in row:
            raw += bytes([r,g,b,a])
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
           + chunk(b"IEND", b""))
    open(path, "wb").write(png)
    return len(png)

W   = (232, 232, 236, 255)   # основной штрих
DIM = (138, 138, 148, 255)   # второстепенный
RED = (255, 107, 107, 255)   # опасное

def icon_android():
    img = new(); c = S/2
    rrect(img, c-64*SS, c-10*SS, c+64*SS, c+54*SS, 18*SS, W)       # корпус
    ring(img, c, c-10*SS, 64*SS, 0, W, math.pi, 2*math.pi)
    for sx in (-1, 1):                                              # антенны
        x0 = c + sx*46*SS; y0 = c-58*SS
        disc(img, x0, y0, 5*SS, W)
        for t in range(40):
            disc(img, x0 + sx*t*0.5*SS, y0 + t*0.6*SS, 4*SS, W)
    # полукруглая голова
    for y in range(int(c-62*SS), int(c-10*SS)):
        dy = (c-10*SS) - y
        dx = math.sqrt(max(0.0, (62*SS)**2 - dy*dy))
        for x in range(int(c-dx), int(c+dx)):
            blend(img, x, y, W)
    for sx in (-1, 1):                                              # глаза
        disc(img, c + sx*26*SS, c-34*SS, 7*SS, (14,14,17,255))
    return img

def icon_arch():
    img = new(); c = S/2
    tri(img, [(c, c-70*SS), (c-78*SS, c+62*SS), (c+78*SS, c+62*SS)], W)
    tri(img, [(c, c-18*SS), (c-44*SS, c+62*SS), (c+44*SS, c+62*SS)], (14,14,17,255))
    return img

def icon_recovery():
    img = new(); c = S/2
    ring(img, c, c, 58*SS, 14*SS, W, -0.4, math.pi*1.55)
    tri(img, [(c+34*SS, c-66*SS), (c+78*SS, c-34*SS), (c+28*SS, c-14*SS)], W)
    return img

def icon_bootloader():
    img = new(); c = S/2
    rrect(img, c-52*SS, c-52*SS, c+52*SS, c+52*SS, 14*SS, W)
    rrect(img, c-30*SS, c-30*SS, c+30*SS, c+30*SS, 8*SS, (14,14,17,255))
    for i in range(-2, 3):                                          # ножки
        for sx, sy in ((1,0), (-1,0), (0,1), (0,-1)):
            x0 = c + sx*62*SS + (0 if sx else i*22*SS)
            y0 = c + sy*62*SS + (0 if sy else i*22*SS)
            rrect(img, x0-6*SS, y0-6*SS, x0+6*SS, y0+6*SS, 3*SS, DIM)
    return img

def icon_edl():
    img = new(); c = S/2
    tri(img, [(c, c-72*SS), (c-82*SS, c+62*SS), (c+82*SS, c+62*SS)], RED)
    tri(img, [(c, c-44*SS), (c-56*SS, c+44*SS), (c+56*SS, c+44*SS)], (14,14,17,255))
    rrect(img, c-6*SS, c-24*SS, c+6*SS, c+22*SS, 6*SS, RED)
    disc(img, c, c+36*SS, 8*SS, RED)
    return img

def main():
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "esp/EFI/bootmenu/icons")
    os.makedirs(out, exist_ok=True)
    for name, fn in (("android", icon_android), ("arch", icon_arch),
                     ("recovery", icon_recovery), ("bootloader", icon_bootloader),
                     ("edl", icon_edl)):
        path = os.path.join(out, name + ".png")
        n = save(path, downsample(fn()))
        print(f"  {name+'.png':16s} {n:6d} байт  {SIZE}x{SIZE}")

main()
