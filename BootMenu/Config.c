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

#define CONF_PATH      L"\\EFI\\bootmenu\\menu.conf"
#define SETTINGS_PATH  L"\\EFI\\bootmenu\\settings.conf"
#define ICON_DIR       L"\\EFI\\bootmenu\\icons\\"

VOID ConfigDefaults (OUT MENU_CONFIG *Cfg)
{
  ZeroMem (Cfg, sizeof (*Cfg));
  Cfg->PaletteIndex = 0;
  ApplyMd3Palette (&Cfg->Theme, 0);
  Cfg->Lang         = LangEn;
  Cfg->Timeout      = 8;
  Cfg->IconSize     = 72;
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

/** Прочитать файл с ESP: сначала пробуем том приложения, затем перебираем
    все смонтированные SimpleFileSystem (при запуске из FV приложение лежит
    не на ESP). */
STATIC EFI_STATUS ReadFileFromEsp (IN EFI_HANDLE ImageHandle, IN CHAR16 *Path,
                                   OUT VOID **Buf, OUT UINTN *Size)
{
  EFI_STATUS                        Status;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root = NULL, *File = NULL;
  EFI_FILE_INFO                    *Info;
  UINTN                             InfoSize;
  EFI_HANDLE                       *Handles = NULL;
  UINTN                             Count = 0, i;

  *Buf = NULL; *Size = 0;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                    NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || Count == 0) { return EFI_NOT_FOUND; }

  Status = EFI_NOT_FOUND;
  for (i = 0; i < Count; i++) {
    if (IsUsbHandle (Handles[i]) || EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }
    Status = Root->Open (Root, &File, Path, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR (Status)) {
      break;
    }
    Root->Close (Root);
    Root = NULL;
  }
  FreePool (Handles);
  if (EFI_ERROR (Status) || File == NULL) { return EFI_NOT_FOUND; }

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

EFI_STATUS EspReadFile (IN CHAR16 *Path, IN UINTN MaxSize, OUT VOID **Buf, OUT UINTN *Size)
{
  EFI_STATUS Status = ReadFileFromEsp (NULL, Path, Buf, Size);
  if (!EFI_ERROR (Status) && *Size > MaxSize) { FreePool (*Buf); *Buf = NULL; return EFI_BAD_BUFFER_SIZE; }
  return Status;
}

STATIC VOID ParseSettingsBuf (IN CHAR8 *Text, IN OUT MENU_CONFIG *Cfg)
{
  CHAR8 *Line = Text, *Next, *Key, *Eq, *Val;

  while (Line != NULL && *Line != '\0') {
    Next = AsciiStrStr (Line, "\n");
    if (Next != NULL) { *Next = '\0'; Next++; }
    Key = Trim (Line);
    if (*Key == '\0' || *Key == '#') { Line = Next; continue; }
    Eq = AsciiStrStr (Key, "=");
    if (Eq == NULL) { Line = Next; continue; }
    *Eq = '\0';
    Val = Trim (Eq + 1);
    Key = Trim (Key);

    if (AsciiStrCmp (Key, "palette") == 0) {
      Cfg->PaletteIndex = ParseNum (Val) % MD3_PALETTE_COUNT;
      ApplyMd3Palette (&Cfg->Theme, Cfg->PaletteIndex);
    } else if (AsciiStrCmp (Key, "timeout") == 0) {
      Cfg->Timeout = ParseNum (Val);
    } else if (AsciiStrCmp (Key, "lang") == 0) {
      if      (AsciiStrCmp (Val, "ru") == 0) { Cfg->Lang = LangRu; }
      else if (AsciiStrCmp (Val, "zh") == 0) { Cfg->Lang = LangZh; }
      else                                   { Cfg->Lang = LangEn; }
    } else if (AsciiStrCmp (Key, "default") == 0) {
      if (Val[0] != '\0') {
        AsciiStrCpyS (Cfg->Default, MAX_STR, Val);
      }
    } else if (AsciiStrCmp (Key, "offcharge") == 0) {
      Cfg->NoAutoCharge = (BOOLEAN)(Val[0] == '0');
    } else if (AsciiStrCmp (Key, "order") == 0) {
      CHAR8 *P = Val;
      Cfg->BootOrderCount = 0;
      while (P != NULL && *P != '\0' && Cfg->BootOrderCount < MAX_ENTRIES) {
        CHAR8 *Comma = AsciiStrStr (P, ",");
        CHAR8 *Tok;
        if (Comma != NULL) { *Comma = '\0'; }
        Tok = Trim (P);
        if (Tok[0] != '\0') {
          AsciiStrCpyS (Cfg->BootOrder[Cfg->BootOrderCount++], MAX_STR, Tok);
        }
        P = (Comma != NULL) ? (Comma + 1) : NULL;
      }
    }
    Line = Next;
  }
}

BOOLEAN EspFileExists (IN CONST CHAR16 *Path)
{
  EFI_HANDLE *Handles = NULL;
  UINTN       Count = 0, i;

  if (Path == NULL || Path[0] == L'\0') { return FALSE; }
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return FALSE;
  }

  for (i = 0; i < Count; i++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL               *Root = NULL, *File = NULL;
    if (IsUsbHandle (Handles[i]) || EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }
    if (!EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0))) {
      File->Close (File);
      Root->Close (Root);
      FreePool (Handles);
      return TRUE;
    }
    Root->Close (Root);
  }

  FreePool (Handles);
  return FALSE;
}

