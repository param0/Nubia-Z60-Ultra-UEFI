/** @file
  Разбор menu.conf с ESP.

  Разбор строгий, по ключам: файл лежит на разделе, который можно подменить
  с любого компьютера, поэтому исполнять его содержимое недопустимо. Никаких
  путей наружу ESP, никаких команд — только известные ключи и значения.
**/
#include "BootMenu.h"
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/LoadedImage.h>
#include <Guid/FileInfo.h>

#define CONF_PATH  L"\\EFI\\bootmenu\\menu.conf"
#define ICON_DIR   L"\\EFI\\bootmenu\\icons\\"

VOID ConfigDefaults (OUT MENU_CONFIG *Cfg)
{
  ZeroMem (Cfg, sizeof (*Cfg));
  Cfg->Theme.Bg         = 0x0E0E11;
  Cfg->Theme.Surface    = 0x17171C;
  Cfg->Theme.Text       = 0xE8E8EC;
  Cfg->Theme.TextDim    = 0x8A8A94;
  Cfg->Theme.Accent     = 0x6E8BFF;
  Cfg->Theme.AccentText = 0x0E0E11;
  Cfg->Theme.Danger     = 0xFF6B6B;
  Cfg->Timeout          = 8;
  Cfg->IconSize         = 96;
  AsciiStrCpyS (Cfg->Default, MAX_STR, "android");
}

STATIC UINT32 ParseHex (CHAR8 *S)
{
  UINT32 V = 0;
  while (*S != '\0') {
    CHAR8 c = *S++;
    UINT32 d;
    if (c >= '0' && c <= '9')      { d = (UINT32)(c - '0'); }
    else if (c >= 'a' && c <= 'f') { d = (UINT32)(c - 'a' + 10); }
    else if (c >= 'A' && c <= 'F') { d = (UINT32)(c - 'A' + 10); }
    else { continue; }
    V = (V << 4) | d;
  }
  return V;
}

STATIC UINTN ParseNum (CHAR8 *S)
{
  UINTN V = 0;
  while (*S >= '0' && *S <= '9') { V = V * 10 + (UINTN)(*S++ - '0'); }
  return V;
}

/** UTF-8 -> UTF-16.

    Побайтовое копирование здесь не годится: файл сохраняется в UTF-8, и
    каждая кириллическая буква распадалась на два мусорных знака. Проверено
    в QEMU: подпись «аварийная загрузка» выводилась одними точками.

    Коды вне базовой плоскости (суррогатные пары) нам не нужны и
    заменяются вопросом — лучше явный знак, чем половина пары. */
STATIC VOID Utf8ToUcs (CHAR8 *In, CHAR16 *Out, UINTN Max)
{
  UINTN  o = 0;
  UINT8 *p = (UINT8 *)In;
  UINT32 c;

  while (*p != 0 && o < Max - 1) {
    if (*p < 0x80) {
      c = *p++;
    } else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
      c = (UINT32)((*p & 0x1F) << 6) | (p[1] & 0x3F);
      p += 2;
    } else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
      c = (UINT32)((*p & 0x0F) << 12) | (UINT32)((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
      p += 3;
    } else if ((*p & 0xF8) == 0xF0) {
      c = L'?';
      p += 4;
    } else {
      c = L'?';
      p += 1;
    }
    Out[o++] = (CHAR16)c;
  }
  Out[o] = L'\0';
}

STATIC CHAR8 *Trim (CHAR8 *S)
{
  CHAR8 *E;
  while (*S == ' ' || *S == '\t') { S++; }
  E = S + AsciiStrLen (S);
  while (E > S && (E[-1] == ' ' || E[-1] == '\t' || E[-1] == '\r')) { E--; }
  *E = '\0';
  return S;
}

/** Прочитать файл с того же тома, с которого запущено приложение. */
STATIC EFI_STATUS ReadFileFromEsp (IN EFI_HANDLE ImageHandle, IN CHAR16 *Path,
                                   OUT VOID **Buf, OUT UINTN *Size)
{
  EFI_STATUS                        Status;
  EFI_LOADED_IMAGE_PROTOCOL        *Li;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root, *File;
  EFI_FILE_INFO                    *Info;
  UINTN                             InfoSize;

  *Buf = NULL; *Size = 0;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
  if (EFI_ERROR (Status)) { return Status; }
  Status = gBS->HandleProtocol (Li->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  if (EFI_ERROR (Status)) { return Status; }
  Status = Fs->OpenVolume (Fs, &Root);
  if (EFI_ERROR (Status)) { return Status; }
  Status = Root->Open (Root, &File, Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) { Root->Close (Root); return Status; }

  InfoSize = sizeof (EFI_FILE_INFO) + 512;
  Info     = AllocateZeroPool (InfoSize);
  if (Info == NULL) { File->Close (File); Root->Close (Root); return EFI_OUT_OF_RESOURCES; }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status)) { FreePool (Info); File->Close (File); Root->Close (Root); return Status; }

  *Size = (UINTN)Info->FileSize;
  FreePool (Info);
  *Buf = AllocateZeroPool (*Size + 1);
  if (*Buf == NULL) { File->Close (File); Root->Close (Root); return EFI_OUT_OF_RESOURCES; }
  Status = File->Read (File, Size, *Buf);

  File->Close (File);
  Root->Close (Root);
  return Status;
}

