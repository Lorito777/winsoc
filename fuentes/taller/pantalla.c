/* pantalla: escribe lineas de texto en la pantalla de la Tab A8 desde el taller (Linux), dibujando directo en la
 * memoria de video que dejo el bootloader (0x9E000000, 1200x1920 XRGB8888, igual que el UEFI WINSOC), acostado.
 * Uso: pantalla "linea" ...   (linea que empieza con '!' = roja, '+' = verde, '*' = naranja). Proyecto WINSOC. */
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#define STATIC static
#define CONST const
#include "font.h"
#define FB 0x9E000000UL
#define W 1200
#define H 1920
#define LW 1920
#define LH 1200
static volatile uint32_t *fb;
static void px(int x, int y, uint32_t c) { if (x >= 0 && x < LW && y >= 0 && y < LH) fb[x * W + (W - 1 - y)] = c; }
static void car(int x, int y, unsigned ch, int s, uint32_t c)
{
    int r, k, a, b;
    if (ch < 32 || ch > 126) ch = '?';
    for (r = 0; r < WFONT_H; r++)
        for (k = 0; k < WFONT_W; k++)
            if (mWinsocFont[ch - 32][r] & (0x80 >> k))
                for (a = 0; a < s; a++) for (b = 0; b < s; b++) px(x + k * s + b, y + r * s + a, c);
}
int main(int n, char **v)
{
    int f = open("/dev/mem", O_RDWR | O_SYNC), i, y, s = 3;
    void *m;
    if (f < 0) return 1;
    m = mmap(0, W * H * 4, PROT_READ | PROT_WRITE, MAP_SHARED, f, FB);
    if (m == MAP_FAILED) return 2;
    fb = m;
    for (i = 0; i < W * H; i++) fb[i] = 0x00101820;
    y = 120;
    for (i = 1; i < n; i++) {
        const char *t = v[i]; uint32_t c = 0x00E0E0E0; int L, x;
        if (*t == '!') { c = 0x00FF5050; t++; } else if (*t == '+') { c = 0x0050E650; t++; } else if (*t == '*') { c = 0x00FF9628; t++; }
        L = strlen(t); if (L * WFONT_W * s > LW - 80) L = (LW - 80) / (WFONT_W * s);
        x = (LW - L * WFONT_W * s) / 2;
        for (int k = 0; k < L; k++) car(x + k * WFONT_W * s, y, (unsigned char)t[k], s, c);
        y += WFONT_H * s + 18;
    }
    msync(m, W * H * 4, MS_SYNC);
    return 0;
}
