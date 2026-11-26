/** @file
  Когерентность кеша для UFS в дереве устройства от XBL.

  Перенесено из Mu-Silicium (QcomPkg/Drivers/IortDtDxe) — порт SM8650 для
  OnePlus 13R. Смысл такой.

  XBL оставляет в памяти своё дерево устройства; область в нашей карте
  называется "XBL DT". Блобы Qualcomm читают оттуда настройки, в том числе
  узел IORT для UFS. Свойство CacheCoherency в нём по умолчанию не
  выставлено, и тогда обмен с контроллером идёт некогерентно: драйвер
  ждёт завершения операции, которого в его представлении памяти не
  наступает, и виснет молча, без исключения.

  Драйвер ищет дерево перебором по области (заголовок опознаётся по
  магическому числу), находит узел и выставляет свойство. Ставится до
  блобов, чтобы к их запуску дерево было уже поправлено.
**/

#include <PiDxe.h>

#include <Library/DebugLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/HobLib.h>
#include <Protocol/EFIClock.h>

#include <libfdt.h>

#define UFS_IORT_NODE  "/soc/iort/NAMEDNODE_UFS_95MEM"

/* Имена, под которыми область с деревом встречается в картах памяти. */
STATIC CONST CHAR8 *CONST  mDtRegionNames[] = {
  "XBL DT",
  "DT BLOB",
  "XBL_DT"
};

STATIC
EFI_STATUS
EnableUfsCacheCoherency (
  IN VOID  *Dt
  )
{
  INT32   Node;
  INT32   Result;
  UINT32  Enabled = cpu_to_fdt32 (1);

  Node = fdt_path_offset (Dt, UFS_IORT_NODE);
  if (Node < 0) {
    DEBUG ((DEBUG_ERROR, "IortDt: узел UFS не найден: %a\n", fdt_strerror (Node)));
    return EFI_NOT_FOUND;
  }

  Result = fdt_setprop (Dt, Node, "CacheCoherency", &Enabled, sizeof (Enabled));
  if (Result < 0) {
    DEBUG ((DEBUG_ERROR, "IortDt: не удалось выставить свойство: %a\n",
            fdt_strerror (Result)));
    return EFI_DEVICE_ERROR;
  }

  DEBUG ((DEBUG_INIT | DEBUG_LOAD, "IortDt: когерентность кеша UFS включена\n"));

  return EFI_SUCCESS;
}



#if 0
/* cerro: обследование подсистемы UFS перед загрузкой блоба.

   Зачем. Загрузка встаёт внутри UFSDxe: последним он делает задержку на
   1 мс при отправке UIC-команды, после чего не обращается к ядру вовсе и
   перестаёт пускать прерывания, хотя уровень TPL не поднимал. В таком
   сочетании возможны лишь два состояния: либо прерывания замаскированы
   самим блобом (в нём есть и msr daifset, #0xf вокруг замены записи
   таблицы страниц, и пара daifclr/daifset, #3), либо процессор стоит
   внутри обращения к шине, которое не завершается.

   Второе проверяется здесь. Печать идёт ПЕРЕД каждым обращением, поэтому
   если шина встанет, последняя строка журнала назовёт точный блок и
   регистр. Блоков у UFS несколько, и у каждого свой такт:

     0x01D80000  ufs_phy_mem   PHY
     0x01D84000  ufs_mem       сам контроллер (UFSHCI)
     0x01D88000  ufs_ice       шифрование, такт gcc_ufs_phy_ice_core_clk
     0x01DA4000  mcq_vs        очереди команд

   Читаем только. Ничего не пишем: HCE уже равен единице, контроллер
   включён стоковой прошивкой, и сбрасывать его своими руками значит
   менять те условия, которые мы пытаемся измерить.

   Смещения UFSHCI выверены по самому блобу: его функция сбора ошибок
   читает подряд 0x20, 0x38, 0x3C, 0x40, 0x44, 0x48 — то есть IS и
   четвёрку UECPA/UECDL/UECN/UECT/UECDME. Отсюда HCS = 0x30, HCE = 0x34.
   В первой версии пробы я сдвинул их на одну позицию и принял UECPA за
   HCE, из-за чего решил, будто контроллер выключен. */

