/** @file
  Нативный драйвер тачскрина Goodix GT9916 (Berlin D) для Nubia Z60 Ultra (cerro).
  Использует штатные UEFI-протоколы Qualcomm DALTLMM и PmicVreg:
    - AVDD (3.0V): TLMM GPIO 28 (OUTPUT HIGH)
    - VDDIO (1.8V): PMIC B LDO12 (EFI_PM_LDO_12)
    - RESET: TLMM GPIO 161 (ACTIVE LOW)
    - IRQ:   TLMM GPIO 162 (strap при ресете, затем INPUT PULL_UP)
    - SPI4 (bit-bang Mode 0): MISO=GPIO48, MOSI=GPIO49, CLK=GPIO50, CS=GPIO51
**/
#include "BootMenu.h"
#include <Protocol/EFITlmm.h>
#include <Protocol/EFIPmicVreg.h>

#define TS_GPIO_AVDD   28
// Микросхема PMIC, на которой живёт L12 (в дереве устройства -- L12B).
// Номер подтверждён чтением: только у неё LDO 12 отвечает и показывает 1.8 В.
#define TS_VDDIO_PMIC  1
#define TS_GPIO_MISO   48
#define TS_GPIO_MOSI   49
#define TS_GPIO_CLK    50
#define TS_GPIO_CS     51
#define TS_GPIO_RESET  161
#define TS_GPIO_IRQ    162

#define GOODIX_SPI_WRITE_FLAG     0xF0
#define GOODIX_SPI_READ_FLAG      0xF1
#define GOODIX_BOOTOPTION_ADDR    0x10000
#define GOODIX_IC_INFO_ADDR_D     0x10070
#define GOODIX_DEV_CONFIRM_VAL    0xAA

#define GOODIX_MAX_X              17856
#define GOODIX_MAX_Y              39680

// ---- Минимальные официальные определения CmdDb + RPMh из BOOT.MXF.2.1 (SM8650 lanai) ----
STATIC EFI_GUID mCmdDbProtocolGuid = {
  0x1C34F691, 0xD33D, 0x4E14, { 0xB8, 0xF8, 0x32, 0xC6, 0xC0, 0x29, 0xE9, 0x5B }
};
STATIC EFI_GUID mRpmhProtocolGuid = {
  0xE1D0B573, 0xF29F, 0x495D, { 0x93, 0x52, 0xCA, 0x0D, 0xD4, 0x2A, 0x0A, 0x74 }
};

typedef struct _LOCAL_CMD_DB_PROTOCOL LOCAL_CMD_DB_PROTOCOL;
typedef EFI_STATUS (EFIAPI *LOCAL_CMD_DB_QUERY_ADDR) (
  IN  LOCAL_CMD_DB_PROTOCOL *This,
  IN  CONST CHAR8           *ResId,
  OUT UINT32                *Addr
  );
struct _LOCAL_CMD_DB_PROTOCOL {
  UINT64                  Revision;
  VOID                   *Query;
  LOCAL_CMD_DB_QUERY_ADDR QueryAddr;
};

typedef VOID *LOCAL_RPMH_HANDLE;
typedef EFI_STATUS (EFIAPI *LOCAL_RPMH_CREATE_HANDLE) (
  IN  UINT32             DrvId,
  IN  CONST CHAR8       *ClientName,
  OUT LOCAL_RPMH_HANDLE *ClientHandle
  );
typedef EFI_STATUS (EFIAPI *LOCAL_RPMH_DELETE_HANDLE) (
  IN  LOCAL_RPMH_HANDLE  ClientHandle
  );
typedef EFI_STATUS (EFIAPI *LOCAL_RPMH_ISSUE_COMMAND) (
  IN  LOCAL_RPMH_HANDLE  ClientHandle,
  IN  UINT32             Set,
  IN  BOOLEAN            Completion,
  IN  UINT32             Address,
  IN  UINT32             Data,
  OUT UINT32            *ReqId
  );
typedef EFI_STATUS (EFIAPI *LOCAL_RPMH_BARRIER_SINGLE) (
  IN  LOCAL_RPMH_HANDLE  ClientHandle,
  IN  UINT32             ReqId
  );
