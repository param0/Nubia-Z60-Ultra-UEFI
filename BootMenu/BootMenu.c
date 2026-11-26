/** @file
  Меню загрузки: список пунктов с иконками, тёмная тема, обратный отсчёт.

  Управление намеренно сведено к четырём действиям, потому что на телефоне
  до загрузки системы доступны только кнопки громкости и питание:
    вверх / вниз  — перемещение,
    выбор         — запуск пункта,
    назад         — отмена отсчёта.
  На клавиатуре это стрелки, Enter и Esc; на устройстве — громкость и питание,
  которые прошивка отдаёт теми же скан-кодами.
**/
#include "BootMenu.h"
#include <Protocol/SimpleTextInEx.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/DevicePath.h>
#include <Library/DevicePathLib.h>

#define CARD_H      120
#define CARD_GAP     14
#define PAD          40

// Строка состояния. Раньше сообщение рисовалось прямо из обработчика и
// стиралось ближайшей перерисовкой — то есть его нельзя было прочесть.
STATIC CHAR16  mStatus[192];
STATIC BOOLEAN mStatusDanger;

STATIC VOID SetStatus (CONST CHAR16 *Text, BOOLEAN Danger)
{
  if (Text == NULL) { mStatus[0] = L'\0'; return; }
  StrCpyS (mStatus, ARRAY_SIZE (mStatus), Text);
  mStatusDanger = Danger;
}

STATIC CONST CHAR16 *mBuiltin[][2] = {
  { L"Android",        L"система по умолчанию" },
  { L"Arch Linux ARM", L"aarch64" },
  { L"Recovery",       L"восстановление" },
  { L"Bootloader",     L"fastboot" },
  { L"EDL",            L"аварийная загрузка" }
};

/** Встроенный набор на случай, если menu.conf не прочитан. Без него первый
    запуск на чистом ESP показывал бы пустой экран, и было бы не понять,
    загрузилось ли приложение вообще. */
STATIC VOID FillBuiltin (MENU_CONFIG *Cfg)
{
  STATIC CONST CHAR8 *Ids[]  = { "android", "arch", "recovery", "bootloader", "edl" };
  STATIC CONST CHAR16 *Args[] = { L"", L"", L"recovery", L"bootloader", L"edl" };
  UINTN i;

  for (i = 0; i < 5; i++) {
    MENU_ENTRY *E = &Cfg->Entries[i];
    ZeroMem (E, sizeof (*E));
    AsciiStrCpyS (E->Id, MAX_STR, (CHAR8 *)Ids[i]);
    StrCpyS (E->Title, MAX_STR, (CHAR16 *)mBuiltin[i][0]);
    StrCpyS (E->Subtitle, MAX_STR, (CHAR16 *)mBuiltin[i][1]);
    E->Action = (i == 1) ? ActionChainload : ActionReboot;
    StrCpyS (E->Arg, MAX_PATH_LEN, (CHAR16 *)Args[i]);
    E->Danger = (BOOLEAN)(i == 4);
  }
  Cfg->Count = 5;
}

STATIC VOID LoadIcons (EFI_HANDLE ImageHandle, MENU_CONFIG *Cfg)
{
  UINTN i;
  for (i = 0; i < Cfg->Count; i++) {
    MENU_ENTRY *E = &Cfg->Entries[i];
    if (E->Icon[0] == L'\0') { continue; }
    ImageLoadFile (ImageHandle, E->Icon, &E->IconPixels, &E->IconW, &E->IconH);
  }
}

/** Заглушка иконки: скруглённый квадрат цвета акцента с первой буквой.
    Нужна, чтобы отсутствующий или неразобранный PNG не ломал вид списка. */
STATIC VOID DrawIconFallback (CANVAS *C, MENU_CONFIG *Cfg, MENU_ENTRY *E,
                              INTN X, INTN Y, INTN S)
{
  CHAR16 Ch[2];
  UINT32 Col = E->Danger ? Cfg->Theme.Danger : Cfg->Theme.Accent;

  DrawRounded (C, X, Y, S, S, S / 4, Col);
  Ch[0] = E->Title[0];
  Ch[1] = L'\0';
  DrawText (C, X + S / 2 - 8, Y + S / 2 - 19, Ch, Cfg->Theme.AccentText, TRUE);
}

STATIC UINTN VisibleCount (CANVAS *C)
{
  INTN Room = (INTN)C->H - (PAD + 90) - PAD - 34;   // 34 — строка состояния
  INTN N    = Room / (CARD_H + CARD_GAP);
  if (N < 1) { N = 1; }
  return (UINTN)N;
}

