#!/usr/bin/env python3
"""Разбор тома прошивки UEFI (FV/FFS) без UEFITool.

Нужен, чтобы достать драйверы Qualcomm из стокового раздела `uefi_a`
телефона: UFSDxe и всё, на что он опирается. Для SM8650 этих блобов нет
нигде, кроме самого аппарата.

Том ищется перебором подписи `_FVH`, а не разбором ELF: образ `uefi` — это
ELF с сегментами, внутри которых ещё и сжатые вложенные тома. Перебор
находит их все одинаково, на любой глубине.

  ./fv.py list   uefi_a.img
  ./fv.py unpack uefi_a.img -o out/
"""
import argparse, gzip, lzma, struct, sys, uuid, zlib

zlib_error = zlib.error
from pathlib import Path

FVH = b"_FVH"

# Типы файлов FFS, которые нам интересны по имени.
FT = {0x01: "RAW", 0x02: "FREEFORM", 0x03: "SEC_CORE", 0x04: "PEI_CORE",
      0x05: "DXE_CORE", 0x06: "PEIM", 0x07: "DRIVER",
      0x08: "COMBINED_PEIM_DRIVER", 0x09: "APPLICATION", 0x0A: "SMM",
      0x0B: "FV_IMAGE", 0x0C: "COMBINED_SMM_DXE", 0xF0: "PAD"}

# Типы секций.
S_COMPRESSION, S_GUID_DEFINED = 0x01, 0x02
S_PE32, S_PIC, S_TE = 0x10, 0x11, 0x12
S_DXE_DEPEX, S_VERSION, S_UI, S_PEI_DEPEX = 0x13, 0x14, 0x15, 0x1B
S_FV_IMAGE, S_RAW = 0x17, 0x19

G_LZMA    = uuid.UUID("ee4e5898-3914-4259-9d6e-dc7bd79403cf")
G_LZMA_F86= uuid.UUID("d42ae6bd-1352-4bfb-909a-ca72a6eae889")
G_CRC32   = uuid.UUID("fc1bcdb0-7d31-49aa-936a-a4600d9dd083")
G_BROTLI  = uuid.UUID("3d532050-5cda-4fd0-879e-0f7f630d5afb")
# Этим GUID Qualcomm заворачивает вложенные тома в gzip. В спецификации
# edk2 его нет: у cerro оба тома с драйверами лежат именно так.
G_QC_GZIP = uuid.UUID("1d301fe9-be79-4353-91c2-d23bc959ae0c")


def load_guid_names():
    """Таблица GUID → имя рядом со скриптом, собирается gen-guids.py."""
    t = Path(__file__).with_name("guids.txt")
    out = {}
    if t.exists():
        for line in t.read_text().splitlines():
            if line.startswith("#") or not line.strip():
                continue
            g, _, name = line.partition(" ")
            out[g.strip().lower()] = name.strip()
    return out


NAMES = load_guid_names()


def guid(b):
    """GUID из EFI-порядка байт (три первых поля little-endian)."""
    return uuid.UUID(bytes_le=bytes(b))


def u24(b):
    return b[0] | b[1] << 8 | b[2] << 16


def ungzip(data):
    try:
        return gzip.decompress(data)
    except (OSError, EOFError, zlib_error):
        # Поток бывает обрезан по границе секции — берём распакованное.
        try:
            d = zlib.decompressobj(16 + zlib.MAX_WBITS)
            out = d.decompress(data)
            return out or None
        except zlib.error:
            return None


def unlzma(data):
    """Распаковать LZMA в виде, в котором её пишет edk2 (формат .lzma)."""
    # Поле размера в заголовке .lzma от edk2 бывает заполнено не до конца,
    # поэтому пробуем и как есть, и подменив размер на «неизвестен».
    for d in (data, data[:5] + b"\xff" * 8 + data[13:]):
        try:
            return lzma.decompress(d, format=lzma.FORMAT_ALONE)
        except lzma.LZMAError:
            continue
        except EOFError:
            # Поток обрезан — берём то, что успели распаковать.
            dec = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
            try:
                return dec.decompress(d)
            except lzma.LZMAError:
                continue
    return None


class Section:
    def __init__(self, type_, body, sub_guid=None):
        self.type, self.body, self.sub_guid = type_, body, sub_guid


