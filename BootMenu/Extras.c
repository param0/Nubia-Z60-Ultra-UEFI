/** @file
  Дополнительные модули BootMenu (Material Design 3):
    - 5 динамических палитр MD3;
    - корректная перезагрузка Qualcomm SM8650 в Android / Recovery / Bootloader / EDL
      через PMIC SDAM 0x7148 (SPMI) и TCSR 0x01FD9000;
    - USB Mass Storage через EFI_USB_MSD_PROTOCOL (проброс UFS LU0 на ПК);
    - экран «Настройки» (тема, таймер, система по умолчанию, сведения, UEFI Shell).
**/
#include "BootMenu.h"
#include "Lang.h"
#include <Library/IoLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/EFIScm.h>
#include <Guid/FileSystemInfo.h>

// ------------------------------------------------------------------ Veloclick × CheipOS Палитры

CONST CHAR16 *GetMd3PaletteName (IN CONST MENU_CONFIG *Cfg, IN UINTN Index)
{
  return Tr (Cfg, (STR_ID)(STR_PALETTE_0 + (Index % MD3_PALETTE_COUNT)));
}

VOID ApplyMd3Palette (OUT THEME *T, IN UINTN Index)
{
  // Строгие, высококонтрастные тёмные палитры в стиле Veloclick + CheipOS
  T->Danger          = 0xFF5C5C;
  T->DangerContainer = 0x261214;

  switch (Index % MD3_PALETTE_COUNT) {
    case 1: // Cheip Slate (холодный графит + голубой)
      T->Bg                 = 0x0B0E14;
      T->Surface            = 0x12161F;
      T->SurfaceHigh        = 0x1A202C;
      T->Text               = 0xF0F4F8;
      T->TextDim            = 0x8B95A5;
      T->Accent             = 0x58A6FF;
      T->AccentText         = 0x081018;
      T->PrimaryContainer   = 0x162235;
      T->OnPrimaryContainer = 0xF0F4F8;
      T->Outline            = 0x232B3A;
      break;

    case 2: // Graphite Mono (строгий монохром)
      T->Bg                 = 0x080808;
      T->Surface            = 0x111111;
      T->SurfaceHigh        = 0x1B1B1B;
      T->Text               = 0xF4F4F5;
      T->TextDim            = 0x8A8A92;
      T->Accent             = 0xE4E4E7;
      T->AccentText         = 0x09090B;
      T->PrimaryContainer   = 0x1A1A1D;
      T->OnPrimaryContainer = 0xFFFFFF;
      T->Outline            = 0x26262A;
      break;

    case 3: // Amber Terminal (тёплый янтарный)
      T->Bg                 = 0x0B0A08;
      T->Surface            = 0x14120E;
      T->SurfaceHigh        = 0x1E1B15;
      T->Text               = 0xF4EFE6;
      T->TextDim            = 0x9C9282;
      T->Accent             = 0xF59E0B;
      T->AccentText         = 0x1A1000;
      T->PrimaryContainer   = 0x221B10;
      T->OnPrimaryContainer = 0xFDF6E7;
      T->Outline            = 0x2E281F;
      break;

    case 4: // Crimson Dark (тёмный рубин)
      T->Bg                 = 0x0B0809;
      T->Surface            = 0x140F11;
      T->SurfaceHigh        = 0x1E1619;
      T->Text               = 0xF5ECEE;
      T->TextDim            = 0x9B888D;
      T->Accent             = 0xF43F5E;
      T->AccentText         = 0x1A060A;
      T->PrimaryContainer   = 0x251318;
      T->OnPrimaryContainer = 0xFFF0F3;
      T->Outline            = 0x2F2025;
      break;

    case 0: // Veloclick Obsidian (по умолчанию — OLED чёрный + чистый синий)
    default:
      T->Bg                 = 0x09090B;
      T->Surface            = 0x111115;
      T->SurfaceHigh        = 0x18181E;
      T->Text               = 0xF4F4F5;
      T->TextDim            = 0x8E8E98;
      T->Accent             = 0x3B82F6;
      T->AccentText         = 0xFFFFFF;
      T->PrimaryContainer   = 0x151B28;
      T->OnPrimaryContainer = 0xF4F4F5;
      T->Outline            = 0x22222A;
      break;
  }
}

// ------------------------------------------------------------------ Qualcomm Reboot

typedef struct _EFI_QCOM_SPMI_PROTOCOL EFI_QCOM_SPMI_PROTOCOL;

typedef EFI_STATUS (EFIAPI *SPMI_RMW_LONG_BYTE) (
  IN  EFI_QCOM_SPMI_PROTOCOL *This,
  IN  UINT32                  BusId,
  IN  UINT32                  SlaveId,
  IN  UINT32                  Priority,
  IN  UINT32                  Address,
  IN  UINT32                  Data,
  IN  UINT32                  Mask,
  OUT UINT8                  *ByteWritten
  );

struct _EFI_QCOM_SPMI_PROTOCOL {
  UINT64              Revision;
  VOID               *ReadLong;
  VOID               *WriteLong;
  SPMI_RMW_LONG_BYTE  ReadModifyWriteLongByte;
};

STATIC EFI_GUID mQcomSpmiProtocolGuid = {
  0xFA5F306B, 0xF47D, 0x4AC4, { 0xA4, 0x7D, 0x88, 0x2F, 0x82, 0x04, 0xEC, 0x30 }
};

#define PMIC_SDAM_RESTART_REASON_ADDR  0x7148
#define TCSR_BOOT_MISC_DETECT_ADDR     0x01FD9000ULL

STATIC VOID WriteSdamRestartReason (IN UINT8 Reason)
{
  EFI_QCOM_SPMI_PROTOCOL *Spmi = NULL;
  UINT8                   Written = 0;

  if (!EFI_ERROR (gBS->LocateProtocol (&mQcomSpmiProtocolGuid, NULL, (VOID **)&Spmi)) &&
      Spmi != NULL && Spmi->ReadModifyWriteLongByte != NULL)
  {
    // В live.dtb: sdam@7100 -> restart@48 { bits = <0x01 0x07>; }
    // Причина пишется в биты [7:1], бит 0 не трогаем.
    Spmi->ReadModifyWriteLongByte (
            Spmi, 0, 0, 0,
            PMIC_SDAM_RESTART_REASON_ADDR,
            (UINT32)(Reason << 1),
            0xFE,
            &Written
            );
  }
}

