/** @file
  Зарядка прямо в UEFI.

  Батареей на этом телефоне управляет прошивка ADSP. Здесь она поднимается так же, как это делает Linux (qcom_q6v5_pas) и
  наш adspboot.sys: голоса LMX/LCX, загрузка adsp_dtb (PAS 0x24) и adsp (PAS 1) из раздела modem самого телефона.
  Прошивку проверяет TrustZone, в образ меню она не входит.

  Запускается, пока открыто меню и подключён кабель. ОС должна получить ADSP незапущенным, поэтому выбранная после
  этого система запускается через перезагрузку: её имя кладётся в \EFI\bootmenu\next, следующий запуск меню
  сразу переходит к ней.
**/
#include "BootMenu.h"
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>

STATIC CHAR8 mLog[6144];
STATIC UINTN mLogLen = 0;

VOID EFIAPI BootLog (IN CONST CHAR16 *Fmt, ...)
{
  CHAR16  W[256];
  CHAR8   A[512];
  VA_LIST Va;
  UINTN   n = 0, i;
  VA_START (Va, Fmt); UnicodeVSPrint (W, sizeof (W), Fmt, Va); VA_END (Va);
  for (i = 0; W[i] != 0 && n + 3 < sizeof (A); i++) {      // UCS-2 -> UTF-8
    if (W[i] < 0x80)       { A[n++] = (CHAR8)W[i]; }
    else if (W[i] < 0x800) { A[n++] = (CHAR8)(0xC0 | (W[i] >> 6)); A[n++] = (CHAR8)(0x80 | (W[i] & 0x3F)); }
    else                   { A[n++] = (CHAR8)(0xE0 | (W[i] >> 12)); A[n++] = (CHAR8)(0x80 | ((W[i] >> 6) & 0x3F)); A[n++] = (CHAR8)(0x80 | (W[i] & 0x3F)); }
  }
  A[n] = '\0';
  DEBUG ((DEBUG_ERROR, "%a", A));
  if (mLogLen + n < sizeof (mLog)) { CopyMem (mLog + mLogLen, A, n); mLogLen += n; }
}

UINT64 UptimeMs (VOID)
{
  UINT64 C, F;
  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r"(C));
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(F));
  return (F == 0) ? 0 : C * 1000 / F;
}

