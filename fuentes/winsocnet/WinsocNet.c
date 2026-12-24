/*
  WINSOC - WinsocNet.sys: adaptador de red virtual "WINSOC WiFi" (NDIS 6.30, Ethernet).

  Windows lo ve como un cable de red normal. No toca hardware: las tramas que Windows quiere
  mandar se guardan en una cola, y wifid.exe (el servicio del WiFi) las saca con IOCTL_NET_READ
  y las manda por el chip. Lo que llega del chip, wifid.exe lo entrega con IOCTL_NET_WRITE y aqui
  se le indica a Windows como recibido. IOCTL_NET_LINK dice "cable conectado / desconectado".
  Dispositivo de control: \\.\WinsocNet (solo administradores / SYSTEM).
*/
#include <ndis.h>

#define NET_MTU        1500
#define NET_FRAME_MAX  1514
#define TXQ_N          512                  // tramas en cola hacia el chip
#define RX_POOL_N      256

#define IOCTL_NET_READ  CTL_CODE(FILE_DEVICE_NETWORK, 0xA00, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NET_WRITE CTL_CODE(FILE_DEVICE_NETWORK, 0xA01, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NET_LINK  CTL_CODE(FILE_DEVICE_NETWORK, 0xA02, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NET_INFO  CTL_CODE(FILE_DEVICE_NETWORK, 0xA03, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct { USHORT Len; UCHAR Data[NET_FRAME_MAX]; } FRAME;
typedef struct {
    NDIS_HANDLE  Handle;
    NDIS_HANDLE  NblPool;
    NDIS_SPIN_LOCK Lock;
    FRAME       *TxQ; ULONG TxHead, TxTail, TxCount;
    KEVENT       TxEvent;
    BOOLEAN      Paused, Connected;
    ULONG        PacketFilter;
    ULONG64      TxOk, RxOk, TxDrop, RxDrop, TxBytes, RxBytes;
    UCHAR        Mac[6];
    LONG         RxOut;
} ADAPTER;

static NDIS_HANDLE g_Drv, g_Dev;
static PDEVICE_OBJECT g_DevObj;
static ADAPTER *g_Ad;
static const UCHAR kMac[6] = { 0x02, 0x00, 0x57, 0x53, 0x4F, 0x43 };

static NDIS_OID kOids[] = {
    OID_GEN_SUPPORTED_LIST, OID_GEN_HARDWARE_STATUS, OID_GEN_MEDIA_SUPPORTED, OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_LOOKAHEAD, OID_GEN_MAXIMUM_FRAME_SIZE, OID_GEN_LINK_SPEED, OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_RECEIVE_BUFFER_SPACE, OID_GEN_TRANSMIT_BLOCK_SIZE, OID_GEN_RECEIVE_BLOCK_SIZE, OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION, OID_GEN_CURRENT_PACKET_FILTER, OID_GEN_CURRENT_LOOKAHEAD, OID_GEN_DRIVER_VERSION,
    OID_GEN_MAXIMUM_TOTAL_SIZE, OID_GEN_MAC_OPTIONS, OID_GEN_MEDIA_CONNECT_STATUS, OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_VENDOR_DRIVER_VERSION, OID_GEN_XMIT_OK, OID_GEN_RCV_OK, OID_GEN_XMIT_ERROR, OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER, OID_GEN_STATISTICS, OID_802_3_PERMANENT_ADDRESS, OID_802_3_CURRENT_ADDRESS,
    OID_802_3_MULTICAST_LIST, OID_802_3_MAXIMUM_LIST_SIZE, OID_802_3_RCV_ERROR_ALIGNMENT,
    OID_802_3_XMIT_ONE_COLLISION, OID_802_3_XMIT_MORE_COLLISIONS, OID_GEN_INTERRUPT_MODERATION,
};

