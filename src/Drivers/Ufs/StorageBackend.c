// SPDX-License-Identifier: MIT
// Physical UFS backend. Writes require the immutable, validated partition window.
#include "StorageTransport.h"
#include "StorageDma.h"
#include "UfsController.h"
#include "StorageDomain.h"
#include "StorageBuffer.h"
enum {Idle,Submitting,Inflight,Polling,Stopping,Stopped,Fault,Completing};
typedef struct {
    Nop io;
    volatile LONG state;
    PSCSI_REQUEST_BLOCK pending;
    PVOID target;
    enum YuStorageAction action;
    ULONGLONG deadline;
    ULONG reads,completed,stops,detaches;
    ULONG bytes,worker_completions,timer_completions;
    PVOID workers[2];
} Backend;
C_ASSERT(sizeof(Backend)<=sizeof(((YuStorageAdapter *)0)->state));
static Backend *B(YuStorageAdapter *a) {return (Backend *)a->state;}
PVOID YuStorageBuffer(YuStorageAdapter *a,PSCSI_REQUEST_BLOCK s,ULONG bytes) {
    if(!bytes || bytes>s->DataTransferLength) return NULL;
    if(s->Function==SRB_FUNCTION_EXECUTE_SCSI && s->Cdb[0]!=0x28 && s->Cdb[0]!=0x88 &&
        s->Cdb[0]!=0x2a && s->Cdb[0]!=0x8a) return s->DataBuffer;
    PVOID mapped=NULL;PMDL mdl=NULL;uint32_t offset=0;
    // MapBuffers excludes READ, avoiding RaidXrbSetDataBufferAddress's DMA
    // SGL-to-MDL conversion. Preserve the current split SRB's byte offset.
    if(StorPortGetOriginalMdl(a,s,(PVOID *)&mdl)!=STOR_STATUS_SUCCESS || !mdl ||
       StorPortGetSystemAddress(a,s,&mapped)!=STOR_STATUS_SUCCESS || !mapped) {
        return NULL;
    }
    // With READ mapping disabled the port can suppress DataBuffer entirely.
    // GetSystemAddress is then the SRB's system view; an MDL may also lock
    // trailing bytes beyond the current transfer, which are never touched.
    if(!s->DataBuffer && MmGetMdlByteCount(mdl)>=s->DataTransferLength) offset=0;
    else if(!YuStorageBufferOffset((uintptr_t)s->DataBuffer,(uintptr_t)MmGetMdlVirtualAddress(mdl),
           (uintptr_t)mapped,MmGetMdlByteCount(mdl),bytes,&offset)) {
        return NULL;
    }
    return (PUCHAR)mapped+offset;
}
static VOID CleanCpu(PVOID target,ULONG bytes) {
    // Clean the exact system mapping written by this CPU. The DMA adapter's
    // original MDL can describe a different alias or bounce view. _CCA=0 lets
    // the port invalidate data at completion, so a barrier alone loses stores.
    ULONG_PTR ctr=0;__asm__ volatile("mrs %0, ctr_el0":"=r"(ctr));
    ULONG_PTR line=(ULONG_PTR)4<<((ctr>>16)&15),end=(ULONG_PTR)target+bytes;
    for(ULONG_PTR p=(ULONG_PTR)target&~(line-1);p<end;p+=line)
        __asm__ volatile("dc cvac, %0"::"r"(p):"memory");
    __asm__ volatile("dsb sy":::"memory");
}
VOID YuStoragePublish(YuStorageAdapter *a,PSCSI_REQUEST_BLOCK s,PVOID target,ULONG bytes) {
    PMDL mdl=NULL;PVOID mapped=NULL;
    StorPortGetOriginalMdl(a,s,(PVOID *)&mdl);
    if(mdl) StorPortGetSystemAddress(a,s,&mapped);
    // The port's DMA view and the original buffered IRP can be distinct cache
    // aliases of the same RAM. Publish CPU replies to both views before the
    // port retires its DMA mapping and the I/O manager copies the reply out.
    CleanCpu(target,bytes);
    if(mapped && mapped!=target && MmGetMdlByteCount(mdl)>=bytes &&
       (s->Function==SRB_FUNCTION_EXECUTE_SCSI && s->Cdb[0]!=0x28 && s->Cdb[0]!=0x88)) {
        StorPortMoveMemory(mapped,target,bytes);
        CleanCpu(mapped,bytes);
    }
}
static VOID Finish(YuStorageAdapter *a,PSCSI_REQUEST_BLOCK s,UCHAR status) {
    s->SrbStatus=status;
    if(status!=SRB_STATUS_SUCCESS) s->DataTransferLength=0;
    StorPortNotification(RequestComplete,a,s);
}
static VOID Put(Nop *c,unsigned region,unsigned offset,ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(c->maps[region]+offset),value);Barrier();
}
static BOOLEAN Equals(Nop *c,unsigned region,unsigned offset,ULONG value) {
    Put(c,region,offset,value);
    ULONG ignored=region==CB82 && offset==0x10?0x60u:0;
    return !((R(c,region,offset)^value)&~ignored);
}
// DIRQL-safe bounded wait; no scheduler/clock-tick dependence during stop.
static BOOLEAN ShortWait(Nop *c,unsigned region,unsigned offset,ULONG mask,ULONG wanted) {
    for(unsigned i=0;i<2000;i++) {
        if((R(c,region,offset)&mask)==wanted) return TRUE;
        StorPortStallExecution(5);
    }
    return FALSE;
}
static int DomainSet(void *context,unsigned region,unsigned offset,uint32_t value) {
    return Equals(context,region,offset,value);
}
static int DomainTtbr(void *context,uint64_t value) {
    Nop *c=context;WRITE_REGISTER_ULONG64((PULONG64)(c->maps[CB82]+0x20),value);Barrier();
    return R64(c)==value;
}
static int DomainDrain(void *context) {
    Nop *c=context;Put(c,CB82,0x610,82);Put(c,CB82,0x7f0,0);
    return ShortWait(c,CB82,0x7f4,1,0);
}
ULONG YuStorageFind(YuStorageAdapter *a,PPORT_CONFIGURATION_INFORMATION config) {
    Backend *b=B(a);Nop *c=&b->io;
    if(config->NumberOfAccessRanges!=REGIONS || !config->AccessRanges) return SP_RETURN_BAD_CONFIG;
    unsigned matched=0;
    for(unsigned i=0;i<REGIONS;i++) {
        PACCESS_RANGE r=&(*config->AccessRanges)[i];
        unsigned j=0;
        for(;j<REGIONS;j++) if(r->RangeStart.QuadPart==Bases[j] && r->RangeLength==Sizes[j]) break;
        if(j==REGIONS || r->RangeInMemory!=TRUE || (matched&(1u<<j))) return SP_RETURN_BAD_CONFIG;
        matched|=1u<<j;
    }
    config->Master=TRUE;config->Dma64BitAddresses=SCSI_DMA64_MINIPORT_FULL64BIT_SUPPORTED;
    config->MaximumTransferLength=YU_STORAGE_MAX_TRANSFER;config->NumberOfPhysicalBreaks=YU_STORAGE_BREAKS;
    config->NumberOfBuses=1;config->MaximumNumberOfTargets=1;config->MaximumNumberOfLogicalUnits=6;
    // This allocation belongs to Storport and survives stop/restart. It is not
    // leaked private RAM, and must never be freed using MmFreeContiguousMemory.
    PVOID allocation=StorPortGetUncachedExtension(a,config,YU_OWNED_DMA_BYTES+4095);
    if(!allocation) return SP_RETURN_ERROR;
    c->memory=(PVOID)(((ULONG_PTR)allocation+4095)&~(ULONG_PTR)4095);
    c->root=MmGetPhysicalAddress(c->memory).QuadPart;
    if(!YuOwnedDmaGeometry(c->root,YU_OWNED_DMA_BYTES)) return SP_RETURN_BAD_CONFIG;
    // Check actual CPU physical contiguity, not a possibly translated DMA address.
    for(unsigned i=0;i<YU_OWNED_DMA_BYTES;i+=4096) {
        if(MmGetPhysicalAddress((PUCHAR)c->memory+i).QuadPart!=c->root+i) return SP_RETURN_BAD_CONFIG;
    }
    for(unsigned i=0;i<REGIONS;i++) {
        PHYSICAL_ADDRESS p;p.QuadPart=Bases[i];
        c->maps[i]=StorPortGetDeviceBase(a,config->AdapterInterfaceType,config->SystemIoBusNumber,p,Sizes[i],FALSE);
        if(!c->maps[i]) {
            for(unsigned j=0;j<i;j++) {StorPortFreeDeviceBase(a,c->maps[j]);c->maps[j]=NULL;}
            return SP_RETURN_ERROR;
        }
    }
    if(!Preflight(c)) return SP_RETURN_ERROR;
    // Mask while still in FindAdapter, before Storport connects GSI297.
    Put(c,HCI,0x24,0);c->ie=0;
    b->state=Stopped;a->backend=b;return SP_RETURN_FOUND;
}
BOOLEAN YuStorageInterrupt(YuStorageAdapter *a) {
    Backend *b=B(a);Nop *c=&b->io;
    if(!a->backend || !c->maps[HCI]) {return FALSE;}
    ULONG is=READ_REGISTER_ULONG((PULONG)(c->maps[HCI]+0x20));
    ULONG ie=READ_REGISTER_ULONG((PULONG)(c->maps[HCI]+0x24));
    if(is&ie) {WRITE_REGISTER_ULONG((PULONG)(c->maps[HCI]+0x24),0);return TRUE;}
    return FALSE;
}
BOOLEAN YuStorageAcquire(YuStorageAdapter *a) {
    Backend *b=B(a);Nop *c=&b->io;
    NopInit(c,1,0);c->mode=6;
    if(!c->saved ||
       !LinkBefore(c) || !LinkExit(c) ||
       !NopAllocate(c) || !NopRoute(c) ||
       !NopList(c) || !NopSubmit(c) ||
       !ScanDiscover(c)) {
        InterlockedExchange(&a->stopping,1);
        b->state=Fault;
        for(unsigned lun=0;lun<6;lun++) a->blocks[lun]=0;
        // No LUN is exposed; port-owned RAM stays alive until orderly removal.
        (void)YuStorageStop(a);
        return TRUE;
    }
    // Alternate workers: RequestComplete may dispatch before the previous
    // callback has returned. The port timer covers queue failures/starvation.
    for(unsigned i=0;i<2;i++) {
        if(!b->workers[i] && StorPortInitializeWorker(a,&b->workers[i])!=STOR_STATUS_SUCCESS)
            b->workers[i]=NULL;
    }
    for(unsigned lun=0;lun<6;lun++) a->blocks[lun]=c->report[104+2*lun];
    InterlockedExchange(&b->state,Idle);
    InterlockedExchange(&a->stopping,0);
    // The initial bus scan follows successful passive initialization.
    return TRUE;
}
BOOLEAN YuStorageFreeWorkers(YuStorageAdapter *a) {
    Backend *b=B(a);
    for(unsigned i=0;i<2;i++) {
        if(!b->workers[i]) continue;
        if(StorPortFreeWorker(a,b->workers[i])!=STOR_STATUS_SUCCESS) return FALSE;
        b->workers[i]=NULL;
    }
    return TRUE;
}
static BOOLEAN TransferReady(Backend *b,ULONG bytes) {
    Nop *c=&b->io;
    // CB82 is exclusively owned for the adapter lifetime. Audit all 133
    // routes and the complete tables on acquisition, every 256 commands and
    // at teardown. Recheck the live route and all used descriptors every I/O.
    if(!(b->reads&255)) return ScanReady(c);
    return YuStorageMappings(c->memory,c->root,bytes) &&
        R(c,GR,0x800)==c->smr && R(c,GR,0xc00)==0x352 &&
        R(c,CB82,0)==c->active && R64(c)==(c->root|((YuDmaWord)82<<48)) &&
        R(c,HCI,0x50)==YU_UFS_LIST_IOVA && !R(c,HCI,0x54) &&
        R(c,HCI,0x60)==1 && !R(c,HCI,0x24) && !R(c,HCI,0x58) &&
        !R(c,HCI,0x78) && !R(c,HCI,0x80);
}
static VOID PollWorker(PVOID extension,PVOID context,PVOID worker);
static VOID YuStorageCompleteNow(YuStorageAdapter *a) {
    Backend *b=B(a);Nop *c=&b->io;
    Barrier();volatile UCHAR *dma=(PUCHAR)c->memory+0x4000,*reply=dma+YU_UFS_RESPONSE_OFFSET;
    PSCSI_REQUEST_BLOCK s=b->pending;UCHAR status=SRB_STATUS_ERROR;
    if(s) s->ScsiStatus=0;
    if(s && !(((volatile ULONG *)dma)[2]&255) && (reply[0]&63)==0x21 &&
       reply[2]==s->Lun && !reply[3] && !reply[6] && !reply[7] &&
       !(reply[1]&0x60) && !YuGetBe32(reply+12) && YuStorageMappings(c->memory,c->root,b->bytes) &&
       !(R(c,CB82,0x58)&~0x600u) && !R(c,GR,0x48)) {
        if(b->action==YuStorageRead) {
            StorPortMoveMemory(b->target,(PVOID)(dma+YU_UFS_DATA_OFFSET),b->bytes);
            YuStoragePublish(a,s,b->target,b->bytes);
        }
        s->DataTransferLength=b->bytes;
        s->ScsiStatus=0;status=SRB_STATUS_SUCCESS;
    } else if(s && reply[7]==2 && ((reply[0]&63)==0x21) && reply[2]==s->Lun && !reply[3] &&
              reply[6]==1 && !(((volatile ULONG *)dma)[2]&255) && YuStorageMappings(c->memory,c->root,b->bytes) &&
              !(R(c,CB82,0x58)&~0x600u) && !R(c,GR,0x48)) {
        unsigned length=(unsigned)reply[32]<<8|reply[33];
        if(length<=18 && length && s->SenseInfoBuffer && s->SenseInfoBufferLength>=length) {
            StorPortMoveMemory(s->SenseInfoBuffer,(PVOID)(reply+34),length);
            s->ScsiStatus=2;status|=SRB_STATUS_AUTOSENSE_VALID;
        }
    }
    Put(c,HCI,0x20,1);
    b->pending=NULL;b->target=NULL;b->completed++;
    // Release our single slot before returning the SRB: RequestComplete can
    // immediately dispatch the next request. Do not modify backend ownership
    // after that notification, as it may already belong to the next READ.
    InterlockedExchange(&b->state,Idle);
    if(s) Finish(a,s,status); // SRB may be freed here. Never touch it again.
}
BOOLEAN YuStorageQueueRequest(YuStorageAdapter *a,PSCSI_REQUEST_BLOCK s) {
    Backend *b=B(a);Nop *c=&b->io;
    if(s->Lun>=6) {s->SrbStatus=SRB_STATUS_INVALID_REQUEST;return FALSE;}
    if(InterlockedCompareExchange(&b->state,Submitting,Idle)!=Idle) return FALSE;
    if(a->stopping || !TransferReady(b,s->DataTransferLength)) {s->SrbStatus=SRB_STATUS_NO_DEVICE;InterlockedExchange(&b->state,Fault);return FALSE;}
    unsigned flush=s->Function==SRB_FUNCTION_FLUSH || s->Function==SRB_FUNCTION_SHUTDOWN;
    YuStorageRequest r=flush?YuStorageFlushRequest(&YuStorageWriteWindow,s->Lun,a->blocks[s->Lun]):
        YuStorageDecode(s->Cdb,s->CdbLength,s->Lun,a->blocks[s->Lun],s->DataTransferLength,
            !!(s->SrbFlags&SRB_FLAGS_DATA_IN),!!(s->SrbFlags&SRB_FLAGS_DATA_OUT));
    PVOID target=r.bytes?YuStorageBuffer(a,s,r.bytes):NULL;
    if(r.bytes && !target) {
        s->SrbStatus=SRB_STATUS_INVALID_REQUEST;
        InterlockedExchange(&b->state,Idle);return FALSE;
    }
    volatile UCHAR *dma=(PUCHAR)c->memory+0x4000;
    // Revalidate at the final DMA boundary. Force FUA on every write: MODE SENSE
    // advertises no volatile write cache, including when Windows omits FUA.
    if(!YuStoragePacketBuild(dma,s->Lun,a->blocks[s->Lun],&YuStorageWriteWindow,r,
            r.action==YuStorageSync?0x91:s->Cdb[0],1)) {
        s->SrbStatus=SRB_STATUS_INVALID_REQUEST;
        InterlockedExchange(&b->state,Idle);return FALSE;
    }
    if(R(c,HCI,0x20)&1) Put(c,HCI,0x20,1);
    if(r.action==YuStorageWrite) StorPortMoveMemory((PVOID)(dma+YU_UFS_DATA_OFFSET),target,r.bytes);
    b->pending=s;b->target=target;b->action=r.action;b->bytes=r.bytes;
    // READ can retain an originating user VA even when a system mapping exists.
    // Never dereference a user VA from the timer/DPC completion context.
    b->deadline=KeQueryInterruptTime()+20000000ULL;b->reads++;
    PVOID worker=b->workers[b->reads&1];
    StorPortBusy(a,1);
    Barrier();Put(c,HCI,0x58,1);
    InterlockedExchange(&b->state,Inflight);
    // A worker pool can itself be waiting for paging I/O. Always arm a
    // one-shot rescue timer. Both callbacks must claim the live slot first.
    StorPortNotification(RequestTimerCall,a,YuStorageTimer,1000);
    if(worker) StorPortQueueWorkItem(a,PollWorker,worker,NULL);
    return TRUE;
}
static VOID PollSlot(YuStorageAdapter *a,BOOLEAN passive) {
    Backend *b=B(a);Nop *c=&b->io;
    if(InterlockedCompareExchange(&b->state,Polling,Inflight)!=Inflight) return;
    // A late worker or timer may service a newer SRB. Never use cached SRB
    // pointers or assume completion until the current doorbell has cleared.
    unsigned remaining=passive?400:0;
    while(R(c,HCI,0x58)&1) {
        if(remaining) {
            --remaining;
            StorPortStallExecution(5);
            continue;
        }
        if(KeQueryInterruptTime()>=b->deadline) {
            InterlockedExchange(&a->stopping,1);InterlockedExchange(&b->state,Fault);
            YuStorageStop(a);return;
        }
        InterlockedExchange(&b->state,Inflight);
        StorPortNotification(RequestTimerCall,a,YuStorageTimer,1000);return;
    }
    if(passive) b->worker_completions++;
    else b->timer_completions++;
    YuStorageCompleteNow(a);
}
static VOID PollWorker(PVOID extension,PVOID context,PVOID worker) {
    (void)context;(void)worker;
    PollSlot(extension,TRUE);
}
VOID YuStorageTimer(PVOID extension) {
    PollSlot(extension,FALSE);
}
BOOLEAN YuStorageStop(YuStorageAdapter *a) {
    Backend *b=B(a);Nop *c=&b->io;LONG old;
    InterlockedExchange(&a->stopping,1);
    do {
        old=InterlockedCompareExchange(&b->state,0,0);
        if(old==Stopped) {
            StorPortNotification(RequestTimerCall,a,YuStorageTimer,0);return TRUE;
        }
        if(old==Submitting || old==Polling || old==Stopping || old==Completing) return FALSE;
    } while(InterlockedCompareExchange(&b->state,Stopping,old)!=old);
    // Cancel the legacy port timer before the adapter can be removed. Stopping
    // prevents a pending callback from claiming a new transfer or rearming it.
    StorPortNotification(RequestTimerCall,a,YuStorageTimer,0);
    if(!c->saved || !c->dirty) goto stopped;
    if(!Tables(c) || !RouteExclusive(c) || R64(c)!=(c->root|((YuDmaWord)82<<48))) goto fault;
    Put(c,HCI,0x24,0);
    if(!Equals(c,HCI,0x60,0) ||
       !ShortWait(c,HCI,0x60,1,0) || R(c,HCI,0x58) || R(c,HCI,0x78)) goto fault;
    if(R(c,HCI,0x20)&1) Put(c,HCI,0x20,1);
    // Isolate this stream before disabling the bank. Crucially, drain ASID 82
    // while the private configuration is still installed, before restoring CBAR.
    YuStorageDomainSaved saved={c->sctlr,c->active,c->tcr2,c->tcr,c->mair,c->cbar,c->cba2r,c->route,c->lo,c->hi,c->ttbr};
    YuStorageDomainOps ops={c,DomainSet,DomainTtbr,DomainDrain};
    if(!YuStorageDomainDetach(&ops,&saved)) goto fault;
    if(R(c,CB82,0) || R64(c) || R(c,GR,0xc00)!=c->route ||
       R(c,GR,0x1148)!=0x1f300 || R(c,GR,0x1948)!=1 ||
       R(c,HCI,0x60) || R(c,HCI,0x58) || R(c,HCI,0x78)) goto fault;
    // Leave UTRL stopped and interrupts masked. Restoring bootloader RUN here
    // would hand an unowned old list back to live hardware during Windows stop.
    c->dirty=0;b->detaches++;
stopped:;
    PSCSI_REQUEST_BLOCK s=b->pending;b->pending=NULL;b->target=NULL;b->stops++;
    InterlockedExchange(&b->state,Stopped);
    if(s) Finish(a,s,SRB_STATUS_BUS_RESET);
    return TRUE;
fault:
    InterlockedExchange(&b->state,Fault);return FALSE;
}
BOOLEAN YuStorageRestart(YuStorageAdapter *a) {
    Backend *b=B(a);Nop *c=&b->io;
    if(InterlockedCompareExchange(&b->state,Stopping,Stopped)!=Stopped || !c->saved || c->dirty) return FALSE;
    // Reuse the same port-owned memory and active physical link, without sleeps.
    if(!Tables(c) || !RouteExclusive(c) || R(c,GR,0xc00)!=c->route ||
       R(c,CB82,0) || R64(c) || R(c,GR,0x1148)!=0x1f300 || R(c,GR,0x1948)!=1 || R(c,HCI,0x60) || R(c,HCI,0x58) ||
       R(c,HCI,0x78) || (R(c,HCI,0x30)&15)!=15) goto fault;
    c->dirty=1;
    if(!Equals(c,GR,0x1948,1) || !Equals(c,GR,0x1148,0x1f300) ||
       !Equals(c,CB82,0x10,YU_DMA_TCR2) || !Equals(c,CB82,0x30,YU_DMA_TCR) ||
       !Equals(c,CB82,0x38,YU_DMA_MAIR0)) goto fault;
    WRITE_REGISTER_ULONG64((PULONG64)(c->maps[CB82]+0x20),c->root|((YuDmaWord)82<<48));Barrier();
    Put(c,CB82,0x610,82);Put(c,CB82,0x7f0,0);
    if(!ShortWait(c,CB82,0x7f4,1,0) || !Equals(c,CB82,0,c->active) ||
       !Equals(c,GR,0xc00,0x352) || !Equals(c,HCI,0x50,YU_UFS_LIST_IOVA) ||
       !Equals(c,HCI,0x54,0) || !Equals(c,HCI,0x60,1)) goto fault;
    InterlockedExchange(&b->state,Idle);InterlockedExchange(&a->stopping,0);return TRUE;
fault:
    InterlockedExchange(&b->state,Fault);return FALSE;
}
