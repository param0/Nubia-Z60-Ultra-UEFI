#ifndef BOOT_MENU_H_
#define BOOT_MENU_H_

#include <Uefi.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/DebugLib.h>
#include <Protocol/GraphicsOutput.h>

#define MAX_ENTRIES   12
#define MAX_STR       128
#define MAX_PATH_LEN  256

typedef enum {
  ActionNone = 0,
  ActionReboot,     // перезагрузка с причиной: recovery, bootloader, edl, пусто
  ActionChainload,  // запустить .efi с раздела
  ActionImage,      // загрузить Android boot-образ из файла, без перепрошивки
  ActionExtra       // внутренний экран: сведения, мини-игра и прочее
} MENU_ACTION;

typedef struct {
  CHAR8        Id[MAX_STR];
  CHAR16       Title[MAX_STR];
  CHAR16       Subtitle[MAX_STR];
  CHAR16       Icon[MAX_PATH_LEN];
  MENU_ACTION  Action;
  CHAR16       Arg[MAX_PATH_LEN];
  BOOLEAN      Danger;
  // Загруженная иконка, BGRA. NULL, если файла нет или он не разобран.
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *IconPixels;
  UINTN        IconW, IconH;
} MENU_ENTRY;

typedef struct {
  UINT32 Bg, Surface, Text, TextDim, Accent, AccentText, Danger;
} THEME;

typedef struct {
  THEME       Theme;
  UINTN       Timeout;        // секунд; 0 — ждать вечно
  CHAR8       Default[MAX_STR];
  UINTN       IconSize;
  MENU_ENTRY  Entries[MAX_ENTRIES];
  UINTN       Count;
} MENU_CONFIG;

// Config.c
EFI_STATUS ConfigLoad (IN EFI_HANDLE ImageHandle, OUT MENU_CONFIG *Cfg);
VOID       ConfigDefaults (OUT MENU_CONFIG *Cfg);

// Draw.c
typedef struct {
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Back;   // задний буфер
  UINTN                          W, H;
} CANVAS;

EFI_STATUS CanvasInit (OUT CANVAS *C);
VOID       CanvasFree (IN CANVAS *C);
VOID       CanvasPresent (IN CANVAS *C);
VOID       DrawFill (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, UINT32 Rgb);
VOID       DrawRounded (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R, UINT32 Rgb);
VOID       DrawBlt (IN CANVAS *C, IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Src,
                    IN UINTN Sw, IN UINTN Sh, IN INTN X, IN INTN Y,
                    IN UINTN Dw, IN UINTN Dh);
VOID       DrawText (IN CANVAS *C, INTN X, INTN Y, IN CHAR16 *S, UINT32 Rgb, BOOLEAN Big);
UINTN      TextWidth (IN CHAR16 *S, BOOLEAN Big);
UINTN      TextHeight (BOOLEAN Big);
VOID       TextEllipsize (IN CHAR16 *S, OUT CHAR16 *Out, UINTN Max, INTN MaxW, BOOLEAN Big);

// Image.c
EFI_STATUS ImageLoadFile (IN EFI_HANDLE ImageHandle, IN CHAR16 *Path,
                          OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL **Pixels,
                          OUT UINTN *W, OUT UINTN *H);

// BootMenu.c
EFI_STATUS EFIAPI BootMenuMain (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable);

#endif
