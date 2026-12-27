/*
  WINSOC - WinsocTouch.sys
  Pantalla tactil de la Galaxy Tab A8 (Himax HX83102E o Focaltech FT8201AB, por SPI2 del Unisoc T618)
  como pantalla tactil multitoque HID para Windows
  (filtro inferior de mshidkmdf.sys, ver WinsocHidMini.h).

  El firmware del chip tactil lo carga el UEFI de WINSOC (v0.9+) al arrancar;
  este driver solo lee los toques por SPI cada 10 ms y se los pasa a Windows.

  Diagnostico en pantalla (segunda fila de cuadritos, arriba a la izquierda):
    0 blanco = driver vivo | 1 verde/rojo = chip tactil responde por SPI
    2 rojo = Windows no lo ha abierto | amarillo = pidio descriptores | verde = esta leyendo
    3 azul mientras hay un dedo | 4 cambia de color con cada reporte enviado
    5 verde = Windows pidio el "maximo de dedos" (reconocio la pantalla tactil)
*/

#include <initguid.h>
#include <ntddk.h>
#include <wdf.h>
#include "WinsocHidMini.h"

// ---- glue para el nucleo compartido con el UEFI --------------------------
typedef struct _DEV_CTX DEV_CTX, *PDEV_CTX;
static PDEV_CTX g_c;    // un solo dispositivo
static volatile UCHAR *g_Spi, *g_ApbEb, *g_ApClk, *g_Gpio;

#define TC_SPI          ((ULONG_PTR)g_Spi)
#define TC_APB_EB_SET   ((ULONG_PTR)g_ApbEb)
#define TC_AP_CLK       ((ULONG_PTR)g_ApClk)
#define TC_GPIO         ((ULONG_PTR)g_Gpio)
#define TC_RD32(a)      READ_REGISTER_ULONG((volatile ULONG *)(a))
#define TC_WR32(a, v)   WRITE_REGISTER_ULONG((volatile ULONG *)(a), (ULONG)(v))
#define TC_RD8(a)       READ_REGISTER_UCHAR((volatile UCHAR *)(a))
#define TC_WR8(a, v)    WRITE_REGISTER_UCHAR((volatile UCHAR *)(a), (UCHAR)(v))
#define TC_UDELAY(us)   KeStallExecutionProcessor(us)
#pragma warning(disable: 4505 4100 4244 4389 4018)
#include "WinsocTouchCore.h"
#define FT_AHORA()  ((unsigned)(KeQueryInterruptTime() / 10000))
#include "WinsocTouchFts.h"
#define LCDNAME_PHYS    0x9E9FF000ULL  // pagina donde el UEFI deja el nombre del panel (en +0xF00)

#define POLL_MS         10
#define MISS_MAX        4      // v1.9
#define NFING           10
#define PANEL_W         1200
#define PANEL_H         1920

#ifdef WINSOC_HORIZONTAL   // UEFI v10: Windows dibuja acostado en 0x9EA00000 (WinsocPantalla lo gira)
#define FB_PHYS         0x9EA00000ULL
#define FB_W            1920
#define FB_SIZE         (1920 * 1200 * 4)
#else                       // UEFI v09f: Windows dibuja directo en el panel vertical
#define FB_PHYS         0x9E000000ULL
#define FB_W            1200
#define FB_SIZE         (1200 * 1920 * 4)
#endif
#define SQ              48

struct _DEV_CTX {
    volatile ULONG *Fb;
    HIDMINI         Hid;
    WDFTIMER        Timer;
    WDFWORKITEM     Informe;          // Focaltech: contadores al registro (WinsocTouch\Diag)
    PVOID           Energia;
    BOOLEAN         SpiOk;
    ULONG           Reports;
    USHORT          LastX[NFING], LastY[NFING];
    ULONG           PrevMask;
    UCHAR           Miss[NFING];      // v1.9: lecturas seguidas sin ver ese dedo
    BOOLEAN         MouseDown;
    USHORT          LastMx, LastMy;
    ULONG           Features;
};

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEV_CTX, GetCtx)
static PHIDMINI HmGet(WDFDEVICE d) { return &GetCtx(d)->Hid; }

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD WtDeviceAdd;
EVT_WDF_OBJECT_CONTEXT_CLEANUP WtCleanup;
EVT_WDF_TIMER WtTimer;
EVT_WDF_WORKITEM WtInforme;
POWER_SETTING_CALLBACK WtEnergia;
EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT WtIoInit;

