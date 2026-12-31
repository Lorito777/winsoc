/*
  WINSOC - WinsocSensor.sys: el sensor de movimiento (Bosch BMI320) como sensor normal de Windows.
  Pila: SensorsHid (Windows) -> hidclass -> mshidkmdf -> WinsocSensor. Windows gira la pantalla solo.
  El sensor va por los cables I2C 2, que de fabrica son del cerebro chiquito (que en Windows esta dormido). Se mueve un selector
  de los pines hacia el procesador, y al salir se devuelve. No toca reguladores, voltajes ni frecuencias.
*/
#include <ntddk.h>
#include <wdf.h>
#include "WinsocHidMini.h"
#include "sensor_hid.h"
#define PIN_SEL  0x18            /* 0x32450018, bits 6-8: 1 = cerebro chiquito, 0 = procesador */
#define SOLO2    (7u << 6)
#define DIR      0x69

typedef struct { HIDMINI Hid; WDFTIMER Reloj; } DEV_CTX, *PDEV_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEV_CTX, GetCtx)
static PHIDMINI HmGet(WDFDEVICE d) { return &GetCtx(d)->Hid; }
DRIVER_INITIALIZE DriverEntry;
static volatile UCHAR *g_b, *g_pin; static ULONG g_sel, g_mal; static BOOLEAN g_puse, g_prendi, g_visto;
static volatile LONG g_andando, g_ya; static KSPIN_LOCK g_c; static PDEV_CTX g_d;
static PROPIEDADES g_p = { 1, 1, 1, 2, 2, 100, 20, 2000, -2000 };        /* integrado, sin avisar todavia, prendido (D0), listo */
static LECTURA g_u = { 1, 2, 4, 0, 0, 0 }; static ULONG g_mandadas, g_puestas, g_sano;

static ULONG L(ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(g_b + o)); }
static VOID E(ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(g_b + o), v); }
static volatile UCHAR *Ventana(ULONG d) { PHYSICAL_ADDRESS p; p.QuadPart = d; return (volatile UCHAR *)MmMapIoSpaceEx(p, 0x1000, PAGE_READWRITE | PAGE_NOCACHE); }
static ULONG Mira(ULONG d) { volatile UCHAR *v = Ventana(d & ~0xFFFu); ULONG x = 0; if (v) { x = READ_REGISTER_ULONG((volatile ULONG *)(v + (d & 0xFFF))); MmUnmapIoSpace((PVOID)v, 0x1000); } return x; }

static UCHAR g_dir = DIR;
static ULONG Mensaje(BOOLEAN leer, UCHAR *b, ULONG n, BOOLEAN fin)       /* 0 = bien, 1 = nadie contesto, 2 = trabado */
{
    ULONG t, s = 0, i, c;
    E(0x2C, 1); E(0x04, (ULONG)g_dir << 1); E(0x08, n);
    c = L(0) & ~(1u << 3 | 1u << 20 | 1u << 9 | 1u << 10);
    if (leer) c |= 1u << 3;
    if (!fin) c |= 1u << 20;
    E(0, c);
    if (!leer) for (i = 0; i < n; i++) WRITE_REGISTER_UCHAR(g_b + 0x10, b[i]);
    E(0x14, L(0x14) & ~4u); E(0, L(0) | 1);
    for (t = 0; t < 5000; t++) { s = L(0x14); if (s & 4) break; KeStallExecutionProcessor(1); }
    E(0x14, s & ~6u); E(0, L(0) & ~1u);
    if (!(s & 4)) return 2;
    if (s & 2) return 1;
    if (leer) for (i = 0; i < n; i++) b[i] = READ_REGISTER_UCHAR(g_b + 0x0C);
    return 0;
}
static ULONG Lee16(UCHAR reg, SHORT *x, ULONG n)                         /* el BMI320 manda 2 bytes de relleno antes de los datos */
{
    UCHAR b[8]; ULONG i, r = Mensaje(FALSE, &reg, 1, FALSE);
    if (!r) r = Mensaje(TRUE, b, 2 + 2 * n, TRUE);
    if (!r) for (i = 0; i < n; i++) x[i] = (SHORT)(b[2 + 2 * i] | b[3 + 2 * i] << 8);
    return r;
}
static ULONG Pon16(UCHAR reg, ULONG v) { UCHAR b[3]; b[0] = reg; b[1] = (UCHAR)v; b[2] = (UCHAR)(v >> 8); return Mensaje(FALSE, b, 3, TRUE); }
static VOID Despierta(BOOLEAN si);
static VOID Suelta(VOID)
{
    if (g_b && g_prendi) Pon16(0x20, 0);
    if (g_pin && g_puse) { WRITE_REGISTER_ULONG((volatile ULONG *)(g_pin + PIN_SEL), g_sel); Despierta(FALSE); }
    if (g_b) { E(0, 0); MmUnmapIoSpace((PVOID)g_b, 0x1000); }
    if (g_pin) MmUnmapIoSpace((PVOID)g_pin, 0x1000);
    g_b = g_pin = NULL; g_puse = g_prendi = FALSE;
}
/* Segun como prenda la tablet, el cerebro chiquito (CM4) queda apagado o queda prendido y dormido, sin nada que hacer (0x327D0124: bit 6 = dormido, 5 = trabado).
   Dormido no usa los cables. Se mira 20 veces en 10 ms, para no confundir una siestica con estar libre */
