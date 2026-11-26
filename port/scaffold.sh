#!/usr/bin/env bash
# Сборка пакета порта sm8650 по образцу sm8550.
#
# Делается скриптом, а не руками: так видно, что именно отличается от
# образца, и повторить можно в любой момент.
set -euo pipefail
cd "$(dirname "$0")"
MSM="../edk2-msm"
SRC="$MSM/Silicon/Qualcomm/sm8550"
DST="$MSM/Silicon/Qualcomm/sm8650"
PSRC="$MSM/Platform/Nubia/sm8550"
PDST="$MSM/Platform/Nubia/sm8650"

[ -d "$SRC" ] || { echo "нет образца $SRC"; exit 1; }
[ -f memmap-cerro.inc ] || { echo "сначала ./genmap.py"; exit 1; }

echo "== Silicon/Qualcomm/sm8650 =="
rm -rf "$DST"; cp -r "$SRC" "$DST"
# Переименование внутри: имена файлов и упоминания SoC.
mv "$DST/sm8550.dec" "$DST/sm8650.dec"
grep -rl "sm8550\|SM8550\|Sm8550" "$DST" | while read -r f; do
    sed -i 's/sm8550/sm8650/g; s/SM8550/SM8650/g; s/Sm8550/Sm8650/g' "$f"
done
echo "  файлов: $(find "$DST" -type f | wc -l)"

echo "== Platform/Qualcomm/sm8650 =="
# Общая часть платформы: dsc, fdf и списки драйверов. Без неё cerro.dsc
# ссылается в пустоту.
QSRC="$MSM/Platform/Qualcomm/sm8550"
QDST="$MSM/Platform/Qualcomm/sm8650"
rm -rf "$QDST"; cp -r "$QSRC" "$QDST"
mv "$QDST/sm8550.dsc" "$QDST/sm8650.dsc"
mv "$QDST/sm8550.fdf" "$QDST/sm8650.fdf"
grep -rl "sm8550\|SM8550\|Sm8550" "$QDST" | while read -r f; do
    sed -i 's/sm8550/sm8650/g; s/SM8550/SM8650/g; s/Sm8550/Sm8650/g' "$f"
done
echo "  файлов: $(find "$QDST" -type f | wc -l)"

echo "== карта памяти cerro вместо sm8550 =="
MAP="$DST/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c"
python3 - "$MAP" memmap-cerro.inc <<'PYEOF'
import sys, re
path, inc = sys.argv[1], sys.argv[2]
src   = open(path).read()
table = open(inc).read()
DDR = 0x80000000

# Делим исходную таблицу ПО АДРЕСУ, а не по тексту комментария.
# Сначала резал по "/* Register regions */" и терял блок "Other memory
# regions" с базами IMEM — проверка это и поймала.
# Строка области: имя, адрес, размер. Строки без адреса (разделители,
# завершитель) просто пропускаем — раньше на них падало.
ROW = re.compile(r'^\s*\{"([^"]+)",\s*0x([0-9A-Fa-f]+),')
low = []
for l in src.split("\n"):
    m = ROW.match(l)
    if m and int(m.group(2), 16) < DDR:
        low.append(l)

start = src.index("gDeviceMemoryDescriptorEx[] = {")
start = src.index("\n", start) + 1
end   = src.index("{\"Terminator\"") if '{"Terminator"' in src else src.index("};", start)

keep = ("\n    /* Регистровые области и IMEM перенесены от sm8550.\n"
        "       Адреса сверяются check-map.py по дереву устройства. */\n"
        + "\n".join(low) + "\n")
open(path, "w").write(src[:start] + table + keep + src[end:])
print(f"  карта подставлена, перенесено областей ниже DDR: {len(low)}")
PYEOF

echo "== IMEM по рабочему порту SM8650 =="
# Дерево Linux описывает у IMEM только те 4 КиБ, что нужны ядру, и я
# сперва обрезал область по нему — это была ошибка. В порту OnePlus 13R
# (WOA-Giulia/EDK2, тот же SM8650) размечено 0x14680000 + 0x2A000 как
# NoHob плюс страница cookie по 0x146AA000 + 0x16000 как AddDev. Шаблон
# sm8550 тоже ошибается: у него cookie по 0x146BF000.
python3 - "$DST/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c" <<'IMEMEOF'
import re, sys
p = sys.argv[1]; s = open(p).read()
base = ('    {"IMEM Base",         0x14680000, 0x0002A000, NoHob,  MMAP_IO, '
        'INITIALIZED, Conv,   NS_DEVICE},')
