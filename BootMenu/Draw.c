/** @file
  Рисование: задний буфер, заливка, скругления, текст, наложение с альфой.

  Всё рисуется в свой буфер и выводится одним Blt. Рисовать прямо в
  фреймбуфер нельзя: на телефоне это даёт видимое мерцание при каждом
  перемещении выделения.
**/
#include "BootMenu.h"
#include "Font.h"

STATIC EFI_GRAPHICS_OUTPUT_BLT_PIXEL RgbToPixel (UINT32 Rgb)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL P;
  P.Red      = (UINT8)((Rgb >> 16) & 0xFF);
  P.Green    = (UINT8)((Rgb >> 8) & 0xFF);
  P.Blue     = (UINT8)(Rgb & 0xFF);
  P.Reserved = 0xFF;
  return P;
}

EFI_STATUS CanvasInit (OUT CANVAS *C)
{
  EFI_STATUS Status;
  UINTN      Size;

  ZeroMem (C, sizeof (*C));
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&C->Gop);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  C->W = C->Gop->Mode->Info->HorizontalResolution;
  C->H = C->Gop->Mode->Info->VerticalResolution;

  Size    = C->W * C->H * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  C->Back = AllocateZeroPool (Size);
  if (C->Back == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}

VOID CanvasFree (IN CANVAS *C)
{
  if (C->Back != NULL) {
    FreePool (C->Back);
    C->Back = NULL;
  }
}

VOID CanvasPresent (IN CANVAS *C)
{
  C->Gop->Blt (C->Gop, C->Back, EfiBltBufferToVideo, 0, 0, 0, 0, C->W, C->H, 0);
}

VOID DrawFill (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, UINT32 Rgb)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL P = RgbToPixel (Rgb);
  INTN x, y;

  if (X < 0) { W += X; X = 0; }
  if (Y < 0) { H += Y; Y = 0; }
  if (X + W > (INTN)C->W) { W = (INTN)C->W - X; }
  if (Y + H > (INTN)C->H) { H = (INTN)C->H - Y; }
  if (W <= 0 || H <= 0) { return; }

  for (y = Y; y < Y + H; y++) {
    for (x = X; x < X + W; x++) {
      C->Back[y * C->W + x] = P;
    }
  }
}

STATIC VOID BlendPixel (IN CANVAS *C, INTN X, INTN Y, UINT32 Rgb, UINT32 Alpha)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *D;
  UINT8 Rr, Gg, Bb;

  if (X < 0 || X >= (INTN)C->W || Y < 0 || Y >= (INTN)C->H || Alpha == 0) { return; }
  Rr = (UINT8)((Rgb >> 16) & 0xFF);
  Gg = (UINT8)((Rgb >> 8)  & 0xFF);
  Bb = (UINT8)(Rgb & 0xFF);
  D  = &C->Back[Y * C->W + X];
  if (Alpha >= 255) {
    D->Red = Rr; D->Green = Gg; D->Blue = Bb;
  } else {
    UINT32 Inv = 255 - Alpha;
    D->Red   = (UINT8)((Rr * Alpha + D->Red   * Inv) / 255);
    D->Green = (UINT8)((Gg * Alpha + D->Green * Inv) / 255);
    D->Blue  = (UINT8)((Bb * Alpha + D->Blue  * Inv) / 255);
  }
}

STATIC UINT32 LerpRgb (UINT32 C0, UINT32 C1, INTN Num, INTN Den)
{
  INTN r0, g0, b0, r1, g1, b1;
  if (Den <= 0) { return C0; }
  if (Num <= 0) { return C0; }
  if (Num >= Den) { return C1; }
  r0 = (INTN)((C0 >> 16) & 0xFF); g0 = (INTN)((C0 >> 8) & 0xFF); b0 = (INTN)(C0 & 0xFF);
  r1 = (INTN)((C1 >> 16) & 0xFF); g1 = (INTN)((C1 >> 8) & 0xFF); b1 = (INTN)(C1 & 0xFF);
  return ((UINT32)(r0 + (r1 - r0) * Num / Den) << 16) |
         ((UINT32)(g0 + (g1 - g0) * Num / Den) << 8)  |
         ((UINT32)(b0 + (b1 - b0) * Num / Den));
}

