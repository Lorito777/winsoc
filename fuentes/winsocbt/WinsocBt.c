/*
  WINSOC - WinsocBt.sys: Bluetooth de Windows para la Galaxy Tab A8 (chip Unisoc Marlin3, el mismo del WiFi).
  Driver de bus (KMDF) con un hijo "MS_BTHX_BTHMINI": encima Windows pone su BthMini + la pila Bluetooth normal.
  El chip lo maneja wifid.exe (dueno del SDIO): HCI por los canales 3 (TX) y 17 (RX).
   - BthMini -> IOCTL_BTHX_* (en el hijo)
   - wifid   -> \\.\WinsocBt: IOCTL_WBT_TX (saca lo que Windows quiere mandar), IOCTL_WBT_RX (entrega lo que llego del chip)
*/
#include <ntddk.h>
#include <wdf.h>
#include <initguid.h>
#include <bthxddi.h>

#define IOCTL_WBT_TX CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB01, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_WBT_RX CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB02, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_WBT_STAT CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB03, METHOD_BUFFERED, FILE_ANY_ACCESS)
static volatile LONG gNlog; static ULONG gLog[32][3];   // diagnostico: ultimos IOCTL de BthMini {codigo, estado, largo}
static VOID LogIo(ULONG code, NTSTATUS st, ULONG len) { LONG i = InterlockedIncrement(&gNlog) - 1; if (i < 32) { gLog[i][0] = code; gLog[i][1] = (ULONG)st; gLog[i][2] = len; } }
#define PKT_MAX 1100
#define NTX 64
#define NRX 64
typedef struct { ULONG Len; UCHAR B[PKT_MAX]; } PKT;   // B[0] = tipo H4

static WDFSPINLOCK gLock;
static PKT gTx[NTX]; static ULONG gTxR, gTxW;          // Windows -> chip
static PKT gRx[NRX]; static ULONG gRxR, gRxW;          // chip -> Windows (todo pasa por aqui, en orden)
static BOOLEAN gRxOcupado, gRxOtra;                    // solo un hilo reparte a la vez; los demas dejan dicho que falta otra vuelta
static WDFQUEUE gEvtQ, gAclQ;                          // lecturas de BthMini esperando (eventos / ACL)
static WDFDEVICE gPdo, gFdo; static WDFFILEOBJECT gOwner;

// entrega un paquete del chip a una lectura de BthMini; FALSE si no habia lectura esperando
static BOOLEAN Deliver(const UCHAR *p, ULONG len)
{
    WDFREQUEST r; NTSTATUS st; PBTHX_HCI_READ_WRITE_CONTEXT c; size_t cap; ULONG n = len - 1;
    WDFQUEUE q = (p[0] == HciPacketEvent) ? gEvtQ : (p[0] == HciPacketAclData) ? gAclQ : NULL;
    if (!gPdo) return TRUE;                              // no hay Bluetooth en Windows ahora: se bota
    if (!q) return TRUE;                                 // tipo raro: se bota
    if (!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(q, &r))) return FALSE;
    st = WdfRequestRetrieveOutputBuffer(r, FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data), (PVOID *)&c, &cap);
    if (NT_SUCCESS(st) && cap >= FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data) + n) {
        c->DataLen = n; c->Type = p[0]; RtlCopyMemory(c->Data, p + 1, n);
        WdfRequestCompleteWithInformation(r, STATUS_SUCCESS, FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data) + n);
    } else WdfRequestComplete(r, STATUS_BUFFER_TOO_SMALL);
    return TRUE;
}
// v1.0.0.5: antes dos hilos (lo que llega del chip y una lectura nueva de BthMini) podian repartir el mismo paquete y saltarse otro,
// o dejar un paquete esperando con la lectura ya puesta. Se completa SIN el candado: BthMini pide otra lectura en el mismo hilo.
static VOID FlushRx(void)
{
    BOOLEAN ok;
    WdfSpinLockAcquire(gLock);
    if (gRxOcupado) { gRxOtra = TRUE; WdfSpinLockRelease(gLock); return; }
    gRxOcupado = TRUE;
    do {
        gRxOtra = FALSE;
        while (gRxR != gRxW) {
            PKT *k = &gRx[gRxR % NRX];                   // nadie mas la mueve ni la pisa mientras gRxOcupado
            WdfSpinLockRelease(gLock);
            ok = Deliver(k->B, k->Len);
            WdfSpinLockAcquire(gLock);
            if (!ok) break;                              // la cabeza espera su lectura (mantiene el orden)
            if (gRxR != gRxW) gRxR++;                    // (por si se vacio la cola mientras tanto)
        }
    } while (gRxOtra);
    gRxOcupado = FALSE;
    WdfSpinLockRelease(gLock);
}

