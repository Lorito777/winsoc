// ---------------------------------------------------------------- Bluetooth (mismo chip Marlin3, canales SDIO 3 = TX, 17 = RX)
// Paquetes H4: [tipo 1=comando 2=ACL 4=evento][HCI...]. El driver WinsocBt.sys (Bluetooth de Windows) los pasa por
// \\.\WinsocBt: IOCTL_WBT_TX = Windows -> chip (devuelve 0 bytes si no hay), IOCTL_WBT_RX = chip -> Windows.
#define IOCTL_WBT_TX CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB01, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_WBT_RX CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB02, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_WBT_STAT CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB03, METHOD_BUFFERED, FILE_ANY_ACCESS)
static HANDLE gBt = INVALID_HANDLE_VALUE; static u32 gBtTx, gBtRx, gBtLogN, gBtTry, gBtTested; static int gBtVer = -1;
static u8 gBtAddr[6]; static int gBtAddrOk;
// Lo que se puede escribir en el registro: sin claves de emparejamiento ni el contenido de los datos (lo que se teclea va ahi)
static void BtTexto(char *h, const u8 *d, u32 len)
{
    u32 i, k = 0, n = len > 40 ? 40 : len; int corto = 0; u16 op = len >= 3 ? (u16)(d[1] | (d[2] << 8)) : 0;
    if (n && d[0] == 2) corto = 1;                                                     // datos: solo la cabecera
    if (n && d[0] == 3) corto = 1;                                                     // voz
    if (n && d[0] == 1 && (op == 0x040B || op == 0x040D || op == 0x0C11 || (op >= 0x0428 && op <= 0x0430) || (op >> 10) == 8)) corto = 1;   // claves, PIN y LE
    if (len >= 2 && d[0] == 4 && (d[1] == 0x18 || d[1] == 0x15 || d[1] == 0x3B || d[1] == 0x3E)) corto = 1;                         // avisos con claves y LE
    if (len >= 6 && d[0] == 4 && d[1] == 0x0E && ((d[5] >> 2) == 8 || (d[4] == 0x57 && d[5] == 0x0C) || (d[4] == 0x7D && d[5] == 0x0C))) corto = 1;   // respuestas LE y OOB
    if (corto && n > 5) n = 5;
    for (i = 0; i < n; i++) k += wsprintfA(h + k, "%02X ", d[i]);
    if (corto && len > n) wsprintfA(h + k, "(resto oculto)");
    else h[k] = 0;
}
static int BtSend(const u8 *h4, u32 len)
{
    static u8 tx[WF_BLK * 4];
    u32 tot;
    if (len == 0 || len + 8 > sizeof(tx)) return -1;
    memset(tx, 0, sizeof(tx));
    wr32(tx, (len << 7) | (3u << 24));
    memcpy(tx + 4, h4, len);
    wr32(tx + 4 + ((len + 3) & ~3u), 1u << 23);
    tot = 4 + ((len + 3) & ~3u) + 4;
    tot = ((tot + WF_BLK - 1) / WF_BLK) * WF_BLK;
    gBtTx++;
    { static u32 nAo; if (h4[0] == 2 && ++nAo <= 25) { char h[200]; BtTexto(h, h4, len); Log(C_INFO, "BT acl-> %u: %s", len, h); } }
    if (len >= 3 && h4[0] == 1 && h4[2] != 0x20 && !(h4[2] == 0x04 && h4[1] == 0x01) && !(h4[2] == 0x04 && h4[1] == 0x02)) {
        char h[200]; BtTexto(h, h4, len); Log(C_INFO, "BT cmd: %s", h); }
    if (gBtTx < 80) { char h[200]; BtTexto(h, h4, len); Log(C_INFO, "BT -> %u bytes: %s", len, h); }
    return Wf53x(1, 0x20, 0, tot / WF_BLK, tx, tot);
}
static int gScSwallow, gScWant; static u8 gHeld[16]; static u32 gHeldLen;
static void OnBtPkt(const u8 *d, u32 len)
{
    DWORD r;
    // Windows prende SSP (0x0C56) pero no "Secure Connections" (0x0C7A); Android si. Lo pedimos nosotros en medio:
    // se guarda la respuesta de 0x0C56, se manda 0x0C7A, y al llegar su respuesta (que Windows no ve) se entrega la guardada.
    if (gScWant && !gScSwallow && len >= 7 && len <= sizeof(gHeld) && d[0] == 4 && d[1] == 0x0E && d[4] == 0x56 && d[5] == 0x0C) {
        static const u8 kSc[] = { 1, 0x7A, 0x0C, 1, 1 };
        memcpy(gHeld, d, len); gHeldLen = len; gScSwallow = 1; BtSend(kSc, 5); return; }
    if (gScSwallow == 1 && len >= 7 && d[0] == 4 && d[1] == 0x0E && d[4] == 0x7A && d[5] == 0x0C) {
        gScSwallow = 0; Log(C_INFO, "BT: Secure Connections (P-256) pedido, estado %u", d[6]);
        if (gHeldLen) { u32 l = gHeldLen; gHeldLen = 0; gScSwallow = 2; OnBtPkt(gHeld, l); gScSwallow = 0; }
        return; }
    gBtRx++;
    if (len >= 7 && d[0] == 4 && d[1] == 0x0E) {          // Command Complete
        u16 op = (u16)(d[4] | (d[5] << 8));
        if (op == 0x1001 && len >= 9 && d[6] == 0) gBtVer = d[7];
        if (op == 0x1009 && len >= 13 && d[6] == 0) { memcpy(gBtAddr, d + 7, 6); gBtAddrOk = 1; }
    }
    { static u32 nInq, nLe, nAcl; int interesting = 0;
      if (len >= 1 && d[0] == 2) { nAcl++; interesting = nAcl <= 25; }
      if (len >= 2 && d[0] == 4 && (d[1] == 0x02 || d[1] == 0x22 || d[1] == 0x2F)) { nInq++; interesting = nInq <= 5; }
      if (len >= 3 && d[0] == 4 && d[1] == 0x3E && (d[3] == 0x02 || d[3] == 0x0D)) { nLe++; interesting = nLe <= 5; }
      if (len >= 2 && d[0] == 4 && d[1] != 0x02 && d[1] != 0x22 && d[1] != 0x2F && d[1] != 0x3E && d[1] != 0x13 && !(d[1] == 0x0E && len > 5 && d[5] == 0x20) && !(d[1] == 0x0F && len > 6 && d[6] == 0x04 && d[5] == 0x01) && d[1] != 0x01) interesting = 1;   // fin de busqueda, estado, conexion
      if (interesting) { char h[200]; BtTexto(h, d, len); Log(C_INFO, "BT ev (inq %u, le %u, acl %u) %u: %s", nInq, nLe, nAcl, len, h); } }
    if (gBtLogN < 80) {
        char h[200]; BtTexto(h, d, len);
        gBtLogN++; Log(C_INFO, "BT <- %u bytes: %s", len, h);
    }
    if (gBt != INVALID_HANDLE_VALUE) DeviceIoControl(gBt, IOCTL_WBT_RX, (LPVOID)d, len, NULL, 0, &r, NULL);
}
static u8 gBtAcc[4096]; static u32 gBtAccN;
static u8 *ReadFileAll2(const char *p, u32 *n)
{
    static u8 b[4096]; DWORD r = 0; HANDLE h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    ReadFile(h, b, sizeof(b) - 1, &r, NULL); CloseHandle(h); *n = r; return b;
}
static int BtVsc(u16 op, const u8 *p, u32 n)
{
    static u8 c[300]; int e;
    c[0] = 1; c[1] = (u8)op; c[2] = (u8)(op >> 8); c[3] = (u8)n; memcpy(c + 4, p, n);
    e = BtSend(c, n + 4); WfPump(0, 400, 0); return e;
}
// el chip puede juntar varios paquetes H4 en un mismo paquete SDIO (o partir uno): se arma un flujo y se corta
static void OnBtRx(const u8 *d, u32 len)
{
    u8 *acc = gBtAcc; u32 n = gBtAccN;
    u32 need;
    if (n + len > sizeof(gBtAcc)) n = 0;
    memcpy(acc + n, d, len); n += len;
    for (;;) {
        if (n < 1) { gBtAccN = n; return; }
        if (acc[0] == 4) { if (n < 3) { gBtAccN = n; return; } need = 3 + acc[2]; }
        else if (acc[0] == 2) { if (n < 5) { gBtAccN = n; return; } need = 5 + (acc[3] | (acc[4] << 8)); }
        else if (acc[0] == 3) { if (n < 4) { gBtAccN = n; return; } need = 4 + acc[3]; }
        else { n = 0; { gBtAccN = n; return; } }                               // basura: se descarta
        if (n < need) { gBtAccN = n; return; }
        OnBtPkt(acc, need);
        { u32 i; for (i = 0; i + need < n; i++) acc[i] = acc[i + need]; } n -= need;
    }
}
static void BtTest(void)
{
    static const u8 kReset[] = { 1, 0x03, 0x0C, 0 }, kVer[] = { 1, 0x01, 0x10, 0 }, kAddr[] = { 1, 0x09, 0x10, 0 };
    int e1, e2, e3;
    gBtTested = 1;
    if (!gRadioBt) { Log(C_WARN, "BT: faltan bt_configure_pskey.ini / bt_configure_rf.ini en C:\\WinsocWifi: sin Bluetooth"); return; }
    Wr52(0, 0x1B0, 0x04); WfPump(0, 800, 0);          // aviso al CP: abrir Bluetooth (BT_BIN_DOWNLOAD)
    { static const u8 kEn[3] = { 0, 0, 1 }; int a, b, c;   // como libbt de Unisoc: pskey, parametros de radio y "core enable"
      static u8 ps[sizeof(gRadioPs)]; u32 plen = 176; u8 *f; u32 fl, k;
      memcpy(ps, gRadioPs, sizeof(ps));
      { int q; for (q = 0; q < 6; q++) ps[20 + q] = gMac[5 - q]; ps[20] ^= 1; }   // direccion Bluetooth = la del WiFi con el ultimo bit cambiado
      gScWant = 0;
      // C:\WinsocWifi\bt_ajustes.txt: "len 160" | "sc 1" | "p <offset dec> <byte hex>" (una por linea)
      f = ReadFileAll2("C:\\WinsocWifi\\bt_ajustes.txt", &fl);
      if (f) { char *q = (char *)f; f[fl] = 0;
        while (*q) { u32 a2 = 0, b2 = 0; char *e = q; while (*e && *e != '\n') e++;
          if (q[0] == 'l') { for (k = 4; q + k < e && q[k] >= '0' && q[k] <= '9'; k++) a2 = a2 * 10 + (q[k] - '0'); if (a2 >= 100 && a2 <= 176) plen = a2; }
          else if (q[0] == 's') gScWant = q[3] == '1';
          else if (q[0] == 'p') { char *t = q + 2; while (*t >= '0' && *t <= '9') a2 = a2 * 10 + (*t++ - '0'); while (*t == ' ') t++;
            while ((*t >= '0' && *t <= '9') || ((*t | 32) >= 'a' && (*t | 32) <= 'f')) { b2 = b2 * 16 + (*t <= '9' ? *t - '0' : (*t | 32) - 'a' + 10); t++; }
            if (a2 < sizeof(ps)) { ps[a2] = (u8)b2; } }
          q = *e ? e + 1 : e; }
        Log(C_INFO, "BT ajustes: len %u, sc %d", plen, gScWant); }
      a = BtVsc(0xFCA0, ps, plen); b = BtVsc(0xFCA2, gRadioRf, sizeof(gRadioRf)); c = BtVsc(0xFCA1, kEn, 3);
      Log(C_INFO, "BT config Unisoc: pskey %d, radio %d, enable %d", a, b, c); }
    e1 = BtSend(kReset, 4); WfPump(0, 300, 0);
    e2 = BtSend(kVer, 4);   WfPump(0, 200, 0);
    e3 = BtSend(kAddr, 4);  WfPump(0, 200, 0);
    Log(C_INFO, "BT listo: envios %d/%d/%d, version HCI %d, direccion %02X:%02X:%02X:%02X:%02X:%02X", e1, e2, e3, gBtVer,
        gBtAddr[5], gBtAddr[4], gBtAddr[3], gBtAddr[2], gBtAddr[1], gBtAddr[0]);
}
static void BtTest(void);
static void BtPoll(void)
{
    { static u32 tR; if (Now() - tR > 1500) { tR = Now();   // C:\WinsocWifi\bt_reiniciar.txt -> reinicia SOLO el Bluetooth (el WiFi sigue)
        if (DeleteFileA("C:\\WinsocWifi\\bt_reiniciar.txt")) {
            Log(C_INFO, "BT: reinicio pedido");
            if (gBt != INVALID_HANDLE_VALUE) { CloseHandle(gBt); gBt = INVALID_HANDLE_VALUE; }   // Windows quita el Bluetooth
            WfPump(0, 1500, 0); gScSwallow = 0; gHeldLen = 0; BtTest(); gBtTry = Now() - 2500; } } }
    static u8 b[1100]; DWORD r = 0; int n;
    if (!gBtTested || !gRadioBt) return;
    if (gBt == INVALID_HANDLE_VALUE) {
        if (Now() - gBtTry < 3000) return;
        gBtTry = Now();
        gBt = CreateFileA("\\\\.\\WinsocBt", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (gBt == INVALID_HANDLE_VALUE) return;
        Log(C_OK, "BT: conectado al driver WinsocBt (Bluetooth de Windows)");
    }
    { static u32 tS, lastN = 0xFFFF, nStat; static u32 st[1 + 96];
      if (Now() - tS > 4000) { tS = Now();
        if (nStat < 3 && DeviceIoControl(gBt, IOCTL_WBT_STAT, NULL, 0, st, sizeof(st), &r, NULL) && st[0] != lastN) { nStat++;
            u32 i, m = st[0] > 32 ? 32 : st[0]; char h[700]; int k = 0; lastN = st[0];
            for (i = 0; i < m && k < 650; i++) k += wsprintfA(h + k, "%X:%X:%u ", st[1 + i * 3] & 0xFFF, st[2 + i * 3], st[3 + i * 3]);
            Log(C_INFO, "BT driver: %u IOCTL de BthMini: %s", st[0], h); } } }
    for (n = 0; n < 16; n++) {
        if (!DeviceIoControl(gBt, IOCTL_WBT_TX, NULL, 0, b, sizeof(b), &r, NULL)) { CloseHandle(gBt); gBt = INVALID_HANDLE_VALUE; Log(C_WARN, "BT: se cerro el driver"); return; }
        if (!r) break;
        BtSend(b, r);

    }
}

// el chip se va a reiniciar: el Bluetooth de Windows se quita y vuelve a aparecer cuando el chip este listo
static void BtOlvidar(void)
{
    if (gBt != INVALID_HANDLE_VALUE) { CloseHandle(gBt); gBt = INVALID_HANDLE_VALUE; }
    gBtTested = 0; gBtTry = 0; gBtAccN = 0; gScSwallow = 0; gHeldLen = 0;
}
