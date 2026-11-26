#!/usr/bin/env python3
"""Чтение памяти телефона в режиме дампа (Sahara memory debug).

Когда загрузка падает так, что XBL уходит в режим дампа, аппарат
поднимает вендорский bulk-интерфейс и ждёт, пока хост заберёт память.
Протокол тот же Sahara, что и в EDL, только в режиме отладки памяти, и
он позволяет читать произвольные физические адреса.

Нам это нужно по двум причинам:

* снять буфер экрана и получить весь лог текстом, а не фотографией;
* заглянуть в области, которые иначе недоступны.

Только чтение: ни одной записи в устройство, кроме пакетов протокола.

  sudo ./edl-dump.py table
  sudo ./edl-dump.py read 0xE3940000 0xA8F400 fb.bin
  sudo ./edl-dump.py fb screen.png
"""
import argparse
import os
import struct
import sys
import time
import zlib

import usb.core
import usb.util

# Телефон в режиме дампа ZTE и обычный EDL.
IDS = ((0x19D2, 0x0112), (0x05C6, 0x9008), (0x05C6, 0x900E))

HELLO            = 0x01
HELLO_RESP       = 0x02
MEMORY_DEBUG     = 0x09
MEMORY_READ      = 0x0A
CMD_READY        = 0x0B
# Номера команд: 64-битные варианты идут сразу за CMD_EXEC_DATA (0x0F),
# а не где-то дальше — на этом я сперва ошибся и пропускал таблицу.
MEMORY_DEBUG64   = 0x10
MEMORY_READ64    = 0x11
# Сброс: аппарат перезагружается и выходит из режима дампа. Номера сверены
# по эталонному qdl (SAHARA_RESET_CMD/SAHARA_RESET_RESP_CMD).
RESET            = 0x07
RESET_RESP       = 0x08

MODE_MEMORY_DEBUG = 0x02

# Размер экрана из нашей карты: 1116 x 2480, 32 бита на точку.
FB_ADDR, FB_W, FB_H, FB_BPP = 0xE3940000, 1116, 2480, 4

# Кольцевой журнал, который пишет сама прошивка (область "Log Buffer" из
# карты памяти). Заголовок: метка CRLG, длина, затем текст.
# Журнал лежит внутри "RAM Console region": штатная md_UEFI_LOG приходит
# из дампа зашифрованной, а эта область — как есть. Читаем её целиком и
# ищем метку по всему содержимому: так смещение внутри области не важно.
LOG_ADDR, LOG_SIZE = 0xD7E00000, 0x200000
LOG_REGION = "RAM Console"

# «Чёрный ящик» обработчика прерывания: он пишется без печати и без вызовов,
# поэтому виден даже когда встал сам путь вывода. Лежит в начале той же
# области, журнал — на мегабайт дальше.
BOX_ADDR = 0xD7E00000
BOX_MAGIC = 0x784F424B4F524543
LOG_MAGIC = b"CRLG"

# Порция чтения из эталонного qdl: DEBUG_BLOCK_SIZE.
DEBUG_BLOCK = 512 * 1024


