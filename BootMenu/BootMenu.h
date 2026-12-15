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

#define MAX_ENTRIES   20
#define MAX_STR       128
#define MAX_PATH_LEN  256

typedef enum {
  ActionNone = 0,
  ActionReboot,     // перезагрузка с причиной: recovery, bootloader, edl, пусто
  ActionChainload,  // запустить .efi с раздела
  ActionImage,      // загрузить Android boot-образ из файла, без перепрошивки
  ActionMsd,        // USB Mass Storage (UFS LU0 -> ПК)
  ActionGames,      // мини-игры
  ActionSettings,   // настройки (темы MD3, таймер, сведения, Shell)
  ActionShell       // UEFI Shell
} MENU_ACTION;

typedef enum {
  IconDefault = 0,
  IconAndroid,
  IconLinux,
  IconWindows,
  IconIos,
  IconUsb,
  IconGames,
  IconSettings,
  IconRecovery,
  IconBootloader,
  IconEdl,
  IconShell,
  IconBack,
  IconInfo
} ICON_KIND;

typedef struct {
  CHAR8        Id[MAX_STR];
  CHAR16       Title[MAX_STR];
  CHAR16       Subtitle[MAX_STR];
  CHAR16       Icon[MAX_PATH_LEN];
  ICON_KIND    IconKind;
  MENU_ACTION  Action;
  CHAR16       Arg[MAX_PATH_LEN];
  BOOLEAN      Danger;
  // Загруженная иконка, BGRA. NULL, если файла нет или он не разобран.
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *IconPixels;
  UINTN        IconW, IconH;
} MENU_ENTRY;

typedef struct {
  UINT32 Bg;                  // MD3 Surface
  UINT32 Surface;             // MD3 Surface Container
  UINT32 SurfaceHigh;         // MD3 Surface Container High
  UINT32 Text;                // MD3 On Surface
  UINT32 TextDim;             // MD3 On Surface Variant
  UINT32 Accent;              // MD3 Primary
  UINT32 AccentText;          // MD3 On Primary
  UINT32 PrimaryContainer;    // MD3 Primary Container
  UINT32 OnPrimaryContainer;  // MD3 On Primary Container
  UINT32 Outline;             // MD3 Outline Variant
  UINT32 Danger;              // MD3 Error
  UINT32 DangerContainer;     // MD3 Error Container
} THEME;

typedef enum {
  LangRu = 0,
  LangEn = 1,
  LangZh = 2,
  LangCount = 3
} LANG_ID;

typedef struct {
  THEME       Theme;
  UINTN       PaletteIndex;   // 0..4 (MD3 Dynamic Palettes)
  LANG_ID     Lang;           // LangRu / LangEn / LangZh
  UINTN       Timeout;        // секунд; 0 — ждать вечно
  CHAR8       Default[MAX_STR];
  UINTN       IconSize;
  MENU_ENTRY  Entries[MAX_ENTRIES];
  UINTN       Count;
  CHAR8       BootOrder[MAX_ENTRIES][MAX_STR];
  UINTN       BootOrderCount;
} MENU_CONFIG;

// Config.c
EFI_STATUS ConfigLoad (IN EFI_HANDLE ImageHandle, OUT MENU_CONFIG *Cfg);
EFI_STATUS ConfigSave (IN CONST MENU_CONFIG *Cfg);
BOOLEAN    EspFileExists (IN CONST CHAR16 *Path);
VOID       ConfigDefaults (OUT MENU_CONFIG *Cfg);
VOID       ConfigScanEspCustomEntries (IN OUT MENU_CONFIG *Cfg);
VOID       ConfigApplyOrder (IN OUT MENU_CONFIG *Cfg);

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
VOID       DrawRoundedGradV (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R, UINT32 TopRgb, UINT32 BotRgb);
VOID       DrawRoundedOutline (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R, INTN Thick, UINT32 BorderRgb, UINT32 FillRgb);
VOID       DrawRoundedOutlineGradV (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R, INTN Thick, UINT32 BorderRgb, UINT32 TopRgb, UINT32 BotRgb);
VOID       DrawCircle (IN CANVAS *C, INTN Cx, INTN Cy, INTN R, UINT32 Rgb);
VOID       DrawMaterialIcon (IN CANVAS *C, ICON_KIND Kind, INTN X, INTN Y, INTN S, UINT32 Fg);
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
BOOLEAN    PollAnyKey (OUT EFI_INPUT_KEY *Key);
BOOLEAN    PollTouch (IN CANVAS *C, OUT INTN *Tx, OUT INTN *Ty);
BOOLEAN    HasTouchProtocol (VOID);
VOID       DisableAllWatchdogs (VOID);
VOID       RefreshBuiltinEntries (IN OUT MENU_CONFIG *Cfg);
EFI_STATUS LaunchFvApp (IN EFI_HANDLE ImageHandle, IN EFI_GUID *FileGuid);
EFI_STATUS EFIAPI BootMenuMain (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable);

// Extras.c
#define MD3_PALETTE_COUNT 5
CONST CHAR16 *GetMd3PaletteName (IN CONST MENU_CONFIG *Cfg, IN UINTN Index);
VOID          ApplyMd3Palette (OUT THEME *T, IN UINTN Index);
VOID          DoQualcommReboot (IN CHAR16 *Reason);
VOID          RunMassStorage (IN CANVAS *C, IN MENU_CONFIG *Cfg);
VOID          RunSettingsMenu (IN EFI_HANDLE ImageHandle, IN CANVAS *C, IN OUT MENU_CONFIG *Cfg);

// Games.c
VOID          RunGamesMenu (IN CANVAS *C, IN MENU_CONFIG *Cfg);

// AndroidBoot.c
EFI_STATUS    BootAndroidImage (IN EFI_HANDLE ImageHandle, IN CANVAS *C, IN MENU_CONFIG *Cfg,
                                IN CONST CHAR16 *ImagePath, IN BOOLEAN IsRecovery);

// Touch.c (Goodix GT9916 native SPI4 driver)
VOID          GoodixTouchInit (VOID);
VOID          GoodixProbeRails (VOID);
CONST CHAR16 *GoodixRailDiag (VOID);
VOID          GoodixSelfTestPins (VOID);
CONST CHAR16 *GoodixPinDiag (VOID);
BOOLEAN       GoodixTouchReady (VOID);
CONST CHAR16 *GoodixTouchDiag (VOID);
BOOLEAN       GoodixTouchPoll (IN CANVAS *C, OUT INTN *Tx, OUT INTN *Ty);

#endif
