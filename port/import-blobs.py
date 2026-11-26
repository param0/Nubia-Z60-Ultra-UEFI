#!/usr/bin/env python3
"""Достать драйверы Qualcomm из стоковой прошивки cerro и подключить их.

В шаблоне sm8550 весь список блобов в `Apriori.fdf.inc` и `dxe.fdf.inc`
уже есть, но закомментирован — потому что для этого SoC их никто не
извлёк. Мы берём их из `uefi_a` самого аппарата и раскомментируем ровно
те записи, для которых файл нашёлся. Остальные остаются закрытыми: лучше
собраться без драйвера, чем сослаться в пустоту.

Опознаём по FILE_GUID, а не по имени: у Qualcomm GUID драйвера не меняется
от поколения к поколению, а секция UI в стоковом образе бывает срезана.

  ./import-blobs.py                 # из fw/uefi.img и fw/xbl.img
  ./import-blobs.py fw/uefi.img
"""
import argparse, importlib.util, re, sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
MSM = HERE.parent / "edk2-msm"
SOC = "sm8650"
BLOBS = MSM / "Platform/EFI_Binaries/Drivers" / SOC
INCS = [MSM / f"Platform/Qualcomm/{SOC}/Apriori.fdf.inc",
        MSM / f"Platform/Qualcomm/{SOC}/dxe.fdf.inc"]

spec = importlib.util.spec_from_file_location("fv", HERE / "fv.py")
fv = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fv)

NAMES = fv.NAMES

# Запись блоба в fdf — пять строк, возможно под решёткой.
ENTRY = re.compile(
    r"^(?P<c1>#?)(?P<ind>\s*)FILE\s+DRIVER\s*=\s*(?P<guid>[0-9A-Fa-f-]{36})\s*\{\n"
    r"(?P<body>(?:#?\s*SECTION[^\n]*\n)+)"
    r"(?P<c2>#?)\s*\}$", re.M)


# Блобы, которых в шаблоне sm8550 нет вовсе, а в стоке SM8650 они грузятся
# до ClockDxe. Порядок и состав взяты из собственного списка Apriori
# стоковой прошивки (92 записи, читается из fw/uefi.img).
#
# Чего здесь намеренно нет:
#
#   RscDxe, RscRtDxe, SCHandlerRtDxe, EnvDxeEnhanced — это не драйверы RSC
#   из RPMh, а замены штатных модулей edk2: ReportStatusCode-инфраструктура
#   и Env. Qualcomm сохраняет у них FILE_GUID оригиналов, поэтому в одном
#   томе с модулями edk2 они не уживаются, и GenFv отказывается собирать
#   том с двумя файлами одного GUID.
#
# Значение — имя блоба, перед записью которого вставлять.
#   Smp2pDxe — падает ассертом smp2p_dal.c +251 (ветка безусловного
#   отказа): таблицы хостов SMP2P ему взять неоткуда. Это сигнализация
#   удалённым подсистемам, к тактированию и хранилищу отношения не имеет.
#   SSRDxe — перезапуск подсистем, нужен по той же части и так же не нужен
#   нам. Оба держим выключенными.
#   IPCCDxe — межпроцессорные почтовые ящики. Сам поднимается чисто, но
#   следом NpaDxe обрывается на полуслове: похоже, драйвер включает
#   прерывания, обработчика которым у нас нет. Регистры IPCC (0x406000)
#   при этом размечены, дело не в карте.
#
# Итого из стокового списка нам не подошёл ни один: порядок оттуда взять
# полезно, а состав — нет.
# EnvDxeEnhanced — в стоке второй в Apriori, и он ставит DTBExtnProtocol
# (0389b776-625f-11eb-83be-c741a913de34), которого ищут 23 модуля: DALTLMM,
# I2C, PmicDxe, UFSDxe и прочие. Без него UFSDxe падает ассертом
# UfsCoreBspLib.c +166, не сумев вычитать параметры контроллера.
#
# Его FILE_GUID 90a49afd совпадает с именем EnvDxe в нашей таблице имён,
# но это имя из .inf дерева, а не модуль нашего тома: в собранном томе
# такого GUID нет, проверено. Поэтому совпадение разрешено явно.
EXTRA = {
    "EnvDxeEnhanced": "SmemDxe",
}

# Имена, которым разрешено совпадение GUID с записью в таблице имён.
ALLOW_CLASH = {"EnvDxeEnhanced"}

