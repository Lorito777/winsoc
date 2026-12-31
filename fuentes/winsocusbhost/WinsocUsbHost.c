/*
  WINSOC - WinsocUsbHost.sys: el puerto USB de la Galaxy Tab A8 (Unisoc T618) para que lo use Windows con sus propios drivers.
  Aqui no se sabe que es un mouse ni una memoria: solo se llevan y se traen datos. Los hubs, mouse, teclados y discos los maneja Windows (usbhub3 por medio de UCX).
  Escrito leyendo musb_host.c, musb_core.c y sprd_musbhsdma.c del kernel de Samsung (GPL-2.0) y las cabeceras de UCX del WDK.
*/
#include <initguid.h>
#include <ntddk.h>
#include <wdf.h>
#include <usbiodef.h>
#include "ucx/ucxclass.h"
typedef ULONG u32; typedef UCHAR u8; typedef USHORT u16;
static VOID Duerme(u32 ms) { LARGE_INTEGER t; t.QuadPart = -(LONGLONG)ms * 10000; KeDelayExecutionThread(KernelMode, FALSE, &t); }
#include "musb.h"
#include "puerto.h"

/* ---------- engancharse a la pieza USB de Windows (Ucx 1.4). Lo normal es que esto lo haga una libreria de Microsoft; aqui va a mano ---------- */
typedef struct { u32 Size; PCWSTR Nombre; u32 Mayor, Menor, Build; PFN_UCXFUNC *Tabla; u32 Cuantas; PVOID Info; PVOID Bind, Unbind, Modulo; } CLASE;
C_ASSERT(sizeof(CLASE) == 0x50 && FIELD_OFFSET(CLASE, Tabla) == 0x20 && FIELD_OFFSET(CLASE, Info) == 0x30);
PFN_UCXFUNC UcxFunctions[UcxFunctionTableNumEntries]; PUCX_DRIVER_GLOBALS UcxDriverGlobals;
#pragma section(".kmdfclassbind$b", read, write)
__declspec(allocate(".kmdfclassbind$b")) __attribute__((used)) CLASE g_clase = { sizeof(CLASE), L"Ucx", 1, 4, 0, UcxFunctions, UcxFunctionTableNumEntries, &UcxDriverGlobals, NULL, NULL, NULL };

