//
// Устройства ввода Nubia Z60 Ultra (cerro, SM8650) для Windows 11 ARM64:
//   - CRTS (ACPI\CERR0001): тачскрин Goodix GT9916S (bit-bang SPI4 на TLMM GPIO 48..51 + IRQ 162)
//   - NXKY (ACPI\NXKY0001): аппаратные кнопки Power / Vol+ / Vol- (read-only SPMI observer)
//
Device (CRTS)
{
    Name (_HID, "CERR0001")
    Name (_UID, 0)

    Method (_STA, 0)
    {
        Return (0xF)
    }
}

Device (NXKY)
{
    Name (_HID, "NXKY0001")
    Name (_UID, 0)

    Method (_STA, 0)
    {
        Return (0xF)
    }
}
