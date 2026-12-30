# SPDX-License-Identifier: BSD-2-Clause-Patent
# Xiaomi Pad 8, TUNAP 694. Only the RAM boot path is included.
[Defines]
  PLATFORM_NAME = Yupei
  PLATFORM_GUID = 55050115-B59F-44C7-B8DD-CB9FC2D94696
  PLATFORM_VERSION = 0.1
  DSC_SPECIFICATION = 0x00010005
!if $(YUPEI_LEGACY_BCD) == 1
  OUTPUT_DIRECTORY = Build/YupeiLegacy
!else
  OUTPUT_DIRECTORY = Build/Yupei
!endif
  SUPPORTED_ARCHITECTURES = AARCH64
  BUILD_TARGETS = DEBUG|RELEASE
  SKUID_IDENTIFIER = DEFAULT
  FLASH_DEFINITION = YupeiPkg/Yupei.fdf
  USE_CUSTOM_DISPLAY_DRIVER = 0
  USE_PHYSICAL_TIMER = 0
  HAS_ACTLR_EL1_UNIMPLEMENTED_ERRATA = 0
  HAS_AMCNTENSET0_EL0_UNIMPLEMENTED_ERRATA = 1
  HAS_GIC_V3_WITHOUT_IRM_FLAG_SUPPORT_ERRATA = 0
  HAS_PSCI_MEMPROTECT_FAILING_ERRATA = 0

!include SiliciumPkg/SiliciumPkg.dsc.inc

!if $(YUPEI_LEGACY_BCD) == 1
[BuildOptions]
  *_CLANGPDB_AARCH64_CC_FLAGS = -DYUPEI_LEGACY_BCD=1
!endif

[PcdsFixedAtBuild]
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000
  gArmTokenSpaceGuid.PcdGicDistributorBase|0x17100000
  gArmTokenSpaceGuid.PcdGicRedistributorsBase|0x17180000
  gArmTokenSpaceGuid.PcdMonitorConduitHvc|FALSE
  gArmPlatformTokenSpaceGuid.PcdCoreCount|8
  gArmPlatformTokenSpaceGuid.PcdClusterCount|4
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Xiaomi"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Xiaomi Pad 8"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"yupei"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"Xiaomi_Pad_8_yupei"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"Xiaomi Pad 8"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosProcessorModel|"Snapdragon 8s Gen 4"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosProcessorPartNumber|"SM8735P"
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|3200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2136
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32
  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultOemId|"XIAOMI"
  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultOemTableId|0x2020204945505559
  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultOemRevision|1

[LibraryClasses]
  RealTimeClockLib|YupeiPkg/Clock/Clock.inf
  MemoryMapLib|YupeiPkg/MemoryMap/MemoryMap.inf
  PlatformSecLib|SiliciumNullPkg/Library/PlatformSecLibNull/PlatformSecLibNull.inf
  PlatformPeiLib|SiliciumNullPkg/Library/PlatformPeiLibNull/PlatformPeiLibNull.inf
  DeviceBootManagerLib|SiliciumNullPkg/Library/PlatformBootManagerLibNull/PlatformBootManagerLibNull.inf
  ErrataPatchesLib|YupeiPkg/Amu/Amu.inf
  RamManagerLib|SiliciumNullPkg/Library/RamManagerLibNull/RamManagerLibNull.inf
  SmBiosTableLib|SiliciumNullPkg/Library/SmBiosTableLibNull/SmBiosTableLibNull.inf

[Components]
  YupeiPkg/UfsBlockIoDxe/UfsBlockIoDxe.inf
  YupeiPkg/Boot/Boot.inf {
    <LibraryClasses>
      NULL|SiliciumPkg/Library/KernelErrataPatcherLib/KernelErrataPatcherLib.inf
  }