static BOOLEAN Dormido(VOID) { ULONG i; for (i = 0; i < 20; i++) { if (!(Mira(0x327D0124) & 0x60)) return FALSE; KeStallExecutionProcessor(500); } return TRUE; }
/* los dos cables (SCL2 y SDA2) tienen "modo dormir": bits 13 a 17 dicen con quien se duermen, y el 17 es el cerebro chiquito. Si el esta dormido, el cable no pasa nada */
static ULONG g_det, g_sueno[2]; static BOOLEAN g_desperte; static const ULONG SUENO[2] = { 0x63C, 0x640 };
static VOID Despierta(BOOLEAN si)
{
    ULONG i;
    for (i = 0; i < 2; i++) { volatile ULONG *r = (volatile ULONG *)(g_pin + SUENO[i]); if (si) { g_sueno[i] = READ_REGISTER_ULONG(r); WRITE_REGISTER_ULONG(r, g_sueno[i] & ~(0x1Fu << 13)); } else if (g_desperte) WRITE_REGISTER_ULONG(r, g_sueno[i]); }
    g_desperte = si;
}
static BOOLEAN Saluda(VOID)                                                             /* insiste: si lo dejaron a mitad de una frase, las primeras veces no contesta */
{
    ULONG i, r = 0; SHORT id = 0;
    for (i = 0; i < 6; i++) { r = Lee16(0, &id, 1); if (!r && (id & 0xFF) == 0x41) { g_det = 0x100 | i; return TRUE; } KeStallExecutionProcessor(300); }
    g_det = r | (ULONG)(id & 0xFF) << 4; g_dir = 0x68; r = Lee16(0, &id, 1); g_det |= r << 12 | (ULONG)(id & 0xFF) << 16 | (L(0x14) & 0xFF) << 24; g_dir = DIR; return FALSE;
}
static ULONG g_antes, g_queda;
static VOID Prepara(VOID)
{
    ULONG d = 26000000 / 400000 - 1;
    E(0, 1u << 8); E(0, L(0) | 15u << 16 | 4u << 12);
    E(0x20, (d * 4 / 5) << 16 | d * 6 / 5); E(0x24, 0); E(0x28, 4 * 26); E(0x2C, 1);
    E(0x14, L(0x14) & ~4u); E(0, L(0) | 1u << 2 | 1u << 1 | 1u << 21 | 1u << 22);
}
static ULONG Prende(VOID)
{
    ULONG f = 0; SHORT id;
    if (!(Mira(0x327D0004) >> 11 & 1) || !(Mira(0x71000000) >> 11 & 1)) return 3;       /* sin luz no se toca */
    if (!(Mira(0x327D008C) & 1) && !Dormido()) return 2;                                 /* el cerebro chiquito esta ocupado: los cables son de el */
    g_pin = Ventana(0x32450000); g_b = Ventana(0x70500000);
    if (!g_pin || !g_b) { if (g_b) { MmUnmapIoSpace((PVOID)g_b, 0x1000); g_b = NULL; } Suelta(); return 7; }
    g_sel = READ_REGISTER_ULONG((volatile ULONG *)(g_pin + PIN_SEL));
    if ((g_sel & SOLO2) != 1u << 6) { MmUnmapIoSpace((PVOID)g_b, 0x1000); g_b = NULL; Suelta(); return 1; }     /* no es como lo conozco */
    Prepara(); id = 0; g_antes = Lee16(0, &id, 1) | (L(0x14) & 0xFF) << 4;                /* sin los cables, para saber si el que falla es el controlador */
    g_puse = TRUE; Despierta(TRUE); WRITE_REGISTER_ULONG((volatile ULONG *)(g_pin + PIN_SEL), g_sel & ~SOLO2); KeStallExecutionProcessor(50); Prepara(); g_queda = READ_REGISTER_ULONG((volatile ULONG *)(g_pin + SUENO[1]));
    if (READ_REGISTER_ULONG((volatile ULONG *)(g_pin + PIN_SEL)) != (g_sel & ~SOLO2)) f = 4;
    else if (!Saluda()) f = 5;
    else { g_prendi = TRUE; if (Pon16(0x20, 0x3206)) f = 6; }                           /* poco gasto, 25 por segundo, hasta 2 g */
    if (f) Suelta();
    return f;
}

