#!/usr/bin/env python3
"""Заставить UFSDxe пропустить настройку шифрования — диагностическая правка.

Зачем. Загрузка встаёт внутри UFSDxe без исключения, без обращений к ядру
и без прерываний: процессор не дорабатывает инструкцию. Такое даёт только
обращение к блоку, который не отвечает. Один такой блок уже найден и
измерен — управление ключами по 0x01D90000 вешает процессор навсегда, — но
блоб в него не лезет (проверено: с неотображённым блоком загрузка проходит
ту же дистанцию и отказа трансляции нет).

Поэтому проверяем весь путь шифрования целиком. В блобе он начинается с
проверки версии ICE по 0x13A38:

    13a38  cmp  w3, #2
    13a3c  b.hi 0x13a64      ← сюда, если версия новее второй

Заменяем переход на `nop`: тогда управление идёт в ветку «устройство
неизвестно», и блоб печатает `Unknown ICE device at %lu, rev %d.%d.%d`, а
затем `Failed to initialize ICE 0x%08x`. Обе строки видны в журнале, так
что правка сама себя обозначает.

Вывод: если после этого зависание пропало, оно было в настройке
шифрования; если осталось на том же месте — шифрование ни при чём.

Это диагностика, не лечение: без ICE накопитель читаться не обязан.

  ./patch-ice-skip.py           применить
  ./patch-ice-skip.py --revert  вернуть
"""
import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BLOB = (HERE.parent /
        "edk2-msm/Platform/EFI_Binaries/Drivers/sm8650/UFSDxe/UFSDxe.efi")

OFFSET = 0x13A3C
ORIG = (0x54000148).to_bytes(4, "little")   # b.hi 0x13a64
NOP = (0xD503201F).to_bytes(4, "little")


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--revert", action="store_true")
    args = ap.parse_args()

    want, have = (ORIG, NOP) if args.revert else (NOP, ORIG)
    data = bytearray(BLOB.read_bytes())
    cur = bytes(data[OFFSET:OFFSET + 4])

    if cur == want:
        print(f"  +0x{OFFSET:X}: уже в нужном виде")
        return
    if cur != have:
        sys.exit(f"  +0x{OFFSET:X}: НЕ совпали байты ({cur.hex()}), "
                 f"ожидались {have.hex()}")

    data[OFFSET:OFFSET + 4] = want
    BLOB.write_bytes(bytes(data))
    print(f"  +0x{OFFSET:X}: {have.hex()} -> {want.hex()}"
          f"{' (возврат)' if args.revert else ''}")


if __name__ == "__main__":
    main()
