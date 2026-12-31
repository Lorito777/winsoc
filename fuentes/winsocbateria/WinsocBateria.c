/*
  WINSOC - WinsocBateria: bateria de la Galaxy Tab A8 (SM-X200) para Windows.

  Lee el medidor de bateria (FGU) del PMIC Unisoc SC2730 por el bus ADI y se lo
  entrega a Windows con el modelo "battery miniclass" (battc.sys), igual que una
  bateria de portatil: icono en la barra de tareas, %, cargando / descargando.

  De donde salen los numeros (kernel GPL de Samsung, sc27xx_fuel_gauge.c y
  sc27xx-efuse.c, y el DTS de la tablet):
    - FGU en PMIC 0xC00: VOLTAGE 0x20, CURRENT 0x2C (ADC, 0 A = 8192)
    - calibracion en el eFuse del PMIC (0x300), bloque 3, bits 0..8
        cal_4200mv = campo + 6963 - 4096 - 256
        vol_1000mv_adc = round(cal_4200mv * 10 / 42)
        cur_1000ma_adc = round(vol_1000mv_adc * 4 * 10000 / 20000)
    - tabla OCV -> % del DTS (bateria de 6800 mAh, 4.38 V max)
  El % lo lleva medidor.h: contador de corriente del PMIC, ultimo % guardado en el PMIC y el voltaje solo al principio y al final.

  Acceso al ADI: el bus lo comparte con WinsocKeys (que lo lee cada 20 ms), asi que
  los dos usan el candado de hardware 31 de Unisoc (hwspinlock @0x327F0000).
  En el PMIC escribe lo mismo que Linux: relojes del medidor/eFuse/ADC, el valor del contador y los dos registros donde se guarda el %.
  Temperatura (v2.0): termistor de la bateria; limites en temp_bateria.h. En >= 50 C o <= 0 C pausa la carga.
*/
#include <ntddk.h>
#include <wdf.h>
#include <batclass.h>
#include "temp_bateria.h"
struct _AFC { volatile UCHAR *g; ULONG64 t, hz; ULONG peor; };
static __forceinline ULONG64 Tics(VOID) { ULONG64 v; __asm__ volatile("isb\n mrs %0, cntvct_el0" : "=r"(v)); return v; }
static VOID AfcHilo(struct _AFC *x, int v); static int AfcVe(struct _AFC *x); static VOID AfcSuelta(struct _AFC *x); static VOID AfcEspera(struct _AFC *x, ULONG ns);
#define AFC_CTX struct _AFC *
#define AFC_SAL(x, v) AfcHilo(x, v)
#define AFC_ENT(x) AfcSuelta(x)
#define AFC_LEE(x) AfcVe(x)
#define AFC_NS(x, n) AfcEspera(x, n)
#include "afc.h"
struct _DEV_CTX; static ULONG64 PdYa(VOID) { return KeQueryInterruptTime() / 10000; }
static BOOLEAN PmicBits(struct _DEV_CTX *c, ULONG reg, ULONG mask, ULONG val); static VOID Duerme(LONG ms);
#define PD_CTX struct _DEV_CTX *
#define PD_LEE(x, r, v) PmicRead(x, r, (ULONG *)(v))
#define PD_BITS(x, r, m, v) PmicBits(x, r, m, v)
#define PD_PON(x, r, v) MbPon(x, r, v)
#define PD_US(x, u) KeStallExecutionProcessor(u)
#define PD_MS(x, m) Duerme(m)
#define PD_YA(x) PdYa()
static BOOLEAN PmicRead(struct _DEV_CTX *c, ULONG reg, ULONG *val); static VOID MbPon(struct _DEV_CTX *c, ULONG reg, ULONG val);
#include "pd.h"

#define ADI_PHYS        0x32100000ULL
#define ADI_SIZE        0x30000
#define ADI_RD_CMD      0x28
#define ADI_RD_DATA     0x2C
#define ADI_FIFO_STS    0x30
#define ADI_FIFO_EMPTY  (1u << 10)
#define ADI_FIFO_FULL   (1u << 11)
#define ADI_RD_BUSY     (1u << 31)
#define ADI_SLAVE       0x20000

#define HWLOCK_PHYS     0x327F0000ULL
#define HWLOCK_TOKEN    (0x800 + 4 * 31)        // candado 31: "ADI de WINSOC"
#define HWLOCK_FREE     0x55AA10C5

#define PMIC_MODULE_EN0 0x1808
#define PMIC_CLK_EN0    0x1810
#define FGU_BASE        0xC00
#define FGU_VOLTAGE     0x20
#define FGU_CURRENT     0x2C
#define FGU_CUR_ZERO    8192
#define EFUSE_BASE      0x300
#define ADC_BASE        0x504                               // v2.0: temperatura de la bateria = canal 0
#define PMIC_ARM_CLK_EN 0x180C
#define HWLOCK_ADC      (0x800 + 4 * 4)                     // candado 4: el del ADC en Linux

#define POLL_SECONDS    1
#define POLL_MS         700
#define DESIGN_MAH      6800
#define NOMINAL_MV      3870
#define DESIGN_MWH      ((DESIGN_MAH * NOMINAL_MV) / 1000)   // ~26300 mWh

struct _DEV_CTX;
static BOOLEAN PmicRead(struct _DEV_CTX *c, ULONG reg, ULONG *val);
static VOID MbPon(struct _DEV_CTX *c, ULONG reg, ULONG val);
typedef struct _DEV_CTX *MB_CTX;
#define MB_RD(c, r, p) PmicRead((c), (r), (ULONG *)(p))
#define MB_WR(c, r, v) MbPon((c), (r), (v))
#define MB_US(u) KeStallExecutionProcessor(u)
#include "medidor.h"

typedef struct _DEV_CTX {
    WDFDEVICE        Device;
    volatile UCHAR  *Adi;
    volatile UCHAR  *Hwl;
    PVOID            ClassHandle;
    WDFTIMER         Timer;
    FAST_MUTEX       Lock;
    LONG             Vol1000, Cur1000;  // calibracion
    ULONG            CalibRaw;
    // ultimo estado
    LONG             mV, mA;            // mA > 0 = cargando
    ULONG            PctX10;            // % * 10 suavizado
    BOOLEAN          HavePct;
    ULONG            Tag;
    ULONG            Reads, Fails, RawV, RawI;
    // v2.4: los 5 voltios hacia afuera (OTG). Los pide WinsocUsb por un aviso; aqui se decide y se escribe, porque este driver es el unico que le habla al cargador
    PCALLBACK_OBJECT OtgAviso;
    PVOID            OtgReg;
    ULONG            Antes[6];             // v2.6
    // v2.7: caja negra: lo mas bajo y lo mas alto que vio el medidor (guarda 8 medidas de medio segundo) y con que iba prendido
    LONG             VMin, IMin, VMinMa, VMinT; ULONG CajaN, CajaT, AprGuarda; ULONG64 CajaHora;
    UCHAR            ChgReg[16];
    // v2.8: carga rapida (AFC, 9 V)
    volatile UCHAR  *Gpio; ULONG RapModo, RapEst, RapVuelta, RapMv, RapBaja, RapSube, RapErr, RapTibia, RapHilos, RapVia, RapPd, RapPdErr, RapVeces, PdCal[3]; PDS Pd; ULONG64 RapT0, RapDesde;
    ULONG            LlenaMwh;                  // capacidad que ve Windows: la aprendida, fija mientras este prendida
    volatile LONG    OtgPide;
    volatile LONG64  OtgHora;
    ULONG            OtgPuesto, OtgMal, OtgVuelta, OtgFlojo, OtgPausa;
    volatile UCHAR  *I2c;               // v1.3: I2C4 (cargador SGM4154x @0x3B)
    BOOLEAN          ChgOk;
    ULONG            ChgTick, VbusStat, ChgWrites;
    LONG             Adc1000, Adc100;   // v2.0: calibracion del ADC
    LONG             TempX10;           // decimas de grado
    ULONG            Zona, TempFallas, TempRaw, TempVuelta, Pausas;
    BOOLEAN          HaveTemp;
    LONG             TempH[2];
    MEDIDOR          Med;               // v2.2: medidor como el de Samsung (medidor.h)
    ULONG            ChrgStat, IdMv;    // 3 = el cargador termino; voltaje de la resistencia que identifica la bateria
    ULONG64          CuentaT;
} DEV_CTX, *PDEV_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEV_CTX, GetCtx)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD WbAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE WbPrepare;
EVT_WDF_DEVICE_RELEASE_HARDWARE WbRelease;
EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT WbIoInit;
EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP WbIoCleanup;
EVT_WDFDEVICE_WDM_IRP_PREPROCESS WbIoctlPre;
EVT_WDF_TIMER WbTimer;

