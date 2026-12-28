/** @file
  Прямой запуск Android boot.img и recovery.img из UEFI (Вариант B, без перезаписи разделов).

  Поддерживает Android Boot Image v3/v4 (GKI на SM8650):
    - чтение целевого .img с ESP (\EFI\recovery\recovery.img или \EFI\android\boot.img);
    - если в recovery.img нет ядра (kernel_size == 0, стандарт GKI v4), берёт ядро из
      \EFI\android\boot.img (если есть) либо напрямую из раздела boot_<slot> на UFS LU4;
    - для Android (boot.img с ramdisk_size == 0) берёт ramdisk из \EFI\android\init_boot.img
      или напрямую из init_boot_<slot> на UFS LU4;
    - подтягивает vendor_ramdisk и bootconfig из vendor_boot_<slot> на UFS LU4;
    - собирает единый initrd (vendor_ramdisk + recovery/init_boot ramdisk + bootconfig trailer);
    - патчит /chosen (initrd-start, initrd-end, bootargs) в DTB (ESP \EFI\bootmenu\cerro.dtb
      или встроенный cerro-live.dtb из FV);
    - выполняет ExitBootServices(), отключает MMU/кэши и передаёт управление ARM64-ядру.
**/
#include "BootMenu.h"
#include "Png.h"
#include <PiDxe.h>
#include <Library/ArmLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/FirmwareVolume2.h>
#include <Protocol/EFIScm.h>
#include <Guid/FileInfo.h>
#include <libfdt.h>

#define ARM64_IMAGE_MAGIC       0x644D5241U  // "ARMd" at offset 0x38
#define BOOT_MAX_ADDR           0xD3FFFFFFULL
#define ALIGN_UP_SZ(Val, Align) (((UINTN)(Val) + ((Align) - 1)) & ~((UINTN)(Align) - 1))

// GUID встроенного cerro-live.dtb в cerro.fdf.inc
STATIC EFI_GUID mCerroLiveDtbGuid = {
  0x8C9A1B2E, 0x4F7D, 0x4A31, { 0x9B, 0x6E, 0x1C, 0x2D, 0x3E, 0x4F, 0x5A, 0x6B }
};

#pragma pack(1)
typedef struct {
  CHAR8  Magic[8];        // "ANDROID!"
  UINT32 KernelSize;
  UINT32 RamdiskSize;
  UINT32 OsVersion;
  UINT32 HeaderSize;
  UINT32 Reserved[4];
  UINT32 HeaderVersion;   // 3 or 4
  CHAR8  Cmdline[1536];
  UINT32 SignatureSize;   // v4
} ANDROID_BOOT_HDR_V4;

typedef struct {
  CHAR8  Magic[8];        // "ANDROID!"
  UINT32 KernelSize;
  UINT32 KernelAddr;
  UINT32 RamdiskSize;
  UINT32 RamdiskAddr;
  UINT32 SecondSize;
  UINT32 SecondAddr;
  UINT32 TagsAddr;
  UINT32 PageSize;
  UINT32 HeaderVersion;   // 0, 1, 2
  UINT32 OsVersion;
  CHAR8  Name[16];
  CHAR8  Cmdline[512];
} ANDROID_BOOT_HDR_V0;

typedef struct {
  CHAR8  Magic[8];        // "VNDRBOOT"
  UINT32 HeaderVersion;   // 3 or 4
  UINT32 PageSize;        // 4096
  UINT32 KernelAddr;
  UINT32 RamdiskAddr;
  UINT32 VendorRamdiskSize;
  CHAR8  Cmdline[2048];
  UINT32 TagsAddr;
  CHAR8  Name[16];
  UINT32 HeaderSize;
  UINT32 DtbSize;
  UINT64 DtbAddr;
  UINT32 VendorRamdiskTableSize;
  UINT32 VendorRamdiskTableEntryNum;
  UINT32 VendorRamdiskTableEntrySize;
  UINT32 BootconfigSize;
} VENDOR_BOOT_HDR_V4;

typedef struct {
  UINT32 Code0;
  UINT32 Code1;
  UINT64 TextOffset;
  UINT64 ImageSize;
  UINT64 Flags;
  UINT64 Res2;
  UINT64 Res3;
  UINT64 Res4;
  UINT32 Magic;
  UINT32 Res5;
} ARM64_KERNEL_HDR;
#pragma pack()

// ------------------------------------------------------------------ UI прогресса

STATIC VOID RenderBootStatus (IN CANVAS *C, IN MENU_CONFIG *Cfg,
                              IN CONST CHAR16 *Title, IN CONST CHAR16 *Detail,
                              IN BOOLEAN IsError)
{
  THEME *T = &Cfg->Theme;
  INTN   Pad = 48;
  INTN   CardW = (INTN)C->W - Pad * 2;
  INTN   CardY = 300;
  INTN   CardH = 360;
  INTN   Cx    = (INTN)C->W / 2;

  DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);
  DrawRoundedOutline (C, Pad, CardY, CardW, CardH, 32, 3,
                      IsError ? T->Danger : T->Accent, T->Surface);

  DrawText (C, Cx - (INTN)TextWidth ((CHAR16 *)Title, TRUE) / 2, CardY + 100,
            (CHAR16 *)Title, IsError ? T->Danger : T->Text, TRUE);
  if (Detail != NULL && Detail[0] != L'\0') {
    CHAR16 Cut[MAX_STR];
    TextEllipsize ((CHAR16 *)Detail, Cut, MAX_STR, CardW - 80, FALSE);
    DrawText (C, Cx - (INTN)TextWidth (Cut, FALSE) / 2, CardY + 185,
              Cut, T->TextDim, FALSE);
  }
  if (IsError) {
    CHAR16 *Hint = L"Press any key to return";
    DrawText (C, Cx - (INTN)TextWidth (Hint, FALSE) / 2, CardY + 275,
              Hint, T->Danger, FALSE);
  }
  CanvasPresent (C);
}

// ------------------------------------------------------------------ Память и чтение

STATIC VOID *AllocLowPages (IN UINTN Bytes, OUT UINTN *OutPages)
{
  EFI_PHYSICAL_ADDRESS Addr = BOOT_MAX_ADDR;
  UINTN                Pages = EFI_SIZE_TO_PAGES (Bytes);
  if (Pages == 0) { Pages = 1; }
  if (EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress, EfiLoaderData, Pages, &Addr))) {
    return NULL;
  }
  if (OutPages != NULL) { *OutPages = Pages; }
  return (VOID *)(UINTN)Addr;
}

