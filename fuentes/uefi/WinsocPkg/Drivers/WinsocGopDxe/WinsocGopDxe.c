/** @file
  Proyecto WINSOC - salida grafica (GOP) para UEFI.

  El panel es vertical (1200x1920) pero la tablet se usa acostada, asi que
  UEFI ve una pantalla de 960x600 (acostada) y cada pixel se dibuja como un
  cuadro de 2x2 en el panel, rotado 90 grados.  Asi el texto de UEFI sale
  derecho y de buen tamano.

  Mantenemos una copia (shadow) de la imagen logica; cada operacion Blt
  actualiza la copia y luego "vuelca" solo el rectangulo que cambio.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/DevicePath.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <WinsocIdioma.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <Library/DevicePathLib.h>
#include <Library/PrintLib.h>
#include <WinsocScreen.h>
#include <Library/PcdLib.h>
#include <Library/IoLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <WinsocVentanaQemu.h>

#define SCALE   2
#define GOP_W   (WSC_L_W / SCALE)   // 960
#define GOP_H   (WSC_L_H / SCALE)   // 600

typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} WSC_GOP_DEVICE_PATH;


STATIC WSC_GOP_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 }
    },
    { 0x7e1c3a54, 0x4f0b, 0x4d8e, { 0x9a, 0x61, 0x1f, 0x2b, 0x6c, 0x7d, 0x8e, 0x92 }
    }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL          mGop;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE     mMode;
STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  mInfo;         // modo actual
STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  mModes[2];
STATIC UINT32                                *mShadow;

// Modo 0: 960x600 acostado (menus de UEFI, rotado por software)
// Modo 1: 1200x1920 nativo del panel, memoria de video directa
//         (lo que necesitan Windows y Linux para tener pantalla)
#define NATIVE  (mMode.Mode == 1)

// Vuelca un rectangulo de la copia logica (960x600) al panel fisico.
STATIC
VOID
Flush (
  UINTN  X0,
  UINTN  Y0,
  UINTN  W,
  UINTN  H
  )
{
  volatile UINT32  *Fb = WscFb ();
  UINTN            Lx, Ly, Px, P;
  UINT32           C;

  if (FixedPcdGetBool (PcdWinsocQemu) && (*(volatile UINT32 *)0x9E9FFFE8UL != 2)) {      // emulador: el menu se ve derecho, sin tener que voltear el PC
    VentanaQemu ((UINTN)mShadow, GOP_W, GOP_H);
    *(volatile UINT32 *)0x9E9FFFE8UL = 2;
  }

  // Recorremos en el orden de la memoria fisica: cada columna logica de
  // pixeles fisicos (Px) es una fila del panel.
  for (Lx = X0; Lx < X0 + W; Lx++) {
    for (Px = Lx * SCALE; Px < (Lx + 1) * SCALE; Px++) {
      P = Px * WSC_FB_W + (WSC_FB_W - (Y0 + H) * SCALE);
      for (Ly = Y0 + H; Ly > Y0; Ly--) {
        C       = mShadow[(Ly - 1) * GOP_W + Lx] & 0x00FFFFFF;
        Fb[P++] = C;
        Fb[P++] = C;
      }
    }
  }
}

STATIC
VOID
MuteDebugConsole (
  VOID
  )
{
  WINSOC_CONSOLE_STATE  *S = (WINSOC_CONSOLE_STATE *)(UINTN)WSC_STATE_ADDR;

  if (!S->Muted) {
    DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 Entregando la pantalla a la consola de UEFI...\n", "\x01[WINSOC]\x05 Handing the screen to the UEFI console...\n")));
    S->Muted = 1;
  }
}

STATIC
EFI_STATUS
EFIAPI
GopQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  IN  UINT32                                ModeNumber,
  OUT UINTN                                 *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  )
{
  if ((SizeOfInfo == NULL) || (Info == NULL) || (ModeNumber > 1)) {
    return EFI_INVALID_PARAMETER;
  }

  *Info = AllocateCopyPool (sizeof (mInfo), &mModes[ModeNumber]);
  if (*Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  *SizeOfInfo = sizeof (mInfo);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GopSetMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  IN  UINT32                        ModeNumber
  )
{
  volatile UINT32  *Fb = WscFb ();
  UINTN            I;

  if (ModeNumber > 1) {
    return EFI_UNSUPPORTED;
  }

  MuteDebugConsole ();
  mMode.Mode = ModeNumber;
  if (FixedPcdGetBool (PcdWinsocQemu) && (ModeNumber == 1)) VentanaQemu (WSC_FB_BASE, WSC_FB_W, WSC_FB_H);
  CopyMem (&mInfo, &mModes[ModeNumber], sizeof (mInfo));
  if (ModeNumber == 1) {
    mMode.FrameBufferBase = WSC_FB_BASE;
    mMode.FrameBufferSize = WSC_FB_W * WSC_FB_H * sizeof (UINT32);
    for (I = 0; I < WSC_FB_W * WSC_FB_H; I++) {
      Fb[I] = 0;
    }
  } else {
    mMode.FrameBufferBase = 0;
    mMode.FrameBufferSize = 0;
    ZeroMem (mShadow, GOP_W * GOP_H * sizeof (UINT32));
    Flush (0, 0, GOP_W, GOP_H);
  }

  return EFI_SUCCESS;
}

// Blt directo sobre la memoria de video (modo 1, 1200x1920)
STATIC
EFI_STATUS
NativeBlt (
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL      *BltBuffer,
  EFI_GRAPHICS_OUTPUT_BLT_OPERATION  Op,
  UINTN                              Sx,
  UINTN                              Sy,
  UINTN                              Dx,
  UINTN                              Dy,
  UINTN                              W,
  UINTN                              H,
  UINTN                              Delta
  )
{
  volatile UINT32  *Fb = WscFb ();
  UINT32           *Row;
  UINT32           Fill;
  UINTN            X, Y;

  switch (Op) {
    case EfiBltVideoFill:
      if ((Dx + W > WSC_FB_W) || (Dy + H > WSC_FB_H)) {
        return EFI_INVALID_PARAMETER;
      }

      Fill = *(UINT32 *)BltBuffer & 0x00FFFFFF;
      for (Y = Dy; Y < Dy + H; Y++) {
        for (X = Dx; X < Dx + W; X++) {
          Fb[Y * WSC_FB_W + X] = Fill;
        }
      }

      break;

    case EfiBltVideoToBltBuffer:
      if ((Sx + W > WSC_FB_W) || (Sy + H > WSC_FB_H)) {
        return EFI_INVALID_PARAMETER;
      }

      for (Y = 0; Y < H; Y++) {
        Row = (UINT32 *)((UINT8 *)BltBuffer + (Dy + Y) * Delta) + Dx;
        for (X = 0; X < W; X++) {
          Row[X] = Fb[(Sy + Y) * WSC_FB_W + Sx + X];
        }
      }

      break;

    case EfiBltBufferToVideo:
      if ((Dx + W > WSC_FB_W) || (Dy + H > WSC_FB_H)) {
        return EFI_INVALID_PARAMETER;
      }

      for (Y = 0; Y < H; Y++) {
        Row = (UINT32 *)((UINT8 *)BltBuffer + (Sy + Y) * Delta) + Sx;
        for (X = 0; X < W; X++) {
          Fb[(Dy + Y) * WSC_FB_W + Dx + X] = Row[X] & 0x00FFFFFF;
        }
      }

      break;

    case EfiBltVideoToVideo:
      if ((Sx + W > WSC_FB_W) || (Sy + H > WSC_FB_H) || (Dx + W > WSC_FB_W) || (Dy + H > WSC_FB_H)) {
        return EFI_INVALID_PARAMETER;
      }

      if (Dy <= Sy) {
        for (Y = 0; Y < H; Y++) {
          for (X = 0; X < W; X++) {
            Fb[(Dy + Y) * WSC_FB_W + Dx + X] = Fb[(Sy + Y) * WSC_FB_W + Sx + X];
          }
        }
      } else {
        for (Y = H; Y > 0; Y--) {
          for (X = 0; X < W; X++) {
            Fb[(Dy + Y - 1) * WSC_FB_W + Dx + X] = Fb[(Sy + Y - 1) * WSC_FB_W + Sx + X];
          }
        }
      }

      break;

    default:
      return EFI_INVALID_PARAMETER;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GopBlt (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL       *This,
  IN  EFI_GRAPHICS_OUTPUT_BLT_PIXEL      *BltBuffer  OPTIONAL,
  IN  EFI_GRAPHICS_OUTPUT_BLT_OPERATION  BltOperation,
  IN  UINTN                              SourceX,
  IN  UINTN                              SourceY,
  IN  UINTN                              DestinationX,
  IN  UINTN                              DestinationY,
  IN  UINTN                              Width,
  IN  UINTN                              Height,
  IN  UINTN                              Delta         OPTIONAL
  )
{
  UINTN   Y;
  UINT32  *Src;
  UINT32  Fill;
  UINTN   X;

  if ((Width == 0) || (Height == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  if (Delta == 0) {
    Delta = Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  }

  if (NATIVE) {
    return NativeBlt (BltBuffer, BltOperation, SourceX, SourceY, DestinationX, DestinationY, Width, Height, Delta);
  }

  switch (BltOperation) {
    case EfiBltVideoFill:
      if ((DestinationX + Width > GOP_W) || (DestinationY + Height > GOP_H)) {
        return EFI_INVALID_PARAMETER;
      }

      MuteDebugConsole ();
      Fill = *(UINT32 *)BltBuffer;
      for (Y = DestinationY; Y < DestinationY + Height; Y++) {
        for (X = DestinationX; X < DestinationX + Width; X++) {
          mShadow[Y * GOP_W + X] = Fill;
        }
      }

      Flush (DestinationX, DestinationY, Width, Height);
      break;

    case EfiBltVideoToBltBuffer:
      if ((SourceX + Width > GOP_W) || (SourceY + Height > GOP_H)) {
        return EFI_INVALID_PARAMETER;
      }

      for (Y = 0; Y < Height; Y++) {
        CopyMem (
          (UINT8 *)BltBuffer + (DestinationY + Y) * Delta + DestinationX * sizeof (UINT32),
          &mShadow[(SourceY + Y) * GOP_W + SourceX],
          Width * sizeof (UINT32)
          );
      }

      break;

    case EfiBltBufferToVideo:
      if ((DestinationX + Width > GOP_W) || (DestinationY + Height > GOP_H)) {
        return EFI_INVALID_PARAMETER;
      }

      MuteDebugConsole ();
      for (Y = 0; Y < Height; Y++) {
        Src = (UINT32 *)((UINT8 *)BltBuffer + (SourceY + Y) * Delta + SourceX * sizeof (UINT32));
        CopyMem (&mShadow[(DestinationY + Y) * GOP_W + DestinationX], Src, Width * sizeof (UINT32));
      }

      Flush (DestinationX, DestinationY, Width, Height);
      break;

    case EfiBltVideoToVideo:
      if ((SourceX + Width > GOP_W) || (SourceY + Height > GOP_H) ||
          (DestinationX + Width > GOP_W) || (DestinationY + Height > GOP_H))
      {
        return EFI_INVALID_PARAMETER;
      }

      MuteDebugConsole ();
      if (DestinationY <= SourceY) {
        for (Y = 0; Y < Height; Y++) {
          CopyMem (
            &mShadow[(DestinationY + Y) * GOP_W + DestinationX],
            &mShadow[(SourceY + Y) * GOP_W + SourceX],
            Width * sizeof (UINT32)
            );
        }
      } else {
        for (Y = Height; Y > 0; Y--) {
          CopyMem (
            &mShadow[(DestinationY + Y - 1) * GOP_W + DestinationX],
            &mShadow[(SourceY + Y - 1) * GOP_W + SourceX],
            Width * sizeof (UINT32)
            );
        }
      }

      Flush (DestinationX, DestinationY, Width, Height);
      break;

    default:
      return EFI_INVALID_PARAMETER;
  }

  return EFI_SUCCESS;
}

// Antes de arrancar un sistema operativo (cualquier cosa que no este dentro
// de nuestro propio firmware, como la Shell), pasamos al modo nativo con
// memoria de video directa: Windows la necesita para dibujar.
STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT16                    *Current;
  UINT8                     *Opt;
  CHAR16                    Name[16];
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  UINTN                     Size;
  BOOLEAN                   Internal = FALSE;

  if (NATIVE) {
    return;
  }

  GetEfiGlobalVariable2 (L"BootCurrent", (VOID **)&Current, &Size);
  if (Current != NULL) {
    UnicodeSPrint (Name, sizeof (Name), L"Boot%04x", *Current);
    GetEfiGlobalVariable2 (Name, (VOID **)&Opt, &Size);
    if (Opt != NULL) {
      // EFI_LOAD_OPTION: Attributes(4) FilePathListLength(2) Description(...) FilePathList
      Dp = (EFI_DEVICE_PATH_PROTOCOL *)(Opt + 6 + StrSize ((CHAR16 *)(Opt + 6)));
      while (!IsDevicePathEnd (Dp)) {
        if ((DevicePathType (Dp) == MEDIA_DEVICE_PATH) && (DevicePathSubType (Dp) == MEDIA_PIWG_FW_FILE_DP)) {
          Internal = TRUE;
        }

        Dp = NextDevicePathNode (Dp);
      }

      FreePool (Opt);
    }

    FreePool (Current);
  }

  if (!Internal) {
    GopSetMode (&mGop, 1);
  }
}

EFI_STATUS
EFIAPI
WinsocGopEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HANDLE  Handle;
  EFI_STATUS  Status;

  mShadow = AllocateZeroPool (GOP_W * GOP_H * sizeof (UINT32));
  if (mShadow == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  mModes[0].Version              = 0;
  mModes[0].HorizontalResolution = GOP_W;
  mModes[0].VerticalResolution   = GOP_H;
  mModes[0].PixelFormat          = PixelBltOnly;
  mModes[0].PixelsPerScanLine    = GOP_W;

  mModes[1].Version              = 0;
  mModes[1].HorizontalResolution = WSC_FB_W;
  mModes[1].VerticalResolution   = WSC_FB_H;
  mModes[1].PixelFormat          = PixelBlueGreenRedReserved8BitPerColor;
  mModes[1].PixelsPerScanLine    = WSC_FB_W;

  CopyMem (&mInfo, &mModes[0], sizeof (mInfo));

  mMode.MaxMode         = 2;
  mMode.Mode            = 0;
  mMode.Info            = &mInfo;
  mMode.SizeOfInfo      = sizeof (mInfo);
  mMode.FrameBufferBase = 0;
  mMode.FrameBufferSize = 0;

  mGop.QueryMode = GopQueryMode;
  mGop.SetMode   = GopSetMode;
  mGop.Blt       = GopBlt;
  mGop.Mode      = &mMode;

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiDevicePathProtocolGuid,
                  &mDevicePath,
                  &gEfiGraphicsOutputProtocolGuid,
                  &mGop,
                  NULL
                  );

  if (!EFI_ERROR (Status)) {
    EFI_EVENT  Ev;
    EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &Ev);
  }

  DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 Pantalla para UEFI: %dx%d acostada ............. %a\n", "\x01[WINSOC]\x05 UEFI screen: %dx%d landscape ................... %a\n"), GOP_W, GOP_H, EFI_ERROR (Status) ? "\x03" "ERROR" : "\x02" "OK"));
  return Status;
}
