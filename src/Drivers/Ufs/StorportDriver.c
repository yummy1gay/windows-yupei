// SPDX-License-Identifier: MIT
// Physical Storport front end. Empty-by-default partition write window.
// No diagnostic IOCTL or raw CDB pass-through is exposed.
#include "StorageTransport.h"
#include "StorageRequest.h"

static VOID Complete(YuStorageAdapter *a,PSCSI_REQUEST_BLOCK s,UCHAR status) {
    s->SrbStatus=status;
    StorPortNotification(RequestComplete,a,s);
}
static VOID Reject(YuStorageAdapter *a,PSCSI_REQUEST_BLOCK s,UCHAR key,UCHAR asc) {
    s->ScsiStatus=2;s->DataTransferLength=0;
    if(s->SenseInfoBuffer && s->SenseInfoBufferLength>=18) {
        PUCHAR p=s->SenseInfoBuffer;RtlZeroMemory(p,s->SenseInfoBufferLength);
        p[0]=0x70;p[2]=key;p[7]=10;p[12]=asc;
        Complete(a,s,SRB_STATUS_ERROR|SRB_STATUS_AUTOSENSE_VALID);
    } else Complete(a,s,SRB_STATUS_ERROR);
}
static VOID Reply(YuStorageAdapter *a,PSCSI_REQUEST_BLOCK s,const UCHAR *p,ULONG n,ULONG allocation) {
    PVOID target=NULL;
    if(n>allocation) n=allocation;
    if(n>s->DataTransferLength) n=s->DataTransferLength;
    if(n && !(target=YuStorageBuffer(a,s,n))) {
        s->DataTransferLength=0;Complete(a,s,SRB_STATUS_ERROR);return;
    }
    if(n) {
        StorPortMoveMemory(target,(PVOID)p,n);
        YuStoragePublish(a,s,target,n);
    }
    s->DataTransferLength=n;s->ScsiStatus=0;Complete(a,s,SRB_STATUS_SUCCESS);
}
static BOOLEAN Start(PVOID extension,PSCSI_REQUEST_BLOCK s) {
    YuStorageAdapter *a=extension;
    if(s->Function==SRB_FUNCTION_PNP) {
        PSCSI_PNP_REQUEST_BLOCK p=(PSCSI_PNP_REQUEST_BLOCK)s;
        BOOLEAN ok=TRUE;
        if((p->SrbPnPFlags&SRB_PNP_FLAGS_ADAPTER_REQUEST) &&
           (p->PnPAction==StorRemoveDevice || p->PnPAction==StorStopDevice)) ok=YuStorageStop(a);
        if(ok && (p->SrbPnPFlags&SRB_PNP_FLAGS_ADAPTER_REQUEST) && p->PnPAction==StorRemoveDevice) {
            ok=YuStorageFreeWorkers(a);
        }
        p->SrbStatus=ok?SRB_STATUS_SUCCESS:SRB_STATUS_ERROR;
        StorPortNotification(RequestComplete,a,s);return TRUE;
    }
    if(a->stopping || s->PathId || s->TargetId || s->Lun>=6 || !a->blocks[s->Lun]) {
        s->DataTransferLength=0;Complete(a,s,SRB_STATUS_NO_DEVICE);return TRUE;
    }
    if(s->Function==SRB_FUNCTION_FLUSH || s->Function==SRB_FUNCTION_SHUTDOWN) {
        // No dirty data can exist on a read-only LUN. Writable LUNs must wait
        // for an actual, range-limited SYNCHRONIZE CACHE16 completion.
        s->DataTransferLength=0;
        if(!YuStorageWindowValid(&YuStorageWriteWindow,s->Lun,a->blocks[s->Lun])) {
            s->ScsiStatus=0;Complete(a,s,SRB_STATUS_SUCCESS);return TRUE;
        }
        s->SrbStatus=SRB_STATUS_PENDING;
        if(!YuStorageQueueRequest(a,s)) Complete(a,s,s->SrbStatus==SRB_STATUS_PENDING?SRB_STATUS_BUSY:s->SrbStatus);
        return TRUE;
    }
    // SRB_FUNCTION_IO_CONTROL and all other non-SCSI requests fail closed.
    if(s->Function!=SRB_FUNCTION_EXECUTE_SCSI) {
        s->DataTransferLength=0;Complete(a,s,SRB_STATUS_INVALID_REQUEST);return TRUE;
    }
    YuStorageRequest r=YuStorageDecode(s->Cdb,s->CdbLength,s->Lun,a->blocks[s->Lun],
        s->DataTransferLength,!!(s->SrbFlags&SRB_FLAGS_DATA_IN),!!(s->SrbFlags&SRB_FLAGS_DATA_OUT));
    if(r.action==YuStorageReject) {Reject(a,s,7,0x27);return TRUE;}
    if(r.action==YuStorageRead || r.action==YuStorageWrite || r.action==YuStorageSync) {
        s->SrbStatus=SRB_STATUS_PENDING;
        if(!r.blocks) {s->ScsiStatus=0;Complete(a,s,SRB_STATUS_SUCCESS);}
        else if(!YuStorageQueueRequest(a,s)) {
            UCHAR status=s->SrbStatus==SRB_STATUS_PENDING?SRB_STATUS_BUSY:s->SrbStatus;
            // BUSY returns ownership for a port retry, not a short transfer.
            // Preserve the requested length so the retried CDB remains valid.
            if(status!=SRB_STATUS_BUSY) s->DataTransferLength=0;
            Complete(a,s,status);
        }
        return TRUE;
    }
    UCHAR p[96]={0};ULONG n=0,allocation=0;
    ULONGLONG last=a->blocks[s->Lun]-1;
    switch(s->Cdb[0]) {
    case 0x03:
        p[0]=0x70;p[7]=10;n=18;allocation=s->Cdb[4];break;
    case 0xa0:
        YuPutBe32(p,48);
        for(unsigned i=0;i<6;i++) p[9+8*i]=(UCHAR)i;
        n=56;allocation=YuGetBe32(s->Cdb+6);break;
    case 0x00: break;
    case 0x12:
        allocation=(ULONG)s->Cdb[3]<<8|s->Cdb[4];
        if(s->Cdb[1]&1) {
            p[1]=s->Cdb[2];
            if(p[1]==0) {p[3]=3;p[4]=0;p[5]=0x80;p[6]=0x83;n=7;}
            else if(p[1]==0x80) {p[3]=14;StorPortMoveMemory(p+4,"YUPEI-UFS-LUN0",14);p[17]=(UCHAR)('0'+s->Lun);n=18;}
            else if(p[1]==0x83) {p[3]=28;p[4]=2;p[5]=1;p[7]=24;StorPortMoveMemory(p+8,"YUPEI   UFS-LUN0        ",24);p[23]=(UCHAR)('0'+s->Lun);n=32;}
            else {Reject(a,s,5,0x24);return TRUE;}
        } else {
            p[2]=6;p[3]=0x12;p[4]=31;p[7]=2;
            StorPortMoveMemory(p+8,"YUPEI   ",8);StorPortMoveMemory(p+16,"UFS GUARDED     ",16);StorPortMoveMemory(p+32,"0002",4);n=36;
        }
        break;
    case 0x25:
        YuPutBe32(p,last>0xffffffffULL?0xffffffffu:(ULONG)last);
        YuPutBe32(p+4,4096);n=allocation=8;break;
    case 0x9e:
        for(unsigned i=0;i<8;i++) p[i]=(UCHAR)(last>>(56-8*i));
        YuPutBe32(p+8,4096);n=32;allocation=YuGetBe32(s->Cdb+10);break;
    case 0x1a:
    case 0x5a: {
        unsigned short_header=s->Cdb[0]==0x1a,page=s->Cdb[2];n=short_header?4:8;
        // Expose per-LUN window availability; writes always use FUA, no cache.
        if(page==8 || page==0x3f) {p[n]=8;p[n+1]=18;n+=20;}
        if(page==0x1c) {p[n]=0x1c;p[n+1]=10;p[n+2]=8;n+=12;}
        UCHAR wp=YuStorageWindowValid(&YuStorageWriteWindow,s->Lun,a->blocks[s->Lun])?0:0x80;
        if(short_header) {p[0]=(UCHAR)(n-1);p[2]=wp;allocation=s->Cdb[4];}
        else {p[1]=(UCHAR)(n-2);p[3]=wp;allocation=(ULONG)s->Cdb[7]<<8|s->Cdb[8];}
        break;
    }
    default: Reject(a,s,5,0x20);return TRUE;
    }
    Reply(a,s,p,n,allocation);return TRUE;
}
static ULONG Find(PVOID extension,PVOID context,PVOID bus,PCHAR args,
        PPORT_CONFIGURATION_INFORMATION config,PBOOLEAN again) {
    (void)context;(void)bus;(void)args;*again=FALSE;
    // Complete the DMA configuration before the backend requests a common
    // buffer with StorPortGetUncachedExtension.
    config->NumberOfBuses=1;config->MaximumNumberOfTargets=1;
    config->MaximumNumberOfLogicalUnits=6;config->MaximumTransferLength=YU_STORAGE_MAX_TRANSFER;
    // The backend owns one hardware slot and one bounce buffer for all LUNs.
    config->MaxNumberOfIO=1;config->MaxIOsPerLun=1;config->InitialLunQueueDepth=1;
    config->InitiatorBusId[0]=(CCHAR)0xff;
    config->NumberOfPhysicalBreaks=YU_STORAGE_BREAKS;config->AlignmentMask=0;
    config->MapBuffers=STOR_MAP_NON_READ_WRITE_BUFFERS;
    config->FeatureSupport|=STOR_ADAPTER_DMA_V3_PREFERRED;
    config->ScatterGather=TRUE;config->Master=TRUE;
    config->SynchronizationModel=StorSynchronizeFullDuplex;
    config->BusResetHoldTime=0;
    return YuStorageFind(extension,config);
}
static BOOLEAN Passive(PVOID extension) {
    // Record capabilities, without requiring the optional NO_SGL flag.
    PERF_CONFIGURATION_DATA perf={0};
    perf.Version=STOR_PERF_VERSION;perf.Size=sizeof(perf);
    ULONG st=StorPortInitializePerfOpts(extension,TRUE,&perf);
    if(st==STOR_STATUS_SUCCESS && (perf.Flags&STOR_PERF_NO_SGL)) {
        perf.Flags=STOR_PERF_NO_SGL;
        (void)StorPortInitializePerfOpts(extension,FALSE,&perf);
    }
    return YuStorageAcquire(extension);
}
static BOOLEAN Initialize(PVOID extension) {
    return StorPortEnablePassiveInitialization(extension,Passive);
}
static BOOLEAN Interrupt(PVOID extension) {
    // Required physical-miniport entry point. IE remains masked; passive polling
    // owns completions. Never claim an interrupt from a different device.
    return YuStorageInterrupt(extension);
}
static BOOLEAN Reset(PVOID extension,ULONG path) {
    (void)path;YuStorageAdapter *a=extension;
    InterlockedExchange(&a->stopping,1);
    // Never claim a successful reset while a worker or DMA can still own an SRB.
    return YuStorageStop(a) && YuStorageRestart(a);
}
static SCSI_ADAPTER_CONTROL_STATUS Control(PVOID extension,SCSI_ADAPTER_CONTROL_TYPE type,PVOID parameters) {
    YuStorageAdapter *a=extension;
    if(type==ScsiQuerySupportedControlTypes) {
        PSCSI_SUPPORTED_CONTROL_TYPE_LIST list=parameters;
        if(list->MaxControlType>ScsiStopAdapter) list->SupportedTypeList[ScsiStopAdapter]=TRUE;
        if(list->MaxControlType>ScsiRestartAdapter) list->SupportedTypeList[ScsiRestartAdapter]=TRUE;
        return ScsiAdapterControlSuccess;
    }
    if(type==ScsiStopAdapter) {
        InterlockedExchange(&a->stopping,1);
        return YuStorageStop(a)?ScsiAdapterControlSuccess:ScsiAdapterControlUnsuccessful;
    }
    if(type==ScsiRestartAdapter)
        return YuStorageRestart(a)?ScsiAdapterControlSuccess:ScsiAdapterControlUnsuccessful;
    return ScsiAdapterControlUnsuccessful;
}
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT object,PUNICODE_STRING registry) {
    HW_INITIALIZATION_DATA h;RtlZeroMemory(&h,sizeof(h));
    h.HwInitializationDataSize=sizeof(h);
    // Let Storport select the physical PDO's bus interface on ARM64/ACPI,
    // matching Microsoft's StorAHCI ARM64 enumeration path.
    h.AdapterInterfaceType=InterfaceTypeUndefined;
    h.DeviceExtensionSize=sizeof(YuStorageAdapter);
    h.HwFindAdapter=Find;h.HwInitialize=Initialize;h.HwStartIo=Start;
    h.HwResetBus=Reset;h.HwAdapterControl=Control;h.HwInterrupt=Interrupt;
    h.NumberOfAccessRanges=6;
    // CPU copies use only the system mapping owned by Storport for this SRB.
    h.MapBuffers=STOR_MAP_NON_READ_WRITE_BUFFERS;h.NeedPhysicalAddresses=TRUE;
    h.TaggedQueuing=TRUE;h.MultipleRequestPerLu=TRUE;h.AutoRequestSense=TRUE;
    h.SrbTypeFlags=SRB_TYPE_FLAG_SCSI_REQUEST_BLOCK;
    h.AddressTypeFlags=ADDRESS_TYPE_FLAG_BTL8;
    h.FeatureSupport=STOR_FEATURE_ADAPTER_NOT_REQUIRE_IO_PORT|STOR_FEATURE_SET_ADAPTER_INTERFACE_TYPE;
    return (NTSTATUS)StorPortInitialize(object,registry,&h,NULL);
}
