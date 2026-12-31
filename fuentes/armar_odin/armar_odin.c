// WINSOC - armar_odin: hace el archivo de Odin (AP) para la Galaxy Tab A8 SM-X200 a partir del firmware oficial de Samsung.
// Del firmware oficial solo toma boot.img: de ahi salen el arbol de dispositivo, el bloque de firma y el vbmeta que el bootloader
// exige. No los modifica. Cambia el nucleo por el UEFI de WINSOC (boot) y por el taller de instalacion (recovery).
// Uso: armar_odin [--es | --en] [AP_X200....tar.md5]     sin nada: lo busca en su carpeta y en Descargas.
// Compilar: zig cc -target x86_64-windows-gnu -O2 -municode -o armar_odin.exe armar_odin.c     (Linux: cc -O2 -o armar_odin armar_odin.c)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#include <wchar.h>
typedef wchar_t CH;
#define T(x) L##x
#define ABRE(p, m) _wfopen(p, L##m)
#define IR(f, o) _fseeki64(f, o, SEEK_SET)
#define PF L"%ls"
#define SEP L'\\'
#define LARGO wcslen
#define BORRA _wremove
#define RENOMBRA _wrename
#else
#include <dirent.h>
#include <unistd.h>
typedef char CH;
#define T(x) x
#define ABRE(p, m) fopen(p, m)
#define IR(f, o) fseeko(f, o, SEEK_SET)
#define PF "%s"
#define SEP '/'
#define LARGO strlen
#define BORRA remove
#define RENOMBRA rename
#endif
#define PAG 2048u
#define PART (64u * 1024 * 1024)
typedef unsigned char U8;

// lo unico probado en una tablet de verdad
static const struct { const char *Dtb, *Nombre; } g_Probados[] = { { "61e001ae22", "X200XXS6DYG6 (Android 14)" } };

static int g_En = 0;                               // 1 = ingles: los mensajes y tambien las pantallas de la tablet
#define T_(es, en) (g_En ? (en) : (es))
static int Falla(const char *m) { printf("\n  %s: %s\n", T_("NO SE PUDO", "FAILED"), m); return 1; }
static uint32_t L32(const U8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t B64(const U8 *p) { uint64_t v = 0; for (int i = 0; i < 8; i++) v = v << 8 | p[i]; return v; }
static void P32(U8 *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (U8)(v >> 8 * i); }
static void PB64(U8 *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (U8)(v >> (56 - 8 * i)); }
static uint32_t Sube(uint32_t n, uint32_t a) { return (n + a - 1) / a * a; }

// ---- SHA-1 (el identificador que mkbootimg pone en la cabecera) ----
typedef struct { uint32_t h[5]; U8 b[64]; uint64_t n; } SHA;
#define ROL(x, k) ((x) << (k) | (x) >> (32 - (k)))
static void ShaB(SHA *s, const U8 *p)
{
    uint32_t w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f, k, t;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (int i = 0; i < 80; i++) {
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; } else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; } else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        t = ROL(a, 5) + f + e + k + w[i]; e = d; d = c; c = ROL(b, 30); b = a; a = t;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}
static void ShaI(SHA *s) { static const uint32_t i[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 }; memcpy(s->h, i, 20); s->n = 0; }
static void ShaU(SHA *s, const U8 *p, size_t n)
{
    while (n) {
        size_t o = s->n % 64, k = 64 - o < n ? 64 - o : n;
        memcpy(s->b + o, p, k); s->n += k; p += k; n -= k;
        if (s->n % 64 == 0) ShaB(s, s->b);
    }
}
static void ShaF(SHA *s, U8 *o)
{
    uint64_t bits = s->n * 8; U8 x = 0x80, l[8];
    ShaU(s, &x, 1); x = 0; while (s->n % 64 != 56) ShaU(s, &x, 1);
    PB64(l, bits); ShaU(s, l, 8);
    for (int i = 0; i < 20; i++) o[i] = (U8)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}
