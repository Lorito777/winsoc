/*
  WINSOC - WinsocHidMini.h
  Nucleo de "minidriver HID" compartido por WinsocKeys y WinsocTouch.

  Antes usabamos VHF (Virtual HID Framework), pero WinPE no trae MsHidKmdf.inf
  y el hijo HID de VHF se queda sin instalar (CM_PROB_NOT_CONFIGURED).
  Ahora cada driver es un filtro inferior de mshidkmdf.sys (igual que el
  ejemplo vhidmini2 de Microsoft): hidclass -> mshidkmdf -> NOSOTROS -> ACPI.
  Asi no hay ningun dispositivo hijo extra que instalar.
*/
#pragma once
#include <hidport.h>

#define HM_FIFO     32
#define HM_MAXREP   64

typedef BOOLEAN (*HM_GET_FEATURE)(UCHAR Id, PUCHAR Buf, ULONG Len, ULONG *Out);

typedef VOID (*HM_SET_FEATURE)(UCHAR Id, const UCHAR *Buf, ULONG Len);

typedef struct _HIDMINI {
    HM_SET_FEATURE  SetFeature;                // v3 (sensor): Windows cambia una propiedad
    HM_GET_FEATURE  GetInput;                  // v3 (sensor): Windows pide la ultima lectura
    const UCHAR    *Desc;
    USHORT          DescLen, Vid, Pid;
    HM_GET_FEATURE  GetFeature;
    WDFQUEUE        ReadQ;
    WDFSPINLOCK     Lock;
    UCHAR           Fifo[HM_FIFO][HM_MAXREP];
    UCHAR           FifoLen[HM_FIFO];
    ULONG           Head, Tail;
    volatile LONG   Reads, Ioctls, Features;   // diagnostico
    PCWSTR          DiagKey;                   // v2: p.ej. L"WinsocTouch\\Diag" (NULL = sin registro)
} HIDMINI, *PHIDMINI;

// v2: deja una pista en HKLM\SYSTEM\CurrentControlSet\Services\<DiagKey>
static VOID HmDiag(PHIDMINI h, PCWSTR Name, ULONG V)
{
    if (!h->DiagKey) return;   // solo se llama en PASSIVE (DeviceAdd y GET_FEATURE de hidclass)
    RtlCreateRegistryKey(RTL_REGISTRY_SERVICES, (PWSTR)h->DiagKey);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, h->DiagKey, Name, REG_DWORD, &V, sizeof(V));
}

static PHIDMINI HmGet(WDFDEVICE dev);   // lo define cada driver (contexto)

static NTSTATUS HmCopyOut(WDFREQUEST r, const VOID *src, ULONG len)
{
    WDFMEMORY m;
    size_t sz;
    NTSTATUS st = WdfRequestRetrieveOutputMemory(r, &m);
    if (!NT_SUCCESS(st)) return st;
    WdfMemoryGetBuffer(m, &sz);
    if (sz < len) return STATUS_INVALID_BUFFER_SIZE;
    st = WdfMemoryCopyFromBuffer(m, 0, (PVOID)src, len);
    if (NT_SUCCESS(st)) WdfRequestSetInformation(r, len);
    return st;
}

// Empareja reportes guardados con lecturas pendientes de hidclass.
// OJO: completar una lectura hace que hidclass mande otra AL INSTANTE (en este
// mismo hilo), asi que se completa SIN tener el candado (si no: deadlock).
static VOID HmPump(PHIDMINI h)
{
    WDFREQUEST r;
    UCHAR buf[HM_MAXREP];
    ULONG len;
    for (;;) {
        WdfSpinLockAcquire(h->Lock);
        if (h->Head == h->Tail || !NT_SUCCESS(WdfIoQueueRetrieveNextRequest(h->ReadQ, &r))) {
            WdfSpinLockRelease(h->Lock);
            return;
        }
        len = h->FifoLen[h->Tail % HM_FIFO];
        RtlCopyMemory(buf, h->Fifo[h->Tail % HM_FIFO], len);
        h->Tail++;
        WdfSpinLockRelease(h->Lock);
        WdfRequestComplete(r, HmCopyOut(r, buf, len));
    }
}

// Entregar un reporte de entrada a Windows (se puede llamar desde un timer).
static VOID HmSubmit(PHIDMINI h, const VOID *rep, ULONG len)
{
    ULONG i;
    if (len > HM_MAXREP) return;
    WdfSpinLockAcquire(h->Lock);
    if (h->Head - h->Tail >= HM_FIFO) h->Tail++;     // llena: se pierde el mas viejo
    i = h->Head % HM_FIFO;
    RtlCopyMemory(h->Fifo[i], rep, len);
    h->FifoLen[i] = (UCHAR)len;
    h->Head++;
    WdfSpinLockRelease(h->Lock);
    HmPump(h);
}

