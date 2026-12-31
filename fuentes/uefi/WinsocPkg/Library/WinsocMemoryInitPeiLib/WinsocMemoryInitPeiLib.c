/** @file
  Proyecto WINSOC - mapa de memoria del Galaxy Tab A8 (4 GB).

  Copiado del mapa que vio Linux (/proc/iomem + /reserved-memory del DTB):
  - La RAM empieza en 0x80000000 y llega hasta lo que diga el nodo /memory.
  - Dos huecos "no-map" no se tocan NUNCA (ni se mapean en la MMU):
      0x81FF0000 +64K  (rebootescrow)
      0x8F000000 +11M  (sec_debug + ss_plog)
  - El resto de reservas (modem, TrustZone, audio, DSP...) se mapean como RAM
    (igual que hacia Linux) pero se marcan como "Reserved" para que ni UEFI
    ni Windows las usen.
  - La memoria de video (logobuffer) va sin cache para que lo que dibujamos
    aparezca en pantalla al instante.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiPei.h>

#include <Library/ArmMmuLib.h>
#include <Library/ArmLib.h>
#include <Library/DebugLib.h>
#include <WinsocIdioma.h>
#include <Library/HobLib.h>
#include <Library/PcdLib.h>
#include <Library/IoLib.h>
#include <Library/BaseMemoryLib.h>
#include <WinsocScreen.h>

VOID
BuildMemoryTypeInformationHob (
  VOID
  );

typedef struct {
  UINT64         Base;
  UINT64         Size;
  CONST CHAR8    *Name;
} WSC_RESERVED;

STATIC CONST WSC_RESERVED  mReserved[] = {
  { 0x80000000,  0x00001000, "ddrbist"       },
  { 0x80001000,  0x00001000, "sysdumpinfo"   },
  { 0x87500000,  0x00300000, "audio"         },
  { 0x87800000,  0x00800000, "sipc"          },
  { 0x88000000,  0x00300000, "sp-ddr"        },
  { 0x88300000,  0x00080000, "sipc_ss"       },
  { 0x89000000,  0x00600000, "audiodsp"      },
  { 0x89600000,  0x05500000, "cp-modem"      },
  { 0x92400000,  0x00080000, "uboot_log"     },
  { 0x94000000,  0x00040000, "sml"           },
  { 0x94040000,  0x05FC0000, "tos (TrustZone)" },
  { 0x9A000000,  0x00100000, "sh-mem"        },
  { 0x9E000000,  0x00A00000, "pantalla + buzones de nucleos" },
  { 0x9EA00000,  0x00900000, "pantalla acostada de Windows" },
  { 0xE32AE000,  0x0C800000, "drm"           },
  { 0xEFAAE000,  0x00500000, "faceid"        },
  { 0xEFFAE000,  0x00002000, "protected"     },
  { 0xF09AE000,  0x03700000, "vdsp"          },
  { 0xFD708000,  0x01E5A000, "framebuffer"   },
  { 0xFF562000,  0x00A1E000, "writeback"     },
  { 0xFFF80000,  0x00040000, "ramoops"       },
  { 0x100000000, 0x00001000, "debug"         },
};

#define RAM_ATTR  (EFI_RESOURCE_ATTRIBUTE_PRESENT |                 \
                   EFI_RESOURCE_ATTRIBUTE_INITIALIZED |             \
                   EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE |    \
                   EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE |             \
                   EFI_RESOURCE_ATTRIBUTE_WRITE_COMBINEABLE |       \
                   EFI_RESOURCE_ATTRIBUTE_WRITE_THROUGH_CACHEABLE | \
                   EFI_RESOURCE_ATTRIBUTE_TESTED)

#define MAX_MMU_REGIONS  12

STATIC ARM_MEMORY_REGION_DESCRIPTOR  mMmuTable[MAX_MMU_REGIONS];
STATIC UINTN                         mMmuCount;

STATIC
VOID
AddRegion (
  UINT64                        Base,
  UINT64                        End,
  ARM_MEMORY_REGION_ATTRIBUTES  Attr,
  BOOLEAN                       IsRam
  )
{
  if (End <= Base) {
    return;
  }

  ASSERT (mMmuCount < MAX_MMU_REGIONS - 1);
  mMmuTable[mMmuCount].PhysicalBase = Base;
  mMmuTable[mMmuCount].VirtualBase  = Base;
  mMmuTable[mMmuCount].Length       = End - Base;
  mMmuTable[mMmuCount].Attributes   = Attr;
  mMmuCount++;

  if (IsRam) {
    BuildResourceDescriptorHob (EFI_RESOURCE_SYSTEM_MEMORY, RAM_ATTR, Base, End - Base);
  }
}

EFI_STATUS
EFIAPI
MemoryPeim (
  IN EFI_PHYSICAL_ADDRESS  UefiMemoryBase,
  IN UINT64                UefiMemorySize
  )
{
  UINT64         RamTop;
  UINTN          Index;
  VOID           *TtBase;
  UINTN          TtSize;
  RETURN_STATUS  Status;

  RamTop = PcdGet64 (PcdSystemMemoryBase) + PcdGet64 (PcdSystemMemorySize);

  DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 RAM segun el bootloader: 0x%lx - 0x%lx\n", "\x01[WINSOC]\x05 RAM reported by the bootloader: 0x%lx - 0x%lx\n"), PcdGet64 (PcdSystemMemoryBase), RamTop));

  mMmuCount = 0;

  // Perifericos (GIC, UART, PMIC, pantalla...): todo lo que esta por debajo
  // de la RAM se mapea como memoria de dispositivo.
  AddRegion (0x00000000, 0x80000000, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE, FALSE);

  // RAM, saltando los dos huecos "no-map" y separando la pantalla.
  AddRegion (0x80000000, 0x81FF0000, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK, TRUE);
  AddRegion (0x82000000, 0x8F000000, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK, TRUE);
  AddRegion (0x8FB00000, 0x9E000000, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK, TRUE);
  AddRegion (0x9E000000, 0x9F300000, ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED, TRUE);   // panel + buzones + pantalla acostada
  AddRegion (0x9F300000, RamTop, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK, TRUE);
  ZeroMem (&mMmuTable[mMmuCount], sizeof (mMmuTable[0]));

  // Zonas que pertenecen a otros (modem, TrustZone, audio...)
  for (Index = 0; Index < ARRAY_SIZE (mReserved); Index++) {
    if (mReserved[Index].Base + mReserved[Index].Size > RamTop) {
      continue;
    }

    BuildMemoryAllocationHob (mReserved[Index].Base, mReserved[Index].Size, EfiReservedMemoryType);
  }

  DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 %d zonas reservadas protegidas (modem, TrustZone, audio, pantalla...)\n", "\x01[WINSOC]\x05 %d reserved areas protected (modem, TrustZone, audio, screen...)\n"), ARRAY_SIZE (mReserved)));

  if (FixedPcdGetBool (PcdWinsocQemu)) {
    // Emulador: disco de prueba precargado por QEMU
    BuildMemoryAllocationHob (0x110000000ULL, 0x32000000ULL, EfiReservedMemoryType);
  }

  // El propio firmware (lo cargo el bootloader en RAM) no debe pisarse.
  BuildMemoryAllocationHob (
    PcdGet64 (PcdFdBaseAddress),
    PcdGet32 (PcdFdSize),
    EfiBootServicesData
    );

  Status = ArmConfigureMmu (mMmuTable, &TtBase, &TtSize);
  if (RETURN_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, IDI ("\x03[WINSOC] ERROR: no se pudo encender la MMU (%r)\n", "\x03[WINSOC] ERROR: could not turn on the MMU (%r)\n"), Status));
  } else {
    DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 MMU y caches encendidas ........................ \x02OK\n", "\x01[WINSOC]\x05 MMU and caches on .............................. \x02OK\n")));
  }

  if (FeaturePcdGet (PcdPrePiProduceMemoryTypeInformationHob)) {
    BuildMemoryTypeInformationHob ();
  }

  return EFI_SUCCESS;
}
