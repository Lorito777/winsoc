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
    volatile UCHAR  *I2c;               // v1.3: I2C4 (cargador SGM4154x @0x3B)
    BOOLEAN          ChgOk;
    ULONG            ChgTick, VbusStat, ChgWrites;
    LONG             Adc1000, Adc100;   // v2.0: calibracion del ADC
    LONG             TempX10;           // decimas de grado
    ULONG            Zona, TempFallas, TempRaw, TempVuelta, Pausas;
    BOOLEAN          HaveTemp;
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

// ---- candado de hardware compartido con WinsocKeys ----
static BOOLEAN HwLock(PDEV_CTX c)
{
    ULONG i;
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

// lee el FGU y actualiza el estado; TRUE si algo cambio para avisar a Windows
static BOOLEAN Sample(PDEV_CTX c)
{
    ULONG vr, cr, target, old;
    LONG mv, ma;
    BOOLEAN changed;
    if (!PmicRead(c, FGU_BASE + FGU_VOLTAGE, &vr) || !PmicRead(c, FGU_BASE + FGU_CURRENT, &cr)) { c->Fails++; return FALSE; }
    c->Reads++;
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
    // v2.0: la temperatura manda (mismos limites que el Android de la tablet)
    if (c->Zona == TB_CALIENTE || c->Zona == TB_FRIA) {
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
        bi.FullChargedCapacity = DESIGN_MWH;
        bi.DefaultAlert1 = DESIGN_MWH * 7 / 100;            // "bateria baja"
        bi.DefaultAlert2 = DESIGN_MWH * 4 / 100;            // "critica"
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
            t = (ULONG)(((ULONG64)c->PctX10 * DESIGN_MAH * 3600) / (1000ULL * (ULONG)(-c->mA)));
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
        St->Capacity = (ULONG)(((ULONG64)DESIGN_MWH * c->PctX10) / 1000);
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

// ---------------- WDF ----------------
VOID WbTimer(WDFTIMER Timer)
{
    PDEV_CTX c = GetCtx(WdfTimerGetParentObject(Timer));
    { ULONG oldVbus = c->VbusStat; BOOLEAN ch;
      if (c->TempVuelta++ % 7 == 0) { Temperatura(c); ChgPerro(c); }   // v2.0: cada ~5 s, antes de tocar el cargador
      ChgTune(c);                                 // v1.3: re-aplicar si el cargador se reconecto (v1.6: antes, para que el estado use el VBUS fresco)
      ch = Sample(c);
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
    Diag(L"Version", 0x230);
    VelDump();                                    // v1.4: solo lectura
    Diag(L"Candado", c->Hwl ? 1 : 0);
    // prender FGU (MODULE_EN0 bit7) y su reloj RTC (CLK_EN0 bit6), igual que Linux
    PmicSetBits(c, PMIC_MODULE_EN0, 1u << 7);
    PmicSetBits(c, PMIC_CLK_EN0, 1u << 6);
    Calibrate(c);
    { ULONG ef = 0; int a, b; BOOLEAN okE = EfuseRead(c, 19, &ef);            // v2.0: calib@1 del DTS = byte 0x26 = bloque 19
      TbCalibra(okE, ef, &a, &b); c->Adc1000 = a; c->Adc100 = b; Diag(L"TempCalib", okE ? ef : 0xFFFFFFFF); }
    PmicSetBits(c, PMIC_MODULE_EN0, 1u << 5);     // ADC, igual que sc27xx_adc_enable()
    PmicSetBits(c, PMIC_ARM_CLK_EN, (1u << 5) | (1u << 6));
    c->Zona = TB_NORMAL;
    { ULONG id;                                   // v2.2: que bateria es (canal 3), como battery_id_via_adc.c
      if (AdcLee(c, 3, &id)) c->IdMv = (ULONG)TbMv((int)id, c->Adc1000, c->Adc100);
      RtlZeroMemory(&c->Med, sizeof(c->Med));
      c->Med.Pila = MbPilaDe((int)c->IdMv); c->Med.Vol1000 = c->Vol1000; c->Med.Cur1000 = c->Cur1000;
      Diag(L"PilaIdMv", c->IdMv); Diag(L"PilaTipo", (ULONG)c->Med.Pila); }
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
    if (c->Adi) { MmUnmapIoSpace((PVOID)c->Adi, ADI_SIZE); c->Adi = NULL; }
    if (c->Hwl) { MmUnmapIoSpace((PVOID)c->Hwl, 0x1000); c->Hwl = NULL; }
    if (c->I2c) { MmUnmapIoSpace((PVOID)c->I2c, 0x100); c->I2c = NULL; }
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
    WdfTimerStart(c->Timer, WDF_REL_TIMEOUT_IN_MS(POLL_MS));
    return STATUS_SUCCESS;
}

VOID WbIoCleanup(WDFDEVICE Device)
{
    PDEV_CTX c = GetCtx(Device);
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
    c->Vol1000 = 693; c->Cur1000 = 1386;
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
