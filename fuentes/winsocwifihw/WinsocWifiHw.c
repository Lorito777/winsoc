/*
  WINSOC - WinsocWifiHw.sys: acceso al hardware del WiFi (Marlin3 / UMW2652) para wifi.exe.

  Driver chiquito (sin PnP, servicio que se arranca a mano). Da a wifi.exe:
   - lectura/escritura de registros, SOLO en una lista fija de bloques del WiFi
     (controlador SDIO1, GPIO, relojes del SDIO1 y del 32 kHz);
   - lectura / lectura-modificacion-escritura del PMIC por ADI, SOLO en los registros
     de los reguladores del WiFi, con el candado de hardware 31 (el mismo de WinsocBateria/WinsocKeys);
   - comandos SD (CMD0/3/5/7/52) y CMD53 por ADMA2 con un buffer DMA propio
     (lo mismo que probo el UEFI en los hitos 1 a 4).
  Solo lo puede abrir un administrador. No toca el eMMC ni ningun otro disco.
*/
#include <ntddk.h>

#define DEV_NAME   L"\\Device\\WinsocWifi"
#define LNK_NAME   L"\\DosDevices\\WinsocWifi"

#define IOCTL_W_MMIO   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_PMIC   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_CMD    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_CMD53  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_VER    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x904, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_RXPOLL CTL_CODE(FILE_DEVICE_UNKNOWN, 0x905, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define W_VERSION      0x0120

typedef struct { ULONG Op, Width; ULONGLONG Phys; ULONG Val, Res; } W_MMIO;           // Op 0 leer 1 escribir 2 OR 3 AND-NOT
typedef struct { ULONG Op, Reg, Mask, Val, Res, Ok; } W_PMIC;                         // Op 0 leer 1 RMW
typedef struct { ULONG Cmd, Arg, Rsp, Resp; LONG Ret; } W_CMD;
typedef struct { ULONG Write, Addr, Incr, Blocks, Len; LONG Ret; ULONG IntSts, Res; UCHAR Data[1]; } W_CMD53;
#define W53_HDR   FIELD_OFFSET(W_CMD53, Data)
#define W53_MAX   (16 * 840)
#define WF_BLK    840

// bloques permitidos (1 pagina cada uno)
static const ULONGLONG g_Pages[] = {
    0x71200000ULL,   // controlador SDIO1 (sdhc-r11p1)
    0x71001000ULL,   // AP AHB: sdio1-eb (0x71001000 bit 23)
    0x32070000ULL,   // GPIO (143 chip-en, 95 reset, 32 interrupcion)
    0x32080000ULL,   // AUX0 32 kHz (0x32080228)
    0x327D1000ULL,   // AON APB set: aux0-eb (0x327D1000), sdio1 2x/1x (0x327D113C)
    0x20200000ULL,   // selector de reloj del SDIO1 (0x20200088)
};
#define NPAGES (sizeof(g_Pages) / sizeof(g_Pages[0]))
// registros del PMIC permitidos (reguladores del WiFi y el desbloqueo)
static const ULONG g_PmicRegs[] = { 0x1BD0, 0x1A4C, 0x1998, 0x1994, 0x1920, 0x191C, 0x1AC8, 0x19D4, 0x19D0, 0x1ACC };

#define ADI_PHYS        0x32100000ULL
#define ADI_RD_CMD      0x28
#define ADI_RD_DATA     0x2C
#define ADI_FIFO_STS    0x30
#define ADI_FIFO_EMPTY  (1u << 10)
#define ADI_FIFO_FULL   (1u << 11)
#define ADI_RD_BUSY     (1u << 31)
#define ADI_SLAVE       0x20000
#define HWLOCK_TOKEN    (0x800 + 4 * 31)
#define HWLOCK_FREE     0x55AA10C5

static volatile UCHAR *g_Map[NPAGES];
static volatile UCHAR *g_Adi, *g_Hwl;
static PUCHAR g_DmaBuf, g_Desc;
static PHYSICAL_ADDRESS g_DmaPa, g_DescPa;
static FAST_MUTEX g_Lock;
static PDEVICE_OBJECT g_Dev;
// v1.1: diagnostico de arranque en HKLM\SYSTEM\CurrentControlSet\Services\WinsocWifiHw\Diag
static VOID Diag(PCWSTR Name, ULONG V)
{
    RtlCreateRegistryKey(RTL_REGISTRY_SERVICES, L"WinsocWifiHw\\Diag");
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"WinsocWifiHw\\Diag", Name, REG_DWORD, &V, sizeof(V));
}