/* Перезаписать файл на внутреннем ESP; Len = 0 -- только удалить */
STATIC EFI_STATUS EspWrite (IN CHAR16 *Path, IN VOID *Data, IN UINTN Len)
{
  EFI_HANDLE *H = NULL;
  UINTN       N = 0, i;
  EFI_STATUS  St = EFI_NOT_FOUND;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H))) { return St; }
  for (i = 0; i < N; i++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL *Root = NULL, *F = NULL;
    if (IsUsbHandle (H[i]) || EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }
    if (!EFI_ERROR (Root->Open (Root, &F, L"\\EFI\\bootmenu", EFI_FILE_MODE_READ, 0))) {
      F->Close (F); F = NULL;
      if (!EFI_ERROR (Root->Open (Root, &F, Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) { F->Delete (F); F = NULL; }
      St = EFI_SUCCESS;
      if (Len != 0) {
        St = Root->Open (Root, &F, Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
        if (!EFI_ERROR (St)) { St = F->Write (F, &Len, Data); F->Flush (F); F->Close (F); }
      }
      Root->Close (Root);
      break;
    }
    Root->Close (Root);
  }
  FreePool (H);
  return St;
}

VOID BootLogSave (VOID) { if (mLogLen != 0) { EspWrite (L"\\EFI\\bootmenu\\uefi.log", mLog, mLogLen); } }

#define NEXT_PATH L"\\EFI\\bootmenu\\next"
/* Прочитать и сразу стереть одноразовый выбор. Не стёрся -- не верим ему, иначе телефон застрянет на одной системе. */
BOOLEAN NextTake (OUT CHAR8 *Id)
{
  VOID *B = NULL;
  UINTN Sz = 0;
  BOOLEAN Ok = FALSE;
  Id[0] = '\0';
  if (EFI_ERROR (EspReadFile (NEXT_PATH, MAX_STR - 1, &B, &Sz)) || B == NULL) { return FALSE; }
  if (Sz > 0 && Sz < MAX_STR && !EFI_ERROR (EspWrite (NEXT_PATH, NULL, 0)) && !EspFileExists (NEXT_PATH)) {
    CopyMem (Id, B, Sz); Id[Sz] = '\0'; Ok = TRUE;
  }
  FreePool (B);
  return Ok;
}

/* Журнал прошлого запуска (например, с зависанием) остаётся в uefi.prev.log */
VOID BootLogKeepPrev (VOID)
{
  VOID  *B = NULL;
  UINTN  Sz = 0;
  if (EFI_ERROR (EspReadFile (L"\\EFI\\bootmenu\\uefi.log", 0x10000, &B, &Sz)) || B == NULL) { return; }
  if (Sz != 0) { EspWrite (L"\\EFI\\bootmenu\\uefi.prev.log", B, Sz); }
  FreePool (B);
}

/* Пометка для следующего запуска, без перезагрузки */
VOID NextMark (IN CONST CHAR8 *Id) { EspWrite (NEXT_PATH, (VOID *)Id, AsciiStrLen (Id)); }

/* ADSP уже запущен: запомнить систему и перезагрузиться. Возвращается, только если записать не удалось. */
VOID NextReset (IN CONST CHAR8 *Id)
{
  BootLog (L"next: %a\n", Id);
  BootLogSave ();
  if (!EFI_ERROR (EspWrite (NEXT_PATH, (VOID *)Id, AsciiStrLen (Id)))) { gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL); }
}

/* Молния в прямоугольнике W x H */
VOID DrawBolt (IN CANVAS *C, IN INTN X, IN INTN Y, IN INTN W, IN INTN H, IN UINT32 Rgb)
{
  INTN r;
  for (r = 0; r < H; r++) {
    INTN p = r * 1000 / H, a, b;
    if (p < 560) { a = 600 - p * 600 / 560; b = (p < 420) ? 780 - p * 330 / 420 : 1000; }
    else         { a = 550 - (p - 560) * 330 / 440; b = 1000 - (p - 560) * 780 / 440; }
    if (b > a) { DrawFill (C, X + a * W / 1000, Y + r, (b - a) * W / 1000 + 1, 1, Rgb); }
  }
}

/* ---- запуск ADSP ---- */
#define RSC_BASE   0x17A20000ULL
#define MAX_SEG    64
typedef struct { UINT32 Type, Off, Va, Pa, Fs, Ms, Fl, Al; } PHDR32;
typedef struct {
  CONST CHAR16 *Name; UINT32 Pas; UINT64 Base; UINT32 Size;
  UINT8 *Seg[MAX_SEG]; UINTN SegSz[MAX_SEG]; PHDR32 *P; UINT32 N, Hash;
  EFI_PHYSICAL_ADDRESS Meta; UINTN MetaPages;
} PAS_IMG;
STATIC PAS_IMG mDtb  = { L"adsp_dtb", 0x24, 0x9DE80000ULL, 0x80000 };
STATIC PAS_IMG mAdsp = { L"adsp",     1,    0x9DF00000ULL, 0x4080000 };
STATIC BOOLEAN mAdspUp = FALSE;

STATIC UINT64 Smc (UINT64 F, UINT64 A1, UINT64 A2, UINT64 A3, UINT64 A4, UINT64 A6, UINT64 *R1, UINT64 *R6)
{
  register UINT64 x0 __asm__ ("x0") = F;  register UINT64 x1 __asm__ ("x1") = A1;
  register UINT64 x2 __asm__ ("x2") = A2; register UINT64 x3 __asm__ ("x3") = A3;
  register UINT64 x4 __asm__ ("x4") = A4; register UINT64 x5 __asm__ ("x5") = 0;
  register UINT64 x6 __asm__ ("x6") = A6; register UINT64 x7 __asm__ ("x7") = 0;
  __asm__ volatile ("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7) : :
                    "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory", "cc");
  *R1 = x1; *R6 = x6;
  return x0;
}

STATIC UINT64 Pas (UINT32 Cmd, UINT64 Info, UINT64 A, UINT64 B, UINT64 C, UINT64 *Res)
{
  UINT64 R6 = 0, St = Smc (0x42000200ULL | Cmd, Info, A, B, C, 0, Res, &R6);
  UINTN  n;
  for (n = 0; St == 1 && n < 1000000; n++) { St = Smc (1, Info, A, B, C, R6, Res, &R6); }
  return St;
}

STATIC BOOLEAN RpmhVote (UINT32 Addr, UINT32 Val)
{
  UINTN  T = (UINTN)RSC_BASE + 0xD00;
  UINT32 St = 0, i;
  // RpmhDxe включает режим AMC один раз при старте и дальше только дёргает триггер: не вернуть его -- следующий запрос
  // драйвера (USB, экран) повиснет навсегда в while (!is_amc_finished)
  UINT32 Ctl = MmioRead32 (T + 0x24), Wait = MmioRead32 (T + 0x20), En = MmioRead32 (T + 0x2C);
  MmioWrite32 (T + 0x24, 0); MmioWrite32 (T + 0x08, 1); MmioWrite32 (T + 0x34, 8 | (1 << 8) | (1 << 16));
  MmioWrite32 (T + 0x38, Addr); MmioWrite32 (T + 0x3C, Val); MmioWrite32 (T + 0x20, 1); MmioWrite32 (T + 0x2C, 1);
  MmioWrite32 (T + 0x24, 1 << 16); MmioWrite32 (T + 0x24, (1 << 16) | (1 << 24));
  for (i = 0; i < 200; i++) { St = MmioRead32 (T + 0x40); if (St & (1 << 16)) { break; } gBS->Stall (1000); }
  MmioWrite32 (T + 0x08, 1); MmioWrite32 (T + 0x24, 0); MmioWrite32 (T + 0x2C, En); MmioWrite32 (T + 0x20, Wait);
  MmioWrite32 (T + 0x24, Ctl & ~(1U << 24));
  BootLog (L"vote %08x=%u: %08x, %u ms (ctl %x wait %x en %x)\n", Addr, Val, St, i, Ctl, Wait, En);
  return (BOOLEAN)((St & (1 << 16)) != 0);
}

STATIC UINT8 *ReadSeg (EFI_FILE_PROTOCOL *Root, CONST CHAR16 *Name, UINT32 Idx, UINTN *Size)
{
  CHAR16 Path[64];
  EFI_FILE_PROTOCOL *F = NULL;
  UINT64 End = 0;
  UINT8 *B = NULL;
  *Size = 0;
  UnicodeSPrint (Path, sizeof (Path), L"\\image\\%s.b%02u", Name, Idx);
  if (EFI_ERROR (Root->Open (Root, &F, Path, EFI_FILE_MODE_READ, 0))) { return NULL; }
  if (!EFI_ERROR (F->SetPosition (F, 0xFFFFFFFFFFFFFFFFULL)) && !EFI_ERROR (F->GetPosition (F, &End)) && End > 0 && End < 0x1000000 &&
      !EFI_ERROR (F->SetPosition (F, 0)) && (B = AllocatePool ((UINTN)End)) != NULL) {
    UINTN Got = (UINTN)End;
    if (EFI_ERROR (F->Read (F, &Got, B)) || Got != (UINTN)End) { FreePool (B); B = NULL; } else { *Size = Got; }
  }
  F->Close (F);
  return B;
}

STATIC BOOLEAN Loadable (CONST PHDR32 *P) { return (BOOLEAN)(P->Type == 1 && ((P->Fl >> 24) & 7) != 2 && P->Ms != 0); }

STATIC BOOLEAN ReadImg (EFI_FILE_PROTOCOL *Root, PAS_IMG *I)
{
  UINT8 *H;
  UINT32 i, PhOff;
  UINTN  Sz;
  H = ReadSeg (Root, I->Name, 0, &Sz);
  if (H == NULL || Sz < 52 || *(UINT32 *)H != 0x464C457F || H[4] != 1) { BootLog (L"%s: bad header\n", I->Name); return FALSE; }
  I->Seg[0] = H; I->SegSz[0] = Sz; I->N = *(UINT16 *)(H + 44); PhOff = *(UINT32 *)(H + 28);
  if (I->N < 2 || I->N > MAX_SEG || (PhOff & 3) != 0 || PhOff >= Sz || (UINT64)PhOff + I->N * 32ULL > Sz) { BootLog (L"%s: bad phdr\n", I->Name); return FALSE; }
  I->P = (PHDR32 *)(H + PhOff);
  if (I->P[0].Fs != Sz) { BootLog (L"%s: b00 size\n", I->Name); return FALSE; }
  for (i = 1; i < I->N; i++) {
    PHDR32 *P = &I->P[i];
    BOOLEAN Hs = (BOOLEAN)(((P->Fl >> 24) & 7) == 2);
    if (Hs) { I->Hash = i; }
    if (Loadable (P) && (P->Fs > P->Ms || (P->Pa & 7) != 0 || P->Pa < I->Base || (UINT64)P->Pa + P->Ms > I->Base + I->Size)) {
      BootLog (L"%s: seg %u outside\n", I->Name, i); return FALSE;
    }
    if (P->Fs == 0 || !(Hs || Loadable (P))) { continue; }
    I->Seg[i] = ReadSeg (Root, I->Name, i, &I->SegSz[i]);
    if (I->Seg[i] == NULL || I->SegSz[i] != P->Fs) { BootLog (L"%s: seg %u missing\n", I->Name, i); return FALSE; }
  }
  if (I->Hash == 0) { BootLog (L"%s: no hash\n", I->Name); return FALSE; }
  I->MetaPages = EFI_SIZE_TO_PAGES (I->SegSz[0] + I->SegSz[I->Hash]);
  I->Meta = 0xEFFFFFFF;
  if (EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, I->MetaPages, &I->Meta))) { BootLog (L"%s: no memory\n", I->Name); return FALSE; }
  CopyMem ((VOID *)(UINTN)I->Meta, I->Seg[0], I->SegSz[0]);
  CopyMem ((UINT8 *)(UINTN)I->Meta + I->SegSz[0], I->Seg[I->Hash], I->SegSz[I->Hash]);
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)I->Meta, EFI_PAGES_TO_SIZE (I->MetaPages));
  return TRUE;
}

