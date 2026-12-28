/** @file
  Батарея в шапке меню, зарядка выключенного телефона, загрузка с USB-накопителя.

  Зарядка. Телефон, включившийся сам от кабеля (kmparam.mode=charger), и разряженный телефон с кабелем уходят в
  штатный режим Android (androidboot.mode=charger). В открытом меню заряд идёт через ADSP, см. Charge.c.

  Процент. Прошивка UEFI его не знает (FG всегда отвечает 15). Берём то, что Windows записала в
  \EFI\bootmenu\battery.bin, если оно не старше 12 часов и согласуется с напряжением; иначе считаем по напряжению
  покоя и показываем со знаком «~».
**/
#include "BootMenu.h"
#include <Library/IoLib.h>
#include <Library/DevicePathLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/DevicePath.h>
#include <Guid/FileInfo.h>
#include <Guid/FileSystemVolumeLabelInfo.h>
#include <libfdt.h>

STATIC EFI_GUID mKernelFdtGuid = { 0x8557a993, 0xea5d, 0x40fd, { 0x91, 0xb1, 0xf9, 0xba, 0x45, 0x67, 0xba, 0x8d } };
STATIC EFI_GUID mUsb2HcGuid    = { 0x3e745226, 0x9818, 0x45b6, { 0xa2, 0xac, 0xd7, 0xcd, 0x0e, 0x8b, 0xa2, 0xbc } };
STATIC EFI_GUID mVolLabelGuid  = EFI_FILE_SYSTEM_VOLUME_LABEL_ID;

BOOLEAN gAndroidCharger = FALSE;      // следующий BootAndroidImage -- в режиме зарядки

/* ---- командная строка загрузчика ---- */
BOOLEAN BootedByCharger (VOID)
{
  struct { VOID *Fdt; } *P = NULL;
  CONST CHAR8 *Args;
  int Node, Len = 0;
  if (EFI_ERROR (gBS->LocateProtocol (&mKernelFdtGuid, NULL, (VOID **)&P)) || P == NULL || P->Fdt == NULL ||
      fdt_check_header (P->Fdt) != 0) {
    return FALSE;
  }
  Node = fdt_path_offset (P->Fdt, "/chosen");
  if (Node < 0) { return FALSE; }
  Args = fdt_getprop (P->Fdt, Node, "bootargs", &Len);
  if (Args == NULL || Len <= 0 || Args[Len - 1] != '\0') { return FALSE; }
  return (BOOLEAN)(AsciiStrStr (Args, "kmparam.mode=charger") != NULL ||
                   AsciiStrStr (Args, "androidboot.mode=charger") != NULL);
}

/* ---- процент ---- */
#pragma pack (1)
typedef struct { UINT32 Magic, Version, Permille, MilliVolt; INT32 MilliAmp; UINT32 Flags; UINT64 Unix; } BATT_FILE;
#pragma pack ()

STATIC BOOLEAN mHostVbus = FALSE;     // 5 В на разъём подаём мы сами
#define BATT_SIGN 1                       // знак тока FG: + заряд
STATIC INT32   mMv = 0;                   // напряжение покоя, сглаженное
STATIC UINT32  mPercent = 0;
STATIC BOOLEAN mHave = FALSE, mApprox = FALSE, mPlugged = FALSE;

STATIC UINT64 NowUnix (VOID)
{
  EFI_TIME T;
  UINT64   Y, M, Days;
  if (EFI_ERROR (gRT->GetTime (&T, NULL)) || T.Year < 2026 || T.Year > 2099 || T.Month < 1 || T.Month > 12) { return 0; }
  Y = T.Year; M = T.Month;
  if (M <= 2) { Y--; M += 12; }
  Days = 365 * Y + Y / 4 - Y / 100 + Y / 400 + (153 * (M - 3) + 2) / 5 + T.Day - 1 - 719468;
  return Days * 86400 + T.Hour * 3600ULL + T.Minute * 60ULL + T.Second;
}

typedef struct {
  UINT64 Revision; VOID *GetHwInfo; EFI_STATUS (EFIAPI *GetVbusDetect) (UINT8, BOOLEAN *); VOID *Fn[3];
  EFI_STATUS (EFIAPI *GetTypeC) (UINT8, UINT32 *); VOID *Fn2[3]; EFI_STATUS (EFIAPI *SetVbusEn) (UINT8, BOOLEAN);
} USB_PWR;