STATIC VOID SmcCall4 (UINT64 X0, UINT64 X1, UINT64 X2, UINT64 X3)
{
  __asm__ __volatile__ (
    "mov x0, %0\n\t"
    "mov x1, %1\n\t"
    "mov x2, %2\n\t"
    "mov x3, %3\n\t"
    "smc #0\n\t"
    :
    : "r"(X0), "r"(X1), "r"(X2), "r"(X3)
    : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "memory"
  );
}

VOID DoQualcommReboot (IN CHAR16 *Reason)
{
  if (Reason != NULL && StrCmp (Reason, L"recovery") == 0) {
    WriteSdamRestartReason (0x01);
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  } else if (Reason != NULL && StrCmp (Reason, L"bootloader") == 0) {
    WriteSdamRestartReason (0x02);
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  } else if (Reason != NULL && StrCmp (Reason, L"edl") == 0) {
    QCOM_SCM_PROTOCOL *Scm = NULL;
    UINT64             Params[10];
    UINT64             Results[4];

    WriteSdamRestartReason (0x00);
    // 1. Записываем 0x01 (EDL 9008) в TCSR_BOOT_MISC_DETECT (0x01FD9000) через QCOM_SCM_PROTOCOL
    //    (ровно так же, как делает стоковый ResetRuntimeDxe.efi!) + прямой SMC.
    if (!EFI_ERROR (gBS->LocateProtocol (&gQcomScmProtocolGuid, NULL, (VOID **)&Scm)) &&
        Scm != NULL && Scm->ScmSipSysCall != NULL)
    {
      ZeroMem (Params, sizeof (Params));
      ZeroMem (Results, sizeof (Results));
      Params[0] = TCSR_BOOT_MISC_DETECT_ADDR;
      Params[1] = 0x01ULL;
      Scm->ScmSipSysCall (Scm, 0x02000502U, 0x02U, Params, Results);
    }
    SmcCall4 (0xC2000502ULL, 0x02ULL, TCSR_BOOT_MISC_DETECT_ADDR, 0x01ULL);
    SmcCall4 (0x82000502ULL, 0x02ULL, TCSR_BOOT_MISC_DETECT_ADDR, 0x01ULL);
    MemoryFence ();

    // 2. Тёплый сброс ровно как в стоковом ResetRuntimeDxe.efi (0x359c -> 0x39c8):
    //    Qualcomm SMC64 0xC3000922 сохраняет TCSR_BOOT_MISC_DETECT=0x01 и входит в EDL (9008)!
    SmcCall4 (0xC3000922ULL, 0x00ULL, 0x00ULL, 0x00ULL);
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  } else {
    WriteSdamRestartReason (0x00);
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  }
}

// ------------------------------------------------------------------ USB Mass Storage

typedef struct _EFI_USB_MSD_PROTOCOL EFI_USB_MSD_PROTOCOL;

typedef EFI_STATUS (EFIAPI *USB_MSD_ASSIGN_BLKIO) (
  IN EFI_USB_MSD_PROTOCOL  *This,
  IN EFI_BLOCK_IO_PROTOCOL *BlkIo,
  IN UINT32                 Lun
  );
typedef EFI_STATUS (EFIAPI *USB_MSD_QUERY_MAX_LUN) (
  IN  EFI_USB_MSD_PROTOCOL *This,
  OUT UINT8                *Count
  );
typedef EFI_STATUS (EFIAPI *USB_MSD_SIMPLE) (
  IN EFI_USB_MSD_PROTOCOL *This
  );

struct _EFI_USB_MSD_PROTOCOL {
  UINT32                 Revision;
  USB_MSD_ASSIGN_BLKIO   AssignBlkIoHandle;
  USB_MSD_QUERY_MAX_LUN  QueryMaxLun;
  USB_MSD_SIMPLE         EventHandler;
  USB_MSD_SIMPLE         StartDevice;
  USB_MSD_SIMPLE         StopDevice;
};

STATIC EFI_GUID mUsbMsdProtocolGuid = {
  0xC8591FAF, 0xDBCC, 0x479E, { 0x9E, 0xF2, 0xFD, 0x08, 0x5B, 0xC3, 0x7B, 0xC7 }
};

typedef struct _EFI_USB_INIT_PROTOCOL EFI_USB_INIT_PROTOCOL;

typedef EFI_STATUS (EFIAPI *USB_INIT_START_STOP) (
  IN EFI_USB_INIT_PROTOCOL *This,
  IN UINT8                  CoreNum,
  IN UINT32                 ModeType
  );

struct _EFI_USB_INIT_PROTOCOL {
  UINT64               Revision;
  VOID                *QueryCoreCount;
  VOID                *QueryCoreInfo;
  USB_INIT_START_STOP  StartController;
  USB_INIT_START_STOP  StopController;
};

STATIC EFI_GUID mUsbInitProtocolGuid = {
  0x2DA15AC7, 0x4909, 0x4C4C, { 0xB8, 0xC3, 0xA7, 0x42, 0x19, 0x5E, 0xA4, 0x6E }
};

