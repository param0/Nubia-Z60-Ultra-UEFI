#!/usr/bin/env python3
"""Правки консоли на экране — единственного канала лога.

UART наружу на cerro не выведен, EUD закрыт TrustZone, в разделы писать
нечем до UFSDxe. Значит весь разбор идёт по экрану, и его надо сделать
пригодным для чтения.

Четыре правки, каждая со своей меткой, повторный запуск безопасен:

1. Чистка экрана при запуске. FbConReset сбрасывает только позицию, а
   стоковый сплэш от ABL остаётся под текстом.
2. Чистка при завороте. Заполнив экран, FbCon не прокручивает, а
   обнуляет позицию и пишет поверх старого — получаются строки из
   нового и старого текста вперемешку. Прокрутку включать дорого
   (копирование 11 МБ на строку), да и готовая FbConScrollUp написана
   под 16 бит на пиксель и для 32-битного буфера неверна.
3. Отсев дампа HOB. Семьдесят с лишним строк "Memory Allocation" не
   отделить уровнем печати: они идут той же маской INFO|LOAD, что и
   "Loading driver at". Битом DEBUG_CODE — тоже нельзя: печать имени
   драйвера сама внутри DEBUG_CODE_BEGIN().
4. Нумерация строк. Снимает последнюю неоднозначность: если что-то
   всё же затёрлось, это видно по разрыву в номерах.
"""
import sys
from pathlib import Path

M_CRLOG = "/* cerro: журнал в память */"
M_SHARED = "/* cerro: общее состояние консоли */"
M_INIT = "/* cerro: чистка экрана при запуске */"
M_WRAP = "/* cerro: чистка экрана при завороте */"
M_HELP = "/* cerro: отсев дампа HOB и нумерация строк */"
M_LOOP = "/* cerro: нумерация */"

# Отсев по началу строки. Экран — единственный канал лога, и он не
# бесконечный: как только вывод перестаёт помещаться, консоль
# заворачивается, чистит экран, и начало теряется вместе с именем
# упавшего модуля.
#
#   Memory Allocation / FV Hob / FV2 Hob — дамп HOB из DxeCore, 70+ строк.
#   !!!!!!!! — предупреждения о выравнивании секций блобов: по две строки
#     на каждый, причём вторая с полным путём сборки ZTE, а он занимает
#     две-три строки экрана.
#   Running on older version / DTBExtnProtocol — разобранные и ожидаемые,
#     повторяются у каждого блоба.
PREFIXES = (
    "Memory Allocation",
    "FV Hob",
    "FV2 Hob",
    "!!!!!!!!",
    "Running on older version",
    "Locate DTBExtnProtocol failed",
    "Failed to Locate DTBExtnProtocol",
    # Дамп исключения занимает под девяносто строк и затирает список
    # драйверов — а именно в нём написано, какой модуль упал. Векторные
    # регистры и дамп стека при разборе ни разу не пригодились,
    # поэтому режем их: остаются кадры вызовов, X-регистры, ESR и FAR.
    " V",            # V0..V9  (поле выровнено по правому краю)
    "V1",            # V10..V19
    "V2",            # V20..V29
    "V3",            # V30, V31
    "Stack dump",
    "  0000",        # строки дампа стека
    "> 0000",        # строка с указателем стека
)

# SerialPortLib линкуется в каждый модуль отдельно, поэтому у DxeCore,
# у PrePi (через него печатают блобы по шиму) и у любого другого модуля
# своя копия m_Position. Несколько курсоров пишут в один буфер экрана,
# каждый со своего места, — отсюда строки-гибриды и дыры в нумерации.
#
# Выносим состояние в общую страницу по фиксированному адресу: начало
# фреймбуфера плюс 16 МиБ. Это внутри зарезервированной области Splash
# (0xE3940000 + 0x2B00000) и заведомо за пределами видимого буфера
# (1116 x 2480 x 4 = около 10.6 МиБ), так что на картинку не влияет.
SHARED_OLD = """FBCON_POSITION m_Position;
FBCON_POSITION m_MaxPosition;
FBCON_COLOR    m_Color;
BOOLEAN        m_Initialized = FALSE;
"""