static PROPIEDADES g_hist[8];                                                             /* lo ultimo que pidio Windows, para el informe */
static BOOLEAN DaPropiedades(UCHAR id, PUCHAR b, ULONG n, ULONG *sale)
{
    KIRQL k; if (id != 1 || n < sizeof g_p) return FALSE;
    KeAcquireSpinLock(&g_c, &k); RtlCopyMemory(b, &g_p, sizeof g_p); KeReleaseSpinLock(&g_c, k); *sale = sizeof g_p; return TRUE;
}
static BOOLEAN DaLectura(UCHAR id, PUCHAR b, ULONG n, ULONG *sale)
{
    KIRQL k; if (id != 1 || n < sizeof g_u) return FALSE;
    KeAcquireSpinLock(&g_c, &k); RtlCopyMemory(b, &g_u, sizeof g_u); KeReleaseSpinLock(&g_c, k); *sale = sizeof g_u; return TRUE;
}
static VOID PonPropiedades(UCHAR id, const UCHAR *b, ULONG n)
{
    PROPIEDADES q; KIRQL k; if (id != 1 || n < sizeof q) return;
    RtlCopyMemory(&q, b, sizeof q);
    KeAcquireSpinLock(&g_c, &k);
    if (q.Avisa >= 1 && q.Avisa <= 6) g_p.Avisa = q.Avisa;
    if (q.Energia >= 1 && q.Energia <= 6) g_p.Energia = q.Energia;
    if (q.Cada) g_p.Cada = q.Cada;
    g_p.Cambio = q.Cambio; g_hist[g_puestas % 8] = q;
    KeReleaseSpinLock(&g_c, k);
    InterlockedExchange(&g_ya, 1); InterlockedIncrement((volatile LONG *)&g_puestas);     /* la proxima lectura se manda si o si */
}

