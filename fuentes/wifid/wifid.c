/*
  WINSOC - wifid.exe v1: servicio del WiFi (HITO 6).
  Corre escondido como SYSTEM desde que prende Windows (tarea programada "WINSOC WiFi").
   - enciende el chip, carga el firmware, busca las redes de C:\WinsocWifi\usuario\wifi_config.txt
     (puede haber varias RED=/CLAVE=; se conecta a la conocida con mejor senal)
   - WPA2 (suplicante propio), y luego hace de puente entre el chip y el adaptador
     "WINSOC WiFi" (WinsocNet.sys): Windows pone la IP, DNS, etc. como con un cable.
   - si se cae la red o cambias wifi_config.txt, se reconecta solo.
  Estado: C:\WinsocWifi\estado.txt   Registro: C:\WinsocWifi\wifid_log.txt
*/
#define WIFID 1
// v1.6: lo unico que escribe el usuario va en \usuario; el resto de C:\WinsocWifi es de solo lectura (este programa corre como SYSTEM)
#define DIR_U "C:\\WinsocWifi\\usuario\\"
#include "wifi_main.c"
#include "bt_part.c"
UINT WINAPI timeBeginPeriod(UINT uPeriod);

#define DIR_W  "C:\\WinsocWifi\\"
#define IOCTL_NET_READ  CTL_CODE(FILE_DEVICE_NETWORK, 0xA00, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NET_WRITE CTL_CODE(FILE_DEVICE_NETWORK, 0xA01, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NET_LINK  CTL_CODE(FILE_DEVICE_NETWORK, 0xA02, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NET_INFO  CTL_CODE(FILE_DEVICE_NETWORK, 0xA03, METHOD_BUFFERED, FILE_ANY_ACCESS)