STATIC VOID Render (CANVAS *C, MENU_CONFIG *Cfg, UINTN Sel, INTN Remain)
{
  UINTN i, Vis, Top;
  INTN  y, cardW, iconS;
  CHAR16 Buf[96];

  DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, Cfg->Theme.Bg);

  DrawText (C, PAD, PAD, L"Выбор загрузки", Cfg->Theme.Text, TRUE);
  if (Remain >= 0) {
    UnicodeSPrint (Buf, sizeof (Buf), L"запуск через %d с — любая кнопка отменяет", Remain);
    DrawText (C, PAD, PAD + 46, Buf, Cfg->Theme.TextDim, FALSE);
  }

  cardW = (INTN)C->W - PAD * 2;
  iconS = (INTN)Cfg->IconSize;
  if (iconS > CARD_H - 24) { iconS = CARD_H - 24; }

  // Окно прокрутки: выбранный пункт обязан быть виден, иначе до нижних
  // пунктов нельзя добраться вовсе — на 800x600 так терялись два из пяти.
  Vis = VisibleCount (C);
  if (Vis > Cfg->Count) { Vis = Cfg->Count; }
  if (Sel < Vis / 2)                     { Top = 0; }
  else if (Sel + Vis / 2 >= Cfg->Count)  { Top = Cfg->Count - Vis; }
  else                                   { Top = Sel - Vis / 2; }

  y = PAD + 90;
  for (i = Top; i < Top + Vis; i++) {
    MENU_ENTRY *E     = &Cfg->Entries[i];
    BOOLEAN     Cur   = (BOOLEAN)(i == Sel);
    UINT32      Fill  = Cur ? Cfg->Theme.Accent : Cfg->Theme.Surface;
    UINT32      Title = Cur ? Cfg->Theme.AccentText : Cfg->Theme.Text;
    UINT32      Sub   = Cur ? Cfg->Theme.AccentText : Cfg->Theme.TextDim;
    INTN        ix    = PAD + 20;
    INTN        iy    = y + (CARD_H - iconS) / 2;

    if (E->Danger && !Cur) { Title = Cfg->Theme.Danger; }

    DrawRounded (C, PAD, y, cardW, CARD_H, 22, Fill);
    if (E->IconPixels != NULL) {
      DrawBlt (C, E->IconPixels, E->IconW, E->IconH, ix, iy, (UINTN)iconS, (UINTN)iconS);
    } else {
      DrawIconFallback (C, Cfg, E, ix, iy, iconS);
    }

    {
      // Длинная подпись не должна вылезать за карточку: обрезаем по ширине
      // и ставим многоточие. На экране телефона это заметно сразу.
      CHAR16 Cut[MAX_STR];
      INTN   Avail = cardW - (ix + iconS + 24 - PAD) - 20;
      DrawText (C, ix + iconS + 24, y + 26, E->Title, Title, TRUE);
      TextEllipsize (E->Subtitle, Cut, MAX_STR, Avail, FALSE);
      DrawText (C, ix + iconS + 24, y + 74, Cut, Sub, FALSE);
    }

    y += CARD_H + CARD_GAP;
  }

  // Сколько пунктов осталось за краем — иначе прокрутка незаметна.
  if (Vis < Cfg->Count) {
    UnicodeSPrint (Buf, sizeof (Buf), L"%d/%d", (UINTN)(Sel + 1), Cfg->Count);
    DrawText (C, (INTN)C->W - PAD - (INTN)TextWidth (Buf, FALSE), PAD + 50,
              Buf, Cfg->Theme.TextDim, FALSE);
  }

  if (mStatus[0] != L'\0') {
    DrawText (C, PAD, (INTN)C->H - PAD - (INTN)TextHeight (FALSE), mStatus,
              mStatusDanger ? Cfg->Theme.Danger : Cfg->Theme.TextDim, FALSE);
  }

  CanvasPresent (C);
}

/** Перезагрузка с причиной. На Qualcomm причина передаётся строкой в
    ResetSystem: её читает загрузчик и решает, куда идти. Пустая строка —
    обычная загрузка. */
STATIC VOID DoReboot (CHAR16 *Reason)
{
  UINTN Size = 0;
  VOID *Data = NULL;

  if (Reason != NULL && Reason[0] != L'\0') {
    Size = StrSize (Reason);
    Data = Reason;
  }
  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, Size, Data);
  // Не вернётся. Если вернулось — прошивка причину не поняла.
}

STATIC EFI_STATUS DoChainload (EFI_HANDLE ImageHandle, CHAR16 *Path)
{
  EFI_STATUS                  Status;
  EFI_LOADED_IMAGE_PROTOCOL  *Li;
  EFI_DEVICE_PATH_PROTOCOL   *Dp;
  EFI_HANDLE                  Child = NULL;

  if (Path == NULL || Path[0] == L'\0') { return EFI_INVALID_PARAMETER; }

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
  if (EFI_ERROR (Status)) { return Status; }

  Dp = FileDevicePath (Li->DeviceHandle, Path);
  if (Dp == NULL) { return EFI_OUT_OF_RESOURCES; }

  Status = gBS->LoadImage (FALSE, ImageHandle, Dp, NULL, 0, &Child);
  FreePool (Dp);
  if (EFI_ERROR (Status)) { return Status; }

  return gBS->StartImage (Child, NULL, NULL);
}

