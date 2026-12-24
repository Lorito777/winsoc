/*
  WINSOC - wifi.exe v1 (HITO 5): conectar el WiFi de la tablet desde Windows y probar internet.

  Hace lo mismo que la PRUEBA WIFI del UEFI (hitos 1-4, probados) pero desde Windows, usando
  WinsocWifiHw.sys para tocar el hardware, y sigue:
    5a) conectarse a la red de wifi_config.txt (WPA2-PSK, el 4-way handshake lo hace este programa)
    5b) DHCP (pedir direccion IP al router)
    5c) ping a 8.8.8.8 y una consulta DNS (prueba real de internet)
  La clave NUNCA se muestra ni se guarda en el resultado.
  Resultado: ventana + C:\Users\Public\Desktop\wifi_resultado.txt
*/
#include <windows.h>
#include <winioctl.h>
#include "wpa.h"
BOOLEAN WINAPI SystemFunction036(PVOID RandomBuffer, ULONG RandomBufferLength);
LONG WINAPI RtlAdjustPrivilege(ULONG Privilege, BOOLEAN Enable, BOOLEAN Thread, PBOOLEAN Old);

#include "radio_ini.h"      // la calibracion sale de los .ini de ESTA tablet, no del programa
static u8 gRadio1[2][RI_S1], gRadio2[2][RI_S2], gRadio3[2][RI_S3], gRadioPs[176], gRadioRf[RI_RF]; static u32 gRadio3N[2]; static int gRadioBt;

// ---------------------------------------------------------------- mini runtime
void *memcpy(void *d, const void *s, size_t n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int v, size_t n) { u8 *a = d; while (n--) *a++ = (u8)v; return d; }
int memcmp(const void *x, const void *y, size_t n) { const u8 *a = x, *b = y; while (n--) { if (*a != *b) return *a - *b; a++; b++; } return 0; }
static u32 slen(const char *s) { u32 n = 0; while (s[n]) n++; return n; }
static u16 be16(const u8 *p) { return (u16)((p[0] << 8) | p[1]); }
static void pbe16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static u32 rd32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static void wr32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static void wr16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }

static HANDLE gCon, gDev = INVALID_HANDLE_VALUE;
static char gTxt[65536]; static u32 gTxtN;
static LARGE_INTEGER gQf;
#define C_OK   0x0A
#define C_BAD  0x0C
#define C_WARN 0x0E
#define C_INFO 0x07
#define C_TITLE 0x0B
#ifdef WIFID
static void LogFile(const char *b, int n);
#endif
static void Log(WORD col, const char *fmt, ...)
{
    char b[1100]; DWORD w; int n; va_list ap;           // wvsprintfA escribe hasta 1024
    va_start(ap, fmt); n = wvsprintfA(b, fmt, ap); va_end(ap);
    b[n++] = '\r'; b[n++] = '\n'; b[n] = 0;
#ifdef WIFID
    (void)col; LogFile(b, n); (void)w;
#else
    SetConsoleTextAttribute(gCon, col); WriteConsoleA(gCon, b, n, &w, NULL); SetConsoleTextAttribute(gCon, C_INFO);
#endif
    if (gTxtN + n < sizeof(gTxt)) { memcpy(gTxt + gTxtN, b, n); gTxtN += n; }
}
static void SaveLog(void)
{
    DWORD w; HANDLE h = CreateFileA("C:\\Users\\Public\\Desktop\\wifi_resultado.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, gTxt, gTxtN, &w, NULL); CloseHandle(h); }
}
static void Us(u32 us) { LARGE_INTEGER a, b; QueryPerformanceCounter(&a); do QueryPerformanceCounter(&b); while ((u64)(b.QuadPart - a.QuadPart) * 1000000ULL / (u64)gQf.QuadPart < us); }
#ifdef WIFID
static void Ms(u32 ms) { Sleep(ms ? ms : 1); }
#else
static void Ms(u32 ms) { if (ms >= 20) Sleep(ms); else Us(ms * 1000); }
#endif
static u32 Now(void) { LARGE_INTEGER a; QueryPerformanceCounter(&a); return (u32)((u64)a.QuadPart * 1000ULL / (u64)gQf.QuadPart); }

// ---------------------------------------------------------------- driver WinsocWifiHw.sys
#define IOCTL_W_MMIO   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_PMIC   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_CMD    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_CMD53  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_VER    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x904, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_W_RXPOLL CTL_CODE(FILE_DEVICE_UNKNOWN, 0x905, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { ULONG Op, Width; ULONGLONG Phys; ULONG Val, Res; } W_MMIO;
typedef struct { ULONG Op, Reg, Mask, Val, Res, Ok; } W_PMIC;
typedef struct { ULONG Cmd, Arg, Rsp, Resp; LONG Ret; } W_CMD;
#define W53_HDR 32
#define WF_BLK  840
static u8 gIo[W53_HDR + 16 * WF_BLK];
static u32 gLastInt;

static u32 Mmio(u32 op, u32 width, u64 phys, u32 val)
{
    W_MMIO m; DWORD r;
    m.Op = op; m.Width = width; m.Phys = phys; m.Val = val; m.Res = 0;
    if (!DeviceIoControl(gDev, IOCTL_W_MMIO, &m, sizeof(m), &m, sizeof(m), &r, NULL)) return 0xFFFFFFFF;
    return m.Res;
}
static int Pmic(u32 op, u32 reg, u32 mask, u32 val, u32 *res)
{
    W_PMIC m; DWORD r;
    m.Op = op; m.Reg = reg; m.Mask = mask; m.Val = val; m.Res = 0; m.Ok = 0;
    if (!DeviceIoControl(gDev, IOCTL_W_PMIC, &m, sizeof(m), &m, sizeof(m), &r, NULL)) return 0;
    if (res) *res = m.Res;
    return m.Ok;
}
static int SdCmd(u32 cmd, u32 arg, u32 rsp, u32 *resp)
{
    W_CMD c; DWORD r;
    c.Cmd = cmd; c.Arg = arg; c.Rsp = rsp; c.Resp = 0; c.Ret = -99;
    if (!DeviceIoControl(gDev, IOCTL_W_CMD, &c, sizeof(c), &c, sizeof(c), &r, NULL)) return -98;
    if (resp) *resp = c.Resp;
    return c.Ret;
}
// CMD53 por ADMA (en el driver). Blocks=0 -> modo byte (Len <= 512)
static int Wf53x(int write, u32 addr, int incr, u32 blocks, u8 *buf, u32 len)
{
    u32 size = blocks ? blocks * WF_BLK : len; DWORD r; int ret;
    memset(gIo, 0, W53_HDR);
    wr32(gIo + 0, write); wr32(gIo + 4, addr); wr32(gIo + 8, incr); wr32(gIo + 12, blocks); wr32(gIo + 16, len);
    if (write) memcpy(gIo + W53_HDR, buf, size);
    if (!DeviceIoControl(gDev, IOCTL_W_CMD53, gIo, W53_HDR + (write ? size : 0), gIo, W53_HDR + size, &r, NULL)) return -97;
    ret = (int)rd32(gIo + 20); gLastInt = rd32(gIo + 24);
    if (!ret && !write) memcpy(buf, gIo + W53_HDR, size);
    return ret;
}

// v1.6: lee del chip solo si su linea de interrupcion esta arriba (o force); 1 = no hay nada
static int RxPoll(int force, u8 *buf)
{
    DWORD r; int ret;
    memset(gIo, 0, W53_HDR); wr32(gIo, force ? 1 : 0);
    if (!DeviceIoControl(gDev, IOCTL_W_RXPOLL, gIo, W53_HDR, gIo, W53_HDR + 3 * WF_BLK, &r, NULL)) return -97;
    ret = (int)rd32(gIo + 20); gLastInt = rd32(gIo + 24);
    if (!ret) memcpy(buf, gIo + W53_HDR, 3 * WF_BLK);
    return ret;
}
// ---------------------------------------------------------------- SDIO (igual que el UEFI)
#define WF_SD    0x71200000ULL
#define WF_GPIO  0x32070000ULL
#define WF_AUX0  (0x32080000ULL + 0x228)
#define WF_SD_CLK 409600000U
static void WfGpio(u32 n, u32 val)
{
    u64 b = WF_GPIO + (n / 16) * 0x80; u32 bit = 1u << (n % 16);
    Mmio(2, 4, b + 4, bit); Mmio(2, 4, b + 8, bit);
    Mmio(val ? 2 : 3, 4, b, bit);
}
static int WfIrq(void)
{
    u64 b = WF_GPIO + (32 / 16) * 0x80; u32 bit = 1u << (32 % 16);
    Mmio(2, 4, b + 4, bit); Mmio(3, 4, b + 8, bit); Mmio(2, 4, b + 0x28, bit);
    return (Mmio(0, 4, b, 0) & bit) != 0;
}
static void PmicRmw(u32 reg, u32 mask, u32 val) { Pmic(1, reg, mask, val, NULL); }
static void SdReset(u8 mask) { SdCmd(0xFF, mask, 0, NULL); }
static void WfClock(u32 hz)
{
    u32 div, t; u16 ctrl;
    div = WF_SD_CLK / (hz * 2); if ((WF_SD_CLK / div) > (hz * 2)) div++;
    if (div > 0x3FF) div = 0x3FF;
    div = (div % 2) ? (div + 1) / 2 : div / 2;
    Mmio(1, 2, WF_SD + 0x2C, 0);
    ctrl = (u16)(((div & 0x300) >> 2) | ((div & 0xFF) << 8)) | 1;
    Mmio(1, 2, WF_SD + 0x2C, ctrl);
    for (t = 0; t < 2000 && !(Mmio(0, 2, WF_SD + 0x2C, 0) & 2); t++) Us(10);
    Mmio(2, 2, WF_SD + 0x2C, 4);
    Ms(1);
}
static int Rd52(u32 f, u32 a) { u32 r = 0; if (SdCmd(52, (f << 28) | (a << 9), 0x1A, &r) != 0) return -1; return (int)(r & 0xFF); }
static int Wr52(u32 f, u32 a, u32 d) { u32 r = 0; return SdCmd(52, 0x80000000u | (f << 28) | (a << 9) | (d & 0xFF), 0x1A, &r); }
static int Wf53(int write, int blk, u8 *buf, u32 len) { return Wf53x(write, 0x0F, 1, blk ? 1 : 0, buf, len); }
static int WfSetAddr(u32 a) { u32 i; for (i = 0; i < 4; i++) if (Wr52(0, 0x15C + i, (a >> (8 * i)) & 0xFF) != 0) return -1; return 0; }
static int WfDtWrite(u32 a, u8 *buf, u32 len)
{
    int e;
    if (WfSetAddr(a)) return -10;
    while (len) {
        u32 n = (len >= WF_BLK) ? WF_BLK : (len < 512 ? len : 512);
        e = Wf53(1, n == WF_BLK, buf, n);
        if (e) return e;
        buf += n; len -= n;
    }
    return 0;
}
static int WfReadL(u32 a, u32 *v) { if (WfSetAddr(a)) return -10; return Wf53(0, 0, (u8 *)v, 4); }
static int WfWriteL(u32 a, u32 v) { if (WfSetAddr(a)) return -10; return Wf53(1, 0, (u8 *)&v, 4); }

// ---------------------------------------------------------------- archivos junto al .exe
static char gDir[MAX_PATH];
static u8 *ReadFileAll(const char *name, u32 *len)
{
    char p[MAX_PATH + 64]; HANDLE h; DWORD sz, r; u8 *b;
    wsprintfA(p, "%s%s", gDir, name);
    h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    sz = GetFileSize(h, NULL);
    b = (u8 *)VirtualAlloc(NULL, sz + 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!b || !ReadFile(h, b, sz, &r, NULL) || r != sz) { CloseHandle(h); return NULL; }
    CloseHandle(h); b[sz] = 0; *len = sz; return b;
}
static char gSsid[33], gPass[65]; static u32 gSsidLen, gPassLen;
// lee RED= y CLAVE= (una por linea). La clave no se imprime nunca.
static int ReadConfig(void)
{
    u32 len, i = 0; u8 *f = ReadFileAll("wifi_config.txt", &len);
    if (!f) return -1;
    while (i < len) {
        u32 s = i, e, k; char *dst = NULL; u32 max = 0, *dl = NULL;
        while (i < len && f[i] != '\n') i++;
        e = i++; while (e > s && (f[e - 1] == '\r' || f[e - 1] == ' ' || f[e - 1] == '\t')) e--;
        if (e - s >= 4 && !memcmp(f + s, "RED=", 4))   { dst = gSsid; max = 32; dl = &gSsidLen; s += 4; }
        if (e - s >= 6 && !memcmp(f + s, "CLAVE=", 6)) { dst = gPass; max = 64; dl = &gPassLen; s += 6; }
        if (!dst) continue;
        for (k = 0; s < e && k < max; s++) dst[k++] = (char)f[s];
        dst[k] = 0; *dl = k;
    }
    SecureZeroMemory(f, len);
    return 0;
}

// ---------------------------------------------------------------- mensajes del firmware (sprdwl)
#define MAX_NETS 32
typedef struct { char Ssid[33]; u8 SsidLen, Bssid[6]; int Rssi; u8 Chan; u8 Rsn, Pair, Grp, Wpa1, Privacy, MfpReq; u16 Akm; } NET;
static NET gNets[MAX_NETS]; static u32 gNetCount, gScanDone, gFrames;
static u8  gRx[4096], gRsp[1700]; static u32 gRspLen;
static u8  gMac[6], gCtx, gLut = 0xFF, gLutSeen;
static int gConnEv = -1; static u8 gConnStatus, gConnCode; static int gDiscEv; static u16 gDiscReason;
static u32 gCredit[4], gCreditSeen;
static u32 gRxData, gRxEapol;

static int gECmd; static u32 gEInt;
static int WfSendCmd(u8 cmd, u8 ctx, const u8 *pay, u32 paylen)
{
    static u8 tx[WF_BLK * 3];
    u32 plen = 12 + paylen, tot;
    if (plen + 8 > sizeof(tx)) return -20;
    memset(tx, 0, sizeof(tx));
    wr32(tx, (plen << 7) | (8u << 24));
    tx[4] = (u8)(0x10 | ((ctx & 7) << 5)); tx[5] = cmd; wr16(tx + 6, (u16)plen);
    if (paylen) memcpy(tx + 16, pay, paylen);
    wr32(tx + 4 + ((plen + 3) & ~3u), 1u << 23);
    tot = 4 + ((plen + 3) & ~3u) + 4;
    tot = ((tot + WF_BLK - 1) / WF_BLK) * WF_BLK;
    { int e = Wf53x(1, 0x20, 0, tot / WF_BLK, tx, tot); if (e) { gECmd = e; gEInt = gLastInt; } return e; }
}

// ---- TX de datos: descriptor tx_msdu_dscr (11 bytes) + trama Ethernet
static void Dscr(u8 *d, u8 type, u32 ethlen, u8 color)
{
    memset(d, 0, 11);
    d[0] = (u8)((type & 7) | ((gCtx & 7) << 5));
    d[1] = 11;
    wr16(d + 3, (u16)ethlen);
    d[6] = gLut;
    d[7] = color & 3;
}
// EAPOL por el canal de comandos (WIFI_CMD_TX_DATA = 72), como hace sprdwl_xmit_data2cmd
static int SendEapol(const u8 *eth, u32 len)
{
    u8 p[1600];
    if (len + 16 > sizeof(p)) return -1;
    memcpy(p, "01234", 5); Dscr(p + 5, 0, len, 0); memcpy(p + 16, eth, len);
    if (eth[12] == 0x08 && eth[13] == 0x06) p[5 + 2] = 4;      // ARP: sw_rate (como is_special_data)
    return WfSendCmd(72, gCtx, p, len + 16);
}
static u32 gTxRsp, gTxRspBad; static int gTxRspLast;
static int WfPump(u8 cmd, u32 timeoutMs, int stopOnFlags);
static u32 gNoCreditWarn, gPumpDepth, gTxNoCred; static int gELast;
static int SendData10(const u8 *eth, u32 len);
// datos normales por el canal 10
static u32 gTxCmd, gTxData, gTxErr, gRxLogN; static int gDhcpViaData;
static int SendData(const u8 *eth, u32 len)
{
    if (len >= 14 && ((eth[12] == 0x08 && eth[13] == 0x06) ||                                         // ARP
        (len >= 42 && eth[12] == 0x08 && eth[13] == 0x00 && eth[23] == 17 &&
         ((eth[34] == 0 && (eth[35] == 67 || eth[35] == 68)) && !gDhcpViaData)))) {                                  // DHCP (puerto origen 67/68)
        int e = SendEapol(eth, len); gTxCmd++; if (e) gTxErr++; return e;
    }
    gTxData++;
    { int e = SendData10(eth, len); if (e) gTxErr++; return e; }
}
static int SendData10(const u8 *eth, u32 len)
{
    static u8 tx[WF_BLK * 3];
    u32 plen = 11 + len, tot, i, t0; u8 color = 0;
    if (plen + 8 > sizeof(tx)) return -1;
    if (gCreditSeen) {
        t0 = Now();
        if (gPumpDepth) { for (i = 0; i < 4; i++) if (gCredit[i]) { color = (u8)i; gCredit[i]--; break; } goto send; }
        for (;;) {
            for (i = 0; i < 4; i++) if (gCredit[i]) break;
            if (i < 4) { color = (u8)i; gCredit[i]--; break; }
            if (Now() - t0 > 1000) { if (!gNoCreditWarn++) Log(C_WARN, "  (aviso: el chip no dio creditos de envio en 1 s; descarto la trama)"); gTxNoCred++; return -50; }
            WfPump(0, 5, 0);
        }
    }
send:
    memset(tx, 0, sizeof(tx));
    wr32(tx, (plen << 7) | (10u << 24));
    Dscr(tx + 4, 2, len, color); memcpy(tx + 15, eth, len);
    wr32(tx + 4 + ((plen + 3) & ~3u), 1u << 23);
    tot = 4 + ((plen + 3) & ~3u) + 4;
    tot = ((tot + WF_BLK - 1) / WF_BLK) * WF_BLK;
    { int e = Wf53x(1, 0x20, 0, tot / WF_BLK, tx, tot); if (e) { gELast = e; gEInt = gLastInt; if (gCreditSeen) gCredit[color]++; } return e; }
}

// ---- beacon / probe response: SSID + seguridad (RSN)
static void ParseRsn(NET *n, const u8 *ie, u32 l)
{
    u32 p = 2, c, i;
    n->Rsn = 1;
    if (l < 2) return;
    if (p + 4 <= l) { n->Grp = (ie[p] == 0x00 && ie[p+1] == 0x0F && ie[p+2] == 0xAC) ? ie[p+3] : 0xFF; p += 4; }
    if (p + 2 <= l) { c = ie[p] | (ie[p+1] << 8); p += 2;
        for (i = 0; i < c && p + 4 <= l; i++, p += 4) if (!memcmp(ie + p, "\x00\x0F\xAC\x04", 4)) n->Pair |= 1; else if (!memcmp(ie + p, "\x00\x0F\xAC\x02", 4)) n->Pair |= 2; }
    if (p + 2 <= l) { c = ie[p] | (ie[p+1] << 8); p += 2;
        for (i = 0; i < c && p + 4 <= l; i++, p += 4) if (!memcmp(ie + p, "\x00\x0F\xAC", 3) && ie[p+3] < 16) n->Akm |= (u16)(1u << ie[p+3]); }
    if (p + 2 <= l) n->MfpReq = (ie[p] & 0x40) ? 1 : 0;
}
static void AddFrame(const u8 *e, u32 len)
{
    const u8 *f = e + 12; u32 flen, off, i; NET n;
    if (len < 12) return;
    flen = e[10] | (e[11] << 8);
    if (flen < 36 || flen > len - 12) return;
    gFrames++;
    memset(&n, 0, sizeof(n));
    n.Chan = e[1]; n.Rssi = (signed char)e[2]; memcpy(n.Bssid, f + 16, 6);
    n.Privacy = (f[34] & 0x10) ? 1 : 0;
    for (off = 36; off + 2 <= flen; off += 2 + f[off + 1]) {
        const u8 *ie = f + off; u32 l = ie[1];
        if (off + 2 + l > flen) break;
        if (ie[0] == 0 && l <= 32) {     // el nombre lo pone cualquiera que emita cerca: con letras de control (saltos de linea) se trata como oculta
            u32 q; for (q = 0; q < l && ie[2 + q] >= 0x20 && ie[2 + q] != 0x7F; q++) ;
            if (q == l) { memcpy(n.Ssid, ie + 2, l); n.Ssid[l] = 0; n.SsidLen = (u8)l; } }
        if (ie[0] == 48) ParseRsn(&n, ie + 2, l);
        if (ie[0] == 221 && l >= 4 && !memcmp(ie + 2, "\x00\x50\xF2\x01", 4)) n.Wpa1 = 1;
        if (ie[0] == 3 && l == 1) n.Chan = ie[2];
    }
    for (i = 0; i < gNetCount; i++)
        if (!memcmp(gNets[i].Bssid, n.Bssid, 6)) { if (n.Rssi > gNets[i].Rssi) gNets[i].Rssi = n.Rssi; if (!gNets[i].SsidLen && n.SsidLen) gNets[i] = n; return; }
    if (gNetCount < MAX_NETS) gNets[gNetCount++] = n;
}

// ---------------------------------------------------------------- suplicante + red de prueba
static WPA_SM gWpa; static int gWpaOn, gNeedPtk, gNeedGtk, gWpaErr; static u8 gAp[6];
static u8 gMyIp[4], gGw[4], gDns[4], gMask[4], gGwMac[6], gSrvIp[4], gOffer[4];
static int gGwMacOk, gDhcpState, gDhcpBcast; static u32 gRxBcast, gRxMcast, gRxUni; static u32 gXid; static int gPingGot; static u32 gPingT0, gPingMs; static u16 gPingSeq;
static int gDnsGot; static u8 gDnsAns[4];

static void OnEapol(const u8 *eth, u32 len)
{
    u8 out[700], frame[720]; u32 ol = 0; int r;
    gRxEapol++;
    if (!gWpaOn) return;
    if (!gLutSeen && gLut == 0xFF) gLut = 6;              // sin evento de LUT: primer puesto de estacion
    r = wpa_rx_eapol(&gWpa, eth + 14, len - 14, out, &ol);
    if (r < 0) { gWpaErr = r; return; }
    if (r & WPA_SEND) {
        memcpy(frame, gAp, 6); memcpy(frame + 6, gMac, 6); frame[12] = 0x88; frame[13] = 0x8E;
        memcpy(frame + 14, out, ol);
        SendEapol(frame, 14 + ol);
    }
    if (r & WPA_INSTALL_PTK) gNeedPtk = 1;
    if (r & WPA_INSTALL_GTK) gNeedGtk = 1;
}
static u16 Csum(const u8 *p, u32 n, u32 s)
{
    while (n > 1) { s += (p[0] << 8) | p[1]; p += 2; n -= 2; }
    if (n) s += p[0] << 8;
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (u16)~s;
}
static void SendArp(u16 op, const u8 *tmac, const u8 *tip, const u8 *dstmac)
{
    u8 f[60]; memset(f, 0, sizeof(f));
    memcpy(f, dstmac, 6); memcpy(f + 6, gMac, 6); f[12] = 0x08; f[13] = 0x06;
    f[14] = 0; f[15] = 1; f[16] = 8; f[17] = 0; f[18] = 6; f[19] = 4; pbe16(f + 20, op);
    memcpy(f + 22, gMac, 6); memcpy(f + 28, gMyIp, 4); memcpy(f + 32, tmac, 6); memcpy(f + 38, tip, 4);
    SendData(f, 60);
}
// IPv4 + UDP/ICMP
static void SendIp(const u8 *dmac, const u8 *sip, const u8 *dip, u8 proto, const u8 *pl, u32 plen)
{
    u8 f[1514]; u8 *ip = f + 14;
    if (plen > 1480) return;
    memcpy(f, dmac, 6); memcpy(f + 6, gMac, 6); f[12] = 0x08; f[13] = 0x00;
    memset(ip, 0, 20); ip[0] = 0x45; pbe16(ip + 2, (u16)(20 + plen)); pbe16(ip + 4, (u16)(Now() & 0xFFFF)); ip[8] = 64; ip[9] = proto;
    memcpy(ip + 12, sip, 4); memcpy(ip + 16, dip, 4); pbe16(ip + 10, Csum(ip, 20, 0));
    memcpy(ip + 20, pl, plen);
    SendData(f, 14 + 20 + plen);
}
static void SendUdp(const u8 *dmac, const u8 *sip, const u8 *dip, u16 sp, u16 dp, const u8 *pl, u32 plen)
{
    u8 u[1480]; u32 s = 0, i;
    pbe16(u, sp); pbe16(u + 2, dp); pbe16(u + 4, (u16)(8 + plen)); u[6] = u[7] = 0; memcpy(u + 8, pl, plen);
    for (i = 0; i < 4; i += 2) { s += (sip[i] << 8) | sip[i+1]; s += (dip[i] << 8) | dip[i+1]; }
    s += 17 + 8 + plen;
    pbe16(u + 6, Csum(u, 8 + plen, s)); if (!u[6] && !u[7]) u[6] = u[7] = 0xFF;
    SendIp(dmac, sip, dip, 17, u, 8 + plen);
}
static const u8 kBcast[6] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF }, kZero4[4] = { 0,0,0,0 }, kBcast4[4] = { 255,255,255,255 };
static void SendDhcp(u8 type)
{
    u8 d[300]; u32 o = 240;
    memset(d, 0, sizeof(d));
    d[0] = 1; d[1] = 1; d[2] = 6; wr32(d + 4, gXid); d[10] = gDhcpBcast ? 0x80 : 0;   // 0 = que el router conteste directo a nuestra MAC
    memcpy(d + 28, gMac, 6);
    d[236] = 99; d[237] = 130; d[238] = 83; d[239] = 99;
    d[o++] = 53; d[o++] = 1; d[o++] = type;
    d[o++] = 61; d[o++] = 7; d[o++] = 1; memcpy(d + o, gMac, 6); o += 6;
    if (type == 3) { d[o++] = 50; d[o++] = 4; memcpy(d + o, gOffer, 4); o += 4; d[o++] = 54; d[o++] = 4; memcpy(d + o, gSrvIp, 4); o += 4; }
    d[o++] = 12; d[o++] = 6; memcpy(d + o, "tablet", 6); o += 6;
    d[o++] = 55; d[o++] = 3; d[o++] = 1; d[o++] = 3; d[o++] = 6;
    d[o++] = 255;
    SendUdp(kBcast, kZero4, kBcast4, 68, 67, d, o < 300 ? 300 : o);
}
static void OnUdp(const u8 *ip, const u8 *u, u32 ulen)
{
    u16 sp = be16(u), dp = be16(u + 2);
    const u8 *d = u + 8; u32 n = ulen - 8;
    (void)ip;
    if (sp == 67 && dp == 68 && n >= 240 && rd32(d + 4) == gXid && d[0] == 2) {
        u32 o = 240; u8 type = 0, srv[4] = { 0 }, gw[4] = { 0 }, dns[4] = { 0 }, mask[4] = { 0 };
        while (o + 2 <= n && d[o] != 255) {
            u8 t = d[o], l = d[o + 1];
            if (t == 0) { o++; continue; }
            if (o + 2 + l > n) break;
            if (t == 53 && l >= 1) type = d[o + 2];
            if (t == 54 && l >= 4) memcpy(srv, d + o + 2, 4);
            if (t == 3 && l >= 4) memcpy(gw, d + o + 2, 4);
            if (t == 6 && l >= 4) memcpy(dns, d + o + 2, 4);
            if (t == 1 && l >= 4) memcpy(mask, d + o + 2, 4);
            o += 2 + l;
        }
        if (type == 2 && gDhcpState == 1) { memcpy(gOffer, d + 16, 4); memcpy(gSrvIp, srv, 4); gDhcpState = 2; }
        if (type == 5 && gDhcpState == 3) { memcpy(gMyIp, d + 16, 4); memcpy(gGw, gw, 4); memcpy(gDns, dns, 4); memcpy(gMask, mask, 4); gDhcpState = 4; }
        if (type == 6 && gDhcpState == 3) gDhcpState = -1;
    }
    if (sp == 53 && dp == 5353 && n > 12 && d[0] == 0x57 && d[1] == 0x53) {
        u32 o = 12, an = be16(d + 6), i;
        while (o < n && d[o]) o += 1 + d[o];
        o += 5;
        for (i = 0; i < an && o + 12 <= n; i++) {
            if ((d[o] & 0xC0) == 0xC0) o += 2; else { while (o < n && d[o]) o += 1 + d[o]; o++; }
            if (o + 10 > n) break;
            if (be16(d + o) == 1 && be16(d + o + 8) == 4 && o + 14 <= n) { memcpy(gDnsAns, d + o + 10, 4); gDnsGot = 1; break; }
            o += 10 + be16(d + o + 8);
        }
    }
}
#ifdef WIFID
static int gBridge; static void NetQueue(const u8 *e, u32 len);
#endif
static void OnEth(const u8 *e, u32 len)
{
    u16 et;
    if (len < 14) return;
    gRxData++;
    et = be16(e + 12);
    if (e[0] == 0xFF && e[1] == 0xFF) gRxBcast++; else if (e[0] & 1) gRxMcast++; else gRxUni++;
#ifdef WIFID
    if (gBridge && et != 0x888E) { NetQueue(e, len); return; }
#endif
    if (gRxLogN < 10 && et != 0x86DD) {
        gRxLogN++;
        if (et == 0x0800 && len >= 14 + 60 + 16) { const u8 *ip = e + 14; u32 hl = (ip[0] & 15) * 4; const u8 *u = ip + hl;
            Log(C_INFO, "    rx IPv4 %u bytes de %u.%u.%u.%u a %u.%u.%u.%u proto %u puertos %u>%u%s", len, ip[12], ip[13], ip[14], ip[15], ip[16], ip[17], ip[18], ip[19], ip[9],
                ip[9] == 17 ? be16(u) : 0, ip[9] == 17 ? be16(u + 2) : 0, (ip[9] == 17 && be16(u) == 67) ? (rd32(u + 8 + 4) == gXid ? " DHCP-MIO" : " DHCP-OTRO") : ""); }
        else Log(C_INFO, "    rx: tipo %04X para %02X:%02X:%02X:%02X:%02X:%02X  %u bytes", et, e[0], e[1], e[2], e[3], e[4], e[5], len);
    }
    if (et == 0x888E) { OnEapol(e, len); return; }
    if (et == 0x0806 && len >= 42) {
        const u8 *a = e + 14;
        if (be16(a + 6) == 2 && !memcmp(a + 14, gGw, 4)) { memcpy(gGwMac, a + 8, 6); gGwMacOk = 1; }
        if (be16(a + 6) == 1 && gDhcpState == 4 && !memcmp(a + 24, gMyIp, 4)) SendArp(2, a + 8, a + 14, a + 8);
        return;
    }
    if (et == 0x0800 && len >= 34) {
        const u8 *ip = e + 14; u32 hl = (ip[0] & 15) * 4, tl = be16(ip + 2);
        if (tl > len - 14 || hl < 20 || tl < hl) return;
        if (ip[9] == 17 && tl >= hl + 8) OnUdp(ip, ip + hl, tl - hl);
        if (ip[9] == 1 && tl >= hl + 8) {
            const u8 *ic = ip + hl;
            if (ic[0] == 0 && be16(ic + 4) == 0x5753 && be16(ic + 6) == gPingSeq && !gPingGot) { gPingGot = 1; gPingMs = Now() - gPingT0; }
            if (ic[0] == 8 && gDhcpState == 4 && !memcmp(ip + 16, gMyIp, 4)) {   // contestar pings
                u8 r[1480]; u32 n = tl - hl; if (n > sizeof(r)) return;
                memcpy(r, ic, n); r[0] = 0; r[2] = r[3] = 0; pbe16(r + 2, Csum(r, n, 0));
                SendIp(e + 6, gMyIp, ip + 12, 1, r, n);
            }
        }
    }
}

