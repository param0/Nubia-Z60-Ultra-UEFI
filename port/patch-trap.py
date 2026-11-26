#!/usr/bin/env python3
"""Поставить ловушку в блоб: заменить инструкцию на неопределённую.

Зачем. Загрузка встаёт внутри UFSDxe без исключения, без обращений к ядру
и без прерываний, и ни один внешний прибор туда не достаёт: обработчик
таймера цел (входы и выходы сходятся), прерывания глушатся не им, а
блобом или застреванием на шине.

Остаётся заставить говорить сам блоб. Код 0x00000000 — постоянно
неопределённая инструкция: она всегда даёт синхронное исключение на том
же уровне, без оглядки на отладочные настройки и гипервизор. Наш
обработчик печатает причину, адрес, все регистры и обратную трассу с
именами модулей — то есть и место, и цепочку вызовов.

Так проверяется, доходит ли исполнение до выбранной точки, и кто в неё
привёл. Загрузка после ловушки останавливается — это и нужно.

  ./patch-trap.py --at 0xF2A0            поставить
  ./patch-trap.py --at 0xF2A0 --revert   убрать
"""
import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BLOB = (HERE.parent /
        "edk2-msm/Platform/EFI_Binaries/Drivers/sm8650/UFSDxe/UFSDxe.efi")
TRAP = (0x00000000).to_bytes(4, "little")
SAVE = HERE / ".trap-saved"


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--at", required=True,
                    help="смещение в файле (оно же RVA: .text лежит с 0x1000)")
    ap.add_argument("--revert", action="store_true")
    args = ap.parse_args()

    off = int(args.at, 0)
    data = bytearray(BLOB.read_bytes())
    cur = bytes(data[off:off + 4])

    if args.revert:
        if not SAVE.exists():
            sys.exit("нет сохранённой инструкции — нечего возвращать")
        saved_off, saved = SAVE.read_bytes()[:8], SAVE.read_bytes()[8:12]
        saved_off = struct.unpack("<Q", saved_off)[0]
        if saved_off != off:
            sys.exit(f"сохранено для 0x{saved_off:X}, а просят 0x{off:X}")
        if cur != TRAP:
            print(f"  +0x{off:X}: ловушки нет ({cur.hex()}), ничего не делаю")
            return
        data[off:off + 4] = saved
        BLOB.write_bytes(bytes(data))
        SAVE.unlink()
        print(f"  +0x{off:X}: {TRAP.hex()} -> {saved.hex()} (возврат)")
        return

    if cur == TRAP:
        print(f"  +0x{off:X}: ловушка уже стоит")
        return

    SAVE.write_bytes(struct.pack("<Q", off) + cur)
    data[off:off + 4] = TRAP
    BLOB.write_bytes(bytes(data))
    print(f"  +0x{off:X}: {cur.hex()} -> {TRAP.hex()} (ловушка)")


if __name__ == "__main__":
    main()