/* ---------- lo que hay ---------- */
#define LIMITE 3                                                         /* caidas seguidas antes de quedarse quieto. En pruebas 1, para todos 3 */
#define MAXDEV 24
#define NPAG 0x1000
typedef struct APA APA; typedef struct PUER PUER;
struct PUER {                                                            /* una puerta de un aparato ("endpoint") */
    volatile LONG refs; APA *d; WDFQUEUE cola; UCXENDPOINT ucx; BOOLEAN def, entra, muerta, corta, ocupa, avisa; u8 num, tipo, cada, k; u16 max; u32 gen;
    PUCHAR buf; u32 fis, tam, pedido; WDFREQUEST req; PURB urb; PUCHAR dat; u32 total, hecho, tramo; BOOLEAN cero, armado, cabe; u8 mult; u32 ram, np, ind, cuadro;      /* np, ind: paquetes de un pedido en vivo (sonido, video) */
};
struct APA { volatile LONG refs; UCXUSBDEVICE ucx; APARATO a; USB_DEVICE_PORT_PATH ruta; UCXUSBDEVICE tt; u32 ntt, gen, sitio; PUER *cero; };
typedef struct { APA *d; } APA_CTX; WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(APA_CTX, CApa)
typedef struct { PUER *p; } PUER_CTX; WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(PUER_CTX, CPuer)
typedef struct { PUER *p; } COLA_CTX; WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(COLA_CTX, CCola)
DRIVER_INITIALIZE DriverEntry;
static WDFDEVICE g_dev; static UCXCONTROLLER g_con; static UCXROOTHUB g_hub; static KSPIN_LOCK g_l; static KEVENT g_timbre; static PVOID g_hilo; static volatile LONG g_seguir, g_vivo, g_ido;
static WDFTIMER g_reloj; static KDPC g_ya; static BOOLEAN g_corre;
static PUER *g_hw[2][16]; static APA *g_apa[MAXDEV + 1]; static u32 g_gen, g_ramTot, g_st, g_ch, g_visto, g_modoCc = NADA, g_cc = NADA, g_da; static u32 g_usa[8]; static PCALLBACK_OBJECT g_aviso;
static volatile UCHAR *g_pag; static u32 g_fis; static volatile LONG g_ctl, g_llegan, g_salen, g_malos, g_raya; static u32 g_isoTarde, g_isoUrb, g_isoPaq; static volatile LONG g_isoSale, g_isoEntra;
static volatile LONG g_otra; static u32 g_inVac, g_inLargo, g_inCambia, g_inHueco[8], g_mira[8], g_inUlt; static LONGLONG g_miraT;      /* 3.5: para medir el microfono */
static PUER *g_ahora;                                                    /* la puerta 0 que esta hablando */
enum { T_ENABLE = 1, T_DISABLE, T_RESET, T_ADDRESS, T_CONFIG, T_EPRESET };
typedef struct { WDFREQUEST r; u8 que; } TAREA; static TAREA g_tar[64]; static u32 g_t0, g_t1; static volatile LONG g_reset, g_dormir;
static VOID Sigue(PUER *p); static VOID Vuelta(VOID);
static VOID Toma(PUER *p) { InterlockedIncrement(&p->refs); }
static VOID ApaDeja(APA *d) { if (!InterlockedDecrement(&d->refs)) ExFreePoolWithTag(d, 'UsWi'); }
static VOID Deja(PUER *p) { if (!InterlockedDecrement(&p->refs)) { ApaDeja(p->d); ExFreePoolWithTag(p, 'UsWi'); } }
#define NRAY 400
static u32 g_ray[NRAY]; static LONG g_rayPuesta;
static VOID Raya(u32 que, u32 v) { u32 i = (u32)InterlockedIncrement(&g_raya) - 1; g_ray[i % NRAY] = que << 24 | (v & 0xFFFFFF); }      /* las ultimas cosas que pasan, para entender un fallo. Sirve a cualquier hora: las escribe el hilo */
static VOID RayaGuarda(VOID) { LONG n = g_raya; if (n == g_rayPuesta) return; g_rayPuesta = n; Anota(L"R", n); if (n > NRAY) n = NRAY; RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocUsbHost\\Diag", L"Rayas", REG_BINARY, g_ray, n * 4); }
static VOID Limpia(PVOID v, u32 n) { ULONG_PTR a = (ULONG_PTR)v & ~63ull, e = (ULONG_PTR)v + n; __asm__ volatile("dsb sy" ::: "memory"); for (; a < e; a += 64) __asm__ volatile("dc civac, %0" :: "r"(a) : "memory"); __asm__ volatile("dsb sy" ::: "memory"); }

/* ---------- el cargador (DMA): siempre con el candado g_l puesto ---------- */
static VOID Cargador(PUER *p, u32 largo)
{
    u32 k = p->k, h = p->entra ? CANAL(k) : 0x1C00u + (k - 1) * 0x20, o = (p->entra ? 0x400 : 0) + (k - 1) * 0x40, c, r = PUERTA(k) + (p->entra ? 6 : 2);
    volatile ULONG *n = (volatile ULONG *)(g_pag + o);
    if (largo) { n[0] = p->fis; n[1] = 32u | largo << 16; n[2] = 1u | 4u; n[3] = 0; ORDEN_; }
    DP(h + 0x08, 1u << 2 | 1u << 5 | (p->entra ? 1u << 4 : 0) | 0x1Fu << 24);
    DP(h + 0x14, largo ? g_fis + o : p->fis);                           /* largo 0 = la lista ya esta armada al principio de la bandeja */
    DP(h + 0x18, 0); if (D(h) & 1u << 15) DP(h, 0); DP(h + 0x04, D(h + 0x04) | 1);
    c = m16(r);
    if (p->entra) { if (!(c & 1) && !(c & 0x20)) p16(r, 0x0800 | 0x2000 | 0x8000 | 0x4000 | 0x20 | (p->tipo == 3 ? 0x1000 : 0)); }
    else if ((c & 0xB400) != 0xB400) p16(r, 0x2000 | 0x8000 | 0x1000 | 0x0400);
}
/* En vivo: un paquete por cuadro (1 ms), y no se puede llegar tarde. De salida se arma una lista con todos los paquetes del pedido y el cargador los va soltando solo.
   De entrada va de a uno, porque hay que saber cuanto trajo cada uno. La memoria del chip es doble: mientras sale uno, ya esta el otro listo */
#define DATOS 0x1000u
/* Por un hub rapido, a un aparato de velocidad completa le caben 188 bytes por milisegundo en un solo viaje. Con mas, este chip parte el paquete y se demora dos milisegundos (medido).
   48000 Hz estereo de 16 bits son 192. Se pasan 48 muestras a 47 con una curva suave (Catmull-Rom): dura el mismo milisegundo, y el aparato se acomoda al ritmo de lo que le llega */
static VOID Encoge(SHORT *o, const SHORT *b, u32 n, u32 t)               /* n = muestras de todo el pedido, t = donde empieza este paquete */
{
    u32 j, c; for (j = 0; j < 47; j++) for (c = 0; c < 2; c++) {
#define M(d) ((LONGLONG)b[2 * ((LONG)(t + j) + (d) < 0 ? 0 : t + j + (d) >= n ? n - 1 : t + j + (d)) + c])
        LONGLONG a = M(-1), e = M(0), f = M(1), g = M(2), q = j, v;
        v = (2 * e * 103823 + (f - a) * q * 2209 + (2 * a - 5 * e + 4 * f - g) * q * q * 47 + (3 * e - a - 3 * f + g) * q * q * q) / 207646;
        o[2 * j + c] = (SHORT)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
#undef M
    }
}
static VOID EnVivo(PUER *p)
{
    struct _URB_ISOCH_TRANSFER *u = &p->urb->UrbIsochronousTransfer; volatile ULONG *n = (volatile ULONG *)p->buf; u32 i, k = 0, d = DATOS, a, l, e;
    if (p->entra) { if (!p->armado) { p->tramo = (p->max * p->mult + 63) & ~63u; Limpia(p->buf, p->tramo); p->armado = TRUE; Cargador(p, p->max * p->mult); } p->cuadro = m16(M_FRAME); return; }
    for (i = p->ind; i < p->np && k < 250; i++) {
        a = u->IsoPacket[i].Offset; e = i + 1 < p->np ? u->IsoPacket[i + 1].Offset : p->total; if (a > p->total || e > p->total || e < a) break;
        l = e - a; if (p->cabe && l == 192) { if (d + 192 > p->pedido) break; Encoge((SHORT *)(p->buf + d), (const SHORT *)p->dat, p->total / 4, a / 4); l = 188; goto puesto; }
        if (l > (u32)p->max * p->mult) l = p->max * p->mult; if (!l) continue;
        if (d + l > p->pedido) break;
        RtlCopyMemory(p->buf + d, p->dat + a, l);
puesto:
        n[4 * k] = p->fis + d; n[4 * k + 1] = 32u | l << 16; n[4 * k + 2] = l < p->max ? 2u : 0; n[4 * k + 3] = 0; k++; d += (l + 63) & ~63u;
    }
    p->ind = i; if (!k) { p->ind = p->np; p->cero = TRUE; return; }
    n[4 * k - 2] = 1u | 4u; Limpia(p->buf, k * 16); Limpia(p->buf + DATOS, d - DATOS); Cargador(p, 0);
}
static VOID Tramo(PUER *p)                                               /* el siguiente pedazo de lo que pidieron */
{
    u32 n = p->total - p->hecho;
    p->cero = FALSE; if (p->tipo == 1) { EnVivo(p); return; }
    if (p->entra) {
        if (n > p->tam) n = p->tam;
        n = n ? (n + p->max - 1) / p->max * p->max : p->max;
        p->tramo = n; Limpia(p->buf, n);
    } else {
        if (!n) { u32 r = PUERTA(p->k) + 2; p->tramo = 0; p->cero = TRUE; p16(r, 0x2000 | 0x0400); p16(r, 0x2000); p16(r, 0x2000 | 1); return; }
        if (n > p->tam) n = p->tam;
        p->tramo = n; RtlCopyMemory(p->buf, p->dat + p->hecho, n); Limpia(p->buf, n);
    }
    Cargador(p, n);
}
static VOID Aborta(PUER *p)
{
    u32 r, i; p->armado = FALSE; if (!p->k || p->gen != g_gen || !g_m) return;
    ParaCanal(p->k, !p->entra); r = PUERTA(p->k) + (p->entra ? 6 : 2);
    if (p->entra) for (i = 0; i < 3 && m16(r) & 1; i++) p16(r, 0x10 | 1); else for (i = 0; i < 3 && m16(r) & 3; i++) p16(r, 0x2000 | 0x08);
}
static u32 Hay(u32 tipo) { u32 i; for (i = 1; i < 16; i++) { PUER *a = g_hw[0][i], *b = g_hw[1][i]; if (a && a->req && (!tipo || a->tipo == tipo)) return TRUE; if (b && b->req && (!tipo || b->tipo == tipo)) return TRUE; } return FALSE; }
static LONGLONG Cada(VOID) { return WDF_REL_TIMEOUT_IN_US(Hay(1) ? 500 : Hay(2) ? 1000 : 4000); }      /* cada cuanto se mira: sonido, discos, o mouse */
/* 0 = sigue andando, 1 = termino. *st = como */
static u32 Revisa(PUER *p, USBD_STATUS *st)
{
    u32 r = PUERTA(p->k) + (p->entra ? 6 : 2), c = m16(r), h = p->entra ? CANAL(p->k) : 0x1C00u + (p->k - 1) * 0x20, n, q; *st = USBD_STATUS_SUCCESS;
    if (c & (p->entra ? 0x44 : 0x24)) { *st = c & (p->entra ? 0x40 : 0x20) ? USBD_STATUS_STALL_PID : USBD_STATUS_XACT_ERROR; Aborta(p); return 1; }
    if (p->tipo == 1) {
        struct _URB_ISOCH_TRANSFER *u = &p->urb->UrbIsochronousTransfer; BOOLEAN ya = (D(h + 0x08) >> 18) & 1;
        if (!p->entra) { if (!p->cero && !ya) return 0; DP(h + 0x08, 0x1Fu << 24); if (!(c & 3)) g_isoTarde++; if (p->ind < p->np) { EnVivo(p); return 0; } p->hecho = p->total; return 1; }
        if (!ya && ((m16(M_FRAME) - p->cuadro) & 0x7FF) < 4) return 0;
        { u32 f = m16(M_FRAME) & 0x7FF, x = (f - g_inUlt) & 0x7FF; g_inUlt = f; g_inHueco[x > 7 ? 7 : x]++; if (!ya) g_inVac++; }
        n = 0; if (ya) { n = D(h + 0x10) >> 16; q = p->max * p->mult; n = n <= q ? q - n : 0; if (n != g_inLargo) { g_inCambia++; g_inLargo = n; } DP(h + 0x08, 0x1Fu << 24); p->armado = FALSE; Limpia(p->buf, n); }
        q = u->IsoPacket[p->ind].Offset; if (q >= p->total) n = 0; else if (n > p->total - q) n = p->total - q;
        if (n) RtlCopyMemory(p->dat + q, p->buf, n); u->IsoPacket[p->ind].Length = n; u->IsoPacket[p->ind].Status = USBD_STATUS_SUCCESS; p->hecho += n;
        g_otra = TRUE; if (++p->ind < p->np) { EnVivo(p); return 0; } return 1;
    }
    if (p->cero) return !(c & 3);
    if (!(D(h + 0x08) & 1u << 18)) return 0;
    if (!p->entra) { if (c & 3) return 0; DP(h + 0x08, 0x1Fu << 24); p->hecho += p->tramo; if (p->hecho < p->total) { Tramo(p); return 0; } return 1; }
    n = D(h + 0x10) >> 16; n = n <= p->tramo ? p->tramo - n : 0; q = p->total - p->hecho; DP(h + 0x08, 0x1Fu << 24);
    Limpia(p->buf, n); if (q > n) q = n; if (q) RtlCopyMemory(p->dat + p->hecho, p->buf, q); p->hecho += q;
    if (n > q) { *st = USBD_STATUS_BABBLE_DETECTED; return 1; }
    if (n < p->tramo || p->hecho >= p->total) return 1;
    Tramo(p); return 0;
}
static VOID Acaba(WDFREQUEST r, PURB u, u32 n, USBD_STATUS st)
{
    u->UrbHeader.Status = st; u->UrbBulkOrInterruptTransfer.TransferBufferLength = n;
    WdfRequestComplete(r, st == USBD_STATUS_SUCCESS ? STATUS_SUCCESS : st == USBD_STATUS_CANCELED ? STATUS_CANCELLED : st == USBD_STATUS_DEVICE_GONE ? STATUS_NO_SUCH_DEVICE : STATUS_UNSUCCESSFUL);
}
static u32 Cuadro(VOID)                                                  /* el chip cuenta hasta 2047; Windows quiere un numero que siga de largo. Con el candado puesto */
{
    u32 t = (u32)(KeQueryInterruptTime() / 10000), f, v; if (!g_m || !g_vivo) return t;
    f = m16(M_FRAME) & 0x7FF; v = (t & ~0x7FFu) | f; if (v + 1024 < t) v += 2048; else if (v > t + 1024) v -= 2048; return v;
}
static VOID SeFue(VOID) { if (InterlockedExchange(&g_vivo, 0)) { InterlockedExchange(&g_ido, 1); KeSetEvent(&g_timbre, 0, FALSE); } }      /* lo desconectaron */
static VOID Arranca(BOOLEAN ya)                                          /* con el candado: que alguien vuelva a mirar */
{
    if (ya) KeInsertQueueDpc(&g_ya, NULL, NULL);
    else if (!g_corre) { g_corre = TRUE; WdfTimerStart(g_reloj, Cada()); }
}
static u32 Pasada(VOID)                                                  /* mira todas las puertas una vez. Contesta cuantas cosas terminaron */
{
    struct { PUER *p; WDFREQUEST r; PURB u; u32 n; USBD_STATUS s; } l[30]; u32 n = 0, i, j; KIRQL q;
    KeAcquireSpinLock(&g_l, &q);
    { LARGE_INTEGER hz, a = KeQueryPerformanceCounter(&hz); u32 x = (u32)((a.QuadPart - g_miraT) * 2500 / hz.QuadPart); if (g_miraT) g_mira[x > 7 ? 7 : x]++; g_miraT = a.QuadPart; }      /* cada cuanto se mira, de a 0,4 ms */
    if (g_vivo && g_m && !g_dormir && (m8(M_INTUSB) & 0x20 || !(m8(M_DEVCTL) & 0x60))) SeFue();
    for (i = 1; i < 16; i++) for (j = 0; j < 2; j++) {
        PUER *p = g_hw[j][i]; USBD_STATUS s = USBD_STATUS_DEVICE_GONE;
        if (!p || !p->req || (g_vivo && p->gen == g_gen && !Revisa(p, &s))) continue;
        l[n].p = p; l[n].r = p->req; l[n].u = p->urb; l[n].n = p->hecho; l[n++].s = s; p->req = NULL; Toma(p);
        if (p->tipo == 1) { if (j) g_isoEntra++; else g_isoSale++; } else if (j) g_llegan++; else g_salen++; if (s) g_malos++;
    }
    KeReleaseSpinLock(&g_l, q);
    for (i = 0; i < n; i++) {
        if (l[i].p->tipo == 1) { if (l[i].s) l[i].n = 0; KeAcquireSpinLock(&g_l, &q); l[i].p->ocupa = FALSE; KeReleaseSpinLock(&g_l, q); Sigue(l[i].p); if (WdfRequestUnmarkCancelable(l[i].r) != STATUS_CANCELLED) Acaba(l[i].r, l[i].u, l[i].n, l[i].s); Deja(l[i].p); continue; }      /* en vivo: primero sale el siguiente, despues se avisa */
        if (WdfRequestUnmarkCancelable(l[i].r) != STATUS_CANCELLED) Acaba(l[i].r, l[i].u, l[i].n, l[i].s);
        KeAcquireSpinLock(&g_l, &q); l[i].p->ocupa = FALSE; KeReleaseSpinLock(&g_l, q);
        Sigue(l[i].p); Deja(l[i].p);
    }
    return n;
}
static VOID Vuelta(VOID)
{
    u32 t = 0, quieto = 0; KIRQL q;
    /* 3.6: el reloj da vueltas de 1 ms y un pelito, y el microfono manda uno cada 1 ms justo: si se saca de a uno por vuelta, se va atrasando
       hasta que se pierde uno (unos 16 por segundo, suena robotico). Entonces, despues de sacar uno se mira otra vez si ya habia otro esperando */
    for (; t < 4; t++) { g_otra = FALSE; Pasada(); if (!g_otra) break; KeStallExecutionProcessor(20); }
    t = 0;
    for (;;) { if (Pasada()) quieto = 0; if (t >= 60 || quieto >= 12 || !Hay(2)) break; KeStallExecutionProcessor(5); t++; quieto++; }      /* con discos se espera un poquito aqui: las respuestas cortas llegan en microsegundos */
    KeAcquireSpinLock(&g_l, &q);
    if (Hay(0) && g_seguir) { g_corre = TRUE; WdfTimerStart(g_reloj, Cada()); } else g_corre = FALSE;
    KeReleaseSpinLock(&g_l, q);
}
static VOID Tic(WDFTIMER t) { UNREFERENCED_PARAMETER(t); Vuelta(); }
static VOID Ya(PKDPC d, PVOID a, PVOID b, PVOID c) { UNREFERENCED_PARAMETER(d); UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(b); UNREFERENCED_PARAMETER(c); Vuelta(); }
static VOID Cancela(WDFREQUEST r)
{
    PUER *p = CCola(WdfRequestGetIoQueue(r))->p; WDF_REQUEST_PARAMETERS w; PURB u; KIRQL q; BOOLEAN mia;
    Toma(p); WDF_REQUEST_PARAMETERS_INIT(&w); WdfRequestGetParameters(r, &w); u = (PURB)w.Parameters.Others.Arg1;
    KeAcquireSpinLock(&g_l, &q); mia = p->req == r; if (mia) { Aborta(p); p->req = NULL; p->ocupa = FALSE; } KeReleaseSpinLock(&g_l, q);
    Acaba(r, u, mia ? p->hecho : 0, USBD_STATUS_CANCELED);
    if (mia) Sigue(p);
    Deja(p);
}
static VOID Sigue(PUER *p)                                               /* si la puerta esta libre y hay algo en la fila, lo arranca */
{
    KIRQL q; WDFREQUEST r; WDF_REQUEST_PARAMETERS w; PURB u; NTSTATUS s; USBD_STATUS e; PUCHAR d; u32 n;
    if (p->def) { KeSetEvent(&g_timbre, 0, FALSE); return; }             /* la puerta 0 la atiende el hilo */
    for (;;) {
        KeAcquireSpinLock(&g_l, &q);
        if (p->ocupa) { p->avisa = TRUE; KeReleaseSpinLock(&g_l, q); return; }
        if (p->muerta || !p->k || p->gen != g_gen || !g_vivo) { KeReleaseSpinLock(&g_l, q); return; }      /* lo que haya en la fila lo cancela Windows cuando se entere */
        p->ocupa = TRUE; p->avisa = FALSE; KeReleaseSpinLock(&g_l, q);
        s = WdfIoQueueRetrieveNextRequest(p->cola, &r);
        if (!NT_SUCCESS(s)) {
            KeAcquireSpinLock(&g_l, &q); p->ocupa = FALSE; if (!p->avisa) { KeReleaseSpinLock(&g_l, q); return; } KeReleaseSpinLock(&g_l, q); continue;
        }
        WDF_REQUEST_PARAMETERS_INIT(&w); WdfRequestGetParameters(r, &w); u = (PURB)w.Parameters.Others.Arg1; e = USBD_STATUS_SUCCESS; d = NULL; n = 0;
        if (w.Parameters.DeviceIoControl.IoControlCode != IOCTL_INTERNAL_USB_SUBMIT_URB || !u) { WdfRequestComplete(r, STATUS_NOT_SUPPORTED); goto otra; }
        if (u->UrbHeader.Function != (p->tipo == 1 ? URB_FUNCTION_ISOCH_TRANSFER : URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER)) e = USBD_STATUS_NOT_SUPPORTED;
        else {
            n = u->UrbBulkOrInterruptTransfer.TransferBufferLength;
            if (n) { d = u->UrbBulkOrInterruptTransfer.TransferBufferMDL ? MmGetSystemAddressForMdlSafe(u->UrbBulkOrInterruptTransfer.TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute) : u->UrbBulkOrInterruptTransfer.TransferBuffer; if (!d) e = USBD_STATUS_INSUFFICIENT_RESOURCES; }
        }
        if (e) { Acaba(r, u, 0, e); goto otra; }
        KeAcquireSpinLock(&g_l, &q);
        if (p->muerta || !p->k || p->gen != g_gen || !g_vivo) { p->ocupa = FALSE; KeReleaseSpinLock(&g_l, q); Acaba(r, u, 0, USBD_STATUS_DEVICE_GONE); return; }
        p->req = r; p->urb = u; p->dat = d; p->total = n; p->hecho = 0; p->ind = p->np = 0;
        if (p->tipo == 1) { p->np = u->UrbIsochronousTransfer.NumberOfPackets; u->UrbIsochronousTransfer.ErrorCount = 0; u->UrbIsochronousTransfer.StartFrame = Cuadro() + 1; g_isoUrb = p->np << 16 | (n & 0xFFFF); g_isoPaq = (u32)p->k << 24 | (u32)p->cada << 16 | p->max; }
        s = WdfRequestMarkCancelableEx(r, Cancela);
        if (!NT_SUCCESS(s)) { p->req = NULL; KeReleaseSpinLock(&g_l, q); Acaba(r, u, 0, USBD_STATUS_CANCELED); goto otra; }
        Tramo(p); Arranca(p->tipo != 3); KeReleaseSpinLock(&g_l, q); return;
otra:
        KeAcquireSpinLock(&g_l, &q); p->ocupa = FALSE; KeReleaseSpinLock(&g_l, q);
    }
}

/* ---------- puertas de verdad del controlador: 15 de entrada y 15 de salida, y la memoria para sus bandejas ---------- */
static u32 RamPide(u32 n)                                                /* en pedazos de 64 bytes. 0 = no hay */
{
    u32 i, j, t = g_ramTot / 64; if (t > 256) t = 256;
    for (i = 1; i + n <= t; i++) { for (j = 0; j < n && !(g_usa[(i + j) / 32] >> ((i + j) % 32) & 1); j++) ; if (j == n) { for (j = 0; j < n; j++) g_usa[(i + j) / 32] |= 1u << ((i + j) % 32); return i; } i += j; }
    return 0;
}
static VOID RamDeja(u32 i, u32 n) { for (; n; n--, i++) g_usa[i / 32] &= ~(1u << (i % 32)); }
static u32 Trozos(u32 max) { u32 z = 64; while (z < max) z <<= 1; return z / 64; }
static u32 g_ramde[2][16];
static PUER *PuerDe(UCXENDPOINT e) { return CPuer(e)->p; }
static VOID Apaga(PUER *p)
{
    KIRQL q; u32 k; WDFREQUEST r = NULL; PUCHAR b;
    KeAcquireSpinLock(&g_l, &q); k = p->k; if (k) { Aborta(p); r = p->req; p->req = NULL; g_hw[p->entra][k] = NULL; if (p->gen == g_gen && g_ramde[p->entra][k]) RamDeja(g_ramde[p->entra][k], p->ram); g_ramde[p->entra][k] = 0; p->k = 0; p->ocupa = FALSE; }
    b = p->buf; p->buf = NULL; KeReleaseSpinLock(&g_l, q);
    if (r && WdfRequestUnmarkCancelable(r) != STATUS_CANCELLED) Acaba(r, p->urb, 0, USBD_STATUS_CANCELED);
    if (b) MmFreeContiguousMemorySpecifyCache(b, p->pedido, MmCached);
}
static ULONG Parametro(PCWSTR n, BOOLEAN pone, ULONG v);
static BOOLEAN Enciende(PUER *p)
{
    u32 k, z = Trozos(p->max), sz = 0, b, t; KIRQL q; APARATO *a = &p->d->a; PHYSICAL_ADDRESS lo, hi, lim; u32 pide = p->tipo != 3 ? 0xFC00 : 0x1000; BOOLEAN doble = p->tipo == 1;
    if (p->k) return TRUE;
    if (p->tipo == 1) {
        z = Trozos(p->max * p->mult);
        if (p->d->a.hub && p->d->a.vel == 2 && !p->entra && p->max == 192) { p->max = 188; p->cabe = TRUE; }      /* ver Encoge */
        z = Trozos(p->max * p->mult);
    }
    if (!g_vivo || !g_m) return FALSE;
    lo.QuadPart = 0; hi.QuadPart = 0xFFFFFFFF; lim.QuadPart = 0x10000000;
    for (; !p->buf && pide >= 0x1000; pide = pide == 0xFC00 ? 0x4000 : pide / 4) { p->tam = p->pedido = pide; p->buf = MmAllocateContiguousMemorySpecifyCache(pide, lo, hi, lim, MmCached); }
    if (!p->buf) return FALSE;
    p->tam = p->tam / p->max * p->max; p->fis = (u32)MmGetPhysicalAddress(p->buf).QuadPart;
    KeAcquireSpinLock(&g_l, &q);
    for (k = 1; k < 16 && g_hw[p->entra][k]; k++) ;
    p->ram = doble ? z * 2 : z; b = k < 16 ? RamPide(p->ram) : 0;
    if (!b) { PUCHAR x = p->buf; p->buf = NULL; KeReleaseSpinLock(&g_l, q); MmFreeContiguousMemorySpecifyCache(x, p->pedido, MmCached); return FALSE; }
    g_ramde[p->entra][k] = b; for (t = z * 8; t > 1; t >>= 1) sz++;      /* 0 = 8 bytes, 3 = 64, 6 = 512 */
    p8(M_INDEX, k); p8(p->entra ? 0x63 : 0x62, sz | (doble ? 0x10 : 0)); p16(p->entra ? 0x66 : 0x64, b * 8); p8(M_INDEX, 0);
    t = 0x80 + 8 * k + (p->entra ? 4 : 0); p8(t, a->dir); p8(t + 2, a->hub); p8(t + 3, a->puerto);
    t = PUERTA(k); p16(t + (p->entra ? 4 : 0), p->max | (u32)(p->mult - 1) << 11); p8(t + (p->entra ? 0x0C : 0x0A), (u32)a->vel << 6 | (u32)p->tipo << 4 | p->num); p8(t + (p->entra ? 0x0D : 0x0B), p->tipo != 2 ? (p->cada ? p->cada : 1) : 0);
    p->k = (u8)k; p->gen = g_gen; ParaCanal(k, !p->entra);
    if (p->entra) { if (m16(t + 6) & 1) p16(t + 6, 0x10); p16(t + 6, 0x80); } else { if (m16(t + 2) & 3) p16(t + 2, 0x2000 | 0x08); p16(t + 2, 0x2000 | 0x40); }
    g_hw[p->entra][k] = p; KeReleaseSpinLock(&g_l, q);
    return TRUE;
}
static VOID Desatasca(PUER *p, BOOLEAN toggle)                           /* despues de un "no puedo" del aparato: se empieza limpio */
{
    KIRQL q; u32 r; KeAcquireSpinLock(&g_l, &q);
    if (p->k && p->gen == g_gen && g_m && !p->req && toggle) { r = PUERTA(p->k) + (p->entra ? 6 : 2); Aborta(p); p16(r, p->entra ? 0x80 : 0x2000 | 0x40); }
    KeReleaseSpinLock(&g_l, q);
}

/* ---------- lo que Windows pide sobre cada aparato. Unas cosas se demoran, asi que van a una fila que atiende el hilo ---------- */
static PVOID Arg(WDFREQUEST r) { WDF_REQUEST_PARAMETERS w; WDF_REQUEST_PARAMETERS_INIT(&w); WdfRequestGetParameters(r, &w); return w.Parameters.Others.Arg1; }
static VOID Quita(APA *d) { KIRQL q; u32 i; PUER *p; KeAcquireSpinLock(&g_l, &q); i = d->sitio; p = d->cero; if (i) g_apa[i] = NULL; d->sitio = 0; d->cero = NULL; if (p) p->muerta = TRUE; KeReleaseSpinLock(&g_l, q); Raya(2, i); if (p) Deja(p); if (i) ApaDeja(d); }
static VOID Encola(WDFREQUEST r, u8 que)
{
    KIRQL q; KeAcquireSpinLock(&g_l, &q);
    if (!g_seguir || g_t1 - g_t0 >= 64) { KeReleaseSpinLock(&g_l, q); if (que == T_DISABLE) Quita(CApa(((USBDEVICE_MGMT_HEADER *)Arg(r))->UsbDevice)->d); WdfRequestComplete(r, que == T_DISABLE ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY); return; }
    g_tar[g_t1 & 63].r = r; g_tar[g_t1 & 63].que = que; g_t1++; KeReleaseSpinLock(&g_l, q); KeSetEvent(&g_timbre, 0, FALSE);
}
static VOID UEnable(UCXCONTROLLER c, WDFREQUEST r) { UNREFERENCED_PARAMETER(c); Encola(r, T_ENABLE); }
static VOID UDisable(UCXCONTROLLER c, WDFREQUEST r) { UNREFERENCED_PARAMETER(c); Encola(r, T_DISABLE); }
static VOID UReset(UCXCONTROLLER c, WDFREQUEST r) { UNREFERENCED_PARAMETER(c); Encola(r, T_RESET); }
static VOID UAddress(UCXCONTROLLER c, WDFREQUEST r) { UNREFERENCED_PARAMETER(c); Encola(r, T_ADDRESS); }
static VOID UConfig(UCXCONTROLLER c, WDFREQUEST r) { UNREFERENCED_PARAMETER(c); Encola(r, T_CONFIG); }
static VOID UUpdate(UCXCONTROLLER c, WDFREQUEST r) { UNREFERENCED_PARAMETER(c); WdfRequestComplete(r, STATUS_SUCCESS); }
static VOID UHub(UCXCONTROLLER c, WDFREQUEST r) { USBDEVICE_HUB_INFO *h = Arg(r); UNREFERENCED_PARAMETER(c); CApa(h->UsbDevice)->d->ntt = h->NumberOfTTs; WdfRequestComplete(r, STATUS_SUCCESS); }
static u32 LaDir(APA *d)                                                 /* le pone numero al aparato */
{
    u32 r, i;
    if (!g_vivo || d->gen != g_gen) return 0xEE;
    for (i = 0; i < 3; i++) { d->a.dir = 0; r = Control(&d->a, 0, 5, d->sitio, 0, NULL, 0, NULL, 500); if (!r) { Duerme(10); d->a.dir = (u8)d->sitio; return 0; } if (!g_vivo) break; Duerme(20); }
    return r;
}
static VOID Tareas(VOID)
{
    for (;;) {
        TAREA t; KIRQL q; NTSTATUS s = STATUS_SUCCESS; u32 i; USBDEVICE_MGMT_HEADER *h; APA *d; PUER *p;
        KeAcquireSpinLock(&g_l, &q); if (g_t0 == g_t1) { KeReleaseSpinLock(&g_l, q); return; } t = g_tar[g_t0++ & 63]; KeReleaseSpinLock(&g_l, q);
        h = Arg(t.r); d = CApa(h->UsbDevice)->d;
        switch (t.que) {
        case T_ENABLE:
            p = PuerDe(((USBDEVICE_ENABLE *)h)->DefaultEndpoint);
            for (i = 1; i <= MAXDEV && g_apa[i]; i++) ;
            if (i > MAXDEV) { ((USBDEVICE_ENABLE *)h)->FailureFlags.InsufficientHardwareResourcesForDevice = 1; s = STATUS_INSUFFICIENT_RESOURCES; break; }
            KeAcquireSpinLock(&g_l, &q); d->sitio = i; d->gen = g_gen; d->cero = p; p->gen = g_gen; p->muerta = FALSE; g_apa[i] = d; KeReleaseSpinLock(&g_l, q);
            InterlockedIncrement(&d->refs); Toma(p); Raya(1, i << 16 | (u32)d->a.vel << 8 | d->a.max0); break;
        case T_DISABLE:
            Quita(d); break;
        case T_RESET: { USBDEVICE_RESET *x = (USBDEVICE_RESET *)h; for (i = 0; i < x->EndpointsToDisableCount; i++) Apaga(PuerDe(x->EndpointsToDisable[i])); d->a.dir = 0; if (g_vivo) d->gen = g_gen; if (d->cero) d->cero->gen = d->gen; Raya(3, d->sitio); break; }
        case T_ADDRESS: i = LaDir(d); Raya(4, d->sitio << 16 | i << 8 | (g_csr0 & 0xFF)); if (i) s = STATUS_UNSUCCESSFUL; else ((USBDEVICE_ADDRESS *)h)->Address = d->sitio; break;
        case T_CONFIG: {
            ENDPOINTS_CONFIGURE *x = (ENDPOINTS_CONFIGURE *)h;
            for (i = 0; i < x->EndpointsToDisableCount; i++) Apaga(PuerDe(x->EndpointsToDisable[i]));
            for (i = 0; i < x->EndpointsToEnableCount; i++) {
                p = PuerDe(x->EndpointsToEnable[i]); if (Enciende(p)) { Raya(5, (u32)p->k << 16 | (u32)(p->num | p->entra << 7) << 8 | p->tipo); continue; }
                Raya(6, p->max); while (i--) Apaga(PuerDe(x->EndpointsToEnable[i])); x->FailureFlags.InsufficientHardwareResourcesForEndpoints = 1; s = STATUS_INSUFFICIENT_RESOURCES; break;
            }
            break; }
        case T_EPRESET: { ENDPOINT_RESET *x = (ENDPOINT_RESET *)h; Desatasca(PuerDe(x->Endpoint), !(x->Flags & FlagEndpointResetPreserveTransferState)); break; }
        }
        WdfRequestComplete(t.r, s);
    }
}

/* ---------- las preguntas por la puerta 0 (control) ---------- */
static BOOLEAN Corta(VOID) { return !g_vivo || (g_ahora && g_ahora->corta); }
static u32 Controles(VOID)
{
    u32 i, hechas = 0; WDFREQUEST r;
    for (i = 1; i <= MAXDEV; i++) {
        APA *d = g_apa[i]; PUER *p = d ? d->cero : NULL; WDF_REQUEST_PARAMETERS w; PURB u; u32 e, n, vino = 0, ms; PUCHAR b; USBD_STATUS st = USBD_STATUS_SUCCESS;
        if (!p || !NT_SUCCESS(WdfIoQueueRetrieveNextRequest(p->cola, &r))) continue;
        hechas++; WDF_REQUEST_PARAMETERS_INIT(&w); WdfRequestGetParameters(r, &w); u = (PURB)w.Parameters.Others.Arg1;
        if (w.Parameters.DeviceIoControl.IoControlCode != IOCTL_INTERNAL_USB_SUBMIT_URB || !u) { WdfRequestComplete(r, STATUS_NOT_SUPPORTED); continue; }
        n = u->UrbControlTransferEx.TransferBufferLength; ms = u->UrbHeader.Function == URB_FUNCTION_CONTROL_TRANSFER_EX && u->UrbControlTransferEx.Timeout ? u->UrbControlTransferEx.Timeout : 5000; if (ms > 10000) ms = 10000;
        b = !n ? NULL : u->UrbControlTransferEx.TransferBufferMDL ? MmGetSystemAddressForMdlSafe(u->UrbControlTransferEx.TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute) : u->UrbControlTransferEx.TransferBuffer;
        if (n && !b) st = USBD_STATUS_INSUFFICIENT_RESOURCES;
        else if (!g_vivo || d->gen != g_gen) st = USBD_STATUS_DEVICE_GONE;
        else {
            UCHAR *z = u->UrbControlTransferEx.SetupPacket; u32 l = z[6] | z[7] << 8; if (l > n) l = n;
            g_ahora = p; g_ctl++;
            e = Control(&d->a, z[0], z[1], z[2] | z[3] << 8, z[4] | z[5] << 8, b, l, &vino, ms);
            g_ahora = NULL; if (e || g_ctl < 40) Raya(e ? 8 : 7, i << 20 | (u32)z[1] << 12 | (e & 0xFF) << 4 | (l & 15));
            if (e) st = p->corta ? USBD_STATUS_CANCELED : !g_vivo ? USBD_STATUS_DEVICE_GONE : (e & 15) == 2 ? USBD_STATUS_STALL_PID : (e & 15) == 3 ? USBD_STATUS_XACT_ERROR : USBD_STATUS_TIMEOUT;
        }
        u->UrbHeader.Status = st; u->UrbControlTransferEx.TransferBufferLength = vino;
        WdfRequestComplete(r, st == USBD_STATUS_SUCCESS ? STATUS_SUCCESS : st == USBD_STATUS_CANCELED ? STATUS_CANCELLED : st == USBD_STATUS_TIMEOUT ? STATUS_IO_TIMEOUT : st == USBD_STATUS_DEVICE_GONE ? STATUS_NO_SUCH_DEVICE : STATUS_UNSUCCESSFUL);
    }
    return hechas;
}

/* ---------- las puertas, vistas por Windows ---------- */
static VOID YaPurgo(WDFQUEUE c, WDFCONTEXT x) { PUER *p = CCola(c)->p; UNREFERENCED_PARAMETER(x); UcxEndpointPurgeComplete(p->ucx); }
static VOID YaAborto(WDFQUEUE c, WDFCONTEXT x) { PUER *p = CCola(c)->p; UNREFERENCED_PARAMETER(x); UcxEndpointAbortComplete(p->ucx); }
static VOID EPurge(UCXCONTROLLER c, UCXENDPOINT e) { PUER *p = PuerDe(e); UNREFERENCED_PARAMETER(c); p->corta = TRUE; WdfIoQueuePurge(p->cola, YaPurgo, p); }
static VOID EAbort(UCXCONTROLLER c, UCXENDPOINT e) { PUER *p = PuerDe(e); UNREFERENCED_PARAMETER(c); p->corta = TRUE; WdfIoQueueStopAndPurge(p->cola, YaAborto, p); }
static VOID EStart(UCXCONTROLLER c, UCXENDPOINT e) { PUER *p = PuerDe(e); UNREFERENCED_PARAMETER(c); p->corta = FALSE; WdfIoQueueStart(p->cola); Sigue(p); }
static VOID EReset(UCXCONTROLLER c, UCXENDPOINT e, WDFREQUEST r) { UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(e); Encola(r, T_EPRESET); }
static VOID EOk(UCXENDPOINT e) { UNREFERENCED_PARAMETER(e); }
static NTSTATUS EStream(UCXENDPOINT e, ULONG n, PUCXSSTREAMS_INIT i) { UNREFERENCED_PARAMETER(e); UNREFERENCED_PARAMETER(n); UNREFERENCED_PARAMETER(i); return STATUS_NOT_SUPPORTED; }
static VOID EStreamSi(UCXENDPOINT e, UCXSSTREAMS s, WDFREQUEST r) { UNREFERENCED_PARAMETER(e); UNREFERENCED_PARAMETER(s); WdfRequestComplete(r, STATUS_NOT_SUPPORTED); }
static VOID EUpdate(UCXCONTROLLER c, WDFREQUEST r) { DEFAULT_ENDPOINT_UPDATE *x = Arg(r); PUER *p = PuerDe(x->DefaultEndpoint); UNREFERENCED_PARAMETER(c); p->max = (u16)x->MaxPacketSize; p->d->a.max0 = (u8)x->MaxPacketSize; WdfRequestComplete(r, STATUS_SUCCESS); }
static VOID Aviso(WDFQUEUE c, WDFCONTEXT x) { UNREFERENCED_PARAMETER(c); Sigue((PUER *)x); }
static VOID PuerMuere(WDFOBJECT o) { PUER *p = CPuer(o)->p; if (p) { Apaga(p); p->muerta = TRUE; CPuer(o)->p = NULL; Deja(p); } }
static VOID ColaMuere(WDFOBJECT o) { PUER *p = CCola(o)->p; if (p) { p->muerta = TRUE; Deja(p); } }
static NTSTATUS Hace(UCXUSBDEVICE u, PUCXENDPOINT_INIT ini, PUSB_ENDPOINT_DESCRIPTOR e, u32 max)
{
    NTSTATUS s; WDF_OBJECT_ATTRIBUTES a; WDF_IO_QUEUE_CONFIG c; UCXENDPOINT x; PUER *p = ExAllocatePoolZero(NonPagedPoolNx, sizeof *p, 'UsWi');
    if (!p) return STATUS_INSUFFICIENT_RESOURCES;
    p->refs = 1; p->d = CApa(u)->d; InterlockedIncrement(&p->d->refs); p->def = !e; p->max = (u16)max;
    if (e) { p->num = e->bEndpointAddress & 15; p->entra = e->bEndpointAddress >> 7; p->tipo = e->bmAttributes & 3; p->cada = e->bInterval; p->max = e->wMaxPacketSize & 0x7FF; if (!p->max) p->max = 8; p->mult = p->tipo == 1 && p->d->a.vel == 1 ? (u8)((e->wMaxPacketSize >> 11 & 3) + 1) : 1; if (p->mult > 3) p->mult = 3; }
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, PUER_CTX); a.EvtCleanupCallback = PuerMuere;
    if (!NT_SUCCESS(s = UcxEndpointCreate(u, &ini, &a, &x))) { Deja(p); return s; }
    CPuer(x)->p = p; p->ucx = x;
    WDF_IO_QUEUE_CONFIG_INIT(&c, WdfIoQueueDispatchManual); c.PowerManaged = WdfFalse;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, COLA_CTX); a.ParentObject = x; a.EvtDestroyCallback = ColaMuere;
    if (!NT_SUCCESS(s = WdfIoQueueCreate(g_dev, &c, &a, &p->cola))) return s;
    CCola(p->cola)->p = p; Toma(p);
    if (!NT_SUCCESS(s = WdfIoQueueReadyNotify(p->cola, Aviso, p))) return s;
    UcxEndpointSetWdfIoQueue(x, p->cola); return STATUS_SUCCESS;
}
static NTSTATUS UPuerta0(UCXCONTROLLER c, UCXUSBDEVICE u, ULONG max, PUCXENDPOINT_INIT ini)
{
    UCX_DEFAULT_ENDPOINT_EVENT_CALLBACKS e; UNREFERENCED_PARAMETER(c);
    UCX_DEFAULT_ENDPOINT_EVENT_CALLBACKS_INIT(&e, EPurge, EStart, EAbort, EOk, EUpdate); UcxDefaultEndpointInitSetEventCallbacks(ini, &e);
    CApa(u)->d->a.max0 = (u8)max; return Hace(u, ini, NULL, max);
}
static NTSTATUS UPuerta(UCXCONTROLLER c, UCXUSBDEVICE u, PUSB_ENDPOINT_DESCRIPTOR d, ULONG l, PUSB_SUPERSPEED_ENDPOINT_COMPANION_DESCRIPTOR z, PUCXENDPOINT_INIT ini)
{
    UCX_ENDPOINT_EVENT_CALLBACKS e; UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(l); UNREFERENCED_PARAMETER(z);
    UCX_ENDPOINT_EVENT_CALLBACKS_INIT(&e, EPurge, EStart, EAbort, EReset, EOk, EStream, EStreamSi, EStreamSi); UcxEndpointInitSetEventCallbacks(ini, &e);
    return Hace(u, ini, d, 0);
}
static VOID ApaMuere(WDFOBJECT o) { APA *d = CApa(o)->d; if (d) { CApa(o)->d = NULL; ApaDeja(d); } }
static NTSTATUS UNuevo(UCXCONTROLLER c, PUCXUSBDEVICE_INFO f, PUCXUSBDEVICE_INIT ini)
{
    UCX_USBDEVICE_EVENT_CALLBACKS e; WDF_OBJECT_ATTRIBUTES a; UCXUSBDEVICE u; NTSTATUS s; APA *d; u32 i, j; KIRQL q;
    if (f->DeviceSpeed > UsbHighSpeed) return STATUS_NOT_SUPPORTED;
    UCX_USBDEVICE_EVENT_CALLBACKS_INIT(&e, UConfig, UEnable, UDisable, UReset, UAddress, UUpdate, UHub, UPuerta0, UPuerta); UcxUsbDeviceInitSetEventCallbacks(ini, &e);
    d = ExAllocatePoolZero(NonPagedPoolNx, sizeof *d, 'UsWi'); if (!d) return STATUS_INSUFFICIENT_RESOURCES;
    d->refs = 1; d->ruta = f->PortPath; d->tt = f->TtHub; d->a.vel = f->DeviceSpeed == UsbHighSpeed ? 1 : f->DeviceSpeed == UsbFullSpeed ? 2 : 3; d->a.max0 = 8;
    KeAcquireSpinLock(&g_l, &q);
    if (d->ruta.PortPathDepth > 1) {                                     /* detras de un hub: hay que decirle al chip cual hub y cual hueco */
        for (i = 1; i <= MAXDEV; i++) if (g_apa[i] && g_apa[i]->ruta.PortPathDepth == d->ruta.PortPathDepth - 1) {
            for (j = 0; j < d->ruta.PortPathDepth - 1 && g_apa[i]->ruta.PortPath[j] == d->ruta.PortPath[j]; j++) ;
            if (j == d->ruta.PortPathDepth - 1) { d->a.hub = (u8)i; break; }
        }
        if (d->tt) { APA *h = CApa(d->tt)->d; d->a.hub = (u8)(h->sitio | (h->ntt > 1 ? 0x80 : 0)); d->a.puerto = (u8)d->ruta.PortPath[d->ruta.TTHubDepth % MAX_USB_DEVICE_DEPTH]; }
    }
    KeReleaseSpinLock(&g_l, q); Raya(10, d->ruta.PortPathDepth << 20 | d->ruta.TTHubDepth << 16 | (u32)d->a.hub << 8 | d->a.puerto);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, APA_CTX); a.EvtDestroyCallback = ApaMuere;
    if (!NT_SUCCESS(s = UcxUsbDeviceCreate(c, &ini, &a, &u))) { ApaDeja(d); return s; }
    CApa(u)->d = d; d->ucx = u; return STATUS_SUCCESS;
}

