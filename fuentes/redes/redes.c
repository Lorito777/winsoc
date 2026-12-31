/*
  WINSOC - redes.exe: icono de WiFi junto al reloj + ventana de redes (como el de Windows).
  Habla con wifid.exe por archivos en C:\WinsocWifi:
    lee  estado_app.txt (ESTADO/RED/SENAL) y redes.txt (red \t senal \t canal \t seguridad \t guardada)
    escribe usuario\pedido.txt (BUSCAR / CONECTAR=red / DESCONECTAR) y usuario\wifi_config.txt (RED= / CLAVEX= cifrada)
*/
#include <windows.h>
#include <shellapi.h>
#include "clave.h"

#define DIR_W L"C:\\WinsocWifi\\"      // solo lectura
#define US L"usuario\\"                 // lo unico que este programa puede escribir (final\permisos.cmd)
#define WM_TRAY (WM_APP + 1)
#define ID_LIST 101
#define ID_CONN 102
#define ID_SCAN 103
#define ID_DISC 104
#define ID_FORGET 105
#define ID_CLOSE 106
#define ID_PASS 107
#define ID_OK 108
#define ID_CANCEL 109
#define ID_SHOW 110

void *memset(void *d, int v, size_t n) { unsigned char *a = d; while (n--) *a++ = (unsigned char)v; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; return d; }
int memcmp(const void *x, const void *y, size_t n) { const unsigned char *a = x, *b = y; while (n--) { if (*a != *b) return *a - *b; a++; b++; } return 0; }

typedef struct { WCHAR Ssid[40]; char Utf8[40]; int Rssi, Chan, Known; WCHAR Sec[12]; } RED;
static RED gR[40]; static int gRN;
static HWND gWnd, gList, gStat, gBConn, gBScan, gBDisc, gBForget, gBClose, gPLbl, gPass, gBOk, gBCancel, gBShow;
static HFONT gFBig, gFNorm;
static NOTIFYICONDATAW gNid;
static int gDpi = 96, gPassMode, gLastLevel = -1, gLastConn = -1;
static char gEstado[32], gRed[40]; static int gSenal;
static char gRedesRaw[8192]; static DWORD gRedesLen;
static int gEn;                                  // 1 = Windows no esta en espanol: textos en ingles
#define T_(es, en) (gEn ? (en) : (es))
static int S(int v) { return MulDiv(v, gDpi, 96); }

