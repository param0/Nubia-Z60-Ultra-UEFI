#!/usr/bin/env python3
"""Заменить одну инструкцию в блобе — с сохранением и возвратом.

Общий инструмент для опытов: ловушка, заглушка, пропуск. Исходные байты
складываются рядом в .patch-one-saved, поэтому возврат точный и его нельзя
применить не к тому месту.

Виды замены:

  trap  0x00000000  постоянно неопределённая инструкция: синхронное
                    исключение, наш обработчик печатает контекст и
                    обратную трассу, затем нарочно вешает шину, чтобы
                    получить дамп и прочитать журнал;
  nop   0xD503201F  пропустить инструкцию;
  ret   0xD65F03C0  немедленный возврат — так глушат целую функцию.

  ./patch-one.py --at 0x6E70 --to ret
  ./patch-one.py --at 0x6E70 --revert
"""
import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BLOB = (HERE.parent /
        "edk2-msm/Platform/EFI_Binaries/Drivers/sm8650/UFSDxe/UFSDxe.efi")
SAVE = HERE / ".patch-one-saved"

KINDS = {
    "trap": 0x00000000,
    "nop":  0xD503201F,
    "ret":  0xD65F03C0,
    # «успех без вызова»: обнуляет w0, то есть подменяет вызов, который
    # возвращает код состояния, успешным возвратом.
    "ok":   0x2A1F03E0,
}


def load():
    return json.loads(SAVE.read_text()) if SAVE.exists() else {}


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--at", required=True, help="смещение в файле (= RVA)")
    ap.add_argument("--to", choices=sorted(KINDS), help="чем заменить")
    ap.add_argument("--revert", action="store_true")
    args = ap.parse_args()

    off = int(args.at, 0)
    key = f"0x{off:X}"
    data = bytearray(BLOB.read_bytes())
    cur = bytes(data[off:off + 4])
    saved = load()

    if args.revert:
        if key not in saved:
            sys.exit(f"  +{key}: нет сохранённой инструкции")
        orig = bytes.fromhex(saved.pop(key))
        data[off:off + 4] = orig
        BLOB.write_bytes(bytes(data))
        SAVE.write_text(json.dumps(saved, indent=1))
        print(f"  +{key}: {cur.hex()} -> {orig.hex()} (возврат)")
        return

    if not args.to:
        sys.exit("нужен --to или --revert")
    new = KINDS[args.to].to_bytes(4, "little")
    if cur == new:
        print(f"  +{key}: уже {args.to}")
        return
    if key in saved:
        sys.exit(f"  +{key}: правка уже стоит, сначала возврат")

    saved[key] = cur.hex()
    SAVE.write_text(json.dumps(saved, indent=1))
    data[off:off + 4] = new
    BLOB.write_bytes(bytes(data))
    print(f"  +{key}: {cur.hex()} -> {new.hex()} ({args.to})")


if __name__ == "__main__":
    main()