static HANDLE gLogH = INVALID_HANDLE_VALUE, gNet = INVALID_HANDLE_VALUE;
static void LogFile(const char *b, int n)
{
    DWORD w; SYSTEMTIME t; char ts[32]; int k;
    if (gLogH == INVALID_HANDLE_VALUE) return;
    GetLocalTime(&t);
    k = wsprintfA(ts, "%02u:%02u:%02u ", t.wHour, t.wMinute, t.wSecond);
    WriteFile(gLogH, ts, k, &w, NULL); WriteFile(gLogH, b, n, &w, NULL);
}
static void Estado(const char *fmt, ...)
{
    char b[1200]; DWORD w; int n; va_list ap; HANDLE h; SYSTEMTIME t;
    GetLocalTime(&t);
    n = wsprintfA(b, "WINSOC WiFi - %02u/%02u %02u:%02u:%02u\r\n", t.wDay, t.wMonth, t.wHour, t.wMinute, t.wSecond);
    va_start(ap, fmt); n += wvsprintfA(b + n, fmt, ap); va_end(ap);
    b[n++] = '\r'; b[n++] = '\n';
    h = CreateFileA(DIR_W "estado.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, b, n, &w, NULL); CloseHandle(h); }
}

// ---------------------------------------------------------------- comunicacion con redes.exe (archivos en C:\WinsocWifi)
static char gPref[33]; static int gPaused; static NET gCur;
static void EstadoApp(const char *st, const NET *n)
{
    char b[300]; DWORD w; HANDLE h; int k;
    k = wsprintfA(b, "ESTADO=%s\r\nRED=%s\r\nSENAL=%d\r\nCANAL=%u\r\n", st, n ? n->Ssid : "", n ? n->Rssi : 0, n ? n->Chan : 0);
    h = CreateFileA(DIR_W "estado_app.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, b, k, &w, NULL); CloseHandle(h); }
}
static int IsKnown(const NET *n);
static void WriteRedes(void)
{
    static char b[8192]; DWORD w; HANDLE h; u32 i, k = 0;
    for (i = 0; i < gNetCount && k < sizeof(b) - 200; i++) {
        NET *n = &gNets[i]; const char *sec;
        if (!n->SsidLen) continue;
        sec = n->Rsn ? ((n->Akm & 4) ? "WPA2" : ((n->Akm & 0x100) ? "WPA3" : "RSN")) : (n->Wpa1 ? "WPA1" : (n->Privacy ? "WEP" : "ABIERTA"));
        k += wsprintfA(b + k, "%s\t%d\t%u\t%s\t%u\r\n", n->Ssid, n->Rssi, n->Chan, sec, IsKnown(n));
    }
    h = CreateFileA(DIR_W "redes.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, b, k, &w, NULL); CloseHandle(h); }
}
// pedido.txt: BUSCAR / CONECTAR=<red> / DESCONECTAR. Devuelve 1 buscar, 2 conectar, 3 desconectar
static int Pedido(void)
{
    char b[80]; DWORD r = 0; HANDLE h; int c = 0; u32 i;
    h = CreateFileA(DIR_U "pedido.txt", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ReadFile(h, b, sizeof(b) - 1, &r, NULL); CloseHandle(h); DeleteFileA(DIR_U "pedido.txt");
    b[r] = 0; for (i = 0; i < r; i++) if (b[i] == '\r' || b[i] == '\n') { b[i] = 0; break; }
    if (!memcmp(b, "BUSCAR", 6)) c = 1;
    else if (!memcmp(b, "CONECTAR=", 9)) { lstrcpynA(gPref, b + 9, 33); gPaused = 0; c = 2; }
    else if (!memcmp(b, "DESCONECTAR", 11)) { gPaused = 1; c = 3; }
    if (c) Log(C_INFO, "pedido de la app: %s", b);
    return c;
}
static int PumpAvail(void); static int gChipBad;
static int WaitPedido(u32 ms)
{
    // v1.5: mientras no hay WiFi el Bluetooth (mismo chip) sigue atendido
    u32 t0 = Now(), tP = 0, errs = 0, quieto = 0; int c, got;
    if (!gBtTested) BtTest();
    while (Now() - t0 < ms) {
        if (Now() - tP > 300) { tP = Now(); if ((c = Pedido()) != 0) return c; }
        got = PumpAvail();
        if (got < 0) { if (++errs > 50) { Log(C_BAD, "el chip dejo de responder: reinicio"); gChipBad = 1; return 0; } }
        else errs = 0;
        BtPoll();
        quieto = got > 0 ? 0 : quieto + 1;
        if (quieto) Sleep(quieto < 50 ? 1 : 8);
    }
    return 0;
}
// ---------------------------------------------------------------- redes conocidas
#include "clave.h"
#define MAXK 8
static char kSsid[MAXK][33], kPass[MAXK][65]; static u32 kSsidLen[MAXK], kPassLen[MAXK], kN;
static FILETIME gCfgTime;
static int CfgChanged(void)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(DIR_U "wifi_config.txt", GetFileExInfoStandard, &a)) return 0;
    return memcmp(&a.ftLastWriteTime, &gCfgTime, sizeof(FILETIME)) != 0;
}
static int ReadKnown(void)
{
    char p[MAX_PATH]; HANDLE h; DWORD sz, r; u8 *f; u32 i = 0, len; WIN32_FILE_ATTRIBUTE_DATA a;
    kN = 0;
    if (GetFileAttributesExA(DIR_U "wifi_config.txt", GetFileExInfoStandard, &a)) gCfgTime = a.ftLastWriteTime;
    wsprintfA(p, DIR_U "wifi_config.txt");
    h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    sz = GetFileSize(h, NULL); if (sz > 65536) sz = 65536;
    f = (u8 *)VirtualAlloc(NULL, sz + 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!f || !ReadFile(h, f, sz, &r, NULL)) { CloseHandle(h); return -1; }
    CloseHandle(h); len = r;
    while (i < len) {
        u32 s = i, e, k;
        while (i < len && f[i] != '\n') i++;
        e = i++; while (e > s && f[e - 1] == '\r') e--;               // un nombre de red puede terminar en espacio
        if (e - s >= 4 && !memcmp(f + s, "RED=", 4) && kN < MAXK) {
            s += 4; for (k = 0; s < e && k < 32; s++) kSsid[kN][k++] = (char)f[s];
            kSsid[kN][k] = 0; kSsidLen[kN] = k; kPassLen[kN] = 0; kN++;
        } else if (e - s >= 6 && !memcmp(f + s, "CLAVE=", 6) && kN) {
            while (e > s + 6 && (f[e - 1] == ' ' || f[e - 1] == '\t')) e--;
            s += 6; for (k = 0; s < e && k < 64; s++) kPass[kN - 1][k++] = (char)f[s];
            kPass[kN - 1][k] = 0; kPassLen[kN - 1] = k;
        } else if (e - s > 7 && !memcmp(f + s, "CLAVEX=", 7) && kN) {      // v1.6: cifrada por Windows
            kPassLen[kN - 1] = (u32)ClvAbre((char *)f + s + 7, (int)(e - s - 7), kPass[kN - 1], 65);
            if (!kPassLen[kN - 1]) Log(C_BAD, "no pude abrir la clave guardada de %s: escribela otra vez en WiFi - mis redes", kSsid[kN - 1]);
        }
    }
    SecureZeroMemory(f, len); VirtualFree(f, 0, MEM_RELEASE);
    for (i = 0; i < kN; i++) if (kPassLen[i] >= 12 && !memcmp(kPass[i], "ESCRIBE_AQUI", 12)) kPassLen[i] = 0;
    return 0;
}

// ---------------------------------------------------------------- adaptador WINSOC WiFi
static u8 gNetOut[16384]; static u32 gNetOutN;
static u8 gNetIn[32768];
static u64 gBrTx, gBrRx;
static void NetFlush(void)
{
    DWORD r;
    if (gNetOutN) { DeviceIoControl(gNet, IOCTL_NET_WRITE, gNetOut, gNetOutN, NULL, 0, &r, NULL); gNetOutN = 0; }
}
static void NetQueue(const u8 *e, u32 len)
{
    if (len > 1514) return;
    if (gNetOutN + 2 + len > sizeof(gNetOut)) NetFlush();
    *(u16 *)(gNetOut + gNetOutN) = (u16)len; memcpy(gNetOut + gNetOutN + 2, e, len); gNetOutN += 2 + len; gBrRx++;
}
static void NetLink(int up) { DWORD r; u32 v = up ? 1 : 0; DeviceIoControl(gNet, IOCTL_NET_LINK, &v, 4, NULL, 0, &r, NULL); }
// DHCP de Windows: pedir respuesta directa (flag broadcast = 0) y checksum UDP 0 (valido en IPv4)
static void FixDhcp(u8 *e, u32 len)
{
    u32 hl;
    if (len < 14 + 20 + 8 + 12 || e[12] != 0x08 || e[13] != 0x00 || e[23] != 17) return;
    hl = (e[14] & 15) * 4;
    if (len < 14 + hl + 8 + 12) return;
    if (be16(e + 14 + hl) != 68 || be16(e + 14 + hl + 2) != 67) return;
    e[14 + hl + 8 + 10] &= 0x7F;
    e[14 + hl + 6] = 0; e[14 + hl + 7] = 0;
}
// lee lo que haya en el chip sin esperar (maximo 64 paquetes)
static int PumpAvail(void)
{
    u32 next = 0, total = 3 * WF_BLK, puh, len, ch, n; int e; u8 *d;
    gPumpDepth++;
    for (n = 0; n < 64; n++) {
        e = RxPoll(next != 0, gRx);
        if (e == 1) break;
        if (e) { gPumpDepth--; return -1; }
        next = rd32(gRx + total - 4);
        puh = rd32(gRx);
        if ((puh >> 28) == 0xF || (puh & (1u << 23)) || puh == 0) { if (!next) break; continue; }
        len = (puh >> 7) & 0xFFFF; ch = ((puh >> 24) & 0xF) + 12; d = gRx + 4;
        if (len > 1676) continue;
        if (ch == 22 && len >= 12) { if ((d[0] & 7) == 1) OnEvent(d[1], d + 12, len - 12); }
        else if (ch == 24 && len >= 28) OnRxData(d, len);
        else if (ch == 17 && len) OnBtRx(d, len);
        if (!next) break;
    }
    gPumpDepth--;
    return (int)n;
}

static int IsKnown(const NET *n)
{
    u32 k;
    for (k = 0; k < kN; k++) if (kPassLen[k] && n->SsidLen == kSsidLen[k] && !memcmp(n->Ssid, kSsid[k], kSsidLen[k])) return 1;
    return 0;
}
static NET *PickKnown(int *idx)
{
    u32 i, k; NET *best = NULL;
    if (gPref[0]) for (i = 0; i < gNetCount; i++) for (k = 0; k < kN; k++)
        if (kPassLen[k] && !lstrcmpA(gNets[i].Ssid, gPref) && gNets[i].SsidLen == kSsidLen[k] && !memcmp(gNets[i].Ssid, kSsid[k], kSsidLen[k]) &&
            gNets[i].Rsn && (gNets[i].Akm & 4) && (!best || gNets[i].Rssi > best->Rssi)) { best = &gNets[i]; *idx = (int)k; }
    if (best) return best;
    for (i = 0; i < gNetCount; i++)
        for (k = 0; k < kN; k++)
            if (kPassLen[k] && gNets[i].SsidLen == kSsidLen[k] && !memcmp(gNets[i].Ssid, kSsid[k], kSsidLen[k]) &&
                gNets[i].Rsn && (gNets[i].Akm & 4) && (!best || gNets[i].Rssi > best->Rssi)) { best = &gNets[i]; *idx = (int)k; }
    return best;
}
static void Bridge(NET *n0)
{
    NET *n = &gCur; u32 tPed = Now();
    gCur = *n0;
    u32 tStat = Now(), tCfg = Now(), errs = 0, ePump = 0, eSend = 0, eLog = 0, quieto = 0; int idle = 0;
    gBridge = 1; gNetOutN = 0;
    NetLink(1);
    Log(C_OK, "puente activo: Windows ya puede usar el adaptador WINSOC WiFi");
    if (!gBtTested) BtTest();
    EstadoApp("CONECTADO", n);
    while (!gDiscEv) {
        DWORD r = 0; u32 wait, pos = 0; int got;
        /* v1.4 (15-dic): en reposo esperar 8 ms en vez de 1 ms. Con 1 ms el puente daba ~1000 vueltas por segundo
           (dos IOCTL cada una) y gastaba ~30 % de CPU sin trafico. Cualquier paquete vuelve a 0/1 ms al instante;
           lo que Windows quiere mandar despierta la espera de una vez (TxEvent del driver). */
        quieto = idle ? quieto + 1 : 0;
        wait = !idle ? 0 : quieto < 50 ? 1 : 8;
        idle = 1;
        if (DeviceIoControl(gNet, IOCTL_NET_READ, &wait, 4, gNetIn, sizeof(gNetIn), &r, NULL) && r) {
            while (pos + 2 <= r) {
                u32 l = *(u16 *)(gNetIn + pos);
                if (pos + 2 + l > r) break;
                FixDhcp(gNetIn + pos + 2, l);
                { int e = SendData(gNetIn + pos + 2, l);
                  if (!e) gBrTx++;
                  else if (e != -50) { eSend++; if (eLog++ < 8) Log(C_WARN, "error al enviar %d (INT %08X), largo %u", e, gEInt, l); } }
                pos += 2 + l;
            }
            idle = 0;
        }
        got = PumpAvail();
        if (got < 0) { ePump++; if (++errs > 50) { Log(C_BAD, "demasiados errores leyendo el chip (INT %08X): reinicio", gLastInt); gChipBad = 1; break; } }
        else { if (got > 0) idle = 0; errs = 0; }
        NetFlush();
        BtPoll();
        if (gNeedPtk) {   // el router renovo la clave de la tablet (raro)
            gNeedPtk = 0;
            if (InstallKey(1, 0, gAp, NULL, 4, gWpa.ptk + 32, 16)) Log(C_BAD, "fallo instalar la clave renovada"); else Log(C_OK, "clave de la tablet renovada");
        }
        if (gNeedGtk) {   // cambio de clave de grupo del router
            gNeedGtk = 0;
            if (InstallKey(0, (u8)gWpa.gtk_idx, NULL, gWpa.rsc, gWpa.gtk_len == 32 ? 3 : 4, gWpa.gtk, (u8)gWpa.gtk_len)) Log(C_BAD, "fallo instalar GTK nueva");
            else Log(C_OK, "clave de grupo renovada (GTK %u)", gWpa.gtk_idx);
        }
        if (Now() - tStat > 5000) {
            tStat = Now();
            EstadoApp("CONECTADO", n);
            Estado("CONECTADO a %s (canal %u, senal %d dBm), bus %s\r\nEnviados %u, recibidos %u, broadcast %u\r\nCreditos %u/%u/%u/%u, sin credito %u, errores envio %u (ultimo %d INT %08X), errores lectura %u",
                   n->Ssid, n->Chan, n->Rssi, gBusFast == 2 ? "4 bits rapido" : gBusFast ? "4 bits" : "1 bit", (u32)gBrTx, (u32)gBrRx, gRxBcast, gCredit[0], gCredit[1], gCredit[2], gCredit[3], gTxNoCred, eSend, gELast, gEInt, ePump);
        }
        if (Now() - tPed > 700) {
            int c; tPed = Now(); c = Pedido();
            if (c == 1) { Scan(); WriteRedes(); }
            else if (c == 2 && lstrcmpA(gPref, gCur.Ssid)) { Log(C_INFO, "cambio de red pedido: %s", gPref); break; }
            else if (c == 3) break;
        }
        if (Now() - tCfg > 5000) { tCfg = Now(); if (CfgChanged()) { Log(C_INFO, "wifi_config.txt cambio: reconecto"); break; } }
    }
    NetLink(0); gBridge = 0;
    if (gDiscEv) Log(C_WARN, "desconectado por el router (razon %u)", gDiscReason);
    if (!gDiscEv) { u8 d[2] = { 3, 0 }; Cmd(13, d, 2, 2000); }
}

// la direccion la tiene el driver de red (WinsocNet la lee del registro: el instalador pone una distinta en cada tablet)
static void MacPropia(void)
{
    static const u8 z[6]; u8 b[8 + 6 * 8]; DWORD r = 0;
    if (DeviceIoControl(gNet, IOCTL_NET_INFO, NULL, 0, b, sizeof(b), &r, NULL) && r >= 6 && memcmp(b, z, 6)) { memcpy(gMac, b, 6); return; }
    if (!memcmp(gMac, z, 6)) { static const u8 f[6] = { 0x02, 0x00, 0x57, 0x53, 0x4F, 0x43 }; memcpy(gMac, f, 6); }
}
static char gIniB[32768]; static u32 gIniL;
static int LeeIni(const char *n)
{
    char p[MAX_PATH]; HANDLE h; DWORD r = 0;
    lstrcpyA(p, DIR_W); lstrcpyA(p + slen(p), n); gIniL = 0;
    h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ReadFile(h, gIniB, sizeof(gIniB), &r, NULL); CloseHandle(h); gIniL = r; return r > 0;
}
// 1 = el WiFi se puede configurar (el Bluetooth aparte, en gRadioBt)
static int LeeRadio(void)
{
    static const char *w[2] = { "wifi_board_config.ini", "wifi_board_config_aa.ini" }; int i, a, b, c, d;
    for (i = 0; i < 2; i++) {
        if (!LeeIni(w[i])) return 0;
        a = RiLee(gIniB, gIniL, kRiW1, 1, 0, gRadio1[i], RI_S1); b = RiLee(gIniB, gIniL, kRiW2, 2, 0, gRadio2[i], RI_S2);
        c = RiLee(gIniB, gIniL, 0, 0, "rf_config", gRadio3[i], RI_S3); gRadio3N[i] = c > 0 ? (c > RI_S3 ? RI_S3 : (u32)c) : 0;
        if (a < 40 || b < 100 || c < 1) { Log(C_BAD, "%s incompleto (%d/%d/%d campos)", w[i], a, b, c); return 0; }
    }
    a = LeeIni("bt_configure_pskey.ini") ? RiLee(gIniB, gIniL, kRiPs, 0, 0, gRadioPs, RI_PS) : 0;
    d = LeeIni("bt_configure_rf.ini") ? RiLee(gIniB, gIniL, kRiRf, 0, 0, gRadioRf, RI_RF) : 0;
    gRadioBt = a >= 40 && d >= 19;
    Log(gRadioBt ? C_OK : C_WARN, "calibracion de esta tablet leida (WiFi OK, Bluetooth %d/%d campos)", a, d);
    return 1;
}

void __stdcall Inicio(void)
{
    u32 tries = 0, sinRed = 0;
    CreateMutexA(NULL, TRUE, "Global\\WinsocWifiD");
    if (GetLastError() == ERROR_ALREADY_EXISTS) ExitProcess(0);
    CreateDirectoryA(DIR_W, NULL);
    gLogH = CreateFileA(DIR_W "wifid_log.txt", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    QueryPerformanceFrequency(&gQf);
    timeBeginPeriod(1);
    lstrcpyA(gDir, DIR_W);
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    { BOOLEAN old; RtlAdjustPrivilege(10, TRUE, FALSE, &old); }
    Log(C_TITLE, "wifid v1.7 arrancando");
    Estado("Arrancando...");
    for (;;) {
        if (gDev == INVALID_HANDLE_VALUE) gDev = CreateFileA("\\\\.\\WinsocWifi", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (gNet == INVALID_HANDLE_VALUE) gNet = CreateFileA("\\\\.\\WinsocNet", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (gDev != INVALID_HANDLE_VALUE && gNet != INVALID_HANDLE_VALUE) break;
        Estado("Esperando drivers (WinsocWifiHw %s, adaptador WINSOC WiFi %s)", gDev != INVALID_HANDLE_VALUE ? "OK" : "NO", gNet != INVALID_HANDLE_VALUE ? "OK" : "NO");
        Sleep(3000);
    }
    while (!LeeRadio()) { Estado("Falta la calibracion de radio de la tablet (wifi_board_config.ini en C:\\WinsocWifi)."); Sleep(5000); }
    for (;;) {
        // 1) chip
        BtOlvidar();
        Estado("Encendiendo el chip WiFi...");
        gCtx = 0; gLut = 0xFF; gLutSeen = 0; memset(gCredit, 0, sizeof(gCredit)); gCreditSeen = 0;
        if (PowerAndEnumerate() || LoadFirmware() || OpenWifi()) {
            tries++;
            Estado("El chip no arranco (intento %u). Reintento en 15 s.", tries);
            Sleep(15000);
            continue;
        }
        tries = 0;
        // 2) buscar / conectar / puente, mientras el chip responda
        for (;;) {
            NET *n; int k = -1, e;
            if (gChipBad) { gChipBad = 0; break; }
            ReadKnown();
            Estado("Buscando redes...");
            EstadoApp(gPaused ? "DESCONECTADO" : "BUSCANDO", NULL);
            gSsidLen = 0; gSsid[0] = 0;
            n = Scan();
            if (!gNetCount && !gScanDone) { Log(C_BAD, "el escaneo no respondio: reinicio el chip"); break; }
            WriteRedes();
            if (gPaused) { Estado("Desconectado (lo pediste desde la app). Toca una red para conectar."); EstadoApp("DESCONECTADO", NULL); WaitPedido(60000); continue; }
            n = PickKnown(&k);
            if (!n) { Estado("No veo ninguna red conocida. Busco otra vez en 15 s.\r\n(redes guardadas: %u)", kN); EstadoApp("SIN_RED", NULL); if (WaitPedido(++sinRed > 8 ? 30000 : 15000)) sinRed = 0; continue; }
            sinRed = 0;
            memcpy(gSsid, kSsid[k], kSsidLen[k] + 1); gSsidLen = kSsidLen[k];
            memcpy(gPass, kPass[k], kPassLen[k] + 1); gPassLen = kPassLen[k];
            SecureZeroMemory(kPass, sizeof(kPass));
            Estado("Conectando a %s (%d dBm)...", n->Ssid, n->Rssi);
            EstadoApp("CONECTANDO", n);
            e = Connect(n);
            SecureZeroMemory(gPass, sizeof(gPass));
            if (e) {
                Estado("No pude conectar a %s (mira wifid_log.txt). Reintento en 5 s.", n->Ssid);
                if (gWpaErr == WPA_ERR_MIC) { Estado("La CLAVE de %s parece incorrecta.", n->Ssid); EstadoApp("CLAVE_MALA", n); }
                else EstadoApp("FALLO", n);
                { u8 d[2] = { 3, 0 }; Cmd(13, d, 2, 2000); }
                WaitPedido(gWpaErr == WPA_ERR_MIC ? 20000 : 5000);
                continue;
            }
            Bridge(n);
            Estado("Desconectado. Reconectando...");
            EstadoApp(gPaused ? "DESCONECTADO" : "BUSCANDO", NULL);
            Sleep(1000);
            if (gChipBad) { gChipBad = 0; break; }
        }
    }
}