STATIC EFI_GUID mUsbPwrGuid = { 0xE07DF17E, 0xE79E, 0x4150, { 0x93, 0x78, 0x50, 0x62, 0x3A, 0x14, 0x99, 0x4A } };

/* Есть ли на разъёме чужие 5 В: по драйверу питания USB, если зарядный протокол молчит */
STATIC BOOLEAN UsbVbusPresent (VOID)
{
  EFI_GUID G = { 0xE07DF17E, 0xE79E, 0x4150, { 0x93, 0x78, 0x50, 0x62, 0x3A, 0x14, 0x99, 0x4A } };
  USB_PWR *P = NULL;
  BOOLEAN V = FALSE;
  if (EFI_ERROR (gBS->LocateProtocol (&G, NULL, (VOID **)&P)) || P == NULL || P->GetVbusDetect == NULL) { return FALSE; }
  if (EFI_ERROR (P->GetVbusDetect (0, &V))) { return FALSE; }
  if (!V) { mHostVbus = FALSE; return FALSE; }           // своё питание снято: дальше 5 В могут быть только чужими
  if (AdspIsUp () && P->GetTypeC != NULL) {             // ADSP сам решает, кто кого питает: 2 -- питаем мы
    UINT32 T[16];
    ZeroMem (T, sizeof (T));
    if (!EFI_ERROR (P->GetTypeC (0, T)) && (T[0] & 0xFF) != 0) { return (BOOLEAN)(T[1] != 2); }
  }
  return (BOOLEAN)!mHostVbus;
}

/* Процент по напряжению покоя */
STATIC UINT32 PercentFromOcv (IN INT32 Mv)
{
  STATIC CONST struct { UINT16 Mv; UINT8 Pct; } T[] = {
    { 3400, 0 }, { 3560, 3 }, { 3640, 6 }, { 3690, 10 }, { 3740, 16 }, { 3775, 22 }, { 3810, 30 }, { 3850, 40 },
    { 3905, 50 }, { 3975, 60 }, { 4060, 70 }, { 4155, 80 }, { 4270, 90 }, { 4400, 100 } };
  UINTN i;
  if (Mv <= T[0].Mv) { return 0; }
  for (i = 1; i < ARRAY_SIZE (T); i++) {
    if (Mv < T[i].Mv) { return T[i - 1].Pct + (UINT32)(Mv - T[i - 1].Mv) * (T[i].Pct - T[i - 1].Pct) / (T[i].Mv - T[i - 1].Mv); }
  }
  return 100;
}

#define MAS_PER_PERCENT 216000   // 1 % от 6000 мА*ч в мА*с
STATIC INT64  mFlow = 0;         // принято с запуска ADSP, мА*с
STATIC UINT64 mFlowAt = 0;
STATIC UINT32 mFlowBase = 0;     // процент перед запуском ADSP

