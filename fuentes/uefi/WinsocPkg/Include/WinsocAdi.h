/** @file
  WINSOC - acceso al PMIC SC2730 por el bus ADI de Unisoc.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef WINSOC_ADI_H_
#define WINSOC_ADI_H_

#include <Library/IoLib.h>

#define ADI_BASE          0x32100000UL
#define ADI_RD_CMD        (ADI_BASE + 0x28)
#define ADI_RD_DATA       (ADI_BASE + 0x2C)
#define ADI_ARM_FIFO_STS  (ADI_BASE + 0x30)
#define ADI_FIFO_EMPTY    BIT10
#define ADI_FIFO_FULL     BIT11
#define ADI_RD_BUSY       BIT31
#define ADI_SLAVE         (ADI_BASE + 0x20000)

static inline BOOLEAN
WscAdiWrite (
  UINT32  Reg,
  UINT32  Val
  )
{
  UINTN  T;

  for (T = 0; T < 100000; T++) {
    if (MmioRead32 (ADI_ARM_FIFO_STS) & ADI_FIFO_EMPTY) {
      break;
    }
  }

  for (T = 0; T < 100000; T++) {
    if (!(MmioRead32 (ADI_ARM_FIFO_STS) & ADI_FIFO_FULL)) {
      MmioWrite32 (ADI_SLAVE + Reg, Val);
      return TRUE;
    }
  }

  return FALSE;
}

static inline BOOLEAN
WscAdiRead (
  UINT32  Reg,
  UINT32  *Val
  )
{
  UINTN   T;
  UINT32  V;

  MmioWrite32 (ADI_RD_CMD, (UINT32)(ADI_SLAVE + Reg));
  for (T = 0; T < 100000; T++) {
    V = MmioRead32 (ADI_RD_DATA);
    if (!(V & ADI_RD_BUSY)) {
      *Val = V & 0xFFFF;
      return TRUE;
    }
  }

  return FALSE;
}

#endif
