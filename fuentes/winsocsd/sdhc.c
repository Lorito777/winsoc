/*
  WINSOC - WinsocSd.sys: lector MicroSD de la Galaxy Tab A8 (Unisoc "sdhc-r11p1")
  para Windows, como "miniport" de sdport.sys.

  Basado en el ejemplo "sdhc" de Microsoft (Windows-driver-samples, licencia
  MS-PL, ver LICENSE-MS-PL.txt).  Cambios de WINSOC (buscar "WINSOC"):
    - reloj base: el registro de capacidades dice 0; el real es 390 MHz (reloj
      "2x"), que con la formula estandar equivale a 195 MHz
    - la ranura no avisa si hay tarjeta (va por un GPIO aparte): siempre "si hay"
    - SOLO LECTURA por ahora (protegida contra escritura) para no danar nada
    - sin modos rapidos (1,8 V / UHS) ni 8 bits: 4 bits a 25 MHz, como el UEFI
    - DMA ADMA2 de 32 bits (descriptores de 8 bytes) y registros propios de
      Unisoc (retardos DLL, "dll backup") rehechos despues de cada reinicio
    - la corriente (PMIC) y los relojes ya los dejo encendidos el UEFI
*/
/*++

Copyright (c) 2002-2014  Microsoft Corporation

Module Name:

    sdhc.c

Abstract:

    This file contains the code that interfaces with standard host controller
    implementations.

Author:

    Greg Garbern (greggar) 01-May-2014

Environment:

    Kernel mode only.

Revision History:

    Greg Garbern (greggar) 12-June-2014

--*/

#include <ntddk.h>
#include <sdport.h>
#include "sdhc.h"

// WINSOC: modo de transferencia pendiente (se escribe junto con la orden)
static USHORT WinsocTransferMode;

//
// WINSOC: tres barras de cuadritos en pantalla (debajo de las de WinsocKeys)
// para ver la actividad sin depurador:
//   verde = interrupciones atendidas, azul = ordenes enviadas, rojo = errores
// Cada barra muestra cuantos digitos binarios tiene el contador (1, 2-3, 4-7...).
//
#define WS_FB_PHYS   0x9E000000ULL
#define WS_FB_W      1200
#define WS_FB_SIZE   (1200 * 1920 * 4)
static volatile ULONG *g_WsFb;
static volatile LONG g_WsIsr, g_WsReq, g_WsErr;
static volatile ULONG g_WsLastErr;   // bits del ultimo error (registro 0x32)

// Bitacora de las ultimas 16 ordenes (una fila por orden, la mas nueva arriba):
//   6 cuadritos = numero de la orden (CMD) en binario (blanco = 1)
//   1 cuadrito  = gris: sin datos, azul: con datos (lectura)
//   1 cuadrito  = verde: termino bien, rojo: error, negro: sin terminar
//   16 cuadritos = bits del error (amarillo = 1)
#define WS_LOG 16
typedef struct { PVOID Req; UCHAR Cmd; UCHAR Data; UCHAR State; USHORT Err; } WS_ENTRY;
static WS_ENTRY g_WsLog[WS_LOG];
static ULONG g_WsLogHead;

static VOID WsSq(ULONG Col, ULONG Row, ULONG Color)
{
    ULONG x, y, x0 = 16 + Col * 26, y0 = 440 + Row * 26;
    if (g_WsFb == NULL) return;
    for (y = y0; y < y0 + 20; y++)
        for (x = x0; x < x0 + 20; x++)
            g_WsFb[y * WS_FB_W + x] = Color;
}

static volatile LONG g_WsDataBad;
static VOID WsDrawLog(VOID)
{
    ULONG r, i;
    if (g_WsDataBad == 0) return;   // v10: solo si hubo lecturas malas
    for (r = 0; r < WS_LOG; r++) {
        WS_ENTRY *e = &g_WsLog[(g_WsLogHead + WS_LOG - 1 - r) % WS_LOG];
        if (e->Req == NULL && e->State == 0) {
            for (i = 0; i < 25; i++) WsSq(i, r, 0x00202020);
            continue;
        }
        for (i = 0; i < 6; i++) WsSq(i, r, (e->Cmd & (0x20 >> i)) ? 0x00FFFFFF : 0x00404040);
        WsSq(6, r, 0x00000000);
        WsSq(7, r, e->Data ? 0x003080FF : 0x00808080);
        WsSq(8, r, e->State == 1 ? 0x00000000 : (e->State == 2 ? 0x0000E000 : 0x00FF2020));
        for (i = 0; i < 16; i++) WsSq(9 + i, r, (e->Err & (1u << i)) ? 0x00FFE000 : 0x00303030);
    }
}

static VOID WsDraw(VOID);
// fuente 8x14 generada de DejaVu Sans Mono (licencia libre de Bitstream Vera)
static const char g_WsChars[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:#=/.-+";
static const UCHAR g_WsFont[44][14] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x00,0x00,0x00,0x3C,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00}, // '0'
    {0x00,0x00,0x00,0x78,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x7E,0x00,0x00}, // '1'
    {0x00,0x00,0x00,0x3C,0x4C,0x06,0x0E,0x0C,0x18,0x30,0x60,0x7E,0x00,0x00}, // '2'
    {0x00,0x00,0x00,0x3C,0x46,0x06,0x3C,0x06,0x06,0x06,0x46,0x3C,0x00,0x00}, // '3'
    {0x00,0x00,0x00,0x0C,0x1C,0x3C,0x6C,0x4C,0x7E,0x0C,0x0C,0x0C,0x00,0x00}, // '4'
    {0x00,0x00,0x00,0x7C,0x60,0x60,0x7C,0x4E,0x06,0x06,0x4E,0x3C,0x00,0x00}, // '5'
    {0x00,0x00,0x00,0x3C,0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0x3C,0x00,0x00}, // '6'
    {0x00,0x00,0x00,0x7E,0x06,0x0C,0x0C,0x1C,0x18,0x18,0x30,0x30,0x00,0x00}, // '7'
    {0x00,0x00,0x00,0x3C,0x66,0x66,0x3C,0x66,0x66,0x66,0x66,0x3C,0x00,0x00}, // '8'
    {0x00,0x00,0x00,0x3C,0x6E,0x66,0x66,0x6E,0x3E,0x06,0x4C,0x38,0x00,0x00}, // '9'
    {0x00,0x00,0x00,0x18,0x3C,0x3C,0x2C,0x64,0x7E,0x66,0x46,0xC3,0x00,0x00}, // 'A'
    {0x00,0x00,0x00,0x7C,0x66,0x66,0x66,0x7C,0x66,0x66,0x66,0x7C,0x00,0x00}, // 'B'
    {0x00,0x00,0x00,0x1C,0x32,0x60,0x60,0x60,0x60,0x60,0x32,0x1C,0x00,0x00}, // 'C'
    {0x00,0x00,0x00,0x7C,0x6E,0x66,0x66,0x66,0x66,0x66,0x6E,0x7C,0x00,0x00}, // 'D'
    {0x00,0x00,0x00,0x7E,0x60,0x60,0x60,0x7E,0x60,0x60,0x60,0x7E,0x00,0x00}, // 'E'
    {0x00,0x00,0x00,0x7E,0x60,0x60,0x60,0x7E,0x60,0x60,0x60,0x60,0x00,0x00}, // 'F'
    {0x00,0x00,0x00,0x1C,0x72,0x60,0x60,0x6E,0x66,0x66,0x36,0x3E,0x00,0x00}, // 'G'
    {0x00,0x00,0x00,0x66,0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x66,0x00,0x00}, // 'H'
    {0x00,0x00,0x00,0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x7E,0x00,0x00}, // 'I'
    {0x00,0x00,0x00,0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C,0x4C,0x7C,0x00,0x00}, // 'J'
    {0x00,0x00,0x00,0x66,0x6C,0x7C,0x78,0x78,0x6C,0x6C,0x66,0x67,0x00,0x00}, // 'K'
    {0x00,0x00,0x00,0x60,0x60,0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00,0x00}, // 'L'
    {0x00,0x00,0x00,0xE6,0xE6,0xFE,0xFE,0xDA,0xDA,0xC2,0xC2,0xC2,0x00,0x00}, // 'M'
    {0x00,0x00,0x00,0x66,0x66,0x76,0x76,0x5E,0x4E,0x4E,0x4E,0x46,0x00,0x00}, // 'N'
    {0x00,0x00,0x00,0x3C,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00}, // 'O'
    {0x00,0x00,0x00,0x7C,0x66,0x66,0x66,0x66,0x7C,0x60,0x60,0x60,0x00,0x00}, // 'P'
    {0x00,0x00,0x00,0x3C,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x0E,0x04}, // 'Q'
    {0x00,0x00,0x00,0x7C,0x66,0x66,0x66,0x66,0x7C,0x6C,0x66,0x67,0x00,0x00}, // 'R'
    {0x00,0x00,0x00,0x3C,0x62,0x60,0x70,0x3C,0x0E,0x06,0x46,0x3C,0x00,0x00}, // 'S'
    {0x00,0x00,0x00,0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00,0x00}, // 'T'
    {0x00,0x00,0x00,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00}, // 'U'
    {0x00,0x00,0x00,0xC6,0x66,0x66,0x66,0x64,0x3C,0x3C,0x3C,0x38,0x00,0x00}, // 'V'
    {0x00,0x00,0x00,0xC3,0xC3,0xDB,0xDA,0x5A,0x7E,0x6E,0x66,0x66,0x00,0x00}, // 'W'
    {0x00,0x00,0x00,0xE6,0x66,0x3C,0x3C,0x18,0x3C,0x3C,0x66,0xC6,0x00,0x00}, // 'X'
    {0x00,0x00,0x00,0xC7,0x66,0x6E,0x3C,0x38,0x18,0x18,0x18,0x18,0x00,0x00}, // 'Y'
    {0x00,0x00,0x00,0x7E,0x06,0x0E,0x1C,0x18,0x38,0x70,0x60,0x7E,0x00,0x00}, // 'Z'
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x18,0x18,0x00,0x00}, // ':'
    {0x00,0x00,0x00,0x00,0x12,0x16,0x7F,0x24,0x2C,0xFE,0x68,0x48,0x00,0x00}, // '#'
    {0x00,0x00,0x00,0x00,0x00,0x00,0xFE,0xFE,0x00,0xFE,0xFE,0x00,0x00,0x00}, // '='
    {0x00,0x00,0x00,0x06,0x04,0x0C,0x0C,0x08,0x18,0x10,0x30,0x20,0x60,0x40}, // '/'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00,0x00}, // '.'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x3C,0x3C,0x00,0x00,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x18,0x18,0x18,0xFE,0xFE,0x18,0x18,0x18,0x00,0x00}, // '+'
};

//
// WINSOC v8: panel de texto con los registros del controlador en el momento
// del fallo, para saber exactamente que paso sin depurador.
//
typedef struct {
    ULONG Int, AdmaErr, AcHc2, Pres, Hc, Clk, TmCmd, Blk, Cnt, Arg, AdmaLo, AdmaHi, Resp;
} WS_REGS;
static WS_REGS g_WsSnap;          // al llegar la interrupcion de error
static WS_REGS g_WsRb;            // releido justo despues de mandar la orden con datos
static volatile ULONG g_WsSnapOk, g_WsRbOk;
static ULONG g_WsWrote;           // lo que escribimos en 0x0C (modo + orden)
static ULONG g_WsSnapCmd, g_WsSnapErr;
static ULONGLONG g_WsTabPhys, g_WsSgAddr;
static ULONG g_WsSgLen, g_WsSgN, g_WsDesc[4];
static volatile LONG g_WsDataOk;
static volatile ULONG *g_WsRegs;  // base virtual del controlador

static ULONG WsR(ULONG Off) { return g_WsRegs ? READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR) g_WsRegs + Off)) : 0xDEADDEAD; }