STATIC EFI_STATUS ReadEspFilePages (IN CONST CHAR16 *Path,
                                    OUT VOID **OutBuf, OUT UINTN *OutSize, OUT UINTN *OutPages)
{
  EFI_STATUS                        Status;
  EFI_HANDLE                       *Handles = NULL;
  UINTN                             Count = 0, i;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root = NULL, *File = NULL;
  EFI_FILE_INFO                    *Info;
  UINTN                             InfoSize, FileSize, Pages = 0;
  VOID                             *Buf;

  *OutBuf = NULL; *OutSize = 0;
  if (OutPages != NULL) { *OutPages = 0; }

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || Count == 0) { return EFI_NOT_FOUND; }

  Status = EFI_NOT_FOUND;
  for (i = 0; i < Count; i++) {
    if (IsUsbHandle (Handles[i]) || EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }
    Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR (Status)) { break; }
    Root->Close (Root);
    Root = NULL;
  }
  FreePool (Handles);
  if (EFI_ERROR (Status) || File == NULL) { return EFI_NOT_FOUND; }

  InfoSize = sizeof (EFI_FILE_INFO) + 512;
  Info     = AllocateZeroPool (InfoSize);
  if (Info == NULL) { File->Close (File); Root->Close (Root); return EFI_OUT_OF_RESOURCES; }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  FileSize = EFI_ERROR (Status) ? 0 : (UINTN)Info->FileSize;
  FreePool (Info);

  if (EFI_ERROR (Status) || FileSize == 0 || FileSize > 256 * 1024 * 1024) {
    File->Close (File); Root->Close (Root);
    return EFI_UNSUPPORTED;
  }

  Buf = AllocLowPages (FileSize, &Pages);
  if (Buf == NULL) {
    File->Close (File); Root->Close (Root);
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->Read (File, &FileSize, Buf);
  File->Close (File);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)Buf, Pages);
    return Status;
  }

  *OutBuf  = Buf;
  *OutSize = FileSize;
  if (OutPages != NULL) { *OutPages = Pages; }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS FindGptPartition (IN CONST CHAR16 *Name,
                                    OUT EFI_BLOCK_IO_PROTOCOL **OutBlk,
                                    OUT UINT64 *OutAttrs)
{
  EFI_STATUS                  Status;
  EFI_HANDLE                 *Handles = NULL;
  UINTN                       Count = 0, i;
  EFI_PARTITION_INFO_PROTOCOL *PInfo;
  EFI_BLOCK_IO_PROTOCOL       *Blk;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || Count == 0) { return EFI_NOT_FOUND; }

  Status = EFI_NOT_FOUND;
  for (i = 0; i < Count; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiPartitionInfoProtocolGuid, (VOID **)&PInfo)) ||
        PInfo == NULL || PInfo->Type != PARTITION_TYPE_GPT)
    {
      continue;
    }
    if (StrCmp (PInfo->Info.Gpt.PartitionName, Name) == 0) {
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiBlockIoProtocolGuid, (VOID **)&Blk)) &&
          Blk != NULL && Blk->Media != NULL && Blk->Media->MediaPresent)
      {
        if (OutBlk != NULL)   { *OutBlk = Blk; }
        if (OutAttrs != NULL) { *OutAttrs = PInfo->Info.Gpt.Attributes; }
        Status = EFI_SUCCESS;
        break;
      }
    }
  }
  FreePool (Handles);
  return Status;
}

STATIC EFI_STATUS ReadPartitionRange (IN EFI_BLOCK_IO_PROTOCOL *Blk,
                                      IN UINT64 ByteOffset, IN UINTN Bytes,
                                      OUT VOID **OutBuf, OUT UINTN *OutPages)
{
  UINT32  Bs = Blk->Media->BlockSize;
  UINT64  StartLba;
  UINTN   LeadBytes, ReadBytes, Pages = 0;
  UINT8  *Raw;
  EFI_STATUS Status;

  if (Bs == 0) { return EFI_DEVICE_ERROR; }
  StartLba  = ByteOffset / Bs;
  LeadBytes = (UINTN)(ByteOffset % Bs);
  ReadBytes = ALIGN_UP_SZ (LeadBytes + Bytes, Bs);

  Raw = AllocLowPages (ReadBytes, &Pages);
  if (Raw == NULL) { return EFI_OUT_OF_RESOURCES; }

  Status = Blk->ReadBlocks (Blk, Blk->Media->MediaId, StartLba, ReadBytes, Raw);
  if (EFI_ERROR (Status)) {
    gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)Raw, Pages);
    return Status;
  }

  if (LeadBytes != 0) {
    CopyMem (Raw, Raw + LeadBytes, Bytes);
  }
  *OutBuf = Raw;
  if (OutPages != NULL) { *OutPages = Pages; }
  return EFI_SUCCESS;
}

STATIC CONST CHAR16 *GetActiveSlotSuffix (VOID)
{
  UINT64  AttrA = 0, AttrB = 0;
  BOOLEAN HasA = !EFI_ERROR (FindGptPartition (L"boot_a", NULL, &AttrA));
  BOOLEAN HasB = !EFI_ERROR (FindGptPartition (L"boot_b", NULL, &AttrB));
  BOOLEAN ActA = HasA && (((AttrA >> 50) & 1ULL) != 0);
  BOOLEAN ActB = HasB && (((AttrB >> 50) & 1ULL) != 0);
  UINTN   PrioA = HasA ? (UINTN)((AttrA >> 48) & 3ULL) : 0;
  UINTN   PrioB = HasB ? (UINTN)((AttrB >> 48) & 3ULL) : 0;

  if (ActB && !ActA) { return L"_b"; }
  if (ActA && !ActB) { return L"_a"; }
  if (PrioB > PrioA) { return L"_b"; }
  return L"_a";
}

// ------------------------------------------------------------------ Разбор ANDROID! образа

STATIC BOOLEAN ParseAndroidBootHdr (IN CONST UINT8 *Buf, IN UINTN BufLen,
                                    OUT UINTN *KernelOff, OUT UINTN *KernelSize,
                                    OUT UINTN *RamdiskOff, OUT UINTN *RamdiskSize,
                                    OUT CHAR8 *CmdlineOut, IN UINTN CmdlineMax)
{
  const ANDROID_BOOT_HDR_V4 *H4;
  const ANDROID_BOOT_HDR_V0 *H0;
  UINTN PageSize;

  if (BufLen < 4096 || CompareMem (Buf, "ANDROID!", 8) != 0) {
    return FALSE;
  }

  H4 = (const ANDROID_BOOT_HDR_V4 *)Buf;
  if (H4->HeaderVersion == 3 || H4->HeaderVersion == 4) {
    PageSize    = 4096;
    *KernelOff  = PageSize;
    *KernelSize = H4->KernelSize;
    *RamdiskOff = PageSize + ALIGN_UP_SZ (H4->KernelSize, PageSize);
    *RamdiskSize = H4->RamdiskSize;
    if (CmdlineOut != NULL && CmdlineMax > 0) {
      UINTN CopyLen = (CmdlineMax - 1 < sizeof (H4->Cmdline)) ? (CmdlineMax - 1) : sizeof (H4->Cmdline);
      CopyMem (CmdlineOut, H4->Cmdline, CopyLen);
      CmdlineOut[CopyLen] = '\0';
    }
    return TRUE;
  }

  H0 = (const ANDROID_BOOT_HDR_V0 *)Buf;
  PageSize = H0->PageSize;
  if (PageSize < 512 || PageSize > 65536) { PageSize = 4096; }
  *KernelOff   = PageSize;
  *KernelSize  = H0->KernelSize;
  *RamdiskOff  = PageSize + ALIGN_UP_SZ (H0->KernelSize, PageSize);
  *RamdiskSize = H0->RamdiskSize;
  if (CmdlineOut != NULL && CmdlineMax > 0) {
    UINTN CopyLen = (CmdlineMax - 1 < sizeof (H0->Cmdline)) ? (CmdlineMax - 1) : sizeof (H0->Cmdline);
    CopyMem (CmdlineOut, H0->Cmdline, CopyLen);
    CmdlineOut[CopyLen] = '\0';
  }
  return TRUE;
}

