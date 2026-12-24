/*
  WINSOC - WinsocKeys.sys
  Los botones de la Galaxy Tab A8 (Unisoc T618) como teclado para Windows.

  Lee los mismos registros que el UEFI de WINSOC:
    - Volumen -  : PMIC SC2730, EIC linea 4 (activo alto), por el bus ADI
    - Power      : PMIC SC2730, EIC linea 1 (activo bajo), por el bus ADI
    - Volumen +  : GPIO 125 del procesador (activo bajo)
  y los entrega como un teclado HID (filtro inferior de mshidkmdf.sys, ver WinsocHidMini.h).

  Combinaciones (la tecla se decide al SOLTAR los botones):
    Vol+                -> Flecha arriba
    Vol-                -> Flecha abajo
    Power (corto)       -> Enter
    Power (1 a 4 s)     -> Espacio   (marcar casillas, ej. "Acepto la licencia")
    Power (>= 4 s)      -> APAGAR la tablet (los cuadritos se ponen rojos uno por uno)
    Vol+ y Vol-         -> Esc
    Vol- y Power        -> Tab        (siguiente boton)
    Vol+ y Power        -> Shift+Tab  (boton anterior)
    Los tres botones    -> Shift+F10  (abre la consola del instalador)
*/

#include <ntddk.h>
#include <wdf.h>
#include <initguid.h>
DEFINE_GUID(WSC_GUID_HID, 0x4D1E55B2, 0xF16F, 0x11CF, 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30);
DEFINE_GUID(WSC_GUID_KBD, 0x884b96c3, 0x56ef, 0x11d1, 0xbc, 0x8c, 0x00, 0xa0, 0xc9, 0x14, 0x05, 0xdd);
DEFINE_GUID(WSC_GUID_MOU, 0x378de44c, 0x56ef, 0x11d1, 0xbc, 0x8c, 0x00, 0xa0, 0xc9, 0x14, 0x05, 0xdd);
DEFINE_GUID(WSC_GUID_DISK, 0x53f56307, 0xb6bf, 0x11d0, 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b);

#define ADI_PHYS        0x32100000ULL
#define ADI_SIZE        0x30000
#define ADI_RD_CMD      0x28
#define ADI_RD_DATA     0x2C
#define ADI_FIFO_STS    0x30
#define ADI_FIFO_EMPTY  (1u << 10)
#define ADI_FIFO_FULL   (1u << 11)
#define ADI_RD_BUSY     (1u << 31)
#define ADI_SLAVE       0x20000

#define PMIC_EIC_DATA   0x280
#define PMIC_EIC_DMSK   0x284
#define EIC_VOLDOWN     4
#define EIC_POWER       1

#define GPIO_PHYS       0x32070000ULL
#define GPIO_SIZE       0x1000
#define GPIO_VOLUP      125
#define GPIO_BANK_OFF   ((GPIO_VOLUP / 16) * 0x80)
#define GPIO_BIT        (1u << (GPIO_VOLUP % 16))
#define GPIO_DATA       0x00
#define GPIO_DMSK       0x04
#define GPIO_DIR        0x08
#define GPIO_INEN       0x28

#define KEY_UP          1u
#define KEY_DOWN        2u
#define KEY_POWER       4u

#define POLL_MS         20
#define LONG_TICKS      (1000 / POLL_MS)
#define OFF_TICKS       (10000 / POLL_MS)   // v3: apagado forzado solo si Power se mantiene 10 s

// No sale en los encabezados del WDK pero ntoskrnl lo exporta
NTSYSAPI NTSTATUS NTAPI NtShutdownSystem(ULONG Action);   // 2 = ShutdownPowerOff

// Codigos HID de teclado
#define HID_ENTER       0x28
#define HID_ESC         0x29
#define HID_TAB         0x2B
#define HID_SPACE       0x2C
#define HID_DOWN        0x51
#define HID_UP          0x52
#define MOD_LSHIFT      0x02

// Diagnostico en pantalla: cuadritos en la esquina de la memoria de video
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
#define C_WHITE         0x00FFFFFF
#define C_GREEN         0x0000E000
#define C_RED           0x00FF0000
#define C_YELLOW        0x00FFD000
#define C_BLUE          0x003080FF
#define C_GRAY          0x00404040

