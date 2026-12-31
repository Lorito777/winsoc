/*
  WINSOC - portero.exe (Portero de energia / Power Guard)
  Mira cada pocos segundos lo que anota WinsocBateria y avisa con notificaciones de Windows antes de que el USB se apague.
  El que se queda prendido no carga nada pesado: para mostrar un aviso se abre a si mismo un momento (/aviso) y esa copia se cierra.
    portero.exe               queda vigilando
    portero.exe /prueba N     muestra el aviso N (1 a 5) con numeros de ejemplo; /en para verlo en ingles
*/
#include <windows.h>
#include <roapi.h>
#include "reglas.h"
#define EN_SEG 5000
void *memset(void *d, int v, size_t n) { volatile unsigned char *a = d; while (n--) *a++ = (unsigned char)v; return d; }
void *memcpy(void *d, const void *s, size_t n) { volatile unsigned char *a = d; const unsigned char *b = s; while (n--) *a++ = *b++; return d; }

static WCHAR gDir[MAX_PATH], gExe[MAX_PATH]; static int gEn;
#define T_(es, en) (gEn ? (en) : (es))

static WCHAR *Pon(WCHAR *d, const WCHAR *s) { while (*d) d++; while ((*d = *s++)) d++; return d; }
static void Num(WCHAR *d, int v) { WCHAR b[12]; int i = 11; b[i] = 0; if (v < 0) { Pon(d, L"-"); v = -v; } do { b[--i] = L'0' + v % 10; v /= 10; } while (v); Pon(d, b + i); }
static void Volt(WCHAR *d, int mv) { mv = (mv + 5) / 10; Num(d, mv / 100); Pon(d, L"."); if (mv % 100 < 10) Pon(d, L"0"); Num(d, mv % 100); Pon(d, L" V"); }
static void Esc(WCHAR *d, const WCHAR *s) { WCHAR u[2] = { 0, 0 }; for (; *s; s++) { if (*s == '&') Pon(d, L"&amp;"); else if (*s == '<') Pon(d, L"&lt;"); else if (*s == '>') Pon(d, L"&gt;"); else if (*s == '"') Pon(d, L"&quot;"); else if (*s >= 32 || *s == 10) { u[0] = *s; Pon(d, u); } } }
static void Url(WCHAR *d, const WCHAR *s) { WCHAR u[2] = { 0, 0 }; Pon(d, L"file:///"); for (; *s; s++) { if (*s == ' ') Pon(d, L"%20"); else if (*s == '#') Pon(d, L"%23"); else if (*s == '%') Pon(d, L"%25"); else if (*s == '&') Pon(d, L"&amp;"); else { u[0] = *s == '\\' ? '/' : *s; Pon(d, u); } } }

static int Idioma(void)
{
    char b[4] = { 0 }; DWORD n = 0; HANDLE f = CreateFileW(L"C:\\WINSOC\\idioma.txt", GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) { ReadFile(f, b, 2, &n, NULL); CloseHandle(f); if (b[0] == 'e' && b[1] == 'n') return 1; if (b[0] == 'e' && b[1] == 's') return 0; }
    return (GetUserDefaultUILanguage() & 0x3FF) != 0x0A;
}
static DWORD RegNum(HKEY r, const WCHAR *k, const WCHAR *n, DWORD si) { DWORD v = si, z = 4; if (RegGetValueW(r, k, n, RRF_RT_REG_DWORD, NULL, &v, &z)) return si; return v; }
#define DIAG L"SYSTEM\\CurrentControlSet\\Services\\WinsocBateria\\Diag"