def parse_sections(data):
    """Секции одного файла FFS. Возвращает плоский список, вложенные
    сжатые секции распаковываются и разбираются тут же."""
    out, off = [], 0
    while off + 4 <= len(data):
        size = u24(data[off:off + 3])
        stype = data[off + 3]
        hdr = 4
        if size == 0xFFFFFF:                      # расширенный размер
            if off + 8 > len(data):
                break
            size = struct.unpack_from("<I", data, off + 4)[0]
            hdr = 8
        if size < hdr or off + size > len(data):
            break
        body = data[off + hdr:off + size]

        if stype == S_GUID_DEFINED:
            g = guid(body[:16])
            doff, attr = struct.unpack_from("<HH", body, 16)
            payload = body[doff - hdr:] if doff >= hdr else body[20:]
            inner = None
            if g in (G_LZMA, G_LZMA_F86):
                inner = unlzma(payload)
            elif g == G_QC_GZIP or payload[:3] == b"\x1f\x8b\x08":
                inner = ungzip(payload)
            elif g in (G_CRC32, G_BROTLI) or attr & 0x01:
                # CRC32 — просто данные после заголовка; Brotli не трогаем.
                inner = payload if g == G_CRC32 else None
            if inner:
                out.extend(parse_sections(inner))
                out.append(Section(S_GUID_DEFINED, inner, g))
            else:
                out.append(Section(S_GUID_DEFINED, payload, g))
        elif stype == S_COMPRESSION:
            _, ctype = struct.unpack_from("<IB", body, 0)
            payload = body[5:]
            inner = payload if ctype == 0 else unlzma(payload)
            if inner:
                out.extend(parse_sections(inner))
        else:
            out.append(Section(stype, body))
        # Секции внутри файла выровнены по 4 байта (файлы в томе — по 8).
        # С выравниванием по 8 секция после короткого depex читалась как
        # мусор, и PE32 терялся.
        off += (size + 3) & ~3
    return out


class File:
    def __init__(self, name, type_, data, fv_index):
        self.name, self.type, self.data, self.fv = name, type_, data, fv_index
        self.sections = parse_sections(data) if type_ not in (0x01, 0xF0) else []

    def section(self, t):
        for s in self.sections:
            if s.type == t:
                return s.body
        return None

    @property
    def ui(self):
        b = self.section(S_UI)
        if not b:
            return None
        try:
            return b.decode("utf-16-le").rstrip("\x00") or None
        except UnicodeDecodeError:
            return None

    @property
    def pdb_name(self):
        """Имя модуля из отладочной записи PE32 — когда секции UI нет."""
        pe = self.section(S_PE32) or self.section(S_TE)
        if not pe:
            return None
        i = pe.find(b"RSDS")
        if i < 0:
            return None
        end = pe.find(b"\x00", i + 24)
        path = pe[i + 24:end if end > 0 else i + 280]
        try:
            stem = path.decode("ascii").replace("\\", "/").split("/")[-1]
        except UnicodeDecodeError:
            return None
        return stem[:-4] if stem.lower().endswith(".pdb") else (stem or None)

    @property
    def label(self):
        return (self.ui or NAMES.get(str(self.name).lower())
                or self.pdb_name or str(self.name).upper())

    @property
    def named(self):
        """Опознан ли файл — чтобы отличить известное от неизвестного."""
        return bool(self.ui or NAMES.get(str(self.name).lower()) or self.pdb_name)


