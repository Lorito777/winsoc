// WINSOC Audio: driver de audio de Windows (PortCls / WaveRT) para la Galaxy Tab A8 (Unisoc T618).
// Windows -> buffer WaveRT -> hilo del driver -> FIFO AP01 del VBC (0x33480000) -> DSP de Samsung -> 4 amplis AW88261.
// La preparacion del DSP/VBC/amplis la hace la receta (chicken_curry) al iniciar; si no esta lista, el reloj avanza en silencio.
#define INITGUID
#include <portcls.h>
#include <ksmedia.h>
extern "C" int _fltused = 0;
extern "C" void __cdecl _purecall(void) {}
void *operator new(size_t n, POOL_FLAGS f, ULONG tag) { return ExAllocatePool2(f, n, tag); }
void operator delete(void *p) { if (p) ExFreePool(p); }
void operator delete(void *p, size_t) { if (p) ExFreePool(p); }
#define TAG 'RAsW'
#define RATE 48000
static volatile UCHAR *gVbc, *gPmu, *gAon, *gAhb, *gRam;
static inline ULONG RL(volatile UCHAR *b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static inline void WL(volatile UCHAR *b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }
// VBC listo = AUDCP despierto (PMU, siempre accesible) y FIFO AP01 habilitado por la receta. Si no, NO se toca el VBC (colgaria el chip).
static BOOLEAN VbcReady(void)
{
    if (!gVbc || !gPmu || !gAon || !gAhb || !gRam) return FALSE;
    if (RL(gRam, 0xF00) != 0x57534F4B) return FALSE;          // 'WSOK': la receta termino (la receta lo borra al empezar)
    if (!(RL(gAon, 0x14C) & 0x20)) return FALSE;              // AP_2_AUD_ACCESS_EN (lo pone la receta)
    if ((RL(gPmu, 0xB8) >> 24) != 0) return FALSE;            // AUDCP despierto
    if (RL(gPmu, 0xB0) & 0x600) return FALSE;                 // DSP fuera de reset
    if ((RL(gPmu, 0x10C) & 0xFF) != 0) return FALSE;          // DSP corriendo
    if (!(RL(gAhb, 0x00) & 0x4000)) return FALSE;             // reloj VBC_EB
    return (RL(gVbc, 0x2C) & 0x300) == 0x300;                 // FIFO AP01 habilitado
}

// ---------------- descriptores KS ----------------
static KSDATARANGE_AUDIO gPcmRange = { { sizeof(KSDATARANGE_AUDIO), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO), STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM), STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) }, 2, 16, 16, RATE, RATE };
static PKSDATARANGE gPcmRanges[] = { (PKSDATARANGE)&gPcmRange };
static KSDATARANGE gBridgeRange = { sizeof(KSDATARANGE), 0, 0, 0, STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO), STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG), STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE) };
static PKSDATARANGE gBridgeRanges[] = { &gBridgeRange };
static PCPIN_DESCRIPTOR gWavePins[] = {
    { 1, 1, 0, NULL, { 0, NULL, 0, NULL, SIZEOF_ARRAY(gPcmRanges), gPcmRanges, KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_SINK, &KSCATEGORY_AUDIO, NULL, 0 } },
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, SIZEOF_ARRAY(gBridgeRanges), gBridgeRanges, KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, NULL, 0 } } };
static PCCONNECTION_DESCRIPTOR gWaveConn[] = { { PCFILTER_NODE, 0, PCFILTER_NODE, 1 } };
static PCFILTER_DESCRIPTOR gWaveFilter = { 0, NULL, sizeof(PCPIN_DESCRIPTOR), SIZEOF_ARRAY(gWavePins), gWavePins, sizeof(PCNODE_DESCRIPTOR), 0, NULL, SIZEOF_ARRAY(gWaveConn), gWaveConn, 0, NULL };
static PCPIN_DESCRIPTOR gTopoPins[] = {
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, SIZEOF_ARRAY(gBridgeRanges), gBridgeRanges, KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE, &KSCATEGORY_AUDIO, NULL, 0 } },
    { 0, 0, 0, NULL, { 0, NULL, 0, NULL, SIZEOF_ARRAY(gBridgeRanges), gBridgeRanges, KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE, &KSNODETYPE_SPEAKER, NULL, 0 } } };
static PCCONNECTION_DESCRIPTOR gTopoConn[] = { { PCFILTER_NODE, 0, PCFILTER_NODE, 1 } };
static PCFILTER_DESCRIPTOR gTopoFilter = { 0, NULL, sizeof(PCPIN_DESCRIPTOR), SIZEOF_ARRAY(gTopoPins), gTopoPins, sizeof(PCNODE_DESCRIPTOR), 0, NULL, SIZEOF_ARRAY(gTopoConn), gTopoConn, 0, NULL };

