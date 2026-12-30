// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Library/MemoryMapLib.h>

// Keep only known-safe RAM windows from the 8 GiB TUNAP board. The shim
// checks these against the boot-time FDT before installing the firmware.
STATIC EFI_MEMORY_REGION_DESCRIPTOR Map[] = {
  {"UfsGcc",          0x00177000, 0x00001000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"UfsMemPhy",       0x0019E000, 0x00001000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"UfsHci",          0x01D84000, 0x00001000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"UfsSmmu",         0x15000000, 0x00002000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"UfsCb0",          0x15080000, 0x00001000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"UfsCb82",         0x150D2000, 0x00001000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"TouchCb81",       0x150D1000, 0x00001000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"TouchGpi",        0x00A10000, 0x00014000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"GICD",             0x17100000, 0x00010000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"GICR",             0x17180000, 0x00200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"RAM_L",            0xDC000000, 0x17000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
  // Keep the existing boot trace reserved across the EFI handoff.
  {"RamoopsConsole",   0xA3500000, 0x00200000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
  {"UEFI_FD",          0xA7100000, 0x00300000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"UEFI_Stack",       0xA760D000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"Handoff",          0xA7650000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"DXE_Heap",         0xBC000000, 0x18000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
  {"Display_Reserved", 0xFC800000, 0x01A13000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
  {"Payload",         0x880100000, 0x2E000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"OS_RAM",          0x8C0000000,0x130000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN}
};

VOID GetMemoryMap (OUT EFI_MEMORY_REGION_DESCRIPTOR **Descriptors, OUT UINT8 *Count)
{
  *Descriptors = Map;
  *Count = ARRAY_SIZE (Map);
}