// ---- HID: pantalla tactil, 10 dedos, coordenadas del panel ---------------
#ifdef WINSOC_HORIZONTAL
#define XY_ITEMS \
    0x09, 0x30, 0x26, 0x7F, 0x07, 0x46, 0xD4, 0x08, 0x81, 0x02, /* X 0..1919 / 22,6 cm */ \
    0x09, 0x31, 0x26, 0xAF, 0x04, 0x46, 0x82, 0x05, 0x81, 0x02  /* Y 0..1199 / 14,1 cm */
#define SCR_W 1920
#define SCR_H 1200
#else
#define XY_ITEMS \
    0x09, 0x30, 0x26, 0xAF, 0x04, 0x46, 0x82, 0x05, 0x81, 0x02, /* X 0..1199 / 14,1 cm */ \
    0x09, 0x31, 0x26, 0x7F, 0x07, 0x46, 0xD4, 0x08, 0x81, 0x02  /* Y 0..1919 / 22,6 cm */
#define SCR_W 1200
#define SCR_H 1920
#endif
#define FINGER \
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02,                     /* Finger, logical   */ \
    0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, /* Tip */ \
    0x95, 0x07, 0x81, 0x03,                                 /* relleno 7 bits    */ \
    0x09, 0x51, 0x25, 0x0F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, /* Contact ID    */ \
    0x05, 0x01, 0x75, 0x10, 0x55, 0x0E, 0x65, 0x11,         /* unidades: 0,01 cm */ \
    XY_ITEMS, \
    0x55, 0x00, 0x65, 0x00, 0xC0

static const UCHAR g_Desc[] = {
    0x05, 0x0D, 0x09, 0x04, 0xA1, 0x01,                     // Touch Screen
    0x85, 0x01,                                             // Report ID 1
    FINGER, FINGER, FINGER, FINGER, FINGER,
    FINGER, FINGER, FINGER, FINGER, FINGER,
    0x05, 0x0D, 0x09, 0x54, 0x15, 0x00, 0x25, 0x0A, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, // Contact Count
    0x85, 0x02, 0x09, 0x55, 0x25, 0x0A, 0x75, 0x08, 0x95, 0x01, 0xB1, 0x02,             // Contact Count Max (feature)
    0xC0,
#ifdef WINSOC_RATON
    // Raton absoluto (solo para el instalador/WinPE): Dedo = clic izquierdo.
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x03,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,  // 2 botones
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x00, 0x00, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
    0xC0, 0xC0
#endif
};

#pragma pack(push, 1)
typedef struct { UCHAR Tip; UCHAR Id; USHORT X; USHORT Y; } FINGER_REP;
typedef struct { UCHAR ReportId; FINGER_REP F[NFING]; UCHAR Count; } TOUCH_REP;
typedef struct { UCHAR ReportId; UCHAR Buttons; USHORT X; USHORT Y; } MOUSE_REP;
#pragma pack(pop)

static VOID Square(PDEV_CTX c, ULONG n, ULONG color)
{
    ULONG x, y, x0 = 16 + n * (SQ + 12), y0 = 16 + SQ + 12;    // segunda fila
    if (c->Fb == NULL) return;
    for (y = y0; y < y0 + SQ; y++)
        for (x = x0; x < x0 + SQ; x++)
            c->Fb[y * FB_W + x] = color;
}

// ---- v1.2: lectura con deteccion de "dedo levantado" + linea de texto ----
#include "font.h"
static UCHAR g_Raw[HX_EVENT_SZ], g_Prev[HX_EVENT_SZ];
static ULONG g_Same, g_Polls;
#define SAME_LIMIT 300    // v1.3: solo red de seguridad (3 s identicos); lo normal es el byte de conteo
#define HX_CNT_IDX 52     // byte con el numero de dedos (driver Himax de Linux: 10*4 + 3*4); 0xFF = ninguno