static VOID WsReadRegs(WS_REGS *R)
{
    R->Int = WsR(0x30); R->AdmaErr = WsR(0x54); R->AcHc2 = WsR(0x3C);
    R->Pres = WsR(0x24); R->Hc = WsR(0x28); R->Clk = WsR(0x2C);
    R->TmCmd = WsR(0x0C); R->Blk = WsR(0x04); R->Cnt = WsR(0x00);
    R->Arg = WsR(0x08); R->AdmaLo = WsR(0x58); R->AdmaHi = WsR(0x5C); R->Resp = WsR(0x10);
}

static ULONG WS_TX0 = 690, WS_TY0 = 300;   // v10: se mueve segun el modo
#define WS_TW   31      // caracteres por linea
static VOID WsChar(ULONG X, ULONG Y, char C, ULONG Fg)
{
    ULONG i, gx, gy, k = 0;
    for (i = 0; g_WsChars[i]; i++) if (g_WsChars[i] == C) { k = i; break; }
    for (gy = 0; gy < 28; gy++)
        for (gx = 0; gx < 16; gx++) {
            ULONG On = (g_WsFont[k][gy >> 1] >> (7 - (gx >> 1))) & 1;
            g_WsFb[(Y + gy) * WS_FB_W + X + gx] = On ? Fg : 0x00101010;
        }
}
static VOID WsLine(ULONG Row, const char *T, ULONG Fg)
{
    ULONG i, Y = WS_TY0 + Row * 30;
    BOOLEAN End = FALSE;
    if (g_WsFb == NULL) return;
    for (i = 0; i < WS_TW; i++) {
        if (!End && T[i] == 0) End = TRUE;
        WsChar(WS_TX0 + i * 16, Y, End ? ' ' : T[i], Fg);
    }
}
// arma "ETIQ xxxxxxxx xxxxxxxx" en Buf
static char *WsHex(char *P, ULONG V, ULONG Digits)
{
    LONG i;
    for (i = (LONG) Digits - 1; i >= 0; i--) *P++ = "0123456789ABCDEF"[(V >> (i * 4)) & 0xF];
    return P;
}
static char *WsStr(char *P, const char *S) { while (*S) *P++ = *S++; return P; }
static char *WsDec(char *P, ULONG V)
{
    char T[12]; int n = 0;
    do { T[n++] = (char) ('0' + V % 10); V /= 10; } while (V && n < 11);
    while (n) *P++ = T[--n];
    return P;
}
static VOID WsRow2(ULONG Row, const char *L1, ULONG V1, const char *L2, ULONG V2, ULONG D2, ULONG Fg)
{
    char B[40], *P = B;
    P = WsStr(P, L1); P = WsHex(P, V1, 8);
    if (L2) { *P++ = ' '; P = WsStr(P, L2); P = WsHex(P, V2, D2); }
    *P = 0;
    WsLine(Row, B, Fg);
}
static VOID WsRegsBlock(ULONG Row, const WS_REGS *R, ULONG Fg)
{
    WsRow2(Row + 0, "INT  ", R->Int, "ADMAERR ", R->AdmaErr & 0xFF, 2, Fg);
    WsRow2(Row + 1, "PRES ", R->Pres, "ACERR ", R->AcHc2 & 0xFFFF, 4, Fg);
    WsRow2(Row + 2, "HC   ", R->Hc, "HC2 ", R->AcHc2 >> 16, 4, Fg);
    WsRow2(Row + 3, "CLK  ", R->Clk, "ARG ", R->Arg, 8, Fg);
    WsRow2(Row + 4, "TMCMD", R->TmCmd, "RESP ", R->Resp, 8, Fg);
    WsRow2(Row + 5, "BLK  ", R->Blk, "CNT ", R->Cnt, 8, Fg);
    WsRow2(Row + 6, "ADMA ", R->AdmaHi, "", R->AdmaLo, 8, Fg);
}
static VOID WsDrawText(VOID)
{
    char B[40], *P;
    if (g_WsFb == NULL) return;
    // v10: modo compacto mientras no haya lecturas malas: una sola linea
    // encima del panel de la eMMC.  Con errores, el panel completo de antes.
    if (g_WsDataBad == 0) {
        WS_TX0 = 16; WS_TY0 = 1020;
        P = B; P = WsStr(P, "SD V10 LECTURAS OK "); P = WsDec(P, (ULONG) g_WsDataOk & 0xFFFFF);
        P = WsStr(P, " MAL 0"); *P = 0;
        WsLine(0, B, 0x0000E000);
        return;
    }
    WS_TX0 = 690; WS_TY0 = 300;
    P = B; P = WsStr(P, "SD V10 LECTURAS OK "); P = WsDec(P, (ULONG) g_WsDataOk & 0xFFFF);
    P = WsStr(P, " MAL "); P = WsDec(P, (ULONG) g_WsDataBad & 0xFFFF); *P = 0;
    WsLine(0, B, 0x00FFFFFF);
    if (!g_WsSnapOk) {
        WsLine(1, "SIN ERRORES TODAVIA", 0x0000E000);
    } else {
        P = B; P = WsStr(P, "FALLO CMD"); P = WsDec(P, g_WsSnapCmd);
        P = WsStr(P, " ERR "); P = WsHex(P, g_WsSnapErr, 4); *P = 0;
        WsLine(1, B, 0x00FF4040);
        WsLine(2, "-- AL FALLAR --", 0x00FFE000);
        WsRegsBlock(3, &g_WsSnap, 0x00FFFFFF);
    }
    WsLine(10, "-- AL MANDAR ORDEN CON DATOS --", 0x00FFE000);
    if (g_WsRbOk) {
        WsRow2(11, "ESCRIBI ", g_WsWrote, NULL, 0, 0, 0x0080C0FF);
        WsRegsBlock(12, &g_WsRb, 0x0080C0FF);
        WsRow2(19, "TABLA ", (ULONG)(g_WsTabPhys >> 32), "", (ULONG) g_WsTabPhys, 8, 0x0080C0FF);
        WsRow2(20, "D0 ", g_WsDesc[0], "D1 ", g_WsDesc[1], 8, 0x0080C0FF);
        WsRow2(21, "D2 ", g_WsDesc[2], "D3 ", g_WsDesc[3], 8, 0x0080C0FF);
        WsRow2(22, "SG ", (ULONG)(g_WsSgAddr >> 32), "", (ULONG) g_WsSgAddr, 8, 0x0080C0FF);
        P = B; P = WsStr(P, "SG LARGO "); P = WsDec(P, g_WsSgLen);
        P = WsStr(P, " PIEZAS "); P = WsDec(P, g_WsSgN); *P = 0;
        WsLine(23, B, 0x0080C0FF);
    } else {
        WsLine(11, "NINGUNA TODAVIA", 0x00808080);
    }
}

// Redibujo cada segundo (Windows pinta el fondo encima)
static KTIMER g_WsTimer;
static KDPC g_WsDpc;
static VOID WsTimerDpc(PKDPC Dpc, PVOID Ctx, PVOID A1, PVOID A2)
{
    UNREFERENCED_PARAMETER(Dpc); UNREFERENCED_PARAMETER(Ctx);
    UNREFERENCED_PARAMETER(A1); UNREFERENCED_PARAMETER(A2);
    WsDraw();
    WsDrawLog();
    WsDrawText();
}

static VOID WsLogStart(PSDPORT_REQUEST Rq)
{
    WS_ENTRY *e = &g_WsLog[g_WsLogHead % WS_LOG];
    e->Req = Rq; e->Cmd = (UCHAR) Rq->Command.Index;
    e->Data = (Rq->Command.TransferType != SdTransferTypeNone) ? 1 : 0;
    e->State = 1; e->Err = 0;
    g_WsLogHead++;
    WsDrawLog();
}

static VOID WsLogEnd(PSDPORT_REQUEST Rq, ULONG Errors)
{
    ULONG i;
    for (i = 0; i < WS_LOG; i++) {
        WS_ENTRY *e = &g_WsLog[(g_WsLogHead + WS_LOG - 1 - i) % WS_LOG];
        if (e->Req == Rq && e->State == 1) {
            e->State = Errors ? 3 : 2; e->Err = (USHORT) Errors; e->Req = NULL;
            break;
        }
    }
    WsDrawLog();
}

static VOID WsBar(ULONG Row, LONG Count, ULONG Color)
{
    ULONG i, x, y, n = 0, x0, y0 = 300 + Row * 30;
    while (n < 31 && (Count >> n) != 0) n++;
    if (g_WsFb == NULL) return;
    for (i = 0; i < 16; i++) {
        x0 = 16 + i * 30;
        for (y = y0; y < y0 + 24; y++)
            for (x = x0; x < x0 + 24; x++)
                g_WsFb[y * WS_FB_W + x] = (i < n) ? Color : 0x00303030;
    }
}

static VOID WsDraw(VOID)
{
    if (g_WsDataBad == 0) return;   // v10: solo si hubo lecturas malas
    WsBar(0, g_WsIsr, 0x0000E000);
    WsBar(1, g_WsReq, 0x003080FF);
    WsBar(2, g_WsErr, 0x00FF2020);
    if (g_WsFb != NULL) {   // fila 4: los 16 bits del ultimo error (amarillo = 1)
        ULONG i, x, y, x0, y0 = 300 + 3 * 30;
        for (i = 0; i < 16; i++) {
            x0 = 16 + i * 30;
            for (y = y0; y < y0 + 24; y++)
                for (x = x0; x < x0 + 24; x++)
                    g_WsFb[y * WS_FB_W + x] = (g_WsLastErr & (1u << i)) ? 0x00FFE000 : 0x00303030;
        }
    }
}

#ifdef ALLOC_PRAGMA
    #pragma alloc_text(INIT, DriverEntry)
#endif

//-----------------------------------------------------------------------------
// SlotExtension routines.
//-----------------------------------------------------------------------------

NTSTATUS
DriverEntry(
    _In_ PVOID DriverObject,
    _In_ PVOID RegistryPath
    )

/*++

Routine Description:

    This routine is the entry point for the standard sdhsot miniport driver.

Arguments:

    DriverObject - DriverObject for the standard host controller.

    RegistryPath - Registry path for this standard host controller.

Return Value:

    NTSTATUS

--*/

{

    SDPORT_INITIALIZATION_DATA InitializationData;

    RtlZeroMemory(&InitializationData, sizeof(InitializationData));
    InitializationData.StructureSize = sizeof(InitializationData);

    //
    // Initialize the entry points/callbacks for the miniport interface.
    //

    InitializationData.GetSlotCount = SdhcGetSlotCount;
    InitializationData.GetSlotCapabilities = SdhcGetSlotCapabilities;
    InitializationData.Initialize = SdhcSlotInitialize;
    InitializationData.IssueBusOperation = SdhcSlotIssueBusOperation;
    InitializationData.GetCardDetectState = SdhcSlotGetCardDetectState;
    InitializationData.GetWriteProtectState = SdhcSlotGetWriteProtectState;
    InitializationData.Interrupt = SdhcSlotInterrupt;
    InitializationData.IssueRequest = SdhcSlotIssueRequest;
    InitializationData.GetResponse = SdhcSlotGetResponse;
    InitializationData.ToggleEvents = SdhcSlotToggleEvents;
    InitializationData.ClearEvents = SdhcSlotClearEvents;
    InitializationData.RequestDpc = SdhcRequestDpc;
    InitializationData.SaveContext = SdhcSaveContext;
    InitializationData.RestoreContext = SdhcRestoreContext;
    InitializationData.PowerControlCallback = SdhcPoFxPowerControlCallback;
    InitializationData.Cleanup = SdhcCleanup;

    //
    // Provide the number of slots and their size.
    //

    InitializationData.PrivateExtensionSize = sizeof(SDHC_EXTENSION);
    InitializationData.CrashdumpSupported = TRUE;

    //
    // Hook up the IRP dispatch routines.
    //
    
    return SdPortInitialize(DriverObject, RegistryPath, &InitializationData);
}

