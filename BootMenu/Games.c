/** @file
  Мини-игры для BootMenu (Material Design 3), управление 3 кнопками телефона:
    1. Змейка (Snake)      — VOL+ налево, VOL- направо, PWR выход
    2. Арканоид (Breakout) — VOL+ влево, VOL- вправо, PWR выход
    3. Флэппи (Flappy)     — VOL+ / PWR прыжок, VOL- выход
**/
#include "BootMenu.h"
#include "Lang.h"

STATIC UINT32 mRng = 0x13579BDF;

STATIC UINT32 NextRand (VOID)
{
  mRng ^= mRng << 13;
  mRng ^= mRng >> 17;
  mRng ^= mRng << 5;
  return mRng;
}

// ------------------------------------------------------------------ 1. Змейка

#define SNAKE_COLS  18
#define SNAKE_ROWS  24
#define SNAKE_MAX   (SNAKE_COLS * SNAKE_ROWS)

STATIC VOID PlaySnake (IN CANVAS *C, IN MENU_CONFIG *Cfg)
{
  THEME        *T = &Cfg->Theme;
  INTN          Sx[SNAKE_MAX], Sy[SNAKE_MAX];
  INTN          Len = 4;
  INTN          Dir = 1; // 0=up, 1=right, 2=down, 3=left
  INTN          Fx = 12, Fy = 10;
  UINTN         Score = 0;
  BOOLEAN       Dead = FALSE;
  EFI_INPUT_KEY Key;
  INTN          Cell, GridW, GridH, Ox, Oy, i;
  CHAR16        Buf[64];

  for (i = 0; i < Len; i++) { Sx[i] = 6 - i; Sy[i] = 10; }

  Cell  = ((INTN)C->W - 120) / SNAKE_COLS;
  if (Cell > ((INTN)C->H - 380) / SNAKE_ROWS) {
    Cell = ((INTN)C->H - 380) / SNAKE_ROWS;
  }
  GridW = Cell * SNAKE_COLS;
  GridH = Cell * SNAKE_ROWS;
  Ox    = ((INTN)C->W - GridW) / 2;
  Oy    = 190;

  while (TRUE) {
    // Опрос кнопок за кадр (~130 мс)
    for (i = 0; i < 6; i++) {
      if (PollAnyKey (&Key)) {
        if (Dead) {
          if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.ScanCode == SCAN_ESC) { return; }
          // Перезапуск по VOL+/VOL-
          Len = 4; Dir = 1; Score = 0; Dead = FALSE;
          for (INTN k = 0; k < Len; k++) { Sx[k] = 6 - k; Sy[k] = 10; }
          break;
        }
        if (Key.ScanCode == SCAN_UP) {
          Dir = (Dir + 3) % 4; // налево
        } else if (Key.ScanCode == SCAN_DOWN) {
          Dir = (Dir + 1) % 4; // направо
        } else if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.ScanCode == SCAN_ESC) {
          return;
        }
      }
      gBS->Stall (22000);
    }

    if (!Dead) {
      INTN Nx = Sx[0] + (Dir == 1 ? 1 : (Dir == 3 ? -1 : 0));
      INTN Ny = Sy[0] + (Dir == 2 ? 1 : (Dir == 0 ? -1 : 0));

      if (Nx < 0 || Nx >= SNAKE_COLS || Ny < 0 || Ny >= SNAKE_ROWS) {
        Dead = TRUE;
      } else {
        for (i = 0; i < Len - 1; i++) {
          if (Sx[i] == Nx && Sy[i] == Ny) { Dead = TRUE; break; }
        }
      }

      if (!Dead) {
        BOOLEAN Ate = (Nx == Fx && Ny == Fy);
        if (Ate && Len < SNAKE_MAX) { Len++; Score += 10; }
        for (i = Len - 1; i > 0; i--) { Sx[i] = Sx[i - 1]; Sy[i] = Sy[i - 1]; }
        Sx[0] = Nx; Sy[0] = Ny;
        if (Ate) {
          Fx = (INTN)(NextRand () % SNAKE_COLS);
          Fy = (INTN)(NextRand () % SNAKE_ROWS);
        }
      }
    }

    // Отрисовка MD3
    DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);
    DrawText (C, 48, 56, (CHAR16 *)Tr (Cfg, STR_SNAKE_SHORT), T->Text, TRUE);
    UnicodeSPrint (Buf, sizeof (Buf), Tr (Cfg, STR_SCORE_FMT), (UINT32)Score);
    {
      INTN Bw = (INTN)TextWidth (Buf, FALSE) + 56;
      DrawRounded (C, (INTN)C->W - 48 - Bw, 52, Bw, 52, 26, T->PrimaryContainer);
      DrawText (C, (INTN)C->W - 48 - Bw + 28, 62, Buf, T->OnPrimaryContainer, FALSE);
    }

    DrawRoundedOutline (C, Ox - 8, Oy - 8, GridW + 16, GridH + 16, 24, 3, T->Outline, T->Surface);

    // Яблоко
    DrawCircle (C, Ox + Fx * Cell + Cell / 2, Oy + Fy * Cell + Cell / 2, Cell * 38 / 100, T->Danger);

    // Змейка
    for (i = Len - 1; i >= 0; i--) {
      UINT32 Col = (i == 0) ? T->Accent : T->PrimaryContainer;
      DrawRounded (C, Ox + Sx[i] * Cell + 3, Oy + Sy[i] * Cell + 3, Cell - 6, Cell - 6, Cell / 3, Col);
    }

    if (Dead) {
      INTN BoxW = 580, BoxH = 190;
      INTN Bx = ((INTN)C->W - BoxW) / 2, By = Oy + (GridH - BoxH) / 2;
      CHAR16 *OverT = (CHAR16 *)Tr (Cfg, STR_SNAKE_OVER);
      CHAR16 *OverS = (CHAR16 *)Tr (Cfg, STR_OVER_VOL_PWR);
      DrawRoundedOutline (C, Bx, By, BoxW, BoxH, 28, 3, T->Danger, T->SurfaceHigh);
      DrawText (C, Bx + (BoxW - (INTN)TextWidth (OverT, TRUE)) / 2, By + 38, OverT, T->Danger, TRUE);
      DrawText (C, Bx + (BoxW - (INTN)TextWidth (OverS, FALSE)) / 2, By + 110, OverS, T->TextDim, FALSE);
    }

    DrawRounded (C, 48, (INTN)C->H - 110, (INTN)C->W - 96, 64, 32, T->SurfaceHigh);
    {
      CHAR16 *Hint = (CHAR16 *)Tr (Cfg, STR_HINT_SNAKE);
      DrawText (C, (INTN)C->W / 2 - (INTN)TextWidth (Hint, FALSE) / 2, (INTN)C->H - 92, Hint, T->TextDim, FALSE);
    }
    CanvasPresent (C);
  }
}

