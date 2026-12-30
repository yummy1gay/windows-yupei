// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Protocol/Bds.h>
#include <Protocol/AcpiTable.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/PartitionInfo.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/DevicePathLib.h>
#include <Library/UefiLib.h>
#include "Acpi.inc"
#include "../../Shim/Trace.h"
#include "../UfsAbort.h"
#include "LoaderScan.h"

// First-stage handoff in reserved RAM.
typedef struct {
  UINT8  Magic[8];
  UINT32 Version;
  UINT32 Stage;
  UINT64 MediaBase;
  UINT64 MediaBytes;
  UINT32 MediaCrc32;
  UINT32 Reserved;
  UINT64 Status;
  UINT64 BytesRead;
} YUPEI_HANDOFF;
STATIC_ASSERT (sizeof (YUPEI_HANDOFF) == 56, "handoff ABI");
STATIC volatile YUPEI_HANDOFF *CONST State = (volatile YUPEI_HANDOFF *)(UINTN)0xA7650000;
STATIC VOID Mark (UINT32 Stage, UINT32 Detail)
{
  State->Stage = Stage;
  volatile unsigned *Head = (volatile unsigned *)(UINTN)TRACE_PHYS;
  if (YupeiNote (Head, Stage, Detail)) {
    UINTN End = Head[2];
    if (End >= 26 && End < TRACE_DATA) {
      WriteBackDataCacheRange ((UINT8 *)(UINTN)TRACE_PHYS + 12 + End - 26, 26);
      WriteBackDataCacheRange ((VOID *)(UINTN)TRACE_PHYS, 12);
    }
  }
}
STATIC EFI_HANDLE Parent;

STATIC EFI_STATUS
PublishTables (VOID)
{
  EFI_STATUS Status;
  EFI_ACPI_TABLE_PROTOCOL *Protocol;
  UINTN Key;
  UINTN Index;
  CONST struct { CONST UINT8 *Data; UINTN Size; } Tables[] = {
    { AcpiDSDT, sizeof (AcpiDSDT) },
    { AcpiFACP, sizeof (AcpiFACP) },
    { AcpiAPIC, sizeof (AcpiAPIC) },
    { AcpiGTDT, sizeof (AcpiGTDT) },
    { AcpiPPTT, sizeof (AcpiPPTT) },
    { AcpiButtons, sizeof (AcpiButtons) },
  };
  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Protocol);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  for (Index=0; Index<ARRAY_SIZE (Tables); Index++) {
    Status = Protocol->InstallAcpiTable (Protocol, (VOID *)Tables[Index].Data, Tables[Index].Size, &Key);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }
  return EFI_SUCCESS;
}

STATIC VOID EFIAPI
GroupNotify (EFI_EVENT Event, VOID *Context)
{
  if (Context != NULL) {
    Mark (90, (UINT32)State->BytesRead); // ExitBootServices observed
  }
}

STATIC VOID
SignalGroup (EFI_GUID *Guid)
{
  EFI_EVENT Event;
  if (!EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, GroupNotify, NULL, Guid, &Event))) {
    gBS->SignalEvent (Event);
    gBS->CloseEvent (Event);
  }
}

STATIC VOID
ConnectConsole (VOID)
{
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0;
  UINTN I;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Output;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiGraphicsOutputProtocolGuid, NULL, &Count, &Handles))) {
    for (I=0; I<Count; I++) {
      gBS->ConnectController (Handles[I], NULL, NULL, TRUE);
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleTextOutProtocolGuid, (VOID **)&Output))) {
        gST->ConsoleOutHandle = Handles[I];
        gST->StandardErrorHandle = Handles[I];
        gST->ConOut = Output;
        gST->StdErr = Output;
        gST->Hdr.CRC32 = 0;
        gBS->CalculateCrc32 (gST, gST->Hdr.HeaderSize, &gST->Hdr.CRC32);
        break;
      }
    }
    FreePool (Handles);
  }
  if (gST->ConOut != NULL) {
    gST->ConOut->Reset (gST->ConOut, FALSE);
    gST->ConOut->ClearScreen (gST->ConOut);
  }
}

