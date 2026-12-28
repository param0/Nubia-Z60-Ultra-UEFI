//
// PCIe0 Root Complex (WCN7851 Wi-Fi 7, PCI\VEN_17CB&DEV_1107) for SM8650 cerro
//
Device (PCI0)
{
    Name (_HID, EisaId ("PNP0A08"))
    Name (_CID, EisaId ("PNP0A03"))
    Name (_UID, Zero)
    Name (_SEG, Zero)
    Name (_BBN, Zero)
    Name (_CCA, One)

    Method (_STA, 0, NotSerialized)
    {
        Return (0x0F)
    }

    Name (_CRS, ResourceTemplate ()
    {
        WordBusNumber (ResourceProducer, MinFixed, MaxFixed, PosDecode,
            0x0000,             // Granularity
            0x0000,             // Range Minimum
            0x0001,             // Range Maximum
            0x0000,             // Translation Offset
            0x0002,             // Length
            ,, )
        DWordMemory (ResourceProducer, PosDecode, MinFixed, MaxFixed, NonCacheable, ReadWrite,
            0x00000000,         // Granularity
            0x60300000,         // Range Minimum
            0x63FFFFFF,         // Range Maximum
            0x00000000,         // Translation Offset
            0x03D00000,         // Length (61 MB)
            ,, , AddressRangeMemory, TypeStatic)
    })

    Method (_OSC, 4, NotSerialized)
    {
        CreateDWordField (Arg3, 0x00, CDW1)
        If (Arg0 == ToUUID ("33db4d5b-1ff7-401c-9657-7441c03dd766"))
        {
            CreateDWordField (Arg3, 0x04, CDW2)
            CreateDWordField (Arg3, 0x08, CDW3)
            If (Arg1 != One)
            {
                CDW1 |= 0x08
            }
            CDW3 &= 0x1F
            Return (Arg3)
        }
        Else
        {
            CDW1 |= 0x04
            Return (Arg3)
        }
    }

    Name (_PRT, Package ()
    {
        Package () { 0x0000FFFF, 0x00, Zero, 181 }, // GIC_SPI 149 + 32
        Package () { 0x0000FFFF, 0x01, Zero, 182 }, // GIC_SPI 150 + 32
        Package () { 0x0000FFFF, 0x02, Zero, 183 }, // GIC_SPI 151 + 32
        Package () { 0x0000FFFF, 0x03, Zero, 184 }, // GIC_SPI 152 + 32
    })

    Device (RP00)
    {
        Name (_ADR, 0x00000000)
        Name (_PRT, Package ()
        {
            Package () { 0x0000FFFF, 0x00, Zero, 181 },
            Package () { 0x0000FFFF, 0x01, Zero, 182 },
            Package () { 0x0000FFFF, 0x02, Zero, 183 },
            Package () { 0x0000FFFF, 0x03, Zero, 184 },
        })
    }
}