typedef struct {
  UINT64                    Revision;
  VOID                     *RpmhInit;
  VOID                     *IsDrvIdValid;
  VOID                     *TcsNumCmds;
  VOID                     *CreateHandleInternal;
  VOID                     *CreateHandleExplicit;
  LOCAL_RPMH_CREATE_HANDLE  CreateHandle;
  VOID                     *InvalidateExplicitCmds;
  VOID                     *RegisterCallback;
  LOCAL_RPMH_DELETE_HANDLE  DeleteHandle;
  VOID                     *FindResourceCommand;
  VOID                     *ChurnAll;
  VOID                     *ChurnSingle;
  VOID                     *FinishAmc;
  VOID                     *FinishSleepWakeAmc;
  VOID                     *IssueCommandSet;
  VOID                     *InvalidateSleepCommand;
  VOID                     *InvalidateWakeCommand;
  VOID                     *IssueReadCommand;
  LOCAL_RPMH_ISSUE_COMMAND  IssueCommand;
  VOID                     *EnterSleep;
  VOID                     *ExitSleep;
  VOID                     *DeInit;
  VOID                     *BarrierAll;
  LOCAL_RPMH_BARRIER_SINGLE BarrierSingle;
} LOCAL_RPMH_PROTOCOL;

#define RPMH_DRV_HLOS      2
#define RPMH_SET_ACTIVE    0
#define VRM_REG_VOLTAGE    0x0
#define VRM_REG_ENABLE     0x4
#define VRM_REG_MODE       0x8
#define VRM_MODE_HPM       7

STATIC CHAR16 mRpmhDiag[64] = L"";

STATIC VOID GoodixEnableL12bViaRpmh (VOID)
{
  LOCAL_CMD_DB_PROTOCOL *CmdDb = NULL;
  LOCAL_RPMH_PROTOCOL   *Rpmh  = NULL;
  LOCAL_RPMH_HANDLE      Client = NULL;
  UINT32                 Addr = 0, ReqId = 0;
  EFI_STATUS             St;

  St = gBS->LocateProtocol (&mCmdDbProtocolGuid, NULL, (VOID **)&CmdDb);
  if (EFI_ERROR (St) || CmdDb == NULL || CmdDb->QueryAddr == NULL) {
    UnicodeSPrint (mRpmhDiag, sizeof (mRpmhDiag), L"no CmdDb");
    return;
  }

  St = CmdDb->QueryAddr (CmdDb, "ldob12", &Addr);
  if (EFI_ERROR (St) || Addr == 0) {
    UnicodeSPrint (mRpmhDiag, sizeof (mRpmhDiag), L"no ldob12");
    return;
  }

  St = gBS->LocateProtocol (&mRpmhProtocolGuid, NULL, (VOID **)&Rpmh);
  if (EFI_ERROR (St) || Rpmh == NULL || Rpmh->CreateHandle == NULL || Rpmh->IssueCommand == NULL) {
    UnicodeSPrint (mRpmhDiag, sizeof (mRpmhDiag), L"no Rpmh");
    return;
  }

  St = Rpmh->CreateHandle (RPMH_DRV_HLOS, "ts_l12b", &Client);
  if (EFI_ERROR (St) || Client == NULL) {
    UnicodeSPrint (mRpmhDiag, sizeof (mRpmhDiag), L"rpmh hdl err");
    return;
  }

  // Штатные VRM-запросы через RPMh (без прямого SPMI -> без XPU fault):
  // 1800 mV, режим HPM (7), Enable (1)
  if (!EFI_ERROR (Rpmh->IssueCommand (Client, RPMH_SET_ACTIVE, TRUE, Addr + VRM_REG_VOLTAGE, 1800, &ReqId)) && ReqId != 0) {
    Rpmh->BarrierSingle (Client, ReqId);
  }
  if (!EFI_ERROR (Rpmh->IssueCommand (Client, RPMH_SET_ACTIVE, TRUE, Addr + VRM_REG_MODE, VRM_MODE_HPM, &ReqId)) && ReqId != 0) {
    Rpmh->BarrierSingle (Client, ReqId);
  }
  St = Rpmh->IssueCommand (Client, RPMH_SET_ACTIVE, TRUE, Addr + VRM_REG_ENABLE, 1, &ReqId);
  if (!EFI_ERROR (St) && ReqId != 0) {
    Rpmh->BarrierSingle (Client, ReqId);
  }

  if (Rpmh->DeleteHandle != NULL) {
    Rpmh->DeleteHandle (Client);
  }

  UnicodeSPrint (mRpmhDiag, sizeof (mRpmhDiag), L"rpmh 0x%X:%a", Addr, EFI_ERROR (St) ? "err" : "ok");
  gBS->Stall (10000);
}