EFI_STATUS ConfigSave (IN CONST MENU_CONFIG *Cfg)
{
  EFI_STATUS                       Status;
  EFI_HANDLE                      *Handles = NULL;
  UINTN                            Count = 0, i;
  EFI_FILE_PROTOCOL               *BestRoot = NULL;
  EFI_FILE_PROTOCOL               *Dir = NULL, *File = NULL;
  CHAR8                            Buf[1024];
  CHAR8                            OrderBuf[512];
  CONST CHAR8                     *LangCode;
  UINTN                            Len, oi;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || Count == 0) { return EFI_NOT_FOUND; }

  for (i = 0; i < Count; i++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL               *Root = NULL, *EfiDir = NULL;
    if (IsUsbHandle (Handles[i]) || EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }
    if (!EFI_ERROR (Root->Open (Root, &EfiDir, L"\\EFI", EFI_FILE_MODE_READ, 0))) {
      EfiDir->Close (EfiDir);
      BestRoot = Root;
      break;
    }
    Root->Close (Root);
  }
  FreePool (Handles);

  if (BestRoot == NULL) { return EFI_NOT_FOUND; }

  if (!EFI_ERROR (BestRoot->Open (BestRoot, &Dir, L"\\EFI\\bootmenu",
                                  EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                                  EFI_FILE_DIRECTORY)))
  {
    Dir->Close (Dir);
  }

  if (!EFI_ERROR (BestRoot->Open (BestRoot, &File, SETTINGS_PATH,
                                  EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0)))
  {
    File->Delete (File);
    File = NULL;
  }

  Status = BestRoot->Open (BestRoot, &File, SETTINGS_PATH,
                           EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
  if (!EFI_ERROR (Status) && File != NULL) {
    LangCode = (Cfg->Lang == LangRu) ? "ru" : ((Cfg->Lang == LangZh) ? "zh" : "en");
    OrderBuf[0] = '\0';
    for (oi = 0; oi < Cfg->Count; oi++) {
      if (Cfg->Entries[oi].Action == ActionUsbBoot) { continue; }
      if (OrderBuf[0] != '\0') { AsciiStrCatS (OrderBuf, sizeof (OrderBuf), ","); }
      AsciiStrCatS (OrderBuf, sizeof (OrderBuf), Cfg->Entries[oi].Id);
    }
    Len = AsciiSPrint (Buf, sizeof (Buf),
                       "# BootMenu auto-saved settings\nlang = %a\npalette = %u\ntimeout = %u\ndefault = %a\noffcharge = %u\norder = %a\n",
                       LangCode, (UINT32)Cfg->PaletteIndex, (UINT32)Cfg->Timeout,
                       Cfg->Default[0] ? Cfg->Default : "android", Cfg->NoAutoCharge ? 0 : 1, OrderBuf);
    Status = File->Write (File, &Len, Buf);
    File->Flush (File);
    File->Close (File);
  }

  BestRoot->Close (BestRoot);
  return Status;
}