// ------------------------------------------------------------------ Распаковка gzip ядра

STATIC EFI_STATUS MaybeDecompressGzipKernel (IN CONST UINT8 *In, IN UINTN InLen,
                                             OUT UINT8 **OutBuf, OUT UINTN *OutLen,
                                             OUT UINTN *OutPages)
{
  UINTN  Pos, OutCap, Written = 0, Pages = 0;
  UINT8  Flg;
  UINT8 *Dst;
  EFI_STATUS Status;

  *OutBuf = NULL; *OutLen = 0; *OutPages = 0;
  if (InLen < 18 || In[0] != 0x1F || In[1] != 0x8B || In[2] != 0x08) {
    return EFI_UNSUPPORTED;
  }

  Flg = In[3];
  Pos = 10;
  if (Flg & 0x04) { // FEXTRA
    if (Pos + 2 > InLen) { return EFI_DEVICE_ERROR; }
    Pos += 2 + ((UINTN)In[Pos] | ((UINTN)In[Pos + 1] << 8));
  }
  if (Flg & 0x08) { // FNAME
    while (Pos < InLen && In[Pos] != 0) { Pos++; }
    Pos++;
  }
  if (Flg & 0x10) { // FCOMMENT
    while (Pos < InLen && In[Pos] != 0) { Pos++; }
    Pos++;
  }
  if (Flg & 0x02) { // FHCRC
    Pos += 2;
  }
  if (Pos + 8 >= InLen) { return EFI_DEVICE_ERROR; }

  // ISIZE в последних 4 байтах gzip (mod 2^32)
  OutCap = (UINTN)In[InLen - 4] | ((UINTN)In[InLen - 3] << 8) |
           ((UINTN)In[InLen - 2] << 16) | ((UINTN)In[InLen - 1] << 24);
  if (OutCap < InLen || OutCap > 128 * 1024 * 1024) {
    OutCap = 64 * 1024 * 1024;
  }

  Dst = AllocLowPages (OutCap, &Pages);
  if (Dst == NULL) { return EFI_OUT_OF_RESOURCES; }

  Status = InflateRaw (In + Pos, InLen - Pos - 8, Dst, OutCap, &Written);
  if (EFI_ERROR (Status)) {
    gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)Dst, Pages);
    return Status;
  }

  *OutBuf   = Dst;
  *OutLen   = Written;
  *OutPages = Pages;
  return EFI_SUCCESS;
}

// ------------------------------------------------------------------ Чтение DTB из FV

STATIC EFI_STATUS ReadFvRawSection (IN EFI_GUID *FileGuid, OUT VOID **OutBuf, OUT UINTN *OutSize)
{
  EFI_STATUS                     Status;
  EFI_HANDLE                    *Handles = NULL;
  UINTN                          Count = 0, i;
  EFI_FIRMWARE_VOLUME2_PROTOCOL *Fv;
  VOID                          *Buf = NULL;
  UINTN                          BufSize = 0;
  UINT32                         Auth = 0;

  *OutBuf = NULL; *OutSize = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiFirmwareVolume2ProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) { return Status; }

  Status = EFI_NOT_FOUND;
  for (i = 0; i < Count; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiFirmwareVolume2ProtocolGuid, (VOID **)&Fv))) {
      continue;
    }
    Buf = NULL; BufSize = 0;
    Status = Fv->ReadSection (Fv, FileGuid, EFI_SECTION_RAW, 0, &Buf, &BufSize, &Auth);
    if (!EFI_ERROR (Status) && Buf != NULL && BufSize > 0) {
      *OutBuf  = Buf;
      *OutSize = BufSize;
      Status   = EFI_SUCCESS;
      break;
    }
  }
  FreePool (Handles);
  return Status;
}

STATIC VOID AppendBcIfMissing (IN OUT CHAR8 *Dst, IN UINTN DstMax,
                               IN CONST CHAR8 *Existing,
                               IN CONST CHAR8 *Key, IN CONST CHAR8 *Val)
{
  CHAR8 Line[160];
  if (Existing != NULL && AsciiStrStr (Existing, Key) != NULL) {
    return;
  }
  AsciiSPrint (Line, sizeof (Line), "%a = \"%a\"\n", Key, Val);
  AsciiStrCatS (Dst, DstMax, Line);
}

// Строка "Key=значение" из device.conf -> androidboot.Key; нет файла или ключа - Default (NULL: ключ не добавлять).
STATIC VOID AppendDeviceId (IN OUT CHAR8 *Dst, IN UINTN DstMax, IN CONST CHAR8 *VendorBc,
                            IN CONST UINT8 *Conf, IN UINTN ConfSize, IN CONST CHAR8 *Key, IN CONST CHAR8 *Default OPTIONAL)
{
  CHAR8  Name[48], Val[65];
  UINTN  KeyLen = AsciiStrLen (Key), p = 0, n = 0;

  while (Conf != NULL && p < ConfSize) {
    if (p + KeyLen < ConfSize && CompareMem (Conf + p, Key, KeyLen) == 0 && Conf[p + KeyLen] == '=') {
      for (p += KeyLen + 1; p < ConfSize && n < sizeof (Val) - 1; p++) {
        CHAR8 c = (CHAR8)Conf[p];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.')) { break; }
        Val[n++] = c;
      }
      break;
    }
    while (p < ConfSize && Conf[p] != '\n') { p++; }
    p++;
  }
  Val[n] = '\0';
  if (n == 0 && Default == NULL) { return; }
  AsciiSPrint (Name, sizeof (Name), "androidboot.%a", Key);
  AppendBcIfMissing (Dst, DstMax, VendorBc, Name, n != 0 ? Val : Default);
}

// ------------------------------------------------------------------ Основная функция запуска

/** Автоматически синхронизирует поле os_version (Android version + security patch level)
    в заголовке раздела boot_<slot> с целевым boot.img/recovery.img прямо на телефоне.
    Позволяет запускать ЛЮБОЙ Android ROM с любым патчем безопасности без ПК и пересборки UEFI:
    при несовпадении UEFI обновляет 4 байта os_ver в 1-м секторе boot_<slot> и делает тёплый ребут,
    после чего Qualcomm ABL передаёт в TrustZone KeyMint уже актуальную дату патча. */