cookie = ('    {"IMEM Cookie Base",  0x146AA000, 0x00016000, AddDev, MMAP_IO, '
          'INITIALIZED, Conv,   NS_DEVICE},')
s, n = re.subn(r'^\s*\{"IMEM Base",[^\n]*$', base, s, count=1, flags=re.M)
s, k = re.subn(r'^\s*\{"IMEM Cookie Base",[^\n]*$', cookie, s, count=1, flags=re.M)
if n and not k:
    s = s.replace(base, base + chr(10) + cookie, 1)
    k = 1
open(p, "w").write(s)
print(f"  IMEM Base +0x2A000 NoHob {'ок' if n else 'НЕ НАЙДЕНА'}; "
      f"cookie 0x146AA000 +0x16000 {'ок' if k else 'НЕ ДОБАВЛЕНА'}")
IMEMEOF

echo "== область XBL DT =="
# Главная находка: XBL оставляет дерево устройства в памяти, и блобы ищут
# эту область ПО ИМЕНИ. В порту OnePlus она зовётся "XBL DT" и лежит по
# 0x81A00000 + 0x40000. У нас имена взяты из дерева Linux, и весь кусок
# слит в "Xbl aop merged" — отсюда и Can't find memregion у блобов.
#
# Отрезаем первые 0x40000 под правильным именем, остаток оставляем как был.
python3 - "$DST/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c" <<'XBLEOF'
import re, sys
p = sys.argv[1]; s = open(p).read()
if '"XBL DT"' in s:
    print("  уже есть")
    raise SystemExit
m = re.search(r'^(\s*)\{"Xbl aop merged",\s*0x81A00000,\s*0x([0-9A-Fa-f]+),(.*)$',
              s, re.M)
if not m:
    print("  НЕ НАЙДЕНА строка Xbl aop merged по 0x81A00000")
    raise SystemExit
ind, size, tail = m.group(1), int(m.group(2), 16), m.group(3)
if size <= 0x40000:
    print(f"  область всего 0x{size:X}, делить нечего")
    raise SystemExit
rows = (f'{ind}{{"XBL DT",               0x81A00000, 0x00040000,{tail}' + chr(10) +
        f'{ind}{{"Xbl aop merged",       0x81A40000, 0x{size - 0x40000:08X},{tail}')
s = s[:m.start()] + rows + s[m.end():]
open(p, "w").write(s)
print(f"  XBL DT 0x81A00000 +0x40000; остаток 0x81A40000 +0x{size-0x40000:X}")
XBLEOF

echo "== SMMU по дереву устройства =="
# У всех образцов, от sdm845 до sm8550, стоит 0x15000000 + 0xD0000. Для
# cerro этого мало: дерево даёт apps-smmu@15000000 размером 0x100000 и
# отдельный кусок на 0x151FE000. HALIOMMU лезет в регистры выше
# 0x150D0000, получает отказ и возвращает Not Ready, а следом UFSDxe
# зовёт метод настройки домена IOMMU по пустому указателю и падает.
#
# Берём 0x200000 — покрывает оба куска, с USB4 (0x15600000) не пересекается.
python3 - "$DST/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c" <<'SMMUEOF'
import re, sys
p = sys.argv[1]; s = open(p).read()
row = ('    {"SMMU",              0x15000000, 0x00200000, AddDev, MMAP_IO, '
       'UNCACHEABLE, MmIO,   NS_DEVICE},')
s, n = re.subn(r'^\s*\{"SMMU",[^\n]*$', row, s, count=1, flags=re.M)
open(p, "w").write(s)
print(f"  SMMU 0x15000000 +0x200000 {'ок' if n else 'НЕ НАЙДЕНА строка'}")
SMMUEOF

