/*
  WINSOC - dispositivos.exe: crea los dispositivos que Windows no puede detectar solo (red, Bluetooth, sonido, USB y sensor de giro) y les pone
  el driver que el instalador ya dejo en el almacen de Windows (DiInstallDevice busca ahi: sin INF ni preguntas).
  Se puede correr varias veces: si el dispositivo ya existe y tiene driver, no lo toca. Salida = cuantos fallaron.
*/
#include <windows.h>
#include <setupapi.h>
BOOL WINAPI DiInstallDevice(HWND, HDEVINFO, PSP_DEVINFO_DATA, PSP_DRVINFO_DATA_A, DWORD, PBOOL);
typedef struct { const char *nombre, *clase, *hwid; int len; GUID g; } DEV;
#define ID(s) s "\0", sizeof(s "\0")
static const DEV kDev[] = {
  { "red WiFi",  "Net",    ID("root\\WinsocWifi"),    { 0x4d36e972, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
  { "Bluetooth", "System", ID("root\\WinsocBt"),      { 0x4d36e97d, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
  { "sonido",    "MEDIA",  ID("root\\WinsocAudioRT"), { 0x4d36e96c, 0xe325, 0x11ce, { 0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18 } } },
  { "puerto USB", "USB",   ID("root\\WinsocUsbHost"), { 0x36fc9e60, 0xc465, 0x11cf, { 0x80,0x56,0x44,0x45,0x53,0x54,0x00,0x00 } } },      // 1.2
  { "sensor de giro", "HIDClass", ID("root\\WinsocSensor"), { 0x745a17a0, 0x74d3, 0x11d0, { 0xb6,0xfe,0x00,0xa0,0xc9,0x0f,0x57,0xda } } },
};
static HANDLE gOut;
static void P(const char *fmt, ...)
{
    char b[512]; DWORD w; int n; va_list ap;
    va_start(ap, fmt); n = wvsprintfA(b, fmt, ap); va_end(ap);
    WriteFile(gOut, b, n, &w, NULL);
}
static int Busca(const DEV *v, HDEVINFO *os, SP_DEVINFO_DATA *od)
{
    static char hw[1024]; DWORD i, t, n; SP_DEVINFO_DATA d;
    HDEVINFO s = SetupDiGetClassDevsA(&v->g, NULL, NULL, 0);
    if (s == INVALID_HANDLE_VALUE) return 0;
    for (i = 0;; i++) {
        d.cbSize = sizeof(d); n = 0;
        if (!SetupDiEnumDeviceInfo(s, i, &d)) break;
        if (SetupDiGetDeviceRegistryPropertyA(s, &d, SPDRP_HARDWAREID, &t, (PBYTE)hw, sizeof(hw) - 2, &n) && n < sizeof(hw) - 1) {
            hw[n] = 0;
            if (!lstrcmpiA(hw, v->hwid)) { *os = s; *od = d; return 1; }
        }
    }
    SetupDiDestroyDeviceInfoList(s);
    return 0;
}
void __stdcall Inicio(void)
{
    int i, mal = 0;
    gOut = GetStdHandle(STD_OUTPUT_HANDLE);
    for (i = 0; i < (int)(sizeof(kDev) / sizeof(kDev[0])); i++) {
        const DEV *v = &kDev[i]; HDEVINFO s; SP_DEVINFO_DATA d; BOOL re = FALSE; char svc[128]; DWORD t, n = 0;
        if (Busca(v, &s, &d)) {
            if (SetupDiGetDeviceRegistryPropertyA(s, &d, SPDRP_SERVICE, &t, (PBYTE)svc, sizeof(svc), &n)) {
                P("%s: ya estaba\r\n", v->nombre); SetupDiDestroyDeviceInfoList(s); continue; }
            P("%s: existe sin driver\r\n", v->nombre);
        } else {
            s = SetupDiCreateDeviceInfoList(&v->g, NULL); d.cbSize = sizeof(d);
            if (s == INVALID_HANDLE_VALUE || !SetupDiCreateDeviceInfoA(s, v->clase, &v->g, NULL, NULL, DICD_GENERATE_ID, &d)
                || !SetupDiSetDeviceRegistryPropertyA(s, &d, SPDRP_HARDWAREID, (const BYTE *)v->hwid, v->len)
                || !SetupDiCallClassInstaller(DIF_REGISTERDEVICE, s, &d)) {
                P("%s: no se pudo crear (0x%X)\r\n", v->nombre, GetLastError()); mal++;
                if (s != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(s); continue; }
        }
        if (DiInstallDevice(NULL, s, &d, NULL, 0, &re)) P("%s: OK%s\r\n", v->nombre, re ? " (pide reiniciar)" : "");
        else { P("%s: sin driver (0x%X)\r\n", v->nombre, GetLastError()); mal++; }
        SetupDiDestroyDeviceInfoList(s);
    }
    ExitProcess(mal);
}