static ULONG Intentos(BOOLEAN bien);
static VOID Tic(WDFTIMER t)                                                             /* corre a PASSIVE, de a uno: el reloj se vuelve a dar cuerda al final */
{
    static ULONG vueltas; SHORT s[3]; LECTURA r; KIRQL k; ULONG cada, f; BOOLEAN avisa; int lim, dx, dy, dz;
    if (!g_andando) return;
    if (g_sano < 100 && ++g_sano == 100) Intentos(TRUE);                                 /* unos 10 segundos o mas andando: todo bien */
    KeAcquireSpinLock(&g_c, &k); cada = g_p.Cada; lim = g_p.Cambio; avisa = g_p.Avisa > 1; r = g_u; KeReleaseSpinLock(&g_c, k);
    if (cada < 40) cada = 40;                                                           /* el sensor va a 25 por segundo */
    if (cada > 1000) cada = 1000;
    if (lim < 4) lim = 4;                                                               /* menos que eso es puro temblor */
    if (!g_b) {                                                                         /* se perdio: cada 5 segundos se intenta de nuevo */
        f = Prende(); HmDiag(&g_d->Hid, L"Fallo", f); HmDiag(&g_d->Hid, L"Detalle", g_det); g_mal = 0; if (f) cada = 5000;
    } else if (!avisa) cada = 200;                                                      /* nadie lo esta usando */
    else if (Lee16(3, s, 3) || s[0] == -32768 || s[1] == -32768) { if (++g_mal >= 10) Suelta(); }
    else {
        g_mal = 0; AWindows(s[0] * 1000 / 16384, s[1] * 1000 / 16384, s[2] * 1000 / 16384, &r);
        dx = r.X - g_u.X; dy = r.Y - g_u.Y; dz = r.Z - g_u.Z; if (dx < 0) dx = -dx; if (dy < 0) dy = -dy; if (dz < 0) dz = -dz;
        if (InterlockedExchange(&g_ya, 0) || dx >= lim || dy >= lim || dz >= lim) {
            KeAcquireSpinLock(&g_c, &k); g_u = r; KeReleaseSpinLock(&g_c, k); HmSubmit(&g_d->Hid, &r, sizeof r); g_mandadas++;
        }
    }
    if (++vueltas % 64 == 1 && vueltas < 20000) { { static const PCWSTR n[8] = { L"H0", L"H1", L"H2", L"H3", L"H4", L"H5", L"H6", L"H7" }; ULONG i; for (i = 0; i < 8; i++) HmDiag(&g_d->Hid, n[i], (ULONG)g_hist[i].Avisa << 28 | (ULONG)g_hist[i].Energia << 24 | (g_hist[i].Cada & 0xFFF) << 12 | (g_hist[i].Cambio & 0xFFF)); } HmDiag(&g_d->Hid, L"Mandadas", g_mandadas); HmDiag(&g_d->Hid, L"Puestas", g_puestas); HmDiag(&g_d->Hid, L"Avisa", g_p.Avisa); HmDiag(&g_d->Hid, L"Energia", g_p.Energia); HmDiag(&g_d->Hid, L"Cada", g_p.Cada); HmDiag(&g_d->Hid, L"Cambio", g_p.Cambio); HmDiag(&g_d->Hid, L"X", (ULONG)(LONG)g_u.X); HmDiag(&g_d->Hid, L"Y", (ULONG)(LONG)g_u.Y); HmDiag(&g_d->Hid, L"Z", (ULONG)(LONG)g_u.Z); }
    if (g_andando) WdfTimerStart(t, WDF_REL_TIMEOUT_IN_MS(cada));
}
/* Seguro: cuenta los arranques que no llegaron a buen puerto. Si van 3 seguidos, el driver no toca nada (y asi Windows siempre puede prender) */
static ULONG Intentos(BOOLEAN bien)
{
    WDFKEY k; ULONG n = 0; DECLARE_CONST_UNICODE_STRING(nom, L"Intentos");
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &k))) return 0;
    if (!NT_SUCCESS(WdfRegistryQueryULong(k, &nom, &n))) n = 0;
    if (bien || n < 3) { WdfRegistryAssignULong(k, &nom, bien ? 0 : n + 1); ZwFlushKey(WdfRegistryWdmGetHandle(k)); }
    WdfRegistryClose(k); return n;
}
static NTSTATUS Entra(WDFDEVICE dev, WDF_POWER_DEVICE_STATE antes)
{
    PDEV_CTX c = GetCtx(dev); ULONG f; UNREFERENCED_PARAMETER(antes);
    if (!g_visto && Intentos(FALSE) >= 3) { HmDiag(&c->Hid, L"Fallo", 8); return STATUS_DEVICE_NOT_READY; }
    f = Prende();
    HmDiag(&c->Hid, L"Fallo", f); HmDiag(&c->Hid, L"Detalle", g_det); HmDiag(&c->Hid, L"Scl", g_sueno[0]); HmDiag(&c->Hid, L"Antes", g_antes); HmDiag(&c->Hid, L"Queda", g_queda); HmDiag(&c->Hid, L"Sda", g_sueno[1]); HmDiag(&c->Hid, L"Cerebro", Mira(0x327D008C) << 16 | Mira(0x327D0124));
    if (f && f != 2 && !(f == 5 && !(Mira(0x327D008C) & 1)) && !g_visto) { Intentos(TRUE); return STATUS_DEVICE_NOT_READY; }                                /* la primera vez tiene que estar. Despues se insiste */
    g_visto = TRUE; g_mal = 0; InterlockedExchange(&g_ya, 1); InterlockedExchange(&g_andando, 1);
    WdfTimerStart(c->Reloj, WDF_REL_TIMEOUT_IN_MS(100)); return STATUS_SUCCESS;
}
static NTSTATUS Sale(WDFDEVICE dev, WDF_POWER_DEVICE_STATE a)
{
    PDEV_CTX c = GetCtx(dev); UNREFERENCED_PARAMETER(a);
    InterlockedExchange(&g_andando, 0); WdfTimerStop(c->Reloj, TRUE); WdfTimerStop(c->Reloj, TRUE);      /* dos veces: la primera pudo pillarlo dandose cuerda */
    Suelta(); return STATUS_SUCCESS;
}
static VOID SeFue(WDFOBJECT o) { if (g_d == GetCtx(o)) { g_d = NULL; g_visto = FALSE; } }
static NTSTATUS Agrega(WDFDRIVER d, PWDFDEVICE_INIT ini)
{
    WDF_PNPPOWER_EVENT_CALLBACKS e; WDF_OBJECT_ATTRIBUTES a; WDF_TIMER_CONFIG t; WDFDEVICE dev; NTSTATUS s; PDEV_CTX c; UNREFERENCED_PARAMETER(d);
    if (g_d) return STATUS_DEVICE_ALREADY_ATTACHED;                                     /* solo hay un sensor */
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&e); e.EvtDeviceD0Entry = Entra; e.EvtDeviceD0Exit = Sale; WdfDeviceInitSetPnpPowerEventCallbacks(ini, &e); HmPreCreate(ini);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, DEV_CTX); a.EvtCleanupCallback = SeFue;
    if (!NT_SUCCESS(s = WdfDeviceCreate(&ini, &a, &dev))) return s;
    c = GetCtx(dev);
    if (!NT_SUCCESS(s = HmInit(dev, &c->Hid, g_Desc, sizeof g_Desc, 0x5753, 0x0003, DaPropiedades))) return s;
    c->Hid.SetFeature = PonPropiedades; c->Hid.GetInput = DaLectura; c->Hid.DiagKey = L"WinsocSensor\\Diag"; HmDiag(&c->Hid, L"Version", 0x113);
    WDF_TIMER_CONFIG_INIT(&t, Tic); t.AutomaticSerialization = FALSE; WDF_OBJECT_ATTRIBUTES_INIT(&a); a.ParentObject = dev; a.ExecutionLevel = WdfExecutionLevelPassive;
    if (!NT_SUCCESS(s = WdfTimerCreate(&t, &a, &c->Reloj))) return s;
    g_d = c; return STATUS_SUCCESS;
}
NTSTATUS DriverEntry(PDRIVER_OBJECT o, PUNICODE_STRING r) { WDF_DRIVER_CONFIG c; KeInitializeSpinLock(&g_c); WDF_DRIVER_CONFIG_INIT(&c, Agrega); return WdfDriverCreate(o, r, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE); }