static DWORD ReadAll(const WCHAR *name, char *b, DWORD max)
{
    WCHAR p[MAX_PATH]; HANDLE h; DWORD r = 0;
    lstrcpyW(p, DIR_W); lstrcatW(p, name);
    h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ReadFile(h, b, max - 1, &r, NULL); CloseHandle(h); b[r] = 0; return r;
}
static void WriteAll(const WCHAR *name, const char *b, DWORD n)
{
    WCHAR p[MAX_PATH]; HANDLE h; DWORD w;
    lstrcpyW(p, DIR_W); lstrcatW(p, name);
    h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, b, n, &w, NULL); CloseHandle(h); }
}
static void Pedir(const char *cmd) { WriteAll(US L"pedido.txt", cmd, lstrlenA(cmd)); }
static int Level(int rssi) { return rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1; }
static const char *Val(const char *b, const char *key, char *out, int max)
{
    const char *p = b; int kl = lstrlenA(key), i;
    out[0] = 0;
    while (*p) {
        if (!memcmp(p, key, kl) && p[kl] == '=') {
            p += kl + 1; for (i = 0; i < max - 1 && p[i] && p[i] != '\r' && p[i] != '\n'; i++) out[i] = p[i];
            out[i] = 0; return out;
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return out;
}

// icono de WiFi dibujado: 4 barras, llenas segun senal; gris y con X si no hay conexion
static HICON MakeIcon(int level, int conn)
{
    int sz = GetSystemMetrics(SM_CXSMICON), i; HDC sdc = GetDC(NULL), dc = CreateCompatibleDC(sdc);
    HBITMAP col = CreateCompatibleBitmap(sdc, sz, sz), msk = CreateBitmap(sz, sz, 1, 1, NULL), old;
    ICONINFO ii; HICON ic; RECT r; HBRUSH on = CreateSolidBrush(RGB(255, 255, 255)), off = CreateSolidBrush(RGB(110, 110, 110));
    old = SelectObject(dc, col); r.left = 0; r.top = 0; r.right = sz; r.bottom = sz; FillRect(dc, &r, GetStockObject(BLACK_BRUSH));
    for (i = 0; i < 4; i++) {
        r.left = i * sz / 4 + 1; r.right = (i + 1) * sz / 4 - 1; r.bottom = sz - 1; r.top = sz - 1 - (i + 1) * (sz - 2) / 4;
        FillRect(dc, &r, (conn && i < level) ? on : off);
    }
    if (!conn) { HPEN pn = CreatePen(PS_SOLID, sz / 10 + 1, RGB(255, 80, 80)), op = SelectObject(dc, pn);
        MoveToEx(dc, sz / 2, 1, NULL); LineTo(dc, sz - 2, sz / 2 - 1); MoveToEx(dc, sz - 2, 1, NULL); LineTo(dc, sz / 2, sz / 2 - 1);
        SelectObject(dc, op); DeleteObject(pn); }
    SelectObject(dc, msk); r.left = 0; r.top = 0; r.right = sz; r.bottom = sz; FillRect(dc, &r, GetStockObject(BLACK_BRUSH));
    SelectObject(dc, old);
    ii.fIcon = TRUE; ii.xHotspot = ii.yHotspot = 0; ii.hbmMask = msk; ii.hbmColor = col;
    ic = CreateIconIndirect(&ii);
    DeleteObject(col); DeleteObject(msk); DeleteObject(on); DeleteObject(off); DeleteDC(dc); ReleaseDC(NULL, sdc);
    return ic;
}
static void U8toW(const char *s, WCHAR *d, int max) { int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, d, max); if (n <= 0) d[0] = 0; }

static void Refresh(int force)
{
    char b[512], v[64]; static char raw[8192]; DWORD n; int conn, lvl, i;
    WCHAR st[200], w[48];
    ReadAll(L"estado_app.txt", b, sizeof(b));
    Val(b, "ESTADO", gEstado, sizeof(gEstado)); Val(b, "RED", gRed, sizeof(gRed)); Val(b, "SENAL", v, sizeof(v));
    gSenal = 0; { const char *p = v; int neg = 0; if (*p == '-') { neg = 1; p++; } while (*p >= '0' && *p <= '9') gSenal = gSenal * 10 + (*p++ - '0'); if (neg) gSenal = -gSenal; }
    conn = !lstrcmpA(gEstado, "CONECTADO"); lvl = conn ? Level(gSenal) : 0;
    U8toW(gRed, w, 48);
    if (!gEstado[0]) lstrcpyW(st, T_ (L"El servicio WiFi no esta corriendo", L"The WiFi service is not running"));
    else if (conn) wsprintfW(st, T_ (L"Conectado a %s  (%d dBm)", L"Connected to %s  (%d dBm)"), w, gSenal);
    else if (!lstrcmpA(gEstado, "CONECTANDO")) wsprintfW(st, T_ (L"Conectando a %s...", L"Connecting to %s..."), w);
    else if (!lstrcmpA(gEstado, "CLAVE_MALA")) wsprintfW(st, T_ (L"La clave de %s es incorrecta", L"Wrong password for %s"), w);
    else if (!lstrcmpA(gEstado, "DESCONECTADO")) lstrcpyW(st, T_ (L"Desconectado. Toca una red y Conectar", L"Disconnected. Tap a network, then Connect"));
    else if (!lstrcmpA(gEstado, "SIN_RED")) lstrcpyW(st, T_ (L"No hay redes guardadas a la vista", L"No saved networks in range"));
    else lstrcpyW(st, T_ (L"Buscando redes...", L"Searching for networks..."));
    SetWindowTextW(gStat, st);
    if (conn != gLastConn || lvl != gLastLevel || force) {
        HICON old = gNid.hIcon;
        gNid.hIcon = MakeIcon(lvl, conn);
        lstrcpynW(gNid.szTip, st, 120);
        gNid.uFlags = NIF_ICON | NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &gNid);
        if (old) DestroyIcon(old);
        gLastConn = conn; gLastLevel = lvl;
    }
    n = ReadAll(L"redes.txt", raw, sizeof(raw));
    if (!force && n == gRedesLen && !memcmp(raw, gRedesRaw, n)) return;
    memcpy(gRedesRaw, raw, n); gRedesLen = n;
    {   // parsear: red \t senal \t canal \t seguridad \t guardada
        char *p = raw; int sel = (int)SendMessageW(gList, LB_GETCURSEL, 0, 0); WCHAR selName[40]; selName[0] = 0;
        if (sel >= 0 && sel < gRN) lstrcpyW(selName, gR[sel].Ssid);
        gRN = 0;
        while (*p && gRN < 40) {
            char *f[5]; int k = 0; RED *r = &gR[gRN];
            f[0] = p;
            while (*p && *p != '\r' && *p != '\n') { if (*p == '\t' && k < 4) { *p = 0; f[++k] = p + 1; } p++; }
            if (*p == '\r') *p++ = 0; if (*p == '\n') *p++ = 0;
            if (k < 4) continue;
            lstrcpynA(r->Utf8, f[0], 40); U8toW(f[0], r->Ssid, 40);
            r->Rssi = 0; { char *q = f[1]; int neg = 0; if (*q == '-') { neg = 1; q++; } while (*q >= '0' && *q <= '9') r->Rssi = r->Rssi * 10 + (*q++ - '0'); if (neg) r->Rssi = -r->Rssi; }
            r->Chan = 0; { char *q = f[2]; while (*q >= '0' && *q <= '9') r->Chan = r->Chan * 10 + (*q++ - '0'); }
            U8toW(f[3], r->Sec, 12); r->Known = f[4][0] == '1';
            gRN++;
        }
        // ordenar por senal
        { int a, c; for (a = 0; a < gRN; a++) for (c = a + 1; c < gRN; c++) if (gR[c].Rssi > gR[a].Rssi) { RED t = gR[a]; gR[a] = gR[c]; gR[c] = t; } }
        SendMessageW(gList, LB_RESETCONTENT, 0, 0); sel = -1;
        for (i = 0; i < gRN; i++) {
            static const WCHAR *bars[5] = { L"    ", L"\x2582   ", L"\x2582\x2584  ", L"\x2582\x2584\x2586 ", L"\x2582\x2584\x2586\x2588" };
            WCHAR line[120]; int me = conn && !lstrcmpA(gR[i].Utf8, gRed);
            wsprintfW(line, L"%s   %s%s%s   (%s)", bars[Level(gR[i].Rssi)], gR[i].Ssid, me ? T_ (L"   \x2714 conectada", L"   \x2714 connected") : L"", (!me && gR[i].Known) ? T_ (L"   guardada", L"   saved") : L"", gR[i].Sec);
            SendMessageW(gList, LB_ADDSTRING, 0, (LPARAM)line);
            if (selName[0] && !lstrcmpW(selName, gR[i].Ssid)) sel = i;
        }
        if (sel >= 0) SendMessageW(gList, LB_SETCURSEL, sel, 0);
    }
}