class Sahara:
    def __init__(self, wait=0.0):
        """Дождаться устройства и поднять обмен.

        Ждать обязательно: XBL присылает HELLO и держит сессию недолго.
        Если подключиться с задержкой — хоть из-за ввода пароля sudo, хоть
        просто руками, — пакеты из IN ещё читаются из буфера, а OUT уже
        никто не забирает, и запись упирается в таймаут. Поэтому скрипт
        запускают заранее, и он сам цепляется в тот же миг, как телефон
        уходит в режим дампа.
        """
        self.dev = None
        started = time.monotonic()
        deadline = started + wait
        said = False
        while True:
            for vid, pid in IDS:
                self.dev = usb.core.find(idVendor=vid, idProduct=pid)
                if self.dev is not None:
                    # Время до появления различает причины сброса: сторожевой
                    # таймер истекает через десятки секунд, а гашение машины
                    # гипервизором или TrustZone происходит сразу.
                    print(f"  устройство {vid:04x}:{pid:04x}, "
                          f"появилось через {time.monotonic() - started:.1f} с")
                    break
            if self.dev is not None:
                break
            if time.monotonic() >= deadline:
                sys.exit("устройство в режиме дампа не найдено")
            if not said:
                print(f"  жду устройство (до {wait:.0f} с), "
                      f"можно загружать образ")
                said = True
            time.sleep(0.05)

        try:
            if self.dev.is_kernel_driver_active(0):
                self.dev.detach_kernel_driver(0)
        except (NotImplementedError, usb.core.USBError):
            pass

        # Сразу после появления устройства конфигурация может быть ещё не
        # прочитана ядром — даём ей мгновение.
        for attempt in range(40):
            try:
                cfg = self.dev.get_active_configuration()
                break
            except usb.core.USBError as err:
                if err.errno == 13:
                    sys.exit(
                        "нет прав на устройство: поставь правило udev\n"
                        "  sudo cp /home/sasha/cerro-uefi/port/69-cerro-edl.rules"
                        " /etc/udev/rules.d/\n"
                        "  sudo rm -f /etc/udev/rules.d/99-cerro-edl.rules\n"
                        "  sudo udevadm control --reload\n"
                        "или запусти через sudo, закэшировав пароль заранее"
                        " (sudo -v)")
                if attempt == 39:
                    raise
                time.sleep(0.05)
        intf = cfg[(0, 0)]
        self.out = usb.util.find_descriptor(
            intf, custom_match=lambda e: usb.util.endpoint_direction(e.bEndpointAddress)
            == usb.util.ENDPOINT_OUT)
        self.inp = usb.util.find_descriptor(
            intf, custom_match=lambda e: usb.util.endpoint_direction(e.bEndpointAddress)
            == usb.util.ENDPOINT_IN)
        if self.out is None or self.inp is None:
            sys.exit("не нашлись точки обмена")

    def recv(self, size=0x1000, timeout=5000):
        try:
            return bytes(self.inp.read(size, timeout))
        except usb.core.USBError:
            return b""

    def drain(self):
        """Выбросить всё, что устройство прислало сверх ожидаемого.

        Если в канале остался хвост прошлого ответа, устройство не читает
        наш следующий запрос, и запись в OUT упирается в таймаут — ровно
        это и случилось при первом заходе за журналом.
        """
        while True:
            if not self.recv(0x4000, timeout=200):
                return

    def send(self, data, tries=3):
        for attempt in range(tries):
            try:
                self.out.write(data, 5000)
                return
            except usb.core.USBError as err:
                if attempt + 1 == tries:
                    raise
                print(f"  запись не прошла ({err.errno}), пробую снова")
                # Снять возможный STALL и подобрать хвост из IN.
                for ep in (self.out, self.inp):
                    try:
                        self.dev.clear_halt(ep.bEndpointAddress)
                    except usb.core.USBError:
                        pass
                self.drain()

    def packet(self, cmd, payload=b""):
        return struct.pack("<II", cmd, 8 + len(payload)) + payload

    def handshake(self):
        """Ответить на HELLO и перейти в режим отладки памяти."""
        data = self.recv()
        if len(data) < 8:
            sys.exit("устройство молчит: возможно, нужен root")
        cmd, _ = struct.unpack_from("<II", data, 0)
        if cmd != HELLO:
            print(f"  первый пакет не HELLO, а 0x{cmd:X} — продолжаю")
        ver, ver_min, max_len, mode = struct.unpack_from("<IIII", data, 8)
        print(f"  Sahara {ver}.{ver_min}, режим {mode}")
        # Третье поле ответа — СТАТУС, а не максимальная длина пакета, как в
        # самом HELLO. Если положить туда длину, устройство примет её за код
        # ошибки и замолчит: именно на этом застрял первый заход.
        resp = struct.pack("<IIII", ver, ver_min, 0, mode if mode else MODE_MEMORY_DEBUG)
        resp += b"\0" * 24
        self.send(self.packet(HELLO_RESP, resp))
        return mode

    def wait_debug_table(self):
        """Устройство само сообщает, где лежит таблица областей."""
        for _ in range(8):
            data = self.recv()
            if len(data) < 8:
                continue
            cmd, _ = struct.unpack_from("<II", data, 0)
            if cmd == MEMORY_DEBUG:
                addr, size = struct.unpack_from("<II", data, 8)
                return addr, size, False
            if cmd == MEMORY_DEBUG64:
                addr, size = struct.unpack_from("<QQ", data, 8)
                return addr, size, True
            print(f"  пакет 0x{cmd:X}, жду таблицу")
        return None, None, False

    def read(self, addr, length, wide, block=DEBUG_BLOCK):
        """Чтение физического адреса порциями, как это делает qdl.

        Два правила взяты из эталонной реализации и оба обязательны.

        Порция — 512 КиБ: именно столько запрашивает штатный дампер, и
        буфер приёма берётся такого же размера, иначе libusb отдаёт
        OVERFLOW и точка обмена становится непригодной.

        После каждой порции делается ещё одно короткое чтение. Устройство
        придерживает хвостовой пакет и, пока его не забрали, не вынимает
        следующий запрос из OUT — тогда запись упирается в таймаут. Ровно
        это и вешало обмен на втором запросе.
        """
        out = bytearray()
        while len(out) < length:
            want = min(block, length - len(out))
            at = addr + len(out)
            if wide:
                req = self.packet(MEMORY_READ64, struct.pack("<QQ", at, want))
            else:
                req = self.packet(MEMORY_READ, struct.pack("<II", at, want))
            self.send(req)

            got = 0
            while got < want:
                part = self.recv(block, timeout=30000)
                if not part:
                    break
                out += part
                got += len(part)

            # Забрать хвост, иначе следующий запрос уже не уйдёт.
            self.recv(block, timeout=10)

            if got == 0:
                break
        return bytes(out[:length])


