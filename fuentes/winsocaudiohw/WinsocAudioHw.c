/*
  WINSOC - WinsocAudioHw.sys: acceso al hardware de sonido para sonido.exe (prueba del pitido).
  Driver chiquito sin PnP (sc create / sc start), igual que WinsocWifiHw:
   - registros SOLO de una lista fija: I2C3 (0x70600000, amplificadores Awinic), I2S0 (0x70C00000),
     AP APB enable/reset (0x71000000..0x71002FFF), relojes AP (0x20200000), pinmux (0x32450000), GPIO (0x32070000);
   - transferencias I2C (como i2c-sprd.c de Linux, por sondeo);
   - reproducir un bloque de audio (palabras de 32 bits = 1 cuadro estereo 16+16) al FIFO del I2S0 a ritmo de 48 kHz.
  Solo administradores.
*/
#include <ntddk.h>

#define IOCTL_A_MMIO  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA10, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_I2C   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA11, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_PLAY  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA12, METHOD_IN_DIRECT, FILE_ANY_ACCESS)
#define IOCTL_A_RES   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA13, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_MEMW  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA14, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_MEMR  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA15, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_ADI   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA19, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { ULONG Op, Reg, Val, Res; LONG Ok; } A_ADI;   // registros del PMIC SC2730 (codec de audifonos, deteccion del jack). Op 0 leer 1 escribir 2 OR 3 AND-NOT
// ADI compartido con WinsocKeys/WinsocBateria: mismo candado de hardware 31
static volatile UCHAR *g_Adi, *g_AdiW, *g_Hwl;
static BOOLEAN HwLock(void) { ULONG i; if (!g_Hwl) return TRUE; for (i = 0; i < 2000; i++) { if (READ_REGISTER_ULONG((volatile ULONG *)(g_Hwl + 0x87C)) == 0) return TRUE; KeStallExecutionProcessor(1); } return FALSE; }
static VOID HwUnlock(void) { if (g_Hwl) WRITE_REGISTER_ULONG((volatile ULONG *)(g_Hwl + 0x87C), 0x55AA10C5); }
static BOOLEAN AdiRd(ULONG reg, ULONG *val) { ULONG t, v; WRITE_REGISTER_ULONG((volatile ULONG *)(g_Adi + 0x28), 0x32120000u + reg);
    for (t = 0; t < 100000; t++) { v = READ_REGISTER_ULONG((volatile ULONG *)(g_Adi + 0x2C)); if (!(v & 0x80000000u)) { *val = v & 0xFFFF; return TRUE; } } return FALSE; }
static BOOLEAN AdiWr(ULONG reg, ULONG val) { ULONG t; for (t = 0; t < 100000; t++) if (READ_REGISTER_ULONG((volatile ULONG *)(g_Adi + 0x30)) & (1u << 10)) break;
    for (t = 0; t < 100000; t++) if (!(READ_REGISTER_ULONG((volatile ULONG *)(g_Adi + 0x30)) & (1u << 11))) { WRITE_REGISTER_ULONG((volatile ULONG *)(g_AdiW + reg), val); return TRUE; } return FALSE; }
static VOID AdiMap(void)
{
    PHYSICAL_ADDRESS pa; volatile UCHAR *aon;
    pa.QuadPart = 0x32100000; g_Adi = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = 0x32120000; g_AdiW = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x3000, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = 0x327D0000; aon = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
    if (aon) { WRITE_REGISTER_ULONG((volatile ULONG *)(aon + 0x1004), 1u << 10); KeStallExecutionProcessor(10);
        if (READ_REGISTER_ULONG((volatile ULONG *)(aon + 0x04)) & (1u << 10)) { pa.QuadPart = 0x327F0000; g_Hwl = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE); }
        MmUnmapIoSpace((PVOID)aon, 0x2000); }
}
typedef struct { ULONGLONG Phys; ULONG Len; ULONG Zero; UCHAR Data[65536]; } A_MEM;   // memoria reservada de audio (no la usa Windows)
static BOOLEAN MemOk(ULONGLONG p, ULONG n)
{
    static const ULONGLONG r[][2] = { { 0x87500000ULL, 0x88000000ULL },     // audio + sipc (reservado en el UEFI)
                                      { 0x89000000ULL, 0x89600000ULL },     // firmware del DSP de audio
                                      { 0x0000A400ULL, 0x0000B400ULL } };   // IRAM AON del AUDCP
    ULONG i; if (!n || n > 65536) return FALSE;
    for (i = 0; i < 3; i++) if (p >= r[i][0] && p + n <= r[i][1]) return TRUE;
    return FALSE;
}