static VOID TxChar(PDEV_CTX c, ULONG X, ULONG Y, char C, ULONG Fg)
{
    ULONG i, gx, gy, k = 0;
    for (i = 0; g_WsChars[i]; i++) if (g_WsChars[i] == C) { k = i; break; }
    for (gy = 0; gy < 28; gy++)
        for (gx = 0; gx < 16; gx++) {
            ULONG On = (g_WsFont[k][gy >> 1] >> (7 - (gx >> 1))) & 1;
            c->Fb[(Y + gy) * FB_W + X + gx] = On ? Fg : 0x00101010;
        }
}
static VOID TxLine(PDEV_CTX c, ULONG Row, const char *T)
{
    ULONG i; BOOLEAN End = FALSE;
    if (c->Fb == NULL) return;
    for (i = 0; i < 70; i++) {
        if (!End && T[i] == 0) End = TRUE;
        TxChar(c, 16 + i * 16, 1290 + Row * 30, End ? ' ' : T[i], 0x00FFC080);
    }
}
static char *TxHex(char *P, ULONG V, ULONG D)
{
    LONG i;
    for (i = (LONG) D - 1; i >= 0; i--) *P++ = "0123456789ABCDEF"[(V >> (i * 4)) & 0xF];
    return P;
}
static VOID TxShow(PDEV_CTX c, ULONG N)
{
    char B[80], *P = B;
    ULONG i;
    P[0] = 'T'; P[1] = 'A'; P[2] = 'C'; P[3] = 'T'; P[4] = ' '; P += 5;
    P = TxHex(P, N, 1); *P++ = ' '; P = TxHex(P, g_Same > 255 ? 255 : g_Same, 2); *P++ = ' ';
    for (i = 40; i < 64; i++) P = TxHex(P, g_Raw[i], 2);
    *P = 0;
    TxLine(c, 0, B);
}

// Como HxReadPoints, pero si el bloque de eventos no cambia en SAME_LIMIT
// lecturas seguidas, el dedo ya no esta (el chip deja el ultimo cuadro).
static BOOLEAN g_Fts;      // panel con tactil Focaltech ("Handsum fix")
static volatile UCHAR *g_Eic;             // EIC async, banco 0: la linea INT del tactil es el bit 0
static volatile LONG g_Cable = -1;        // 1 = con cargador (lo avisa Windows)
static LONG g_CablePuesto = -1;
static ULONG g_FilaMax;                   // reportes esperando a que Windows los lea (si crece, Windows va atrasado)
static ULONG g_CableFallas, g_Sensible, g_SensibleOk, g_AvisoNivel;
#define EIC_PHYS     0x32020000ULL
#define EIC_ASYNC    0xA0
#define EIC_RD(r)    READ_REGISTER_ULONG((volatile ULONG *)(g_Eic + EIC_ASYNC + (r)))
#define EIC_WR(r, v) WRITE_REGISTER_ULONG((volatile ULONG *)(g_Eic + EIC_ASYNC + (r)), (v))

static VOID FtAvisoInit(VOID)             // flanco de bajada, igual que Samsung; no se habilita la interrupcion
{
    if (!g_Eic) return;
    EIC_WR(0x14, EIC_RD(0x14) & ~1u);     // INTBOTH
    EIC_WR(0x10, EIC_RD(0x10) & ~1u);     // INTMODE = flanco
    EIC_WR(0x18, EIC_RD(0x18) & ~1u);     // INTPOL = bajada
    EIC_WR(0x0C, 1u);                     // INTCLR
}
static int FtAviso(VOID)
{
    if (!g_Eic) return 1;
    if (EIC_RD(0x04) & 1u) { EIC_WR(0x0C, 1u); return 1; }
    if (!(EIC_RD(0x1C) & 1u)) { g_AvisoNivel++; return 1; }
    return 0;
}
static int WtReadPointsFt(HX_POINTS *p)
{
    LONG cable = g_Cable;
    if (cable >= 0 && cable != g_CablePuesto && g_CableFallas < 20) {     // Samsung: registro 0x8B = 1 con cargador
        if (FtPone (0x8B, (UCHAR)cable) == 0) { g_CablePuesto = cable; g_CableFallas = 0; } else g_CableFallas++;
    }
    FtTurno (FtAviso(), p);
    return 0;
}
static int WtReadPoints(HX_POINTS *p)
{
    unsigned i, x, y;
    if (g_Fts) return WtReadPointsFt(p);
    p->n = 0;
    if (HxBusRead (0x30, g_Raw, HX_EVENT_SZ)) return -1;
    if (RtlCompareMemory(g_Raw, g_Prev, HX_EVENT_SZ) == HX_EVENT_SZ) {
        if (g_Same < 0xFFFF) g_Same++;
    } else {
        g_Same = 0;
        RtlCopyMemory(g_Prev, g_Raw, HX_EVENT_SZ);
    }
    // v1.3c: byte 52 = numero de dedos (visto en la tablet: 01 con un dedo,
    // 00 sin dedos y todo el bloque en ceros).  00 o FF = soltar al instante.
    if (g_Same >= SAME_LIMIT) return 0;                          // 3 s sin cambios: red de seguridad
    if (g_Raw[HX_CNT_IDX] == 0xFF || (g_Raw[HX_CNT_IDX] & 0x0F) == 0) return 0;
    for (i = 0; i < HX_MAX_PT; i++) {
        x = ((unsigned)g_Raw[i*4] << 8) | g_Raw[i*4+1];
        y = ((unsigned)g_Raw[i*4+2] << 8) | g_Raw[i*4+3];
        if (x < 1200 && y < 1920 && (x | y) != 0) {     // (0,0) = hueco vacio, no un dedo
            p->x[p->n] = (unsigned short)x; p->y[p->n] = (unsigned short)y; p->id[p->n] = (unsigned char)i;
            p->n++;
        }
    }
    return 0;
}