STATIC EFI_QCOM_TLMM_PROTOCOL *mTlmm          = NULL;
STATIC BOOLEAN                 mGoodixReady   = FALSE;
STATIC BOOLEAN                 mGoodixDown    = FALSE;
STATIC UINTN                   mNoEventTicks  = 0;
STATIC UINT32                  mTouchDataAddr = 0;
STATIC CHAR16                  mTouchDiag[96] = L"Not initialized";
STATIC CHAR16                  mRailDiag[96]  = L"L12: not read";
STATIC CHAR16                  mPinDiag[96]   = L"pins: not tested";

STATIC UINT32 mCfgAvdd, mCfgMiso, mCfgMosi, mCfgClk, mCfgCs, mCfgReset, mCfgIrqOut, mCfgIrqIn;

STATIC VOID SpiTransfer (IN CONST UINT8 *Tx, OUT UINT8 *Rx, IN UINTN Len)
{
  UINTN  i;
  INTN   bit;
  UINT32 val;

  mTlmm->GpioOut (mCfgClk, GPIO_LOW_VALUE);
  mTlmm->GpioOut (mCfgCs, GPIO_LOW_VALUE);
  gBS->Stall (1);

  for (i = 0; i < Len; i++) {
    UINT8 outb = (Tx != NULL) ? Tx[i] : 0xFF;
    UINT8 inb  = 0;
    for (bit = 7; bit >= 0; bit--) {
      mTlmm->GpioOut (mCfgMosi, ((outb >> bit) & 1) ? GPIO_HIGH_VALUE : GPIO_LOW_VALUE);
      mTlmm->GpioOut (mCfgClk, GPIO_HIGH_VALUE);
      val = 0;
      mTlmm->GpioIn (mCfgMiso, &val);
      if (val != 0) {
        inb |= (UINT8)(1U << bit);
      }
      mTlmm->GpioOut (mCfgClk, GPIO_LOW_VALUE);
    }
    if (Rx != NULL) {
      Rx[i] = inb;
    }
  }

  gBS->Stall (1);
  mTlmm->GpioOut (mCfgCs, GPIO_HIGH_VALUE);
  gBS->Stall (2);
}

STATIC VOID GoodixRead (IN UINT32 Addr, OUT UINT8 *Buf, IN UINTN Len)
{
  UINT8 StackTx[128];
  UINT8 StackRx[128];
  UINT8 *Tx = StackTx;
  UINT8 *Rx = StackRx;
  UINTN Total = 1 + 4 + 3 + Len; // 0xF1 + BE32 addr + 3 dummy (Berlin D) + data

  if (Total > sizeof (StackTx)) {
    Tx = AllocateZeroPool (Total);
    Rx = AllocateZeroPool (Total);
    if (Tx == NULL || Rx == NULL) {
      if (Tx != NULL) { FreePool (Tx); }
      if (Rx != NULL) { FreePool (Rx); }
      return;
    }
  }

  Tx[0] = GOODIX_SPI_READ_FLAG;
  Tx[1] = (UINT8)((Addr >> 24) & 0xFF);
  Tx[2] = (UINT8)((Addr >> 16) & 0xFF);
  Tx[3] = (UINT8)((Addr >> 8)  & 0xFF);
  Tx[4] = (UINT8)(Addr & 0xFF);
  Tx[5] = 0xFF;
  Tx[6] = 0xFF;
  Tx[7] = 0xFF;
  SetMem (Tx + 8, Len, 0xFF);

  SpiTransfer (Tx, Rx, Total);
  CopyMem (Buf, Rx + 8, Len);

  if (Tx != StackTx) {
    FreePool (Tx);
    FreePool (Rx);
  }
}

STATIC VOID GoodixWrite (IN UINT32 Addr, IN CONST UINT8 *Buf, IN UINTN Len)
{
  UINT8 StackTx[64];
  UINT8 *Tx = StackTx;
  UINTN Total = 1 + 4 + Len; // 0xF0 + BE32 addr + data

  if (Total > sizeof (StackTx)) {
    Tx = AllocateZeroPool (Total);
    if (Tx == NULL) { return; }
  }

  Tx[0] = GOODIX_SPI_WRITE_FLAG;
  Tx[1] = (UINT8)((Addr >> 24) & 0xFF);
  Tx[2] = (UINT8)((Addr >> 16) & 0xFF);
  Tx[3] = (UINT8)((Addr >> 8)  & 0xFF);
  Tx[4] = (UINT8)(Addr & 0xFF);
  CopyMem (Tx + 5, Buf, Len);

  SpiTransfer (Tx, NULL, Total);

  if (Tx != StackTx) {
    FreePool (Tx);
  }
}

