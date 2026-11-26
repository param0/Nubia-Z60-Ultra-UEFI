import re, sys
p = sys.argv[1]; s = open(p).read()

if "QCOM_SVC_HOB_GUID" in s:
    print("  уже есть"); sys.exit(0)

decl = '''
//
// Интерфейсы, которые XBL оставляет в памяти.
//
// Разбор перенесён из рабочего порта SM8650 для OnePlus 13R: Mu-Silicium,
// QcomPkg/Library/PlatformPeiLib/XblProtocols.c.
//
// Суть. Стоковая UEFI остаётся в памяти (её ELF грузится по 0xA7000000 —
// видно в заголовке раздела uefi_a) и держит там интерфейс планировщика
// и расширение дерева устройства. Блобы ждут их в виде HOB:
//
//   8EC2BD8D-56D7-49EF-8796-631778F8EBF8  планировщик (блокировки, потоки)
//   3A06E1E8-61F6-11EB-BBED-4B476E2FF6A7  расширение дерева устройства
//
// Без первого общий конструктор блобов отдаёт EFI_NOT_FOUND ещё до точки
// входа. Без второго EnvDxeEnhanced не ставит DTBExtnProtocol, и тогда
// HALIOMMU, ButtonsDxe, DALTLMM, I2C и UFSDxe остаются без конфигурации.
//
// Адреса не вшиты: функцию регистрации HOB внутри XBL опознаём по прологу,
// а сами указатели достаём разбором пар adrp+add рядом с нужным GUID.
//
#define XBL_HOB_PROLOGUE   0xA9017BFDD10083FFULL
#define XBL_INSN(Addr)     (*(volatile UINT32 *)(UINTN)(Addr))
#define XBL_RET            0xD65F03C0

STATIC GUID  gQcomSchedulerHobGuid = {
  0x8EC2BD8D, 0x56D7, 0x49EF, { 0x87, 0x96, 0x63, 0x17, 0x78, 0xF8, 0xEB, 0xF8 }
};

STATIC GUID  gQcomDtbExtnHobGuid = {
  0x3A06E1E8, 0x61F6, 0x11EB, { 0xBB, 0xED, 0x4B, 0x47, 0x6E, 0x2F, 0xF6, 0xA7 }
};

STATIC
BOOLEAN
XblSameGuid (
  IN CONST GUID  *A,
  IN CONST GUID  *B
  )
{
  CONST UINT8  *P = (CONST UINT8 *)A;
  CONST UINT8  *Q = (CONST UINT8 *)B;
  UINTN         Index;

  for (Index = 0; Index < sizeof (GUID); Index++) {
    if (P[Index] != Q[Index]) {
      return FALSE;
    }
  }

  return TRUE;
}

/* Разбор функции XBL: ищем адрес, который она передаёт вместе с GUID. */
STATIC
UINT64
XblParseHobFunction (
  IN UINT64       Start,
  IN CONST GUID  *Want
  )
{
  UINT64   Reg[32];
  UINT64   Current;
  UINT64   Address = 0;
  BOOLEAN  Matched = FALSE;
  UINTN    Index;

  for (Index = 0; Index < ARRAY_SIZE (Reg); Index++) {
    Reg[Index] = 0;
  }

  for (Current = Start; ; Current += 4) {
    UINT32  Insn = XBL_INSN (Current);

    if (Insn == XBL_RET) {
      break;
    }

    /* adrp: страница относительно текущего адреса */
    if ((Insn & 0x9F000000) == 0x90000000) {
      UINT32  ImmHi = (Insn >> 5) & 0x7FFFF;
      UINT32  ImmLo = (Insn >> 29) & 0x3;
      INT32   Imm21 = (INT32)((ImmHi << 2) | ImmLo);

      if (Imm21 & 0x100000) {
        Imm21 |= (INT32)0xFFE00000;
      }

      Reg[Insn & 0x1F] = (Current & ~0xFFFULL) + ((INT64)Imm21 << 12);
      continue;
    }

    /* add с непосредственным значением: достраиваем адрес */
    if ((Insn & 0xFFC00000) == 0x91000000) {
      UINT32  Offset = (Insn >> 10) & 0xFFF;
      UINT32  Target = Insn & 0x1F;

      if (Reg[Target] == 0) {
        continue;
      }

      Reg[Target] += Offset;

      /* Сам GUID пропускаем, но помечаем: нужный нам указатель рядом. */
      if (XblSameGuid ((CONST GUID *)(UINTN)Reg[Target], Want)) {
        Matched = TRUE;
        continue;
      }

      Address = Reg[Target];
    }
  }

  return Matched ? Address : 0;
}

STATIC
VOID
XblFindHobAddresses (
  OUT UINT64  *Scheduler,
  OUT UINT64  *DtbExtn
  )
{
  ARM_MEMORY_REGION_DESCRIPTOR_EX  Region;
  UINT64                           Current;

  *Scheduler = 0;
  *DtbExtn   = 0;

  /* Область с кодом стоковой UEFI. Имя задаётся в карте памяти. */
  if (EFI_ERROR (LocateMemoryMapAreaByName ("FD Reserved", &Region)) ||
      (Region.Address == 0) || (Region.Length == 0))
  {
    DEBUG ((DEBUG_ERROR, "XBL: нет области FD Reserved\\n"));
    return;
  }

  for (Current = Region.Address;
       Current < Region.Address + Region.Length;
       Current += 4)
  {
    /* Пролог функции регистрации HOB. */
    if (*(volatile UINT64 *)(UINTN)Current != XBL_HOB_PROLOGUE) {
      continue;
    }

    /* Восьмая инструкция подтверждает, что функция та самая. */
    if ((XBL_INSN (Current + 8 * 4) & 0xFFFFFFE0) != 0x52800100) {
      continue;
    }

    if (*Scheduler == 0) {
      *Scheduler = XblParseHobFunction (Current, &gQcomSchedulerHobGuid);
    }

    if (*DtbExtn == 0) {
      *DtbExtn = XblParseHobFunction (Current, &gQcomDtbExtnHobGuid);
    }
  }

  DEBUG ((DEBUG_INIT | DEBUG_LOAD,
          "XBL: планировщик 0x%lx, дерево 0x%lx\\n", *Scheduler, *DtbExtn));
}

'''

