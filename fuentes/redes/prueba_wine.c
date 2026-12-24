#include <windows.h>
#include <stdio.h>
typedef unsigned char u8; typedef unsigned int u32;
#define DIR_W L"C:\\WinsocWifi\\"
#define US L"usuario\\"
#define DIR_U "C:\\WinsocWifi\\usuario\\"
#define C_BAD 0
#define Log(c,...) (printf("LOG " __VA_ARGS__),puts(""))
#include "clave.h"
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

#undef DIR_W
#define DIR_W "C:\\WinsocWifi\\"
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
        e = i++; while (e > s && (f[e - 1] == '\r' || f[e - 1] == ' ' || f[e - 1] == '\t')) e--;
        if (e - s >= 4 && !memcmp(f + s, "RED=", 4) && kN < MAXK) {
            s += 4; for (k = 0; s < e && k < 32; s++) kSsid[kN][k++] = (char)f[s];
            kSsid[kN][k] = 0; kSsidLen[kN] = k; kPassLen[kN] = 0; kN++;
        } else if (e - s >= 6 && !memcmp(f + s, "CLAVE=", 6) && kN) {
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


int main(int c,char**v){ static char b[20000]; DWORD n; int i;
 if(c>2&&!strcmp(v[1],"poner")){SaveNet(v[2],v[3]);}
 else if(c>1&&!strcmp(v[1],"cifrar"))CifraViejas();
 ReadKnown(); for(i=0;i<(int)kN;i++)printf("%s=[%s]\n",kSsid[i],kPass[i]);
 n=ReadAll(US L"wifi_config.txt",b,sizeof b); printf("archivo %u bytes, texto claro: %s\n",n,strstr(b,"CLAVE=")?"SI":"no"); return 0;}