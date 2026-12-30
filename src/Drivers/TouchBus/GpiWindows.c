// SPDX-License-Identifier: BSD-2-Clause
// One fixed PnP SE4 controller. The passive lock serializes the no-cookie MMIO
// callbacks, request buffers, D0 exit and release for this hardware instance.
#include "GpiWindows.h"
#include "GpiResources.h"
#include "TouchDomain.h"
static int YuTouchActive(void);
#include "../Input/CaptureGate.h"
#include "../Input/InterruptTime.h"
#define YU_SPI_TRANSFERS 1U
#include "GpiWire.h"
#include "GpiSpbReport.h"
#include "Crc.h"
static unsigned SpanWord(const YuNopResult *r,unsigned start);
#define YU_SPI_BANK_TX_WORD SpanWord
#include "SpiDma.h"
#include "SpiClock.h"
#define Regions YuGpiRegions
static PVOID Maps[YU_GPI_REGION_COUNT];
static PVOID volatile Owner;
static KMUTEX Lock;
static struct {
    PVOID memory;
    // One waiter, serialized by Lock; no periodic timer or custom callback.
    PEX_TIMER delayTimer;
    YuDmaWord root;
    unsigned reads,writes,tableCrc;
    unsigned clockHeld,savedCount,spiRestore,powered,failed;
    unsigned saved[RTL_NUMBER_OF(yu_spi_config_offsets)];
    unsigned routed,bankSafe,bankActive,bankAfter;
    YuControlResult control;
    YuRingResult ring;
    YuNopResult nop;
    YuClockResult clock;
    YuGpiWireResult wire;
    YuGpiTxSpan tx;
    WDFIOTARGET captureTarget;
    YuPdcCaptureLink captureLink;
    unsigned gate[32];
} State;
#include "GpiRegisters.inc"
#include "TouchBootDma.h"
#include "TouchBootIrq.h"
#include "GpiWireRun.h"