// Windows pregunta el "maximo de dedos" (feature 2) para aceptar la pantalla tactil
static BOOLEAN WtGetFeature(UCHAR Id, PUCHAR Buf, ULONG Len, ULONG *Out)
{
    if (g_c) {
        g_c->Features++;
        Square(g_c, 5, 0x0000E000);
    }
    if (Id != 2 || Len < 2) return FALSE;
    Buf[0] = 2;
    Buf[1] = NFING;
    *Out = 2;
    return TRUE;
}

VOID WtTimer(WDFTIMER Timer)
{
    PDEV_CTX c = GetCtx(WdfTimerGetParentObject(Timer));
    HX_POINTS p;
    TOUCH_REP r;
    ULONG mask = 0, i, n = 0;

    Square(c, 0, 0x00FFFFFF);
    Square(c, 1, c->SpiOk ? 0x0000E000 : 0x00FF0000);
    Square(c, 2, c->Hid.Reads ? 0x0000E000 : (c->Hid.Ioctls ? 0x00FFD000 : 0x00FF0000));
    if (!c->SpiOk || !c->Hid.Reads) return;     // nadie escuchando todavia
#ifdef WINSOC_FAKE
    {   // emulador: un dedo que baja 1 s cada 3 s en el centro de la pantalla
        static ULONG t;
        t++;
        p.n = ((t % 300) < 100) ? 1 : 0;
        p.x[0] = 600; p.y[0] = (USHORT)(900 + (t % 300)); p.id[0] = 0;
    }
#else
    if (WtReadPoints(&p) != 0) return;
    if (g_Fts && c->Informe && (mFt.turnos % 1000) == 0) WdfWorkItemEnqueue(c->Informe);
    if ((++g_Polls % 20) == 0) TxShow(c, (ULONG) p.n);
#endif
#ifdef WINSOC_HORIZONTAL
    // Panel vertical (x 0..1199, y 0..1919) -> pantalla acostada de Windows
    // (x 0..1919, y 0..1199), igual que la imagen que gira WinsocPantalla
    for (i = 0; i < (ULONG)p.n; i++) {
        USHORT px = p.x[i], py = p.y[i];
        p.x[i] = py;
        p.y[i] = (USHORT)(PANEL_W - 1 - px);
    }
#endif

    RtlZeroMemory(&r, sizeof(r));
    r.ReportId = 1;
    for (i = 0; i < (ULONG)p.n && n < NFING; i++) {
        ULONG id = p.id[i];
        mask |= 1u << id;
        c->LastX[id] = p.x[i];
        c->LastY[id] = p.y[i];
        r.F[n].Tip = 1; r.F[n].Id = (UCHAR)id; r.F[n].X = p.x[i]; r.F[n].Y = p.y[i];
        n++;
    }
    // v1.9: el chip a veces "pierde" el dedo 1-2 lecturas aunque siga apoyado
    // (eso cortaba las lineas en Paint). Un dedo solo se da por levantado si
    // falta MISS_MAX lecturas seguidas (~40 ms); mientras, se repite su ultima posicion.
    for (i = 0; i < NFING; i++) if (mask & (1u << i)) c->Miss[i] = 0;
    for (i = 0; i < NFING && n < NFING; i++) {
        if ((c->PrevMask & (1u << i)) && !(mask & (1u << i))) {
            if (!g_Fts && c->Miss[i] < MISS_MAX) {      // el Focaltech si avisa bien cuando se suelta
                c->Miss[i]++;
                mask |= 1u << i;                 // sigue apoyado
                r.F[n].Tip = 1;
            } else {
                c->Miss[i] = 0;
                r.F[n].Tip = 0;                  // ahora si: dedo levantado
            }
            r.F[n].Id = (UCHAR)i; r.F[n].X = c->LastX[i]; r.F[n].Y = c->LastY[i];
            n++;
        }
    }
    Square(c, 3, mask ? 0x003080FF : 0x00404040);

#ifdef WINSOC_RATON
    // v1.4 "raton bueno": tocar = clic (al levantar), arrastrar = arrastrar,
    // mantener quieto ~0,6 s = clic derecho.
    {
        static ULONG St, Cnt;               // 0 nada, 1 decidiendo, 2 izquierdo, 3 derecho
        static USHORT X0, Y0, Mx, My;
        MOUSE_REP m;
        ULONG k = 0;
        m.ReportId = 3;
        if (p.n > 0) {
            for (i = 1; i < (ULONG)p.n; i++) if (p.id[i] < p.id[k]) k = i;
            Mx = (USHORT)((p.x[k] * 32767u) / (SCR_W - 1));
            My = (USHORT)((p.y[k] * 32767u) / (SCR_H - 1));
            if (St == 0) { St = 1; Cnt = 0; X0 = Mx; Y0 = My; }
            else if (St == 1) {
                LONG dx = (LONG)p.x[k] - (LONG)((X0 * (SCR_W - 1)) / 32767u);
                LONG dy = (LONG)p.y[k] - (LONG)((Y0 * (SCR_H - 1)) / 32767u);
                Cnt++;
                if (dx * dx + dy * dy > 25 * 25) {          // se movio: arrastrar con clic izquierdo
                    m.X = X0; m.Y = Y0; m.Buttons = 1; HmSubmit(&c->Hid, &m, sizeof(m));
                    St = 2;
                } else if (Cnt >= 60) {                      // quieto 0,6 s: clic derecho
                    m.X = X0; m.Y = Y0; m.Buttons = 2; HmSubmit(&c->Hid, &m, sizeof(m));
                    St = 3;
                }
            }
            if (St == 3) { m.X = X0; m.Y = Y0; m.Buttons = 2; }
            else { m.X = (St == 1) ? X0 : Mx; m.Y = (St == 1) ? Y0 : My; m.Buttons = (St == 2) ? 1 : 0; }
            HmSubmit(&c->Hid, &m, sizeof(m));
        } else if (St != 0) {
            if (St == 1) {                                   // toque corto = clic
                m.X = X0; m.Y = Y0; m.Buttons = 1; HmSubmit(&c->Hid, &m, sizeof(m));
                m.Buttons = 0; HmSubmit(&c->Hid, &m, sizeof(m));
            } else {
                m.X = (St == 3) ? X0 : Mx; m.Y = (St == 3) ? Y0 : My; m.Buttons = 0;
                HmSubmit(&c->Hid, &m, sizeof(m));
            }
            St = 0;
        }
    }
#ifndef WINSOC_HIBRIDO
    c->PrevMask = mask;     // en el instalador solo el raton (el touch de WinPE confundia al teclado)
    return;
#endif
#endif

    if (n == 0) { c->PrevMask = mask; return; }

    r.Count = (UCHAR)n;
    HmSubmit(&c->Hid, &r, sizeof(r));
    if (c->Hid.Head - c->Hid.Tail > g_FilaMax) g_FilaMax = c->Hid.Head - c->Hid.Tail;
    c->Reports++;
    Square(c, 4, (c->Reports & 8) ? 0x00FFD000 : 0x00404040);
    c->PrevMask = mask;
}

