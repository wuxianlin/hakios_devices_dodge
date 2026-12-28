/**
  XNU loader for dodge (OnePlus 13), stage 0: diagnostics, watchdog, payload start.

  The common repository's XnuLoader is redwood's: it writes to "logdump" (a partition this
  phone does not have -- the log was lost silently) and it starts the payload with the
  Qualcomm virtual watchdog still armed (XBL leaves it running and nothing in the firmware
  pets it, so the phone resets ~30 s in -- the boot died right there: the HakiOS banner,
  a black screen as the loader cleared it, and a reset before the loader ever answered).
  This override, carried by the device repository as its uefi/files, keeps redwood's
  structure and adds what the phone needs:

    - the log goes to "rawdump", this phone's crash-dump partition, and it is flushed
      BEFORE the payload starts: whatever happens after, the evidence is on the flash;
    - the payload address is checked with a translation (AT) before it is read: reading
      it unmapped takes the firmware down;
    - the virtual watchdog (hh_virt_wdt) is stretched and turned off before the payload
      starts; the XNU loader re-arms and pets it once it runs ("watchdog: ..." in its log).

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include <Protocol/BlockIo.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/PartitionInfo.h>

#include "XnuLoader.h"

#define LOG_SIZE  SIZE_256KB

STATIC CHAR8  *mLog;
STATIC UINTN   mLogLen;

STATIC VOID FlushLog (VOID);

EFI_STATUS
XnuLogInit ()
{
  if (mLog == NULL) {
    mLog = AllocateZeroPool (LOG_SIZE);
  }

  return mLog != NULL ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}

VOID
EFIAPI
XnuLog (
  IN CONST CHAR8 *Format,
  ...)
{
  VA_LIST Marker;

  if (mLog == NULL || mLogLen >= LOG_SIZE - 512) {
    return;
  }

  VA_START (Marker, Format);
  mLogLen += AsciiVSPrint (mLog + mLogLen, LOG_SIZE - mLogLen, Format, Marker);
  VA_END (Marker);
}

#define READ_SYSREG(Name) ({ UINT64 _Value; __asm__ volatile ("mrs %0, " #Name : "=r" (_Value)); _Value; })

// A translation check (AT instruction) first: the payload address is only mapped when the
// device's memory map lists it; reading it unmapped would take the firmware down.
STATIC
BOOLEAN
Mapped (
  IN UINT64 Address)
{
  UINT64 El, Par;

  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (El));
  if (El == 4) {
    __asm__ volatile ("at s1e1r, %1; isb; mrs %0, par_el1" : "=r" (Par) : "r" (Address) : "memory");
  } else {
    __asm__ volatile ("at s1e2r, %1; isb; mrs %0, par_el1" : "=r" (Par) : "r" (Address) : "memory");
  }

  return (Par & BIT0) == 0;
}

// Qualcomm hypervisor virtual watchdog (hh_virt_wdt) SMCs: XBL leaves it running and nothing
// in this firmware pets it, so the phone resets ~30 s in. Turn it off and stretch the time;
// the XNU loader re-arms and pets it once it runs ("watchdog: ..." in its log).
STATIC
UINT64
SmcCall (
  IN UINT64 X0,
  IN UINT64 X1,
  IN UINT64 X2)
{
  register UINT64 x0 __asm__ ("x0") = X0;
  register UINT64 x1 __asm__ ("x1") = X1;
  register UINT64 x2 __asm__ ("x2") = X2;

  __asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2)
                    : : "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17");
  return x0;
}

#define VIRT_WDT_CONTROL  0x86000005ULL
#define VIRT_WDT_STATUS   0x86000006ULL
#define VIRT_WDT_PET      0x86000007ULL
#define VIRT_WDT_SETTIME  0x86000008ULL

VOID
XnuLogFlush ()
{
  FlushLog ();
}

VOID
WdtNeutralize ()
{
  UINT64 SetTime = SmcCall (VIRT_WDT_SETTIME, 0xfff0, 0xfff0); /* 16 bits of ms: ~65 s */
  UINT64 Control = SmcCall (VIRT_WDT_CONTROL, 0, 0);           /* 0: both timers off */
  UINT64 Pet     = SmcCall (VIRT_WDT_PET, 0, 0);
  UINT64 Status  = SmcCall (VIRT_WDT_STATUS, 0, 0);

  XnuLog ("[vwdt] status=%lx set_time=%lx control=%lx pet=%lx\n", Status, SetTime, Control, Pet);
}

STATIC
EFI_BLOCK_IO_PROTOCOL *
FindPartition (
  IN CONST CHAR16 *Name)
{
  EFI_STATUS  Status;
  EFI_HANDLE *Handles;
  UINTN       Count;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return NULL;
  }

  for (UINTN i = 0; i < Count; i++) {
    EFI_PARTITION_INFO_PROTOCOL *Info;
    EFI_BLOCK_IO_PROTOCOL       *BlockIo;

    Status = gBS->HandleProtocol (Handles[i], &gEfiPartitionInfoProtocolGuid, (VOID **)&Info);
    if (EFI_ERROR (Status) || Info->Type != PARTITION_TYPE_GPT) {
      continue;
    }

    if (StrnCmp (Info->Info.Gpt.PartitionName, Name, 36) != 0) {
      continue;
    }

    Status = gBS->HandleProtocol (Handles[i], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo);
    if (!EFI_ERROR (Status)) {
      return BlockIo;
    }
  }

  return NULL;
}

