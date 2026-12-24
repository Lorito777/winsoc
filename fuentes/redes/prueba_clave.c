#include <stdio.h>
#include <string.h>
#include <stdlib.h>
typedef unsigned int DWORD,u32; typedef unsigned char BYTE,u8; typedef int BOOL; typedef const wchar_t*LPCWSTR; typedef wchar_t*LPWSTR;
#define WINAPI
#define __declspec(x)
#define SecureZeroMemory(p,n) memset(p,0,n)
#define LocalFree free
#define lstrlenA(s) ((int)strlen(s))
#define MAXK 8
#define C_BAD 0
#define Log(c,...) (printf("LOG " __VA_ARGS__),puts(""))
#define CLV_PRUEBA
#include "clave.h"
static int roto=0;
BOOL CryptProtectData(CLV_BLOB*a,LPCWSTR d,CLV_BLOB*e,void*x,void*y,DWORD f,CLV_BLOB*o){ if(roto)return 0; o->cbData=a->cbData+170;o->pbData=malloc(o->cbData);for(DWORD i=0;i<o->cbData;i++)o->pbData[i]=i<170?(BYTE)(i*37+1):a->pbData[i-170]^0x5A;return 1;}
BOOL CryptUnprotectData(CLV_BLOB*a,LPWSTR*d,CLV_BLOB*e,void*x,void*y,DWORD f,CLV_BLOB*o){ if(a->cbData<171||a->pbData[0]!=1)return 0;o->cbData=a->cbData-170;o->pbData=malloc(o->cbData);for(DWORD i=0;i<o->cbData;i++)o->pbData[i]=a->pbData[170+i]^0x5A;return 1;}
static char F[60000]; static DWORD FN;
static DWORD ReadAll(LPCWSTR n,char*b,DWORD max){DWORD r=FN<max-1?FN:max-1;memcpy(b,F,r);b[r]=0;return r;}
static void WriteAll(LPCWSTR n,const char*b,DWORD k){memcpy(F,b,k);FN=k;F[k]=0;}
static DWORD Pega(char *b, DWORD o, const char *s) { while (*s) b[o++] = *s++; return o; }
static void SaveNet(const char *ssid, const char *pass)
{
    static char in[16384], out[40000], hex[CLV_MAXHEX + 2]; DWORD n = ReadAll(L"wifi_config.txt", in, sizeof(in)), o = 0; char *p = in; int skip = 0;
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
    WriteAll(L"wifi_config.txt", out, o);
    SecureZeroMemory(in, sizeof(in)); SecureZeroMemory(out, sizeof(out)); (void)n;
}

// al abrir: si quedan claves en texto de una version anterior, cifrarlas
static void CifraViejas(void)
{
    static char in[16384]; char *p = in; int hay = 0;
    ReadAll(L"wifi_config.txt", in, sizeof(in));
    while (*p) { if (!memcmp(p, "CLAVE=", 6)) hay = 1; while (*p && *p != '\n') p++; if (*p) p++; }
    SecureZeroMemory(in, sizeof(in));
    if (hay) SaveNet("", NULL);
}

static char kSsid[MAXK][33], kPass[MAXK][65]; static u32 kSsidLen[MAXK], kPassLen[MAXK], kN;

static void lee(void){ u32 i=0,len=FN; u8*f=malloc(FN+16); memcpy(f,F,FN); kN=0;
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
 free(f); }
static int mal; static void es(int k,const char*s,const char*p){ int ok=k<(int)kN&&!strcmp(kSsid[k],s)&&kPassLen[k]==strlen(p)&&!memcmp(kPass[k],p,strlen(p)); printf("%s %s\n",ok?"OK ":"MAL",s); mal+=!ok; }
int main(){ char L[64]; memset(L,'k',63);L[63]=0;
 const char*v="# nota\r\nRED=Casa Uno\r\nCLAVE=hola mundo 1\r\n\r\nRED=Otra\nCLAVE=conpies%d%s\nRED=Abierta\r\n"; strcpy(F,v);FN=strlen(v);
 CifraViejas(); lee(); es(0,"Casa Uno","hola mundo 1"); es(1,"Otra","conpies%d%s"); es(2,"Abierta",""); if(strstr(F,"CLAVE=")||strstr(F,"hola")){puts("MAL quedo texto");mal++;} if(!strstr(F,"# nota"))mal++;
 SaveNet("Nueva",L); SaveNet("Casa Uno","cambiada99"); lee(); es(0,"Otra","conpies%d%s"); es(2,"Nueva",L); es(3,"Casa Uno","cambiada99"); 
 SaveNet("Otra",NULL); lee(); es(0,"Abierta",""); es(1,"Nueva",L); printf("%u redes\n",kN); mal+=kN!=3;
 SaveNet("Casa","prefijo123"); lee(); es(2,"Casa Uno","cambiada99"); es(3,"Casa","prefijo123");
 roto=1; SaveNet("SinCrypt","enclaro12"); lee(); es(4,"SinCrypt","enclaro12"); roto=0; CifraViejas(); lee(); es(4,"SinCrypt","enclaro12"); mal+=strstr(F,"CLAVE=")!=0;
 FN=0;F[0]=0; CifraViejas(); SaveNet("Primera","primera123"); lee(); es(0,"Primera","primera123");
 strcpy(F,"RED=X\r\nCLAVEX=zz12\r\nRED=Y\r\nCLAVEX=01020304\r\nRED=Z\r\nCLAVEX=\r\n");FN=strlen(F); lee(); es(0,"X","");es(1,"Y","");es(2,"Z","");
 puts(mal?"FALLA":"TODO BIEN"); return mal; }