STATIC VOID RenderMsdScreen (IN CANVAS *C, IN MENU_CONFIG *Cfg,
                             IN CONST CHAR16 *StatusLine, IN CONST CHAR16 *SubLine,
                             IN BOOLEAN IsError, IN BOOLEAN Active)
{
  THEME *T = &Cfg->Theme;
  INTN   Pad = 44;
  INTN   CardW = (INTN)C->W - Pad * 2;
  INTN   CardY = 170;
  INTN   CardH = 380;
  INTN   GuideY = CardY + CardH + 28;
  INTN   GuideH = 320;
  INTN   Cx    = (INTN)C->W / 2;

  DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);

  // Header
  DrawText (C, Pad, 52, (CHAR16 *)Tr (Cfg, STR_MSD_TITLE), T->Text, TRUE);
  {
    CHAR16 *Badge = (CHAR16 *)Tr (Cfg, Active ? STR_MSD_ACTIVE : STR_MSD_WAITING);
    INTN    Bw = (INTN)TextWidth (Badge, FALSE) + 40;
    DrawRoundedOutline (C, (INTN)C->W - Pad - Bw, 48, Bw, 44, 10, 1,
                        Active ? T->Accent : T->Outline,
                        Active ? T->PrimaryContainer : T->Surface);
    DrawText (C, (INTN)C->W - Pad - Bw + 20, 58,
              Badge,
              Active ? T->Accent : T->TextDim, FALSE);
  }
  DrawFill (C, Pad, 120, CardW, 1, T->Outline);

  // Main USB status card (Veloclick × CheipOS)
  DrawRoundedOutline (C, Pad, CardY, CardW, CardH, 16, 2,
                      IsError ? T->Danger : (Active ? T->Accent : T->Outline),
                      T->Surface);

  DrawRounded (C, Cx - 48, CardY + 46, 96, 96, 20,
               IsError ? T->DangerContainer : T->PrimaryContainer);
  DrawMaterialIcon (C, IconUsb, Cx - 34, CardY + 60, 68,
                    IsError ? T->Danger : T->Accent);

  DrawText (C, Cx - (INTN)TextWidth ((CHAR16 *)StatusLine, TRUE) / 2, CardY + 176,
            (CHAR16 *)StatusLine, IsError ? T->Danger : T->Text, TRUE);
  DrawText (C, Cx - (INTN)TextWidth ((CHAR16 *)SubLine, FALSE) / 2, CardY + 240,
            (CHAR16 *)SubLine, T->TextDim, FALSE);
  {
    CHAR16 *WdogInfo = L"Watchdog: OFF (unlimited)  ·  High-load USB ready";
    DrawText (C, Cx - (INTN)TextWidth (WdogInfo, FALSE) / 2, CardY + 298,
              WdogInfo, Active ? T->Accent : T->TextDim, FALSE);
  }

  // Mount & Safe-Eject Guide Card
  if (GuideY + GuideH < (INTN)C->H - 140) {
    DrawRoundedOutline (C, Pad, GuideY, CardW, GuideH, 16, 1, T->Outline, T->Surface);
    DrawText (C, Pad + 28, GuideY + 26,
              (Cfg->Lang == LangRu) ? L"Монтирование на ПК (памятка)" : L"PC Mount Guide",
              T->Text, TRUE);
    DrawFill (C, Pad + 28, GuideY + 80, CardW - 56, 1, T->Outline);
    DrawText (C, Pad + 28, GuideY + 100,
              (Cfg->Lang == LangRu)
                ? L"1. Найдите диск на ПК:  lsblk  (обычно /dev/sdX)"
                : L"1. Find disk on PC:  lsblk  (usually /dev/sdX)",
              T->TextDim, FALSE);
    DrawText (C, Pad + 28, GuideY + 148,
              (Cfg->Lang == LangRu)
                ? L"2. ESP (раздел 13):  sudo mount /dev/sdX13 /mnt"
                : L"2. ESP (part 13):  sudo mount /dev/sdX13 /mnt",
              T->TextDim, FALSE);
    DrawText (C, Pad + 28, GuideY + 196,
              (Cfg->Lang == LangRu)
                ? L"3. Своя ОС: положите .efi или .img в /mnt/EFI/<имя>/"
                : L"3. Custom OS: drop .efi or .img in /mnt/EFI/<name>/",
              T->TextDim, FALSE);
    DrawText (C, Pad + 28, GuideY + 244,
              (Cfg->Lang == LangRu)
                ? L"4. Перед выходом ОБЯЗАТЕЛЬНО:  sync && sudo umount /mnt"
                : L"4. Before exit ALWAYS run:  sync && sudo umount /mnt",
              T->Accent, FALSE);
  }

  // Bottom Exit Bar
  DrawRoundedOutline (C, Pad, (INTN)C->H - 116, CardW, 64, 14, 1, T->Outline, T->SurfaceHigh);
  {
    CHAR16 *Hint = (CHAR16 *)Tr (Cfg, STR_MSD_HINT_EXIT);
    DrawText (C, Cx - (INTN)TextWidth (Hint, FALSE) / 2, (INTN)C->H - 98, Hint, T->TextDim, FALSE);
  }

  CanvasPresent (C);
}

STATIC BOOLEAN mUsbCtrlStarted = FALSE;