typedef struct { ULONG Op, Width; ULONGLONG Phys; ULONG Val, Res; } A_MMIO;               // Op 0 leer 1 escribir 2 OR 3 AND-NOT
typedef struct { ULONG Addr, WLen, RLen; LONG Ret; UCHAR W[32]; UCHAR R[32]; } A_I2C;     // escribe W (sin stop si RLen) y lee R
typedef struct { ULONG At; UCHAR Addr, Reg, Op, Pad; USHORT Val, Res; LONG Ret; } A_OP;   // Op 0 escribir, 1 leer; At = cuadro
#define MAXOP 160
typedef struct { ULONG Frames, Rate, Lead; LONG Ret; ULONG Sts[8]; ULONG Under; ULONG DLo, DHi, Ticks, Freq; ULONG NOps; A_OP Ops[MAXOP]; } A_PLAY;

static const ULONGLONG g_Pages[] = { 0x70600000ULL, 0x70C00000ULL, 0x71000000ULL, 0x71001000ULL, 0x71002000ULL,
                                     0x20200000ULL, 0x32450000ULL, 0x32070000ULL,
                                     0x327E0000ULL, 0x327D0000ULL,                     // PMU, AON APB (siempre encendidos)
                                     0x335E0000ULL, 0x3350D000ULL, 0x33480000ULL, 0x33700000ULL, 0x33750000ULL,
                                     0x320A0000ULL, 0x320A8000ULL,
                                     0x60000000ULL, 0x60100000ULL, 0x60110000ULL };   // GPU Mali (solo con GPU encendida)   // mailbox AON (inbox AP / outbox)   // AUDCP AHB/APB, VBC (SOLO con AUDCP encendido)
