/*++
  WINSOC - "WinsocEmmc": la memoria interna (eMMC) del Galaxy Tab A8 en Windows.

  Miniport virtual de Storport.  NO muestra el eMMC entero: busca en la tabla
  GPT la particion "userdata" (la de WINSOC) y le presenta a Windows UN disco
  que es solamente esa particion (una "ventana").  Windows nunca puede ver ni
  tocar Android, el bootloader, efs, etc.: toda direccion se comprueba contra
  la ventana antes de mandar la orden a la eMMC.

  Version 4: LECTURA Y ESCRITURA, pero solo dentro de la ventana: cada
  escritura se comprueba contra los limites de "userdata" dos veces.

  Igual que el UEFI (WinsocEmmcDxe): el bootloader de Samsung ya dejo la eMMC
  encendida, con reloj y seleccionada; no reiniciamos nada.  Lecturas con
  CMD23 + CMD18 (o CMD17) y DMA ADMA2 de 128 bits, esperando por sondeo
  (sin interrupciones) en un hilo propio.

  Panel en pantalla (abajo a la izquierda) con el estado y la velocidad.
--*/

#include <ntddk.h>
#include <storport.h>

typedef KEVENT WS_KEVENT;

// ---------------------------------------------------------------------------
// Controlador de la eMMC (Unisoc sdhc-r11p1)
// ---------------------------------------------------------------------------
#define EMMC_BASE        0x71400000ULL
#define R_BLK_CNT32      0x00
#define R_BLK_SIZE       0x04
#define R_ARG            0x08
#define R_TR_CMD         0x0C
#define R_RESP0          0x10
#define R_PRES           0x24
#define R_HOST_CTRL      0x28
#define R_CLK_CTRL       0x2C
#define R_RST            0x2F
#define R_INT_STS        0x30
#define R_INT_STS_EN     0x34
#define R_INT_SIG_EN     0x38
#define R_HOST_CTRL2     0x3E
#define R_ADMA_LO        0x58
#define R_ADMA_HI        0x5C

#define INT_CMD_END      0x0001
#define INT_TRAN_END     0x0002
#define INT_ERR_MASK     0xFFFF8000u
#define RSP_R1           0x001A

#define BLOCK            512
#define MAX_BLOCKS       1024           // 512 KB por orden (como Linux)
#define CHUNK            0x8000         // 32 KB por descriptor ADMA
#define NDESC            (MAX_BLOCKS * BLOCK / CHUNK)

typedef struct { ULONG LenCmd, AddrLo, AddrHi, Reserved; } ADMA2_128_DESC;

static volatile UCHAR *g_Regs;
static ADMA2_128_DESC *g_Desc;          // sin cache
static PUCHAR g_Bounce;                 // sin cache, 512 KB
static ULONGLONG g_DescPhys, g_BouncePhys;

// La ventana (particion "userdata")
static ULONGLONG g_WinStart, g_WinBlocks;
static ULONG g_WinIndex;
static BOOLEAN g_Ready;

// Estado para el panel
static volatile LONG g_ReadsOk, g_ReadsBad, g_Writes, g_Outside;
static volatile LONG g_WritesOk, g_WritesBad, g_Flushes;
static ULONGLONG g_BytesW;
static BOOLEAN g_CacheOn, g_Removable;
static ULONGLONG g_Bytes, g_Ticks;
static ULONG g_LastErrInt, g_LastErrCmd, g_LastErrArg;
static ULONG g_Stage;                   // hasta donde llego el arranque
static ULONGLONG g_EmmcBlocks;
static ULONG g_GptEntries;
static ULONGLONG g_FirstUse, g_LastUse, g_PFirst, g_PLast;
static ULONG g_Found, g_Rule;

static ULONG  RD32(ULONG r) { return *(volatile ULONG *)(g_Regs + r); }
static USHORT RD16(ULONG r) { return *(volatile USHORT *)(g_Regs + r); }
static UCHAR  RD8 (ULONG r) { return *(volatile UCHAR *)(g_Regs + r); }
static VOID WR32(ULONG r, ULONG v)  { *(volatile ULONG *)(g_Regs + r) = v; }
static VOID WR16(ULONG r, USHORT v) { *(volatile USHORT *)(g_Regs + r) = v; }
static VOID WR8 (ULONG r, UCHAR v)  { *(volatile UCHAR *)(g_Regs + r) = v; }