// datos recibidos: rx_msdu_desc (28 bytes) + Ethernet en msdu_offset; creditos en +24; varios si short_pkt_num > 1
static void OnRxData(const u8 *d, u32 len)
{
    u32 num = d[8], i, pos = 0;
    if (num < 1) num = 1;
    for (i = 0; i < num; i++) {
        const u8 *m = d + pos; u32 off, ml, tot;
        if (pos + 28 > len) break;
        off = m[1]; ml = m[2] | (m[3] << 8); tot = off + ml;
        if (i == 0 && (m[0] & 7) == 3) { u32 c; for (c = 0; c < 4; c++) if (m[24 + c]) { gCredit[c] += m[24 + c]; gCreditSeen = 1; } }   // creditos solo en DATA_SPECIAL (tx_msg.c)
        if (pos + tot > len) break;
        OnEth(m + off, ml);
        pos += (tot + 28 + 7) & ~7u;
        if (num == 1) break;
    }
}
static void OnEvent(u8 id, const u8 *p, u32 n)
{
    if (id == 0x83) AddFrame(p, n);                                // MGMT_FRAME (escaneo)
    else if (id == 0x82) gScanDone = 1 + (n ? p[0] : 0);           // SCAN_DONE
    else if (id == 0x80) { gConnEv = 1; gConnStatus = n ? p[0] : 0xFF; gConnCode = n > 2 ? p[2] : 0; }   // CONNECT
    else if (id == 0x81) { gDiscEv = 1; gDiscReason = n >= 2 ? (u16)(p[0] | (p[1] << 8)) : 0; }         // DISCONNECT
    else if (id == 0xF5 && n >= 3) { if (p[1] != 0) { gLut = p[2]; gLutSeen = 1; } }                   // STA_LUT_INDEX (accion 1/2 = agregar/actualizar)
    else if (id == 0xB3 && n >= 4) { u32 c; int any = 0; for (c = 0; c < 4; c++) { gCredit[c] += p[c]; any |= p[c]; } if (!any) memset(gCredit, 0, sizeof(gCredit)); gCreditSeen = 1; }  // SDIO_FLOWCON
}
// lee paquetes hasta timeoutMs; si cmd != 0 vuelve al llegar su respuesta (copia en gRsp)
static void OnBtRx(const u8 *d, u32 len);
static int WfPump2(u8 cmd, u32 timeoutMs, int stopOnFlags);
static int WfPump(u8 cmd, u32 timeoutMs, int stopOnFlags)
{
    int r; gPumpDepth++; r = WfPump2(cmd, timeoutMs, stopOnFlags); gPumpDepth--; return r;
}
static int WfPump2(u8 cmd, u32 timeoutMs, int stopOnFlags)
{
    u32 t0 = Now(), total = 3 * WF_BLK, next = 0, puh, len, ch; int e; u8 *d;
    for (;;) {
        if (stopOnFlags && (gNeedPtk || gNeedGtk || gWpaErr)) return 1;
        if (Now() - t0 >= timeoutMs) return -31;
        e = RxPoll(next != 0, gRx);
        if (e == 1) { Ms(next ? 0 : 2); next = 0; continue; }
        if (e) return -30;
        next = rd32(gRx + total - 4);
        puh = rd32(gRx);
        if ((puh >> 28) == 0xF || (puh & (1u << 23)) || puh == 0) continue;
        len = (puh >> 7) & 0xFFFF; ch = ((puh >> 24) & 0xF) + 12; d = gRx + 4;
        if (len > 1676) continue;
        if (ch == 22 && len >= 12) {
            u8 type = d[0] & 7, id = d[1];
            if (type == 0 && id == 72) { gTxRsp++; if ((signed char)d[8]) { gTxRspBad++; gTxRspLast = (signed char)d[8]; } }
            if (type == 0 && cmd && id == cmd) { gRspLen = len; memcpy(gRsp, d, len); return 0; }
            if (type == 1) OnEvent(id, d + 12, len - 12);
        } else if (ch == 24 && len >= 28) {
            OnRxData(d, len);
        }
        else if (ch == 17 && len) OnBtRx(d, len);
    }
}
static int gSt;
static int Cmd(u8 cmd, const u8 *pay, u32 n, u32 ms)
{
    int e = WfSendCmd(cmd, gCtx, pay, n);
    if (!e) e = WfPump(cmd, ms, 0);
    gSt = e ? 0 : (signed char)gRsp[8];
    return e;
}