#define NP (sizeof(g_Pages) / sizeof(g_Pages[0]))
static volatile UCHAR *g_Map[NP];
static FAST_MUTEX g_Lock;
static A_PLAY g_Last;   // con METHOD_IN_DIRECT los resultados no vuelven al programa: se piden con IOCTL_A_RES
static PDEVICE_OBJECT g_Dev;
#define I2C (g_Map[0])
#define IIS (g_Map[1])
static ULONG RL(volatile UCHAR *b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static VOID  WL(volatile UCHAR *b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }

// ---------------------------------------------------------------- I2C (i2c-sprd.c)
#define I2C_CTL 0x00
#define I2C_ADDR_CFG 0x04
#define I2C_COUNT 0x08
#define I2C_RX 0x0C
#define I2C_TX 0x10
#define I2C_STATUS 0x14
#define ADDR_RST 0x2C
#define STP_EN (1u << 20)
#define I2C_MODE (1u << 3)
#define I2C_START (1u << 0)
#define ST_INT (1u << 2)
#define ST_RXACK (1u << 1)
static LONG I2cMsg(ULONG addr, BOOLEAN rd, PUCHAR buf, ULONG len, BOOLEAN stop)
{
    ULONG t, c, i, s = 0;
    if (len == 0 || len > 12) return -2;
    WL(I2C, ADDR_RST, 1);
    WL(I2C, I2C_ADDR_CFG, addr << 1);
    WL(I2C, I2C_COUNT, len);
    c = RL(I2C, I2C_CTL) & ~(I2C_MODE | STP_EN | (1u << 9) | (1u << 10));
    if (rd) c |= I2C_MODE; else if (!stop) c |= STP_EN;          // STP_EN = 1 -> NO manda stop (asi lo usa Linux)
    WL(I2C, I2C_CTL, c);
    if (!rd) for (i = 0; i < len; i++) WRITE_REGISTER_UCHAR(I2C + I2C_TX, buf[i]);
    WL(I2C, I2C_CTL, RL(I2C, I2C_CTL) | I2C_START);
    for (t = 0; t < 20000; t++) { s = RL(I2C, I2C_STATUS); if (s & ST_INT) break; KeStallExecutionProcessor(5); }
    WL(I2C, I2C_CTL, RL(I2C, I2C_CTL) & ~I2C_START);
    WL(I2C, I2C_STATUS, RL(I2C, I2C_STATUS) & ~(ST_INT | ST_RXACK));
    if (!(s & ST_INT)) return -3;            // sin respuesta del controlador
    if (s & ST_RXACK) return -4;             // el chip no contesto (NACK)
    if (rd) for (i = 0; i < len; i++) buf[i] = READ_REGISTER_UCHAR(I2C + I2C_RX);
    return 0;
}

// ---------------------------------------------------------------- I2S0: FIFO a ritmo de reloj
#define IIS_TXD 0x00
static VOID DoOp(A_OP *p)
{
    UCHAR b[3];
    if (p->Op == 0) { b[0] = p->Reg; b[1] = (UCHAR)(p->Val >> 8); b[2] = (UCHAR)p->Val; p->Ret = I2cMsg(p->Addr, FALSE, b, 3, TRUE); }
    else { b[0] = p->Reg; p->Ret = I2cMsg(p->Addr, FALSE, b, 1, FALSE); if (!p->Ret) p->Ret = I2cMsg(p->Addr, TRUE, b, 2, TRUE); if (!p->Ret) p->Res = (USHORT)((b[0] << 8) | b[1]); }
}
static LONG Play(PULONG f, ULONG n, ULONG rate, ULONG lead, A_PLAY *o)
{
    LARGE_INTEGER fq, t0, now; ULONG w = 0, k, op = 0; ULONGLONG done;
    ULONG s4, l0, h0, nextRel; KIRQL oldIrql; KPRIORITY oldPri;
    if (o->NOps > MAXOP) o->NOps = MAXOP;
    o->DLo = o->DHi = 0;
    KeQueryPerformanceCounter(&fq);
    if (!rate) rate = 48000;
    if (!lead || lead > 30) lead = 16;
    if (n > rate * 3) n = rate * 3;                       // como mucho 3 s sin soltar la CPU
    nextRel = rate / 2;
    oldPri = KeSetPriorityThread(KeGetCurrentThread(), HIGH_PRIORITY);
    KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);                // sin esto Windows nos interrumpe, el FIFO se vacia y el reloj I2S se corta
    for (k = 0; k < lead && w < n; k++) WL(IIS, IIS_TXD, f[w++]);
    t0 = KeQueryPerformanceCounter(NULL);
    s4 = RL(IIS, 0x3C); l0 = s4 & 0x3F; h0 = (s4 >> 8) & 0x3F;
    while (w < n) {
        s4 = RL(IIS, 0x3C);                                   // STS4: punteros del FIFO -> cuantos cuadros salen de verdad
        o->DLo += ((s4 & 0x3F) - l0) & 0x1F; l0 = s4 & 0x3F;
        o->DHi += (((s4 >> 8) & 0x3F) - h0) & 0x1F; h0 = (s4 >> 8) & 0x3F;
        now = KeQueryPerformanceCounter(NULL);
        done = (ULONGLONG)(now.QuadPart - t0.QuadPart) * rate / (ULONGLONG)fq.QuadPart;   // cuadros que ya salieron
        if (done + lead > w) {
            if (done > w) o->Under++;
            WL(IIS, IIS_TXD, f[w++]);
        }
        if (w == n / 2) for (k = 0; k < 8; k++) o->Sts[k] = RL(IIS, 0x18 + 4 * k);    // INT_IEN..STS4 a mitad
        if (w >= nextRel && done + lead <= w) { KeLowerIrql(oldIrql); KeRaiseIrql(DISPATCH_LEVEL, &oldIrql); nextRel = w + rate / 2; }   // soltar la CPU cada 0,5 s (evita BSOD DPC_WATCHDOG), solo con el FIFO lleno
        if (op < o->NOps && w >= o->Ops[op].At && done + lead <= w) { DoOp(&o->Ops[op]); op++; }   // I2C solo con el FIFO lleno (si se vacia, el reloj I2S se corta)
    }
    now = KeQueryPerformanceCounter(NULL); o->Ticks = (ULONG)(now.QuadPart - t0.QuadPart); o->Freq = (ULONG)fq.QuadPart;
    KeLowerIrql(oldIrql);
    KeSetPriorityThread(KeGetCurrentThread(), oldPri);
    while (op < o->NOps) { DoOp(&o->Ops[op]); op++; }
    return 0;
}