static __forceinline ULONG Rd32(volatile UCHAR *b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static __forceinline VOID Wr32(volatile UCHAR *b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }

static VOID Diag(PCWSTR Name, ULONG V)
{
    // solo se llama en PASSIVE (prepare y timer pasivo)
    RtlCreateRegistryKey(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Diag");
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Diag", Name, REG_DWORD, &V, sizeof(V));
}

static ULONG DiagLee(PCWSTR Name)                       // lo que quedo escrito de la vez anterior; 0xFFFFFFFF si no hay
{
    RTL_QUERY_REGISTRY_TABLE q[2]; ULONG v = 0xFFFFFFFF;
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = (PWSTR)Name; q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Diag", q, NULL, NULL))) return 0xFFFFFFFF;
    return v;
}

static VOID DiagBin(PCWSTR Name, PVOID B, ULONG N) { RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Diag", Name, REG_BINARY, B, N); }
static HANDLE DiagAbre(ACCESS_MASK A)
{
    UNICODE_STRING n; OBJECT_ATTRIBUTES oa; HANDLE h = NULL;
    RtlInitUnicodeString(&n, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\WinsocBateria\\Diag");
    InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return NT_SUCCESS(ZwOpenKey(&h, A, &oa)) ? h : NULL;
}
static BOOLEAN DiagBinLee(PCWSTR Name, PVOID B, ULONG N)          // v2.7: exactamente N bytes, o nada
{
    ULONG t[(sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 163) / 4]; PKEY_VALUE_PARTIAL_INFORMATION k = (PKEY_VALUE_PARTIAL_INFORMATION)t;
    UNICODE_STRING n; ULONG l = 0; BOOLEAN ok = FALSE; HANDLE h = DiagAbre(KEY_READ);
    if (!h) return FALSE;
    RtlInitUnicodeString(&n, Name);
    if (N <= 160 && NT_SUCCESS(ZwQueryValueKey(h, &n, KeyValuePartialInformation, k, sizeof(t), &l)) && k->Type == REG_BINARY && k->DataLength == N) { RtlCopyMemory(B, k->Data, N); ok = TRUE; }
    ZwClose(h);
    return ok;
}
static VOID DiagAlDisco(VOID) { HANDLE h = DiagAbre(KEY_ALL_ACCESS); if (h) { ZwFlushKey(h); ZwClose(h); } }    // para que un apagon no se lleve lo ultimo

// ---- candado de hardware compartido con WinsocKeys ----
static BOOLEAN HwLock(PDEV_CTX c)
{
    ULONG i;
    if (!c->Adi) return FALSE;               // v2.8.3: ya no hay mapa: nadie toca el PMIC
    if (!c->Hwl) return TRUE;                // sin candado (su reloj no prendio)
    for (i = 0; i < 2000; i++) {             // ~2 ms como mucho
        if (Rd32(c->Hwl, HWLOCK_TOKEN) == 0) return TRUE;   // leer 0 = tomado por nosotros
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


static BOOLEAN AdiRead(PDEV_CTX c, ULONG reg, ULONG *val)
{
    ULONG t, v;
    Wr32(c->Adi, ADI_RD_CMD, (ULONG)(ADI_PHYS + ADI_SLAVE + reg));
    for (t = 0; t < 100000; t++) {
        v = Rd32(c->Adi, ADI_RD_DATA);
        if (!(v & ADI_RD_BUSY)) { *val = v & 0xFFFF; return TRUE; }
    }
    return FALSE;
}
static BOOLEAN AdiWrite(PDEV_CTX c, ULONG reg, ULONG val)
{
    ULONG t;
    for (t = 0; t < 100000; t++) if (Rd32(c->Adi, ADI_FIFO_STS) & ADI_FIFO_EMPTY) break;
    for (t = 0; t < 100000; t++) {
        if (!(Rd32(c->Adi, ADI_FIFO_STS) & ADI_FIFO_FULL)) { Wr32(c->Adi, ADI_SLAVE + reg, val); return TRUE; }
    }
    return FALSE;
}
// lectura protegida (una sola transaccion con el candado)
static BOOLEAN PmicRead(PDEV_CTX c, ULONG reg, ULONG *val)
{
    BOOLEAN ok;
    if (!HwLock(c)) return FALSE;
    ok = AdiRead(c, reg, val);
    HwUnlock(c);
    return ok;
}
static VOID MbPon(PDEV_CTX c, ULONG reg, ULONG val) { if (HwLock(c)) { AdiWrite(c, reg, val); HwUnlock(c); } }
static BOOLEAN PmicSetBits(PDEV_CTX c, ULONG reg, ULONG bits)
{
    ULONG v; BOOLEAN ok = FALSE;
    if (!HwLock(c)) return FALSE;
    if (AdiRead(c, reg, &v)) ok = (v & bits) == bits ? TRUE : AdiWrite(c, reg, v | bits);
    HwUnlock(c);
    return ok;
}

// ---- calibracion del eFuse del PMIC (copiado de sc27xx-efuse.c) ----
static BOOLEAN EfuseRead(PDEV_CTX c, ULONG Block, ULONG *Out)
{
    ULONG v = 0, t;
    BOOLEAN ok = FALSE;
    if (!PmicSetBits(c, PMIC_MODULE_EN0, 1u << 6)) return FALSE;      // EFUSE_EN
    if (!HwLock(c)) return FALSE;
    for (t = 0; t < 3000; t++) { if (AdiRead(c, EFUSE_BASE + 0x14, &v) && (v & (1u << 2))) break; KeStallExecutionProcessor(10); }
    if (!(v & (1u << 2))) goto out;                                     // no esta en STANDBY
    AdiWrite(c, EFUSE_BASE + 0x0C, Block & 0x1F);                       // BLOCK_INDEX
    AdiRead(c, EFUSE_BASE + 0x10, &v); AdiWrite(c, EFUSE_BASE + 0x10, v | (1u << 1));   // RD_START
    for (t = 0; t < 3000; t++) { if (AdiRead(c, EFUSE_BASE + 0x14, &v) && (v & (1u << 4))) break; KeStallExecutionProcessor(10); }
    if (!(v & (1u << 4))) goto out;                                     // no termino
    if (AdiRead(c, EFUSE_BASE + 0x04, Out)) ok = TRUE;                  // DATA_RD
    AdiRead(c, EFUSE_BASE + 0x10, &v); AdiWrite(c, EFUSE_BASE + 0x10, v | (1u << 2));   // CLR_RDDONE
out:
    HwUnlock(c);
    return ok;
}

static VOID Calibrate(PDEV_CTX c)
{
    ULONG raw = 0;
    LONG cal;
    if (EfuseRead(c, 3, &raw)) {
        c->CalibRaw = raw;
        cal = (LONG)(raw & 0x1FF) + 6963 - 4096 - 256;
    } else {
        c->CalibRaw = 0xFFFFFFFF;
        cal = 2912;                                     // tipico
    }
    // v1.2: el rango anterior (6000..8000) estaba mal y botaba la calibracion real.
    // cal_4200mv real ~ 2600..3300 (ADC de 4.2 V); fuera de eso se usa el tipico.
    if (cal < 2300 || cal > 3600) cal = 2912;
    c->Vol1000 = (cal * 10 + 21) / 42;
    c->Cur1000 = (c->Vol1000 * 4 * 10000 + 10000) / 20000;
    Diag(L"CalibRaw", c->CalibRaw);
    Diag(L"Vol1000", (ULONG)c->Vol1000);
    Diag(L"Cur1000", (ULONG)c->Cur1000);
}

static LONG DivRound(LONG64 a, LONG b) { return (LONG)((a >= 0 ? a + b / 2 : a - b / 2) / b); }

// v2.7: lo aprendido, para que sobreviva a los reinicios. 12 numeros y una suma de control; atado al tipo de bateria.
#define APR_MARCA 0x37325052
static ULONG AprSuma(ULONG *a) { ULONG i, s = 0x5A17; for (i = 0; i < 11; i++) s = (s << 5 | s >> 27) ^ a[i]; return s; }
static VOID AprEscribe(PDEV_CTX c)
{
    MEDIDOR *m = &c->Med; ULONG a[12]; LONG64 q = m->Q0 + (m->UsaSw ? m->QSw : m->QHw);
    if (!m->Hay) return;
    if (q < 0) q = 0;
    a[0] = APR_MARCA; a[1] = (ULONG)m->Pila; a[2] = (ULONG)m->Mah; a[3] = (ULONG)m->Apr; a[4] = (ULONG)m->Rech; a[5] = (ULONG)m->UltMah;
    a[6] = (ULONG)m->Anc; a[7] = (ULONG)m->AncSoc; a[8] = (ULONG)(LONG)m->AncQ; a[9] = (ULONG)(LONG)q; a[10] = (ULONG)(q * 1000 / MbTotal(m)); a[11] = AprSuma(a);
    DiagBin(L"Aprendido", a, sizeof(a));
}
static VOID AprCarga(PDEV_CTX c)
{
    MEDIDOR *m = &c->Med; ULONG a[12]; int f = g_MbPila[m->Pila].Mah;
    m->Previo = -1;
    if (!DiagBinLee(L"Aprendido", a, sizeof(a)) || a[0] != APR_MARCA || a[11] != AprSuma(a) || a[1] != (ULONG)m->Pila || a[2] > (ULONG)f || (a[2] && a[2] < (ULONG)f * 2 / 5) || a[6] > 3 || a[7] > 1000 || a[10] > 1000) {
        ULONG v = c->Antes[1]; if (v <= 1000) m->Previo = (int)v;       // primera vez con la 2.7: lo que anoto la 2.6
        return;
    }
    m->Mah = (int)a[2]; m->Apr = (int)a[3]; m->Rech = (int)a[4]; m->UltMah = (int)a[5]; m->Anc = (int)a[6]; m->AncSoc = (int)a[7];
    m->AncQ = (LONG)a[8]; m->AncReal = (LONG)a[9]; m->Previo = (int)a[10];
}

// v2.6: los ultimos 8 arranques (Diag\\Arranque0..7): que decia la libreta, el contador y el voltaje, y que se eligio
static VOID Bitacora(PDEV_CTX c)
{
    static const WCHAR *N[8] = { L"Arranque0", L"Arranque1", L"Arranque2", L"Arranque3", L"Arranque4", L"Arranque5", L"Arranque6", L"Arranque7" };
    LARGE_INTEGER t; ULONG n = DiagLee(L"ArranqueN"), d[16];
    if (n == 0xFFFFFFFF) n = 0;
    KeQuerySystemTime(&t);
    d[0] = n; d[1] = t.LowPart; d[2] = (ULONG)t.HighPart;
    d[3] = (ULONG)c->Med.IniLib; d[4] = (ULONG)c->Med.IniCont; d[5] = (ULONG)c->Med.IniVivo; d[6] = (ULONG)c->Med.Fuente; d[7] = (ULONG)c->Med.Pant;
    d[8] = (ULONG)c->mV; d[9] = (ULONG)c->mA;
    d[10] = c->Antes[0]; d[11] = c->Antes[1]; d[12] = c->Antes[2]; d[13] = c->Antes[3]; d[14] = c->Antes[4]; d[15] = c->Antes[5];   // lo ultimo de la vez anterior
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Diag", N[n & 7], REG_BINARY, d, sizeof(d));
    Diag(L"ArranqueN", n + 1);
}

// lee el FGU y actualiza el estado; TRUE si algo cambio para avisar a Windows
static BOOLEAN Sample(PDEV_CTX c)
{
    ULONG vr, cr, target, old;
    LONG mv, ma;
    BOOLEAN changed;
    if (!PmicRead(c, FGU_BASE + FGU_VOLTAGE, &vr) || !PmicRead(c, FGU_BASE + FGU_CURRENT, &cr)) { c->Fails++; return FALSE; }
    c->Reads++;
    {   // v2.7: el medidor guarda sus 8 ultimas medidas de voltaje (0xD0) y corriente (0xF0). SOLO LECTURA, igual que sc27xx_fgu_get_current_avg()
        ULONG k, a, b; LONG v, i;
        for (k = 0; k < 8; k++) {
            if (!PmicRead(c, FGU_BASE + 0xD0 + k * 4, &a) || !PmicRead(c, FGU_BASE + 0xF0 + k * 4, &b)) break;
            v = DivRound((LONG64)a * 1000, c->Vol1000); i = DivRound((LONG64)((LONG)b - FGU_CUR_ZERO) * 1000, c->Cur1000);
            if (v < 2000 || v > 4700 || i < -12000 || i > 6000) continue;
            if (!c->VMin || v < c->VMin) { c->VMin = v; c->VMinMa = i; }
            if (i < c->IMin) c->IMin = i;
        }
    }
    c->RawV = vr; c->RawI = cr;
    mv = DivRound((LONG64)vr * 1000, c->Vol1000);
    ma = DivRound((LONG64)((LONG)cr - FGU_CUR_ZERO) * 1000, c->Cur1000);
    if (mv < 2500 || mv > 4600) { c->Fails++; return FALSE; }           // lectura imposible: ignorar
    {   // v2.2: fuera del candado (lee y escribe el PMIC); solo la llaman el arranque y el temporizador, nunca a la vez
        ULONG64 ahora = KeQueryInterruptTime(), ms = c->CuentaT ? (ahora - c->CuentaT) / 10000 : 0;
        BOOLEAN cable = c->ChgOk ? (c->VbusStat != 0 && c->VbusStat != 7) : (ma > 20);
        c->CuentaT = ahora;
        target = (ULONG)MbPaso(c, &c->Med, mv, ma, c->HaveTemp ? c->TempX10 : 250, ms > 0x7FFFFFFF ? 0x7FFFFFFF : (int)ms, cable, c->ChrgStat == 3);
    }

    ExAcquireFastMutex(&c->Lock);
    old = c->PctX10 / 10;
    c->PctX10 = target; c->HavePct = TRUE;
    changed = (old != c->PctX10 / 10) || ((c->mA > 20) != (ma > 20));
    c->mV = mv; c->mA = ma;
    ExReleaseFastMutex(&c->Lock);
    return changed;
}

// ---------------- v2.0: temperatura de la bateria (termistor en el canal 0 del ADC del PMIC) ----------------
static BOOLEAN PmicBits(PDEV_CTX c, ULONG reg, ULONG mask, ULONG val)
{
    ULONG v; BOOLEAN ok = FALSE;
    if (!HwLock(c)) return FALSE;
    if (AdiRead(c, reg, &v)) ok = AdiWrite(c, reg, (v & ~mask) | (val & mask));
    HwUnlock(c);
    return ok;
}
static BOOLEAN AdcLee(PDEV_CTX c, ULONG Canal, ULONG *Raw)          // misma secuencia que sc27xx_adc_read()
{
    ULONG t, v = 0; BOOLEAN ok = FALSE;
    if (c->Hwl) {
        for (t = 0; t < 5000 && Rd32(c->Hwl, HWLOCK_ADC) != 0; t++) KeStallExecutionProcessor(1);
        if (t == 5000) return FALSE;
    }
    if (!PmicBits(c, ADC_BASE + 0x00, 1, 1)) goto fin;                       // prender
    if (!PmicBits(c, ADC_BASE + 0x54, 1, 1)) goto fin;                       // borrar el aviso viejo
    if (!PmicBits(c, ADC_BASE + 0x04, 0x61F, Canal)) goto fin;               // canal, escala 0
    if (!PmicBits(c, ADC_BASE + 0x00, 0xF4, 4)) goto fin;                    // 12 bits, una muestra
    if (!PmicBits(c, ADC_BASE + 0x00, 2, 2)) goto fin;                       // medir
    for (t = 0; t < 200; t++) {
        KeStallExecutionProcessor(25);
        if (PmicRead(c, ADC_BASE + 0x5C, &v) && (v & 1)) break;
    }
    if (t < 200 && PmicRead(c, ADC_BASE + 0x4C, &v)) { *Raw = v & 0xFFF; ok = TRUE; }
fin:
    PmicBits(c, ADC_BASE + 0x00, 1, 0);                                      // apagar, como Linux
    if (c->Hwl) Wr32(c->Hwl, HWLOCK_ADC, HWLOCK_FREE);
    return ok;
}
static ULONG ParLee(PCWSTR Nombre, ULONG Si)
{
    RTL_QUERY_REGISTRY_TABLE q[2]; ULONG v = Si;
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = (PWSTR)Nombre; q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    return NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Parameters", q, NULL, NULL)) ? v : Si;
}
static LONG TempPrueba(VOID)                            // Parameters\\TempPrueba (decimas): solo puede SUBIR la lectura, para probar el corte sin calentar nada
{
    RTL_QUERY_REGISTRY_TABLE q[2]; ULONG v = 0;
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"TempPrueba"; q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Parameters", q, NULL, NULL))) return -1000;
    return (v == 0 || v > 1000) ? -1000 : (LONG)v;
}
static VOID Temperatura(PDEV_CTX c)
{
    ULONG r[3], x; LONG t, p; ULONG z = c->Zona;
    if (AdcLee(c, 0, &r[0]) && AdcLee(c, 0, &r[1]) && AdcLee(c, 0, &r[2])) {
        if (r[0] > r[1]) { x = r[0]; r[0] = r[1]; r[1] = x; }                // la del medio de tres
        if (r[1] > r[2]) { x = r[1]; r[1] = r[2]; r[2] = x; }
        if (r[0] > r[1]) { x = r[0]; r[0] = r[1]; r[1] = x; }
        t = TbTempX10((LONG)r[1], c->Adc1000, c->Adc100, c->mA, g_MbPila[c->Med.Pila].Masa);
        // v2.9.5: la cuenta resta la corriente de hace un momento; si la corriente salta (sonido, OTG) la lectura brinca. Se usa la del medio de las 3 ultimas.
        if (!c->HaveTemp) { c->TempH[0] = c->TempH[1] = t; }
        { LONG a = c->TempH[0], b = c->TempH[1], m = t; c->TempH[0] = b; c->TempH[1] = t;
          t = a > b ? (b > m ? b : (a > m ? m : a)) : (a > m ? a : (b > m ? m : b)); }
        p = TempPrueba(); if (p > t) t = p;
        c->TempRaw = r[1]; c->TempX10 = t; c->HaveTemp = TRUE; c->TempFallas = 0;
        z = (ULONG)TbZona((int)c->Zona, t);
    } else if (++c->TempFallas >= 3 || !c->HaveTemp) { z = TB_SINSENSOR; c->HaveTemp = FALSE; }
    if (z != c->Zona) {
        if (z == TB_CALIENTE || z == TB_FRIA) c->Pausas++;
        c->Zona = z;
        Diag(L"TempX10", (ULONG)c->TempX10); Diag(L"TempZona", z); Diag(L"TempPausas", c->Pausas);
    }
}

// ---------------- v1.3: cargador SGM4154x por I2C (carga rapida) ----------------
// Valores de Samsung para esta tablet (DTS "battery" y sgm4154x_charger.c):
//   cargador de pared (DCP): entrada 2000 mA, carga 1550 mA (queda 1500, pasos de 60)
//   puerto de PC (SDP): 500/500   |   CDP: 1150/1150
//   cargador desconocido / no estandar: 1500/1500 (el chip baja solo si el cargador no aguanta: VINDPM)
//   voltaje maximo 4.38 V (VREG = 16 -> 4.368 V)
#define APB_EB          0x71000000ULL
#define I2C4_PHYS       0x70700000ULL
#define I2C_CTL         0x00
#define I2C_ADDR_CFG    0x04
#define I2C_COUNT       0x08
#define I2C_RX          0x0C
#define I2C_TX          0x10
#define I2C_STATUS      0x14
#define I2C_VERSION     0x1C
#define ADDR_DVD0       0x20
#define ADDR_DVD1       0x24
#define ADDR_STA0_DVD   0x28
#define ADDR_RST        0x2C
#define CHG_ADDR        0x3B

static BOOLEAN I2cOn(PDEV_CTX c)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *apb;
    ULONG ok;
    pa.QuadPart = APB_EB;
    apb = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!apb) return FALSE;
    Wr32(apb, 0x1000, 1u << 13);                       // AP_APB "set": prender I2C4
    KeStallExecutionProcessor(10);
    ok = Rd32(apb, 0x0) & (1u << 13);
    MmUnmapIoSpace((PVOID)apb, 0x2000);
    Diag(L"I2cReloj", ok ? 1 : 0);
    if (!ok) return FALSE;                             // sin reloj NO se toca el I2C (evita pantallazo)
    pa.QuadPart = I2C4_PHYS;
    c->I2c = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x100, PAGE_READWRITE | PAGE_NOCACHE);
    if (!c->I2c) return FALSE;
    Diag(L"I2cVersion", Rd32(c->I2c, I2C_VERSION));
    // igual que sprd_i2c_enable() a 100 kHz con reloj de 26 MHz
    Wr32(c->I2c, I2C_CTL, 1u << 8);                                    // DVD_OPT
    Wr32(c->I2c, I2C_CTL, Rd32(c->I2c, I2C_CTL) | (15u << 16) | (4u << 12));
    { ULONG dvd = 26000000 / (4 * 100000) - 1, hi = (dvd * 4) / 5, lo = (dvd * 6) / 5;
      Wr32(c->I2c, ADDR_DVD0, ((hi & 0xFFFF) << 16) | (lo & 0xFFFF));
      Wr32(c->I2c, ADDR_DVD1, (hi & 0xFFFF0000) | ((lo & 0xFFFF0000) >> 16));
      Wr32(c->I2c, ADDR_STA0_DVD, 4 * 26); }
    Wr32(c->I2c, ADDR_RST, 1);
    Wr32(c->I2c, I2C_STATUS, Rd32(c->I2c, I2C_STATUS) & ~(1u << 2));
    Wr32(c->I2c, I2C_CTL, Rd32(c->I2c, I2C_CTL) | (1u << 2) | (1u << 1) | (1u << 21) | (1u << 22));   // EN, INT_EN, TRANS_EN, NACK_EN
    return TRUE;
}

// un mensaje: Rd=0 escribe Len bytes de Buf, Rd=1 lee Len bytes; Stop=0 deja el bus para "repeated start"
static BOOLEAN I2cMsg(PDEV_CTX c, BOOLEAN Rd, PUCHAR Buf, ULONG Len, BOOLEAN Stop)
{
    ULONG t, st, i, ctl;
    Wr32(c->I2c, ADDR_RST, 1);
    Wr32(c->I2c, I2C_ADDR_CFG, CHG_ADDR << 1);
    Wr32(c->I2c, I2C_COUNT, Len);
    ctl = Rd32(c->I2c, I2C_CTL) & ~(1u << 3) & ~(1u << 20) & ~(1u << 9) & ~(1u << 10);
    if (Rd) ctl |= 1u << 3;                            // modo lectura
    if (!Stop) ctl |= 1u << 20;                        // STP_EN=1 -> sin stop
    Wr32(c->I2c, I2C_CTL, ctl);
    if (!Rd) for (i = 0; i < Len; i++) WRITE_REGISTER_UCHAR((volatile UCHAR *)(c->I2c + I2C_TX), Buf[i]);
    Wr32(c->I2c, I2C_STATUS, Rd32(c->I2c, I2C_STATUS) & ~(1u << 2));
    Wr32(c->I2c, I2C_CTL, Rd32(c->I2c, I2C_CTL) | 1u);                // START
    for (t = 0; t < 20000; t++) {                      // ~20 ms
        st = Rd32(c->I2c, I2C_STATUS);
        if (st & (1u << 2)) break;
        KeStallExecutionProcessor(1);
    }
    st = Rd32(c->I2c, I2C_STATUS);
    Wr32(c->I2c, I2C_STATUS, st & ~((1u << 2) | (1u << 1)));          // limpiar INT y ACK
    Wr32(c->I2c, I2C_CTL, Rd32(c->I2c, I2C_CTL) & ~1u);               // limpiar START
    if (!(st & (1u << 2))) return FALSE;               // no termino
    if (st & (1u << 1)) return FALSE;                  // NACK
    if (Rd) for (i = 0; i < Len; i++) Buf[i] = READ_REGISTER_UCHAR((volatile UCHAR *)(c->I2c + I2C_RX));
    return TRUE;
}
static BOOLEAN ChgRead(PDEV_CTX c, UCHAR Reg, PUCHAR Val)
{
    if (!I2cMsg(c, FALSE, &Reg, 1, FALSE)) return FALSE;
    return I2cMsg(c, TRUE, Val, 1, TRUE);
}
static BOOLEAN ChgWrite(PDEV_CTX c, UCHAR Reg, UCHAR Val)
{
    UCHAR b[2] = { Reg, Val }, rb = 0;
    if (!I2cMsg(c, FALSE, b, 2, TRUE)) return FALSE;
    c->ChgWrites++;
    return ChgRead(c, Reg, &rb) && rb == Val;          // confirmar
}
static BOOLEAN ChgSet(PDEV_CTX c, UCHAR Reg, UCHAR Mask, UCHAR Val)
{
    UCHAR v;
    if (!ChgRead(c, Reg, &v)) return FALSE;
    if ((v & Mask) == (Val & Mask)) return TRUE;
    return ChgWrite(c, Reg, (UCHAR)((v & ~Mask) | (Val & Mask)));
}

static VOID ChgInit(PDEV_CTX c)
{
    UCHAR pn = 0;
    if (!I2cOn(c)) return;
    if (!ChgRead(c, 0x0B, &pn)) { Diag(L"CargadorLee", 0); return; }
    Diag(L"CargadorPN", pn);
    if (((pn >> 3) & 0xF) != 13) { Diag(L"CargadorNoEsSGM", pn); return; }   // no es el chip esperado: no se toca
    c->ChgOk = TRUE;
    { UCHAR k; for (k = 0; k < 16; k++) if (!ChgRead(c, k, &c->ChgReg[k])) c->ChgReg[k] = 0xFF; DiagBin(L"CargadorRegs", c->ChgReg, 16); }      // v2.7: como lo dejo el arranque, solo lectura
    ChgSet(c, 0x01, 0x20, 0x00);                       // v2.4: por si quedo prendido de antes de un reinicio
}

// v2.3: perro guardian del cargador (REG05 bits 5:4 = 160 s). Si Windows se congela cargando, nadie lo acaricia y el chip vuelve
// solo a sus valores de fabrica (4.208 V y su temporizador de seguridad). Samsung hace lo mismo con 40 s. En pausa se apaga: si no,
// al vencerse volveria a cargar.
static VOID ChgPerro(PDEV_CTX c)
{
    UCHAR v, b[2] = { 0x01, 0 };
    if (!c->ChgOk || c->VbusStat == 0 || c->VbusStat == 7 || c->Zona == TB_CALIENTE || c->Zona == TB_FRIA) return;
    if (!ChgRead(c, 0x01, &v)) return;
    b[1] = (UCHAR)(v | 0x40);                          // WD_RST: se borra solo, por eso no se confirma
    I2cMsg(c, FALSE, b, 2, TRUE);
}

// v2.4: WinsocUsb avisa cada segundo mientras haya un aparato que necesita corriente. Si deja de avisar 10 s, se apaga solo.
static VOID OtgOido(PVOID Ctx, PVOID A, PVOID B)
{
    PDEV_CTX c = (PDEV_CTX)Ctx; UNREFERENCED_PARAMETER(B);
    InterlockedExchange64(&c->OtgHora, (LONG64)KeQueryInterruptTime());
    InterlockedExchange(&c->OtgPide, A ? 1 : 0);
}
// Igual que sgm4154x_charger_enable_otg(): solo el bit 5 de REG01. Voltaje y limite de corriente se dejan como vienen.
static VOID OtgTune(PDEV_CTX c, BOOLEAN fin)
{
    UCHAR v, f = 0, b[2] = { 0x01, 0 }; BOOLEAN quiere; ULONG antes = c->OtgPuesto | c->OtgMal << 1;
    if (!c->ChgOk) return;
    quiere = !fin && c->OtgPide && (LONG64)KeQueryInterruptTime() - c->OtgHora < 100000000LL;
    if (!c->OtgPide) c->OtgMal = 0;                                               // lo desconectaron: se perdona
    // v2.6: tambien manda el voltaje. 3 lecturas seguidas (2 s) por debajo de 3.50 V, o una por debajo de 3.35 V, y se corta (v2.7: antes 3.45 y 3.30).
    // v2.9.5: ya no vuelve solo. Al soltar el USB el voltaje sube siempre (la bateria descansa) y se quedaba prendiendo y apagando.
    // Vuelve cuando desconectan el aparato (y hay 3.60 V y 12 %) o cuando pasa un cargador. El corte de una sola lectura sube de 3.35 a 3.43 V.
    if (c->OtgPuesto && c->mV) {
        c->OtgFlojo = c->mV < 3500 ? c->OtgFlojo + 1 : 0;
        if (c->OtgFlojo >= 3 || c->mV < 3430) { if (!c->OtgPausa) Diag(L"OtgCorteMv", (ULONG)c->mV); c->OtgPausa = 1; }
    }
    if (c->HavePct && c->PctX10 < 80) { c->OtgPausa = 1; }                        // con menos de 8 % no se presta bateria
    if (c->OtgPausa && !c->OtgPuesto && ((!c->OtgPide && c->mV >= 3600 && c->HavePct && c->PctX10 >= 120) || (c->VbusStat != 0 && c->VbusStat != 7 && c->PctX10 >= 80))) { c->OtgPausa = 0; c->OtgFlojo = 0; }
    if (c->OtgPausa) quiere = FALSE;
    if (c->Zona == TB_CALIENTE || c->OtgMal) quiere = FALSE;
    if (!c->OtgPuesto && c->VbusStat != 0) quiere = FALSE;                        // hay un cargador puesto: ya hay corriente
    if (!quiere && !c->OtgPuesto) return;
    if (!ChgRead(c, 0x01, &v)) return;
    if (quiere) {
        if (c->OtgPuesto && ChgRead(c, 0x09, &f) && (f & 0x40)) { c->OtgMal = 1; quiere = FALSE; }      // se paso de corriente o hubo un corto: se apaga hasta que lo desconecten
        else if (!(v & 0x20)) { if (ChgSet(c, 0x01, 0x20, 0x20)) c->OtgPuesto = 1; }
        else if (++c->OtgVuelta % 7 == 0) { b[1] = (UCHAR)(v | 0x40); I2cMsg(c, FALSE, b, 2, TRUE); }    // el perro guardian: si Windows se congela, en 160 s se apaga solo
    }
    if (!quiere && ChgSet(c, 0x01, 0x20, 0x00)) c->OtgPuesto = 0;
    if ((c->OtgPuesto | c->OtgMal << 1) != antes) { Diag(L"Otg", c->OtgPuesto); Diag(L"OtgMal", c->OtgMal); }
}

// v2.8: con 9 V, lo mismo que Samsung (entrada 1650 mA, bateria hasta 2900 mA) pero subiendo de a poco: 1500 mA el primer minuto, 2040 el segundo, 2880 despues.
// Con menos de 15 C o desde 43 C se queda en 1500 (Samsung solo baja el voltaje desde 45 C).
static UCHAR RapCorriente(PDEV_CTX c)
{
    ULONG64 s = (KeQueryInterruptTime() - c->RapDesde) / 10000000;
    if (c->TempX10 >= 430) c->RapTibia = 1; else if (c->TempX10 < 410) c->RapTibia = 0;
    if (!c->HaveTemp || c->Zona != TB_NORMAL || c->TempX10 < 150 || c->RapTibia || s < 60) return 25;
    return s < 120 ? 34 : 48;
}
static VOID ChgTune(PDEV_CTX c)
{
    UCHAR r8 = 0, iin, ich, okc = 1;
    if (!c->ChgOk) return;
    if (!ChgRead(c, 0x08, &r8)) return;
    c->VbusStat = (r8 >> 5) & 7;
    c->ChrgStat = (r8 >> 3) & 3;
    switch (c->VbusStat) {
    case 0: return;                                    // sin cargador
    case 1: iin = 4;  ich = 8;  break;                 // PC (SDP): 500 / 480 mA
    case 2: iin = 10; ich = 19; break;                 // CDP: 1100 / 1140 mA
    case 3: iin = 19; ich = 25; break;                 // cargador de pared: 2000 / 1500 mA
    case 7: return;                                    // OTG
    default: iin = 19; ich = 25; break;                // v1.9: no estandar (ej. Samsung 25 W PD = tipo 5): como pared (DCP), 2000 / 1500 mA; VINDPM protege si no aguanta
    }
    if (c->RapEst == 2 && c->VbusStat != 1) { iin = 15; ich = RapCorriente(c); }          // v2.8: 9 V: 1600 mA de entrada
    // v2.0: la temperatura manda (mismos limites que el Android de la tablet)
    if (c->Zona == TB_CALIENTE || c->Zona == TB_FRIA || c->RapMv > 10000) {      // v2.8: o llega demasiado voltaje
        okc = ChgSet(c, 0x05, 0x38, 0x00);
        okc &= ChgSet(c, 0x01, 0x10, 0x00);            // CHG_CONFIG = 0: no meterle carga a la bateria (la tablet sigue comiendo del cable)
        Diag(L"CargadorOk", okc); Diag(L"CargaPausada", 1);
        return;
    }
    if (c->Zona == TB_FRESCA && ich > 9) ich = 9;                             // 540 mA
    if (c->Zona == TB_SINSENSOR && ich > 8) ich = 8;                          // 480 mA
    okc &= ChgSet(c, 0x05, 0x38, 0x30);                // perro guardian de 160 s (bits 5:4 = 3); sin temporizador (bit3), como Samsung
    okc &= ChgSet(c, 0x04, 0xF8, (c->Zona == TB_NORMAL ? 16 : 11) << 3);      // 4.368 V maximo; fuera de lo normal 4.208 V
    okc &= ChgSet(c, 0x02, 0x3F, ich);
    okc &= ChgSet(c, 0x00, 0x1F, iin);
    okc &= ChgSet(c, 0x01, 0x10, 0x10);                // cargar (por si estaba en pausa)
    Diag(L"CargaPausada", 0);
    Diag(L"VbusTipo", c->VbusStat);
    Diag(L"CargadorOk", okc);
    Diag(L"CargadorEscrituras", c->ChgWrites);
}

// ---------------- callbacks de battc ----------------
static NTSTATUS WbQueryTag(PVOID Context, PULONG BatteryTag)
{
    PDEV_CTX c = (PDEV_CTX)Context;
    *BatteryTag = c->Tag;
    return STATUS_SUCCESS;
}

static NTSTATUS CopyOut(PVOID Buf, ULONG Len, const VOID *Src, ULONG SrcLen, PULONG Ret)
{
    *Ret = SrcLen;
    if (Len < SrcLen) return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(Buf, Src, SrcLen);
    return STATUS_SUCCESS;
}

static NTSTATUS WbQueryInfo(PVOID Context, ULONG BatteryTag, BATTERY_QUERY_INFORMATION_LEVEL Level, LONG AtRate,
                            PVOID Buffer, ULONG BufferLength, PULONG ReturnedLength)
{
    PDEV_CTX c = (PDEV_CTX)Context;
    UNREFERENCED_PARAMETER(AtRate);
    *ReturnedLength = 0;
    if (BatteryTag != c->Tag) return STATUS_NO_SUCH_DEVICE;
    switch (Level) {
    case BatteryInformation: {
        BATTERY_INFORMATION bi;
        RtlZeroMemory(&bi, sizeof(bi));
        bi.Capabilities = BATTERY_SYSTEM_BATTERY;
        bi.Technology = 1;                                  // recargable
        RtlCopyMemory(bi.Chemistry, "LION", 4);
        bi.DesignedCapacity = DESIGN_MWH;
        bi.FullChargedCapacity = c->LlenaMwh;
        bi.DefaultAlert1 = c->LlenaMwh * 7 / 100;            // "bateria baja"
        bi.DefaultAlert2 = c->LlenaMwh * 4 / 100;            // "critica"
        bi.CriticalBias = 0;
        bi.CycleCount = 0;
        return CopyOut(Buffer, BufferLength, &bi, sizeof(bi), ReturnedLength);
    }
    case BatteryGranularityInformation: {
        BATTERY_REPORTING_SCALE s = { DESIGN_MWH, DESIGN_MWH / 100 };
        return CopyOut(Buffer, BufferLength, &s, sizeof(s), ReturnedLength);
    }
    case BatteryEstimatedTime: {
        ULONG t = BATTERY_UNKNOWN_TIME;
        ExAcquireFastMutex(&c->Lock);
        if (c->HavePct && c->mA < -50)                      // descargando: minutos restantes aprox.
            t = (ULONG)(((ULONG64)c->PctX10 * (c->LlenaMwh * 1000 / NOMINAL_MV) * 3600) / (1000ULL * (ULONG)(-c->mA)));
        ExReleaseFastMutex(&c->Lock);
        return CopyOut(Buffer, BufferLength, &t, sizeof(t), ReturnedLength);
    }
    case BatteryDeviceName: {
        static const WCHAR n[] = L"Bateria Galaxy Tab A8";
        return CopyOut(Buffer, BufferLength, n, sizeof(n), ReturnedLength);
    }
    case BatteryManufactureName: {
        static const WCHAR n[] = L"Samsung (WINSOC)";
        return CopyOut(Buffer, BufferLength, n, sizeof(n), ReturnedLength);
    }
    case BatteryUniqueID: {
        static const WCHAR n[] = L"WINSOC-SMX200-BAT0";
        return CopyOut(Buffer, BufferLength, n, sizeof(n), ReturnedLength);
    }
    case BatteryTemperature: {                              // v2.0: decimas de grado Kelvin
        ULONG t = (ULONG)(c->TempX10 + 2731);
        if (!c->HaveTemp) return STATUS_INVALID_DEVICE_REQUEST;
        return CopyOut(Buffer, BufferLength, &t, sizeof(t), ReturnedLength);
    }
    default:
        return STATUS_INVALID_DEVICE_REQUEST;               // fecha, etc.
    }
}

static NTSTATUS WbQueryStatus(PVOID Context, ULONG BatteryTag, PBATTERY_STATUS St)
{
    PDEV_CTX c = (PDEV_CTX)Context;
    if (BatteryTag != c->Tag) return STATUS_NO_SUCH_DEVICE;
    ExAcquireFastMutex(&c->Lock);
    RtlZeroMemory(St, sizeof(*St));
    if (!c->HavePct) {
        St->PowerState = BATTERY_POWER_ON_LINE;
        St->Capacity = BATTERY_UNKNOWN_CAPACITY;
        St->Voltage = BATTERY_UNKNOWN_VOLTAGE;
        St->Rate = BATTERY_UNKNOWN_RATE;
    } else {
        if (c->ChgOk) {                                  // v1.6: el cargador manda (registro VBUS del SGM4154x), no la corriente:
            BOOLEAN on = c->VbusStat != 0 && c->VbusStat != 7;   // con la tablet trabajando la corriente puede quedar negativa aunque este enchufada
            if (on) St->PowerState = BATTERY_POWER_ON_LINE | (c->mA > 20 ? BATTERY_CHARGING : 0);
            else    St->PowerState = BATTERY_DISCHARGING;
        }
        else if (c->mA > 20)  St->PowerState = BATTERY_POWER_ON_LINE | BATTERY_CHARGING;
        else if (c->mA < -20) St->PowerState = BATTERY_DISCHARGING;
        else                  St->PowerState = BATTERY_POWER_ON_LINE;   // cargador puesto, bateria llena/quieta
        if (c->PctX10 <= 40 && !(St->PowerState & BATTERY_POWER_ON_LINE)) St->PowerState |= BATTERY_CRITICAL;
        St->Capacity = (ULONG)(((ULONG64)c->LlenaMwh * c->PctX10) / 1000);
        St->Voltage = (ULONG)c->mV;
        St->Rate = (LONG)(((LONG64)c->mA * c->mV) / 1000);              // mW, negativo = descargando
    }
    ExReleaseFastMutex(&c->Lock);
    return STATUS_SUCCESS;
}

static NTSTATUS WbSetNotify(PVOID Context, ULONG BatteryTag, PBATTERY_NOTIFY N)
{
    PDEV_CTX c = (PDEV_CTX)Context;
    UNREFERENCED_PARAMETER(N);
    return BatteryTag == c->Tag ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;   // avisamos solos cada 5 s
}
static NTSTATUS WbDisableNotify(PVOID Context) { UNREFERENCED_PARAMETER(Context); return STATUS_SUCCESS; }
static NTSTATUS WbSetInfo(PVOID Context, ULONG BatteryTag, BATTERY_SET_INFORMATION_LEVEL Level, PVOID Buffer)
{
    UNREFERENCED_PARAMETER(Context); UNREFERENCED_PARAMETER(BatteryTag);
    UNREFERENCED_PARAMETER(Level); UNREFERENCED_PARAMETER(Buffer);
    return STATUS_NOT_SUPPORTED;
}

// ---------------- v2.8: carga rapida de Samsung (AFC) ----------------
#define GPIO_PHYS  0x32070000ULL
#define GP_DATO    116
#define GP_LLAVE   136          // 1 = el hilo de datos del USB va al GPIO 116
#define GP_CORTO   137          // "draw-vbus": SOLO SE MIRA. En 1, el voltaje del conector va a tierra
static __forceinline ULONG GpReg(ULONG n, ULONG r) { return (n / 16) * 0x80 + r; }
static __forceinline VOID GpBit(volatile UCHAR *g, ULONG n, ULONG r, int v) { ULONG a = GpReg(n, r), x = Rd32(g, a), b = 1u << (n & 15); Wr32(g, a, v ? (x | b) : (x & ~b)); }
static VOID GpSale(volatile UCHAR *g, ULONG n, int v) { GpBit(g, n, 0x08, 1); GpBit(g, n, 0x28, 0); GpBit(g, n, 0x00, v); }      // como sprd_gpio_direction_output()
static VOID GpEntra(volatile UCHAR *g, ULONG n) { GpBit(g, n, 0x08, 0); GpBit(g, n, 0x28, 1); }
static VOID AfcHilo(struct _AFC *x, int v) { GpSale(x->g, GP_DATO, v); }
static VOID AfcSuelta(struct _AFC *x) { GpEntra(x->g, GP_DATO); }
static int AfcVe(struct _AFC *x) { return (Rd32(x->g, GpReg(GP_DATO, 0)) >> (GP_DATO & 15)) & 1; }
static VOID AfcEspera(struct _AFC *x, ULONG ns)
{
    ULONG64 a; ULONG d;
    x->t += (ULONG64)ns * x->hz / 1000000000ULL;
    while ((LONG64)((a = Tics()) - x->t) < 0) ;
    d = (ULONG)((a - x->t) * 1000000 / x->hz); if (d > x->peor) x->peor = d;        // cuantos us se paso
}
static BOOLEAN VbusLee(PDEV_CTX c, ULONG *Mv)           // canal 14, escala 0: 68/900 (sc2730_adc_get_ratio)
{
    ULONG r[3], x;
    if (!AdcLee(c, 14, &r[0]) || !AdcLee(c, 14, &r[1]) || !AdcLee(c, 14, &r[2])) return FALSE;
    if (r[0] > r[1]) { x = r[0]; r[0] = r[1]; r[1] = x; }
    if (r[1] > r[2]) { x = r[1]; r[1] = r[2]; r[2] = x; }
    if (r[0] > r[1]) { x = r[0]; r[0] = r[1]; r[1] = x; }
    *Mv = (ULONG)TbMv((int)r[1], c->Adc1000, c->Adc100) * 900 / 68;
    return TRUE;
}
static VOID Duerme(LONG ms) { LARGE_INTEGER t; t.QuadPart = -10000LL * ms; KeDelayExecutionThread(KernelMode, FALSE, &t); }
static VOID RapAnota(PDEV_CTX c, ULONG intentos, ULONG buenas, ULONG peor, ULONG antes)
{
    ULONG d[16], v = 0; static const ULONG R[4] = { 0x00, 0x04, 0x08, 0x28 }; ULONG k;
    RtlZeroMemory(d, sizeof(d));
    d[0] = c->RapEst; d[1] = c->RapErr; d[2] = intentos; d[3] = buenas; d[4] = peor; d[5] = antes; d[6] = c->RapMv;
    if (PmicRead(c, 0x1B9C, &v)) d[7] = v;              // que cargador reconocio el PMIC: bit 6 = de pared
    if (PmicRead(c, 0x1BA0, &v)) d[8] = v;              // a quien van los hilos de datos
    for (k = 0; k < 4; k++) { d[9] |= ((Rd32(c->Gpio, GpReg(GP_DATO, R[k])) >> (GP_DATO & 15)) & 1) << k; d[10] |= ((Rd32(c->Gpio, GpReg(GP_LLAVE, R[k])) >> (GP_LLAVE & 15)) & 1) << k; d[11] |= ((Rd32(c->Gpio, GpReg(GP_CORTO, R[k])) >> (GP_CORTO & 15)) & 1) << k; }   // bit0 dato, bit1 habilitado, bit2 sale, bit3 entra
    d[12] = c->VbusStat; d[13] = (ULONG)c->TempX10; d[14] = (ULONG)c->mA; d[15] = c->RapModo;
    DiagBin(L"Rapida", d, sizeof(d));
}
static ULONG RapHabla(PDEV_CTX c, int Que, ULONG *Buenas, ULONG *Peor)      // como afc_set_voltage_workq(): 3 charlas buenas seguidas, hasta 10 fallas
{
    struct _AFC x; ULONG malas = 0, bien = 0; KIRQL ir; int e; ULONG64 daif;
    x.g = c->Gpio; x.peor = 0; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(x.hz));
    GpBit(c->Gpio, GP_LLAVE, 0x04, 1); GpBit(c->Gpio, GP_DATO, 0x04, 1);
    GpSale(c->Gpio, GP_DATO, 0); GpSale(c->Gpio, GP_LLAVE, 1);
    while (bien < 3 && malas < 10) {
        KeRaiseIrql(HIGH_LEVEL, &ir);                                       // ~23 ms sin interrupciones en este nucleo: el cargador mide pulsos de 160 us
        __asm__ volatile("mrs %0, daif\n msr daifset, #2\n isb" : "=r"(daif) : : "memory");      // subir el nivel no siempre tapa las interrupciones de verdad; esto si, como spin_lock_irq()
        x.t = Tics(); e = AfcHabla(&x, Que); GpEntra(x.g, GP_DATO);
        __asm__ volatile("msr daif, %0\n isb" : : "r"(daif) : "memory");
        KeLowerIrql(ir);
        Duerme(38);
        if (!e) { bien++; continue; }
        bien = 0; malas++; c->RapErr = (ULONG)e;
        if (!VbusLee(c, &c->RapMv) || c->RapMv < 3500) break;               // se fue el cable
        Duerme(300);
    }
    GpSale(c->Gpio, GP_LLAVE, 0);
    *Buenas = bien; *Peor = x.peor;
    return malas;
}
// Los hilos de datos: 0x1BA0 bits 0 y 14 en 1 = al USB; en 0 = al detector de cargadores del PMIC (sc27xx_dpdm_switch_to_phy). WINSOC los dejaba siempre en el USB.
// El detector solo trabaja al ENTRAR el cable, asi que como en Android los hilos descansan en el detector y pasan al USB cuando se conecta algo.
static VOID RapSueltaHilos(PDEV_CTX c) { if (c->RapHilos) { if (PmicBits(c, 0x1BA0, 0x4001, 0x4001)) c->RapHilos = 0; } }
static VOID RapTomaHilos(PDEV_CTX c) { ULONG v; if (PmicRead(c, 0x1BA0, &v) && ((v & 0x4001) == 0 || PmicBits(c, 0x1BA0, 0x4001, 0))) c->RapHilos = 1; }
static VOID RapCambia(PDEV_CTX c, ULONG est) { c->RapEst = est; if (est == 2) c->RapDesde = KeQueryInterruptTime(); c->RapBaja = c->RapSube = 0; Diag(L"RapidaEst", est); }
static VOID PdAnota(PDEV_CTX c)
{
    ULONG d[36], k; RtlZeroMemory(d, sizeof(d));
    d[0] = (ULONG)c->Pd.N; for (k = 0; k < 7; k++) d[1 + k] = c->Pd.Caps[k];
    d[8] = c->RapPdErr; d[9] = (ULONG)c->Pd.Rev; d[10] = (ULONG)c->Pd.Ma; d[11] = (ULONG)c->Pd.Log; for (k = 0; k < 24; k++) d[12 + k] = c->Pd.L[k];
    DiagBin(L"PdCharla", d, sizeof(d));
}
static ULONG PdHabla(PDEV_CTX c, int Mv, int Ma, int Espera)                // con el reloj fino y prioridad: la marrana espera respuesta en 24 ms
{
    KPRIORITY p = KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY); ULONG r;
    ExSetTimerResolution(10000, TRUE);
    r = (ULONG)PdPide(c, &c->Pd, Mv, Ma, Espera);
    if (!r) PdAtiende(c, &c->Pd, 300);
    ExSetTimerResolution(0, FALSE);
    KeSetPriorityThread(KeGetCurrentThread(), p);
    return r;
}
static VOID PdFin(PDEV_CTX c, BOOLEAN Avisa) { if (c->Pd.Vivo) { if (Avisa && c->RapEst == 2) PdHabla(c, 5000, 2000, 300); PdCierra(c, &c->Pd); } }
static BOOLEAN PdIntenta(PDEV_CTX c)
{
    ULONG k;
    c->RapPd = 1; c->RapVeces++;
    ChgSet(c, 0x00, 0x1F, 4); ChgSet(c, 0x02, 0x3F, 25);                    // mientras cambia el voltaje, 500 mA de entrada (lo pide la norma)
    PdCalibra(c, c->PdCal[0], c->PdCal[1], c->PdCal[2]); PdAbre(c, &c->Pd);
    c->RapPdErr = PdHabla(c, 9000, 1650, 3500);
    for (k = 0; k < 20; k++) { if (VbusLee(c, &c->RapMv) && c->RapMv > 7500) break; if (c->RapPdErr) break; Duerme(20); }
    PdAnota(c);
    {   static const USHORT R[28] = { 0xE08, 0xE0C, 0xE10, 0xE14, 0xE18, 0xE1C, 0xE20, 0xE24, 0xE28, 0xE30, 0xE50, 0xE54, 0xE58, 0x380, 0x384, 0x388, 0x38C, 0x390, 0x39C, 0x3D4, 0x3D8, 0x3E0, 0x3F0, 0x1808, 0x180C, 0x1810, 0x1B78, 0x1BA0 };
        ULONG d[32]; for (k = 0; k < 28; k++) if (!PmicRead(c, R[k], &d[k])) d[k] = 0xDEAD;
        d[28] = c->Pd.Vistos; d[29] = c->Pd.Crudos; d[30] = c->Pd.Errores; d[31] = c->RapVeces; DiagBin(L"PdExamen", d, sizeof(d)); }
    if (!c->RapPdErr && c->RapMv > 7500 && c->RapMv <= 10000) { c->RapVia = 2; c->RapErr = 0; RapCambia(c, 2); RapAnota(c, 0, 0, 0, 0); return TRUE; }
    PdCierra(c, &c->Pd);
    return FALSE;
}
static VOID Rapida(PDEV_CTX c)
{
    ULONG m, bien = 0, peor = 0, malas, antes, k; ULONG64 ahora = KeQueryInterruptTime(); BOOLEAN toca = FALSE;
    if (!c->ChgOk || !c->Gpio) return;
    if (c->RapVuelta++ % 3 == 0) {                                          // cada ~2 s
        toca = TRUE; m = ParLee(L"Rapida", 0);
        if (m != c->RapModo) { c->RapModo = m; if (c->RapEst == 3) RapCambia(c, 0); c->RapPd = 0; c->RapVeces = 0; }
    }
    m = c->RapModo;
    if (m == 0 || c->OtgPide || c->OtgPuesto) RapSueltaHilos(c); else if (toca) RapTomaHilos(c);
    if (c->VbusStat == 0 || c->VbusStat == 7) { if (c->RapEst || c->RapT0) { GpSale(c->Gpio, GP_LLAVE, 0); RapCambia(c, 0); } PdFin(c, FALSE); c->RapT0 = 0; c->RapPd = 0; c->RapVeces = 0; c->RapVia = 0; return; }
    if (!c->RapT0) c->RapT0 = ahora;
    if (m == 2 && !c->RapEst && !c->RapPd && c->RapVeces < 3 && c->HaveTemp && c->Zona == TB_NORMAL && !c->OtgPuesto && VbusLee(c, &c->RapMv) && c->RapMv > 4000) {
        if (c->RapMv > 7500 && c->RapMv <= 10000) { c->RapPd = 1; c->RapVia = 2; c->RapErr = 0; PdAbre(c, &c->Pd); RapCambia(c, 2); RapAnota(c, 0, 0, 0, c->RapMv); return; }      // ya venia en 9 V (reinicio)
        if (c->RapMv < 5700 && PdIntenta(c)) return;                        // primero PD, apenas entra el cable: la marrana ofrece el menu solo unos segundos
    }
    if (c->RapEst == 2 && c->RapVia == 2 && c->Pd.Vivo && PdAtiende(c, &c->Pd, 0) == 1) { ChgSet(c, 0x00, 0x1F, 4); c->RapPdErr = PdHabla(c, 9000, 1650, 1000); PdAnota(c); }
    if (!toca || !VbusLee(c, &c->RapMv)) return;
    if (c->RapEst == 2) {
        c->RapBaja = c->RapMv < 6000 ? c->RapBaja + 1 : 0; c->RapSube = c->RapMv > 10000 ? c->RapSube + 1 : 0;       // Samsung corta en 10 V
        if (c->RapBaja >= 2) { PdFin(c, FALSE); RapCambia(c, c->RapVia == 2 && c->RapVeces < 3 ? 0 : 3); c->RapPd = 0; c->RapErr = 20; }      // la marrana volvio sola a 5 V: con PD se prueba hasta 3 veces
        else if (c->RapSube >= 2 || m != 2 || (c->HaveTemp && c->TempX10 >= 450)) {      // de mas, nos dijeron que no, o (v2.9.2) 45 C: pedir 5 V
            if (c->RapSube >= 2) ChgSet(c, 0x01, 0x10, 0x00);
            if (c->RapVia == 2) PdFin(c, TRUE); else RapHabla(c, AFC_5V, &bien, &peor);
            Duerme(200); VbusLee(c, &c->RapMv);
            if (c->RapMv > 7500 && c->RapMv <= 10000) { if (c->RapVia == 2) PdAbre(c, &c->Pd); }      // no quiso bajar: seguir con los limites de 9 V y volver a pedirlo
            else { k = (c->RapSube < 2 && m == 2) ? 22 : 21; RapCambia(c, 3); c->RapErr = k; }
        }
        if (c->RapVuelta % 15 == 1 || c->RapEst != 2) RapAnota(c, 0, 0, 0, c->RapMv);
        return;
    }
    if (m == 0) return;
    if (m == 2 && c->RapEst == 3 && c->RapErr == 22 && c->HaveTemp && c->TempX10 <= 400) { RapCambia(c, 0); c->RapErr = 0; c->RapPd = 0; c->RapVeces = 0; return; }      // v2.9.2: ya enfrio, otra vez a 9 V
    if (m != 2 || c->RapEst || ahora - c->RapT0 < 40000000ULL || c->VbusStat == 1 || c->VbusStat == 2 || c->OtgPuesto || !c->HaveTemp || c->Zona != TB_NORMAL) { if (c->RapVuelta % 15 == 1) RapAnota(c, 0, 0, 0, c->RapMv); return; }
    { ULONG v = 0; if (!PmicRead(c, 0x1B9C, &v) || (v & 0x860) != 0x840) { if (c->RapVuelta % 15 == 1) RapAnota(c, 0, 0, 0, c->RapMv); return; } }      // solo si el PMIC dice "cargador de pared" (nunca a un PC)
    antes = c->RapMv;
    if (antes < 4000 || antes > 5700) return;
    if (!ChgSet(c, 0x00, 0x1F, 15) || !ChgSet(c, 0x02, 0x3F, 25)) return;   // antes de que suba: 1600 mA de entrada, 1500 a la bateria
    c->RapErr = 0;
    malas = RapHabla(c, AFC_9V, &bien, &peor);
    for (k = 0; k < 10; k++) { if (VbusLee(c, &c->RapMv) && (c->RapMv > 7500 || c->RapMv < 3500)) break; Duerme(50); }
    c->RapVia = 1; RapCambia(c, c->RapMv > 7500 && c->RapMv <= 10000 ? 2 : 3);
    RapAnota(c, malas, bien, peor, antes);
}

// v2.7: caja negra. Cada 10 s; y si esta prestando corriente por el USB o el voltaje va bajo, se manda al disco para que un apagon no la borre.
static VOID Caja(PDEV_CTX c)
{
    ULONG d[16]; LARGE_INTEGER t; ULONG64 ahora = KeQueryInterruptTime(); UCHAR r9 = 0, r8 = 0;
    if (c->CajaHora && ahora - c->CajaHora < 100000000ULL) return;
    c->CajaHora = ahora;
    if (!c->VMinT || c->VMin < c->VMinT) c->VMinT = c->VMin;
    if (c->ChgOk) { ChgRead(c, 0x08, &r8); if (!c->OtgPuesto) ChgRead(c, 0x09, &r9); }
    KeQuerySystemTime(&t);
    d[0] = t.LowPart; d[1] = (ULONG)t.HighPart; d[2] = (ULONG)(ahora / 10000000); d[3] = (ULONG)c->mV; d[4] = (ULONG)c->mA; d[5] = (ULONG)c->VMin; d[6] = (ULONG)c->VMinMa; d[7] = (ULONG)c->IMin;
    d[8] = c->PctX10; d[9] = (ULONG)c->TempX10; d[10] = c->OtgPuesto | c->OtgMal << 1 | c->OtgPausa << 2 | (c->OtgPide ? 8 : 0) | c->VbusStat << 8 | (ULONG)r8 << 16 | (ULONG)r9 << 24; d[11] = (ULONG)c->Med.MaF; d[12] = (ULONG)c->VMinT; d[13] = c->OtgFlojo; d[14] = c->Reads; d[15] = c->Fails;
    DiagBin(L"Caja", d, sizeof(d));
    if (++c->CajaT % 6 == 0) AprEscribe(c);       // cada minuto
    if (c->OtgPuesto || c->mV < 3650) DiagAlDisco();
    c->VMin = 0; c->IMin = 0;
}

// ---------------- WDF ----------------
VOID WbTimer(WDFTIMER Timer)
{
    PDEV_CTX c = GetCtx(WdfTimerGetParentObject(Timer));
    { ULONG oldVbus = c->VbusStat; BOOLEAN ch;
      if (c->TempVuelta++ % 7 == 0) { Temperatura(c); ChgPerro(c); }   // v2.0: cada ~5 s, antes de tocar el cargador
      ChgTune(c);                                 // v1.3: re-aplicar si el cargador se reconecto (v1.6: antes, para que el estado use el VBUS fresco)
      Rapida(c);                                  // v2.8: antes de OtgTune, para devolver los hilos al USB antes de prestar corriente
      OtgTune(c, FALSE);                          // v2.4
      ch = Sample(c);
      Caja(c);                                    // v2.7
      if (c->AprGuarda != (ULONG)c->Med.Apr) { c->AprGuarda = (ULONG)c->Med.Apr; AprEscribe(c); Diag(L"MedMah", (ULONG)c->Med.Mah); }
      if ((ch || c->VbusStat != oldVbus) && c->ClassHandle) BatteryClassStatusNotify(c->ClassHandle);   // v1.7: avisar al toque si se (des)conecta el cargador
    }
    WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(POLL_MS));
    if ((c->Reads % 90) == 1) {                       // cada minuto, pistas en el registro
        Diag(L"mV", (ULONG)c->mV);
        Diag(L"mA", (ULONG)c->mA);
        Diag(L"PctX10", c->PctX10);
        Diag(L"Reads", c->Reads);
        Diag(L"Fails", c->Fails);
        Diag(L"RawV", c->RawV);
        Diag(L"RawI", c->RawI);
        Diag(L"MedReal", (ULONG)((c->Med.Q0 + (c->Med.UsaSw ? c->Med.QSw : c->Med.QHw)) * 1000 / MbTotal(&c->Med)));
        Diag(L"MedGolpes", (ULONG)c->Med.Golpes); Diag(L"MedSinContador", (ULONG)c->Med.UsaSw); Diag(L"MedEspera", (ULONG)c->Med.Espera); Diag(L"MedLibretaMal", (ULONG)c->Med.LibretaMal);
        Diag(L"MedChip", (ULONG)((c->Med.Q0 + c->Med.QHw) * 1000 / MbTotal(&c->Med))); Diag(L"MedPropia", (ULONG)((c->Med.Q0 + c->Med.QSw) * 1000 / MbTotal(&c->Med)));   // v2.6: las dos cuentas
        Diag(L"MedLleno", (ULONG)c->Med.Lleno); Diag(L"ChrgStat", c->ChrgStat);
        Diag(L"TempX10", (ULONG)c->TempX10); Diag(L"TempZona", c->Zona); Diag(L"TempRaw", c->TempRaw); Diag(L"TempFallas", c->TempFallas);
    }
}


