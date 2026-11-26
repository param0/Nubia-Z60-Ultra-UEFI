#!/usr/bin/env python3
"""Снять в UFSDxe запрет прерываний — диагностическая правка.

Зачем. Загрузка встаёт внутри UFSDxe так, что не приходит ни одного
прерывания: профилировщик по таймеру молчит, обращений к ядру нет,
исключения не печатались, и дальше сторожевой таймер. Проверено и
исключено: вызовы в TrustZone (с ними ничего не меняется), мёртвый блок
на шине (все четыре блока UFS, GCC и ICE отвечают, адреса размечены),
подъём TPL (все подъёмы парные), ловушки после проверок (они печатают и
крутятся с разрешёнными прерываниями).

Остаётся единственное: блоб маскирует прерывания сам. Таких мест в нём
ровно три, все найдены в дизассемблере:

  0x8E7C  msr daifset, #0xf  — внутри своей копии замены записи таблицы
          страниц на живой системе: там выключается MMU, и если код этой
          функции не выписан из кэша в память, процессор с выключенным
          MMU читает из DDR мусор и уходит в никуда;
  0x8884  bl 0x15FC0         — запрет вокруг правки дескриптора;
  0x8D30  bl 0x15FC0         — то же во второй ветке.

Правка заменяет запрет на `nop`. Тогда профилировщик по таймеру видит и
эти окна, и место зависания печатается как обычный снимок ELR.

Важно: если зависание НЕ в этих окнах, правка не делает ничего — окна
длиной в десяток инструкций, и прерывание в них почти не попадает. То
есть опыт безопасен по построению: он срабатывает только если версия
верна.

Это диагностика, не лечение: в сборке держать нельзя, правка снимает
защиту критических секций блоба.

  ./patch-irq-diag.py           применить
  ./patch-irq-diag.py --revert  вернуть
"""
import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BLOB = (HERE.parent /
        "edk2-msm/Platform/EFI_Binaries/Drivers/sm8650/UFSDxe/UFSDxe.efi")

NOP = (0xD503201F).to_bytes(4, "little")

# смещение -> (исходные байты, зачем)
SITES = {
    0x8E7C: ((0xD5034FDF).to_bytes(4, "little"), "msr daifset, #0xf"),
    0x8884: ((0x940035CF).to_bytes(4, "little"), "bl 0x15FC0 (запрет)"),
    0x8D30: ((0x940034A4).to_bytes(4, "little"), "bl 0x15FC0 (запрет)"),
}


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--revert", action="store_true",
                    help="вернуть запрет прерываний на место")
    args = ap.parse_args()

    data = bytearray(BLOB.read_bytes())
    changed = 0

    for off, (orig, why) in SITES.items():
        want, have = (orig, NOP) if args.revert else (NOP, orig)
        cur = bytes(data[off:off + 4])

        if cur == want:
            print(f"  +0x{off:X}: уже в нужном виде")
            continue
        if cur != have:
            sys.exit(f"  +0x{off:X}: НЕ совпали байты ({cur.hex()}), "
                     f"ожидались {have.hex()} — ничего не изменено")

        data[off:off + 4] = want
        changed += 1
        print(f"  +0x{off:X}: {have.hex()} -> {want.hex()}  [{why}]")

    if changed:
        BLOB.write_bytes(bytes(data))
    print(f"изменено мест: {changed}{' (возврат)' if args.revert else ''}")


if __name__ == "__main__":
    main()
