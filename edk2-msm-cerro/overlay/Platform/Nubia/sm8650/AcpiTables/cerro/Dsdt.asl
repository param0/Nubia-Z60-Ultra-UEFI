//
// DSDT для Nubia Z60 Ultra (cerro), SM8650.
//
// Минимальный набор для первой загрузки Windows on ARM: глобальные имена,
// процессоры и контроллер UFS. Всё остальное (PMIC, SPMI, TLMM, USB, экран,
// звук) добавляется только после того, как система хоть раз дойдёт до
// установщика: каждый лишний узел - лишняя причина упасть на ACPI.
//
// Третий параметр DefinitionBlock должен быть >= 2, иначе нет 64-битных чисел.
//
DefinitionBlock ("DSDT.AML", "DSDT", 0x02, "QCOMM ", "SM8650  ", 3)
{
    Scope (\_SB_)
    {
        Include ("dsdt_common.asl")

        //
        // Процессоры (Silicon/Qualcomm/sm8650/AcpiTables)
        //
        Include ("cpus.asl")

        //
        // Накопитель
        //
        Include ("ufs.asl")

        //
        // USB OTG (Host Mode xHCI)
        //
        Include ("usb.asl")

        //
        // Тачскрин Goodix GT9916S и аппаратные кнопки (Power / Vol+ / Vol-)
        //
        Include ("cerro_hid.asl")

        //
        // PCIe0 Root Complex (WCN7851 Wi-Fi 7)
        //
        Include ("pcie0.asl")
    }
}
