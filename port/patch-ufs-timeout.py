#!/usr/bin/env python3
"""Вернуть таймаут в ожидание завершения команды UFS.

Что нашлось. Загрузка встаёт в цикле ожидания по 0x10838 (функция
0x107FC, «дождаться завершения команды UTP»). Цикл опрашивает звонок
очереди UTRLDBR (0x58), признак завершения UTRLCNR (0x64) и биты ошибок
в IS (0x20). Выход по времени есть — счётчик в w21, — но уменьшается он
только в ветке с задержкой на 1 мкс:

    10890  ldrb w8, [x20, #68]
    10894  cbnz w8, 0x108a4     ← при поднятом флаге прыгаем через…
    10898  mov  w0, #1
    1089c  bl   0x18428         ← …задержку…
    108a0  sub  w21, w21, #1    ← …и уменьшение счётчика

У нас флаг поднят: в журнале нет ни одной задержки от этого цикла, а
счётчик не убывает — то есть цикл вечный. Команда не завершается, звонок
не обнуляется, и процессор крутится здесь до таймаута межсоединения.

Правка убирает перепрыгивание: задержка и счётчик работают всегда. Тогда
ожидание кончается отказом, блоб его разбирает, и загрузка идёт дальше —
вместо намертво.

Это обход, а не лечение: причина, по которой команда не завершается,
остаётся отдельной задачей. Но обход превращает тупик в сообщение об
ошибке, а это уже можно пройти.

  ./patch-ufs-timeout.py           применить
  ./patch-ufs-timeout.py --revert  вернуть
"""
import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BLOB = (HERE.parent /
        "edk2-msm/Platform/EFI_Binaries/Drivers/sm8650/UFSDxe/UFSDxe.efi")

OFFSET = 0x10894
ORIG = (0x35000088).to_bytes(4, "little")   # cbnz w8, 0x108a4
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