// v1.4: SOLO LECTURA. Foto del estado de velocidad (DVFS) que deja el bootloader, para
// compararla con la de Linux. Cada bloque se lee solo si su reloj ya esta prendido
// (leer un bloque apagado = pantallazo WHEA). No se escribe NADA en ningun registro.
static VOID DumpBlk(PCWSTR Name, ULONG64 Phys, ULONG From, ULONG To)
{
    PHYSICAL_ADDRESS pa; volatile UCHAR *b; ULONG o, n = (To - From) / 4; ULONG *buf;
    pa.QuadPart = (LONGLONG)Phys;
    b = (volatile UCHAR *)MmMapIoSpaceEx(pa, To, PAGE_READWRITE | PAGE_NOCACHE);
    if (!b) return;
    buf = (ULONG *)ExAllocatePool2(POOL_FLAG_PAGED, n * 4, 'leVW');
    if (buf) {
        for (o = 0; o < n; o++) buf[o] = READ_REGISTER_ULONG((volatile ULONG *)(b + From + o * 4));
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Diag", Name, REG_BINARY, buf, n * 4);
        ExFreePool(buf);
    }
    MmUnmapIoSpace((PVOID)b, To);
}

// v1.5: SOLO LECTURA por el I2C automatico del AON (0x32060000), camino "ARM" del driver de
// Samsung (i2c-sprd-hw.c): ARM_RD_CMD 0x13C = (esclavo<<10)|(reg<<2); ARM_RD_DATA 0x140 (bit31 = ocupado).
// Lee los registros del regulador de los nucleos grandes (0x60) y del nodo 0x62, para saber
// que codificacion de voltaje usa de verdad. No escribe nada en el regulador.
static VOID BigVolRead(VOID)
{
    PHYSICAL_ADDRESS pa; volatile UCHAR *b, *aon; ULONG e8, out[12], i, k, d, st;
    static const UCHAR sl[2] = { 0x60, 0x62 };
    pa.QuadPart = 0x327D0000ULL;
    aon = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!aon) return;
    e8 = READ_REGISTER_ULONG((volatile ULONG *)(aon + 0x08));
    MmUnmapIoSpace((PVOID)aon, 0x1000);
    if (!(e8 & (1u << 7))) { Diag(L"BigI2cApagado", 1); return; }
    DumpBlk(L"VelHWI2C2", 0x32060000ULL, 0x070, 0x134);
    pa.QuadPart = 0x32060000ULL;
    b = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!b) return;
    for (k = 0; k < 2; k++) {
        for (i = 0; i < 6; i++) {
            ULONG t;
            out[k * 6 + i] = 0xFFFFFFFF;
            WRITE_REGISTER_ULONG((volatile ULONG *)(b + 0x13C), ((ULONG)sl[k] << 10) | (i << 2));
            for (t = 0; t < 5000; t++) {                      // ~5 ms maximo
                d = READ_REGISTER_ULONG((volatile ULONG *)(b + 0x140));
                if (!(d & 0x80000000u)) break;
                KeStallExecutionProcessor(1);
            }
            st = READ_REGISTER_ULONG((volatile ULONG *)(b + 0x14));
            if (st & 2) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + 0x14), st & ~2u); out[k * 6 + i] = 0xEEEE0000 | (d & 0xFFFF); continue; }  // NACK
            if (t < 5000) out[k * 6 + i] = d & 0xFFFF;
        }
    }
    MmUnmapIoSpace((PVOID)b, 0x1000);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocBateria\\Diag", L"VelBigI2C", REG_BINARY, out, sizeof(out));
}

