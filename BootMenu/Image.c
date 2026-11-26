/** @file
  Чтение PNG с ESP и разбор в BGRA.

  Своя реализация, без внешних библиотек. Причина простая: сборка edk2 идёт
  в своей среде, и тянуть туда zlib с libpng — лишняя зависимость ради
  нескольких иконок. Здесь ровно то, что нужно: inflate, снятие фильтров
  построчно и перевод в формат Blt.

  Поддерживается то, во что сохраняет любой редактор: глубина 8 бит,
  типы цвета 0, 2, 3, 4, 6, без чересстрочности. Чересстрочный PNG
  отвергается явно, а не разбирается наполовину.
**/
#include "BootMenu.h"
#include "Png.h"
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/LoadedImage.h>
#include <Guid/FileInfo.h>

// ------------------------------------------------------------------ файл

EFI_STATUS ImageLoadFile (IN EFI_HANDLE ImageHandle, IN CHAR16 *Path,
                          OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL **Pixels,
                          OUT UINTN *W, OUT UINTN *H)
{
  EFI_STATUS                        Status;
  EFI_LOADED_IMAGE_PROTOCOL        *Li;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root, *File;
  EFI_FILE_INFO                    *Info;
  UINTN                             InfoSize, Size;
  VOID                             *Buf = NULL;

  *Pixels = NULL; *W = 0; *H = 0;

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
  if (Info == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Out; }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status)) { FreePool (Info); goto Out; }
  Size = (UINTN)Info->FileSize;
  FreePool (Info);

  if (Size == 0 || Size > 8 * 1024 * 1024) { Status = EFI_UNSUPPORTED; goto Out; }
  Buf = AllocateZeroPool (Size);
  if (Buf == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Out; }
  Status = File->Read (File, &Size, Buf);
  if (EFI_ERROR (Status)) { goto Out; }

  Status = PngDecode (Buf, Size, Pixels, W, H);

Out:
  if (Buf != NULL) { FreePool (Buf); }
  File->Close (File);
  Root->Close (Root);
  return Status;
}