/** Скруглённый прямоугольник с вертикальным градиентом и 4x4 субпиксельным
    anti-aliasing по углам — идеально гладкие края на HiDPI OLED. */
VOID DrawRoundedGradV (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R, UINT32 TopRgb, UINT32 BotRgb)
{
  INTN y, x;
  if (W <= 0 || H <= 0) { return; }
  if (R < 0) { R = 0; }
  if (R > W / 2) { R = W / 2; }
  if (R > H / 2) { R = H / 2; }

  for (y = 0; y < H; y++) {
    UINT32 RowRgb = (TopRgb == BotRgb) ? TopRgb : LerpRgb (TopRgb, BotRgb, y, H - 1);
    INTN   py     = Y + y;
    if (py < 0 || py >= (INTN)C->H) { continue; }

    if (R == 0 || (y >= R && y < H - R)) {
      DrawFill (C, X, py, W, 1, RowRgb);
    } else {
      INTN dyBase = (y < R) ? (R - 1 - y) : (y - (H - R));
      INTN r2     = (R * 4) * (R * 4);
      // Средняя сплошная часть строки
      if (W > 2 * R) {
        DrawFill (C, X + R, py, W - 2 * R, 1, RowRgb);
      }
      // Левый и правый угловые пиксели с 4x4 суперсэмплингом
      for (x = 0; x < R; x++) {
        INTN dxBase = R - 1 - x;
        INTN cov = 0, sy, sx;
        for (sy = 0; sy < 4; sy++) {
          INTN dy4 = dyBase * 4 + sy;
          for (sx = 0; sx < 4; sx++) {
            INTN dx4 = dxBase * 4 + sx;
            if (dx4 * dx4 + dy4 * dy4 <= r2) {
              cov++;
            }
          }
        }
        if (cov > 0) {
          UINT32 Alpha = (UINT32)(cov * 255 / 16);
          BlendPixel (C, X + x, py, RowRgb, Alpha);
          BlendPixel (C, X + W - 1 - x, py, RowRgb, Alpha);
        }
      }
    }
  }
}

VOID DrawRounded (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R, UINT32 Rgb)
{
  DrawRoundedGradV (C, X, Y, W, H, R, Rgb, Rgb);
}

/** Наложение BGRA с альфой и масштабированием ближайшим соседом.
    Масштаб нужен, потому что иконки пользователь кладёт любого размера. */
VOID DrawBlt (IN CANVAS *C, IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Src,
              IN UINTN Sw, IN UINTN Sh, IN INTN X, IN INTN Y,
              IN UINTN Dw, IN UINTN Dh)
{
  UINTN dx, dy, sx, sy;
  INTN  px, py;
  UINT32 a;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *S, *D;

  if (Src == NULL || Sw == 0 || Sh == 0 || Dw == 0 || Dh == 0) { return; }

  for (dy = 0; dy < Dh; dy++) {
    py = Y + (INTN)dy;
    if (py < 0 || py >= (INTN)C->H) { continue; }
    sy = dy * Sh / Dh;
    for (dx = 0; dx < Dw; dx++) {
      px = X + (INTN)dx;
      if (px < 0 || px >= (INTN)C->W) { continue; }
      sx = dx * Sw / Dw;
      S  = &Src[sy * Sw + sx];
      a  = S->Reserved;
      if (a == 0) { continue; }
      D = &C->Back[py * C->W + px];
      if (a == 0xFF) {
        D->Red = S->Red; D->Green = S->Green; D->Blue = S->Blue;
      } else {
        D->Red   = (UINT8)((S->Red   * a + D->Red   * (255 - a)) / 255);
        D->Green = (UINT8)((S->Green * a + D->Green * (255 - a)) / 255);
        D->Blue  = (UINT8)((S->Blue  * a + D->Blue  * (255 - a)) / 255);
      }
    }
  }
}

/** Знак по коду. Таблица отсортирована, поэтому поиск двоичный: строк на
    экране немного, но вызовов на каждый кадр сотни. */
