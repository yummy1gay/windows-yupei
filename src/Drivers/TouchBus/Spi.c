// SPDX-License-Identifier: MIT
// SpbCx host for one 8-bit, active-low, mode 0 SPI device on QUP1 SE4.
// The board uses the resource-owned GPI transport.
#include <ntddk.h>
#include <wdf.h>
#include <reshub.h>
#include <spb.h>
#include <spbcx.h>
#include "SpiResource.h"
#include "GpiWindows.h"
#include "../Input/CaptureGate.h"

typedef struct {
    WDFREQUEST current;
    UCHAR tx[YU_MAX_BYTES],rx[YU_MAX_BYTES];
} Controller;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(Controller,Ctx)

static NTSTATUS Prepare(WDFDEVICE d,WDFCMRESLIST raw,WDFCMRESLIST translated) {
    RtlZeroMemory(Ctx(d),sizeof(Controller));return YuGpiPrepare(d,raw,translated);
}
static NTSTATUS Release(WDFDEVICE d,WDFCMRESLIST translated) {return YuGpiRelease(d);}
static NTSTATUS PowerDown(WDFDEVICE d,WDF_POWER_DEVICE_STATE next) {return YuGpiPowerDown(d);}
static NTSTATUS Connect(WDFDEVICE dev,SPBTARGET target) {
    SPB_CONNECTION_PARAMETERS info;
    SPB_CONNECTION_PARAMETERS_INIT(&info);
    SpbTargetGetConnectionParameters(target,&info);
    PRH_QUERY_CONNECTION_PROPERTIES_OUTPUT_BUFFER r=info.ConnectionParameters;
    if (!r || r->PropertiesLength>512 ||
        !YuSpiResource(r->ConnectionProperties,r->PropertiesLength)) return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}