static VOID IndicateLink(ADAPTER *a)
{
    NDIS_STATUS_INDICATION si; NDIS_LINK_STATE ls;
    NdisZeroMemory(&ls, sizeof(ls));
    ls.Header.Type = NDIS_OBJECT_TYPE_DEFAULT; ls.Header.Revision = NDIS_LINK_STATE_REVISION_1; ls.Header.Size = NDIS_SIZEOF_LINK_STATE_REVISION_1;
    ls.MediaConnectState = a->Connected ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    ls.MediaDuplexState = MediaDuplexStateFull;
    ls.XmitLinkSpeed = ls.RcvLinkSpeed = a->Connected ? 54000000ULL : NDIS_LINK_SPEED_UNKNOWN;
    ls.PauseFunctions = NdisPauseFunctionsUnsupported;
    NdisZeroMemory(&si, sizeof(si));
    si.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION; si.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1; si.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    si.SourceHandle = a->Handle; si.StatusCode = NDIS_STATUS_LINK_STATE;
    si.StatusBuffer = &ls; si.StatusBufferSize = sizeof(ls);
    NdisMIndicateStatusEx(a->Handle, &si);
}

// ---------------------------------------------------------------- envio (Windows -> cola)
static VOID SendNbls(NDIS_HANDLE Ctx, PNET_BUFFER_LIST Nbls, NDIS_PORT_NUMBER Port, ULONG Flags)
{
    ADAPTER *a = (ADAPTER *)Ctx; PNET_BUFFER_LIST l; BOOLEAN any = FALSE;
    UNREFERENCED_PARAMETER(Port);
    for (l = Nbls; l; l = NET_BUFFER_LIST_NEXT_NBL(l)) {
        PNET_BUFFER nb;
        for (nb = NET_BUFFER_LIST_FIRST_NB(l); nb; nb = NET_BUFFER_NEXT_NB(nb)) {
            ULONG len = NET_BUFFER_DATA_LENGTH(nb);
            if (!a->Connected || a->Paused || len < 14 || len > NET_FRAME_MAX) { a->TxDrop++; continue; }
            NdisAcquireSpinLock(&a->Lock);
            if (a->TxCount < TXQ_N) {
                FRAME *f = &a->TxQ[a->TxTail];
                PVOID p = NdisGetDataBuffer(nb, len, f->Data, 1, 0);
                if (p) {
                    if (p != f->Data) NdisMoveMemory(f->Data, p, len);
                    f->Len = (USHORT)len; a->TxTail = (a->TxTail + 1) % TXQ_N; a->TxCount++; a->TxOk++; a->TxBytes += len; any = TRUE;
                } else a->TxDrop++;
            } else a->TxDrop++;
            NdisReleaseSpinLock(&a->Lock);
        }
        NET_BUFFER_LIST_STATUS(l) = NDIS_STATUS_SUCCESS;
    }
    if (any) KeSetEvent(&a->TxEvent, IO_NETWORK_INCREMENT, FALSE);
    NdisMSendNetBufferListsComplete(a->Handle, Nbls, NDIS_TEST_SEND_AT_DISPATCH_LEVEL(Flags) ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}
static VOID CancelSend(NDIS_HANDLE Ctx, PVOID Id) { UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(Id); }

// ---------------------------------------------------------------- recepcion (cola de wifid -> Windows)
static VOID ReturnNbls(NDIS_HANDLE Ctx, PNET_BUFFER_LIST Nbls, ULONG Flags)
{
    ADAPTER *a = (ADAPTER *)Ctx; PNET_BUFFER_LIST l, n;
    UNREFERENCED_PARAMETER(Flags);
    for (l = Nbls; l; l = n) {
        PMDL m = NET_BUFFER_FIRST_MDL(NET_BUFFER_LIST_FIRST_NB(l));
        PVOID buf = MmGetMdlVirtualAddress(m);
        n = NET_BUFFER_LIST_NEXT_NBL(l);
        NET_BUFFER_LIST_NEXT_NBL(l) = NULL;
        NdisFreeNetBufferList(l);
        NdisFreeMdl(m);
        ExFreePoolWithTag(buf, 'NsoW');
        InterlockedDecrement(&a->RxOut);
    }
}
static VOID IndicateRx(ADAPTER *a, const UCHAR *data, ULONG len)
{
    PUCHAR buf; PMDL m; PNET_BUFFER_LIST l;
    if (a->Paused || !a->Connected || len < 14 || len > NET_FRAME_MAX || a->RxOut > RX_POOL_N) { a->RxDrop++; return; }
    buf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, len, 'NsoW');
    if (!buf) { a->RxDrop++; return; }
    NdisMoveMemory(buf, data, len);
    m = NdisAllocateMdl(a->Handle, buf, len);
    if (!m) { ExFreePoolWithTag(buf, 'NsoW'); a->RxDrop++; return; }
    l = NdisAllocateNetBufferAndNetBufferList(a->NblPool, 0, 0, m, 0, len);
    if (!l) { NdisFreeMdl(m); ExFreePoolWithTag(buf, 'NsoW'); a->RxDrop++; return; }
    l->SourceHandle = a->Handle;
    InterlockedIncrement(&a->RxOut);
    a->RxOk++; a->RxBytes += len;
    NdisMIndicateReceiveNetBufferLists(a->Handle, l, NDIS_DEFAULT_PORT_NUMBER, 1, 0);
}