STATIC CONST GLYPH *FindGlyph (CONST FONT *F, CHAR16 Code)
{
  INTN Lo = 0, Hi = (INTN)F->Count - 1, Mid;

  while (Lo <= Hi) {
    Mid = (Lo + Hi) / 2;
    if (F->Glyphs[Mid].Code == Code) { return &F->Glyphs[Mid]; }
    if (F->Glyphs[Mid].Code <  Code) { Lo = Mid + 1; } else { Hi = Mid - 1; }
  }
  return NULL;
}

UINTN TextWidth (IN CHAR16 *S, BOOLEAN Big)
{
  CONST FONT *F = Big ? &gFontBig : &gFontSmall;
  CONST GLYPH *G;
  UINTN W = 0;

  if (S == NULL) { return 0; }
  while (*S != L'\0') {
    G = FindGlyph (F, *S++);
    W += (G != NULL) ? G->Advance : (UINTN)(F->Height / 2);
  }
  return W;
}

/** Уложить строку в заданную ширину, при нужде оборвав многоточием. */
VOID TextEllipsize (IN CHAR16 *S, OUT CHAR16 *Out, UINTN Max, INTN MaxW, BOOLEAN Big)
{
  CONST FONT  *F = Big ? &gFontBig : &gFontSmall;
  CONST GLYPH *G;
  UINTN  i = 0, Dots;
  INTN   W = 0;

  Out[0] = L'\0';
  if (S == NULL || MaxW <= 0) { return; }

  Dots = TextWidth (L"...", Big);
  while (S[i] != L'\0' && i < Max - 4) {
    G = FindGlyph (F, S[i]);
    W += (G != NULL) ? (INTN)G->Advance : (INTN)(F->Height / 2);
    if (W > MaxW) {
      // Отступаем назад настолько, чтобы влезло многоточие.
      while (i > 0 && W + (INTN)Dots > MaxW) {
        i--;
        G = FindGlyph (F, S[i]);
        W -= (G != NULL) ? (INTN)G->Advance : (INTN)(F->Height / 2);
      }
      CopyMem (Out, S, i * sizeof (CHAR16));
      Out[i] = L'\0';
      StrCatS (Out, Max, L"...");
      return;
    }
    i++;
  }
  StrCpyS (Out, Max, S);
}

UINTN TextHeight (BOOLEAN Big)
{
  return (Big ? &gFontBig : &gFontSmall)->Height;
}

/** Текст встроенным шрифтом.

    Полагаться на шрифт прошивки нельзя: протокола HII может не быть вовсе,
    а если есть — в нём обычно только латиница, и кириллица пропадает молча.
    Проверено в QEMU: не выводилось ни одной строки.

    Растр хранит прозрачность знака, цвет берётся из темы и смешивается с
    тем, что уже нарисовано, — поэтому текст одинаково читается и на фоне,
    и на выделенной карточке. */
VOID DrawText (IN CANVAS *C, INTN X, INTN Y, IN CHAR16 *S, UINT32 Rgb, BOOLEAN Big)
{
  CONST FONT  *F = Big ? &gFontBig : &gFontSmall;
  CONST GLYPH *G;
  UINT8        Rr = (UINT8)((Rgb >> 16) & 0xFF);
  UINT8        Gg = (UINT8)((Rgb >> 8) & 0xFF);
  UINT8        Bb = (UINT8)(Rgb & 0xFF);
  INTN         Pen = X, gx, gy, px, py;
  UINT32       a;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *D;

  if (S == NULL) { return; }

  while (*S != L'\0') {
    G = FindGlyph (F, *S++);
    if (G == NULL) { Pen += F->Height / 2; continue; }
    for (gy = 0; gy < F->Height; gy++) {
      py = Y + gy;
      if (py < 0 || py >= (INTN)C->H) { continue; }
      for (gx = 0; gx < G->Width; gx++) {
        px = Pen + gx;
        if (px < 0 || px >= (INTN)C->W) { continue; }
        a = F->Bits[G->Offset + gy * G->Width + gx];
        if (a == 0) { continue; }
        D = &C->Back[py * C->W + px];
        if (a == 255) {
          D->Red = Rr; D->Green = Gg; D->Blue = Bb;
        } else {
          D->Red   = (UINT8)((Rr * a + D->Red   * (255 - a)) / 255);
          D->Green = (UINT8)((Gg * a + D->Green * (255 - a)) / 255);
          D->Blue  = (UINT8)((Bb * a + D->Blue  * (255 - a)) / 255);
        }
      }
    }
    Pen += G->Advance;
  }
}


