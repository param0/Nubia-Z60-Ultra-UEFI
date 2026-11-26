/** @file
  Встроенный растровый шрифт: латиница и кириллица.
  Создаётся make-font.py из DejaVu Sans Mono, руками не правится.
**/
#ifndef FONT_H_
#define FONT_H_

#include "BootMenu.h"

typedef struct {
  UINT16 Code;
  UINT32 Offset;
  UINT8  Width;
  UINT8  Advance;
} GLYPH;

typedef struct {
  UINT8        Height;
  UINTN        Count;
  CONST GLYPH *Glyphs;
  CONST UINT8 *Bits;
} FONT;

extern CONST FONT gFontSmall;
extern CONST FONT gFontBig;

#endif