// quita el bloque RED=<ssid> (+ su CLAVE=) de wifi_config.txt y opcionalmente agrega uno nuevo
static DWORD Pega(char *b, DWORD o, const char *s) { while (*s) b[o++] = *s++; return o; }
static void SaveNet(const char *ssid, const char *pass)
{
    static char in[16384], out[40000], hex[CLV_MAXHEX + 2]; DWORD n = ReadAll(US L"wifi_config.txt", in, sizeof(in)), o = 0; char *p = in; int skip = 0;
    while (*p) {
        char *ls = p; int len;
        while (*p && *p != '\n') p++;
        if (*p) p++;
        len = (int)(p - ls);
        if (len >= 4 && !memcmp(ls, "RED=", 4)) {
            int sl = lstrlenA(ssid); char *e = ls + 4;
            skip = (!memcmp(e, ssid, sl) && (e[sl] == '\r' || e[sl] == '\n' || e[sl] == 0));
        } else if (!(len >= 6 && !memcmp(ls, "CLAVE", 5) && (ls[5] == '=' || (ls[5] == 'X' && ls[6] == '=')))) skip = 0;
        if (!skip && len > 6 && !memcmp(ls, "CLAVE=", 6)) {          // una clave de antes, en texto: cifrarla de paso
            int n = len - 6; while (n > 0 && (ls[5 + n] == '\r' || ls[5 + n] == '\n' || ls[5 + n] == ' ' || ls[5 + n] == '\t')) n--;
            if (n > 0 && n < 65 && o + CLV_MAXHEX + 20 < sizeof(out) - 1600 && ClvCierra(ls + 6, n, hex, sizeof(hex))) { o = Pega(out, Pega(out, Pega(out, o, "CLAVEX="), hex), "\r\n"); continue; }
        }
        if (!skip && o + len < sizeof(out) - 1600) { memcpy(out + o, ls, len); o += len; }
    }
    if (o && out[o - 1] != '\n') { out[o++] = '\r'; out[o++] = '\n'; }
    if (pass) {
        o = Pega(out, Pega(out, Pega(out, o, "RED="), ssid), "\r\n");
        if (ClvCierra(pass, lstrlenA(pass), hex, sizeof(hex))) o = Pega(out, Pega(out, o, "CLAVEX="), hex);
        else o = Pega(out, Pega(out, o, "CLAVE="), pass);      // si Windows no pudo cifrar, como antes: que haya WiFi
        o = Pega(out, o, "\r\n");
    }
    WriteAll(US L"wifi_config.txt", out, o);
    SecureZeroMemory(in, sizeof(in)); SecureZeroMemory(out, sizeof(out)); (void)n;
}