NTSTATUS
SdhcGetSlotCount(
    _In_ PSD_MINIPORT Miniport,
    _Out_ PUCHAR SlotCount
    )

/*++

Routine Description:

    Return the number of slots present on this controller.

Arguments:

    Argument - Functional device object for this controller.

Return value:

    STATUS_UNSUCCESSFUL - PCI config space was unable to be queried.

    STATUS_INVALID_PARAMETER - Invalid underlying bus type for the miniport.

    STATUS_SUCCESS - SlotCount returned properly.

--*/

{

    SDPORT_BUS_TYPE BusType;
    UCHAR Data;
    NTSTATUS Status;

    *SlotCount = 0;
    BusType = Miniport->ConfigurationInfo.BusType;
    switch (BusType) {
    case SdBusTypeAcpi:

        //
        // We don't currently have a mechanism to query the slot count for ACPI
        // enumerated host controllers. Default to one slot.
        //

        *SlotCount = 1;
        Status = STATUS_SUCCESS;
        break;

    case SdBusTypePci:
        Data = 0;
        Status = SdPortGetPciConfigSpace(Miniport, 
                                         SDHC_PCICFG_SLOT_INFORMATION,
                                         &Data,
                                         sizeof(Data));

        if (!NT_SUCCESS(Status)) {
            return Status;
        }

        *SlotCount = (Data >> 4) + 1;
        if ((*SlotCount) > 6) {

            NT_ASSERT((*SlotCount) <= 6);

            Status = STATUS_UNSUCCESSFUL;
        }

        SdhcInitializePciConfigSpace(Miniport);
        Status = STATUS_SUCCESS;
        break;

    default:

        NT_ASSERT((BusType == SdBusTypeAcpi) || (BusType == SdBusTypePci));

        *SlotCount = 1;
        Status = STATUS_INVALID_PARAMETER;
        break;
    }

    return Status;
}

VOID
SdhcGetSlotCapabilities(
    _In_ PVOID PrivateExtension,
    _Out_ PSDPORT_CAPABILITIES Capabilities
    )

/*++

Routine Description:

    Override for miniport to provide host register mapping information if the
    memory range provideed by the underlying bus isn't sufficient.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    Capabilities - Miniport provided capabilities.

Return value:

    STATUS_SUCCESS - Capabilities returned successfully.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    RtlCopyMemory(Capabilities, 
                  &SdhcExtension->Capabilities,
                  sizeof(SdhcExtension->Capabilities));
}

NTSTATUS
SdhcSlotInitialize(
    _In_ PVOID PrivateExtension,
    _In_ PHYSICAL_ADDRESS PhysicalBase,
    _In_ PVOID VirtualBase,
    _In_ ULONG Length,
    _In_ BOOLEAN CrashdumpMode
    )

/*++

Routine Description:

    Initialize the miniport for standard host controllers.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    PhysicalBase - Physical base address of the host controller register space.

    VirtualBase - Mapped register space.

    Length - Length of the host register set in bytes.

    CrashdumpMode - whether this miniport is being used for crashdump.

Return value:

    NTSTATUS

--*/