static VOID VelDump(VOID)
{
    PHYSICAL_ADDRESS pa; volatile UCHAR *aon; ULONG e4, e8;
    pa.QuadPart = 0x327D0000ULL;
    aon = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!aon) return;
    e4 = READ_REGISTER_ULONG((volatile ULONG *)(aon + 0x04));
    e8 = READ_REGISTER_ULONG((volatile ULONG *)(aon + 0x08));
    MmUnmapIoSpace((PVOID)aon, 0x1000);
    Diag(L"VelAon04", e4); Diag(L"VelAon08", e8);
    DumpBlk(L"VelAON", 0x327D0000ULL, 0x000, 0x010);
    if (e4 & (1u << 7)) {                                      // modulo DVFS
        DumpBlk(L"VelCPUDVFS", 0x322A8000ULL, 0x000, 0x300);
        DumpBlk(L"VelTOPDVFS", 0x322A0000ULL, 0x000, 0x200);
    }
    if (e4 & (1u << 12)) {                                     // analogicos (MPLL)
        DumpBlk(L"VelANG3C", 0x323C0000ULL, 0x070, 0x0E0);
        DumpBlk(L"VelANG3B", 0x323B0000ULL, 0x020, 0x050);
    }
    if (e8 & (1u << 7)) DumpBlk(L"VelHWI2C", 0x32060000ULL, 0x000, 0x070);   // I2C automatico del voltaje grande
    if (e8 & (1u << 8)) DumpBlk(L"VelPMU4FC", 0x327E0000ULL, 0x4F0, 0x500);  // bloqueo de apagado DCDC
    BigVolRead();                                              // v1.5
    Diag(L"VelListo", 1);
}