echo "== регистры UFS =="
# В дереве cerro контроллер занимает 0x01D80000..0x01DA6FFF (ufsphy, ufshc,
# ice, ice_hwkm, mcq). В шаблоне sm8550 этой области нет вовсе, ближайшая
# запись CRYPTO0 начинается с 0x01DC0000. У портов sdm845 и sm8150 строка
# есть и зовётся "UFS UFS REGS"; берём её имя и расширяем до 0x30000,
# чтобы покрыть mcq. С CRYPTO0 не пересекается.
python3 - "$DST/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c" <<'UFSEOF'
import sys
p = sys.argv[1]; s = open(p).read()
anchor = '    {"CRYPTO0 CRYPTO",'
row = '    {"UFS UFS REGS",      0x01D80000, 0x00030000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},'
if '"UFS UFS REGS"' in s:
    print("  уже есть")
elif anchor not in s:
    sys.exit("  НЕ НАЙДЕН якорь CRYPTO0 CRYPTO")
else:
    open(p, "w").write(s.replace(anchor, row + chr(10) + anchor, 1))
    print("  UFS UFS REGS  0x01D80000 +0x30000  AddDev")
UFSEOF

echo "== GCC в карте регистров =="
# Контроллер тактирования. У шаблона sm8550 этой области нет вовсе: самая
# нижняя регистровая запись там начинается с 0x400000. У портов sdm845 и
# sm8150, которые с блобами работают, она есть — GCC_CLK_CTL с 0x100000.
#
# У cerro дерево устройства даёт clock-controller@100000 размером до
# 0x2F41FF, поэтому берём геометрию sm8150: 0x100000 + 0x200000. С
# IPC_ROUTER_TOP (0x400000) не пересекается.
#
# Без неё ClockDxe пишет в никуда: исключение, а следом падает и его
# обработчик, поэтому загрузка обрывается молча.
python3 - "$DST/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c" <<'GCCEOF'
import sys
p = sys.argv[1]; s = open(p).read()
anchor = '    {"IPC_ROUTER_TOP",'
row = '    {"GCC_CLK_CTL",       0x00100000, 0x00200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},'
if '"GCC_CLK_CTL"' in s:
    print("  уже есть")
elif anchor not in s:
    sys.exit("  НЕ НАЙДЕН якорь IPC_ROUTER_TOP")
else:
    open(p, "w").write(s.replace(anchor, row + chr(10) + anchor, 1))
    print("  GCC_CLK_CTL  0x00100000 +0x200000  AddDev")
GCCEOF

echo "== Platform/Nubia/sm8650/cerro =="
mkdir -p "$PDST/FdtBlob_compat"
sed -e 's/nx729j/cerro/g' -e 's/sm8550/sm8650/g; s/SM8550/SM8650/g' \
    "$PSRC/nx729j.dsc" > "$PDST/cerro.dsc"
sed -e 's/nx729j/cerro/g' -e 's/sm8550/sm8650/g; s/SM8550/SM8650/g' \
    "$PSRC/nx729j.fdf.inc" > "$PDST/cerro.fdf.inc"
cp dump/live.dtb "$PDST/FdtBlob_compat/cerro.dtb"
# Адрес фреймбуфера заставки — с устройства, а не от образца.
python3 - "$PDST/cerro.dsc" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
if "PcdMipiFrameBufferAddress" not in s:
    s = s.replace("  gQcomTokenSpaceGuid.PcdMipiFrameBufferWidth|1116",
                  "  gQcomTokenSpaceGuid.PcdMipiFrameBufferAddress|0xE3940000\n"
                  "  gQcomTokenSpaceGuid.PcdMipiFrameBufferWidth|1116")
    open(p, "w").write(s)
    print("  адрес фреймбуфера 0xE3940000 задан")
else:
    print("  адрес фреймбуфера уже задан")
PY

echo "== адреса в .dsc из нашей карты =="
# Адреса в .dsc остаются от образца, а у sm8550 они указывают туда, где на
# cerro лежат вырезки под прошивки. Так мы уже дважды поймали зависание:
# стек и куча DXE попадали внутрь adspslpi_region. Поэтому адреса не правятся
# руками, а выводятся из той же карты, что и всё остальное.
python3 - "$MSM/Platform/Qualcomm/sm8650/sm8650.dsc" memmap-cerro.inc <<'PYEOF'
import sys, re
dsc, inc = sys.argv[1], sys.argv[2]
rows = {}
for line in open(inc):
    m = re.match(r'\s*\{"([^"]+)",\s*0x([0-9A-Fa-f]+),\s*0x([0-9A-Fa-f]+)', line)
    if m:
        rows[m.group(1)] = (int(m.group(2), 16), int(m.group(3), 16))