#define PACK_MILLIOHM 70      // сопротивление батареи с проводкой
BOOLEAN BatteryRefresh (VOID)
{
  UINT32  OldP = mPercent, Est = 0, File = 0;
  BOOLEAN OldH = mHave, OldA = mApprox, OldU = mPlugged, HaveV, Fresh = FALSE;
  VOID   *Buf = NULL;
  UINTN   Size = 0;
  BatteryProbe ();
  mPlugged = (BOOLEAN)(UsbinPresent () || UsbVbusPresent ());
  HaveV = (BOOLEAN)(BatteryKnown () && BatteryMilliVolt () >= 2800 && BatteryMilliVolt () <= 4700);
  if (HaveV) {
    INT32 Drop = BatteryMilliAmp () * PACK_MILLIOHM / 1000 * BATT_SIGN;
    if (Drop > 400 || Drop < -400) { Drop = 0; }
    mMv = (mMv == 0) ? BatteryMilliVolt () - Drop : (mMv * 7 + BatteryMilliVolt () - Drop) / 8;      // чтобы цифра не прыгала
    Est = PercentFromOcv (mMv);
  }
  if (!EFI_ERROR (EspReadFile (L"\\EFI\\bootmenu\\battery.bin", 64, &Buf, &Size))) {
    BATT_FILE F;
    UINT64 Now = NowUnix ();
    if (Size == sizeof (F)) {
      CopyMem (&F, Buf, sizeof (F));
      if (F.Magic == 0x54414243u && F.Version == 1 && F.Permille >= 1 && F.Permille <= 1000 && Now >= F.Unix && Now - F.Unix < 12 * 3600) {
        File = (F.Permille + 5) / 10; Fresh = (BOOLEAN)(Now - F.Unix < 1200);
      }
    }
    FreePool (Buf);
  }
  // Идёт зарядка: по напряжению процент завышен, поэтому считаем принятый заряд от процента перед её началом
  if (AdspIsUp () && OldH) {
    UINT64 T = NowUnix ();
    INT64  P;
    if (mFlowAt == 0) { mFlowBase = OldP; mFlow = 0; }
    else if (HaveV && T > mFlowAt && T - mFlowAt < 60) { mFlow += (INT64)BatteryMilliAmp () * BATT_SIGN * (INT64)(T - mFlowAt); }
    mFlowAt = (T != 0) ? T : 1;
    P = (INT64)mFlowBase + mFlow / MAS_PER_PERCENT;
    mPercent = (P < 1) ? 1 : ((P > 100) ? 100 : (UINT32)P);
    return (BOOLEAN)(mPercent != OldP || mPlugged != OldU);
  }
  mHave = TRUE; mApprox = TRUE;
  if (File != 0 && !HaveV) { mPercent = File; }
  else if (File != 0 && File + 7 >= Est && Est + 7 >= File) { mPercent = File; mApprox = (BOOLEAN)!Fresh; }
  else if (HaveV) { mPercent = Est; }
  else if (OldH) { mPercent = OldP; }              // драйвер замолчал (ADSP занял АЦП): держим последнее
  else { mHave = FALSE; }
  return (BOOLEAN)(mHave != OldH || mApprox != OldA || mPercent != OldP || mPlugged != OldU);
}

/* Только по напряжению: записанному проценту в таком решении верить нельзя */
BOOLEAN BatteryLow (VOID) { return (BOOLEAN)(mMv != 0 && PercentFromOcv (mMv) <= 5); }

BOOLEAN BatteryShown (OUT UINT32 *Percent, OUT BOOLEAN *Approx) { *Percent = mPercent; *Approx = mApprox; return mHave; }
BOOLEAN BatteryPlugged (VOID) { return mPlugged; }

/* Чип справа вверху; возвращает занятую ширину */
INTN BatteryDrawChip (IN CANVAS *C, IN THEME *T, IN INTN Right, IN INTN Y)
{
  CHAR16 Txt[16];
  INTN   W, X, Fill;
  UINT32 Col;
  if (!mHave && !mPlugged) { return 0; }
  if (mHave) { UnicodeSPrint (Txt, sizeof (Txt), mApprox ? L"~%u%%" : L"%u%%", mPercent); } else { StrCpyS (Txt, 16, L"USB"); }
  W = (INTN)TextWidth (Txt, FALSE) + 88 + (mPlugged ? 22 : 0); X = Right - W;
  Col = (mPercent <= 15) ? T->Danger : ((mPercent >= 50) ? 0x22C55E : T->Accent);
  DrawRoundedOutline (C, X, Y, W, 44, 12, 1, T->Outline, T->Surface);
  DrawRoundedOutline (C, X + 14, Y + 12, 38, 20, 5, 2, T->Text, T->Surface);
  DrawFill (C, X + 53, Y + 18, 3, 8, T->Text);
  Fill = 30 * (INTN)mPercent / 100; if (Fill < 2) { Fill = 2; }
  if (mHave) { DrawFill (C, X + 18, Y + 16, Fill, 12, Col); }
  if (mPlugged) { DrawBolt (C, X + 64, Y + 10, 16, 24, 0x22C55E); }      // молния: кабель с питанием подключён
  DrawText (C, X + 66 + (mPlugged ? 22 : 0), Y + 9, Txt, T->Text, FALSE);
  return W;
}

/* ---- USB ---- */
BOOLEAN IsUsbHandle (IN EFI_HANDLE Handle)
{
  EFI_DEVICE_PATH_PROTOCOL *Dp = DevicePathFromHandle (Handle);
  UINTN n = 0;
  if (Dp == NULL) { return FALSE; }
  for (; !IsDevicePathEnd (Dp) && n < 64; Dp = NextDevicePathNode (Dp), n++) {
    if (DevicePathNodeLength (Dp) < 4) { return FALSE; }
    if (DevicePathType (Dp) == MESSAGING_DEVICE_PATH &&
        (DevicePathSubType (Dp) == MSG_USB_DP || DevicePathSubType (Dp) == MSG_USB_WWID_DP || DevicePathSubType (Dp) == MSG_USB_CLASS_DP)) {
      return TRUE;
    }
  }
  return FALSE;
}