#define UFS_PHY_BASE  0x01D80000ULL
#define UFS_HCI_BASE  0x01D84000ULL
#define UFS_ICE_BASE  0x01D88000ULL
#define UFS_MCQ_BASE  0x01DA4000ULL

#define UFS_CAP       0x00
#define UFS_VER       0x08
#define UFS_HCPID     0x10
#define UFS_HCMID     0x14
#define UFS_AHIT      0x18
#define UFS_IS        0x20
#define UFS_IE        0x24
#define UFS_HCS       0x30
#define UFS_HCE       0x34
#define UFS_UECPA     0x38
#define UFS_UECDL     0x3C
#define UFS_UECN      0x40
#define UFS_UECT      0x44
#define UFS_UECDME    0x48
#define UFS_UTRIACR   0x4C
#define UFS_UTRLDBR   0x58
#define UFS_UTRLRSR   0x60
#define UFS_UTRLCNR   0x64
#define UFS_UTMRLDBR  0x78
#define UFS_UTMRLRSR  0x80
#define UFS_UICCMD    0x90
#define UFS_UCMDARG1  0x94
#define UFS_UCMDARG2  0x98
#define UFS_UCMDARG3  0x9C

typedef struct {
  UINT32         Offset;
  CONST CHAR8    *Name;
} UFS_REG;

STATIC CONST UFS_REG  mHciRegs[] = {
  { UFS_CAP,      "CAP"      },
  { UFS_VER,      "VER"      },
  { UFS_HCPID,    "HCPID"    },
  { UFS_HCMID,    "HCMID"    },
  { UFS_AHIT,     "AHIT"     },
  { UFS_IS,       "IS"       },
  { UFS_IE,       "IE"       },
  { UFS_HCS,      "HCS"      },
  { UFS_HCE,      "HCE"      },
  { UFS_UECPA,    "UECPA"    },
  { UFS_UECDL,    "UECDL"    },
  { UFS_UECN,     "UECN"     },
  { UFS_UECT,     "UECT"     },
  { UFS_UECDME,   "UECDME"   },
  { UFS_UTRIACR,  "UTRIACR"  },
  { UFS_UTRLDBR,  "UTRLDBR"  },
  { UFS_UTRLRSR,  "UTRLRSR"  },
  { UFS_UTRLCNR,  "UTRLCNR"  },
  { UFS_UTMRLDBR, "UTMRLDBR" },
  { UFS_UTMRLRSR, "UTMRLRSR" },
  { UFS_UICCMD,   "UICCMD"   },
  { UFS_UCMDARG1, "UCMDARG1" },
  { UFS_UCMDARG2, "UCMDARG2" },
  { UFS_UCMDARG3, "UCMDARG3" },
};

STATIC
VOID
DumpBlock (
  IN CONST CHAR8    *Block,
  IN UINT64         Base,
  IN CONST UFS_REG  *Regs,
  IN UINTN          Count
  )
{
  UINTN  Index;

  for (Index = 0; Index < Count; Index++) {
    UINT32  Value;

    /* Сначала объявляем, что собираемся прочитать: если обращение
       подвесит шину, эта строка останется последней в журнале. */
    DEBUG ((DEBUG_ERROR, "ufs: читаю %a.%a (0x%x)\n",
            Block, Regs[Index].Name, Regs[Index].Offset));

    Value = MmioRead32 ((UINTN)(Base + Regs[Index].Offset));

    DEBUG ((DEBUG_ERROR, "ufs: %a.%a = 0x%08x\n",
            Block, Regs[Index].Name, Value));
  }
}

STATIC
VOID
ShowHcs (
  IN CONST CHAR8  *When
  )
{
  UINT32  Hcs = MmioRead32 ((UINTN)(UFS_HCI_BASE + UFS_HCS));
  UINT32  Hce = MmioRead32 ((UINTN)(UFS_HCI_BASE + UFS_HCE));

  DEBUG ((DEBUG_ERROR,
          "ufs: %a: HCE %d, DP %d, UTRLRDY %d, UTMRLRDY %d, UCRDY %d "
          "(HCS 0x%08x)\n",
          When,
          (Hce & BIT0) != 0,
          (Hcs & BIT0) != 0,
          (Hcs & BIT1) != 0,
          (Hcs & BIT2) != 0,
          (Hcs & BIT3) != 0,
          Hcs));
}

