// SPDX-License-Identifier: BSD-2-Clause-Patent
// RAM boot has no persistent RTC. Take UTC from the host at shim packaging
// and advance it with the ARM counter. No PMIC or Android clock writes.
#include <Uefi.h>
#include <Library/RealTimeClockLib.h>
#include <Library/TimerLib.h>
#include <Library/TimeBaseLib.h>

STATIC UINT64 BaseSeconds;
STATIC UINT64 BaseCounter;
STATIC UINT64 Frequency;

EFI_STATUS EFIAPI LibRtcInitialize(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  CONST volatile UINT64 *Handoff=(CONST volatile UINT64 *)(UINTN)0xA7650000;
  BaseSeconds=Handoff[7];
  Frequency=GetPerformanceCounterProperties(NULL,NULL);
  BaseCounter=GetPerformanceCounter();
  if(Handoff[0]!=0x4d41524945505559ULL || !Frequency ||
     BaseSeconds<1704067200ULL || BaseSeconds>=4102444800ULL) return EFI_DEVICE_ERROR;
  return EFI_SUCCESS;
}
EFI_STATUS EFIAPI LibGetTime(EFI_TIME *Time, EFI_TIME_CAPABILITIES *Capabilities) {
  if(!Time) return EFI_INVALID_PARAMETER;
  UINT64 Ticks=GetPerformanceCounter()-BaseCounter;
  EpochToEfiTime(BaseSeconds+Ticks/Frequency,Time);
  Time->Nanosecond=(UINT32)((Ticks%Frequency)*1000000000ULL/Frequency);
  Time->TimeZone=0;
  Time->Daylight=0;
  Time->Pad1=0;
  Time->Pad2=0;
  if(Capabilities) {
    Capabilities->Accuracy=0;
    Capabilities->Resolution=(UINT32)Frequency;
    Capabilities->SetsToZero=FALSE;
  }
  return EFI_SUCCESS;
}
EFI_STATUS EFIAPI LibSetTime(EFI_TIME *Time) {return EFI_UNSUPPORTED;}
EFI_STATUS EFIAPI LibGetWakeupTime(BOOLEAN *Enabled,BOOLEAN *Pending,EFI_TIME *Time) {return EFI_UNSUPPORTED;}
EFI_STATUS EFIAPI LibSetWakeupTime(BOOLEAN Enabled,EFI_TIME *Time) {return EFI_UNSUPPORTED;}