NTSTATUS WbPrepare(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Tr)
{
    PDEV_CTX c = GetCtx(Device);
    PHYSICAL_ADDRESS pa;
    UNREFERENCED_PARAMETER(Raw); UNREFERENCED_PARAMETER(Tr);
    pa.QuadPart = ADI_PHYS;
    c->Adi = (volatile UCHAR *)MmMapIoSpaceEx(pa, ADI_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    c->Hwl = MapLockSafe();                       // v1.1: prende el reloj del candado primero
    if (!c->Adi) return STATUS_INSUFFICIENT_RESOURCES;
    pa.QuadPart = GPIO_PHYS; c->Gpio = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);      // v2.8
    // v2.8: GPIO 137 (draw-vbus) firme en 0, como charger-manager.c al arrancar. En 1 manda a tierra el voltaje del conector; WINSOC lo dejaba suelto. Aqui NUNCA se pone en 1.
    if (c->Gpio) { GpBit(c->Gpio, GP_CORTO, 0x04, 1); GpBit(c->Gpio, GP_CORTO, 0x00, 0); GpSale(c->Gpio, GP_CORTO, 0); }
    Diag(L"Version", 0x295);
    VelDump();                                    // v1.4: solo lectura
    Diag(L"Candado", c->Hwl ? 1 : 0);
    // prender FGU (MODULE_EN0 bit7) y su reloj RTC (CLK_EN0 bit6), igual que Linux
    PmicSetBits(c, PMIC_MODULE_EN0, 1u << 7);
    PmicSetBits(c, PMIC_CLK_EN0, 1u << 6);
    Calibrate(c);
    { ULONG ef = 0; int a, b; BOOLEAN okE = EfuseRead(c, 19, &ef);            // v2.0: calib@1 del DTS = byte 0x26 = bloque 19
      TbCalibra(okE, ef, &a, &b); c->Adc1000 = a; c->Adc100 = b; Diag(L"TempCalib", okE ? ef : 0xFFFFFFFF); }
    { ULONG k, b[3] = { 3, 1, 15 };               // v2.9: calibracion del bloque PD (pdrc @6, pddelta @2, pdref @0x1e)
      for (k = 0; k < 3; k++) { ULONG v = 0; c->PdCal[k] = EfuseRead(c, b[k], &v) ? (v & 0xFFFF) : 0; } DiagBin(L"PdCalib", c->PdCal, sizeof(c->PdCal)); }
    PmicSetBits(c, PMIC_MODULE_EN0, 1u << 5);     // ADC, igual que sc27xx_adc_enable()
    PmicSetBits(c, PMIC_ARM_CLK_EN, (1u << 5) | (1u << 6));
    c->Zona = TB_NORMAL;
    { ULONG id;                                   // v2.2: que bateria es (canal 3), como battery_id_via_adc.c
      if (AdcLee(c, 3, &id)) c->IdMv = (ULONG)TbMv((int)id, c->Adc1000, c->Adc100);
      RtlZeroMemory(&c->Med, sizeof(c->Med));
      c->Med.Pila = MbPilaDe((int)c->IdMv); c->Med.Vol1000 = c->Vol1000; c->Med.Cur1000 = c->Cur1000;
      Diag(L"PilaIdMv", c->IdMv); Diag(L"PilaTipo", (ULONG)c->Med.Pila); }
    c->Antes[0] = DiagLee(L"PctX10"); c->Antes[1] = DiagLee(L"MedReal"); c->Antes[2] = DiagLee(L"MedSinContador");
    c->Antes[3] = DiagLee(L"mV"); c->Antes[4] = DiagLee(L"MedChip"); c->Antes[5] = DiagLee(L"MedPropia");
    AprCarga(c);                                  // v2.7
    c->LlenaMwh = c->Med.Mah ? (ULONG)c->Med.Mah * NOMINAL_MV / 1000 : DESIGN_MWH; c->AprGuarda = (ULONG)c->Med.Apr; Diag(L"MedMah", (ULONG)c->Med.Mah);
    { ULONG caja[16];                             // la caja negra de la vez anterior se guarda aparte antes de empezar otra
      if (DiagBinLee(L"Caja", caja, sizeof(caja))) { static const WCHAR *N[4] = { L"CajaAntes0", L"CajaAntes1", L"CajaAntes2", L"CajaAntes3" }; ULONG n = DiagLee(L"CajaN"); if (n == 0xFFFFFFFF) n = 0; DiagBin(N[n & 3], caja, sizeof(caja)); Diag(L"CajaN", n + 1); } }
    { ULONG vi, ci;                               // la corriente primero: la temperatura la compensa, y el medidor usa las dos
      if (PmicRead(c, FGU_BASE + FGU_CURRENT, &ci)) c->mA = DivRound((LONG64)((LONG)ci - FGU_CUR_ZERO) * 1000, c->Cur1000);
      if (PmicRead(c, FGU_BASE + 0x28, &vi)) Diag(L"MedPocv", vi);
      if (MbContador(c, (unsigned *)&vi)) Diag(L"MedContadorAlPrender", vi);
      if (PmicRead(c, MB_AREA0 + 8, &vi)) Diag(L"MedLibreta0", vi);
      if (PmicRead(c, MB_AREA1 + 8, &vi)) Diag(L"MedLibreta1", vi); }
    Temperatura(c);
    ChgInit(c);                                   // v1.3
    ChgTune(c);
    Sample(c);
    Bitacora(c);
    Diag(L"MedFuente", (ULONG)c->Med.Fuente);
    Diag(L"TempX10", (ULONG)c->TempX10); Diag(L"TempZona", c->Zona); Diag(L"TempRaw", c->TempRaw);
    Diag(L"mV", (ULONG)c->mV);
    Diag(L"mA", (ULONG)c->mA);
    Diag(L"PctX10", c->PctX10);
    return STATUS_SUCCESS;
}

