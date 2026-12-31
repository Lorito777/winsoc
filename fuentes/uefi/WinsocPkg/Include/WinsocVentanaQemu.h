/** @file
  Proyecto WINSOC - SOLO para el emulador (WINSOC_QEMU=TRUE).
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
// Que la ventana de QEMU (-device ramfb) muestre esta memoria
STATIC VOID VentanaQemu (UINTN Base, UINT32 W, UINT32 H)
{
  STATIC UINT8 B[8192] __attribute__ ((aligned (64))); STATIC UINT32 C[4] __attribute__ ((aligned (64))); STATIC UINT8 Cfg[28] __attribute__ ((aligned (64)));
  UINTN K, N; UINT32 Sel = 0;
  *(volatile UINT32 *)0x9E9FFFE8UL = 1;
  #define FWDMA(Ctl, Dir, Lar) do { C[0] = SwapBytes32 (Ctl); C[1] = SwapBytes32 ((UINT32)(Lar)); *(UINT64 *)&C[2] = SwapBytes64 ((UINT64)(UINTN)(Dir)); \
    WriteBackInvalidateDataCacheRange (C, 16); __asm__ volatile ("dsb sy"); MmioWrite64 (0x09020010, SwapBytes64 ((UINT64)(UINTN)C)); __asm__ volatile ("dsb sy"); } while (0)
  if (MmioRead64 (0x09020010) != 0x47464320554D4551ULL && MmioRead64 (0x09020010) != SwapBytes64 (0x47464320554D4551ULL) && MmioRead64 (0x09020010) != 0x51454D5520434647ULL) return;
  FWDMA ((0x19U << 16) | BIT3 | BIT1, B, sizeof (B));
  N = SwapBytes32 (*(UINT32 *)B);
  for (K = 0; K < N && 4 + K * 64 + 64 <= sizeof (B); K++) if (!AsciiStrCmp ((CHAR8 *)&B[4 + K * 64 + 8], "etc/ramfb")) Sel = SwapBytes16 (*(UINT16 *)&B[4 + K * 64 + 4]);
  if (!Sel) return;
  *(UINT64 *)&Cfg[0] = SwapBytes64 (Base); *(UINT32 *)&Cfg[8] = SwapBytes32 (0x34325258); *(UINT32 *)&Cfg[12] = 0;
  *(UINT32 *)&Cfg[16] = SwapBytes32 (W); *(UINT32 *)&Cfg[20] = SwapBytes32 (H); *(UINT32 *)&Cfg[24] = SwapBytes32 (W * 4);
  WriteBackInvalidateDataCacheRange (Cfg, 28);
  FWDMA ((Sel << 16) | BIT3 | BIT4, Cfg, 28);
}