EFI_STATUS ConfigLoad (IN EFI_HANDLE ImageHandle, OUT MENU_CONFIG *Cfg)
{
  EFI_STATUS  Status;
  CHAR8      *Text = NULL, *Line, *Next, *Key, *Val, *Eq;
  UINTN       Size = 0;
  MENU_ENTRY *E = NULL;

  ConfigDefaults (Cfg);

  // Сначала подгружаем автосохранённые настройки (язык, тема, таймер)
  if (!EFI_ERROR (ReadFileFromEsp (ImageHandle, SETTINGS_PATH, (VOID **)&Text, &Size)) && Text != NULL) {
    ParseSettingsBuf (Text, Cfg);
    FreePool (Text);
    Text = NULL;
    Size = 0;
  }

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
      else if (AsciiStrCmp (Key, "palette") == 0)           { Cfg->PaletteIndex = ParseNum (Val) % MD3_PALETTE_COUNT; ApplyMd3Palette (&Cfg->Theme, Cfg->PaletteIndex); }
      else if (AsciiStrCmp (Key, "lang") == 0) {
        if      (AsciiStrCmp (Val, "en") == 0) { Cfg->Lang = LangEn; }
        else if (AsciiStrCmp (Val, "zh") == 0) { Cfg->Lang = LangZh; }
        else                                   { Cfg->Lang = LangRu; }
      }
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
        else if (AsciiStrCmp (Val, "msd") == 0)       { E->Action = ActionMsd; }
        else if (AsciiStrCmp (Val, "games") == 0)     { E->Action = ActionGames; }
        else if (AsciiStrCmp (Val, "settings") == 0)  { E->Action = ActionSettings; }
        else if (AsciiStrCmp (Val, "shell") == 0)     { E->Action = ActionShell; }
        else if (AsciiStrCmp (Val, "extra") == 0)     { E->Action = ActionSettings; }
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

STATIC BOOLEAN HasSuffixCaseInsensitive (IN CONST CHAR16 *Name, IN CONST CHAR16 *Suffix)
{
  UINTN NL = StrLen (Name);
  UINTN SL = StrLen (Suffix);
  UINTN i;
  if (NL < SL) { return FALSE; }
  for (i = 0; i < SL; i++) {
    CHAR16 a = Name[NL - SL + i];
    CHAR16 b = Suffix[i];
    if (a >= L'A' && a <= L'Z') { a = (CHAR16)(a + 32); }
    if (b >= L'A' && b <= L'Z') { b = (CHAR16)(b + 32); }
    if (a != b) { return FALSE; }
  }
  return TRUE;
}

STATIC BOOLEAN StrEqCaseInsensitive (IN CONST CHAR16 *A, IN CONST CHAR16 *B)
{
  while (*A != L'\0' && *B != L'\0') {
    CHAR16 a = *A++, b = *B++;
    if (a >= L'A' && a <= L'Z') { a = (CHAR16)(a + 32); }
    if (b >= L'A' && b <= L'Z') { b = (CHAR16)(b + 32); }
    if (a != b) { return FALSE; }
  }
  return (BOOLEAN)(*A == L'\0' && *B == L'\0');
}

STATIC BOOLEAN EntryIdExists (IN CONST MENU_CONFIG *Cfg, IN CONST CHAR8 *Id)
{
  UINTN i;
  for (i = 0; i < Cfg->Count; i++) {
    if (AsciiStrCmp (Cfg->Entries[i].Id, Id) == 0) { return TRUE; }
  }
  return FALSE;
}

VOID ConfigScanEspCustomEntries (IN OUT MENU_CONFIG *Cfg)
{
  EFI_HANDLE *Handles = NULL;
  UINTN       Count = 0, hi;
  UINT8       InfoBuf[sizeof (EFI_FILE_INFO) + 512];
  UINT8       SubBuf[sizeof (EFI_FILE_INFO) + 512];

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return;
  }

  for (hi = 0; hi < Count; hi++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL               *Root = NULL, *EfiDir = NULL;
    if (IsUsbHandle (Handles[hi]) || EFI_ERROR (gBS->HandleProtocol (Handles[hi], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }
    if (EFI_ERROR (Root->Open (Root, &EfiDir, L"\\EFI", EFI_FILE_MODE_READ, 0))) {
      Root->Close (Root);
      continue;
    }

    EfiDir->SetPosition (EfiDir, 0);
    while (Cfg->Count < MAX_ENTRIES) {
      UINTN          Sz = sizeof (InfoBuf);
      EFI_FILE_INFO *Fi = (EFI_FILE_INFO *)InfoBuf;
      EFI_FILE_PROTOCOL *SubDir = NULL;
      CHAR16         FoundEfi[MAX_STR];
      CHAR16         FoundImg[MAX_STR];
      CHAR8          IdBuf[MAX_STR];
      UINTN          k;

      if (EFI_ERROR (EfiDir->Read (EfiDir, &Sz, Fi)) || Sz == 0) { break; }
      if ((Fi->Attribute & EFI_FILE_DIRECTORY) == 0) { continue; }
      if (Fi->FileName[0] == L'.') { continue; }
      // Skip built-in standard folders already handled
      if (StrEqCaseInsensitive (Fi->FileName, L"BOOT") ||
          StrEqCaseInsensitive (Fi->FileName, L"bootmenu") ||
          StrEqCaseInsensitive (Fi->FileName, L"android") ||
          StrEqCaseInsensitive (Fi->FileName, L"linux") ||
          StrEqCaseInsensitive (Fi->FileName, L"arch") ||
          StrEqCaseInsensitive (Fi->FileName, L"windows") ||
          StrEqCaseInsensitive (Fi->FileName, L"Microsoft") ||
          StrEqCaseInsensitive (Fi->FileName, L"recovery") ||
          StrEqCaseInsensitive (Fi->FileName, L"ios"))
      {
        continue;
      }

      // Build ASCII lowercase id: custom_<folder>
      AsciiStrCpyS (IdBuf, sizeof (IdBuf), "esp_");
      {
        UINTN pos = AsciiStrLen (IdBuf);
        for (k = 0; Fi->FileName[k] != L'\0' && pos < sizeof (IdBuf) - 1; k++) {
          CHAR16 ch = Fi->FileName[k];
          if (ch >= L'A' && ch <= L'Z') { ch = (CHAR16)(ch + 32); }
          if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-') {
            IdBuf[pos++] = (CHAR8)ch;
          }
        }
        IdBuf[pos] = '\0';
      }
      if (EntryIdExists (Cfg, IdBuf)) { continue; }

      if (EFI_ERROR (EfiDir->Open (EfiDir, &SubDir, Fi->FileName, EFI_FILE_MODE_READ, 0))) {
        continue;
      }

      FoundEfi[0] = L'\0';
      FoundImg[0] = L'\0';
      SubDir->SetPosition (SubDir, 0);
      while (TRUE) {
        UINTN          SSz = sizeof (SubBuf);
        EFI_FILE_INFO *SFi = (EFI_FILE_INFO *)SubBuf;
        if (EFI_ERROR (SubDir->Read (SubDir, &SSz, SFi)) || SSz == 0) { break; }
        if ((SFi->Attribute & EFI_FILE_DIRECTORY) != 0) { continue; }
        if (HasSuffixCaseInsensitive (SFi->FileName, L".efi")) {
          // Prefer bootaa64.efi / grubaa64.efi / bootmgfw.efi / boot.efi
          if (FoundEfi[0] == L'\0' ||
              StrEqCaseInsensitive (SFi->FileName, L"bootaa64.efi") ||
              StrEqCaseInsensitive (SFi->FileName, L"grubaa64.efi") ||
              StrEqCaseInsensitive (SFi->FileName, L"bootmgfw.efi") ||
              StrEqCaseInsensitive (SFi->FileName, L"boot.efi"))
          {
            StrCpyS (FoundEfi, ARRAY_SIZE (FoundEfi), SFi->FileName);
          }
        } else if (HasSuffixCaseInsensitive (SFi->FileName, L".img")) {
          if (FoundImg[0] == L'\0' || StrEqCaseInsensitive (SFi->FileName, L"boot.img")) {
            StrCpyS (FoundImg, ARRAY_SIZE (FoundImg), SFi->FileName);
          }
        }
      }
      SubDir->Close (SubDir);

      if (FoundEfi[0] != L'\0' || FoundImg[0] != L'\0') {
        MENU_ENTRY *E = &Cfg->Entries[Cfg->Count++];
        ZeroMem (E, sizeof (*E));
        AsciiStrCpyS (E->Id, MAX_STR, IdBuf);
        StrCpyS (E->Title, MAX_STR, Fi->FileName);
        if (FoundEfi[0] != L'\0') {
          E->Action   = ActionChainload;
          E->IconKind = IconLinux;
          UnicodeSPrint (E->Arg, sizeof (E->Arg), L"\\EFI\\%s\\%s", Fi->FileName, FoundEfi);
          UnicodeSPrint (E->Subtitle, sizeof (E->Subtitle), L"EFI · \\EFI\\%s\\%s", Fi->FileName, FoundEfi);
        } else {
          E->Action   = ActionImage;
          E->IconKind = IconAndroid;
          UnicodeSPrint (E->Arg, sizeof (E->Arg), L"\\EFI\\%s\\%s", Fi->FileName, FoundImg);
          UnicodeSPrint (E->Subtitle, sizeof (E->Subtitle), L"IMG · \\EFI\\%s\\%s", Fi->FileName, FoundImg);
        }
      }
    }

    EfiDir->Close (EfiDir);
    Root->Close (Root);
    break;
  }

  FreePool (Handles);
}

VOID ConfigApplyOrder (IN OUT MENU_CONFIG *Cfg)
{
  MENU_ENTRY Sorted[MAX_ENTRIES];
  BOOLEAN    Used[MAX_ENTRIES];
  UINTN      Out = 0, oi, ei;

  if (Cfg->BootOrderCount == 0 || Cfg->Count <= 1) { return; }
  ZeroMem (Used, sizeof (Used));

  for (oi = 0; oi < Cfg->BootOrderCount && Out < Cfg->Count; oi++) {
    for (ei = 0; ei < Cfg->Count; ei++) {
      if (!Used[ei] && AsciiStrCmp (Cfg->Entries[ei].Id, Cfg->BootOrder[oi]) == 0) {
        Sorted[Out++] = Cfg->Entries[ei];
        Used[ei]      = TRUE;
        break;
      }
    }
  }
  for (ei = 0; ei < Cfg->Count && Out < MAX_ENTRIES; ei++) {
    if (!Used[ei]) {
      Sorted[Out++] = Cfg->Entries[ei];
    }
  }
  CopyMem (Cfg->Entries, Sorted, Out * sizeof (MENU_ENTRY));
  Cfg->Count = Out;
}