// ------------------------------------------------ hijo (BthMini)
static VOID PdoIoctl(WDFQUEUE Q, WDFREQUEST R, size_t OutLen, size_t InLen, ULONG Code)
{
    NTSTATUS st = STATUS_SUCCESS; ULONG_PTR info = 0; PVOID in = NULL, out = NULL; size_t l;
    UNREFERENCED_PARAMETER(Q); UNREFERENCED_PARAMETER(OutLen); UNREFERENCED_PARAMETER(InLen);
    switch (Code) {
    case IOCTL_BTHX_GET_VERSION:
        st = WdfRequestRetrieveOutputBuffer(R, sizeof(BTHX_VERSION), &out, &l);
        if (NT_SUCCESS(st)) { ((PBTHX_VERSION)out)->Version = BTHX_DDI_VERSION_1; info = sizeof(BTHX_VERSION); }
        break;
    case IOCTL_BTHX_SET_VERSION:
        break;
    case IOCTL_BTHX_QUERY_CAPABILITIES:
        st = WdfRequestRetrieveOutputBuffer(R, sizeof(BTHX_CAPABILITIES), &out, &l);
        if (NT_SUCCESS(st)) { PBTHX_CAPABILITIES c = (PBTHX_CAPABILITIES)out; RtlZeroMemory(c, sizeof(*c));
            c->MaxAclTransferInSize = 1024; c->ScoSupport = ScoSupportHCIBypass; c->MaxScoChannels = 1;   // Windows exige esto o no carga la pila
            c->IsDeviceIdleCapable = FALSE; c->IsDeviceWakeCapable = FALSE; info = sizeof(BTHX_CAPABILITIES); }
        break;
    case IOCTL_BTHX_WRITE_HCI: {
        PBTHX_HCI_READ_WRITE_CONTEXT c; ULONG n;
        st = WdfRequestRetrieveInputBuffer(R, FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data), (PVOID *)&c, &l);
        if (!NT_SUCCESS(st)) break;
        n = c->DataLen;
        if (n > PKT_MAX - 1 || l < FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data) + n) { st = STATUS_INVALID_PARAMETER; break; }
        WdfSpinLockAcquire(gLock);
        if (gTxW - gTxR >= NTX) st = STATUS_DEVICE_BUSY;
        else { PKT *k = &gTx[gTxW % NTX]; k->B[0] = c->Type; RtlCopyMemory(k->B + 1, c->Data, n); k->Len = n + 1; gTxW++; }
        WdfSpinLockRelease(gLock);
        if (NT_SUCCESS(st) && NT_SUCCESS(WdfRequestRetrieveOutputBuffer(R, sizeof(ULONG), &out, &l))) { *(ULONG *)out = n; info = sizeof(ULONG); }
        break; }
    case IOCTL_BTHX_READ_HCI: {
        UCHAR t;
        st = WdfRequestRetrieveInputBuffer(R, sizeof(UCHAR), &in, &l);
        if (!NT_SUCCESS(st)) break;
        t = *(UCHAR *)in;
        st = WdfRequestForwardToIoQueue(R, t == HciPacketAclData ? gAclQ : gEvtQ);
        if (NT_SUCCESS(st)) { LogIo(Code, 0x103, (ULONG)l); FlushRx(); return; }
        break; }
    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
    }
    LogIo(Code, st, (ULONG)info);
    WdfRequestCompleteWithInformation(R, st, info);
}

