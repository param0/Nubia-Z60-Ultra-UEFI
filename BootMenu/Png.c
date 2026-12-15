/** @file
  Разбор PNG: inflate, снятие фильтров построчно, перевод в BGRA.

  Своя реализация, без внешних библиотек: сборка edk2 идёт в своей среде, и
  тянуть туда zlib с libpng ради нескольких иконок — лишняя зависимость.
  Файл не зависит от протоколов UEFI, поэтому собирается и обычным
  компилятором: см. test/png-test.c.
**/
#include "Png.h"

// ---------------------------------------------------------------- inflate

typedef struct {
  CONST UINT8 *In;
  UINTN        InLen, InPos;
  UINT32       Bit, BitCnt;
  UINT8       *Out;
  UINTN        OutLen, OutPos;
} INF;

typedef struct {
  UINT16 Count[16];
  UINT16 Sym[288];
} HUFF;

STATIC UINT32 InfBits (INF *S, UINT32 N)
{
  UINT32 V = 0, i;
  for (i = 0; i < N; i++) {
    if (S->BitCnt == 0) {
      if (S->InPos >= S->InLen) { return V; }
      S->Bit    = S->In[S->InPos++];
      S->BitCnt = 8;
    }
    V |= ((S->Bit & 1) << i);
    S->Bit >>= 1;
    S->BitCnt--;
  }
  return V;
}

STATIC VOID HuffBuild (HUFF *H, CONST UINT8 *Len, UINTN N)
{
  UINT16 Offs[16];
  UINTN  i;

  for (i = 0; i < 16; i++) { H->Count[i] = 0; }
  for (i = 0; i < N; i++)  { H->Count[Len[i]]++; }
  H->Count[0] = 0;
  Offs[0] = 0;
  for (i = 1; i < 16; i++) { Offs[i] = (UINT16)(Offs[i - 1] + H->Count[i - 1]); }
  for (i = 0; i < N; i++) {
    if (Len[i] != 0) { H->Sym[Offs[Len[i]]++] = (UINT16)i; }
  }
}

STATIC INTN HuffDecode (INF *S, HUFF *H)
{
  INTN Code = 0, First = 0, Index = 0, Len;

  for (Len = 1; Len < 16; Len++) {
    Code |= (INTN)InfBits (S, 1);
    if (Code - First < H->Count[Len]) { return H->Sym[Index + (Code - First)]; }
    Index += H->Count[Len];
    First  = (First + H->Count[Len]) << 1;
    Code <<= 1;
  }
  return -1;
}

