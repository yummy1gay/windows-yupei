// SPDX-License-Identifier: MIT
// Contract for the physical UFS backend; no simulated disk implementation.
#pragma once
#include <ntddk.h>
#include <storport.h>
// Evaluate MMIO readbacks in the shared controller code, as in EFI.
#define YU_MARK(stage,detail) ((void)(stage),(void)(detail),1)
typedef struct {
    PVOID backend;
    ULONGLONG blocks[6]; // Populated only by completed physical READ CAPACITY.
    volatile LONG stopping;
    DECLSPEC_ALIGN(8) UCHAR state[2048];
} YuStorageAdapter;

// Find validates translated resources but must not take over hardware yet.
ULONG YuStorageFind(YuStorageAdapter *,PPORT_CONFIGURATION_INFORMATION);
// Called only at PASSIVE_LEVEL. Own one domain for adapter lifetime.
BOOLEAN YuStorageAcquire(YuStorageAdapter *);
// Queue a validated READ/WRITE/SYNC; complete once after DMA is no longer live.
// Must support SRB timeout/reset racing with completion; never free live DMA.
BOOLEAN YuStorageQueueRequest(YuStorageAdapter *,PSCSI_REQUEST_BLOCK);
// Synchronous stop at DIRQL. No sleeps, no retained domain on success.
// Stop UTRL, isolate stream, drain translations, detach domain, then free memory.
BOOLEAN YuStorageStop(YuStorageAdapter *);
BOOLEAN YuStorageRestart(YuStorageAdapter *);
BOOLEAN YuStorageFreeWorkers(YuStorageAdapter *);
VOID YuStorageTimer(PVOID);
BOOLEAN YuStorageInterrupt(YuStorageAdapter *);
PVOID YuStorageBuffer(YuStorageAdapter *,PSCSI_REQUEST_BLOCK,ULONG);
VOID YuStoragePublish(YuStorageAdapter *,PSCSI_REQUEST_BLOCK,PVOID,ULONG);
