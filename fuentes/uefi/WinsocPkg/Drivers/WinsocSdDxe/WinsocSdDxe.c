/** @file
  WINSOC - lector de tarjetas MicroSD de la Galaxy Tab A8.

  Controlador Unisoc "sdhc-r11p1" en 0x71100000 (el mismo tipo que la eMMC,
  pero aqui el bootloader de Samsung NO prepara nada).  Pasos, sacados del
  kernel de Samsung (sprd-sdhcr11.c) y del arbol de dispositivos:

    1. Encender la tarjeta: LDO VDDSDCORE (alimentacion) y VDDSDIO (senales)
       del PMIC SC2730 a 3,0 V, por el bus ADI.
    2. Relojes: compuerta SDIO0_EB (bit 22 de AP_APB) y fuente RPLL (390 MHz).
       (Ojo: en este chip la ranura MicroSD es "sdio0", no "sdio1".)
    3. Reiniciar el controlador, reloj de 400 kHz, y despertar la tarjeta:
       CMD0, CMD8, ACMD41, CMD2, CMD3, CMD9 (capacidad), CMD7, ACMD6 (4 bits).
    4. Subir el reloj a 25 MHz y leer con ADMA2 (CMD17 / CMD18 + auto CMD12).

  Version 0.1: SOLO LECTURA, a proposito.  No escribe nada en la tarjeta.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <WinsocIdioma.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <WinsocAdi.h>

#define SD_BASE          0x71100000UL
#define SD_BASE_CLK      390000000U         // "base clock = 390000000" (dmesg)

// PMIC SC2730 (registros internos, por ADI)
#define PMIC_WR_PROT     (0x1800 + 0x3D0)
#define PMIC_UNLOCK      0x6E7F
#define LDO_SDCORE_PD    (0x1800 + 0x1AC)
#define LDO_SDCORE_V     (0x1800 + 0x1B0)
#define LDO_SDIO_PD      (0x1800 + 0x1B8)
#define LDO_SDIO_V       (0x1800 + 0x1BC)
#define LDO_3V0          180                 // (3000 mV - 1200 mV) / 10 mV

// Relojes
#define APB_EB_SET       (0x71000000UL + 0x1000)
#define SDIO0_EB         BIT22               // CLK_SDIO0_EB = 22 (clocks <0x1d 0x16>)
#define SDIO0_32K_EB     BIT26               // CLK_SDIO0_32K_EB = 26 (<0x1d 0x1a>)
#define CLK_SDIO0_2X     (0x20200000UL + 0x80) // CLK_SDIO0_2X = 19 (<0x1e 0x13>)
#define SRC_RPLL         4                   // ext-1m, 26m, 307m2, 384m, RPLL, lpll

#define R_BLK_CNT32      0x00
#define R_BLK_SIZE       0x04
#define R_ARG            0x08
#define R_TR_CMD         0x0C
#define R_RESP0          0x10
#define R_RESP1          0x14
#define R_RESP2          0x18
#define R_RESP3          0x1C
#define R_PRES           0x24
#define R_HOST_CTRL      0x28
#define R_CLK_CTRL       0x2C
#define R_TIMEOUT        0x2E
#define R_RST            0x2F
#define R_INT_STS        0x30
#define R_INT_STS_EN     0x34
#define R_INT_SIG_EN     0x38
#define R_HOST_CTRL2     0x3E
#define R_ADMA_LO        0x58
#define R_ADMA_HI        0x5C
#define R_DLL_DLY        0x204
#define R_DLL_DLY_OFS    0x208
#define R_DEBOUNCE       0x28C

#define INT_CMD_END      BIT0
#define INT_TRAN_END     BIT1
#define INT_ERR_MASK     0xFFFF8000U

#define RSP_NONE         0x00
#define RSP_R1           0x1A     // 48 bits, revisa indice y CRC
#define RSP_R1B          0x1B
#define RSP_R2           0x09     // 136 bits, CRC
#define RSP_R3           0x02     // 48 bits, sin revisiones (OCR)

#define LEGACY_DLY       (0x7F | (0x1A << 8) | (0x9A << 16) | (0x9A << 24))   // sprd,legacy-dly

#define BLOCK            512
#define MAX_BLOCKS       1024
#define CHUNK            0x8000
#define ADMA_VALID_TRAN  0x21
#define ADMA_END         0x2

typedef struct {
  UINT32    LenCmd;
  UINT32    AddrLo;
  UINT32    AddrHi;
  UINT32    Reserved;
} ADMA2_128_DESC;

typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  SD_DEVICE_PATH              Sd;
  EFI_DEVICE_PATH_PROTOCOL    End;
} WSC_SD_DEVICE_PATH;

STATIC WSC_SD_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 }
    },
    { 0x7e1c3a59, 0x4f0b, 0x4d8e, { 0x9a, 0x61, 0x1f, 0x2b, 0x6c, 0x7d, 0x8e, 0x97 }
    }
  },
  {
    { MESSAGING_DEVICE_PATH, MSG_SD_DP, { sizeof (SD_DEVICE_PATH), 0 }
    },
    0
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

STATIC EFI_BLOCK_IO_PROTOCOL  mBlockIo;
STATIC EFI_BLOCK_IO_MEDIA     mMedia;
STATIC ADMA2_128_DESC         *mDesc;
STATIC UINT8                  *mBounce;
STATIC EFI_HANDLE             mHandle;
STATIC BOOLEAN                mBlockAddr;   // SDHC/SDXC: direccion por bloque
STATIC UINT32                 mRca;

#define RD8(r)      MmioRead8 (SD_BASE + (r))
#define RD16(r)     MmioRead16 (SD_BASE + (r))
#define RD32(r)     MmioRead32 (SD_BASE + (r))
#define WR8(r, v)   MmioWrite8 (SD_BASE + (r), (v))
#define WR16(r, v)  MmioWrite16 (SD_BASE + (r), (v))
#define WR32(r, v)  MmioWrite32 (SD_BASE + (r), (v))

STATIC
EFI_STATUS
WaitInt (
  UINT32  Mask,
  UINTN   TimeoutUs,
  UINT32  *Status OPTIONAL
  )
{
  UINT32  S = 0;

  while (TimeoutUs--) {
    S = RD32 (R_INT_STS);
    if ((S & INT_ERR_MASK) || ((S & Mask) == Mask)) {
      break;
    }

    MicroSecondDelay (1);
  }

  if (Status != NULL) {
    *Status = S;
  }

  if (S & INT_ERR_MASK) {
    return EFI_DEVICE_ERROR;
  }

  return ((S & Mask) == Mask) ? EFI_SUCCESS : EFI_TIMEOUT;
}

STATIC
VOID
ResetLines (
  UINT8  Mask
  )
{
  UINTN  T;

  WR8 (R_RST, RD8 (R_RST) | Mask);
  for (T = 0; T < 100000 && (RD8 (R_RST) & Mask); T++) {
    MicroSecondDelay (1);
  }
}

STATIC
EFI_STATUS
WaitIdle (
  BOOLEAN  Data
  )
{
  UINTN   T;
  UINT32  Busy = Data ? (BIT0 | BIT1) : BIT0;

  for (T = 0; T < 1000000; T++) {
    if (!(RD32 (R_PRES) & Busy)) {
      return EFI_SUCCESS;
    }

    MicroSecondDelay (1);
  }

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
SendCmd (
  UINT8   Cmd,
  UINT32  Arg,
  UINT8   Rsp,
  UINT32  *Resp OPTIONAL,
  BOOLEAN Quiet
  )
{
  EFI_STATUS  Status;
  UINT32      S;

  if (EFI_ERROR (WaitIdle (FALSE))) {
    ResetLines (BIT1 | BIT2);
    return EFI_TIMEOUT;
  }

  WR32 (R_INT_SIG_EN, 0);
  WR32 (R_INT_STS_EN, 0xFFFFFEFF);
  WR32 (R_INT_STS, 0xFFFFFFFF);
  WR32 (R_ARG, Arg);
  WR32 (R_TR_CMD, ((UINT32)Cmd << 24) | ((UINT32)Rsp << 16));

  Status = WaitInt (INT_CMD_END, 500000, &S);
  if (EFI_ERROR (Status)) {
    if (!Quiet) {
      DEBUG ((DEBUG_INFO, IDI ("\x01[MICROSD]\x05 CMD%d fallo: %r (INT=0x%08x)\n", "\x01[MICROSD]\x05 CMD%d failed: %r (INT=0x%08x)\n"), Cmd, Status, S));
    }

    WR32 (R_INT_STS, 0xFFFFFFFF);
    ResetLines (BIT1 | BIT2);
    return Status;
  }

  if (Resp != NULL) {
    Resp[0] = RD32 (R_RESP0);
    if (Rsp == RSP_R2) {
      Resp[1] = RD32 (R_RESP1);
      Resp[2] = RD32 (R_RESP2);
      Resp[3] = RD32 (R_RESP3);
    }
  }

  if (Rsp == RSP_R1B) {
    WaitInt (INT_TRAN_END, 1000000, NULL);
  }

  WR32 (R_INT_STS, 0xFFFFFFFF);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
AppCmd (
  UINT8   Cmd,
  UINT32  Arg,
  UINT8   Rsp,
  UINT32  *Resp
  )
{
  EFI_STATUS  Status;

  Status = SendCmd (55, mRca << 16, RSP_R1, NULL, FALSE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return SendCmd (Cmd, Arg, Rsp, Resp, FALSE);
}

// Igual que sprd_sdhc_calc_div + sprd_sdhc_clk_set_and_on
STATIC
VOID
SetClock (
  UINT32  Hz
  )
{
  UINT32  Div;
  UINT16  Ctrl;
  UINTN   T;

  Div = SD_BASE_CLK / (Hz * 2);
  if ((SD_BASE_CLK / Div) > (Hz * 2)) {
    Div++;
  }

  if (Div > 0x3FF) {
    Div = 0x3FF;
  }

  Div = (Div % 2) ? (Div + 1) / 2 : Div / 2;

  WR16 (R_CLK_CTRL, 0);
  Ctrl = (UINT16)(((Div & 0x300) >> 2) | ((Div & 0xFF) << 8)) | BIT0;
  WR16 (R_CLK_CTRL, Ctrl);
  for (T = 0; T < 20000 && !(RD16 (R_CLK_CTRL) & BIT1); T++) {
    MicroSecondDelay (1);
  }

  WR16 (R_CLK_CTRL, RD16 (R_CLK_CTRL) | BIT2);    // reloj hacia la tarjeta
  MicroSecondDelay (1000);
}

STATIC
EFI_STATUS
ReadBlocksRaw (
  UINT32  Lba,
  UINTN   Blocks
  )
{
  EFI_STATUS  Status;
  UINTN       Bytes, Off, Len, D;
  UINT32      S;
  BOOLEAN     Multi = (Blocks > 1);
  UINT32      Arg   = mBlockAddr ? Lba : Lba * BLOCK;

  Bytes = Blocks * BLOCK;
  for (Off = 0, D = 0; Off < Bytes; Off += CHUNK, D++) {
    Len               = MIN (CHUNK, Bytes - Off);
    mDesc[D].LenCmd   = ADMA_VALID_TRAN | ((UINT32)Len << 16);
    mDesc[D].AddrLo   = (UINT32)((UINTN)mBounce + Off);
    mDesc[D].AddrHi   = (UINT32)(((UINT64)(UINTN)mBounce + Off) >> 32);
    mDesc[D].Reserved = 0;
  }

  mDesc[D - 1].LenCmd |= ADMA_END;
  WriteBackDataCacheRange (mDesc, D * sizeof (ADMA2_128_DESC));
  WriteBackInvalidateDataCacheRange (mBounce, Bytes);

  if (EFI_ERROR (WaitIdle (TRUE))) {
    ResetLines (BIT1 | BIT2);
    return EFI_TIMEOUT;
  }

  WR32 (R_INT_SIG_EN, 0);
  WR32 (R_INT_STS_EN, 0xFFFFFEFF);
  WR32 (R_INT_STS, 0xFFFFFFFF);
  WR8 (R_TIMEOUT, 0xE);
  WR16 (R_HOST_CTRL2, (RD16 (R_HOST_CTRL2) | 0x2000) & ~0x0400);   // ADMA2 de 64 bits
  WR8 (R_HOST_CTRL, (RD8 (R_HOST_CTRL) & ~0x18) | 0x10);
  WR32 (R_ADMA_LO, (UINT32)(UINTN)mDesc);
  WR32 (R_ADMA_HI, (UINT32)((UINT64)(UINTN)mDesc >> 32));
  WR16 (R_BLK_SIZE, BLOCK | 0x7000);
  WR32 (R_BLK_CNT32, (UINT32)Blocks);
  WR32 (R_ARG, Arg);
  WR32 (
    R_TR_CMD,
    ((UINT32)(Multi ? 18 : 17) << 24) | (1U << 21) | ((UINT32)RSP_R1 << 16) |
    (Multi ? ((1U << 5) | (1U << 2)) : 0) |   // multiple + auto CMD12
    (1U << 4) | (1U << 1) | (1U << 0)         // lectura, contador, DMA
    );

  Status = WaitInt (INT_TRAN_END, 2000000, &S);
  WR32 (R_INT_STS, 0xFFFFFFFF);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_INFO, IDI ("\x01[MICROSD]\x05 lectura LBA %d x%d fallo: %r (INT=0x%08x)\n", "\x01[MICROSD]\x05 read LBA %d x%d failed: %r (INT=0x%08x)\n"), Lba, Blocks, Status, S));
    ResetLines (BIT1 | BIT2);
    return Status;
  }

  InvalidateDataCacheRange (mBounce, Bytes);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SdReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SdReadBlocks (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  EFI_STATUS  Status = EFI_SUCCESS;
  UINTN       Blocks, N, Retry;
  UINT8       *Out = Buffer;

  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }

  if ((BufferSize % BLOCK) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Blocks = BufferSize / BLOCK;
  if (Lba + Blocks - 1 > mMedia.LastBlock) {
    return EFI_INVALID_PARAMETER;
  }

  while (Blocks > 0) {
    N = MIN (Blocks, MAX_BLOCKS);
    for (Retry = 0; Retry < 3; Retry++) {
      Status = ReadBlocksRaw ((UINT32)Lba, N);
      if (!EFI_ERROR (Status)) {
        break;
      }
    }

    if (EFI_ERROR (Status)) {
      return EFI_DEVICE_ERROR;
    }

    CopyMem (Out, mBounce, N * BLOCK);
    Out    += N * BLOCK;
    Lba    += N;
    Blocks -= N;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SdWriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  return EFI_WRITE_PROTECTED;   // v0.1: solo lectura
}

STATIC
EFI_STATUS
EFIAPI
SdFlushBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
OnEndOfDxe (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->ConnectController (mHandle, NULL, NULL, TRUE);
  gBS->CloseEvent (Event);
}

// Enciende un LDO del PMIC a 3,0 V (solo alimenta la ranura de la MicroSD)
STATIC
VOID
LdoOn (
  CONST CHAR8  *Name,
  UINT32       PdReg,
  UINT32       VReg
  )
{
  UINT32  Pd = 0, V = 0;

  WscAdiRead (PdReg, &Pd);
  WscAdiRead (VReg, &V);
  DEBUG ((DEBUG_INFO, IDI ("\x01[MICROSD]\x05 %a antes: %a, %d mV\n", "\x01[MICROSD]\x05 %a before: %a, %d mV\n"), Name, (Pd & BIT0) ? IDI ("apagado", "off") : IDI ("encendido", "on"), 1200 + (V & 0xFF) * 10));
  WscAdiWrite (VReg, (V & ~0xFFU) | LDO_3V0);
  WscAdiWrite (PdReg, Pd & ~BIT0);
}

EFI_STATUS
EFIAPI
WinsocSdEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  Addr;
  UINT32                R[4];
  UINT32                Ocr = 0, CSize, Mb;
  UINTN                 T;
  EFI_EVENT             Ev;

  if (FixedPcdGetBool (PcdWinsocQemu)) {
    return EFI_UNSUPPORTED;
  }

  // 1. Alimentacion de la tarjeta
  WscAdiWrite (PMIC_WR_PROT, PMIC_UNLOCK);
  LdoOn ("VDDSDCORE", LDO_SDCORE_PD, LDO_SDCORE_V);
  LdoOn ("VDDSDIO", LDO_SDIO_PD, LDO_SDIO_V);
  MicroSecondDelay (10000);

  // 2. Relojes (registro "set": solo prende, no apaga nada)
  MmioWrite32 (APB_EB_SET, SDIO0_EB | SDIO0_32K_EB);
  DEBUG ((DEBUG_INFO, IDI ("\x01[MICROSD]\x05 fuente de reloj antes: %d\n", "\x01[MICROSD]\x05 clock source before: %d\n"), MmioRead32 (CLK_SDIO0_2X) & 7));
  MmioWrite32 (CLK_SDIO0_2X, (MmioRead32 (CLK_SDIO0_2X) & ~7U) | SRC_RPLL);
  MicroSecondDelay (100);

  // 3. Controlador desde cero
  ResetLines (BIT0);
  WR16 (R_HOST_CTRL2, RD16 (R_HOST_CTRL2) | 0x2000);       // direcciones de 64 bits
  WR32 (R_DEBOUNCE, RD32 (R_DEBOUNCE) | BIT0 | BIT1);      // "dll backup", como Linux
  WR32 (R_DLL_DLY, 0);
  WR32 (R_DLL_DLY_OFS, RD32 (R_DLL_DLY_OFS) | (1U << 13) | (1U << 21));
  WR8 (R_HOST_CTRL, 0);                                    // 1 bit, sin DMA todavia
  SetClock (400000);
  DEBUG ((
    DEBUG_INFO,
    "\x01[MICROSD]\x05 controlador: version 0x%04x, reloj 0x%04x, estado 0x%08x\n",
    RD16 (0xFE), RD16 (R_CLK_CTRL), RD32 (R_PRES)
    ));

  // 4. Despertar la tarjeta
  mRca = 0;
  SendCmd (0, 0, RSP_NONE, NULL, TRUE);
  MicroSecondDelay (2000);
  Status = SendCmd (8, 0x1AA, RSP_R1, R, TRUE);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_INFO, IDI ("\x01[MICROSD]\x05 No hay tarjeta (o no contesta) ........................ \x04NADA\x05\n", "\x01[MICROSD]\x05 No card (or it does not answer) ....................... \x04NONE\x05\n")));
    return EFI_NOT_FOUND;
  }

  DEBUG ((DEBUG_INFO, IDI ("\x01[MICROSD]\x05 CMD8: 0x%03x (tarjeta SD 2.0+)\n", "\x01[MICROSD]\x05 CMD8: 0x%03x (SD 2.0+ card)\n"), R[0] & 0xFFF));

  for (T = 0; T < 200; T++) {
    // 3,2-3,4 V; HCS = acepto tarjetas grandes.  Sin 1,8 V (S18R) por ahora.
    Status = AppCmd (41, 0x40FF8000, RSP_R3, &Ocr);
    if (EFI_ERROR (Status)) {
      break;
    }

    if (Ocr & BIT31) {
      break;
    }

    MicroSecondDelay (10000);
  }

  if (EFI_ERROR (Status) || !(Ocr & BIT31)) {
    DEBUG ((DEBUG_INFO, IDI ("\x01[MICROSD]\x05 La tarjeta no termino de encender (OCR 0x%08x) ....... \x03" "FALLO\x05\n", "\x01[MICROSD]\x05 The card did not finish starting (OCR 0x%08x) ........ \x03" "FAILED\x05\n"), Ocr));
    return EFI_DEVICE_ERROR;
  }

  mBlockAddr = (Ocr & BIT30) != 0;

  if (EFI_ERROR (SendCmd (2, 0, RSP_R2, R, FALSE)) ||
      EFI_ERROR (SendCmd (3, 0, RSP_R1, R, FALSE)))
  {
    return EFI_DEVICE_ERROR;
  }

  mRca = R[0] >> 16;
  if (EFI_ERROR (SendCmd (9, mRca << 16, RSP_R2, R, FALSE))) {
    return EFI_DEVICE_ERROR;
  }

  // CSD (sin CRC, corrido 8 bits): R[3]=CSD[127:104] ... R[0]=CSD[39:8]
  if (((R[3] >> 22) & 3) == 1) {
    CSize = (R[1] >> 8) & 0x3FFFFF;                         // CSD 2.0: C_SIZE[69:48]
    mMedia.LastBlock = ((EFI_LBA)CSize + 1) * 1024 - 1;
  } else {
    // CSD 1.0 (tarjetas de 2 GB o menos)
    UINT32  ReadBl = (R[2] >> 8) & 0xF;
    UINT32  CS     = ((R[2] & 0x3) << 10) | (R[1] >> 22);
    UINT32  Mult   = (R[1] >> 7) & 0x7;
    mMedia.LastBlock = (((EFI_LBA)CS + 1) << (Mult + 2 + ReadBl)) / BLOCK - 1;
  }

  Mb = (UINT32)(((mMedia.LastBlock + 1) * BLOCK) >> 20);

  if (EFI_ERROR (SendCmd (7, mRca << 16, RSP_R1B, NULL, FALSE)) ||
      EFI_ERROR (AppCmd (6, 2, RSP_R1, NULL)))
  {
    return EFI_DEVICE_ERROR;
  }

  WR8 (R_HOST_CTRL, BIT1);           // 4 bits
  SetClock (25000000);
  WR32 (R_DLL_DLY, LEGACY_DLY);       // retardos de "sprd,legacy-dly"

  // Memoria para DMA por debajo de 4 GB
  Addr   = 0xFFFFFFFF;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, EFI_SIZE_TO_PAGES (MAX_BLOCKS * BLOCK), &Addr);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mBounce = (UINT8 *)(UINTN)Addr;
  Addr    = 0xFFFFFFFF;
  Status  = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, 1, &Addr);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mDesc = (ADMA2_128_DESC *)(UINTN)Addr;

  // Prueba de lectura: sector 0 (MBR) y sector 1 (GPT)
  Status = ReadBlocksRaw (0, 2);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_INFO, IDI ("\x01[MICROSD]\x05 %d MB, pero no pude leerla ............................ \x03" "FALLO\x05\n", "\x01[MICROSD]\x05 %d MB, but it could not be read ....................... \x03" "FAILED\x05\n"), Mb));
    return EFI_DEVICE_ERROR;
  }

  DEBUG ((
    DEBUG_INFO,
    "\x01[MICROSD]\x05 %d.%d GB, %a, tabla %a, particion 1 tipo 0x%02x ...... \x02OK\x05\n",
    Mb / 1024, (Mb % 1024) * 10 / 1024,
    mBlockAddr ? "SDHC/SDXC" : "SDSC",
    (CompareMem (mBounce + 512, "EFI PART", 8) == 0) ? "GPT" : ((mBounce[510] == 0x55 && mBounce[511] == 0xAA) ? "MBR" : "desconocida"),
    mBounce[446 + 4]
    ));

  mMedia.MediaId          = 1;
  mMedia.RemovableMedia   = TRUE;
  mMedia.MediaPresent     = TRUE;
  mMedia.LogicalPartition = FALSE;
  mMedia.ReadOnly         = TRUE;
  mMedia.WriteCaching     = FALSE;
  mMedia.BlockSize        = BLOCK;
  mMedia.IoAlign          = 4;

  mBlockIo.Revision    = EFI_BLOCK_IO_PROTOCOL_REVISION;
  mBlockIo.Media       = &mMedia;
  mBlockIo.Reset       = SdReset;
  mBlockIo.ReadBlocks  = SdReadBlocks;
  mBlockIo.WriteBlocks = SdWriteBlocks;
  mBlockIo.FlushBlocks = SdFlushBlocks;

  mHandle = NULL;
  Status  = gBS->InstallMultipleProtocolInterfaces (
                   &mHandle,
                   &gEfiDevicePathProtocolGuid,
                   &mDevicePath,
                   &gEfiBlockIoProtocolGuid,
                   &mBlockIo,
                   NULL
                   );
  if (!EFI_ERROR (Status)) {
    gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnEndOfDxe, NULL, &gEfiEndOfDxeEventGroupGuid, &Ev);
  }

  return Status;
}