#define VBC_AP_IDX 12        // g_Pages[12] = 0x33480000
static LONG PlayVbc(PULONG f, ULONG n, A_PLAY *o)
{
    volatile UCHAR *V = g_Map[VBC_AP_IDX]; ULONG w = 0, op = 0, spins, rel = 0; KIRQL oldIrql; LARGE_INTEGER fq, t0, now;
    if (!V) return -1;
    if (o->NOps > MAXOP) o->NOps = MAXOP;
    KeQueryPerformanceCounter(&fq); t0 = KeQueryPerformanceCounter(NULL);
    KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
    while (w < n) {
        spins = 0;
        while (RL(V, 0x34) & (1u << 19)) { if (++spins > 2000000) { o->Under++; goto out; } }   // FIFO lleno: esperar
        WL(V, 0x00, f[w] & 0xFFFF); WL(V, 0x04, f[w] >> 16); w++;
        if (op < o->NOps && w >= o->Ops[op].At) { DoOp(&o->Ops[op]); op++; }
        if (w - rel >= 24000) { KeLowerIrql(oldIrql); KeRaiseIrql(DISPATCH_LEVEL, &oldIrql); rel = w; }
    }
out:
    now = KeQueryPerformanceCounter(NULL); o->Ticks = (ULONG)(now.QuadPart - t0.QuadPart); o->Freq = (ULONG)fq.QuadPart; o->DLo = w;
    o->Sts[0] = RL(V, 0x34); o->Sts[1] = RL(V, 0x38); o->Sts[2] = RL(V, 0x2C); o->Sts[3] = RL(V, 0x20);
    KeLowerIrql(oldIrql);
    while (op < o->NOps) { DoOp(&o->Ops[op]); op++; }
    return 0;
}
static volatile UCHAR *FindPage(ULONGLONG p, ULONG w)
{
    ULONG i;
    if ((w != 1 && w != 2 && w != 4) || (p & (w - 1))) return NULL;
    for (i = 0; i < NP; i++) if (g_Map[i] && p >= g_Pages[i] && p + w <= g_Pages[i] + 0x1000) return g_Map[i] + (p - g_Pages[i]);
    return NULL;
}
// ---------- STREAM: hilo propio que mantiene lleno el FIFO del VBC desde un anillo grande (sin cortes) ----------
#define IOCTL_A_SSTART CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA16, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_SWRITE CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA17, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_SSTOP  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA18, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define RING 96000                                    // 2 s a 48 kHz
typedef struct { ULONG Fill, Under, Written, Running; } A_STAT;
static ULONG *g_Ring; static volatile LONG g_Rd, g_Wr; static volatile LONG g_Stop; static PVOID g_Thr; static ULONG g_Under, g_Wtot;
static VOID StreamThread(PVOID ctx)
{
    volatile UCHAR *V = g_Map[VBC_AP_IDX]; LARGE_INTEGER d; ULONG n; UNREFERENCED_PARAMETER(ctx);
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY + 8);
    ExSetTimerResolution(5000, TRUE);                   // 0,5 ms
    d.QuadPart = -10000;                                // 1 ms
    while (!g_Stop) {
        n = 0;
        while (!(RL(V, 0x34) & (1u << 19)) && n < 512) {   // mientras el FIFO no este lleno
            ULONG f = 0; LONG r = g_Rd;
            if (r != g_Wr) { f = g_Ring[r]; g_Rd = (r + 1) % RING; } else g_Under++;   // sin datos: silencio (el reloj nunca para)
            WL(V, 0x00, f & 0xFFFF); WL(V, 0x04, f >> 16); n++;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &d);
    }
    ExSetTimerResolution(0, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}