low  = min(a for a, _ in rows.values())
want = {
    "gArmTokenSpaceGuid.PcdSystemMemoryBase":      (0x80000000,            "начало DDR"),
    "gArmTokenSpaceGuid.PcdSystemMemorySize":      (0x80000000,            "0x80000000..0xFFFFFFFF"),
    "gArmTokenSpaceGuid.PcdCpuVectorBaseAddress":  (rows["CPU Vectors"][0], "вектора процессора"),
    "gEmbeddedTokenSpaceGuid.PcdPrePiStackBase":   (rows["UEFI Stack"][0],  "стек ранней стадии"),
    "gQcomTokenSpaceGuid.PcdUefiMemPoolBase":      (rows["DXE Heap"][0],    "куча DXE"),
    "gQcomTokenSpaceGuid.PcdUefiMemPoolSize":      (rows["DXE Heap"][1],    "её размер"),
    "gQcomTokenSpaceGuid.PcdMipiFrameBufferAddress": (0xE3940000,          "фреймбуфер заставки"),
}
txt = open(dsc).read()
for pcd, (val, why) in want.items():
    pat = re.compile(r"^(\s*" + re.escape(pcd) + r"\|)0x[0-9A-Fa-f]+.*$", re.M)
    new = r"\g<1>0x%08X         # %s" % (val, why)
    txt, n = pat.subn(new, txt)
    print(f"  {pcd.split('.')[-1]:28s} 0x{val:08X}  {'ок' if n else 'НЕ НАЙДЕН'}")
open(dsc, "w").write(txt)
PYEOF

echo "== адреса, которые PEI отдаёт блобам =="
# Ещё два адреса от образца. PlatformPeiLib кладёт их в HOB, и блобы
# Qualcomm читают по ним Info Block и область распаковки тома. У sm8550 они
# указывают в его FV Region и Sched Heap, а на cerro — внутрь adspslpi_region.
# На этом падал SmemDxe: он первый в Apriori.
#
# Смысл самих чисел непрозрачен — во всех портах edk2-msm они одни и те же,
# хотя карты памяти разные. Важно одно: они должны смотреть в области,
# которыми распоряжаемся мы, а не в вырезку под прошивку ADSP. Поэтому
# выводим их из нашей карты по тому же правилу, что у образца: Info Block —
# последняя страница FV Region, область распаковки — Sched Heap с тем же
# смещением.
python3 - "$DST/Library/PlatformPeiLib/PlatformPeiLib.c" memmap-cerro.inc \
         "$SRC/Library/PlatformPeiLib/PlatformPeiLib.c" \
         "$SRC/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c" <<'PYEOF'
import re, sys
dst, inc, src, srcmap = sys.argv[1:5]

ROW = re.compile(r'\s*\{"([^"]+)",\s*0x([0-9A-Fa-f]+),\s*0x([0-9A-Fa-f]+)')

def rows(path):
    out = {}
    for line in open(path):
        m = ROW.match(line)
        if m and m.group(1) not in out:
            out[m.group(1)] = (int(m.group(2), 16), int(m.group(3), 16))
    return out

ours, theirs = rows(inc), rows(srcmap)
old_src = open(src).read()

def const(name):
    m = re.search(r"UINTN\s+" + name + r"\s*=\s*(0x[0-9A-Fa-f]+)", old_src)
    return int(m.group(1), 16) if m else None

def rebase(value, region):
    """То же смещение внутри той же названной области, но по нашей карте."""
    if value is None or region not in theirs or region not in ours:
        return None
    base, _ = theirs[region]
    return ours[region][0] + (value - base)

want = {"Data2": (rebase(const("Data2"), "FV Region"),  "последняя страница FV Region"),
        "Data3": (rebase(const("Data3"), "Sched Heap"), "область распаковки тома")}