VOID RunMassStorage (IN CANVAS *C, IN MENU_CONFIG *Cfg)
{
  EFI_USB_MSD_PROTOCOL  *Msd = NULL;
  EFI_USB_INIT_PROTOCOL *UsbInit = NULL;
  EFI_HANDLE            *Handles = NULL;
  UINTN                  Count = 0, i;
  EFI_BLOCK_IO_PROTOCOL *Lu0Blk = NULL, *Lu4Blk = NULL;
  UINT64                 Lu0Blocks = 0, Lu4Blocks = 0;
  UINT8                  MaxLun = 1;
  BOOLEAN                MultiLun = FALSE;
  BOOLEAN                UseLu4 = FALSE;
  EFI_STATUS             Status;
  EFI_INPUT_KEY          Key;
  CHAR16                 InfoBuf[128];

  // Disable both UEFI & Qualcomm watchdogs so multi-GB Mass Storage transfers never reboot
  DisableAllWatchdogs ();

  Status = gBS->LocateProtocol (&mUsbMsdProtocolGuid, NULL, (VOID **)&Msd);
  if (EFI_ERROR (Status) || Msd == NULL) {
    RenderMsdScreen (C, Cfg, Tr (Cfg, STR_MSD_ERR_NO_PROTO_T),
                     Tr (Cfg, STR_MSD_ERR_NO_PROTO_S), TRUE, FALSE);
    while (!PollAnyKey (&Key)) { gBS->Stall (50000); }
    return;
  }

  // Ищем два самых больших физических UFS LUN (LogicalPartition == FALSE):
  // LU0 (~235 ГБ: esp, userdata, super) и LU4 (~4..8 ГБ: boot_a/b, recovery_a/b).
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    for (i = 0; i < Count; i++) {
      EFI_BLOCK_IO_PROTOCOL *Blk = NULL;
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiBlockIoProtocolGuid, (VOID **)&Blk)) &&
          Blk != NULL && Blk->Media != NULL && Blk->Media->MediaPresent && !Blk->Media->LogicalPartition)
      {
        UINT64 Last = Blk->Media->LastBlock;
        if (Last > Lu0Blocks) {
          Lu4Blocks = Lu0Blocks;
          Lu4Blk    = Lu0Blk;
          Lu0Blocks = Last;
          Lu0Blk    = Blk;
        } else if (Last > Lu4Blocks) {
          Lu4Blocks = Last;
          Lu4Blk    = Blk;
        }
      }
    }
    FreePool (Handles);
  }

  if (Lu0Blk == NULL) {
    RenderMsdScreen (C, Cfg, Tr (Cfg, STR_MSD_ERR_NO_UFS_T),
                     Tr (Cfg, STR_MSD_ERR_NO_UFS_S), TRUE, FALSE);
    while (!PollAnyKey (&Key)) { gBS->Stall (50000); }
    return;
  }

  if (Msd->QueryMaxLun != NULL) {
    Msd->QueryMaxLun (Msd, &MaxLun);
  }

  gBS->LocateProtocol (&mUsbInitProtocolGuid, NULL, (VOID **)&UsbInit);

  while (TRUE) {
    EFI_BLOCK_IO_PROTOCOL *Primary = (UseLu4 && Lu4Blk != NULL) ? Lu4Blk : Lu0Blk;
    MultiLun = FALSE;

    Status = Msd->AssignBlkIoHandle (Msd, Primary, 0);
    if (EFI_ERROR (Status) && Status != EFI_ALREADY_STARTED) {
      // Повторная попытка после явного сброса LUN 0
      Msd->AssignBlkIoHandle (Msd, NULL, 0);
      gBS->Stall (50000);
      Status = Msd->AssignBlkIoHandle (Msd, Primary, 0);
    }
    if (EFI_ERROR (Status) && Status != EFI_ALREADY_STARTED) {
      UnicodeSPrint (InfoBuf, sizeof (InfoBuf), Tr (Cfg, STR_MSD_ERR_ASSIGN_FMT), Status);
      RenderMsdScreen (C, Cfg, Tr (Cfg, STR_MSD_ERR_ASSIGN_T), InfoBuf, TRUE, FALSE);
      while (!PollAnyKey (&Key)) { gBS->Stall (50000); }
      return;
    }

    // Если драйвер поддерживает 2+ LUN — пробрасываем LU0 (LUN 0) и LU4 (LUN 1) одновременно!
    if (!UseLu4 && Lu4Blk != NULL && MaxLun >= 2) {
      EFI_STATUS St1 = Msd->AssignBlkIoHandle (Msd, Lu4Blk, 1);
      if (!EFI_ERROR (St1) || St1 == EFI_ALREADY_STARTED) {
        MultiLun = TRUE;
      }
    }

    // Запускаем USB-контроллер Core 0 в режиме Peripheral (0x02) один раз за сессию:
    // повторный StopController/StartController в Qualcomm UsbInitDxe ломает повторный вход в MSD.
    if (!mUsbCtrlStarted && UsbInit != NULL && UsbInit->StartController != NULL) {
      UsbInit->StartController (UsbInit, 0, 0x02);
      mUsbCtrlStarted = TRUE;
      gBS->Stall (100000);
    }

    Status = Msd->StartDevice (Msd);
    if (EFI_ERROR (Status) && Status != EFI_ALREADY_STARTED) {
      UnicodeSPrint (InfoBuf, sizeof (InfoBuf), Tr (Cfg, STR_MSD_ERR_START_FMT), Status);
      RenderMsdScreen (C, Cfg, Tr (Cfg, STR_MSD_ERR_START_T), InfoBuf, TRUE, FALSE);
      while (!PollAnyKey (&Key)) { gBS->Stall (50000); }
      return;
    }

    {
      UINT64 SizeMb0 = MultU64x32 (Lu0Blocks + 1, Lu0Blk->Media->BlockSize) / (1024ULL * 1024ULL);
      UINT64 SizeMb4 = (Lu4Blk != NULL) ? (MultU64x32 (Lu4Blocks + 1, Lu4Blk->Media->BlockSize) / (1024ULL * 1024ULL)) : 0;
      if (MultiLun) {
        UnicodeSPrint (InfoBuf, sizeof (InfoBuf), L"LU0 (%lu GB) + LU4 (%lu MB, boot/recovery)",
                       SizeMb0 / 1024ULL, SizeMb4);
      } else if (UseLu4 && Lu4Blk != NULL) {
        UnicodeSPrint (InfoBuf, sizeof (InfoBuf), L"LU4 (%lu MB, boot/recovery) | Vol- -> LU0", SizeMb4);
      } else if (Lu4Blk != NULL) {
        UnicodeSPrint (InfoBuf, sizeof (InfoBuf), L"LU0 (%lu GB, ESP/data) | Vol- -> LU4", SizeMb0 / 1024ULL);
      } else {
        UnicodeSPrint (InfoBuf, sizeof (InfoBuf), Tr (Cfg, STR_MSD_CONNECTED_FMT), SizeMb0 / 1024ULL);
      }
    }
    RenderMsdScreen (C, Cfg, Tr (Cfg, STR_MSD_CONNECTED_T), InfoBuf, FALSE, TRUE);

    {
      BOOLEAN SwitchLun = FALSE;
      UINTN   PollDiv   = 0;
      INTN    Tx, Ty;
      while (TRUE) {
        Msd->EventHandler (Msd);
        // Poll input only every 256 USB ticks so heavy multi-GB transfers never stall
        if ((++PollDiv & 0xFF) == 0) {
          if (PollAnyKey (&Key)) {
            if (Key.ScanCode == SCAN_DOWN && !MultiLun && Lu4Blk != NULL) {
              UseLu4    = !UseLu4;
              SwitchLun = TRUE;
              break;
            }
            if (Key.ScanCode == SCAN_UP || Key.ScanCode == SCAN_ESC || Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
              break;
            }
          }
          if (PollTouch (C, &Tx, &Ty) && Ty >= (INTN)C->H - 140) {
            break;
          }
        }
      }

      Msd->StopDevice (Msd);
      // Отвязываем LUN 0/1, но НЕ выключаем USB-контроллер через StopController,
      // чтобы повторный вход в Mass Storage всегда поднимался чисто.
      Msd->AssignBlkIoHandle (Msd, NULL, 0);
      if (MultiLun) {
        Msd->AssignBlkIoHandle (Msd, NULL, 1);
      }
      gBS->Stall (150000);

      if (!SwitchLun) {
        // Сбрасываем кэш FatDxe, чтобы файлы, записанные с ПК через Mass Storage,
        // сразу стали видны в BootMenu без перезагрузки.
        EFI_HANDLE *FsHandles = NULL;
        UINTN       FsCount = 0, fi;
        if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &FsCount, &FsHandles))) {
          for (fi = 0; fi < FsCount; fi++) {
            gBS->DisconnectController (FsHandles[fi], NULL, NULL);
            gBS->ConnectController (FsHandles[fi], NULL, NULL, TRUE);
          }
          FreePool (FsHandles);
        }
        break;
      }
      gBS->Stall (300000);
    }
  }
}

// ------------------------------------------------------------------ Настройки