// Focaltech: cada ~10-15 s, solo si hubo toques nuevos, deja los contadores en el registro para el informe
VOID WtInforme(WDFWORKITEM Item)
{
    static ULONG ToquesAntes = 0xFFFFFFFF;
    PDEV_CTX c = GetCtx(WdfWorkItemGetParentObject(Item));
    if (mFt.toques == ToquesAntes) return;
    ToquesAntes = mFt.toques;
    HmDiag(&c->Hid, L"Turnos", mFt.turnos);     HmDiag(&c->Hid, L"Avisos", mFt.avisos);
    HmDiag(&c->Hid, L"AvisosPorNivel", g_AvisoNivel);
    HmDiag(&c->Hid, L"Leidas", mFt.leidas);     HmDiag(&c->Hid, L"Malas", mFt.malas);
    HmDiag(&c->Hid, L"Perdio", mFt.perdio);     HmDiag(&c->Hid, L"Toques", mFt.toques);
HmDiag(&c->Hid, L"Raras", mFt.raras);
    HmDiag(&c->Hid, L"Pegados", mFt.pegados);   HmDiag(&c->Hid, L"Siempre", mFt.siempre);
    HmDiag(&c->Hid, L"Movidos", mFt.movidos);
    HmDiag(&c->Hid, L"Revive", mFt.revive);     HmDiag(&c->Hid, L"Milisegundos", FT_AHORA());
    HmDiag(&c->Hid, L"FilaMax", g_FilaMax);
    {   // los ultimos toques, uno por linea
        ULONG i, k, m, d; WCHAR n[4] = L"T00", t[128];
        for (i = 0; i < FT_TRAZAS; i++) {
            FT_TRAZA z = mFt.tz[i];
            ULONG v[7]; v[0] = z.dura; v[1] = z.avisos; v[2] = z.fin; v[3] = z.dedos; v[4] = z.mueve; v[5] = z.ids; v[6] = z.ini;
            if (!z.fin) continue;
            m = 0;
            for (k = 0; k < 7; k++) {
                ULONG div = 1; d = v[k];
                t[m++] = L"dafnmit"[k];                       // duracion ms, avisos, fin, dedos, movimiento, ids, inicio ms
                while (d / div >= 10) div *= 10;
                for (; div; div /= 10) t[m++] = (WCHAR)(L'0' + d / div % 10);
                t[m++] = L' ';
            }
            for (k = 0; k < 8; k++) { t[m++] = L"0123456789ABCDEF"[z.b[k] >> 4]; t[m++] = L"0123456789ABCDEF"[z.b[k] & 15]; }
            t[m] = 0;
            n[1] = (WCHAR)(L'0' + i / 10); n[2] = (WCHAR)(L'0' + i % 10);
            RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, c->Hid.DiagKey, n, REG_SZ, t, (m + 1) * sizeof(WCHAR));
        }
    }
    HmDiag(&c->Hid, L"PresionMin", mFt.presMin); HmDiag(&c->Hid, L"PresionMax", mFt.presMax);
    HmDiag(&c->Hid, L"AreaMax", mFt.areaMax);
    HmDiag(&c->Hid, L"Cable", (ULONG)g_Cable);  HmDiag(&c->Hid, L"CablePuesto", (ULONG)g_CablePuesto);
}