// ---------------------------------------------------------------- OIDs
static NDIS_STATUS QueryOid(ADAPTER *a, PNDIS_OID_REQUEST r)
{
    NDIS_OID oid = r->DATA.QUERY_INFORMATION.Oid;
    PVOID out = r->DATA.QUERY_INFORMATION.InformationBuffer;
    ULONG outLen = r->DATA.QUERY_INFORMATION.InformationBufferLength;
    ULONG ul = 0; ULONG64 u64 = 0; PVOID src = &ul; ULONG n = sizeof(ULONG);
    NDIS_STATISTICS_INFO st; static const char desc[] = "WINSOC WiFi (Marlin3 UMW2652)";
    switch (oid) {
    case OID_GEN_SUPPORTED_LIST: src = kOids; n = sizeof(kOids); break;
    case OID_GEN_HARDWARE_STATUS: ul = NdisHardwareStatusReady; break;
    case OID_GEN_MEDIA_SUPPORTED: case OID_GEN_MEDIA_IN_USE: ul = NdisMedium802_3; break;
    case OID_GEN_MAXIMUM_LOOKAHEAD: case OID_GEN_CURRENT_LOOKAHEAD: case OID_GEN_MAXIMUM_FRAME_SIZE: ul = NET_MTU; break;
    case OID_GEN_MAXIMUM_TOTAL_SIZE: case OID_GEN_TRANSMIT_BLOCK_SIZE: case OID_GEN_RECEIVE_BLOCK_SIZE: ul = NET_FRAME_MAX; break;
    case OID_GEN_TRANSMIT_BUFFER_SPACE: case OID_GEN_RECEIVE_BUFFER_SPACE: ul = NET_FRAME_MAX * 64; break;
    case OID_GEN_LINK_SPEED: ul = a->Connected ? 540000 : 0; break;           // en 100 bps
    case OID_GEN_VENDOR_ID: ul = 0x00575300; break;
    case OID_GEN_VENDOR_DESCRIPTION: src = (PVOID)desc; n = sizeof(desc); break;
    case OID_GEN_CURRENT_PACKET_FILTER: ul = a->PacketFilter; break;
    case OID_GEN_DRIVER_VERSION: ul = (6 << 8) | 30; n = sizeof(USHORT); break;
    case OID_GEN_VENDOR_DRIVER_VERSION: ul = 0x00010000; break;
    case OID_GEN_MAC_OPTIONS: ul = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK; break;
    case OID_GEN_MEDIA_CONNECT_STATUS: ul = a->Connected ? NdisMediaStateConnected : NdisMediaStateDisconnected; break;
    case OID_GEN_MAXIMUM_SEND_PACKETS: ul = 64; break;
    case OID_GEN_XMIT_OK: u64 = a->TxOk; src = &u64; n = sizeof(u64); break;
    case OID_GEN_RCV_OK: u64 = a->RxOk; src = &u64; n = sizeof(u64); break;
    case OID_GEN_XMIT_ERROR: case OID_GEN_RCV_ERROR: case OID_802_3_RCV_ERROR_ALIGNMENT:
    case OID_802_3_XMIT_ONE_COLLISION: case OID_802_3_XMIT_MORE_COLLISIONS: ul = 0; break;
    case OID_GEN_RCV_NO_BUFFER: ul = (ULONG)a->RxDrop; break;
    case OID_802_3_PERMANENT_ADDRESS: case OID_802_3_CURRENT_ADDRESS: src = a->Mac; n = 6; break;
    case OID_802_3_MAXIMUM_LIST_SIZE: ul = 32; break;
    case OID_GEN_INTERRUPT_MODERATION: return NDIS_STATUS_NOT_SUPPORTED;
    case OID_GEN_STATISTICS:
        NdisZeroMemory(&st, sizeof(st));
        st.Header.Type = NDIS_OBJECT_TYPE_DEFAULT; st.Header.Revision = NDIS_STATISTICS_INFO_REVISION_1; st.Header.Size = NDIS_SIZEOF_STATISTICS_INFO_REVISION_1;
        st.SupportedStatistics = NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_RCV | NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_XMIT |
            NDIS_STATISTICS_FLAGS_VALID_BYTES_RCV | NDIS_STATISTICS_FLAGS_VALID_BYTES_XMIT | NDIS_STATISTICS_FLAGS_VALID_RCV_DISCARDS | NDIS_STATISTICS_FLAGS_VALID_XMIT_DISCARDS;
        st.ifHCInUcastPkts = a->RxOk; st.ifHCOutUcastPkts = a->TxOk; st.ifHCInOctets = a->RxBytes; st.ifHCOutOctets = a->TxBytes;
        st.ifInDiscards = a->RxDrop; st.ifOutDiscards = a->TxDrop;
        src = &st; n = sizeof(st); break;
    default: return NDIS_STATUS_NOT_SUPPORTED;
    }
    if (outLen < n) { r->DATA.QUERY_INFORMATION.BytesNeeded = n; return NDIS_STATUS_BUFFER_TOO_SHORT; }
    NdisMoveMemory(out, src, n);
    r->DATA.QUERY_INFORMATION.BytesWritten = n;
    return NDIS_STATUS_SUCCESS;
}
static NDIS_STATUS SetOid(ADAPTER *a, PNDIS_OID_REQUEST r)
{
    NDIS_OID oid = r->DATA.SET_INFORMATION.Oid;
    PVOID in = r->DATA.SET_INFORMATION.InformationBuffer;
    ULONG inLen = r->DATA.SET_INFORMATION.InformationBufferLength;
    switch (oid) {
    case OID_GEN_CURRENT_PACKET_FILTER:
        if (inLen < 4) return NDIS_STATUS_INVALID_LENGTH;
        a->PacketFilter = *(ULONG *)in; r->DATA.SET_INFORMATION.BytesRead = 4; return NDIS_STATUS_SUCCESS;
    case OID_GEN_CURRENT_LOOKAHEAD:
        if (inLen < 4) return NDIS_STATUS_INVALID_LENGTH;
        r->DATA.SET_INFORMATION.BytesRead = 4; return NDIS_STATUS_SUCCESS;
    case OID_802_3_MULTICAST_LIST:
        if (inLen % 6) return NDIS_STATUS_INVALID_LENGTH;
        r->DATA.SET_INFORMATION.BytesRead = inLen; return NDIS_STATUS_SUCCESS;
    case OID_GEN_INTERRUPT_MODERATION: return NDIS_STATUS_INVALID_DATA;
    }
    return NDIS_STATUS_NOT_SUPPORTED;
}
static NDIS_STATUS OidRequest(NDIS_HANDLE Ctx, PNDIS_OID_REQUEST r)
{
    ADAPTER *a = (ADAPTER *)Ctx;
    switch (r->RequestType) {
    case NdisRequestQueryInformation: case NdisRequestQueryStatistics: return QueryOid(a, r);
    case NdisRequestSetInformation: return SetOid(a, r);
    default: return NDIS_STATUS_NOT_SUPPORTED;
    }
}
static VOID CancelOid(NDIS_HANDLE Ctx, PVOID Id) { UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(Id); }