/* ---------- el "hub" de adentro: un solo hueco ---------- */
static VOID Cambio(u32 pone, u32 quita, u32 cambio) { KIRQL q; KeAcquireSpinLock(&g_l, &q); g_st = (g_st & ~quita) | pone; g_ch |= cambio; KeReleaseSpinLock(&g_l, q); if (cambio && g_hub) UcxRootHubPortChanged(g_hub); }
static VOID HControl(UCXROOTHUB h, WDFREQUEST r)
{
    PURB u = Arg(r); UCHAR *z = u->UrbControlTransferEx.SetupPacket; PUCHAR b = u->UrbControlTransferEx.TransferBuffer; u32 n = u->UrbControlTransferEx.TransferBufferLength, v = z[2] | z[3] << 8, i = z[4], sale = 0; USBD_STATUS st = USBD_STATUS_SUCCESS; KIRQL q; BOOLEAN avisa = FALSE; UNREFERENCED_PARAMETER(h);
    if (!b && n && u->UrbControlTransferEx.TransferBufferMDL) b = MmGetSystemAddressForMdlSafe(u->UrbControlTransferEx.TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute);
    KeAcquireSpinLock(&g_l, &q);
    if (z[1] == 0 && z[0] == 0xA0 && b && n >= 4) { RtlZeroMemory(b, 4); sale = 4; }
    else if (z[1] == 0 && z[0] == 0xA3 && i == 1 && b && n >= 4) { b[0] = (u8)g_st; b[1] = (u8)(g_st >> 8); b[2] = (u8)g_ch; b[3] = 0; sale = 4; }
    else if (z[0] == 0x20) ;                                             /* cosas del hub completo: no hay nada que hacer */
    else if (z[0] == 0x23 && i == 1 && z[1] == 1) {                      /* quitar */
        if (v >= 16 && v <= 20) g_ch &= ~(1u << (v - 16)); else if (v == 1) g_st &= ~2u; else if (v == 2 && g_st & 4) { InterlockedExchange(&g_dormir, 3); avisa = TRUE; }
    } else if (z[0] == 0x23 && i == 1 && z[1] == 3) {                    /* poner */
        if (v == 4) { g_st = (g_st & ~2u) | 0x10; InterlockedExchange(&g_reset, 1); avisa = TRUE; } else if (v == 2 && g_st & 2) { g_st |= 4; InterlockedExchange(&g_dormir, 1); avisa = TRUE; }
    } else st = USBD_STATUS_STALL_PID;
    KeReleaseSpinLock(&g_l, q); if (avisa) KeSetEvent(&g_timbre, 0, FALSE);
    if (st || (g_raya & 0x7FFFFFFF) < 4000) Raya(st ? 12 : 11, (u32)z[0] << 16 | (u32)z[1] << 8 | (v & 0xFF));
    u->UrbHeader.Status = st; u->UrbControlTransferEx.TransferBufferLength = sale; WdfRequestComplete(r, st ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS);
}
static VOID HErrores(UCXROOTHUB h, WDFREQUEST r)
{
    PURB u = Arg(r); PUCHAR b = u->UrbControlTransferEx.TransferBuffer; u32 n = u->UrbControlTransferEx.TransferBufferLength; UNREFERENCED_PARAMETER(h);
    if (!b && n && u->UrbControlTransferEx.TransferBufferMDL) b = MmGetSystemAddressForMdlSafe(u->UrbControlTransferEx.TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute);
    if (b && n) RtlZeroMemory(b, n); u->UrbHeader.Status = USBD_STATUS_SUCCESS; WdfRequestComplete(r, STATUS_SUCCESS);
}
static VOID HCambios(UCXROOTHUB h, WDFREQUEST r)
{
    PURB u = Arg(r); PUCHAR b = u->UrbBulkOrInterruptTransfer.TransferBuffer; u32 n = u->UrbBulkOrInterruptTransfer.TransferBufferLength; UNREFERENCED_PARAMETER(h);
    if (!b && n && u->UrbBulkOrInterruptTransfer.TransferBufferMDL) b = MmGetSystemAddressForMdlSafe(u->UrbBulkOrInterruptTransfer.TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute);
    if ((g_raya & 0x7FFFFFFF) < 4000) Raya(23, n << 16 | g_ch);
    if (b && n) { RtlZeroMemory(b, n); if (g_ch) b[0] = 2; }
    u->UrbHeader.Status = USBD_STATUS_SUCCESS; WdfRequestComplete(r, STATUS_SUCCESS);
}
static VOID HInfo(UCXROOTHUB h, WDFREQUEST r) { ROOTHUB_INFO *x = Arg(r); UNREFERENCED_PARAMETER(h); Raya(20, x->Size); if (x->Size < sizeof *x) { WdfRequestComplete(r, STATUS_INVALID_PARAMETER); return; } x->ControllerType = ControllerTypeSoftXhci; x->NumberOf20Ports = 1; x->NumberOf30Ports = 0; x->MaxU1ExitLatency = x->MaxU2ExitLatency = 0; WdfRequestComplete(r, STATUS_SUCCESS); }
static VOID H20(UCXROOTHUB h, WDFREQUEST r)
{
    ROOTHUB_20PORTS_INFO *x = Arg(r); UNREFERENCED_PARAMETER(h); Raya(21, x->Size << 16 | x->NumberOfPorts << 8 | x->PortInfoSize);
    if (x->Size < sizeof *x || x->NumberOfPorts < 1 || x->PortInfoSize < sizeof(ROOTHUB_20PORT_INFO)) { WdfRequestComplete(r, STATUS_INVALID_PARAMETER); return; }
    { ROOTHUB_20PORT_INFO *p = x->PortInfoArray[0]; p->PortNumber = 1; p->MinorRevision = 0; p->HubDepth = 0; p->Removable = TriStateTrue; p->IntegratedHubImplemented = TriStateFalse; p->DebugCapable = TriStateFalse; p->ControllerUsb20HardwareLpmFlags.AsUchar = 0; }
    WdfRequestComplete(r, STATUS_SUCCESS);
}
static VOID H30(UCXROOTHUB h, WDFREQUEST r) { UNREFERENCED_PARAMETER(h); Raya(22, ((ROOTHUB_30PORTS_INFO *)Arg(r))->NumberOfPorts); WdfRequestComplete(r, STATUS_SUCCESS); }