{

    PSDPORT_CAPABILITIES Capabilities;
    SDHC_CAPABILITIES_REGISTER CapabilitiesReg;
    SDHC_CAPABILITIES2_REGISTER Capabilities2Reg;
    ULONG CurrentLimits;
    ULONG CurrentLimitMax;
    ULONG CurrentLimitMask;
    ULONG CurrentLimitShift;
    UCHAR Index;
    PSDHC_EXTENSION SdhcExtension;
    USHORT SpecVersion;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;

    //
    // Initialize the SDHC_EXTENSION register space.
    //

    SdhcExtension->PhysicalBaseAddress = PhysicalBase;
    SdhcExtension->BaseAddress = VirtualBase;
    g_WsRegs = (volatile ULONG *) VirtualBase;   // WINSOC
    SdhcExtension->BaseAddressSpaceSize = Length;
    SdhcExtension->BaseAddressDebug = 
        (PSD_HOST_CONTROLLER_REGISTERS) VirtualBase;

    //
    // Check whether the driver is in crashdump mode.
    //

    SdhcExtension->CrashdumpMode = CrashdumpMode;
    SdhcExtension->Removable = TRUE;    // WINSOC: ranura MicroSD (esperas de 10 ms)
    if (g_WsFb == NULL && !CrashdumpMode) {
        PHYSICAL_ADDRESS Pa;
        Pa.QuadPart = WS_FB_PHYS;
        g_WsFb = NULL;   // SILENCIO
        WsDraw();
        if (g_WsFb != NULL) {
            LARGE_INTEGER Due;
            Due.QuadPart = -10000000LL;
            KeInitializeTimer(&g_WsTimer);
            KeInitializeDpc(&g_WsDpc, WsTimerDpc, NULL);
            KeSetTimerEx(&g_WsTimer, Due, 1000, &g_WsDpc);
        }
    }

    //
    // Initialize host capabilities.
    //

    Capabilities = (PSDPORT_CAPABILITIES) &SdhcExtension->Capabilities;
    CapabilitiesReg.AsUlong =
        SdhcReadRegisterUlong(SdhcExtension, SDHC_CAPABILITIES);

    Capabilities2Reg.AsUlong =
        SdhcReadRegisterUlong(SdhcExtension, SDHC_CAPABILITIES2);

    SpecVersion = SdhcReadRegisterUshort(SdhcExtension, SDHC_VERSION);
    Capabilities->SpecVersion = SpecVersion & 0xFF;
    Capabilities->MaximumOutstandingRequests = SDHC_MAX_OUTSTANDING_REQUESTS;
    Capabilities->MaximumBlockSize =
        (USHORT)(512 << CapabilitiesReg.MaxBlockLength);

    Capabilities->MaximumBlockCount = 0xFFFF;
    // WINSOC: el registro dice 0; reloj "2x" de 390 MHz -> 195 MHz efectivos
    Capabilities->BaseClockFrequencyKhz = WINSOC_BASE_CLOCK_KHZ;

    // WINSOC v6: ADMA2 de 64 bits con descriptores de 128 bits (16 bytes),
    // el mismo modo que funciona en el UEFI (WinsocSdDxe) y en Linux
    Capabilities->DmaDescriptorSize = 16;
    Capabilities->Supported.Address64Bit = 1;

    Capabilities->AlignmentRequirement = sizeof(ULONGLONG) - 1;

    //
    // For small transfers (SDIO) we want to use PIO for performance,
    // for both reads and writes <= 64 bytes.
    //

    // WINSOC: Linux nunca usa PIO en este controlador; todo por DMA
    Capabilities->PioTransferMaxThreshold = 0;
    Capabilities->Flags.UsePioForRead = FALSE;
    Capabilities->Flags.UsePioForWrite = FALSE;

    if (CapabilitiesReg.Adma2Support) {
        Capabilities->Supported.ScatterGatherDma = 1;
    }

    // WINSOC: sin direcciones de 64 bits, sin 8 bits, sin alta velocidad ni
    // UHS (el cambio a 1,8 V necesita el PMIC; queda para despues)

    Capabilities->Supported.HS200 = 0;
    Capabilities->Supported.HS400 = 0;

    if (Capabilities2Reg.DriverTypeA) {
        Capabilities->Supported.DriverTypeA = 1;
    }

    if (Capabilities2Reg.DriverTypeC) {
        Capabilities->Supported.DriverTypeC = 1;
    }

    if (Capabilities2Reg.DriverTypeD) {
        Capabilities->Supported.DriverTypeD = 1;
    }

    Capabilities->Supported.DriverTypeB = 1;

    if (Capabilities2Reg.UseTuningForSDR50) {
        Capabilities->Supported.TuningForSDR50 = 1;
    }

    if (Capabilities2Reg.RetuningTimerCount != 0) {
        Capabilities->TuningTimerCountInSeconds =
            (1 << (Capabilities2Reg.RetuningTimerCount - 1));
    }

    if (Capabilities2Reg.RetuningModes == 0) {
        Capabilities->Supported.SoftwareTuning = 1;
    }

    Capabilities->Supported.AutoCmd12 = 1;   // WINSOC: sin auto CMD23 (Linux tambien lo apaga)

    // WINSOC: la tarjeta ya tiene 3,0 V (PMIC, desde el UEFI).  Pedimos la
    // ventana 3,2-3,4 V, igual que el UEFI (todas las tarjetas la aceptan).
    Capabilities->Supported.Voltage33V = 1;

    //
    // Find the current limits suppported by the controller.
    //

    CurrentLimitMask = 0;
    CurrentLimitShift = 0;
    if (Capabilities->Supported.Voltage33V) {
        CurrentLimitMask = 0xFF;
        CurrentLimitShift = 0;

    } else if (Capabilities->Supported.Voltage30V) {
        CurrentLimitMask = 0xFF00;
        CurrentLimitShift = 8;

    } else if (Capabilities->Supported.Voltage18V) {
        CurrentLimitMask = 0xFF0000;
        CurrentLimitShift = 16;
    }

    CurrentLimits = SdhcReadRegisterUlong(SdhcExtension, SDHC_MAXIMUM_CURRENT);
    CurrentLimitMax = 
        ((CurrentLimits & CurrentLimitMask) >> CurrentLimitShift) * 4;

    if (CurrentLimitMax >= 800) {
        Capabilities->Supported.Limit800mA;
    }

    if (CurrentLimitMax >= 600) {
        Capabilities->Supported.Limit600mA;
    }

    if (CurrentLimitMax >= 400) {
        Capabilities->Supported.Limit400mA;
    }

    if (CurrentLimitMax >= 200) {
        Capabilities->Supported.Limit200mA;
    }

    //
    // Initialize our array of outstanding requests to keep track
    // of what operations are in flight.
    //

    for (Index = 0; 
         Index < Capabilities->MaximumOutstandingRequests;
         Index += 1) {

        RtlZeroMemory(&SdhcExtension->OutstandingRequests[Index], 
                      sizeof(PSDPORT_REQUEST));
    }

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSlotIssueBusOperation(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_BUS_OPERATION BusOperation
    )

/*++

Routine Description:

    Issue host bus operation specified by BusOperation.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    BusOperation - Bus operation to perform.

Return value:

    NTSTATUS - Return value of the bus operation performed.

--*/

{

    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    Status = STATUS_INVALID_PARAMETER;
    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    switch (BusOperation->Type) {
    case SdResetHost:
        Status = SdhcResetHost(SdhcExtension, 
                               BusOperation->Parameters.ResetType);

        break;

    case SdSetClock:
        Status = SdhcSetClock(SdhcExtension,
                              BusOperation->Parameters.FrequencyKhz);

        break;

    case SdSetVoltage:
        Status = SdhcSetVoltage(SdhcExtension,
                                BusOperation->Parameters.Voltage);

        break;

    case SdSetBusWidth:
        Status = SdhcSetBusWidth(SdhcExtension,
                                 BusOperation->Parameters.BusWidth);

        break;

    case SdSetBusSpeed:
        Status = SdhcSetSpeed(SdhcExtension, BusOperation->Parameters.BusSpeed);
        break;

    case SdSetSignalingVoltage:
        Status = 
            SdhcSetSignaling(
                SdhcExtension, 
                (BOOLEAN)(BusOperation->Parameters.SignalingVoltage == 
                          SdSignalingVoltage18));

        break;

    case SdSetDriveStrength:
        //Status = SdhcSetDriveStrength(SdhcExtension,
        //                            BusOperation->Parameters.DriveStrength);
        break;

    case SdSetDriverType:
        //Status = SdhcSetDriverType(SdhcExtension,
        //                         BusOperation->Parameters.DriverType);

        break;

    case SdSetPresetValue:
        Status = SdhcSetPresetValue(
                    SdhcExtension,
                    BusOperation->Parameters.PresetValueEnabled);

        break;

    case SdSetBlockGapInterrupt:
        Status = SdhcEnableBlockGapInterrupt(
                    SdhcExtension,
                    BusOperation->Parameters.BlockGapIntEnabled);

        break;

    case SdExecuteTuning:
        Status = SdhcExecuteTuning(SdhcExtension);
        break;

    default:
        Status = STATUS_INVALID_PARAMETER;
        break; 
    }

    return Status;
}

BOOLEAN
SdhcSlotGetCardDetectState(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Determine whether a card is inserted in the slot.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    TRUE - Card is inserted.

    FALSE - Slot is empty.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    return SdhcIsCardInserted(SdhcExtension);
}

BOOLEAN
SdhcSlotGetWriteProtectState(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Determine whether the slot write protection is engaged.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    TRUE - Slot is write protected.

    FALSE - Slot is writable.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    return SdhcIsWriteProtected(SdhcExtension);
}

BOOLEAN
SdhcSlotInterrupt(
    _In_ PVOID PrivateExtension,
    _Out_ PULONG Events,
    _Out_ PULONG Errors,
    _Out_ PBOOLEAN CardChange,
    _Out_ PBOOLEAN SdioInterrupt,
    _Out_ PBOOLEAN Tuning
    )

/*++

Routine Description:

    Level triggered DIRQL interrupt handler (ISR) for this controller.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    Whether the interrupt is handled.

--*/

{

    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    *Events = (ULONG) SdhcGetInterruptStatus(SdhcExtension);

    //
    // If there aren't any events to handle, then we don't need to
    // process anything.
    //

    if (*Events == 0) {
        return FALSE;
    }

    InterlockedIncrement(&g_WsIsr);   // WINSOC

    if (*Events & SDHC_IS_ERROR_INTERRUPT) {
        WsReadRegs(&g_WsSnap);            // WINSOC: foto de registros al fallar
        g_WsSnapCmd = (g_WsSnap.TmCmd >> 24) & 0x3F;
        g_WsSnapErr = g_WsSnap.Int >> 16;
        g_WsSnapOk = 1;
        *Errors = (ULONG) SdhcGetErrorStatus(SdhcExtension);
    }

    //
    // If a card has changed, notify the port driver.
    //

    if (*Events & SDHC_IS_CARD_DETECT) {
        *CardChange = TRUE;
    }

    //
    // If we have an external SDIO interrupt, notify the port driver.
    //
    
    if (*Events & SDHC_IS_CARD_INTERRUPT) {
        *SdioInterrupt = TRUE; 
    }

    //
    // If there's a tuning request, notify the port driver.
    //

    if (*Events & SDHC_IS_TUNING_INTERRUPT) {
        *Tuning = TRUE;
    }

    //
    // Acknowledge/clear interrupt status. Request completions will occur in
    // the port driver's slot completion DPC. We need to make the members of 
    // SDPORT_REQUEST that only the port driver uses opaque to the miniport.
    // See how Storport does this (if it does).
    //

    SdhcAcknowledgeInterrupts(SdhcExtension, (USHORT) *Events);
    *Events &= ~(SDHC_IS_CARD_DETECT |
                 SDHC_IS_CARD_INTERRUPT |
                 SDHC_IS_TUNING_INTERRUPT);

    return (*Events != 0) || (*CardChange) || (*SdioInterrupt) || (*Tuning);
}

NTSTATUS
SdhcSlotIssueRequest(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Issue hardware request specified by Request.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Request - Request operation to perform.

Return value:

    NTSTATUS - Return value of the request performed.

--*/

{

    ULONG Index;
    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    InterlockedIncrement(&g_WsReq);   // WINSOC
    WsDraw();
    WsLogStart(Request);

    //
    // Insert the request onto the outstanding requests list.
    //

    for (Index = 0;
         Index < SdhcExtension->Capabilities.MaximumOutstandingRequests;
         Index += 1) {

        if (SdhcExtension->OutstandingRequests[Index] == NULL) {
            SdhcExtension->OutstandingRequests[Index] = Request;
            break;
        }
    }

    //
    // Dispatch the request based off of the request type.
    //

    switch (Request->Type) {
    case SdRequestTypeCommandNoTransfer:
    case SdRequestTypeCommandWithTransfer:
        Status = SdhcSendCommand(SdhcExtension, Request);
        break;

    case SdRequestTypeStartTransfer:
        Status = SdhcStartTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

VOID
SdhcSlotGetResponse(
    _In_ PVOID PrivateExtension,
    _In_ PSDPORT_COMMAND Command,
    _Out_ PVOID ResponseBuffer
    )

/*++

Routine Description:

    Return the response data for a given command back to the port driver.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Command - Command for which we're getting the response.

    ResponseBuffer - Response data for the given command.

Return value:

    None.

--*/

{

    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    Status = SdhcGetResponse(SdhcExtension, Command, ResponseBuffer);
    NT_ASSERT(NT_SUCCESS(Status));
}

VOID
SdhcRequestDpc(
    _In_ PVOID PrivateExtension,
    _Inout_ PSDPORT_REQUEST Request,
    _In_ ULONG Events,
    _In_ ULONG Errors
    )

/*++

Routine Description:

    DPC for interrupts associated with the given request.

Arguments:

    PrivateExtension - This driver's device extension (SdhcExtension).

    Request - Request operation to perform.

Return value:

    NTSTATUS - Return value of the request performed.

--*/

{

    ULONG Index;
    PSDHC_EXTENSION SdhcExtension;
    NTSTATUS Status;

    //
    // Clear the request's required events if they have completed.
    //

    Request->RequiredEvents &= ~Events;

    //
    // Find the index of the request in the outstanding request list.
    //

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    for (Index = 0; Index < SDHC_MAX_OUTSTANDING_REQUESTS; Index += 1) {
        if (SdhcExtension->OutstandingRequests[Index] == Request) {
            break;
        }
    }

    //
    // If there are errors, we need to fail whatever outstanding request
    // was on the bus. Otherwise, the request succeeded.
    // 
    // TODO: There's a race condition here--it's possible for a request
    // to get a transfer complete interrupt and then later receive an
    // error interrupt for the same transfer. It might be mitigated by
    // handling request completion in a DPC for ISR.
    //

    if (Errors) {
        g_WsLastErr = Errors;
        InterlockedIncrement(&g_WsErr);   // WINSOC
        WsDraw();
        WsLogEnd(Request, Errors);
        if (Request->Command.TransferType != SdTransferTypeNone) InterlockedIncrement(&g_WsDataBad);
        Request->RequiredEvents = 0;
        SdhcExtension->OutstandingRequests[Index] = NULL;
        Status = SdhcConvertErrorToStatus((USHORT) Errors);
        SdPortCompleteRequest(Request, Status);

    } else if (Request->RequiredEvents == 0) {
        WsLogEnd(Request, 0);   // WINSOC
        if (Request->Command.TransferType != SdTransferTypeNone) InterlockedIncrement(&g_WsDataOk);
        if (Request->Status != STATUS_MORE_PROCESSING_REQUIRED) {
            Request->Status = STATUS_SUCCESS;
        }

        SdhcExtension->OutstandingRequests[Index] = NULL;
        SdPortCompleteRequest(Request, Request->Status);
    }
}

VOID
SdhcSlotToggleEvents(
    _In_ PVOID PrivateExtension,
    _In_ ULONG EventMask,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enable or disable the given event mask.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

    Events - The event mask to toggle.

    Enable - TRUE to enable, FALSE to disable.

Return value:

    None.

--*/

{

    USHORT InterruptMask;
    PSDHC_EXTENSION SdhcExtension;

    InterruptMask = SdhcConvertEventsToHwMask(EventMask);
    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    if (Enable) {
        SdhcEnableInterrupt(SdhcExtension, 
                            InterruptMask);

    } else {
        SdhcDisableInterrupt(SdhcExtension, 
                             InterruptMask);
    }
}

VOID
SdhcSlotClearEvents(
    _In_ PVOID PrivateExtension,
    _In_ ULONG EventMask
    )

{

    USHORT Interrupts;
    PSDHC_EXTENSION SdhcExtension;

    SdhcExtension = (PSDHC_EXTENSION) PrivateExtension;
    Interrupts = SdhcConvertEventsToHwMask(EventMask);
    SdhcAcknowledgeInterrupts(SdhcExtension, Interrupts);
}

VOID
SdhcSaveContext(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Save slot register context.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    None.

--*/

{
    UNREFERENCED_PARAMETER(PrivateExtension);
}

VOID
SdhcRestoreContext(
    _In_ PVOID PrivateExtension
    )

/*++

Routine Description:

    Restore slot register context from a previously saved context.

Arguments:

    SlotExtension - SlotExtension interface between sdhost and this miniport.

Return value:

    None.

--*/

{
    UNREFERENCED_PARAMETER(PrivateExtension);
}

NTSTATUS
SdhcPoFxPowerControlCallback(
    _In_ PSD_MINIPORT Miniport,
    _In_ LPCGUID PowerControlCode,
    _In_reads_bytes_opt_(InputBufferSize) PVOID InputBuffer,
    _In_ SIZE_T InputBufferSize,
    _Out_writes_bytes_opt_(OutputBufferSize) PVOID OutputBuffer,
    _In_ SIZE_T OutputBufferSize,
    _Out_opt_ PSIZE_T BytesReturned
    )

/*++

Routine Description:

    Handle any PoFxPowerControl callbacks.

Arguments:

    Miniport - Miniport interface for the controller.

    PowerControlCode - GUID defining a platform-specific PoFxPowerControl
                       method.

    InputBuffer - Buffer containing any input arguments.

    InputBufferSize - Size of InputBuffer in bytes.

    OutputBuffer - Buffer containing any output results.

    OutputBufferSize - Size of OutputBuffer in bytes.

    BytesReturned - Number of bytes returned.

Return value:

    NTSTATUS

--*/

{

    UNREFERENCED_PARAMETER(Miniport);
    UNREFERENCED_PARAMETER(PowerControlCode);
    UNREFERENCED_PARAMETER(InputBuffer);
    UNREFERENCED_PARAMETER(InputBufferSize);
    UNREFERENCED_PARAMETER(OutputBuffer);
    UNREFERENCED_PARAMETER(OutputBufferSize);
    UNREFERENCED_PARAMETER(BytesReturned);

    return STATUS_NOT_IMPLEMENTED;
}

VOID
SdhcCleanup(
    _In_ PSD_MINIPORT Miniport
    )

/*++

Routine Description:

    Cleanup any memory allocations done during the lifetime of the driver.

Arguments:

    Miniport - Miniport interface for the controller.

Return value:

    NTSTATUS

--*/

{
    // WINSOC: parar el redibujo antes de que Windows descargue el driver
    if (g_WsFb != NULL) {
        KeCancelTimer(&g_WsTimer);
        KeFlushQueuedDpcs();
    }

    UNREFERENCED_PARAMETER(Miniport);
}

//-----------------------------------------------------------------------------
// Host routine implementations.
//-----------------------------------------------------------------------------

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcResetHost(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ UCHAR ResetType
    )

/*++

Routine Description:

    Execute a soft reset to the socket specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    ResetType - Either full, CMD, or DAT reset.

Return value:

    STATUS_SUCCESS - Reset succeeded.

    STATUS_INVALID_PARAMETER - Invalid reset type chosen.

--*/

{

    UCHAR HostControl;
    UCHAR Reset;
    UCHAR Retries;
    UCHAR Mask;

    switch (ResetType) {
    case SdResetTypeAll:
        Mask = SDHC_RESET_ALL;
        break;

    case SdResetTypeCmd:
        Mask = SDHC_RESET_CMD;
        break;

    case SdResetTypeDat:
        Mask = SDHC_RESET_DAT;
        break;

    default:
        return STATUS_INVALID_PARAMETER;
    }

    //
    // Reset the host controller.
    //

    Retries = 100;
    SdhcWriteRegisterUchar(SdhcExtension, SDHC_RESET, Mask);
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        Reset = SdhcReadRegisterUchar(SdhcExtension, SDHC_RESET);

        if ((Reset & Mask) != 0) {
            SdPortWait(1000);
        }

    } while ((Reset & Mask) != 0);

    //
    // Set the max HW timeout for bus operations.
    //

    SdhcWriteRegisterUchar(SdhcExtension,
                           SDHC_TIMEOUT_CONTROL,
                           SDHC_TC_MAX_DATA_TIMEOUT);

    //
    // Clear detection interrupt after reset, we will pick up the
    // status from the present state register
    //

    // WINSOC: acceso de 32 bits (normal + error de una vez)
    SdhcWriteRegisterUlong(SdhcExtension,
                           SDHC_INTERRUPT_STATUS,
                           0xFFFFFFFF);

    //
    // Initialize DMA if the controller supports it.
    //

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~SDHC_HC_DMA_SELECT_MASK;
    if (SdhcExtension->Capabilities.Supported.ScatterGatherDma) {
        // WINSOC: Unisoc usa "ADMA2" (0x10) y el ancho lo da HOST_CTRL2 bit13
        HostControl |= SDHC_HC_DMA_SELECT_ADMA32;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);

    // WINSOC: registros propios de Unisoc (como sprd_reset_ios en Linux)
    if (Mask == SDHC_RESET_ALL) {
        USHORT Hc2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);
        Hc2 |= WINSOC_HC2_64BIT_ADDR;          // direcciones de 64 bits
        Hc2 &= ~WINSOC_HC2_ADMA2_LEN;          // longitud de 16 bits
        SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, Hc2);
        SdhcWriteRegisterUlong(SdhcExtension, WINSOC_REG_DEBOUNCE,
            SdhcReadRegisterUlong(SdhcExtension, WINSOC_REG_DEBOUNCE) | 3);
        SdhcWriteRegisterUlong(SdhcExtension, WINSOC_REG_DLL_DLY_OFS,
            SdhcReadRegisterUlong(SdhcExtension, WINSOC_REG_DLL_DLY_OFS) |
            WINSOC_DLL_INV_CMD | WINSOC_DLL_INV_POSRD);
        SdhcWriteRegisterUlong(SdhcExtension, WINSOC_REG_DLL_DLY, 0);
    }

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetClock(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG Frequency
    )

/*++

Routine Description:

    Set the clock to a given frequency.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Frequency - The target frequency.

Return value:

    STATUS_SUCCESS - The clock was successfuly set.

    STATUS_IO_TIMEOUT - The clock did not stabilize in time.

--*/

{

    ULONG ActualFrequency;
    USHORT ClockControl;
    ULONG Delay;
    USHORT Mask;
    UCHAR Retries;
    
    UNREFERENCED_PARAMETER(Frequency);

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~(SDHC_CC_CLOCK_ENABLE | SDHC_CC_INTERNAL_CLOCK_ENABLE);
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    ClockControl = SdhcCalcClockFrequency(SdhcExtension,
                                          Frequency,
                                          &ActualFrequency);

    ClockControl |= SDHC_CC_INTERNAL_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);

    //
    // Now the frequency is set, delay a few times to wait for it to become
    // stable.
    //

    Retries = 100;
    Mask = SDHC_CC_CLOCK_STABLE;
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        ClockControl = 
            SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
        
        if ((ClockControl & Mask) == 0) {
            SdPortWait(1000);
        }

    } while ((ClockControl & Mask) == 0);

    //
    // Clock is now stable, now enable it.
    //

    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);

    //
    // Some hardware need more time here to stabilize, but minimize latency
    // for fixed eMMC devices during runtime Dx transitions.
    //

    Delay = (SdhcExtension->Removable) ? (10 * 1000) : 50;
    SdPortWait(Delay);

    // WINSOC: retardos de la linea (sprd,legacy-dly) por encima de 400 kHz
    SdhcWriteRegisterUlong(SdhcExtension, WINSOC_REG_DLL_DLY,
                           (Frequency <= 400) ? 0 : WINSOC_LEGACY_DLY);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetVoltage(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ SDPORT_BUS_VOLTAGE Voltage
    )

/*++

Routine Description:

    Set the slot's voltage profile.

Arguments:

    SdhcExtension - Host controller specific driver context.

    VoltageProfile - Indicates which power voltage to use. If 0, turn off the
                     power

Return value:

    STATUS_SUCCESS - The bus voltage was successfully switched.

    STATUS_INVALID_PARAMETER - The voltage profile provided was invalid.

    STATUS_IO_TIMEOUT - The bus voltage did not stabilize in time.

--*/

{

    ULONG Delay;
    UCHAR Mask;
    UCHAR PowerControl;
    UCHAR PowerControlCheck;
    UCHAR Retries;

    //
    // Wait 10ms if the slot is removable; otherwise, only wait 50us.
    //

    Delay = (SdhcExtension->Removable) ? (10*  1000) : 50;
    SdPortWait(Delay);

    // WINSOC: este controlador no tiene registro de energia (0x29 "not used");
    // la tarjeta la alimenta el PMIC (LDO VDDSDCORE/VDDSDIO), que el UEFI ya
    // encendio a 3,0 V.  No hay nada que hacer aqui.
    UNREFERENCED_PARAMETER(Voltage);
    if (TRUE) {
        return STATUS_SUCCESS;
    }

    //
    // Use the highest voltage capable.
    //

    switch (Voltage) {
    case SdBusVoltage33:
        PowerControl = SDHC_PC_3_3V;
        break;

    case SdBusVoltage30:
        PowerControl = SDHC_PC_3_0V;
        break;

    case SdBusVoltage18:
        PowerControl = SDHC_PC_1_8V;
        break;

    case SdBusVoltageOff:
        PowerControl = 0;
        break;

    default:

        NT_ASSERTMSG("SDHC - Voltage profile invalid.", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    Retries = 100;
    Mask = SDHC_PC_VOLTAGE_MASK;
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        SdhcWriteRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL, PowerControl);
        PowerControlCheck = 
            SdhcReadRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL);
        
        if ((PowerControlCheck & Mask) != PowerControl) {
            SdPortWait(1000);
        }

    } while ((PowerControlCheck & Mask) != PowerControl);

    PowerControl |= SDHC_PC_BUS_POWER;
    SdhcWriteRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL, PowerControl);
    SdPortWait(Delay);

    Retries = 100;
    Mask = SDHC_PC_VOLTAGE_MASK | SDHC_PC_BUS_POWER;
    do {
        Retries -= 1;
        if (Retries == 0) {
            return STATUS_IO_TIMEOUT;
        }

        SdhcWriteRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL, PowerControl);
        PowerControlCheck = 
            SdhcReadRegisterUchar(SdhcExtension, SDHC_POWER_CONTROL);
        
        if ((PowerControlCheck & Mask) != PowerControl) {
            SdPortWait(1000);
        }

    } while ((PowerControlCheck & Mask) != PowerControl);

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetBusWidth(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ UCHAR Width
    )