STATIC EFI_STATUS StartUfsImage (VOID)
{
  EFI_HANDLE *Handles=NULL, Loaded=NULL;
  UINTN Count=0;
  EFI_STATUS Status=gBS->LocateHandleBuffer(ByProtocol,&gEfiSimpleFileSystemProtocolGuid,NULL,&Count,&Handles);
  STATIC CONST EFI_GUID EspGuid={0x20d9f9b8,0x69d1,0x53f4,{0xa9,0xb7,0x49,0x66,0xe6,0x4c,0x61,0x58}};
  STATIC CONST EFI_GUID EspType={0xc12a7328,0xf81f,0x11d2,{0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b}};
  if(EFI_ERROR(Status)) return Status;
  Status=EFI_NOT_FOUND;
  for(UINTN I=0;I<Count;I++) {
    EFI_PARTITION_INFO_PROTOCOL *Pi=NULL;
    EFI_DEVICE_PATH_PROTOCOL *Dp=NULL;
    if(EFI_ERROR(gBS->HandleProtocol(Handles[I],&gEfiPartitionInfoProtocolGuid,(VOID **)&Pi)) ||
       Pi->Type!=PARTITION_TYPE_GPT || !CompareGuid(&Pi->Info.Gpt.PartitionTypeGUID,&EspType) ||
       !CompareGuid(&Pi->Info.Gpt.UniquePartitionGUID,&EspGuid) ||
       Pi->Info.Gpt.StartingLBA!=14917632 || Pi->Info.Gpt.EndingLBA!=14984191 ||
       EFI_ERROR(gBS->HandleProtocol(Handles[I],&gEfiDevicePathProtocolGuid,(VOID **)&Dp))) continue;
    BOOLEAN Lun0=FALSE, Partition35=FALSE;
    for(;!IsDevicePathEnd(Dp);Dp=NextDevicePathNode(Dp)) {
      if(DevicePathType(Dp)==MESSAGING_DEVICE_PATH && DevicePathSubType(Dp)==MSG_UFS_DP &&
         DevicePathNodeLength(Dp)==sizeof(UFS_DEVICE_PATH)) {
        UFS_DEVICE_PATH *Ufs=(VOID *)Dp;Lun0=Ufs->Pun==0 && Ufs->Lun==0;
      }
      if(DevicePathType(Dp)==MEDIA_DEVICE_PATH && DevicePathSubType(Dp)==MEDIA_HARDDRIVE_DP &&
         DevicePathNodeLength(Dp)==sizeof(HARDDRIVE_DEVICE_PATH)) {
        HARDDRIVE_DEVICE_PATH *Hd=(VOID *)Dp;
        Partition35=Hd->PartitionNumber==35 && Hd->PartitionStart==14917632 && Hd->PartitionSize==66560 &&
          Hd->SignatureType==SIGNATURE_TYPE_GUID && CompareMem(Hd->Signature,&EspGuid,sizeof EspGuid)==0;
      }
    }
    if(!Lun0 || !Partition35) continue;
    EFI_DEVICE_PATH_PROTOCOL *File=FileDevicePath(Handles[I],L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
    if(!File) {Status=EFI_OUT_OF_RESOURCES;break;}
    Status=gBS->LoadImage(TRUE,Parent,File,NULL,0,&Loaded);FreePool(File);
    if(EFI_ERROR(Status)) break;
    SignalGroup(&gEfiEventReadyToBootGuid);
    Status=InstallLoaderScan();
    if(!EFI_ERROR(Status)) {
      gBS->SetWatchdogTimer(0,0,0,NULL);
      Status=gBS->StartImage(Loaded,NULL,NULL);
    }
    break;
  }
  FreePool(Handles);return Status;
}

STATIC VOID EFIAPI BootFromUfs (IN EFI_BDS_ARCH_PROTOCOL *This)
{
  EFI_STATUS Status = EFI_COMPROMISED_DATA;
  CONST CHAR16 Vendor[] = L"Yupei";
  Mark (10, 0);
  gBS->SetWatchdogTimer(0,0,0,NULL);
  // These fields are normally installed by the generic EDK2 BDS.
  gST->FirmwareVendor = AllocateRuntimeCopyPool (sizeof (Vendor), Vendor);
  gST->FirmwareRevision = 0x00010000;
  gST->Hdr.CRC32 = 0;
  gBS->CalculateCrc32 (gST, gST->Hdr.HeaderSize, &gST->Hdr.CRC32);
  SignalGroup (&gEfiEndOfDxeEventGroupGuid);
  ConnectConsole ();
  Mark (20, 0);
  if (gST->ConOut != NULL) {
    Print (L"Xiaomi Pad 8 / Yupei / SM8735P\r\n");
    Print (L"Windows 11 / internal UFS / 4Kn\r\n");
    Print (L"UEFI %x %s, input %p output %p\r\n", gST->Hdr.Revision, gST->FirmwareVendor, gST->ConIn, gST->ConOut);
  }
  if (CompareMem ((CONST VOID *)State->Magic, "YUPEIRAM", 8) == 0 && State->Version == 1) {
    Status = PublishTables ();
    if (!EFI_ERROR (Status)) {
      Mark (30, 0);
      if (gST->ConOut != NULL) {
        Print (L"ACPI ready. Checking internal Windows ESP...\r\n");
      }
      Status = StartUfsImage ();
    }
  }
  State->Status = Status;
  Mark (State->Stage, (UINT32)Status);
  // Temporary boot leaves Android as the persistent ABL target. Quiesce UFS
  // before returning via cold reset; no BootOrder/BootNext or media writes.
  if (gST->ConOut != NULL) {
    volatile UINT32 *R=(volatile UINT32 *)(UINTN)0xA7650800;
    volatile UINT32 *T=(volatile UINT32 *)(UINTN)0xA7650900;
    Print(L"Boot %r  UFS %u %x  CB81 %u %u\r\n",Status,R[3],R[4],T[18],R[30]);
    Print(L"Read %08x %08x   Write %08x %08x\r\n",T[0],T[1],T[2],T[3]);
    Print(L"Routes %08x %08x %08x %08x\r\n",T[4],T[5],T[6],T[7]);
    Print(L"CBAR %08x %08x  SCTLR %08x FSR %08x\r\n",T[8],T[9],T[10],T[11]);
    Print(L"TCR2 %08x TCR %08x MAIR %08x GFSR %08x TTBR %08x%08x\r\n",T[12],T[13],T[14],T[15],T[17],T[16]);
    if(R[3]==1 && R[14]) CpuDeadLoop();
  }
  SignalGroup(&YupeiUfsAbortGuid);
  gRT->ResetSystem(EfiResetCold,Status,0,NULL);
  CpuDeadLoop();
}
STATIC EFI_BDS_ARCH_PROTOCOL Bds = { BootFromUfs };
EFI_STATUS EFIAPI YupeiBootEntry (IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_HANDLE Handle = NULL;
  Parent = ImageHandle;
  Mark (5, 0);
  return gBS->InstallProtocolInterface (&Handle, &gEfiBdsArchProtocolGuid, EFI_NATIVE_INTERFACE, &Bds);
}
