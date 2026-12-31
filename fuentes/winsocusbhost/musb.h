/* musb.h - hablarle a algo conectado al USB, con el controlador MUSB de la tablet haciendo de jefe. Todo preguntando, sin interrupciones. */
#pragma once
static VOID Duerme(u32 ms);
static volatile UCHAR *g_m;                                             /* ventana a 0x5FFF0000 */
#define ORDEN_ __asm__ volatile("dsb sy" ::: "memory")
static u32  m8(u32 o)  { UCHAR v = *(volatile UCHAR *)(g_m + o); ORDEN_; return v; }
static u32  m16(u32 o) { USHORT v = *(volatile USHORT *)(g_m + o); ORDEN_; return v; }
static void p8(u32 o, u32 v)  { ORDEN_; *(volatile UCHAR *)(g_m + o) = (UCHAR)v; ORDEN_; }
static void p16(u32 o, u32 v) { ORDEN_; *(volatile USHORT *)(g_m + o) = (USHORT)v; ORDEN_; }
enum { M_POWER = 0x01, M_INTTX = 0x02, M_INTRX = 0x04, M_INTTXE = 0x06, M_INTRXE = 0x08, M_INTUSB = 0x0A, M_INTUSBE = 0x0B, M_FRAME = 0x0C, M_INDEX = 0x0E, M_TEST = 0x0F, M_FIFO0 = 0x20, M_DEVCTL = 0x60, M_HWVERS = 0x6C, M_CSR0 = 0x102, M_COUNT0 = 0x108, M_TYPE0 = 0x10A, M_NAK0 = 0x10B, M_CONFIG = 0x10F, M_EXT = 0x34B };
typedef struct { u8 dir, vel, max0, hub, puerto; } APARATO;             /* vel: 1 = rapida, 2 = completa, 3 = baja */
static u32 g_csr0; static BOOLEAN (*g_corta)(VOID); static VOID Pausa(BOOLEAN si);
static u32 Csr0Espera(u32 quita, u32 pone, u32 ms)                      /* 0 = llego. 1 = se demoro, 2 = dijo que no, 3 = error en el cable */
{
    u32 t, c;
    for (t = 0; t < ms * 100; t++) {
        c = g_csr0 = m16(M_CSR0);
        if (c & 0x04) { p16(M_CSR0, 0); return 2; }
        if (c & 0x10) { p16(M_CSR0, 0); return 3; }
        if ((!quita || !(c & quita)) && (!pone || (c & pone))) return 0;
        if (g_corta && g_corta()) break;
        if (t < 100) KeStallExecutionProcessor(10); else { LARGE_INTEGER a, b, f; a = KeQueryPerformanceCounter(&f); Duerme(1); b = KeQueryPerformanceCounter(NULL); t += (u32)((b.QuadPart - a.QuadPart) * 100000 / f.QuadPart); }
    }
    p16(M_CSR0, 0x100); p16(M_CSR0, 0); return 1;
}
/* una conversacion completa por la puerta 0: 8 bytes de pedido, datos si hay, y el "listo" del final */
static u32 Control(const APARATO *a, u8 tipo, u8 que, u32 valor, u32 indice, u8 *b, u32 largo, u32 *vino, u32 ms)
{
    u8 s[8]; u32 i, r, n, hecho = 0;
    s[0] = tipo; s[1] = que; s[2] = (u8)valor; s[3] = (u8)(valor >> 8); s[4] = (u8)indice; s[5] = (u8)(indice >> 8); s[6] = (u8)largo; s[7] = (u8)(largo >> 8);
    if (vino) *vino = 0;
    p8(M_INDEX, 0); p8(0x80, a->dir); p8(0x82, a->hub); p8(0x83, a->puerto); p8(M_TYPE0, (u32)a->vel << 6); p8(M_NAK0, 0);
    if (m16(M_CSR0) & 3) { p16(M_CSR0, 0x100); p16(M_CSR0, 0); }
    Pausa(TRUE); for (i = 0; i < 8; i++) p8(M_FIFO0, s[i]); Pausa(FALSE);
    p16(M_CSR0, 0x08 | 0x02);                                           /* SETUP */
    if ((r = Csr0Espera(0x02, 0, ms))) return 0x10 | r;
    if (tipo & 0x80) while (hecho < largo) {
        p16(M_CSR0, 0x20);                                              /* dame */
        if ((r = Csr0Espera(0, 0x01, ms))) return 0x20 | r;
        n = m8(M_COUNT0); Pausa(TRUE); for (i = 0; i < n; i++) { u8 x = (u8)m8(M_FIFO0); if (hecho < largo) b[hecho++] = x; } Pausa(FALSE);
        p16(M_CSR0, 0); if (n < a->max0) break;
    }
    else while (hecho < largo) {
        n = largo - hecho; if (n > a->max0) n = a->max0;
        Pausa(TRUE); for (i = 0; i < n; i++) p8(M_FIFO0, b[hecho++]); Pausa(FALSE);
        p16(M_CSR0, 0x02);
        if ((r = Csr0Espera(0x02, 0, ms))) return 0x20 | r;
    }
    p16(M_CSR0, tipo & 0x80 && largo ? 0x40 | 0x02 : 0x40 | 0x20);      /* el "listo": va en sentido contrario a los datos */
    if (tipo & 0x80 && largo) r = Csr0Espera(0x02, 0, ms);
    else { r = Csr0Espera(0, 0x01, ms); if (!r) p16(M_CSR0, 0); }
    if (r) return 0x30 | r;
    if (vino) *vino = hecho;
    return 0;
}
