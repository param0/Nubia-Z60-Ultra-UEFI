// Minimal CPU0..CPU7 without _LPI for first Windows 11 ARM64 boot
Device (CPU0)
{
    Name (_HID, "ACPI0007")
    Name (_UID, 0)
    Method (_STA) { Return (0xF) }
}
Device (CPU1)
{
    Name (_HID, "ACPI0007")
    Name (_UID, 1)
    Method (_STA) { Return (0xF) }
}
Device (CPU2)
{
    Name (_HID, "ACPI0007")
    Name (_UID, 2)
    Method (_STA) { Return (0xF) }
}
Device (CPU3)
{
    Name (_HID, "ACPI0007")
    Name (_UID, 3)
    Method (_STA) { Return (0xF) }
}
Device (CPU4)
{
    Name (_HID, "ACPI0007")
    Name (_UID, 4)
    Method (_STA) { Return (0xF) }
}
Device (CPU5)
{
    Name (_HID, "ACPI0007")
    Name (_UID, 5)
    Method (_STA) { Return (0xF) }
}
Device (CPU6)
{
    Name (_HID, "ACPI0007")
    Name (_UID, 6)
    Method (_STA) { Return (0xF) }
}
Device (CPU7)
{
    Name (_HID, "ACPI0007")
    Name (_UID, 7)
    Method (_STA) { Return (0xF) }
}
