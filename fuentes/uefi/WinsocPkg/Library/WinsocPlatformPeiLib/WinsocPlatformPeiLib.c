/** @file
  Proyecto WINSOC - preparacion temprana de la plataforma.

  - Informa el FV principal a la fase DXE.
  - Apaga el watchdog del PMIC SC2730 (si no, reinicia la tablet a los ~4 min).
  - Muestra datos basicos del procesador.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiPei.h>
#include <Library/ArmLib.h>
#include <Library/DebugLib.h>
#include <WinsocIdioma.h>
#include <Library/BaseLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>

// Bus ADI de Unisoc: la puerta para hablar con el PMIC (SC2730).
#define ADI_BASE            0x32100000UL
#define ADI_RD_CMD          (ADI_BASE + 0x28)
#define ADI_RD_DATA         (ADI_BASE + 0x2C)
#define ADI_ARM_FIFO_STS    (ADI_BASE + 0x30)
#define ADI_FIFO_EMPTY      BIT10
#define ADI_FIFO_FULL       BIT11
#define ADI_RD_BUSY         BIT31
#define ADI_SLAVE           (ADI_BASE + 0x20000)    // registros del PMIC

// Watchdog del PMIC (base 0x40 dentro del SC2730)
#define WDT_LOAD_LOW        0x40
#define WDT_LOAD_HIGH       0x44
#define WDT_CTRL            0x48
#define WDT_INT_CLR         0x4C
#define WDT_INT_RAW         0x50
#define WDT_LOCK            0x60
#define WDT_UNLOCK_KEY      0xE551

STATIC
BOOLEAN
AdiWrite (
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

STATIC
BOOLEAN
AdiRead (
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

STATIC
VOID
DisablePmicWatchdog (
  VOID
  )
{
  UINT32   Ctrl;
  BOOLEAN  Ok;

  Ctrl = 0xFFFF;
  Ok   = AdiWrite (WDT_LOCK, WDT_UNLOCK_KEY);
  Ok   = Ok && AdiWrite (WDT_INT_CLR, BIT0 | BIT3);
  Ok   = Ok && AdiRead (WDT_CTRL, &Ctrl);
  // Apagar: interrupcion (bit0), contador (bit1) y reinicio (bit3)
  Ok = Ok && AdiWrite (WDT_CTRL, Ctrl & ~(UINT32)(BIT0 | BIT1 | BIT3));
  // Por si acaso: cargarlo con 60 s
  Ok = Ok && AdiWrite (WDT_LOAD_HIGH, ((60 * 32768) >> 16) & 0xFFFF);
  Ok = Ok && AdiWrite (WDT_LOAD_LOW, (60 * 32768) & 0xFFFF);
  Ok = Ok && AdiWrite (WDT_LOCK, (~WDT_UNLOCK_KEY) & 0xFFFF);

  if (Ok) {
    DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 Watchdog del PMIC (CTRL era 0x%04x) apagado ........ \x02OK\n", "\x01[WINSOC]\x05 PMIC watchdog (CTRL was 0x%04x) turned off ......... \x02OK\n"), Ctrl));
  } else {
    DEBUG ((DEBUG_ERROR, IDI ("\x01[WINSOC]\x05 Watchdog del PMIC ........... \x03no responde (se reiniciara en ~4 min)\n", "\x01[WINSOC]\x05 PMIC watchdog ............... \x03no answer (it will restart in ~4 min)\n")));
  }
}


#define WSC_LCDNAME_ADDR  0x9E9FFF00UL

STATIC
VOID
SaveLcdName (
  VOID
  )
{
  UINT8        *Dtb = (UINT8 *)(UINTN)PcdGet64 (PcdDeviceTreeInitialBaseAddress);
  CHAR8        *Out = (CHAR8 *)WSC_LCDNAME_ADDR;
  CONST CHAR8  *Key = "lcd_name=";
  UINT32       Size, I, J;

  Out[0] = 0;
  if ((Dtb == NULL) || (Dtb[0] != 0xD0) || (Dtb[1] != 0x0D) || (Dtb[2] != 0xFE) || (Dtb[3] != 0xED)) {
    return;
  }

  Size = ((UINT32)Dtb[4] << 24) | ((UINT32)Dtb[5] << 16) | ((UINT32)Dtb[6] << 8) | Dtb[7];
  for (I = 0; I + 9 < Size; I++) {
    for (J = 0; J < 9 && Dtb[I + J] == (UINT8)Key[J]; J++) {
    }

    if (J == 9) {
      for (J = 0; J < 200 && Dtb[I + 9 + J] > ' '; J++) {
        Out[J] = (CHAR8)Dtb[I + 9 + J];
      }

      Out[J] = 0;
      DEBUG ((DEBUG_INFO, "\x01[WINSOC]\x05 Panel (bootloader): %a\n", Out));
      return;
    }
  }
}

// v12: la tablet prendio sola porque le conectaron el cargador? El bootloader lo dice en los bootargs
// ("androidboot.mode=charger"). Se deja una marca para WinsocPlatformDxe, igual que el nombre del panel.
#define WSC_CARGA_ADDR   0x9E9FFFF0UL
#define WSC_CARGA_MARCA  0x47524143U      // "CARG"
STATIC VOID SaveChargeMode (VOID)
{
  UINT8        *Dtb = (UINT8 *)(UINTN)PcdGet64 (PcdDeviceTreeInitialBaseAddress);
  CONST CHAR8  *Key = "androidboot.mode=charger";
  UINT32       Size, I, J;

  *(volatile UINT32 *)WSC_CARGA_ADDR = 0;
  if ((Dtb == NULL) || (Dtb[0] != 0xD0) || (Dtb[1] != 0x0D) || (Dtb[2] != 0xFE) || (Dtb[3] != 0xED)) return;
  Size = ((UINT32)Dtb[4] << 24) | ((UINT32)Dtb[5] << 16) | ((UINT32)Dtb[6] << 8) | Dtb[7];
  for (I = 0; I + 24 < Size; I++) {
    for (J = 0; J < 24 && Dtb[I + J] == (UINT8)Key[J]; J++) {}
    if (J == 24) { *(volatile UINT32 *)WSC_CARGA_ADDR = WSC_CARGA_MARCA; return; }
  }
}

EFI_STATUS
EFIAPI
PlatformPeim (
  VOID
  )
{
  UINTN   El;
  UINTN   Midr;

  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (El));
  El   = (El >> 2) & 3;
  Midr = ArmReadMidr ();

  DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 CPU: MIDR 0x%08lx, MPIDR 0x%08lx, nivel \x04" "EL%d\x05\n", "\x01[WINSOC]\x05 CPU: MIDR 0x%08lx, MPIDR 0x%08lx, level \x04" "EL%d\x05\n"), (UINT64)Midr, (UINT64)ArmReadMpidr (), El));
  DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 Reloj del sistema: %d Hz\n", "\x01[WINSOC]\x05 System clock: %d Hz\n"), ArmReadCntFrq ()));
  if (!FixedPcdGetBool (PcdWinsocQemu)) {
    DisablePmicWatchdog ();
    SaveLcdName ();
    SaveChargeMode ();
  }

  BuildFvHob (PcdGet64 (PcdFvBaseAddress), PcdGet32 (PcdFvSize));

  return EFI_SUCCESS;
}