static NTSTATUS StreamStart(void)
{
    HANDLE h; NTSTATUS st;
    if (g_Thr) return STATUS_SUCCESS;
    if (!g_Map[VBC_AP_IDX]) return STATUS_DEVICE_NOT_READY;
    if (!g_Ring) g_Ring = (ULONG *)ExAllocatePool2(POOL_FLAG_NON_PAGED, RING * 4, 'AWsW');
    if (!g_Ring) return STATUS_INSUFFICIENT_RESOURCES;
    g_Rd = g_Wr = 0; g_Stop = 0; g_Under = 0; g_Wtot = 0;
    st = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, StreamThread, NULL);
    if (!NT_SUCCESS(st)) return st;
    ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode, &g_Thr, NULL); ZwClose(h);
    return STATUS_SUCCESS;
}
static VOID StreamStop(void)
{
    if (!g_Thr) return;
    g_Stop = 1; KeWaitForSingleObject(g_Thr, Executive, KernelMode, FALSE, NULL); ObDereferenceObject(g_Thr); g_Thr = NULL;
}
static NTSTATUS DispCreateClose(PDEVICE_OBJECT D, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp); NTSTATUS st = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(D);
    if (s->MajorFunction == IRP_MJ_CREATE && Irp->RequestorMode == UserMode) {
        LUID priv = RtlConvertLongToLuid(SE_LOAD_DRIVER_PRIVILEGE);
        if (!SeSinglePrivilegeCheck(priv, UserMode)) st = STATUS_ACCESS_DENIED;
    }
    Irp->IoStatus.Status = st; Irp->IoStatus.Information = 0; IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}