/* Имена тактов взяты строками из самого UFSDxe — он просит ровно эти
   девять. Включаем их до блоба: если какой-то недоступен, обращение к
   своему блоку повесит шину, и зависание будет именно таким, как у нас. */
STATIC CONST CHAR8 *CONST mUfsClocks[] = {
  "gcc_ufs_phy_ahb_clk",
  "gcc_ufs_phy_axi_clk",
  "gcc_aggre_ufs_phy_axi_clk",
  "gcc_ufs_phy_unipro_core_clk",
  "gcc_ufs_phy_ice_core_clk",
  "gcc_ufs_phy_phy_aux_clk",
  "gcc_ufs_phy_tx_symbol_0_clk",
  "gcc_ufs_phy_rx_symbol_0_clk",
  "gcc_ufs_phy_rx_symbol_1_clk",
};

STATIC
VOID
EnableUfsClocks (
  VOID
  )
{
  EFI_CLOCK_PROTOCOL  *Clock = NULL;
  EFI_STATUS           Status;
  UINTN                Index;

  Status = gBS->LocateProtocol (&gEfiClockProtocolGuid, NULL, (VOID **)&Clock);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "ufsclk: протокол тактирования не найден: %r\n",
            Status));
    return;
  }

  /* Повторяем последовательность блоба в точности. Он берёт имена из
     своей таблицы (RVA 0x1FA80, шаг 40 байт — те же девять) и на каждое
     зовёт GetClockID (+8), затем IsClockEnabled (+32) и только потом
     EnableClock (+16). Опрос состояния наш прибор раньше пропускал, а
     зависание ровно в этом месте: цикл по таблице идёт сразу после
     обращения к протоколу тактирования, которым и обрывается журнал.

     Крошка печатается перед каждым вызовом, поэтому если встанет — будет
     видно и такт, и какой именно вызов. */
  for (Index = 0; Index < ARRAY_SIZE (mUfsClocks); Index++) {
    UINTN    ClockId = 0;
    BOOLEAN  Enabled = FALSE;

    DEBUG ((DEBUG_ERROR, "ufsclk: %a — спрашиваю идентификатор\n",
            mUfsClocks[Index]));
    Status = Clock->GetClockID (Clock, mUfsClocks[Index], &ClockId);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "ufsclk: %a — нет идентификатора: %r\n",
              mUfsClocks[Index], Status));
      continue;
    }

    DEBUG ((DEBUG_ERROR, "ufsclk: %a (id %d) — спрашиваю состояние\n",
            mUfsClocks[Index], ClockId));
    Status = Clock->IsClockEnabled (Clock, ClockId, &Enabled);
    DEBUG ((DEBUG_ERROR, "ufsclk: %a — состояние %a, %r\n",
            mUfsClocks[Index], Enabled ? "включён" : "выключен", Status));

    DEBUG ((DEBUG_ERROR, "ufsclk: %a — включаю\n", mUfsClocks[Index]));
    Status = Clock->EnableClock (Clock, ClockId);
    DEBUG ((DEBUG_ERROR, "ufsclk: %a — включён: %r\n",
            mUfsClocks[Index], Status));
  }
}

/* cerro: регистры GCC, к которым UFSDxe обращается по абсолютному адресу.

   Собраны из дизассемблера: других прямых обращений к железу у него нет
   (остальные найденные константы оказались данными, а не адресами). По
   0x177074 он ставит бит 14 — FORCE_MEM_PERIPH_ON, штатный приём; по
   0x177018 и 0x1770E4 правит бит 1.

   Зачем повторять его запись у себя. Отложенная запись в блок, который
   не отвечает, сама по себе «проходит», а встаёт следующий барьер — и
   если это случается внутри замаскированного участка блоба, картина
   будет ровно наша: ни прерываний, ни строк. Здесь то же действие
   обставлено печатью с обеих сторон, поэтому место остановки назовётся
   точно. */
#define GCC_UFS_PHY_AXI       0x00177018
#define GCC_UFS_PHY_FORCE_MEM 0x00177074
#define GCC_UFS_PHY_EXTRA     0x001770E4