STATIC BOOLEAN GoodixChecksumValid (IN CONST UINT8 *Data, IN UINTN Len)
{
  UINT32 Sum = 0;
  UINTN  i;
  UINT16 Expected;

  if (Len < 2) { return FALSE; }
  for (i = 0; i < Len - 2; i++) {
    Sum += Data[i];
  }
  Expected = (UINT16)Data[Len - 2] | ((UINT16)Data[Len - 1] << 8);
  return (BOOLEAN)((Sum & 0xFFFF) == Expected);
}

STATIC BOOLEAN GoodixDevConfirm (OUT UINT8 *FirstRx)
{
  UINT8 Tx[8], Rx[8];
  UINTN Retry, i;

  SetMem (Tx, sizeof (Tx), GOODIX_DEV_CONFIRM_VAL);
  for (Retry = 0; Retry < 3; Retry++) {
    GoodixWrite (GOODIX_BOOTOPTION_ADDR, Tx, sizeof (Tx));
    ZeroMem (Rx, sizeof (Rx));
    GoodixRead (GOODIX_BOOTOPTION_ADDR, Rx, sizeof (Rx));
    if (FirstRx != NULL) { *FirstRx = Rx[0]; }

    for (i = 0; i < sizeof (Tx); i++) {
      if (Rx[i] != GOODIX_DEV_CONFIRM_VAL) { break; }
    }
    if (i == sizeof (Tx)) {
      return TRUE;
    }
    gBS->Stall (5000);
  }
  return FALSE;
}

STATIC BOOLEAN GoodixResetConfirm (IN BOOLEAN DriveIrq, IN UINT32 IrqVal, OUT UINT8 *FirstRx)
{
  if (DriveIrq) {
    mTlmm->ConfigGpio (mCfgIrqOut, TLMM_GPIO_ENABLE);
    mTlmm->GpioOut (mCfgIrqOut, IrqVal);
    gBS->Stall (150);
  } else {
    mTlmm->ConfigGpio (mCfgIrqIn, TLMM_GPIO_ENABLE);
  }

  mTlmm->GpioOut (mCfgReset, GPIO_LOW_VALUE);
  gBS->Stall (15000);
  mTlmm->GpioOut (mCfgReset, GPIO_HIGH_VALUE);
  gBS->Stall (100000);

  return GoodixDevConfirm (FirstRx);
}

STATIC BOOLEAN GoodixLoadIcInfo (VOID)
{
  UINT8  LenRaw[2];
  UINT16 Length;
  UINT8 *Data;
  UINTN  Off;
  UINTN  p;

  GoodixRead (GOODIX_IC_INFO_ADDR_D, LenRaw, 2);
  Length = (UINT16)LenRaw[0] | ((UINT16)LenRaw[1] << 8);
  if (Length < 80 || Length >= 1024) {
    return FALSE;
  }

  Data = AllocateZeroPool (Length);
  if (Data == NULL) { return FALSE; }

  GoodixRead (GOODIX_IC_INFO_ADDR_D, Data, Length);
  if (!GoodixChecksumValid (Data, Length)) {
    FreePool (Data);
    return FALSE;
  }

  // Смещения точно как в goodix_berlin_parse_ic_info:
  // 2 (length) + 16 (version) + 10 (feature) + 4 (drv/sen/btn/force) = 32
  Off = 2 + 16 + 10 + 4;
  for (p = 0; p < 5; p++) {
    if (Off >= Length) { FreePool (Data); return FALSE; }
    UINT8 n = Data[Off++];
    Off += (UINTN)n * 2;
  }

  // В структуре goodix_berlin_ic_info_misc поле touch_data_addr лежит по смещению +44 байта:
  // cmd_addr(4)+cmd_max_len(2)+cmd_reply_addr(4)+cmd_reply_len(2)+fw_state_addr(4)+fw_state_len(2)+
  // fw_buffer_addr(4)+fw_buffer_max_len(2)+frame_data_addr(4)+frame_data_head_len(2)+fw_attr_len(2)+
  // fw_log_len(2)+pack_max_num(1)+pack_compress_ver(1)+stylus(2)+mutual(2)+self(2)+noise(2) = 44
  if (Off + 48 <= Length) {
    UINTN a = Off + 44;
    mTouchDataAddr = (UINT32)Data[a] |
                     ((UINT32)Data[a + 1] << 8) |
                     ((UINT32)Data[a + 2] << 16) |
                     ((UINT32)Data[a + 3] << 24);
  }

  FreePool (Data);
  return (BOOLEAN)(mTouchDataAddr != 0);
}