NTSTATUS WtEnergia(LPCGUID Que, PVOID Valor, ULONG Largo, PVOID Ctx)
{
    UNREFERENCED_PARAMETER(Ctx);
    if (Valor && Largo >= sizeof(ULONG) && RtlCompareMemory(Que, &GUID_ACDC_POWER_SOURCE, sizeof(GUID)) == sizeof(GUID))
        InterlockedExchange(&g_Cable, *(ULONG *)Valor == PoAc ? 1 : 0);
    return STATUS_SUCCESS;
}

VOID WtCleanup(WDFOBJECT Object)
{
    PDEV_CTX c = GetCtx(Object);
    if (c->Energia) { PoUnregisterPowerSettingCallback(c->Energia); c->Energia = NULL; }
    if (c->Timer) WdfTimerStop(c->Timer, TRUE);
    if (g_Eic)    { MmUnmapIoSpace((PVOID)g_Eic, 0x1000); g_Eic = NULL; }
    if (g_Spi)    MmUnmapIoSpace((PVOID)g_Spi, 0x1000);
    if (g_ApbEb)  MmUnmapIoSpace((PVOID)g_ApbEb, 0x1000);
    if (g_ApClk)  MmUnmapIoSpace((PVOID)g_ApClk, 0x1000);
    if (g_Gpio)   MmUnmapIoSpace((PVOID)g_Gpio, 0x1000);
    if (c->Fb)    MmUnmapIoSpace((PVOID)c->Fb, FB_SIZE);
    g_Spi = g_ApbEb = g_ApClk = g_Gpio = NULL;
}

NTSTATUS WtIoInit(WDFDEVICE Device)
{
    PDEV_CTX c = GetCtx(Device);
    WdfTimerStart(c->Timer, WDF_REL_TIMEOUT_IN_MS(POLL_MS));
    return STATUS_SUCCESS;
}

