// SPDX-License-Identifier: BSD-2-Clause
// NT36532 VHF client. One SPI connection and direct PDC owner.
#include <ntddk.h>
#include <wdf.h>
#include <reshub.h>
#include <spb.h>
#include <vhf.h>
#include "VhfTrack.h"
#include "../Input/InterruptTime.h"
#include "../Input/PdcIrqLease.h"
#include "../Input/PdcCaptureLink.h"
#include "../Input/CaptureGate.h"
#include "../TouchBus/Board.h"
#include "../TouchBus/GpiWindows.h"
#include "../TouchBus/GpiSpbReport.h"
#include "../TouchBus/BootBankView.h"
#include "../TouchBus/SpiTouchProgram.h"
#include "yupei_boot_bank.h"

typedef struct {
    WDFDEVICE device;WDFINTERRUPT interrupt;WDFWORKITEM initWork,readWork;
    WDFIOTARGET spi;VHFHANDLE vhf;LARGE_INTEGER connection;PUCHAR maps[4],lcd;
    KMUTEX operation,stopLock;KSPIN_LOCK schedule;
    YuPdcIrqLease lease;YuBootBankView bank;YuVhfTrack track;
    volatile LONG frozen,connected,stopping,ready,queued,isrs,high,dpcs,workers;
    volatile LONG sequence,linkRefs,enableCalls,disableCalls,featureGets;
    ULONG tick,input,lastAdmitted,served;
    unsigned nonce[2],begun,stopped,open,phase,errors;
    unsigned done,sram,fw,poll,wireCalls,bootFrames,admissions,maxLatency,retries,lastWait;
    unsigned maxWireUs,maxFrameUs;
    NTSTATUS initStatus,createStatus,startStatus,stopStatus,spiStatus;
    unsigned spiReport[96],gate[32];UCHAR tx[YU_GPI_MAX_WIRE],rx[YU_GPI_MAX_WIRE];
} Touch;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(Touch,Ctx)
static struct {KMUTEX lock;Touch *owner;WDFDEVICE control;} CaptureLink;
static const YuPdcRegion Regions[]={{YU_PDC_CFG,4},{YU_PDC_AUX,4},{YU_PDC_VERSION,4},{YU_PDC_GPIO,0x1000}};
static ULONG Atomic(volatile LONG *p) {return (ULONG)InterlockedCompareExchange(p,0,0);}
static void Delay(unsigned ms) {LARGE_INTEGER t;t.QuadPart=-(LONGLONG)ms*10000;KeDelayExecutionThread(KernelMode,FALSE,&t);}
static void Lock(KMUTEX *lock) {KeWaitForSingleObject(lock,Executive,KernelMode,FALSE,NULL);}
static void Unlock(KMUTEX *lock) {KeReleaseMutex(lock,FALSE);}
static int Read(void *context,unsigned address,unsigned *value) {
    Touch *c=context;if (!YuPdcCanRead(address)) return 1;
    for (unsigned i=0;i<4;i++) {
        unsigned off=address-Regions[i].base;
        if (c->maps[i] && off<=Regions[i].size-4) {*value=READ_REGISTER_ULONG((volatile ULONG *)(c->maps[i]+off));return 0;}
    }
    return 1;
}
static int Write(void *context,unsigned address,unsigned value) {
    Touch *c=context;unsigned before=0,i,off=0;
    if (address==YU_PDC_CFG) {if (value!=4 && value!=6 && value!=14) return 1;i=0;}
    else if (address==YU_PDC_AUX) {if (Read(c,address,&before) || ((before^value)&~YU_PDC_IRQ_AUX_BIT)) return 1;i=1;}
    else if (address==YU_PDC_GPIO+8) {
        if (Read(c,address,&before) || ((before^value)&~YU_PDC_GPIO_WAKE_ENABLE) || (value!=0x742 && value!=0x7c2)) return 1;
        i=3;off=8;
    } else return 1;
    if (!c->maps[i]) return 1;WRITE_REGISTER_ULONG((volatile ULONG *)(c->maps[i]+off),value);return 0;
}
static void Barrier(void *unused) {(void)unused;KeMemoryBarrier();}
static int Ready(void *context) {Touch *c=context;return Atomic(&c->connected) && !Atomic(&c->frozen);}
static int Settle(void *context) {
    Touch *c=context;unsigned previous=Atomic(&c->isrs),quiet=0;
    for (unsigned i=0;i<20;i++) {
        unsigned cfg;if (!Ready(c) || Read(c,YU_PDC_CFG,&cfg) || (cfg&8)) return 1;
        Delay(10);unsigned now=Atomic(&c->isrs);quiet=now==previous?quiet+1:0;previous=now;if (quiet==5) return 0;
    }
    return 1;
}
static BOOLEAN Freeze(WDFINTERRUPT interrupt,WDFCONTEXT context) {
    (void)interrupt;Touch *c=context;InterlockedExchange(&c->frozen,1);return TRUE;
}
static int Synchronize(void *context) {Touch *c=context;return WdfInterruptSynchronize(c->interrupt,Freeze,c)?0:1;}
static YuPdcIrqIo Io(Touch *c) {return (YuPdcIrqIo){c,Read,Write,Ready,Settle,Synchronize,Barrier};}