VOID GoodixTouchInit (VOID)
{
  EFI_STATUS                   Status;
  EFI_QCOM_PMIC_VREG_PROTOCOL *PmicVreg = NULL;
  UINT8                        RxByte = 0xFF;
  BOOLEAN                      Ok;

  mGoodixReady   = FALSE;
  mGoodixDown    = FALSE;
  mTouchDataAddr = 0;

  Status = gBS->LocateProtocol (&gQcomTlmmProtocolGuid, NULL, (VOID **)&mTlmm);
  if (EFI_ERROR (Status) || mTlmm == NULL) {
    UnicodeSPrint (mTouchDiag, sizeof (mTouchDiag), L"No DALTLMM (%r)", Status);
    return;
  }

  // Конфигурируем GPIO (func 0)
  mCfgAvdd   = EFI_GPIO_CFG (TS_GPIO_AVDD,  0, GPIO_OUTPUT, GPIO_NO_PULL, GPIO_8MA);
  mCfgMiso   = EFI_GPIO_CFG (TS_GPIO_MISO,  0, GPIO_INPUT,  GPIO_PULL_UP, GPIO_8MA);
  mCfgMosi   = EFI_GPIO_CFG (TS_GPIO_MOSI,  0, GPIO_OUTPUT, GPIO_NO_PULL, GPIO_8MA);
  mCfgClk    = EFI_GPIO_CFG (TS_GPIO_CLK,   0, GPIO_OUTPUT, GPIO_NO_PULL, GPIO_8MA);
  mCfgCs     = EFI_GPIO_CFG (TS_GPIO_CS,    0, GPIO_OUTPUT, GPIO_NO_PULL, GPIO_8MA);
  mCfgReset  = EFI_GPIO_CFG (TS_GPIO_RESET, 0, GPIO_OUTPUT, GPIO_PULL_UP, GPIO_8MA);
  mCfgIrqOut = EFI_GPIO_CFG (TS_GPIO_IRQ,   0, GPIO_OUTPUT, GPIO_NO_PULL, GPIO_8MA);
  mCfgIrqIn  = EFI_GPIO_CFG (TS_GPIO_IRQ,   0, GPIO_INPUT,  GPIO_PULL_UP, GPIO_8MA);

  mTlmm->ConfigGpio (mCfgAvdd,  TLMM_GPIO_ENABLE);
  mTlmm->ConfigGpio (mCfgMiso,  TLMM_GPIO_ENABLE);
  mTlmm->ConfigGpio (mCfgMosi,  TLMM_GPIO_ENABLE);
  mTlmm->ConfigGpio (mCfgClk,   TLMM_GPIO_ENABLE);
  mTlmm->ConfigGpio (mCfgCs,    TLMM_GPIO_ENABLE);
  mTlmm->ConfigGpio (mCfgReset, TLMM_GPIO_ENABLE);

  mTlmm->GpioOut (mCfgCs,    GPIO_HIGH_VALUE);
  mTlmm->GpioOut (mCfgClk,   GPIO_LOW_VALUE);
  mTlmm->GpioOut (mCfgMosi,  GPIO_LOW_VALUE);
  mTlmm->GpioOut (mCfgReset, GPIO_LOW_VALUE);
  mTlmm->GpioOut (mCfgAvdd,  GPIO_LOW_VALUE);
  gBS->Stall (10000);

  //
  // VDDIO: линия L12 на микросхеме 1 настроена на 1.8 В, но ВЫКЛЮЧЕНА --
  // это показала проба (p1=1800mV/off/bad). В UEFI тачскрин никому не
  // нужен, поэтому её никто и не включал, а без входного питания
  // контроллер не может ответить ничем: MISO так и висит на подтяжке.
  //
  // Включаем ТОЛЬКО ключ и НЕ трогаем уровень. Запись уровня -- это та
  // самая VregSetLevel, после которой телефон выключался; перенастройка
  // напряжения на чужой линии валит всё, что с неё питается, а включение
  // уже настроенной и выключенной линии такого сделать не может.
  //
  //
  // ПРОБОВАЛИ -- НЕ РАБОТАЕТ, БОЛЬШЕ НЕ ПОВТОРЯТЬ.
  //
  // Включение этой линии ключом (VregControl (1, EFI_PM_LDO_12, TRUE))
  // роняет телефон в режим дампа так же, как до этого роняла запись
  // уровня. Значит LDO 12 микросхемы 1 в интерфейсе UEFI -- это НЕ та
  // линия, что в дереве устройства зовётся L12B: под этим номером живёт
  // что-то, без чего система мгновенно падает.
  //
  // Подбирать номера дальше нельзя: каждая ошибка стоит похода в fastboot
  // и перепрошивки. Путь через PmicVreg закрыт, пока нет достоверного
  // соответствия номеров -- например из таблиц штатного загрузчика.
  //
  // Включаем VDDIO (ldob12, 1.8 В) штатно через RPMh VRM (CmdDbDxe + RpmhDxe),
  // без прямой SPMI-записи через PmicVreg (которая вызывала XPU fault -> EDL).
  (VOID)PmicVreg;
  GoodixEnableL12bViaRpmh ();

  // Включаем AVDD (GPIO 28 HIGH = 3.0V)
  mTlmm->GpioOut (mCfgAvdd, GPIO_HIGH_VALUE);
  gBS->Stall (5000);

  // Ресет + подтверждение связи (сначала IRQ HIGH, затем LOW, затем float)
  Ok = GoodixResetConfirm (TRUE, GPIO_HIGH_VALUE, &RxByte);
  if (!Ok) {
    Ok = GoodixResetConfirm (TRUE, GPIO_LOW_VALUE, &RxByte);
  }
  if (!Ok) {
    Ok = GoodixResetConfirm (FALSE, GPIO_LOW_VALUE, &RxByte);
  }

  // Возвращаем IRQ в INPUT PULL_UP
  mTlmm->ConfigGpio (mCfgIrqIn, TLMM_GPIO_ENABLE);

  if (!Ok) {
    UnicodeSPrint (mTouchDiag, sizeof (mTouchDiag), L"GT9916 no reply (rx=0x%02X)", RxByte);
    return;
  }

  if (!GoodixLoadIcInfo ()) {
    // Типичный адрес touch_data_addr у Berlin D
    mTouchDataAddr = 0x10308;
    UnicodeSPrint (mTouchDiag, sizeof (mTouchDiag), L"GT9916 OK (fallback 0x%X)", mTouchDataAddr);
  } else {
    UnicodeSPrint (mTouchDiag, sizeof (mTouchDiag), L"GT9916 OK (0x%X)", mTouchDataAddr);
  }

  // Сбрасываем возможный старый флаг события
  {
    UINT8 Zero = 0;
    GoodixWrite (mTouchDataAddr, &Zero, 1);
  }
  mGoodixReady = TRUE;
}

