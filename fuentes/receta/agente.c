/*
  WINSOC - sonido.exe v1: PRUEBA DEL PITIDO por los parlantes de la Tab A8.
  Camino directo sin el DSP de audio: I2S0 del procesador -> (pinmux IIS_INF3 = ap-iis0) -> 4 amplificadores Awinic.
  Pasos: relojes, I2C3, GPIO 51 (reset de los amplificadores), leer sus ID, pinmux, I2S0 48 kHz 16 bits,
  cargar la config de fabrica (aw882xx_pid_XXXX_acf.bin, perfil Music), encenderlos y sonar 3 tonos.
  Resultado: ventana + C:\Users\Public\Desktop\sonido_resultado.txt
*/
#include <windows.h>
#include <winioctl.h>
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;
LONG WINAPI RtlAdjustPrivilege(ULONG Privilege, BOOLEAN Enable, BOOLEAN Thread, PBOOLEAN Old);
void *memcpy(void *d, const void *s, size_t n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int v, size_t n) { u8 *a = d; while (n--) *a++ = (u8)v; return d; }

#define IOCTL_A_MMIO  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA10, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_I2C   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA11, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_PLAY  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA12, METHOD_IN_DIRECT, FILE_ANY_ACCESS)
#define IOCTL_A_RES   CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA13, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { ULONG Op, Width; ULONGLONG Phys; ULONG Val, Res; } A_MMIO;
typedef struct { ULONG Addr, WLen, RLen; LONG Ret; UCHAR W[32]; UCHAR R[32]; } A_I2C;
typedef struct { ULONG At; UCHAR Addr, Reg, Op, Pad; USHORT Val, Res; LONG Ret; } A_OP;
#define MAXOP 160
typedef struct { ULONG Frames, Rate, Lead; LONG Ret; ULONG Sts[8]; ULONG Under; ULONG DLo, DHi, Ticks, Freq; ULONG NOps; A_OP Ops[MAXOP]; } A_PLAY;