STATIC
VOID
FlushLog ()
{
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  UINTN                  BlockSize;
  UINTN                  WriteSize;

  BlockIo = FindPartition (XNU_LOG_PARTITION);
  if (BlockIo == NULL) {
    return;
  }

  BlockSize = BlockIo->Media->BlockSize;
  WriteSize = ALIGN_VALUE (mLogLen + 1, BlockSize);

  Status = BlockIo->WriteBlocks (BlockIo, BlockIo->Media->MediaId, 0, WriteSize, mLog);
  if (!EFI_ERROR (Status)) {
    BlockIo->FlushBlocks (BlockIo);
  }
}

//
// The payload is a list of named blobs. If it carries "loader.efi", that is
// the real XNU loader: start it straight from memory, so the loader can be
// iterated on without rebuilding this firmware.
//
STATIC
VOID
StartPayloadLoader ()
{
  XNU_PAYLOAD_HEADER *Header = (XNU_PAYLOAD_HEADER *)XNU_PAYLOAD_BASE;
  XNU_PAYLOAD_ENTRY  *Entry;
  UINT8              *Cursor;
  UINT8              *End;
  EFI_STATUS          Status;
  EFI_HANDLE          Handle;

  if (!Mapped ((UINT64)Header)) {
    XnuLog ("[payload] base=%lx NOT MAPPED\n", (UINT64)XNU_PAYLOAD_BASE);
    return;
  }

  if (Header->Magic != XNU_PAYLOAD_MAGIC || Header->Size > XNU_PAYLOAD_MAX_SIZE) {
    XnuLog ("[payload] base=%lx magic=%08x size=%x (no container)\n",
         (UINT64)XNU_PAYLOAD_BASE, Header->Magic, Header->Size);
    return;
  }

  Cursor = (UINT8 *)(Header + 1);
  End    = Cursor + Header->Size;

  while (Cursor + sizeof (XNU_PAYLOAD_ENTRY) <= End) {
    Entry = (XNU_PAYLOAD_ENTRY *)Cursor;

    if (Entry->Name[0] == 0) {
      break;
    }

    if (AsciiStrnCmp (Entry->Name, "loader.efi", sizeof (Entry->Name)) == 0) {
      XnuLog ("[payload] loader.efi at %lx size=%x: LoadImage...\n", (UINT64)(Entry + 1), Entry->Size);
      FlushLog ();

      Status = gBS->LoadImage (FALSE, gImageHandle, NULL, Entry + 1, Entry->Size, &Handle);
      if (EFI_ERROR (Status)) {
        XnuLog ("[payload] LoadImage: %r\n", Status);
        return;
      }

      XnuLog ("[payload] StartImage...\n");
      FlushLog ();

      Status = gBS->StartImage (Handle, NULL, NULL);
      XnuLog ("[payload] StartImage returned: %r\n", Status);
      return;
    }

    Cursor += sizeof (XNU_PAYLOAD_ENTRY) + ALIGN_VALUE (Entry->Size, 16);
  }

  XnuLog ("[payload] no loader.efi in the container\n");
}

STATIC
VOID
LogCpu ()
{
  XnuLog ("[cpu]\n");
  XnuLog ("CurrentEL=%lx\n", READ_SYSREG (CurrentEL) >> 2);
  XnuLog ("MIDR_EL1=%016lx\n", READ_SYSREG (MIDR_EL1));
  XnuLog ("ID_AA64MMFR0_EL1=%016lx\n", READ_SYSREG (ID_AA64MMFR0_EL1));
  XnuLog ("ID_AA64MMFR1_EL1=%016lx\n", READ_SYSREG (ID_AA64MMFR1_EL1));
  XnuLog ("ID_AA64MMFR2_EL1=%016lx\n", READ_SYSREG (ID_AA64MMFR2_EL1));
  XnuLog ("ID_AA64PFR0_EL1=%016lx\n", READ_SYSREG (ID_AA64PFR0_EL1));
  XnuLog ("ID_AA64PFR1_EL1=%016lx\n", READ_SYSREG (ID_AA64PFR1_EL1));
  XnuLog ("ID_AA64ISAR0_EL1=%016lx\n", READ_SYSREG (ID_AA64ISAR0_EL1));
  XnuLog ("ID_AA64ISAR1_EL1=%016lx\n", READ_SYSREG (ID_AA64ISAR1_EL1));
  XnuLog ("ID_AA64DFR0_EL1=%016lx\n", READ_SYSREG (ID_AA64DFR0_EL1));
  XnuLog ("SCTLR_EL1=%016lx\n", READ_SYSREG (SCTLR_EL1));
  XnuLog ("TCR_EL1=%016lx\n", READ_SYSREG (TCR_EL1));
  XnuLog ("MAIR_EL1=%016lx\n", READ_SYSREG (MAIR_EL1));
  XnuLog ("TTBR0_EL1=%016lx\n", READ_SYSREG (TTBR0_EL1));
  XnuLog ("VBAR_EL1=%016lx\n", READ_SYSREG (VBAR_EL1));
  XnuLog ("CNTFRQ_EL0=%ld\n", READ_SYSREG (CNTFRQ_EL0));
  XnuLog ("MPIDR_EL1=%016lx\n", READ_SYSREG (MPIDR_EL1));
  XnuLog ("DAIF=%lx\n", READ_SYSREG (DAIF));
}