/** Что показывают регуляторы по линии IOVDD, ТОЛЬКО чтение.

    Писать в PMIC наугад нельзя: первая версия пробы звала VregSetLevel с
    выдуманным номером микросхемы, и телефон выключался на месте. Здесь
    только VregGetLevel/VregGetStatus -- они ничего не меняют, зато сразу
    видно, на какой микросхеме живёт L12 и поднята ли она. По дереву
    устройства линия зовётся L12B, то есть LDO 12 микросхемы B, а какой
    это номер в интерфейсе UEFI -- как раз и выясняем. */
VOID GoodixProbeRails (VOID)
{
  EFI_QCOM_PMIC_VREG_PROTOCOL *Vreg = NULL;
  UINT32                       Idx;
  CHAR16                       Part[32];

  if (EFI_ERROR (gBS->LocateProtocol (&gQcomPmicVregProtocolGuid, NULL, (VOID **)&Vreg)) || Vreg == NULL) {
    UnicodeSPrint (mRailDiag, sizeof (mRailDiag), L"PmicVreg protocol absent");
    return;
  }

  UnicodeSPrint (mRailDiag, sizeof (mRailDiag), L"L12:");
  for (Idx = 0; Idx < 4; Idx++) {
    UINT32                  Uv = 0;
    EFI_PM_VREG_STATUS_TYPE St;
    EFI_STATUS              S1, S2;

    ZeroMem (&St, sizeof (St));
    S1 = Vreg->VregGetLevel (Idx, EFI_PM_LDO_12, &Uv);
    S2 = Vreg->VregGetStatus (Idx, EFI_PM_LDO_12, &St);
    if (EFI_ERROR (S1) && EFI_ERROR (S2)) {
      UnicodeSPrint (Part, sizeof (Part), L" p%u=-", Idx);
    } else {
      // Уровень мало что значит сам по себе: линия может быть настроена на
      // 1.8 В и при этом выключена. Поэтому рядом -- состояние ключа
      // (SwEnable) и признак исправности (VregOk).
      UnicodeSPrint (Part, sizeof (Part), L" p%u=%umV/%s/%s", Idx, Uv / 1000,
                     EFI_ERROR (S2) ? L"?" : (St.SwEnable == EFI_PM_ON ? L"on" : L"off"),
                     EFI_ERROR (S2) ? L"?" : (St.VregOk ? L"ok" : L"bad"));
    }
    StrCatS (mRailDiag, sizeof (mRailDiag) / sizeof (CHAR16), Part);
  }
  if (mRpmhDiag[0] != L'\0') {
    StrCatS (mRailDiag, sizeof (mRailDiag) / sizeof (CHAR16), L" [");
    StrCatS (mRailDiag, sizeof (mRailDiag) / sizeof (CHAR16), mRpmhDiag);
    StrCatS (mRailDiag, sizeof (mRailDiag) / sizeof (CHAR16), L"]");
  }
}