static volatile UCHAR *Map(ULONGLONG pa, SIZE_T sz, ULONG prot)
{
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)pa;
    return (volatile UCHAR *)MmMapIoSpaceEx(p, sz, prot);
}

NTSTATUS WtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_TIMER_CONFIG tcfg;
    WDFDEVICE dev;
    PDEV_CTX c;
    NTSTATUS st;
    ULONG id;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceSelfManagedIoInit = WtIoInit;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &pnp);
    HmPreCreate(Init);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, DEV_CTX);
    attr.EvtCleanupCallback = WtCleanup;
    st = WdfDeviceCreate(&Init, &attr, &dev);
    if (!NT_SUCCESS(st)) return st;
    c = GetCtx(dev);
    g_c = c;

#ifdef WINSOC_SILENCIO
    c->Fb   = NULL;          // sin cuadritos ni texto en pantalla
#else
    c->Fb   = (volatile ULONG *)Map(FB_PHYS, FB_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);
#endif
#ifdef WINSOC_FAKE
    c->SpiOk = TRUE;
    goto hid;
#endif
    g_Spi   = Map(TC_SPI2_PHYS, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    g_ApbEb = Map(TC_APB_EB_SET_PHYS, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    g_ApClk = Map(TC_AP_CLK_PHYS, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    g_Gpio  = Map(TC_GPIO_PHYS, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    Square(c, 0, 0x00FFFFFF);
    if (!g_Spi || !g_ApbEb || !g_ApClk || !g_Gpio) return STATUS_INSUFFICIENT_RESOURCES;

    // El UEFI ya dejo el chip con su firmware corriendo; solo reconfiguramos el SPI.
    {
        volatile UCHAR *n = Map(LCDNAME_PHYS, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        if (n) { g_Fts = FtEsPanel ((const volatile char *)n + 0xF00) != 0; MmUnmapIoSpace((PVOID)n, 0x1000); }
    }
    if (g_Fts) {
        FtSpiInit();
        for (id = 0; id < 5 && !c->SpiOk; id++) c->SpiOk = FtVivo() != 0;
        g_Eic = Map(EIC_PHYS, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        FtAvisoInit();
        {
            WDFKEY k;
            DECLARE_CONST_UNICODE_STRING(nom, L"Sensible");
            if (NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &k))) {
                if (!NT_SUCCESS(WdfRegistryQueryULong(k, &nom, &g_Sensible))) g_Sensible = 0;
                WdfRegistryClose(k);
            }
        }
        if (c->SpiOk) for (id = 0; id < 5 && !g_SensibleOk; id++) g_SensibleOk = FtPone (0xC0, g_Sensible ? 1 : 0) == 0;
    } else {
        TcSpiInit();
        id = HxReadId();
        c->SpiOk = ((id >> 8) == 0x8310);
    }
#ifdef WINSOC_FAKE
hid:
#endif

    st = HmInit(dev, &c->Hid, g_Desc, sizeof(g_Desc), 0x5753, 0x0002, WtGetFeature);
    if (!NT_SUCCESS(st)) return st;
    c->Hid.DiagKey = L"WinsocTouch\\Diag";                 // v1.8: pistas en el registro
    HmDiag(&c->Hid, L"Version", 0x270);
    HmDiag(&c->Hid, L"Focaltech", g_Fts);
    HmDiag(&c->Hid, L"SpiOk", c->SpiOk);
    if (g_Fts) {
        WDF_WORKITEM_CONFIG wc;
        HmDiag(&c->Hid, L"Sensible", g_Sensible);
        HmDiag(&c->Hid, L"SensibleOk", g_SensibleOk);
        WDF_WORKITEM_CONFIG_INIT(&wc, WtInforme);
        WDF_OBJECT_ATTRIBUTES_INIT(&attr);
        attr.ParentObject = dev;
        if (!NT_SUCCESS(WdfWorkItemCreate(&wc, &attr, &c->Informe))) c->Informe = NULL;
        if (!NT_SUCCESS(PoRegisterPowerSettingCallback(NULL, &GUID_ACDC_POWER_SOURCE, WtEnergia, NULL, &c->Energia))) c->Energia = NULL;
    }

    WDF_TIMER_CONFIG_INIT_PERIODIC(&tcfg, WtTimer, POLL_MS);
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = dev;
    return WdfTimerCreate(&tcfg, &attr, &c->Timer);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, WtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
