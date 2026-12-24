// clave.h - la clave del WiFi en wifi_config.txt, cifrada por Windows (DPAPI de la maquina).  CLAVEX=<hex>  en vez de  CLAVE=<texto>
// La escribe redes.exe (usuario normal) y la lee wifid.exe (SYSTEM); por eso es de la maquina y no del usuario: fuera de esta
// instalacion de Windows el archivo no sirve. Un programa que ya corra dentro de la tablet si podria pedirle a Windows que la abra.
#if defined(CLV_PRUEBA)
typedef struct { DWORD cbData; BYTE *pbData; } CLV_BLOB;
__declspec(dllimport) BOOL WINAPI CryptProtectData(CLV_BLOB *, LPCWSTR, CLV_BLOB *, void *, void *, DWORD, CLV_BLOB *);
__declspec(dllimport) BOOL WINAPI CryptUnprotectData(CLV_BLOB *, LPWSTR *, CLV_BLOB *, void *, void *, DWORD, CLV_BLOB *);
#else
#include <dpapi.h>
typedef DATA_BLOB CLV_BLOB;
#endif
#define CLV_FLAGS 0x5            // CRYPTPROTECT_UI_FORBIDDEN | CRYPTPROTECT_LOCAL_MACHINE
#define CLV_MAXHEX 1400
static int ClvHex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
// texto -> hex (con 0 final). Devuelve cuantas letras, 0 si no se pudo.
static int ClvCierra(const char *Txt, int N, char *Hex, int Max)
{
    CLV_BLOB a, b; DWORD i; int n = 0;
    a.cbData = (DWORD)N; a.pbData = (BYTE *)Txt; b.cbData = 0; b.pbData = NULL;
    if (N <= 0 || !CryptProtectData(&a, L"WINSOC WiFi", NULL, NULL, NULL, CLV_FLAGS, &b) || !b.pbData) return 0;
    if ((int)b.cbData * 2 < Max) { for (i = 0; i < b.cbData; i++) { Hex[n++] = "0123456789abcdef"[b.pbData[i] >> 4]; Hex[n++] = "0123456789abcdef"[b.pbData[i] & 15]; } Hex[n] = 0; }
    LocalFree(b.pbData); return n;
}
// hex -> texto. Devuelve el largo, 0 si no se pudo (otro Windows, archivo tocado).
static int ClvAbre(const char *Hex, int N, char *Txt, int Max)
{
    static BYTE t[CLV_MAXHEX / 2]; CLV_BLOB a, b; int i, n = 0;
    if (N < 2 || (N & 1) || N > CLV_MAXHEX) return 0;
    for (i = 0; i < N; i += 2) { int h = ClvHex(Hex[i]), l = ClvHex(Hex[i + 1]); if (h < 0 || l < 0) return 0; t[i / 2] = (BYTE)(h << 4 | l); }
    a.cbData = (DWORD)(N / 2); a.pbData = t; b.cbData = 0; b.pbData = NULL;
    if (!CryptUnprotectData(&a, NULL, NULL, NULL, NULL, CLV_FLAGS, &b) || !b.pbData) return 0;
    if ((int)b.cbData < Max) { for (n = 0; n < (int)b.cbData; n++) Txt[n] = (char)b.pbData[n]; Txt[n] = 0; }
    SecureZeroMemory(b.pbData, b.cbData); LocalFree(b.pbData); return n;
}