static const u16 kCrcTab[16] = { 0x0000,0xCC01,0xD801,0x1400,0xF001,0x3C00,0x2800,0xE401,0xA001,0x6C00,0x7800,0xB401,0x5000,0x9C01,0x8801,0x4400 };
static u16 Crc16(const u8 *b, u32 n) { u16 c = 0xFFFF; u32 i; for (i = 0; i < n; i++) { c = kCrcTab[(b[i] ^ c) & 15] ^ (c >> 4); c = kCrcTab[((b[i] >> 4) ^ c) & 15] ^ (c >> 4); } return c; }
static int IniSec(u8 sec, const u8 *d, u32 n)
{
    static u8 p[1600]; u16 c;
    if (n + 6 > sizeof(p)) return -40;
    memset(p, 0, sizeof(p)); p[0] = sec; memcpy(p + 4, d, n); c = Crc16(d, n); memcpy(p + 4 + n, &c, 2);
    { int e = Cmd(76, p, n + 6, 3000); return e ? e : (gSt ? -41 : 0); }
}

// ---------------------------------------------------------------- pasos
static int PowerAndEnumerate(void)
{
    u32 ocr = 0, r = 0, t, rca; int e;
    Log(C_TITLE, "== PASO 1: encender el chip ==");
    Pmic(1, 0x1BD0, 0xFFFF, 0x6E7F, NULL);
    PmicRmw(0x1A4C, 0x1, 0x0);
    PmicRmw(0x1998, 0xFF, 60); PmicRmw(0x1994, 1, 0);
    Mmio(3, 4, WF_AUX0, 0xF1F);
    Mmio(1, 4, 0x327D1000ULL, 1u << 4);
    WfGpio(143, 0); Ms(1); WfGpio(143, 1); Ms(6);
    WfGpio(95, 1); Ms(5);
    PmicRmw(0x1920, 0x3F, 20); PmicRmw(0x191C, 1, 0);
    PmicRmw(0x1AC8, 0x1000, 0x1000); Ms(6);
    PmicRmw(0x19D4, 0xFF, 210); PmicRmw(0x19D0, 1, 0);
    PmicRmw(0x1ACC, 0x4, 0x4); Ms(20);
    Mmio(1, 4, 0x71001000ULL, 1u << 23);
    Mmio(1, 4, 0x327D113CULL, (1u << 4) | (1u << 5));
    { u32 v = Mmio(0, 4, 0x20200088ULL, 0); Mmio(1, 4, 0x20200088ULL, (v & ~7u) | 5); }
    Us(100);
    SdReset(1);
    Mmio(2, 2, WF_SD + 0x3E, 0x2000);
    Mmio(2, 4, WF_SD + 0x28C, 3);
    Mmio(1, 4, WF_SD + 0x204, 0);
    Mmio(2, 4, WF_SD + 0x208, (1u << 13) | (1u << 21));
    Mmio(1, 1, WF_SD + 0x28, 0);
    Mmio(1, 1, WF_SD + 0x2E, 0xE);
    WfClock(400000);
    Ms(5);
    SdCmd(0, 0, 0, NULL);
    e = SdCmd(5, 0, 0x02, &ocr);
    if (e) { Log(C_BAD, "  el chip no contesta por SDIO (CMD5 %d)", e); return -1; }
    for (t = 0; t < 100; t++) { if (SdCmd(5, ocr & 0x00FFFF00, 0x02, &r) == 0 && (r & 0x80000000u)) break; Ms(10); }
    e = SdCmd(3, 0, 0x1A, &r); rca = r >> 16;
    if (e) { Log(C_BAD, "  CMD3 fallo"); return -1; }
    e = SdCmd(7, rca << 16, 0x1B, &r);
    Log(e ? C_BAD : C_OK, "  chip encendido y en el bus SDIO (OCR %08X, RCA %04X)", ocr, rca);
    return e ? -1 : 0;
}
static int LoadFirmware(void)
{
    u8 *fw; u32 len = 0, off, t, v = 0, sync = 0, chk; int e;
    Log(C_TITLE, "== PASO 2: firmware del WiFi ==");
    Wr52(0, 0x02, 0x02);
    for (t = 0; t < 1000 && !(Rd52(0, 0x03) & 0x02); t++) Ms(1);
    Wr52(0, 0x110, WF_BLK & 0xFF); Wr52(0, 0x111, WF_BLK >> 8);
    fw = ReadFileAll("wcnmodem.bin", &len);
    if (!fw || len < 0x10000) { Log(C_BAD, "  no encuentro wcnmodem.bin junto a wifi.exe"); return -1; }
    if (len > 0xE7400) len = 0xE7400;
    WfClock(20000000);
    e = WfReadL(0x40088288, &v);
    if (e) { WfClock(400000); e = WfReadL(0x40088288, &v); if (e) { Log(C_BAD, "  no puedo leer el chip (%d INT %08X)", e, gLastInt); return -1; } }
    for (off = 0; off < len; off += 0x8000) {
        e = WfDtWrite(0x40500000 + off, fw + off, (len - off) < 0x8000 ? len - off : 0x8000);
        if (e) { Log(C_BAD, "  envio fallo en %X (%d INT %08X)", off, e, gLastInt); return -1; }
    }
    v = (u32)Rd52(0, 0x1C0); Wr52(0, 0x1C0, (v | 0x7D) & 0xFF);
    e = WfReadL(0x40088288, &v); if (!e) e = WfWriteL(0x40088288, v & ~1u);
    if (e) { Log(C_BAD, "  no pude arrancar el procesador del chip"); return -1; }
    for (t = 0; t < 200; t++) { if (WfReadL(0x405E73B0, &sync) == 0 && sync == 0xF0F0F0F1) break; Ms(4); }
    if (sync == 0xF0F0F0F1) { u32 w = 0; WfReadL(0x405E73B0 + 24, &w); w = (w & 0xFFFF0000u) | 0xFFFF; WfWriteL(0x405E73B0 + 24, w); WfWriteL(0x405E73B0, 0xF0F0F0F2); }
    for (t = 0; t < 2500; t++) { if (WfReadL(0x405E73B0, &chk) == 0 && chk == 0xF0F0F0FF) break; Ms(4); }
    Log(chk == 0xF0F0F0FF ? C_OK : C_BAD, "  firmware %u KB enviado, chip %s", len / 1024, chk == 0xF0F0F0FF ? "ARRANCO" : "no arranco");
    return chk == 0xF0F0F0FF ? 0 : -1;
}
// v1.7: bus de 4 bits + alta velocidad, comprobando con el registro de identificacion del chip; si falla, vuelve atras
static int gBusFast;
static void SpeedUp(void)
{
    u32 ref = 0, v = 0; int c, hs, e;
    gBusFast = 0;
    if (WfReadL(0x4083C208, &ref)) return;
    c = Rd52(0, 0x07); if (c < 0) return;
    Wr52(0, 0x07, (u32)((c & ~3) | 2)); Mmio(2, 1, WF_SD + 0x28, 0x02);
    e = WfReadL(0x4083C208, &v);
    if (e || v != ref) { Wr52(0, 0x07, (u32)(c & ~3)); Mmio(3, 1, WF_SD + 0x28, 0x02); Log(C_WARN, "  bus de 4 bits no respondio, sigo en 1 bit"); return; }
    gBusFast = 1;
    hs = Rd52(0, 0x13);
    if (hs >= 0 && (hs & 1)) {
        Wr52(0, 0x13, (u32)(hs | 2)); Mmio(2, 1, WF_SD + 0x28, 0x04); WfClock(50000000);
        e = WfReadL(0x4083C208, &v);
        if (!e && v == ref) { e = WfReadL(0x4083C208, &v); }
        if (e || v != ref) { WfClock(20000000); Mmio(3, 1, WF_SD + 0x28, 0x04); e = WfReadL(0x4083C208, &v);
            Log(e || v != ref ? C_BAD : C_WARN, "  alta velocidad no respondio, quedo en 4 bits normal (%s)", e || v != ref ? "MAL" : "ok"); return; }
        gBusFast = 2;
    }
    Log(C_OK, "  bus SDIO: 4 bits%s", gBusFast == 2 ? " + alta velocidad" : "");
}
static void MacPropia(void);
static void BtPoll(void);
static int OpenWifi(void)
{
    u8 pay[300], st, seen = 0; u32 t, i, chip = 0; int e, e1, e2, e3, aa;
    Log(C_TITLE, "== PASO 3: abrir el WiFi del chip ==");
    SpeedUp();
    for (t = 0; t < 250; t++) { st = (u8)Rd52(0, 0x1F0); if (st != 0xFF && st) { seen |= st; Wr52(0, 0x1D0, st); if (st & 1) break; } Ms(10); }
    if (seen & 1) {
        Wr52(0, 0x1B0, 0x08); Ms(20); Wr52(0, 0x1B0, 0x02);
        for (t = 0; t < 500; t++) { st = (u8)Rd52(0, 0x1F0); if (st != 0xFF && (st & 8)) { Wr52(0, 0x1D0, st); break; } Ms(10); }
    }
    st = (u8)Rd52(0, 0x1CA); Wr52(0, 0x1CA, (st | 3) & 0xFF);
    memset(pay, 0, sizeof(pay)); wr32(pay, 1); for (i = 0; i < 92; i++) pay[4 + i] = 1;
    e = Cmd(9, pay, 260, 3000);
    if (e) { Log(C_BAD, "  SYNC_VERSION sin respuesta (%d)", e); return -1; }
    WfReadL(0x4083C208, &chip); aa = (chip == 0x2355B000);
    e1 = IniSec(1, gRadio1[aa], RI_S1);
    e2 = IniSec(2, gRadio2[aa], RI_S2);
    e3 = IniSec(3, gRadio3[aa], gRadio3N[aa]);
    Log((e1 | e2) ? C_BAD : C_OK, "  config de radio: %d/%d/%d (el 3 puede fallar, no importa)", e1, e2, e3);
    memset(pay, 0, sizeof(pay)); wr16(pay, 2); wr16(pay + 2, 1);
    e = Cmd(1, pay, 5, 3000);
    if (e || gRspLen < 12 + 82) { Log(C_BAD, "  GET_INFO fallo (%d)", e); return -1; }
    memcpy(gMac, gRsp + 12 + 76, 6);
    MacPropia();                                          // la direccion de ESTA tablet (la misma que ve Windows)
    Log(C_INFO, "  chip %08X fw %08X creditos %s  MAC %02X:%02X:%02X:%02X:%02X:%02X", rd32(gRsp + 12), rd32(gRsp + 20),
        gRspLen > 12 + 82 ? (gRsp[12 + 82] ? "NO" : "SI") : "?", gMac[0], gMac[1], gMac[2], gMac[3], gMac[4], gMac[5]);
    memset(pay, 0, sizeof(pay)); pay[0] = 1; memcpy(pay + 2, gMac, 6);
    e = Cmd(3, pay, 8, 3000);
    if (e) { Log(C_BAD, "  abrir modo estacion fallo (%d)", e); return -1; }
    if (gSt) Log(C_WARN, "  (abrir: estado %d)", gSt);
    if (gRspLen > 12) gCtx = gRsp[12];
    Log(C_OK, "  modo estacion abierto (ctx %u)", gCtx);
    return 0;
}
static NET *Scan(void)
{
    u8 pay[16]; u32 i, t; int e; NET *best = NULL;
    Log(C_TITLE, "== PASO 4: buscar redes ==");
    memset(pay, 0, sizeof(pay)); wr32(pay, 0x1FFF);
    gNetCount = 0; gScanDone = 0; gFrames = 0;
    e = Cmd(11, pay, 12, 9000);
    if (e) { Log(C_BAD, "  escaneo fallo (%d)", e); return NULL; }
    if (gSt) Log(C_WARN, "  (escaneo: estado %d)", gSt);
    for (t = 0; t < 400 && !gScanDone; t++) { WfPump(0, 20, 0); BtPoll(); }   // el Bluetooth sigue vivo mientras se busca
    WfPump(0, 300, 0);
    Log(C_INFO, "  %u redes:", gNetCount);
    for (i = 0; i < gNetCount; i++) {
        NET *n = &gNets[i]; const char *sec = n->Rsn ? ((n->Akm & 4) ? "WPA2" : ((n->Akm & 0x100) ? "WPA3" : "RSN?")) : (n->Wpa1 ? "WPA1" : (n->Privacy ? "WEP" : "ABIERTA"));
        int mine = (n->SsidLen == gSsidLen && !memcmp(n->Ssid, gSsid, gSsidLen));
        Log(mine ? C_OK : C_INFO, "   %s %-32s canal %2u  %d dBm  %s", mine ? ">>" : "  ", n->SsidLen ? n->Ssid : "(oculta)", n->Chan, n->Rssi, sec);
        if (mine && (!best || n->Rssi > best->Rssi)) best = n;
    }
    return best;
}
// IE RSN que mandamos: WPA2-PSK, unicast CCMP, grupo = el del AP
static u32 BuildRsnIe(u8 *ie, u8 grp)
{
    static const u8 t[22] = { 0x30, 20, 1, 0, 0x00,0x0F,0xAC,4, 1,0, 0x00,0x0F,0xAC,4, 1,0, 0x00,0x0F,0xAC,2, 0,0 };
    memcpy(ie, t, 22); ie[7] = grp; return 22;
}
static int InstallKey(int pairwise, u8 idx, const u8 *mac, const u8 *seq, u8 cipher, const u8 *key, u8 klen)
{
    u8 p[64];
    memset(p, 0, sizeof(p));
    p[0] = 3;                                // SPRDWL_SUBCMD_ADD
    p[1] = idx; p[2] = (u8)pairwise;
    if (mac) memcpy(p + 3, mac, 6);
    if (seq) memcpy(p + 9, seq, 8);
    p[25] = cipher; p[26] = klen; memcpy(p + 27, key, klen);
    { int e = Cmd(14, p, 27 + klen, 3000); return e ? e : gSt; }
}
static int Connect(NET *n)
{
    u8 pay[128], ie[32], pmk[32], snonce[32]; u32 iel, t0; int e;
    Log(C_TITLE, "== PASO 5: conectar a la red (WPA2) ==");
    if (!n->Rsn || !(n->Akm & 4) || !(n->Pair & 1)) { Log(C_BAD, "  la red no ofrece WPA2-PSK con AES (CCMP). Este programa solo sabe eso por ahora."); return -1; }
    if (n->MfpReq) { Log(C_BAD, "  la red exige PMF (WPA3/802.11w obligatorio). Aun no soportado."); return -1; }
    if (n->Grp != 4 && n->Grp != 2) { Log(C_BAD, "  cifrado de grupo raro (%u)", n->Grp); return -1; }
    Log(C_INFO, "  calculando la clave (PBKDF2, tarda un momento)...");
    if (gPassLen == 64) { u32 i; for (i = 0; i < 32; i++) { u8 h = (u8)gPass[2*i], l = (u8)gPass[2*i+1];
        h = (u8)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10); l = (u8)(l <= '9' ? l - '0' : (l | 32) - 'a' + 10); pmk[i] = (u8)((h << 4) | l); } }
    else wc_pbkdf2_sha1((u8 *)gPass, gPassLen, (u8 *)gSsid, gSsidLen, 4096, pmk, 32);
    SecureZeroMemory(gPass, sizeof(gPass));
    SystemFunction036(snonce, 32);                          // RtlGenRandom
    iel = BuildRsnIe(ie, n->Grp);
    memcpy(gAp, n->Bssid, 6);
    wpa_init(&gWpa, pmk, gMac, gAp, ie, iel, snonce); gWpaOn = 1;
    SecureZeroMemory(pmk, sizeof(pmk));
    // SET_IE (25): IE de la asociacion
    memset(pay, 0, sizeof(pay)); pay[0] = 3; wr16(pay + 1, (u16)iel); memcpy(pay + 3, ie, iel);
    e = Cmd(25, pay, 3 + iel, 3000);
    if (!e && gSt) e = gSt;
    if (e) Log(C_WARN, "  SET_IE dio %d (sigo)", e);
    // CONNECT (10)
    memset(pay, 0, sizeof(pay));
    wr32(pay, 2);                                            // NL80211_WPA_VERSION_2
    memcpy(pay + 4, n->Bssid, 6);
    pay[10] = n->Chan; pay[11] = 0;                          // auth abierta
    pay[12] = 4 | 0x80; pay[13] = (u8)((n->Grp == 2 ? 3 : 4) | 0x80); pay[14] = 2 | 0x80; pay[15] = 0; pay[16] = 0;
    pay[17] = (u8)gSsidLen; memcpy(pay + 18 + 32, gSsid, gSsidLen);
    gConnEv = -1; gDiscEv = 0; gNeedPtk = gNeedGtk = 0; gWpaErr = 0;
    e = Cmd(10, pay, 18 + 32 + 32, 5000);
    if (e || gSt) { Log(C_BAD, "  CONNECT rechazado (error %d, estado %d)", e, gSt); return -1; }
    t0 = Now();
    while (gConnEv < 0 && !gDiscEv && Now() - t0 < 10000) WfPump(0, 100, 0);
    if (gConnEv < 0) { Log(C_BAD, "  el router no contesto la asociacion%s", gDiscEv ? " (desconectado)" : ""); return -1; }
    if (gConnStatus != 0) { Log(C_BAD, "  asociacion rechazada (estado %u, codigo 802.11 %u)", gConnStatus, gConnCode); return -1; }
    Log(C_OK, "  asociado al router %02X:%02X:%02X:%02X:%02X:%02X en canal %u", gAp[0], gAp[1], gAp[2], gAp[3], gAp[4], gAp[5], n->Chan);
    // 4-way handshake
    t0 = Now();
    while (Now() - t0 < 8000 && !gDiscEv) {
        WfPump(0, 200, 1);
        if (gWpaErr) break;
        if (gNeedPtk) {
            gNeedPtk = 0;
            e = InstallKey(1, 0, gAp, NULL, 4, gWpa.ptk + 32, 16);
            Log(e ? C_BAD : C_OK, "  clave del router instalada (PTK) %s", e ? "FALLO" : "OK");
        }
        if (gNeedGtk) {
            gNeedGtk = 0;
            e = InstallKey(0, (u8)gWpa.gtk_idx, NULL, gWpa.rsc, gWpa.gtk_len == 32 ? 3 : 4, gWpa.gtk, (u8)gWpa.gtk_len);
            Log(e ? C_BAD : C_OK, "  clave de grupo instalada (GTK %u) %s", gWpa.gtk_idx, e ? "FALLO" : "OK");
            if (!e && gWpa.state == 3) break;
        }
    }
    if (gWpaErr) {
        Log(C_BAD, "  error en el handshake: %s", gWpaErr == WPA_ERR_MIC ? "MIC MALO = LA CLAVE DE wifi_config.txt ESTA MAL (o el nombre de la red)" : "formato/version no soportado");
        return -1;
    }
    if (gWpa.state != 3) { Log(C_BAD, "  el handshake no termino (EAPOL recibidos %u, estado %d%s)", gRxEapol, gWpa.state, gDiscEv ? ", desconectado" : ""); return -1; }
    Log(C_OK, "  CONECTADO CON WPA2 (LUT %u%s)", gLut, gLutSeen ? "" : " sin evento");
    return 0;
}
static void Ip(char *b, const u8 *a) { wsprintfA(b, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]); }
static int Internet(void)
{
    char a[20], b[20], c[20]; u32 t0, i; int ok = 0;
    Log(C_TITLE, "== PASO 6: pedir IP (DHCP) y probar internet ==");
    SystemFunction036(&gXid, 4);
    {
        static const char *nm[3] = { "comando, respuesta directa", "comando, respuesta broadcast", "canal de datos, respuesta directa" };
        int k;
        gDhcpState = 1;
        for (k = 0; k < 3 && gDhcpState == 1; k++) {
            gDhcpBcast = (k == 1); gDhcpViaData = (k == 2);
            SendDhcp(1);
            t0 = Now(); while (gDhcpState == 1 && Now() - t0 < 4000) WfPump(0, 100, 0);
            Log(gDhcpState == 2 ? C_OK : C_INFO, "  DHCP por %s: %s", nm[k], gDhcpState == 2 ? "OFERTA!" : "nada");
        }
        gDhcpViaData = (k == 3);
        Log(C_INFO, "  recibido: %u directos, %u multicast, %u broadcast. Respuestas TX del chip %u (malas %u)", gRxUni, gRxMcast, gRxBcast, gTxRsp, gTxRspBad);
    }
    if (gDhcpState != 2) { Log(C_BAD, "  el router no ofrecio IP (recibidos %u, enviados cmd %u datos %u, errores %u, creditos %s %u/%u/%u/%u)", gRxData, gTxCmd, gTxData, gTxErr,
        gCreditSeen ? "SI" : "NO", gCredit[0], gCredit[1], gCredit[2], gCredit[3]); return -1; }
    gDhcpState = 3; SendDhcp(3);
    t0 = Now(); while (gDhcpState == 3 && Now() - t0 < 5000) WfPump(0, 100, 0);
    if (gDhcpState != 4) { Log(C_BAD, "  el router no confirmo la IP"); return -1; }
    Ip(a, gMyIp); Ip(b, gGw); Ip(c, gDns);
    Log(C_OK, "  IP %s  puerta %s  DNS %s", a, b, c);
    SendArp(1, (const u8 *)"\0\0\0\0\0\0", gGw, kBcast);
    t0 = Now(); while (!gGwMacOk && Now() - t0 < 3000) WfPump(0, 50, 0);
    if (!gGwMacOk) { Log(C_BAD, "  el router no contesto ARP"); return -1; }
    for (i = 0; i < 4; i++) {
        u8 ic[40]; static const u8 g8[4] = { 8, 8, 8, 8 };
        memset(ic, 0, sizeof(ic)); ic[0] = 8; pbe16(ic + 4, 0x5753); gPingSeq = (u16)(i + 1); pbe16(ic + 6, gPingSeq);
        memcpy(ic + 8, "WINSOC-TIGRILLO-PING-0123456789", 32); pbe16(ic + 2, Csum(ic, 40, 0));
        gPingGot = 0; gPingT0 = Now(); SendIp(gGwMac, gMyIp, g8, 1, ic, 40);
        t0 = Now(); while (!gPingGot && Now() - t0 < 2000) WfPump(0, 20, 0);
        if (i == 0) Log(C_INFO, "    (enviados cmd %u datos %u, errores %u, creditos %s %u/%u/%u/%u)", gTxCmd, gTxData, gTxErr, gCreditSeen ? "SI" : "NO", gCredit[0], gCredit[1], gCredit[2], gCredit[3]);
        if (gPingGot) { ok++; Log(C_OK, "  ping 8.8.8.8: respuesta en %u ms", gPingMs); } else Log(C_WARN, "  ping 8.8.8.8: sin respuesta");
    }
    {
        u8 q[64]; u32 o = 12; static const char *nm[2] = { "www", "google" };
        memset(q, 0, sizeof(q)); q[0] = 0x57; q[1] = 0x53; q[2] = 1; q[5] = 1;
        q[o++] = 3; memcpy(q + o, nm[0], 3); o += 3; q[o++] = 6; memcpy(q + o, nm[1], 6); o += 6; q[o++] = 3; memcpy(q + o, "com", 3); o += 3; q[o++] = 0;
        q[o++] = 0; q[o++] = 1; q[o++] = 0; q[o++] = 1;
        gDnsGot = 0; SendUdp(gGwMac, gMyIp, gDns, 5353, 53, q, o);
        t0 = Now(); while (!gDnsGot && Now() - t0 < 3000) WfPump(0, 20, 0);
        if (gDnsGot) { Ip(a, gDnsAns); Log(C_OK, "  DNS: www.google.com = %s", a); ok++; } else Log(C_WARN, "  DNS sin respuesta");
    }
    return ok ? 0 : -1;
}