// schedule lock is used only below DIRQL; ISR queues a WDF interrupt DPC.
static void Schedule(Touch *c) {
    KIRQL old;KeAcquireSpinLock(&c->schedule,&old);
    if (!Atomic(&c->stopping) && Atomic(&c->ready) && !Atomic(&c->queued) && Atomic(&c->isrs)!=c->served) {
        InterlockedExchange(&c->queued,1);WdfWorkItemEnqueue(c->readWork);
    }
    KeReleaseSpinLock(&c->schedule,old);
}
static VOID Dpc(WDFINTERRUPT interrupt,WDFOBJECT object) {
    (void)object;Touch *c=Ctx(WdfInterruptGetDevice(interrupt));InterlockedIncrement(&c->dpcs);Schedule(c);
}
static BOOLEAN Isr(WDFINTERRUPT interrupt,ULONG message) {
    (void)message;Touch *c=Ctx(WdfInterruptGetDevice(interrupt));
    if (Atomic(&c->frozen)) return TRUE;
    unsigned input=READ_REGISTER_ULONG((volatile ULONG *)(c->maps[3]+4));
    InterlockedIncrement(&c->sequence);c->tick=(ULONG)YuInterruptTime();c->input=input;
    InterlockedIncrement(&c->isrs);if (input&1) InterlockedIncrement(&c->high);
    InterlockedIncrement(&c->sequence);
    if (!Atomic(&c->stopping) && Atomic(&c->ready)) (void)WdfInterruptQueueDpcForIsr(interrupt);
    return TRUE;
}
static unsigned WaitCapture(void *context,YuPdcCaptureStamp *stamp) {
    Touch *c=context;if (!stamp || KeGetCurrentIrql()!=PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    // The IRQ that queued Reader already announces a frame. SPI setup may
    // span several interrupts. Consume the latest coherent snapshot once.
    unsigned baseline=c->lastAdmitted;
    ULONGLONG start=YuInterruptTime();
    for (;;) {
        // Stop inhibits new work but lets an admitted in-flight transfer finish
        // against the still-enabled source before source masking and draining.
        if (Atomic(&c->frozen) || c->lease.phase!=YuPdcIrqArmed) return STATUS_DEVICE_NOT_READY;
        unsigned sequence=Atomic(&c->sequence);
        if (!(sequence&1)) {
            unsigned count=Atomic(&c->isrs),tick=c->tick,input=c->input;KeMemoryBarrier();
            if (sequence==Atomic(&c->sequence) && count!=baseline) {
                *stamp=(YuPdcCaptureStamp){baseline,count,tick,input};c->lastAdmitted=count;
                unsigned us=(ULONG)((ULONG)YuInterruptTime()-tick)/10;
                if (us>c->maxLatency) c->maxLatency=us;
                c->admissions++;return 0;
            }
        }
        if (YuInterruptTime()-start>1000000ULL) {c->lastWait=STATUS_IO_TIMEOUT;return STATUS_IO_TIMEOUT;}
        KeStallExecutionProcessor(1);
    }
}
static void ReleaseLink(void *context) {Touch *c=context;InterlockedDecrement(&c->linkRefs);WdfObjectDereference(c->device);}
static VOID InternalControl(WDFQUEUE queue,WDFREQUEST r,size_t out,size_t in,ULONG code) {
    (void)queue;unsigned *input;YuPdcCaptureLink *link;NTSTATUS status=STATUS_ACCESS_DENIED;
    if (code!=YU_PDC_CAPTURE_LINK_IOCTL || WdfRequestGetRequestorMode(r)!=KernelMode || in!=8 || out!=40) goto done;
    status=WdfRequestRetrieveInputBuffer(r,8,(PVOID *)&input,NULL);
    if (NT_SUCCESS(status)) status=WdfRequestRetrieveOutputBuffer(r,40,(PVOID *)&link,NULL);
    if (!NT_SUCCESS(status)) goto done;
    if (input[0]!=YU_PDC_CAPTURE_LINK_MAGIC || input[1]!=1) {status=STATUS_INVALID_PARAMETER;goto done;}
    Lock(&CaptureLink.lock);Touch *c=CaptureLink.owner;status=STATUS_DEVICE_NOT_READY;
    if (c && c->begun && !Atomic(&c->stopping) && c->lease.phase==YuPdcIrqArmed) {
        WdfObjectReference(c->device);InterlockedIncrement(&c->linkRefs);
        *link=(YuPdcCaptureLink){40,1,{c->nonce[0],c->nonce[1]},c,WaitCapture,ReleaseLink};status=STATUS_SUCCESS;
    }
    Unlock(&CaptureLink.lock);
done:WdfRequestCompleteWithInformation(r,status,NT_SUCCESS(status)?40:0);
}
static unsigned Submit(void *context,const unsigned char *report,unsigned size) {
    Touch *c=context;if (!c->vhf) return STATUS_DEVICE_NOT_READY;
    HID_XFER_PACKET packet={(PUCHAR)report,size,UKE_TOUCH_REPORT_ID_INPUT};return (unsigned)VhfReadReportSubmit(c->vhf,&packet);
}
static VOID GetFeature(PVOID context,VHFOPERATIONHANDLE operation,PVOID operationContext,PHID_XFER_PACKET p) {
    (void)operationContext;Touch *c=context;InterlockedIncrement(&c->featureGets);
    NTSTATUS status=STATUS_NOT_SUPPORTED;
    if (p && p->reportBuffer && p->reportId==UKE_TOUCH_REPORT_ID_MAXCNT && p->reportBufferLen>=UKE_TOUCH_MAXCNT_FEAT_LEN) {
        p->reportBuffer[0]=UKE_TOUCH_REPORT_ID_MAXCNT;p->reportBuffer[1]=UKE_TOUCH_MAX_CONTACTS;status=STATUS_SUCCESS;
    }
    VhfAsyncOperationComplete(operation,status);
}
static VOID NoOp(PVOID context,VHFOPERATIONHANDLE operation,PVOID opContext,PHID_XFER_PACKET p) {
    (void)context;(void)opContext;(void)p;VhfAsyncOperationComplete(operation,STATUS_SUCCESS);
}
static NTSTATUS Wire(Touch *c,const UCHAR *tx,unsigned size) {
    if (!c->open || size<2 || size>sizeof c->tx) return STATUS_INVALID_DEVICE_STATE;
    if (tx!=c->tx) RtlCopyMemory(c->tx,tx,size);RtlZeroMemory(c->rx,size);
    SPB_TRANSFER_LIST_AND_ENTRIES(2) list;SPB_TRANSFER_LIST_INIT(&list.List,2);
    list.List.Transfers[0]=SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(SpbTransferDirectionToDevice,0,c->tx,size);
    list.List.Transfers[1]=SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(SpbTransferDirectionFromDevice,0,c->rx,size);
    WDF_MEMORY_DESCRIPTOR input;WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&input,&list,sizeof list);
    WDF_REQUEST_SEND_OPTIONS options;WDF_REQUEST_SEND_OPTIONS_INIT(&options,WDF_REQUEST_SEND_OPTION_TIMEOUT);
    options.Timeout=WDF_REL_TIMEOUT_IN_SEC(10);ULONG_PTR done=0;
    ULONGLONG start=YuInterruptTime();
    NTSTATUS status=WdfIoTargetSendIoctlSynchronously(c->spi,NULL,IOCTL_SPB_FULL_DUPLEX,&input,NULL,&options,&done);
    unsigned elapsed=(unsigned)((YuInterruptTime()-start)/10);
    if (elapsed>c->maxWireUs) c->maxWireUs=elapsed;
    if (NT_SUCCESS(status) && done!=2*size) status=STATUS_DEVICE_PROTOCOL_ERROR;
    if (NT_SUCCESS(status)) c->wireCalls++;return status;
}
static unsigned Word(const UCHAR *p,unsigned n,unsigned offset) {
    unsigned v=0;for (unsigned i=0;i<4 && offset+i<n;i++) v|=(unsigned)p[offset+i]<<(8*i);return v;
}
static NTSTATUS ProbeId(Touch *c,unsigned probe) {
    UCHAR tx[8];unsigned n=YuSpiTouchLength(probe);
    for (unsigned i=0;i<n;i++) tx[i]=(UCHAR)(YuSpiTouchTx(probe,i/4)>>(8*(i&3)));
    NTSTATUS status=Wire(c,tx,n);if (!NT_SUCCESS(status)) return status;
    if ((probe==4 || probe==7) && (Word(c->rx,n,4)&0xffffff00U)!=0x03653200U) return STATUS_DEVICE_PROTOCOL_ERROR;
    if (probe==6 && (Word(c->rx,n,0)&0x10000)) return STATUS_DEVICE_PROTOCOL_ERROR;
    return STATUS_SUCCESS;
}
static NTSTATUS ProgramOperation(Touch *c,const YuBootBankOperation *op) {
    if (op->kind==3) {Delay(op->delay_ms);return STATUS_SUCCESS;}
    if (op->kind==6 && (c->fw!=0xed12 || c->poll!=5192)) return STATUS_DEVICE_PROTOCOL_ERROR;
    unsigned attempt;
    for (attempt=0;attempt<op->attempts;attempt++) {
        NTSTATUS status=Wire(c,op->tx,op->length);if (!NT_SUCCESS(status)) return status;
        if (op->kind!=2 && op->kind!=4) break;
        unsigned value=Word(c->rx,op->length,op->rx_offset);
        if ((value&op->mask)==op->expected) {
            if (op->mask==65535) c->fw=value&65535;
            if (op->kind==2 && !op->mask) c->poll=Word(c->rx,op->length,4)&65535;
            break;
        }
        Delay(op->delay_ms);
    }
    if (attempt==op->attempts) return STATUS_IO_TIMEOUT;
    if (op->kind==1 && op->length>=16) c->sram+=op->length-1;
    if (op->kind==6) {
        if (!YuVhfTrackFrame(&c->track,c->rx,op->length,YuInterruptTime(),Submit,c)) return STATUS_DEVICE_PROTOCOL_ERROR;
        c->bootFrames++;
    }
    return STATUS_SUCCESS;
}
// Sparse milestones only, no coordinates. Keep the last startup status
// available for offline inspection even when no HID client is connected.
static void Record(Touch *c,ULONG stage) {
    WDFKEY key;
    if(!NT_SUCCESS(WdfDeviceOpenRegistryKey(c->device,PLUGPLAY_REGKEY_DEVICE,
        KEY_SET_VALUE,WDF_NO_OBJECT_ATTRIBUTES,&key))) return;
    DECLARE_CONST_UNICODE_STRING(name,L"YupeiTouch");
    ULONG data[]={stage,KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS),
        (ULONG)c->initStatus,c->done,c->sram,c->fw,c->poll,Atomic(&c->isrs),
        c->track.valid,c->track.submits,c->track.tipReports,c->errors,(ULONG)c->lastWait};
    WdfRegistryAssignValue(key,&name,REG_BINARY,sizeof(data),data);
    WdfRegistryClose(key);
}
static NTSTATUS Program(Touch *c) {
    unsigned ctl=READ_REGISTER_ULONG((volatile ULONG *)c->lcd),input=READ_REGISTER_ULONG((volatile ULONG *)(c->lcd+4));
    if (!YuCanReadPin(ctl) || (input&1)!=c->bank.panel) return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (unsigned probe=0;probe<8;probe++) {
        if (Atomic(&c->stopping)) return STATUS_CANCELLED;
        Lock(&c->operation);NTSTATUS status=ProbeId(c,probe);Unlock(&c->operation);
        if (!NT_SUCCESS(status)) return status;
        if (probe==1) Delay(5);
    }
    for (unsigned index=0;index<c->bank.count;index++) {
        if (Atomic(&c->stopping)) return STATUS_CANCELLED;
        YuBootBankOperation op;if (!YuBootViewOperation(&c->bank,index,&op)) return STATUS_INVALID_IMAGE_HASH;
        if (op.kind==6) {
            // Switch to the IRQ reader when the controller starts scanning.
            if(c->fw!=0xed12 || c->poll!=5192 || c->sram!=187140) return STATUS_DEVICE_PROTOCOL_ERROR;
            c->lastAdmitted=Atomic(&c->isrs);
            return STATUS_SUCCESS;
        }
        // Permit live status reads between immutable operations. Holding this
        // mutex across all 641 operations would freeze the input window at boot.
        Lock(&c->operation);NTSTATUS status=ProgramOperation(c,&op);
        if (NT_SUCCESS(status)) c->done=index+1;Unlock(&c->operation);
        if (!NT_SUCCESS(status)) return status;
    }
    return c->bootFrames==8 && c->sram==187140?STATUS_SUCCESS:STATUS_DEVICE_PROTOCOL_ERROR;
}
static VOID Initialize(WDFWORKITEM work) {
    Touch *c=Ctx(WdfWorkItemGetParentObject(work));NTSTATUS status=Program(c);Lock(&c->operation);
    c->initStatus=status;
    if (NT_SUCCESS(c->initStatus) && !Atomic(&c->stopping)) {c->phase=2;InterlockedExchange(&c->ready,1);c->served=c->lastAdmitted;}
    else {c->errors|=1;InterlockedExchange(&c->ready,0);}
    Record(c,NT_SUCCESS(status)?2:0xe1);
    Unlock(&c->operation);Schedule(c);
}
static VOID Reader(WDFWORKITEM work) {
    Touch *c=Ctx(WdfWorkItemGetParentObject(work));Lock(&c->operation);InterlockedIncrement(&c->workers);
    // At most four frames per callback. The mutex also serializes callbacks
    // re-enqueued just before a previous invocation returns.
    for (unsigned i=0;i<4 && !Atomic(&c->stopping) && Atomic(&c->ready);i++) {
        if(Atomic(&c->isrs)==c->served) break;
        ULONGLONG start=YuInterruptTime();
        UCHAR page[3];UkeTouchBuildSetPageCmd(0x11c400,page);
        NTSTATUS status=Wire(c,page,3);
        if (NT_SUCCESS(status)) {RtlZeroMemory(c->tx,5450);status=Wire(c,c->tx,5450);}
        unsigned elapsed=(unsigned)((YuInterruptTime()-start)/10);
        if (elapsed>c->maxFrameUs) c->maxFrameUs=elapsed;
        c->served=c->lastAdmitted;
        if (!NT_SUCCESS(status)) {
            c->errors|=2;InterlockedExchange(&c->ready,0);
            (void)YuVhfTrackLift(&c->track,YuInterruptTime(),Submit,c);
            c->initStatus=status;Record(c,0xe2);
            break;
        }
        unsigned previousBad=c->track.invalid+c->track.stale;
        if (!YuVhfTrackFrame(&c->track,c->rx,5450,YuInterruptTime(),Submit,c)) {
            // Never publish a rejected packet. Clear the last contact once so
            // a real acquisition error cannot leave Windows with a stuck tip.
            (void)YuVhfTrackLift(&c->track,YuInterruptTime(),Submit,c);
        }
        if (c->track.core.HaveReference) c->phase=3;
        if (c->track.invalid+c->track.stale>previousBad) c->errors|=4;
        if(!c->bootFrames && c->track.tipReports) {c->bootFrames=1;Record(c,3);}
        else if(!c->bootFrames && c->admissions==1) Record(c,4);
        else if(!c->bootFrames && c->admissions==32) Record(c,5);
        if (Atomic(&c->isrs)==c->served) break;
    }
    KIRQL old;KeAcquireSpinLock(&c->schedule,&old);InterlockedExchange(&c->queued,0);KeReleaseSpinLock(&c->schedule,old);
    Unlock(&c->operation);Schedule(c);
}
static BOOLEAN QueueBarrier(WDFINTERRUPT interrupt,WDFCONTEXT context) {
    (void)interrupt;(void)context;KeMemoryBarrier();return TRUE;
}
static NTSTATUS Stop(Touch *c) {
    Lock(&c->stopLock);
    if (c->stopped) {NTSTATUS status=c->stopStatus;Unlock(&c->stopLock);return status;}
    KIRQL old;KeAcquireSpinLock(&c->schedule,&old);InterlockedExchange(&c->stopping,1);InterlockedExchange(&c->ready,0);KeReleaseSpinLock(&c->schedule,old);
    // Serialize the stopping flag against any in-flight ISR before draining
    // queued DPCs. KMDF has no WdfInterruptFlushQueuedDpcs API.
    (void)WdfInterruptSynchronize(c->interrupt,QueueBarrier,c);KeFlushQueuedDpcs();
    WdfWorkItemFlush(c->initWork);WdfWorkItemFlush(c->readWork);
    Lock(&c->operation);YuPdcIrqIo io=Io(c);unsigned cfg=0;
    if (c->lease.phase==YuPdcIrqArmed && (!Read(c,YU_PDC_CFG,&cfg)) && (cfg&8)) {
        if (YuPdcIrqWrite(&io,&c->lease,YU_PDC_CFG,cfg&~8U)) c->errors|=8;
    }
    if (!YuVhfTrackLift(&c->track,YuInterruptTime(),Submit,c)) c->errors|=16;
    // Keep VHF present briefly after the final lift.
    Delay(200);
    if (c->wireCalls) {
        WDF_MEMORY_DESCRIPTOR in,out;ULONG_PTR bytes=0;
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in,c->nonce,8);WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out,c->spiReport,sizeof c->spiReport);
        c->spiStatus=WdfIoTargetSendIoctlSynchronously(c->spi,NULL,YU_GPI_FINISH_IOCTL,&in,&out,NULL,&bytes);
        if (!NT_SUCCESS(c->spiStatus) || !YuGpiSpbValid(c->spiReport,(unsigned)bytes) ||
            c->spiReport[5]!=c->nonce[0] || c->spiReport[6]!=c->nonce[1] || c->spiReport[3] ||
            c->spiReport[4]!=15 || c->spiReport[7]) c->errors|=32;
        WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&out,c->gate,sizeof c->gate);bytes=0;
        NTSTATUS gs=WdfIoTargetSendIoctlSynchronously(c->spi,NULL,YU_CAPTURE_GATE_REPORT_IOCTL,&in,&out,NULL,&bytes);
        if (!NT_SUCCESS(gs) || !YuCaptureGateValid(c->gate,(unsigned)bytes) ||
            c->gate[4]!=c->nonce[0] || c->gate[5]!=c->nonce[1] || c->gate[3]) c->errors|=128;
    }
    if (YuPdcIrqFinish(&io,&c->lease)) c->errors|=64;
    c->stopStatus=(c->errors&(8|16|32|64))?STATUS_DEVICE_HARDWARE_ERROR:STATUS_SUCCESS;
    c->stopped=1;c->phase=4;NTSTATUS status=c->stopStatus;Unlock(&c->operation);Unlock(&c->stopLock);return status;
}
static NTSTATUS Enable(WDFINTERRUPT interrupt,WDFDEVICE device) {
    (void)interrupt;Touch *c=Ctx(device);InterlockedExchange(&c->frozen,0);InterlockedExchange(&c->connected,1);InterlockedIncrement(&c->enableCalls);return STATUS_SUCCESS;
}
static NTSTATUS Disable(WDFINTERRUPT interrupt,WDFDEVICE device) {
    (void)interrupt;Touch *c=Ctx(device);InterlockedExchange(&c->frozen,1);InterlockedExchange(&c->connected,0);InterlockedIncrement(&c->disableCalls);return STATUS_SUCCESS;
}
static NTSTATUS Entry(WDFDEVICE device,WDF_POWER_DEVICE_STATE previous) {
    (void)previous;Touch *c=Ctx(device);
    if (c->stopped) return STATUS_NOT_SUPPORTED; // One bounded RAM session; no unimplemented resume path.
    static const WCHAR prefix[]=RESOURCE_HUB_DEVICE_NAME_PREFIX,hex[]=L"0123456789abcdef";
    WCHAR path[RESOURCE_HUB_PATH_CHARS];UNICODE_STRING name;unsigned n=RTL_NUMBER_OF(prefix)-1;
    C_ASSERT(RTL_NUMBER_OF(path)>=RTL_NUMBER_OF(prefix)+16);RtlCopyMemory(path,prefix,n*sizeof(WCHAR));
    for (unsigned i=0;i<16;i++) path[n+i]=hex[((ULONGLONG)c->connection.QuadPart>>(4*(15-i)))&15];
    path[n+16]=0;RtlInitUnicodeString(&name,path);
    WDF_IO_TARGET_OPEN_PARAMS p;WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&p,&name,GENERIC_READ|GENERIC_WRITE);
    NTSTATUS status=WdfIoTargetOpen(c->spi,&p);if (NT_SUCCESS(status)) c->open=1;return status;
}
static NTSTATUS D0Post(WDFDEVICE device,WDF_POWER_DEVICE_STATE previous) {
    (void)previous;Touch *c=Ctx(device);YuPdcIrqIo io=Io(c);
    if (!c->vhf || c->stopped) return STATUS_DEVICE_NOT_READY;
    if (YuPdcIrqPrepare(&io,&c->lease) || YuPdcIrqArm(&io,&c->lease)) {
        (void)YuPdcIrqFinish(&io,&c->lease);return STATUS_DEVICE_HARDWARE_ERROR;
    }
    c->startStatus=VhfStart(c->vhf);if (!NT_SUCCESS(c->startStatus)) {(void)YuPdcIrqFinish(&io,&c->lease);return c->startStatus;}
    ULONGLONG session=YuInterruptTime();
    c->nonce[0]=(unsigned)session;c->nonce[1]=(unsigned)(session>>32)|1;
    c->begun=1;c->phase=1;InterlockedExchange(&c->stopping,0);
    Record(c,1);
    WdfWorkItemEnqueue(c->initWork);
    return STATUS_SUCCESS;
}
static NTSTATUS D0Pre(WDFDEVICE device,WDF_POWER_DEVICE_STATE next) {
    (void)next;Touch *c=Ctx(device);NTSTATUS status=Stop(c);
    if (c->vhf) {VhfDelete(c->vhf,TRUE);c->vhf=NULL;}
    if (c->open) {WdfIoTargetClose(c->spi);c->open=0;}return status;
}
static void Unmap(Touch *c) {
    for (unsigned i=0;i<4;i++) if (c->maps[i]) {MmUnmapIoSpace(c->maps[i],Regions[i].size);c->maps[i]=NULL;}
    if (c->lcd) {MmUnmapIoSpace(c->lcd,YU_PAGE);c->lcd=NULL;}
}
static NTSTATUS Release(WDFDEVICE device,WDFCMRESLIST list) {
    (void)list;Touch *c=Ctx(device);Lock(&CaptureLink.lock);Lock(&c->operation);CaptureLink.owner=NULL;
    if ((c->lease.phase==YuPdcIrqIdle || c->lease.phase==YuPdcIrqRetired) && !c->spiReport[7]) Unmap(c);
    Unlock(&c->operation);Unlock(&CaptureLink.lock);return c->stopStatus;
}
static NTSTATUS Prepare(WDFDEVICE device,WDFCMRESLIST raw,WDFCMRESLIST translated) {
    Touch *c=Ctx(device);unsigned found=0,serial=0,lcd=0,irq=0;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR ir=NULL,it=NULL;
    if (WdfCmResourceListGetCount(raw)!=7 || WdfCmResourceListGetCount(translated)!=7) return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (unsigned k=0;k<7;k++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(raw,k),t=WdfCmResourceListGetDescriptor(translated,k);
        if (!r || !t || r->Type!=t->Type) return STATUS_DEVICE_CONFIGURATION_ERROR;
        if (r->Type==CmResourceTypeConnection) {
            if (serial++ || t->u.Connection.Class!=CM_RESOURCE_CONNECTION_CLASS_SERIAL || t->u.Connection.Type!=CM_RESOURCE_CONNECTION_TYPE_SERIAL_SPI ||
                r->u.Connection.Class!=t->u.Connection.Class || r->u.Connection.Type!=t->u.Connection.Type ||
                r->u.Connection.IdLowPart!=t->u.Connection.IdLowPart || r->u.Connection.IdHighPart!=t->u.Connection.IdHighPart) return STATUS_DEVICE_CONFIGURATION_ERROR;
            c->connection.LowPart=t->u.Connection.IdLowPart;c->connection.HighPart=t->u.Connection.IdHighPart;continue;
        }
        if (r->Type==CmResourceTypeInterrupt) {
            if (irq++ || r->u.Interrupt.Vector!=399 || !(r->Flags&CM_RESOURCE_INTERRUPT_LATCHED) || !(t->Flags&CM_RESOURCE_INTERRUPT_LATCHED) ||
                (r->Flags&CM_RESOURCE_INTERRUPT_MESSAGE) || (t->Flags&CM_RESOURCE_INTERRUPT_MESSAGE) ||
                r->ShareDisposition!=CmResourceShareDeviceExclusive || t->ShareDisposition!=CmResourceShareDeviceExclusive) return STATUS_DEVICE_CONFIGURATION_ERROR;
            ir=r;it=t;continue;
        }
        if (r->Type!=CmResourceTypeMemory || r->u.Memory.Start.QuadPart!=t->u.Memory.Start.QuadPart || r->u.Memory.Length!=t->u.Memory.Length) return STATUS_DEVICE_CONFIGURATION_ERROR;
        if (t->u.Memory.Start.QuadPart==YU_LCD_PAGE && t->u.Memory.Length==YU_PAGE && (r->Flags&3)==CM_RESOURCE_MEMORY_READ_ONLY && (t->Flags&3)==CM_RESOURCE_MEMORY_READ_ONLY && !lcd++) continue;
        unsigned i=0;for (;i<4;i++) if (t->u.Memory.Start.QuadPart==Regions[i].base && t->u.Memory.Length==Regions[i].size) break;
        unsigned wanted=i==2?CM_RESOURCE_MEMORY_READ_ONLY:CM_RESOURCE_MEMORY_READ_WRITE;
        if (i==4 || (found&(1U<<i)) || (r->Flags&3)!=wanted || (t->Flags&3)!=wanted ||
            (i!=2 && (r->ShareDisposition!=CmResourceShareDeviceExclusive || t->ShareDisposition!=CmResourceShareDeviceExclusive))) return STATUS_DEVICE_CONFIGURATION_ERROR;
        found|=1U<<i;
    }
    if (serial!=1 || lcd!=1 || irq!=1 || found!=15) return STATUS_DEVICE_CONFIGURATION_ERROR;
    if (!YuBootViewInit(&c->bank,YuWindowsBootBank,YU_WINDOWS_BANK_BYTES,YU_WINDOWS_BANK_CRC,YuWindowsFirmwareDigest)) return STATUS_INVALID_IMAGE_HASH;
    for (unsigned i=0;i<4;i++) {
        PHYSICAL_ADDRESS p;p.QuadPart=Regions[i].base;c->maps[i]=MmMapIoSpaceEx(p,Regions[i].size,(i==2?PAGE_READONLY:PAGE_READWRITE)|PAGE_NOCACHE);
        if (!c->maps[i]) {Unmap(c);return STATUS_INSUFFICIENT_RESOURCES;}
    }
    PHYSICAL_ADDRESS p;p.QuadPart=YU_LCD_PAGE;c->lcd=MmMapIoSpaceEx(p,YU_PAGE,PAGE_READONLY|PAGE_NOCACHE);
    if (!c->lcd) {Unmap(c);return STATUS_INSUFFICIENT_RESOURCES;}
    WDF_INTERRUPT_CONFIG cfg;WDF_INTERRUPT_CONFIG_INIT(&cfg,Isr,Dpc);cfg.InterruptRaw=ir;cfg.InterruptTranslated=it;
    cfg.AutomaticSerialization=FALSE;cfg.EvtInterruptEnable=Enable;cfg.EvtInterruptDisable=Disable;
    NTSTATUS status=WdfInterruptCreate(device,&cfg,WDF_NO_OBJECT_ATTRIBUTES,&c->interrupt);
    if (!NT_SUCCESS(status)) {Unmap(c);return status;}
    VHF_CONFIG v;VHF_CONFIG_INIT(&v,WdfDeviceWdmGetDeviceObject(device),UKE_TOUCH_HID_DESC_LEN,(PUCHAR)g_UkeTouchHidDescriptor);
    v.VhfClientContext=c;v.VendorID=0x0603;v.ProductID=0x6532;v.VersionNumber=0x0101;
    v.EvtVhfAsyncOperationGetFeature=GetFeature;v.EvtVhfAsyncOperationSetFeature=NoOp;v.EvtVhfAsyncOperationWriteReport=NoOp;
    c->createStatus=VhfCreate(&v,&c->vhf);return c->createStatus;
}
static NTSTATUS QueryRemove(WDFDEVICE device) {
    Touch *c=Ctx(device);Lock(&c->operation);
    NTSTATUS status=c->stopped && NT_SUCCESS(c->stopStatus) && !c->spiReport[7]?STATUS_SUCCESS:STATUS_DEVICE_BUSY;
    Unlock(&c->operation);return status;
}
static VOID Cleanup(WDFOBJECT object) {
    Touch *c=Ctx(object);if (c->vhf) {VhfDelete(c->vhf,TRUE);c->vhf=NULL;}
    Lock(&CaptureLink.lock);if (CaptureLink.owner==c) CaptureLink.owner=NULL;Unlock(&CaptureLink.lock);
    if (c->lease.phase==YuPdcIrqIdle || c->lease.phase==YuPdcIrqRetired) Unmap(c);
}
static NTSTATUS Add(WDFDRIVER driver,PWDFDEVICE_INIT init) {
    (void)driver;WDF_PNPPOWER_EVENT_CALLBACKS p;WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&p);
    p.EvtDevicePrepareHardware=Prepare;p.EvtDeviceReleaseHardware=Release;p.EvtDeviceD0Entry=Entry;
    p.EvtDeviceD0EntryPostInterruptsEnabled=D0Post;p.EvtDeviceD0ExitPreInterruptsDisabled=D0Pre;p.EvtDeviceQueryRemove=QueryRemove;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&p);
    WDF_OBJECT_ATTRIBUTES a;WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,Touch);
    a.ExecutionLevel=WdfExecutionLevelPassive;a.SynchronizationScope=WdfSynchronizationScopeNone;a.EvtCleanupCallback=Cleanup;
    WDFDEVICE device;NTSTATUS status=WdfDeviceCreate(&init,&a,&device);if (!NT_SUCCESS(status)) return status;
    Touch *c=Ctx(device);c->device=device;c->frozen=1;c->stopping=1;c->initStatus=STATUS_PENDING;
    KeInitializeMutex(&c->operation,0);KeInitializeMutex(&c->stopLock,0);KeInitializeSpinLock(&c->schedule);YuVhfTrackInit(&c->track);
    status=WdfIoTargetCreate(device,WDF_NO_OBJECT_ATTRIBUTES,&c->spi);if (!NT_SUCCESS(status)) return status;
    WDF_WORKITEM_CONFIG w;WDF_WORKITEM_CONFIG_INIT(&w,Initialize);w.AutomaticSerialization=FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&a);a.ParentObject=device;status=WdfWorkItemCreate(&w,&a,&c->initWork);if (!NT_SUCCESS(status)) return status;
    WDF_WORKITEM_CONFIG_INIT(&w,Reader);w.AutomaticSerialization=FALSE;
    status=WdfWorkItemCreate(&w,&a,&c->readWork);if (!NT_SUCCESS(status)) return status;
    Lock(&CaptureLink.lock);if (CaptureLink.owner) status=STATUS_DEVICE_BUSY;else CaptureLink.owner=c;Unlock(&CaptureLink.lock);return status;
}
static NTSTATUS CreateControl(WDFDRIVER driver) {
    DECLARE_CONST_UNICODE_STRING(sddl,L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    DECLARE_CONST_UNICODE_STRING(name,L"\\Device\\YupeiPdcIrqLab");
    PWDFDEVICE_INIT init=WdfControlDeviceInitAllocate(driver,&sddl);if (!init) return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=WdfDeviceInitAssignName(init,&name);WDF_OBJECT_ATTRIBUTES a;WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ExecutionLevel=WdfExecutionLevelPassive;a.SynchronizationScope=WdfSynchronizationScopeNone;
    if (NT_SUCCESS(status)) status=WdfDeviceCreate(&init,&a,&CaptureLink.control);
    if (!NT_SUCCESS(status)) {if (init) WdfDeviceInitFree(init);return status;}
    WDF_IO_QUEUE_CONFIG q;WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q,WdfIoQueueDispatchParallel);
    q.PowerManaged=WdfFalse;q.EvtIoInternalDeviceControl=InternalControl;
    if (NT_SUCCESS(status)) status=WdfIoQueueCreate(CaptureLink.control,&q,WDF_NO_OBJECT_ATTRIBUTES,WDF_NO_HANDLE);
    if (NT_SUCCESS(status)) WdfControlFinishInitializing(CaptureLink.control);return status;
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING registry) {
    KeInitializeMutex(&CaptureLink.lock,0);WDF_DRIVER_CONFIG cfg;WDF_DRIVER_CONFIG_INIT(&cfg,Add);
    WDFDRIVER driver;NTSTATUS status=WdfDriverCreate(object,registry,WDF_NO_OBJECT_ATTRIBUTES,&cfg,&driver);
    if (NT_SUCCESS(status)) status=CreateControl(driver);return status;
}