/* Область прошивки размечена без кэша: писать только выровненными словами */
STATIC VOID CopyUncached (UINT64 Dst, CONST UINT8 *Src, UINT32 Fs, UINT32 Total)
{
  volatile UINT64 *D = (volatile UINT64 *)(UINTN)Dst;
  UINT32 i;
  for (i = 0; i + 8 <= Total; i += 8) {
    UINT64 V = 0;
    if (i + 8 <= Fs) { V = ReadUnaligned64 ((CONST UINT64 *)(Src + i)); }
    else if (i < Fs) { UINT32 k; for (k = 0; i + k < Fs; k++) { V |= (UINT64)Src[i + k] << (8 * k); } }
    D[i / 8] = V;
  }
  for (; i < Total; i++) { ((volatile UINT8 *)(UINTN)Dst)[i] = (i < Fs) ? Src[i] : 0; }
}

STATIC BOOLEAN PlaceImg (PAS_IMG *I)
{
  UINT64 R = 0, St;
  UINT32 i;
  St = Pas (1, 2 | (2 << 6), I->Pas, I->Meta, 0, &R); BootLog (L"%s: init %lx/%lx\n", I->Name, St, R); if (St != 0 || R != 0) { return FALSE; }
  St = Pas (2, 3, I->Pas, I->Base, I->Size, &R);      BootLog (L"%s: mem %lx/%lx\n", I->Name, St, R);  if (St != 0 || R != 0) { return FALSE; }
  for (i = 1; i < I->N; i++) {
    if (Loadable (&I->P[i])) { CopyUncached (I->P[i].Pa, I->Seg[i], (I->Seg[i] != NULL) ? I->P[i].Fs : 0, I->P[i].Ms); }
  }
  MemoryFence ();
  return TRUE;
}