txt = open(dst).read()
for name, (val, why) in want.items():
    if val is None:
        print(f"  {name:6s} НЕ ВЫВЕДЕН — проверьте имена областей в карте")
        continue
    pat = re.compile(r"(UINTN\s+" + name + r"\s*=\s*)0x[0-9A-Fa-f]+(\s*;)")
    txt, n = pat.subn(r"\g<1>0x%08X\g<2>  // %s" % (val, why), txt)
    print(f"  {name:6s} 0x{val:08X}  {why}  {'ок' if n else 'НЕ НАЙДЕН'}")
open(dst, "w").write(txt)
PYEOF

echo "== дубликат драйвера сброса =="
# ResetSystemRuntimeDxe из edk2 ставит gEfiResetArchProtocolGuid, который
# уже поставил блоб ResetRuntimeDxe, и падает ассертом ResetSystem.c(182).
# Не фатально, но мусорит в логе и лишнее в томе.
python3 - "$MSM/Platform/Qualcomm/sm8650/sm8650.fdf" <<'RSTEOF'
import sys
p = sys.argv[1]; s = open(p).read()
line = "  INF MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf"
if line + chr(10) in s:
    open(p, "w").write(s.replace(line + chr(10), "#" + line + chr(10), 1))
    print("  убран из тома")
elif "#" + line in s:
    print("  уже убран")
else:
    print("  записи нет")
RSTEOF

echo "== когерентность кеша UFS (IortDtDxe) =="
# Свой драйвер, перенесённый из Mu-Silicium: выставляет CacheCoherency у
# узла IORT для UFS в дереве, которое XBL оставил в памяти. Без этого
# обмен с контроллером идёт некогерентно и UFSDxe виснет молча.
#
# В Apriori ставится до блобов — дерево должно быть поправлено к их старту.
python3 - "$MSM/Platform/Qualcomm/sm8650/sm8650.fdf" \
         "$MSM/Platform/Qualcomm/sm8650/sm8650.dsc" \
         "$MSM/Platform/Qualcomm/sm8650/Apriori.fdf.inc" <<'IORTEOF'
import sys
fdf, dsc, apr = sys.argv[1:4]
INF = "Platform/RenegadePkg/Drivers/IortDtDxe/IortDtDxe.inf"

txt = open(fdf).read()
if INF in txt:
    print("  том:     уже есть")
else:
    anchor = "  INF MdeModulePkg/Application/UiApp/UiApp.inf" + chr(10)
    if anchor not in txt:
        sys.exit("  том:     НЕ НАЙДЕН якорь UiApp")
    open(fdf, "w").write(txt.replace(anchor, anchor + "  INF " + INF + chr(10), 1))
    print("  том:     подключено")

txt = open(dsc).read()
if INF in txt:
    print("  сборка:  уже есть")
else:
    anchor = "[Components.common]" + chr(10)
    if anchor not in txt:
        sys.exit("  сборка:  НЕ НАЙДЕН [Components.common]")
    open(dsc, "w").write(txt.replace(anchor, anchor + "  " + INF + chr(10), 1))
    print("  сборка:  подключено")

txt = open(apr).read()
if INF in txt:
    print("  Apriori: уже есть")
else:
    anchor = "  INF ArmPkg/Drivers/TimerDxe/TimerDxe.inf" + chr(10)
    if anchor not in txt:
        sys.exit("  Apriori: НЕ НАЙДЕН якорь TimerDxe")
    open(apr, "w").write(txt.replace(anchor, anchor + "  INF " + INF + chr(10), 1))
    print("  Apriori: до блобов")
IORTEOF

echo "== заглушка тактирования (выключена) =="
# ClockStubDxe больше не нужен и вреден: с правкой из порта OnePlus
# настоящий ClockDxe проходит, а заглушка грузится раньше и перехватывает
# gEfiClockProtocolGuid на себя. Исходник оставлен в дереве на случай,
# если понадобится снова.
python3 - "$MSM/Platform/Qualcomm/sm8650/sm8650.fdf" \
         "$MSM/Platform/Qualcomm/sm8650/Apriori.fdf.inc" <<'CLKOFFEOF'