# Блобы, которые извлекаются, но в том не кладутся. Удобнее, чем править
# fdf руками: пересборка пакета копирует шаблон заново.
#
# ClockDxe — на нём загрузка встаёт намертво, без исключения, то есть в
# вечном ожидании. Пробуем без него: тактирование UFS уже настроено XBL,
# аппарат с него и загрузился, так что UFSDxe может подняться и так.
# ScmDxeLA (в стоке зовётся ScmDxeCompat) — синхронное исключение на
# ScmDxeCompat+0x1A98, инструкция ldr w8, [x8, #4]: указатель на буфер
# диагностики TrustZone негоден. До этого он успевает ответить
# IsArmV8Smc() return TRUE и TZ diag Version: 0x2404000, то есть сама
# связь с TZ работает. Проверяем, нужен ли он для UFSDxe вообще.
# HALIOMMU — возвращает Not Ready, но УСПЕВАЕТ поставить свой протокол
# 54b6d3b4-5d33-4f91-8600-6c41d5deb19a. UFSDxe этот протокол находит
# (gBS->LocateProtocol проходит) и зовёт метод по смещению 8 — а там
# мусор, потому что инициализация не доведена. Путь "протокола нет" у
# UFSDxe предусмотрен и безопасен, поэтому убираем HALIOMMU целиком:
# пусть LocateProtocol честно не находит ничего.
# TzDxeLA — загрузчик приложений TrustZone. Без ScmDxeLA ему неоткуда
# взять интерфейс SCM, и он падает ассертом TzeLoaderDxe.c +1136 с
# Not Found. Для хранилища не нужен.
# UFSDxe — временно, чтобы дойти до BDS и увидеть меню. Контроллер он
# поднимает, накопитель отвечает, но логический блок рапортует
# "Logical Unit Not Ready, Initializing Command Required" (Sense 02,
# ASC/ASCQ 04/02), и драйвер сдаётся: повтор у него предусмотрен только
# для Unit Attention. Это следующая задача, не преграда для меню.
# UsbPwrCtrlDxe — управление питанием USB Type-C. Лезет к протоколам
# PmicDxe, который падает с Device Error, и уходит по мусорному указателю:
# синхронное исключение на UsbPwrCtrlDxe+0x4188, в PC попадают байты кода.
# Для меню не нужен.
# Ничего не выключаем. Нашёлся рабочий порт SM8650 для OnePlus 13R
# (WOA-Giulia/EDK2): там в томе весь набор, а ClockDxe и UFSDxe идут с
# точечными правками — их мы и применяем в patch-blobs.py. Выключать
# драйверы пачками больше незачем.
DISABLED = set()


def wanted():
    """Блобы, на которые ссылается шаблон: GUID → имя."""
    out = {}
    for inc in INCS:
        if not inc.exists():
            continue
        for m in ENTRY.finditer(inc.read_text()):
            ui = re.search(r'SECTION\s+UI\s*=\s*"([^"]+)"', m.group("body"))
            d = re.search(r"Drivers/[^/]+/([^/]+)/", m.group("body"))
            name = ui.group(1) if ui else (d.group(1) if d else None)
            if name:
                out[m.group("guid").lower()] = name
    return out


def save(name, f, got):
    """Записать блоб. Возвращает True, если он новый."""
    if name in got:
        return False
    pe = f.section(fv.S_PE32) or f.section(fv.S_TE)
    if not pe:
        return False
    d = BLOBS / name
    d.mkdir(parents=True, exist_ok=True)
    (d / f"{name}.efi").write_bytes(pe)
    dep = f.section(fv.S_DXE_DEPEX)
    if dep:
        (d / f"{name}.depex").write_bytes(dep)
    else:
        (d / f"{name}.depex").unlink(missing_ok=True)
    got[name] = {"depex": bool(dep), "guid": str(f.name).lower()}
    return True


def extract(images, want):
    """Выгрузить найденные блобы. Имя → {depex, guid}."""
    got = {}
    for img in images:
        if not img.exists():
            print(f"  {img.name}: нет файла, пропускаю")
            continue
        files = fv.load(img)
        by_guid = sum(save(want[str(f.name).lower()], f, got)
                      for f in files if str(f.name).lower() in want)
        # Запасной ход — по имени из секции UI: у ShmBridgeDxeLA между
        # поколениями сменился FILE_GUID, и по GUID он не находится.
        # Настоящий GUID из образа потом подставляется в fdf.
        left = {n for n in want.values() if n not in got}
        by_name = sum(save(f.ui, f, got) for f in files
                      if f.ui in left and f.ui not in got)
        extra = f", по имени {by_name}" if by_name else ""
        print(f"  {img.name}: файлов {len(files)}, наших драйверов "
              f"{by_guid + by_name}{extra}")
    return got