#ifndef WIFID
void __stdcall Inicio(void)
{
    DWORD r; u32 ver = 0; NET *n; int ok = 0; char *p;
    AllocConsole();
    gCon = GetStdHandle(STD_OUTPUT_HANDLE);
    SetConsoleTitleA("WINSOC - WiFi (hito 5)");
    QueryPerformanceFrequency(&gQf);
    GetModuleFileNameA(NULL, gDir, MAX_PATH);
    p = gDir + slen(gDir); while (p > gDir && p[-1] != '\\') p--; *p = 0;
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    Log(C_TITLE, "WINSOC wifi.exe v1.7 - HITO 5: conectar y probar internet");
    if (ReadConfig() || !gSsidLen || !gPassLen) { Log(C_BAD, "Falta wifi_config.txt con RED= y CLAVE= (junto a wifi.exe)."); goto fin; }
    if (gPassLen >= 12 && !memcmp(gPass, "ESCRIBE_AQUI", 12)) { Log(C_BAD, "Abre wifi_config.txt y cambia ESCRIBE_AQUI_LA_CLAVE por la clave real del WiFi."); goto fin; }
    Log(C_INFO, "Red: %s   (clave: %u caracteres, no se muestra)", gSsid, gPassLen);
    { BOOLEAN old; RtlAdjustPrivilege(10, TRUE, FALSE, &old); }   // SeLoadDriverPrivilege: el driver la exige
    gDev = CreateFileA("\\\\.\\WinsocWifi", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (gDev == INVALID_HANDLE_VALUE) { Log(C_BAD, "No pude abrir WinsocWifiHw (error %u). Corre WIFI_PROBAR.bat como administrador.", GetLastError()); goto fin; }
    DeviceIoControl(gDev, IOCTL_W_VER, NULL, 0, &ver, 4, &r, NULL);
    Log(C_INFO, "Driver WinsocWifiHw version %X", ver);
    {
        DWORD m = 0, d = 0, sz = 4; HKEY k;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\WinsocWifiHw\\Diag", 0, KEY_READ, &k) == 0) {
            RegQueryValueExA(k, "Mapas", NULL, NULL, (LPBYTE)&m, &sz); sz = 4;
            RegQueryValueExA(k, "Dma", NULL, NULL, (LPBYTE)&d, &sz); RegCloseKey(k);
        }
        Log((m == 0x3F && d == 3) ? C_OK : C_BAD, "  bloques mapeados %X (debe ser 3F), DMA %u (debe ser 3)", m, d);
        if (m != 0x3F || d != 3) goto fin;
    }
    if (PowerAndEnumerate() || LoadFirmware() || OpenWifi()) goto fin;
    n = Scan();
    if (!n) { Log(C_BAD, "No encontre la red \"%s\" (revisa mayusculas/espacios en wifi_config.txt)", gSsid); goto fin; }
    if (Connect(n)) goto fin;
    if (Internet() == 0) ok = 1;
fin:
    Log(ok ? C_OK : C_BAD, ok ? "RESULTADO: HAY INTERNET POR EL WIFI DE LA TABLET!" : "RESULTADO: no llego hasta el final (manda foto de esta ventana)");
    if (gDev != INVALID_HANDLE_VALUE) { if (gConnEv == 1 && !gDiscEv) { u8 d[2] = { 3, 0 }; Cmd(13, d, 2, 2000); } CloseHandle(gDev); }
    SecureZeroMemory(gPass, sizeof(gPass));
    SaveLog();
    Log(C_INFO, "(resultado guardado en el Escritorio: wifi_resultado.txt)  Presiona Enter para cerrar.");
    { char c[4]; HANDLE in = GetStdHandle(STD_INPUT_HANDLE); ReadConsoleA(in, c, 1, &r, NULL); }
    ExitProcess(0);
}
#endif