#define USB_MAX 4
STATIC EFI_HANDLE mUsb[USB_MAX];
STATIC UINTN      mUsbCount = 0;
STATIC BOOLEAN    mSlowPoll = FALSE;      // опрос портов тормозит меню: больше не опрашиваем сами

EFI_HANDLE UsbBootHandle (IN UINTN Index) { return (Index < mUsbCount) ? mUsb[Index] : NULL; }

/* Обновить карточки «USB: метка». TRUE, если список изменился. */
BOOLEAN UsbRefreshEntries (IN OUT MENU_CONFIG *Cfg)
{
  EFI_HANDLE *H = NULL, Found[USB_MAX];
  UINTN       N = 0, Cnt = 0, i, k;

  // Без этого новое устройство на уже работающем контроллере не всегда опрашивается
  if (!mSlowPoll && !EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &mUsb2HcGuid, NULL, &N, &H))) {
    UINT64 T0 = UptimeMs ();
    for (i = 0; i < N; i++) { gBS->ConnectController (H[i], NULL, NULL, TRUE); }
    FreePool (H);
    if (UptimeMs () - T0 > 1500) { mSlowPoll = TRUE; BootLog (L"usb: poll took %u ms, off\n", (UINT32)(UptimeMs () - T0)); }
  }
  H = NULL; N = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H))) {
    for (i = 0; i < N && Cnt < USB_MAX; i++) {
      EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
      EFI_FILE_PROTOCOL *Root = NULL, *F = NULL;
      if (!IsUsbHandle (H[i]) || EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
          EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
        continue;
      }
      if (!EFI_ERROR (Root->Open (Root, &F, USB_BOOT_PATH, EFI_FILE_MODE_READ, 0))) { F->Close (F); Found[Cnt++] = H[i]; }
      Root->Close (Root);
    }
    FreePool (H);
  }
  if (Cnt == mUsbCount && CompareMem (Found, mUsb, Cnt * sizeof (EFI_HANDLE)) == 0) { return FALSE; }

  for (i = k = 0; i < Cfg->Count; i++) {               // убрать прежние карточки
    if (Cfg->Entries[i].Action == ActionUsbBoot) { continue; }
    if (k != i) { CopyMem (&Cfg->Entries[k], &Cfg->Entries[i], sizeof (MENU_ENTRY)); }
    k++;
  }
  Cfg->Count = k;
  CopyMem (mUsb, Found, Cnt * sizeof (EFI_HANDLE)); mUsbCount = Cnt;

  for (i = 0; i < Cnt && Cfg->Count < MAX_ENTRIES; i++) {
    MENU_ENTRY *E = &Cfg->Entries[Cfg->Count++];
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL *Root = NULL;
    UINT8  Buf[256];
    UINTN  Sz = sizeof (Buf) - 2;
    CHAR16 *Label = L"";
    ZeroMem (E, sizeof (*E)); ZeroMem (Buf, sizeof (Buf));
    if (!EFI_ERROR (gBS->HandleProtocol (mUsb[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) && !EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      if (!EFI_ERROR (Root->GetInfo (Root, &mVolLabelGuid, &Sz, Buf))) { Label = (CHAR16 *)Buf; }
      Root->Close (Root);
    }
    if (Label[0] == L'\0') { Label = (Cfg->Lang == LangRu) ? L"накопитель" : L"drive"; }
    AsciiSPrint (E->Id, MAX_STR, "usb%u", (UINT32)i);
    UnicodeSPrint (E->Title, sizeof (E->Title), L"USB: %s", Label);
    StrCpyS (E->Subtitle, MAX_STR, (Cfg->Lang == LangRu) ? L"Загрузить с флешки" : L"Boot from USB drive");
    StrCpyS (E->Arg, MAX_PATH_LEN, USB_BOOT_PATH);
    E->IconKind = IconUsb; E->Action = ActionUsbBoot;
  }
  return TRUE;
}

/* Поднять USB в режиме хоста и дать питание разъёму. Только по просьбе человека. Раскладка протоколов -- та же, что
   в DoChainload. При внешнем питании (хаб с зарядкой) своё 5 В не включаем. */
/* Каждый шаг сразу на ESP: если дальше зависнет, в uefi.log останется, где именно */
#define STEP(...)  do { BootLog (__VA_ARGS__); BootLogSave (); } while (0)

/* Разъём: подключено ли, роль питания (1 приёмник, 2 источник), данных (1 устройство, 2 хост), сторона штекера */
STATIC VOID PortDiag (USB_PWR *Pwr, CONST CHAR16 *Where)
{
  UINT32  T[16];
  BOOLEAN V = FALSE;
  EFI_STATUS St;
  if (Pwr == NULL || Pwr->GetTypeC == NULL || Pwr->GetVbusDetect == NULL) { return; }
  ZeroMem (T, sizeof (T));
  Pwr->GetVbusDetect (0, &V);
  St = Pwr->GetTypeC (0, T);
  STEP (L"usb: port %s vbus=%u typec %r conn=%u power=%u data=%u snk=%u src=%u cc=%u\n", Where, V ? 1 : 0, St, T[0] & 0xFF, T[1], T[2], T[3], T[4], T[5]);
}

/* Контроллер USB в режим хоста */
STATIC VOID UsbCoreHost (VOID)
{
  EFI_GUID InitGuid = { 0x2DA15AC7, 0x4909, 0x4C4C, { 0xB8, 0xC3, 0xA7, 0x42, 0x19, 0x5E, 0xA4, 0x6E } };
  struct { UINT64 Revision; VOID *QueryCoreCount, *QueryCoreInfo; EFI_STATUS (EFIAPI *StartController) (VOID *, UINT32, UINT32); } *Init = NULL;
  EFI_HANDLE *H = NULL;
  UINTN       N = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &mUsb2HcGuid, NULL, &N, &H)) && N != 0) { FreePool (H); STEP (L"usb: %u host(s) already\n", (UINT32)N); return; }
  if (!EFI_ERROR (gBS->LocateProtocol (&InitGuid, NULL, (VOID **)&Init)) && Init != NULL && Init->StartController != NULL) {
    EFI_STATUS St;
    STEP (L"usb: StartController...\n");
    St = Init->StartController (Init, 0, 0x01);
    STEP (L"usb: StartController %r\n", St);
  }
}

