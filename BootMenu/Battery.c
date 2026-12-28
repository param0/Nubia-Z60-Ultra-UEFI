/** @file
  Чтение состояния батареи и зарядки через протоколы блоба PmicDxe.

  Зачем. Прошивка батарею не заряжает, а меню и режим накопителя едят
  прилично. 21 декабря 2026 это вышло боком: телефон просел до 3650 мВ (13 %),
  и загрузка начала вставать на случайных драйверах — каждый раз раньше
  предыдущего. На логическую ошибку это не похоже совсем, а на просадку
  питания похоже полностью. Чтобы такое больше не выяснять вслепую, заряд
  надо видеть прямо в меню.

  Как. В Platform/EFI_Binaries/Drivers/sm8650/PmicDxe/PmicDxe.efi, который и
  так лежит в прошивке, опубликованы восемь протоколов; среди них есть
  топливомер EFI_PMIC_FG_PROTOCOL и зарядное устройство
  EFI_PMIC_SCHG_PROTOCOL. Раскладка структур выписана из исходника BSP
  (BOOT.MXF.2.1, QcomPkg/Include/Protocol/EFIPmicFg.h и EFIPmicSchg.h).

  На SM8650 GetBatteryStatus отдаёт настоящими только напряжение, ток и OCV: процент там всегда 15, температура 25
  (разобрано по коду блоба, FG rev 0x10019). Процент считает Power.c.

  Важно: здесь только чтение. Ни одной записи в PMIC. Эти же протоколы уже
  однажды уложили телефон в EDL, когда включался LDO12 для тача, поэтому
  сначала надо убедиться, что блоб вообще отвечает на безобидные запросы.
  Версия протокола выводится рядом со значениями: если блоб окажется другой
  ревизии, чем заголовки BSP, смещения полей могут поехать, и это будет
  видно по мусору в показаниях.
**/

#include "BootMenu.h"
#include <Library/UefiBootServicesTableLib.h>
#include <Library/PrintLib.h>

STATIC EFI_GUID mPmicFgProtocolGuid =
  { 0x9aed0312, 0x724a, 0x4209, { 0x86, 0x20, 0xf9, 0x3d, 0xe0, 0xbb, 0xd8, 0xfb } };
STATIC EFI_GUID mPmicSchgProtocolGuid =
  { 0xae6ae96e, 0x483f, 0x42ae, { 0x9c, 0xc1, 0x9f, 0xac, 0x1b, 0x58, 0x47, 0x28 } };

// EFI_PM_FG_BATT_STATUS_INFO
typedef struct {
  UINT32  StateOfCharge;       // проценты
  INT32   ChargeCurrent;       // мА, со знаком
  INT32   BatteryVoltage;      // мВ
  INT32   BatteryTemperature;  // десятые доли градуса
  UINT32  Ocv;                 // мВ
} FG_BATT_STATUS;

typedef struct {
  UINT64      Revision;
  VOID       *FgBasicInit;
  VOID       *FgExtendedInit;
  EFI_STATUS (EFIAPI *GetBatteryStatus) (UINT32 PmicIndex, FG_BATT_STATUS *Info);
} PMIC_FG_PROTOCOL;

typedef struct {
  UINT64      Revision;
  VOID       *SchgInit;
  VOID       *EnableCharger;
  EFI_STATUS (EFIAPI *GetPowerPath) (UINT32 PmicIndex, UINT32 *Path);
  EFI_STATUS (EFIAPI *IsBatteryPresent) (UINT32 PmicIndex, BOOLEAN *Present);
  EFI_STATUS (EFIAPI *GetChargerPortType) (UINT32 PmicIndex, UINT32 *PortType);
  // Между GetChargerPortType и UsbinValid в структуре ровно десять полей:
  // ConfigOtg, SetOtgILimit, EnableAfpMode, SetInputPriority, SetFccMaxCurrent,
  // SetFvMaxVoltage, EnableOtg, UsbSuspend, EnableJeita, GetOtgStatus.
  VOID       *Skip[10];
  EFI_STATUS (EFIAPI *UsbinValid) (UINT32 PmicIndex, BOOLEAN *Valid);
} PMIC_SCHG_PROTOCOL;

STATIC CHAR16   mBattDiag[128] = L"не опрошено";
STATIC CHAR16   mChgDiag[128]  = L"не опрошено";
STATIC UINT32   mBattPercent   = 0;
STATIC INT32    mBattMilliVolt = 0;
STATIC BOOLEAN  mBattValid     = FALSE;
STATIC INT32    mBattMilliAmp  = 0, mBattDeci = 0;
STATIC BOOLEAN  mUsbin         = FALSE;