/* ---------- el hilo: lo lento ---------- */
static ULONG Parametro(PCWSTR n, BOOLEAN pone, ULONG v)
{
    WDFKEY k; ULONG x = 0; UNICODE_STRING u; RtlInitUnicodeString(&u, n);
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &k))) return 0;
    if (!NT_SUCCESS(WdfRegistryQueryULong(k, &u, &x))) x = 0;
    if (pone) { WdfRegistryAssignULong(k, &u, v); ZwFlushKey(WdfRegistryWdmGetHandle(k)); }
    WdfRegistryClose(k); return x;
}
static VOID Corriente(BOOLEAN fin)                                       /* los 5 voltios los prende WinsocBateria, que es el dueno del cargador. Aqui solo se le avisa si hay a quien darle */
{
    u32 e = fin ? 0 : Pmic(CCESTA, NADA), da; if (e == NADA) return;
    e &= 0x1F; da = !fin && e == 5; if (e != g_cc) { if (e == 2 || e == 5 || g_cc == 2 || g_cc == 5) Raya(13, e); g_cc = e; }
    if (g_aviso && (da || g_da)) ExNotifyCallback(g_aviso, (PVOID)(ULONG_PTR)da, NULL);
    if (da != g_da) { g_da = da; Anota(L"Da5V", da); }
}
static VOID Reinicia(VOID)                                               /* el reinicio que pide Windows antes de saludar a un aparato: 60 ms */
{
    u32 w, c, r;
    if (!g_vivo || !g_m) { Cambio(0, 0x12, 0x10); return; }
    w = m8(M_POWER) & (0xB0 & ~0x10); p8(M_POWER, w | 8); Duerme(60); p8(M_POWER, w); Duerme(15);
    m8(M_INTUSB); c = m8(M_DEVCTL); r = m8(M_POWER); Raya(9, r << 8 | c);
    if (!(c & 0x60)) { SeFue(); Cambio(0, 0x12, 0x10); return; }
    Cambio(2 | (r & 0x10 ? 0x400 : c & 0x20 ? 0x200 : 0), 0x10 | 0x600 | 4, 0x10);
}
static VOID Siesta(VOID)                                                 /* dormir y despertar lo conectado */
{
    if (!g_vivo || !g_m) { g_dormir = 0; return; }
    if (g_dormir == 1) { m8(M_INTUSB); p8(M_POWER, (m8(M_POWER) & ~5u) | 2); InterlockedExchange(&g_dormir, 2);      /* 3.7: sin el bit 0 (apaga el reloj del chip: dejaba de ver si desconectaban), igual que musb_port_suspend() */
        Raya(14, 1); return; }
    if (g_dormir == 2) { u32 i = m8(M_INTUSB); if (i & 0x20 || !(m8(M_DEVCTL) & 0x60)) { g_dormir = 0; SeFue(); return; } if (!(i & 2)) return; }      /* 2 = el aparato pidio despertar */
    p8(M_POWER, (m8(M_POWER) & ~3u) | 4); Duerme(25); p8(M_POWER, m8(M_POWER) & ~7u); Duerme(5); m8(M_INTUSB);
    InterlockedExchange(&g_dormir, 0); Raya(14, 2); Cambio(0, 4, 4);
}
static VOID Hilo(PVOID nada)
{
    u32 r, sano = 0, bien = 1, rapido = 0; ULONGLONG t0 = 0, ahora; LARGE_INTEGER t; KIRQL q; UNREFERENCED_PARAMETER(nada);
    while (g_seguir) {
        t.QuadPart = -200 * 10000; if (!rapido) KeWaitForSingleObject(&g_timbre, Executive, KernelMode, FALSE, &t);
        if (!g_seguir) break;
        ahora = KeQueryInterruptTime() / 10000;
        if (ahora - t0 >= 200) {
            t0 = ahora; Corriente(FALSE); RayaGuarda(); if (sano < 150 && ++sano == 150) Parametro(L"Intentos", TRUE, 0);
            if (sano % 5 == 0 || g_vivo) { static u32 v; if (++v % 10 == 0 && v < 20000) { Anota(L"Llegan", g_llegan); Anota(L"Salen", g_salen); Anota(L"Malos", g_malos); Anota(L"Controles", g_ctl); if (g_isoSale || g_isoEntra) { Anota(L"IsoOut", g_isoSale); { static u32 ult; static ULONGLONG hor; ULONGLONG a = KeQueryInterruptTime(); if (hor && g_isoSale != (LONG)ult) Anota(L"IsoRitmo", (u32)((ULONGLONG)(g_isoSale - ult) * (g_isoUrb >> 16) * 10000000 / (a - hor))); ult = g_isoSale; hor = a; } Anota(L"IsoIn", g_isoEntra); if (g_isoEntra) { Anota(L"InVacios", g_inVac); Anota(L"InLargo", g_inLargo); Anota(L"InCambia", g_inCambia); RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocUsbHost\\Diag", L"InHueco", REG_BINARY, g_inHueco, 32); RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocUsbHost\\Diag", L"InMira", REG_BINARY, g_mira, 32); } Anota(L"IsoTarde", g_isoTarde); Anota(L"IsoUrb", g_isoUrb); Anota(L"IsoPaq", g_isoPaq); } Anota(L"Estado", g_ch << 16 | g_st); } }
            { static u32 antes; u32 y = (g_m ? m8(M_DEVCTL) | m8(M_POWER) << 8 | m8(M_EXT) << 16 : 0xFFFFFF) | (g_cc & 0xFF) << 24; if (y != antes) { antes = y; Anota(L"Cable", y); if ((y & 0xFFFFFF) != 0xFFFFFF) Raya(17, y & 0xFFFFFF); } }
        }
        if (InterlockedExchange(&g_ido, 0) || !bien) {                   /* se fue: puerto nuevo */
            InterlockedExchange(&g_vivo, 0); InterlockedExchange(&g_dormir, 0); KeInsertQueueDpc(&g_ya, NULL, NULL); Raya(15, 0);
            if (g_st & 1) Cambio(0, 1 | 2 | 4 | 0x10 | 0x600, 1);
            KeAcquireSpinLock(&g_l, &q); g_gen++; RtlZeroMemory(g_usa, sizeof g_usa); KeReleaseSpinLock(&g_l, q); KeFlushQueuedDpcs();
            Suelta(); Duerme(100); r = Prende(); Anota(L"Prende", r); bien = !r; if (bien) Pausa(FALSE); else Duerme(1000);
            Tareas(); continue;
        }
        if (g_dormir) Siesta();
        if (InterlockedExchange(&g_reset, 0)) Reinicia();
        Tareas(); rapido = Controles();
        if (!g_vivo && g_m && m8(M_DEVCTL) & 0x60) {                     /* conectaron algo */
            Duerme(120); r = m8(M_DEVCTL); if (!(r & 0x60)) continue;
            m8(M_INTUSB); InterlockedExchange(&g_vivo, 1); Raya(15, r); Cambio(1 | (r & 0x20 ? 0x200 : 0), 0x600 | 2, 1);
        } else if (g_vivo && !g_dormir && !g_corre) { if (m8(M_INTUSB) & 0x20 || !(m8(M_DEVCTL) & 0x60)) SeFue(); }
        else if (!g_vivo && g_m && !(m8(M_DEVCTL) & 1)) bien = 0;        /* la sesion se cayo */
    }
    RayaGuarda(); PsTerminateSystemThread(STATUS_SUCCESS);
}
static NTSTATUS Entra(WDFDEVICE dev, WDF_POWER_DEVICE_STATE antes)
{
    ULONG f, n; HANDLE h; NTSTATUS s; UNREFERENCED_PARAMETER(antes); UNREFERENCED_PARAMETER(dev);
    if (!g_visto) { n = Parametro(L"Intentos", FALSE, 0); if (n >= LIMITE) { Anota(L"Fallo", 20); return STATUS_DEVICE_NOT_READY; } Parametro(L"Intentos", TRUE, n + 1); g_lento = Parametro(L"SinRapido", FALSE, 0); }
    f = Prende(); Anota(L"Fallo", f); if (f && !g_visto) { Parametro(L"Intentos", TRUE, 0); return STATUS_DEVICE_NOT_READY; }
    if (!f) { n = m8(0x79); Anota(L"Ram", n); n &= 15; g_ramTot = n >= 9 && n <= 13 ? 4u << n : 0x1000; Pausa(FALSE); }
    if (g_modoCc == NADA && (g_modoCc = Pmic(CCMODO, NADA)) != NADA) Pmic(CCMODO, (g_modoCc & ~3u) | 2);      /* que tambien pueda dar, como en Android */
    g_cc = NADA; g_visto = 1; g_gen++; RtlZeroMemory(g_usa, sizeof g_usa); g_corta = Corta; g_reset = g_dormir = 0;
    InterlockedExchange(&g_vivo, 0); InterlockedExchange(&g_ido, f ? 1 : 0); InterlockedExchange(&g_seguir, 1); KeClearEvent(&g_timbre); g_st = 0x100; g_ch = 0;
    s = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, Hilo, NULL); if (!NT_SUCCESS(s)) { g_seguir = 0; Suelta(); return s; }
    ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode, &g_hilo, NULL); ZwClose(h); return STATUS_SUCCESS;
}
static NTSTATUS Sale(WDFDEVICE dev, WDF_POWER_DEVICE_STATE a)
{
    KIRQL q; UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(dev); Raya(26, a);
    KeAcquireSpinLock(&g_l, &q); InterlockedExchange(&g_seguir, 0); KeReleaseSpinLock(&g_l, q); InterlockedExchange(&g_vivo, 0); KeSetEvent(&g_timbre, 0, FALSE);
    if (g_hilo) { KeWaitForSingleObject(g_hilo, Executive, KernelMode, FALSE, NULL); ObDereferenceObject(g_hilo); g_hilo = NULL; }
    Tareas(); WdfTimerStop(g_reloj, TRUE); KeInsertQueueDpc(&g_ya, NULL, NULL); KeFlushQueuedDpcs(); WdfTimerStop(g_reloj, TRUE); g_corre = FALSE;
    Corriente(TRUE); if (g_modoCc != NADA) { Pmic(CCMODO, g_modoCc); g_modoCc = NADA; }
    KeAcquireSpinLock(&g_l, &q); g_gen++; KeReleaseSpinLock(&g_l, q); Suelta(); return STATUS_SUCCESS;
}