/* Питание разъёма. SetVbusEn этой прошивки пустой (EnableOtg в PmicDxe сразу возвращает "успех"): 5 В даёт только ADSP.
   FALSE -- на разъёме ничего нет, искать нечего. */
BOOLEAN UsbPortPower (VOID)
{
  USB_PWR *Pwr = NULL;
  UINT32   T[16];
  UINT64   T0;
  BOOLEAN  V = FALSE;
  EFI_STATUS St = EFI_NOT_READY;

  if (EFI_ERROR (gBS->LocateProtocol (&mUsbPwrGuid, NULL, (VOID **)&Pwr)) || Pwr == NULL || Pwr->GetVbusDetect == NULL || Pwr->GetTypeC == NULL) { return TRUE; }
  PortDiag (Pwr, L"before");
  Pwr->GetVbusDetect (0, &V);
  if (V) { return TRUE; }
  UsbCoreHost ();
  if (!AdspIsUp ()) {
    T0 = UptimeMs ();
    V = AdspStart ();
    STEP (L"usb: adsp start %u, %u ms\n", V ? 1 : 0, (UINT32)(UptimeMs () - T0));
    if (!V) { return TRUE; }
  }
  ZeroMem (T, sizeof (T));
  for (V = FALSE, T0 = UptimeMs (); !V && (T[0] & 0xFF) == 0 && UptimeMs () - T0 < 2500;) {
    gBS->Stall (100000);
    if (EFI_ERROR (Pwr->GetVbusDetect (0, &V))) { V = FALSE; }
    St = Pwr->GetTypeC (0, T);
  }
  STEP (L"usb: vbus %u conn %u after %u ms\n", V ? 1 : 0, T[0] & 0xFF, (UINT32)(UptimeMs () - T0));
  PortDiag (Pwr, L"adsp");
  return (BOOLEAN)(V || EFI_ERROR (St) || (T[0] & 0xFF) != 0);
}