def guid_clash(name, guid):
    """GUID уже занят другим модулем сборки? Два файла одного GUID в томе
    GenFv не соберёт, а имя из таблицы покажет, кем именно занят."""
    if name in ALLOW_CLASH:
        return None
    known = NAMES.get(guid.lower())
    return known if known and known != name else None


def add_extra(got):
    """Создать записи в fdf для блобов, которых шаблон не знает."""
    for inc in INCS:
        if not inc.exists():
            continue
        txt = inc.read_text()
        added = []
        for name, before in EXTRA.items():
            if name not in got:
                continue
            if f'SECTION UI = "{name}"' in txt:
                continue
            clash = guid_clash(name, got[name]["guid"])
            if clash:
                print(f"  {name}: GUID занят модулем {clash}, пропускаю")
                continue
            anchor = None
            for m in ENTRY.finditer(txt):
                if f'SECTION UI = "{before}"' in m.group("body"):
                    anchor = m
                    break
            if anchor is None:
                continue
            lines = [f'  FILE DRIVER = {got[name]["guid"]} {{']
            if got[name]["depex"]:
                lines.append(f"    SECTION DXE_DEPEX = Platform/EFI_Binaries/"
                             f"Drivers/{SOC}/{name}/{name}.depex")
            lines.append(f"    SECTION PE32 = Platform/EFI_Binaries/"
                         f"Drivers/{SOC}/{name}/{name}.efi")
            lines.append(f'    SECTION UI = "{name}"')
            lines.append("  }")
            lines.append("#")
            block = "\n".join(lines) + "\n"
            txt = txt[:anchor.start()] + block + txt[anchor.start():]
            added.append(name)
        if added:
            inc.write_text(txt)
        print(f"  {inc.name}: добавлено {', '.join(added) if added else '—'}")


def rewire(got):
    """Раскомментировать записи, для которых файл есть; остальные закрыть."""
    for inc in INCS:
        if not inc.exists():
            continue
        txt = inc.read_text()
        opened = closed = 0

        def fix(m):
            nonlocal opened, closed
            body = m.group("body")
            ui = re.search(r'SECTION\s+UI\s*=\s*"([^"]+)"', body)
            d = re.search(r"Drivers/[^/]+/([^/]+)/", body)
            name = ui.group(1) if ui else (d.group(1) if d else None)
            have = name in got and name not in DISABLED
            lines = []
            for line in body.rstrip("\n").split("\n"):
                raw = line.lstrip("#").strip()
                # Без .depex ссылаться на него нельзя — сборка встанет.
                if raw.startswith("SECTION DXE_DEPEX") and have \
                        and not got[name]["depex"]:
                    continue
                lines.append(("    " if have else "#    ") + raw)
            # GUID берётся из образа: он и есть опознание модуля, а в шаблоне
            # он от прежнего поколения и мог смениться.
            g = got[name]["guid"] if have else m.group("guid")
            head = f"{'' if have else '#'}{m.group('ind')}FILE DRIVER = {g} {{"
            tail = f"{'' if have else '#'}  }}"
            if have:
                opened += 1
            else:
                closed += 1
            return "\n".join([head, *lines, tail])

        txt = ENTRY.sub(fix, txt)
        inc.write_text(txt)
        print(f"  {inc.name}: подключено {opened}, оставлено закрытыми {closed}")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("images", nargs="*", help="образы разделов, по умолчанию fw/uefi.img и fw/xbl.img")
    args = ap.parse_args()
    images = [Path(p) for p in args.images] or [HERE / "fw/uefi.img", HERE / "fw/xbl.img"]

    want = wanted()
    for name in EXTRA:
        want.setdefault("extra:" + name, name)
    if not want:
        sys.exit(f"в {INCS[0].parent} нет записей о блобах — сначала ./scaffold.sh")
    print(f"шаблон ждёт драйверов: {len(want)}")

    print("== извлечение ==")
    got = extract(images, want)
    if not got:
        sys.exit("ни одного драйвера не нашлось — проверьте ./fv.py list fw/uefi.img")

    print(f"\nизвлечено {len(got)}: " + ", ".join(sorted(got)))
    missing = sorted(set(want.values()) - set(got))
    if missing:
        print(f"не нашлось {len(missing)}: " + ", ".join(missing))
    key = "UFSDxe"
    print(f"\nUFSDxe: {'ЕСТЬ' if key in got else 'НЕТ — раздел так и не появится'}")

    if DISABLED:
        print("выключено намеренно: " + ", ".join(sorted(DISABLED)))

    print("== подключение в fdf ==")
    rewire(got)
    print("== записи сверх шаблона ==")
    add_extra(got)


if __name__ == "__main__":
    main()