STATIC
VOID
PokeGcc (
  VOID
  )
{
  UINT32  Value;

  DEBUG ((DEBUG_ERROR, "gcc: читаю 0x%x\n", GCC_UFS_PHY_AXI));
  DEBUG ((DEBUG_ERROR, "gcc: 0x%x = 0x%08x\n", GCC_UFS_PHY_AXI,
          MmioRead32 (GCC_UFS_PHY_AXI)));

  DEBUG ((DEBUG_ERROR, "gcc: читаю 0x%x\n", GCC_UFS_PHY_EXTRA));
  DEBUG ((DEBUG_ERROR, "gcc: 0x%x = 0x%08x\n", GCC_UFS_PHY_EXTRA,
          MmioRead32 (GCC_UFS_PHY_EXTRA)));

  DEBUG ((DEBUG_ERROR, "gcc: читаю 0x%x\n", GCC_UFS_PHY_FORCE_MEM));
  Value = MmioRead32 (GCC_UFS_PHY_FORCE_MEM);
  DEBUG ((DEBUG_ERROR, "gcc: 0x%x = 0x%08x\n", GCC_UFS_PHY_FORCE_MEM, Value));

  /* Дальше — то же, что делает блоб, по шагам и с крошками. */
  DEBUG ((DEBUG_ERROR, "gcc: пишу 0x%08x\n", Value | BIT14));
  MmioWrite32 (GCC_UFS_PHY_FORCE_MEM, Value | BIT14);

  DEBUG ((DEBUG_ERROR, "gcc: запись отдана, ставлю барьер\n"));
  ArmDataSynchronizationBarrier ();

  DEBUG ((DEBUG_ERROR, "gcc: барьер прошёл, читаю обратно\n"));
  DEBUG ((DEBUG_ERROR, "gcc: 0x%x = 0x%08x\n", GCC_UFS_PHY_FORCE_MEM,
          MmioRead32 (GCC_UFS_PHY_FORCE_MEM)));
}