def looks_like(data):
    """Коротко сказать, что в области: текст, нули или шифр.

    Нужно, чтобы отличить «прошивка сюда не писала» от «дамп отдаётся
    зашифрованным»: у шифра энтропия около 8 бит на байт и печатных
    символов примерно 37 %, у журнала — заметно больше печатных.
    """
    if not data:
        return "пусто"
    if not data.strip(b"\0"):
        return "одни нули"
    printable = sum(1 for b in data if 32 <= b < 127 or b in (9, 10, 13))
    share = printable / len(data)
    counts = [0] * 256
    for b in data:
        counts[b] += 1
    import math
    entropy = -sum((c / len(data)) * math.log2(c / len(data))
                   for c in counts if c)
    verdict = "текст" if share > 0.7 else (
        "шифр или сжатое" if entropy > 7.5 else "двоичное")
    return f"{verdict}, печатных {share*100:.0f} %, энтропия {entropy:.2f}"


def decode_log(data):
    """Достать текст из области журнала.

    Метки может не оказаться — тогда показываем, что лежит на самом деле:
    так видно, пишет ли прошивка мимо и не пуста ли область вовсе.
    """
    at = data.find(LOG_MAGIC)
    if at >= 0:
        used = min(struct.unpack_from("<I", data, at + 4)[0],
                   len(data) - at - 8)
        print(f"  метка на смещении 0x{at:X}, записано {used} байт")
        if used >= len(data) - at - 8 - 64:
            print("  ВНИМАНИЕ: журнал заполнен до конца области — всё, что "
                  "писалось дальше, потеряно, и обрыв вывода НЕ означает "
                  "зависания")
        # Строки в журнале могут быть и в UTF-8 (наши сообщения),
        # поэтому сперва пробуем его, а ASCII — как запас.
        return data[at + 8:at + 8 + used].decode("utf-8", "replace")

    print(f"  метки CRLG нет, первые байты: {data[:16].hex(' ', 4)}")
    runs, cur = [], bytearray()
    for byte in data:
        if 32 <= byte < 127 or byte in (10, 13, 9):
            cur.append(byte)
        else:
            if len(cur) > 8:
                runs.append(bytes(cur).decode("ascii", "replace"))
            cur = bytearray()
    if len(cur) > 8:
        runs.append(bytes(cur).decode("ascii", "replace"))
    print(f"  читаемых кусков: {len(runs)}")
    return "\n".join(runs)