VOID DrawRoundedOutline (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R,
                         INTN Thick, UINT32 BorderRgb, UINT32 FillRgb)
{
  DrawRounded (C, X, Y, W, H, R, BorderRgb);
  if (W > 2 * Thick && H > 2 * Thick) {
    INTN Ir = (R > Thick) ? (R - Thick) : 0;
    DrawRounded (C, X + Thick, Y + Thick, W - 2 * Thick, H - 2 * Thick, Ir, FillRgb);
  }
}

VOID DrawRoundedOutlineGradV (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R,
                              INTN Thick, UINT32 BorderRgb, UINT32 TopRgb, UINT32 BotRgb)
{
  DrawRounded (C, X, Y, W, H, R, BorderRgb);
  if (W > 2 * Thick && H > 2 * Thick) {
    INTN Ir = (R > Thick) ? (R - Thick) : 0;
    DrawRoundedGradV (C, X + Thick, Y + Thick, W - 2 * Thick, H - 2 * Thick, Ir, TopRgb, BotRgb);
  }
}

VOID DrawCircle (IN CANVAS *C, INTN Cx, INTN Cy, INTN R, UINT32 Rgb)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL P = RgbToPixel (Rgb);
  INTN dy, dx, px, py;

  if (R <= 0) { return; }
  for (dy = -R; dy <= R; dy++) {
    py = Cy + dy;
    if (py < 0 || py >= (INTN)C->H) { continue; }
    for (dx = -R; dx <= R; dx++) {
      if (dx * dx + dy * dy <= R * R) {
        px = Cx + dx;
        if (px >= 0 && px < (INTN)C->W) {
          C->Back[py * C->W + px] = P;
        }
      }
    }
  }
}

STATIC VOID DrawLineThick (IN CANVAS *C, INTN X0, INTN Y0, INTN X1, INTN Y1, INTN R, UINT32 Rgb)
{
  INTN Dx = (X1 > X0) ? (X1 - X0) : (X0 - X1);
  INTN Dy = (Y1 > Y0) ? (Y1 - Y0) : (Y0 - Y1);
  INTN Steps = (Dx > Dy) ? Dx : Dy;
  INTN i;

  if (Steps == 0) { DrawCircle (C, X0, Y0, R, Rgb); return; }
  for (i = 0; i <= Steps; i++) {
    INTN X = X0 + (X1 - X0) * i / Steps;
    INTN Y = Y0 + (Y1 - Y0) * i / Steps;
    DrawCircle (C, X, Y, R, Rgb);
  }
}