import sys
INF = "Platform/RenegadePkg/Drivers/ClockStubDxe/ClockStubDxe.inf"
for path in sys.argv[1:3]:
    s = open(path).read()
    line = "  INF " + INF + chr(10)
    if line in s:
        open(path, "w").write(s.replace(line, "#" + line, 1))
        print(f"  {path.split('/')[-1]}: выключена")
    else:
        print(f"  {path.split('/')[-1]}: записи нет")
CLKOFFEOF

echo "== меню внутри прошивки =="
# Меню вшивается в том и назначается меню загрузчика. Тремя правками в
# файлах, которые выше скопированы от образца, поэтому это шаг сборки
# пакета, а не правка руками: я уже дважды терял её вместе с ними.
python3 - "$MSM/Platform/Qualcomm/sm8650/sm8650.fdf" \
         "$MSM/Platform/Qualcomm/sm8650/sm8650.dsc" \
         "$PDST/cerro.dsc" <<'PYEOF'
import re, sys, uuid
fdf, dsc, devdsc = sys.argv[1:4]
INF  = "Platform/RenegadePkg/Applications/BootMenu/BootMenu.inf"
GUID = uuid.UUID("7E4B9C10-2D3A-4F58-9C1E-6A0B5D8E3F21")

# 1. Файл в том. Якорь — UiApp: меню встаёт сразу за ним.
txt = open(fdf).read()
if INF in txt:
    print("  том:        уже есть")
else:
    anchor = "  INF MdeModulePkg/Application/UiApp/UiApp.inf\n"
    if anchor not in txt:
        sys.exit("  том:        НЕ НАЙДЕН якорь UiApp в fdf")
    txt = txt.replace(anchor, anchor + f"\n  # Меню загрузки\n  INF {INF}\n", 1)
    open(fdf, "w").write(txt)
    print("  том:        подключено")

# 2. Сборка модуля.
txt = open(dsc).read()
if INF in txt:
    print("  сборка:     уже есть")
else:
    anchor = "[Components.common]\n"
    if anchor not in txt:
        sys.exit("  сборка:     НЕ НАЙДЕН [Components.common] в dsc")
    txt = txt.replace(anchor, anchor + f"  {INF}\n", 1)
    open(dsc, "w").write(txt)
    print("  сборка:     подключено")

# 3. Назначить меню загрузчика. Значение по умолчанию в QcomCommonDsc.inc
#    указывает на UiApp; наше идёт позже и перекрывает его.
txt = open(devdsc).read()
pcd = "gEfiMdeModulePkgTokenSpaceGuid.PcdBootManagerMenuFile"
if pcd in txt:
    print("  назначение: уже есть")
else:
    body = ", ".join(f"0x{b:02X}" for b in GUID.bytes_le)
    txt = txt.rstrip("\n") + (
        "\n\n  # Меню загрузчика — наше приложение вместо UiApp.\n"
        f"  {pcd}|{{ {body} }}\n")
    open(devdsc, "w").write(txt)
    print(f"  назначение: {GUID}")
PYEOF

echo "== база отладочного UART =="
# Для EUD: встроенный в SoC USB-отладчик выводит отладочный UART наружу
# через обычный разъём. Чтобы при сборке с --uart писать в нужный порт,
# нужна его база. У cerro это qcom,qup_uart@89c000 из дерева устройства
# (115200n8); значение по умолчанию в QcomPkg.dec — 0xa84000, от другого
# поколения. Область уже размечена в карте как QUP, добавлять нечего.
python3 - "$PDST/cerro.dsc" <<'PYEOF'
import re, sys
p = sys.argv[1]; s = open(p).read()
pcd, val = "gQcomTokenSpaceGuid.PcdDebugUartPortBase", "0x0089C000"
if pcd in s:
    s = re.sub(re.escape(pcd) + r"\|0x[0-9A-Fa-f]+", f"{pcd}|{val}", s)
    print(f"  {val}  обновлено")
else:
    s = s.rstrip("\n") + (
        "\n\n  # Отладочный UART: qcom,qup_uart@89c000 из дерева устройства.\n"
        "  # Работает только при сборке с --uart, наружу идёт через EUD.\n"
        f"  {pcd}|{val}\n")
    print(f"  {val}  qcom,qup_uart@89c000")