def table_entries(data, wide):
    """Разобрать таблицу областей дампа.

    Запись: сохранять-ли, базовый адрес, длина, затем два имени по 20
    байт — описание и имя файла.
    """
    entry = 64 if wide else 52
    for off in range(0, len(data) - entry + 1, entry):
        if wide:
            save, base, ln = struct.unpack_from("<QQQ", data, off)
            desc = data[off + 24:off + 44]
        else:
            save, base, ln = struct.unpack_from("<III", data, off)
            desc = data[off + 12:off + 32]
        if base == 0 and ln == 0:
            continue
        yield save, base, ln, desc.split(b"\0")[0].decode("ascii", "replace")


def write_png(path, width, height, rgb):
    """Минимальный PNG без сторонних библиотек."""
    raw = bytearray()
    stride = width * 3
    for y in range(height):
        raw.append(0)
        raw += rgb[y * stride:(y + 1) * stride]

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 6))
    png += chunk(b"IEND", b"")
    open(path, "wb").write(png)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--wait", type=float, default=0.0, metavar="СЕК",
                    help="ждать появления устройства (запуск до fastboot boot)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("table", help="перечислить области дампа")
    dp = sub.add_parser("dump", help="забрать области по порядку таблицы")
    dp.add_argument("dir")
    dp.add_argument("--until", metavar="ИМЯ", default="",
                    help="остановиться, забрав область с таким именем")
    lg = sub.add_parser("log", help="забрать журнал UEFI из памяти")
    lg.add_argument("out", nargs="?")
    lg.add_argument("--addr", default=hex(LOG_ADDR))
    lg.add_argument("--size", default=hex(LOG_SIZE))
    r = sub.add_parser("read", help="прочитать адрес в файл")
    r.add_argument("addr"); r.add_argument("size"); r.add_argument("out")
    sub.add_parser("box", help="прочитать чёрный ящик обработчика")
    sub.add_parser("reset", help="перезагрузить аппарат из режима дампа")
    al = sub.add_parser("all", help="ящик и журнал за один заход")
    al.add_argument("out", nargs="?")
    al.add_argument("--peek", action="append", default=[], metavar="АДРЕС:ДЛИНА",
                    help="заодно показать память по адресу (можно несколько): "
                         "состояние на момент зависания застывает в DDR, и "
                         "дамп даёт его целиком")
    al.add_argument("--imem", metavar="ФАЙЛ",
                    help="заодно снять IMEM: при срабатывании сторожевого "
                         "таймера там может лежать сохранённый контекст")
    dc = sub.add_parser("decode", help="разобрать журнал из снятого файла")
    dc.add_argument("file")
    dc.add_argument("out", nargs="?")
    f = sub.add_parser("fb", help="снять буфер экрана в PNG")
    f.add_argument("out")
    f.add_argument("--addr", default=hex(FB_ADDR))
    args = ap.parse_args()

    if args.cmd == "decode":
        # Устройство здесь не нужно вовсе: область уже снята командой dump.
        text = decode_log(open(args.file, "rb").read())
        if args.out:
            open(args.out, "w").write(text)
            print(f"  {len(text)} байт -> {args.out}")
        else:
            print(text)
        return

    s = Sahara(args.wait)

    if args.cmd == "reset":
        try:
            s.send(s.packet(RESET))
        except usb.core.USBError as err:
            sys.exit(f"сброс не отправился: {err}")
        answer = s.recv(0x40, timeout=3000)
        if len(answer) >= 8:
            cmd, _ = struct.unpack_from("<II", answer, 0)
            print(f"  ответ 0x{cmd:X}"
                  f"{' — сброс принят' if cmd == RESET_RESP else ''}")
        else:
            print("  ответа нет, но аппарат обычно уже уходит в перезагрузку")
        return

    s.handshake()
    addr, size, wide = s.wait_debug_table()
    if addr:
        print(f"  таблица областей: 0x{addr:X}, {size} байт, "
              f"{'64' if wide else '32'} бита")

    if args.cmd == "table":
        if not addr:
            sys.exit("таблица не пришла")
        data = s.read(addr, size, wide)
        for _, base, ln, desc in table_entries(data, wide):
            print(f"  0x{base:010X} + 0x{ln:09X}  {desc}")

    elif args.cmd == "dump":
        # Забираем области строго по порядку таблицы, как делает штатный
        # дампер. Выборочное чтение одного адреса устройство не обслуживает:
        # запрос к 0x81CE4000 первым же делом упирается в таймаут, тогда как
        # чтение самой таблицы проходит всегда.
        if not addr:
            sys.exit("таблица не пришла")
        os.makedirs(args.dir, exist_ok=True)
        data = s.read(addr, size, wide)
        open(os.path.join(args.dir, "table.bin"), "wb").write(data)
        regions = list(table_entries(data, wide))
        print(f"  областей в таблице: {len(regions)}")
        stop = args.until.lower() if args.until else None
        found = None
        for index, (_, base, ln, desc) in enumerate(regions, 1):
            safe = "".join(c if c.isalnum() or c in "._-" else "_" for c in desc)
            name = f"{index:02d}-{safe or 'region'}.bin"
            t0 = time.time()
            try:
                got = s.read(base, ln, wide)
            except usb.core.USBError as err:
                print(f"  {index:02d} {desc}: обмен встал ({err.errno}) — "
                      f"дальше читать нечем")
                break
            path = os.path.join(args.dir, name)
            open(path, "wb").write(got)
            if "UEFI_LOG" in desc.upper():
                found = path
            print(f"  {index:02d} 0x{base:010X} + 0x{ln:09X}  {desc:<18} "
                  f"{looks_like(got)}, {time.time()-t0:.1f} с")
            if len(got) < ln:
                print(f"     недочитано {ln - len(got)} байт")
            if stop and stop in desc.lower():
                print("  дошли до нужной области, останавливаюсь")
                break
        print(f"  файлы в {args.dir}")
        if found:
            print(f"  журнал: {sys.argv[0]} decode {found}")

    elif args.cmd == "read":
        a = int(args.addr, 0); n = int(args.size, 0)
        t0 = time.time()
        data = s.read(a, n, wide)
        open(args.out, "wb").write(data)
        print(f"  прочитано {len(data)} байт за {time.time()-t0:.1f} с -> {args.out}")

    elif args.cmd in ("box", "all"):
        data = s.read(BOX_ADDR, 0x40, wide)
        if len(data) < 0x40:
            sys.exit("ящик не прочитался")
        magic, enter, leave, elr, lr, sp = struct.unpack_from("<6Q", data, 0)
        if magic != BOX_MAGIC:
            print(f"  метки в ящике нет (0x{magic:016X}) — обработчик не "
                  f"отработал ни разу либо образ без ящика")
            enter = leave = 0
        print(f"  входов  {enter}")
        print(f"  выходов {leave}")
        print(f"  последний ELR 0x{elr:X}")
        print(f"  последний LR  0x{lr:X}")
        print(f"  последний SP  0x{sp:X}")
        if enter == leave:
            print("  обработчик всегда доходил до конца: тики прекратились "
                  "снаружи, то есть прерывания были замаскированы")
        else:
            print(f"  обработчик не доработал {enter - leave} раз: зависание "
                  f"внутри него, и последний ELR — место, где его прервали")

        if args.cmd == "all":
            a, n = LOG_ADDR, LOG_SIZE
            if addr:
                for _, base, ln, desc in table_entries(
                        s.read(addr, size, wide), wide):
                    if LOG_REGION.upper() in desc.upper():
                        a, n = base, ln
                        break
            # Маленькие области состояния: они не зашифрованы, в отличие
            # от диагностических, и говорят, ПОЧЕМУ кристалл сбросился.
            # Это важно отличить: сторожевой таймер по истечении времени —
            # это зависание, а немедленный сброс означает, что машину
            # погасил гипервизор или TrustZone за недозволенное обращение.
            for spec in args.peek:
                at, _, ln = spec.partition(":")
                at = int(at, 0)
                ln = int(ln, 0) if ln else 0x40
                print(f"  --- память 0x{at:X} ---")
                raw = s.read(at, ln, wide)
                for off in range(0, len(raw), 16):
                    words = struct.unpack_from("<2Q", raw, off) \
                        if off + 16 <= len(raw) else (0, 0)
                    print(f"  +0x{off:03X}: 0x{words[0]:016X} 0x{words[1]:016X}")

            print("  --- состояние сброса ---")
            want = ("RST_STAT", "PMIC_PON", "PM_PON_HIST", "PMON_HIS",
                    "FSM_STS", "FSM_CTRL", "DBG_EN", "SHRDIMEM")
            if addr:
                for _, base, ln, desc in table_entries(
                        s.read(addr, size, wide), wide):
                    if not any(w in desc.upper() for w in want):
                        continue
                    raw = s.read(base, min(ln, 0x40), wide)
                    print(f"  {desc:<16} 0x{base:010X}  "
                          f"{raw.hex(' ', 4)}")

            if args.imem:
                imem = s.read(0x14680000, 0x2A000, wide)
                open(args.imem, "wb").write(imem)
                print(f"  IMEM: {len(imem)} байт -> {args.imem}")

            print("  --- журнал ---")
            text = decode_log(s.read(a, n, wide))
            if args.out:
                open(args.out, "w").write(text)
                print(f"  {len(text)} байт -> {args.out}")
            else:
                print(text)

    elif args.cmd == "log":
        a = int(args.addr, 0); n = int(args.size, 0)
        # Сперва таблица: это чтение проходило всегда, и оно же создаёт тот
        # самый хвостовой пакет, из-за которого раньше вставал второй
        # запрос. Так журнал забирается тем же порядком, что и в дампере.
        if addr:
            regions = list(table_entries(s.read(addr, size, wide), wide))
            print(f"  областей в таблице: {len(regions)}")
            for _, base, ln, desc in regions:
                if LOG_REGION.upper() in desc.upper():
                    if base != a or ln != n:
                        print(f"  область {desc} по 0x{base:X} + 0x{ln:X} — "
                              f"беру её адрес")
                        a, n = base, ln
                    break
        data = s.read(a, n, wide)
        if not data:
            sys.exit("по этому адресу ничего не прочиталось")
        text = decode_log(data)
        if args.out:
            open(args.out, "w").write(text)
            print(f"  {len(text)} байт -> {args.out}")
        else:
            print(text)

    elif args.cmd == "fb":
        a = int(args.addr, 0)
        n = FB_W * FB_H * FB_BPP
        print(f"  читаю буфер экрана 0x{a:X}, {n/1048576:.1f} МиБ")
        t0 = time.time()
        data = s.read(a, n, wide)
        print(f"  получено {len(data)} байт за {time.time()-t0:.1f} с")
        if len(data) < n:
            sys.exit("прочитано меньше, чем нужно")
        rgb = bytearray(FB_W * FB_H * 3)
        for i in range(FB_W * FB_H):
            b, g, r = data[i * 4], data[i * 4 + 1], data[i * 4 + 2]
            rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2] = r, g, b
        write_png(args.out, FB_W, FB_H, bytes(rgb))
        print(f"  сохранено {args.out}")


if __name__ == "__main__":
    main()
