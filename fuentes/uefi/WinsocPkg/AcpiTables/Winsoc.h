/** @file
  WINSOC - datos comunes de las tablas ACPI (Unisoc T618 / Galaxy Tab A8)
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef WINSOC_ACPI_H_
#define WINSOC_ACPI_H_

#include <IndustryStandard/Acpi63.h>

#define WSC_OEM_ID            'W','I','N','S','O','C'
#define WSC_OEM_TABLE_ID      SIGNATURE_64('W','I','N','S','O','C','T','8')
#define WSC_OEM_REVISION      0x00000001
#define WSC_CREATOR_ID        SIGNATURE_32('W','S','O','C')
#define WSC_CREATOR_REVISION  0x00000001

#define WSC_ACPI_HEADER(Signature, Type, Revision) {              \
    Signature,                       /* Signature */             \
    sizeof (Type),                   /* Length */                \
    Revision,                        /* Revision */              \
    0,                               /* Checksum (lo calcula UEFI) */ \
    { WSC_OEM_ID },                  /* OemId */                 \
    WSC_OEM_TABLE_ID,                /* OemTableId */            \
    WSC_OEM_REVISION,                /* OemRevision */           \
    WSC_CREATOR_ID,                  /* CreatorId */             \
    WSC_CREATOR_REVISION             /* CreatorRevision */       \
  }

// GICv3 del T618 (o del emulador QEMU "virt")
#ifdef WINSOC_QEMU_BUILD
#define WSC_GICD_BASE         0x08000000
#define WSC_GICR_BASE         0x080A0000
#define WSC_MPIDR(n)          (n)
#else
#define WSC_GICD_BASE         0x12000000
#define WSC_GICR_BASE         0x12040000
#define WSC_MPIDR(n)          ((n) << 8)
#endif
#define WSC_GICR_STRIDE       0x20000
#define WSC_CPU_COUNT         8

#endif