STATIC
VOID
InspectUfs (
  VOID
  )
{
  STATIC CONST UFS_REG  Probe[] = {
    { 0x00, "reg00" },
    { 0x04, "reg04" },
    { 0x08, "reg08" },
  };

  DEBUG ((DEBUG_ERROR, "ufs: обследование начато\n"));

  /* Контроллер: такты AHB у него заведомо есть, иначе не читался бы и
     первый регистр. */
  DumpBlock ("hci", UFS_HCI_BASE, mHciRegs, ARRAY_SIZE (mHciRegs));
  ShowHcs ("до включения тактов");

  EnableUfsClocks ();
  ShowHcs ("после включения тактов");

  /* А вот эти три блока до сих пор никто не проверял, и у каждого свой
     такт. Обращение к блоку без такта не возвращается вовсе. */
  DumpBlock ("phy", UFS_PHY_BASE, Probe, ARRAY_SIZE (Probe));
  DumpBlock ("ice", UFS_ICE_BASE, Probe, ARRAY_SIZE (Probe));
  DumpBlock ("mcq", UFS_MCQ_BASE, Probe, ARRAY_SIZE (Probe));

  PokeGcc ();

  /* cerro: отправить настоящую команду UFS своими руками.

     Зачем. Блоб умирает на записи звонка очереди, при здоровом
     контроллере и исправном дескрипторе. Застревает чтение описания
     команды: поток UFS (0x60 по дереву телефона) идёт через SMMU в
     контекст, настроенный TrustZone, и переписать правило снаружи
     нельзя — проверено, записи отбрасываются.

     Остаётся выяснить, какая память контроллеру всё-таки доступна.
     Берём ту, которой пользовался стоковый загрузчик: его список лежал
     по адресу из UTRLBA, прочитанному до всех наших правок. Собираем там
     правильный дескриптор с самой безобидной командой — NOP OUT, без
     передачи данных, — и звоним.

     Прошлый опыт был с изъяном: я обнулил страницу, а в обнулённом
     дескрипторе указатель на описание нулевой, и контроллер шёл читать с
     адреса 0. Здесь дескриптор настоящий.

     Исход: прошло — отображена именно эта область, и лечить надо то,
     откуда блоб берёт буферы; встало на записи звонка — отображения нет
     вовсе, и путь только через TrustZone. */
  {
    /* Перебираем адреса по возрастанию риска: первый заведомо годен (им
       пользовался стоковый загрузчик), последний — страница из кучи DXE,
       то есть ровно то, что берёт блоб. Первый же негодный адрес повесит
       шину, и журнал покажет, где граница отображённой области. */
    UINT64  Tries[9];
    UINTN   Which;
    UINT64  Stock = MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x50)) |
                    ((UINT64)MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x54)) << 32);
    EFI_PHYSICAL_ADDRESS  Heap = 0;

    /* Теперь проверяем не адреса, а ВРЕМЯ: один и тот же годный адрес
       подряд, с паузами. Подозрение в том, что линк засыпает сам — после
       PmicDxe команда ещё проходит, а на входе в UFSDxe уже нет, хотя
       между ними только программные драйверы edk2, которые железа не
       касаются. Если вторая или третья проба встанет, причина во времени
       простоя, а не в чьих-то действиях. */
    /* Восемь команд подряд: проба делала пять и проходила, а опыт в
       обработчике — шестой по счёту — встаёт. Если дело в числе команд,
       а не в обстановке, то споткнётся шестая. Перед каждой показываем
       признак завершения UTRLCNR: его полагается сбрасывать, а мы не
       сбрасывали ни разу. */
    /* Одна проба: девять подряд уже проверены, все проходят по
       микросекунде с кодом ноль. Больше не нужно, оставляю как показание
       того, что контроллер и устройство исправны. */
    Tries[0] = Stock;
    for (Which = 1; Which < ARRAY_SIZE (Tries); Which++) {
      Tries[Which] = 0;
    }

    if (!EFI_ERROR (gBS->AllocatePages (AllocateAnyPages, EfiBootServicesData,
                                        1, &Heap)))
    {
      Tries[4] = Heap;
    }

    DEBUG ((DEBUG_ERROR, "nop: список стокового загрузчика 0x%lx, "
            "страница из кучи 0x%lx\n", Stock, Heap));

    for (Which = 0; Which < ARRAY_SIZE (Tries); Which++) {
    UINT64  List = Tries[Which];
    UINT32  *Utrd;
    UINT8   *Ucd;
    UINTN    Waited;

    /* С третьей пробы запрещаем прерывания: в обработчике исключений они
       замаскированы входом, и там тот же опыт встаёт — то на записи
       звонка, то на чтении после неё. Если здесь повторится, причина в
       обстановке, а не в состоянии контроллера. */
    DEBUG ((DEBUG_ERROR, "nop: перед пробой UTRLCNR 0x%08x, IS 0x%08x\n",
            MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x64)),
            MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x20))));

    DEBUG ((DEBUG_ERROR, "nop: --- проба %d, список 0x%lx\n",
            (UINT32)Which, List));

    if (List == 0) {
      DEBUG ((DEBUG_ERROR, "nop: адреса нет, пропускаю\n"));
    } else {
      Utrd = (UINT32 *)(UINTN)List;
      Ucd  = (UINT8 *)(UINTN)(List + 0x400);

      SetMem (Utrd, 0x800, 0);

      /* Описание команды: NOP OUT, тридцать два байта. Поля ровно те же,
         что ставит блоб: тип 2, без данных, шифрование выключено. */
      Ucd[0] = 0x00;            /* тип обмена: NOP OUT */
      Ucd[1] = 0x00;            /* признаки */
      Ucd[2] = 0x00;            /* логическое устройство */
      Ucd[3] = 0x01;            /* метка задачи */

      Utrd[0] = 0x20000000;     /* DW0: тип 2, без прерывания и шифрования */
      Utrd[2] = 0x0000000F;     /* DW2: код завершения «не выполнено» */
      Utrd[4] = (UINT32)(List + 0x400);  /* DW4: указатель на описание */
      Utrd[5] = 0;
      Utrd[6] = 0x00080008;     /* DW6: ответ, смещение 8 и длина 8 слов */
      Utrd[7] = 0x00100000;     /* DW7: таблица областей — смещение 16, 0 записей */

      WriteBackDataCacheRange (Utrd, 0x800);
      ArmDataSynchronizationBarrier ();

      DEBUG ((DEBUG_ERROR, "nop: IS 0x%08x, UTRLRSR 0x%08x, UTRLDBR 0x%08x\n",
              MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x20)),
              MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x60)),
              MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x58))));

      MmioWrite32 ((UINTN)(UFS_HCI_BASE + 0x50), (UINT32)List);
      MmioWrite32 ((UINTN)(UFS_HCI_BASE + 0x54), (UINT32)(List >> 32));
      MmioWrite32 ((UINTN)(UFS_HCI_BASE + 0x20), 0x00071805);
      MmioWrite32 ((UINTN)(UFS_HCI_BASE + 0x60), 1);

      DEBUG ((DEBUG_ERROR, "nop: звоню\n"));
      MmioWrite32 ((UINTN)(UFS_HCI_BASE + 0x58), 1);
      DEBUG ((DEBUG_ERROR, "nop: звонок отдан, ставлю барьер\n"));
      ArmDataSynchronizationBarrier ();
      DEBUG ((DEBUG_ERROR, "nop: барьер прошёл, жду завершения\n"));

      for (Waited = 0; Waited < 200000; Waited++) {
        if ((MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x58)) & 1) == 0) {
          break;
        }

        MicroSecondDelay (1);
      }

      InvalidateDataCacheRange (Utrd, 0x800);

      DEBUG ((DEBUG_ERROR,
              "nop: ждал %d мкс, UTRLDBR 0x%08x, IS 0x%08x, код завершения "
              "0x%02x\n", (UINT32)Waited,
              MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x58)),
              MmioRead32 ((UINTN)(UFS_HCI_BASE + 0x20)),
              Utrd[2] & 0xFF));
      DEBUG ((DEBUG_ERROR, "nop: ответ %02x %02x %02x %02x\n",
              Ucd[0x20], Ucd[0x21], Ucd[0x22], Ucd[0x23]));
    }
    }

    /* Список возвращаем стоковый, чтобы не мешать блобу. */
    MmioWrite32 ((UINTN)(UFS_HCI_BASE + 0x50), (UINT32)Stock);
    MmioWrite32 ((UINTN)(UFS_HCI_BASE + 0x54), (UINT32)(Stock >> 32));
    DEBUG ((DEBUG_ERROR, "nop: перебор закончен\n"));
  }

  /* cerro: как SMMU маршрутизирует потоки.

     Контроллер, получив звонок, идёт читать дескриптор, и эта транзакция
     застревает: барьер за записью звонка не возвращается. В sCR0 поднят
     USFCFG — неопознанные потоки дают отказ, а настройка принадлежит
     TrustZone (запись CLIENTPD отбрасывается молча).

     Значит надо знать, есть ли вообще запись для потока UFS. Смотрим
     таблицу соответствия (SMR) и правила (S2CR): печатаем только занятые
     записи, иначе вывод затопит шестьдесят четыре пустых. Заодно IDR —
     сколько потоков и контекстов у этого блока. */
  {
    UINTN   Index;
    UINT32  Busy = 0;

    DEBUG ((DEBUG_ERROR, "smmu: IDR0 0x%08x, IDR1 0x%08x, IDR2 0x%08x\n",
            MmioRead32 (0x15000020), MmioRead32 (0x15000024),
            MmioRead32 (0x15000028)));

    for (Index = 0; Index < 64; Index++) {
      UINT32  Smr  = MmioRead32 (0x15000800 + Index * 4);
      UINT32  S2cr = MmioRead32 (0x15000C00 + Index * 4);

      if ((Smr == 0) && (S2cr == 0)) {
        continue;
      }

      Busy++;
      DEBUG ((DEBUG_ERROR, "smmu: поток %02d: SMR 0x%08x, S2CR 0x%08x\n",
              (UINT32)Index, Smr, S2cr));
    }

    DEBUG ((DEBUG_ERROR, "smmu: занятых записей %d из 64\n", Busy));

    /* Поток UFS — 0x60 (iommus = <0x4f 0x60 0x00> в дереве телефона), и
       это запись 0: тип «трансляция», контекст 0. Таблицы страниц для
       него настроила не наша сторона, наши буферы там не размечены —
       отсюда и застрявшее чтение дескриптора.

       Пробуем перевести поток в обход. sCR0 лежит в защищённом окне и
       запись туда отбрасывается, но правила потоков могут быть отданы
       незащищённой стороне: TrustZone сама решает, сколько записей
       отдать. Проверяем записью с чтением обратно — это единственный
       надёжный способ узнать. */
    {
      UINT32  Before = MmioRead32 (0x15000C00);

      DEBUG ((DEBUG_ERROR, "smmu: nsCR0 0x%08x, S2CR[0] 0x%08x\n",
              MmioRead32 (0x15000400), Before));

      DEBUG ((DEBUG_ERROR, "smmu: ставлю потоку 0x60 обход\n"));
      MmioWrite32 (0x15000C00, 0x00010000);
      ArmDataSynchronizationBarrier ();

      DEBUG ((DEBUG_ERROR, "smmu: S2CR[0] стал 0x%08x%a\n",
              MmioRead32 (0x15000C00),
              MmioRead32 (0x15000C00) == 0x00010000
                ? " — запись принята" : " — запись отброшена"));

      /* Контекст 0: включена ли трансляция, где таблицы, есть ли отказ.
         Банк контекста лежит за глобальным окном: 128 страниц по 4 КиБ. */
      DEBUG ((DEBUG_ERROR,
              "smmu: CB0 SCTLR 0x%08x, TCR 0x%08x, FSR 0x%08x, FAR 0x%lx\n",
              MmioRead32 (0x15080000), MmioRead32 (0x15080030),
              MmioRead32 (0x15080058), MmioRead64 (0x15080060)));
      DEBUG ((DEBUG_ERROR, "smmu: CB0 TTBR0 0x%lx\n",
              MmioRead64 (0x15080020)));
    }
  }

  /* cerro: звонок очереди — то самое место, где всё встаёт.

     Ловушками выяснено точно: блоб умирает на `str w8, [x9, #0x4058]`
     по 0x107EC — записи в UTRLDBR. Барьер перед ней проходит (ловушка на
     0x107E0 срабатывает), а инструкция после (0x107F0) не достигается.
     Область размечена как устройство, подтверждения записи ждут, поэтому
     процессор стоит на ней навсегда.

     Здесь смотрим состояние списка запросов и пробуем записать звонок
     сами. Печать перед каждым шагом: если встанет на записи, последняя
     строка это и скажет. Пишем ноль — он ничего не звонит, но проверяет,
     принимает ли регистр запись вообще. */
  {
    STATIC CONST UFS_REG  List[] = {
      { 0x50, "UTRLBA"   },
      { 0x54, "UTRLBAU"  },
      { 0x58, "UTRLDBR"  },
      { 0x5C, "UTRLCLR"  },
      { 0x60, "UTRLRSR"  },
      { 0x64, "UTRLCNR"  },
    };

    DumpBlock ("list", UFS_HCI_BASE, List, ARRAY_SIZE (List));

    /* Опыт со звонком убран: он намеренно вешал загрузку, и своё дело
       сделал. Что он показал: запись звонка проходит, а барьер сразу за
       ней не возвращается — и так же себя ведёт блоб. Воспроизводится и
       со своей обнулённой страницей, и с адресом списка стоковой
       прошивки, то есть от памяти не зависит. Настройка SMMU при этом
       принадлежит TrustZone: запись CLIENTPD в sCR0 (0x002E0406, бит
       USFCFG поднят) молча отбрасывается. */
  }

  /* Блоки, которых проба не касалась, и каждый — кандидат в застревание.
     Сторожевой таймер даёт нам 38 секунд, журнал за это время в DDR уже
     лежит, поэтому если обращение не вернётся, последняя строка назовёт
     блок точно.

       0x01D90000  ufs_ice_hwkm  управление ключами, обычно за TrustZone
       0x01DA0000  mcq           очереди команд
       0x01DA5000  mcq_sqd       дескрипторы очередей
       0x15000000  SMMU          его программирует HALIOMMU под домен UFS */
  /* Сначала ровно то, что делает блоб при настройке ICE (функция по
     0x13A20): читает версию по 0x01D88008, затем правит 0x01D89000 и
     опрашивает 0x01D88070. Версию мы уже читали, она отвечает, а эти два
     адреса — нет. Повторяем по шагам с печатью. */
  DEBUG ((DEBUG_ERROR, "ice: читаю 0x01D89000\n"));
  {
    UINT32  Value = MmioRead32 (0x01D89000);

    DEBUG ((DEBUG_ERROR, "ice: 0x01D89000 = 0x%08x\n", Value));
    DEBUG ((DEBUG_ERROR, "ice: пишу 0x%08x\n", Value | 0x0D807100));
    MmioWrite32 (0x01D89000, Value | 0x0D807100);
    DEBUG ((DEBUG_ERROR, "ice: запись отдана, ставлю барьер\n"));
    ArmDataSynchronizationBarrier ();
    DEBUG ((DEBUG_ERROR, "ice: барьер прошёл\n"));
  }

  DEBUG ((DEBUG_ERROR, "ice: читаю 0x01D88070\n"));
  DEBUG ((DEBUG_ERROR, "ice: 0x01D88070 = 0x%08x\n",
          MmioRead32 (0x01D88070)));

  DumpBlock ("mcq0", 0x01DA0000ULL, Probe, ARRAY_SIZE (Probe));
  DumpBlock ("sqd",  0x01DA5000ULL, Probe, ARRAY_SIZE (Probe));
  DumpBlock ("smmu", 0x15000000ULL, Probe, ARRAY_SIZE (Probe));

  /* Пробу hwkm убрал: блок вешает процессор навсегда, это уже измерено.
     Теперь он не отображён в карте памяти, и обращение туда даст отказ
     трансляции — пусть на него наткнётся блоб, если ему туда надо. */

  DEBUG ((DEBUG_ERROR, "ufs: обследование закончено, все блоки отвечают\n"));
}
#endif