#include "WinsocHidMini.h"

typedef struct _DEV_CTX {
    volatile ULONG *Fb;
    ULONG           Reports;
    volatile UCHAR *Adi;
    volatile UCHAR *Gpio;
    volatile UCHAR *Hwl;          // v2.2: candado de hardware 31 (compartido con WinsocBateria)
    ULONG           LastEic;
    HIDMINI         Hid;
    WDFTIMER        Timer;
    ULONG           Chord;
    ULONG           PowerTicks;
    ULONG           HoldVol;
    BOOLEAN         ShuttingDown;
    WDFWORKITEM     OffItem;
    BOOLEAN         HwOk;
    KEVENT          DiagStop;
    PVOID           DiagThr;
} DEV_CTX, *PDEV_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEV_CTX, GetCtx)
static PHIDMINI HmGet(WDFDEVICE d) { return &GetCtx(d)->Hid; }

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD WkDeviceAdd;
EVT_WDF_OBJECT_CONTEXT_CLEANUP WkCleanup;
EVT_WDF_TIMER WkTimer;
EVT_WDF_WORKITEM WkOff;

// Apagado: Windows guarda lo que tenga en cache y pide PSCI SYSTEM_OFF;
// el hipervisor de WINSOC lo convierte en "apagar" del PMIC.
VOID WkOff(WDFWORKITEM Item)
{
    UNREFERENCED_PARAMETER(Item);
    NtShutdownSystem(2);
}
EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT WkIoInit;

// Cuadrito n (0..7) en la fila de arriba de la pantalla
static VOID Square(PDEV_CTX c, ULONG n, ULONG color)
{
    ULONG x, y, x0 = 16 + n * (SQ + 12), y0 = 16;
    if (c->Fb == NULL) return;
    for (y = y0; y < y0 + SQ; y++)
        for (x = x0; x < x0 + SQ; x++)
            c->Fb[y * FB_W + x] = color;
}

// v3: botones de TABLET de verdad (no teclado):
//  ID 1 = Consumer Control: Subir volumen (0xE9), Bajar volumen (0xEA)
//  ID 2 = System Control:   Boton de encendido (System Power Down 0x81)
static const UCHAR g_ReportDescriptor[] = {
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x01,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02,
    0x09, 0xE9, 0x09, 0xEA, 0x81, 0x02,
    0x95, 0x06, 0x81, 0x03,
    0xC0,
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, 0x02,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01,
    0x09, 0x81, 0x81, 0x02,
    0x95, 0x07, 0x81, 0x03,
    0xC0
};

static ULONG Rd32(volatile UCHAR *b, ULONG off)            { return READ_REGISTER_ULONG((volatile ULONG *)(b + off)); }
static VOID  Wr32(volatile UCHAR *b, ULONG off, ULONG v)   { WRITE_REGISTER_ULONG((volatile ULONG *)(b + off), v); }

// v2.2: el bus ADI lo usa tambien WinsocBateria -> candado de hardware de Unisoc
#define HWLOCK_PHYS   0x327F0000ULL
#define HWLOCK_TOKEN  (0x800 + 4 * 31)
#define HWLOCK_FREE   0x55AA10C5
static BOOLEAN HwLock(PDEV_CTX c)
{
    ULONG i;
    if (!c->Hwl) return TRUE;
    for (i = 0; i < 200; i++) {               // ~200 us como mucho (la bateria tarda ~5 us)
        if (Rd32(c->Hwl, HWLOCK_TOKEN) == 0) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}
static VOID HwUnlock(PDEV_CTX c) { if (c->Hwl) Wr32(c->Hwl, HWLOCK_TOKEN, HWLOCK_FREE); }

// v2.3: el bloque de candados necesita su reloj (AON_APB 0x04 bit 10 "splk-eb").
// Se prende con el registro "set" (0x1004) y se confirma; si no prende, NO se usa el candado.
static volatile UCHAR *MapLockSafe(VOID)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *aon, *hl = NULL;
    pa.QuadPart = 0x327D0000ULL;
    aon = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!aon) return NULL;
    WRITE_REGISTER_ULONG((volatile ULONG *)(aon + 0x1004), 1u << 10);
    KeStallExecutionProcessor(10);
    if (READ_REGISTER_ULONG((volatile ULONG *)(aon + 0x04)) & (1u << 10)) {
        pa.QuadPart = 0x327F0000ULL;
        hl = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    MmUnmapIoSpace((PVOID)aon, 0x2000);
    return hl;
}