NTSTATUS WbRelease(WDFDEVICE Device, WDFCMRESLIST Tr)
{
    PDEV_CTX c = GetCtx(Device);
    UNREFERENCED_PARAMETER(Tr);
    // v2.8.3: ESTE es el momento de despedirse del hardware. KMDF llama a SelfManagedIoCleanup DESPUES de aqui, cuando los registros ya no estan
    // (tocarlos alla fue el pantallazo 0x1E del 30-dic). Primero se para el reloj, para que nadie quede leyendo.
    if (c->Timer) WdfTimerStop(c->Timer, TRUE);
    if (c->Adi) { AprEscribe(c); if (c->Gpio) PdFin(c, TRUE); RapSueltaHilos(c); if (c->Gpio && c->ChgOk) GpSale(c->Gpio, GP_LLAVE, 0); if (c->I2c) OtgTune(c, TRUE); }
    c->ChgOk = FALSE;
    if (c->Adi) { MmUnmapIoSpace((PVOID)c->Adi, ADI_SIZE); c->Adi = NULL; }
    if (c->Hwl) { MmUnmapIoSpace((PVOID)c->Hwl, 0x1000); c->Hwl = NULL; }
    if (c->I2c) { MmUnmapIoSpace((PVOID)c->I2c, 0x100); c->I2c = NULL; }
    if (c->Gpio) { MmUnmapIoSpace((PVOID)c->Gpio, 0x1000); c->Gpio = NULL; }
    return STATUS_SUCCESS;
}