def parse_fv(buf, start, fv_index):
    """Файлы одного тома. Возвращает (файлы, длина тома)."""
    if start + 64 > len(buf):
        return [], 0
    fv_len, = struct.unpack_from("<Q", buf, start + 32)
    hdr_len, = struct.unpack_from("<H", buf, start + 48)
    attrs, = struct.unpack_from("<I", buf, start + 44)
    if not (0 < hdr_len < 0x400) or not (0 < fv_len <= len(buf) - start):
        return [], 0
    erase_ff = bool(attrs & 0x800)                # EFI_FVB2_ERASE_POLARITY
    free = 0xFF if erase_ff else 0x00

    files, off = [], start + hdr_len
    end = start + fv_len
    while off + 24 <= end:
        name = buf[off:off + 16]
        ftype, fattr = buf[off + 18], buf[off + 19]
        size = u24(buf[off + 20:off + 23])
        state = buf[off + 23]
        hdr = 24
        if fattr & 0x01:                          # FFS_ATTRIB_LARGE_FILE
            # У тома, набитого под завязку, последняя запись упирается в
            # конец буфера — читать расширенный размер уже нечем.
            if off + 32 > end:
                break
            size, = struct.unpack_from("<Q", buf, off + 24)
            hdr = 32
        # Конец тома — не любое имя из FF: первым файлом часто идёт
        # выравнивающий PAD, у которого имя тоже FF. Признак конца — тип и
        # размер, стёртые вместе с именем.
        blank = all(b == free for b in name)
        if (blank and ftype == free) or size == 0xFFFFFF or size < hdr \
                or off + size > end:
            break
        # Биты состояния при erase polarity 1 инвертированы.
        st = state ^ 0xFF if erase_ff else state
        ok = (st & 0x04) and not (st & 0x10)      # данные целы, не удалён
        if ftype not in (0xF0, free) and ok:
            files.append(File(guid(name), ftype, buf[off + hdr:off + size], fv_index))
        off += (size + 7) & ~7
    return files, fv_len


def scan(buf):
    """Все файлы всех томов: перебор подписи плюс спуск в вложенные тома."""
    files, seen, pos, fv_index = [], set(), 0, 0
    while True:
        pos = buf.find(FVH, pos)
        if pos < 0:
            break
        start = pos - 40
        pos += 4
        if start < 0 or start in seen:
            continue
        got, fv_len = parse_fv(buf, start, fv_index)
        if not got:
            continue
        seen.add(start)
        fv_index += 1
        files.extend(got)
        for f in got:                             # вложенные тома
            for s in f.sections:
                if s.type in (S_FV_IMAGE, S_GUID_DEFINED) and FVH in s.body:
                    files.extend(scan(s.body))
    return files


def dedup(files):
    """Убрать повторы: вложенный том находится дважды — перебором подписи
    по всему образу и спуском в секцию FV_IMAGE."""
    out, seen = [], set()
    for f in files:
        key = (f.name, f.type, len(f.data), hash(f.data))
        if key not in seen:
            seen.add(key)
            out.append(f)
    return out


def load(path):
    return dedup(scan(Path(path).read_bytes()))


def cmd_list(args):
    files = load(args.image)
    drivers = [f for f in files if f.type in (0x07, 0x09, 0x0C, 0x05, 0x06)]
    print(f"{len(files)} файлов, из них исполняемых {len(drivers)}\n")
    unknown = sum(1 for f in drivers if not f.named)
    if unknown:
        print(f"не опознано по имени: {unknown}\n")
    print(f"{'имя':34s} {'тип':9s} {'PE32':>8s}  depex  GUID")
    for f in sorted(drivers, key=lambda f: f.label.lower()):
        pe = f.section(S_PE32) or f.section(S_TE)
        dep = f.section(S_DXE_DEPEX) or f.section(S_PEI_DEPEX)
        print(f"{f.label[:34]:34s} {FT.get(f.type, hex(f.type)):9s} "
              f"{len(pe) if pe else 0:8d}  {'да   ' if dep else 'нет  '}  {f.name}")


def cmd_unpack(args):
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    want = [w.lower() for w in args.only] if args.only else None
    n = 0
    for f in load(args.image):
        pe = f.section(S_PE32) or f.section(S_TE)
        if not pe:
            continue
        name = f.label
        if want and not any(w in name.lower() for w in want):
            continue
        d = out / name
        d.mkdir(exist_ok=True)
        (d / f"{name}.efi").write_bytes(pe)
        dep = f.section(S_DXE_DEPEX)
        if dep:
            (d / f"{name}.depex").write_bytes(dep)
        print(f"  {name:32s} {len(pe):7d} байт{'  + depex' if dep else ''}")
        n += 1
    print(f"\nизвлечено {n} в {out}")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    l = sub.add_parser("list", help="перечислить драйверы в образе")
    l.add_argument("image")
    l.set_defaults(func=cmd_list)
    u = sub.add_parser("unpack", help="извлечь .efi и .depex")
    u.add_argument("image")
    u.add_argument("-o", "--out", required=True)
    u.add_argument("--only", nargs="*", help="подстроки имён, иначе все")
    u.set_defaults(func=cmd_unpack)
    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