// ---------------- IUnknown sencillo ----------------
#define UNK_IMPL(Cls) \
    LONG m_Ref = 1; \
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_Ref); } \
    STDMETHODIMP_(ULONG) Release() { LONG r = InterlockedDecrement(&m_Ref); if (!r) delete this; return r; }

// ---------------- Topologia (solo une el wave con "Altavoces") ----------------
class CTopo : public IMiniportTopology {
public:
    UNK_IMPL(CTopo)
    STDMETHODIMP QueryInterface(REFIID i, PVOID *o) {
        if (IsEqualGUIDAligned(i, IID_IUnknown) || IsEqualGUIDAligned(i, IID_IMiniport) || IsEqualGUIDAligned(i, IID_IMiniportTopology)) { *o = (IMiniportTopology *)this; AddRef(); return STATUS_SUCCESS; }
        *o = NULL; return STATUS_INVALID_PARAMETER; }
    STDMETHODIMP_(NTSTATUS) GetDescription(PPCFILTER_DESCRIPTOR *d) { *d = &gTopoFilter; return STATUS_SUCCESS; }
    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(ULONG, PKSDATARANGE, PKSDATARANGE, ULONG, PVOID, PULONG) { return STATUS_NOT_IMPLEMENTED; }
    STDMETHODIMP_(NTSTATUS) Init(PUNKNOWN, PRESOURCELIST, PPORTTOPOLOGY) { return STATUS_SUCCESS; }
    virtual ~CTopo() {}
};

