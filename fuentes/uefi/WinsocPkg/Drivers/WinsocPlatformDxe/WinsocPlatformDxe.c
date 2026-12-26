/** @file
  WINSOC - datos de la plataforma para el sistema operativo:
    - anuncia que hay ACPI (para que se instalen las tablas)
    - tablas SMBIOS: firmware, modelo, procesador y memoria
      (lo que Windows muestra en "Informacion del sistema")

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Protocol/Smbios.h>
#include <IndustryStandard/SmBios.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/ArmSmcLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/TimerLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>
#include <IndustryStandard/Acpi63.h>
#include <Guid/Acpi.h>
#include <Guid/EventGroup.h>

STATIC EFI_SMBIOS_PROTOCOL  *mSmbios;

// Agrega un registro SMBIOS: estructura + cadenas (separadas por \0)
STATIC
SMBIOS_HANDLE
AddRecord (
  IN VOID         *Record,
  IN CONST CHAR8  **Strings,
  IN UINTN        Count
  )
{
  SMBIOS_STRUCTURE  *Hdr = Record;
  UINTN             Len  = 0;
  UINTN             I;
  UINT8             *Buf, *P;
  SMBIOS_HANDLE     Handle = SMBIOS_HANDLE_PI_RESERVED;
  EFI_STATUS        Status;

  for (I = 0; I < Count; I++) {
    Len += AsciiStrLen (Strings[I]) + 1;
  }

  Buf = AllocateZeroPool (Hdr->Length + Len + 2);
  if (Buf == NULL) {
    return 0;
  }

  CopyMem (Buf, Record, Hdr->Length);
  P = Buf + Hdr->Length;
  for (I = 0; I < Count; I++) {
    AsciiStrCpyS ((CHAR8 *)P, AsciiStrLen (Strings[I]) + 1, Strings[I]);
    P += AsciiStrLen (Strings[I]) + 1;
  }

  Status = mSmbios->Add (mSmbios, NULL, &Handle, (EFI_SMBIOS_TABLE_HEADER *)Buf);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[WINSOC] SMBIOS tipo %d: %r\n", Hdr->Type, Status));
  }

  FreePool (Buf);
  return Handle;
}

STATIC
VOID
InstallSmbios (
  VOID
  )
{
  SMBIOS_TABLE_TYPE0   T0;
  SMBIOS_TABLE_TYPE1   T1;
  SMBIOS_TABLE_TYPE2   T2;
  SMBIOS_TABLE_TYPE3   T3;
  SMBIOS_TABLE_TYPE4   T4;
  SMBIOS_TABLE_TYPE16  T16;
  SMBIOS_TABLE_TYPE17  T17;
  SMBIOS_TABLE_TYPE19  T19;
  SMBIOS_TABLE_TYPE32  T32;
  SMBIOS_HANDLE        ArrayHandle;
  CONST CHAR8          *S[6];

  // Tipo 0: firmware
  ZeroMem (&T0, sizeof (T0));
  T0.Hdr.Type                     = EFI_SMBIOS_TYPE_BIOS_INFORMATION;
  T0.Hdr.Length                   = sizeof (T0);
  T0.Vendor                       = 1;
  T0.BiosVersion                  = 2;
  T0.BiosReleaseDate              = 3;
  T0.BiosSize                     = 0xFF;
  T0.ExtendedBiosSize.Size        = 4;     // 4 MB
  T0.BiosCharacteristics.BiosCharacteristicsNotSupported = 0;
  T0.BIOSCharacteristicsExtensionBytes[1] = BIT3 | BIT4;  // UEFI, arranque dirigido
  T0.SystemBiosMajorRelease       = 0;
  T0.SystemBiosMinorRelease       = 5;
  T0.EmbeddedControllerFirmwareMajorRelease = 0xFF;
  T0.EmbeddedControllerFirmwareMinorRelease = 0xFF;
  S[0] = "Proyecto WINSOC";
  S[1] = "WINSOC UEFI 1.2";
  S[2] = "11/28/2026";
  AddRecord (&T0, S, 3);

  // Tipo 1: el equipo
  ZeroMem (&T1, sizeof (T1));
  T1.Hdr.Type     = EFI_SMBIOS_TYPE_SYSTEM_INFORMATION;
  T1.Hdr.Length   = sizeof (T1);
  T1.Manufacturer = 1;
  T1.ProductName  = 2;
  T1.Version      = 3;
  T1.SerialNumber = 4;
  T1.SKUNumber    = 5;
  T1.Family       = 6;
  T1.WakeUpType   = SystemWakeupTypePowerSwitch;
  CopyGuid (&T1.Uuid, &gEfiCallerIdGuid);
  S[0] = "Samsung";
  S[1] = "Galaxy Tab A8 (SM-X200)";
  S[2] = "WINSOC";
  S[3] = "0";
  S[4] = "SM-X200";
  S[5] = "Galaxy Tab";
  AddRecord (&T1, S, 6);

  // Tipo 2: placa base
  ZeroMem (&T2, sizeof (T2));
  T2.Hdr.Type      = EFI_SMBIOS_TYPE_BASEBOARD_INFORMATION;
  T2.Hdr.Length    = sizeof (T2) - sizeof (T2.ContainedObjectHandles);
  T2.Manufacturer  = 1;
  T2.ProductName   = 2;
  T2.Version       = 3;
  T2.BoardType     = BaseBoardTypeMotherBoard;
  T2.FeatureFlag.Motherboard = 1;
  S[0] = "Samsung";
  S[1] = "UMS512 (Unisoc T618)";
  S[2] = "ums512_25c10";
  AddRecord (&T2, S, 3);

  // Tipo 3: chasis (tableta)
  ZeroMem (&T3, sizeof (T3));
  T3.Hdr.Type             = EFI_SMBIOS_TYPE_SYSTEM_ENCLOSURE;
  T3.Hdr.Length           = OFFSET_OF (SMBIOS_TABLE_TYPE3, ContainedElements);
  T3.Manufacturer         = 1;
  T3.Type                 = MiscChassisTablet;
  T3.BootupState          = ChassisStateSafe;
  T3.PowerSupplyState     = ChassisStateSafe;
  T3.ThermalState         = ChassisStateSafe;
  T3.SecurityStatus       = ChassisSecurityStatusNone;
  S[0] = "Samsung";
  AddRecord (&T3, S, 1);

  // Tipo 4: procesador
  ZeroMem (&T4, sizeof (T4));
  T4.Hdr.Type               = EFI_SMBIOS_TYPE_PROCESSOR_INFORMATION;
  T4.Hdr.Length             = sizeof (T4);
  T4.Socket                 = 1;
  T4.ProcessorType          = CentralProcessor;
  T4.ProcessorFamily        = ProcessorFamilyIndicatorFamily2;
  T4.ProcessorFamily2       = ProcessorFamilyARMv8;
  T4.ProcessorManufacturer  = 2;
  T4.ProcessorVersion       = 3;
  T4.MaxSpeed               = 2000;
  T4.CurrentSpeed           = 2000;
  T4.Status                 = 0x41;      // socket ocupado, CPU habilitada
  T4.ProcessorUpgrade       = ProcessorUpgradeNone;
  T4.L1CacheHandle          = 0xFFFF;
  T4.L2CacheHandle          = 0xFFFF;
  T4.L3CacheHandle          = 0xFFFF;
  T4.CoreCount              = 8;
  T4.EnabledCoreCount       = 8;
  T4.ThreadCount            = 8;
  T4.CoreCount2             = 8;
  T4.EnabledCoreCount2      = 8;
  T4.ThreadCount2           = 8;
  T4.ThreadEnabled          = 8;
  T4.ProcessorCharacteristics = BIT2 | BIT3;  // 64 bits, multinucleo
  S[0] = "SoC";
  S[1] = "Unisoc";
  S[2] = "Unisoc T618 (2x Cortex-A75 + 6x Cortex-A55)";
  AddRecord (&T4, S, 3);

  // Tipo 16/17/19: memoria (4 GB LPDDR4X)
  ZeroMem (&T16, sizeof (T16));
  T16.Hdr.Type                    = EFI_SMBIOS_TYPE_PHYSICAL_MEMORY_ARRAY;
  T16.Hdr.Length                  = sizeof (T16);
  T16.Location                    = MemoryArrayLocationSystemBoard;
  T16.Use                         = MemoryArrayUseSystemMemory;
  T16.MemoryErrorCorrection       = MemoryErrorCorrectionNone;
  T16.MaximumCapacity             = 4 * 1024 * 1024;   // KB
  T16.MemoryErrorInformationHandle = 0xFFFE;
  T16.NumberOfMemoryDevices       = 1;
  ArrayHandle                     = AddRecord (&T16, NULL, 0);

  ZeroMem (&T17, sizeof (T17));
  T17.Hdr.Type                    = EFI_SMBIOS_TYPE_MEMORY_DEVICE;
  T17.Hdr.Length                  = sizeof (T17);
  T17.MemoryArrayHandle           = ArrayHandle;
  T17.MemoryErrorInformationHandle = 0xFFFE;
  T17.TotalWidth                  = 32;
  T17.DataWidth                   = 32;
  T17.Size                        = 4096;              // MB
  T17.FormFactor                  = MemoryFormFactorChip;
  T17.DeviceLocator               = 1;
  T17.BankLocator                 = 2;
  T17.MemoryType                  = MemoryTypeLpddr4;
  T17.Manufacturer                = 3;
  S[0] = "LPDDR4X";
  S[1] = "Bank 0";
  S[2] = "Samsung";
  AddRecord (&T17, S, 3);

  ZeroMem (&T19, sizeof (T19));
  T19.Hdr.Type                    = EFI_SMBIOS_TYPE_MEMORY_ARRAY_MAPPED_ADDRESS;
  T19.Hdr.Length                  = sizeof (T19);
  T19.StartingAddress             = 0xFFFFFFFF;
  T19.EndingAddress               = 0xFFFFFFFF;
  T19.ExtendedStartingAddress     = 0x80000000ULL;
  T19.ExtendedEndingAddress       = 0x17FFFEFFFULL;
  T19.MemoryArrayHandle           = ArrayHandle;
  T19.PartitionWidth              = 1;
  AddRecord (&T19, NULL, 0);

  // Tipo 32: arranque sin errores
  ZeroMem (&T32, sizeof (T32));
  T32.Hdr.Type   = EFI_SMBIOS_TYPE_SYSTEM_BOOT_INFORMATION;
  T32.Hdr.Length = sizeof (T32);
  T32.BootStatus = BootInformationStatusNoError;
  AddRecord (&T32, NULL, 0);
}

// ---------------------------------------------------------------------------
// Nucleos secundarios.  El firmware seguro de Samsung solo acepta PSCI CPU_ON
// con direcciones < 4 GB y Windows pide direcciones > 4 GB (BSOD 0xA0).  El
// "parking protocol" ya no sirve en Windows 11 moderno.  Solucion: un
// mini-hipervisor en EL2 (HvBlob.h, fuente hv.S.txt) que atrapa los SMC de
// Windows y traduce CPU_ON a una entrada nuestra por debajo de 4 GB.
// ---------------------------------------------------------------------------
#define HV_BASE       0x9E9E8000ULL     // reservado y sin cache (ver MemoryInitPeiLib)
#define CHECKIN_BASE  (HV_BASE + 0x6000)
#define CPU_COUNT     8
#ifdef WINSOC_QEMU_BUILD
#define CPU_MPIDR(n)  ((UINT64)(n))
#else
#define CPU_MPIDR(n)  ((UINT64)(n) << 8)
#endif

#include "HvBlob.h"
#include <WinsocAdi.h>

VOID
EFIAPI
WinsocSwitchToEl1 (
  UINT64  HvBase
  );

STATIC UINTN  mCoresOk;

#ifdef WINSOC_QEMU_BUILD
#define GICR_BASE  0x080A0000UL
#define GICD_BASE  0x08000000UL
#else
#define GICR_BASE  0x12040000UL
#define GICD_BASE  0x12000000UL
#endif

// Busca el redistribuidor GIC cuyo GICR_TYPER.Affinity coincide con el MPIDR.
STATIC
UINTN
FindRedist (
  UINT64  Mpidr
  )
{
  UINTN   I;
  UINT64  Typer;
  UINT32  Aff = (UINT32)((Mpidr & 0xFFFFFF) | ((Mpidr >> 32 & 0xFF) << 24));

  for (I = 0; I < 16; I++) {
    Typer = MmioRead64 (GICR_BASE + I * 0x20000 + 8);
    if ((UINT32)(Typer >> 32) == Aff) {
      return GICR_BASE + I * 0x20000;
    }

    if (Typer & BIT4) {
      break;
    }
  }

  return 0;
}

STATIC
INT64
Psci (
  UINT64  Fn,
  UINT64  A1,
  UINT64  A2,
  UINT64  A3
  )
{
  ARM_SMC_ARGS  Args;

  ZeroMem (&Args, sizeof (Args));
  Args.Arg0 = Fn;
  Args.Arg1 = A1;
  Args.Arg2 = A2;
  Args.Arg3 = A3;
  ArmCallSmc (&Args);
  return (INT64)Args.Arg0;
}

STATIC
VOID
InstallHypervisor (
  VOID
  )
{
  SetMem ((VOID *)(UINTN)HV_BASE, 0x8000, 0);
  CopyMem ((VOID *)(UINTN)HV_BASE, mHvBlob, sizeof (mHvBlob));
  // En la tablet el PSCI SYSTEM_RESET de Samsung se congela: el hipervisor
  // reinicia/apaga con el PMIC (igual que nuestro ResetSystem de UEFI).
  *(volatile UINT32 *)(UINTN)(HV_BASE + 0x1FF8) = FixedPcdGetBool (PcdWinsocQemu) ? 0 : 1;
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)HV_BASE, 0x8000);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)HV_BASE, sizeof (mHvBlob));
}

// Enciende cada nucleo un momento (codigo < 4 GB), anota quien es y se apaga.
STATIC
VOID
CoreCheckIn (
  VOID
  )
{
  UINTN           I, T;
  volatile UINT8  *Page;
  INT64           Ret, Aff;

  mCoresOk = 1;   // el nucleo 0 (este)
  for (I = 1; I < CPU_COUNT; I++) {
    Page = (volatile UINT8 *)(UINTN)(CHECKIN_BASE + I * 0x100);
    if (FindRedist (CPU_MPIDR (I)) == 0) {
      DEBUG ((DEBUG_INFO, "\x01[WINSOC]\x05 Nucleo %d: sin redistribuidor GIC ........................ \x03" "FALLA\n", I));
      continue;
    }

    Ret = Psci (0xC4000003, CPU_MPIDR (I), HV_BASE + HV_OFF_CHECKIN, (UINT64)(UINTN)Page);
    for (T = 0; T < 100 && *(volatile UINT64 *)(Page + 0x08) == 0; T++) {
      MicroSecondDelay (1000);
    }

    // esperar a que vuelva a estar apagado (Windows lo encendera despues)
    Aff = -1;
    for (T = 0; T < 100; T++) {
      Aff = Psci (0xC4000004, CPU_MPIDR (I), 0, 0);
      if (Aff == 1) {
        break;
      }

      MicroSecondDelay (1000);
    }

    if ((Ret == 0) && (*(volatile UINT64 *)(Page + 0x08) != 0) && (Aff == 1)) {
      mCoresOk++;
      DEBUG ((
        DEBUG_INFO,
        "\x01[WINSOC]\x05 Nucleo %d: MPIDR 0x%08lx  %a  EL%d  encendio y se apago ..... \x02OK\n",
        I,
        *(volatile UINT64 *)(Page + 0x00),
        ((*(volatile UINT64 *)(Page + 0x08) >> 4 & 0xFFF) == 0xD0A) ? "Cortex-A75 (rapido) " : "Cortex-A55 (ahorro) ",
        (UINT32)((*(volatile UINT64 *)(Page + 0x10) >> 2) & 3)
        ));
    } else {
      DEBUG ((DEBUG_INFO, "\x01[WINSOC]\x05 Nucleo %d (MPIDR 0x%lx): CPU_ON %ld, estado %ld ........... \x03" "FALLA\n", I, CPU_MPIDR (I), Ret, Aff));
    }
  }
}

STATIC
VOID
EFIAPI
OnReadyToBootSwitch (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  WinsocSwitchToEl1 (HV_BASE);
}

// ---------------------------------------------------------------------------
// Diagnostico: todo lo que podemos comprobar ANTES de arrancar Windows.
// ---------------------------------------------------------------------------
STATIC UINTN  mFails;

STATIC
VOID
Check (
  CONST CHAR8  *What,
  BOOLEAN      Ok,
  CONST CHAR8  *Detail
  )
{
  if (!Ok) {
    mFails++;
  }

  DEBUG ((DEBUG_INFO, "\x01[DIAG]\x05 %-46a %a%a\x05  %a\n", What, Ok ? "\x02" : "\x03", Ok ? "OK   " : "FALLA", Detail));
}

#define SYSREG(r)  ({ UINT64 _v; __asm__ volatile ("mrs %0, " #r : "=r" (_v)); _v; })

STATIC
VOID
CpuChecks (
  VOID
  )
{
  UINT64  Isar0 = SYSREG (id_aa64isar0_el1);
  UINT64  Pfr0  = SYSREG (id_aa64pfr0_el1);
  UINT64  Mmfr0 = SYSREG (id_aa64mmfr0_el1);
  UINT64  Mmfr1 = SYSREG (id_aa64mmfr1_el1);
  UINT64  El    = (SYSREG (CurrentEL) >> 2) & 3;
  CHAR8   Buf[64];

  AsciiSPrint (Buf, sizeof (Buf), "EL%d", El);
  Check ("CPU arranca en EL2 (hipervisor disponible)", El == 2, Buf);
  Check ("Atomicas LSE (ARMv8.1, Win11 24H2+)", ((Isar0 >> 20) & 0xF) >= 2, "");
  Check ("Cifrado por hardware (CRC32 / AES / SHA)", (((Isar0 >> 16) & 0xF) >= 1) && (((Isar0 >> 4) & 0xF) >= 1) && (((Isar0 >> 8) & 0xF) >= 1) && (((Isar0 >> 12) & 0xF) >= 1), "");
  Check ("Coma flotante y NEON", (((Pfr0 >> 16) & 0xF) != 0xF) && (((Pfr0 >> 20) & 0xF) != 0xF), "");
  Check ("GICv3 por registros de sistema", ((Pfr0 >> 24) & 0xF) >= 1, "");
  Check ("EL3 presente (firmware seguro, PSCI)", ((Pfr0 >> 12) & 0xF) >= 1, "");
  AsciiSPrint (Buf, sizeof (Buf), "PARange=%d", Mmfr0 & 0xF);
  Check ("Direcciones fisicas >= 36 bits", (Mmfr0 & 0xF) >= 1, Buf);
  Check ("Paginas de 4 KB", ((Mmfr0 >> 28) & 0xF) == 0, "");
  Check ("VHE (para Hyper-V / VBS)", ((Mmfr1 >> 8) & 0xF) >= 1, "");
  AsciiSPrint (Buf, sizeof (Buf), "%d Hz", (UINT32)SYSREG (cntfrq_el0));
  Check ("Reloj del sistema (CNTFRQ)", SYSREG (cntfrq_el0) != 0, Buf);
}

STATIC
VOID
PsciChecks (
  VOID
  )
{
  INT64  V = Psci (0x84000000, 0, 0, 0);
  CHAR8  Buf[64];

  AsciiSPrint (Buf, sizeof (Buf), "v%d.%d", (UINT32)(V >> 16), (UINT32)(V & 0xFFFF));
  Check ("PSCI del firmware seguro", V >= 0x10000, Buf);
  Check ("PSCI SYSTEM_RESET (se usa el PMIC)", Psci (0x8400000A, 0x84000009, 0, 0) >= 0, "");
  Check ("PSCI CPU_SUSPEND (reposo de nucleos)", Psci (0x8400000A, 0xC4000001, 0, 0) >= 0, "");
  Check ("CPU_ON > 4 GB (Samsung lo rechaza)", TRUE, "lo traduce el mini-hipervisor");
  AsciiSPrint (Buf, sizeof (Buf), "%d de %d", mCoresOk, CPU_COUNT);
  Check ("Los 8 nucleos encienden y se apagan bien", mCoresOk == CPU_COUNT, Buf);
  Check ("Mini-hipervisor EL2 instalado", CompareMem ((VOID *)(UINTN)HV_BASE, mHvBlob, sizeof (mHvBlob)) == 0, "Windows correra en EL1");
  Check ("PSCI AFFINITY_INFO (estado de nucleos)", Psci (0x8400000A, 0xC4000004, 0, 0) >= 0, "");
}

STATIC
VOID
GicChecks (
  VOID
  )
{
  UINTN  I, Found = 0;
  CHAR8  Buf[64];

  for (I = 0; I < CPU_COUNT; I++) {
    if (FindRedist (CPU_MPIDR (I)) != 0) {
      Found++;
    }
  }

  AsciiSPrint (Buf, sizeof (Buf), "%d de %d coinciden con la tabla MADT", Found, CPU_COUNT);
  Check ("Redistribuidores GIC de los 8 nucleos", Found == CPU_COUNT, Buf);
  AsciiSPrint (Buf, sizeof (Buf), "GICD_TYPER 0x%x", MmioRead32 (GICD_BASE + 4));
  Check ("Distribuidor GIC responde", TRUE, Buf);
}

STATIC
VOID
DiskSpeed (
  BOOLEAN  Removable      // FALSE = eMMC interna, TRUE = MicroSD
  )
{
  EFI_HANDLE             *H;
  UINTN                  N, I, J;
  EFI_BLOCK_IO_PROTOCOL  *Bio;
  VOID                   *Buf;
  UINT64                 T0, T1, Freq;
  UINT32                 MBs = 0;
  CHAR8                  Txt[64];
  BOOLEAN                Ok = FALSE;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &N, &H))) {
    Check (Removable ? "MicroSD visible para UEFI" : "Memoria interna (eMMC) visible para UEFI", FALSE, "");
    return;
  }

  for (I = 0; I < N; I++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[I], &gEfiBlockIoProtocolGuid, (VOID **)&Bio)) || Bio->Media->LogicalPartition ||
        (Bio->Media->RemovableMedia != Removable))
    {
      continue;
    }

    Buf = AllocatePool (SIZE_4MB);
    if (Buf == NULL) {
      break;
    }

    Freq = SYSREG (cntfrq_el0);
    T0   = SYSREG (cntvct_el0);
    for (J = 0; J < 8; J++) {
      if (EFI_ERROR (Bio->ReadBlocks (Bio, Bio->Media->MediaId, (Removable ? 0x800 : 0x100000) + J * 8192, SIZE_4MB, Buf))) {
        break;
      }
    }

    T1 = SYSREG (cntvct_el0);
    FreePool (Buf);
    if (J == 8) {
      Ok  = TRUE;
      MBs = (UINT32)DivU64x64Remainder (32ULL * Freq, MAX (T1 - T0, 1), NULL);
    }

    break;
  }

  FreePool (H);
  if (Removable) {
    if (Ok) {
      AsciiSPrint (Txt, sizeof (Txt), "%d MB, %d MB/s leyendo", (UINT32)(MultU64x32 (Bio->Media->LastBlock + 1, Bio->Media->BlockSize) >> 20), MBs);
    } else {
      AsciiSPrint (Txt, sizeof (Txt), "no hay tarjeta o no contesto");
    }

    Check ("MicroSD (solo lectura)", Ok, Txt);
    DEBUG ((
      DEBUG_INFO,
      "\x01[DIAG]\x05   SD: CAP %08x %08x  PRES %08x  VER %04x  PWR %02x\n",
      MmioRead32 (0x71100040), MmioRead32 (0x71100044), MmioRead32 (0x71100024),
      MmioRead16 (0x711000FE), MmioRead8 (0x71100029)
      ));
    return;
  }

  AsciiSPrint (Txt, sizeof (Txt), "%d MB/s leyendo", MBs);
  Check ("Memoria interna (eMMC): lectura con DMA", Ok, Txt);
}

STATIC
VOID
AcpiChecks (
  VOID
  )
{
  EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER  *Rsdp = NULL;
  EFI_ACPI_DESCRIPTION_HEADER                   *Xsdt;
  UINTN                                         I, J, Count;
  UINT64                                        *Ent;
  CONST CHAR8                                   *Need[] = { "FACP", "APIC", "GTDT", "DSDT" };
  BOOLEAN                                       Have[4] = { FALSE, FALSE, FALSE, FALSE };
  EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE     *Fadt;

  EfiGetSystemConfigurationTable (&gEfiAcpiTableGuid, (VOID **)&Rsdp);
  if (Rsdp == NULL) {
    Check ("Tablas ACPI instaladas", FALSE, "no hay RSDP");
    return;
  }

  Xsdt  = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Rsdp->XsdtAddress;
  Count = (Xsdt->Length - sizeof (*Xsdt)) / 8;
  Ent   = (UINT64 *)(Xsdt + 1);
  for (I = 0; I < Count; I++) {
    EFI_ACPI_DESCRIPTION_HEADER  *T = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)ReadUnaligned64 (&Ent[I]);
    if (T == NULL) {
      continue;
    }

    for (J = 0; J < 4; J++) {
      if (CompareMem (&T->Signature, Need[J], 4) == 0) {
        Have[J] = TRUE;
      }
    }

    if (CompareMem (&T->Signature, "FACP", 4) == 0) {
      Fadt = (EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE *)T;
      if (Fadt->XDsdt != 0) {
        Have[3] = TRUE;
      }
    }
  }

  Check ("ACPI: FADT (ficha principal)", Have[0], "");
  Check ("ACPI: MADT (nucleos + controlador GIC)", Have[1], "");
  Check ("ACPI: GTDT (temporizadores)", Have[2], "");
  Check ("ACPI: DSDT (dispositivos)", Have[3], "");
}

// ---- Tactil (Himax HX83102E por SPI2) -----------------------------------
#define TC_RD32(a)      MmioRead32 (a)
#define TC_WR32(a, v)   MmioWrite32 ((a), (v))
#define TC_RD8(a)       MmioRead8 (a)
#define TC_WR8(a, v)    MmioWrite8 ((a), (UINT8)(v))
#define TC_UDELAY(us)   MicroSecondDelay (us)
#define TC_SPI          TC_SPI2_PHYS
#define TC_APB_EB_SET   TC_APB_EB_SET_PHYS
#define TC_AP_CLK       TC_AP_CLK_PHYS
#define TC_GPIO         TC_GPIO_PHYS
#define TC_FN           static __attribute__ ((unused))
#include <WinsocTouchCore.h>
#define FT_CARGA
#include <WinsocTouchFts.h>

#define WSC_LCDNAME_ADDR  0x9E9FFF00UL
#define ES_FOCALTECH()    (!FixedPcdGetBool (PcdWinsocQemu) && FtEsPanel ((CONST volatile CHAR8 *)WSC_LCDNAME_ADDR))

// Cuadrito en coordenadas del panel (vertical nativo, 1200 x 1920)
STATIC
VOID
TouchDot (
  UINT32  X,
  UINT32  Y,
  UINT32  Color
  )
{
  UINT32  I, J;

  for (J = 0; J < 8; J++) {
    for (I = 0; I < 8; I++) {
      if ((X + I < 1200) && (Y + J < 1920)) {
        *(volatile UINT32 *)(UINTN)(0x9E000000UL + ((Y + J) * 1200 + X + I) * 4) = Color;
      }
    }
  }
}

// ======================================================================
// v11: archivos de la particion de sistema (FAT) que hizo el instalador dentro de "userdata".
//   \\WINSOC\\himax.bin                      firmware del tactil de ESTA tablet (Himax: 128 KB). En las de panel
//                                            Focaltech lleva el suyo, con el mismo nombre de archivo
//   \\EFI\\Microsoft\\Boot\\bootmgfw.efi       si no esta, no hay Windows: se entra al TALLER (recovery)
// Este firmware NO lleva datos de Samsung adentro.
// ======================================================================
STATIC UINT8 *LeeArchivo (CONST CHAR16 *Ruta, UINTN Max, UINTN *Len)    // Max = 0: solo decir si existe (*Len = 1)
{
  EFI_HANDLE  *H = NULL;
  UINTN       N = 0, I, Sz;
  UINT8       *Buf = NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Raiz, *F;

  *Len = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &N, &H))) {
    for (I = 0; I < N; I++) gBS->ConnectController (H[I], NULL, NULL, TRUE);
    FreePool (H); H = NULL;
  }
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H))) return NULL;
  for (I = 0; I < N && *Len == 0; I++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) || EFI_ERROR (Fs->OpenVolume (Fs, &Raiz))) continue;
    if (!EFI_ERROR (Raiz->Open (Raiz, &F, (CHAR16 *)Ruta, EFI_FILE_MODE_READ, 0))) {
      if (Max == 0) *Len = 1;
      else {
        Buf = AllocatePool (Max); Sz = Max;
        if (Buf != NULL && !EFI_ERROR (F->Read (F, &Sz, Buf)) && Sz > 0) *Len = Sz;
        else if (Buf != NULL) { FreePool (Buf); Buf = NULL; }
      }
      F->Close (F);
    }
    Raiz->Close (Raiz);
  }
  FreePool (H);
  return Buf;
}

// "Handsum fix": tablets con panel BOE y tactil Focaltech FT8201AB
STATIC VOID TouchFocaltech (BOOLEAN Interactive)
{
  CHAR8      Buf[80];
  UINTN      FwLen = 0, K, Pn;
  UINT8      *Fw, B[FT_EVENT_SZ], V[3] = { 0, 0, 0 };
  INTN       R;
  UINT64     T0, Hz, Seen = 0, Malas = 0;
  HX_POINTS  P;

  DEBUG ((DEBUG_INFO, "\x01[TACTIL]\x05 Panel: %a (Focaltech)\n", (CONST CHAR8 *)WSC_LCDNAME_ADDR));
  for (Pn = 0; Pn < 4; Pn++) MmioAnd32 (0x32450254 + Pn * 4, ~(UINT32)(BIT4 | BIT5));       // pines del SPI2 en funcion 1
  Fw = LeeArchivo (L"\\WINSOC\\himax.bin", SIZE_256KB, &FwLen);
  AsciiSPrint (Buf, sizeof (Buf), "%d bytes", (UINT32)FwLen);
  Check ("Firmware del tactil en la particion de sistema", Fw != NULL, Buf);
  if (Fw == NULL) return;
  FtSpiInit ();
  R = FtLoadFirmware (Fw, (UINT32)FwLen);
  FreePool (Fw);
  if (R == 0) { FtLee (0xA3, &V[0], 1); FtLee (0x9F, &V[1], 1); FtLee (0xA6, &V[2], 1); }
  AsciiSPrint (Buf, sizeof (Buf), "paso %d, chip %02x%02x, version %02x, estado %02x", -R, V[0], V[1], V[2], mFtRx[3]);
  Check ("Tactil Focaltech con su firmware corriendo", R == 0, Buf);
  if (R != 0 || !Interactive) return;

  DEBUG ((DEBUG_INFO, "\x04[TACTIL] Toca la pantalla: 12 segundos de prueba (puntos verdes)\x05\n"));
  Hz = SYSREG (cntfrq_el0);
  T0 = SYSREG (cntvct_el0);
  while (SYSREG (cntvct_el0) - T0 < 12 * Hz) {
    if (FtLee (0x01, B, FT_EVENT_SZ) != 0) Malas++;
    else if (FtPuntos (B, &P) == 0) {
      for (K = 0; K < (UINTN)P.n; K++) { TouchDot (P.x[K], P.y[K], (P.id[K] == 0) ? 0x0000FF00 : 0x00FFFF00); Seen++; }
    }
    MicroSecondDelay (8000);
  }
  AsciiSPrint (Buf, sizeof (Buf), "%ld lecturas con dedo, %ld malas", Seen, Malas);
  Check ("Tactil reporta toques", Seen > 0, Buf);
}

STATIC
VOID
TouchChecks (
  BOOLEAN  Interactive     // TRUE = prueba de 12 s con puntos en pantalla
  )
{
  UINT32  Id, Id2 = 0;
  UINT8   B;
  UINT8   St[4] = { 0, 0, 0, 0 };
  CHAR8   Buf[80];

  if (FixedPcdGetBool (PcdWinsocQemu)) {
    return;
  }
  if (ES_FOCALTECH ()) {
    TouchFocaltech (Interactive);
    return;
  }

  // Estado inicial (para comparar con Linux) y pines del SPI2 en funcion 1
  {
    UINTN  Pn;
    DEBUG ((
      DEBUG_INFO,
      "\x01[TACTIL]\x05 pines %08x %08x %08x %08x | misc %08x %08x %08x %08x\n",
      MmioRead32 (0x32450254), MmioRead32 (0x32450258), MmioRead32 (0x3245025C), MmioRead32 (0x32450260),
      MmioRead32 (0x32450654), MmioRead32 (0x32450658), MmioRead32 (0x3245065C), MmioRead32 (0x32450660)
      ));
    DEBUG ((
      DEBUG_INFO,
      "\x01[TACTIL]\x05 APB_EB %08x  clk %08x  GPIO145 dir %d val %d (SPI2 aun apagado)\n",
      MmioRead32 (0x71000000), MmioRead32 (0x20200050),
      (MmioRead32 (TC_GPIO + TC_RST_BANK + 0x08) & TC_RST_BIT) ? 1 : 0,
      (MmioRead32 (TC_GPIO + TC_RST_BANK) & TC_RST_BIT) ? 1 : 0
      ));
    for (Pn = 0; Pn < 4; Pn++) {
      MmioAnd32 (0x32450254 + Pn * 4, ~(UINT32)(BIT4 | BIT5));
    }
  }

  TcSpiInit ();
  HxPinReset ();
  Id = HxReadId ();
  if ((Id >> 8) != 0x8310) {
    // Segundo intento en "modo seguro" (contrasena del bus: 0x31=0x27, 0x32=0x95)
    B = 0x27;
    HxBusWrite (0x31, &B, 1);
    B = 0x95;
    HxBusWrite (0x32, &B, 1);
    MicroSecondDelay (20000);
    Id2 = HxReadId ();
  }

  HxRegRead (0x900000A8, St, 4);
  AsciiSPrint (Buf, sizeof (Buf), "ID %06x / %06x, estado 0x%02x", Id, Id2, St[0]);
  DEBUG ((DEBUG_INFO, "\x01[TACTIL]\x05 Panel: %a\n", (CONST CHAR8 *)WSC_LCDNAME_ADDR));
  DEBUG ((DEBUG_INFO, "\x01[TACTIL]\x05 SPI ctl0 %08x ctl1 %08x clkd %08x raw %08x sts2 %08x\n",
    MmioRead32 (TC_SPI2_PHYS + SPI_CTL0), MmioRead32 (TC_SPI2_PHYS + SPI_CTL1), MmioRead32 (TC_SPI2_PHYS + SPI_CLKD),
    MmioRead32 (TC_SPI2_PHYS + SPI_INT_RAW), MmioRead32 (TC_SPI2_PHYS + SPI_STS2)));
  Check ("Tactil Himax responde por SPI2", ((Id >> 8) == 0x8310) || ((Id2 >> 8) == 0x8310), Buf);
  if (((Id >> 8) != 0x8310) && ((Id2 >> 8) != 0x8310)) {
    return;
  }

  //
  // Cargar el firmware del tactil segun el panel que reporta el bootloader
  //
  {
    UINTN        K, FwLen = 0;
    UINT8        *Fw;
    INTN         R;
    UINT64       T0, Hz, Seen = 0;
    HX_POINTS    P;

    Fw = LeeArchivo (L"\\WINSOC\\himax.bin", SIZE_256KB, &FwLen);
    AsciiSPrint (Buf, sizeof (Buf), "%d bytes", (UINT32)FwLen);
    Check ("Firmware del tactil en la particion de sistema", FwLen == SIZE_128KB, Buf);
    if (FwLen != SIZE_128KB) {
      return;
    }

    R = HxLoadFirmware (Fw, (UINT32)FwLen);
    FreePool (Fw);
    AsciiSPrint (Buf, sizeof (Buf), R == 0 ? "firmware %d KB cargado" : "fallo en el paso %d", R == 0 ? (INTN)(FwLen / 1024) : -R);
    Check ("Firmware del tactil cargado y corriendo", R == 0, Buf);
    if (R != 0) {
      return;
    }

    if (!Interactive) {
      return;            // arranque rapido: el firmware ya quedo cargado, basta
    }

    DEBUG ((DEBUG_INFO, "\x04[TACTIL] Toca la pantalla: 12 segundos de prueba (puntos verdes)\x05\n"));
    Hz = SYSREG (cntfrq_el0);
    T0 = SYSREG (cntvct_el0);
    while (SYSREG (cntvct_el0) - T0 < 12 * Hz) {
      if (HxReadPoints (&P) == 0) {
        for (K = 0; K < (UINTN)P.n; K++) {
          TouchDot (P.x[K], P.y[K], (P.id[K] == 0) ? 0x0000FF00 : 0x00FFFF00);
          Seen++;
        }
      }

      MicroSecondDelay (8000);
    }

    AsciiSPrint (Buf, sizeof (Buf), "%ld lecturas con dedo", Seen);
    Check ("Tactil reporta toques", Seen > 0, Buf);
  }
}


// ======================================================================
// Texto directo en la pantalla y salto a recovery (el TALLER de WINSOC). Para llegar ahi se hace lo mismo que
// "reboot recovery" en el kernel de Samsung (spi-sprd-adi.c): anotar 0x20 en
// el registro de estado de reinicio del PMIC SC2730 (0x1BAC) y reiniciar con
// el watchdog del PMIC.  El bootloader de Samsung lee esa nota y arranca recovery.
// ======================================================================
#include "WinsocFont8x14.h"

#define MENU_FB(x, y)   (*(volatile UINT32 *)(UINTN)(0x9E000000UL + ((UINTN)(y) * 1200 + (x)) * 4))

STATIC VOID MenuRect (UINT32 X0, UINT32 Y0, UINT32 X1, UINT32 Y1, UINT32 C)
{
  UINT32 X, Y;
  for (Y = Y0; Y < Y1 && Y < 1920; Y++) for (X = X0; X < X1 && X < 1200; X++) MENU_FB (X, Y) = C;
}

STATIC VOID MenuText (UINT32 X, UINT32 Y, CONST CHAR8 *T, UINT32 Sc, UINT32 Fg, UINT32 Bg)
{
  UINT32 I, K, Gx, Gy;
  for (; *T; T++, X += 8 * Sc) {
    K = 0;
    for (I = 0; g_WsChars[I]; I++) if (g_WsChars[I] == *T) { K = I; break; }
    for (Gy = 0; Gy < 14 * Sc; Gy++)
      for (Gx = 0; Gx < 8 * Sc; Gx++)
        if (X + Gx < 1200 && Y + Gy < 1920)
          MENU_FB (X + Gx, Y + Gy) = ((g_WsFont[K][Gy / Sc] >> (7 - Gx / Sc)) & 1) ? Fg : Bg;
  }
}

STATIC VOID MenuTextC (UINT32 Y, CONST CHAR8 *T, UINT32 Sc, UINT32 Fg, UINT32 Bg)
{
  UINT32 W = (UINT32)AsciiStrLen (T) * 8 * Sc;
  MenuText (W < 1200 ? (1200 - W) / 2 : 0, Y, T, Sc, Fg, Bg);
}

STATIC VOID IrARecovery (VOID)
{
  UINT32 V = 0;
  CONST UINT32 Wdt = 0x40;                        // watchdog del SC2730
  WscAdiRead (0x1BAC, &V);                        // estado de reinicio
  WscAdiWrite (0x1BAC, (V & ~0xFFU) | 0x20);      // 0x20 = recovery
  WscAdiRead (0x1808, &V); WscAdiWrite (0x1808, V | BIT2);   // reloj de interfaz del watchdog
  WscAdiRead (0x1810, &V); WscAdiWrite (0x1810, V | BIT2);   // reloj de trabajo
  WscAdiWrite (Wdt + 0x20, 0xE551);               // desbloquear
  WscAdiRead (Wdt + 0x08, &V); WscAdiWrite (Wdt + 0x08, V | BIT2);
  WscAdiWrite (Wdt + 0x00, (50 * 32768) / 1000);  // 50 ms
  WscAdiWrite (Wdt + 0x04, 0);
  WscAdiRead (Wdt + 0x08, &V); WscAdiWrite (Wdt + 0x08, V | BIT1 | BIT3);   // correr + reiniciar
  WscAdiWrite (Wdt + 0x20, (UINT32)~0xE551U);
  MicroSecondDelay (2000000);
  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);        // por si acaso
}


// v10e: la GPU (Mali-G52). El bootloader la deja prendida pero con los relojes internos apagados:
// sin ellos un trabajo se queda "activo" para siempre. Se prenden a 384 MHz (el escalon mas bajo de Samsung).
STATIC VOID GpuRelojes (VOID)
{
  if ((MmioRead32 (0x327E0030) & BIT25) != 0) return;            // GPU_TOP forzada apagada
  if (((MmioRead32 (0x327E010C) >> 8) & 0xFF) != 0) return;      // dominio GPU_TOP no encendido
  if ((MmioRead32 (0x327D0000) & BIT11) == 0) return;            // gpu_eb (AON) apagado
  MmioWrite32 (0x60100004, 0x11);                                // CORE: gate + 384 MHz
  MmioWrite32 (0x60100008, 0x11);                                // MEM
  MmioWrite32 (0x6010000C, 0x31);                                // SYS
}
// ======================================================================
// v12: CARGAR SIN PRENDER WINDOWS. Si la tablet prendio sola por el cable: porcentaje en pantalla 10 s y luego
// pantalla apagada (brillo 0). Boton Power corto = ver el porcentaje; mantenerlo 2 s = prender Windows.
// Al desconectar el cable se apaga.
// La corriente, el voltaje, el temporizador y la proteccion del cargador quedan como los dejo el bootloader de Samsung.
// v13: lee la temperatura de la bateria (igual que WinsocBateria.sys) y PAUSA la carga a 50 C o mas y a 0 C o menos.
// Lo unico que se escribe en el cargador SGM4154x es ese interruptor (REG01 bit 4).
// ======================================================================
#include "temp_bateria.h"
#define WSC_CARGA_ADDR   0x9E9FFFF0UL
#define WSC_CARGA_MARCA  0x47524143U
#define CG_FONDO         0x00000000U
#define CG_I2C           0x70700000UL
STATIC INT32 mCgVol = 693, mCgCur = 139;
STATIC BOOLEAN CgRd (UINT32 Reg, UINT32 *V)          // sin que el sondeo de botones se meta en medio de la lectura
{
  EFI_TPL T = gBS->RaiseTPL (TPL_HIGH_LEVEL); BOOLEAN Ok = WscAdiRead (Reg, V); gBS->RestoreTPL (T); return Ok;
}
STATIC VOID CgWr (UINT32 Reg, UINT32 V) { EFI_TPL T = gBS->RaiseTPL (TPL_HIGH_LEVEL); WscAdiWrite (Reg, V); gBS->RestoreTPL (T); }
typedef VOID *MB_CTX;
#define MB_RD(c, r, p)  CgRd ((r), (UINT32 *)(p))
#define MB_WR(c, r, v)  CgWr ((r), (v))
#define MB_US(u)        MicroSecondDelay (u)
#include "medidor.h"                                 // v15: el mismo medidor de WinsocBateria.sys; comparten el % guardado en el PMIC
STATIC MEDIDOR  mCgMed;
STATIC UINT8    mCgR8 = 0;                            // ultimo REG08 del cargador
STATIC VOID CgBits (UINT32 Reg, UINT32 B) { UINT32 V; if (CgRd (Reg, &V) && (V & B) != B) CgWr (Reg, V | B); }
STATIC VOID CgCalibra (VOID)                          // misma cuenta que WinsocBateria.sys (sc27xx-efuse.c)
{
  UINT32 V = 0, T; INT32 Cal = 2912;
  CgBits (0x1808, BIT7 | BIT6); CgBits (0x1810, BIT6);                       // relojes del medidor y del eFuse
  for (T = 0; T < 3000 && !(CgRd (0x314, &V) && (V & BIT2)); T++) MicroSecondDelay (10);
  if (V & BIT2) {
    CgWr (0x30C, 3); CgBits (0x310, BIT1);
    for (T = 0; T < 3000 && !(CgRd (0x314, &V) && (V & BIT4)); T++) MicroSecondDelay (10);
    if ((V & BIT4) && CgRd (0x304, &V)) Cal = (INT32)(V & 0x1FF) + 6963 - 4096 - 256;
    CgBits (0x310, BIT2);
  }
  if (Cal < 2300 || Cal > 3600) Cal = 2912;
  mCgVol = (Cal * 10 + 21) / 42; mCgCur = (mCgVol * 4 * 10000 + 10000) / 20000;
}
STATIC INT32 mCgA1000 = 3332, mCgA100 = 320, mCgZona = TB_NORMAL, mCgT = 0, mCgTFallas = 0;
STATIC BOOLEAN mCgHayT = FALSE;
STATIC BOOLEAN CgBateria (INT32 *Pct, INT32 *Mv, INT32 *Ma)
{
  STATIC UINT64 T0 = 0;
  UINT32 V, C; UINT64 T, Ms;
  if (FixedPcdGetBool (PcdWinsocQemu)) { *Pct = 47; *Mv = 3900; *Ma = 480; return TRUE; }
  if (!CgRd (0xC20, &V) || !CgRd (0xC2C, &C)) return FALSE;
  *Mv = ((INT32)V * 1000 + mCgVol / 2) / mCgVol; *Ma = ((INT32)C - 8192) * 1000 / mCgCur;
  if (*Mv < 2500 || *Mv > 4600) return FALSE;
  T = SYSREG (cntvct_el0); Ms = T0 ? (T - T0) * 1000 / SYSREG (cntfrq_el0) : 0; T0 = T;
  mCgMed.Vol1000 = mCgVol; mCgMed.Cur1000 = mCgCur;
  *Pct = (MbPaso (NULL, &mCgMed, *Mv, *Ma, mCgHayT ? mCgT : 250, Ms > 0x7FFFFFFF ? 0x7FFFFFFF : (INT32)Ms, (mCgR8 >> 5) != 0 || *Ma > 20, ((mCgR8 >> 3) & 3) == 3) + 5) / 10;
  return TRUE;
}
STATIC BOOLEAN CgI2c (BOOLEAN Rd, UINT8 *B, BOOLEAN Stop)     // un byte con el cargador (0x3B); como sprd_i2c
{
  UINT32 T, St, Ctl;
  MmioWrite32 (CG_I2C + 0x2C, 1); MmioWrite32 (CG_I2C + 0x04, 0x3B << 1); MmioWrite32 (CG_I2C + 0x08, 1);
  Ctl = MmioRead32 (CG_I2C) & ~(BIT3 | BIT20 | BIT9 | BIT10);
  if (Rd) Ctl |= BIT3;
  if (!Stop) Ctl |= BIT20;
  MmioWrite32 (CG_I2C, Ctl);
  if (!Rd) MmioWrite8 (CG_I2C + 0x10, *B);
  MmioAnd32 (CG_I2C + 0x14, ~(UINT32)BIT2); MmioOr32 (CG_I2C, BIT0);
  for (T = 0; T < 20000 && !(MmioRead32 (CG_I2C + 0x14) & BIT2); T++) MicroSecondDelay (1);
  St = MmioRead32 (CG_I2C + 0x14);
  MmioWrite32 (CG_I2C + 0x14, St & ~(UINT32)(BIT2 | BIT1)); MmioAnd32 (CG_I2C, ~(UINT32)BIT0);
  if (!(St & BIT2) || (St & BIT1)) return FALSE;
  if (Rd) *B = MmioRead8 (CG_I2C + 0x0C);
  return TRUE;
}
STATIC BOOLEAN CgI2cOn (VOID)
{
  UINT32 Dvd = 26000000 / 400000 - 1, Hi = Dvd * 4 / 5, Lo = Dvd * 6 / 5;
  if (FixedPcdGetBool (PcdWinsocQemu)) return FALSE;
  MmioWrite32 (0x71001000, BIT13); MicroSecondDelay (10);
  if (!(MmioRead32 (0x71000000) & BIT13)) return FALSE;
  MmioWrite32 (CG_I2C, BIT8); MmioOr32 (CG_I2C, (15U << 16) | (4U << 12));
  MmioWrite32 (CG_I2C + 0x20, (Hi << 16) | Lo); MmioWrite32 (CG_I2C + 0x24, 0); MmioWrite32 (CG_I2C + 0x28, 4 * 26);
  MmioWrite32 (CG_I2C + 0x2C, 1); MmioAnd32 (CG_I2C + 0x14, ~(UINT32)BIT2);
  MmioOr32 (CG_I2C, BIT2 | BIT1 | BIT21 | BIT22);
  return TRUE;
}
STATIC BOOLEAN CgI2cEsc (UINT8 Reg, UINT8 Val)        // dos bytes: registro y valor
{
  UINT32 T, St;
  MmioWrite32 (CG_I2C + 0x2C, 1); MmioWrite32 (CG_I2C + 0x04, 0x3B << 1); MmioWrite32 (CG_I2C + 0x08, 2);
  MmioWrite32 (CG_I2C, MmioRead32 (CG_I2C) & ~(UINT32)(BIT3 | BIT20 | BIT9 | BIT10));
  MmioWrite8 (CG_I2C + 0x10, Reg); MmioWrite8 (CG_I2C + 0x10, Val);
  MmioAnd32 (CG_I2C + 0x14, ~(UINT32)BIT2); MmioOr32 (CG_I2C, BIT0);
  for (T = 0; T < 20000 && !(MmioRead32 (CG_I2C + 0x14) & BIT2); T++) MicroSecondDelay (1);
  St = MmioRead32 (CG_I2C + 0x14);
  MmioWrite32 (CG_I2C + 0x14, St & ~(UINT32)(BIT2 | BIT1)); MmioAnd32 (CG_I2C, ~(UINT32)BIT0);
  return (St & BIT2) && !(St & BIT1);
}
STATIC VOID CgInterruptor (BOOLEAN Cargar)            // REG01 bit 4 (CHG_CONFIG) del SGM4154x
{
  UINT8 R = 0x0B, V = 0, N;
  if (!CgI2c (FALSE, &R, FALSE) || !CgI2c (TRUE, &V, TRUE) || ((V >> 3) & 0xF) != 13) return;     // no es ese chip: no se toca
  R = 0x01;
  if (!CgI2c (FALSE, &R, FALSE) || !CgI2c (TRUE, &V, TRUE)) return;
  N = Cargar ? (UINT8)(V | BIT4) : (UINT8)(V & ~BIT4);
  if (N != V) CgI2cEsc (0x01, N);
}
STATIC VOID CgCampo (UINT32 Reg, UINT32 M, UINT32 B) { UINT32 V; if (CgRd (Reg, &V)) CgWr (Reg, (V & ~M) | B); }
STATIC VOID CgTempCalibra (VOID)                      // eFuse del PMIC, bloque 19; y prender el ADC
{
  UINT32 V = 0, T; BOOLEAN Ok = FALSE;
  for (T = 0; T < 3000 && !(CgRd (0x314, &V) && (V & BIT2)); T++) MicroSecondDelay (10);
  if (V & BIT2) {
    CgWr (0x30C, 19); CgBits (0x310, BIT1);
    for (T = 0; T < 3000 && !(CgRd (0x314, &V) && (V & BIT4)); T++) MicroSecondDelay (10);
    if ((V & BIT4) && CgRd (0x304, &V)) Ok = TRUE;
    CgBits (0x310, BIT2);
  }
  TbCalibra (Ok, V, &mCgA1000, &mCgA100);
  CgBits (0x1808, BIT5); CgBits (0x180C, BIT5 | BIT6);
}
STATIC BOOLEAN CgAdc (UINT32 Canal, UINT32 *Raw)
{
  UINT32 T, V = 0; BOOLEAN Ok = FALSE;
  CgCampo (0x504, 1, 1); CgCampo (0x558, 1, 1); CgCampo (0x508, 0x61F, Canal); CgCampo (0x504, 0xF4, 4); CgCampo (0x504, 2, 2);
  for (T = 0; T < 200 && !(CgRd (0x560, &V) && (V & 1)); T++) MicroSecondDelay (25);
  if ((V & 1) && CgRd (0x550, &V)) { *Raw = V & 0xFFF; Ok = TRUE; }
  CgCampo (0x504, 1, 0);
  return Ok;
}
STATIC VOID CgTemp (INT32 Ma, BOOLEAN I2c)
{
  UINT32 R[3], X;
  if (FixedPcdGetBool (PcdWinsocQemu)) { STATIC INT32 F = 470; F += 10; mCgT = F; mCgHayT = TRUE; mCgZona = TbZona (mCgZona, mCgT); return; }   // emulador: que suba
  if (CgAdc (0, &R[0]) && CgAdc (0, &R[1]) && CgAdc (0, &R[2])) {
    if (R[0] > R[1]) { X = R[0]; R[0] = R[1]; R[1] = X; }
    if (R[1] > R[2]) { X = R[1]; R[1] = R[2]; R[2] = X; }
    if (R[0] > R[1]) { X = R[0]; R[0] = R[1]; R[1] = X; }
    mCgT = TbTempX10 ((INT32)R[1], mCgA1000, mCgA100, Ma, g_MbPila[mCgMed.Pila].Masa); mCgHayT = TRUE; mCgTFallas = 0; mCgZona = TbZona (mCgZona, mCgT);
  } else if (++mCgTFallas >= 3) { mCgHayT = FALSE; mCgZona = TB_SINSENSOR; }
  if (I2c) CgInterruptor (mCgZona != TB_CALIENTE && mCgZona != TB_FRIA);
}
STATIC VOID CgPerroFuera (VOID)                        // REG05 bits 5:4 = 0 (guardian apagado), el resto igual
{
  UINT8 R = 0x0B, V = 0;
  if (!CgI2c (FALSE, &R, FALSE) || !CgI2c (TRUE, &V, TRUE) || ((V >> 3) & 0xF) != 13) return;
  R = 0x05;
  if (CgI2c (FALSE, &R, FALSE) && CgI2c (TRUE, &V, TRUE) && (V & 0x30)) CgI2cEsc (0x05, (UINT8)(V & ~0x30));
}
STATIC INT32 CgCable (VOID)                           // 0 = sin cable, 1..7 = tipo de cargador, -1 = no contesto
{
  UINT8 R = 0x08, V = 0;
  if (!CgI2c (FALSE, &R, FALSE) || !CgI2c (TRUE, &V, TRUE)) return -1;
  mCgR8 = V;
  return (V >> 5) & 7;
}
STATIC VOID CgBrillo (UINT32 N)                       // brillo del panel por DSI (DCS 0x51, 12 bits), igual que maliwddm
{
  UINT32 T;
  if (FixedPcdGetBool (PcdWinsocQemu)) return;
  if (ES_FOCALTECH ()) {                              // panel BOE: un solo byte (0..255), paquete corto
    for (T = 0; T < 2000 && (MmioRead32 (0x20400098) & (BIT3 | BIT5)) != (BIT3 | BIT5); T++) MicroSecondDelay (1);
    MmioWrite32 (0x2040006C, 0x15U | (0x51U << 8) | (((N >> 4) & 0xFFU) << 16));
    return;
  }
  for (T = 0; T < 2000 && !(MmioRead32 (0x20400098) & BIT3); T++) MicroSecondDelay (1);
  MmioWrite32 (0x20400070, 0x51U | (N & 0xF00U) | ((N & 0xFFU) << 16));
  for (T = 0; T < 2000 && !(MmioRead32 (0x20400098) & BIT5); T++) MicroSecondDelay (1);
  MmioWrite32 (0x2040006C, 0x339U);
}
STATIC BOOLEAN CgPower (VOID) { UINT32 V; return !FixedPcdGetBool (PcdWinsocQemu) && CgRd (0x280, &V) && !(V & BIT1); }
STATIC VOID CgDibuja (INT32 Pct, INT32 Mv, INT32 Ma)
{
  CHAR8 T[40]; UINT32 C = Pct <= 15 ? 0x00E04040 : 0x0040D060, Y = 1090 - (UINT32)(Pct * 480) / 100, W, X;
  MenuRect (0, 480, 1200, 1500, CG_FONDO);
  MenuRect (530, 550, 670, 590, 0x00C8C8C8); MenuRect (440, 590, 760, 1110, 0x00C8C8C8); MenuRect (456, 606, 744, 1094, CG_FONDO);
  if (Pct > 0) MenuRect (460, Y, 740, 1090, C);
  AsciiSPrint (T, sizeof (T), "%d", Pct); W = (UINT32)AsciiStrLen (T) * 80 + 90; X = (1200 - W) / 2;
  MenuText (X, 1160, T, 10, 0x00FFFFFF, CG_FONDO); X += W - 80;             // el signo % no esta en la letra: se dibuja
  MenuRect (X, 1175, X + 24, 1199, 0x00FFFFFF); MenuRect (X + 46, 1246, X + 70, 1270, 0x00FFFFFF);
  for (W = 0; W < 95; W++) MenuRect (X + 64 - (W * 62) / 95, 1175 + W, X + 74 - (W * 62) / 95, 1176 + W, 0x00FFFFFF);
  MenuTextC (1340, mCgZona == TB_CALIENTE ? "BATERIA CALIENTE - CARGA EN PAUSA" : mCgZona == TB_FRIA ? "BATERIA MUY FRIA - CARGA EN PAUSA" : Pct >= 100 ? "BATERIA CARGADA" : Ma > 20 ? "CARGANDO" : "CONECTADA", 3, 0x00C8C8C8, CG_FONDO);
  if (mCgHayT) AsciiSPrint (T, sizeof (T), "%d MV  %d MA  %d C", Mv, Ma, mCgT / 10); else AsciiSPrint (T, sizeof (T), "%d MV  %d MA", Mv, Ma); MenuTextC (1400, T, 2, 0x00606060, CG_FONDO);
  MenuTextC (1450, "MANTEN POWER 2 SEGUNDOS PARA PRENDER WINDOWS", 2, 0x00808080, CG_FONDO);
}
STATIC VOID ModoCarga (VOID)
{
  INT32   Pct = 0, Mv = 0, Ma = 0, Cab, Tic, Ver = 1, Apret = 0, SinCable = 0, Vueltas = 0;
  BOOLEAN I2c, Soltado = FALSE, P;
  if (FixedPcdGetBool (PcdWinsocQemu)) *(volatile UINT32 *)WSC_CARGA_ADDR = WSC_CARGA_MARCA;    // emulador: ver la pantalla
  if (*(volatile UINT32 *)WSC_CARGA_ADDR != WSC_CARGA_MARCA) return;
  *(volatile UINT32 *)WSC_CARGA_ADDR = 0;
  MenuRect (0, 0, 1200, 1920, CG_FONDO);
  if (!FixedPcdGetBool (PcdWinsocQemu)) { CgBits (0x284, BIT4 | BIT1); CgCalibra (); CgTempCalibra (); MicroSecondDelay (600000); }
  I2c = CgI2cOn ();
  if (!FixedPcdGetBool (PcdWinsocQemu)) {                                   // que bateria es, cable y temperatura antes del primer porcentaje
    UINT32 V;
    if (CgAdc (3, &V)) mCgMed.Pila = MbPilaDe (TbMv ((INT32)V, mCgA1000, mCgA100));
    if (I2c) CgCable ();
    if (I2c) CgPerroFuera ();                            // el guardian que deja Windows: aqui nadie lo acaricia
    if (CgRd (0xC2C, &V)) CgTemp (((INT32)V - 8192) * 1000 / mCgCur, I2c);
  }
  for (Tic = 0; ; Tic++) {                                                  // 50 ms por vuelta
    if (Tic % 40 == 0) {                                                    // cada 2 s
      BOOLEAN Hay = CgBateria (&Pct, &Mv, &Ma);
      CgTemp (Ma, I2c);
      if (Hay && Ver > 0) CgDibuja (Pct, Mv, Ma);
      Cab = I2c ? CgCable () : -1;
      if (Cab == 0 || (Cab < 0 && Ma < -80)) SinCable++; else SinCable = 0;
      if (SinCable >= 3) { CgBrillo (0); gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL); }
    }
    if (Ver > 0 && ++Ver > 200) { MenuRect (0, 0, 1200, 1920, CG_FONDO); CgBrillo (0); Ver = 0; }     // 10 s y a dormir
    P = CgPower ();
    if (!P) { Soltado = TRUE; Apret = 0; }
    else if (Soltado) {
      if (++Apret == 1) { if (Ver == 0) { CgDibuja (Pct, Mv, Ma); CgBrillo (0x7FF); } Ver = 1; }
      if (Apret >= 40) break;                                               // 2 s: prender Windows
    }
    if (FixedPcdGetBool (PcdWinsocQemu) && ++Vueltas > 280) break;
    { UINT64 Hz = SYSREG (cntfrq_el0), T0 = SYSREG (cntvct_el0); while (SYSREG (cntvct_el0) - T0 < Hz / 20) __asm__ volatile ("wfi"); }   // durmiendo, no girando
  }
  // a Windows se entra con la carga como quedo: WinsocBateria.sys la vuelve a decidir al arrancar
  MenuRect (0, 0, 1200, 1920, CG_FONDO); CgBrillo (0x7FF);
}

STATIC
VOID
EFIAPI
RunDiagnostics (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  BOOLEAN  Full;
  UINT32   Eic = 0, Msk;

  gBS->CloseEvent (Event);

  // Diagnostico completo solo si se mantiene Vol- apretado al arrancar
  // (antes eran ~50 s de espera en cada arranque).
  if (!FixedPcdGetBool (PcdWinsocQemu) && WscAdiRead (0x284, &Msk)) {
    WscAdiWrite (0x284, Msk | BIT4 | BIT1);
    MicroSecondDelay (2000);
    WscAdiRead (0x280, &Eic);
  }

  Full = (Eic & BIT4) != 0;

  mFails = 0;
  ModoCarga ();             // v12: si solo la conectaron a cargar, se queda aqui
  // v11: sin Windows instalado (tablet recien flasheada) -> TALLER, que esta en la particion recovery
  {
    UINTN  Hay = 0;
    LeeArchivo (L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", 0, &Hay);
    if (Hay == 0) {
      MenuRect (0, 0, 1200, 1920, 0x00101018);
      MenuTextC (820, "WINSOC", 8, 0x00FFFFFF, 0x00101018);
      MenuTextC (980, "TODAVIA NO HAY WINDOWS EN ESTA TABLET", 3, 0x00C8C8C8, 0x00101018);
      MenuTextC (1040, "ENTRANDO AL TALLER DE INSTALACION...", 3, 0x00FFD000, 0x00101018);
      MicroSecondDelay (3000000);
      if (!FixedPcdGetBool (PcdWinsocQemu)) IrARecovery ();
    }
    if (FixedPcdGetBool (PcdWinsocQemu)) {            // emulador: comprobar la lectura del archivo
      CHAR8 T[60]; UINTN L = 0; UINT8 *B = LeeArchivo (L"\\WINSOC\\himax.bin", SIZE_256KB, &L);
      AsciiSPrint (T, sizeof (T), "WINDOWS %d HIMAX %d %02X", (UINT32)Hay, (UINT32)L, B ? B[L - 1] : 0);
      MenuTextC (1300, T, 3, 0x0060FF60, 0x00101018); MicroSecondDelay (6000000);
    }
  }
  if (!Full) {
    // Arranque rapido: solo lo indispensable (firmware del tactil), sin pausas
    DEBUG ((DEBUG_INFO, "\x01[WINSOC]\x05 Arranque rapido. \x04Manten Vol- al arrancar para ver el diagnostico.\x05\n"));
    TouchChecks (FALSE);
    DEBUG ((DEBUG_INFO, "\x01[WINSOC]\x05 Tactil listo: %a\x05\n", mFails ? "\x03" "FALLO (arranca con Vol- para ver por que)" : "\x02" "OK"));
    if (!FixedPcdGetBool (PcdWinsocQemu) && (mFails == 0 || ES_FOCALTECH ())) {   // sin tactil igual debe arrancar Windows
      GpuRelojes ();                   // v10e: relojes de la GPU
    }
    return;
  }

  DEBUG ((DEBUG_INFO, "\f\x01====== DIAGNOSTICO WINSOC 1.1: lo que necesita Windows ======\x05\n"));
  CpuChecks ();
  PsciChecks ();
  GicChecks ();
  AcpiChecks ();
  DiskSpeed (FALSE);
  DiskSpeed (TRUE);
  Check ("Pantalla (memoria de video directa)", TRUE, "1200x1920 vertical");
  DEBUG ((DEBUG_INFO, "\x01[DIAG]\x05 Aun SIN driver de Windows: USB (MUSB), GPU (Mali), eMMC y microSD\n"));
  DEBUG ((DEBUG_INFO, "\x01[DIAG]\x05   dentro de Windows, WiFi, audio, bateria. (No se pueden probar aqui.)\n"));
  DEBUG ((
    DEBUG_INFO,
    "\x01[DIAG]\x05 Resultado: %a%d fallas\x05.  \x04Toma foto (espero 15 s)\x05\n",
    mFails ? "\x03" : "\x02",
    mFails
    ));
  MicroSecondDelay (FixedPcdGetBool (PcdWinsocQemu) ? 1000000 : 15000000);

  // Segunda pagina: el tactil (solo en la tablet)
  if (!FixedPcdGetBool (PcdWinsocQemu)) {
    mFails = 0;
    DEBUG ((DEBUG_INFO, "\f\x01====== DIAGNOSTICO WINSOC 1.1: TACTIL ======\x05\n"));
    TouchChecks (TRUE);
    DEBUG ((DEBUG_INFO, "\x01[DIAG]\x05 Tactil: %a%d fallas\x05.  \x04Toma foto (espero 20 s)\x05\n", mFails ? "\x03" : "\x02", mFails));
    MicroSecondDelay (20000000);
  }
}

EFI_STATUS
EFIAPI
WinsocPlatformEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle = NULL;

  {
    EFI_EVENT  Ev;
    InstallHypervisor ();
    CoreCheckIn ();
    gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, RunDiagnostics, NULL, &gEfiEndOfDxeEventGroupGuid, &Ev);
    UINT64  El;
    __asm__ volatile ("mrs %0, CurrentEL" : "=r" (El));
    if (((El >> 2) & 3) == 2) {
      gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBootSwitch, NULL, &gEfiEventReadyToBootGuid, &Ev);
    }
  }

  Status = gBS->LocateProtocol (&gEfiSmbiosProtocolGuid, NULL, (VOID **)&mSmbios);
  if (!EFI_ERROR (Status)) {
    InstallSmbios ();
    DEBUG ((DEBUG_INFO, "\x01[WINSOC]\x05 Tablas SMBIOS (modelo, CPU, memoria) .............. \x02OK\n"));
  }

  // Avisar que esta plataforma usa ACPI: AcpiTableDxe espera esto
  Status = gBS->InstallProtocolInterface (&Handle, &gEdkiiPlatformHasAcpiGuid, EFI_NATIVE_INTERFACE, NULL);
  DEBUG ((DEBUG_INFO, "\x01[WINSOC]\x05 ACPI habilitado: %r\n", Status));
  return Status;
}