NTSTATUS WbIoInit(WDFDEVICE Device)
{
    PDEV_CTX c = GetCtx(Device);
    BATTERY_MINIPORT_INFO mi;
    NTSTATUS st;
    RtlZeroMemory(&mi, sizeof(mi));
    mi.MajorVersion = BATTERY_CLASS_MAJOR_VERSION;
    mi.MinorVersion = BATTERY_CLASS_MINOR_VERSION;
    mi.Context = c;
    mi.QueryTag = WbQueryTag;
    mi.QueryInformation = WbQueryInfo;
    mi.SetInformation = WbSetInfo;
    mi.QueryStatus = WbQueryStatus;
    mi.SetStatusNotify = WbSetNotify;
    mi.DisableStatusNotify = WbDisableNotify;
    mi.Pdo = WdfDeviceWdmGetPhysicalDevice(Device);
    mi.DeviceName = NULL;
    st = BatteryClassInitializeDevice(&mi, &c->ClassHandle);
    Diag(L"ClassInit", (ULONG)st);
    if (!NT_SUCCESS(st)) return st;
    {   // v2.4: si no se puede, la bateria sigue igual y solo falta el OTG
        OBJECT_ATTRIBUTES oa; UNICODE_STRING n; RtlInitUnicodeString(&n, L"\\Callback\\WinsocOtg");
        InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        if (NT_SUCCESS(ExCreateCallback(&c->OtgAviso, &oa, TRUE, TRUE))) c->OtgReg = ExRegisterCallback(c->OtgAviso, OtgOido, c); else c->OtgAviso = NULL;
        Diag(L"OtgListo", c->OtgReg ? 1 : 0);
    }
    WdfTimerStart(c->Timer, WDF_REL_TIMEOUT_IN_MS(POLL_MS));
    return STATUS_SUCCESS;
}