// ---- xxHash32 (la suma de control de los .lz4) ----
static uint32_t Xx32(const U8 *p, size_t n)
{
    const uint32_t A = 2654435761u, B = 2246822519u, C = 3266489917u, D = 668265263u, E = 374761393u;
    const U8 *f = p + n; uint32_t h;
    if (n >= 16) {
        uint32_t v[4] = { A + B, B, 0, 0u - A };
        for (; f - p >= 16; p += 16) for (int i = 0; i < 4; i++) v[i] = ROL(v[i] + L32(p + 4 * i) * B, 13) * A;
        h = ROL(v[0], 1) + ROL(v[1], 7) + ROL(v[2], 12) + ROL(v[3], 18);
    } else h = E;
    h += (uint32_t)n;
    for (; f - p >= 4; p += 4) h = ROL(h + L32(p) * C, 17) * D;
    for (; p < f; p++) h = ROL(h + *p * E, 11) * A;
    h ^= h >> 15; h *= B; h ^= h >> 13; h *= C; return h ^ h >> 16;
}
// ---- LZ4 (formato de archivo); deja exactamente Tam bytes o devuelve 0 ----
static int Lz4(const U8 *s, size_t n, U8 *o, size_t Tam)
{
    size_t p = 7, w = 0; int flg;
    if (n < 15 || L32(s) != 0x184D2204) return 0;
    flg = s[4]; if (flg >> 6 != 1) return 0;
    if (flg & 8) { if (L32(s + 6) != Tam || L32(s + 10)) return 0; p += 8; }
    if (flg & 1) p += 4;
    for (;;) {
        uint32_t t; int crudo; size_t f;
        if (p + 4 > n) return 0;
        t = L32(s + p); p += 4; if (!t) break;
        crudo = t >> 31; t &= 0x7FFFFFFF; if (t > n - p) return 0;
        f = p + t;
        if (crudo) { if (t > Tam - w) return 0; memcpy(o + w, s + p, t); w += t; p = f; }
        else while (p < f) {
            int k = s[p++]; size_t l = k >> 4, m = k & 15, d; U8 x;
            if (l == 15) do { if (p >= f) return 0; x = s[p++]; l += x; } while (x == 255);
            if (l > f - p || l > Tam - w) return 0;
            memcpy(o + w, s + p, l); w += l; p += l;
            if (p == f) break;
            if (f - p < 2) return 0;
            d = s[p] | s[p + 1] << 8; p += 2;
            if (m == 15) do { if (p >= f) return 0; x = s[p++]; m += x; } while (x == 255);
            m += 4; if (!d || d > w || m > Tam - w) return 0;
            for (; m; m--, w++) o[w] = o[w - d];
        }
        if (flg & 16) p += 4;
    }
    if (w != Tam) return 0;
    if (flg & 4) { if (p + 4 > n || L32(s + p) != Xx32(o, Tam)) return 0; }
    return 1;
}
// ---- buscar boot.img dentro del AP ----
static uint64_t Num(const U8 *p, int n)
{
    uint64_t v = 0;
    if (p[0] & 0x80) { for (int i = 1; i < n; i++) v = v << 8 | p[i]; return v; }
    for (int i = 0; i < n; i++) if (p[i] >= '0' && p[i] <= '7') v = v * 8 + (p[i] - '0');
    return v;
}
static U8 *LeeBoot(const CH *Ruta)
{
    FILE *f = ABRE(Ruta, "rb"); U8 h[512], *b = NULL; int64_t o = 0; int dicho = 0;
    if (!f) { Falla(T_("no pude abrir el firmware.", "could not open the firmware.")); return NULL; }
    for (;;) {
        uint64_t n; char nom[101]; int lz;
        if (IR(f, o) || fread(h, 1, 512, f) != 512 || !h[0]) break;
        memcpy(nom, h, 100); nom[100] = 0;
        if (memcmp(h + 257, "ustar", 5) && o == 0) { Falla(T_("ese archivo no es un AP de Odin (.tar o .tar.md5).", "that file is not an Odin AP (.tar or .tar.md5).")); fclose(f); return NULL; }
        n = Num(h + 124, 12); lz = !strcmp(nom, "boot.img.lz4");
        if (lz || !strcmp(nom, "boot.img")) {
            if (n > 2 * (uint64_t)PART || (!lz && n != PART)) { dicho = Falla(T_("el boot.img de ese firmware no mide lo que debe (64 MB).", "the boot.img in that firmware has the wrong size (it should be 64 MB).")); break; }
            U8 *c = malloc((size_t)n + 1);
            if (!c || fread(c, 1, (size_t)n, f) != n) { dicho = Falla(T_("el firmware esta incompleto. Descargalo otra vez.", "the firmware is incomplete. Download it again.")); free(c); break; }
            if (!lz) b = c;
            else { b = malloc(PART); if (b && !Lz4(c, (size_t)n, b, PART)) { free(b); b = NULL; dicho = Falla(T_("boot.img.lz4 esta danado. Descarga el firmware otra vez.", "boot.img.lz4 is damaged. Download the firmware again.")); } free(c); }
            fclose(f); return b;
        }
        o += 512 + (int64_t)((n + 511) / 512 * 512);
    }
    if (!dicho) Falla(T_("no encontre boot.img ahi adentro. Tiene que ser el archivo que empieza por AP_ (no BL, CP ni CSC).", "there is no boot.img inside. It has to be the file that starts with AP_ (not BL, CP or CSC)."));
    fclose(f); return b;
}
typedef struct { const U8 *Dtb, *Firma, *Vb, *Pie, *Cab; uint32_t DtbN, FirmaN, VbN; } PIEZAS;
static int Revisa(const U8 *b, PIEZAS *z)
{
    uint32_t k = L32(b + 8), r = L32(b + 16), d = L32(b + 1648); uint64_t fin, orig, vo, vn;
    if (memcmp(b, "ANDROID!", 8) || L32(b + 40) != 2 || L32(b + 36) != PAG) return Falla(T_("el boot.img no tiene el formato de esta tablet.", "the boot.img does not have this tablet's format."));
    if (k > PART || r > PART || d > PART || !d || L32(b + 24) || L32(b + 1632)) return Falla(T_("el boot.img no tiene las partes esperadas.", "the boot.img does not have the expected parts."));
    fin = (uint64_t)PAG + Sube(k, PAG) + Sube(r, PAG) + Sube(d, PAG);
    z->Pie = b + PART - 64;
    if (memcmp(z->Pie, "AVBf", 4)) return Falla(T_("al boot.img le falta el sello de verificacion.", "the boot.img has no verification seal."));
    orig = B64(z->Pie + 12); vo = B64(z->Pie + 20); vn = B64(z->Pie + 28);
    if (fin > orig || orig > PART || orig - fin > 65536 || vo > PART || vn > 65536 || vo + vn > PART - 64 || vo < orig) return Falla(T_("el boot.img esta danado.", "the boot.img is damaged."));
    if (orig - fin < 16 || memcmp(b + fin, "SEANDROIDENFORCE", 16) || memcmp(b + vo, "AVB0", 4)) return Falla(T_("ese boot.img no es el original de Samsung (esta modificado).", "that boot.img is not Samsung's original (it was modified)."));
    z->Cab = b; z->Dtb = b + fin - Sube(d, PAG); z->DtbN = d; z->Firma = b + fin; z->FirmaN = (uint32_t)(orig - fin); z->Vb = b + vo; z->VbN = (uint32_t)vn;
    return 0;
}
static U8 *Imagen(const PIEZAS *z, const U8 *K, uint32_t Kn, const U8 *R, uint32_t Rn, const char *Linea)
{
    U8 *o = calloc(1, PART), n4[4]; SHA s; uint32_t a = PAG, b = a + Sube(Kn, PAG), c = b + Sube(Rn, PAG), e = c + Sube(z->DtbN, PAG), orig = e + z->FirmaN, v = Sube(orig, 4096);
    const struct { const U8 *p; uint32_t n; } q[5] = { { K, Kn }, { R, Rn }, { NULL, 0 }, { NULL, 0 }, { z->Dtb, z->DtbN } };
    if (!o || strlen(Linea) >= 512 || (uint64_t)v + z->VbN > PART - 64) { free(o); return NULL; }
    memcpy(o, z->Cab, PAG); P32(o + 8, Kn); P32(o + 16, Rn);
    memset(o + 64, 0, 512); strcpy((char *)o + 64, Linea);
    ShaI(&s); for (int i = 0; i < 5; i++) { if (q[i].n) ShaU(&s, q[i].p, q[i].n); P32(n4, q[i].n); ShaU(&s, n4, 4); }
    memset(o + 576, 0, 32); ShaF(&s, o + 576);
    memcpy(o + a, K, Kn); memcpy(o + b, R, Rn); memcpy(o + c, z->Dtb, z->DtbN); memcpy(o + e, z->Firma, z->FirmaN); memcpy(o + v, z->Vb, z->VbN);
    memcpy(o + PART - 64, z->Pie, 64); PB64(o + PART - 64 + 12, orig); PB64(o + PART - 64 + 20, v);
    return o;
}
static U8 *Lee(const CH *Dir, const CH *Nom, uint32_t *N)
{
    CH r[1200]; FILE *f; long n; U8 *b;
    if (LARGO(Dir) + LARGO(Nom) > 1150) return NULL;
#ifdef _WIN32
    swprintf(r, 1200, L"%ls%ls", Dir, Nom);
#else
    snprintf(r, 1200, "%s%s", Dir, Nom);
#endif
    if (!(f = ABRE(r, "rb"))) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = n > 0 && n < (long)PART ? malloc(n) : NULL;
    if (b && fread(b, 1, n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f); *N = (uint32_t)n; return b;
}
static int PonTar(FILE *f, const char *Nom, const U8 *D, uint32_t N)
{
    U8 h[512] = { 0 }; unsigned s = 0;
    strcpy((char *)h, Nom); memcpy(h + 100, "0000644", 8); memcpy(h + 108, "0000000", 8); memcpy(h + 116, "0000000", 8);
    sprintf((char *)h + 124, "%011o", N); memcpy(h + 136, "00000000000", 12); memset(h + 148, ' ', 8); h[156] = '0';
    memcpy(h + 257, "ustar", 6); memcpy(h + 263, "00", 2); strcpy((char *)h + 265, "root"); strcpy((char *)h + 297, "root");
    for (int i = 0; i < 512; i++) s += h[i];
    sprintf((char *)h + 148, "%06o", s); h[155] = ' ';
    return fwrite(h, 1, 512, f) == 512 && fwrite(D, 1, N, f) == N;      // 64 MB es multiplo de 512: no hace falta relleno
}
// ---- encontrar el AP ----
static int EsAp(const char *n)
{
    size_t l = strlen(n);
    return !strncmp(n, "AP_X200", 7) && ((l > 4 && !strcmp(n + l - 4, ".tar")) || (l > 8 && !strcmp(n + l - 8, ".tar.md5")));
}
static int Busca(const CH *Dir, CH *Sal)
{
    int k = 0;
#ifdef _WIN32
    WIN32_FIND_DATAW d; wchar_t p[1200]; HANDLE h;
    if (wcslen(Dir) > 800) return 0;
    swprintf(p, 1200, L"%lsAP_X200*", Dir);
    if ((h = FindFirstFileW(p, &d)) == INVALID_HANDLE_VALUE) return 0;
    do { char n[300]; size_t i; for (i = 0; d.cFileName[i] && i < 299; i++) n[i] = d.cFileName[i] < 127 ? (char)d.cFileName[i] : '?'; n[i] = 0;
         if (EsAp(n)) { k++; swprintf(Sal, 1200, L"%ls%ls", Dir, d.cFileName); } } while (FindNextFileW(h, &d));
    FindClose(h);
#else
    DIR *h = opendir(*Dir ? Dir : "."); struct dirent *e;
    if (!h) return 0;
    while ((e = readdir(h))) if (EsAp(e->d_name)) { k++; snprintf(Sal, 1200, "%s%s", Dir, e->d_name); }
    closedir(h);
#endif
    return k;
}
#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
    static CH dir[1200], ap[1200], sal[1300], tmp[1300]; int k = 0, forzar = 0, idioma = 0; const CH *dado = NULL;
    U8 *b, *u, *tk, *tr, *i1, *i2, *re, d[20]; uint32_t un, tkn, trn; PIEZAS z; SHA s; char hx[11]; FILE *f; const char *cual = NULL;
    static const U8 vacio[50] = { 0x1f,0x8b,8,0,0,0,0,0,2,3,0x33,0x30,0x37,0x30,0x37,0x30,0x34,0x20,0x0e,0x10,0xab,0x0e,0x1d,0x38,0xc1,0x18,0x21,0x41,0x8e,0x9e,0x3e,0xae,0x41,0x8a,0x8a,0x8a,
        0x0c,0xa3,0x60,0x50,0x00,0x00,0xc7,0x22,0x8a,0xc3,0x00,0x02,0x00,0x00 };      // ramdisk vacio: el UEFI no lo usa
    for (int i = 1; i < argc; i++) { if (LARGO(argv[i]) == 8 && argv[i][0] == T('-') && argv[i][1] == T('-') && argv[i][2] == T('f')) forzar = 1; else if (LARGO(argv[i]) == 4 && argv[i][0] == T('-') && argv[i][1] == T('-') && argv[i][2] == T('e')) idioma = argv[i][3] == T('n') ? 2 : 1; else dado = argv[i]; }
    if (!idioma) {                                       // lo primero: escoger el idioma. De aqui en adelante todo sale en ese
        char l[64];
        for (;;) {
            printf("  Idioma / Language\n\n    1 = Espanol\n    2 = English\n\n  Escribe 1 o 2 / Type 1 or 2: "); fflush(stdout);
            if (!fgets(l, sizeof l, stdin)) { idioma = 1; break; }
            if (*l == '1' || *l == 'e' && l[1] == 's') { idioma = 1; break; }
            if (*l == '2' || *l == 'e' && l[1] == 'n') { idioma = 2; break; }
            printf("\n");
        }
        printf("\n");
    }
    g_En = idioma == 2;
    printf(T_("WINSOC - armar el archivo de Odin para la Galaxy Tab A8 SM-X200\n\n", "WINSOC - build the Odin file for the Galaxy Tab A8 SM-X200\n\n"));
    printf(T_("  Idioma: espanol\n", "  Language: English\n"));
#ifdef _WIN32
    GetModuleFileNameW(NULL, dir, 800);
#else
    snprintf(dir, 800, "%s", argv[0]);
#endif
    { size_t n = LARGO(dir); while (n && dir[n - 1] != SEP) n--; dir[n] = 0; }
    {   // que el instalador del PC y los programas de la tablet salgan en el mismo idioma
        CH id[1300]; FILE *g;
#ifdef _WIN32
        swprintf(id, 1300, L"%ls..\\idioma.txt", dir);
#else
        snprintf(id, 1300, "%s../idioma.txt", dir);
#endif
        if ((g = ABRE(id, "wb"))) { fputs(g_En ? "en" : "es", g); fclose(g); }
    }
    if (dado) {
        if (LARGO(dado) > 1100) return Falla(T_("la ruta es demasiado larga.", "the path is too long."));
        memcpy(ap, dado, (LARGO(dado) + 1) * sizeof(CH)); k = 1;
    } else {
        k = Busca(dir, ap);
#ifdef _WIN32
        if (!k) { wchar_t p[1000], u8[800]; DWORD n = GetEnvironmentVariableW(L"USERPROFILE", u8, 700); if (n && n < 700) { swprintf(p, 1000, L"%ls\\Downloads\\", u8); k = Busca(p, ap); } }
#endif
        if (!k) return Falla(T_("no encontre el firmware. Pon aqui el archivo que empieza por AP_X200 (o arrastralo encima del .bat).", "no firmware found. Put the file that starts with AP_X200 here (or drag it onto the .bat)."));
        if (k > 1) return Falla(T_("hay varios firmwares AP_X200. Arrastra el que quieras encima del .bat.", "there is more than one AP_X200 firmware. Drag the one you want onto the .bat."));
    }
#ifdef _WIN32
    { const wchar_t *n = wcsrchr(ap, L'\\'); n = n ? n + 1 : ap; if (wcsncmp(n, L"AP_", 3) || !wcsstr(n, L"X200")) return Falla(T_("ese no es el AP de una SM-X200. El nombre debe empezar por AP_X200. La X205 (con SIM) no sirve.", "that is not the AP of an SM-X200. The name must start with AP_X200. The X205 (with SIM) does not work.")); }
#else
    { const char *n = strrchr(ap, '/'); n = n ? n + 1 : ap; if (strncmp(n, "AP_", 3) || !strstr(n, "X200")) return Falla(T_("ese no es el AP de una SM-X200. El nombre debe empezar por AP_X200. La X205 (con SIM) no sirve.", "that is not the AP of an SM-X200. The name must start with AP_X200. The X205 (with SIM) does not work.")); }
#endif
    printf("  Firmware: "); fflush(stdout); 
#ifdef _WIN32
    { char n[1300]; WideCharToMultiByte(CP_OEMCP, 0, ap, -1, n, 1300, NULL, NULL); printf("%s\n", n); }
#else
    printf("%s\n", ap);
#endif
    u = Lee(dir, g_En ? T("piezas/uefi_en.fd") : T("piezas/uefi.fd"), &un); tk = Lee(dir, T("piezas/taller_kernel"), &tkn); tr = Lee(dir, g_En ? T("piezas/taller_ramdisk_en.gz") : T("piezas/taller_ramdisk.gz"), &trn);
    if (!u || !tk || !tr) return Falla(T_("falta la carpeta \"piezas\" al lado de este programa. Descomprime el .zip completo antes de abrirlo.", "the \"piezas\" folder is missing next to this program. Extract the whole .zip before opening it."));
    if (un != 4194304) return Falla(T_("piezas/uefi.fd esta incompleto.", "the UEFI file in \"piezas\" is incomplete."));
    printf(T_("  Leyendo boot.img...\n", "  Reading boot.img...\n")); if (!(b = LeeBoot(ap))) return 1;
    if (Revisa(b, &z)) return 1;
    ShaI(&s); ShaU(&s, z.Dtb, z.DtbN); ShaF(&s, d); for (int i = 0; i < 5; i++) sprintf(hx + 2 * i, "%02x", d[i]);
    for (size_t i = 0; i < sizeof g_Probados / sizeof *g_Probados; i++) if (!strcmp(hx, g_Probados[i].Dtb)) cual = g_Probados[i].Nombre;
    if (cual) printf(T_("  Version conocida: %s\n", "  Known version: %s\n"), cual);
    else {
        printf(T_("  OJO: esta version del firmware no se ha probado (codigo %s). La probada es %s.\n", "  WARNING: this firmware version is not tested (code %s). The tested one is %s.\n"), hx, g_Probados[0].Nombre);
        if (!forzar) return Falla(T_("para no arriesgar tu tablet, usa el firmware probado. (Si sabes lo que haces: --forzar)", "to keep your tablet safe, use the tested firmware. (If you know what you are doing: --forzar)"));
    }
    printf(T_("  Armando...\n", "  Building...\n"));
    i1 = Imagen(&z, u, un, vacio, sizeof vacio, "winsoc uefi");
    i2 = Imagen(&z, tk, tkn, tr, trn, "console=tty0 loglevel=4 panic=15 androidboot.wdten=NULL");
    if (!i1 || !i2) return Falla(T_("no alcanzo la memoria o las piezas no caben.", "not enough memory, or the pieces do not fit."));
#ifdef _WIN32
    swprintf(sal, 1300, L"%lsWINSOC_AP.tar", dir); swprintf(tmp, 1300, L"%lsWINSOC_AP.parcial", dir);
#else
    snprintf(sal, 1300, "%sWINSOC_AP.tar", dir); snprintf(tmp, 1300, "%sWINSOC_AP.parcial", dir);
#endif
    if (!(f = ABRE(tmp, "wb"))) return Falla(T_("no pude escribir en esta carpeta. Muevela al Escritorio e intenta otra vez.", "could not write in this folder. Move it to the Desktop and try again."));
    { static const U8 cero[8192]; int ok = PonTar(f, "boot.img", i1, PART) && PonTar(f, "recovery.img", i2, PART) && fwrite(cero, 1, 8192, f) == 8192;
      if (fclose(f)) ok = 0;
      re = malloc(PART); f = ok ? ABRE(tmp, "rb") : NULL;                  // volver a leer lo escrito y comparar
      ok = f && re && !IR(f, 512) && fread(re, 1, PART, f) == PART && !memcmp(re, i1, PART) && !IR(f, 1024 + (int64_t)PART) && fread(re, 1, PART, f) == PART && !memcmp(re, i2, PART);
      if (f) fclose(f);
      if (!ok) { BORRA(tmp); return Falla(T_("el disco no guardo bien el archivo. Revisa que haya espacio (150 MB).", "the disk did not save the file correctly. Check the free space (150 MB).")); } }
    BORRA(sal); if (RENOMBRA(tmp, sal)) return Falla(T_("no pude guardar WINSOC_AP.tar. Si lo tienes abierto en Odin, cierra Odin.", "could not save WINSOC_AP.tar. If it is open in Odin, close Odin."));
    printf(T_("\n  LISTO: WINSOC_AP.tar\n\n  En Odin va SOLO en la casilla AP. BL, CP, CSC y USERDATA quedan vacias. Re-Partition SIN marcar.\n",
        "\n  DONE: WINSOC_AP.tar\n\n  In Odin it goes ONLY in the AP box. Leave BL, CP, CSC and USERDATA empty. Re-Partition must be UNCHECKED.\n"));
    return 0;
}
