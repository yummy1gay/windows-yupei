// SPDX-License-Identifier: MIT
// Small environment adapter for the same bounded UFS transport used by Storport.
#pragma once
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
typedef UINT8 *PUCHAR;
typedef VOID *PVOID;
typedef UINT32 *PULONG;
typedef UINT64 *PULONG64;
typedef UINT64 ULONGLONG;
typedef struct {INT64 QuadPart;} LARGE_INTEGER;
typedef struct {UINT64 QuadPart;} YU_EFI_PHYSICAL_ADDRESS;
#define PHYSICAL_ADDRESS YU_EFI_PHYSICAL_ADDRESS
#define READ_REGISTER_ULONG(p) MmioRead32((UINTN)(p))
#define READ_REGISTER_ULONG64(p) MmioRead64((UINTN)(p))
#define WRITE_REGISTER_ULONG(p,v) MmioWrite32((UINTN)(p),(v))
#define WRITE_REGISTER_ULONG64(p,v) MmioWrite64((UINTN)(p),(v))
#define KernelMode 0
STATIC UINT64 KeQueryInterruptTime(VOID) { return GetTimeInNanoSecond(GetPerformanceCounter())/100; }
STATIC VOID KeDelayExecutionThread(UINTN Mode,UINTN Alert,LARGE_INTEGER *Delay) {
  MicroSecondDelay((UINTN)(-Delay->QuadPart/10));
}
#define YU_MARK(stage,detail) ((void)(stage),(void)(detail),1)
#define YU_UFS_EFI
