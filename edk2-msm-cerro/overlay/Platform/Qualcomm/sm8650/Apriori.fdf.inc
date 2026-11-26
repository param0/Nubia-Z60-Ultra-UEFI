APRIORI DXE {

  #
  # PI DXE Drivers producing Architectural Protocols (EFI Services)
  #
  INF MdeModulePkg/Universal/PCD/Dxe/Pcd.inf
  INF MdeModulePkg/Core/Dxe/DxeMain.inf
  INF MdeModulePkg/Universal/ReportStatusCodeRouter/RuntimeDxe/ReportStatusCodeRouterRuntimeDxe.inf
  INF MdeModulePkg/Universal/StatusCodeHandler/RuntimeDxe/StatusCodeHandlerRuntimeDxe.inf
  INF MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
  INF ArmPkg/Drivers/CpuDxe/CpuDxe.inf
  INF ArmPkg/Drivers/ArmGic/ArmGicDxe.inf
  INF MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf

  INF MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
  INF EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf
  INF ArmPkg/Drivers/TimerDxe/TimerDxe.inf
  INF Platform/RenegadePkg/Drivers/IortDtDxe/IortDtDxe.inf
  FILE DRIVER = 90a49afd-422f-08ae-9611-e788d3804845 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/EnvDxeEnhanced/EnvDxeEnhanced.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/EnvDxeEnhanced/EnvDxeEnhanced.efi
    SECTION UI = "EnvDxeEnhanced"
  }
#

  FILE DRIVER = f541d663-4a48-40aa-aabf-ff158ccae34c {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/SmemDxe/SmemDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/SmemDxe/SmemDxe.efi
    SECTION UI = "SmemDxe"
  }
#
  FILE DRIVER = 8e9bd160-b184-11df-94e2-0800200c9a66 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/DALSys/DALSys.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/DALSys/DALSys.efi
    SECTION UI = "DALSys"
  }
#
  FILE DRIVER = af9763a2-033b-4109-8e17-56a98d380c92 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/HWIODxeDriver/HWIODxeDriver.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/HWIODxeDriver/HWIODxeDriver.efi
    SECTION UI = "HWIODxeDriver"
  }
#
  FILE DRIVER = 10e193df-9966-44e7-b17c-59dd831e20fc {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/ChipInfo/ChipInfo.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/ChipInfo/ChipInfo.efi
    SECTION UI = "ChipInfo"
  }
#
  FILE DRIVER = b105211b-bbbd-4add-a3b0-d1cf4a52154c {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/PlatformInfoDxeDriver/PlatformInfoDxeDriver.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/PlatformInfoDxeDriver/PlatformInfoDxeDriver.efi
    SECTION UI = "PlatformInfoDxeDriver"
  }
#
  FILE DRIVER = 9a00771f-36d4-4dd5-8916-c48ed9b16b86 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/HALIOMMU/HALIOMMU.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/HALIOMMU/HALIOMMU.efi
    SECTION UI = "HALIOMMU"
  }
#
  FILE DRIVER = e43128a8-8692-42b6-8afa-676158578d18 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/ULogDxe/ULogDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/ULogDxe/ULogDxe.efi
    SECTION UI = "ULogDxe"
  }
#
  FILE DRIVER = aba01ff8-2ccb-4e12-8b2e-cd3f4a742993 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/CmdDbDxe/CmdDbDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/CmdDbDxe/CmdDbDxe.efi
    SECTION UI = "CmdDbDxe"
  }
#
  FILE DRIVER = 0401b830-bff9-44a2-a5f6-95734a33c017 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/PwrUtilsDxe/PwrUtilsDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/PwrUtilsDxe/PwrUtilsDxe.efi
    SECTION UI = "PwrUtilsDxe"
  }
#
  FILE DRIVER = cb29f4d1-7f37-4692-a416-93e82e219711 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/NpaDxe/NpaDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/NpaDxe/NpaDxe.efi
    SECTION UI = "NpaDxe"
  }
#
  FILE DRIVER = cb29f4d1-7f37-4692-a416-93e82e219766 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/RpmhDxe/RpmhDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/RpmhDxe/RpmhDxe.efi
    SECTION UI = "RpmhDxe"
  }
#
  FILE DRIVER = 8bd3b475-401a-4b0b-9315-edee61a1eae5 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/VcsDxe/VcsDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/VcsDxe/VcsDxe.efi
    SECTION UI = "VcsDxe"
  }
#
  FILE DRIVER = 4db5dea6-5302-4d1a-8a82-677a683b0d29 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/ClockDxe/ClockDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/ClockDxe/ClockDxe.efi
    SECTION UI = "ClockDxe"
  }
