/** @file
  WINSOC - reinicio y apagado por el PMIC SC2730 (igual que el kernel de
  Samsung). El PSCI del firmware seguro de esta tablet no reinicia: la
  tablet se quedaba congelada al elegir "Reset".

  Funciona tambien despues de ExitBootServices (Windows lo usa para
  reiniciar/apagar), por eso la direccion del bus ADI se registra como
  memoria "runtime" y se convierte al mapa virtual del sistema operativo.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/IoLib.h>
#include <Library/ResetSystemLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Guid/EventGroup.h>

#define ADI_PHYS          0x32100000UL
#define ADI_SIZE          0x00030000UL      // controlador + ventana de esclavos
#define RD_CMD            0x28
#define RD_DATA           0x2C
#define FIFO_STS          0x30
#define FIFO_EMPTY        BIT10
#define FIFO_FULL         BIT11
#define RD_BUSY           BIT31
#define SLAVE             0x20000

// SC2730
#define RST_STATUS        0x1BAC
#define SWRST_CTRL0       0x1BF8
#define SOFT_RST_HW       0x1824
#define PWR_PD_HW         0x1820
#define SLP_CTRL          0x1A48
#define REG_RST_EN        BIT4
#define REG_SOFT_RST      BIT0
#define LDO_XTL_EN        BIT2
#define PWR_OFF_EN        BIT0
#define HWRST_NORMAL      0x40

STATIC UINTN      mAdi = ADI_PHYS;
STATIC EFI_EVENT  mVirtualEvent;

STATIC
VOID
AdiWrite (
  UINT32  Reg,
  UINT32  Val
  )
{
  UINTN  T;

  for (T = 0; T < 100000; T++) {
    if (MmioRead32 (mAdi + FIFO_STS) & FIFO_EMPTY) {
      break;
    }
  }

  for (T = 0; T < 100000; T++) {
    if (!(MmioRead32 (mAdi + FIFO_STS) & FIFO_FULL)) {
      MmioWrite32 (mAdi + SLAVE + Reg, Val);
      return;
    }
  }
}

STATIC
UINT32
AdiRead (
  UINT32  Reg
  )
{
  UINTN   T;
  UINT32  V;

  MmioWrite32 (mAdi + RD_CMD, (UINT32)(ADI_PHYS + SLAVE + Reg));
  for (T = 0; T < 100000; T++) {
    V = MmioRead32 (mAdi + RD_DATA);
    if (!(V & RD_BUSY)) {
      return V & 0xFFFF;
    }
  }

  return 0;
}

STATIC
VOID
Hang (
  VOID
  )
{
  for ( ; ; ) {
    CpuDeadLoop ();
  }
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  UINT32  V;

  V = AdiRead (RST_STATUS);
  AdiWrite (RST_STATUS, (V & ~0xFFU) | HWRST_NORMAL);
  AdiWrite (SWRST_CTRL0, AdiRead (SWRST_CTRL0) | REG_RST_EN);
  AdiWrite (SOFT_RST_HW, AdiRead (SOFT_RST_HW) | REG_SOFT_RST);
  MicroSecondDelay (1000000);
  Hang ();
}

VOID
EFIAPI
ResetWarm (
  VOID
  )
{
  ResetCold ();
}

VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  AdiWrite (SLP_CTRL, LDO_XTL_EN);
  AdiWrite (PWR_PD_HW, PWR_OFF_EN);
  MicroSecondDelay (1000000);
  Hang ();
}

VOID
EFIAPI
ResetPlatformSpecific (
  IN UINTN  DataSize,
  IN VOID   *ResetData
  )
{
  ResetCold ();
}

VOID
EFIAPI
ResetSystem (
  IN EFI_RESET_TYPE  ResetType,
  IN EFI_STATUS      ResetStatus,
  IN UINTN           DataSize,
  IN VOID            *ResetData OPTIONAL
  )
{
  switch (ResetType) {
    case EfiResetShutdown:
      ResetShutdown ();
      break;
    default:
      ResetCold ();
      break;
  }
}

STATIC
VOID
EFIAPI
OnVirtualAddressChange (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EfiConvertPointer (0, (VOID **)&mAdi);
}

EFI_STATUS
EFIAPI
WinsocResetSystemLibConstructor (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Desc;
  EFI_STATUS                       Status;

  Status = gDS->GetMemorySpaceDescriptor (ADI_PHYS, &Desc);
  if (!EFI_ERROR (Status) && (Desc.GcdMemoryType == EfiGcdMemoryTypeNonExistent)) {
    gDS->AddMemorySpace (EfiGcdMemoryTypeMemoryMappedIo, ADI_PHYS, ADI_SIZE, EFI_MEMORY_UC | EFI_MEMORY_RUNTIME);
  }

  gDS->SetMemorySpaceAttributes (ADI_PHYS, ADI_SIZE, EFI_MEMORY_UC | EFI_MEMORY_RUNTIME);

  return gBS->CreateEventEx (
                EVT_NOTIFY_SIGNAL,
                TPL_NOTIFY,
                OnVirtualAddressChange,
                NULL,
                &gEfiEventVirtualAddressChangeGuid,
                &mVirtualEvent
                );
}