static BOOLEAN AdiReadRaw(PDEV_CTX c, ULONG reg, ULONG *val)
{
    ULONG t, v;
    Wr32(c->Adi, ADI_RD_CMD, (ULONG)(ADI_PHYS + ADI_SLAVE + reg));
    for (t = 0; t < 100000; t++) {
        v = Rd32(c->Adi, ADI_RD_DATA);
        if (!(v & ADI_RD_BUSY)) { *val = v & 0xFFFF; return TRUE; }
    }
    return FALSE;
}
static BOOLEAN AdiRead(PDEV_CTX c, ULONG reg, ULONG *val)
{
    BOOLEAN ok;
    if (!HwLock(c)) return FALSE;
    ok = AdiReadRaw(c, reg, val);
    HwUnlock(c);
    return ok;
}

static BOOLEAN AdiWriteRaw(PDEV_CTX c, ULONG reg, ULONG val);
static BOOLEAN AdiWrite(PDEV_CTX c, ULONG reg, ULONG val)
{
    BOOLEAN ok;
    if (!HwLock(c)) return FALSE;
    ok = AdiWriteRaw(c, reg, val);
    HwUnlock(c);
    return ok;
}

static BOOLEAN AdiWriteRaw(PDEV_CTX c, ULONG reg, ULONG val)
{
    ULONG t;
    for (t = 0; t < 100000; t++) {
        if (Rd32(c->Adi, ADI_FIFO_STS) & ADI_FIFO_EMPTY) break;
    }
    for (t = 0; t < 100000; t++) {
        if (!(Rd32(c->Adi, ADI_FIFO_STS) & ADI_FIFO_FULL)) {
            Wr32(c->Adi, ADI_SLAVE + reg, val);
            return TRUE;
        }
    }
    return FALSE;
}

static ULONG ReadButtons(PDEV_CTX c)
{
    ULONG keys = 0, eic;
#ifdef WINSOC_FAKE
    // Prueba en el emulador: cada 8 s "presiona" los tres botones (Shift+F10)
    static ULONG t;
    t++;
#ifdef WINSOC_FAKE_OFF
    if (t >= 4000) return (t < 4400) ? KEY_POWER : 0;   // a los 80 s: Power sostenido 8 s
#endif
    return ((t % 400) >= 300 && (t % 400) < 305) ? (KEY_UP | KEY_DOWN | KEY_POWER) : 0;
#endif
    if (!c->HwOk) return 0;
    if (AdiRead(c, PMIC_EIC_DATA, &eic)) c->LastEic = eic;
    else eic = c->LastEic;                       // bus ocupado: se repite la ultima lectura
    {
        if (eic & (1u << EIC_VOLDOWN)) keys |= KEY_DOWN;
        if (!(eic & (1u << EIC_POWER))) keys |= KEY_POWER;
    }
    if (!(Rd32(c->Gpio, GPIO_BANK_OFF + GPIO_DATA) & GPIO_BIT)) keys |= KEY_UP;
    return keys;
}

static VOID SendVol(PDEV_CTX c, ULONG keys)
{
    UCHAR r[2] = { 1, 0 };
    if (keys & KEY_UP)   r[1] |= 1;
    if (keys & KEY_DOWN) r[1] |= 2;
    c->Reports++;
    HmSubmit(&c->Hid, r, sizeof(r));
}
static VOID SendPower(PDEV_CTX c, BOOLEAN down)
{
    UCHAR r[2] = { 2, (UCHAR)(down ? 1 : 0) };
    c->Reports++;
    HmSubmit(&c->Hid, r, sizeof(r));
}