STATIC GUID  mQcomSchedulerHobGuid = {
  0x8EC2BD8D, 0x56D7, 0x49EF, { 0x87, 0x96, 0x63, 0x17, 0x78, 0xF8, 0xEB, 0xF8 }
};

STATIC
VOID
EFIAPI
DummyXblLock (
  IN VOID  *Lock
  )
{
}

STATIC
VOID
PatchXblSchedulerLocks (
  VOID
  )
{
  EFI_HOB_GUID_TYPE  *Hob;
  UINT64             *Sched;
  UINT64             *LockOps;

  Hob = GetFirstGuidHob (&mQcomSchedulerHobGuid);
  if (Hob == NULL) {
    return;
  }

  Sched = (UINT64 *)(UINTN)(*(UINT64 *)GET_GUID_HOB_DATA (Hob));
  if (Sched == NULL) {
    return;
  }

  LockOps = (UINT64 *)(UINTN)Sched[11]; /* offset 88 */
  if (LockOps == NULL) {
    return;
  }

  DEBUG ((DEBUG_INIT | DEBUG_LOAD,
          "IortDt: XBL LockOps @ 0x%p (Acq=0x%lx Rel=0x%lx) -> DummyXblLock\n",
          LockOps, LockOps[3], LockOps[4]));
  LockOps[3] = (UINT64)(UINTN)DummyXblLock; /* offset 24: AcquireLock */
  LockOps[4] = (UINT64)(UINTN)DummyXblLock; /* offset 32: ReleaseLock */
}