static NTSTATUS CreatePdo(WDFDEVICE Fdo);
// ------------------------------------------------ control (wifid)
static VOID FdoIoctl(WDFQUEUE Q, WDFREQUEST R, size_t OutLen, size_t InLen, ULONG Code)
{
    NTSTATUS st = STATUS_SUCCESS; ULONG_PTR info = 0; PVOID b; size_t l;
    UNREFERENCED_PARAMETER(Q); UNREFERENCED_PARAMETER(OutLen);
    if ((Code == IOCTL_WBT_TX || Code == IOCTL_WBT_RX) && !gPdo) {   // wifid ya esta vivo: recien ahi aparece el Bluetooth en Windows
        WdfSpinLockAcquire(gLock); gTxR = gTxW = 0; gRxR = gRxW; WdfSpinLockRelease(gLock);      // (gRxR alcanza a gRxW: nunca retrocede)
        gOwner = WdfRequestGetFileObject(R);
        CreatePdo(gFdo);
    }
    if (Code == IOCTL_WBT_TX) {
        st = WdfRequestRetrieveOutputBuffer(R, PKT_MAX, &b, &l);
        if (NT_SUCCESS(st)) {
            WdfSpinLockAcquire(gLock);
            if (gTxR != gTxW) { PKT *k = &gTx[gTxR % NTX]; RtlCopyMemory(b, k->B, k->Len); info = k->Len; gTxR++; }
            WdfSpinLockRelease(gLock);
        }
    } else if (Code == IOCTL_WBT_RX) {
        st = WdfRequestRetrieveInputBuffer(R, 2, &b, &l);
        if (NT_SUCCESS(st) && l <= PKT_MAX) {
            WdfSpinLockAcquire(gLock);
            if (gPdo && gRxW - gRxR < NRX) { PKT *k = &gRx[gRxW % NRX]; RtlCopyMemory(k->B, b, l); k->Len = (ULONG)l; gRxW++; }
            WdfSpinLockRelease(gLock);
            FlushRx();
        } else if (NT_SUCCESS(st)) st = STATUS_INVALID_PARAMETER;
    } else if (Code == IOCTL_WBT_STAT) {
        st = WdfRequestRetrieveOutputBuffer(R, sizeof(gLog) + 4, &b, &l);
        if (NT_SUCCESS(st)) { *(ULONG *)b = (ULONG)gNlog; RtlCopyMemory((UCHAR *)b + 4, gLog, sizeof(gLog)); info = sizeof(gLog) + 4; }
    } else st = STATUS_INVALID_DEVICE_REQUEST;
    UNREFERENCED_PARAMETER(InLen);
    WdfRequestCompleteWithInformation(R, st, info);
}

static VOID PdoDefault(WDFQUEUE Q, WDFREQUEST R)
{
    WDF_REQUEST_PARAMETERS p; UNREFERENCED_PARAMETER(Q);
    WDF_REQUEST_PARAMETERS_INIT(&p); WdfRequestGetParameters(R, &p);
    LogIo(0xD0000 | p.Type, STATUS_INVALID_DEVICE_REQUEST, 0);
    WdfRequestComplete(R, STATUS_INVALID_DEVICE_REQUEST);
}
static NTSTATUS CreatePdo(WDFDEVICE Fdo)
{
    NTSTATUS st; PWDFDEVICE_INIT pi; WDF_IO_QUEUE_CONFIG qc; WDFDEVICE pdo; WDF_DEVICE_PNP_CAPABILITIES cap;
    DECLARE_CONST_UNICODE_STRING(devId, L"WINSOC\\BTHX");
    DECLARE_CONST_UNICODE_STRING(compId, L"MS_BTHX_BTHMINI");
    DECLARE_CONST_UNICODE_STRING(instId, L"0");
    DECLARE_CONST_UNICODE_STRING(text, L"Unisoc Marlin3 Bluetooth (Samsung Galaxy Tab A8 SM-X200)");
    pi = WdfPdoInitAllocate(Fdo); if (!pi) return STATUS_INSUFFICIENT_RESOURCES;
    st = WdfPdoInitAssignDeviceID(pi, &devId);
    if (NT_SUCCESS(st)) st = WdfPdoInitAddHardwareID(pi, &devId);
    if (NT_SUCCESS(st)) st = WdfPdoInitAddCompatibleID(pi, &compId);
    if (NT_SUCCESS(st)) st = WdfPdoInitAssignInstanceID(pi, &instId);
    if (NT_SUCCESS(st)) st = WdfPdoInitAddDeviceText(pi, &text, &text, 0x409);
    if (!NT_SUCCESS(st)) { WdfDeviceInitFree(pi); return st; }
    WdfPdoInitSetDefaultLocale(pi, 0x409);
    WdfDeviceInitSetDeviceType(pi, FILE_DEVICE_BLUETOOTH);
    st = WdfDeviceCreate(&pi, WDF_NO_OBJECT_ATTRIBUTES, &pdo);
    if (!NT_SUCCESS(st)) { WdfDeviceInitFree(pi); return st; }
    WDF_DEVICE_PNP_CAPABILITIES_INIT(&cap); cap.SurpriseRemovalOK = WdfTrue; cap.UniqueID = WdfTrue; cap.Address = 0; cap.UINumber = 0;
    WdfDeviceSetPnpCapabilities(pdo, &cap);
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchParallel);
    qc.EvtIoDeviceControl = PdoIoctl; qc.EvtIoInternalDeviceControl = PdoIoctl; qc.EvtIoDefault = PdoDefault;
    qc.PowerManaged = WdfFalse;            // BthMini habla antes de D0: no retener nada
    st = WdfIoQueueCreate(pdo, &qc, WDF_NO_OBJECT_ATTRIBUTES, NULL); if (!NT_SUCCESS(st)) { WdfObjectDelete(pdo); return st; }
    WDF_IO_QUEUE_CONFIG_INIT(&qc, WdfIoQueueDispatchManual); qc.PowerManaged = WdfFalse;
    st = WdfIoQueueCreate(pdo, &qc, WDF_NO_OBJECT_ATTRIBUTES, &gEvtQ); if (!NT_SUCCESS(st)) { WdfObjectDelete(pdo); return st; }
    st = WdfIoQueueCreate(pdo, &qc, WDF_NO_OBJECT_ATTRIBUTES, &gAclQ); if (!NT_SUCCESS(st)) { WdfObjectDelete(pdo); return st; }
    WdfFdoLockStaticChildListForIteration(Fdo);
    st = WdfFdoAddStaticChild(Fdo, pdo);
    WdfFdoUnlockStaticChildListFromIteration(Fdo);
    if (NT_SUCCESS(st)) gPdo = pdo;
    return st;
}