VOID WkTimer(WDFTIMER Timer)
{
    PDEV_CTX c = GetCtx(WdfTimerGetParentObject(Timer));
    ULONG keys = ReadButtons(c);
    ULONG vol = keys & (KEY_UP | KEY_DOWN), pvol = c->Chord & (KEY_UP | KEY_DOWN);

    // volumen: pulsar/soltar como un control de verdad + repeticion si se mantiene
    if (vol != pvol) { SendVol(c, vol); c->HoldVol = 0; }
    else if (vol) {
        c->HoldVol++;
        if (c->HoldVol >= 25 && ((c->HoldVol - 25) % 8) == 0) { SendVol(c, 0); SendVol(c, vol); }   // tras 0,5 s, cada 160 ms
    }

    // encendido: el boton de encendido de Windows (lo que diga "Opciones de energia")
    if ((keys & KEY_POWER) && !(c->Chord & KEY_POWER)) { SendPower(c, TRUE); c->PowerTicks = 0; }
    if (!(keys & KEY_POWER) && (c->Chord & KEY_POWER)) SendPower(c, FALSE);
    if (keys & KEY_POWER) {
        c->PowerTicks++;
        if (c->PowerTicks >= OFF_TICKS && !c->ShuttingDown) {   // 10 s: apagado de emergencia
            c->ShuttingDown = TRUE;
            WdfWorkItemEnqueue(c->OffItem);
        }
    }
    c->Chord = keys;
}

// Fila 3 (abajo): cuantos dispositivos HID / teclados ve Windows.
// Cuadritos cian = HID, magenta = teclados, amarillo = ratones, blanco = discos (max 12 cada uno)
static ULONG CountIfaces(const GUID *g)
{
    PWSTR list = NULL, q;
    ULONG n = 0;
    if (!NT_SUCCESS(IoGetDeviceInterfaces(g, NULL, 0, &list)) || list == NULL) return 0;
    for (q = list; *q; q += wcslen(q) + 1) n++;
    ExFreePool(list);
    return n;
}

static VOID Row(PDEV_CTX c, ULONG row, ULONG n, ULONG color)
{
    ULONG i, x, y, x0, y0 = 16 + row * 30;
    if (c->Fb == NULL) return;
    for (i = 0; i < 12; i++) {
        x0 = 16 + i * 30;
        for (y = y0; y < y0 + 24; y++)
            for (x = x0; x < x0 + 24; x++)
                c->Fb[(y + 140) * FB_W + x] = (i < n) ? color : 0x00202020;
    }
}

static KSTART_ROUTINE DiagThread;
static VOID DiagThread(PVOID ctx)
{
    PDEV_CTX c = (PDEV_CTX)ctx;
    LARGE_INTEGER t;
    t.QuadPart = -20000000LL;   // 2 s
    do {
        Row(c, 0, CountIfaces(&WSC_GUID_HID), 0x0000E0E0);
        Row(c, 1, CountIfaces(&WSC_GUID_KBD), 0x00E000E0);
        Row(c, 2, CountIfaces(&WSC_GUID_MOU), 0x00E0E000);
        Row(c, 3, CountIfaces(&WSC_GUID_DISK), 0x00FFFFFF);   // discos (blanco)
    } while (KeWaitForSingleObject(&c->DiagStop, Executive, KernelMode, FALSE, &t) == STATUS_TIMEOUT);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

VOID WkCleanup(WDFOBJECT Object)
{
    PDEV_CTX c = GetCtx(Object);
    if (c->Timer) WdfTimerStop(c->Timer, TRUE);
    if (c->DiagThr) {   // el hilo debe terminar ANTES de que se descargue el driver
        KeSetEvent(&c->DiagStop, 0, FALSE);
        KeWaitForSingleObject(c->DiagThr, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->DiagThr);
        c->DiagThr = NULL;
    }
    if (c->Adi)   MmUnmapIoSpace((PVOID)c->Adi, ADI_SIZE);
    if (c->Hwl)   { MmUnmapIoSpace((PVOID)c->Hwl, 0x1000); c->Hwl = NULL; }
    if (c->Gpio)  MmUnmapIoSpace((PVOID)c->Gpio, GPIO_SIZE);
    if (c->Fb)    MmUnmapIoSpace((PVOID)c->Fb, FB_SIZE);
}

NTSTATUS WkDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_TIMER_CONFIG tcfg;
    PHYSICAL_ADDRESS pa;
    WDFDEVICE dev;
    PDEV_CTX c;
    NTSTATUS st;
    ULONG v;

    WDF_PNPPOWER_EVENT_CALLBACKS pnp;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceSelfManagedIoInit = WkIoInit;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &pnp);
    HmPreCreate(Init);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, DEV_CTX);
    attr.EvtCleanupCallback = WkCleanup;
    st = WdfDeviceCreate(&Init, &attr, &dev);
    if (!NT_SUCCESS(st)) return st;
    c = GetCtx(dev);
    KeInitializeEvent(&c->DiagStop, NotificationEvent, FALSE);