static unsigned SpanWord(const YuNopResult *r,unsigned start) {
    if (r->boot_length!=State.tx.bytes) {State.failed=1;return 0;}
    return YuGpiSpanWord(&State.tx,start);
}
static unsigned ClockLoad(unsigned a) {unsigned v=0;return Read(a,&v)?~0U:v;}
static VOID ClockStore(unsigned a,unsigned v) {
    if (a==YU_GCC_VOTE+YU_GCC_VOTE_OFF) (void)Write(a,v);
}
static unsigned TablesCrc(void) {
    unsigned crc=~0U;
    for (unsigned i=0;i<0x3000;i++) crc=YuDataCrc(crc,((volatile UCHAR *)State.memory)[i]);
    return ~crc;
}
static unsigned TablesValid(void) {
    return YuOwnedDmaVerify(State.memory,State.root,YU_OWNED_DMA_BYTES) && TablesCrc()==State.tableCrc;
}
static void CloseCaptureLink(void) {
    if (State.captureLink.release) State.captureLink.release(State.captureLink.context);
    RtlZeroMemory(&State.captureLink,sizeof State.captureLink);
    if (State.captureTarget) {
        WdfIoTargetClose(State.captureTarget);WdfObjectDelete(State.captureTarget);State.captureTarget=NULL;
    }
}
static NTSTATUS OpenCaptureLink(WDFDEVICE owner) {
    if (State.captureLink.wait) return STATUS_SUCCESS;
    WDFIOTARGET target;NTSTATUS status=WdfIoTargetCreate(owner,WDF_NO_OBJECT_ATTRIBUTES,&target);
    if (!NT_SUCCESS(status)) return status;
    DECLARE_CONST_UNICODE_STRING(name,L"\\Device\\YupeiPdcIrqLab");
    WDF_IO_TARGET_OPEN_PARAMS params;
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&params,&name,GENERIC_READ|GENERIC_WRITE);
    params.ShareAccess=FILE_SHARE_READ|FILE_SHARE_WRITE;
    status=WdfIoTargetOpen(target,&params);
    if (NT_SUCCESS(status)) {
        unsigned input[2]={YU_PDC_CAPTURE_LINK_MAGIC,1};YuPdcCaptureLink link={0};ULONG_PTR bytes=0;
        WDF_MEMORY_DESCRIPTOR in,out;
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in,input,sizeof input);WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out,&link,sizeof link);
        WDF_REQUEST_SEND_OPTIONS options;WDF_REQUEST_SEND_OPTIONS_INIT(&options,WDF_REQUEST_SEND_OPTION_TIMEOUT);
        options.Timeout=WDF_REL_TIMEOUT_IN_SEC(1);
        status=WdfIoTargetSendInternalIoctlSynchronously(target,NULL,YU_PDC_CAPTURE_LINK_IOCTL,&in,&out,&options,&bytes);
        if (NT_SUCCESS(status) && (bytes!=sizeof link || link.size!=sizeof link || link.version!=1 ||
            !(link.nonce[0]|link.nonce[1]) || !link.context || !link.wait || !link.release)) status=STATUS_DATA_ERROR;
        if (NT_SUCCESS(status)) {
            State.captureTarget=target;State.captureLink=link;
            YuCaptureGateInitStream(State.gate,link.nonce[0],link.nonce[1]);
            return STATUS_SUCCESS;
        }
        WdfIoTargetClose(target);
    }
    WdfObjectDelete(target);return status;
}
static unsigned CaptureTicks(void *context) {(void)context;return (unsigned)YuInterruptTime();}
static unsigned CaptureReady(void *unused) {
    (void)unused;
    YuCaptureGateIo io={State.captureLink.context,State.captureLink.wait,CaptureTicks};
    return YuCaptureGateAdmit(&io,State.gate);
}
static unsigned LocalRead(unsigned a) {
    unsigned value;
    return a-YU_TOUCH_CB>0xffc || Read(a,&value)?~0U:value;
}
static YuDmaWord LocalRoot(void) {
    volatile ULONG64 *p=(volatile ULONG64 *)Reg(YU_TOUCH_CB+0x20,8);
    return p?READ_REGISTER_ULONG64(p):0;
}
static int LocalSwitch(YuDmaWord ttbr) {
    volatile ULONG64 *p=(volatile ULONG64 *)Reg(YU_TOUCH_CB+0x20,8);
    if(!p || (ttbr!=YU_TOUCH_TTBR(State.root) && ttbr!=YU_TOUCH_TTBR(YU_TOUCH_EMPTY))) return 0;
    Barrier();WRITE_REGISTER_ULONG64(p,ttbr);Barrier();
    return LocalRoot()==ttbr;
}
static int LocalSync(void) {
    volatile ULONG *asid=Reg(YU_TOUCH_CB+0x610,4),*sync=Reg(YU_TOUCH_CB+0x7f0,4);
    if(!asid || !sync) return 0;
    WRITE_REGISTER_ULONG(asid,81);WRITE_REGISTER_ULONG(sync,0);Barrier();
    for(unsigned i=0;i<20;i++) {
        if(!(LocalRead(YU_TOUCH_CB+0x7f4)&1)) return 1;
        Delay(1);
    }
    return 0;
}
static const YuTouchDomain Local={LocalRead,NULL,LocalRoot,LocalSwitch,LocalSync};
static int YuTouchActive(void) {
    return State.memory && State.routed && YuTouchBank(&Local,State.root);
}
static int ClientsIdle(void) {
    for(unsigned i=0;i<5;i++) {
        unsigned a=0xa10000+0x4000*i,tx,rx,ev;
        if(Read(a,&tx) || Read(a+0x80,&rx) || Read(a+0x1000,&ev) || tx || rx || ev) return 0;
    }
    return 1;
}
static unsigned Releasable(void) {
    return TablesValid() && State.bankSafe && State.control.safe && State.ring.safe &&
        State.nop.safe && !State.nop.spi_pin_mask && !State.nop.spi_pin_restore &&
        !State.clockHeld && !State.clock.restore && !State.spiRestore;
}
static NTSTATUS DownLocked(void) {
    if (!State.nop.safe || !State.control.safe || !State.ring.safe) return STATUS_DEVICE_BUSY;
    YuControlIo control={Read,Write,Delay};
    YuNopIo access={&control,Load,Store,Barrier};
    YuClockIo clock={ClockLoad,ClockStore,Delay};
    if (State.nop.spi_pin_mask && !YuSpiPinsRestore(&access,&State.nop)) return STATUS_DEVICE_BUSY;
    if (State.clockHeld) {
        for (unsigned count=State.savedCount;count;count--) {
            unsigned i=count-1,a=YU_SPI_PAGE+yu_spi_config_offsets[i],v=0;
            if (Read(a,&v) || (v!=State.saved[i] && (Write(a,State.saved[i]) || Read(a,&v) || v!=State.saved[i])))
                State.spiRestore|=1U<<i;
        }
        if (State.spiRestore) return STATUS_DEVICE_BUSY;
        YuClockRelease(&clock,&State.clock);
        if (State.clock.restore) return STATUS_DEVICE_BUSY;
        State.clockHeld=0;
    }
    if(!State.bankSafe) {
        if(!ClientsIdle() || !YuTouchSwitch(&Local,State.root,YU_TOUCH_EMPTY))
            return STATUS_DEVICE_BUSY;
        State.bankSafe=1;
        State.bankAfter=LocalRead(YU_TOUCH_CB);
    }
    Barrier();
    if (!Releasable()) return STATUS_DEVICE_BUSY;
    State.powered=0;
    CloseCaptureLink();
    return STATUS_SUCCESS;
}
static NTSTATUS UpLocked(void) {
    if (State.failed) return STATUS_DEVICE_HARDWARE_ERROR;
    if (State.powered) return STATUS_SUCCESS;
    if (!Releasable()) return STATUS_DEVICE_BUSY;
    if(!ClientsIdle() || !YuTouchBank(&Local,YU_TOUCH_EMPTY)) goto fail;
    State.bankSafe=0;
    if(!YuTouchSwitch(&Local,YU_TOUCH_EMPTY,State.root)) goto fail;
    State.bankActive=LocalRead(YU_TOUCH_CB);
    State.routed=1;
    YuClockIo clock={ClockLoad,ClockStore,Delay};
    unsigned long long frequency;
    __asm__ volatile("mrs %0, cntfrq_el0":"=r"(frequency));
    YuClockAcquire(&clock,(unsigned)frequency,&State.clock);
    if (State.clock.status) goto fail;
    State.clockHeld=1;State.savedCount=0;
    for (unsigned i=0;i<RTL_NUMBER_OF(yu_spi_config_offsets);i++) {
        if (Read(YU_SPI_PAGE+yu_spi_config_offsets[i],&State.saved[i])) goto fail;
        State.savedCount=i+1;
    }
    State.powered=1;return STATUS_SUCCESS;
fail:
    State.failed=1;(void)DownLocked();return STATUS_DEVICE_HARDWARE_ERROR;
}
static VOID Unmap(void) {
    // Called after lease users drain under Lock, or before any lease on failure.
    if (State.delayTimer) {ExDeleteTimer(State.delayTimer,TRUE,TRUE,NULL);State.delayTimer=NULL;}
    for (unsigned i=0;i<YU_GPI_REGION_COUNT;i++) if (Maps[i]) {
        MmUnmapIoSpace(Maps[i],Regions[i].size);Maps[i]=NULL;
    }
    if (State.memory) {MmFreeContiguousMemory(State.memory);State.memory=NULL;}
}
NTSTATUS YuGpiPrepare(WDFDEVICE owner,WDFCMRESLIST raw,WDFCMRESLIST translated) {
    if (KeGetCurrentIrql()!=PASSIVE_LEVEL || !owner) return STATUS_INVALID_DEVICE_STATE;
    if (InterlockedCompareExchangePointer(&Owner,owner,NULL)) return STATUS_DEVICE_BUSY;
    KeInitializeMutex(&Lock,0);RtlZeroMemory(&State,sizeof State);
    State.bankSafe=State.control.safe=State.ring.safe=State.nop.safe=1;
    unsigned found=0;
    NTSTATUS status=STATUS_DEVICE_CONFIGURATION_ERROR;
    for (unsigned k=0;k<WdfCmResourceListGetCount(translated);k++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d=WdfCmResourceListGetDescriptor(translated,k);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(raw,k);
        if (!d || !r || d->Type!=CmResourceTypeMemory || r->Type!=CmResourceTypeMemory ||
            d->ShareDisposition==CmResourceShareShared ||
            d->u.Memory.Start.QuadPart!=r->u.Memory.Start.QuadPart || d->u.Memory.Length!=r->u.Memory.Length ||
            (d->Flags&CM_RESOURCE_MEMORY_WRITE_ONLY)) goto fail;
        unsigned ro=!!(d->Flags&CM_RESOURCE_MEMORY_READ_ONLY);
        if (!!(r->Flags&CM_RESOURCE_MEMORY_READ_ONLY)!=ro) goto fail;
        unsigned i=YuGpiRegionIndex(d->u.Memory.Start.QuadPart,d->u.Memory.Length,ro);
        if (i==YU_GPI_REGION_COUNT || (found&(1U<<i))) goto fail;
        found|=1U<<i;
    }
    if (found!=(1U<<YU_GPI_REGION_COUNT)-1) goto fail;
    State.delayTimer=ExAllocateTimer(NULL,NULL,EX_TIMER_HIGH_RESOLUTION);
    status=STATUS_INSUFFICIENT_RESOURCES;if (!State.delayTimer) goto fail;
    PHYSICAL_ADDRESS low,high,boundary;
    low.QuadPart=0x8c0000000ULL;high.QuadPart=0x9efffffffULL;boundary.QuadPart=0;
    State.memory=MmAllocateContiguousNodeMemory(YU_OWNED_DMA_BYTES,low,high,boundary,
        PAGE_READWRITE|PAGE_NOCACHE,MM_ANY_NODE_OK);
    status=STATUS_INSUFFICIENT_RESOURCES;
    if (!State.memory) goto fail;
    State.root=MmGetPhysicalAddress(State.memory).QuadPart;
    if (!YuOwnedDmaBuild(State.memory,State.root,YU_OWNED_DMA_BYTES)) {status=STATUS_DATA_ERROR;goto fail;}
    Barrier();State.tableCrc=TablesCrc();
    if (!TablesValid()) {status=STATUS_DATA_ERROR;goto fail;}
    for (unsigned i=0;i<YU_GPI_REGION_COUNT;i++) {
        PHYSICAL_ADDRESS p;p.QuadPart=Regions[i].base;
        Maps[i]=MmMapIoSpaceEx(p,Regions[i].size,(Regions[i].read_only?PAGE_READONLY:PAGE_READWRITE)|PAGE_NOCACHE);
        if (!Maps[i]) goto fail;
    }
    return STATUS_SUCCESS;
fail:
    Unmap();InterlockedExchangePointer(&Owner,NULL);return status;
}
NTSTATUS YuGpiTransfer(WDFDEVICE owner,const UCHAR *tx,UCHAR *rx,ULONG bytes) {
    if (Owner!=owner || KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    if (!tx || bytes<2 || bytes>YU_GPI_MAX_WIRE) return STATUS_INVALID_BUFFER_SIZE;
    KeWaitForSingleObject(&Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=UpLocked();
    if (NT_SUCCESS(status) && bytes==5450) {
        status=OpenCaptureLink(owner);
        if (!NT_SUCCESS(status)) {State.failed=1;(void)DownLocked();}
    }
    if (NT_SUCCESS(status)) {
        YuControlIo control={Read,Write,Delay};
        YuNopIo access={&control,Load,Store,Barrier};
        YuGpiWireIo io={&access,State.memory,State.root,&State.control,&State.ring};
        io.capture_ready=CaptureReady;
        State.tx.data=tx;State.tx.bytes=bytes;
        // A previous failed lease is latched; its state is never zeroed/reused.
        if (!State.nop.safe || !State.control.safe || !State.ring.safe ||
            !YuGpiWireExchange(&io,&State.wire,&State.nop,8,bytes)) {
            State.failed=1;status=STATUS_IO_DEVICE_ERROR;(void)DownLocked();
        } else if (rx) {
            for (unsigned i=0;i<bytes;i++) {
                unsigned v=0;
                if (Load(YU_BOOT_RX_WORD+i/4,&v)) {State.failed=1;status=STATUS_DATA_ERROR;break;}
                rx[i]=(UCHAR)(v>>(8*(i&3)));
            }
        }
        State.tx.data=NULL;State.tx.bytes=0;
    }
    KeReleaseMutex(&Lock,FALSE);return status;
}
NTSTATUS YuGpiPowerDown(WDFDEVICE owner) {
    if (Owner!=owner) return STATUS_SUCCESS;
    if (KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=DownLocked();KeReleaseMutex(&Lock,FALSE);return status;
}
NTSTATUS YuGpiRelease(WDFDEVICE owner) {
    if (Owner!=owner) return STATUS_SUCCESS;
    if (KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=DownLocked();
    // Uncertain hardware keeps its noncached DMA allocation and mappings.
    if (NT_SUCCESS(status)) Unmap();
    KeReleaseMutex(&Lock,FALSE);
    if (NT_SUCCESS(status)) InterlockedExchangePointer(&Owner,NULL);
    return status;
}
NTSTATUS YuGpiFinish(WDFDEVICE owner,const unsigned nonce[2],unsigned w[96]) {
    if (Owner!=owner || KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=DownLocked();
    RtlZeroMemory(w,384);
    w[0]=0x50425359U;w[1]=1;w[2]=384;w[5]=nonce[0];w[6]=nonce[1];
    unsigned tables=TablesValid(),safe=Releasable();
    w[3]=State.control.status|State.ring.status|State.nop.status|
        (tables?0:0x10000)|(State.nop.event_captured?0:0x20000)|(State.failed?0x400000:0)|
        (State.clock.status?0x40000:0)|(State.clock.restore?0x80000:0)|(State.spiRestore?0x100000:0);
    w[4]=State.routed|(State.nop.event_captured<<1)|(safe<<2)|(tables<<3);w[7]=!safe;
    w[8]=(unsigned)State.root;w[9]=(unsigned)(State.root>>32);w[10]=YU_OWNED_DMA_BYTES;w[11]=State.tableCrc;w[12]=tables;
    w[15]=State.bankSafe;
    w[18]=State.bankActive;w[19]=State.bankAfter;
    w[20]=State.control.status;w[21]=State.control.phase;w[22]=State.control.safe;
    w[23]=State.control.allocated;w[24]=State.control.released;w[25]=State.control.cleanup;w[26]=State.spiRestore;
    w[27]=State.ring.status;w[28]=State.ring.phase;w[29]=State.ring.safe;w[30]=State.ring.configured;w[31]=State.ring.restored;
    w[32]=State.nop.status;w[33]=State.nop.phase;w[34]=State.nop.safe;w[35]=State.nop.started;w[36]=State.nop.reset;w[37]=State.nop.cleanup;
    w[38]=State.nop.guards_bad;w[39]=State.nop.memory_bad;w[40]=State.nop.timeouts;
    for (unsigned i=0;i<4;i++) w[41+i]=State.nop.event[i];
    w[45]=State.nop.rp_before;w[46]=State.nop.rp_after;w[47]=State.nop.wp_after;w[48]=State.nop.rx_rp;w[49]=State.nop.ev_rp;w[50]=State.nop.event_captured;
    w[51]=State.control.intset[0];w[52]=State.control.intset[2];
    w[59]=State.clock.status;w[60]=State.writes;w[61]=State.reads;w[62]=State.clock.restore;
    w[67]=State.wire.cycles;w[72]=State.nop.boot_crc;w[76]=State.wire.remaining;
    w[79]=State.bankSafe;
    w[80]=State.nop.spi_pin_mask;w[81]=State.nop.spi_pin_restore;w[89]=State.wire.wire_bytes;
    w[95]=YuGpiSpbCrc(w);
    KeReleaseMutex(&Lock,FALSE);return status;
}
NTSTATUS YuGpiCaptureReport(WDFDEVICE owner,const unsigned nonce[2],unsigned w[32]) {
    if (Owner!=owner || KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&Lock,Executive,KernelMode,FALSE,NULL);
    NTSTATUS status=STATUS_SUCCESS;
    if (!State.gate[0]) {YuCaptureGateInit(w,nonce[0],nonce[1]);w[3]=16;}
    else if (State.gate[4]!=nonce[0] || State.gate[5]!=nonce[1]) status=STATUS_INVALID_PARAMETER;
    else RtlCopyMemory(w,State.gate,sizeof State.gate);
    if (NT_SUCCESS(status)) w[31]=YuCaptureGateCrc(w);
    KeReleaseMutex(&Lock,FALSE);return status;
}