STATIC CONST UINT16 mLenBase[]  = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
STATIC CONST UINT16 mLenExtra[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
STATIC CONST UINT16 mDstBase[]  = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
STATIC CONST UINT16 mDstExtra[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

STATIC EFI_STATUS InfBlock (INF *S, HUFF *L, HUFF *D)
{
  INTN Sym;
  UINTN Len, Dist, i;

  while (TRUE) {
    Sym = HuffDecode (S, L);
    if (Sym < 0) { return EFI_DEVICE_ERROR; }
    if (Sym < 256) {
      if (S->OutPos >= S->OutLen) { return EFI_BUFFER_TOO_SMALL; }
      S->Out[S->OutPos++] = (UINT8)Sym;
      continue;
    }
    if (Sym == 256) { return EFI_SUCCESS; }
    Sym -= 257;
    if (Sym >= 29) { return EFI_DEVICE_ERROR; }
    Len  = mLenBase[Sym] + InfBits (S, mLenExtra[Sym]);
    Sym  = HuffDecode (S, D);
    if (Sym < 0 || Sym >= 30) { return EFI_DEVICE_ERROR; }
    Dist = mDstBase[Sym] + InfBits (S, mDstExtra[Sym]);
    if (Dist > S->OutPos) { return EFI_DEVICE_ERROR; }
    for (i = 0; i < Len; i++) {
      if (S->OutPos >= S->OutLen) { return EFI_BUFFER_TOO_SMALL; }
      S->Out[S->OutPos] = S->Out[S->OutPos - Dist];
      S->OutPos++;
    }
  }
}

STATIC EFI_STATUS Inflate (CONST UINT8 *In, UINTN InLen, UINT8 *Out, UINTN OutLen, UINTN *Written)
{
  INF  S;
  HUFF L, D;
  UINT8 Lengths[320];
  UINTN i;
  UINT32 Final, Type;
  EFI_STATUS Status;

  ZeroMem (&S, sizeof (S));
  S.In = In; S.InLen = InLen; S.Out = Out; S.OutLen = OutLen;

  do {
    Final = InfBits (&S, 1);
    Type  = InfBits (&S, 2);

    if (Type == 0) {
      UINT32 Len;
      S.BitCnt = 0;
      if (S.InPos + 4 > S.InLen) { return EFI_DEVICE_ERROR; }
      Len = (UINT32)S.In[S.InPos] | ((UINT32)S.In[S.InPos + 1] << 8);
      S.InPos += 4;
      if (S.InPos + Len > S.InLen || S.OutPos + Len > S.OutLen) { return EFI_DEVICE_ERROR; }
      CopyMem (S.Out + S.OutPos, S.In + S.InPos, Len);
      S.InPos  += Len;
      S.OutPos += Len;
      continue;
    }

    if (Type == 1) {
      for (i = 0; i < 144; i++) { Lengths[i] = 8; }
      for (; i < 256; i++)      { Lengths[i] = 9; }
      for (; i < 280; i++)      { Lengths[i] = 7; }
      for (; i < 288; i++)      { Lengths[i] = 8; }
      HuffBuild (&L, Lengths, 288);
      for (i = 0; i < 30; i++)  { Lengths[i] = 5; }
      HuffBuild (&D, Lengths, 30);
    } else if (Type == 2) {
      STATIC CONST UINT8 Ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
      UINT32 HLit, HDist, HCLen;
      UINT8  CL[19];
      HUFF   CLH;
      UINTN  n = 0;

      HLit  = InfBits (&S, 5) + 257;
      HDist = InfBits (&S, 5) + 1;
      HCLen = InfBits (&S, 4) + 4;
      ZeroMem (CL, sizeof (CL));
      for (i = 0; i < HCLen; i++) { CL[Ord[i]] = (UINT8)InfBits (&S, 3); }
      HuffBuild (&CLH, CL, 19);

      while (n < HLit + HDist) {
        INTN Sym = HuffDecode (&S, &CLH);
        if (Sym < 0) { return EFI_DEVICE_ERROR; }
        if (Sym < 16) {
          Lengths[n++] = (UINT8)Sym;
        } else if (Sym == 16) {
          UINT32 Rep = 3 + InfBits (&S, 2);
          UINT8  Prev = (n > 0) ? Lengths[n - 1] : 0;
          while (Rep-- > 0 && n < 320) { Lengths[n++] = Prev; }
        } else if (Sym == 17) {
          UINT32 Rep = 3 + InfBits (&S, 3);
          while (Rep-- > 0 && n < 320) { Lengths[n++] = 0; }
        } else {
          UINT32 Rep = 11 + InfBits (&S, 7);
          while (Rep-- > 0 && n < 320) { Lengths[n++] = 0; }
        }
      }
      HuffBuild (&L, Lengths, HLit);
      HuffBuild (&D, Lengths + HLit, HDist);
    } else {
      return EFI_DEVICE_ERROR;
    }

    Status = InfBlock (&S, &L, &D);
    if (EFI_ERROR (Status)) { return Status; }
  } while (Final == 0);

  *Written = S.OutPos;
  return EFI_SUCCESS;
}

// -------------------------------------------------------------------- PNG

STATIC UINT32 Be32 (CONST UINT8 *P)
{
  return ((UINT32)P[0] << 24) | ((UINT32)P[1] << 16) | ((UINT32)P[2] << 8) | (UINT32)P[3];
}

STATIC UINT8 Paeth (INTN a, INTN b, INTN c)
{
  INTN p  = a + b - c;
  INTN pa = p > a ? p - a : a - p;
  INTN pb = p > b ? p - b : b - p;
  INTN pc = p > c ? p - c : c - p;
  if (pa <= pb && pa <= pc) { return (UINT8)a; }
  if (pb <= pc)             { return (UINT8)b; }
  return (UINT8)c;
}

EFI_STATUS PngDecode (CONST UINT8 *Buf, UINTN Size,
                             PNG_PIXEL **Out, UINTN *OutW, UINTN *OutH)
{
  STATIC CONST UINT8 Sig[8] = {137,'P','N','G','\r','\n',26,'\n'};
  UINTN   Pos = 8, Chan = 0, Bpp, Stride, RawLen, Got = 0, x, y;
  UINT32  W = 0, H = 0;
  UINT8   Depth = 0, Color = 0, Interlace = 0;
  UINT8  *Idat = NULL, *Raw = NULL;
  UINTN   IdatLen = 0, IdatCap = 0;
  UINT8   Pal[256 * 3];
  UINT8   PalA[256];
  UINTN   PalN = 0, PalAN = 0;
  EFI_STATUS Status = EFI_UNSUPPORTED;
  PNG_PIXEL *Img = NULL;

  if (Size < 8 || CompareMem (Buf, Sig, 8) != 0) { return EFI_UNSUPPORTED; }
  SetMem (PalA, sizeof (PalA), 0xFF);

  while (Pos + 8 <= Size) {
    UINT32 Len  = Be32 (Buf + Pos);
    CONST UINT8 *Type = Buf + Pos + 4;
    CONST UINT8 *Data = Buf + Pos + 8;
    if (Pos + 12 + Len > Size) { break; }

    if (CompareMem (Type, "IHDR", 4) == 0 && Len >= 13) {
      W         = Be32 (Data);
      H         = Be32 (Data + 4);
      Depth     = Data[8];
      Color     = Data[9];
      Interlace = Data[12];
    } else if (CompareMem (Type, "PLTE", 4) == 0) {
      PalN = Len / 3;
      if (PalN > 256) { PalN = 256; }
      CopyMem (Pal, Data, PalN * 3);
    } else if (CompareMem (Type, "tRNS", 4) == 0) {
      PalAN = Len > 256 ? 256 : Len;
      CopyMem (PalA, Data, PalAN);
    } else if (CompareMem (Type, "IDAT", 4) == 0) {
      if (IdatLen + Len > IdatCap) {
        UINTN NewCap = (IdatCap == 0) ? (Len + 4096) : (IdatCap * 2 + Len);
        UINT8 *N = AllocateZeroPool (NewCap);
        if (N == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }
        if (Idat != NULL) { CopyMem (N, Idat, IdatLen); FreePool (Idat); }
        Idat = N; IdatCap = NewCap;
      }
      CopyMem (Idat + IdatLen, Data, Len);
      IdatLen += Len;
    } else if (CompareMem (Type, "IEND", 4) == 0) {
      break;
    }
    Pos += 12 + Len;
  }

  if (W == 0 || H == 0 || Idat == NULL) { goto Done; }
  // Чересстрочный разбирать не берёмся: это отдельный проход по семи
  // решёткам, а редакторы его почти не ставят. Лучше честный отказ.
  if (Depth != 8 || Interlace != 0) { goto Done; }
  if (W > 4096 || H > 4096)         { goto Done; }

  switch (Color) {
    case 0: Chan = 1; break;   // серый
    case 2: Chan = 3; break;   // RGB
    case 3: Chan = 1; break;   // палитра
    case 4: Chan = 2; break;   // серый + альфа
    case 6: Chan = 4; break;   // RGBA
    default: goto Done;
  }

  Bpp    = Chan;
  Stride = (UINTN)W * Chan;
  RawLen = ((UINTN)H) * (Stride + 1);
  Raw    = AllocateZeroPool (RawLen);
  if (Raw == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }

  // Два байта заголовка zlib пропускаем: сам поток дальше.
  Status = Inflate (Idat + 2, IdatLen - 2, Raw, RawLen, &Got);
  if (EFI_ERROR (Status)) { goto Done; }

  Img = AllocateZeroPool ((UINTN)W * H * sizeof (PNG_PIXEL));
  if (Img == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }

  for (y = 0; y < H; y++) {
    UINT8 *Row  = Raw + y * (Stride + 1);
    UINT8  Filt = Row[0];
    UINT8 *Cur  = Row + 1;
    UINT8 *Prev = (y == 0) ? NULL : (Raw + (y - 1) * (Stride + 1) + 1);
    UINTN  i;

    for (i = 0; i < Stride; i++) {
      INTN a = (i >= Bpp) ? Cur[i - Bpp] : 0;
      INTN b = (Prev != NULL) ? Prev[i] : 0;
      INTN c = (Prev != NULL && i >= Bpp) ? Prev[i - Bpp] : 0;
      switch (Filt) {
        case 0: break;
        case 1: Cur[i] = (UINT8)(Cur[i] + a); break;
        case 2: Cur[i] = (UINT8)(Cur[i] + b); break;
        case 3: Cur[i] = (UINT8)(Cur[i] + ((a + b) / 2)); break;
        case 4: Cur[i] = (UINT8)(Cur[i] + Paeth (a, b, c)); break;
        default: Status = EFI_DEVICE_ERROR; goto Done;
      }
    }

    for (x = 0; x < W; x++) {
      PNG_PIXEL *P = &Img[y * W + x];
      UINT8 *S = Cur + x * Chan;
      switch (Color) {
        case 0: P->Red = P->Green = P->Blue = S[0]; P->Reserved = 0xFF; break;
        case 2: P->Red = S[0]; P->Green = S[1]; P->Blue = S[2]; P->Reserved = 0xFF; break;
        case 3: {
          UINTN k = S[0];
          if (k < PalN) { P->Red = Pal[k*3]; P->Green = Pal[k*3+1]; P->Blue = Pal[k*3+2]; }
          P->Reserved = (k < PalAN) ? PalA[k] : 0xFF;
          break;
        }
        case 4: P->Red = P->Green = P->Blue = S[0]; P->Reserved = S[1]; break;
        case 6: P->Red = S[0]; P->Green = S[1]; P->Blue = S[2]; P->Reserved = S[3]; break;
      }
    }
  }

  *Out  = Img;
  *OutW = W;
  *OutH = H;
  Img   = NULL;
  Status = EFI_SUCCESS;

Done:
  if (Idat != NULL) { FreePool (Idat); }
  if (Raw  != NULL) { FreePool (Raw); }
  if (Img  != NULL) { FreePool (Img); }
  return Status;
}

EFI_STATUS InflateRaw (CONST UINT8 *In, UINTN InLen, UINT8 *Out, UINTN OutLen, UINTN *Written)
{
  return Inflate (In, InLen, Out, OutLen, Written);
}