#
#  // Used to speed up booting. must be loaded after ClockDxe
#  INF Platform/RenegadePkg/Drivers/SetCPUFreqDxe/SetCPUFreqDxe.inf
#
  FILE DRIVER = 5824f9de-17d2-4b1f-a5fe-5eb77fa53093 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/ICBDxe/ICBDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/ICBDxe/ICBDxe.efi
    SECTION UI = "ICBDxe"
  }
#
  FILE DRIVER = 41ebb6a6-2c19-4c02-841d-848ce004a282 {
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/ShmBridgeDxeLA/ShmBridgeDxeLA.efi
    SECTION UI = "ShmBridgeDxeLA"
  }
#
  FILE DRIVER = 4b4973ee-401b-4f36-a6a9-533dfccdfc33 {
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/ScmDxeLA/ScmDxeLA.efi
    SECTION UI = "ScmDxeLA"
  }
#
  FILE DRIVER = 8681cc5a-0df6-441e-b4b8-e915c538f067 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/DALTLMM/DALTLMM.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/DALTLMM/DALTLMM.efi
    SECTION UI = "DALTLMM"
  }
#
  FILE DRIVER = 2a7b4bef-80cd-49e1-b473-374ba4d673fc {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/SPMI/SPMI.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/SPMI/SPMI.efi
    SECTION UI = "SPMI"
  }
#
  FILE DRIVER = 04de8591-d2b3-4077-bbbe-b12070094eb6 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/I2C/I2C.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/I2C/I2C.efi
    SECTION UI = "I2C"
  }
#
#  FILE DRIVER = 3ae17db7-3cc5-4b89-9304-9549211057ef {
#    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/ResetRuntimeDxe/ResetRuntimeDxe.depex
#    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/ResetRuntimeDxe/ResetRuntimeDxe.efi
#    SECTION UI = "ResetRuntimeDxe"
#  }
#
  FILE DRIVER = 5776232e-082d-4b75-9a0e-fe1d13f7a5d9 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/PmicDxe/PmicDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/PmicDxe/PmicDxe.efi
    SECTION UI = "PmicDxe"
  }
#
  # IortDtDxe moved back before EnvDxeEnhanced / HALIOMMU.

  INF MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  INF MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf
  INF MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf
  INF MdeModulePkg/Universal/FvSimpleFileSystemDxe/FvSimpleFileSystemDxe.inf

  FILE DRIVER = 0d35cd8e-97ea-4f9a-96af-0f0d89f76567 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/UFSDxe/UFSDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/UFSDxe/UFSDxe.efi
    SECTION UI = "UFSDxe"
  }

  INF FatPkg/EnhancedFatDxe/Fat.inf

#  FILE DRIVER = cf6dfc66-14ab-4e13-84db-9c02912d1404 {
#    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/TzDxeLA/TzDxeLA.efi
#    SECTION UI = "TzDxeLA"
#  }

  INF MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf

  FILE DRIVER = 7db0793a-4402-4be1-906e-d0fabad2707e {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/DDRInfoDxe/DDRInfoDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/DDRInfoDxe/DDRInfoDxe.efi
    SECTION UI = "DDRInfoDxe"
  }

  INF EmbeddedPkg/EmbeddedMonotonicCounter/EmbeddedMonotonicCounter.inf
  INF MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf
  INF EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf
  INF MdeModulePkg/Universal/PrintDxe/PrintDxe.inf
  INF MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf
  INF MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf
  
!if $(SECURE_BOOT_ENABLE) == TRUE
  INF SecurityPkg/VariableAuthenticated/SecureBootConfigDxe/SecureBootConfigDxe.inf
  INF SecurityPkg/VariableAuthenticated/SecureBootDefaultKeysDxe/SecureBootDefaultKeysDxe.inf
!endif

  INF MdeModulePkg/Universal/BdsDxe/BdsDxe.inf  

  INF MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf

  FILE DRIVER = 5bd181db-0487-4f1a-ae73-820e165611b3 {
    SECTION DXE_DEPEX = Platform/EFI_Binaries/Drivers/sm8650/ButtonsDxe/ButtonsDxe.depex
    SECTION PE32 = Platform/EFI_Binaries/Drivers/sm8650/ButtonsDxe/ButtonsDxe.efi
    SECTION UI = "ButtonsDxe"
  }

  INF EmbeddedPkg/SimpleTextInOutSerial/SimpleTextInOutSerial.inf
  INF MdeModulePkg/Universal/Console/ConPlatformDxe/ConPlatformDxe.inf
  INF MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
  INF MdeModulePkg/Universal/Console/GraphicsConsoleDxe/GraphicsConsoleDxe.inf


  INF MdeModulePkg/Bus/Usb/UsbBusDxe/UsbBusDxe.inf
  INF MdeModulePkg/Bus/Usb/UsbMouseDxe/UsbMouseDxe.inf
  INF MdeModulePkg/Bus/Usb/UsbMassStorageDxe/UsbMassStorageDxe.inf

}
