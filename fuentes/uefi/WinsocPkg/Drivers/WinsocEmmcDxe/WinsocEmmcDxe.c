/** @file
  WINSOC - lectura de la memoria interna (eMMC) del Galaxy Tab A8.

  Controlador Unisoc "sdhc-r11p1" en 0x71400000.  El bootloader de Samsung
  ya dejo la eMMC encendida, con reloj y lista (asi cargo boot.img), asi que
  NO reiniciamos nada: solo mandamos comandos de lectura (CMD23 + CMD18)
  con DMA (ADMA2, descriptores de 128 bits), igual que el kernel de Samsung.

  Version 0.4: SOLO LECTURA, a proposito.  No puede danar nada.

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
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#define EMMC_BASE        0x71400000UL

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

#define INT_CMD_END      BIT0
#define INT_TRAN_END     BIT1
#define INT_ERR          BIT15
#define INT_ERR_MASK     0xFFFF8000U

#define RSP_NONE         0x0000
#define RSP_R1           0x001A     // index chk | crc chk | 48
#define RSP_R1B          0x001B

#define BLOCK            512
#define MAX_BLOCKS       1024       // 512 KB por transferencia (como Linux)
#define CHUNK            0x8000     // 32 KB por descriptor ADMA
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
  EMMC_DEVICE_PATH            Emmc;
  EFI_DEVICE_PATH_PROTOCOL    End;
} WSC_EMMC_DEVICE_PATH;

STATIC WSC_EMMC_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 }
    },
    { 0x7e1c3a58, 0x4f0b, 0x4d8e, { 0x9a, 0x61, 0x1f, 0x2b, 0x6c, 0x7d, 0x8e, 0x96 }
    }
  },
  {
    { MESSAGING_DEVICE_PATH, MSG_EMMC_DP, { sizeof (EMMC_DEVICE_PATH), 0 }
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

#define RD8(r)      MmioRead8 (EMMC_BASE + (r))
#define RD16(r)     MmioRead16 (EMMC_BASE + (r))
#define RD32(r)     MmioRead32 (EMMC_BASE + (r))
#define WR8(r, v)   MmioWrite8 (EMMC_BASE + (r), (v))
#define WR16(r, v)  MmioWrite16 (EMMC_BASE + (r), (v))
#define WR32(r, v)  MmioWrite32 (EMMC_BASE + (r), (v))

STATIC
EFI_STATUS
WaitInt (
  UINT32  Mask,
  UINTN   TimeoutUs,
  UINT32  *Status OPTIONAL
  )
{
  UINT32  S;

  while (TimeoutUs--) {
    S = RD32 (R_INT_STS);
    if (S & INT_ERR_MASK) {
      if (Status != NULL) {
        *Status = S;
      }

      return EFI_DEVICE_ERROR;
    }

    if ((S & Mask) == Mask) {
      if (Status != NULL) {
        *Status = S;
      }

      return EFI_SUCCESS;
    }

    MicroSecondDelay (1);
  }

  return EFI_TIMEOUT;
}

// Recupera la linea CMD/DAT despues de un error (sin tocar el reloj).
STATIC
VOID
ResetCmdDat (
  VOID
  )
{
  UINTN  T;

  WR8 (R_RST, BIT1 | BIT2);
  for (T = 0; T < 10000 && (RD8 (R_RST) & (BIT1 | BIT2)); T++) {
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
  UINT16  Rsp,
  UINT32  *Resp OPTIONAL
  )
{
  EFI_STATUS  Status;
  UINT32      S;

  if (EFI_ERROR (WaitIdle (FALSE))) {
    return EFI_TIMEOUT;
  }

  WR32 (R_INT_SIG_EN, 0);
  WR32 (R_INT_STS_EN, 0xFFFFFEFF);
  WR32 (R_INT_STS, 0xFFFFFFFF);
  WR32 (R_ARG, Arg);
  WR32 (R_TR_CMD, ((UINT32)Cmd << 24) | ((UINT32)Rsp << 16));

  Status = WaitInt (INT_CMD_END, 1000000, &S);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, IDI ("\x01[WINSOC]\x05 eMMC CMD%d fallo: %r (INT=0x%08x)\n", "\x01[WINSOC]\x05 eMMC CMD%d failed: %r (INT=0x%08x)\n"), Cmd, Status, S));
    ResetCmdDat ();
    return Status;
  }

  if (Resp != NULL) {
    *Resp = RD32 (R_RESP0);
  }

  if (Rsp == RSP_R1B) {
    WaitInt (INT_TRAN_END, 1000000, NULL);
  }

  WR32 (R_INT_STS, 0xFFFFFFFF);
  return EFI_SUCCESS;
}

// Lee hasta MAX_BLOCKS bloques en mBounce.  Cmd = 17/18 (o 8 para EXT_CSD).
STATIC
EFI_STATUS
ReadBlocksRaw (
  UINT8   Cmd,
  UINT32  Arg,
  UINTN   Blocks
  )
{
  EFI_STATUS  Status;
  UINTN       Bytes, Off, Len, D;
  UINT32      S;
  BOOLEAN     Multi = (Blocks > 1);

  Bytes = Blocks * BLOCK;

  // Tabla ADMA2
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

  if (Multi) {
    // CMD23: cuantos bloques vienen (lectura "cerrada", sin CMD12)
    Status = SendCmd (23, (UINT32)Blocks, RSP_R1, NULL);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  if (EFI_ERROR (WaitIdle (TRUE))) {
    return EFI_TIMEOUT;
  }

  WR32 (R_INT_SIG_EN, 0);
  WR32 (R_INT_STS_EN, 0xFFFFFEFF);
  WR32 (R_INT_STS, 0xFFFFFFFF);
  WR8 (R_TIMEOUT, 0xE);

  // DMA: ADMA2 con direcciones de 64 bits, longitud de 16 bits
  WR16 (R_HOST_CTRL2, (RD16 (R_HOST_CTRL2) | 0x2000) & ~0x0400);
  WR8 (R_HOST_CTRL, (RD8 (R_HOST_CTRL) & ~0x18) | 0x10);
  WR32 (R_ADMA_LO, (UINT32)(UINTN)mDesc);
  WR32 (R_ADMA_HI, (UINT32)((UINT64)(UINTN)mDesc >> 32));

  WR16 (R_BLK_SIZE, BLOCK | 0x7000);
  WR32 (R_BLK_CNT32, (UINT32)Blocks);
  WR32 (R_ARG, Arg);
  WR32 (
    R_TR_CMD,
    ((UINT32)Cmd << 24) | (1U << 21) | ((UINT32)RSP_R1 << 16) |
    (Multi ? (1U << 5) : 0) | (1U << 4) | (1U << 1) | (1U << 0)
    );

  Status = WaitInt (INT_TRAN_END, 2000000, &S);
  WR32 (R_INT_STS, 0xFFFFFFFF);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, IDI ("\x01[WINSOC]\x05 eMMC lectura CMD%d arg 0x%x x%d fallo: %r (INT=0x%08x)\n", "\x01[WINSOC]\x05 eMMC read CMD%d arg 0x%x x%d failed: %r (INT=0x%08x)\n"), Cmd, Arg, Blocks, Status, S));
    ResetCmdDat ();
    return Status;
  }

  InvalidateDataCacheRange (mBounce, Bytes);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EmmcReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EmmcReadBlocks (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  EFI_STATUS  Status;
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
      Status = ReadBlocksRaw ((N > 1) ? 18 : 17, (UINT32)Lba, N);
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
EmmcWriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  return EFI_WRITE_PROTECTED;   // v0.4: solo lectura
}

STATIC
EFI_STATUS
EFIAPI
EmmcFlushBlocks (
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

EFI_STATUS
EFIAPI
WinsocEmmcEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  Addr;
  UINT32                SecCount;
  UINT32                Resp;
  EFI_EVENT             Ev;

  // Asegurar que el reloj del bus de registros de la eMMC este encendido
  // (registro "set" de las compuertas APB: solo prende bits, no apaga nada)
  MmioWrite32 (0x71000000UL + 0x1000 + 0x0, BIT25 | BIT29);

  DEBUG ((
    DEBUG_INFO,
    "\x01[WINSOC]\x05 eMMC: version 0x%04x, reloj 0x%04x, HOST_CTRL2 0x%04x, estado 0x%08x\n",
    RD16 (0xFE),
    RD16 (R_CLK_CTRL),
    RD16 (R_HOST_CTRL2),
    RD32 (R_PRES)
    ));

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

  // El reloj de la tarjeta debe estar encendido
  if (!(RD16 (R_CLK_CTRL) & BIT2)) {
    WR16 (R_CLK_CTRL, RD16 (R_CLK_CTRL) | BIT2);
  }

  // CMD13: ¿la eMMC responde?  (RCA = 1, como en Linux/u-boot)
  Status = SendCmd (13, 1U << 16, RSP_R1, &Resp);
  DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 eMMC CMD13 estado: %r 0x%08x\n", "\x01[WINSOC]\x05 eMMC CMD13 status: %r 0x%08x\n"), Status, Resp));

  // EXT_CSD: capacidad
  Status = ReadBlocksRaw (8, 0, 1);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, IDI ("\x01[WINSOC]\x05 eMMC ............................................ \x03NO RESPONDE\n", "\x01[WINSOC]\x05 eMMC ............................................ \x03NO ANSWER\n")));
    return EFI_DEVICE_ERROR;
  }

  SecCount = mBounce[212] | (mBounce[213] << 8) | (mBounce[214] << 16) | ((UINT32)mBounce[215] << 24);
  DEBUG ((
    DEBUG_INFO,
    "\x01[WINSOC]\x05 eMMC: %d MB, rev EXT_CSD %d, particion activa %d ....... \x02OK\n",
    (UINT32)(((UINT64)SecCount * BLOCK) >> 20),
    mBounce[192],
    mBounce[179] & 7
    ));

  // Si el bootloader dejo seleccionada una particion de arranque (boot0/boot1/
  // RPMB), volvemos al area de usuario (donde esta la GPT).  Solo cambia a
  // que parte se accede; no borra ni escribe datos.
  if ((mBounce[179] & 7) != 0) {
    Status = SendCmd (6, (3U << 24) | (179U << 16) | ((UINT32)(mBounce[179] & ~7) << 8), RSP_R1B, NULL);
    DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 eMMC: cambio al area de usuario: %r\n", "\x01[WINSOC]\x05 eMMC: switched to the user area: %r\n"), Status));
  }

  // ¿Tiene tabla GPT?
  if (!EFI_ERROR (ReadBlocksRaw (17, 1, 1))) {
    DEBUG ((
      DEBUG_INFO,
      "\x01[WINSOC]\x05 eMMC sector 1: '%c%c%c%c%c%c%c%c' %a\n",
      mBounce[0], mBounce[1], mBounce[2], mBounce[3], mBounce[4], mBounce[5], mBounce[6], mBounce[7],
      (CompareMem (mBounce, "EFI PART", 8) == 0) ? "\x02(GPT encontrada)" : "\x03(sin GPT?)"
      ));
  }

  mMedia.MediaId          = 1;
  mMedia.RemovableMedia   = FALSE;
  mMedia.MediaPresent     = TRUE;
  mMedia.LogicalPartition = FALSE;
  mMedia.ReadOnly         = TRUE;
  mMedia.WriteCaching     = FALSE;
  mMedia.BlockSize        = BLOCK;
  mMedia.IoAlign          = 4;
  mMedia.LastBlock        = (EFI_LBA)SecCount - 1;

  mBlockIo.Revision    = EFI_BLOCK_IO_PROTOCOL_REVISION;
  mBlockIo.Media       = &mMedia;
  mBlockIo.Reset       = EmmcReset;
  mBlockIo.ReadBlocks  = EmmcReadBlocks;
  mBlockIo.WriteBlocks = EmmcWriteBlocks;
  mBlockIo.FlushBlocks = EmmcFlushBlocks;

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