/*++

Routine Description:

    Set bus width for host controller.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Width - The data bus width of the slot.

Return value:

    STATUS_SUCCESS - The bus width was properly changed.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~(SDHC_HC_DATA_WIDTH_4BIT | SDHC_HC_DATA_WIDTH_8BIT);
    switch (Width) {
    case 1:
        break;

    case 4:
        HostControl |= SDHC_HC_DATA_WIDTH_4BIT;
        break;
    case 8:
        HostControl |= SDHC_HC_DATA_WIDTH_8BIT;
        break;

    default:

        NT_ASSERTMSG("SDHC - Provided bus width is invalid", FALSE);

        break;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSetSpeed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ SDPORT_BUS_SPEED Speed
    )

/*++

Routine Description:

    Based on the capabilities of card and host, turns on the maximum performing
    speed mode for the host. Caller is expected to know the capabilities of the
    card before setting the speed mode.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Speed - Bus speed to set.

Return value:

    STATUS_SUCCESS - The selected speed mode was successfully set.

    STATUS_INVALID_PARAMETER - The speed mode selected is not valid.

--*/

{

    NTSTATUS Status;
    USHORT UhsMode;

    switch (Speed) {
    case SdBusSpeedNormal:
        Status = SdhcSetHighSpeed(SdhcExtension, FALSE);
        break;

    case SdBusSpeedHigh:
        Status = SdhcSetHighSpeed(SdhcExtension, TRUE);
        break;

    case SdBusSpeedSDR12:
    case SdBusSpeedSDR25:
    case SdBusSpeedSDR50:
    case SdBusSpeedDDR50:
    case SdBusSpeedSDR104:
    case SdBusSpeedHS200:
    case SdBusSpeedHS400:
        UhsMode = SdhcGetHwUhsMode(Speed);
        Status = SdhcSetUhsMode(SdhcExtension, UhsMode);
        break;

    default:

        NT_ASSERTMSG("SDHC - Invalid speed mode selected.", FALSE);

        Status = STATUS_INVALID_PARAMETER;
        break;
    }

    return Status;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetHighSpeed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Based on the capabilities of card and host, enables or disables high speed.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - TRUE to enable high speed, FALSE to disable.

Return value:

    STATUS_SUCCESS - High speed was successfully enabled.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    HostControl &= ~SDHC_HC_ENABLE_HIGH_SPEED;
    if (Enable) {
        HostControl |= SDHC_HC_ENABLE_HIGH_SPEED;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetUhsMode(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ USHORT Mode
    )

/*++

Routine Description:

    Based on the capabilities of card and host, turns on the maximum performing
    speed mode for the host. Caller is expected to know the capabilities of the
    card before setting the speed mode.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Mode - UHS mode to set.

Return value:

    STATUS_SUCCESS - Mode requested is set on the controller.

    STATUS_INVALID_PARAMETER - The mode selected is not a UHS mode.

--*/

{
    
    USHORT ClockControl;
    USHORT HostControl2;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    //
    // If we're already in the requested mode, return.
    //

    if ((HostControl2 & SDHC_HC2_UHS_MODES) == Mode) {
        return STATUS_SUCCESS;
    }

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10 * 1000);

    //
    // Set the UHS mode.
    //

    HostControl2 &= ~SDHC_HC2_UHS_MODES;
    HostControl2 |= Mode;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10 * 1000);
    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcSetSignaling(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Set signaling voltage (1.8V or 3.3V).

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - TRUE for 1.8V signaling, FALSE for default 3.3V.

Return value:

    STATUS_SUCCESS - Signaling voltage switch successful.

    STATUS_UNSUCCESSFUL - Signaling voltage switch unsuccessful.

--*/

{

    USHORT ClockControl;
    ULONG DatLines;
    USHORT HostControl2;
    USHORT Mask;

    //
    // Disable the bus clock.
    //

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl &= ~SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10000);

    //
    // DAT[3:0] must be all zeroes.
    //

    DatLines = 0;
    DatLines = 
        SDHC_PS_DAT_3_0 &
        SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);

    if (DatLines != 0) {
        return STATUS_UNSUCCESSFUL;
    }

    //
    // Set the signaling voltage.
    //

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);
    Mask = SDHC_HC2_1_8V_SIGNALING;
    if (Enable) {
        HostControl2 |= Mask;

    } else {
        HostControl2 &= ~Mask;
    }

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    SdPortWait(5000);
    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    //
    // Make sure the signaling voltage latched.
    //

    if (Enable) {
        if ((HostControl2 & Mask) == 0) {
            return STATUS_UNSUCCESSFUL;
        }
        
    } else {
        if ((HostControl2 & Mask) != 0) {
            return STATUS_UNSUCCESSFUL;
        }
    }

    //
    // Reenable the bus clock.
    //

    ClockControl = SdhcReadRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL);
    ClockControl |= SDHC_CC_CLOCK_ENABLE;
    SdhcWriteRegisterUshort(SdhcExtension, SDHC_CLOCK_CONTROL, ClockControl);
    SdPortWait(10000);

    //
    // DAT[3:0] must be all ones.
    //

    DatLines = 0;
    DatLines =
        SDHC_PS_DAT_3_0 &
        SdhcReadRegisterUlong(SdhcExtension, SDHC_PRESENT_STATE);

    if (DatLines != SDHC_PS_DAT_3_0) {
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
SdhcExecuteTuning(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Tune the bus sampling point due to variations in voltage,
    temperature, and time.

    Caller guarantees that the bus is in a UHS mode that
    requires tuning.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    STATUS_SUCCESS - Tuning successful.

--*/

{

    USHORT HostControl2;
    //UCHAR Retries;
    SDPORT_REQUEST TuningRequest;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    NT_ASSERT((HostControl2 & SDHC_HC2_EXECUTE_TUNING) == 0);

    //
    // Disable controller events
    //
    // Technically, all controller events should be disabled at tuning execute
    // time, but some controllers do not follow this requirement.
    //

    if ((HostControl2 & SDHC_HC2_EXECUTE_TUNING) == 0) {
        HostControl2 |= SDHC_HC2_EXECUTE_TUNING;
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_HOST_CONTROL2,
                                HostControl2);
    }

    RtlZeroMemory(&TuningRequest, sizeof(TuningRequest));
    TuningRequest.Command.TransferType = SdTransferTypeSingleBlock;
    TuningRequest.Command.TransferDirection = SdTransferDirectionRead;
    TuningRequest.Command.Class = SdCommandClassStandard;
    TuningRequest.Command.ResponseType = SdResponseTypeR1;
    if (SdhcExtension->SpeedMode == SdhcSpeedModeSDR104) {
        TuningRequest.Command.Index = 19;
        TuningRequest.Command.BlockSize = 64;

    } else {
        TuningRequest.Command.Index = 21;
        TuningRequest.Command.BlockSize = 128;
    }

    //
    // TODO: Implement rest of tuning logic as described in
    // SD Host Controller Specification. This is needed for
    // SDR104, HS200, and HS400 modes, and sometimes for SDR50.
    //

    //
    // Execute the data transfer.
    //

    //Status = SdhcBuildTransfer()

    return STATUS_SUCCESS;
}

VOID
SdhcSetLed(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Turn the controller activity LED on/off.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Indicate whether to enable or disable the LED.

Return value:

    None.

--*/

{

    UCHAR HostControl;

    HostControl = SdhcReadRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL);
    if (Enable) {
        HostControl |= SDHC_HC_LED_POWER;

    } else {
        HostControl &= ~SDHC_HC_LED_POWER;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_HOST_CONTROL, HostControl);
}

NTSTATUS
SdhcSetPresetValue(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enable or disable setting of preset values. Caller must
    ensure that the controller supports preset value.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Indicate whether to enable or disable preset values.

Return value:

    None.

--*/

{

    USHORT HostControl2;

    HostControl2 = SdhcReadRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2);

    NT_ASSERT((HostControl2 & SDHC_HC2_ENABLE_PRESET_VALUE) != 0);

    HostControl2 &= ~SDHC_HC2_ENABLE_PRESET_VALUE;
    if (Enable) {
        HostControl2 |= SDHC_HC2_ENABLE_PRESET_VALUE;
    }

    SdhcWriteRegisterUshort(SdhcExtension, SDHC_HOST_CONTROL2, HostControl2);
    return STATUS_SUCCESS;
}

NTSTATUS
SdhcEnableBlockGapInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Enable
    )