STATIC CONST CHAR16 *PortTypeName (UINT32 Port)
{
  switch (Port) {
    case 0:    return L"SDP";       // обычный порт компьютера, 0.5 А
    case 1:    return L"OCP";
    case 2:    return L"CDP";       // порт компьютера с зарядкой, 1.5 А
    case 3:    return L"DCP";       // зарядка, 1.5 А и выше
    case 4:    return L"float";
    case 5:    return L"QC2.0";
    case 6:    return L"QC3.0";
    case 0xFF: return L"нет";
    default:   return L"?";
  }
}

STATIC CONST CHAR16 *PowerPathName (UINT32 Path)
{
  switch (Path) {
    case 0:  return L"нет";
    case 1:  return L"батарея";
    case 2:  return L"USB";
    case 3:  return L"DCIN";
    default: return L"?";
  }
}

VOID BatteryProbe (VOID)
{
  PMIC_FG_PROTOCOL   *Fg   = NULL;
  PMIC_SCHG_PROTOCOL *Schg = NULL;
  EFI_STATUS          Status;

  mBattValid = FALSE; mUsbin = FALSE;
  Status = gBS->LocateProtocol (&mPmicFgProtocolGuid, NULL, (VOID **)&Fg);
  if (EFI_ERROR (Status) || Fg == NULL || Fg->GetBatteryStatus == NULL) {
    UnicodeSPrint (mBattDiag, sizeof (mBattDiag), L"протокола FG нет (%r)", Status);
  } else {
    FG_BATT_STATUS Info;
    ZeroMem (&Info, sizeof (Info));
    Status = Fg->GetBatteryStatus (0, &Info);
    if (EFI_ERROR (Status)) {
      UnicodeSPrint (mBattDiag, sizeof (mBattDiag),
                     L"FG rev %lx, опрос не удался (%r)", Fg->Revision, Status);
    } else {
      mBattPercent   = Info.StateOfCharge;
      mBattMilliVolt = Info.BatteryVoltage;
      mBattMilliAmp  = Info.ChargeCurrent;
      mBattDeci      = Info.BatteryTemperature;
      mBattValid     = TRUE;
      UnicodeSPrint (mBattDiag, sizeof (mBattDiag),
                     L"%u %%  %d мВ  %d мА  %d.%d °C  (FG rev %lx)",
                     Info.StateOfCharge, Info.BatteryVoltage, Info.ChargeCurrent,
                     Info.BatteryTemperature / 10,
                     (Info.BatteryTemperature < 0 ? -Info.BatteryTemperature : Info.BatteryTemperature) % 10,
                     Fg->Revision);
    }
  }

  Status = gBS->LocateProtocol (&mPmicSchgProtocolGuid, NULL, (VOID **)&Schg);
  if (EFI_ERROR (Status) || Schg == NULL) {
    UnicodeSPrint (mChgDiag, sizeof (mChgDiag), L"протокола SCHG нет (%r)", Status);
  } else {
    UINT32  Port = 0xFF, Path = 0xFF;
    BOOLEAN Usbin = FALSE, Batt = FALSE;

    if (Schg->GetChargerPortType != NULL) { Schg->GetChargerPortType (0, &Port); }
    if (Schg->GetPowerPath != NULL)       { Schg->GetPowerPath (0, &Path); }
    if (Schg->UsbinValid != NULL)         { Schg->UsbinValid (0, &Usbin); }
    mUsbin = Usbin;
    if (Schg->IsBatteryPresent != NULL)   { Schg->IsBatteryPresent (0, &Batt); }

    UnicodeSPrint (mChgDiag, sizeof (mChgDiag),
                   L"порт %s  путь %s  USBIN %s  батарея %s  (rev %lx)",
                   PortTypeName (Port), PowerPathName (Path),
                   Usbin ? L"есть" : L"нет", Batt ? L"есть" : L"нет",
                   Schg->Revision);
  }
}

CONST CHAR16 *BatteryDiag (VOID)  { return mBattDiag; }
CONST CHAR16 *ChargerDiag (VOID)  { return mChgDiag; }
BOOLEAN       BatteryKnown (VOID) { return mBattValid; }
UINT32        BatteryPercent (VOID) { return mBattPercent; }
INT32         BatteryMilliVolt (VOID) { return mBattMilliVolt; }
INT32         BatteryMilliAmp (VOID) { return mBattMilliAmp; }
INT32         BatteryDeci (VOID) { return mBattDeci; }
BOOLEAN       UsbinPresent (VOID) { return mUsbin; }
