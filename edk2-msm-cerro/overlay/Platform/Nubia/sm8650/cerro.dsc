[Defines]
  VENDOR_NAME                    = Nubia
  PLATFORM_NAME                  = cerro
  PLATFORM_GUID                  = 28f1a3bf-193a-47e3-a7b9-5a435eaab2ee
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010019
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = Platform/Qualcomm/sm8650/sm8650.fdf
  DEVICE_DXE_FV_COMPONENTS       = Platform/Nubia/sm8650/cerro.fdf.inc

!include Platform/Qualcomm/sm8650/sm8650.dsc

[BuildOptions.common]
  # Отключено, чтобы вместо SimpleInitGUI запускалось наше BootMenu (PcdBootManagerMenuFile).
  # GCC:*_*_AARCH64_CC_FLAGS = -DENABLE_SIMPLE_INIT

[PcdsFixedAtBuild.common]
  gQcomTokenSpaceGuid.PcdMipiFrameBufferAddress|0xE3940000
  gQcomTokenSpaceGuid.PcdMipiFrameBufferWidth|1116
  gQcomTokenSpaceGuid.PcdMipiFrameBufferHeight|2480

  # Simple Init
  gSimpleInitTokenSpaceGuid.PcdGuiDefaultDPI|400

  gRenegadePkgTokenSpaceGuid.PcdDeviceVendor|"Nubia"
  gRenegadePkgTokenSpaceGuid.PcdDeviceProduct|"Z60 Ultra"
  gRenegadePkgTokenSpaceGuid.PcdDeviceCodeName|"cerro"

  # Меню загрузчика — наше приложение вместо UiApp.
  gEfiMdeModulePkgTokenSpaceGuid.PcdBootManagerMenuFile|{ 0x10, 0x9C, 0x4B, 0x7E, 0x3A, 0x2D, 0x58, 0x4F, 0x9C, 0x1E, 0x6A, 0x0B, 0x5D, 0x8E, 0x3F, 0x21 }

  # Отладочный UART: qcom,qup_uart@89c000 из дерева устройства.
  # Работает только при сборке с --uart, наружу идёт через EUD.
  gQcomTokenSpaceGuid.PcdDebugUartPortBase|0x0089C000

  # ERROR | INIT | WARN | LOAD. Без INFO: им печатаются
  # ProtectUefiImageCommon и SetUefiImageMemoryAttributes, а это
  # девять десятых экрана. Имена загружаемых драйверов остаются.
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000007