// ---------------------------------------------------------------------------
// Panel de texto en la pantalla (marco de video del UEFI)
// ---------------------------------------------------------------------------
#define WS_FB_PHYS   0x9E000000ULL
#define WS_FB_W      1200
#define WS_FB_SIZE   (1200 * 1920 * 4)
static volatile ULONG *g_WsFb;
#include "font.h"
#define WS_TX0  16
#define WS_TY0  1056
#define WS_TW   50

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
    ULONG i;
    BOOLEAN End = FALSE;
    if (g_WsFb == NULL) return;
    for (i = 0; i < WS_TW; i++) {
        if (!End && T[i] == 0) End = TRUE;
        WsChar(WS_TX0 + i * 16, WS_TY0 + Row * 30, End ? ' ' : T[i], Fg);
    }
}
static char *WsHex(char *P, ULONG V, ULONG D)
{
    LONG i;
    for (i = (LONG) D - 1; i >= 0; i--) *P++ = "0123456789ABCDEF"[(V >> (i * 4)) & 0xF];
    return P;
}
static char *WsStr(char *P, const char *S) { while (*S) *P++ = *S++; return P; }
static char *WsDec(char *P, ULONGLONG V)
{
    char T[24]; int n = 0;
    do { T[n++] = (char) ('0' + V % 10); V /= 10; } while (V && n < 20);
    while (n) *P++ = T[--n];
    return P;
}
static VOID WsDrawPanel(VOID)
{
    char B[64], *P;
    ULONG Col = g_Ready ? 0x0000E000 : 0x00FF4040;
    if (g_WsFb == NULL) return;

    P = B; P = WsStr(P, "EMMC V4 LEE+ESCRIBE  ETAPA "); P = WsDec(P, g_Stage);
    P = WsStr(P, g_Ready ? " LISTA" : " NO LISTA"); *P = 0;
    WsLine(0, B, Col);

    P = B; P = WsStr(P, "EMMC "); P = WsDec(P, (g_EmmcBlocks * BLOCK) >> 20);
    P = WsStr(P, " MB  GPT "); P = WsDec(P, g_GptEntries);
    P = WsStr(P, g_Removable ? "  REMOVIBLE" : "  FIJO");
    P = WsStr(P, g_CacheOn ? "  CACHE SI " : "  CACHE NO "); P = WsDec(P, (ULONG) g_Flushes); *P = 0;
    WsLine(1, B, 0x00FFFFFF);

    P = B; P = WsStr(P, "VENTANA USERDATA #"); P = WsDec(P, g_WinIndex);
    P = WsStr(P, "  "); P = WsDec(P, (g_WinBlocks * BLOCK) >> 20); P = WsStr(P, " MB"); *P = 0;
    WsLine(2, B, 0x00FFFFFF);

    if (g_Ready) {
        P = B; P = WsStr(P, "SECTORES "); P = WsHex(P, (ULONG) g_WinStart, 8);
        P = WsStr(P, " A "); P = WsHex(P, (ULONG) (g_WinStart + g_WinBlocks - 1), 8); *P = 0;
        WsLine(3, B, 0x00FFFFFF);
    } else {
        P = B; P = WsStr(P, "REGLA "); P = WsDec(P, g_Rule); P = WsStr(P, " P "); P = WsHex(P, (ULONG) g_PFirst, 8);
        *P++ = '-'; P = WsHex(P, (ULONG) g_PLast, 8); P = WsStr(P, " U "); P = WsHex(P, (ULONG) g_FirstUse, 8);
        *P++ = '-'; P = WsHex(P, (ULONG) g_LastUse, 8); *P = 0;
        WsLine(3, B, 0x00FF4040);
    }

    P = B; P = WsStr(P, "LECT OK "); P = WsDec(P, (ULONG) g_ReadsOk);
    P = WsStr(P, " MAL "); P = WsDec(P, (ULONG) g_ReadsBad);
    P = WsStr(P, "  ESCR OK "); P = WsDec(P, (ULONG) g_WritesOk);
    P = WsStr(P, " MAL "); P = WsDec(P, (ULONG) g_WritesBad);
    P = WsStr(P, " FUERA "); P = WsDec(P, (ULONG) g_Outside); *P = 0;
    WsLine(4, B, (g_ReadsBad || g_WritesBad || g_Outside) ? 0x00FF4040 : 0x0080C0FF);

    {
        LARGE_INTEGER F;
        ULONGLONG KBs = 0;
        KeQueryPerformanceCounter(&F);
        if (g_Ticks && F.QuadPart) KBs = (g_Bytes / 1024) * (ULONGLONG) F.QuadPart / g_Ticks;
        if (g_Ticks && F.QuadPart) KBs = ((g_Bytes + g_BytesW) / 1024) * (ULONGLONG) F.QuadPart / g_Ticks;
        P = B; P = WsStr(P, "LEIDO "); P = WsDec(P, g_Bytes >> 20);
        P = WsStr(P, " MB ESCRITO "); P = WsDec(P, g_BytesW >> 20);
        P = WsStr(P, " MB  "); P = WsDec(P, KBs / 1024); *P++ = '.';
        P = WsDec(P, ((KBs % 1024) * 10) / 1024); P = WsStr(P, " MB/S"); *P = 0;
        WsLine(5, B, 0x0080C0FF);
    }

    if (g_LastErrInt) {
        P = B; P = WsStr(P, "ULTIMO ERROR INT "); P = WsHex(P, g_LastErrInt, 8);
        P = WsStr(P, " CMD"); P = WsDec(P, g_LastErrCmd);
        P = WsStr(P, " ARG "); P = WsHex(P, g_LastErrArg, 8); *P = 0;
        WsLine(6, B, 0x00FF4040);
    } else {
        WsLine(6, "SIN ERRORES", 0x0000E000);
    }
}

// ---------------------------------------------------------------------------
// Ordenes a la eMMC (copiado del UEFI, que funciona)
// ---------------------------------------------------------------------------
static BOOLEAN WaitInt(ULONG Mask, ULONG TimeoutUs, ULONG *Sts)
{
    ULONG S = 0;
    while (TimeoutUs--) {
        S = RD32(R_INT_STS);
        if (S & INT_ERR_MASK) break;
        if ((S & Mask) == Mask) { if (Sts) *Sts = S; return TRUE; }
        KeStallExecutionProcessor(1);
    }
    if (Sts) *Sts = S ? S : 0xFFFFFFFF;
    return FALSE;
}

static VOID ResetCmdDat(VOID)
{
    ULONG T;
    WR8(R_RST, 0x06);
    for (T = 0; T < 10000 && (RD8(R_RST) & 0x06); T++) KeStallExecutionProcessor(1);
}