SHARED_NEW = """%s
#define FBCON_SHARED_MAGIC   SIGNATURE_32 ('C', 'R', 'F', 'B')
#define FBCON_SHARED_OFFSET  0x01000000

typedef struct {
  UINT32          Magic;
  FBCON_POSITION  Position;
  FBCON_POSITION  MaxPosition;
  FBCON_COLOR     Color;
  BOOLEAN         Initialized;
  UINTN           LineNumber;
  BOOLEAN         AtLineStart;
} FBCON_SHARED;

STATIC FBCON_SHARED *CONST  mFb = (FBCON_SHARED *)(UINTN)(
  FixedPcdGet32 (PcdMipiFrameBufferAddress) + FBCON_SHARED_OFFSET);

#define m_Position     (mFb->Position)
#define m_MaxPosition  (mFb->MaxPosition)
#define m_Color        (mFb->Color)
#define m_Initialized  (mFb->Initialized)
""" % M_SHARED


# Журнал в память. Экран — ненадёжный канал: дамп исключения его
# переполняет, а снимать видео и ловить кадры неудобно. Поэтому всё, что
# идёт на экран, дублируется в штатную область журнала UEFI по
# 0x81CE4000 (64 КиБ). Адрес выбран не наугад: эта область числится в
# таблице дампа как md_UEFI_LOG, поэтому её и Sahara пускает читать, и
# XBL сохраняет при падении. DDR переживает уход в режим дампа.
#
# Пишем до заполнения и останавливаемся: начало загрузки важнее хвоста,
# а 32 КиБ хватает на всю загрузку целиком.
CRLOG = """%s
#define CRLOG_ADDR   0x81CE4000ULL
#define CRLOG_MAGIC  SIGNATURE_32 ('C', 'R', 'L', 'G')
#define CRLOG_SIZE   0x10000

typedef struct {
  UINT32  Magic;
  UINT32  Used;
  UINT8   Text[1];
} CRLOG_HEADER;

STATIC
VOID
CrLogWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  CRLOG_HEADER  *Log  = (CRLOG_HEADER *)(UINTN)CRLOG_ADDR;
  UINTN          Room = CRLOG_SIZE - 8;
  UINTN          Index;

  if (Log->Magic != CRLOG_MAGIC) {
    Log->Magic = CRLOG_MAGIC;
    Log->Used  = 0;
  }

  for (Index = 0; Index < NumberOfBytes; Index++) {
    if (Log->Used >= Room) {
      return;
    }

    Log->Text[Log->Used++] = Buffer[Index];
  }
}
""" % M_CRLOG


HELPERS = """%s
STATIC CONST CHAR8 *CONST mFbSkipPrefix[] = {
%s
};

#define mFbLineNumber   (mFb->LineNumber)
#define mFbAtLineStart  (mFb->AtLineStart)

STATIC
BOOLEAN
FbConSkipLine (IN UINT8 *Buffer, IN UINTN NumberOfBytes)
{
  UINTN  Which;
  UINTN  Index;
  UINTN  Skip = 0;

  /* DebugLib нередко начинает запись с перевода строки — пропускаем его,
     иначе сравнение по началу строки не срабатывает. */
  while ((Skip < NumberOfBytes) &&
         ((Buffer[Skip] == '\\n') || (Buffer[Skip] == '\\r')))
  {
    Skip++;
  }

  for (Which = 0; Which < ARRAY_SIZE (mFbSkipPrefix); Which++) {
    CONST CHAR8  *Prefix = mFbSkipPrefix[Which];

    for (Index = 0; Prefix[Index] != 0; Index++) {
      if (((Skip + Index) >= NumberOfBytes) ||
          (Buffer[Skip + Index] != (UINT8)Prefix[Index]))
      {
        break;
      }
    }

    if (Prefix[Index] == 0) {
      return TRUE;
    }
  }

  return FALSE;
}

/* Номер в начале строки: разрыв в нумерации сразу выдаёт затёртое. */
STATIC
VOID
FbConLineTag (VOID)
{
  UINTN  Value = ++mFbLineNumber;
  CHAR8  Tag[4];
  UINTN  Index;

  Tag[0] = (CHAR8)('0' + (Value / 100) %% 10);
  Tag[1] = (CHAR8)('0' + (Value / 10) %% 10);
  Tag[2] = (CHAR8)('0' + Value %% 10);
  Tag[3] = ' ';

  for (Index = 0; Index < sizeof (Tag); Index++) {
    FbConPutCharWithFactor (Tag[Index], FBCON_COMMON_MSG, SCALE_FACTOR);
  }
}
""" % (M_HELP, "\n".join('  "%s",' % p for p in PREFIXES))

