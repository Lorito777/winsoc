/** @file
  WINSOC (solo emulador): disco en RAM precargado por QEMU en 0x110000000,
  para probar el arranque de Windows sin flashear la tablet.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Protocol/RamDisk.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#define DISK_BASE  0x110000000ULL
#define DISK_SIZE  0x32000000ULL      // 800 MB

EFI_STATUS
EFIAPI
WinsocQemuDiskEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_RAM_DISK_PROTOCOL     *RamDisk;
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  EFI_STATUS                Status;

  Status = gBS->LocateProtocol (&gEfiRamDiskProtocolGuid, NULL, (VOID **)&RamDisk);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = RamDisk->Register (DISK_BASE, DISK_SIZE, &gEfiVirtualDiskGuid, NULL, &Dp);
  DEBUG ((DEBUG_INFO, "\x01[WINSOC]\x05 Disco de prueba (QEMU): %r\n", Status));
  return Status;
}