// ---------------------------------------------------------------- dispositivo de control (para wifid.exe)
static NTSTATUS CtlCreateClose(PDEVICE_OBJECT D, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp); NTSTATUS st = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(D);
    if (s->MajorFunction == IRP_MJ_CREATE && Irp->RequestorMode == UserMode) {
        LUID priv = RtlConvertLongToLuid(SE_LOAD_DRIVER_PRIVILEGE);
        if (!SeSinglePrivilegeCheck(priv, UserMode)) st = STATUS_ACCESS_DENIED;
    }
    if (s->MajorFunction == IRP_MJ_CLEANUP && g_Ad && g_Ad->Connected) { g_Ad->Connected = FALSE; IndicateLink(g_Ad); }   // se cerro wifid: cable desconectado
    Irp->IoStatus.Status = st; Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}
static NTSTATUS CtlIoctl(PDEVICE_OBJECT D, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = s->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen = s->Parameters.DeviceIoControl.InputBufferLength, outLen = s->Parameters.DeviceIoControl.OutputBufferLength;
    PUCHAR b = (PUCHAR)Irp->AssociatedIrp.SystemBuffer; ULONG_PTR info = 0; NTSTATUS st = STATUS_SUCCESS;
    ADAPTER *a = g_Ad;
    UNREFERENCED_PARAMETER(D);
    if (!a) st = STATUS_DEVICE_NOT_READY;
    else if (code == IOCTL_NET_READ) {
        // entrada: ULONG espera en ms. salida: [USHORT largo][trama]... (todas las que quepan)
        ULONG ms = (inLen >= 4) ? *(ULONG *)b : 0; ULONG pos = 0;
        if (ms && !a->TxCount) {
            LARGE_INTEGER to; to.QuadPart = -(LONGLONG)ms * 10000;
            KeWaitForSingleObject(&a->TxEvent, Executive, UserMode, TRUE, &to);
        }
        NdisAcquireSpinLock(&a->Lock);
        while (a->TxCount && pos + 2 + a->TxQ[a->TxHead].Len <= outLen) {
            FRAME *f = &a->TxQ[a->TxHead];
            *(USHORT *)(b + pos) = f->Len; NdisMoveMemory(b + pos + 2, f->Data, f->Len);
            pos += 2 + f->Len; a->TxHead = (a->TxHead + 1) % TXQ_N; a->TxCount--;
        }
        if (!a->TxCount) KeClearEvent(&a->TxEvent);
        NdisReleaseSpinLock(&a->Lock);
        info = pos;
    } else if (code == IOCTL_NET_WRITE) {
        ULONG pos = 0;
        while (pos + 2 <= inLen) {
            ULONG l = *(USHORT *)(b + pos);
            if (pos + 2 + l > inLen) break;
            IndicateRx(a, b + pos + 2, l);
            pos += 2 + l;
        }
    } else if (code == IOCTL_NET_LINK) {
        BOOLEAN c = (inLen >= 4 && *(ULONG *)b) ? TRUE : FALSE;
        if (c != a->Connected) {
            if (!c) { NdisAcquireSpinLock(&a->Lock); a->TxHead = a->TxTail = a->TxCount = 0; NdisReleaseSpinLock(&a->Lock); }
            a->Connected = c; IndicateLink(a);
        }
    } else if (code == IOCTL_NET_INFO) {
        if (outLen < 6 + 6 * 8) st = STATUS_BUFFER_TOO_SMALL;
        else { ULONG64 *v = (ULONG64 *)(b + 8); NdisMoveMemory(b, a->Mac, 6); b[6] = a->Connected; b[7] = 0;
            v[0] = a->TxOk; v[1] = a->RxOk; v[2] = a->TxDrop; v[3] = a->RxDrop; v[4] = a->TxBytes; v[5] = a->RxBytes; info = 8 + 6 * 8; }
    } else st = STATUS_INVALID_DEVICE_REQUEST;
    Irp->IoStatus.Status = st; Irp->IoStatus.Information = NT_SUCCESS(st) ? info : 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}