// al abrir: si quedan claves en texto de una version anterior, cifrarlas
static void CifraViejas(void)
{
    static char in[16384]; char *p = in; int hay = 0;
    ReadAll(US L"wifi_config.txt", in, sizeof(in));
    while (*p) { if (!memcmp(p, "CLAVE=", 6)) hay = 1; while (*p && *p != '\n') p++; if (*p) p++; }
    SecureZeroMemory(in, sizeof(in));
    if (hay) SaveNet("", NULL);
}

static void ShowPass(int on)
{
    int sw = on ? SW_SHOW : SW_HIDE, hw = on ? SW_HIDE : SW_SHOW;
    gPassMode = on;
    ShowWindow(gPLbl, sw); ShowWindow(gPass, sw); ShowWindow(gBOk, sw); ShowWindow(gBCancel, sw); ShowWindow(gBShow, sw);
    ShowWindow(gBConn, hw); ShowWindow(gBScan, hw); ShowWindow(gBDisc, hw); ShowWindow(gBForget, hw);
    if (on) { SetWindowTextW(gPass, L""); SetFocus(gPass); }
}
static void Place(void)
{
    RECT wa; int w = S(460), h = S(600);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(gWnd, HWND_TOPMOST, wa.right - w - S(12), wa.bottom - h - S(12), w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(gWnd);
}
static int Selected(void) { int i = (int)SendMessageW(gList, LB_GETCURSEL, 0, 0); return (i >= 0 && i < gRN) ? i : -1; }

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_TRAY:
        if (lp == WM_LBUTTONUP || lp == WM_RBUTTONUP || lp == NIN_SELECT || lp == NIN_KEYSELECT) {
            if (IsWindowVisible(h) && !gPassMode) ShowWindow(h, SW_HIDE); else { Refresh(1); Place(); Pedir("BUSCAR"); }
        }
        return 0;
    case WM_TIMER: Refresh(0); return 0;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE && !gPassMode) ShowWindow(h, SW_HIDE); return 0;
    case WM_CTLCOLORSTATIC: SetBkMode((HDC)wp, TRANSPARENT); return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_COMMAND: {
        int id = LOWORD(wp), i = Selected();
        if (id == ID_LIST && HIWORD(wp) == LBN_DBLCLK) id = ID_CONN;
        if (id == ID_CLOSE) { ShowPass(0); ShowWindow(h, SW_HIDE); }
        else if (id == ID_SCAN) { Pedir("BUSCAR"); SetWindowTextW(gStat, T_ (L"Buscando redes...", L"Searching for networks...")); }
        else if (id == ID_DISC) { Pedir("DESCONECTAR"); SetWindowTextW(gStat, T_ (L"Desconectando...", L"Disconnecting...")); }
        else if (id == ID_FORGET && i >= 0) {
            WCHAR q[120]; wsprintfW(q, T_ (L"\x00bfOlvidar la red %s?", L"Forget the network %s?"), gR[i].Ssid);
            if (MessageBoxW(h, q, L"WINSOC WiFi", MB_YESNO | MB_ICONQUESTION) == IDYES) SaveNet(gR[i].Utf8, NULL);
        }
        else if (id == ID_CONN && i >= 0) {
            if (lstrcmpW(gR[i].Sec, L"WPA2")) { MessageBoxW(h, T_ (L"Por ahora solo se puede conectar a redes WPA2 (con clave).", L"For now it can only connect to WPA2 networks (with a password)."), L"WINSOC WiFi", MB_OK | MB_ICONINFORMATION); return 0; }
            if (gR[i].Known) { char c[64]; wsprintfA(c, "CONECTAR=%s", gR[i].Utf8); Pedir(c); SetWindowTextW(gStat, T_ (L"Conectando...", L"Connecting...")); }
            else { WCHAR l[80]; wsprintfW(l, T_ (L"Clave de %s:", L"Password for %s:"), gR[i].Ssid); SetWindowTextW(gPLbl, l); ShowPass(1); }
        }
        else if (id == ID_SHOW) {
            LONG_PTR st = SendMessageW(gPass, EM_GETPASSWORDCHAR, 0, 0);
            SendMessageW(gPass, EM_SETPASSWORDCHAR, st ? 0 : 0x25CF, 0); InvalidateRect(gPass, NULL, TRUE);
            SetWindowTextW(gBShow, st ? T_ (L"Ocultar", L"Hide") : T_ (L"Ver", L"Show"));
        }
        else if (id == ID_CANCEL) ShowPass(0);
        else if (id == ID_OK && i >= 0) {
            WCHAR pw[70]; char pa[70], c[64]; int n = GetWindowTextW(gPass, pw, 70);
            n = WideCharToMultiByte(CP_UTF8, 0, pw, -1, pa, sizeof(pa), NULL, NULL);
            if (lstrlenA(pa) < 8 || lstrlenA(pa) > 63) { MessageBoxW(h, T_ (L"La clave WPA2 tiene entre 8 y 63 caracteres.", L"A WPA2 password has 8 to 63 characters."), L"WINSOC WiFi", MB_OK); SecureZeroMemory(pw, sizeof(pw)); SecureZeroMemory(pa, sizeof(pa)); return 0; }
            SaveNet(gR[i].Utf8, pa);
            wsprintfA(c, "CONECTAR=%s", gR[i].Utf8); Pedir(c);
            SecureZeroMemory(pw, sizeof(pw)); SecureZeroMemory(pa, sizeof(pa)); SetWindowTextW(gPass, L"");
            ShowPass(0); SetWindowTextW(gStat, T_ (L"Conectando...", L"Connecting...")); (void)n;
        }
        return 0;
    }
    case WM_DESTROY: Shell_NotifyIconW(NIM_DELETE, &gNid); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}
