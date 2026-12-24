/** @file
  Proyecto WINSOC - "puerto serie" que escribe en la pantalla.

  La tablet no tiene un puerto serie a la mano, asi que todos los mensajes
  de depuracion de UEFI (DEBUG(), ASSERT...) se dibujan como texto sobre la
  memoria de video que dejo encendida el bootloader.

  Codigos de color dentro del texto: \x01 naranja, \x02 verde, \x03 rojo,
  \x04 amarillo, \x05 texto normal.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Base.h>
#include <Library/SerialPortLib.h>
#include <WinsocScreen.h>
#include <WinsocFont.h>

#define SCALE   2
#define CELL_W  (WFONT_W * SCALE)       // 16
#define CELL_H  (WFONT_H * SCALE)       // 38
#define COLS    (WSC_L_W / CELL_W)      // 120
#define ROWS    (WSC_L_H / CELL_H)      // 31

STATIC CONST CHAR8  mBanner[] =
  "\x01WINSOC UEFI 1.1\x05   Samsung Galaxy Tab A8 (SM-X200)  -  Unisoc T618\n"
  "\x01===============\n";

UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  );

#ifdef WINSOC_SEC
STATIC BOOLEAN  mSecInitDone = FALSE;
#endif

STATIC
WINSOC_CONSOLE_STATE *
State (
  VOID
  )
{
  return (WINSOC_CONSOLE_STATE *)(UINTN)WSC_STATE_ADDR;
}

// Rellena un rectangulo "acostado" recorriendo la memoria en orden fisico.
STATIC
VOID
FillRect (
  UINTN   X0,
  UINTN   Y0,
  UINTN   W,
  UINTN   H,
  UINT32  Color
  )
{
  volatile UINT32  *Fb = WscFb ();
  UINTN            X, P, PEnd;

  for (X = X0; X < X0 + W; X++) {
    P    = X * WSC_FB_W + (WSC_FB_W - Y0 - H);
    PEnd = P + H;
    for ( ; P < PEnd; P++) {
      Fb[P] = Color;
    }
  }
}

STATIC
VOID
DrawChar (
  UINTN   Col,
  UINTN   Row,
  CHAR8   Ch,
  UINT32  Color
  )
{
  CONST UINT8  *Glyph;
  UINTN        Gx, Gy, Sx, Sy, Px, Py;
  UINT32       C;

  if ((Ch < 0x20) || (Ch > 0x7E)) {
    Ch = '?';
  }

  Glyph = mWinsocFont[Ch - 0x20];
  Px    = Col * CELL_W;
  Py    = Row * CELL_H;

  for (Gx = 0; Gx < WFONT_W; Gx++) {
    for (Sx = 0; Sx < SCALE; Sx++) {
      for (Gy = 0; Gy < WFONT_H; Gy++) {
        C = (Glyph[Gy] & (0x80 >> Gx)) ? Color : 0;
        for (Sy = 0; Sy < SCALE; Sy++) {
          WscPutPixel (Px + Gx * SCALE + Sx, Py + Gy * SCALE + Sy, C);
        }
      }
    }
  }
}

STATIC
VOID
ClearScreen (
  VOID
  )
{
  FillRect (0, 0, WSC_L_W, WSC_L_H, 0);
}

STATIC
VOID
ResetConsole (
  VOID
  )
{
  WINSOC_CONSOLE_STATE  *S = State ();

  S->Magic = WSC_STATE_MAGIC;
  S->Col   = 0;
  S->Row   = 0;
  S->Muted = 0;
  S->Color = WSC_COLOR_TEXT;
  S->Pages = 0;
  ClearScreen ();
  SerialPortWrite ((UINT8 *)mBanner, sizeof (mBanner) - 1);
}

RETURN_STATUS
EFIAPI
SerialPortInitialize (
  VOID
  )
{
 #ifdef WINSOC_SEC
  if (!mSecInitDone) {
    mSecInitDone = TRUE;
    ResetConsole ();
    return RETURN_SUCCESS;
  }

 #endif
  if (State ()->Magic != WSC_STATE_MAGIC) {
    ResetConsole ();
  }

  return RETURN_SUCCESS;
}

STATIC
VOID
NewLine (
  WINSOC_CONSOLE_STATE  *S
  )
{
  S->Col = 0;
  S->Row++;     // si la pagina se lleno, se limpia al escribir el siguiente caracter
}

UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  WINSOC_CONSOLE_STATE  *S = State ();
  UINTN                   I;
  UINT8                   Ch;

  if (Buffer == NULL) {
    return 0;
  }
  return NumberOfBytes;   // v10d: pantalla limpia, no se dibuja texto

  if (S->Magic != WSC_STATE_MAGIC) {
    ResetConsole ();
  }

  if (S->Muted) {
    return NumberOfBytes;
  }

  for (I = 0; I < NumberOfBytes; I++) {
    Ch = Buffer[I];
    switch (Ch) {
      case '\n':
        NewLine (S);
        S->Color = WSC_COLOR_TEXT;
        break;
      case '\r':
        S->Col = 0;
        break;
      case '\f':                                  // pagina nueva
        ClearScreen ();
        S->Row = 0;
        S->Col = 0;
        break;
      case '\t':
        S->Col = (S->Col + 4) & ~3U;
        break;
      case 0x01: S->Color = WSC_COLOR_ORANGE;
        break;
      case 0x02: S->Color = WSC_COLOR_GREEN;
        break;
      case 0x03: S->Color = WSC_COLOR_RED;
        break;
      case 0x04: S->Color = WSC_COLOR_YELLOW;
        break;
      case 0x05: S->Color = WSC_COLOR_TEXT;
        break;
      default:
        if (Ch < 0x20) {
          break;
        }

        if (S->Col >= COLS) {
          NewLine (S);
        }

        if (S->Row >= ROWS) {
          // Pagina llena: limpiamos y seguimos arriba (mas rapido que desplazar).
          ClearScreen ();
          S->Row = 0;
          S->Pages++;
        }

        DrawChar (S->Col, S->Row, (CHAR8)Ch, S->Color);
        S->Col++;
        break;
    }
  }

  return NumberOfBytes;
}

UINTN
EFIAPI
SerialPortRead (
  OUT UINT8  *Buffer,
  IN  UINTN  NumberOfBytes
  )
{
  return 0;
}

BOOLEAN
EFIAPI
SerialPortPoll (
  VOID
  )
{
  return FALSE;
}

RETURN_STATUS
EFIAPI
SerialPortSetControl (
  IN UINT32  Control
  )
{
  return RETURN_UNSUPPORTED;
}

RETURN_STATUS
EFIAPI
SerialPortGetControl (
  OUT UINT32  *Control
  )
{
  *Control = 0;
  return RETURN_SUCCESS;
}

RETURN_STATUS
EFIAPI
SerialPortSetAttributes (
  IN OUT UINT64              *BaudRate,
  IN OUT UINT32              *ReceiveFifoDepth,
  IN OUT UINT32              *Timeout,
  IN OUT EFI_PARITY_TYPE     *Parity,
  IN OUT UINT8               *DataBits,
  IN OUT EFI_STOP_BITS_TYPE  *StopBits
  )
{
  return RETURN_UNSUPPORTED;
}