STATIC UINT64 GetTotalRamMb (VOID)
{
  UINTN                  MapSize = 0, MapKey = 0, DescSize = 0;
  UINT32                 DescVer = 0;
  EFI_MEMORY_DESCRIPTOR *Map = NULL;
  UINT64                 Pages = 0;
  UINTN                  Off;

  gBS->GetMemoryMap (&MapSize, NULL, &MapKey, &DescSize, &DescVer);
  MapSize += DescSize * 8;
  Map = AllocateZeroPool (MapSize);
  if (Map == NULL) { return 0; }
  if (!EFI_ERROR (gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVer)) && DescSize > 0) {
    for (Off = 0; Off < MapSize; Off += DescSize) {
      EFI_MEMORY_DESCRIPTOR *D = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Off);
      if (D->Type == EfiConventionalMemory || D->Type == EfiBootServicesCode ||
          D->Type == EfiBootServicesData || D->Type == EfiLoaderCode ||
          D->Type == EfiLoaderData || D->Type == EfiRuntimeServicesCode ||
          D->Type == EfiRuntimeServicesData || D->Type == EfiACPIReclaimMemory)
      {
        Pages += D->NumberOfPages;
      }
    }
  }
  FreePool (Map);
  return (Pages * 4096ULL) / (1024ULL * 1024ULL);
}

STATIC UINT64 GetUefiUptimeSec (VOID)
{
  UINT64 Cnt = 0, Frq = 1;
  __asm__ __volatile__ ("mrs %0, cntpct_el0" : "=r"(Cnt));
  __asm__ __volatile__ ("mrs %0, cntfrq_el0" : "=r"(Frq));
  if (Frq == 0) { return 0; }
  return Cnt / Frq;
}

STATIC VOID GetEspSpaceMb (OUT UINT64 *TotalMb, OUT UINT64 *FreeMb)
{
  EFI_HANDLE *Handles = NULL;
  UINTN       Count = 0, i;
  *TotalMb = 0;
  *FreeMb  = 0;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return;
  }
  for (i = 0; i < Count; i++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL               *Root = NULL, *EfiDir = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) { continue; }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }
    if (!EFI_ERROR (Root->Open (Root, &EfiDir, L"\\EFI", EFI_FILE_MODE_READ, 0))) {
      UINT8               Buf[sizeof (EFI_FILE_SYSTEM_INFO) + 256];
      UINTN               Sz = sizeof (Buf);
      EFI_FILE_SYSTEM_INFO *Info = (EFI_FILE_SYSTEM_INFO *)Buf;
      EfiDir->Close (EfiDir);
      if (!EFI_ERROR (Root->GetInfo (Root, &gEfiFileSystemInfoGuid, &Sz, Info))) {
        *TotalMb = Info->VolumeSize / (1024ULL * 1024ULL);
        *FreeMb  = Info->FreeSpace  / (1024ULL * 1024ULL);
      }
      Root->Close (Root);
      break;
    }
    Root->Close (Root);
  }
  FreePool (Handles);
}

