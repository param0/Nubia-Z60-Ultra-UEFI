//
// Глобальные имена, на которые ссылается ASL Qualcomm.
// Набор и значения - как в рабочем порту sm8250 (Lenovo tb-9707f).
//
Name (SOID, 0xffffffff)         // Chip Id
Name (STOR, 0x1)                // Откуда грузимся: 0 = nvme, 1 = ufs
Name (SIDS, "865000000000000")  // Chip ID строкой
Name (SIDV, 0xffffffff)         // Версия чипа (major<<16)|minor
Name (SVMJ, 0xffff)             // major
Name (SVMI, 0xffff)             // minor
Name (SDFE, 0xffff)             // Chip Family enum
Name (SFES, "865000000000000")  // Chip Family строкой
Name (SIDM, 0xfffffffff)        // Биты поддержки модема
Name (SUFS, 0x0)                // Второй UFS (1 = есть)
Name (PUS3, 0x1)                // Первый UFS - 3.0 и новее
Name (SUS3, 0x0)
Name (SIDT, 0xffffffff)         // Chip Tier
Name (SJTG, 0xffffffff)         // JTAG ID
Name (SOSN, 0xaaaaaaaabbbbbbbb) // Серийный номер чипа
Name (PLST, 0xffffffff)         // Подтип платформы
Name (EMUL, 0x0)                // Тип эмуляции: 0 = железо
Name (PSUB, "cerro")            // _SUB для устройств
Name (SKUV, 0x1)