#ifdef WINSOC_FAKE
    pa.QuadPart = FB_PHYS;
    c->Fb = NULL;   // SILENCIO: sin dibujos en pantalla
    goto hid;
#endif
    pa.QuadPart = ADI_PHYS;
    c->Adi = (volatile UCHAR *)MmMapIoSpaceEx(pa, ADI_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    {
        c->Hwl = MapLockSafe();                  // v2.3: solo si su reloj prende
        c->LastEic = 1u << EIC_POWER;            // "nada presionado" (power es activo bajo)
    }
    pa.QuadPart = GPIO_PHYS;
    c->Gpio = (volatile UCHAR *)MmMapIoSpaceEx(pa, GPIO_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = FB_PHYS;
    c->Fb = NULL;   // SILENCIO: sin dibujos en pantalla
    if (c->Adi == NULL || c->Gpio == NULL) return STATUS_INSUFFICIENT_RESOURCES;

    // Igual que el UEFI: habilitar la lectura de los tres botones
    if (AdiRead(c, PMIC_EIC_DMSK, &v)) {
        AdiWrite(c, PMIC_EIC_DMSK, v | (1u << EIC_VOLDOWN) | (1u << EIC_POWER));
        c->HwOk = TRUE;
    }
    Wr32(c->Gpio, GPIO_BANK_OFF + GPIO_DMSK, Rd32(c->Gpio, GPIO_BANK_OFF + GPIO_DMSK) | GPIO_BIT);
    Wr32(c->Gpio, GPIO_BANK_OFF + GPIO_DIR,  Rd32(c->Gpio, GPIO_BANK_OFF + GPIO_DIR) & ~GPIO_BIT);
    Wr32(c->Gpio, GPIO_BANK_OFF + GPIO_INEN, Rd32(c->Gpio, GPIO_BANK_OFF + GPIO_INEN) | GPIO_BIT);
    Square(c, 0, C_WHITE);       // primera senal de vida, antes de todo lo demas

#ifdef WINSOC_FAKE
hid:
#endif
    st = HmInit(dev, &c->Hid, g_ReportDescriptor, sizeof(g_ReportDescriptor), 0x5753, 0x0001, NULL);
    if (!NT_SUCCESS(st)) return st;

    WDF_TIMER_CONFIG_INIT_PERIODIC(&tcfg, WkTimer, POLL_MS);
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = dev;
    st = WdfTimerCreate(&tcfg, &attr, &c->Timer);
    if (!NT_SUCCESS(st)) return st;
    {
        WDF_WORKITEM_CONFIG wc;
        WDF_WORKITEM_CONFIG_INIT(&wc, WkOff);
        WDF_OBJECT_ATTRIBUTES_INIT(&attr);
        attr.ParentObject = dev;
        st = WdfWorkItemCreate(&wc, &attr, &c->OffItem);
        if (!NT_SUCCESS(st)) return st;
    }
    return STATUS_SUCCESS;
}

// El dispositivo ya arranco: encender el teclado virtual y empezar a leer botones
NTSTATUS WkIoInit(WDFDEVICE Device)
{
    PDEV_CTX c = GetCtx(Device);
    {
        HANDLE h;
        if (c->DiagThr == NULL &&
            NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, DiagThread, c))) {
            ObReferenceObjectByHandle(h, SYNCHRONIZE, NULL, KernelMode, &c->DiagThr, NULL);
            ZwClose(h);
        }
    }
    WdfTimerStart(c->Timer, WDF_REL_TIMEOUT_IN_MS(POLL_MS));
    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, WkDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