STATIC VOID ShowDeviceInfo (IN CANVAS *C, IN MENU_CONFIG *Cfg)
{
  THEME        *T = &Cfg->Theme;
  INTN          Pad = 44;
  INTN          CardW = (INTN)C->W - Pad * 2;
  UINTN         BlkCount = 0, FsCount = 0, i;
  UINT64        Lu0Gb = 0, Lu4Mb = 0, RamMb = 0, EspTot = 0, EspFree = 0, UpSec = 0;
  EFI_HANDLE   *H = NULL;
  CHAR16        Buf[160];
  EFI_INPUT_KEY Key;
  INTN          Tx, Ty, Y;

Redraw:
  //
  // Проба тачскрина делается ЗДЕСЬ, при входе в этот экран, и никогда при
  // загрузке. Сюда заходят осознанно, и если догадка о выводах SPI4 или о
  // линии питания окажется неверной и телефон повиснет -- лечится обычной
  // перезагрузкой: на диск ничего не записано, меню поднимется как всегда.
  // На пути загрузки такая ошибка стоила бы кирпича.
  //
  if (!GoodixTouchReady ()) {
    GoodixTouchInit ();
  }
  BatteryProbe ();
  GoodixProbeRails ();

  BlkCount = 0; FsCount = 0;
  Lu0Gb = 0; Lu4Mb = 0; RamMb = 0; EspTot = 0; EspFree = 0; UpSec = 0;
  H = NULL;

  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &BlkCount, &H))) {
    for (i = 0; i < BlkCount; i++) {
      EFI_BLOCK_IO_PROTOCOL *Blk = NULL;
      if (!EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiBlockIoProtocolGuid, (VOID **)&Blk)) &&
          Blk != NULL && Blk->Media != NULL && Blk->Media->MediaPresent && !Blk->Media->LogicalPartition)
      {
        UINT64 Mb = MultU64x32 (Blk->Media->LastBlock + 1, Blk->Media->BlockSize) / (1024ULL * 1024ULL);
        if (Mb / 1024ULL > Lu0Gb) {
          Lu4Mb = Lu0Gb * 1024ULL;
          Lu0Gb = Mb / 1024ULL;
        } else if (Mb > Lu4Mb) {
          Lu4Mb = Mb;
        }
      }
    }
    FreePool (H);
  }
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &FsCount, &H))) {
    FreePool (H);
  }

  RamMb = GetTotalRamMb ();
  GetEspSpaceMb (&EspTot, &EspFree);
  UpSec = GetUefiUptimeSec ();

  DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);
  DrawText (C, Pad, 52, (CHAR16 *)Tr (Cfg, STR_INFO_TITLE), T->Text, TRUE);
  DrawFill (C, Pad, 118, CardW, 1, T->Outline);

  DrawRoundedOutline (C, Pad, 146, CardW, 860, 16, 1, T->Outline, T->Surface);

  Y = 180;
  DrawText (C, Pad + 32, Y, (CHAR16 *)Tr (Cfg, STR_INFO_DEVICE), T->Text, TRUE);
  Y += 56;
  DrawText (C, Pad + 32, Y, (CHAR16 *)Tr (Cfg, STR_INFO_PLATFORM), T->Accent, FALSE);
  Y += 48;
  DrawFill (C, Pad + 32, Y, CardW - 64, 1, T->Outline);
  Y += 24;

  UnicodeSPrint (Buf, sizeof (Buf), L"Display:  %u x %u px (GOP FB)", (UINT32)C->W, (UINT32)C->H);
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Memory:   %lu MB (~%lu GB LPDDR5X)", RamMb, (RamMb + 512) / 1024);
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"UFS:      LU0 %lu GB  ·  LU4 %lu MB (%u blk / %u fs)",
                 Lu0Gb, Lu4Mb, (UINT32)BlkCount, (UINT32)FsCount);
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"ESP:      %lu MB free / %lu MB total", EspFree, EspTot);
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Uptime:   %lu m %02lu s   ·   Watchdog: OFF", UpSec / 60, UpSec % 60);
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Touch:    %s", GoodixTouchDiag ());
  DrawText (C, Pad + 32, Y, Buf, GoodixTouchReady () ? T->Accent : T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Rail:     %s", GoodixRailDiag ());
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Pins:     %s", GoodixPinDiag ());
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Battery:  %s", BatteryDiag ());
  DrawText (C, Pad + 32, Y, Buf, BatteryKnown () ? T->Accent : T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Charger:  %s", ChargerDiag ());
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Default:  %a   ·   Timeout: %us",
                 Cfg->Default[0] ? Cfg->Default : "android", (UINT32)Cfg->Timeout);
  DrawText (C, Pad + 32, Y, Buf, T->Accent, FALSE); Y += 48;

  UnicodeSPrint (Buf, sizeof (Buf), L"Theme:    %s   ·   Lang: %s",
                 GetMd3PaletteName (Cfg, Cfg->PaletteIndex), GetLangName (Cfg->Lang));
  DrawText (C, Pad + 32, Y, Buf, T->TextDim, FALSE); Y += 56;

  DrawFill (C, Pad + 32, Y, CardW - 64, 1, T->Outline);
  Y += 24;
  DrawText (C, Pad + 32, Y, (CHAR16 *)Tr (Cfg, STR_INFO_FIRMWARE), T->TextDim, FALSE);

  DrawRoundedOutline (C, Pad, (INTN)C->H - 116, CardW, 64, 14, 1, T->Outline, T->SurfaceHigh);
  {
    CHAR16 *Hint = (CHAR16 *)Tr (Cfg, STR_HINT_ANY_KEY);
    CHAR16 *Probe = (Cfg->Lang == LangRu)
                      ? L"Громкость — повторить пробу тача"
                      : L"Volume keys — probe the touchscreen again";
    DrawText (C, (INTN)C->W / 2 - (INTN)TextWidth (Probe, FALSE) / 2, (INTN)C->H - 104, Probe, T->Accent, FALSE);
    DrawText (C, (INTN)C->W / 2 - (INTN)TextWidth (Hint, FALSE) / 2, (INTN)C->H - 76, Hint, T->TextDim, FALSE);
  }
  CanvasPresent (C);

  while (TRUE) {
    if (PollAnyKey (&Key)) {
      //
      // Проба тачскрина делается ТОЛЬКО здесь, по нажатию, и никогда сама
      // при загрузке. Она дёргает ножки SPI4 и поднимает линию питания --
      // если догадка о выводах окажется неверной, телефон зависнет или
      // уйдёт в дамп. Из этого экрана такое лечится перезагрузкой: ничего
      // не записано, следующий старт снова поднимет меню как обычно.
      //
      if (Key.ScanCode == SCAN_UP || Key.ScanCode == SCAN_DOWN ||
          Key.UnicodeChar == L't' || Key.UnicodeChar == L'T')
      {
        GoodixTouchInit ();
        goto Redraw;
      }
      break;
    }
    if (PollTouch (C, &Tx, &Ty)) { break; }
    gBS->Stall (40000);
  }
}

STATIC BOOLEAN IsBootableOsEntry (IN CONST MENU_ENTRY *E)
{
  return (BOOLEAN)(E->Action == ActionReboot || E->Action == ActionChainload || E->Action == ActionImage);
}

STATIC CONST CHAR16 *GetDefaultOsTitle (IN CONST MENU_CONFIG *Cfg)
{
  UINTN i;
  for (i = 0; i < Cfg->Count; i++) {
    if (AsciiStrCmp (Cfg->Entries[i].Id, Cfg->Default) == 0) {
      return Cfg->Entries[i].Title;
    }
  }
  return (Cfg->Count > 0) ? Cfg->Entries[0].Title : L"Android";
}

STATIC VOID CycleDefaultOs (IN OUT MENU_CONFIG *Cfg)
{
  UINTN Cur = 0, i, Next;
  if (Cfg->Count == 0) { return; }
  for (i = 0; i < Cfg->Count; i++) {
    if (AsciiStrCmp (Cfg->Entries[i].Id, Cfg->Default) == 0) { Cur = i; break; }
  }
  for (i = 1; i <= Cfg->Count; i++) {
    Next = (Cur + i) % Cfg->Count;
    if (IsBootableOsEntry (&Cfg->Entries[Next])) {
      AsciiStrCpyS (Cfg->Default, MAX_STR, Cfg->Entries[Next].Id);
      ConfigSave (Cfg);
      return;
    }
  }
}

