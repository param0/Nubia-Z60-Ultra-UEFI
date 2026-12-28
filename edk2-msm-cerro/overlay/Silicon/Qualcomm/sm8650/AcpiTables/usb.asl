//
// USB-C Role Switch (URS0: Host xHCI + Function UFX Synopsys) и UCSI для Qualcomm SM8650 (cerro).
//
// Данные из cerro-live.dtb:
//   ssusb@a600000: reg = <0x0a600000 0x100000>, dma-coherent (_CCA = 1)
//   dwc3@a600000:  ctrl_irq = SPI 0x85 -> GSIV 0xA5 (165)
//   ssusb@a600000: pwr_event_irq = SPI 0x82 -> GSIV 0xA2 (162)
//
Device (UUPC)
{
    Name (_HID, "PNP0A05")
    Name (_UID, "USB_UPC_Container")
    Name (UPCC, Package (0x04)
    {
        0xFF, // Connectable
        0x09, // Type-C USB2 + SS with switch
        0x00,
        0x00
    })
}

Device (UCSI)
{
    Name (_HID, "NXUC0001")
    Name (_UID, 0)
    Method (_STA, 0) { Return (0xF) }

    Device (CON0)
    {
        Name (_ADR, 0)
        Method (_UPC, 0) { Return (^^^UUPC.UPCC) }
    }
}

Device (URS0)
{
    Name (_HID, "QCOM0C8B")
    Name (_CID, Package (0x02) { "PNP0CA1", "QCOMFFE1" })
    Name (_UID, 0)
    Name (_CCA, 1)

    Method (_STA, 0) { Return (0xF) }

    Name (_CRS, ResourceTemplate ()
    {
        Memory32Fixed (ReadWrite, 0x0A600000, 0x00100000)
    })

    // Host Mode (xHCI -> usbxhci.sys)
    Device (USB0)
    {
        Name (_ADR, 0)
        Name (_S0W, 3)
        Method (_STA, 0) { Return (0xF) }
        Method (_UPC, 0) { Return (^^^UUPC.UPCC) }

        Name (_CRS, ResourceTemplate ()
        {
            Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, , , ) { 0xA5 }
            Interrupt (ResourceConsumer, Level, ActiveHigh, SharedAndWake, , , ) { 0xA2 }
        })

        Device (RHUB)
        {
            Name (_ADR, 0)
            Device (PRT1)
            {
                Name (_ADR, 1)
                Method (_UPC, 0) { Return (^^^^^UUPC.UPCC) }
            }
        }
    }

    // Function / Peripheral Mode (UFX -> ufxsynopsys.sys)
    Device (UFN0)
    {
        Name (_ADR, 1)
        Name (_S0W, 3)
        Method (_STA, 0) { Return (0xF) }
        Method (_UPC, 0) { Return (^^^UUPC.UPCC) }

        Name (_CRS, ResourceTemplate ()
        {
            Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, , , ) { 0xA5 }
            Interrupt (ResourceConsumer, Level, ActiveHigh, SharedAndWake, , , ) { 0xA2 }
        })

        Method (_DSM, 4, Serialized)
        {
            If (LEqual (Arg0, ToUUID ("fe56cfeb-49d5-4378-a8a2-2978dbe54ad2")))
            {
                Switch (ToInteger (Arg2))
                {
                    Case (0) { Return (Buffer () { 0x03 }) }
                    Case (1) { Return (0x20) }
                }
            }
            ElseIf (LEqual (Arg0, ToUUID ("732b85d5-b7a7-4a1b-9ba0-4bbd00ffd511")))
            {
                Switch (ToInteger (Arg2))
                {
                    Case (0) { Return (Buffer () { 0x01, 0x02 }) }
                    Case (9) { Return (0x02) } // GCTL.PWRDNSCALE = 2 (19.2 MHz)
                }
            }
            Return (Buffer () { 0x00 })
        }
    }
}