// ------------------------------------------------------------------ 2. Арканоид

#define BRICK_ROWS  5
#define BRICK_COLS  8

STATIC VOID PlayBreakout (IN CANVAS *C, IN MENU_CONFIG *Cfg)
{
  THEME        *T = &Cfg->Theme;
  BOOLEAN       Bricks[BRICK_ROWS][BRICK_COLS];
  INTN          FieldX = 48, FieldY = 170;
  INTN          FieldW = (INTN)C->W - 96;
  INTN          FieldH = (INTN)C->H - 320;
  INTN          PadW   = FieldW / 4;
  INTN          PadH   = 22;
  INTN          PadX   = FieldX + (FieldW - PadW) / 2;
  INTN          PadY   = FieldY + FieldH - 56;
  INTN          BallX  = FieldX + FieldW / 2;
  INTN          BallY  = PadY - 24;
  INTN          Vx     = 11, Vy = -13;
  INTN          BallR  = 13;
  UINTN         Score  = 0;
  BOOLEAN       Over   = FALSE;
  EFI_INPUT_KEY Key;
  INTN          r, c, Bw, Bh;
  CHAR16        Buf[64];
  STATIC CONST UINT32 RowCols[BRICK_ROWS] = { 0xFF6B6B, 0xFFB951, 0x6DD58C, 0xADC6FF, 0xD0BCFF };

  for (r = 0; r < BRICK_ROWS; r++) {
    for (c = 0; c < BRICK_COLS; c++) { Bricks[r][c] = TRUE; }
  }
  Bw = (FieldW - 36) / BRICK_COLS;
  Bh = 40;

  while (TRUE) {
    if (PollAnyKey (&Key)) {
      if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.ScanCode == SCAN_ESC) {
        return;
      }
      if (Over) {
        for (r = 0; r < BRICK_ROWS; r++) {
          for (c = 0; c < BRICK_COLS; c++) { Bricks[r][c] = TRUE; }
        }
        PadX = FieldX + (FieldW - PadW) / 2;
        BallX = FieldX + FieldW / 2; BallY = PadY - 24;
        Vx = 11; Vy = -13; Score = 0; Over = FALSE;
      } else if (Key.ScanCode == SCAN_UP) {
        PadX -= 68;
        if (PadX < FieldX + 8) { PadX = FieldX + 8; }
      } else if (Key.ScanCode == SCAN_DOWN) {
        PadX += 68;
        if (PadX + PadW > FieldX + FieldW - 8) { PadX = FieldX + FieldW - 8 - PadW; }
      }
    }

    if (!Over) {
      BallX += Vx;
      BallY += Vy;

      if (BallX - BallR <= FieldX + 4) { BallX = FieldX + 4 + BallR; Vx = -Vx; }
      if (BallX + BallR >= FieldX + FieldW - 4) { BallX = FieldX + FieldW - 4 - BallR; Vx = -Vx; }
      if (BallY - BallR <= FieldY + 4) { BallY = FieldY + 4 + BallR; Vy = -Vy; }

      // Отскок от платформы
      if (Vy > 0 && BallY + BallR >= PadY && BallY - BallR <= PadY + PadH &&
          BallX >= PadX - BallR && BallX <= PadX + PadW + BallR)
      {
        Vy = -Vy;
        BallY = PadY - BallR;
        Vx = (BallX - (PadX + PadW / 2)) * 18 / (PadW / 2);
        if (Vx == 0) { Vx = 5; }
      }

      // Кирпичи
      for (r = 0; r < BRICK_ROWS; r++) {
        for (c = 0; c < BRICK_COLS; c++) {
          if (!Bricks[r][c]) { continue; }
          INTN Bx = FieldX + 18 + c * Bw;
          INTN By = FieldY + 40 + r * (Bh + 10);
          if (BallX + BallR >= Bx && BallX - BallR <= Bx + Bw - 8 &&
              BallY + BallR >= By && BallY - BallR <= By + Bh)
          {
            Bricks[r][c] = FALSE;
            Vy = -Vy;
            Score += 20;
            break;
          }
        }
      }

      if (BallY > FieldY + FieldH) { Over = TRUE; }
    }

    DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);
    DrawText (C, 48, 56, (CHAR16 *)Tr (Cfg, STR_BREAKOUT_SHORT), T->Text, TRUE);
    UnicodeSPrint (Buf, sizeof (Buf), Tr (Cfg, STR_SCORE_FMT), (UINT32)Score);
    {
      INTN Bw = (INTN)TextWidth (Buf, FALSE) + 56;
      DrawRounded (C, (INTN)C->W - 48 - Bw, 52, Bw, 52, 26, T->PrimaryContainer);
      DrawText (C, (INTN)C->W - 48 - Bw + 28, 62, Buf, T->OnPrimaryContainer, FALSE);
    }

    DrawRoundedOutline (C, FieldX, FieldY, FieldW, FieldH, 28, 3, T->Outline, T->Surface);

    for (r = 0; r < BRICK_ROWS; r++) {
      for (c = 0; c < BRICK_COLS; c++) {
        if (!Bricks[r][c]) { continue; }
        DrawRounded (C, FieldX + 18 + c * Bw, FieldY + 40 + r * (Bh + 10),
                     Bw - 10, Bh, 10, RowCols[r]);
      }
    }

    DrawRounded (C, PadX, PadY, PadW, PadH, 11, T->Accent);
    DrawCircle (C, BallX, BallY, BallR, T->Text);

    if (Over) {
      INTN BoxW = 580, BoxH = 190;
      INTN Bx = ((INTN)C->W - BoxW) / 2, By = FieldY + (FieldH - BoxH) / 2;
      CHAR16 *OverT = (CHAR16 *)Tr (Cfg, STR_BREAKOUT_OVER);
      CHAR16 *OverS = (CHAR16 *)Tr (Cfg, STR_OVER_VOL_PWR);
      DrawRoundedOutline (C, Bx, By, BoxW, BoxH, 28, 3, T->Danger, T->SurfaceHigh);
      DrawText (C, Bx + (BoxW - (INTN)TextWidth (OverT, TRUE)) / 2, By + 38, OverT, T->Danger, TRUE);
      DrawText (C, Bx + (BoxW - (INTN)TextWidth (OverS, FALSE)) / 2, By + 110, OverS, T->TextDim, FALSE);
    }

    DrawRounded (C, 48, (INTN)C->H - 110, (INTN)C->W - 96, 64, 32, T->SurfaceHigh);
    {
      CHAR16 *Hint = (CHAR16 *)Tr (Cfg, STR_HINT_BREAKOUT);
      DrawText (C, (INTN)C->W / 2 - (INTN)TextWidth (Hint, FALSE) / 2, (INTN)C->H - 92, Hint, T->TextDim, FALSE);
    }
    CanvasPresent (C);
    gBS->Stall (22000);
  }
}

