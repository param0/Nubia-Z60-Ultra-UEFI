/** @file
  Разбор PNG. Вынесен отдельно и намеренно не зависит ни от одного
  протокола UEFI: так его можно собрать обычным компилятором и проверить
  на настоящих файлах, не дожидаясь ни порта прошивки, ни QEMU.
**/
#ifndef PNG_H_
#define PNG_H_

#ifdef PNG_HOST_TEST
  #include <stdint.h>
  #include <stdlib.h>
  #include <string.h>
  typedef uint8_t  UINT8;
  typedef uint16_t UINT16;
  typedef uint32_t UINT32;
  typedef size_t   UINTN;
  typedef long     INTN;
  typedef int      BOOLEAN;
  typedef UINTN    EFI_STATUS;
  #define TRUE  1
  #define FALSE 0
  #define EFI_SUCCESS            0
  #define EFI_DEVICE_ERROR       7
  #define EFI_UNSUPPORTED        3
  #define EFI_OUT_OF_RESOURCES   9
  #define EFI_BUFFER_TOO_SMALL   5
  #define EFI_ERROR(s)           ((s) != EFI_SUCCESS)
  #define STATIC                 static
  #define CONST                  const
  #define VOID                   void
  #define AllocateZeroPool(n)    calloc (1, (n))
  #define FreePool(p)            free (p)
  #define CopyMem(d,s,n)         memcpy ((d), (s), (n))
  #define SetMem(d,n,v)          memset ((d), (v), (n))
  #define ZeroMem(d,n)           memset ((d), 0, (n))
  #define CompareMem(a,b,n)      memcmp ((a), (b), (n))
  typedef struct { UINT8 Blue, Green, Red, Reserved; } PNG_PIXEL;
#else
  #include "BootMenu.h"
  typedef EFI_GRAPHICS_OUTPUT_BLT_PIXEL PNG_PIXEL;
#endif

/** Разобрать PNG в BGRA.
    Поддержано: глубина 8 бит, типы цвета 0, 2, 3, 4, 6, без чересстрочности.
    Чересстрочный отвергается явно, а не разбирается наполовину. */
EFI_STATUS PngDecode (CONST UINT8 *Buf, UINTN Size, PNG_PIXEL **Out, UINTN *OutW, UINTN *OutH);

/** Распаковка сырого потока DEFLATE (используется также для Image.gz в AndroidBoot.c). */
EFI_STATUS InflateRaw (CONST UINT8 *In, UINTN InLen, UINT8 *Out, UINTN OutLen, UINTN *Written);

#endif