open(p, "w").write(s)
PYEOF

echo "== отсев дампа HOB на экране =="
# Правим общий для всех портов QcomPkg, а не скопированный шаблон,
# поэтому шаг идемпотентный и проверяет метку.
python3 ./patch-fbserial.py \
    "$MSM/Silicon/Qualcomm/QcomPkg/Library/FrameBufferSerialPortLib/FrameBufferSerialPortLib.c"

echo "== подробность лога =="
# В DEBUG уровень печати 0x800B05C7: девять десятых экрана занимают
# ProtectUefiImageCommon и SetUefiImageMemoryAttributes, и нужное уезжает
# прокруткой. Лог идёт на экран и больше никуда (UART наружу не выведен),
# так что читаемость экрана — это и есть читаемость лога.
#
# Оставляем ошибки, предупреждения, загрузку образов и info: видно, какой
# драйвер поднялся, а какой нет, и ничего лишнего.
python3 - "$PDST/cerro.dsc" <<'PYEOF'
import re, sys
p = sys.argv[1]; s = open(p).read()
pcd = "gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel"
# ERROR | INIT | WARN | LOAD, без INFO.
#
# Сначала поставил 0x80000047, оставив INFO, — экран остался нечитаемым:
# ProtectUefiImageCommon и SetUefiImageMemoryAttributes печатаются именно
# уровнем INFO, а не VERBOSE. Строка с именем драйвера при этом не теряется:
# "Loading driver at ... EntryPoint=... Имя.efi" идёт как INFO | LOAD, и
# одного бита LOAD ей хватает.
VAL = "0x80000007"

if pcd in s:
    s, n = re.subn(re.escape(pcd) + r"\|0x[0-9A-Fa-f]+", f"{pcd}|{VAL}", s)
    open(p, "w").write(s)
    print(f"  {VAL}  обновлено")
else:
    s = s.rstrip("\n") + (
        "\n\n  # ERROR | INIT | WARN | LOAD. Без INFO: им печатаются\n"
        "  # ProtectUefiImageCommon и SetUefiImageMemoryAttributes, а это\n"
        "  # девять десятых экрана. Имена загружаемых драйверов остаются.\n"
        f"  {pcd}|{VAL}\n")
    open(p, "w").write(s)
    print(f"  {VAL}  ошибки, предупреждения, загрузка драйверов")
PYEOF

echo "== HOB, которого ждут блобы SM8650 =="
python3 ./patch-peilib.py "$DST/Library/PlatformPeiLib/PlatformPeiLib.c"

echo "== таблица DeviceConfigurationMap =="
# Эту таблицу блобы Qualcomm читают по именам ключей через шим из
# PlatformPeiLib. Адреса в ней от образца; APPS_HOB_ADDRESS у sm8550 указывал
# на его область "Apps Hob", а на cerro — в свободную память, которую никто не
# резервировал. Берём адрес из нашей карты.
python3 - "$DST/Include/Configuration/DeviceConfigurationMap.h" memmap-cerro.inc <<'PYEOF'
import re, sys
hdr, inc = sys.argv[1], sys.argv[2]
ROW = re.compile(r'\s*\{"([^"]+)",\s*0x([0-9A-Fa-f]+),\s*0x([0-9A-Fa-f]+)')
rows = {}
for line in open(inc):
    m = ROW.match(line)
    if m:
        rows.setdefault(m.group(1), (int(m.group(2), 16), int(m.group(3), 16)))

txt = open(hdr).read()
# Значения сверены с рабочим портом SM8650 для OnePlus 13R
# (WOA-Giulia/EDK2, Library/ConfigurationMapLib). Шаблон sm8550 в части
# этих ключей просто неверен для нашего кристалла.
for key, val in (("DloadCookieAddr", "0x01FD9000"),
                 ("SecurityFlag", "0xC4"),
                 ("EnableDisplayThread", "0x0"),
                 ("EnableLogFsSyncInRetail", "0x0"),
                 ("UfsSmmuConfigForOtherBootDev", "1")):
    txt, n = re.subn(r'(\{"' + key + r'",\s*)[0-9a-fA-Fx]+', r"\g<1>" + val, txt)
    print(f"  {key:30s} {val:12s} {'ок' if n else 'НЕ НАЙДЕН'}")