static HANDLE gCon, gDev = INVALID_HANDLE_VALUE;
static char gEx[262144]; static u32 gExN;
static HANDLE gExH = INVALID_HANDLE_VALUE;
static void ExFile(const char *b, int n)
{
    DWORD w;
    if (gExH == INVALID_HANDLE_VALUE) { CreateDirectoryA("C:\\winsoc_diag", NULL);
        gExH = CreateFileA("C:\\winsoc_diag\\sonido_examen.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL); }
    if (gExH != INVALID_HANDLE_VALUE) { WriteFile(gExH, b, n, &w, NULL); FlushFileBuffers(gExH); }
}
static void Ex(const char *fmt, ...)
{
    char b[600]; int n; va_list ap;
    va_start(ap, fmt); n = wvsprintfA(b, fmt, ap); va_end(ap);
    b[n++] = '\r'; b[n++] = '\n';
    if (gExN + n < sizeof(gEx)) { memcpy(gEx + gExN, b, n); gExN += n; }
    ExFile(b, n);
}
static char gTxt[32768]; static u32 gTxtN; static char gDir[MAX_PATH];
static void Log(WORD col, const char *fmt, ...)
{
    char b[400]; DWORD w; int n; va_list ap;
    va_start(ap, fmt); n = wvsprintfA(b, fmt, ap); va_end(ap);
    b[n++] = '\r'; b[n++] = '\n';
    SetConsoleTextAttribute(gCon, col); WriteConsoleA(gCon, b, n, &w, NULL); SetConsoleTextAttribute(gCon, 7);
    if (gTxtN + n < sizeof(gTxt)) { memcpy(gTxt + gTxtN, b, n); gTxtN += n; }
    if (gExN + n < sizeof(gEx)) { memcpy(gEx + gExN, b, n); gExN += n; }
    ExFile(b, n);
}
#define OK 10
#define BAD 12
#define WARN 14
#define INFO 7
#define TITLE 11
static u32 Mm(u32 op, u32 w, u64 p, u32 v) { A_MMIO m; DWORD r; m.Op = op; m.Width = w; m.Phys = p; m.Val = v; m.Res = 0xDEADDEAD;
    if (!DeviceIoControl(gDev, IOCTL_A_MMIO, &m, sizeof(m), &m, sizeof(m), &r, NULL)) return 0xFFFFFFFF; return m.Res; }
static u32 R32(u64 p) { return Mm(0, 4, p, 0); }
static void W32(u64 p, u32 v) { Mm(1, 4, p, v); }
static int I2c(u32 addr, const u8 *w, u32 wl, u8 *r, u32 rl)
{
    A_I2C c; DWORD n; memset(&c, 0, sizeof(c)); c.Addr = addr; c.WLen = wl; c.RLen = rl; if (wl) memcpy(c.W, w, wl);
    if (!DeviceIoControl(gDev, IOCTL_A_I2C, &c, sizeof(c), &c, sizeof(c), &n, NULL)) return -90;
    if (rl && !c.Ret) memcpy(r, c.R, rl);
    return c.Ret;
}
static int AwRd(u32 a, u8 reg, u16 *v) { u8 b[2]; int e = I2c(a, &reg, 1, b, 2); if (!e) *v = (u16)((b[0] << 8) | b[1]); return e; }
static int AwWr(u32 a, u8 reg, u16 v) { u8 b[3] = { reg, (u8)(v >> 8), (u8)v }; return I2c(a, b, 3, NULL, 0); }

// ---------------------------------------------------------------- direcciones
#define APB_EB      0x71000000ULL
#define APB_SET     0x71001000ULL
#define APB_CLR     0x71002000ULL
#define CLK_I2C3    0x20200040ULL
#define CLK_IIS0    0x20200058ULL
#define I2C_B       0x70600000ULL
#define IIS_B       0x70C00000ULL
#define PIN_GCTL3   0x3245000CULL
#define GPIO_B      0x32070000ULL

static void Dump(const char *name, u64 base, u32 bytes)
{
    u32 o;
    Ex("--- %s (%08X, %u bytes)", name, (u32)base, bytes);
    for (o = 0; o < bytes; o += 16) {
        char l[80]; int n = 0; u32 k;
        n += wsprintfA(l + n, "%08X:", (u32)(base + o));
        for (k = o; k < o + 16 && k < bytes; k += 4) n += wsprintfA(l + n, " %08X", R32(base + k));
        Ex("%s", l);
    }
}
static void DumpAll(const char *when)
{
    Ex("===================== VOLCADO %s =====================", when);
    Dump("AP APB eb/rst", 0x71000000ULL, 0x8);
    Dump("AP CLK i2c0..iis2", 0x20200034ULL, 0x30);
    { u32 eb = R32(APB_EB);   // leer un bloque con su reloj apagado = error de bus (pantallazo 0x124)
      if (eb & (1u << 1)) { Dump("I2S0 CLKD..CTRL5 (sin TXD)", 0x70C00004ULL, 0x3C); Dump("I2S0 CLKM/CLKN", 0x70C00050ULL, 0x10); }
      else Ex("--- I2S0: reloj apagado (eb bit1=0), no se lee");
      if (eb & (1u << 12)) Dump("I2C3", 0x70600000ULL, 0x30); else Ex("--- I2C3: reloj apagado (eb bit12=0), no se lee"); }
    Dump("PINCTRL global (0-12)", 0x32450000ULL, 0x34);
    Dump("PINCTRL comunes (165)", 0x32450034ULL, 165 * 4);
    Dump("PINCTRL misc (165)", 0x32450434ULL, 165 * 4);
    Dump("GPIO banco 3 (GPIO 48-63)", 0x32070000ULL + 0x180, 0x30);
}
static void DumpAmp(u32 a)
{
    u32 r0; u16 v[8]; int k;
    Ex("--- amplificador 0x%02X registros 0x00-0x7F", a);
    for (r0 = 0; r0 < 0x80; r0 += 8) {
        for (k = 0; k < 8; k++) { v[k] = 0xEEEE; AwRd(a, (u8)(r0 + k), &v[k]); }
        Ex("%02X: %04X %04X %04X %04X %04X %04X %04X %04X", r0, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
    }
}
static u8 *ReadFileAll(const char *name, u32 *len)
{
    char p[MAX_PATH + 64]; HANDLE h; DWORD sz, r; u8 *b;
    wsprintfA(p, "%s%s", gDir, name);
    h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    sz = GetFileSize(h, NULL); b = (u8 *)VirtualAlloc(NULL, sz + 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!b || !ReadFile(h, b, sz, &r, NULL)) { CloseHandle(h); return NULL; }
    CloseHandle(h); *len = sz; return b;
}
// ACF: tabla de 64 bytes por entrada en a_hdr_offset; data_type 4 = registros con cabecera de 60 bytes; perfil 0 = Music
static int AcfProfile(const u8 *f, u32 n, u32 devIdx, const u8 **regs, u32 *cnt)
{
    u32 num = *(u32 *)(f + 56), off = *(u32 *)(f + 60), i;
    if (n < 80 || *(u32 *)f != 0x0A15F908) return -1;
    for (i = 0; i < num; i++) {
        const u8 *e = f + off + i * 64;
        u16 idx = *(u16 *)(e + 20), prof = *(u16 *)(e + 26); u32 dt = *(u32 *)(e + 28), ds = *(u32 *)(e + 32), dof = *(u32 *)(e + 36);
        if (idx == devIdx && prof == 0 && dt == 4 && dof + ds <= n && ds > 60) { *regs = f + dof + 60; *cnt = (ds - 60) / 4; return 0; }
    }
    return -2;
}

// tono por oscilador recursivo (sin libreria de matematicas)
static void Tone(u32 *buf, u32 start, u32 n, int hz)
{
    double w = 2.0 * 3.14159265358979 * hz / 48000.0, w2 = w * w;
    double c = 1.0 - w2 / 2.0 + w2 * w2 / 24.0 - w2 * w2 * w2 / 720.0;
    double y1 = (w - w * w2 / 6.0 + w * w2 * w2 / 120.0) * 8000.0, y0 = 0.0, y; u32 i;
    for (i = 0; i < n; i++) {
        short v = (short)y0; u32 fade = i < 480 ? i : (n - i < 480 ? n - i : 480);
        v = (short)((int)v * (int)fade / 480);
        buf[start + i] = ((u32)(u16)v << 16) | (u16)v;
        y = 2.0 * c * y1 - y0; y0 = y1; y1 = y;
    }
}

static const u32 addr[4] = { 0x34, 0x35, 0x36, 0x37 };
static A_PLAY gPl; static u32 gBuf[120000];
static void Op(u32 at, u32 a, u32 reg, u32 opr, u32 val) { A_OP *p; if (gPl.NOps >= MAXOP) return; p = &gPl.Ops[gPl.NOps++]; p->At = at; p->Addr = (u8)a; p->Reg = (u8)reg; p->Op = (u8)opr; p->Val = (u16)val; p->Res = 0xEEEE; p->Ret = 99; }
static void ReadAll(const int *ids, u32 at) { u32 i; for (i = 0; i < 4; i++) if (ids[i] >= 0) Op(at, addr[i], 0x01, 1, 0); }

// =====================================================================================
// AGENTE: lee ordenes de <ruta>\cmd.txt (primera linea "#N"), las ejecuta y escribe <ruta>\res.txt
// Numeros en HEX salvo los milisegundos/Hz/rate (decimal).
// =====================================================================================
static char gOut[200000]; static u32 gOutN;
static void OutRaw(const char *t)
{
    u32 n = lstrlenA(t); if (gOutN + n + 2 >= sizeof(gOut)) n = sizeof(gOut) - gOutN - 3; if ((int)n < 0) return;
    memcpy(gOut + gOutN, t, n); gOutN += n; gOut[gOutN++] = '\r'; gOut[gOutN++] = '\n';
}
static void Out(const char *fmt, ...)
{
    char b[1100]; int n; va_list a; va_start(a, fmt); n = wvsprintfA(b, fmt, a); va_end(a);
    if (gOutN + n + 2 < sizeof(gOut)) { memcpy(gOut + gOutN, b, n); gOutN += n; gOut[gOutN++] = '\r'; gOut[gOutN++] = '\n'; }
}
static u32 Hex(const char **p) { u32 v = 0; const char *s = *p; while (*s == ' ' || *s == '\t') s++; if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    for (;; s++) { char c = *s; if (c >= '0' && c <= '9') v = v * 16 + (c - '0'); else if (c >= 'a' && c <= 'f') v = v * 16 + (c - 'a' + 10); else if (c >= 'A' && c <= 'F') v = v * 16 + (c - 'A' + 10); else break; }
    *p = s; return v; }
static u32 Dec(const char **p) { u32 v = 0; const char *s = *p; while (*s == ' ' || *s == '\t') s++; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); *p = s; return v; }
static int Has(const char **p) { const char *s = *p; while (*s == ' ' || *s == '\t') s++; *p = s; return *s && *s != '\r' && *s != '\n'; }
static int Word(const char **p, const char *w) { const char *s = *p; int n = lstrlenA(w); int i;
    for (i = 0; i < n; i++) if ((s[i] | 0x20) != (w[i] | 0x20)) return 0;
    if (s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != '\r' && s[n] != '\n') return 0; *p = s + n; return 1; }
static int strstrA_end(const char *c) { const char *s = c; while (*s) { if ((s == c || s[-1] == '\n') && s[0] == 'F' && s[1] == 'I' && s[2] == 'N') return 1; s++; } return 0; }
static int gRestart = 0;
static int gIds[4] = { -1, -1, -1, -1 }; static u16 gR04[4] = { 0xBF43, 0xBF43, 0xBF43, 0xBF43 };
static u32 gRate = 48000;
#define IOCTL_A_MEMW  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA14, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_A_MEMR  CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA15, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { ULONGLONG Phys; ULONG Len; ULONG Zero; UCHAR Data[65536]; } A_MEM;
static A_MEM gMem;
static int MemIo(u32 wr, u64 p, u32 n, u32 zero, const u8 *src)
{
    DWORD r; gMem.Phys = p; gMem.Len = n; gMem.Zero = zero; if (wr && !zero) memcpy(gMem.Data, src, n);
    if (!DeviceIoControl(gDev, wr ? IOCTL_A_MEMW : IOCTL_A_MEMR, &gMem, (wr && !zero) ? 16 + n : 16, &gMem, wr ? 0 : 16 + n, &r, NULL)) return (int)GetLastError();
    return 0;
} static char gRuta[MAX_PATH];
static void RunCmd(const char *c)
{
    STARTUPINFOA si; PROCESS_INFORMATION pi; static char line[1200], tmp[MAX_PATH]; u8 *t; u32 n;
    static u32 seq; GetTempPathA(MAX_PATH, tmp); wsprintfA(tmp + lstrlenA(tmp), "agrun_%u_%u.txt", GetTickCount() & 0xFFFF, ++seq);
    wsprintfA(line, "cmd.exe /c %s > \"%s\" 2>&1", c, tmp);
    memset(&si, 0, sizeof(si)); si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = 0;
    if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { Out("ERR RUN %u", GetLastError()); return; }
    WaitForSingleObject(pi.hProcess, 60000); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    { HANDLE h = CreateFileA(tmp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); DWORD got = 0; static char b[16384];
      if (h != INVALID_HANDLE_VALUE) { ReadFile(h, b, sizeof(b) - 1, &got, NULL); CloseHandle(h); } b[got] = 0; Out("RUN %.900s", c); OutRaw(b); DeleteFileA(tmp); }
    (void)t; (void)n;
}

static void DoInit(void)
{
    u32 v, src, i; int e; u16 id;
    W32(APB_SET, (1u << 12) | (1u << 1)); Sleep(1);
    if ((R32(APB_EB) & 0x1002) != 0x1002) { Out("ERR reloj I2C3/I2S0 no prendio (eb %08X)", R32(APB_EB)); return; }
    W32(APB_SET + 4, 1u << 11); Sleep(1); W32(APB_CLR + 4, 1u << 11);
    v = R32(CLK_I2C3);
    { static const u32 par[4] = { 26000000, 48000000, 51200000, 153600000 }; src = par[v & 3] / (((v >> 8) & 7) + 1); }
    { u32 dvd = src / (4 * 400000) - 1, hi = ((dvd << 1) * 2) / 5, lo = ((dvd << 1) * 3) / 5;
      W32(I2C_B + 0x00, 1u << 8); W32(I2C_B + 0x00, R32(I2C_B) | (15u << 16) | (4u << 12));
      W32(I2C_B + 0x20, ((hi & 0xFFFF) << 16) | (lo & 0xFFFF)); W32(I2C_B + 0x24, (hi & 0xFFFF0000) | ((lo & 0xFFFF0000) >> 16));
      W32(I2C_B + 0x28, (6 * src) / 10000000); W32(I2C_B + 0x2C, 1);
      W32(I2C_B + 0x14, R32(I2C_B + 0x14) & ~(1u << 2)); W32(I2C_B + 0x00, R32(I2C_B) | (1u << 2) | (1u << 1) | (1u << 21) | (1u << 22)); }
    { u64 b = GPIO_B + (51 / 16) * 0x80; u32 bit = 1u << (51 % 16);
      Mm(2, 4, b + 4, bit); Mm(2, 4, b + 8, bit); Mm(3, 4, b, bit); Sleep(2); Mm(2, 4, b, bit); Sleep(5); }
    for (i = 0; i < 4; i++) { id = 0; e = AwRd(addr[i], 0x00, &id); gIds[i] = e ? -1 : id; Out("ampli %02X: %s %04X", addr[i], e ? "NO" : "ID", e ? (u32)-e : id); }
    v = R32(PIN_GCTL3); W32(PIN_GCTL3, v & ~(15u << 6));                  // INF1 = ap_iis0
    W32(CLK_IIS0, (R32(CLK_IIS0) & ~0x703u) | 2);
    W32(IIS_B + 0x08, 0); W32(IIS_B + 0x40, 0); W32(IIS_B + 0x04, 49); W32(IIS_B + 0x38, (12u << 8) | 20);
    W32(IIS_B + 0x08, (1u << 4) | (2u << 6) | (1u << 8)); W32(IIS_B + 0x08, R32(IIS_B + 0x08) | (1u << 14));
    Out("INIT ok: PINMUX %08X I2S CTRL0 %08X CLKD %08X CLK %08X", R32(PIN_GCTL3), R32(IIS_B + 8), R32(IIS_B + 4), R32(CLK_IIS0));
}
static void DoAcf(void)
{
    u32 i, k, cnt, n; const u8 *rg; u8 *f; char fn[40];
    for (i = 0; i < 4; i++) {
        if (gIds[i] < 0) continue;
        wsprintfA(fn, "aw882xx_pid_%04x_acf.bin", gIds[i]);
        f = ReadFileAll(fn, &n);
        if (!f || AcfProfile(f, n, i, &rg, &cnt)) { Out("ERR %02X: no pude leer %s", addr[i], fn); continue; }
        for (k = 0; k < cnt; k++) { u8 reg = rg[4 * k]; u16 val = (u16)(rg[4 * k + 2] | (rg[4 * k + 3] << 8)); if (reg == 0x04) { val |= 0x0103; gR04[i] = val; } AwWr(addr[i], reg, val); }
        Out("ACF %02X: %u registros, SYSCTRL %04X", addr[i], cnt, gR04[i]);
    }
}
static void DoPlay(u32 ms, u32 hz, u32 rate)
{
    DWORD r; u32 k, fr;
    if (!rate) rate = gRate;
    fr = (u32)((unsigned long long)ms * rate / 1000); if (fr > 120000) fr = 120000;
    memset(gBuf, 0, sizeof(gBuf));
    if (hz) Tone(gBuf, 0, fr, (int)hz);
    gPl.Frames = fr; gPl.Rate = rate; gPl.Lead = 30;
    for (k = 0; k < gPl.NOps; k++) gPl.Ops[k].At = (u32)((unsigned long long)gPl.Ops[k].At * rate / 1000);
    if (!DeviceIoControl(gDev, IOCTL_A_PLAY, &gPl, sizeof(gPl), gBuf, fr * 4, &r, NULL) || !DeviceIoControl(gDev, IOCTL_A_RES, NULL, 0, &gPl, sizeof(gPl), &r, NULL)) { Out("ERR play %u", GetLastError()); gPl.NOps = 0; return; }
    Out("PLAY %u ms %u Hz: atrasos %u, I2S INT_RAW %08X STS1-4 %08X %08X %08X %08X", ms, hz, gPl.Under, gPl.Sts[2], gPl.Sts[4], gPl.Sts[5], gPl.Sts[6], gPl.Sts[7]);
    for (k = 0; k < gPl.NOps; k++) { A_OP *p = &gPl.Ops[k];
        if (p->Op) Out("  t=%4u ms %02X[%02X] = %04X%s", (u32)((unsigned long long)p->At * 1000 / rate), p->Addr, p->Reg, p->Res, p->Ret ? " ERR" : "");
        else Out("  t=%4u ms %02X[%02X] <- %04X%s", (u32)((unsigned long long)p->At * 1000 / rate), p->Addr, p->Reg, p->Val, p->Ret ? " ERR" : ""); }
    gPl.NOps = 0;
}
static void RunLine(const char *s)
{
    const char *p = s; u32 a, b, c, i;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p || *p == '#' || *p == ';' || *p == '\r' || *p == '\n') return;
    if (p[0] == 'F' && p[1] == 'I' && p[2] == 'N') return;
    if (Word(&p, "R")) { a = Hex(&p); b = Has(&p) ? Hex(&p) : 1; if (b > 64) b = 64; for (i = 0; i < b; i++) Out("R %08X = %08X", a + 4 * i, R32(a + 4 * i)); }
    else if (Word(&p, "WO")) { a = Hex(&p); b = Hex(&p); Mm(2, 4, a, b); Out("WO %08X |= %08X (lee %08X)", a, b, R32(a)); }
    else if (Word(&p, "WA")) { a = Hex(&p); b = Hex(&p); Mm(3, 4, a, b); Out("WA %08X &= ~%08X (lee %08X)", a, b, R32(a)); }
    else if (Word(&p, "W")) { a = Hex(&p); b = Hex(&p); W32(a, b); Out("W %08X <- %08X (lee %08X)", a, b, R32(a)); }
    else if (Word(&p, "AR") || Word(&p, "AW") || Word(&p, "AO") || Word(&p, "AA")) {   // PMIC SC2730 por ADI: AR reg [n] | AW reg val | AO reg bits | AA reg bits
        struct { u32 Op, Reg, Val, Res; int Ok; } q; DWORD r; u32 op = p[-1] == 'R' ? 0 : p[-1] == 'W' ? 1 : p[-1] == 'O' ? 2 : 3, n2;
        a = Hex(&p); b = Has(&p) ? Hex(&p) : 1; n2 = op ? 1 : (b > 64 ? 64 : b);
        for (i = 0; i < n2; i++) { q.Op = op; q.Reg = a + i * 4; q.Val = b; q.Res = 0xEEEE; q.Ok = 0;
            if (!DeviceIoControl(gDev, CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA19, METHOD_BUFFERED, FILE_ANY_ACCESS), &q, sizeof(q), &q, sizeof(q), &r, NULL)) { Out("ERR ADI %u", GetLastError()); break; }
            if (op) Out("A %04X %s %04X -> %04X%s", a, op == 1 ? "=" : op == 2 ? "|=" : "&=~", b, q.Res, q.Ok ? "" : " FALLO"); else Out("A %04X = %04X%s", q.Reg, q.Res, q.Ok ? "" : " FALLO"); }
    }
    else if (Word(&p, "IR")) { u16 v; a = Hex(&p); b = Hex(&p); c = Has(&p) ? Hex(&p) : 1; for (i = 0; i < c && i < 128; i++) { v = 0xEEEE; int e = AwRd(a, (u8)(b + i), &v); Out("I %02X[%02X] = %04X%s", a, b + i, v, e ? " ERR" : ""); } }
    else if (Word(&p, "IW")) { a = Hex(&p); b = Hex(&p); c = Hex(&p); Out("I %02X[%02X] <- %04X%s", a, b, c, AwWr(a, (u8)b, (u16)c) ? " ERR" : ""); }
    else if (Word(&p, "INIT")) DoInit();
    else if (Word(&p, "ACF")) DoAcf();
    else if (Word(&p, "SLEEP")) { a = Dec(&p); Sleep(a); Out("SLEEP %u", a); }
    else if (Word(&p, "OP")) { a = Dec(&p); b = Hex(&p); c = Hex(&p); i = Hex(&p); Op(a, b, c, 0, i); }
    else if (Word(&p, "OPR")) { a = Dec(&p); b = Hex(&p); c = Hex(&p); Op(a, b, c, 1, 0); }
    else if (Word(&p, "PLAY")) { a = Dec(&p); b = Has(&p) ? Dec(&p) : 0; c = Has(&p) ? Dec(&p) : 0; DoPlay(a, b, c); }
    else if (Word(&p, "RUN")) { while (*p == ' ') p++; { static char c[1000]; int i2 = 0; while (*p && *p != '\r' && *p != '\n' && i2 < 999) c[i2++] = *p++; c[i2] = 0; RunCmd(c); } }
    else if (Word(&p, "CLOSE")) { if (gDev != INVALID_HANDLE_VALUE) CloseHandle(gDev); gDev = INVALID_HANDLE_VALUE; Out("driver cerrado"); }
    else if (Word(&p, "REOPEN")) { gDev = CreateFileA("\\\\.\\WinsocAudio", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL); Out("driver %s (%u)", gDev == INVALID_HANDLE_VALUE ? "NO abre" : "abierto", GetLastError()); }
    else if (Word(&p, "RESTART")) { static char c[1200]; wsprintfA(c, "timeout /t 2 >nul & copy /y \"%s\\agente.exe\" \"%sagente.exe\" & start \"\" \"%sagente.exe\"", gRuta, gDir, gDir);
        { STARTUPINFOA si; PROCESS_INFORMATION pi; static char line[1400]; wsprintfA(line, "cmd.exe /c %s", c); memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
          if (CreateProcessA(NULL, line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { gRestart = 1; Out("reiniciando agente"); } else Out("ERR RESTART %u", GetLastError()); } }
    else if (Word(&p, "MEMR")) { a = Hex(&p); b = Has(&p) ? Hex(&p) : 64; if (b > 1024) b = 1024; c = MemIo(0, a, b, 0, NULL);
        if (c) Out("ERR MEMR %u", c); else for (i = 0; i < b; i += 16) { u32 *w = (u32 *)(gMem.Data + i); Out("M %08X: %08X %08X %08X %08X", a + i, w[0], w[1], w[2], w[3]); } }
    else if (Word(&p, "MEMW")) { u32 v[64], k = 0; a = Hex(&p); while (Has(&p) && k < 64) v[k++] = Hex(&p); c = MemIo(1, a, k * 4, 0, (const u8 *)v); Out("MEMW %08X %u palabras%s", a, k, c ? " ERR" : ""); }
    else if (Word(&p, "MEMZ")) { a = Hex(&p); b = Hex(&p); for (i = 0; i < b; ) { u32 n2 = b - i > 65536 ? 65536 : b - i; c = MemIo(1, a + i, n2, 1, NULL); if (c) { Out("ERR MEMZ %u en %08X", c, a + i); break; } i += n2; } Out("MEMZ %08X %X ok", a, b); }
    else if (Word(&p, "LOADBIN")) {   // LOADBIN <hexaddr> <archivo en la carpeta compartida>
        static char fn[MAX_PATH]; u8 *f; u32 n, off = 0, sum = 0; a = Hex(&p); while (*p == ' ') p++; { int k = 0; while (*p && *p != '\r' && *p != '\n' && k < 200) fn[k++] = *p++; fn[k] = 0; }
        { static char full[MAX_PATH]; HANDLE h; DWORD got; wsprintfA(full, "%s\\%s", gRuta, fn); h = CreateFileA(full, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
          if (h == INVALID_HANDLE_VALUE) { Out("ERR no abre %s (%u)", full, GetLastError()); goto lbend; }
          n = GetFileSize(h, NULL); f = (u8 *)VirtualAlloc(NULL, n + 16, MEM_COMMIT, PAGE_READWRITE); ReadFile(h, f, n, &got, NULL); CloseHandle(h);
          for (off = 0; off < n; ) { u32 n2 = n - off > 65536 ? 65536 : n - off; c = MemIo(1, a + off, n2, 0, f + off); if (c) { Out("ERR LOADBIN %u en %08X", c, a + off); break; } off += n2; }
          for (i = 0; i < n; i++) sum += f[i];
          VirtualFree(f, 0, MEM_RELEASE); Out("LOADBIN %s -> %08X: %u bytes, suma %08X", fn, a, off, sum); }
        lbend:; }
    else if (Word(&p, "VPLAY")) {   // VPLAY ms hz : alimenta el FIFO AP01 del VBC (el DSP lo lleva a los parlantes)
        DWORD r; u32 k, fr; a = Dec(&p); b = Has(&p) ? Dec(&p) : 440; fr = a * 48; if (fr > 120000) fr = 120000;
        memset(gBuf, 0, sizeof(gBuf)); if (b) Tone(gBuf, 0, fr, (int)b);
        gPl.Frames = fr; gPl.Rate = 48000; gPl.Lead = 999;
        for (k = 0; k < gPl.NOps; k++) gPl.Ops[k].At = gPl.Ops[k].At * 48;
        if (!DeviceIoControl(gDev, IOCTL_A_PLAY, &gPl, sizeof(gPl), gBuf, fr * 4, &r, NULL) || !DeviceIoControl(gDev, IOCTL_A_RES, NULL, 0, &gPl, sizeof(gPl), &r, NULL)) Out("ERR VPLAY %u", GetLastError());
        else { Out("VPLAY %u ms: escritos %u, atascos %u, %u ms reales; STS0 %08X STS1 %08X EN %08X CTRL %08X", a, gPl.DLo, gPl.Under, gPl.Freq ? (u32)((u64)gPl.Ticks * 1000 / gPl.Freq) : 0, gPl.Sts[0], gPl.Sts[1], gPl.Sts[2], gPl.Sts[3]);
               for (k = 0; k < gPl.NOps; k++) { A_OP *q = &gPl.Ops[k]; Out("  t=%4u ms %02X[%02X] %s %04X%s", q->At / 48, q->Addr, q->Reg, q->Op ? "=" : "<-", q->Op ? q->Res : q->Val, q->Ret ? " ERR" : ""); } }
        gPl.NOps = 0; }
    else if (Word(&p, "RATE")) { gRate = Dec(&p); Out("RATE %u", gRate); }
    else Out("?? %s", s);
}
void __stdcall Inicio(void)
{
    static char ruta[MAX_PATH], f1[MAX_PATH + 16], f2[MAX_PATH + 16], f3[MAX_PATH + 16]; char *p; static __declspec(align(4096)) char cmd[65536]; u32 last = 0xFFFFFFFF, n; DWORD r;
    AllocConsole(); gCon = GetStdHandle(STD_OUTPUT_HANDLE); SetConsoleTitleA("WINSOC - agente de sonido (no cerrar)");
    GetModuleFileNameA(NULL, gDir, MAX_PATH); p = gDir + lstrlenA(gDir); while (p > gDir && p[-1] != '\\') p--; *p = 0;
    { BOOLEAN old; RtlAdjustPrivilege(10, TRUE, FALSE, &old); }
    gDev = CreateFileA("\\\\.\\WinsocAudio", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (gDev == INVALID_HANDLE_VALUE) { Log(BAD, "No pude abrir WinsocAudioHw (error %u)", GetLastError()); Sleep(INFINITE); }
    {   // modo receta local: agente.exe /receta archivo.txt  -> corre las ordenes, escribe receta_log.txt y termina
        const char *cl = GetCommandLineA(), *q = cl; while (*q) { if (q[0] == '/' && q[1] == 'r' && q[2] == 'e' && q[3] == 'c') break; q++; }
        if (*q) { u8 *t; char *line; static char rf[MAX_PATH]; q += 7; while (*q == ' ') q++;
            lstrcpyA(gRuta, gDir); p = gRuta + lstrlenA(gRuta); if (p > gRuta && p[-1] == '\\') p[-1] = 0;
            wsprintfA(rf, "%s", q); t = ReadFileAll(rf, &n);
            gOutN = 0; Out("receta %s", rf);
            if (t) { t[n] = 0; line = (char *)t; while (*line) { char *e = line; char sv; while (*e && *e != '\n') e++; sv = *e; *e = 0; RunLine(line); *e = sv; line = *e ? e + 1 : e; } }
            else Out("ERR no encuentro %s", rf);
            { static char lg[MAX_PATH]; HANDLE h; wsprintfA(lg, "%sreceta_log.txt", gDir); h = CreateFileA(lg, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); if (h != INVALID_HANDLE_VALUE) { WriteFile(h, gOut, gOutN, &r, NULL); CloseHandle(h); } }
            ExitProcess(0); }
    }
    { u8 *t = ReadFileAll("agente_ruta.txt", &n); lstrcpyA(ruta, gDir);
      if (t && n) { u32 i; for (i = 0; i < n && i < MAX_PATH - 1 && t[i] != '\r' && t[i] != '\n'; i++) ruta[i] = t[i]; ruta[i] = 0; } }
    p = ruta + lstrlenA(ruta); if (p > ruta && p[-1] == '\\') p[-1] = 0;
    lstrcpyA(gRuta, ruta);
    wsprintfA(f1, "%s\\cmd.txt", ruta); wsprintfA(f2, "%s\\res.tmp", ruta); wsprintfA(f3, "%s\\res.txt", ruta);
    Log(TITLE, "WINSOC agente de sonido v3 - Claude manda ordenes por %s", ruta);
    Log(INFO, "Deja esta ventana abierta. Para salir, cierrala.");
    { HANDLE h; char b[200]; int k = wsprintfA(b, "agente vivo, esperando #N nuevo\r\n");
      h = CreateFileA(f3, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
      if (h == INVALID_HANDLE_VALUE) Log(BAD, "NO puedo escribir en %s (error %u). Revisa la carpeta compartida.", ruta, GetLastError());
      else { WriteFile(h, b, k, &r, NULL); CloseHandle(h); Log(OK, "Conectado a la carpeta. Listo."); } }
    {   // no repetir la ultima orden que ya estaba en la carpeta (eso tumbo Windows)
        HANDLE h = CreateFileA(f1, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) { DWORD got = 0; ReadFile(h, cmd, 64, &got, NULL); CloseHandle(h); cmd[got] = 0; if (cmd[0] == '#') { const char *q = cmd + 1; last = Dec(&q); } }
    }
    for (;;) {
        HANDLE h = CreateFileA(f1, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, NULL);   // sin cache: si no, a veces no ve la orden nueva
        if (h != INVALID_HANDLE_VALUE) {
            DWORD got = 0; if (!ReadFile(h, cmd, sizeof(cmd) - 4096, &got, NULL)) got = 0; CloseHandle(h); cmd[got] = 0;
            if (cmd[0] == '#') {
                const char *q = cmd + 1; u32 num = Dec(&q);
                if (num != last && strstrA_end(cmd)) {
                    char *line = cmd; last = num; gOutN = 0; gPl.NOps = 0;
                    Out("#%u", num);
                    Log(INFO, "orden #%u ...", num);
                    while (*line) { char *e = line; char sv; while (*e && *e != '\n') e++; sv = *e; *e = 0; if (line != cmd) RunLine(line); *e = sv; line = *e ? e + 1 : e; }
                    Out("FIN #%u", num);
                    h = CreateFileA(f2, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
                    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, gOut, gOutN, &r, NULL); CloseHandle(h); MoveFileExA(f2, f3, MOVEFILE_REPLACE_EXISTING); }
                    Log(OK, "orden #%u lista", num);
                    if (gRestart) ExitProcess(0);
                }
            }
        }
        Sleep(400);
    }
}