WRITE_ANCHOR = ("UINTN\nEFIAPI\n"
                "SerialPortWrite(IN UINT8 *Buffer, IN UINTN NumberOfBytes)\n{\n")

SKIP_GUARD = """  if (FbConSkipLine (Buffer, NumberOfBytes)) {
    return NumberOfBytes;
  }

  CrLogWrite (Buffer, NumberOfBytes);

"""

LOOP_OLD = """  while (Buffer < Final) {
    FbConPutCharWithFactor(*Buffer++, FBCON_COMMON_MSG, SCALE_FACTOR);
  }
"""

LOOP_NEW = """  while (Buffer < Final) {
    UINT8  Ch = *Buffer++;      %s

    if (mFbAtLineStart && (Ch != '\\n')) {
      FbConLineTag ();
    }

    mFbAtLineStart = (BOOLEAN)(Ch == '\\n');
    FbConPutCharWithFactor (Ch, FBCON_COMMON_MSG, SCALE_FACTOR);
  }
""" % M_LOOP

SIG_OLD = """  // Prevent dup initialization
  if (m_Initialized)
    return RETURN_SUCCESS;
"""

SIG_NEW = """  // Общая страница живёт в DDR, при первом заходе там мусор:
  // опознаём её по метке и только тогда доверяем остальным полям.
  if (mFb->Magic != FBCON_SHARED_MAGIC) {
    mFb->Magic       = FBCON_SHARED_MAGIC;
    mFb->Initialized = FALSE;
    mFb->LineNumber  = 0;
    mFb->AtLineStart = TRUE;
  }

  // Prevent dup initialization
  if (m_Initialized)
    return RETURN_SUCCESS;
"""

INIT_OLD = """  // Reset color.
  m_Color.Foreground = FB_BGRA8888_WHITE;
  m_Color.Background = FB_BGRA8888_BLACK;
}
"""

INIT_NEW = """  // Reset color.
  m_Color.Foreground = FB_BGRA8888_WHITE;
  m_Color.Background = FB_BGRA8888_BLACK;

  %s
  ResetFb();
}
""" % M_INIT

WRAP_OLD = """    FbConFlush();
    m_Position.y = 0;
"""

WRAP_NEW = """    FbConFlush();
    %s
    ResetFb();
    m_Position.y = 0;
""" % M_WRAP


def apply(src, mark, old, new, name, done):
    if mark in src:
        done.append(f"{name}: уже есть")
        return src
    if old not in src:
        done.append(f"{name}: НЕ НАЙДЕНО место")
        return src
    done.append(name)
    return src.replace(old, new, 1)


def main():
    path = Path(sys.argv[1])
    src = path.read_text()
    done = []

    src = apply(src, M_SHARED, SHARED_OLD, SHARED_NEW, "общее состояние консоли", done)
    src = apply(src, "FBCON_SHARED_MAGIC;", SIG_OLD, SIG_NEW, "опознание общей страницы", done)
    src = apply(src, M_INIT, INIT_OLD, INIT_NEW, "чистка при запуске", done)
    src = apply(src, M_WRAP, WRAP_OLD, WRAP_NEW, "чистка при завороте", done)

    # Вспомогательные функции объявляются перед SerialPortWrite целиком,
    # вместе с типом и EFIAPI: зацепившись только за имя, блок попадает
    # между EFIAPI и именем и ломает разбор.
    if M_HELP in src:
        done.append("отсев и нумерация: уже есть")
    elif WRITE_ANCHOR not in src:
        done.append("отсев и нумерация: НЕ НАЙДЕНА SerialPortWrite")
    else:
        head, _, rest = src.partition(WRITE_ANCHOR)
        src = head + CRLOG + "\n" + HELPERS + "\n" + WRITE_ANCHOR + SKIP_GUARD + rest
        done.append("отсев: " + ", ".join(PREFIXES))

    # Цикл вывода есть и в SerialPortWriteCritical — правим только первый,
    # то есть в SerialPortWrite.
    if M_LOOP in src:
        done.append("нумерация: уже есть")
    elif LOOP_OLD not in src:
        done.append("нумерация: НЕ НАЙДЕН цикл вывода")
    else:
        src = src.replace(LOOP_OLD, LOOP_NEW, 1)
        done.append("нумерация строк")

    path.write_text(src)
    for line in done:
        print("  " + line)


if __name__ == "__main__":
    main()
