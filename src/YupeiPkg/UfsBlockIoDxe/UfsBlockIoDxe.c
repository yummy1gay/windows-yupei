// SPDX-License-Identifier: MIT
// LUN0 only. No write CDB, QUERY SET, reset, disk writes or persistent variables.
#include "UfsEfiCompat.h"
#include <Guid/EventGroup.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/Cpu.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/CacheMaintenanceLib.h>
#define READ_BLOCKS 32U
#define YU_OWNED_DMA_BYTES (0x6000U + READ_BLOCKS*4096U)
#include "../../Drivers/Ufs/UfsController.h"
#include "../../Drivers/Ufs/StorageDomain.h"
#include "../UfsAbort.h"

STATIC Nop Io;
STATIC BOOLEAN Stopped, Busy;
STATIC EFI_HANDLE Disk;
STATIC EFI_EVENT ExitEvent, ConnectEvent;
STATIC EFI_EVENT AbortEvent;
#define YUPEI_TOUCH_FIRMWARE 1
#include "../../Drivers/TouchBus/TouchDomain.h"
STATIC volatile UINT32 *CONST TouchTrace=(volatile UINT32 *)(UINTN)0xA7650900;
STATIC unsigned TouchRead(unsigned Address) {
  unsigned v=MmioRead32(Address);
  TouchTrace[0]=Address;TouchTrace[1]=v;
  return v;
}
STATIC int TouchSet(unsigned Address,unsigned Value) {
  TouchTrace[2]=Address;TouchTrace[3]=Value;
  MmioWrite32(Address,Value);Barrier();
  unsigned Mask=Address==YU_TOUCH_CB+0x10?0x60u:0;
  return !((MmioRead32(Address)^Value)&~Mask);
}
STATIC YuDmaWord TouchRoot(VOID) {return MmioRead64(YU_TOUCH_CB+0x20);}
STATIC int TouchPark(YuDmaWord Value) {
  if(Value!=YU_TOUCH_TTBR(YU_TOUCH_EMPTY)) return 0;
  MmioWrite64(YU_TOUCH_CB+0x20,Value);Barrier();
  return TouchRoot()==Value;
}
STATIC int TouchSync(VOID) {
  MmioWrite32(YU_TOUCH_CB+0x610,81);MmioWrite32(YU_TOUCH_CB+0x7f0,0);Barrier();
  for(unsigned i=0;i<2000;i++) {
    if(!(TouchRead(YU_TOUCH_CB+0x7f4)&1)) return 1;
    MicroSecondDelay(10);
  }
  return 0;
}
STATIC CONST YuTouchDomain Touch={TouchRead,TouchSet,TouchRoot,TouchPark,TouchSync};
STATIC int TouchSetup(VOID) {
  // This image never loads a RAM disk. The shim verifies and reserves the
  // entire Payload range. Windows never maps or writes this empty root.
  VOID *Empty=(VOID *)(UINTN)YU_TOUCH_EMPTY;
  ZeroMem(Empty,4096);WriteBackInvalidateDataCacheRange(Empty,4096);Barrier();
  ZeroMem((VOID *)TouchTrace,128);
  int Ok=YuTouchProvision(&Touch);
  if(!Ok) {
    CONST unsigned A[]={0x15000814,0x15000c14,0x15000818,0x15000c18,0x15001144,0x15001944,
      YU_TOUCH_CB,YU_TOUCH_CB+0x58,YU_TOUCH_CB+0x10,YU_TOUCH_CB+0x30,YU_TOUCH_CB+0x38,0x15000048};
    for(unsigned i=0;i<ARRAY_SIZE(A);i++) TouchTrace[i+4]=MmioRead32(A[i]);
    UINT64 Root=TouchRoot();TouchTrace[16]=(UINT32)Root;TouchTrace[17]=(UINT32)(Root>>32);
  }
  TouchTrace[18]=Ok;
  return Ok && ScanReady(&Io);
}
// Unused tail of the existing reserved handoff page, outside its 56-byte ABI.
STATIC UINT32 Report[32];
#define REPORT_PHYS 0xA7650800ULL
STATIC VOID SaveReport(VOID) {
  Report[31]=Crc(Report,124);
  CopyMem((VOID *)(UINTN)REPORT_PHYS,Report,sizeof Report);
  WriteBackDataCacheRange((VOID *)(UINTN)REPORT_PHYS,sizeof Report);
  Barrier();
}
STATIC EFI_BLOCK_IO_MEDIA Media={
  .MediaId=0x6000,.MediaPresent=TRUE,.ReadOnly=TRUE,.BlockSize=4096,.IoAlign=1
};
STATIC struct { VENDOR_DEVICE_PATH Vendor; UFS_DEVICE_PATH Ufs; EFI_DEVICE_PATH_PROTOCOL End; } Path={
  {{HARDWARE_DEVICE_PATH,HW_VENDOR_DP,{sizeof(VENDOR_DEVICE_PATH),0}},
   {0x45bb178b,0x6ed8,0x4f07,{0x87,0xca,0xd4,0xed,0x2d,0xbf,0x19,0xd1}}},
  {{MESSAGING_DEVICE_PATH,MSG_UFS_DP,{sizeof(UFS_DEVICE_PATH),0}},0,0},
  {END_DEVICE_PATH_TYPE,END_ENTIRE_DEVICE_PATH_SUBTYPE,{sizeof(EFI_DEVICE_PATH_PROTOCOL),0}}
};
STATIC EFI_STATUS EFIAPI Reset(EFI_BLOCK_IO_PROTOCOL *This,BOOLEAN Extended) {
  return Stopped?EFI_NOT_READY:EFI_SUCCESS; // Never reset the inherited controller.
}
STATIC EFI_STATUS EFIAPI Flush(EFI_BLOCK_IO_PROTOCOL *This) {return Stopped?EFI_NOT_READY:EFI_SUCCESS;}
STATIC EFI_STATUS EFIAPI Write(EFI_BLOCK_IO_PROTOCOL *This,UINT32 Id,EFI_LBA Lba,UINTN Size,VOID *Buffer) {
  return EFI_WRITE_PROTECTED;
}
STATIC int ReadChunk(UINT64 Lba,UINT32 Blocks,VOID *Buffer) {
  if(!Blocks || Blocks>READ_BLOCKS) return 0;
  UINT32 Bytes=Blocks*4096U;
  Nop *c=&Io;
  if(!ScanReady(c)) return 0;
  if(R(c,HCI,0x20)&1) { MmioWrite32(Bases[HCI]+0x20,1);Barrier(); }
  volatile UINT8 *dma=(PUCHAR)c->memory+0x4000;
  YuScsiReadBuild(dma,YU_SCSI_GPT,0,0);
  volatile UINT8 *cdb=dma+0x1010;
  for(unsigned i=0;i<16;i++) cdb[i]=0;
  // The PRD spans contiguous private DMA pages, never the caller's buffer.
  ((volatile UINT32 *)(dma+0x1400))[3]=Bytes-1;
  YuPutBe32(dma+0x100c,Bytes);
  cdb[0]=0x88;
  YuPutBe32(cdb+2,(UINT32)(Lba>>32));YuPutBe32(cdb+6,(UINT32)Lba);YuPutBe32(cdb+10,Blocks);
  Barrier();MmioWrite32(Bases[HCI]+0x58,1);Barrier();
  for(unsigned spin=0;spin<200 && (R(c,HCI,0x58)&1);spin++) MicroSecondDelay(5);
  if(!Wait(c,HCI,0x58,1,0)) return 0;
  Barrier();volatile UINT8 *reply=dma+YU_UFS_RESPONSE_OFFSET;
  if((((volatile UINT32 *)dma)[2]&255) || (reply[0]&63)!=0x21 || reply[2] || reply[3] ||
     reply[6] || reply[7] || (reply[1]&0x60) || YuGetBe32(reply+12) ||
     !Tables(c) || (R(c,CB82,0x58)&~0x600u) || R(c,GR,0x48)) return 0;
  CopyMem(Buffer,(VOID *)(dma+YU_UFS_DATA_OFFSET),Bytes);
#ifdef YUPEI_LEGACY_BCD
  // Only for the original ESP whose BCD explicitly limits Windows to one CPU.
  // Change the returned RAM copy, never the contents of the partition.
  CONST UINT64 PageLba=14925889;
  if(Lba<=PageLba && PageLba-Lba<Blocks) {
    UINT8 *Page=(UINT8 *)Buffer+(PageLba-Lba)*4096;
    if(Crc(Page,4096)!=0xb0666c11U || Page[0x72c]!=1) return 0;
    Page[0x72c]=8U;
    Report[29]=8U;
  }
#endif
  MmioWrite32(Bases[HCI]+0x20,1);Barrier();Report[10]+=Blocks;return 1;
}
STATIC EFI_STATUS EFIAPI Read(EFI_BLOCK_IO_PROTOCOL *This,UINT32 Id,EFI_LBA Lba,UINTN Size,VOID *Buffer) {
  if(Id!=Media.MediaId) return EFI_MEDIA_CHANGED;
  if(Size%4096) return EFI_BAD_BUFFER_SIZE;
  if(!Size) return EFI_SUCCESS;
  if(!Buffer || Lba>Media.LastBlock || Size/4096>Media.LastBlock-Lba+1) return EFI_INVALID_PARAMETER;
  if(Stopped || Busy || !Media.MediaPresent) return EFI_NOT_READY;
  // Serialize against any event callback. MMIO waits use the architectural timer.
  EFI_TPL Old=gBS->RaiseTPL(TPL_NOTIFY);Busy=TRUE;EFI_STATUS Status=EFI_SUCCESS;
  Report[9]++;
  for(UINTN i=0;i<Size/4096;) {
    UINTN Left=Size/4096-i;
    UINT32 Blocks=Left>READ_BLOCKS?READ_BLOCKS:(UINT32)Left;
    Report[24]=(UINT32)(Lba+i);
    if(!ReadChunk(Lba+i,Blocks,(UINT8 *)Buffer+i*4096)) {
      Status=EFI_DEVICE_ERROR;Media.MediaPresent=FALSE;break;
    }
    i+=Blocks;
  }
  Report[25]=(UINT32)Status;SaveReport();Busy=FALSE;gBS->RestoreTPL(Old);return Status;
}
STATIC EFI_BLOCK_IO_PROTOCOL BlockIo={EFI_BLOCK_IO_PROTOCOL_REVISION,&Media,Reset,Read,Write,Flush};
STATIC int DomainSet(VOID *Context,unsigned Region,unsigned Offset,uint32_t Value) {
  Nop *c=Context;MmioWrite32((UINTN)c->maps[Region]+Offset,Value);Barrier();
  return R(c,Region,Offset)==Value;
}
STATIC int DomainTtbr(VOID *Context,uint64_t Value) {
  Nop *c=Context;MmioWrite64((UINTN)c->maps[CB82]+0x20,Value);Barrier();return R64(c)==Value;
}
STATIC int DomainDrain(VOID *Context) {
  Nop *c=Context;MmioWrite32(Bases[CB82]+0x610,82);MmioWrite32(Bases[CB82]+0x7f0,0);Barrier();
  return Wait(c,CB82,0x7f4,1,0);
}
STATIC int Stop(VOID) {
  Nop *c=&Io;Stopped=TRUE;Media.MediaPresent=FALSE;
  if(!c->saved) return 1;
  if(!c->dirty && !c->report[92]) return 1;
  if(!RouteExclusive(c) || Busy) return 0;
  MmioWrite32(Bases[HCI]+0x24,0);MmioWrite32(Bases[HCI]+0x60,0);Barrier();
  if(!Wait(c,HCI,0x60,1,0) || R(c,HCI,0x58) || R(c,HCI,0x78)) return 0;
  if(R(c,HCI,0x20)&1) {MmioWrite32(Bases[HCI]+0x20,1);Barrier();}
  // Return the link to the ABL HIBERN8 state before Windows LinkBefore/LinkExit.
  if(!RestoreSleep(c)) return 0;
  if(c->dirty) {
    YuStorageDomainSaved Saved={c->sctlr,c->active,c->tcr2,c->tcr,c->mair,c->cbar,c->cba2r,c->route,c->lo,c->hi,c->ttbr};
    YuStorageDomainOps Ops={c,DomainSet,DomainTtbr,DomainDrain};
    if(!YuStorageDomainDetach(&Ops,&Saved)) return 0;
    if(R(c,CB82,0) || R64(c) || R(c,GR,0xc00)!=c->route || R(c,HCI,0x60) || R(c,HCI,0x58)) return 0;
    c->dirty=0;
  }
  return 1; // Keep reserved DMA pages until reset; no EBS allocation/free.
}
STATIC VOID EFIAPI OnExit(EFI_EVENT Event,VOID *Context) {
  if(Report[3]==4) return;
  BOOLEAN TouchOk=Report[30] && YuTouchRoutes(&Touch,1) && YuTouchBank(&Touch,YU_TOUCH_EMPTY);
  Report[14]=Stop();Report[3]=4;Report[15]=R(&Io,CB82,0);
  if(!TouchOk || !YuTouchBank(&Touch,YU_TOUCH_EMPTY)) Report[14]=0;
  UINT64 Ttbr=R64(&Io);Report[16]=(UINT32)Ttbr;Report[17]=(UINT32)(Ttbr>>32);
  Report[18]=R(&Io,GR,0xc00);Report[19]=R(&Io,HCI,0x60);Report[20]=R(&Io,HCI,0x58);
  Report[21]=R(&Io,CB82,0x58);Report[22]=R(&Io,GR,0x48);Report[23]=Io.report[93];SaveReport();
  Report[27]=R(&Io,GR,0x1148);Report[28]=R(&Io,GR,0x1948);SaveReport();
  // Continuing into NT with a live private DMA domain is never allowed.
  if(!Report[14]) {gRT->ResetSystem(EfiResetCold,EFI_DEVICE_ERROR,0,NULL);CpuDeadLoop();}
}
STATIC VOID EFIAPI Connect(EFI_EVENT Event,VOID *Context) {
  if(!Disk || Stopped) return;
  Report[13]=(UINT32)gBS->ConnectController(Disk,NULL,NULL,TRUE);
  EFI_HANDLE *Handles=NULL;UINTN Count=0;
  if(!EFI_ERROR(gBS->LocateHandleBuffer(ByProtocol,&gEfiPartitionInfoProtocolGuid,NULL,&Count,&Handles))) {
    for(UINTN i=0;i<Count;i++) {
      EFI_DEVICE_PATH_PROTOCOL *Dp=NULL;EFI_PARTITION_INFO_PROTOCOL *Pi=NULL;
      if(EFI_ERROR(gBS->HandleProtocol(Handles[i],&gEfiDevicePathProtocolGuid,(VOID **)&Dp)) ||
         CompareMem(Dp,&Path,sizeof Path.Vendor) ||
         EFI_ERROR(gBS->HandleProtocol(Handles[i],&gEfiPartitionInfoProtocolGuid,(VOID **)&Pi)) ||
         Pi->Type!=PARTITION_TYPE_GPT) continue;
      Report[11]++;
      if(!CompareMem(Pi->Info.Gpt.PartitionName,L"userdata",sizeof L"userdata")) Report[12]++;
    }
    gBS->FreePool(Handles);
  }
  Report[3]=3;SaveReport();
}
EFI_STATUS EFIAPI UfsBlockIoEntry(EFI_HANDLE Image,EFI_SYSTEM_TABLE *SystemTable) {
  EFI_STATUS Status;EFI_CPU_ARCH_PROTOCOL *Cpu;EFI_PHYSICAL_ADDRESS Allocation=0x9EFFFFFFFULL;
  ZeroMem(Report,sizeof Report);Report[0]=0x42465559;Report[1]=1;Report[2]=128;Report[3]=1;SaveReport();
  for(unsigned i=0;i<REGIONS;i++) Io.maps[i]=(PUCHAR)(UINTN)Bases[i];
  NopInit(&Io,1,0);Io.mode=6;
  if(!Preflight(&Io)) {Status=EFI_NOT_READY;goto fail;}
  Status=gBS->LocateProtocol(&gEfiCpuArchProtocolGuid,NULL,(VOID **)&Cpu);if(EFI_ERROR(Status)) goto fail;
  Status=gBS->AllocatePages(AllocateMaxAddress,EfiReservedMemoryType,EFI_SIZE_TO_PAGES(YU_OWNED_DMA_BYTES),&Allocation);if(EFI_ERROR(Status)) goto fail;
  Io.memory=(VOID *)(UINTN)Allocation;Io.root=Allocation;
  // EFI_MEMORY_WC is ARM normal noncacheable, matching the proven SMMU leaves.
  WriteBackInvalidateDataCacheRange(Io.memory,YU_OWNED_DMA_BYTES);
  Status=Cpu->SetMemoryAttributes(Cpu,Allocation,YU_OWNED_DMA_BYTES,EFI_MEMORY_WC|EFI_MEMORY_XP);
  if(EFI_ERROR(Status)) goto fail;
  // Register before the first controller change; callbacks never allocate.
  Status=gBS->CreateEvent(EVT_SIGNAL_EXIT_BOOT_SERVICES,TPL_NOTIFY,OnExit,NULL,&ExitEvent);
  if(EFI_ERROR(Status)) goto fail;
  Status=gBS->CreateEventEx(EVT_NOTIFY_SIGNAL,TPL_NOTIFY,OnExit,NULL,&YupeiUfsAbortGuid,&AbortEvent);
  if(EFI_ERROR(Status)) goto fail;
  if(!LinkBefore(&Io) || !LinkExit(&Io) || !NopAllocate(&Io) || !NopRoute(&Io) ||
     !NopList(&Io) || !NopSubmit(&Io) || !ScanPowerReady(&Io) ||
     !ScanCommand(&Io,YU_SCSI_CAPACITY,0,0,8)) {Status=EFI_DEVICE_ERROR;goto fail;}
  volatile UINT8 *Data=(PUCHAR)Io.memory+0x4000+YU_UFS_DATA_OFFSET;
  if(YuGetBe32(Data+4)!=4096 || YuGetBe32(Data)==MAX_UINT32) {Status=EFI_UNSUPPORTED;goto fail;}
  Media.LastBlock=YuGetBe32(Data);Report[7]=(UINT32)(Media.LastBlock+1);Report[8]=(UINT32)((Media.LastBlock+1)>>32);
  if(Media.LastBlock!=30830591) {Status=EFI_UNSUPPORTED;goto fail;}
  Report[30]=TouchSetup();
  if(!Report[30]) {Status=EFI_DEVICE_ERROR;goto fail;}
  Status=gBS->InstallMultipleProtocolInterfaces(&Disk,&gEfiDevicePathProtocolGuid,&Path,&gEfiBlockIoProtocolGuid,&BlockIo,NULL);
  if(EFI_ERROR(Status)) goto fail;
  Status=gBS->CreateEventEx(EVT_NOTIFY_SIGNAL,TPL_CALLBACK,Connect,NULL,&gEfiEndOfDxeEventGroupGuid,&ConnectEvent);
  if(EFI_ERROR(Status)) goto fail;
  Report[3]=2;SaveReport();return EFI_SUCCESS;
fail:
  Report[4]=(UINT32)Status;Report[26]=Io.errors;
  // If installed, retain the image behind its protocol and registered callbacks.
  // A failure to quiesce forces reset rather than handing unsafe hardware to NT.
  if(!Stop()) {SaveReport();gRT->ResetSystem(EfiResetCold,Status,0,NULL);CpuDeadLoop();}
  Report[14]=1;SaveReport();
  if(ExitEvent || Disk) return EFI_SUCCESS;
  return Status;
}