static HWND Btn(const WCHAR *t, int id, int x, int y, int w, int hh, DWORD st)
{
    HWND b = CreateWindowExW(0, L"BUTTON", t, WS_CHILD | WS_VISIBLE | st, S(x), S(y), S(w), S(hh), gWnd, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(b, WM_SETFONT, (WPARAM)gFNorm, TRUE); return b;
}
void __stdcall Inicio(void)
{
    WNDCLASSW wc; MSG msg; HDC dc; HWND prev;
    STARTUPINFOW si; int abrir;
    // abierto por una persona (acceso directo, con /ver) -> mostrar la ventana ya; al iniciar sesion -> solo el icono
    GetStartupInfoW(&si);
    { const WCHAR *c = GetCommandLineW(); int n = lstrlenW(c); abrir = (si.dwFlags & 0x800) || (n >= 4 && !lstrcmpiW(c + n - 4, L"/ver")); }   // 0x800 = STARTF_TITLEISLINKNAME
    gEn = (GetUserDefaultUILanguage() & 0x3FF) != 0x0A;
    { char b[8]; if (ReadAll(L"..\\WINSOC\\idioma.txt", b, sizeof(b)) >= 2 && b[0] == 'e') { if (b[1] == 's') gEn = 0; else if (b[1] == 'n') gEn = 1; } }      // el que se escogio al instalar
    { const WCHAR *c = GetCommandLineW(); int n = lstrlenW(c); if (n >= 3 && !lstrcmpiW(c + n - 3, L"/en")) gEn = abrir = 1; }      // para ver la version en ingles
    CreateMutexW(NULL, TRUE, L"Local\\WinsocRedes");
    if (GetLastError() == ERROR_ALREADY_EXISTS) { prev = FindWindowW(L"WinsocRedes", NULL); if (prev) PostMessageW(prev, WM_TRAY, 0, WM_LBUTTONUP); ExitProcess(0); }
    SetProcessDPIAware();
    CifraViejas();
    dc = GetDC(NULL); gDpi = GetDeviceCaps(dc, LOGPIXELSY); ReleaseDC(NULL, dc);
    gFBig = CreateFontW(-S(20), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    gFNorm = CreateFontW(-S(17), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"WinsocRedes";
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW); wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&wc);
    gWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"WinsocRedes", L"WINSOC WiFi", WS_POPUP | WS_BORDER, 0, 0, S(460), S(600), NULL, NULL, wc.hInstance, NULL);
    gStat = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, S(16), S(12), S(428), S(56), gWnd, NULL, NULL, NULL);
    SendMessageW(gStat, WM_SETFONT, (WPARAM)gFBig, TRUE);
    gList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                            S(12), S(72), S(436), S(400), gWnd, (HMENU)ID_LIST, NULL, NULL);
    SendMessageW(gList, WM_SETFONT, (WPARAM)gFNorm, TRUE);
    SendMessageW(gList, LB_SETITEMHEIGHT, 0, S(40));
    gBConn = Btn(T_ (L"Conectar", L"Connect"), ID_CONN, 12, 484, 140, 48, BS_DEFPUSHBUTTON);
    gBScan = Btn(T_ (L"Buscar", L"Scan"), ID_SCAN, 160, 484, 140, 48, 0);
    gBDisc = Btn(T_ (L"Desconectar", L"Disconnect"), ID_DISC, 308, 484, 140, 48, 0);
    gBForget = Btn(T_ (L"Olvidar red", L"Forget"), ID_FORGET, 12, 540, 140, 48, 0);
    gBClose = Btn(T_ (L"Cerrar", L"Close"), ID_CLOSE, 308, 540, 140, 48, 0);
    gPLbl = CreateWindowExW(0, L"STATIC", L"", WS_CHILD, S(12), S(478), S(436), S(26), gWnd, NULL, NULL, NULL);
    SendMessageW(gPLbl, WM_SETFONT, (WPARAM)gFNorm, TRUE);
    gPass = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP, S(12), S(504), S(340), S(34), gWnd, (HMENU)ID_PASS, NULL, NULL);
    SendMessageW(gPass, WM_SETFONT, (WPARAM)gFNorm, TRUE); SendMessageW(gPass, EM_LIMITTEXT, 63, 0);
    gBShow = Btn(T_ (L"Ver", L"Show"), ID_SHOW, 360, 504, 88, 34, 0); ShowWindow(gBShow, SW_HIDE);
    gBOk = Btn(T_ (L"Conectar", L"Connect"), ID_OK, 160, 540, 140, 48, BS_DEFPUSHBUTTON); ShowWindow(gBOk, SW_HIDE);
    gBCancel = Btn(T_ (L"Cancelar", L"Cancel"), ID_CANCEL, 12, 540, 140, 48, 0); ShowWindow(gBCancel, SW_HIDE);
    ShowWindow(gPLbl, SW_HIDE); ShowWindow(gPass, SW_HIDE);

    memset(&gNid, 0, sizeof(gNid));
    gNid.cbSize = sizeof(gNid); gNid.hWnd = gWnd; gNid.uID = 1; gNid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    gNid.uCallbackMessage = WM_TRAY; gNid.hIcon = MakeIcon(0, 0); lstrcpyW(gNid.szTip, L"WINSOC WiFi");
    while (!Shell_NotifyIconW(NIM_ADD, &gNid)) Sleep(2000);       // al iniciar sesion la barra puede no estar lista
    Refresh(1);
    if (abrir) { Place(); Pedir("BUSCAR"); }
    SetTimer(gWnd, 1, 2000, NULL);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd == gPass) { SendMessageW(gWnd, WM_COMMAND, ID_OK, 0); continue; }
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    ExitProcess(0);
}