STATIC VOID AutoSyncBootOsVer (IN CANVAS *C, IN MENU_CONFIG *Cfg,
                               IN CONST UINT8 *TargetImg, IN UINTN TargetSize,
                               IN CONST CHAR16 *Slot)
{
  UINT32                 TargetOsVer = 0;
  EFI_BLOCK_IO_PROTOCOL *BootBlk = NULL;
  CHAR16                 PartName[32];
  UINTN                  BlkSize;
  UINT8                 *Buf;
  ANDROID_BOOT_HDR_V4   *BHdr;
  EFI_STATUS             Status;

  if (TargetImg == NULL || TargetSize < sizeof (ANDROID_BOOT_HDR_V4)) { return; }
  if (CompareMem (TargetImg, "ANDROID!", 8) != 0) { return; }

  {
    const ANDROID_BOOT_HDR_V4 *Th = (const ANDROID_BOOT_HDR_V4 *)TargetImg;
    if (Th->HeaderVersion >= 3) {
      TargetOsVer = Th->OsVersion;
    } else {
      const ANDROID_BOOT_HDR_V0 *Th0 = (const ANDROID_BOOT_HDR_V0 *)TargetImg;
      TargetOsVer = Th0->OsVersion;
    }
  }
  if (TargetOsVer == 0) { return; }

  UnicodeSPrint (PartName, sizeof (PartName), L"boot%s", Slot);
  if (EFI_ERROR (FindGptPartition (PartName, &BootBlk, NULL)) || BootBlk == NULL || BootBlk->Media == NULL) {
    return;
  }

  BlkSize = BootBlk->Media->BlockSize;
  if (BlkSize < 4096) { BlkSize = 4096; }
  Buf = AllocateZeroPool (BlkSize);
  if (Buf == NULL) { return; }

  Status = BootBlk->ReadBlocks (BootBlk, BootBlk->Media->MediaId, 0, BlkSize, Buf);
  if (EFI_ERROR (Status)) {
    FreePool (Buf);
    return;
  }

  BHdr = (ANDROID_BOOT_HDR_V4 *)Buf;
  // Патчим ТОЛЬКО наш UEFI-образ (ANDROID! v4, kernel < 16 МБ)
  if (CompareMem (BHdr->Magic, "ANDROID!", 8) == 0 &&
      BHdr->HeaderVersion == 4 &&
      BHdr->KernelSize > 0 && BHdr->KernelSize < 16 * 1024 * 1024 &&
      BHdr->OsVersion != TargetOsVer)
  {
    UINT32 Yr = 2000 + ((TargetOsVer >> 4) & 0x7F);
    UINT32 Mo = TargetOsVer & 0xF;
    CHAR16 Info[128];

    //
    // ЗДЕСЬ НЕЛЬЗЯ ПИСАТЬ В boot_<slot> И НЕЛЬЗЯ ДЕЛАТЬ ТЁПЛЫЙ СБРОС.
    //
    // Первая версия этого места правила 4 байта прямо в первом секторе
    // boot_<slot> и звала ResetSystem (EfiResetWarm). Телефон после этого
    // не поднимался: уходил в режим дампа памяти Qualcomm (USB 19d2:0112),
    // и возвращался только перепрошивкой boot_a из fastboot.
    //
    // Причин две, и каждой хватает:
    //   1. запись в первый сектор рушит хеш AVB этого же раздела -- образ,
    //      из которого мы сейчас выполняемся, становится неподписанным;
    //   2. на Qualcomm тёплый сброс -- это путь аварийного дампа, а не
    //      обычная перезагрузка (обычная -- EfiResetCold).
    //
    // Поэтому дату патча здесь только ПОКАЗЫВАЕМ. Перенести её в заголовок
    // может лишь тот, у кого есть ключ AVB: cerro-uefi/sync-uefi-patchlevel.sh
    // патчит те же 4 байта и переподписывает образ целиком.
    //
    (VOID)Status;
    UnicodeSPrint (Info, sizeof (Info),
                   (Cfg->Lang == LangRu)
                     ? L"Патч ROM %u-%02u, в %s другой. /data может не расшифроваться"
                     : L"ROM patch %u-%02u differs from %s. /data may not decrypt",
                   Yr, Mo, PartName);
    RenderBootStatus (C, Cfg,
                      (Cfg->Lang == LangRu) ? L"Дата патча безопасности" : L"Security patch level",
                      Info, FALSE);
    gBS->Stall (2500000);
  }

  FreePool (Buf);
}

