// per-device BSP DXEs
# FILE DRIVER = 5bd181db-0487-4f1a-ae73-820e165611b3 {
#   SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/Devices/cerro/ButtonsDxe/ButtonsDxe.depex
#   SECTION PE32 = Platform/EFI_Binaries/Drivers/Devices/cerro/ButtonsDxe/ButtonsDxe.efi
#   SECTION UI = "ButtonsDxe"
# }

// ACPI-таблицы для Windows on ARM.
// GUID файла - это PcdAcpiTableStorageFile: AcpiPlatformDxe ищет в томах
// именно его и ставит каждую RAW-секцию как таблицу ACPI.
// Пересобираются скриптом Silicon/Qualcomm/sm8650/AcpiTables/build-acpi.sh.
// Linux таблицы не мешают: он грузится по device tree и ACPI не смотрит.
FILE FREEFORM = 7E374E25-8E01-4FEE-87F2-390C23C606CD {
  SECTION RAW = Silicon/Qualcomm/sm8650/AcpiTables/Facp.aml
  SECTION RAW = Platform/Nubia/sm8650/AcpiTables/cerro/DSDT.aml
  SECTION RAW = Silicon/Qualcomm/sm8650/AcpiTables/Madt.aml
  SECTION RAW = Silicon/Qualcomm/sm8650/AcpiTables/Gtdt.aml
  SECTION RAW = Silicon/Qualcomm/sm8650/AcpiTables/Pptt.aml
  SECTION RAW = Silicon/Qualcomm/sm8650/AcpiTables/Mcfg.aml
  SECTION UI = "AcpiTables"
}

// Mainline device tree blob
# FILE FREEFORM = 25462CDA-221F-47DF-AC1D-259CFAA4E326 {
#   SECTION RAW = Platform/Qualcomm/sm8650/FdtBlob/sm8650-generic-msd.dtb
# }

// Live device tree blob for direct Android / Recovery boot (Variant B)
FILE FREEFORM = 8C9A1B2E-4F7D-4A31-9B6E-1C2D3E4F5A6B {
  SECTION RAW = Platform/Nubia/sm8650/cerro-live.dtb
}