STATIC VOID RunBootOrderMenu (IN CANVAS *C, IN OUT MENU_CONFIG *Cfg)
{
  UINTN         Sel = 0;
  BOOLEAN       Moving = FALSE;
  EFI_INPUT_KEY Key;
  INTN          Tx, Ty;

  if (Cfg->Count <= 1) { return; }

  while (TRUE) {
    THEME *T = &Cfg->Theme;
    INTN   Pad = 44;
    INTN   CardW = (INTN)C->W - Pad * 2;
    INTN   CardH = 104;
    INTN   Gap   = 12;
    INTN   TopY  = 156;
    INTN   Room  = (INTN)C->H - TopY - 140;
    UINTN  Vis   = (UINTN)((Room / (CardH + Gap)) > 1 ? (Room / (CardH + Gap)) : 1);
    UINTN  Top   = 0, i;
    INTN   Y     = TopY;
    CHAR16 NumBuf[16];

    if (Vis > Cfg->Count) { Vis = Cfg->Count; }
    if (Sel >= Vis / 2) {
      Top = (Sel + Vis / 2 >= Cfg->Count) ? (Cfg->Count - Vis) : (Sel - Vis / 2);
    }

    DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);
    DrawText (C, Pad, 48,
              (Cfg->Lang == LangRu) ? L"Порядок запуска" : L"Boot Order",
              T->Text, TRUE);
    DrawText (C, Pad, 100,
              Moving
                ? ((Cfg->Lang == LangRu) ? L"Vol+/Vol- двигают пункт · Power — закрепить" : L"Vol+/Vol- move item · Power — place")
                : ((Cfg->Lang == LangRu) ? L"Power — взять/переместить · Esc — сохранить" : L"Power — grab/move · Esc — save"),
              Moving ? T->Accent : T->TextDim, FALSE);
    DrawFill (C, Pad, 136, CardW, 1, T->Outline);

    for (i = Top; i < Top + Vis; i++) {
      BOOLEAN Cur = (BOOLEAN)(i == Sel);
      MENU_ENTRY *E = &Cfg->Entries[i];

      DrawRoundedOutline (C, Pad, Y, CardW, CardH, 14, Cur ? 2 : 1,
                          Cur ? T->Accent : T->Outline,
                          Cur ? T->PrimaryContainer : T->Surface);
      if (Cur) {
        DrawFill (C, Pad + 2, Y + 16, 4, CardH - 32, T->Accent);
      }

      UnicodeSPrint (NumBuf, sizeof (NumBuf), L"%02u", (UINT32)(i + 1));
      DrawText (C, Pad + 28, Y + 32, NumBuf, Cur ? T->Accent : T->TextDim, TRUE);
      DrawText (C, Pad + 100, Y + 18, E->Title, T->Text, TRUE);
      DrawText (C, Pad + 100, Y + 60, E->Subtitle, T->TextDim, FALSE);

      if (Cur && Moving) {
        DrawText (C, Pad + CardW - 140, Y + 36, L"[ MOVE ]", T->Accent, FALSE);
      }
      Y += CardH + Gap;
    }

    DrawRoundedOutline (C, Pad, (INTN)C->H - 116, CardW, 64, 14, 1, T->Outline, T->SurfaceHigh);
    {
      CHAR16 *Hint = (Cfg->Lang == LangRu)
        ? L"Vol↑/↓ — выбор/сдвиг  ·  Power — захватить  ·  Нажмите сюда для выхода"
        : L"Vol↑/↓ — select/move  ·  Power — grab  ·  Tap here to exit";
      DrawText (C, (INTN)C->W / 2 - (INTN)TextWidth (Hint, FALSE) / 2, (INTN)C->H - 98, Hint, T->TextDim, FALSE);
    }
    CanvasPresent (C);

    while (TRUE) {
      if (PollAnyKey (&Key)) {
        if (Key.ScanCode == SCAN_UP) {
          if (Moving && Sel > 0) {
            MENU_ENTRY Tmp = Cfg->Entries[Sel];
            Cfg->Entries[Sel] = Cfg->Entries[Sel - 1];
            Cfg->Entries[Sel - 1] = Tmp;
            Sel--;
            ConfigSave (Cfg);
          } else {
            Sel = (Sel == 0) ? Cfg->Count - 1 : Sel - 1;
          }
          break;
        } else if (Key.ScanCode == SCAN_DOWN) {
          if (Moving && Sel + 1 < Cfg->Count) {
            MENU_ENTRY Tmp = Cfg->Entries[Sel];
            Cfg->Entries[Sel] = Cfg->Entries[Sel + 1];
            Cfg->Entries[Sel + 1] = Tmp;
            Sel++;
            ConfigSave (Cfg);
          } else {
            Sel = (Sel + 1) % Cfg->Count;
          }
          break;
        } else if (Key.ScanCode == SCAN_ESC) {
          ConfigSave (Cfg);
          return;
        } else if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.UnicodeChar == L' ') {
          if (Moving) {
            Moving = FALSE;
            ConfigSave (Cfg);
          } else {
            Moving = TRUE;
          }
          break;
        }
      }
      if (PollTouch (C, &Tx, &Ty)) {
        if (Ty >= (INTN)C->H - 120) {
          ConfigSave (Cfg);
          return;
        }
        if (Ty >= TopY && Ty < TopY + (INTN)(Vis * (CardH + Gap))) {
          UINTN Hit = Top + (UINTN)((Ty - TopY) / (CardH + Gap));
          if (Hit < Cfg->Count) {
            if (Moving && Hit != Sel) {
              MENU_ENTRY Tmp = Cfg->Entries[Sel];
              Cfg->Entries[Sel] = Cfg->Entries[Hit];
              Cfg->Entries[Hit] = Tmp;
              Sel = Hit;
              Moving = FALSE;
              ConfigSave (Cfg);
            } else {
              Sel = Hit;
              Moving = !Moving;
            }
            break;
          }
        }
      }
      gBS->Stall (30000);
    }
  }
}