EFI_STATUS UsbHostStart (VOID)
{
  USB_PWR *Pwr = NULL;
  EFI_HANDLE *H = NULL;
  UINTN       N = 0, i;
  BOOLEAN     Ext = FALSE;

  mSlowPoll = FALSE;

  if (EFI_ERROR (gBS->LocateProtocol (&mUsbPwrGuid, NULL, (VOID **)&Pwr))) { Pwr = NULL; }
  if (Pwr != NULL && Pwr->GetVbusDetect != NULL) { Pwr->GetVbusDetect (0, &Ext); }
  STEP (L"usb: start ext=%u adsp=%u\n", Ext ? 1 : 0, AdspIsUp () ? 1 : 0);
  UsbCoreHost ();
  if (!Ext && Pwr != NULL && Pwr->SetVbusEn != NULL) { Pwr->SetVbusEn (0, TRUE); mHostVbus = TRUE; }
  STEP (L"usb: vbus done\n");
  gBS->Stall (300000);
  H = NULL; N = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (AllHandles, NULL, NULL, &N, &H))) { return EFI_NOT_FOUND; }
  for (i = 0; i < N; i++) {                             // только USB: контроллеры и то, что за ними
    VOID *P = NULL;
    if (!EFI_ERROR (gBS->HandleProtocol (H[i], &mUsb2HcGuid, &P)) || IsUsbHandle (H[i])) {
      UINT64 T0 = UptimeMs ();
      STEP (L"usb: connect %u\n", (UINT32)i);
      gBS->ConnectController (H[i], NULL, NULL, TRUE);
      STEP (L"usb: connect %u done, %u ms\n", (UINT32)i, (UINT32)(UptimeMs () - T0));
    }
  }
  FreePool (H);
  H = NULL; N = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &mUsb2HcGuid, NULL, &N, &H)) || N == 0) { return EFI_NOT_READY; }
  STEP (L"usb: ready, %u host(s)\n", (UINT32)N);
  FreePool (H);
  return EFI_SUCCESS;
}

/* Порты xHCI: бит 0 -- устройство подключено, бит 1 -- порт включён, биты 10..13 -- скорость */
#define XHCI_BASE  0x0A600000ULL
STATIC UINT32 PortSc (UINT32 Port)
{
  UINT32 Cap = MmioRead32 ((UINTN)XHCI_BASE) & 0xFF;
  return MmioRead32 ((UINTN)XHCI_BASE + Cap + 0x400 + Port * 0x10);
}

/* Разъём флешку видит, а на шине её нет: контроллер заново. FALSE -- перезапускать незачем. */
BOOLEAN UsbHostRestart (VOID)
{
  USB_PWR *Pwr = NULL;
  EFI_HANDLE *H = NULL;
  UINTN   N = 0, i, Dev = 0;
  UINT32  T[16];
  UINT64  T0;
  if (EFI_ERROR (gBS->LocateProtocol (&mUsbPwrGuid, NULL, (VOID **)&Pwr)) || Pwr == NULL || Pwr->GetTypeC == NULL) { return FALSE; }
  ZeroMem (T, sizeof (T));
  if (EFI_ERROR (Pwr->GetTypeC (0, T)) || (T[0] & 0xFF) == 0) { STEP (L"usb: port empty\n"); return FALSE; }
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiUsbIoProtocolGuid, NULL, &N, &H))) { Dev = N; FreePool (H); }
  STEP (L"usb: portsc %08x %08x, %u usb device(s), power=%u\n", PortSc (0), PortSc (1), (UINT32)Dev, T[1]);
  if (Dev != 0) { return FALSE; }                       // устройство есть, просто с него не загрузиться
  H = NULL; N = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &mUsb2HcGuid, NULL, &N, &H)) || N == 0) { return FALSE; }
  for (i = 0; i < N; i++) {
    EFI_STATUS St;
    T0 = UptimeMs ();
    STEP (L"usb: restart host...\n");
    St = gBS->DisconnectController (H[i], NULL, NULL);
    STEP (L"usb: disconnect %r\n", St);
    gBS->Stall (100000);
    St = gBS->ConnectController (H[i], NULL, NULL, TRUE);
    STEP (L"usb: reconnect %r, %u ms, portsc %08x %08x\n", St, (UINT32)(UptimeMs () - T0), PortSc (0), PortSc (1));
  }
  FreePool (H);
  return TRUE;
}