EFI_STATUS
EFIAPI
IortDtDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  ARM_MEMORY_REGION_DESCRIPTOR_EX  Region;
  EFI_PHYSICAL_ADDRESS             Current;
  UINTN                            Index;
  BOOLEAN                          Found = FALSE;

  /* InspectUfs () disabled: its S2CR[0] bypass write turned UFS stream 0x60 into FAULT. */
  PatchXblSchedulerLocks ();

  for (Index = 0; Index < ARRAY_SIZE (mDtRegionNames); Index++) {
    if (!EFI_ERROR (LocateMemoryMapAreaByName ((CHAR8 *)mDtRegionNames[Index], &Region)) &&
        (Region.Address != 0) && (Region.Length != 0))
    {
      Found = TRUE;
      break;
    }
  }

  if (!Found) {
    DEBUG ((DEBUG_ERROR, "IortDt: нет области с деревом устройства\n"));
    return EFI_NOT_FOUND;
  }

  for (Current = Region.Address;
       Current < Region.Address + Region.Length;
       Current += 4)
  {
    VOID  *Dt = (VOID *)(UINTN)Current;

    if (fdt_check_header (Dt) < 0) {
      continue;
    }

    DEBUG ((DEBUG_INIT | DEBUG_LOAD, "IortDt: дерево по 0x%lx\n", Current));

    return EnableUfsCacheCoherency (Dt);
  }

  DEBUG ((DEBUG_ERROR, "IortDt: дерево в области не найдено\n"));

  return EFI_NOT_FOUND;
}