static VOID HmIoctl(WDFQUEUE q, WDFREQUEST r, size_t outLen, size_t inLen, ULONG code)
{
    PHIDMINI h = HmGet(WdfIoQueueGetDevice(q));
    NTSTATUS st = STATUS_NOT_SUPPORTED;
    UNREFERENCED_PARAMETER(outLen);
    UNREFERENCED_PARAMETER(inLen);
    InterlockedIncrement(&h->Ioctls);

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR: {
        HID_DESCRIPTOR d;
        RtlZeroMemory(&d, sizeof(d));
        d.bLength = sizeof(d);
        d.bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
        d.bcdHID = 0x0101;
        d.bNumDescriptors = 1;
        d.DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
        d.DescriptorList[0].wReportLength = h->DescLen;
        st = HmCopyOut(r, &d, sizeof(d));
        break;
    }
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        st = HmCopyOut(r, h->Desc, h->DescLen);
        break;
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES: {
        HID_DEVICE_ATTRIBUTES a;
        RtlZeroMemory(&a, sizeof(a));
        a.Size = sizeof(a);
        a.VendorID = h->Vid;
        a.ProductID = h->Pid;
        a.VersionNumber = 0x0100;
        st = HmCopyOut(r, &a, sizeof(a));
        break;
    }
    case IOCTL_HID_READ_REPORT:
        InterlockedIncrement(&h->Reads);
        st = WdfRequestForwardToIoQueue(r, h->ReadQ);
        if (NT_SUCCESS(st)) { HmPump(h); return; }   // queda pendiente hasta que haya reporte                 // queda pendiente hasta que haya reporte
        break;
    case IOCTL_HID_GET_FEATURE: {
        // v2: en KMDF (debajo de mshidkmdf) el pedido llega como en un minidriver
        // normal: Irp->UserBuffer = HID_XFER_PACKET {reportBuffer, reportBufferLen, reportId}.
        // (La forma "entrada = id, salida = buffer" es solo de UMDF; por eso antes
        //  Windows nunca recibia el "maximo de dedos" y no aceptaba la pantalla tactil.)
        PHID_XFER_PACKET pk = (PHID_XFER_PACKET)WdfRequestWdmGetIrp(r)->UserBuffer;
        ULONG n = 0, cnt = (ULONG)InterlockedIncrement(&h->Features);
        st = STATUS_INVALID_PARAMETER;
        if (h->GetFeature && pk && pk->reportBuffer && pk->reportBufferLen >= 1) {
            if (h->GetFeature(pk->reportId, pk->reportBuffer, pk->reportBufferLen, &n)) {
                WdfRequestSetInformation(r, n);
                st = STATUS_SUCCESS;
            }
            HmDiag(h, L"GF_Id", pk->reportId);
            HmDiag(h, L"GF_Len", pk->reportBufferLen);
        } else {
            HmDiag(h, L"GF_SinPaquete", 1);
        }
        HmDiag(h, L"GF_n", cnt);
        HmDiag(h, L"GF_Status", (ULONG)st);
        break;
    }
    case IOCTL_HID_GET_INPUT_REPORT: {
        PHID_XFER_PACKET pk = (PHID_XFER_PACKET)WdfRequestWdmGetIrp(r)->UserBuffer;
        ULONG n = 0;
        if (!h->GetInput) break;
        st = STATUS_INVALID_PARAMETER;
        if (pk && pk->reportBuffer && h->GetInput(pk->reportId, pk->reportBuffer, pk->reportBufferLen, &n)) { WdfRequestSetInformation(r, n); st = STATUS_SUCCESS; }
        break;
    }
    case IOCTL_HID_SET_FEATURE: {
        PHID_XFER_PACKET pk = (PHID_XFER_PACKET)WdfRequestWdmGetIrp(r)->UserBuffer;
        if (h->SetFeature && pk && pk->reportBuffer) { h->SetFeature(pk->reportId, pk->reportBuffer, pk->reportBufferLen); WdfRequestSetInformation(r, pk->reportBufferLen); }
        st = STATUS_SUCCESS;
        break;
    }
    case IOCTL_HID_GET_STRING: {
        PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(WdfRequestWdmGetIrp(r));
        ULONG q = (ULONG)(ULONG_PTR)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFF;
        if (q == HID_STRING_ID_IMANUFACTURER) st = HmCopyOut(r, L"WINSOC", sizeof(L"WINSOC"));
        else if (q == HID_STRING_ID_IPRODUCT) st = HmCopyOut(r, L"Acelerometro BMI320", sizeof(L"Acelerometro BMI320"));
        else if (q == HID_STRING_ID_ISERIALNUMBER) st = HmCopyOut(r, L"1", sizeof(L"1"));
        break;
    }
    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
    case IOCTL_HID_WRITE_REPORT:
    case IOCTL_HID_SET_OUTPUT_REPORT:
        st = STATUS_SUCCESS;                        // nada que hacer
        break;
    default:
        break;   // GET_STRING, idle, etc.: no soportado (hidclass lo tolera)
    }
    WdfRequestComplete(r, st);
}

// Llamar en DeviceAdd ANTES de WdfDeviceCreate
static VOID HmPreCreate(PWDFDEVICE_INIT Init)
{
    WdfFdoInitSetFilter(Init);
}

// Llamar en DeviceAdd DESPUES de WdfDeviceCreate
static NTSTATUS HmInit(WDFDEVICE dev, PHIDMINI h, const UCHAR *desc, USHORT len,
                       USHORT vid, USHORT pid, HM_GET_FEATURE gf)
{
    WDF_IO_QUEUE_CONFIG qc;
    WDF_OBJECT_ATTRIBUTES a;
    NTSTATUS st;

    h->Desc = desc; h->DescLen = len; h->Vid = vid; h->Pid = pid; h->GetFeature = gf;

    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = dev;
    st = WdfSpinLockCreate(&a, &h->Lock);
    if (!NT_SUCCESS(st)) return st;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchParallel);
    qc.EvtIoInternalDeviceControl = HmIoctl;
    st = WdfIoQueueCreate(dev, &qc, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(st)) return st;

    WDF_IO_QUEUE_CONFIG_INIT(&qc, WdfIoQueueDispatchManual);
    return WdfIoQueueCreate(dev, &qc, WDF_NO_OBJECT_ATTRIBUTES, &h->ReadQ);
}