static VOID RegisterCtl(VOID)
{
    NDIS_DEVICE_OBJECT_ATTRIBUTES at; PDRIVER_DISPATCH disp[IRP_MJ_MAXIMUM_FUNCTION + 1];
    UNICODE_STRING n, l;
    if (g_Dev) return;
    NdisZeroMemory(disp, sizeof(disp));
    disp[IRP_MJ_CREATE] = CtlCreateClose; disp[IRP_MJ_CLOSE] = CtlCreateClose; disp[IRP_MJ_CLEANUP] = CtlCreateClose;
    disp[IRP_MJ_DEVICE_CONTROL] = CtlIoctl;
    RtlInitUnicodeString(&n, L"\\Device\\WinsocNet"); RtlInitUnicodeString(&l, L"\\DosDevices\\WinsocNet");
    NdisZeroMemory(&at, sizeof(at));
    at.Header.Type = NDIS_OBJECT_TYPE_DEVICE_OBJECT_ATTRIBUTES; at.Header.Revision = NDIS_DEVICE_OBJECT_ATTRIBUTES_REVISION_1; at.Header.Size = NDIS_SIZEOF_DEVICE_OBJECT_ATTRIBUTES_REVISION_1;
    at.DeviceName = &n; at.SymbolicName = &l; at.MajorFunctions = disp; at.ExtensionSize = 0;
    NdisRegisterDeviceEx(g_Drv, &at, &g_DevObj, &g_Dev);
}