/* ---------- presentarse ---------- */
static NTSTATUS CPuede(UCXCONTROLLER c, PGUID g, ULONG l, PVOID b, PULONG n) { UNREFERENCED_PARAMETER(c); UNREFERENCED_PARAMETER(g); UNREFERENCED_PARAMETER(l); UNREFERENCED_PARAMETER(b); Raya(24, g->Data1); if (n) *n = 0; return STATUS_NOT_SUPPORTED; }
static NTSTATUS CCuadro(UCXCONTROLLER c, PULONG n) { KIRQL q; UNREFERENCED_PARAMETER(c); KeAcquireSpinLock(&g_l, &q); *n = Cuadro(); KeReleaseSpinLock(&g_l, q); return STATUS_SUCCESS; }
static VOID CReset(UCXCONTROLLER c) { Raya(25, 0); { UCX_CONTROLLER_RESET_COMPLETE_INFO i; UCX_CONTROLLER_RESET_COMPLETE_INFO_INIT(&i, UcxControllerStateLost, TRUE); UcxControllerResetComplete(c, &i); } }
static VOID Ioctl(WDFQUEUE c, WDFREQUEST r, size_t o, size_t i, ULONG k) { if (!UcxIoDeviceControl(WdfIoQueueGetDevice(c), r, o, i, k)) WdfRequestComplete(r, STATUS_INVALID_DEVICE_REQUEST); }
static VOID DevMuere(WDFOBJECT o)
{
    UNREFERENCED_PARAMETER(o); if (g_dev != (WDFDEVICE)o) return; g_dev = NULL; g_hub = NULL; g_con = NULL; g_visto = 0;
    if (g_aviso) { ObDereferenceObject(g_aviso); g_aviso = NULL; } if (g_pag) { MmFreeContiguousMemorySpecifyCache((PVOID)g_pag, NPAG, MmNonCached); g_pag = NULL; }
}
DEFINE_GUID(GUID_BUS_USB, 0x9d7debbc, 0xc85d, 0x11d1, 0x9e, 0xb4, 0x00, 0x60, 0x08, 0xc3, 0xa1, 0x9a);
static NTSTATUS Agrega(WDFDRIVER drv, PWDFDEVICE_INIT ini)
{
    WDF_PNPPOWER_EVENT_CALLBACKS e; WDF_OBJECT_ATTRIBUTES a; WDF_TIMER_CONFIG t; WDF_IO_QUEUE_CONFIG c; WDFDEVICE dev; NTSTATUS s; UCX_CONTROLLER_CONFIG u; UCX_ROOTHUB_CONFIG h; u32 paso = 0; PNP_BUS_INFORMATION bi; UNREFERENCED_PARAMETER(drv);
    if (g_dev) return STATUS_DEVICE_ALREADY_ATTACHED;
    if (!g_pag) { PHYSICAL_ADDRESS lo, hi, no; lo.QuadPart = 0; hi.QuadPart = 0xFFFFFFFF; no.QuadPart = 0; g_pag = (volatile UCHAR *)MmAllocateContiguousMemorySpecifyCache(NPAG, lo, hi, no, MmNonCached); }
    if (!g_pag) return STATUS_INSUFFICIENT_RESOURCES;
    g_fis = (u32)MmGetPhysicalAddress((PVOID)g_pag).QuadPart;
    if (!g_aviso) { OBJECT_ATTRIBUTES oa; UNICODE_STRING n; RtlInitUnicodeString(&n, L"\\Callback\\WinsocOtg"); InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL); if (!NT_SUCCESS(ExCreateCallback(&g_aviso, &oa, TRUE, TRUE))) g_aviso = NULL; }
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&e); e.EvtDeviceD0Entry = Entra; e.EvtDeviceD0Exit = Sale; WdfDeviceInitSetPnpPowerEventCallbacks(ini, &e);
    if (!NT_SUCCESS(s = UcxInitializeDeviceInit(ini))) goto mal;
    paso = 1; WDF_OBJECT_ATTRIBUTES_INIT(&a); a.EvtCleanupCallback = DevMuere;
    if (!NT_SUCCESS(s = WdfDeviceCreate(&ini, &a, &dev))) goto mal;
    paso = 2; g_dev = dev; Anota(L"Version", 0x370); bi.BusTypeGuid = GUID_BUS_USB; bi.LegacyBusType = PNPBus; bi.BusNumber = 0; WdfDeviceSetBusInformationForChildren(dev, &bi);
    if (!NT_SUCCESS(s = WdfDeviceCreateDeviceInterface(dev, &GUID_DEVINTERFACE_USB_HOST_CONTROLLER, NULL))) goto mal;
    paso = 3; WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&c, WdfIoQueueDispatchParallel); c.EvtIoDeviceControl = Ioctl; c.PowerManaged = WdfFalse;
    if (!NT_SUCCESS(s = WdfIoQueueCreate(dev, &c, WDF_NO_OBJECT_ATTRIBUTES, NULL))) goto mal;
    paso = 4; WDF_TIMER_CONFIG_INIT(&t, Tic); t.AutomaticSerialization = FALSE; t.UseHighResolutionTimer = WdfTrue; WDF_OBJECT_ATTRIBUTES_INIT(&a); a.ParentObject = dev;
    if (!NT_SUCCESS(s = WdfTimerCreate(&t, &a, &g_reloj))) goto mal;
    paso = 5; UCX_CONTROLLER_CONFIG_INIT(&u, "WINSOC USB (Unisoc T618)"); u.EvtControllerQueryUsbCapability = CPuede; u.EvtControllerGetCurrentFrameNumber = CCuadro; u.EvtControllerUsbDeviceAdd = UNuevo; u.EvtControllerReset = CReset;
    if (!NT_SUCCESS(s = UcxControllerCreate(dev, &u, WDF_NO_OBJECT_ATTRIBUTES, &g_con))) goto mal;
    paso = 6; UCX_ROOTHUB_CONFIG_INIT(&h, HControl, HControl, HControl, HControl, HControl, HControl, HErrores, HCambios, HInfo, H20, H30);      /* una por pregunta: con la de "todas en una" Ucx no entrega las normales */
    if (!NT_SUCCESS(s = UcxRootHubCreate(g_con, &h, WDF_NO_OBJECT_ATTRIBUTES, &g_hub))) goto mal;
    Anota(L"Paso", 7); return STATUS_SUCCESS;
mal:
    Anota(L"Paso", paso); Anota(L"Error", (ULONG)s); return s;
}
NTSTATUS DriverEntry(PDRIVER_OBJECT o, PUNICODE_STRING r)
{
    WDF_DRIVER_CONFIG c; KeInitializeSpinLock(&g_c); KeInitializeSpinLock(&g_l); KeInitializeEvent(&g_timbre, SynchronizationEvent, FALSE); KeInitializeDpc(&g_ya, Ya, NULL);
    WDF_DRIVER_CONFIG_INIT(&c, Agrega); c.DriverPoolTag = 'UsWi'; return WdfDriverCreate(o, r, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE);
}