CONST CHAR16 *GoodixRailDiag (VOID)
{
  return mRailDiag;
}

/** Проверка самих ножек: слушается ли TLMM вообще.

    Контроллер молчит, а линия MISO читается как 0xFF -- то есть просто
    висит на подтяжке. Прежде чем винить сам Goodix, надо убедиться, что
    наши GpioOut вообще доходят до железа: ножки 48..51 в дереве отданы
    контроллеру qup1_se4, и если переназначение на обычный GPIO не
    сработало, мы всё это время дёргали воздух.

    Каждую ножку выводим в 1 и в 0 и тут же читаем её же вход. Ответ
    вида "clk=10" значит, что железо слушается (прочли то, что подали),
    а "clk=11" или "clk=00" -- что вывод не наш. */
VOID GoodixSelfTestPins (VOID)
{
  struct { CONST CHAR16 *Name; UINT32 Gpio; } Pins[] = {
    { L"clk",  TS_GPIO_CLK  },
    { L"mosi", TS_GPIO_MOSI },
    { L"cs",   TS_GPIO_CS   },
    { L"rst",  TS_GPIO_RESET},
    // Ключ питания AVDD 3.0 В: если он не наш, контроллер попросту обесточен
    { L"avdd", TS_GPIO_AVDD },
    // Вход MISO: проверяем, что читается не только подтяжка
    { L"miso", TS_GPIO_MISO }
  };
  UINTN  i;
  CHAR16 Part[32];

  if (mTlmm == NULL &&
      (EFI_ERROR (gBS->LocateProtocol (&gQcomTlmmProtocolGuid, NULL, (VOID **)&mTlmm)) || mTlmm == NULL))
  {
    UnicodeSPrint (mPinDiag, sizeof (mPinDiag), L"TLMM protocol absent");
    return;
  }

  UnicodeSPrint (mPinDiag, sizeof (mPinDiag), L"pins:");
  for (i = 0; i < sizeof (Pins) / sizeof (Pins[0]); i++) {
    UINT32 CfgOut = EFI_GPIO_CFG (Pins[i].Gpio, 0, GPIO_OUTPUT, GPIO_NO_PULL, GPIO_8MA);
    UINT32 CfgIn  = EFI_GPIO_CFG (Pins[i].Gpio, 0, GPIO_INPUT,  GPIO_NO_PULL, GPIO_8MA);
    UINT32 Hi = 2, Lo = 2;

    mTlmm->ConfigGpio (CfgOut, TLMM_GPIO_ENABLE);
    mTlmm->GpioOut (CfgOut, GPIO_HIGH_VALUE);
    gBS->Stall (200);
    mTlmm->ConfigGpio (CfgIn, TLMM_GPIO_ENABLE);
    mTlmm->GpioIn (CfgIn, &Hi);

    mTlmm->ConfigGpio (CfgOut, TLMM_GPIO_ENABLE);
    mTlmm->GpioOut (CfgOut, GPIO_LOW_VALUE);
    gBS->Stall (200);
    mTlmm->ConfigGpio (CfgIn, TLMM_GPIO_ENABLE);
    mTlmm->GpioIn (CfgIn, &Lo);

    UnicodeSPrint (Part, sizeof (Part), L" %s=%u%u", Pins[i].Name, Hi & 1, Lo & 1);
    StrCatS (mPinDiag, sizeof (mPinDiag) / sizeof (CHAR16), Part);
  }

  // Возвращаем линии в рабочее состояние: MISO -- вход с подтяжкой,
  // питание AVDD снова подано, иначе проба ниже будет читать обесточенный
  // контроллер.
  mTlmm->ConfigGpio (EFI_GPIO_CFG (TS_GPIO_MISO, 0, GPIO_INPUT, GPIO_PULL_UP, GPIO_8MA), TLMM_GPIO_ENABLE);
  mTlmm->ConfigGpio (EFI_GPIO_CFG (TS_GPIO_AVDD, 0, GPIO_OUTPUT, GPIO_NO_PULL, GPIO_8MA), TLMM_GPIO_ENABLE);
  mTlmm->GpioOut (EFI_GPIO_CFG (TS_GPIO_AVDD, 0, GPIO_OUTPUT, GPIO_NO_PULL, GPIO_8MA), GPIO_HIGH_VALUE);
}