// ---------------------------------------------------------------- ciclo de vida
// La direccion (MAC) es de cada tablet: el instalador la inventa al azar y la deja en
// HKLM\SYSTEM\WINSOC, valor MacWifi (REG_BINARY, 6 bytes). Sin eso, la de siempre.
static VOID LeeMac(UCHAR *mac)
{
    UNICODE_STRING kn, vn; OBJECT_ATTRIBUTES oa; HANDLE k; ULONG n = 0;
    union { KEY_VALUE_PARTIAL_INFORMATION v; UCHAR b[64]; } u;
    NdisMoveMemory(mac, kMac, 6);
    RtlInitUnicodeString(&kn, L"\\Registry\\Machine\\SYSTEM\\WINSOC");
    RtlInitUnicodeString(&vn, L"MacWifi");
    InitializeObjectAttributes(&oa, &kn, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&k, KEY_READ, &oa))) return;
    if (NT_SUCCESS(ZwQueryValueKey(k, &vn, KeyValuePartialInformation, &u, sizeof(u), &n)) && u.v.Type == REG_BINARY && u.v.DataLength == 6
        && (u.v.Data[0] & 3) == 2)                          // solo direcciones "inventadas" y de un solo equipo
        NdisMoveMemory(mac, u.v.Data, 6);
    ZwClose(k);
}
static NDIS_STATUS Initialize(NDIS_HANDLE Handle, NDIS_HANDLE DrvCtx, PNDIS_MINIPORT_INIT_PARAMETERS P)
{
    ADAPTER *a; NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES ra; NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES ga;
    NET_BUFFER_LIST_POOL_PARAMETERS pp; NDIS_STATUS s;
    UNREFERENCED_PARAMETER(DrvCtx); UNREFERENCED_PARAMETER(P);
    if (g_Ad) return NDIS_STATUS_FAILURE;                       // un solo adaptador
    a = (ADAPTER *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ADAPTER), 'NsoW');
    if (!a) return NDIS_STATUS_RESOURCES;
    a->TxQ = (FRAME *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(FRAME) * TXQ_N, 'NsoW');
    if (!a->TxQ) { ExFreePoolWithTag(a, 'NsoW'); return NDIS_STATUS_RESOURCES; }
    a->Handle = Handle; NdisAllocateSpinLock(&a->Lock); KeInitializeEvent(&a->TxEvent, NotificationEvent, FALSE);
    LeeMac(a->Mac); a->Paused = TRUE;
    NdisZeroMemory(&pp, sizeof(pp));
    pp.Header.Type = NDIS_OBJECT_TYPE_DEFAULT; pp.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1; pp.Header.Size = NDIS_SIZEOF_NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    pp.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT; pp.fAllocateNetBuffer = TRUE; pp.PoolTag = 'NsoW';
    a->NblPool = NdisAllocateNetBufferListPool(Handle, &pp);
    if (!a->NblPool) { ExFreePoolWithTag(a->TxQ, 'NsoW'); ExFreePoolWithTag(a, 'NsoW'); return NDIS_STATUS_RESOURCES; }

    NdisZeroMemory(&ra, sizeof(ra));
    ra.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES; ra.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_2; ra.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_2;
    ra.MiniportAdapterContext = a; ra.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_NO_HALT_ON_SUSPEND; ra.CheckForHangTimeInSeconds = 0; ra.InterfaceType = NdisInterfaceInternal;
    s = NdisMSetMiniportAttributes(Handle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&ra);
    if (s != NDIS_STATUS_SUCCESS) goto fail;

    NdisZeroMemory(&ga, sizeof(ga));
    ga.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES; ga.Header.Revision = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_2; ga.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_2;
    ga.MediaType = NdisMedium802_3; ga.PhysicalMediumType = NdisPhysicalMedium802_3; ga.MtuSize = NET_MTU;
    ga.MaxXmitLinkSpeed = ga.MaxRcvLinkSpeed = 54000000ULL; ga.XmitLinkSpeed = ga.RcvLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    ga.MediaConnectState = MediaConnectStateDisconnected; ga.MediaDuplexState = MediaDuplexStateFull;
    ga.LookaheadSize = NET_MTU;
    ga.PowerManagementCapabilities = NULL;
    ga.MacOptions = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK;
    ga.SupportedPacketFilters = NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST | NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST;
    ga.MaxMulticastListSize = 32; ga.MacAddressLength = 6;
    NdisMoveMemory(ga.PermanentMacAddress, a->Mac, 6); NdisMoveMemory(ga.CurrentMacAddress, a->Mac, 6);
    ga.RecvScaleCapabilities = NULL;
    ga.AccessType = NET_IF_ACCESS_BROADCAST; ga.DirectionType = NET_IF_DIRECTION_SENDRECEIVE; ga.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    ga.IfType = IF_TYPE_ETHERNET_CSMACD; ga.IfConnectorPresent = FALSE;
    ga.SupportedStatistics = NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_RCV | NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_XMIT |
        NDIS_STATISTICS_FLAGS_VALID_BYTES_RCV | NDIS_STATISTICS_FLAGS_VALID_BYTES_XMIT | NDIS_STATISTICS_FLAGS_VALID_RCV_DISCARDS | NDIS_STATISTICS_FLAGS_VALID_XMIT_DISCARDS;
    ga.SupportedPauseFunctions = NdisPauseFunctionsUnsupported;
    ga.AutoNegotiationFlags = NDIS_LINK_STATE_XMIT_LINK_SPEED_AUTO_NEGOTIATED | NDIS_LINK_STATE_RCV_LINK_SPEED_AUTO_NEGOTIATED | NDIS_LINK_STATE_DUPLEX_AUTO_NEGOTIATED;
    ga.SupportedOidList = kOids; ga.SupportedOidListLength = sizeof(kOids);
    s = NdisMSetMiniportAttributes(Handle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&ga);
    if (s != NDIS_STATUS_SUCCESS) goto fail;
    g_Ad = a;
    RegisterCtl();
    return NDIS_STATUS_SUCCESS;