// ------------------------------------------------------------------ 3. Флэппи

STATIC VOID PlayFlappy (IN CANVAS *C, IN MENU_CONFIG *Cfg)
{
  THEME        *T = &Cfg->Theme;
  INTN          Fx = 48, Fy = 170;
  INTN          Fw = (INTN)C->W - 96;
  INTN          Fh = (INTN)C->H - 320;
  INTN          BirdX = Fx + Fw / 4;
  INTN          BirdY = Fy + Fh / 2;
  INTN          BirdV = 0;
  INTN          PipeX = Fx + Fw;
  INTN          GapY  = Fy + Fh / 3;
  INTN          GapH  = 290;
  INTN          PipeW = 92;
  UINTN         Score = 0;
  BOOLEAN       Over  = FALSE;
  EFI_INPUT_KEY Key;
  CHAR16        Buf[64];

  while (TRUE) {
    if (PollAnyKey (&Key)) {
      if (Key.ScanCode == SCAN_DOWN || Key.ScanCode == SCAN_ESC) {
        return;
      }
      if (Over) {
        BirdY = Fy + Fh / 2; BirdV = 0;
        PipeX = Fx + Fw; GapY = Fy + Fh / 3;
        Score = 0; Over = FALSE;
      } else {
        BirdV = -22; // прыжок!
      }
    }

    if (!Over) {
      BirdV += 2;
      BirdY += BirdV;
      PipeX -= 14;

      if (PipeX + PipeW < Fx) {
        PipeX = Fx + Fw;
        GapY  = Fy + 120 + (INTN)(NextRand () % (UINT32)(Fh - GapH - 240));
        Score++;
      }

      if (BirdY < Fy + 20 || BirdY > Fy + Fh - 20) { Over = TRUE; }
      if (BirdX + 22 > PipeX && BirdX - 22 < PipeX + PipeW) {
        if (BirdY - 22 < GapY || BirdY + 22 > GapY + GapH) { Over = TRUE; }
      }
    }

    DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);
    DrawText (C, 48, 56, (CHAR16 *)Tr (Cfg, STR_FLAPPY_SHORT), T->Text, TRUE);
    UnicodeSPrint (Buf, sizeof (Buf), Tr (Cfg, STR_SCORE_FMT), (UINT32)Score);
    {
      INTN Bw = (INTN)TextWidth (Buf, FALSE) + 56;
      DrawRounded (C, (INTN)C->W - 48 - Bw, 52, Bw, 52, 26, T->PrimaryContainer);
      DrawText (C, (INTN)C->W - 48 - Bw + 28, 62, Buf, T->OnPrimaryContainer, FALSE);
    }

    DrawRoundedOutline (C, Fx, Fy, Fw, Fh, 28, 3, T->Outline, T->Surface);

    // Трубы
    if (PipeX < Fx + Fw - 4) {
      INTN DrawX = (PipeX < Fx + 4) ? (Fx + 4) : PipeX;
      INTN DrawW = PipeW - (DrawX - PipeX);
      if (DrawX + DrawW > Fx + Fw - 4) { DrawW = Fx + Fw - 4 - DrawX; }
      if (DrawW > 0) {
        DrawRounded (C, DrawX, Fy + 4, DrawW, GapY - (Fy + 4), 14, T->PrimaryContainer);
        DrawRounded (C, DrawX, GapY + GapH, DrawW, (Fy + Fh - 4) - (GapY + GapH), 14, T->PrimaryContainer);
      }
    }

    // Кубик/птичка
    DrawCircle (C, BirdX, BirdY, 24, T->Accent);
    DrawCircle (C, BirdX + 8, BirdY - 6, 5, T->AccentText);

    if (Over) {
      INTN BoxW = 580, BoxH = 190;
      INTN Bx = ((INTN)C->W - BoxW) / 2, By = Fy + (Fh - BoxH) / 2;
      CHAR16 *OverT = (CHAR16 *)Tr (Cfg, STR_FLAPPY_OVER);
      CHAR16 *OverS = (CHAR16 *)Tr (Cfg, STR_OVER_FLAPPY);
      DrawRoundedOutline (C, Bx, By, BoxW, BoxH, 28, 3, T->Danger, T->SurfaceHigh);
      DrawText (C, Bx + (BoxW - (INTN)TextWidth (OverT, TRUE)) / 2, By + 38, OverT, T->Danger, TRUE);
      DrawText (C, Bx + (BoxW - (INTN)TextWidth (OverS, FALSE)) / 2, By + 110, OverS, T->TextDim, FALSE);
    }

    DrawRounded (C, 48, (INTN)C->H - 110, (INTN)C->W - 96, 64, 32, T->SurfaceHigh);
    {
      CHAR16 *Hint = (CHAR16 *)Tr (Cfg, STR_HINT_FLAPPY);
      DrawText (C, (INTN)C->W / 2 - (INTN)TextWidth (Hint, FALSE) / 2, (INTN)C->H - 92, Hint, T->TextDim, FALSE);
    }
    CanvasPresent (C);
    gBS->Stall (28000);
  }
}