# Ключа PilSubsysDbgCookieAddr в шаблоне нет вовсе, а в порту OnePlus он есть.
if "PilSubsysDbgCookieAddr" not in txt:
    anchor = '    {"DloadCookieAddr",'
    add = ('    {"PilSubsysDbgCookieAddr", 0x146806DC},' + chr(10) +
           '    {"PilSubsysDbgCookieVal", 0x53444247},' + chr(10))
    txt = txt.replace(anchor, add + anchor, 1)
    print("  PilSubsysDbgCookieAddr         0x146806DC   добавлен")

# SharedIMEMBaseAddr от образца указывает за конец IMEM (см. шаг выше),
# поэтому правим его отдельно, не по карте, а по дереву устройства.
txt, n = re.subn(r'(\{"SharedIMEMBaseAddr",\s*)0x[0-9A-Fa-f]+',
                 r"\g<1>0x14680000", txt)
print(f"  {'SharedIMEMBaseAddr':20s} 0x14680000  начало IMEM  {'ок' if n else 'НЕ НАЙДЕН'}")

for key, region in (("APPS_HOB_ADDRESS", "Apps Hob"),):
    if region not in rows:
        print(f"  {key:20s} НЕТ области {region!r} в карте — пересоберите ./genmap.py")
        continue
    addr, size = rows[region]
    txt, n = re.subn(r'(\{"' + key + r'",\s*)0x[0-9A-Fa-f]+', r"\g<1>0x%08X" % addr, txt)
    txt, _ = re.subn(r'(\{"APPS_HOB_SIZE",\s*)0x[0-9A-Fa-f]+', r"\g<1>0x%08X" % size, txt)
    print(f"  {key:20s} 0x{addr:08X}  область {region}  {'ок' if n else 'НЕ НАЙДЕН'}")
open(hdr, "w").write(txt)
PYEOF

echo "== опознание аппарата =="
# В шаблоне остаются строки от nx729j — это Red Magic 8 Pro, другой аппарат.
python3 - "$PDST/cerro.dsc" <<'PYEOF'
import re, sys
p = sys.argv[1]; s = open(p).read()
for pcd, val in (("PcdDeviceVendor", "Nubia"),
                 ("PcdDeviceProduct", "Z60 Ultra"),
                 ("PcdDeviceCodeName", "cerro")):
    s, n = re.subn(r'(gRenegadePkgTokenSpaceGuid\.' + pcd + r'\|)"[^"]*"',
                   r'\g<1>"%s"' % val, s)
    print(f"  {pcd:18s} {val!r} {'ок' if n else 'НЕ НАЙДЕН'}")
open(p, "w").write(s)
PYEOF

echo "== конфиги =="
printf 'FD_BASE=0xA2000000\nFD_SIZE=0x02000000\n' > "$MSM/configs/sm8650.conf"
cat > "$MSM/configs/devices/cerro.conf" <<'CONF'
SOC_PLATFORM="SM8650"
VENDOR_NAME="Nubia"
PLATFORM_NAME="cerro"

# mkbootimg config — из заголовков boot_a и vendor_boot_a
BOOTIMG_OS_PATCH_LEVEL="2026-11"
BOOTIMG_OS_VERSION=17.0.0
BOOTIMG_HEADER_VERSION=4
CONF
echo "  configs/sm8650.conf и configs/devices/cerro.conf"

echo "== драйверы Qualcomm из стоковой прошивки =="
# Шаблон sm8550 ссылается на блобы Qualcomm, которых для этого SoC никто не
# извлёк, поэтому весь их список там закомментирован. Мы берём их из раздела
# uefi_a самого телефона. Делается здесь, а не руками: пересборка пакета
# копирует шаблон заново и правки затирает.
if [ -f fw/uefi.img ] || [ -f fw/xbl.img ]; then
    ./import-blobs.py
else
    echo "  нет fw/uefi.img — сначала ./collect-fw.sh"
    echo "  без него не будет UFSDxe, а значит и ни одного раздела"
fi
echo
echo "== точечные правки блобов =="
./patch-blobs.py

echo "готово"