/** Векторные Material-иконки (вместо голых букв A/R/B/E). */
VOID DrawMaterialIcon (IN CANVAS *C, ICON_KIND Kind, INTN X, INTN Y, INTN S, UINT32 Fg)
{
  INTN Cx = X + S / 2;
  INTN Cy = Y + S / 2;
  INTN T  = S / 14;
  if (T < 2) { T = 2; }

  switch (Kind) {
    case IconAndroid:
      // Голова робота Android: полукруг + две антенны + глаза
      DrawCircle (C, Cx, Cy + S / 10, S * 28 / 100, Fg);
      DrawFill (C, Cx - S * 30 / 100, Cy + S / 10, S * 60 / 100, S * 30 / 100, C->Back[(Y + 2) * C->W + (X + 2)].Red << 16 | C->Back[(Y + 2) * C->W + (X + 2)].Green << 8 | C->Back[(Y + 2) * C->W + (X + 2)].Blue);
      DrawFill (C, Cx - S * 28 / 100, Cy + S / 10, S * 56 / 100, S * 10 / 100, Fg);
      DrawLineThick (C, Cx - S * 14 / 100, Cy - S * 12 / 100, Cx - S * 24 / 100, Cy - S * 28 / 100, T / 2 + 1, Fg);
      DrawLineThick (C, Cx + S * 14 / 100, Cy - S * 12 / 100, Cx + S * 24 / 100, Cy - S * 28 / 100, T / 2 + 1, Fg);
      {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgP = C->Back[(Y + 2) * C->W + (X + 2)];
        UINT32 BgCol = ((UINT32)BgP.Red << 16) | ((UINT32)BgP.Green << 8) | BgP.Blue;
        DrawCircle (C, Cx - S * 11 / 100, Cy - S * 2 / 100, T, BgCol);
        DrawCircle (C, Cx + S * 11 / 100, Cy - S * 2 / 100, T, BgCol);
      }
      break;

    case IconLinux:
      // Силуэт вершины Arch Linux (треугольный шеврон)
      DrawLineThick (C, Cx, Cy - S * 28 / 100, Cx - S * 24 / 100, Cy + S * 26 / 100, T, Fg);
      DrawLineThick (C, Cx, Cy - S * 28 / 100, Cx + S * 24 / 100, Cy + S * 26 / 100, T, Fg);
      DrawLineThick (C, Cx - S * 14 / 100, Cy + S * 10 / 100, Cx, Cy - S * 2 / 100, T, Fg);
      DrawLineThick (C, Cx + S * 14 / 100, Cy + S * 10 / 100, Cx, Cy - S * 2 / 100, T, Fg);
      break;

    case IconWindows:
      // Четыре плитки Windows (Material Grid)
      {
        INTN G = S * 4 / 100;
        INTN Q = S * 22 / 100;
        if (G < 2) { G = 2; }
        DrawRounded (C, Cx - G - Q, Cy - G - Q, Q, Q, 3, Fg);
        DrawRounded (C, Cx + G,     Cy - G - Q, Q, Q, 3, Fg);
        DrawRounded (C, Cx - G - Q, Cy + G,     Q, Q, 3, Fg);
        DrawRounded (C, Cx + G,     Cy + G,     Q, Q, 3, Fg);
      }
      break;

    case IconIos:
      // Силуэт яблока (HackiOS / iOS)
      {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgP = C->Back[(Y + 2) * C->W + (X + 2)];
        UINT32 BgCol = ((UINT32)BgP.Red << 16) | ((UINT32)BgP.Green << 8) | BgP.Blue;
        DrawCircle (C, Cx - S * 9 / 100, Cy + S * 4 / 100, S * 19 / 100, Fg);
        DrawCircle (C, Cx + S * 9 / 100, Cy + S * 4 / 100, S * 19 / 100, Fg);
        // Вырез справа (укус)
        DrawCircle (C, Cx + S * 25 / 100, Cy + S * 1 / 100, S * 11 / 100, BgCol);
        // Листик сверху
        DrawLineThick (C, Cx + S * 1 / 100, Cy - S * 15 / 100, Cx + S * 9 / 100, Cy - S * 26 / 100, T / 2 + 1, Fg);
      }
      break;

    case IconUsb:
      // Трезубец USB
      DrawLineThick (C, Cx, Cy + S * 26 / 100, Cx, Cy - S * 24 / 100, T, Fg);
      DrawCircle (C, Cx, Cy + S * 26 / 100, T + 3, Fg);
      DrawLineThick (C, Cx, Cy + S * 8 / 100, Cx - S * 18 / 100, Cy - S * 6 / 100, T - 1, Fg);
      DrawCircle (C, Cx - S * 18 / 100, Cy - S * 10 / 100, T + 2, Fg);
      DrawLineThick (C, Cx, Cy + S * 2 / 100, Cx + S * 18 / 100, Cy - S * 12 / 100, T - 1, Fg);
      DrawFill (C, Cx + S * 18 / 100 - T - 1, Cy - S * 16 / 100 - T, (T + 2) * 2, (T + 2) * 2, Fg);
      // Стрелка на вершине
      DrawLineThick (C, Cx, Cy - S * 28 / 100, Cx - S * 8 / 100, Cy - S * 18 / 100, T - 1, Fg);
      DrawLineThick (C, Cx, Cy - S * 28 / 100, Cx + S * 8 / 100, Cy - S * 18 / 100, T - 1, Fg);
      break;

    case IconBattery:
      // Батарейка с молнией
      DrawRounded (C, Cx - S * 16 / 100, Cy - S * 28 / 100, S * 32 / 100, S * 58 / 100, S * 6 / 100, Fg);
      DrawFill (C, Cx - S * 7 / 100, Cy - S * 35 / 100, S * 14 / 100, S * 9 / 100, Fg);
      {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgB = C->Back[(Y + 2) * C->W + (X + 2)];
        UINT32 BgC = ((UINT32)BgB.Red << 16) | ((UINT32)BgB.Green << 8) | BgB.Blue;
        DrawLineThick (C, Cx + S * 5 / 100, Cy - S * 16 / 100, Cx - S * 6 / 100, Cy + S * 2 / 100, 1, BgC);
        DrawLineThick (C, Cx - S * 6 / 100, Cy + S * 2 / 100, Cx + S * 6 / 100, Cy + S * 2 / 100, 1, BgC);
        DrawLineThick (C, Cx + S * 6 / 100, Cy + S * 2 / 100, Cx - S * 5 / 100, Cy + S * 20 / 100, 1, BgC);
      }
      break;

    case IconPower:
      // Кольцо с чертой
      DrawCircle (C, Cx, Cy, S * 28 / 100, Fg);
      {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgP2 = C->Back[(Y + 2) * C->W + (X + 2)];
        UINT32 BgC2 = ((UINT32)BgP2.Red << 16) | ((UINT32)BgP2.Green << 8) | BgP2.Blue;
        DrawCircle (C, Cx, Cy, S * 28 / 100 - T - 2, BgC2);
        DrawFill (C, Cx - S * 9 / 100, Cy - S * 32 / 100, S * 18 / 100, S * 20 / 100, BgC2);
      }
      DrawFill (C, Cx - T / 2 - 1, Cy - S * 32 / 100, T + 2, S * 30 / 100, Fg);
      break;

    case IconRestart:
      // Кольцо с разрывом справа вверху и стрелкой
      DrawCircle (C, Cx, Cy, S * 28 / 100, Fg);
      {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgR = C->Back[(Y + 2) * C->W + (X + 2)];
        UINT32 BgC3 = ((UINT32)BgR.Red << 16) | ((UINT32)BgR.Green << 8) | BgR.Blue;
        INTN   r, Hh = S * 26 / 100;
        DrawCircle (C, Cx, Cy, S * 28 / 100 - T - 2, BgC3);
        DrawFill (C, Cx + S * 4 / 100, Cy - S * 32 / 100, S * 30 / 100, S * 32 / 100, BgC3);
        for (r = 0; r < Hh; r++) {                          // наконечник вправо
          INTN W2 = (r < Hh / 2 ? r : Hh - 1 - r) + 1;
          DrawFill (C, Cx + S * 4 / 100, Cy - S * 36 / 100 + r, W2, 1, Fg);
        }
      }
      break;

    case IconCharge:
      // Батарейка с молнией
      {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgB2 = C->Back[(Y + 2) * C->W + (X + 2)];
        UINT32 BgC4 = ((UINT32)BgB2.Red << 16) | ((UINT32)BgB2.Green << 8) | BgB2.Blue;
        DrawFill (C, Cx - S * 9 / 100, Cy - S * 34 / 100, S * 18 / 100, S * 8 / 100, Fg);
        DrawRounded (C, Cx - S * 21 / 100, Cy - S * 28 / 100, S * 42 / 100, S * 60 / 100, 4, Fg);
        DrawBolt (C, Cx - S * 14 / 100, Cy - S * 20 / 100, S * 28 / 100, S * 44 / 100, BgC4);
      }
      break;

    case IconGames:
      // Геймпад: скруглённый корпус + крестовина + две кнопки
      DrawRounded (C, Cx - S * 30 / 100, Cy - S * 16 / 100, S * 60 / 100, S * 32 / 100, S * 14 / 100, Fg);
      {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL BgP = C->Back[(Y + 2) * C->W + (X + 2)];
        UINT32 BgCol = ((UINT32)BgP.Red << 16) | ((UINT32)BgP.Green << 8) | BgP.Blue;
        DrawFill (C, Cx - S * 20 / 100, Cy - T / 2, S * 16 / 100, T, BgCol);
        DrawFill (C, Cx - S * 12 / 100 - T / 2, Cy - S * 8 / 100, T, S * 16 / 100, BgCol);
        DrawCircle (C, Cx + S * 12 / 100, Cy - S * 4 / 100, T, BgCol);
        DrawCircle (C, Cx + S * 20 / 100, Cy + S * 4 / 100, T, BgCol);
      }
      break;

    case IconSettings:
      // Три ползунка (Material Tune / Settings)
      DrawLineThick (C, Cx - S * 24 / 100, Cy - S * 16 / 100, Cx + S * 24 / 100, Cy - S * 16 / 100, T / 2 + 1, Fg);
      DrawCircle (C, Cx - S * 8 / 100, Cy - S * 16 / 100, T + 2, Fg);
      DrawLineThick (C, Cx - S * 24 / 100, Cy, Cx + S * 24 / 100, Cy, T / 2 + 1, Fg);
      DrawCircle (C, Cx + S * 10 / 100, Cy, T + 2, Fg);
      DrawLineThick (C, Cx - S * 24 / 100, Cy + S * 16 / 100, Cx + S * 24 / 100, Cy + S * 16 / 100, T / 2 + 1, Fg);
      DrawCircle (C, Cx - S * 4 / 100, Cy + S * 16 / 100, T + 2, Fg);
      break;

    case IconRecovery:
      // Медицинский/восстановительный крест в скруглённом контуре
      DrawRounded (C, Cx - S * 8 / 100, Cy - S * 24 / 100, S * 16 / 100, S * 48 / 100, 4, Fg);
      DrawRounded (C, Cx - S * 24 / 100, Cy - S * 8 / 100, S * 48 / 100, S * 16 / 100, 4, Fg);
      break;

    case IconBootloader:
      // Молния Fastboot
      DrawLineThick (C, Cx + S * 6 / 100, Cy - S * 26 / 100, Cx - S * 12 / 100, Cy + S * 2 / 100, T, Fg);
      DrawLineThick (C, Cx - S * 12 / 100, Cy + S * 2 / 100, Cx + S * 10 / 100, Cy + S * 2 / 100, T, Fg);
      DrawLineThick (C, Cx + S * 10 / 100, Cy + S * 2 / 100, Cx - S * 6 / 100, Cy + S * 26 / 100, T, Fg);
      break;

    case IconEdl:
      // Треугольник предупреждения с восклицательным знаком
      DrawLineThick (C, Cx, Cy - S * 26 / 100, Cx - S * 26 / 100, Cy + S * 22 / 100, T, Fg);
      DrawLineThick (C, Cx, Cy - S * 26 / 100, Cx + S * 26 / 100, Cy + S * 22 / 100, T, Fg);
      DrawLineThick (C, Cx - S * 26 / 100, Cy + S * 22 / 100, Cx + S * 26 / 100, Cy + S * 22 / 100, T, Fg);
      DrawLineThick (C, Cx, Cy - S * 8 / 100, Cx, Cy + S * 6 / 100, T, Fg);
      DrawCircle (C, Cx, Cy + S * 14 / 100, T, Fg);
      break;

    case IconShell:
      // Значок терминала >_
      DrawLineThick (C, Cx - S * 22 / 100, Cy - S * 14 / 100, Cx - S * 4 / 100, Cy, T, Fg);
      DrawLineThick (C, Cx - S * 22 / 100, Cy + S * 14 / 100, Cx - S * 4 / 100, Cy, T, Fg);
      DrawLineThick (C, Cx + S * 2 / 100, Cy + S * 14 / 100, Cx + S * 22 / 100, Cy + S * 14 / 100, T, Fg);
      break;

    case IconBack:
      // Стрелка назад <-
      DrawLineThick (C, Cx + S * 20 / 100, Cy, Cx - S * 18 / 100, Cy, T, Fg);
      DrawLineThick (C, Cx - S * 18 / 100, Cy, Cx - S * 2 / 100, Cy - S * 16 / 100, T, Fg);
      DrawLineThick (C, Cx - S * 18 / 100, Cy, Cx - S * 2 / 100, Cy + S * 16 / 100, T, Fg);
      break;

    case IconInfo:
    default:
      // Буква i в круге
      DrawCircle (C, Cx, Cy - S * 16 / 100, T, Fg);
      DrawLineThick (C, Cx, Cy - S * 4 / 100, Cx, Cy + S * 18 / 100, T, Fg);
      break;
  }
}