VOID WbIoCleanup(WDFDEVICE Device)
{
    PDEV_CTX c = GetCtx(Device);
    if (c->OtgReg) { ExUnregisterCallback(c->OtgReg); c->OtgReg = NULL; }
    if (c->OtgAviso) { ObDereferenceObject(c->OtgAviso); c->OtgAviso = NULL; }
    WdfTimerStop(c->Timer, TRUE);
    if (c->ClassHandle) { BatteryClassUnload(c->ClassHandle); c->ClassHandle = NULL; }
}

// los IOCTL de bateria los atiende battc.sys
NTSTATUS WbIoctlPre(WDFDEVICE Device, PIRP Irp)
{
    PDEV_CTX c = GetCtx(Device);
    NTSTATUS st = STATUS_NOT_SUPPORTED;
    if (c->ClassHandle) st = BatteryClassIoctl(c->ClassHandle, Irp);
    if (st == STATUS_NOT_SUPPORTED) {
        IoSkipCurrentIrpStackLocation(Irp);
        st = WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
    }
    return st;
}

NTSTATUS WbAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_TIMER_CONFIG tcfg;
    WDFDEVICE dev;
    PDEV_CTX c;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(Driver);

    WdfDeviceInitSetDeviceType(Init, FILE_DEVICE_BATTERY);
    st = WdfDeviceInitAssignWdmIrpPreprocessCallback(Init, WbIoctlPre, IRP_MJ_DEVICE_CONTROL, NULL, 0);
    if (!NT_SUCCESS(st)) return st;

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = WbPrepare;
    pnp.EvtDeviceReleaseHardware = WbRelease;
    pnp.EvtDeviceSelfManagedIoInit = WbIoInit;
    pnp.EvtDeviceSelfManagedIoCleanup = WbIoCleanup;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, DEV_CTX);
    st = WdfDeviceCreate(&Init, &attr, &dev);
    if (!NT_SUCCESS(st)) return st;
    c = GetCtx(dev);
    c->Device = dev;
    c->Tag = 1;
    c->Vol1000 = 693; c->Cur1000 = 1386; c->LlenaMwh = DESIGN_MWH;
    ExInitializeFastMutex(&c->Lock);

    WDF_TIMER_CONFIG_INIT(&tcfg, WbTimer);                 // de un solo tiro; se re-arma en WbTimer
    tcfg.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = dev;
    attr.ExecutionLevel = WdfExecutionLevelPassive;       // el registro y battc piden PASSIVE
    st = WdfTimerCreate(&tcfg, &attr, &c->Timer);
    return st;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, WbAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