static NTSTATUS DispIoctl(PDEVICE_OBJECT D, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = s->Parameters.DeviceIoControl.IoControlCode;
    ULONG inL = s->Parameters.DeviceIoControl.InputBufferLength, outL = s->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID b = Irp->AssociatedIrp.SystemBuffer; ULONG_PTR info = 0; NTSTATUS st = STATUS_SUCCESS;
    UNREFERENCED_PARAMETER(D);
    if (code == IOCTL_A_SSTART || code == IOCTL_A_SWRITE || code == IOCTL_A_SSTOP) {
        A_STAT *t = (A_STAT *)b;
        if (code == IOCTL_A_SSTART) st = StreamStart();
        else if (code == IOCTL_A_SSTOP) StreamStop();
        else if (g_Thr && g_Ring) {                       // copiar al anillo lo que quepa
            ULONG n = inL / 4, i, *src = (ULONG *)b; LONG w = g_Wr;
            for (i = 0; i < n; i++) { LONG nw = (w + 1) % RING; if (nw == g_Rd) break; g_Ring[w] = src[i]; w = nw; }
            KeMemoryBarrier(); g_Wr = w; g_Wtot += i;
        } else st = STATUS_DEVICE_NOT_READY;
        if (NT_SUCCESS(st) && outL >= sizeof(A_STAT)) { LONG f = g_Wr - g_Rd; if (f < 0) f += RING; t->Fill = (ULONG)f; t->Under = g_Under; t->Written = g_Wtot; t->Running = g_Thr != NULL; info = sizeof(A_STAT); }
        Irp->IoStatus.Status = st; Irp->IoStatus.Information = NT_SUCCESS(st) ? info : 0; IoCompleteRequest(Irp, IO_NO_INCREMENT); return st;
    }
    ExAcquireFastMutex(&g_Lock);
    if (code == IOCTL_A_MMIO) {
        A_MMIO *m = (A_MMIO *)b; volatile UCHAR *p; ULONG v;
        if (inL < sizeof(*m) || outL < sizeof(*m)) st = STATUS_BUFFER_TOO_SMALL;
        else if (!(p = FindPage(m->Phys, m->Width))) st = STATUS_ACCESS_DENIED;
        else {
            v = m->Width == 4 ? READ_REGISTER_ULONG((volatile ULONG *)p) : m->Width == 2 ? READ_REGISTER_USHORT((volatile USHORT *)p) : READ_REGISTER_UCHAR(p);
            if (m->Op) {
                v = m->Op == 1 ? m->Val : m->Op == 2 ? (v | m->Val) : (v & ~m->Val);
                if (m->Width == 4) WRITE_REGISTER_ULONG((volatile ULONG *)p, v);
                else if (m->Width == 2) WRITE_REGISTER_USHORT((volatile USHORT *)p, (USHORT)v);
                else WRITE_REGISTER_UCHAR(p, (UCHAR)v);
            }
            m->Res = v; info = sizeof(*m);
        }
    } else if (code == IOCTL_A_I2C) {
        A_I2C *c = (A_I2C *)b;
        if (inL < sizeof(*c) || outL < sizeof(*c) || c->WLen > 12 || c->RLen > 12 || c->Addr > 0x7F) st = STATUS_INVALID_PARAMETER;
        else {
            c->Ret = 0;
            if (c->WLen) c->Ret = I2cMsg(c->Addr, FALSE, c->W, c->WLen, c->RLen == 0);
            if (!c->Ret && c->RLen) c->Ret = I2cMsg(c->Addr, TRUE, c->R, c->RLen, TRUE);
            info = sizeof(*c);
        }
    } else if (code == IOCTL_A_PLAY) {
        A_PLAY *o = (A_PLAY *)b; PULONG f;
        if (inL < sizeof(*o) || outL < sizeof(*o) || !Irp->MdlAddress) st = STATUS_INVALID_PARAMETER;
        else {
            f = (PULONG)MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority | MdlMappingNoExecute);
            if (!f || o->Frames * 4 > MmGetMdlByteCount(Irp->MdlAddress)) st = STATUS_INVALID_PARAMETER;
            else { RtlZeroMemory(o->Sts, sizeof(o->Sts)); o->Under = 0; o->Ret = (o->Lead == 999) ? PlayVbc(f, o->Frames, o) : Play(f, o->Frames, o->Rate, o->Lead, o); RtlCopyMemory(&g_Last, o, sizeof(g_Last)); info = 0; }
        }
    } else if (code == IOCTL_A_MEMW || code == IOCTL_A_MEMR) {
        A_MEM *m = (A_MEM *)b; PHYSICAL_ADDRESS pa; PUCHAR v; ULONG i;
        if (inL < FIELD_OFFSET(A_MEM, Data) || !MemOk(m->Phys, m->Len) || (code == IOCTL_A_MEMW && !m->Zero && inL < FIELD_OFFSET(A_MEM, Data) + m->Len) || (code == IOCTL_A_MEMR && outL < FIELD_OFFSET(A_MEM, Data) + m->Len)) st = STATUS_INVALID_PARAMETER;
        else { pa.QuadPart = (LONGLONG)m->Phys; v = (PUCHAR)MmMapIoSpace(pa, m->Len, MmNonCached);
            if (!v) st = STATUS_INSUFFICIENT_RESOURCES;
            else { if (code == IOCTL_A_MEMW) { if (m->Zero) for (i = 0; i < m->Len; i++) WRITE_REGISTER_UCHAR(v + i, 0); else for (i = 0; i < m->Len; i++) WRITE_REGISTER_UCHAR(v + i, m->Data[i]); info = 0; }
                   else { for (i = 0; i < m->Len; i++) m->Data[i] = READ_REGISTER_UCHAR(v + i); info = FIELD_OFFSET(A_MEM, Data) + m->Len; }
                   MmUnmapIoSpace(v, m->Len); } }
    } else if (code == IOCTL_A_ADI) {
        A_ADI *a = (A_ADI *)b; KIRQL old; ULONG v = 0;
        if (inL < sizeof(*a) || outL < sizeof(*a) || a->Reg >= 0x3000 || (a->Reg & 3) || !g_Adi || !g_AdiW) st = STATUS_INVALID_PARAMETER;
        else {
            KeRaiseIrql(DISPATCH_LEVEL, &old); a->Ok = 0;
            if (HwLock()) {
                if (AdiRd(a->Reg, &v)) {
                    a->Ok = 1;
                    if (a->Op) { ULONG n = a->Op == 1 ? a->Val : a->Op == 2 ? (v | a->Val) : (v & ~a->Val); a->Ok = AdiWr(a->Reg, n & 0xFFFF) ? 1 : 0; if (a->Ok) { KeStallExecutionProcessor(5); AdiRd(a->Reg, &v); } }
                }
                HwUnlock();
            }
            KeLowerIrql(old); a->Res = v; info = sizeof(*a);
        }
    } else if (code == IOCTL_A_RES) {
        if (outL < sizeof(A_PLAY)) st = STATUS_BUFFER_TOO_SMALL; else { RtlCopyMemory(b, &g_Last, sizeof(A_PLAY)); info = sizeof(A_PLAY); }
    } else st = STATUS_INVALID_DEVICE_REQUEST;
    ExReleaseFastMutex(&g_Lock);
    Irp->IoStatus.Status = st; Irp->IoStatus.Information = NT_SUCCESS(st) ? info : 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}