VOID RunSettingsMenu (IN EFI_HANDLE ImageHandle, IN CANVAS *C, IN OUT MENU_CONFIG *Cfg)
{
  STATIC CONST UINTN Timeouts[] = { 0, 1, 2, 3, 5, 8, 10, 15, 30 };
  UINTN         Sel = 0;
  UINTN         Count = 8;
  EFI_INPUT_KEY Key;
  INTN          Tx, Ty;
  EFI_GUID      ShellGuid = { 0x7C04A583, 0x9E3E, 0x4F1C, { 0xAD, 0x65, 0xE0, 0x52, 0x68, 0xD0, 0xB4, 0xD1 } };

  while (TRUE) {
    THEME *T = &Cfg->Theme;
    INTN   Pad = 44;
    INTN   CardW = (INTN)C->W - Pad * 2;
    INTN   CardH = 106;
    INTN   Gap   = 12;
    INTN   TopY  = 156;
    INTN   Room  = (INTN)C->H - TopY - 140;
    UINTN  Vis   = (UINTN)((Room / (CardH + Gap)) > 1 ? (Room / (CardH + Gap)) : 1);
    UINTN  Top   = 0, i;
    INTN   Y     = TopY;
    CHAR16 Sub[128];

    if (Vis > Count) { Vis = Count; }
    if (Sel >= Vis / 2) {
      Top = (Sel + Vis / 2 >= Count) ? (Count - Vis) : (Sel - Vis / 2);
    }

    DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);
    DrawText (C, Pad, 48, (CHAR16 *)Tr (Cfg, STR_SET_TITLE), T->Text, TRUE);
    DrawText (C, Pad, 100, (CHAR16 *)Tr (Cfg, STR_SET_SUBTITLE), T->TextDim, FALSE);
    DrawFill (C, Pad, 136, CardW, 1, T->Outline);

    for (i = Top; i < Top + Vis; i++) {
      BOOLEAN       Cur = (i == Sel);
      CONST CHAR16 *Title = L"";
      ICON_KIND     Icon = IconSettings;

      if (i == 0) {
        Title = (Cfg->Lang == LangRu) ? L"Система по умолчанию" : L"Default OS";
        UnicodeSPrint (Sub, sizeof (Sub), L"%s  (%a)", GetDefaultOsTitle (Cfg), Cfg->Default);
        Icon = IconAndroid;
      } else if (i == 1) {
        Title = (Cfg->Lang == LangRu) ? L"Порядок запуска" : L"Boot Order";
        StrCpyS (Sub, ARRAY_SIZE (Sub),
                 (Cfg->Lang == LangRu) ? L"Переместить Arch / Android / свои ОС вверх или вниз" : L"Reorder Arch / Android / custom OS entries");
        Icon = IconLinux;
      } else if (i == 2) {
        Title = Tr (Cfg, STR_SET_TIMER_TITLE);
        if (Cfg->Timeout == 0) {
          StrCpyS (Sub, ARRAY_SIZE (Sub), Tr (Cfg, STR_SET_TIMER_OFF));
        } else {
          UnicodeSPrint (Sub, sizeof (Sub), Tr (Cfg, STR_SET_TIMER_SEC_FMT), (UINT32)Cfg->Timeout);
        }
        Icon = IconSettings;
      } else if (i == 3) {
        Title = Tr (Cfg, STR_SET_THEME_TITLE);
        UnicodeSPrint (Sub, sizeof (Sub), Tr (Cfg, STR_SET_SWITCH_FMT), GetMd3PaletteName (Cfg, Cfg->PaletteIndex));
        Icon = IconSettings;
      } else if (i == 4) {
        Title = Tr (Cfg, STR_SET_LANG_TITLE);
        UnicodeSPrint (Sub, sizeof (Sub), Tr (Cfg, STR_SET_SWITCH_FMT), GetLangName (Cfg->Lang));
        Icon = IconInfo;
      } else if (i == 5) {
        Title = Tr (Cfg, STR_SET_INFO_TITLE);
        StrCpyS (Sub, ARRAY_SIZE (Sub),
                 (Cfg->Lang == LangRu) ? L"RAM, UFS, ESP, таймер, Watchdog, сенсор" : L"RAM, UFS, ESP, uptime, Watchdog, input");
        Icon = IconInfo;
      } else if (i == 6) {
        Title = Tr (Cfg, STR_SET_SHELL_TITLE);
        StrCpyS (Sub, ARRAY_SIZE (Sub), Tr (Cfg, STR_SET_SHELL_SUB));
        Icon = IconShell;
      } else {
        Title = Tr (Cfg, STR_SET_BACK_TITLE);
        StrCpyS (Sub, ARRAY_SIZE (Sub), Tr (Cfg, STR_SET_BACK_SUB));
        Icon = IconBack;
      }

      DrawRoundedOutline (C, Pad, Y, CardW, CardH, 14, Cur ? 2 : 1,
                          Cur ? T->Accent : T->Outline,
                          Cur ? T->PrimaryContainer : T->Surface);
      if (Cur) {
        DrawFill (C, Pad + 2, Y + 16, 4, CardH - 32, T->Accent);
      }

      DrawRounded (C, Pad + 24, Y + (CardH - 56) / 2, 56, 56, 12, Cur ? T->Accent : T->SurfaceHigh);
      DrawMaterialIcon (C, Icon, Pad + 30, Y + (CardH - 44) / 2, 44, Cur ? T->AccentText : T->Accent);

      DrawText (C, Pad + 102, Y + 18, (CHAR16 *)Title, T->Text, TRUE);
      DrawText (C, Pad + 102, Y + 60, Sub,             Cur ? T->Accent : T->TextDim, FALSE);

      Y += CardH + Gap;
    }

    DrawRoundedOutline (C, Pad, (INTN)C->H - 116, CardW, 64, 14, 1, T->Outline, T->SurfaceHigh);
    {
      CHAR16 *Hint = (CHAR16 *)Tr (Cfg, STR_HINT_SETTINGS);
      DrawText (C, (INTN)C->W / 2 - (INTN)TextWidth (Hint, FALSE) / 2, (INTN)C->H - 98, Hint, T->TextDim, FALSE);
    }
    CanvasPresent (C);

    {
      BOOLEAN Activate = FALSE;
      while (TRUE) {
        if (PollAnyKey (&Key)) {
          if (Key.ScanCode == SCAN_UP) {
            Sel = (Sel == 0) ? Count - 1 : Sel - 1;
            break;
          } else if (Key.ScanCode == SCAN_DOWN) {
            Sel = (Sel + 1) % Count;
            break;
          } else if (Key.ScanCode == SCAN_ESC) {
            return;
          } else if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.UnicodeChar == L' ') {
            Activate = TRUE;
            break;
          }
        }
        if (PollTouch (C, &Tx, &Ty)) {
          if (Ty >= (INTN)C->H - 120) { return; }
          if (Ty >= TopY && Ty < TopY + (INTN)(Vis * (CardH + Gap))) {
            UINTN Hit = Top + (UINTN)((Ty - TopY) / (CardH + Gap));
            if (Hit < Count) {
              Sel = Hit;
              Activate = TRUE;
              break;
            }
          }
        }
        gBS->Stall (30000);
      }

      if (Activate) {
        if (Sel == 0) {
          CycleDefaultOs (Cfg);
        } else if (Sel == 1) {
          RunBootOrderMenu (C, Cfg);
        } else if (Sel == 2) {
          UINTN t;
          for (t = 0; t < ARRAY_SIZE (Timeouts); t++) {
            if (Timeouts[t] == Cfg->Timeout) { break; }
          }
          Cfg->Timeout = Timeouts[(t + 1) % ARRAY_SIZE (Timeouts)];
          ConfigSave (Cfg);
        } else if (Sel == 3) {
          Cfg->PaletteIndex = (Cfg->PaletteIndex + 1) % MD3_PALETTE_COUNT;
          ApplyMd3Palette (&Cfg->Theme, Cfg->PaletteIndex);
          ConfigSave (Cfg);
        } else if (Sel == 4) {
          Cfg->Lang = (LANG_ID)((Cfg->Lang + 1) % LangCount);
          RefreshBuiltinEntries (Cfg);
          ConfigSave (Cfg);
        } else if (Sel == 5) {
          ShowDeviceInfo (C, Cfg);
        } else if (Sel == 6) {
          LaunchFvApp (ImageHandle, &ShellGuid);
        } else {
          return;
        }
      }
    }
  }
}