STATIC
VOID
LogDisplay ()
{
  EFI_STATUS                    Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;

  XnuLog ("[display]\n");

  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status)) {
    XnuLog ("gop=missing status=%r\n", Status);
    return;
  }

  XnuLog ("fb_base=%lx fb_size=%lx\n", Gop->Mode->FrameBufferBase, (UINT64)Gop->Mode->FrameBufferSize);
  XnuLog ("width=%d height=%d stride=%d format=%d\n",
       Gop->Mode->Info->HorizontalResolution, Gop->Mode->Info->VerticalResolution,
       Gop->Mode->Info->PixelsPerScanLine, Gop->Mode->Info->PixelFormat);
}

STATIC
VOID
LogMemoryMap ()
{
  EFI_STATUS             Status;
  EFI_MEMORY_DESCRIPTOR *Map;
  UINTN                  MapSize = 0;
  UINTN                  MapKey;
  UINTN                  DescSize;
  UINT32                 DescVersion;

  XnuLog ("[memmap]\n");

  Status = gBS->GetMemoryMap (&MapSize, NULL, &MapKey, &DescSize, &DescVersion);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    XnuLog ("getmemorymap status=%r\n", Status);
    return;
  }

  MapSize += SIZE_4KB;
  Map      = AllocatePool (MapSize);
  if (Map == NULL) {
    return;
  }

  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVersion);
  if (EFI_ERROR (Status)) {
    XnuLog ("getmemorymap status=%r\n", Status);
    return;
  }

  for (UINTN Offset = 0; Offset < MapSize; Offset += DescSize) {
    EFI_MEMORY_DESCRIPTOR *Desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Offset);

    XnuLog ("%016lx %016lx type=%d attr=%lx\n", Desc->PhysicalStart,
         Desc->PhysicalStart + EFI_PAGES_TO_SIZE (Desc->NumberOfPages), Desc->Type, Desc->Attribute);
  }

  FreePool (Map);
}

STATIC
VOID
LogPayload ()
{
  XNU_PAYLOAD_HEADER *Header = (XNU_PAYLOAD_HEADER *)XNU_PAYLOAD_BASE;

  XnuLog ("[payload]\n");
  XnuLog ("base=%lx mapped=%d magic=%08x size=%x\n", (UINT64)XNU_PAYLOAD_BASE,
       Mapped ((UINT64)Header), Header->Magic, Header->Size);
}

STATIC
VOID
LogPersistence ()
{
  //
  // Does RAM written before a reset survive it? The kernel bring-up needs a
  // place for progress markers. Uses the tail of the reserved payload region.
  // (Device registers are deliberately not probed here: an MMIO read of the
  // IMEM / watchdog blocks took a synchronous exception on this platform.)
  //
  UINT32 *Ram = (UINT32 *)(UINTN)(XNU_PAYLOAD_BASE + XNU_PAYLOAD_MAX_SIZE - SIZE_4KB);

  XnuLog ("[persistence]\n");
  XnuLog ("ram_before=%08x %08x\n", Ram[0], Ram[1]);

  Ram[1] = (Ram[0] == XNU_MARKER_MAGIC) ? Ram[1] + 1 : 1;
  Ram[0] = XNU_MARKER_MAGIC;

  XnuLog ("ram_after=%08x %08x\n", Ram[0], Ram[1]);
}

VOID
XnuLoaderMain ()
{
  EFI_TIME Time;

  mLog = AllocateZeroPool (LOG_SIZE);
  if (mLog != NULL) {
    XnuLog ("== XNULOADER LOG dodge v1 ==\n");

    if (!EFI_ERROR (gRT->GetTime (&Time, NULL))) {
      XnuLog ("time=%04d-%02d-%02d %02d:%02d:%02d\n", Time.Year, Time.Month, Time.Day, Time.Hour, Time.Minute, Time.Second);
    }

    FlushLog ();
    WdtNeutralize ();
    FlushLog ();
    LogCpu ();
    FlushLog ();
    LogDisplay ();
    FlushLog ();
    LogMemoryMap ();
    FlushLog ();
    LogPayload ();
    FlushLog ();
    LogPersistence ();
    XnuLog ("== BEFORE PAYLOAD ==\n");
    FlushLog ();
  }

  // Normally does not return; whatever it leaves behind, the log above is on the flash.
  StartPayloadLoader ();

  if (mLog != NULL) {
    XnuLog ("== END ==\n");
    FlushLog ();
  }

  // The phone is unattended: always come back to Android.
  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
}
