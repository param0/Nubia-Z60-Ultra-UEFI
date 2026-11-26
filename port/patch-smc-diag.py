#!/usr/bin/env python3
"""Обезвредить вызовы TrustZone в UFSDxe — диагностическая правка.

Зачем. Загрузка встаёт внутри UFSDxe так, что прерывания не приходят
вовсе: ни снимков таймера, ни обращений к ядру, потом сторожевой таймер.
Такое дают только два места, и оба маскируют прерывания сами:

  1) своя копия замены записи таблицы страниц (msr daifset, #0xf);
  2) три вызова `smc #0` в TrustZone — по строкам рядом это защита от
     записи и шифрование (UFSGetSecureWpConfigBlock, ufs_set_pon_write_
     protect). После каждого стоит `cmp w0,#0; b.gt` назад на тот же smc:
     это штатный повтор при ответе «прервано», и если TrustZone отвечает
     так всегда, цикл вечный.

Правка заменяет сам `smc #0` на `movn x0, #0`, то есть вызов немедленно
«возвращает» -1. Длина инструкции та же, повтор по `b.gt` не берётся
(-1 не больше нуля), и блоб уходит в свою ветку ошибки — а она печатает.

Отсюда однозначный вывод: если с этой правкой зависание пропало, виноват
был TrustZone; если осталось — замена таблиц страниц.

Это именно диагностика, не лечение: держать её в сборке нельзя, UFS без
шифрования работать не должен.

  ./patch-smc-diag.py           применить
  ./patch-smc-diag.py --revert  вернуть
"""
import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BLOB = (HERE.parent /
        "edk2-msm/Platform/EFI_Binaries/Drivers/sm8650/UFSDxe/UFSDxe.efi")

SMC_BYTES = (0xD4000003).to_bytes(4, "little")   # smc #0
STUB_BYTES = (0x92800000).to_bytes(4, "little")  # movn x0, #0  → x0 = -1

# Смещения в файле совпадают с RVA: секция .text лежит с RVA 0x1000 по
# файловому смещению 0x1000, так что адреса из дизассемблера годятся как
# есть.
SITES = (0x9520, 0x9578, 0x95EC)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--revert", action="store_true", help="вернуть smc на место")
    args = ap.parse_args()

    want, have = (SMC_BYTES, STUB_BYTES) if args.revert else (STUB_BYTES, SMC_BYTES)

    data = bytearray(BLOB.read_bytes())
    done = 0
    for off in SITES:
        cur = bytes(data[off:off + 4])
        if cur == want:
            print(f"  +0x{off:X}: уже в нужном виде")
            continue
        if cur != have:
            sys.exit(f"  +0x{off:X}: НЕ совпали байты ({cur.hex()}), "
                     f"ожидались {have.hex()} — правка не применена")
        data[off:off + 4] = want
        done += 1
        print(f"  +0x{off:X}: {have.hex()} -> {want.hex()}")

    if done:
        BLOB.write_bytes(bytes(data))
    print(f"изменено мест: {done}"
          f"{' (возврат)' if args.revert else ''}")


if __name__ == "__main__":
    main()