/*++

Routine Description:

    Enables block gap interrupts for SDIO cards in 4-bit mode.
    Caller has responsibility to make sure this is only called for
    appropriate devices.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Enable - Enable or disable block gap interrupts.

Return value:

    None.

--*/

{

    UCHAR Control;

    Control = SdhcReadRegisterUchar(SdhcExtension, SDHC_BLOCKGAP_CONTROL);
    if (Enable) {
        Control |= SDHC_BGC_INTERRUPT_ENABLE;

    } else {
        Control &= ~SDHC_BGC_INTERRUPT_ENABLE;
    }

    SdhcWriteRegisterUchar(SdhcExtension, SDHC_BLOCKGAP_CONTROL, Control);
    return STATUS_SUCCESS;
}

VOID
SdhcSetBlockGapControl(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ BOOLEAN Continue,
    _In_ BOOLEAN RequestStop
    )

/*++

Routine Description:

    Enable block gap interrupt requests.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Continue - Continue after the next block gap.

    RequestStop - Request the block gap interrupt request.

Return value:

    None.

--*/

{

    UCHAR BlockGapControl;

    BlockGapControl = SdhcReadRegisterUchar(SdhcExtension,
                                            SDHC_BLOCKGAP_CONTROL);

    BlockGapControl &= ~SDHC_BGC_CONTINUE;
    BlockGapControl &= ~SDHC_BGC_STOP_NEXT_GAP;  
    if (Continue) {
        BlockGapControl |= SDHC_BGC_CONTINUE;
    }

    if (RequestStop) {
        BlockGapControl |= SDHC_BGC_STOP_NEXT_GAP;
    }
}

VOID
SdhcEnableInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG NormalInterruptMask
    )

/*++

Routine Description:

    Set the host event mask to the new value specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    NormalInterruptMask - The new normal events to set.

Return value:

    None.

--*/

{

    USHORT InterruptEnable;

    // WINSOC: Unisoc solo acepta accesos de 32 bits a 0x30-0x3B (como Linux).
    // Nunca activamos "tarjeta insertada/retirada" ni "interrupcion de tarjeta".
    InterruptEnable =
        (USHORT) SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);

    InterruptEnable |= NormalInterruptMask;
    InterruptEnable &= ~WINSOC_IS_NEVER;
    if (TRUE) {
        ULONG V = WINSOC_ERR_MASK | InterruptEnable;
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE, V);
        if (!SdhcExtension->CrashdumpMode) {
            SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE, V);
        }
        return;
    }

    //
    // Enable the interrupt signals from controller to OS.
    //

    if (!SdhcExtension->CrashdumpMode) {
        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_INTERRUPT_SIGNAL_ENABLE,
                                InterruptEnable);

        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_ERROR_SIGNAL_ENABLE,
                                0xFFFF);
    }

    //
    // Enable the interrupt signals on the controller.
    //

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS_ENABLE,
                            InterruptEnable);

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_STATUS_ENABLE,
                            0xFFFF);
}

VOID
SdhcDisableInterrupt(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG NormalInterruptMask
    )

/*++

Routine Description:

    Set the host event mask to the new value specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    NormalInterruptMask - Normal Interrupts to disable.

Return value:

    None.

--*/

{

    USHORT InterruptDisable;

    InterruptDisable =
        (USHORT) SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE);

    InterruptDisable &= ~NormalInterruptMask;
    InterruptDisable &= ~WINSOC_IS_NEVER;
    if (TRUE) {   // WINSOC: 32 bits
        ULONG V = InterruptDisable ? (WINSOC_ERR_MASK | InterruptDisable) : 0;
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS_ENABLE, V);
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_SIGNAL_ENABLE, V);
        return;
    }

    //
    // Disable the interrupt signals on the controller.
    //
    
    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_STATUS_ENABLE,
                            InterruptDisable);

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_STATUS_ENABLE,
                            0);

    //
    // Disable the interrupt signals from controller to OS.
    //

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_INTERRUPT_SIGNAL_ENABLE,
                            InterruptDisable);

    SdhcWriteRegisterUshort(SdhcExtension,
                            SDHC_ERROR_SIGNAL_ENABLE,
                            0);
}

__forceinline
USHORT
SdhcGetInterruptStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    Get current pending events from the interrupt status. This function does
    not acknowledge the interrupt. The caller should acknowledge or disable
    the corresponding events.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The event mask.

--*/

{

    USHORT InterruptStatus;

    InterruptStatus = (USHORT)
        SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS);   // WINSOC: 32 bits

    //
    // 0xFFFF means HC is no longer accessible. This interrupt does not belong
    // to us.
    //

    if (InterruptStatus == 0xFFFF) {
        return 0;
    }

    return InterruptStatus;
}

__forceinline
USHORT
SdhcGetErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The error interrupt status.

--*/

{

    // WINSOC: los errores son la mitad alta del registro de 32 bits 0x30
    return (USHORT) (SdhcReadRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS) >> 16);
}

__forceinline
USHORT
SdhcGetAutoCmd12ErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current Auto CMD12 error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The Auto CMD12 error status.

--*/

{

    return SdhcReadRegisterUshort(SdhcExtension, SDHC_AUTO_CMD12_ERROR_STATUS);
}

USHORT
SdhcGetAdmaErrorStatus(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    This routine returns the current ADMA error status, if any.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    The ADMA error status.

--*/

{

    return SdhcReadRegisterUshort(SdhcExtension, SDHC_ADMA_ERROR_STATUS);
}

VOID
SdhcAcknowledgeInterrupts(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ USHORT Interrupts
    )

/*++

Routine Description:

    Acknowlege the interrupts specified.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Interrupts - event mask to acknowledge (single event only)

Return value:

    None.

--*/

{

    // WINSOC: un solo acceso de 32 bits (escribir 1 borra); 0x3C es de solo lectura
    if (TRUE) {
        ULONG V = (ULONG) Interrupts & 0x7FFF;
        if ((Interrupts & SDHC_IS_ERROR_INTERRUPT) != 0) {
            V |= 0xFFFF8000u;
        }
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, V);
        return;
    }

    if ((Interrupts & SDHC_IS_ERROR_INTERRUPT) != 0) {

        //
        // The Auto CMD12 error interrupt status bit of some Ricoh controllers
        // can't get cleared by writing to the error status register alone.
        // Write all-ones and all-zeroes to the Auto CMD12 error status register
        // first to work around this issue. This write should have no effect on
        // other types of controllers since the register should be read-only
        // according to the spec.
        //

        SdhcWriteRegisterUshort(SdhcExtension, 
                                SDHC_AUTO_CMD12_ERROR_STATUS,
                                0xFFFF);

        SdhcWriteRegisterUshort(SdhcExtension,
                                SDHC_AUTO_CMD12_ERROR_STATUS,
                                0x0);

        //
        // Clear the error interrupt by writing all-ones.
        //

        // WINSOC: limpiar errores con escritura de 32 bits
        SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, 0xFFFF0000u);
        Interrupts &= ~SDHC_IS_ERROR_INTERRUPT;
    }

    //
    // Clear other interrupts in the interrupt status register.
    //

    SdhcWriteRegisterUlong(SdhcExtension, SDHC_INTERRUPT_STATUS, (ULONG) Interrupts);
}