STATIC VOID RunEntry (EFI_HANDLE ImageHandle, MENU_ENTRY *E)
{
  EFI_STATUS Status;

  switch (E->Action) {
    case ActionReboot:
      DoReboot (E->Arg);
      SetStatus (L"прошивка не поняла причину перезагрузки", TRUE);
      break;

    case ActionImage:
      // Загрузка Android boot-образа из файла. Образ лежит на том же
      // разделе, поэтому ни Android, ни recovery перепрошивать не нужно:
      // достаточно положить сюда boot.img и recovery.img.
      //
      // Пока не реализовано: для запуска нужен ещё DTB, а он на Qualcomm
      // собирается из dtbo и vendor_boot. Это делается вместе с портом
      // прошивки, когда появится доступ к разделам из UEFI.
      {
        CHAR16 Buf[192];
        UnicodeSPrint (Buf, sizeof (Buf),
                       L"загрузка образа %s: нужен порт прошивки под SM8650", E->Arg);
        SetStatus (Buf, TRUE);
      }
      break;

    case ActionChainload:
      Status = DoChainload (ImageHandle, E->Arg);
      if (EFI_ERROR (Status)) {
        CHAR16 Buf[192];
        UnicodeSPrint (Buf, sizeof (Buf), L"не удалось запустить %s (%r)", E->Arg, Status);
        SetStatus (Buf, TRUE);
      }
      break;

    default:
      break;
  }
}

EFI_STATUS EFIAPI BootMenuMain (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS       Status;
  CANVAS           C;
  MENU_CONFIG      Cfg;
  UINTN            Sel = 0, i;
  INTN             Remain;
  EFI_INPUT_KEY    Key;
  EFI_EVENT        Timer = NULL;
  UINTN            Idx;
  EFI_EVENT        Events[2];
  BOOLEAN          Counting;

  Status = CanvasInit (&C);
  if (EFI_ERROR (Status)) {
    Print (L"нет графического вывода: %r\n", Status);
    return Status;
  }

  Status = ConfigLoad (ImageHandle, &Cfg);
  if (EFI_ERROR (Status) || Cfg.Count == 0) {
    FillBuiltin (&Cfg);
  }
  LoadIcons (ImageHandle, &Cfg);

  for (i = 0; i < Cfg.Count; i++) {
    if (AsciiStrCmp (Cfg.Entries[i].Id, Cfg.Default) == 0) { Sel = i; break; }
  }

  Counting = (BOOLEAN)(Cfg.Timeout > 0);
  Remain   = Counting ? (INTN)Cfg.Timeout : -1;

  gBS->CreateEvent (EVT_TIMER, TPL_CALLBACK, NULL, NULL, &Timer);
  gBS->SetTimer (Timer, TimerPeriodic, 10000000ULL);   // 1 секунда

  Render (&C, &Cfg, Sel, Remain);

  Events[0] = gST->ConIn->WaitForKey;
  Events[1] = Timer;

  while (TRUE) {
    gBS->WaitForEvent (Counting ? 2 : 1, Events, &Idx);

    if (Idx == 1) {
      if (Counting) {
        Remain--;
        if (Remain <= 0) {
          RunEntry (ImageHandle, &Cfg.Entries[Sel]);
          Counting = FALSE;
          Remain   = -1;
        }
        Render (&C, &Cfg, Sel, Remain);
      }
      continue;
    }

    Status = gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
    if (EFI_ERROR (Status)) { continue; }

    // Любое нажатие снимает обратный отсчёт: человек пришёл выбирать.
    if (Counting) { Counting = FALSE; Remain = -1; }

    switch (Key.ScanCode) {
      case SCAN_UP:
        Sel = (Sel == 0) ? Cfg.Count - 1 : Sel - 1;
        SetStatus (NULL, FALSE);
        break;
      case SCAN_DOWN:
        Sel = (Sel + 1) % Cfg.Count;
        SetStatus (NULL, FALSE);
        break;
      case SCAN_ESC:
        Remain = -1;
        break;
      default:
        if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.UnicodeChar == L' ') {
          RunEntry (ImageHandle, &Cfg.Entries[Sel]);
        }
        break;
    }
    Render (&C, &Cfg, Sel, Remain);
  }

  CanvasFree (&C);
  return EFI_SUCCESS;
}