EFI_STATUS BootAndroidImage (IN EFI_HANDLE ImageHandle, IN CANVAS *C, IN MENU_CONFIG *Cfg,
                             IN CONST CHAR16 *ImagePath, IN BOOLEAN IsRecovery)
{
  EFI_STATUS             Status;
  CONST CHAR16          *Slot = GetActiveSlotSuffix ();
  CHAR16                 PartName[32];
  CHAR16                 Msg[160];

  // Исходный образ с ESP
  UINT8                 *EspImg = NULL;
  UINTN                  EspImgSize = 0, EspImgPages = 0;
  UINTN                  ImgKOff = 0, ImgKSize = 0, ImgROff = 0, ImgRSize = 0;
  CHAR8                  ImgCmd[512];

  // Ядро (может прийти из EspImg, \EFI\android\boot.img или boot_<slot>)
  UINT8                 *KernelSrc = NULL;
  UINTN                  KernelSrcSize = 0;
  UINT8                 *KernelExtraBuf = NULL;
  UINTN                  KernelExtraPages = 0;
  UINT8                 *KernelUncomp = NULL;
  UINTN                  KernelUncompPages = 0;

  // Основной ramdisk (из EspImg или init_boot_<slot>)
  UINT8                 *MainRd = NULL;
  UINTN                  MainRdSize = 0;
  UINT8                 *MainRdExtraBuf = NULL;
  UINTN                  MainRdExtraPages = 0;

  // vendor_boot_<slot>
  EFI_BLOCK_IO_PROTOCOL *VbBlk = NULL;
  UINT8                 *VbHdrBuf = NULL;
  UINTN                  VbHdrPages = 0;
  UINT8                 *VendorRd = NULL;
  UINTN                  VendorRdSize = 0, VendorRdPages = 0;
  UINT8                 *VendorBc = NULL;
  UINTN                  VendorBcSize = 0, VendorBcPages = 0;

  // Финальные буферы
  UINT8                 *KernelAlloc = NULL;
  UINTN                  KernelAllocPages = 0;
  UINT64                 KernelEntry = 0;
  UINTN                  KernelImgSz = 0;
  UINT8                 *InitrdBuf = NULL;
  UINTN                  InitrdTotalSize = 0, InitrdPages = 0;
  UINT8                 *DtbRaw = NULL;
  UINTN                  DtbRawSize = 0, DtbRawPages = 0;
  BOOLEAN                DtbRawFromPool = FALSE;
  VOID                  *DtbBuf = NULL;
  UINTN                  DtbBufSize = 0, DtbPages = 0;

  ZeroMem (ImgCmd, sizeof (ImgCmd));

  // 1. Читаем целевой образ с ESP
  UnicodeSPrint (Msg, sizeof (Msg), L"Reading %s ...", ImagePath);
  RenderBootStatus (C, Cfg, IsRecovery ? L"Booting Recovery" : L"Booting Android", Msg, FALSE);

  Status = ReadEspFilePages (ImagePath, (VOID **)&EspImg, &EspImgSize, &EspImgPages);
  if (EFI_ERROR (Status)) {
    UnicodeSPrint (Msg, sizeof (Msg), L"Cannot read %s (%r)", ImagePath, Status);
    goto Fail;
  }

  if (!ParseAndroidBootHdr (EspImg, EspImgSize, &ImgKOff, &ImgKSize, &ImgROff, &ImgRSize, ImgCmd, sizeof (ImgCmd))) {
    UnicodeSPrint (Msg, sizeof (Msg), L"Invalid ANDROID! header in %s", ImagePath);
    Status = EFI_UNSUPPORTED;
    goto Fail;
  }

  // Авто-синхронизация security patch level в boot_<slot> для TrustZone KeyMint (без ПК и Linux!)
  AutoSyncBootOsVer (C, Cfg, EspImg, EspImgSize, Slot);

  // 2. Определяем источник ядра
  if (ImgKSize > 0 && ImgKOff + ImgKSize <= EspImgSize) {
    KernelSrc     = EspImg + ImgKOff;
    KernelSrcSize = ImgKSize;
  } else {
    // GKI v4 recovery.img (kernel_size == 0): сначала пробуем \EFI\android\boot.img, затем boot_<slot>
    UINTN KOff = 0, KSize = 0, ROff = 0, RSize = 0;
    UINT8 *BootEsp = NULL;
    UINTN  BootEspSize = 0, BootEspPages = 0;

    if (!IsRecovery || EFI_ERROR (ReadEspFilePages (L"\\EFI\\android\\boot.img", (VOID **)&BootEsp, &BootEspSize, &BootEspPages))) {
      BootEsp = NULL;
    }
    if (BootEsp != NULL && ParseAndroidBootHdr (BootEsp, BootEspSize, &KOff, &KSize, &ROff, &RSize, NULL, 0) &&
        KSize > 0 && KOff + KSize <= BootEspSize)
    {
      KernelExtraBuf   = BootEsp;
      KernelExtraPages = BootEspPages;
      KernelSrc        = BootEsp + KOff;
      KernelSrcSize    = KSize;
    } else {
      if (BootEsp != NULL) { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)BootEsp, BootEspPages); }
      EFI_BLOCK_IO_PROTOCOL *BootBlk = NULL;
      UINT8 *BHdr = NULL;
      UINTN  BHdrPages = 0;

      UnicodeSPrint (PartName, sizeof (PartName), L"boot%s", Slot);
      UnicodeSPrint (Msg, sizeof (Msg), L"Reading kernel from %s ...", PartName);
      RenderBootStatus (C, Cfg, IsRecovery ? L"Booting Recovery" : L"Booting Android", Msg, FALSE);

      Status = FindGptPartition (PartName, &BootBlk, NULL);
      if (EFI_ERROR (Status)) {
        UnicodeSPrint (Msg, sizeof (Msg), L"Partition %s not found (%r)", PartName, Status);
        goto Fail;
      }
      Status = ReadPartitionRange (BootBlk, 0, 4096, (VOID **)&BHdr, &BHdrPages);
      if (EFI_ERROR (Status)) {
        UnicodeSPrint (Msg, sizeof (Msg), L"Read %s header failed (%r)", PartName, Status);
        goto Fail;
      }
      if (!ParseAndroidBootHdr (BHdr, 4096, &KOff, &KSize, &ROff, &RSize, NULL, 0) || KSize == 0) {
        gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)BHdr, BHdrPages);
        UnicodeSPrint (Msg, sizeof (Msg), L"No kernel in %s", PartName);
        Status = EFI_NOT_FOUND;
        goto Fail;
      }
      gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)BHdr, BHdrPages);

      Status = ReadPartitionRange (BootBlk, KOff, KSize, (VOID **)&KernelExtraBuf, &KernelExtraPages);
      if (EFI_ERROR (Status)) {
        UnicodeSPrint (Msg, sizeof (Msg), L"Read %s kernel failed (%r)", PartName, Status);
        goto Fail;
      }
      KernelSrc     = KernelExtraBuf;
      KernelSrcSize = KSize;
    }
  }

  // 3. Определяем основной ramdisk (recovery ramdisk или init_boot ramdisk)
  if (ImgRSize > 0 && ImgROff + ImgRSize <= EspImgSize) {
    MainRd     = EspImg + ImgROff;
    MainRdSize = ImgRSize;
  } else if (!IsRecovery) {
    // GKI v4 boot.img (ramdisk_size == 0): пробуем \EFI\android\init_boot.img, иначе init_boot_<slot>
    UINTN KOff = 0, KSize = 0, ROff = 0, RSize = 0;
    UINT8 *IbEsp = NULL;
    UINTN  IbEspSize = 0, IbEspPages = 0;

    if (!EFI_ERROR (ReadEspFilePages (L"\\EFI\\android\\init_boot.img", (VOID **)&IbEsp, &IbEspSize, &IbEspPages)) &&
        ParseAndroidBootHdr (IbEsp, IbEspSize, &KOff, &KSize, &ROff, &RSize, NULL, 0) &&
        RSize > 0 && ROff + RSize <= IbEspSize)
    {
      MainRdExtraBuf   = IbEsp;
      MainRdExtraPages = IbEspPages;
      MainRd           = IbEsp + ROff;
      MainRdSize       = RSize;
    } else {
      if (IbEsp != NULL) { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)IbEsp, IbEspPages); }
      EFI_BLOCK_IO_PROTOCOL *IbBlk = NULL;
      UINT8 *IbHdr = NULL;
      UINTN  IbHdrPages = 0;

      UnicodeSPrint (PartName, sizeof (PartName), L"init_boot%s", Slot);
      UnicodeSPrint (Msg, sizeof (Msg), L"Reading ramdisk from %s ...", PartName);
      RenderBootStatus (C, Cfg, L"Booting Android", Msg, FALSE);

      if (!EFI_ERROR (FindGptPartition (PartName, &IbBlk, NULL)) &&
          !EFI_ERROR (ReadPartitionRange (IbBlk, 0, 4096, (VOID **)&IbHdr, &IbHdrPages)))
      {
        if (ParseAndroidBootHdr (IbHdr, 4096, &KOff, &KSize, &ROff, &RSize, NULL, 0) && RSize > 0) {
          if (!EFI_ERROR (ReadPartitionRange (IbBlk, ROff, RSize, (VOID **)&MainRdExtraBuf, &MainRdExtraPages))) {
            MainRd     = MainRdExtraBuf;
            MainRdSize = RSize;
          }
        }
        gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)IbHdr, IbHdrPages);
      }
    }
  }

  // 4. Читаем vendor_boot_<slot> (vendor_ramdisk + bootconfig)
  UnicodeSPrint (PartName, sizeof (PartName), L"vendor_boot%s", Slot);
  UnicodeSPrint (Msg, sizeof (Msg), L"Reading %s ...", PartName);
  RenderBootStatus (C, Cfg, IsRecovery ? L"Booting Recovery" : L"Booting Android", Msg, FALSE);

  if (!EFI_ERROR (FindGptPartition (PartName, &VbBlk, NULL)) &&
      !EFI_ERROR (ReadPartitionRange (VbBlk, 0, 4096, (VOID **)&VbHdrBuf, &VbHdrPages)))
  {
    const VENDOR_BOOT_HDR_V4 *Vh = (const VENDOR_BOOT_HDR_V4 *)VbHdrBuf;
    if (CompareMem (Vh->Magic, "VNDRBOOT", 8) == 0 && (Vh->HeaderVersion == 3 || Vh->HeaderVersion == 4)) {
      UINTN Ps = (Vh->PageSize >= 2048 && Vh->PageSize <= 65536) ? Vh->PageSize : 4096;
      UINTN Off = ALIGN_UP_SZ (Vh->HeaderSize, Ps);

      if (Vh->VendorRamdiskSize > 0) {
        if (!EFI_ERROR (ReadPartitionRange (VbBlk, Off, Vh->VendorRamdiskSize, (VOID **)&VendorRd, &VendorRdPages))) {
          VendorRdSize = Vh->VendorRamdiskSize;
        }
      }
      Off += ALIGN_UP_SZ (Vh->VendorRamdiskSize, Ps);
      Off += ALIGN_UP_SZ (Vh->DtbSize, Ps);
      if (Vh->HeaderVersion >= 4) {
        Off += ALIGN_UP_SZ (Vh->VendorRamdiskTableSize, Ps);
        if (Vh->BootconfigSize > 0 && Vh->BootconfigSize < 65536) {
          if (!EFI_ERROR (ReadPartitionRange (VbBlk, Off, Vh->BootconfigSize, (VOID **)&VendorBc, &VendorBcPages))) {
            VendorBcSize = Vh->BootconfigSize;
          }
        }
      }
    }
    gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)VbHdrBuf, VbHdrPages);
    VbHdrBuf = NULL;
  }

  // 5. Распаковываем ядро (если gzip) и размещаем по ARM64 Linux Boot Protocol (выравнивание 2 МБ + TextOffset)
  RenderBootStatus (C, Cfg, IsRecovery ? L"Booting Recovery" : L"Booting Android",
                    L"Preparing ARM64 kernel ...", FALSE);

  if (KernelSrcSize >= 18 && KernelSrc[0] == 0x1F && KernelSrc[1] == 0x8B) {
    Status = MaybeDecompressGzipKernel (KernelSrc, KernelSrcSize, &KernelUncomp, &KernelSrcSize, &KernelUncompPages);
    if (EFI_ERROR (Status)) {
      UnicodeSPrint (Msg, sizeof (Msg), L"Kernel gzip inflate failed (%r)", Status);
      goto Fail;
    }
    KernelSrc = KernelUncomp;
  }

  if (KernelSrcSize < sizeof (ARM64_KERNEL_HDR)) {
    UnicodeSPrint (Msg, sizeof (Msg), L"Kernel too small (%u bytes)", (UINT32)KernelSrcSize);
    Status = EFI_UNSUPPORTED;
    goto Fail;
  }

  {
    const ARM64_KERNEL_HDR *KH = (const ARM64_KERNEL_HDR *)KernelSrc;
    UINT64 TextOff = 0;
    UINTN  ImgSz   = KernelSrcSize;
    UINTN  Align2M = 0x200000;
    UINT64 Base;

    if (KH->Magic == ARM64_IMAGE_MAGIC) {
      TextOff = KH->TextOffset;
      if (KH->ImageSize > ImgSz && KH->ImageSize < 256 * 1024 * 1024) {
        ImgSz = (UINTN)KH->ImageSize;
      }
    }

    KernelAlloc = AllocLowPages (ImgSz + Align2M + (UINTN)TextOff, &KernelAllocPages);
    if (KernelAlloc == NULL) {
      UnicodeSPrint (Msg, sizeof (Msg), L"Out of memory for kernel (%u MB)", (UINT32)(ImgSz / (1024 * 1024)));
      Status = EFI_OUT_OF_RESOURCES;
      goto Fail;
    }
    Base        = ALIGN_UP_SZ ((UINTN)KernelAlloc, Align2M);
    KernelEntry = Base + TextOff;
    KernelImgSz = ImgSz;
    ZeroMem ((VOID *)(UINTN)KernelEntry, ImgSz);
    CopyMem ((VOID *)(UINTN)KernelEntry, KernelSrc, KernelSrcSize);
  }

  // 6. Собираем единый initrd: vendor_ramdisk (4B-aligned) + main_ramdisk (4B-aligned) + bootconfig + trailer (20 байт)
  RenderBootStatus (C, Cfg, IsRecovery ? L"Booting Recovery" : L"Booting Android",
                    L"Assembling initrd + bootconfig ...", FALSE);
  {
    CHAR8  SlotA[4];
    CHAR8 *VendorBcStr = NULL;
    CHAR8  BcExtra[1536];
    UINT8 *DevConf = NULL;
    UINTN  DevConfSize = 0, DevConfPages = 0;
    UINTN  BcExtraLen, BcRawLen, BcPadLen, Off = 0, i;
    UINT32 Csum = 0;

    SlotA[0] = (CHAR8)Slot[0];
    SlotA[1] = (CHAR8)Slot[1];
    SlotA[2] = '\0';

    if (VendorBc != NULL && VendorBcSize > 0) {
      VendorBcStr = AllocateZeroPool (VendorBcSize + 2);
      if (VendorBcStr != NULL) {
        CopyMem (VendorBcStr, VendorBc, VendorBcSize);
        VendorBcStr[VendorBcSize] = '\0';
      }
    }

    // Номера этого телефона - только из файла на его ESP: в исходниках и в образе их быть не должно.
    if (EFI_ERROR (ReadEspFilePages (L"\\EFI\\bootmenu\\device.conf", (VOID **)&DevConf, &DevConfSize, &DevConfPages))) {
      DevConf = NULL; DevConfSize = 0;
    }

    BcExtra[0] = '\0';
    if (VendorBcSize > 0 && VendorBc[VendorBcSize - 1] != '\n') {
      AsciiStrCatS (BcExtra, sizeof (BcExtra), "\n");
    }

    // Добавляем только отсутствующие в vendor_boot ключи (дубликат с '=' ломает xbc_init!)
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.hardware",              "qcom");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.bootdevice",            "1d84000.ufshc");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.boot_devices",          "soc/1d84000.ufshc");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.usbcontroller",         "a600000.dwc3");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.slot_suffix",           SlotA);
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.verifiedbootstate",     "orange");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.dynamic_partitions",    "true");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.fstab_suffix",          "default");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.keymaster",             "1");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.baseband",              "msm");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.console",               "0");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.avb_version",           "1.4");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.hardware.cpu.pagesize", "4096");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.load_modules_parallel", "true");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.memcg",                 "1");
    AppendDeviceId (BcExtra, sizeof (BcExtra), VendorBcStr, DevConf, DevConfSize, "serialno", "cerro");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.dtb_idx",               "1");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.dtbo_idx",              "3");
    AppendDeviceId (BcExtra, sizeof (BcExtra), VendorBcStr, DevConf, DevConfSize, "emmcid", NULL);
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.product.vendor.sku",    "pineapple");
    AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.force_normal_boot",     "0");
    if (IsRecovery) {
      AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.mode",                "recovery");
    } else {
      if (gAndroidCharger) {
        AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.mode",              "charger");
      }
      AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.vbmeta.avb_version",         "1.0");
      AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.vbmeta.device_state",        "unlocked");
      AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.vbmeta.hash_alg",            "sha256");
      AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.vbmeta.invalidate_on_error", "yes");
      AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.vendor.qspa.modem",          "enabled");
      AppendBcIfMissing (BcExtra, sizeof (BcExtra), VendorBcStr, "androidboot.vendor.qspa.nav",            "enabled");
    }

    if (VendorBcStr != NULL) { FreePool (VendorBcStr); }
    if (DevConf != NULL) { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)DevConf, DevConfPages); DevConf = NULL; }

    BcExtraLen  = AsciiStrLen (BcExtra);
    BcRawLen    = VendorBcSize + BcExtraLen;
    BcPadLen    = ALIGN_UP_SZ (BcRawLen + 1, 4);

    // ВАЖНО: vendor_ramdisk и main_ramdisk (LZ4 legacy) склеиваются СТРОГО встык
    // без нулевого паддинга между ними, иначе unlz4 читает 0x00 как старший байт
    // следующего chunk_size! Выравнивается по 4 байта только сам bootconfig (BcPadLen).
    InitrdTotalSize = VendorRdSize + MainRdSize + BcPadLen + 20;
    InitrdBuf = AllocLowPages (InitrdTotalSize, &InitrdPages);
    if (InitrdBuf == NULL) {
      UnicodeSPrint (Msg, sizeof (Msg), L"Out of memory for initrd (%u MB)", (UINT32)(InitrdTotalSize / (1024 * 1024)));
      Status = EFI_OUT_OF_RESOURCES;
      goto Fail;
    }
    ZeroMem (InitrdBuf, InitrdTotalSize);

    if (VendorRd != NULL && VendorRdSize > 0) {
      CopyMem (InitrdBuf + Off, VendorRd, VendorRdSize);
      Off += VendorRdSize;
    }
    if (MainRd != NULL && MainRdSize > 0) {
      CopyMem (InitrdBuf + Off, MainRd, MainRdSize);
      Off += MainRdSize;
    }

    {
      UINT8 *BcStart = InitrdBuf + Off;
      if (VendorBc != NULL && VendorBcSize > 0) {
        CopyMem (BcStart, VendorBc, VendorBcSize);
      }
      CopyMem (BcStart + VendorBcSize, BcExtra, BcExtraLen);
      for (i = 0; i < BcPadLen; i++) {
        Csum += BcStart[i];
      }
      Off += BcPadLen;
      *(UINT32 *)(InitrdBuf + Off)     = (UINT32)BcPadLen;
      *(UINT32 *)(InitrdBuf + Off + 4) = Csum;
      CopyMem (InitrdBuf + Off + 8, "#BOOTCONFIG\n", 12);
    }
  }

  // 7. Загружаем DTB (сначала ESP \EFI\bootmenu\cerro.dtb, затем встроенный из FV) и патчим /chosen
  RenderBootStatus (C, Cfg, IsRecovery ? L"Booting Recovery" : L"Booting Android",
                    L"Patching Device Tree (/chosen) ...", FALSE);

  if (EFI_ERROR (ReadEspFilePages (L"\\EFI\\bootmenu\\cerro.dtb", (VOID **)&DtbRaw, &DtbRawSize, &DtbRawPages))) {
    Status = ReadFvRawSection (&mCerroLiveDtbGuid, (VOID **)&DtbRaw, &DtbRawSize);
    if (EFI_ERROR (Status)) {
      UnicodeSPrint (Msg, sizeof (Msg), L"DTB not found in ESP or FV (%r)", Status);
      goto Fail;
    }
    DtbRawFromPool = TRUE;
  }

  DtbBufSize = DtbRawSize + 65536;
  DtbBuf     = AllocLowPages (DtbBufSize, &DtbPages);
  if (DtbBuf == NULL) {
    UnicodeSPrint (Msg, sizeof (Msg), L"Out of memory for DTB");
    Status = EFI_OUT_OF_RESOURCES;
    goto Fail;
  }

  if (fdt_open_into (DtbRaw, DtbBuf, (int)DtbBufSize) != 0) {
    UnicodeSPrint (Msg, sizeof (Msg), L"fdt_open_into failed");
    Status = EFI_DEVICE_ERROR;
    goto Fail;
  }

  {
    int Chosen = fdt_path_offset (DtbBuf, "/chosen");
    if (Chosen < 0) {
      Chosen = fdt_add_subnode (DtbBuf, 0, "chosen");
    }
    if (Chosen >= 0) {
      UINT64 RdStart = (UINT64)(UINTN)InitrdBuf;
      UINT64 RdEnd   = RdStart + InitrdTotalSize;
      fdt_setprop_u64 (DtbBuf, Chosen, "linux,initrd-start", RdStart);
      fdt_setprop_u64 (DtbBuf, Chosen, "linux,initrd-end",   RdEnd);

      // Убираем kmparam.mode=recovery для обычного Android (в реальном Android его нет)
      int Len = 0;
      const char *OldArgs = fdt_getprop (DtbBuf, Chosen, "bootargs", &Len);
      if (OldArgs != NULL && Len > 0 && !IsRecovery) {
        CHAR8 *NewArgs = AllocateZeroPool ((UINTN)Len + 128);
        if (NewArgs != NULL) {
          CONST CHAR8 *Needle = " kmparam.mode=recovery";
          CONST CHAR8 *Found  = AsciiStrStr (OldArgs, Needle);
          if (Found != NULL) {
            UINTN Prefix = (UINTN)(Found - OldArgs);
            CopyMem (NewArgs, OldArgs, Prefix);
            AsciiStrCpyS (NewArgs + Prefix, (UINTN)Len + 128 - Prefix, Found + AsciiStrLen (Needle));
            fdt_setprop_string (DtbBuf, Chosen, "bootargs", NewArgs);
          }
          FreePool (NewArgs);
        }
      }
    }
    fdt_pack (DtbBuf);
  }

  // Освобождаем временные буферы до ExitBootServices
  if (DtbRaw != NULL) {
    if (DtbRawFromPool) { FreePool (DtbRaw); }
    else { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)DtbRaw, DtbRawPages); }
    DtbRaw = NULL;
  }
  if (VendorRd != NULL)      { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)VendorRd, VendorRdPages); VendorRd = NULL; }
  if (VendorBc != NULL)      { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)VendorBc, VendorBcPages); VendorBc = NULL; }
  if (MainRdExtraBuf != NULL){ gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)MainRdExtraBuf, MainRdExtraPages); MainRdExtraBuf = NULL; }
  if (KernelUncomp != NULL)  { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)KernelUncomp, KernelUncompPages); KernelUncomp = NULL; }
  if (KernelExtraBuf != NULL){ gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)KernelExtraBuf, KernelExtraPages); KernelExtraBuf = NULL; }
  if (EspImg != NULL)        { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)EspImg, EspImgPages); EspImg = NULL; }

  RenderBootStatus (C, Cfg, IsRecovery ? L"Booting Recovery" : L"Booting Android",
                    L"Jumping to ARM64 kernel ...", FALSE);

  // Снимаем RPMB-слушатель (8192 / 0x2000), зарегистрированный UFSDxe в TrustZone,
  // чтобы qseecomd/keymint в Recovery и Android смогли расшифровать /data!
  {
    QCOM_SCM_PROTOCOL *Scm = NULL;
    if (!EFI_ERROR (gBS->LocateProtocol (&gQcomScmProtocolGuid, NULL, (VOID **)&Scm)) &&
        Scm != NULL && Scm->ScmExitBootServicesHandler != NULL)
    {
      Scm->ScmExitBootServicesHandler (Scm);
    }
  }

  // 8. ExitBootServices() + отключение MMU/кэшей + прыжок в ядро
  // Важно по спецификации UEFI: после первого вызова ExitBootServices нельзя вызывать
  // AllocatePool/FreePool — только GetMemoryMap() и ExitBootServices()!
  {
    UINTN                  MapBufSize = 0, CurSize = 0, MapKey = 0, DescSize = 0;
    UINT32                 DescVer = 0;
    EFI_MEMORY_DESCRIPTOR *Map = NULL;
    UINTN                  Try;

    gBS->GetMemoryMap (&MapBufSize, NULL, &MapKey, &DescSize, &DescVer);
    MapBufSize += (DescSize > 0 ? DescSize : 64) * 32 + 4096;
    Map = AllocatePool (MapBufSize);
    if (Map == NULL) {
      UnicodeSPrint (Msg, sizeof (Msg), L"Out of memory for MemoryMap");
      Status = EFI_OUT_OF_RESOURCES;
      goto Fail;
    }

    Status = EFI_INVALID_PARAMETER;
    for (Try = 0; Try < 10; Try++) {
      CurSize = MapBufSize;
      Status = gBS->GetMemoryMap (&CurSize, Map, &MapKey, &DescSize, &DescVer);
      if (EFI_ERROR (Status)) { continue; }
      Status = gBS->ExitBootServices (ImageHandle, MapKey);
      if (!EFI_ERROR (Status)) { break; }
    }
    if (EFI_ERROR (Status)) {
      UnicodeSPrint (Msg, sizeof (Msg), L"ExitBootServices failed (%r)", Status);
      goto Fail;
    }
  }

  // Сбрасываем ядро, initrd и DTB в PoC (dc civac — обязательно для ARMv8.2+ / SM8650)
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)KernelEntry, KernelImgSz);
  WriteBackInvalidateDataCacheRange (InitrdBuf, InitrdTotalSize);
  WriteBackInvalidateDataCacheRange (DtbBuf, DtbBufSize);

  ArmDisableInterrupts ();

  // Отключаем MMU и D-cache и прыгаем в ядро строго через регистры (без обращений к стеку!)
  {
    UINT64 DtbPhys = (UINT64)(UINTN)DtbBuf;
    UINT64 KEntry  = KernelEntry;
    __asm__ __volatile__ (
      "mov x19, %0\n\t"
      "mov x20, %1\n\t"
      "msr daifset, #0xf\n\t"
      "mrs x2, CurrentEL\n\t"
      "cmp x2, #0x8\n\t"
      "b.eq 2f\n\t"
      "mrs x2, sctlr_el1\n\t"
      "mov x3, #5\n\t"
      "bic x2, x2, x3\n\t"
      "msr sctlr_el1, x2\n\t"
      "tlbi vmalle1\n\t"
      "b 3f\n\t"
      "2:\n\t"
      "mrs x2, sctlr_el2\n\t"
      "mov x3, #5\n\t"
      "bic x2, x2, x3\n\t"
      "msr sctlr_el2, x2\n\t"
      "tlbi alle2\n\t"
      "3:\n\t"
      "dsb sy\n\t"
      "isb\n\t"
      "ic iallu\n\t"
      "dsb sy\n\t"
      "isb\n\t"
      "mov x0, x19\n\t"
      "mov x1, xzr\n\t"
      "mov x2, xzr\n\t"
      "mov x3, xzr\n\t"
      "br  x20\n\t"
      :
      : "r"(DtbPhys), "r"(KEntry)
      : "x0", "x1", "x2", "x3", "x19", "x20", "memory"
    );
  }

  while (TRUE) { }

Fail:
  if (DtbBuf != NULL)        { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)DtbBuf, DtbPages); }
  if (DtbRaw != NULL) {
    if (DtbRawFromPool) { FreePool (DtbRaw); }
    else { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)DtbRaw, DtbRawPages); }
  }
  if (InitrdBuf != NULL)     { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)InitrdBuf, InitrdPages); }
  if (KernelAlloc != NULL)   { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)KernelAlloc, KernelAllocPages); }
  if (VendorRd != NULL)      { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)VendorRd, VendorRdPages); }
  if (VendorBc != NULL)      { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)VendorBc, VendorBcPages); }
  if (MainRdExtraBuf != NULL){ gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)MainRdExtraBuf, MainRdExtraPages); }
  if (KernelUncomp != NULL)  { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)KernelUncomp, KernelUncompPages); }
  if (KernelExtraBuf != NULL){ gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)KernelExtraBuf, KernelExtraPages); }
  if (EspImg != NULL)        { gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)EspImg, EspImgPages); }

  RenderBootStatus (C, Cfg, L"Boot Failed", Msg, TRUE);
  {
    EFI_INPUT_KEY Key;
    while (!PollAnyKey (&Key)) { gBS->Stall (50000); }
  }
  return Status;
}
