/** @file
  Встроенный растровый шрифт: латиница, кириллица и 简体中文.
  Создаётся make-font.py из Noto Sans + Noto Sans CJK SC.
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