// wifid se cerro (o Windows se esta apagando): el Bluetooth desaparece de Windows; lo pendiente se cancela solo
static VOID FileCleanup(WDFFILEOBJECT F)
{
    WDFDEVICE pdo = gPdo;
    if (F != gOwner || !pdo) return;
    gOwner = NULL;
    WdfSpinLockAcquire(gLock); gPdo = NULL; WdfSpinLockRelease(gLock);
    WdfPdoMarkMissing(pdo);
}

static NTSTATUS DeviceAdd(WDFDRIVER Drv, PWDFDEVICE_INIT Init)
{
    NTSTATUS st; WDFDEVICE fdo; WDF_IO_QUEUE_CONFIG qc;
    DECLARE_CONST_UNICODE_STRING(name, L"\\Device\\WinsocBt");
    DECLARE_CONST_UNICODE_STRING(link, L"\\DosDevices\\WinsocBt");
    DECLARE_CONST_UNICODE_STRING(sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    WDF_FILEOBJECT_CONFIG fc; WDF_OBJECT_ATTRIBUTES da;
    UNREFERENCED_PARAMETER(Drv);
    WDF_FILEOBJECT_CONFIG_INIT(&fc, WDF_NO_EVENT_CALLBACK, WDF_NO_EVENT_CALLBACK, FileCleanup);
    WdfDeviceInitSetFileObjectConfig(Init, &fc, WDF_NO_OBJECT_ATTRIBUTES);
    st = WdfDeviceInitAssignName(Init, &name); if (!NT_SUCCESS(st)) return st;
    st = WdfDeviceInitAssignSDDLString(Init, &sddl); if (!NT_SUCCESS(st)) return st;
    WDF_OBJECT_ATTRIBUTES_INIT(&da); da.ExecutionLevel = WdfExecutionLevelPassive;
    st = WdfDeviceCreate(&Init, &da, &fdo); if (!NT_SUCCESS(st)) return st;
    gFdo = fdo;
    st = WdfDeviceCreateSymbolicLink(fdo, &link); if (!NT_SUCCESS(st)) return st;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchSequential);
    qc.EvtIoDeviceControl = FdoIoctl;
    st = WdfSpinLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &gLock); if (!NT_SUCCESS(st)) return st;
    return WdfIoQueueCreate(fdo, &qc, WDF_NO_OBJECT_ATTRIBUTES, NULL);   // el hijo Bluetooth se crea cuando wifid se conecta
}

NTSTATUS DriverEntry(PDRIVER_OBJECT D, PUNICODE_STRING R)
{
    WDF_DRIVER_CONFIG c;
    WDF_DRIVER_CONFIG_INIT(&c, DeviceAdd);
    return WdfDriverCreate(D, R, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE);
}