STATIC BOOLEAN GoImg (PAS_IMG *I)
{
  UINT64 R = 0, St = Pas (5, 1, I->Pas, 0, 0, &R);
  BootLog (L"%s: reset %lx/%lx\n", I->Name, St, R);
  return (BOOLEAN)(St == 0 && R == 0);
}

STATIC VOID FreeImg (PAS_IMG *I)
{
  UINT32 i;
  for (i = 0; i < MAX_SEG; i++) { if (I->Seg[i] != NULL) { FreePool (I->Seg[i]); I->Seg[i] = NULL; } }
}

BOOLEAN AdspIsUp (VOID) { return mAdspUp; }

BOOLEAN AdspStart (VOID)
{
  EFI_HANDLE *H = NULL;
  UINTN       N = 0, i;
  BOOLEAN     Got = FALSE;
  if (mAdspUp) { return TRUE; }
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H))) { return FALSE; }
  for (i = 0; i < N && !Got; i++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL *Root = NULL, *F = NULL;
    if (IsUsbHandle (H[i]) || EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }
    if (!EFI_ERROR (Root->Open (Root, &F, L"\\image\\adsp_dtb.b00", EFI_FILE_MODE_READ, 0))) {
      F->Close (F);
      BootLog (L"adsp: volume %u of %u\n", (UINT32)i, (UINT32)N);
      Got = (BOOLEAN)(ReadImg (Root, &mDtb) && ReadImg (Root, &mAdsp));
      if (!Got) { FreeImg (&mDtb); FreeImg (&mAdsp); }
    }
    Root->Close (Root);
  }
  FreePool (H);
  if (!Got) { BootLog (L"adsp: firmware not found\n"); return FALSE; }
  // CMD_ENABLE (0x2C) после RpmhDxe остаётся ненулевым; занятость показывает бит 0 STATUS (0x28): 1 -- очередь свободна
  for (i = 0; i < 100 && (MmioRead32 (RSC_BASE + 0xD00 + 0x28) & 1) == 0; i++) { gBS->Stall (100); }
  BootLog (L"adsp: rsc %08x status %x enable %x\n", MmioRead32 (RSC_BASE), MmioRead32 (RSC_BASE + 0xD00 + 0x28), MmioRead32 (RSC_BASE + 0xD00 + 0x2C));
  if (((MmioRead32 (RSC_BASE) >> 16) & 0xFF) != 3 || (MmioRead32 (RSC_BASE + 0xD00 + 0x28) & 1) == 0) { return FALSE; }
  if (!RpmhVote (0x30040, 4) || !RpmhVote (0x30030, 7)) { return FALSE; }       // LMX, затем LCX
  if (!PlaceImg (&mDtb) || !PlaceImg (&mAdsp) || !GoImg (&mDtb) || !GoImg (&mAdsp)) { return FALSE; }
  FreeImg (&mDtb); FreeImg (&mAdsp);
  mAdspUp = TRUE;
  return TRUE;
}