BOOLEAN
SdhcIsCardInserted(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    To detect whether there is a card in the socket.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    BOOLEAN value to indicate whether there is a card in the socket.

--*/

{

    // WINSOC: la deteccion de tarjeta va por un GPIO (EIC) que el controlador
    // no ve; el UEFI ya comprobo que hay tarjeta.
    UNREFERENCED_PARAMETER(SdhcExtension);
    return TRUE;
}

BOOLEAN
SdhcIsWriteProtected(
    _In_ PSDHC_EXTENSION SdhcExtension
    )

/*++

Routine Description:

    To detect whether the card is write protected.

Arguments:

    SdhcExtension - Host controller specific driver context.

Return value:

    BOOLEAN value to indicate whether the card is write protected.

--*/

{

    // WINSOC: version de prueba = SOLO LECTURA (Windows no puede escribir)
    UNREFERENCED_PARAMETER(SdhcExtension);
    return TRUE;
}

NTSTATUS
SdhcSendCommand(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    This routine takes the SD command package and writes it to the appropriate
    registers on the host controller. It also computes the proper flag
    settings.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - Supplies the descriptor for this SD command

Return value:

    STATUS_SUCCESS - Command successfully sent.

    STATUS_INVALID_PARAMETER - Invalid command response type specified.

--*/

{

    PSDPORT_COMMAND Command;
    USHORT CommandType;
    USHORT CommandReg;
    NTSTATUS Status;
    USHORT TransferMode;

    //
    // Initialize transfer parameters if this command is a data command.
    //

    Command = &Request->Command;
    if ((Command->TransferType != SdTransferTypeNone) &&
        (Command->TransferType != SdTransferTypeUndefined)) {

        Status = SdhcBuildTransfer(SdhcExtension, Request);
        if (!NT_SUCCESS(Status)) {
            return Status;
        }
    }

    //
    // Set the response parameters based off the given response type.
    //

    SdhcWriteRegisterUlong(SdhcExtension, SDHC_ARGUMENT, Command->Argument);

    CommandReg = Command->Index << 8;
    switch (Command->ResponseType) {
    case SdResponseTypeNone:
        break;

    case SdResponseTypeR1:
    case SdResponseTypeR5:
    case SdResponseTypeR6:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_NOBUSY | 
                      SDHC_CMD_CRC_CHECK_ENABLE | 
                      SDHC_CMD_INDEX_CHECK_ENABLE;
        break;

    case SdResponseTypeR1B:
    case SdResponseTypeR5B:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_WBUSY |
                      SDHC_CMD_CRC_CHECK_ENABLE | 
                      SDHC_CMD_INDEX_CHECK_ENABLE;
        break;

    case SdResponseTypeR2:
        CommandReg |= SDHC_CMD_RESPONSE_136BIT | 
                      SDHC_CMD_CRC_CHECK_ENABLE;
        break;

    case SdResponseTypeR3:
    case SdResponseTypeR4:
        CommandReg |= SDHC_CMD_RESPONSE_48BIT_NOBUSY;
        break;
    
    default:

        NT_ASSERTMSG("SDHC - Invalid response type", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    if (Request->Command.TransferType != SdTransferTypeNone) {
        TransferMode = 0;
        CommandReg |= SDHC_CMD_DATA_PRESENT;

    } else {
        TransferMode = 
            SdhcReadRegisterUshort(SdhcExtension, SDHC_TRANSFER_MODE);

        TransferMode &= ~SDHC_TM_DMA_ENABLE;
        TransferMode &= ~SDHC_TM_AUTO_CMD12_ENABLE;
        TransferMode &= ~SDHC_TM_AUTO_CMD23_ENABLE;
        // WINSOC: no se escribe aqui; va junto con la orden (32 bits)
        WinsocTransferMode = TransferMode;
    }

    switch (Command->Type) {
    case SdCommandTypeSuspend:
        CommandType = SDHC_CMD_TYPE_SUSPEND;
        break;

    case SdCommandTypeResume:
        CommandType = SDHC_CMD_TYPE_RESUME;
        break;

    case SdCommandTypeAbort:
        CommandType = SDHC_CMD_TYPE_ABORT;
        break;

    default:
        CommandType = 0;
        break;
    }

    //
    // Set the bitmask for the required events that will fire after
    // writing to the command register. Depending on the response
    // type or whether the command involves data transfer, we will need
    // to wait on a number of different events.
    //
    
    Request->RequiredEvents = SDHC_IS_CMD_COMPLETE;
    if ((Command->ResponseType == SdResponseTypeR1B) ||
        (Command->ResponseType == SdResponseTypeR5B)) {

        Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;
    }

    if (Request->Command.TransferMethod == SdTransferMethodSgDma) {
        Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;

    } else if (Request->Command.TransferMethod == SdTransferMethodPio) {
        if (Request->Command.TransferDirection == SdTransferDirectionRead) {
            Request->RequiredEvents |= SDHC_IS_BUFFER_READ_READY;

        } else {
            Request->RequiredEvents |= SDHC_IS_BUFFER_WRITE_READY;
        }
    }

    //
    // Issue the actual command.
    //

    CommandReg |= CommandType;
    // WINSOC: Unisoc necesita modo de transferencia + orden en UNA escritura
    // de 32 bits (como el UEFI); con dos de 16 bits la orden con datos muere
    g_WsWrote = ((ULONG) CommandReg << 16) | (ULONG) WinsocTransferMode;
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_TRANSFER_MODE, g_WsWrote);
    if (CommandReg & SDHC_CMD_DATA_PRESENT) {   // WINSOC: releer lo que quedo
        WsReadRegs(&g_WsRb);
        g_WsRbOk = 1;
    }

    //
    // We must wait until the request completes.
    //

    return STATUS_PENDING;
}

NTSTATUS
SdhcGetResponse(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_COMMAND Command,
    _Out_ PVOID ResponseBuffer
    )

/*++

Routine Description:

    This routine reads the response of the SD card which is sent over
    the command line, and stores it in the specified buffer

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - Supplies the descriptor for this SD command.

Return value:

    STATUS_SUCCESS - Response successfully returned.

    STATUS_INVALID_PARAMETER - Invalid response length.

--*/

{

    UCHAR Index;
    PUCHAR Response;
    UCHAR ResponseLength;

    ResponseLength = SdhcGetResponseLength(Command);
    if (ResponseLength > 16) {
        return STATUS_INVALID_PARAMETER;
    }

    Response = (PUCHAR) ResponseBuffer;
    for (Index = 0; Index < ResponseLength; Index += 1) {

#pragma prefast(suppress: 22103, "Response length is guaranteed to be <= ResponseLength.")

        Response[Index] = 
            SdhcReadRegisterUchar(SdhcExtension, SDHC_RESPONSE + Index);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcSetTransferMode(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    This routine sets up the host for a data transfer.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Command - Supplies the descriptor for this SD command.

Return value:

    STATUS_SUCCESS - Transfer mode successfully set.

    STATUS_INVALID_PARAMETER - Invalid command transfer parameters.

--*/

{

    USHORT BlockCount;
    USHORT BlockSize;
    USHORT TransferMode;

    NT_ASSERT(Request->Command.TransferMethod != SdTransferMethodUndefined);

    BlockCount = Request->Command.BlockCount;
    if (Request->Command.BlockSize > 2048) {

        NT_ASSERTMSG("SDHC - Invalid block size for command", FALSE);

        return STATUS_INVALID_PARAMETER;
    }

    if ((Request->Command.TransferDirection != SdTransferDirectionRead) &&
        (Request->Command.TransferDirection != SdTransferDirectionWrite)) {

        return STATUS_INVALID_PARAMETER;
    }

    TransferMode = 0;
    TransferMode &= ~(SDHC_TM_AUTO_CMD12_ENABLE |
                      SDHC_TM_AUTO_CMD23_ENABLE |
                      SDHC_TM_DMA_ENABLE |
                      SDHC_TM_BLKCNT_ENABLE |
                      SDHC_TM_MULTIBLOCK);

    // if (Command->TransferType = TransferTypeMultiBlockNoStop) {

    //}

    if (BlockCount > 1) {
        TransferMode |= SDHC_TM_MULTIBLOCK;
        TransferMode |= SDHC_TM_BLKCNT_ENABLE;
        TransferMode |= SDHC_TM_AUTO_CMD12_ENABLE;
    }

    if (Request->Command.TransferMethod == SdTransferMethodSgDma) {
        TransferMode |= SDHC_TM_DMA_ENABLE;

    } else {

        NT_ASSERT(Request->Command.TransferMethod == SdTransferMethodPio);

    }

    BlockSize = Request->Command.BlockSize;
    TransferMode &= ~SDHC_TM_TRANSFER_READ;
    if (Request->Command.TransferDirection == SdTransferDirectionRead) {
        TransferMode |= SDHC_TM_TRANSFER_READ;
    }

    // WINSOC: como el UEFI: contador de bloques siempre activo, contador de
    // 32 bits en 0x00, tamano con limite 0x7000, modo guardado para la orden
    TransferMode |= SDHC_TM_BLKCNT_ENABLE;
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_SYSADDR, BlockCount);
    // WINSOC v9: el panel mostro BLK=00000000: Unisoc pierde las escrituras
    // de 16 bits en 0x04/0x06. Tamano y contador en UNA escritura de 32 bits.
    SdhcWriteRegisterUlong(SdhcExtension, SDHC_BLOCK_SIZE,
        ((ULONG) BlockCount << 16) | (ULONG) (BlockSize | 0x7000));
    WinsocTransferMode = TransferMode;
    return STATUS_SUCCESS;
}

VOID
SdhcReadDataPort(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _Out_writes_all_(Length) PUCHAR Buffer,
    _In_ SIZE_T Length
    )

/*++

Routine Description:

    The data port must be accessed maintaining DWORD alignment. So for example:

        IN DWORD 130
        IN DWORD 130

    is the same as

        IN USHORT 130
        IN USHORT 132
        IN UCHAR  130
        IN UCHAR  131
        IN UCHAR  132
        IN UCHAR  133

Arguments:

    SdhcExtension - Host controller specific driver context.

    Buffer - Data buffer to read.

    Length - Length of the data buffer in bytes.

Return value:

    None.

--*/

{

    PUCHAR Port;

    Port = (PUCHAR) SdhcExtension->BaseAddress + SDHC_DATA_PORT;
    while (Length >= sizeof(ULONG)) {
        SdhcReadRegisterBufferUlong(SdhcExtension,
                                    SDHC_DATA_PORT,
                                    (PULONG) Buffer,
                                    1);

        Buffer += sizeof(ULONG);
        Length -= sizeof(ULONG);
    }

    if (Length >= sizeof(USHORT)) {
        SdhcReadRegisterBufferUshort(SdhcExtension,
                                     SDHC_DATA_PORT,
                                     (PUSHORT) Buffer,
                                     1);

        Buffer += sizeof(USHORT);
        Length -= sizeof(USHORT);
    }

    if (Length >= sizeof(UCHAR)) {
        SdhcReadRegisterBufferUchar(SdhcExtension, 
                                    SDHC_DATA_PORT + sizeof(USHORT),
                                    Buffer,
                                    1);
    }
}

VOID
SdhcWriteDataPort(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_reads_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    )

/*++

Routine Description:

    The data port must be accessed maintaining DWORD alignment. So for example:

        IN DWORD 130
        IN DWORD 130

    is the same as

        IN USHORT 130
        IN USHORT 132
        IN UCHAR  130
        IN UCHAR  131
        IN UCHAR  132
        IN UCHAR  133

Arguments:

    SdhcExtension - Host controller specific driver context.

    Buffer - Data buffer to write.

    Length - Length of the data buffer in bytes.

Return value:

    None.

--*/

{

    while (Length >= sizeof(ULONG)) {
        SdhcWriteRegisterBufferUlong(SdhcExtension,
                                     SDHC_DATA_PORT,
                                     (PULONG) Buffer,
                                     1);

        Buffer += sizeof(ULONG);
        Length -= sizeof(ULONG);
    }

    if (Length >= sizeof(USHORT)) {
        SdhcWriteRegisterBufferUshort(SdhcExtension,
                                      SDHC_DATA_PORT,
                                      (PUSHORT) Buffer,
                                      1);

        Buffer += sizeof(USHORT);
        Length -= sizeof(USHORT);
    }

    if (Length >= sizeof(UCHAR)) {
        SdhcWriteRegisterBufferUchar(SdhcExtension,
                                     SDHC_DATA_PORT + sizeof(USHORT),
                                     Buffer,
                                     1);
    }

    NT_ASSERT((SdhcReadRegisterUshort(SdhcExtension, SDHC_ERROR_STATUS) & 
              SDHC_ES_BAD_DATA_SPACE_ACCESS) == 0);
}

NTSTATUS
SdhcBuildTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Command - The command for which we're building the transfer request.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;

    NT_ASSERT(Request->Command.TransferType != SdTransferTypeNone);

    NT_ASSERT(Request->Command.TransferMethod != SdTransferMethodUndefined);

    switch (Request->Command.TransferMethod) {
    case SdTransferMethodPio:
        Status = SdhcBuildPioTransfer(SdhcExtension, Request);
        break;

    case SdTransferMethodSgDma:
        Status = SdhcBuildAdmaTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

NTSTATUS
SdhcStartTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer request.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;

    NT_ASSERT(Request->Command.TransferType != SdTransferTypeNone);

    switch (Request->Command.TransferMethod) {
    case SdTransferMethodPio:
        Status = SdhcStartPioTransfer(SdhcExtension, Request);
        break;

    case SdTransferMethodSgDma:
        Status = SdhcStartAdmaTransfer(SdhcExtension, Request);
        break;

    default:
        Status = STATUS_NOT_SUPPORTED;
        break;
    }

    return Status;
}

NTSTATUS
SdhcBuildPioTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the PIO transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    return SdhcSetTransferMode(SdhcExtension, Request);
}


NTSTATUS
SdhcBuildAdmaTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Prepare the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    NTSTATUS Status;
    ULONG TransferLength;

    Status = SdhcSetTransferMode(SdhcExtension, Request);
    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    NT_ASSERT(Request->Command.ScatterGatherList != NULL);

    //
    // Create the ADMA2 descriptor table in the host's DMA buffer.
    //

    Status = 
        SdhcCreateAdmaDescriptorTable(
            Request, 
            (BOOLEAN) SdhcExtension->Capabilities.Supported.Address64Bit,
            &TransferLength);

    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    // WINSOC: guardar la tabla y la primera pieza para el panel
    g_WsTabPhys = (ULONGLONG) Request->Command.DmaPhysicalAddress.QuadPart;
    RtlCopyMemory(g_WsDesc, Request->Command.DmaVirtualAddress, sizeof(g_WsDesc));
    g_WsSgAddr = (ULONGLONG) Request->Command.ScatterGatherList->Elements[0].Address.QuadPart;
    g_WsSgLen = Request->Command.ScatterGatherList->Elements[0].Length;
    g_WsSgN = Request->Command.ScatterGatherList->NumberOfElements;

    SdhcWriteRegisterUlong(SdhcExtension, 
                           SDHC_ADMA_SYSADDR_LOW, 
                           Request->Command.DmaPhysicalAddress.LowPart);

    if (SdhcExtension->Capabilities.Supported.Address64Bit) {
        SdhcWriteRegisterUlong(SdhcExtension,
                               SDHC_ADMA_SYSADDR_HIGH,
                               Request->Command.DmaPhysicalAddress.HighPart);
    } else {

        NT_ASSERT(Request->Command.DmaPhysicalAddress.HighPart == 0);

    }

    return STATUS_SUCCESS;
}

NTSTATUS
SdhcStartPioTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the PIO transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    NT_ASSERT((Request->Command.TransferDirection == SdTransferDirectionRead) ||
              (Request->Command.TransferDirection == SdTransferDirectionWrite));

    if (Request->Command.TransferDirection == SdTransferDirectionRead) {
        SdhcReadDataPort(SdhcExtension,
                         Request->Command.DataBuffer,
                         Request->Command.BlockSize);

    } else {
        SdhcWriteDataPort(SdhcExtension,
                          Request->Command.DataBuffer,
                          Request->Command.BlockSize);
    }

    Request->Command.BlockCount -= 1;
    if (Request->Command.BlockCount >= 1) {
        Request->Command.DataBuffer += Request->Command.BlockSize;
        if (Request->Command.TransferDirection == SdTransferDirectionRead) {
            Request->RequiredEvents |= SDHC_IS_BUFFER_READ_READY;

        } else {
            Request->RequiredEvents |= SDHC_IS_BUFFER_WRITE_READY;
        }

        Request->Status = STATUS_MORE_PROCESSING_REQUIRED;

    } else {

        NT_ASSERT(Request->Command.BlockCount == 0);

        Request->RequiredEvents |= SDHC_IS_TRANSFER_COMPLETE;
        Request->Status = STATUS_SUCCESS;
    }

    return STATUS_PENDING;
}

NTSTATUS
SdhcStartAdmaTransfer(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ PSDPORT_REQUEST Request
    )

/*++

Routine Description:

    Execute the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    Request - The command for which we're building the transfer.

Return value:

    NTSTATUS

--*/

{

    UNREFERENCED_PARAMETER(SdhcExtension);

    Request->Status = STATUS_SUCCESS;
    SdPortCompleteRequest(Request, Request->Status);
    return STATUS_SUCCESS;
}

USHORT
SdhcCalcClockFrequency(
    _In_ PSDHC_EXTENSION SdhcExtension,
    _In_ ULONG TargetFrequency,
    _Out_opt_ PULONG ActualFrequency
    )

/*++

Routine Description:

    Execute the ADMA2 transfer request.

Arguments:

    SdhcExtension - Host controller specific driver context.

    TargetFrequency - The frequency in kHz to which we want to set the bus.

    ActualFrequency - The actual frequency to which the bus is set.

Return value:

    ClockControl - The value of the Clock Control register to be written.

--*/

{

    ULONG BaseFrequency;
    USHORT ClockControl;
    ULONG Divisor;
    USHORT SpecVersion;

    *ActualFrequency = 0;
    BaseFrequency = SdhcExtension->Capabilities.BaseClockFrequencyKhz;
    Divisor = MAX(BaseFrequency / TargetFrequency, 1);

    NT_ASSERT(Divisor > 0);

    SpecVersion = SdhcReadRegisterUshort(SdhcExtension, SDHC_VERSION) & 0xFF;
    if (FALSE) {   // WINSOC: version 4.x; siempre divisor de 10 bits (como Linux)

        //
        // Calculate the fastest available clock frequency which is <= 
        // tthe requested frequency.
        //

        Divisor = 1;
        while (((BaseFrequency / Divisor) > TargetFrequency) &&
               (Divisor < SDHC_MAX_CLOCK_DIVISOR)) {

            Divisor <<= 1;
        }

        *ActualFrequency = BaseFrequency / Divisor;
        Divisor >>= 1;
        ClockControl = ((USHORT) Divisor << 8);

    } else {

        //
        // Host controller version 3.0 supports the 10-bit divided clock mode.
        //

        Divisor = BaseFrequency / TargetFrequency;
        Divisor >>= 1;
        if ((TargetFrequency < BaseFrequency) &&
            (TargetFrequency * 2 * Divisor != BaseFrequency)) {

            Divisor += 1;
        }

        if (Divisor > SDHC_MAX_CLOCK_DIVISOR_SPEC_3 / 2) {
            Divisor = SDHC_MAX_CLOCK_DIVISOR_SPEC_3 / 2;
        }

        if (Divisor == 0) {
            *ActualFrequency = BaseFrequency;

        } else {
            *ActualFrequency = BaseFrequency / Divisor;
            *ActualFrequency >>= 1;
        }

        ClockControl = ((USHORT) Divisor & 0xFF) << 8;
        Divisor >>= 8;
        ClockControl |= ((USHORT) Divisor & 0x03) << 6;
    }

    NT_ASSERT((BaseFrequency <= TargetFrequency) ? (Divisor == 0) : TRUE);

    return ClockControl;
}

NTSTATUS
SdhcCreateAdmaDescriptorTable(
    _In_ PSDPORT_REQUEST Request,
    _In_ BOOLEAN Use64BitDescriptor,
    _Out_ PULONG TotalTransferLength
    )

/*++

Routine Description:

    This routine creates a ADMA descriptor table based on scattor gatther list
    given by Sglist.

Arguments:

    Socket - Supplies the pointer to the socket

    Request - Data transfer request for which to build the descriptor table.

    TotalTransferLength - Supplies the pointer to return the total transfer 
                          length of the descriptor table

Return value:

    Whether the table was successfully created.

--*/

{

    PUCHAR Buffer;
    PSDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY Descriptor;
    ULONG NumberOfElements;
    PHYSICAL_ADDRESS NextAddress;
    ULONG NextLength;
    ULONG RemainingLength;
    PSCATTER_GATHER_ELEMENT SglistElement;
    
    Buffer = Request->Command.DmaVirtualAddress;
    Descriptor = NULL;
    NumberOfElements = Request->Command.ScatterGatherList->NumberOfElements;
    SglistElement = &Request->Command.ScatterGatherList->Elements[0];
    *TotalTransferLength = 0;

    NT_ASSERT(NumberOfElements > 0);

    //
    // Iterate through each element in the SG list and convert it into the
    // descriptor table required by the controller.
    //

    while (NumberOfElements > 0) {
        RemainingLength = SglistElement->Length;
        NextAddress.QuadPart = SglistElement->Address.QuadPart;

        NT_ASSERT(RemainingLength > 0);

        while (RemainingLength > 0) {
            Descriptor = (PSDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY) Buffer;
            Buffer += sizeof(SDHC_ADMA2_DESCRIPTOR_TABLE_ENTRY);

            NT_ASSERT((ULONG_PTR) Buffer <
                      (ULONG_PTR) Request->Command.DmaVirtualAddress + 
                                  Request->Command.Length);

            NextLength = MIN(SDHC_ADMA2_MAX_LENGTH_PER_ENTRY, RemainingLength);
            RemainingLength -= NextLength;

            //
            // Set the entry attributes and length.
            //

            Descriptor->AsUlong = 0;
            Descriptor->Action = SDHC_ADMA2_ACTION_TRAN;
            Descriptor->Attribute = SDHC_ADMA2_ATTRIBUTE_VALID;
            Descriptor->Length = NextLength;
            *TotalTransferLength += NextLength;

            //
            // Set the address field.
            //

            if (Use64BitDescriptor) {
                // WINSOC: descriptor de 128 bits: atributos, direccion de
                // 64 bits y 32 bits reservados en cero
                *((PULONG) Buffer) = NextAddress.LowPart;
                *((PULONG) (Buffer + 4)) = (ULONG) NextAddress.HighPart;
                *((PULONG) (Buffer + 8)) = 0;
                Buffer += 12;

            } else {

                //
                // The HighPart should not be a non-zero value, since in the
                // DMA adapter object, we declared that this device only
                // supports 32-bit addressing.
                //

                NT_ASSERT(NextAddress.HighPart == 0);

                *((PULONG) Buffer) = NextAddress.LowPart;
                Buffer += sizeof(ULONG);
            }

            NextAddress.QuadPart += NextLength;
        }

        SglistElement += 1;
        NumberOfElements -= 1;

        //
        // Set the END bit if we're at the last element.
        //

        if (NumberOfElements == 0) {
            Descriptor->Attribute |= SDHC_ADMA2_ATTRIBUTE_END;
        }
    }

    return STATUS_SUCCESS;
}

VOID
SdhcInitializePciConfigSpace(
    _In_ PSD_MINIPORT Miniport
    )

/*++

Routine Description:

    This routine updates the PCI configuration space.

Arguments:

    Argument - Pointer to the functional device object extension for the SD host controller

Return value:

    None.

--*/

{








    if (Miniport->ConfigurationInfo.BusType != SdBusTypePci) {
        return;
    }

    //
    // Some PCI based controllers require access to PCI configuration
    // space to enable certain features. In order to do this, sdport
    // provides two APIs, SdPortGetPciConfigSpace and 
    // SdPortSetPciConfigSpace to access various PCI configuration 
    // registers. For example, to access offset 0xA0 and unset bit
    // 31 (hypothetically to turn on or off a feature):
    //  
    // ULONG PciConfig;
    //
    // PciConfig = 0;
    // SdPortGetPciConfigSpace(Miniport,
    //                         0xA0,
    //                         (PUCHAR)&PciConfig,
    //                         sizeof(PciConfig));
    //
    // PciConfig &= ~(1 << 31);
    // SdPortSetPciConfigSpace(Miniport,
    //                         0xA0,
    //                         (PUCHAR)&PciConfig,
    //                         sizeof(PciConfig));
    //
    























































































































}
