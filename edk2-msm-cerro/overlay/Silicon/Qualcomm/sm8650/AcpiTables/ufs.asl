//
// Контроллер UFS для SM8650.
//
// Адреса и прерывание совпадают с Qualcomm Windows BSP (8380, common/ufs.asl)
// и с деревом устройства телефона:
//   ufshc@1d84000, interrupts = <0 0x109 4>  ->  GSIV 32 + 265 = 297.
// _HID QCOM24A5 - тот же, что у Qualcomm в их Windows BSP; под него
// подхватывается встроенный в Windows драйвер UFS.
// _CCA = 1: в дереве у узла стоит dma-coherent, мастер UFS когерентен.
//
Device (UFS0)
{
    Method (_STA, 0)
    {
        Return (0xF)
    }

    Name (_HID, "QCOM24A5")
    Alias (\_SB.EMUL, EMUL)
    Name (_UID, 0)
    Name (_CCA, 1)

    Method (_CRS, 0x0, NotSerialized)
    {
        Name (RBUF, ResourceTemplate ()
        {
            // Намеренно короче, чем в BSP Qualcomm (там 0x1C000 до 0x1DA0000):
            // по адресу 0x1D90000 лежит ufs_ice_hwkm, и одно чтение оттуда вешает
            // этот кристалл намертво (см. комментарий в PlatformMemoryMapLib.c).
            // 0xC000 оставляет ufs_mem и ufs_ice, а зависающий блок отрезает;
            // встроенному storufs хватает первых килобайт регистров UFSHCI.
            Memory32Fixed (ReadWrite, 0x01D84000, 0x0000C000)
            Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, , , ) { 297 }
        })
        Return (RBUF)
    }

    // Сам накопитель
    Device (DEV0)
    {
        // Тип памяти
        Method (_ADR) { Return (8) }

        // Несъёмный
        Method (_RMV) { Return (0) }
    }
}