static BOOLEAN WaitIdle(BOOLEAN Data)
{
    ULONG T, Busy = Data ? 3 : 1;
    for (T = 0; T < 1000000; T++) {
        if (!(RD32(R_PRES) & Busy)) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static VOID NoteErr(ULONG S, ULONG Cmd, ULONG Arg)
{
    g_LastErrInt = S; g_LastErrCmd = Cmd; g_LastErrArg = Arg;
}

static BOOLEAN SendCmd(UCHAR Cmd, ULONG Arg, USHORT Rsp, ULONG *Resp)
{
    ULONG S;
    if (!WaitIdle(FALSE)) { NoteErr(0xEEEE0001, Cmd, Arg); return FALSE; }
    WR32(R_INT_SIG_EN, 0);
    WR32(R_INT_STS_EN, 0xFFFFFEFF);
    WR32(R_INT_STS, 0xFFFFFFFF);
    WR32(R_ARG, Arg);
    WR32(R_TR_CMD, ((ULONG) Cmd << 24) | ((ULONG) Rsp << 16));
    if (!WaitInt(INT_CMD_END, 1000000, &S)) {
        NoteErr(S, Cmd, Arg);
        ResetCmdDat();
        return FALSE;
    }
    if (Resp) *Resp = RD32(R_RESP0);
    WR32(R_INT_STS, 0xFFFFFFFF);
    return TRUE;
}

// Lee Blocks bloques (<= MAX_BLOCKS) de la direccion FISICA de la eMMC Lba
// hacia g_Bounce.  Cmd: 17/18, o 8 para EXT_CSD.  NO comprueba la ventana:
// solo la usan EmmcInit (GPT/EXT_CSD) y WinRead (que ya comprobo).
static BOOLEAN EmmcReadRaw(UCHAR Cmd, ULONG Arg, ULONG Blocks)
{
    ULONG Bytes = Blocks * BLOCK, Off, Len, D = 0, S;
    BOOLEAN Multi = (Blocks > 1);

    for (Off = 0; Off < Bytes; Off += CHUNK, D++) {
        Len = (Bytes - Off < CHUNK) ? Bytes - Off : CHUNK;
        g_Desc[D].LenCmd = 0x21 | ((Len & 0xFFFF) << 16);     // valido + transferir (32 KB cabe en 16 bits)
        g_Desc[D].AddrLo = (ULONG) (g_BouncePhys + Off);
        g_Desc[D].AddrHi = (ULONG) ((g_BouncePhys + Off) >> 32);
        g_Desc[D].Reserved = 0;
    }
    g_Desc[D - 1].LenCmd |= 0x2;                               // ultimo
    MemoryBarrier();

    if (Multi && !SendCmd(23, Blocks, RSP_R1, NULL)) return FALSE;
    if (!WaitIdle(TRUE)) { NoteErr(0xEEEE0002, Cmd, Arg); return FALSE; }

    WR32(R_INT_SIG_EN, 0);
    WR32(R_INT_STS_EN, 0xFFFFFEFF);
    WR32(R_INT_STS, 0xFFFFFFFF);
    WR16(R_HOST_CTRL2, (USHORT) ((RD16(R_HOST_CTRL2) | 0x2000) & ~0x0400));
    WR8(R_HOST_CTRL, (UCHAR) ((RD8(R_HOST_CTRL) & ~0x18) | 0x10));
    WR32(R_ADMA_LO, (ULONG) g_DescPhys);
    WR32(R_ADMA_HI, (ULONG) (g_DescPhys >> 32));
    // Tamano + cuenta en UNA escritura de 32 bits (Unisoc pierde las de 16)
    WR32(R_BLK_SIZE, ((Blocks & 0xFFFF) << 16) | BLOCK | 0x7000);
    WR32(R_BLK_CNT32, Blocks);
    WR32(R_ARG, Arg);
    MemoryBarrier();
    WR32(R_TR_CMD, ((ULONG) Cmd << 24) | (1u << 21) | ((ULONG) RSP_R1 << 16) |
                   (Multi ? (1u << 5) : 0) | (1u << 4) | (1u << 1) | (1u << 0));

    if (!WaitInt(INT_TRAN_END, 2000000, &S)) {
        WR32(R_INT_STS, 0xFFFFFFFF);
        NoteErr(S, Cmd, Arg);
        ResetCmdDat();
        return FALSE;
    }
    WR32(R_INT_STS, 0xFFFFFFFF);
    MemoryBarrier();
    return TRUE;
}

// Espera a que la eMMC termine de grabar (CMD13 hasta estado TRAN y lista)
static BOOLEAN WaitCardReady(ULONG TimeoutMs)
{
    ULONG T, Resp = 0;
    for (T = 0; T < TimeoutMs * 10; T++) {
        if (SendCmd(13, 1u << 16, RSP_R1, &Resp)) {
            if (Resp & 0xFFF80000u) { NoteErr(Resp, 13, 0); return FALSE; }     // bits de error de R1
            if (((Resp >> 9) & 0xF) == 4 && (Resp & 0x100)) return TRUE;       // TRAN + READY_FOR_DATA
        }
        KeStallExecutionProcessor(100);
    }
    NoteErr(0xEEEE0003, 13, Resp);
    return FALSE;
}

// Escribe Blocks bloques (<= MAX_BLOCKS) desde g_Bounce a la direccion FISICA
// Arg.  NO comprueba la ventana: solo la usa WinWrite, que ya comprobo.
static BOOLEAN EmmcWriteRaw(ULONG Arg, ULONG Blocks)
{
    ULONG Bytes = Blocks * BLOCK, Off, Len, D = 0, S;
    BOOLEAN Multi = (Blocks > 1);
    UCHAR Cmd = Multi ? 25 : 24;

    for (Off = 0; Off < Bytes; Off += CHUNK, D++) {
        Len = (Bytes - Off < CHUNK) ? Bytes - Off : CHUNK;
        g_Desc[D].LenCmd = 0x21 | ((Len & 0xFFFF) << 16);
        g_Desc[D].AddrLo = (ULONG) (g_BouncePhys + Off);
        g_Desc[D].AddrHi = (ULONG) ((g_BouncePhys + Off) >> 32);
        g_Desc[D].Reserved = 0;
    }
    g_Desc[D - 1].LenCmd |= 0x2;
    MemoryBarrier();

    if (!WaitCardReady(1000)) return FALSE;
    if (Multi && !SendCmd(23, Blocks, RSP_R1, NULL)) return FALSE;
    if (!WaitIdle(TRUE)) { NoteErr(0xEEEE0002, Cmd, Arg); return FALSE; }

    WR32(R_INT_SIG_EN, 0);
    WR32(R_INT_STS_EN, 0xFFFFFEFF);
    WR32(R_INT_STS, 0xFFFFFFFF);
    WR16(R_HOST_CTRL2, (USHORT) ((RD16(R_HOST_CTRL2) | 0x2000) & ~0x0400));
    WR8(R_HOST_CTRL, (UCHAR) ((RD8(R_HOST_CTRL) & ~0x18) | 0x10));
    WR32(R_ADMA_LO, (ULONG) g_DescPhys);
    WR32(R_ADMA_HI, (ULONG) (g_DescPhys >> 32));
    WR32(R_BLK_SIZE, ((Blocks & 0xFFFF) << 16) | BLOCK | 0x7000);
    WR32(R_BLK_CNT32, Blocks);
    WR32(R_ARG, Arg);
    MemoryBarrier();
    // Igual que la lectura pero SIN el bit 4 (direccion = escribir)
    WR32(R_TR_CMD, ((ULONG) Cmd << 24) | (1u << 21) | ((ULONG) RSP_R1 << 16) |
                   (Multi ? (1u << 5) : 0) | (1u << 1) | (1u << 0));

    if (!WaitInt(INT_TRAN_END, 5000000, &S)) {
        WR32(R_INT_STS, 0xFFFFFFFF);
        NoteErr(S, Cmd, Arg);
        ResetCmdDat();
        return FALSE;
    }
    WR32(R_INT_STS, 0xFFFFFFFF);
    if (RD32(R_RESP0) & 0xFFF80000u) { NoteErr(RD32(R_RESP0), Cmd, Arg); return FALSE; }
    return WaitCardReady(5000);                 // hasta que termine de grabar
}

// Vacia la cache interna de la eMMC (si esta activada)
static BOOLEAN EmmcFlush(VOID)
{
    if (!g_CacheOn) return TRUE;
    InterlockedIncrement(&g_Flushes);
    if (!WaitCardReady(1000)) return FALSE;
    if (!SendCmd(6, (3u << 24) | (32u << 16) | (1u << 8), 0x001B, NULL)) return FALSE;   // FLUSH_CACHE = 1
    return WaitCardReady(10000);
}

static BOOLEAN NameIs(const UCHAR *Utf16, const char *Ascii)
{
    ULONG i;
    for (i = 0; Ascii[i]; i++)
        if (Utf16[i * 2] != (UCHAR) Ascii[i] || Utf16[i * 2 + 1] != 0) return FALSE;
    return Utf16[i * 2] == 0 && Utf16[i * 2 + 1] == 0;
}

// Prepara la eMMC y encuentra la ventana.  Devuelve TRUE si todo cuadra.
static BOOLEAN EmmcInit(VOID)
{
    PHYSICAL_ADDRESS Pa, Lo, Hi, Bd;
    ULONG Resp, i, EntLba, NEnt, EntSize, Found = 0;
    ULONGLONG First = 0, Last = 0;

    g_Stage = 1;
    Pa.QuadPart = EMMC_BASE;
    g_Regs = (volatile UCHAR *) MmMapIoSpace(Pa, 0x1000, MmNonCached);
    if (g_Regs == NULL) return FALSE;

    g_Stage = 2;
    Lo.QuadPart = 0; Hi.QuadPart = 0xFFFFFFFF; Bd.QuadPart = 0;
    g_Bounce = (PUCHAR) MmAllocateContiguousMemorySpecifyCache(MAX_BLOCKS * BLOCK, Lo, Hi, Bd, MmNonCached);
    g_Desc = (ADMA2_128_DESC *) MmAllocateContiguousMemorySpecifyCache(4096, Lo, Hi, Bd, MmNonCached);
    if (g_Bounce == NULL || g_Desc == NULL) return FALSE;
    g_BouncePhys = (ULONGLONG) MmGetPhysicalAddress(g_Bounce).QuadPart;
    g_DescPhys = (ULONGLONG) MmGetPhysicalAddress(g_Desc).QuadPart;

    g_Stage = 3;
    if (!(RD16(R_CLK_CTRL) & 0x4)) WR16(R_CLK_CTRL, (USHORT) (RD16(R_CLK_CTRL) | 0x4));
    if (!SendCmd(13, 1u << 16, RSP_R1, &Resp)) return FALSE;       // ¿responde? (RCA 1)

    g_Stage = 4;
    if (!EmmcReadRaw(8, 0, 1)) return FALSE;                            // EXT_CSD
    g_EmmcBlocks = (ULONG) g_Bounce[212] | ((ULONG) g_Bounce[213] << 8) |
                   ((ULONG) g_Bounce[214] << 16) | ((ULONG) g_Bounce[215] << 24);
    if ((g_Bounce[179] & 7) != 0) return FALSE;                     // el UEFI la dejo en el area de usuario
    g_CacheOn = (g_Bounce[33] & 1) ? TRUE : FALSE;                  // CACHE_CTRL

    g_Stage = 5;
    if (!EmmcReadRaw(17, 1, 1)) return FALSE;                           // cabecera GPT
    for (i = 0; i < 8; i++) if (g_Bounce[i] != (UCHAR) "EFI PART"[i]) return FALSE;
    g_FirstUse = *(ULONGLONG *) (g_Bounce + 40);
    g_LastUse  = *(ULONGLONG *) (g_Bounce + 48);
    EntLba  = *(ULONG *) (g_Bounce + 72);
    NEnt    = *(ULONG *) (g_Bounce + 80);
    EntSize = *(ULONG *) (g_Bounce + 84);
    g_GptEntries = NEnt;
    if (EntSize != 128 || NEnt == 0 || NEnt > 256 || EntLba < 2 || EntLba > 64) return FALSE;

    g_Stage = 6;
    {
        ULONG Blocks = (NEnt * 128 + BLOCK - 1) / BLOCK;
        if (!EmmcReadRaw(18, EntLba, Blocks)) return FALSE;
        for (i = 0; i < NEnt; i++) {
            PUCHAR E = g_Bounce + i * 128;
            if (NameIs(E + 56, "userdata")) {
                Found++;
                First = *(ULONGLONG *) (E + 32);
                Last  = *(ULONGLONG *) (E + 40);
                g_WinIndex = i + 1;
            }
        }
    }

    // Reglas de seguridad: una sola "userdata", grande, y completamente
    // dentro de la zona "usable" que dice la GPT (fuera de las dos copias de
    // la tabla), que a su vez debe caber en la eMMC.
    g_Stage = 7;
    g_Found = Found; g_PFirst = First; g_PLast = Last;
    g_Rule = 1; if (Found != 1) return FALSE;
    g_Rule = 2; if (g_LastUse >= g_EmmcBlocks || g_FirstUse < 34 || g_FirstUse > g_LastUse) return FALSE;
    g_Rule = 3; if (First < g_FirstUse || Last > g_LastUse || Last <= First) return FALSE;
    g_Rule = 4; if (First < 2048) return FALSE;
    g_Rule = 5; if ((Last - First + 1) < (1024ull * 1024 * 1024 / BLOCK)) return FALSE;   // >= 1 GB
    g_Rule = 0;

    g_WinStart = First;
    g_WinBlocks = Last - First + 1;
    // ¿Que hay dentro de la ventana?  Con tabla GPT propia (Windows instalado)
    // = disco fijo.  Con FAT directo (el instalador) = "removible", como una USB.
    g_Removable = TRUE;
    if (EmmcReadRaw(17, (ULONG) g_WinStart, 1) &&
        g_Bounce[510] == 0x55 && g_Bounce[511] == 0xAA && g_Bounce[446 + 4] == 0xEE)
        g_Removable = FALSE;

    g_Stage = 8;
    return TRUE;
}

// Lectura DENTRO de la ventana: Lba es relativo a la ventana.
static BOOLEAN WinRead(ULONGLONG Lba, ULONG Blocks, PUCHAR Out)
{
    LARGE_INTEGER T0, T1, F;
    while (Blocks) {
        ULONG N = Blocks > MAX_BLOCKS ? MAX_BLOCKS : Blocks, Retry;
        ULONGLONG Phys = g_WinStart + Lba;
        BOOLEAN Ok = FALSE;

        // Doble comprobacion de la ventana justo antes de tocar la eMMC
        if (Lba >= g_WinBlocks || N > g_WinBlocks - Lba ||
            Phys < g_WinStart || Phys + N > g_WinStart + g_WinBlocks || Phys + N > 0xFFFFFFFFull) {
            InterlockedIncrement(&g_Outside);
            return FALSE;
        }

        T0 = KeQueryPerformanceCounter(&F);
        for (Retry = 0; Retry < 3 && !Ok; Retry++)
            Ok = EmmcReadRaw(N > 1 ? 18 : 17, (ULONG) Phys, N);
        T1 = KeQueryPerformanceCounter(&F);
        if (!Ok) return FALSE;

        g_Ticks += (ULONGLONG) (T1.QuadPart - T0.QuadPart);
        g_Bytes += (ULONGLONG) N * BLOCK;
        RtlCopyMemory(Out, g_Bounce, (SIZE_T) N * BLOCK);
        Out += (SIZE_T) N * BLOCK;
        Lba += N;
        Blocks -= N;
    }
    return TRUE;
}

// Escritura DENTRO de la ventana: Lba es relativo a la ventana.
static BOOLEAN WinWrite(ULONGLONG Lba, ULONG Blocks, PUCHAR In)
{
    LARGE_INTEGER T0, T1, F;
    while (Blocks) {
        ULONG N = Blocks > MAX_BLOCKS ? MAX_BLOCKS : Blocks, Retry;
        ULONGLONG Phys = g_WinStart + Lba;
        BOOLEAN Ok = FALSE;

        // Doble comprobacion de la ventana justo antes de tocar la eMMC
        if (!g_Ready || Lba >= g_WinBlocks || N > g_WinBlocks - Lba ||
            Phys < g_WinStart || Phys + N > g_WinStart + g_WinBlocks ||
            Phys < g_FirstUse || Phys + N - 1 > g_LastUse || Phys + N > 0xFFFFFFFFull) {
            InterlockedIncrement(&g_Outside);
            return FALSE;
        }

        RtlCopyMemory(g_Bounce, In, (SIZE_T) N * BLOCK);
        MemoryBarrier();
        T0 = KeQueryPerformanceCounter(&F);
        for (Retry = 0; Retry < 3 && !Ok; Retry++)
            Ok = EmmcWriteRaw((ULONG) Phys, N);
        T1 = KeQueryPerformanceCounter(&F);
        if (!Ok) return FALSE;

        g_Ticks += (ULONGLONG) (T1.QuadPart - T0.QuadPart);
        g_BytesW += (ULONGLONG) N * BLOCK;
        In += (SIZE_T) N * BLOCK;
        Lba += N;
        Blocks -= N;
    }
    return TRUE;
}

// ---------------------------------------------------------------------------
// Cola de peticiones + hilo de trabajo
// ---------------------------------------------------------------------------
typedef struct { PVOID Dummy; } WS_DEVEXT;
typedef struct _WS_SRBEXT { struct _WS_SRBEXT *Next; PSCSI_REQUEST_BLOCK Srb; } WS_SRBEXT;

static PVOID g_DevExt;
static ULONG_PTR g_QLock;
static WS_SRBEXT *g_QHead, *g_QTail;
static WS_KEVENT g_QEvent;

static VOID SetSense(PSCSI_REQUEST_BLOCK Srb, UCHAR Key, UCHAR Asc)
{
    Srb->ScsiStatus = SCSISTAT_CHECK_CONDITION;
    Srb->SrbStatus = SRB_STATUS_ERROR;
    if (Srb->SenseInfoBuffer && Srb->SenseInfoBufferLength >= 18) {
        PUCHAR S = (PUCHAR) Srb->SenseInfoBuffer;
        RtlZeroMemory(S, 18);
        S[0] = 0x70; S[2] = Key; S[7] = 10; S[12] = Asc;
        Srb->SrbStatus |= SRB_STATUS_AUTOSENSE_VALID;
        Srb->SenseInfoBufferLength = 18;
    }
}

static VOID DoIo(PSCSI_REQUEST_BLOCK Srb)
{
    PUCHAR C = Srb->Cdb;
    ULONGLONG Lba;
    ULONG Cnt;
    BOOLEAN Write;

    // Vaciar cache: orden SCSI o peticion de Storport (apagado/flush)
    if (Srb->Function != SRB_FUNCTION_EXECUTE_SCSI ||
        C[0] == SCSIOP_SYNCHRONIZE_CACHE || C[0] == SCSIOP_SYNCHRONIZE_CACHE16) {
        if (EmmcFlush()) Srb->SrbStatus = SRB_STATUS_SUCCESS;
        else SetSense(Srb, SCSI_SENSE_MEDIUM_ERROR, SCSI_ADSENSE_NO_SENSE);
        return;
    }

    Write = (C[0] == SCSIOP_WRITE6 || C[0] == SCSIOP_WRITE || C[0] == SCSIOP_WRITE12 || C[0] == SCSIOP_WRITE16);
    switch (C[0]) {
    case SCSIOP_WRITE6:
    case SCSIOP_READ6:
        Lba = ((ULONG) (C[1] & 0x1F) << 16) | ((ULONG) C[2] << 8) | C[3];
        Cnt = C[4] ? C[4] : 256;
        break;
    case SCSIOP_WRITE:
    case SCSIOP_READ:
        Lba = ((ULONG) C[2] << 24) | ((ULONG) C[3] << 16) | ((ULONG) C[4] << 8) | C[5];
        Cnt = ((ULONG) C[7] << 8) | C[8];
        break;
    case SCSIOP_WRITE12:
    case SCSIOP_READ12:
        Lba = ((ULONG) C[2] << 24) | ((ULONG) C[3] << 16) | ((ULONG) C[4] << 8) | C[5];
        Cnt = ((ULONG) C[6] << 24) | ((ULONG) C[7] << 16) | ((ULONG) C[8] << 8) | C[9];
        break;
    default: {  // READ16 / WRITE16
        ULONG i;
        Lba = 0;
        for (i = 2; i < 10; i++) Lba = (Lba << 8) | C[i];
        Cnt = ((ULONG) C[10] << 24) | ((ULONG) C[11] << 16) | ((ULONG) C[12] << 8) | C[13];
        break;
    }
    }

    if (Cnt == 0) { Srb->SrbStatus = SRB_STATUS_SUCCESS; return; }
    if ((ULONGLONG) Cnt * BLOCK > Srb->DataTransferLength ||
        Lba >= g_WinBlocks || Cnt > g_WinBlocks - Lba) {
        InterlockedIncrement(&g_Outside);
        SetSense(Srb, SCSI_SENSE_ILLEGAL_REQUEST, SCSI_ADSENSE_ILLEGAL_BLOCK);
        return;
    }
    if (Write) {
        BOOLEAN Fua = (C[0] != SCSIOP_WRITE6) && (C[1] & 0x08);
        if (WinWrite(Lba, Cnt, (PUCHAR) Srb->DataBuffer) && (!Fua || EmmcFlush())) {
            InterlockedIncrement(&g_WritesOk);
            Srb->SrbStatus = SRB_STATUS_SUCCESS;
        } else {
            InterlockedIncrement(&g_WritesBad);
            SetSense(Srb, SCSI_SENSE_MEDIUM_ERROR, SCSI_ADSENSE_NO_SENSE);
        }
        return;
    }
    if (WinRead(Lba, Cnt, (PUCHAR) Srb->DataBuffer)) {
        InterlockedIncrement(&g_ReadsOk);
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
    } else {
        InterlockedIncrement(&g_ReadsBad);
        SetSense(Srb, SCSI_SENSE_MEDIUM_ERROR, SCSI_ADSENSE_NO_SENSE);
    }
}

static VOID Worker(PVOID Ctx)
{
    ULONG Idle = 0;
    LARGE_INTEGER Wait;
    UNREFERENCED_PARAMETER(Ctx);

    for (;;) {
        WS_SRBEXT *E;
        UCHAR Irql;

        Wait.QuadPart = -10000000LL;    // 1 s: redibujar el panel aunque no haya trabajo
        KeWaitForSingleObject(&g_QEvent, Executive, KernelMode, FALSE, &Wait);

        for (;;) {
            Irql = KeAcquireSpinLockRaiseToDpc((PKSPIN_LOCK) &g_QLock);
            E = g_QHead;
            if (E) { g_QHead = E->Next; if (!g_QHead) g_QTail = NULL; }
            KeReleaseSpinLock((PKSPIN_LOCK) &g_QLock, Irql);
            if (!E) break;
            DoIo(E->Srb);
            StorPortNotification(RequestComplete, g_DevExt, E->Srb);
            if (++Idle >= 64) { Idle = 0; WsDrawPanel(); }
        }
        WsDrawPanel();
    }
}

static VOID Queue(PSCSI_REQUEST_BLOCK Srb)
{
    WS_SRBEXT *E = (WS_SRBEXT *) Srb->SrbExtension;
    UCHAR Irql;
    E->Next = NULL; E->Srb = Srb;
    Irql = KeAcquireSpinLockRaiseToDpc((PKSPIN_LOCK) &g_QLock);
    if (g_QTail) g_QTail->Next = E; else g_QHead = E;
    g_QTail = E;
    KeReleaseSpinLock((PKSPIN_LOCK) &g_QLock, Irql);
    KeSetEvent(&g_QEvent, 0, FALSE);
}

// ---------------------------------------------------------------------------
// Ordenes SCSI que entiende el "disco ventana"
// ---------------------------------------------------------------------------
static VOID Fill(PSCSI_REQUEST_BLOCK Srb, const VOID *Data, ULONG Len)
{
    if (Len > Srb->DataTransferLength) Len = Srb->DataTransferLength;
    RtlZeroMemory(Srb->DataBuffer, Srb->DataTransferLength);
    RtlCopyMemory(Srb->DataBuffer, Data, Len);
    Srb->DataTransferLength = Len;
    Srb->SrbStatus = SRB_STATUS_SUCCESS;
}

// Devuelve TRUE si ya quedo resuelta (si no, se encola)
static BOOLEAN Execute(PSCSI_REQUEST_BLOCK Srb)
{
    PUCHAR C = Srb->Cdb;
    UCHAR B[64];

    RtlZeroMemory(B, sizeof(B));
    Srb->ScsiStatus = SCSISTAT_GOOD;

    if (!g_Ready) {
        if (C[0] == SCSIOP_INQUIRY) { Srb->SrbStatus = SRB_STATUS_NO_DEVICE; return TRUE; }
        SetSense(Srb, SCSI_SENSE_NOT_READY, SCSI_ADSENSE_LUN_NOT_READY);
        return TRUE;
    }

    switch (C[0]) {
    case SCSIOP_TEST_UNIT_READY:
    case SCSIOP_START_STOP_UNIT:
    case SCSIOP_MEDIUM_REMOVAL:
    case SCSIOP_SYNCHRONIZE_CACHE:
    case SCSIOP_SYNCHRONIZE_CACHE16:
        return FALSE;                         // al hilo (vacia la cache de la eMMC)

    case SCSIOP_VERIFY:
    case SCSIOP_VERIFY16:
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        return TRUE;

    case SCSIOP_INQUIRY:
        if (C[1] & 1) {                       // paginas VPD
            if (C[2] == 0x00) {               // paginas soportadas
                B[1] = 0x00; B[3] = 2; B[4] = 0x00; B[5] = 0x80;
                Fill(Srb, B, 6);
            } else if (C[2] == 0x80) {        // numero de serie
                static const char Sn[] = "WINSOC-EMMC-USERDATA";
                B[1] = 0x80; B[3] = sizeof(Sn) - 1;
                RtlCopyMemory(B + 4, Sn, sizeof(Sn) - 1);
                Fill(Srb, B, 4 + sizeof(Sn) - 1);
            } else {
                SetSense(Srb, SCSI_SENSE_ILLEGAL_REQUEST, SCSI_ADSENSE_INVALID_CDB);
            }
        } else {
            static const char Id[] = "WINSOC  eMMC userdata   0001";   // 8 + 16 + 4
            B[0] = DIRECT_ACCESS_DEVICE;
            // v4: "removible" solo si adentro hay un FAT directo (instalador);
            // con tabla GPT propia (Windows instalado) es un disco fijo
            B[1] = g_Removable ? 0x80 : 0x00;
            B[2] = 5;                         // SPC-3
            B[3] = 2;
            B[4] = 31;
            RtlCopyMemory(B + 8, Id, 28);
            Fill(Srb, B, 36);
        }
        return TRUE;

    case SCSIOP_READ_CAPACITY: {
        ULONGLONG L = g_WinBlocks - 1;
        ULONG L32 = (L > 0xFFFFFFFFull) ? 0xFFFFFFFF : (ULONG) L;
        B[0] = (UCHAR) (L32 >> 24); B[1] = (UCHAR) (L32 >> 16); B[2] = (UCHAR) (L32 >> 8); B[3] = (UCHAR) L32;
        B[6] = (BLOCK >> 8); B[7] = (UCHAR) BLOCK;
        Fill(Srb, B, 8);
        return TRUE;
    }

    case SCSIOP_SERVICE_ACTION_IN16:
        if ((C[1] & 0x1F) == SERVICE_ACTION_READ_CAPACITY16) {
            ULONGLONG L = g_WinBlocks - 1;
            int i;
            for (i = 0; i < 8; i++) B[i] = (UCHAR) (L >> (56 - 8 * i));
            B[10] = (BLOCK >> 8); B[11] = (UCHAR) BLOCK;
            Fill(Srb, B, 32);
        } else {
            SetSense(Srb, SCSI_SENSE_ILLEGAL_REQUEST, SCSI_ADSENSE_INVALID_CDB);
        }
        return TRUE;

    case SCSIOP_MODE_SENSE: {                 // v4: se puede escribir; pagina 8 = cache
        UCHAR Pg = C[2] & 0x3F;
        ULONG L = 4;
        if (Pg == 0x08 || Pg == 0x3F) {
            B[4] = 0x08; B[5] = 0x12; B[6] = g_CacheOn ? 0x04 : 0x00;   // WCE
            L += 20;
        }
        B[0] = (UCHAR) (L - 1);
        Fill(Srb, B, L);
        return TRUE;
    }

    case SCSIOP_MODE_SENSE10: {
        UCHAR Pg = C[2] & 0x3F;
        ULONG L = 8;
        if (Pg == 0x08 || Pg == 0x3F) {
            B[8] = 0x08; B[9] = 0x12; B[10] = g_CacheOn ? 0x04 : 0x00;
            L += 20;
        }
        B[1] = (UCHAR) (L - 2);
        Fill(Srb, B, L);
        return TRUE;
    }

    case SCSIOP_READ6:
    case SCSIOP_READ:
    case SCSIOP_READ12:
    case SCSIOP_READ16:
    case SCSIOP_WRITE6:
    case SCSIOP_WRITE:
    case SCSIOP_WRITE12:
    case SCSIOP_WRITE16:
        return FALSE;                         // al hilo

    case SCSIOP_WRITE_VERIFY:
    case SCSIOP_WRITE_VERIFY16:
    case SCSIOP_WRITE_SAME:
    case SCSIOP_WRITE_SAME16:
    case SCSIOP_UNMAP:
        InterlockedIncrement(&g_Writes);      // ordenes raras (TRIM, etc.): no soportadas
        SetSense(Srb, SCSI_SENSE_ILLEGAL_REQUEST, SCSI_ADSENSE_ILLEGAL_COMMAND);
        return TRUE;

    default:
        SetSense(Srb, SCSI_SENSE_ILLEGAL_REQUEST, SCSI_ADSENSE_ILLEGAL_COMMAND);
        return TRUE;
    }
}

// ---------------------------------------------------------------------------
// Rutinas de Storport
// ---------------------------------------------------------------------------
static ULONG HwFindAdapter(PVOID DevExt, PVOID HwContext, PVOID BusInfo, PVOID LowerDevice,
                           PCHAR Arg, PPORT_CONFIGURATION_INFORMATION Ci, PBOOLEAN Again)
{
    HANDLE Th;
    PHYSICAL_ADDRESS Pa;
    UNREFERENCED_PARAMETER(HwContext); UNREFERENCED_PARAMETER(BusInfo);
    UNREFERENCED_PARAMETER(LowerDevice); UNREFERENCED_PARAMETER(Arg);

    *Again = FALSE;
    if (g_DevExt != NULL) return SP_RETURN_NOT_FOUND;   // solo un adaptador
    g_DevExt = DevExt;

    Ci->MaximumTransferLength = 2 * 1024 * 1024;
    Ci->NumberOfPhysicalBreaks = SP_UNINITIALIZED_VALUE;
    Ci->AlignmentMask = 3;
    Ci->NumberOfBuses = 1;
    Ci->MaximumNumberOfTargets = 1;
    Ci->MaximumNumberOfLogicalUnits = 1;
    Ci->ScatterGather = TRUE;
    Ci->Master = TRUE;
    Ci->CachesData = FALSE;
    Ci->MapBuffers = STOR_MAP_ALL_BUFFERS_INCLUDING_READ_WRITE;
    Ci->SynchronizationModel = StorSynchronizeFullDuplex;
    Ci->VirtualDevice = TRUE;
    Ci->WmiDataProvider = FALSE;

    Pa.QuadPart = WS_FB_PHYS;
    g_WsFb = NULL;   // SILENCIO
    WsDrawPanel();

    // Revisar la eMMC aqui mismo (estamos en PASSIVE_LEVEL), antes de que
    // Storport pregunte por el disco.
    if (EmmcInit()) g_Ready = TRUE; else g_Stage |= 0x80;
    WsDrawPanel();

    KeInitializeEvent(&g_QEvent, SynchronizationEvent, FALSE);
    if (PsCreateSystemThread(&Th, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, NULL) >= 0) ZwClose(Th);
    return SP_RETURN_FOUND;
}

static BOOLEAN HwInitialize(PVOID DevExt) { UNREFERENCED_PARAMETER(DevExt); return TRUE; }
static BOOLEAN HwResetBus(PVOID DevExt, ULONG PathId) { UNREFERENCED_PARAMETER(DevExt); UNREFERENCED_PARAMETER(PathId); return TRUE; }
static VOID HwFreeAdapterResources(PVOID DevExt) { UNREFERENCED_PARAMETER(DevExt); }
static VOID HwProcessServiceRequest(PVOID DevExt, PVOID Irp) { UNREFERENCED_PARAMETER(DevExt); UNREFERENCED_PARAMETER(Irp); }
static VOID HwCompleteServiceIrp(PVOID DevExt) { UNREFERENCED_PARAMETER(DevExt); }

static SCSI_ADAPTER_CONTROL_STATUS HwAdapterControl(PVOID DevExt, SCSI_ADAPTER_CONTROL_TYPE Type, PVOID Param)
{
    UNREFERENCED_PARAMETER(DevExt);
    if (Type == ScsiQuerySupportedControlTypes) {
        PSCSI_SUPPORTED_CONTROL_TYPE_LIST L = (PSCSI_SUPPORTED_CONTROL_TYPE_LIST) Param;
        ULONG i;
        for (i = 0; i < L->MaxControlType; i++) L->SupportedTypeList[i] = FALSE;
        if (L->MaxControlType > ScsiQuerySupportedControlTypes) L->SupportedTypeList[ScsiQuerySupportedControlTypes] = TRUE;
        if (L->MaxControlType > ScsiStopAdapter) L->SupportedTypeList[ScsiStopAdapter] = TRUE;
        if (L->MaxControlType > ScsiRestartAdapter) L->SupportedTypeList[ScsiRestartAdapter] = TRUE;
    }
    return ScsiAdapterControlSuccess;
}

static BOOLEAN HwStartIo(PVOID DevExt, PSCSI_REQUEST_BLOCK Srb)
{
    switch (Srb->Function) {
    case SRB_FUNCTION_EXECUTE_SCSI:
        if (Srb->PathId != 0 || Srb->TargetId != 0 || Srb->Lun != 0) {
            Srb->SrbStatus = SRB_STATUS_NO_DEVICE;
            break;
        }
        if (!Execute(Srb)) { Queue(Srb); return TRUE; }
        break;
    case SRB_FUNCTION_FLUSH:
    case SRB_FUNCTION_SHUTDOWN:
        if (g_Ready) { Queue(Srb); return TRUE; }   // vaciar la cache de la eMMC
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;
    default:   // reinicios, energia, PnP: nada que hacer
        Srb->SrbStatus = SRB_STATUS_SUCCESS;
        break;
    }
    StorPortNotification(RequestComplete, DevExt, Srb);
    return TRUE;
}

ULONG DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    VIRTUAL_HW_INITIALIZATION_DATA H;
    ULONG St, Best = 0xFFFFFFFF;
    static const INTERFACE_TYPE Types[] = { Internal, ACPIBus, PNPBus };
    ULONG i;

    for (i = 0; i < sizeof(Types) / sizeof(Types[0]); i++) {
        RtlZeroMemory(&H, sizeof(H));
        H.HwInitializationDataSize = sizeof(VIRTUAL_HW_INITIALIZATION_DATA);
        H.AdapterInterfaceType = Types[i];
        H.HwInitialize = HwInitialize;
        H.HwStartIo = HwStartIo;
        H.HwFindAdapter = HwFindAdapter;
        H.HwResetBus = HwResetBus;
        H.HwAdapterControl = HwAdapterControl;
        H.HwFreeAdapterResources = HwFreeAdapterResources;
        H.HwProcessServiceRequest = HwProcessServiceRequest;
        H.HwCompleteServiceIrp = HwCompleteServiceIrp;
        H.DeviceExtensionSize = sizeof(WS_DEVEXT);
        H.SrbExtensionSize = sizeof(WS_SRBEXT);
        H.MapBuffers = STOR_MAP_ALL_BUFFERS_INCLUDING_READ_WRITE;
        H.TaggedQueuing = TRUE;
        H.AutoRequestSense = TRUE;
        H.MultipleRequestPerLu = TRUE;
        St = StorPortInitialize(DriverObject, RegistryPath, (PHW_INITIALIZATION_DATA) &H, NULL);
        if (St == 0 || Best == 0xFFFFFFFF) Best = St;
    }
    return Best;
}