// ------------------------------------------------------------------ Меню игр

VOID RunGamesMenu (IN CANVAS *C, IN MENU_CONFIG *Cfg)
{
  STATIC CONST STR_ID TitleIds[4] = {
    STR_GAME_SNAKE_TITLE,
    STR_GAME_BREAKOUT_TITLE,
    STR_GAME_FLAPPY_TITLE,
    STR_SET_BACK_TITLE
  };
  STATIC CONST STR_ID SubIds[4] = {
    STR_GAME_SNAKE_SUB,
    STR_GAME_BREAKOUT_SUB,
    STR_GAME_FLAPPY_SUB,
    STR_SET_BACK_SUB
  };
  UINTN         Sel = 0;
  EFI_INPUT_KEY Key;

  while (TRUE) {
    THEME *T = &Cfg->Theme;
    INTN   Pad = 48;
    INTN   CardW = (INTN)C->W - Pad * 2;
    INTN   CardH = 132;
    INTN   Gap   = 18;
    INTN   Y     = 170;
    UINTN  i;

    DrawFill (C, 0, 0, (INTN)C->W, (INTN)C->H, T->Bg);
    DrawText (C, Pad, 56, (CHAR16 *)Tr (Cfg, STR_GAMES_TITLE), T->Text, TRUE);
    DrawText (C, Pad, 108, (CHAR16 *)Tr (Cfg, STR_GAMES_SUBTITLE), T->TextDim, FALSE);

    for (i = 0; i < 4; i++) {
      BOOLEAN Cur = (i == Sel);
      if (Cur) {
        DrawRoundedOutline (C, Pad, Y, CardW, CardH, 28, 3, T->Accent, T->PrimaryContainer);
      } else {
        DrawRounded (C, Pad, Y, CardW, CardH, 28, T->Surface);
      }

      DrawCircle (C, Pad + 56, Y + CardH / 2, 38, Cur ? T->Accent : T->SurfaceHigh);
      DrawMaterialIcon (C, (i == 3) ? IconBack : IconGames, Pad + 24, Y + CardH / 2 - 32, 64,
                        Cur ? T->AccentText : T->Accent);

      DrawText (C, Pad + 116, Y + 28, (CHAR16 *)Tr (Cfg, TitleIds[i]), Cur ? T->OnPrimaryContainer : T->Text, TRUE);
      DrawText (C, Pad + 116, Y + 76, (CHAR16 *)Tr (Cfg, SubIds[i]),   Cur ? T->OnPrimaryContainer : T->TextDim, FALSE);
      Y += CardH + Gap;
    }

    DrawRounded (C, Pad, (INTN)C->H - 120, CardW, 68, 34, T->SurfaceHigh);
    {
      CHAR16 *Hint = (CHAR16 *)Tr (Cfg, STR_HINT_GAMES_MENU);
      DrawText (C, (INTN)C->W / 2 - (INTN)TextWidth (Hint, FALSE) / 2, (INTN)C->H - 100, Hint, T->TextDim, FALSE);
    }
    CanvasPresent (C);

    while (!PollAnyKey (&Key)) { gBS->Stall (40000); }

    if (Key.ScanCode == SCAN_UP) {
      Sel = (Sel == 0) ? 3 : Sel - 1;
    } else if (Key.ScanCode == SCAN_DOWN) {
      Sel = (Sel + 1) % 4;
    } else if (Key.ScanCode == SCAN_ESC) {
      return;
    } else if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.UnicodeChar == L' ') {
      if (Sel == 0)      { PlaySnake (C, Cfg); }
      else if (Sel == 1) { PlayBreakout (C, Cfg); }
      else if (Sel == 2) { PlayFlappy (C, Cfg); }
      else               { return; }
    }
  }
}