static VOID Disconnect(WDFDEVICE dev,SPBTARGET target) { }
static NTSTATUS Chain(PMDL m,UCHAR *bytes,unsigned left,BOOLEAN toMdl,BOOLEAN copy) {
    // Validate the entire chain before a command or a data copy.
    unsigned walked=0;
    while (left && m) {
        ULONG len=MmGetMdlByteCount(m);
        if (++walked>64 || !len) return STATUS_INVALID_BUFFER_SIZE;
        if (len>left) len=left;
        PVOID p=MmGetSystemAddressForMdlSafe(m,NormalPagePriority|MdlMappingNoExecute);
        if (!p) return STATUS_INSUFFICIENT_RESOURCES;
        if (copy && toMdl) RtlCopyMemory(p,bytes,len);
        if (copy && !toMdl) RtlCopyMemory(bytes,p,len);
        bytes+=len;
        left-=len;
        m=m->Next;
    }
    return left?STATUS_INVALID_BUFFER_SIZE:STATUS_SUCCESS;
}
static VOID Process(WDFDEVICE dev,SPBREQUEST req,BOOLEAN duplex) {
    Controller *c=Ctx(dev);
    SPB_TRANSFER_DESCRIPTOR tx,rx;
    PMDL txMdl=NULL,rxMdl=NULL;
    NTSTATUS status=STATUS_INVALID_PARAMETER;
    ULONG txBytes=0,rxBytes=0,n=0;
    SPB_TRANSFER_DESCRIPTOR_INIT(&tx);
    SpbRequestGetTransferParameters(req,0,&tx,&txMdl);
    if (!txMdl || tx.Direction!=SpbTransferDirectionToDevice || !tx.TransferLength ||
        tx.TransferLength>YU_MAX_BYTES || tx.DelayInUs) goto finish;
    txBytes=(ULONG)tx.TransferLength;
    n=txBytes;
    if (duplex) {
        SPB_TRANSFER_DESCRIPTOR_INIT(&rx);
        SpbRequestGetTransferParameters(req,1,&rx,&rxMdl);
        if (!rxMdl || rx.Direction!=SpbTransferDirectionFromDevice || !rx.TransferLength ||
            rx.TransferLength>YU_MAX_BYTES || rx.DelayInUs) goto finish;
        rxBytes=(ULONG)rx.TransferLength;
        if (n<rxBytes) n=rxBytes;
        status=Chain(rxMdl,c->rx,rxBytes,TRUE,FALSE);
        if (!NT_SUCCESS(status)) goto finish;
    }
    if (n<2 || n>YU_GPI_MAX_WIRE) {status=STATUS_INVALID_BUFFER_SIZE;goto finish;}
    RtlZeroMemory(c->tx,n); // SPI clocks zero after a shorter write buffer.
    status=Chain(txMdl,c->tx,txBytes,FALSE,TRUE);
    if (!NT_SUCCESS(status)) goto finish;
    if (WdfRequestIsCanceled((WDFREQUEST)req)) {status=STATUS_CANCELLED;goto finish;}
    c->current=(WDFREQUEST)req;
    status=YuGpiTransfer(dev,c->tx,duplex?c->rx:NULL,n);
    // The synchronous lease retires DMA before a cancelled request is completed.
    if (NT_SUCCESS(status) && WdfRequestIsCanceled((WDFREQUEST)req)) status=STATUS_CANCELLED;
    c->current=NULL;
    if (NT_SUCCESS(status) && duplex) status=Chain(rxMdl,c->rx,rxBytes,TRUE,TRUE);
finish:
    // IOCTL_SPB_FULL_DUPLEX reports bytes written plus bytes read (Microsoft SPB contract).
    WdfRequestSetInformation((WDFREQUEST)req,NT_SUCCESS(status)?txBytes+rxBytes:0);
    SpbRequestComplete(req,status);
}
static VOID WriteRequest(WDFDEVICE d,SPBTARGET t,SPBREQUEST r,size_t size) {
    Process(d,r,FALSE);
}
static VOID ReadRequest(WDFDEVICE d,SPBTARGET t,SPBREQUEST r,size_t size) {
    SpbRequestComplete(r,STATUS_NOT_SUPPORTED);
}
static VOID Sequence(WDFDEVICE d,SPBTARGET t,SPBREQUEST r,ULONG count) {
    SpbRequestComplete(r,STATUS_NOT_SUPPORTED);
}
static VOID Other(WDFDEVICE d,SPBTARGET t,SPBREQUEST r,size_t out,size_t in,ULONG code) {
    if (code==YU_CAPTURE_GATE_REPORT_IOCTL) {
        NTSTATUS status=STATUS_ACCESS_DENIED;unsigned *input=NULL,*output=NULL,nonce[2];
        if (WdfRequestGetRequestorMode((WDFREQUEST)r)==KernelMode && in==8 && out==128) {
            status=WdfRequestRetrieveInputBuffer((WDFREQUEST)r,8,(PVOID *)&input,NULL);
            if (NT_SUCCESS(status)) status=WdfRequestRetrieveOutputBuffer((WDFREQUEST)r,128,(PVOID *)&output,NULL);
            if (NT_SUCCESS(status)) {nonce[0]=input[0];nonce[1]=input[1];status=YuGpiCaptureReport(d,nonce,output);}
        }
        WdfRequestSetInformation((WDFREQUEST)r,NT_SUCCESS(status)?128:0);SpbRequestComplete(r,status);return;
    }
    if (code==YU_GPI_FINISH_IOCTL) {
        NTSTATUS status=STATUS_ACCESS_DENIED;
        unsigned *input=NULL,*output=NULL,nonce[2];
        if (WdfRequestGetRequestorMode((WDFREQUEST)r)==KernelMode && in==8 && out==384) {
            status=WdfRequestRetrieveInputBuffer((WDFREQUEST)r,8,(PVOID *)&input,NULL);
            if (NT_SUCCESS(status)) status=WdfRequestRetrieveOutputBuffer((WDFREQUEST)r,384,(PVOID *)&output,NULL);
            if (NT_SUCCESS(status)) {
                nonce[0]=input[0];nonce[1]=input[1];status=YuGpiFinish(d,nonce,output);
            }
        }
        WdfRequestSetInformation((WDFREQUEST)r,NT_SUCCESS(status)?384:0);
        SpbRequestComplete(r,status);return;
    }
    SPB_REQUEST_PARAMETERS params;
    SPB_REQUEST_PARAMETERS_INIT(&params);
    SpbRequestGetParameters(r,&params);
    if (code!=IOCTL_SPB_FULL_DUPLEX || params.SequenceTransferCount!=2) {
        SpbRequestComplete(r,STATUS_NOT_SUPPORTED);
        return;
    }
    Process(d,r,TRUE);
}
static VOID Capture(WDFDEVICE d,WDFREQUEST r) {
    WDF_REQUEST_PARAMETERS params;
    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(r,&params);
    NTSTATUS status=STATUS_SUCCESS;
    if (params.Type==WdfRequestTypeDeviceControl &&
        params.Parameters.DeviceIoControl.IoControlCode==IOCTL_SPB_FULL_DUPLEX)
        status=SpbRequestCaptureIoOtherTransferList((SPBREQUEST)r);
    if (NT_SUCCESS(status)) status=WdfDeviceEnqueueRequest(d,r);
    if (!NT_SUCCESS(status)) WdfRequestComplete(r,status);
}
static NTSTATUS Add(WDFDRIVER driver,PWDFDEVICE_INIT init) {
    WDFDEVICE dev;
    WDF_OBJECT_ATTRIBUTES a;
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    SPB_CONTROLLER_CONFIG config;
    NTSTATUS status=SpbDeviceInitConfig(init);
    if (!NT_SUCCESS(status)) return status;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware=Prepare;
    pnp.EvtDeviceReleaseHardware=Release;
    pnp.EvtDeviceD0Exit=PowerDown;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&pnp);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,Controller);
    a.ExecutionLevel=WdfExecutionLevelPassive;
    status=WdfDeviceCreate(&init,&a,&dev);
    if (!NT_SUCCESS(status)) return status;
    SPB_CONTROLLER_CONFIG_INIT(&config);
    config.ControllerDispatchType=WdfIoQueueDispatchSequential;
    config.PowerManaged=WdfTrue;
    config.EvtSpbTargetConnect=Connect;
    config.EvtSpbTargetDisconnect=Disconnect;
    config.EvtSpbIoRead=ReadRequest;
    config.EvtSpbIoWrite=WriteRequest;
    config.EvtSpbIoSequence=Sequence;
    status=SpbDeviceInitialize(dev,&config);
    if (NT_SUCCESS(status)) SpbControllerSetIoOtherCallback(dev,Other,Capture);
    return status;
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING registry) {
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg,Add);
    return WdfDriverCreate(object,registry,WDF_NO_OBJECT_ATTRIBUTES,&cfg,WDF_NO_HANDLE);
}
