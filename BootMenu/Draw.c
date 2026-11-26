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

/** Скруглённый прямоугольник. Углы считаются по окружности, без сглаживания:
    на экране телефона с его плотностью ступенька не видна, а код вдвое проще. */
VOID DrawRounded (IN CANVAS *C, INTN X, INTN Y, INTN W, INTN H, INTN R, UINT32 Rgb)
{
  INTN y, dx, dy, cut;

  if (R <= 0) { DrawFill (C, X, Y, W, H, Rgb); return; }
  if (R > W / 2) { R = W / 2; }
  if (R > H / 2) { R = H / 2; }

  DrawFill (C, X, Y + R, W, H - 2 * R, Rgb);
  for (y = 0; y < R; y++) {
    dy  = R - y;
    cut = R;
    for (dx = 0; dx < R; dx++) {
      if ((R - dx) * (R - dx) + dy * dy <= R * R) { cut = dx; break; }
    }
    DrawFill (C, X + cut, Y + y, W - 2 * cut, 1, Rgb);
    DrawFill (C, X + cut, Y + H - 1 - y, W - 2 * cut, 1, Rgb);
  }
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
