/** @file
  Proyecto WINSOC - pantalla del Galaxy Tab A8 (SM-X200).

  El bootloader de Samsung deja encendido el panel (1200x1920, vertical) con
  su memoria de video en 0x9E000000, formato XRGB8888.  Nosotros dibujamos
  "acostado" (1920x1200) rotando 90 grados en software, igual que fw0.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef WINSOC_SCREEN_H_
#define WINSOC_SCREEN_H_

#include <Base.h>

#define WSC_FB_BASE       0x9E000000UL
#define WSC_FB_W          1200          // ancho fisico (vertical)
#define WSC_FB_H          1920          // alto fisico
#define WSC_L_W           1920          // ancho logico (acostado)
#define WSC_L_H           1200          // alto logico

// Estado de la consola compartido por todos los modulos (SEC, DXE...).
// Vive dentro de la reserva del logo (0x9E000000 + 0x9E4000), despues de
// los 9 MB que ocupa la imagen.
// Pantalla "acostada" para Windows (1920x1200, 4 bytes/pixel); la copia
// girada al panel la hace el driver WinsocPantalla.sys
#define WSC_SHADOW_BASE   0x9EA00000UL
#define WSC_SHADOW_SIZE   0x00900000UL

#define WSC_STATE_ADDR    0x9E900000UL
#define WSC_STATE_MAGIC   0x434F5357    // "WSOC"

typedef struct {
  UINT32    Magic;
  UINT32    Col;
  UINT32    Row;
  UINT32    Muted;      // 1 = la consola grafica de UEFI ya tomo la pantalla
  UINT32    Color;
  UINT32    Pages;
} WINSOC_CONSOLE_STATE;

#define WSC_COLOR_TEXT    0x00C8C8C8
#define WSC_COLOR_ORANGE  0x00FF9628
#define WSC_COLOR_GREEN   0x0050E650
#define WSC_COLOR_RED     0x00FF5050
#define WSC_COLOR_YELLOW  0x00FFE680

static inline volatile UINT32 *
WscFb (
  VOID
  )
{
  return (volatile UINT32 *)(UINTN)WSC_FB_BASE;
}

// Pinta un pixel en coordenadas "acostadas" (x: 0..1919, y: 0..1199).
static inline VOID
WscPutPixel (
  UINTN   X,
  UINTN   Y,
  UINT32  Color
  )
{
  WscFb ()[X * WSC_FB_W + (WSC_FB_W - 1 - Y)] = Color;
}

#endif
