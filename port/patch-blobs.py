#!/usr/bin/env python3
"""Точечные правки двоичных блобов Qualcomm.

Применяются к уже извлечённым файлам в Platform/EFI_Binaries/Drivers/sm8650,
поэтому запускать после import-blobs.py. Каждая правка проверяет исходные
байты: на другой версии блоба она не ляжет молча не туда.

Правки здесь — крайнее средство. Сначала ищется способ обойти настройкой
(ключ в DeviceConfigurationMap, порядок Apriori, выключение драйвера), и
только когда обхода нет — правится код.
"""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BLOBS = HERE.parent / "edk2-msm/Platform/EFI_Binaries/Drivers/sm8650"

# имя блоба -> список (смещение в файле, было, стало, зачем)
PATCHES = {
    # Правки ClockDxe и UFSDxe взяты из рабочего порта SM8650 для OnePlus
    # 13R / Ace 5 (WOA-Giulia/EDK2, кодовое имя giulia). Блобы там от
    # другого вендора и в целом отличаются, но КОД в этих местах байт в
    # байт тот же — проверено сверкой.
    "ClockDxe": [
        (
            0x0000A810,
            bytes.fromhex("96ffff97"),   # bl <...>
            bytes.fromhex("e0031f2a"),   # mov w0, wzr
            "пропуск вызова, на котором драйвер вставал намертво без "
            "исключения. Без правки ClockDxe приходилось выключать целиком, "
            "а без него нет протокола тактирования и падает всё подряд",
        ),
    ],
    "UFSDxe": [
        (
            0x0000A468,
            bytes.fromhex("45050094"),   # bl 0xb97c
            bytes.fromhex("21008052"),   # mov w1, #1
            "вместо проверки — перевод устройства в рабочий режим",
        ),
        (
            0x0000A46C,
            bytes.fromhex("80fdff35"),   # cbnz w0, <ошибка>
            bytes.fromhex("8f050094"),   # bl 0xbaa8
            "вызов 0xBAA8 с аргументом 1 — это START STOP UNIT для "
            "well-known LUN 0xD0. Ровно то, чего не хватало: накопитель "
            "отвечал Sense 02, ASC/ASCQ 04/02 — «не готов, требуется "
            "команда инициализации»",
        ),
        (
            0x00019150,
            bytes.fromhex("68000036"),   # tbz w8, #0, 0x1915c
            bytes.fromhex("1f2003d5"),   # nop
            "пропуск инициализации домена HALIOMMU для UFS_MEM: XBL/TZ уже "
            "настроили SMMU для потока 0x60, а перепривязка из UFSDxe ломает "
            "DMA контроллера (шина виснет на записи UTRLDBR)",
        ),
    ],
    "UsbConfigDxe": [
        (
            0x000041E8,
            bytes.fromhex("c81200b5"),   # cbnz x8, 0x4440
            bytes.fromhex("96000014"),   # b 0x4440
            "пропуск инициализации домена HALIOMMU для USB (Arid 0x0): XBL/ABL "
            "уже настроили рабочий SMMU для DWC3, а перепривязка из UsbConfigDxe "
            "вызывает SMMU fault -> ZTE dump mode на первом же DMA-пакете Mass Storage",
        ),
    ],
    "UsbMsdDxe": [
        (
            0x0000A018,
            bytes.fromhex("c60500f0"),   # VID 05c6, PID f000 (USB 2.0)
            bytes.fromhex("c60503f0"),   # VID 05c6, PID f003
            "смена PID 05c6:f000 -> 05c6:f003 в USB 2.0 дескрипторе: Linux "
            "usb_modeswitch/usb-storage игнорирует 05c6:f000 как Zero-CD модема",
        ),
        (
            0x0000A02A,
            bytes.fromhex("c60500f0"),   # VID 05c6, PID f000 (USB 3.0)
            bytes.fromhex("c60503f0"),   # VID 05c6, PID f003
            "смена PID 05c6:f000 -> 05c6:f003 в USB 3.0 дескрипторе",
        ),
    ],
    "SPMI": [
        (
            0x00002348,
            bytes.fromhex("280000b0"),   # adrp x8, 0x7000
            bytes.fromhex("c0035fd6"),   # ret
            "AcquireLock в SPMI зовёт XBL-мьютекс (0xA70079C8), который "
            "падает с синхронным исключением при вызове из ButtonsDxe/PmicDxe; "
            "в однопоточном UEFI блокировка не нужна (при x8==0 сама функция "
            "делает ret)",
        ),
        (
            0x0000237C,
            bytes.fromhex("280000b0"),   # adrp x8, 0x7000
            bytes.fromhex("c0035fd6"),   # ret
            "парный ReleaseLock в SPMI: сразу ret",
        ),
    ],
    "PmicDxe": [
        (
            0x000112B0,
            bytes.fromhex("fd7bbea9"),   # stp x29, x30, [sp, #-32]!
            bytes.fromhex("e0031f2a"),   # mov w0, wzr
            "заглушка функции целиком — тот же приём, что в порту OnePlus "
            "13R (там это PmicDxeLa +0x8AC8, пролог байт в байт тот же). "
            "Из неё идёт цепочка в SPMI, которая читает регистр канала "
            "0x0C786008: канал принадлежит TrustZone, и XPU отвечает "
            "внешним отказом шины, а не отказом трансляции",
        ),
        (
            0x000112B4,
            bytes.fromhex("f30b00f9"),   # str x19, [sp, #16]
            bytes.fromhex("c0035fd6"),   # ret
            "вторая половина заглушки: сразу возврат с успехом",
        ),
        (
            0x0001DDB0,
            bytes.fromhex("200100b4"),   # cbz x0, <ошибка>
            bytes.fromhex("1f2003d5"),   # nop
            "настройка отладочного доступа к SPMI не фатальна. С рабочим "
            "ClockDxe узел /clk/qdss должен появиться сам, и правка станет "
            "лишней — но вреда от неё нет",
        ),
        (
            0x0001DDBC,
            bytes.fromhex("c8ea0739"),   # strb w8, [x22, #506]
            bytes.fromhex("1f2003d5"),   # nop
            "признак «отладка доступна» не ставим",
        ),
        (
            0x00006A44,
            bytes.fromhex("480100f0"),   # adrp x8, 0x31000
            bytes.fromhex("c0035fd6"),   # ret
            "AcquireLock в PmicDxe зовёт тот же XBL-мьютекс (0xA70079C8), "
            "который падает при вызове из ButtonsDxe; в однопоточном UEFI "
            "блокировка не нужна",
        ),
        (
            0x00006A78,
            bytes.fromhex("480100f0"),   # adrp x8, 0x31000
            bytes.fromhex("c0035fd6"),   # ret
            "парный ReleaseLock в PmicDxe: сразу ret",
        ),
        (
            0x000038EC,
            bytes.fromhex("2c320094"),   # bl 0x1019c
            bytes.fromhex("e0031f2a"),   # mov w0, wzr
            "колбэк PmicDxe при EndOfDxe/Bds лезет в защищённый TZ канал "
            "SPMI (+0x37F0), что даёт внешний отказ шины; пропускаем с успехом",
        ),
    ],
    "ULogDxe": [
        (
            0x00005984,
            bytes.fromhex("600000b4"),   # cbz x0, 0x5990
            bytes.fromhex("c0035fd6"),   # ret
            "AcquireLock в ULogDxe зовёт тот же XBL-мьютекс (0xA70079C8), "
            "который падает при вызове из ClockDxe/SetCPUFreqDxe; в "
            "однопоточном UEFI блокировка не нужна",
        ),
        (
            0x00005994,
            bytes.fromhex("600000b4"),   # cbz x0, 0x59a0
            bytes.fromhex("c0035fd6"),   # ret
            "парный ReleaseLock в ULogDxe: сразу ret",
        ),
    ],
    "ButtonsDxe": [
        (
            0x00003CC0,
            bytes.fromhex("48208052"),   # mov w8, #0x102 (SCAN_SUSPEND)
            bytes.fromhex("a8018052"),   # mov w8, #0x0d  (CHAR_CARRIAGE_RETURN)
            "правка ButtonsDxe (Gustave Monce / woa-giulia): кнопка питания "
            "отдаёт ENTER вместо SCAN_SUSPEND",
        ),
        (
            0x00003CC4,
            bytes.fromhex("d6ffff17"),   # b 0x3c1c (ScanCode)
            bytes.fromhex("edffff17"),   # b 0x3c78 (UnicodeChar)
            "запись кода 0x0D в поле UnicodeChar, а не ScanCode",
        ),
    ],
}

def main():
    total = 0
    for name, items in PATCHES.items():
        path = BLOBS / name / f"{name}.efi"
        if not path.exists():
            print(f"  {name}: нет файла, пропускаю")
            continue
        data = bytearray(path.read_bytes())
        done = 0
        for off, old, new, why in items:
            cur = bytes(data[off:off + len(old)])
            if cur == new:
                print(f"  {name} +0x{off:X}: уже применена")
                continue
            if cur != old:
                print(f"  {name} +0x{off:X}: НЕ СОВПАЛИ байты "
                      f"({cur.hex()} вместо {old.hex()}), пропускаю")
                continue
            data[off:off + len(new)] = new
            done += 1
            print(f"  {name} +0x{off:X}: {old.hex()} -> {new.hex()}")
            print(f"    {why}")
        if done:
            path.write_bytes(bytes(data))
            total += done
    print(f"правок применено: {total}")


if __name__ == "__main__":
    main()