static VOID Unload(PDRIVER_OBJECT Drv)
{
    StreamStop(); if (g_Ring) { ExFreePool(g_Ring); g_Ring = NULL; }
    UNICODE_STRING l; ULONG i; UNREFERENCED_PARAMETER(Drv);
    RtlInitUnicodeString(&l, L"\\DosDevices\\WinsocAudio"); IoDeleteSymbolicLink(&l);
    if (g_Dev) IoDeleteDevice(g_Dev);
    if (g_Adi) MmUnmapIoSpace((PVOID)g_Adi, 0x1000); if (g_AdiW) MmUnmapIoSpace((PVOID)g_AdiW, 0x3000); if (g_Hwl) MmUnmapIoSpace((PVOID)g_Hwl, 0x1000);
    for (i = 0; i < NP; i++) if (g_Map[i]) MmUnmapIoSpace((PVOID)g_Map[i], 0x1000);
}
NTSTATUS DriverEntry(PDRIVER_OBJECT Drv, PUNICODE_STRING Reg)
{
    UNICODE_STRING n, l; NTSTATUS st; ULONG i; PHYSICAL_ADDRESS pa;
    UNREFERENCED_PARAMETER(Reg);
    ExInitializeFastMutex(&g_Lock);
    for (i = 0; i < NP; i++) { pa.QuadPart = (LONGLONG)g_Pages[i]; g_Map[i] = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE); }
    AdiMap();
    RtlInitUnicodeString(&n, L"\\Device\\WinsocAudio");
    st = IoCreateDevice(Drv, 0, &n, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &g_Dev);
    if (!NT_SUCCESS(st)) { Unload(Drv); return st; }
    RtlInitUnicodeString(&l, L"\\DosDevices\\WinsocAudio");
    st = IoCreateSymbolicLink(&l, &n);
    if (!NT_SUCCESS(st)) { Unload(Drv); return st; }
    Drv->MajorFunction[IRP_MJ_CREATE] = DispCreateClose; Drv->MajorFunction[IRP_MJ_CLOSE] = DispCreateClose;
    Drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispIoctl; Drv->DriverUnload = Unload;
    return STATUS_SUCCESS;
}
