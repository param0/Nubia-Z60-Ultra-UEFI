/** @file
  Заглушка протокола тактирования Qualcomm для cerro.

  Настоящий драйвер — двоичный ClockDxe из стоковой прошивки — на нашем
  порту зависает намертво: без вывода, без исключения, в вечном ожидании.
  Выключить его нельзя: gEfiClockProtocolGuid спрашивают UFSDxe, RpmhDxe,
  I2C, DDRInfoDxe, CPRDxe, UsbConfigDxe и другие, а UFSDxe при отсутствии
  протокола падает ассертом UfsCoreBspLib.c +166.

  Ставка в том, что тактирование уже настроено XBL: аппарат загрузился с
  UFS, значит и контроллер, и шины уже работают. Нам нужно не управлять
  частотами, а не мешать — поэтому все действия отвечают успехом, запросы
  состояния говорят «включено», а запрос частоты возвращает частоту
  опорного генератора, чтобы никто не поделил на ноль.

  Имена превращаются в идентификаторы по таблице: одно и то же имя даёт
  один и тот же номер, и он никогда не ноль — ноль драйверы принимают за
  недействительный.
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#include <Protocol/EFIClock.h>

#define CLOCK_STUB_XO_HZ      19200000
#define CLOCK_STUB_MAX_NAMES  128
#define CLOCK_STUB_NAME_LEN   64

STATIC CHAR8  mNames[CLOCK_STUB_MAX_NAMES][CLOCK_STUB_NAME_LEN];
STATIC UINTN  mNameCount = 0;

/* Один номер на имя, начиная с единицы. */
STATIC
EFI_STATUS
NameToId (
  IN  CONST CHAR8  *Name,
  OUT UINTN        *Id
  )
{
  UINTN  Index;

  if ((Name == NULL) || (Id == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  for (Index = 0; Index < mNameCount; Index++) {
    if (AsciiStrCmp (mNames[Index], Name) == 0) {
      *Id = Index + 1;
      return EFI_SUCCESS;
    }
  }

  if (mNameCount >= CLOCK_STUB_MAX_NAMES) {
    *Id = CLOCK_STUB_MAX_NAMES;        // общий номер на всех лишних
    return EFI_SUCCESS;
  }

  AsciiStrnCpyS (mNames[mNameCount], CLOCK_STUB_NAME_LEN, Name,
                 CLOCK_STUB_NAME_LEN - 1);
  mNameCount++;
  *Id = mNameCount;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubGetId (
  IN  EFI_CLOCK_PROTOCOL  *This,
  IN  CONST CHAR8         *Name,
  OUT UINTN               *Id
  )
{
  return NameToId (Name, Id);
}

STATIC
EFI_STATUS
EFIAPI
StubById (
  IN EFI_CLOCK_PROTOCOL  *This,
  IN UINTN               Id
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubIsOn (
  IN  EFI_CLOCK_PROTOCOL  *This,
  IN  UINTN               Id,
  OUT BOOLEAN             *State
  )
{
  if (State == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *State = TRUE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubSetFreq (
  IN  EFI_CLOCK_PROTOCOL           *This,
  IN  UINTN                        Id,
  IN  UINT32                       Freq,
  IN  EFI_CLOCK_FREQUENCY_TYPE     Match,
  OUT UINT32                       *ResultFreq
  )
{
  if (ResultFreq != NULL) {
    *ResultFreq = Freq;              // согласились на запрошенную
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubGetFreq (
  IN  EFI_CLOCK_PROTOCOL  *This,
  IN  UINTN               Id,
  OUT UINT32              *FreqHz
  )
{
  if (FreqHz == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *FreqHz = CLOCK_STUB_XO_HZ;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubMeasureFreq (
  IN  EFI_CLOCK_PROTOCOL  *This,
  IN  UINTN               Id,
  IN  UINTN               DebugMuxSel,
  OUT UINT32              *FreqHz
  )
{
  if (FreqHz == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *FreqHz = CLOCK_STUB_XO_HZ;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubSelectExternalSource (
  IN EFI_CLOCK_PROTOCOL  *This,
  IN UINTN               ClockId,
  IN UINT32              FreqHz,
  IN UINT32              Source,
  IN UINT32              Divider,
  IN UINT32              ValM,
  IN UINT32              ValN,
  IN UINT32              Val2D
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubThisOnly (
  IN EFI_CLOCK_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubSetDivider (
  IN EFI_CLOCK_PROTOCOL  *This,
  IN UINTN               ClockId,
  IN UINT32              Divider
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubReset (
  IN EFI_CLOCK_PROTOCOL      *This,
  IN UINTN                   ClockId,
  IN EFI_CLOCK_RESET_TYPE    Reset
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubInvert (
  IN EFI_CLOCK_PROTOCOL  *This,
  IN UINTN               ClockId,
  IN BOOLEAN             Invert
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubCpuLevel (
  IN  EFI_CLOCK_PROTOCOL  *This,
  IN  UINT32              Cpu,
  OUT UINT32              *Level
  )
{
  if (Level == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *Level = 1;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubCpuLevelFreq (
  IN  EFI_CLOCK_PROTOCOL  *This,
  IN  UINT32              Cpu,
  IN  UINT32              Level,
  OUT UINT32              *FreqHz,
  OUT UINT32              *Voltage
  )
{
  if (FreqHz != NULL) {
    *FreqHz = CLOCK_STUB_XO_HZ;
  }

  if (Voltage != NULL) {
    *Voltage = 0;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubSetCpuPerfLevel (
  IN  EFI_CLOCK_PROTOCOL  *This,
  IN  UINT32              Cpu,
  IN  UINT32              Level,
  OUT UINT32              *FreqHz
  )
{
  if (FreqHz != NULL) {
    *FreqHz = CLOCK_STUB_XO_HZ;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubGetCpuFreqPlan (
  IN EFI_CLOCK_PROTOCOL           *This,
  IN UINT32                       Cpu,
  IN EFI_CLOCK_FREQ_PLAN_TYPE     *Plan,
  IN UINT32                       Size
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
StubSetCpuFrequency (
  IN  EFI_CLOCK_PROTOCOL  *This,
  IN  UINT32              Cpu,
  IN  UINT32              FreqHz,
  OUT UINT32              *ResultFreqHz
  )
{
  if (ResultFreqHz != NULL) {
    *ResultFreqHz = FreqHz;
  }

  return EFI_SUCCESS;
}

STATIC EFI_CLOCK_PROTOCOL  mClockStub = {
  EFI_CLOCK_PROTOCOL_VERSION,
  StubGetId,                  // GetClockID
  StubById,                   // EnableClock
  StubById,                   // DisableClock
  StubIsOn,                   // IsClockEnabled
  StubIsOn,                   // IsClockOn
  StubSetFreq,                // SetClockFreqHz
  StubGetFreq,                // GetClockFreqHz
  StubGetFreq,                // CalcClockFreqHz
  StubSelectExternalSource,   // SelectExternalSource
  StubGetId,                  // GetClockPowerDomainID
  StubById,                   // EnableClockPowerDomain
  StubById,                   // DisableClockPowerDomain
  StubThisOnly,               // EnterLowPowerMode
  StubThisOnly,               // ExitLowPowerMode
  StubSetDivider,             // SetClockDivider
  StubReset,                  // ResetClock
  StubCpuLevel,               // GetMaxPerfLevel
  StubCpuLevel,               // GetMinPerfLevel
  StubCpuLevelFreq,           // GetCpuPerfLevelFrequency
  StubSetCpuPerfLevel,        // SetCpuPerfLevel
  StubCpuLevel,               // GetCpuPerfLevel
  StubCpuLevel,               // GetCPUFrequencyLevels
  StubGetCpuFreqPlan,         // GetCPUFrequencyPlan
  StubSetCpuFrequency,        // SetCPUFrequency
  StubCpuLevel,               // GetCPUFrequency
  StubThisOnly,               // PostInit
  StubGetId,                  // GetClockDividerID
  StubReset,                  // ResetClockBranch
  StubInvert,                 // InvertClock
  StubMeasureFreq,            // MeasureFreqHz
  StubGetId                   // GetID
};

EFI_STATUS
EFIAPI
ClockStubDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HANDLE  Handle = NULL;

  ZeroMem (mNames, sizeof (mNames));
  mNameCount = 0;

  DEBUG ((DEBUG_INIT | DEBUG_LOAD, "ClockStub: подставляем протокол тактирования\n"));

  return gBS->InstallMultipleProtocolInterfaces (
                &Handle,
                &gEfiClockProtocolGuid,
                &mClockStub,
                NULL
                );
}