anchor = "STATIC GUID gEfiShLibHobGuid     = EFI_SHIM_LIBRARY_GUID;"
assert anchor in s, "нет якоря с gEfiShLibHobGuid"
s = s.replace(anchor, decl.lstrip("\n") + anchor, 1)

# Фильтр повторов в шиме больше не нужен: одинаковые строки режутся в
# самой консоли (patch-fbserial.py), и там это работает для всех, а не
# только для блобов.

# Вызов поиска и построение настоящих HOB вместо заглушки.
call_anchor = "    BuildGuidDataHob(&gFvDecompressHobGuid, &Data3, sizeof(Data3));"
assert call_anchor in s, "нет якоря с gFvDecompressHobGuid"
s = s.replace(
    call_anchor,
    call_anchor + """

    {
      UINT64  Scheduler;
      UINT64  DtbExtn;

      XblFindHobAddresses (&Scheduler, &DtbExtn);

      if (Scheduler != 0) {
        BuildGuidDataHob (&gQcomSchedulerHobGuid, &Scheduler, sizeof (Scheduler));
      }

      if (DtbExtn != 0) {
        BuildGuidDataHob (&gQcomDtbExtnHobGuid, &DtbExtn, sizeof (DtbExtn));
      }
    }""",
    1,
)

# Info Blk: адрес берём из карты памяти, а не вшитый.
#
# Шаблон sm8550 отдаёт блобам Data2 = последняя страница FV Region, и я
# сперва просто пересчитал это число под нашу карту. В порту OnePlus
# видно, как правильно: адрес берётся у области с именем "Info Blk".
info_old = "    BuildGuidDataHob(&gEfiInfoBlkHobGuid, &Data2, sizeof(Data2));"
assert info_old in s, "нет якоря с gEfiInfoBlkHobGuid"
s = s.replace(
    info_old,
    """    {
      ARM_MEMORY_REGION_DESCRIPTOR_EX  InfoBlk;

      if (!EFI_ERROR (LocateMemoryMapAreaByName ("Info Blk", &InfoBlk)) &&
          (InfoBlk.Address != 0))
      {
        Data2 = (UINTN)InfoBlk.Address;
      }
    }

""" + info_old,
    1,
)

open(p, "w").write(s)
print("  поиск интерфейсов XBL + HOB планировщика и дерева устройства")