CONST CHAR16 *GoodixPinDiag (VOID)
{
  return mPinDiag;
}

BOOLEAN GoodixTouchReady (VOID)
{
  return mGoodixReady;
}

CONST CHAR16 *GoodixTouchDiag (VOID)
{
  return mTouchDiag;
}

BOOLEAN GoodixTouchPoll (IN CANVAS *C, OUT INTN *Tx, OUT INTN *Ty)
{
  UINT8  Ev[26];
  UINT8  Zero = 0;
  UINT8  StatusByte;
  UINT8  TouchNum;
  UINT16 RawX, RawY;
  INTN   Px, Py;

  if (!mGoodixReady || mTlmm == NULL || mTouchDataAddr == 0 || C == NULL) {
    return FALSE;
  }

  GoodixRead (mTouchDataAddr, Ev, sizeof (Ev));
  StatusByte = Ev[0];
  if (StatusByte == 0) {
    if (mGoodixDown) {
      mNoEventTicks++;
      if (mNoEventTicks >= 4) {
        mGoodixDown   = FALSE;
        mNoEventTicks = 0;
      }
    }
    return FALSE;
  }

  // Сразу сбрасываем статус в контроллере
  GoodixWrite (mTouchDataAddr, &Zero, 1);
  mNoEventTicks = 0;

  // Проверяем чексумму 8-байтного заголовка
  if (!GoodixChecksumValid (Ev, 8)) {
    return FALSE;
  }

  if ((StatusByte & 0x80) == 0) {
    return FALSE;
  }

  TouchNum = Ev[2] & 0x0F;
  if (TouchNum == 0 || TouchNum > 10) {
    mGoodixDown = FALSE;
    return FALSE;
  }

  // Первый палец лежит с байта 8: [status, reserved, x_lo, x_hi, y_lo, y_hi, w_lo, w_hi]
  RawX = (UINT16)Ev[10] | ((UINT16)Ev[11] << 8);
  RawY = (UINT16)Ev[12] | ((UINT16)Ev[13] << 8);

  Px = (INTN)(((UINT64)RawX * (UINT64)C->W) / GOODIX_MAX_X);
  Py = (INTN)(((UINT64)RawY * (UINT64)C->H) / GOODIX_MAX_Y);
  if (Px < 0) { Px = 0; }
  if (Px >= (INTN)C->W) { Px = (INTN)C->W - 1; }
  if (Py < 0) { Py = 0; }
  if (Py >= (INTN)C->H) { Py = (INTN)C->H - 1; }

  if (!mGoodixDown) {
    mGoodixDown = TRUE;
    *Tx = Px;
    *Ty = Py;
    return TRUE;
  }

  return FALSE;
}