#define SD(off) (g_Map[0] + (off))
static ULONG  R32(ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)SD(o)); }
static USHORT R16(ULONG o) { return READ_REGISTER_USHORT((volatile USHORT *)SD(o)); }
static UCHAR  R8(ULONG o)  { return READ_REGISTER_UCHAR(SD(o)); }
static VOID W32(ULONG o, ULONG v)  { WRITE_REGISTER_ULONG((volatile ULONG *)SD(o), v); }
static VOID W16(ULONG o, USHORT v) { WRITE_REGISTER_USHORT((volatile USHORT *)SD(o), v); }
static VOID W8(ULONG o, UCHAR v)   { WRITE_REGISTER_UCHAR(SD(o), v); }

// ---------------- ADI / PMIC ----------------
static BOOLEAN HwLock(VOID)
{
    ULONG i;
    if (!g_Hwl) return TRUE;
    for (i = 0; i < 2000; i++) {
        if (READ_REGISTER_ULONG((volatile ULONG *)(g_Hwl + HWLOCK_TOKEN)) == 0) return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}
static VOID HwUnlock(VOID) { if (g_Hwl) WRITE_REGISTER_ULONG((volatile ULONG *)(g_Hwl + HWLOCK_TOKEN), HWLOCK_FREE); }
static BOOLEAN AdiRead(ULONG reg, ULONG *val)
{
    ULONG t, v;
    WRITE_REGISTER_ULONG((volatile ULONG *)(g_Adi + ADI_RD_CMD), (ULONG)(ADI_PHYS + ADI_SLAVE + reg));
    for (t = 0; t < 100000; t++) {
        v = READ_REGISTER_ULONG((volatile ULONG *)(g_Adi + ADI_RD_DATA));
        if (!(v & ADI_RD_BUSY)) { *val = v & 0xFFFF; return TRUE; }
    }
    return FALSE;
}
static BOOLEAN AdiWrite(ULONG reg, ULONG val)
{
    ULONG t;
    for (t = 0; t < 100000; t++) if (READ_REGISTER_ULONG((volatile ULONG *)(g_Adi + ADI_FIFO_STS)) & ADI_FIFO_EMPTY) break;
    for (t = 0; t < 100000; t++) {
        if (!(READ_REGISTER_ULONG((volatile ULONG *)(g_Adi + ADI_FIFO_STS)) & ADI_FIFO_FULL)) {
            WRITE_REGISTER_ULONG((volatile ULONG *)(g_Adi + ADI_SLAVE + reg), val); return TRUE;
        }
    }
    return FALSE;
}
static volatile UCHAR *MapLockSafe(VOID)
{
    PHYSICAL_ADDRESS pa; volatile UCHAR *aon, *hl = NULL;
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

// ---------------- SDIO1 (copiado del UEFI v10b, probado en la tablet) ----------------
static VOID SdReset(UCHAR Mask)
{
    ULONG t;
    W8(0x2F, R8(0x2F) | Mask);
    for (t = 0; t < 100000 && (R8(0x2F) & Mask); t++) KeStallExecutionProcessor(1);
}
static LONG SdCmd(ULONG Cmd, ULONG Arg, ULONG Rsp, ULONG *Resp)
{
    ULONG S = 0, t;
    for (t = 0; t < 100000 && (R32(0x24) & 1); t++) KeStallExecutionProcessor(1);
    W32(0x38, 0); W32(0x34, 0xFFFFFEFF); W32(0x30, 0xFFFFFFFF);
    W32(0x08, Arg);
    W32(0x0C, (Cmd << 24) | (Rsp << 16));
    for (t = 0; t < 200000; t++) { S = R32(0x30); if ((S & 0xFFFF8000U) || (S & 1)) break; KeStallExecutionProcessor(1); }
    W32(0x30, 0xFFFFFFFF);
    if ((S & 0xFFFF8000U) || !(S & 1)) { SdReset(2 | 4); return (LONG)((S ? S : 0xFFFFFFFF) | 0x80000000); }
    if (Resp) *Resp = R32(0x10);
    if (Rsp == 0x1B) { for (t = 0; t < 100000 && !(R32(0x30) & 2); t++) KeStallExecutionProcessor(1); W32(0x30, 0xFFFFFFFF); }
    return 0;
}
static LONG SdCmd53(BOOLEAN Write, ULONG Addr, BOOLEAN Incr, ULONG Blocks, PUCHAR Buf, ULONG Len, ULONG *IntSts)
{
    ULONG Arg, S = 0, Size = Blocks ? WF_BLK * Blocks : Len, t;
    ULONG *d = (ULONG *)g_Desc;
    if (Size == 0 || Size > W53_MAX || (!Blocks && Len > 512)) return -8;
    RtlZeroMemory(g_DmaBuf, W53_MAX);
    if (Write) RtlCopyMemory(g_DmaBuf, Buf, Size);
    d[0] = 0x21 | 0x2 | ((Size & 0xFFFF) << 16);
    d[1] = g_DmaPa.LowPart; d[2] = (ULONG)g_DmaPa.HighPart; d[3] = 0;
    KeMemoryBarrier();
    Arg = (Write ? 0x80000000u : 0) | (1u << 28) | (Blocks ? (1u << 27) : 0) | (Incr ? (1u << 26) : 0) | (Addr << 9) | (Blocks ? Blocks : (Len & 0x1FF));
    for (t = 0; t < 100000 && (R32(0x24) & 3); t++) KeStallExecutionProcessor(1);
    W32(0x38, 0); W32(0x34, 0xFFFFFEFF); W32(0x30, 0xFFFFFFFF);
    W8(0x2E, 0xE);
    W16(0x3E, (USHORT)((R16(0x3E) | 0x2000) & ~0x0400));
    W8(0x28, (UCHAR)((R8(0x28) & ~0x18) | 0x10));
    W32(0x58, g_DescPa.LowPart);
    W32(0x5C, (ULONG)g_DescPa.HighPart);
    W16(0x04, (USHORT)((Blocks ? WF_BLK : Size) | 0x7000));
    W32(0x00, Blocks ? Blocks : 1);
    W32(0x08, Arg);
    W32(0x0C, (53u << 24) | (1u << 21) | (0x1Au << 16) | (Write ? 0 : (1u << 4)) | ((Blocks > 1) ? (1u << 5) : 0) | 2 | 1);
    for (t = 0; t < 1000000; t++) { S = R32(0x30); if ((S & 0xFFFF8000U) || (S & 2)) break; KeStallExecutionProcessor(1); }
    *IntSts = S;
    W32(0x30, 0xFFFFFFFF);
    if ((S & 0xFFFF8000U) || !(S & 2)) { SdReset(2 | 4); return (S & 0xFFFF8000U) ? -1 : -2; }
    KeMemoryBarrier();
    if (!Write) RtlCopyMemory(Buf, g_DmaBuf, Size);
    return 0;
}

static volatile UCHAR *FindPage(ULONGLONG Phys, ULONG Width)
{
    ULONG i;
    if ((Width != 1 && Width != 2 && Width != 4) || (Phys & (Width - 1))) return NULL;
    for (i = 0; i < NPAGES; i++)
        if (g_Map[i] && Phys >= g_Pages[i] && Phys + Width <= g_Pages[i] + 0x1000) return g_Map[i] + (Phys - g_Pages[i]);
    return NULL;
}
static BOOLEAN PmicAllowed(ULONG Reg)
{
    ULONG i;
    for (i = 0; i < sizeof(g_PmicRegs) / sizeof(g_PmicRegs[0]); i++) if (g_PmicRegs[i] == Reg) return TRUE;
    return FALSE;
}

static NTSTATUS DoIoctl(ULONG Code, PVOID Buf, ULONG InLen, ULONG OutLen, ULONG_PTR *Info)
{
    switch (Code) {
    case IOCTL_W_VER:
        if (OutLen < 4) return STATUS_BUFFER_TOO_SMALL;
        *(ULONG *)Buf = W_VERSION; *Info = 4; return STATUS_SUCCESS;
    case IOCTL_W_MMIO: {
        W_MMIO *m = (W_MMIO *)Buf; volatile UCHAR *p; ULONG v = 0;
        if (InLen < sizeof(*m) || OutLen < sizeof(*m)) return STATUS_BUFFER_TOO_SMALL;
        p = FindPage(m->Phys, m->Width);
        if (!p) return STATUS_ACCESS_DENIED;
        if (m->Width == 4) v = READ_REGISTER_ULONG((volatile ULONG *)p);
        else if (m->Width == 2) v = READ_REGISTER_USHORT((volatile USHORT *)p);
        else v = READ_REGISTER_UCHAR(p);
        if (m->Op) {
            if (m->Op == 1) v = m->Val; else if (m->Op == 2) v |= m->Val; else v &= ~m->Val;
            if (m->Width == 4) WRITE_REGISTER_ULONG((volatile ULONG *)p, v);
            else if (m->Width == 2) WRITE_REGISTER_USHORT((volatile USHORT *)p, (USHORT)v);
            else WRITE_REGISTER_UCHAR(p, (UCHAR)v);
        }
        m->Res = v; *Info = sizeof(*m); return STATUS_SUCCESS;
    }
    case IOCTL_W_PMIC: {
        W_PMIC *m = (W_PMIC *)Buf; ULONG v = 0; BOOLEAN ok = FALSE;
        if (InLen < sizeof(*m) || OutLen < sizeof(*m)) return STATUS_BUFFER_TOO_SMALL;
        if (!g_Adi || !PmicAllowed(m->Reg)) return STATUS_ACCESS_DENIED;
        if (HwLock()) {
            ok = AdiRead(m->Reg, &v);
            if (ok && m->Op == 1) { v = (v & ~m->Mask) | (m->Val & m->Mask); ok = AdiWrite(m->Reg, v); }
            HwUnlock();
        }
        m->Res = v; m->Ok = ok; *Info = sizeof(*m); return STATUS_SUCCESS;
    }
    case IOCTL_W_CMD: {
        W_CMD *c = (W_CMD *)Buf;
        if (InLen < sizeof(*c) || OutLen < sizeof(*c)) return STATUS_BUFFER_TOO_SMALL;
        if (!g_Map[0]) return STATUS_DEVICE_NOT_READY;
        if (c->Cmd == 0xFF) { SdReset((UCHAR)c->Arg); c->Ret = 0; }      // reset del controlador
        else c->Ret = SdCmd(c->Cmd & 0x3F, c->Arg, c->Rsp & 0xFF, &c->Resp);
        *Info = sizeof(*c); return STATUS_SUCCESS;
    }
    case IOCTL_W_RXPOLL: {
        // v1.2: si la linea de interrupcion del chip (GPIO 32) esta arriba, o Force, lee 3 bloques del puerto 0x20
        W_CMD53 *c = (W_CMD53 *)Buf; volatile UCHAR *g = g_Map[2] + 0x100; ULONG bit = 1u << 0;
        if (InLen < W53_HDR || OutLen < W53_HDR + 3 * WF_BLK) return STATUS_BUFFER_TOO_SMALL;
        if (!g_Map[0] || !g_Map[2] || !g_DmaBuf) return STATUS_DEVICE_NOT_READY;
        if (!c->Write) {   // Write = "forzar lectura" (hay paquetes pendientes)
            WRITE_REGISTER_ULONG((volatile ULONG *)(g + 4), READ_REGISTER_ULONG((volatile ULONG *)(g + 4)) | bit);
            WRITE_REGISTER_ULONG((volatile ULONG *)(g + 8), READ_REGISTER_ULONG((volatile ULONG *)(g + 8)) & ~bit);
            WRITE_REGISTER_ULONG((volatile ULONG *)(g + 0x28), READ_REGISTER_ULONG((volatile ULONG *)(g + 0x28)) | bit);
            if (!(READ_REGISTER_ULONG((volatile ULONG *)g) & bit)) { c->Ret = 1; *Info = W53_HDR; return STATUS_SUCCESS; }
        }
        c->Ret = SdCmd53(FALSE, 0x20, FALSE, 3, c->Data, 0, &c->IntSts);
        *Info = c->Ret ? W53_HDR : W53_HDR + 3 * WF_BLK; return STATUS_SUCCESS;
    }
    case IOCTL_W_CMD53: {
        W_CMD53 *c = (W_CMD53 *)Buf; ULONG Size;
        if (InLen < W53_HDR) return STATUS_BUFFER_TOO_SMALL;
        if (!g_Map[0] || !g_DmaBuf) return STATUS_DEVICE_NOT_READY;
        Size = c->Blocks ? c->Blocks * WF_BLK : c->Len;
        if (c->Blocks > 16 || Size == 0 || Size > W53_MAX || c->Addr > 0x1FFFF) return STATUS_INVALID_PARAMETER;
        if (c->Write ? (InLen < W53_HDR + Size) : (OutLen < W53_HDR + Size)) return STATUS_BUFFER_TOO_SMALL;
        c->Ret = SdCmd53(c->Write != 0, c->Addr, c->Incr != 0, c->Blocks, c->Data, c->Len, &c->IntSts);
        *Info = c->Write ? W53_HDR : W53_HDR + Size; return STATUS_SUCCESS;
    }
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS DispCreateClose(PDEVICE_OBJECT D, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(D);
    if (s->MajorFunction == IRP_MJ_CREATE && Irp->RequestorMode == UserMode) {
        LUID priv = RtlConvertLongToLuid(SE_LOAD_DRIVER_PRIVILEGE);
        if (!SeSinglePrivilegeCheck(priv, UserMode)) st = STATUS_ACCESS_DENIED;   // solo administradores
    }
    Irp->IoStatus.Status = st; Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}
static NTSTATUS DispIoctl(PDEVICE_OBJECT D, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    ULONG_PTR info = 0; NTSTATUS st;
    UNREFERENCED_PARAMETER(D);
    ExAcquireFastMutex(&g_Lock);
    st = DoIoctl(s->Parameters.DeviceIoControl.IoControlCode, Irp->AssociatedIrp.SystemBuffer,
                 s->Parameters.DeviceIoControl.InputBufferLength, s->Parameters.DeviceIoControl.OutputBufferLength, &info);
    ExReleaseFastMutex(&g_Lock);
    Irp->IoStatus.Status = st; Irp->IoStatus.Information = NT_SUCCESS(st) ? info : 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}
static VOID Unload(PDRIVER_OBJECT Drv)
{
    UNICODE_STRING l; ULONG i;
    UNREFERENCED_PARAMETER(Drv);
    RtlInitUnicodeString(&l, LNK_NAME); IoDeleteSymbolicLink(&l);
    if (g_Dev) IoDeleteDevice(g_Dev);
    for (i = 0; i < NPAGES; i++) if (g_Map[i]) MmUnmapIoSpace((PVOID)g_Map[i], 0x1000);
    if (g_Adi) MmUnmapIoSpace((PVOID)g_Adi, 0x30000);
    if (g_Hwl) MmUnmapIoSpace((PVOID)g_Hwl, 0x1000);
    if (g_DmaBuf) MmFreeContiguousMemorySpecifyCache(g_DmaBuf, W53_MAX, MmNonCached);
    if (g_Desc) MmFreeContiguousMemorySpecifyCache(g_Desc, 0x1000, MmNonCached);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT Drv, PUNICODE_STRING Reg)
{
    UNICODE_STRING n, l; NTSTATUS st; ULONG i;
    PHYSICAL_ADDRESS lo, hi, bd, pa;
    UNREFERENCED_PARAMETER(Reg);
    ExInitializeFastMutex(&g_Lock);
    Diag(L"Paso", 1);
    for (i = 0; i < NPAGES; i++) { pa.QuadPart = (LONGLONG)g_Pages[i]; g_Map[i] = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE); }
    { ULONG m = 0; for (i = 0; i < NPAGES; i++) if (g_Map[i]) m |= 1u << i; Diag(L"Mapas", m); }
    pa.QuadPart = ADI_PHYS; g_Adi = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x30000, PAGE_READWRITE | PAGE_NOCACHE);
    g_Hwl = MapLockSafe();
    Diag(L"Paso", 2);
    lo.QuadPart = 0; hi.QuadPart = 0xFFFFFFFFLL; bd.QuadPart = 0;
    g_DmaBuf = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(W53_MAX, lo, hi, bd, MmNonCached);
    g_Desc   = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(0x1000, lo, hi, bd, MmNonCached);
    if (g_DmaBuf) g_DmaPa = MmGetPhysicalAddress(g_DmaBuf);
    if (g_Desc) { g_DescPa = MmGetPhysicalAddress(g_Desc); RtlZeroMemory(g_Desc, 0x1000); }
    Diag(L"Dma", (g_DmaBuf ? 1 : 0) | (g_Desc ? 2 : 0));
    RtlInitUnicodeString(&n, DEV_NAME);
    st = IoCreateDevice(Drv, 0, &n, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, TRUE, &g_Dev);
    Diag(L"CrearDev", (ULONG)st);
    if (!NT_SUCCESS(st)) { Unload(Drv); return st; }
    RtlInitUnicodeString(&l, LNK_NAME);
    st = IoCreateSymbolicLink(&l, &n);
    Diag(L"Enlace", (ULONG)st);
    if (!NT_SUCCESS(st)) { Unload(Drv); return st; }
    Drv->MajorFunction[IRP_MJ_CREATE] = DispCreateClose;
    Drv->MajorFunction[IRP_MJ_CLOSE] = DispCreateClose;
    Drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispIoctl;
    Drv->DriverUnload = Unload;
    Diag(L"Paso", 9);
    return STATUS_SUCCESS;
}