fail:
    NdisFreeNetBufferListPool(a->NblPool); ExFreePoolWithTag(a->TxQ, 'NsoW'); ExFreePoolWithTag(a, 'NsoW');
    return s;
}
static VOID Halt(NDIS_HANDLE Ctx, NDIS_HALT_ACTION Act)
{
    ADAPTER *a = (ADAPTER *)Ctx; ULONG i;
    UNREFERENCED_PARAMETER(Act);
    if (g_Dev) { NdisDeregisterDeviceEx(g_Dev); g_Dev = NULL; }
    g_Ad = NULL;
    for (i = 0; i < 500 && a->RxOut > 0; i++) NdisMSleep(10000);
    NdisFreeNetBufferListPool(a->NblPool);
    NdisFreeSpinLock(&a->Lock);
    ExFreePoolWithTag(a->TxQ, 'NsoW'); ExFreePoolWithTag(a, 'NsoW');
}
static NDIS_STATUS Pause(NDIS_HANDLE Ctx, PNDIS_MINIPORT_PAUSE_PARAMETERS P)
{
    ADAPTER *a = (ADAPTER *)Ctx; ULONG i; UNREFERENCED_PARAMETER(P);
    a->Paused = TRUE;
    for (i = 0; i < 500 && a->RxOut > 0; i++) NdisMSleep(10000);
    return NDIS_STATUS_SUCCESS;
}
static NDIS_STATUS Restart(NDIS_HANDLE Ctx, PNDIS_MINIPORT_RESTART_PARAMETERS P) { ((ADAPTER *)Ctx)->Paused = FALSE; UNREFERENCED_PARAMETER(P); return NDIS_STATUS_SUCCESS; }
static VOID Shutdown(NDIS_HANDLE Ctx, NDIS_SHUTDOWN_ACTION Act) { UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(Act); }
static VOID PnpEvent(NDIS_HANDLE Ctx, PNET_DEVICE_PNP_EVENT E) { UNREFERENCED_PARAMETER(Ctx); UNREFERENCED_PARAMETER(E); }
static VOID Unload(PDRIVER_OBJECT D) { UNREFERENCED_PARAMETER(D); NdisMDeregisterMiniportDriver(g_Drv); }

NTSTATUS DriverEntry(PDRIVER_OBJECT D, PUNICODE_STRING R)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS c;
    NdisZeroMemory(&c, sizeof(c));
    c.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS; c.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2; c.Header.Size = NDIS_SIZEOF_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    c.MajorNdisVersion = 6; c.MinorNdisVersion = 30; c.MajorDriverVersion = 1; c.MinorDriverVersion = 0;
    c.InitializeHandlerEx = Initialize; c.HaltHandlerEx = Halt; c.UnloadHandler = Unload;
    c.PauseHandler = Pause; c.RestartHandler = Restart; c.OidRequestHandler = OidRequest;
    c.SendNetBufferListsHandler = SendNbls; c.ReturnNetBufferListsHandler = ReturnNbls; c.CancelSendHandler = CancelSend;
    c.DevicePnPEventNotifyHandler = PnpEvent; c.ShutdownHandlerEx = Shutdown; c.CancelOidRequestHandler = CancelOid;
    return NdisMRegisterMiniportDriver(D, R, NULL, &c, &g_Drv);
}