// ---------------- Stream WaveRT ----------------
class CStream;
static CStream *volatile gRun;           // stream sonando (lo lee el hilo)
static volatile LONG gInPump;
static void Detach(void *me) { if (gRun == me) { InterlockedExchangePointer((PVOID volatile *)&gRun, NULL); LARGE_INTEGER d; d.QuadPart = -10000; while (InterlockedOr(&gInPump, 0)) KeDelayExecutionThread(KernelMode, FALSE, &d); } }
class CStream : public IMiniportWaveRTStream {
public:
    UNK_IMPL(CStream)
    PPORTWAVERTSTREAM m_Port = NULL; PMDL m_Mdl = NULL; PUCHAR m_Buf = NULL; ULONG m_Size = 0;
    volatile ULONG m_Play = 0; volatile LONGLONG m_Total = 0; KSSTATE m_State = KSSTATE_STOP; LARGE_INTEGER m_T0; ULONGLONG m_FakeFrames = 0;
    STDMETHODIMP QueryInterface(REFIID i, PVOID *o) {
        if (IsEqualGUIDAligned(i, IID_IUnknown) || IsEqualGUIDAligned(i, IID_IMiniportWaveRTStream)) { *o = (IMiniportWaveRTStream *)this; AddRef(); return STATUS_SUCCESS; }
        *o = NULL; return STATUS_INVALID_PARAMETER; }
    STDMETHODIMP_(NTSTATUS) SetFormat(PKSDATAFORMAT) { return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP_(NTSTATUS) SetState(KSSTATE s) {
        if (s == KSSTATE_RUN) { m_T0 = KeQueryPerformanceCounter(NULL); m_FakeFrames = 0; gRun = this; }
        else Detach(this);
        if (s == KSSTATE_STOP) { m_Play = 0; m_Total = 0; }
        m_State = s; return STATUS_SUCCESS; }
    STDMETHODIMP_(NTSTATUS) GetPosition(PKSAUDIO_POSITION p) { ULONG x = m_Play; p->PlayOffset = x; p->WriteOffset = x; return STATUS_SUCCESS; }
    STDMETHODIMP_(NTSTATUS) AllocateAudioBuffer(ULONG req, PMDL *mdl, ULONG *act, ULONG *off, MEMORY_CACHING_TYPE *ct) {
        PHYSICAL_ADDRESS hi; hi.QuadPart = MAXLONGLONG;
        req = (req + 3) & ~3u; if (req < 4096) req = 4096;
        m_Mdl = m_Port->AllocatePagesForMdl(hi, req); if (!m_Mdl) return STATUS_INSUFFICIENT_RESOURCES;
        m_Buf = (PUCHAR)m_Port->MapAllocatedPages(m_Mdl, MmCached); if (!m_Buf) { m_Port->FreePagesFromMdl(m_Mdl); m_Mdl = NULL; return STATUS_INSUFFICIENT_RESOURCES; }
        m_Size = req; *mdl = m_Mdl; *act = req; *off = 0; *ct = MmCached; return STATUS_SUCCESS; }
    STDMETHODIMP_(VOID) FreeAudioBuffer(PMDL mdl, ULONG) {
        Detach(this);
        if (mdl) { if (m_Buf) m_Port->UnmapAllocatedPages(m_Buf, mdl); m_Port->FreePagesFromMdl(mdl); }
        m_Buf = NULL; m_Mdl = NULL; m_Size = 0; }
    STDMETHODIMP_(VOID) GetHWLatency(KSRTAUDIO_HWLATENCY *l) { l->FifoSize = 256 * 4; l->ChipsetDelay = 0; l->CodecDelay = 0; }
    STDMETHODIMP_(NTSTATUS) GetPositionRegister(KSRTAUDIO_HWREGISTER *) { return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP_(NTSTATUS) GetClockRegister(KSRTAUDIO_HWREGISTER *) { return STATUS_NOT_SUPPORTED; }
    void Advance(ULONG bytes) { ULONG p = m_Play + bytes; if (m_Size) p %= m_Size; m_Play = p; m_Total += bytes; }
    virtual ~CStream() { Detach(this); if (m_Port) m_Port->Release(); }
};

// ---------------- Hilo: del buffer de Windows al FIFO del VBC ----------------
static PVOID gThr; static volatile LONG gStop;
static VOID Pump(PVOID)
{
    LARGE_INTEGER d, fq, now; d.QuadPart = -10000; KeQueryPerformanceCounter(&fq);
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY + 8);
    ExSetTimerResolution(5000, TRUE);
    while (!gStop) {
        InterlockedExchange(&gInPump, 1);
        CStream *s = gRun;
        if (!s || !s->m_Buf || !s->m_Size) {                        // nadie sonando: FIFO lleno de silencio (como puente)
            if (VbcReady()) { ULONG n = 0; while (!(RL(gVbc, 0x34) & (1u << 19)) && n < 512) { WL(gVbc, 0, 0); WL(gVbc, 4, 0); n++; } }
        } else {
            if (VbcReady()) {
                ULONG n = 0;
                while (!(RL(gVbc, 0x34) & (1u << 19)) && n < 512) {   // FIFO AP01 no lleno
                    ULONG f = *(volatile ULONG *)(s->m_Buf + s->m_Play);
                    WL(gVbc, 0x00, f & 0xFFFF); WL(gVbc, 0x04, f >> 16);
                    s->Advance(4); n++;
                }
                s->m_T0 = KeQueryPerformanceCounter(NULL); s->m_FakeFrames = 0;
            } else {                                                   // hardware no listo: avanzar a tiempo real, en silencio
                now = KeQueryPerformanceCounter(NULL);
                ULONGLONG want = (ULONGLONG)(now.QuadPart - s->m_T0.QuadPart) * RATE / (ULONGLONG)fq.QuadPart;
                if (want > s->m_FakeFrames) { s->Advance((ULONG)(want - s->m_FakeFrames) * 4); s->m_FakeFrames = want; }
            }
        }
        InterlockedExchange(&gInPump, 0);
        KeDelayExecutionThread(KernelMode, FALSE, &d);
    }
    ExSetTimerResolution(0, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

// ---------------- Miniport WaveRT ----------------
class CWave : public IMiniportWaveRT {
public:
    UNK_IMPL(CWave)
    PPORTWAVERT m_Port = NULL;
    STDMETHODIMP QueryInterface(REFIID i, PVOID *o) {
        if (IsEqualGUIDAligned(i, IID_IUnknown) || IsEqualGUIDAligned(i, IID_IMiniport) || IsEqualGUIDAligned(i, IID_IMiniportWaveRT)) { *o = (IMiniportWaveRT *)this; AddRef(); return STATUS_SUCCESS; }
        *o = NULL; return STATUS_INVALID_PARAMETER; }
    STDMETHODIMP_(NTSTATUS) GetDescription(PPCFILTER_DESCRIPTOR *d) { *d = &gWaveFilter; return STATUS_SUCCESS; }
    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(ULONG, PKSDATARANGE, PKSDATARANGE, ULONG, PVOID, PULONG) { return STATUS_NOT_IMPLEMENTED; }
    STDMETHODIMP_(NTSTATUS) Init(PUNKNOWN, PRESOURCELIST, PPORTWAVERT p) { m_Port = p; p->AddRef(); return STATUS_SUCCESS; }
    STDMETHODIMP_(NTSTATUS) NewStream(PMINIPORTWAVERTSTREAM *out, PPORTWAVERTSTREAM ps, ULONG pin, BOOLEAN cap, PKSDATAFORMAT fmt) {
        PWAVEFORMATEX w;
        if (cap || pin != 0) return STATUS_INVALID_PARAMETER;
        if (fmt->FormatSize < sizeof(KSDATAFORMAT) + sizeof(WAVEFORMATEX)) return STATUS_NO_MATCH;
        w = (PWAVEFORMATEX)(fmt + 1);
        if (w->nChannels != 2 || w->wBitsPerSample != 16 || w->nSamplesPerSec != RATE) return STATUS_NO_MATCH;
        CStream *s = new (POOL_FLAG_NON_PAGED, TAG) CStream(); if (!s) return STATUS_INSUFFICIENT_RESOURCES;
        s->m_Port = ps; ps->AddRef(); *out = s; return STATUS_SUCCESS; }
    STDMETHODIMP_(NTSTATUS) GetDeviceDescription(PDEVICE_DESCRIPTION d) { RtlZeroMemory(d, sizeof(*d)); d->Version = DEVICE_DESCRIPTION_VERSION; d->Master = TRUE; d->ScatterGather = TRUE; d->Dma32BitAddresses = TRUE; d->InterfaceType = PNPBus; d->MaximumLength = 0xFFFFFFFF; return STATUS_SUCCESS; }
    virtual ~CWave() { if (m_Port) m_Port->Release(); }
};

// ---------------- Adaptador ----------------
static NTSTATUS Install(PDEVICE_OBJECT dev, PIRP irp, PCWSTR name, REFGUID portClass, PUNKNOWN miniport, PUNKNOWN *portOut)
{
    PPORT port = NULL; NTSTATUS st = PcNewPort(&port, portClass);
    if (!NT_SUCCESS(st)) return st;
    st = port->Init(dev, irp, miniport, NULL, NULL);
    if (NT_SUCCESS(st)) st = PcRegisterSubdevice(dev, (PWCHAR)name, (PUNKNOWN)port);
    if (NT_SUCCESS(st)) { *portOut = port; return st; }
    port->Release(); return st;
}
static NTSTATUS StartDevice(PDEVICE_OBJECT dev, PIRP irp, PRESOURCELIST)
{
    PUNKNOWN pt = NULL, pw = NULL; NTSTATUS st; PHYSICAL_ADDRESS pa; HANDLE h;
    pa.QuadPart = 0x33480000; gVbc = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = 0x87780000; gRam = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = 0x327D0000; gAon = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = 0x335E0000; gAhb = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = 0x327E0000; gPmu = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    CTopo *t = new (POOL_FLAG_NON_PAGED, TAG) CTopo(); CWave *w = new (POOL_FLAG_NON_PAGED, TAG) CWave();
    if (!t || !w) return STATUS_INSUFFICIENT_RESOURCES;
    st = Install(dev, irp, L"Topology", CLSID_PortTopology, (PUNKNOWN)(IMiniportTopology *)t, &pt);
    if (NT_SUCCESS(st)) st = Install(dev, irp, L"Wave", CLSID_PortWaveRT, (PUNKNOWN)(IMiniportWaveRT *)w, &pw);
    t->Release(); w->Release();
    if (NT_SUCCESS(st)) st = PcRegisterPhysicalConnection(dev, pw, 1, pt, 0);
    if (pt) pt->Release(); if (pw) pw->Release();
    if (NT_SUCCESS(st) && !gThr) { gStop = 0; if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, Pump, NULL))) { ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode, &gThr, NULL); ZwClose(h); } }
    return st;
}
static NTSTATUS AddDevice(PDRIVER_OBJECT drv, PDEVICE_OBJECT pdo) { return PcAddAdapterDevice(drv, pdo, (PCPFNSTARTDEVICE)StartDevice, 2, 0); }
static PDRIVER_UNLOAD gPcUnload;
static VOID Unload(PDRIVER_OBJECT drv)
{
    if (gThr) { gStop = 1; KeWaitForSingleObject(gThr, Executive, KernelMode, FALSE, NULL); ObDereferenceObject(gThr); gThr = NULL; }
    if (gVbc) MmUnmapIoSpace((PVOID)gVbc, 0x1000); if (gPmu) MmUnmapIoSpace((PVOID)gPmu, 0x1000); if (gAon) MmUnmapIoSpace((PVOID)gAon, 0x1000); if (gAhb) MmUnmapIoSpace((PVOID)gAhb, 0x1000); if (gRam) MmUnmapIoSpace((PVOID)gRam, 0x1000); gVbc = gPmu = gAon = gAhb = gRam = NULL;
    if (gPcUnload) gPcUnload(drv);
}
extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    NTSTATUS st = PcInitializeAdapterDriver(drv, reg, (PDRIVER_ADD_DEVICE)AddDevice);
    if (NT_SUCCESS(st)) { gPcUnload = drv->DriverUnload; drv->DriverUnload = Unload; }
    return st;
}
