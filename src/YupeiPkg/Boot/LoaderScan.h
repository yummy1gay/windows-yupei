// SPDX-License-Identifier: BSD-2-Clause-Patent
// Winload may be loaded from a pool whose EFI allocation happened much earlier.
// Recheck live, allocated loader RAM immediately before the existing KEP hook.
// GetMemoryMap uses preallocated storage and never changes the caller's MapKey.
#pragma once
extern EFI_PHYSICAL_ADDRESS mWinloadBase;
extern BOOLEAN IsWinloadMemory (EFI_PHYSICAL_ADDRESS Base, EFI_PHYSICAL_ADDRESS End);
extern EFI_STATUS EFIAPI KepExitBootServicesHook (EFI_HANDLE Image, UINTN MapKey);

STATIC EFI_EXIT_BOOT_SERVICES mYupeiPreviousExit;
STATIC UINT64 mYupeiMapWords[8192];

STATIC BOOLEAN
LoaderRam (CONST EFI_MEMORY_DESCRIPTOR *D)
{
  return (D->Type == EfiLoaderCode || D->Type == EfiLoaderData) &&
         !(D->Attribute & EFI_MEMORY_RP) && !(D->PhysicalStart & 0xFFF) &&
         D->NumberOfPages && D->NumberOfPages <= MAX_UINT64 / EFI_PAGE_SIZE &&
         D->PhysicalStart <= MAX_UINT64 - EFI_PAGES_TO_SIZE (D->NumberOfPages);
}

STATIC UINT64
LoaderSpanEnd (UINT64 Start, UINTN MapSize, UINTN DescriptorSize)
{
  UINT64 Cursor = Start;
  UINT64 Limit = Start <= MAX_UINT64 - 0x1000000 ? Start + 0x1000000 : MAX_UINT64;
  // Attributes can split one image across adjacent EFI descriptors.
  for (UINTN Pass = 0; Pass <= MapSize / DescriptorSize; ++Pass) {
    UINT64 Next = Cursor;
    for (UINTN Offset = 0; Offset < MapSize; Offset += DescriptorSize) {
      CONST EFI_MEMORY_DESCRIPTOR *D = (VOID *)((UINT8 *)mYupeiMapWords + Offset);
      if (!LoaderRam (D) || D->PhysicalStart > Cursor) continue;
      UINT64 End = D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages);
      if (End > Next) Next = End < Limit ? End : Limit;
    }
    if (Next == Cursor || Next == Limit) return Next;
    Cursor = Next;
  }
  return Cursor;
}

STATIC VOID
FindAllocatedWinload (VOID)
{
  UINTN MapSize = sizeof (mYupeiMapWords), Key = 0, DescriptorSize = 0;
  UINT32 Version = 0;
  EFI_STATUS Status = gBS->GetMemoryMap (&MapSize, (VOID *)mYupeiMapWords,
                                         &Key, &DescriptorSize, &Version);
  if (EFI_ERROR (Status) || DescriptorSize < sizeof (EFI_MEMORY_DESCRIPTOR) ||
      MapSize > sizeof (mYupeiMapWords) || MapSize % DescriptorSize || Version != 1)
    return;
  for (UINTN Offset = 0; Offset < MapSize; Offset += DescriptorSize) {
    CONST EFI_MEMORY_DESCRIPTOR *D = (VOID *)((UINT8 *)mYupeiMapWords + Offset);
    if (!LoaderRam (D)) continue;
    UINT64 End = D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages);
    for (UINT64 P = D->PhysicalStart; P < End; P += EFI_PAGE_SIZE) {
      if (*(volatile UINT16 *)(UINTN)P != EFI_IMAGE_DOS_SIGNATURE) continue;
      UINT64 SpanEnd = LoaderSpanEnd (P, MapSize, DescriptorSize);
      if (SpanEnd > P && IsWinloadMemory (P, SpanEnd)) return;
    }
  }
}

STATIC EFI_STATUS EFIAPI
YupeiLoaderExit (EFI_HANDLE Image, UINTN MapKey)
{
  gBS->ExitBootServices = mYupeiPreviousExit;
  gBS->Hdr.CRC32 = 0;
  gBS->CalculateCrc32 (gBS, sizeof (EFI_BOOT_SERVICES), &gBS->Hdr.CRC32);
  if (!mWinloadBase) FindAllocatedWinload ();
  return mYupeiPreviousExit (Image, MapKey);
}

STATIC EFI_STATUS
InstallLoaderScan (VOID)
{
  // Preserve the established hook chain. Never invoke an uninitialized KEP.
  if (gBS->ExitBootServices != KepExitBootServicesHook) return EFI_NOT_READY;
  mYupeiPreviousExit = gBS->ExitBootServices;
  gBS->ExitBootServices = YupeiLoaderExit;
  gBS->Hdr.CRC32 = 0;
  return gBS->CalculateCrc32 (gBS, sizeof (EFI_BOOT_SERVICES), &gBS->Hdr.CRC32);
}
