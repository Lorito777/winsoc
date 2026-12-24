//
// WINSOC: pasa el nucleo arrancador de EL2 a EL1 justo antes de lanzar una opcion
// de arranque (ReadyToBoot): bootmgr de Windows arranca ya en EL1, dejando el mini-hipervisor (HV_BASE) en VBAR_EL2.
// Conserva la MMU de UEFI (mismas tablas, ahora en TTBR0_EL1) y la pila.
//
// VOID WinsocSwitchToEl1 (UINT64 HvBase);
//
#include <AsmMacroLib.h>

ASM_FUNC(WinsocSwitchToEl1)
  mrs   x1, CurrentEL
  cmp   x1, #8
  b.ne  9f                      // ya no estamos en EL2: nada que hacer

  mrs   x2, vbar_el2            // vectores de UEFI -> EL1
  msr   vbar_el1, x2
  mrs   x2, mair_el2
  msr   mair_el1, x2
  mrs   x2, ttbr0_el2
  msr   ttbr0_el1, x2
  mrs   x2, tcr_el2             // TCR_EL2 -> TCR_EL1
  and   x3, x2, #0xffff         // T0SZ, IRGN0, ORGN0, SH0, TG0
  ubfx  x4, x2, #16, #3         // PS -> IPS
  orr   x3, x3, x4, lsl #32
  orr   x3, x3, #(1 << 23)      // EPD1: sin TTBR1
  orr   x3, x3, #(2 << 30)      // TG1 = 4 KB
  msr   tcr_el1, x3
  mrs   x2, sctlr_el2
  mov   x3, #0x100f             // M | A | C | SA | I
  orr   x3, x3, #(1 << 19)      // WXN
  and   x2, x2, x3
  mov   x3, #0x0800
  movk  x3, #0x30d0, lsl #16    // bits RES1 de SCTLR_EL1
  orr   x2, x2, x3
  msr   sctlr_el1, x2
  mov   x2, #(3 << 20)
  msr   cpacr_el1, x2
  mov   x2, sp
  msr   sp_el1, x2

  mov   x2, #3                  // temporizadores accesibles desde EL1
  msr   cnthctl_el2, x2
  msr   cntvoff_el2, xzr
  mrs   x2, midr_el1
  msr   vpidr_el2, x2
  mrs   x2, mpidr_el1
  msr   vmpidr_el2, x2
  mov   x2, #0x33ff
  msr   cptr_el2, x2
  msr   hstr_el2, xzr
  mrs   x2, S3_4_C12_C9_5       // ICC_SRE_EL2
  orr   x2, x2, #0xf
  msr   S3_4_C12_C9_5, x2
  mov   x2, #7
  msr   S3_0_C12_C12_5, x2      // ICC_SRE_EL1: GIC por registros en EL1
  isb
  tlbi  vmalle1
  dsb   sy
  isb

  msr   vbar_el2, x0            // vectores del mini-hipervisor
  add   x2, x0, #0x2000
  add   x2, x2, #0x200          // pila EL2 del nucleo 0
  mov   sp, x2
  mov   x2, #(1 << 31)
  orr   x2, x2, #(1 << 19)      // RW | TSC
  msr   hcr_el2, x2
  isb

  mrs   x2, sctlr_el2           // EL2 sin MMU ni cache desde ahora
  bic   x2, x2, #1
  bic   x2, x2, #4
  msr   sctlr_el2, x2
  isb

  msr   elr_el2, x30
  mrs   x2, daif
  mov   x3, #5                  // EL1h
  orr   x2, x2, x3
  msr   spsr_el2, x2
  isb
  eret
9:
  ret