// ---- el programa que mas trabaja: tiempo de procesador en un segundo ----
typedef struct { ULONG Sig, Hilos; LARGE_INTEGER a[3], Crea, Usu, Nuc; USHORT Lar, Max; PWSTR Nom; LONG Prio; HANDLE Pid; } PROCI;
typedef LONG (WINAPI *NTQ)(ULONG, PVOID, ULONG, PULONG);
static LONGLONG Gasto(PROCI *p) { return p->Usu.QuadPart + p->Nuc.QuadPart; }
static BYTE *Foto(NTQ q) { ULONG t = 1 << 20, z; BYTE *b; int i; for (i = 0; i < 4; i++, t *= 2) { b = VirtualAlloc(NULL, t, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); if (!b) return NULL; if (q(5, b, t, &z) >= 0) return b; VirtualFree(b, 0, MEM_RELEASE); } return NULL; }
static void Quien(WCHAR *d, int max)
{
    NTQ q = (NTQ)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"); BYTE *a, *b, *x, *y; LONGLONG mejor = 1500000, v; DWORD pid = 0; WCHAR r[MAX_PATH]; DWORD n = MAX_PATH; HANDLE h; int i, j;
    d[0] = 0; if (!q || !(a = Foto(q))) return; Sleep(1000); if (!(b = Foto(q))) return;
    for (y = b;; y += ((PROCI *)y)->Sig) { PROCI *p = (PROCI *)y;
        if ((ULONG_PTR)p->Pid > 4 && (DWORD)(ULONG_PTR)p->Pid != GetCurrentProcessId())
            for (x = a;; x += ((PROCI *)x)->Sig) { PROCI *o = (PROCI *)x; if (o->Pid == p->Pid && o->Crea.QuadPart == p->Crea.QuadPart) { v = Gasto(p) - Gasto(o); if (v > mejor) { mejor = v; pid = (DWORD)(ULONG_PTR)p->Pid; } break; } if (!o->Sig) break; }
        if (!p->Sig) break; }
    if (!pid || !(h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))) return;
    if (QueryFullProcessImageNameW(h, 0, r, &n)) {
        HMODULE m = LoadLibraryExW(L"version.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        DWORD (WINAPI *tam)(LPCWSTR, LPDWORD) = (void *)GetProcAddress(m, "GetFileVersionInfoSizeW"); BOOL (WINAPI *lee)(LPCWSTR, DWORD, DWORD, LPVOID) = (void *)GetProcAddress(m, "GetFileVersionInfoW"); BOOL (WINAPI *val)(LPCVOID, LPCWSTR, LPVOID *, PUINT) = (void *)GetProcAddress(m, "VerQueryValueW");
        DWORD z, t; void *c; WCHAR *s = NULL; WORD *l; UINT u;
        if (tam && lee && val && (t = tam(r, &z)) && (c = VirtualAlloc(NULL, t, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) && lee(r, 0, t, c) && val(c, L"\\VarFileInfo\\Translation", (void **)&l, &u) && u >= 4) {
            static const WCHAR hx[] = L"0123456789ABCDEF"; WCHAR k[64] = L"\\StringFileInfo\\", w[9]; for (i = 0; i < 4; i++) { w[i] = hx[l[0] >> (12 - 4 * i) & 15]; w[4 + i] = hx[l[1] >> (12 - 4 * i) & 15]; } w[8] = 0; Pon(k, w); Pon(k, L"\\FileDescription");
            if (!val(c, k, (void **)&s, &u) || u < 3) s = NULL; }
        if (!s || !*s) { for (i = j = 0; r[i]; i++) if (r[i] == '\\') j = i + 1; s = r + j; }
        for (i = 0; s[i] && i < max - 1; i++) d[i] = s[i]; d[i] = 0;
    }
    CloseHandle(h);
}

// ---- notificacion de Windows (WinRT a mano, sin librerias) ----
typedef struct { void **v; } OBJ;
#define FN(o, i, ...) ((HRESULT (STDMETHODCALLTYPE *)(OBJ *, ##__VA_ARGS__))(o)->v[i])
static const GUID I_MAN = { 0x50AC103F, 0xD235, 0x4598, { 0xBB, 0xEF, 0x98, 0xFE, 0x4D, 0x1A, 0x3A, 0xD4 } }, I_FAB = { 0x04124B20, 0x82C6, 0x4229, { 0xB1, 0x09, 0xFD, 0x9E, 0xD4, 0x66, 0x2B, 0x53 } },
    I_XIO = { 0x6CD0E74E, 0xEE65, 0x4489, { 0x9E, 0xBF, 0xCA, 0x43, 0xE8, 0x7B, 0xA6, 0x37 } }, I_XML = { 0xF7F3A506, 0x1E87, 0x42D6, { 0xBC, 0xFB, 0xB8, 0xC8, 0x09, 0xFA, 0x54, 0x94 } }, I_TO2 = { 0x9DFB9FD1, 0x143A, 0x490E, { 0x90, 0xBF, 0xB9, 0xFB, 0xA7, 0x13, 0x2D, 0xE7 } };
static HRESULT Muestra(const WCHAR *id, const WCHAR *xml)
{
    HMODULE m = LoadLibraryExW(L"combase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32); HRESULT h; HSTRING s = NULL; OBJ *doc = NULL, *io = NULL, *x = NULL, *man = NULL, *no = NULL, *fa = NULL, *to = NULL, *t2 = NULL;
    HRESULT (WINAPI *ini)(int) = (void *)GetProcAddress(m, "RoInitialize"), (WINAPI *act)(HSTRING, OBJ **) = (void *)GetProcAddress(m, "RoActivateInstance"), (WINAPI *fab)(HSTRING, const GUID *, OBJ **) = (void *)GetProcAddress(m, "RoGetActivationFactory"), (WINAPI *str)(const WCHAR *, UINT32, HSTRING *) = (void *)GetProcAddress(m, "WindowsCreateString");
    if (!ini || !act || !fab || !str) return E_NOTIMPL;
#define H(txt) (str((txt), (UINT32)lstrlenW(txt), &s), s)
#define OK_(e) if (FAILED(h = (e))) return h
    OK_(ini(1));
    OK_(act(H(L"Windows.Data.Xml.Dom.XmlDocument"), &doc)); OK_(FN(doc, 0, const GUID *, OBJ **)(doc, &I_XIO, &io)); OK_(FN(io, 6, HSTRING)(io, H(xml))); OK_(FN(doc, 0, const GUID *, OBJ **)(doc, &I_XML, &x));
    OK_(fab(H(L"Windows.UI.Notifications.ToastNotificationManager"), &I_MAN, &man)); OK_(FN(man, 7, HSTRING, OBJ **)(man, H(id), &no));
    OK_(fab(H(L"Windows.UI.Notifications.ToastNotification"), &I_FAB, &fa)); OK_(FN(fa, 6, OBJ *, OBJ **)(fa, x, &to));
    if (SUCCEEDED(FN(to, 0, const GUID *, OBJ **)(to, &I_TO2, &t2))) { FN(t2, 6, HSTRING)(t2, H(L"energia")); FN(t2, 8, HSTRING)(t2, H(L"winsoc")); }      // el nuevo reemplaza al anterior
    return FN(no, 6, OBJ *)(no, to);
}
static void Suena(const WCHAR *wav)
{
    WCHAR r[MAX_PATH]; HMODULE m = LoadLibraryExW(L"winmm.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32); UINT n = GetWindowsDirectoryW(r, 200);
    BOOL (WINAPI *toca)(LPCWSTR, HMODULE, DWORD) = (void *)GetProcAddress(m, "PlaySoundW"); UINT (WINAPI *vol)(HANDLE, DWORD) = (void *)GetProcAddress(m, "waveOutSetVolume");
    if (!n || !toca) return;
    Pon(r, L"\\Media\\"); Pon(r, wav); if (vol) vol(0, 0x80008000);      // a media fuerza: un golpe de sonido tambien baja el voltaje
    toca(r, NULL, 0x20000 | 2);                                          // archivo, sin el pito de repuesto; espera a que termine
}
static HRESULT Aviso(int n, int mv, int min)
{
    static WCHAR x[4096], q[80], t[512], r[MAX_PATH + 40], id[40]; const WCHAR *ti; DWORD claro = RegNum(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", 0); HKEY k; HRESULT h;
    static const WCHAR *son[5] = { L"Windows Notify System Generic.wav", L"Windows Foreground.wav", L"Windows Hardware Fail.wav", L"Windows Notify Calendar.wav", L"Windows Hardware Fail.wav" };
    if (n < 1 || n > 5) return E_INVALIDARG;
    if (n == 3 || n == 4) Quien(q, 80);
    switch (n) {
    case 1: ti = T_(L"Voltaje de batería bajo", L"Low battery voltage"); Pon(t, T_(L"El USB puede apagarse más adelante. Guarda lo que tengas en discos USB.", L"USB may turn off later. Save anything you have open on USB drives.")); break;
    case 2: ti = T_(L"El USB está por apagarse", L"USB is about to turn off"); Pon(t, T_(L"El voltaje de la batería está bajando. El USB puede apagarse pronto.", L"Battery voltage is dropping. USB may turn off soon.")); break;
    case 3: ti = T_(L"Se apagó el USB para evitar un apagado inesperado", L"USB was turned off to prevent an unexpected shutdown"); Pon(t, T_(L"Voltaje: ", L"Voltage: ")); Volt(t, mv); Pon(t, L"."); if (*q) { Pon(t, T_(L" Lo que más trabajaba: ", L" Busiest app: ")); Pon(t, q); Pon(t, L"."); }
        Pon(t, T_(L"\nConecta el cargador, o desconecta el aparato y vuelve a conectarlo.", L"\nPlug in the charger, or unplug the device and connect it again.")); break;
    case 4: ti = T_(L"Consumo de energía alto", L"High power usage"); Pon(t, T_(L"La batería se está gastando rápido.", L"The battery is draining fast."));
        if (min > 0) { Pon(t, T_(L" Te queda más o menos ", L" About ")); if (min >= 60) { Num(t, min / 60); Pon(t, L" h"); } if (min % 60) { if (min >= 60) Pon(t, L" "); Num(t, min % 60); Pon(t, L" min"); } Pon(t, T_(L".", L" left.")); }
        if (*q) { Pon(t, T_(L" Lo que más trabaja: ", L" Busiest app: ")); Pon(t, q); Pon(t, L"."); } break;
    default: ti = T_(L"El aparato USB pide demasiada corriente", L"The USB device needs too much power"); Pon(t, T_(L"WINSOC lo apagó para proteger la tablet. Usa un hub con su propio cargador.", L"WINSOC turned it off to protect the tablet. Use a hub with its own charger.")); break;
    }
    // el nombre y el dibujo de arriba: blanco o negro segun el tema de Windows
    Pon(id, claro ? L"WINSOC.Portero.Claro" : L"WINSOC.Portero"); if (gEn) Pon(id, L".En"); Pon(r, L"Software\\Classes\\AppUserModelId\\"); Pon(r, id);
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, r, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL)) {
        const WCHAR *nm = T_(L"Portero de energía WINSOC", L"WINSOC Power Guard"); RegSetValueExW(k, L"DisplayName", 0, REG_SZ, (BYTE *)nm, (lstrlenW(nm) + 1) * 2);
        r[0] = 0; Pon(r, gDir); Pon(r, claro ? L"portero_negro.png" : L"portero_blanco.png"); RegSetValueExW(k, L"IconUri", 0, REG_SZ, (BYTE *)r, (lstrlenW(r) + 1) * 2); RegCloseKey(k); }
    Pon(x, n == 2 ? L"<toast scenario=\"urgent\">" : L"<toast>"); Pon(x, L"<visual><binding template=\"ToastGeneric\"><image placement=\"appLogoOverride\" src=\"");
    r[0] = 0; Pon(r, gDir); Pon(r, L"aviso"); Num(r, n); Pon(r, L".png"); Url(x, r); Pon(x, L"\"/><text>"); Esc(x, ti); Pon(x, L"</text><text>"); Esc(x, t); Pon(x, L"</text>");
    if (n < 3) { int b = (mv - 3500) * 100 / 270; b = b < 3 ? 3 : b > 99 ? 99 : b; Pon(x, L"<progress value=\"0."); if (b < 10) Pon(x, L"0"); Num(x, b); Pon(x, L"\" valueStringOverride=\""); Volt(x, mv); Pon(x, T_(L"\" status=\"Batería\"/>", L"\" status=\"Battery\"/>")); }
    Pon(x, L"</binding></visual><audio silent=\"true\"/></toast>");
    h = Muestra(id, x); if (SUCCEEDED(h)) { Suena(son[n - 1]); Sleep(2000); }
    return h;
}

static const WCHAR *Arg(const WCHAR *c, const WCHAR *b) { int i; for (; *c; c++) { for (i = 0; b[i] && c[i] == b[i]; i++) ; if (!b[i]) return c + i; } return NULL; }
static int Lee(const WCHAR **c) { int v = 0; while (**c == ' ') (*c)++; while (**c >= '0' && **c <= '9') v = v * 10 + *(*c)++ - '0'; return v; }

void __cdecl Entrada(void)
{
    static PORTERO p; const WCHAR *c = GetCommandLineW(), *a; int i, j = 0, n; unsigned ult = 0;
    GetModuleFileNameW(NULL, gExe, MAX_PATH); for (i = 0; gExe[i]; i++) if (gExe[i] == '\\') j = i + 1; for (i = 0; i < j; i++) gDir[i] = gExe[i];
    gEn = Arg(c, L" /en") ? 1 : Arg(c, L" /es") ? 0 : Idioma();
    if ((a = Arg(c, L" /prueba"))) { n = Lee(&a); ExitProcess((UINT)Aviso(n, n == 1 ? 3650 : n == 2 ? 3580 : 3410, 70)); }
    if ((a = Arg(c, L" /aviso"))) { n = Lee(&a); i = Lee(&a); j = Lee(&a); ExitProcess((UINT)Aviso(n, i, j)); }
    CreateMutexW(NULL, TRUE, L"Local\\WinsocPortero"); if (GetLastError() == ERROR_ALREADY_EXISTS) ExitProcess(0);
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS); SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    for (;;) {
        int d[16]; DWORD z = sizeof(d); unsigned v; int cable;
        if (!RegGetValueW(HKEY_LOCAL_MACHINE, DIAG, L"Caja", RRF_RT_REG_BINARY, NULL, d, &z) && z == sizeof(d) && (unsigned)d[2] != ult) {
            if ((unsigned)d[2] < ult) p.ult4 = 0;
            ult = (unsigned)d[2]; v = (unsigned)d[10] >> 8 & 7; cable = v != 0 && v != 7;
            n = PoPaso(&p, ult, d[3], d[4], (unsigned)d[10] & 15, cable);
            if (n) { static WCHAR l[MAX_PATH + 80]; STARTUPINFOW si; PROCESS_INFORMATION pi; int mah = (int)RegNum(HKEY_LOCAL_MACHINE, DIAG, L"MedMah", 6804); memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
                if (mah < 2500 || mah > 8000) mah = 6804;
                l[0] = 0; Pon(l, L"\""); Pon(l, gExe); Pon(l, L"\" /aviso "); Num(l, n); Pon(l, L" "); Num(l, n == 3 && d[5] > 2500 ? d[5] : d[3]); Pon(l, L" "); Num(l, PoMinutos(&p, d[8], mah)); Pon(l, T_(L" /es", L" /en"));
                if (CreateProcessW(gExe, l, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); } }
        }
        Sleep(EN_SEG);
    }
}