EFI_STATUS ConfigLoad (IN EFI_HANDLE ImageHandle, OUT MENU_CONFIG *Cfg)
{
  EFI_STATUS  Status;
  CHAR8      *Text, *Line, *Next, *Key, *Val, *Eq;
  UINTN       Size;
  MENU_ENTRY *E = NULL;

  ConfigDefaults (Cfg);

  Status = ReadFileFromEsp (ImageHandle, CONF_PATH, (VOID **)&Text, &Size);
  if (EFI_ERROR (Status)) {
    // Файла нет — меню покажет встроенный набор пунктов. Это не ошибка:
    // первый запуск на чистом ESP должен что-то показывать.
    return Status;
  }

  Line = Text;
  while (Line != NULL && *Line != '\0') {
    Next = AsciiStrStr (Line, "\n");
    if (Next != NULL) { *Next = '\0'; Next++; }

    Key = Trim (Line);
    if (*Key == '\0' || *Key == '#') { Line = Next; continue; }

    if (AsciiStrCmp (Key, "[entry]") == 0) {
      if (Cfg->Count < MAX_ENTRIES) {
        E = &Cfg->Entries[Cfg->Count++];
        ZeroMem (E, sizeof (*E));
      } else {
        E = NULL;
      }
      Line = Next; continue;
    }

    Eq = AsciiStrStr (Key, "=");
    if (Eq == NULL) { Line = Next; continue; }
    *Eq = '\0';
    Val = Trim (Eq + 1);
    Key = Trim (Key);

    if (E == NULL) {
      if      (AsciiStrCmp (Key, "theme.bg") == 0)          { Cfg->Theme.Bg = ParseHex (Val); }
      else if (AsciiStrCmp (Key, "theme.surface") == 0)     { Cfg->Theme.Surface = ParseHex (Val); }
      else if (AsciiStrCmp (Key, "theme.text") == 0)        { Cfg->Theme.Text = ParseHex (Val); }
      else if (AsciiStrCmp (Key, "theme.text_dim") == 0)    { Cfg->Theme.TextDim = ParseHex (Val); }
      else if (AsciiStrCmp (Key, "theme.accent") == 0)      { Cfg->Theme.Accent = ParseHex (Val); }
      else if (AsciiStrCmp (Key, "theme.accent_text") == 0) { Cfg->Theme.AccentText = ParseHex (Val); }
      else if (AsciiStrCmp (Key, "theme.danger") == 0)      { Cfg->Theme.Danger = ParseHex (Val); }
      else if (AsciiStrCmp (Key, "timeout") == 0)           { Cfg->Timeout = ParseNum (Val); }
      else if (AsciiStrCmp (Key, "icon_size") == 0)         { Cfg->IconSize = ParseNum (Val); }
      else if (AsciiStrCmp (Key, "default") == 0)           { AsciiStrCpyS (Cfg->Default, MAX_STR, Val); }
    } else {
      if      (AsciiStrCmp (Key, "id") == 0)       { AsciiStrCpyS (E->Id, MAX_STR, Val); }
      else if (AsciiStrCmp (Key, "title") == 0)    { Utf8ToUcs (Val, E->Title, MAX_STR); }
      else if (AsciiStrCmp (Key, "subtitle") == 0) { Utf8ToUcs (Val, E->Subtitle, MAX_STR); }
      else if (AsciiStrCmp (Key, "icon") == 0) {
        CHAR16 Tmp[MAX_PATH_LEN];
        Utf8ToUcs (Val, Tmp, MAX_PATH_LEN);
        StrCpyS (E->Icon, MAX_PATH_LEN, ICON_DIR);
        StrCatS (E->Icon, MAX_PATH_LEN, Tmp);
      }
      else if (AsciiStrCmp (Key, "action") == 0) {
        if      (AsciiStrCmp (Val, "reboot") == 0)    { E->Action = ActionReboot; }
        else if (AsciiStrCmp (Val, "chainload") == 0) { E->Action = ActionChainload; }
        else if (AsciiStrCmp (Val, "image") == 0)     { E->Action = ActionImage; }
        else if (AsciiStrCmp (Val, "extra") == 0)     { E->Action = ActionExtra; }
        else                                          { E->Action = ActionNone; }
      }
      else if (AsciiStrCmp (Key, "arg") == 0)    { Utf8ToUcs (Val, E->Arg, MAX_PATH_LEN); }
      else if (AsciiStrCmp (Key, "danger") == 0) { E->Danger = (BOOLEAN)(AsciiStrCmp (Val, "yes") == 0); }
    }

    Line = Next;
  }

  FreePool (Text);
  return EFI_SUCCESS;
}
