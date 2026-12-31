/* puerto.h - prender y apagar el puerto USB del T618, igual que en WinsocUsb v2 (probado) */
#pragma once
#define NADA 0xFFFFFFFFu
#define DESVIO 0x1BA0u           /* los cables de datos: bits 0 y 14 en 1 = al USB, no al detector de cargadores */
#define CCMODO 0x384u            /* el conector: bits 0-1 = 0 solo recibe corriente, 2 = puede recibir o dar */
#define CCESTA 0x39Cu            /* bits 0-4: 2 = nos estan dando corriente, 5 = conectaron algo que la necesita */
#define USB33  0x19E8u           /* bit 0 en 1 = apagados los 3,3 voltios del USB. Su valor (0x19EC = 0xD2) no se toca */
static u32 g_lento;                                                         /* 1 = sin alta velocidad (Parameters\SinRapido) */
static const u32 DONDE[5] = { 0x327D0204, 0x327D0208, 0x323B0058, 0x323B0060, 0x323B0074 };
static u32 g_era[5], g_guarde, g_luz, g_desvio = NADA, g_33 = NADA; static KSPIN_LOCK g_c;
static VOID Anota(PCWSTR n, ULONG v) { RtlCreateRegistryKey(RTL_REGISTRY_SERVICES, L"WinsocUsbHost\\Diag"); RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocUsbHost\\Diag", n, REG_DWORD, &v, sizeof v); }

static volatile UCHAR *Ventana(u32 d) { PHYSICAL_ADDRESS p; p.QuadPart = d & ~0xFFFu; return (volatile UCHAR *)MmMapIoSpaceEx(p, 0x1000, PAGE_READWRITE | PAGE_NOCACHE); }
static u32 Mira(u32 d) { volatile UCHAR *v = Ventana(d); u32 x = 0; if (v) { x = READ_REGISTER_ULONG((volatile ULONG *)(v + (d & 0xFFF))); MmUnmapIoSpace((PVOID)v, 0x1000); } return x; }
static VOID Pon(u32 d, u32 x) { volatile UCHAR *v = Ventana(d); if (v) { WRITE_REGISTER_ULONG((volatile ULONG *)(v + (d & 0xFFF)), x); MmUnmapIoSpace((PVOID)v, 0x1000); } }
static u32 Pmic1(u32 reg, u32 pone)                                      /* NADA = solo mirar. Contesta lo que habia. Solo dos registros se dejan escribir */
{
    volatile UCHAR *a, *c, *e; u32 i, x, v = NADA; KIRQL k;
    if (pone != NADA && reg != DESVIO && reg != USB33 && reg != CCMODO) return NADA;
    if (!(Mira(0x327D0004) >> 10 & 1) || !(Mira(0x327D0008) >> 9 & 1)) return NADA;
    a = Ventana(0x32100000); c = Ventana(0x327F0000); e = Ventana(0x32120000 + reg);
#define A(o) READ_REGISTER_ULONG((volatile ULONG *)(a + (o)))
    if (a && c && e) {
        KeAcquireSpinLock(&g_c, &k);
        for (i = 0; i < 200 && READ_REGISTER_ULONG((volatile ULONG *)(c + 0x87C)); i++) KeStallExecutionProcessor(1);
        if (i < 200) {
            WRITE_REGISTER_ULONG((volatile ULONG *)(a + 0x28), 0x32120000 + reg);
            for (i = 0; i < 20000; i++) { x = A(0x2C); if (!(x >> 31)) { v = x & 0xFFFF; break; } }
            if (v != NADA && pone != NADA) {
                for (i = 0; i < 20000 && !(A(0x30) & 1u << 10); i++) ;
                if (A(0x30) & 1u << 10) { WRITE_REGISTER_ULONG((volatile ULONG *)(e + ((0x32120000 + reg) & 0xFFF)), pone); for (i = 0; i < 20000 && !(A(0x30) & 1u << 10); i++) ; }
            }
            WRITE_REGISTER_ULONG((volatile ULONG *)(c + 0x87C), 0x55AA10C5);
        }
        KeReleaseSpinLock(&g_c, k);
    }
    if (e) MmUnmapIoSpace((PVOID)e, 0x1000);
    if (c) MmUnmapIoSpace((PVOID)c, 0x1000);
    if (a) MmUnmapIoSpace((PVOID)a, 0x1000);
    return v;
}
static u32 Pmic(u32 reg, u32 pone) { u32 i, v = NADA; for (i = 0; i < 10 && v == NADA; i++) { v = Pmic1(reg, pone); if (v == NADA) Duerme(2); } return v; }      /* el bus lo comparten la bateria y los botones */
/* Los datos de las puertas 1 a 15 no se pueden leer a mano en este chip: solo los entrega su "cargador" (DMA), que los deja en la memoria.
   La puerta k de entrada es el canal 15 + k. Una pagina propia, sin cache y por debajo de los 4 GB: notas para el cargador al principio, bandejas desde 0x200 */
#define CANAL(k) (0x1C00u + (14 + (k)) * 0x20)
#define PUERTA(k) (0x100u + 0x10 * (k))
static volatile UCHAR *g_pag; static u32 g_fis;
static u32 D(u32 o) { return READ_REGISTER_ULONG((volatile ULONG *)(g_m + o)); }
static VOID DP(u32 o, u32 v) { WRITE_REGISTER_ULONG((volatile ULONG *)(g_m + o), v); }
static VOID Pausa(BOOLEAN si)
{
    u32 i; DP(0x1000, si ? 1 : 0);
    if (si) for (i = 0; i < 2000 && !(D(0x1000) & 0x10000); i++) KeStallExecutionProcessor(1);
}
static VOID ParaCanal(u32 k, BOOLEAN sale)                               /* para el cargador de una puerta, este como este */
{
    u32 h = sale ? 0x1C00u + (k - 1) * 0x20 : CANAL(k), p = PUERTA(k) + (sale ? 2 : 6);
    DP(h, D(h) | 1u << 15); KeStallExecutionProcessor(20);
    if (sale) { p16(p, (m16(p) & ~(0x8000 | 0x1000 | 0x24 | 0x80 | 1)) | 0x2000); p16(p, (m16(p) & ~(0x0400 | 1)) | 0x2000); }
    else p16(p, m16(p) & ~(0x8000 | 0x4000 | 0x2000 | 0x0800 | 0x20 | 0x44));
    DP(h + 0x04, 0); DP(h + 0x14, 0); DP(h, 0); DP(h + 0x08, 0x1Fu << 24);
}
static VOID ParaDma(VOID) { u32 k; if (!g_m) return; Pausa(TRUE); for (k = 1; k <= 15; k++) { ParaCanal(k, FALSE); ParaCanal(k, TRUE); } }
static VOID Suelta(VOID)
{
    u32 i;
    ParaDma();
    if (g_m) { p8(M_DEVCTL, m8(M_DEVCTL) & ~1u); p8(M_EXT, m8(M_EXT) & ~1u); KeStallExecutionProcessor(1000); }
    if (g_guarde) for (i = 0; i < 5; i++) Pon(DONDE[4 - i], g_era[4 - i]);
    if (g_m) { volatile UCHAR *v = g_m; WRITE_REGISTER_ULONG((volatile ULONG *)(v + 0x1000), 0); g_m = NULL; MmUnmapIoSpace((PVOID)v, 0x2000); }
    if (g_guarde && !g_luz) Pon(0x327D2004, 1u << 8);
    if (g_desvio != NADA) { Pmic(DESVIO, g_desvio); g_desvio = NADA; }
    if (g_33 != NADA) { Pmic(USB33, g_33); g_33 = NADA; }
    g_guarde = 0;
}
static u32 Prende(VOID)                                                  /* 0 = el puerto quedo de jefe */
{
    u32 i, k;
    if (!(Mira(0x327D0004) >> 12 & 1) || !(Mira(0x327D0138) >> 12 & 1) || (Mira(0x327D0010) & 0x300) || (Mira(0x323B005C) & 0x18) || (Mira(0x323B0070) & 1)) return 1;
    i = Pmic(USB33, NADA); k = Pmic(0x19EC, NADA); if (i == NADA || (k & 0xFF) != 0xD2) return 9;
    g_33 = i; Pmic(USB33, i & ~1u); Duerme(5);
    i = Pmic(DESVIO, NADA); if (i == NADA) { Suelta(); return 8; }
    g_desvio = i; Pmic(DESVIO, i | 0x4001);
    for (i = 0; i < 5; i++) g_era[i] = Mira(DONDE[i]);
    g_luz = Mira(0x327D0004) >> 8 & 1; g_guarde = 1;
    Pon(0x327D1004, 1u << 8); KeStallExecutionProcessor(20);
    if (!(Mira(0x327D0004) >> 8 & 1)) { Suelta(); return 2; }
    Pon(0x327D0204, g_era[0] | 1u << 24); Pon(0x323B0058, g_era[2] | 1u << 16 | 1u << 28); Pon(0x327D0208, g_era[1] | 1u << 30);
    Pon(0x327D0010, Mira(0x327D0010) | 0x300); Duerme(25); Pon(0x327D0010, Mira(0x327D0010) & ~0x300u); Duerme(10);
    if (Mira(0x327D0010) & 0x300) { Suelta(); return 3; }
    { PHYSICAL_ADDRESS p; p.QuadPart = 0x5FFF0000; g_m = (volatile UCHAR *)MmMapIoSpaceEx(p, 0x2000, PAGE_READWRITE | PAGE_NOCACHE); }
    if (!g_m) { Suelta(); return 4; }
    Pausa(TRUE); DP(0x1004, 8);                     /* para hablar por la puerta 0 el cargador tiene que estar quieto, como hace Linux en el T618 */
    Pon(0x327D0208, Mira(0x327D0208) & ~8u); Pon(0x323B0074, Mira(0x323B0074) | 6); Pon(0x323B0060, Mira(0x323B0060) | 0x18); Pon(0x323B0058, (Mira(0x323B0058) & ~0xFFFFu) | 0x200);
    p16(M_INTTXE, 0); p16(M_INTRXE, 0); p8(M_INTUSBE, 0); p8(M_TEST, 0); p8(M_POWER, g_lento ? 0 : 0x20);
    m8(M_INTUSB); Duerme(150);
    p8(M_DEVCTL, m8(M_DEVCTL) | 1); p8(M_EXT, m8(M_EXT) | 1); return 0;
}
