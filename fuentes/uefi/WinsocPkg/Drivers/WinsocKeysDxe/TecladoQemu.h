/** @file
  Proyecto WINSOC - SOLO para el emulador: teclado virtio (-device virtio-keyboard-device). Flechas = volumen, Enter = Power.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#pragma pack(1)
typedef struct { UINT64 Dir; UINT32 Lar; UINT16 Fl; UINT16 Sig; } VQ_DESC;
typedef struct { UINT16 Tipo; UINT16 Tecla; UINT32 Valor; } VQ_EV;
#pragma pack()
#define VQ_N  16
STATIC UINT8   mVq[4096 * 2] __attribute__ ((aligned (4096)));
STATIC UINTN   mVio = 0;
STATIC UINT16  mVisto = 0;
STATIC UINT32  mTecQemu = 0;
#define VQ_D   ((volatile VQ_DESC *)&mVq[0])
#define VQ_A   ((volatile UINT16 *)&mVq[1024])         // flags, idx, anillo
#define VQ_U   (&mVq[2048])                            // flags, idx, {id, len}
#define VQ_E   ((volatile VQ_EV *)&mVq[4096])
STATIC VOID TecladoQemuAbre (VOID)
{
  UINTN  B, I;
  for (B = 0x0A000000; B < 0x0A004000; B += 0x200) {
    if (MmioRead32 (B) != 0x74726976 || MmioRead32 (B + 4) != 2 || MmioRead32 (B + 8) != 18) continue;
    MmioWrite32 (B + 0x70, 0); MmioWrite32 (B + 0x70, 3);
    MmioWrite32 (B + 0x24, 0); MmioWrite32 (B + 0x20, 0); MmioWrite32 (B + 0x24, 1); MmioWrite32 (B + 0x20, 1);      // solo VERSION_1
    MmioWrite32 (B + 0x70, 11); MmioWrite32 (B + 0x30, 0); MmioWrite32 (B + 0x38, VQ_N);
    for (I = 0; I < VQ_N; I++) { VQ_D[I].Dir = (UINTN)&VQ_E[I]; VQ_D[I].Lar = 8; VQ_D[I].Fl = 2; VQ_A[2 + I] = (UINT16)I; }
    VQ_A[1] = VQ_N; __asm__ volatile ("dsb sy");
    MmioWrite32 (B + 0x80, (UINT32)(UINTN)VQ_D); MmioWrite32 (B + 0x84, (UINT32)((UINTN)VQ_D >> 32));
    MmioWrite32 (B + 0x90, (UINT32)(UINTN)VQ_A); MmioWrite32 (B + 0x94, (UINT32)((UINTN)VQ_A >> 32));
    MmioWrite32 (B + 0xA0, (UINT32)(UINTN)VQ_U); MmioWrite32 (B + 0xA4, (UINT32)((UINTN)VQ_U >> 32));
    MmioWrite32 (B + 0x44, 1); MmioWrite32 (B + 0x70, 15); MmioWrite32 (B + 0x50, 0); mVio = B;
    return;
  }
}
STATIC UINT32 TecladoQemuLee (VOID)
{
  while (mVio && *(volatile UINT16 *)(VQ_U + 2) != mVisto) {
    UINT32  Id, Bit; __asm__ volatile ("dsb sy");
    Id  = *(volatile UINT32 *)(VQ_U + 4 + (mVisto % VQ_N) * 8) % VQ_N;
    Bit = VQ_E[Id].Tipo != 1 ? 0 : VQ_E[Id].Tecla == 103 ? KEY_UP : VQ_E[Id].Tecla == 108 ? KEY_DOWN : (VQ_E[Id].Tecla == 28 || VQ_E[Id].Tecla == 96) ? KEY_POWER : 0;
    if (VQ_E[Id].Valor) mTecQemu |= Bit; else mTecQemu &= ~Bit;
    VQ_A[2 + VQ_A[1] % VQ_N] = (UINT16)Id; __asm__ volatile ("dsb sy"); VQ_A[1]++; mVisto++;
    MmioWrite32 (mVio + 0x50, 0);
    if (Bit) break;                                     // una por vuelta, para que un toque corto no se pierda
  }
  *(volatile UINT32 *)0x9E9FFFE0UL = mTecQemu;
  return mTecQemu;
}
