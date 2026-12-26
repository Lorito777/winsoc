/* Prueba en el PC del tactil Focaltech (WinsocTouchFts.h) contra un SPI2 y un FT8201AB simulados.
   gcc -O1 -g -fsanitize=address,undefined -o prueba_fts prueba_fts.c && ./prueba_fts
   Con -DSAMSUNG=\"archivo.c\" compara ademas, byte por byte, con lo que manda el driver original (ver el final). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
/* ---------- chip ---------- */
static unsigned long long T;                         /* microsegundos simulados */
static struct { int rst, on, boot, app, pide_ecc, muerto; unsigned long long t0, tapp; u32 dir; u8 ram[1 << 20]; u8 ecc[2]; u8 tq[62]; } C;
static u8 tb[40000], rb[40000]; static u32 tn; static int cs;
static int f_estado, f_bit, f_ram;                   /* fallas: respuesta ocupada, bit cambiado al leer, RAM danada */
static u8 *reg; static size_t regn; static int graba; static u32 modo_malo;
static u16 ecc(const u8 *d, u32 n) { u16 e = 0; for (u32 i = 0; i < n; i += 2) { e ^= d[i] << 8 | d[i+1]; for (int j = 0; j < 16; j++) e = e & 1 ? e >> 1 ^ ((1<<15)+(1<<10)+(1<<3)) : e >> 1; } return e; }
static u16 crc(const u8 *d, u32 n) { u16 c = 0xFFFF; while (n--) { c ^= *d++; for (int j = 0; j < 8; j++) c = c & 1 ? c >> 1 ^ 0x8408 : c >> 1; } return c; }
static u8 resp[300]; static int respn;
static void reset(int v) { if (!v) { C.boot = C.app = 0; C.rst = 1; } else if (C.rst) { C.rst = 0; C.on = 1; C.t0 = T; } }
static int listo(void) { return C.on && !C.rst && !C.muerto && T - C.t0 >= 5000; }
static void lee(u8 cmd, u32 n) {
  u8 d[290]; memset(d, 0, sizeof d); respn = 0; if (n > 280) return;
  if (C.app) { int ok = T >= C.tapp; if (cmd == 0xA3) d[0] = ok ? 0x82 : 0xEF; else if (cmd == 0x9F) d[0] = 0x0B; else if (cmd == 0xA6) d[0] = 0x11; else if (cmd == 1) memcpy(d, C.tq, 62); }
  else if (C.boot) { if (cmd == 0x90) { d[0] = 0x82; d[1] = 1; } else if (cmd == 0xCE) d[0] = C.pide_ecc && --C.pide_ecc == 0 ? (C.pide_ecc = 1, 0xA5) : 0; else if (cmd == 0xCD) memcpy(d, C.ecc, 2); else memset(d, 0xEF, n); }
  else memset(d, 0xEF, n);
  u16 c = crc(d, n); memcpy(resp, d, n); resp[n] = c; resp[n+1] = c >> 8; respn = n + 2;
  if (f_bit > 0 && !--f_bit) resp[n / 2] ^= 4;
}
static u8 mueve(u8 b) {                              /* un byte por el cable, en los dos sentidos */
  u32 i = tn++; u8 r = 0; if (i < sizeof tb) tb[i] = b;
  if (!listo()) r = 0xFF; else if (i == 3) { if (f_estado > 0) { f_estado--; r = 0x20; } }
  else if (i >= 7 && (tb[1] & 0x80)) { if (i == 7) lee(tb[0], tb[2] << 8 | tb[3]); if ((int)i - 7 < respn) r = resp[i-7]; }
  if (i < sizeof rb) rb[i] = r; return r;
}
static void fin(void) {                              /* se solto el CS: ejecutar lo que llego */
  u32 n = tn; tn = 0; if (!n) return;
  if (graba) { reg = realloc(reg, regn + n + 4); memcpy(reg + regn, &n, 4); memcpy(reg + regn + 4, tb, n); regn += n + 4; }
  if (!listo() || (tb[1] & 0x80) || (rb[3] & 0xA0)) return;
  u32 l = tb[2] << 8 | tb[3]; u8 *d = tb + 7; if (l ? n != l + 7 : n != 4) { printf("largo malo: cmd %02x dice %u y llegaron %u\n", tb[0], l, n); exit(1); }
  if (!C.app && tb[0] == 0x55) C.boot = 1;
  if (C.boot && !C.app) switch (tb[0]) {
    case 0xAD: C.dir = d[0] << 16 | d[1] << 8 | d[2]; break;
    case 0xAE: memcpy(C.ram + (C.dir & 0xFFFFF), d, l); C.dir += l; if (f_ram > 0 && !--f_ram) C.ram[100] ^= 1; break;
    case 0xCC: { u16 e = ecc(C.ram + (d[0] << 16 | d[1] << 8 | d[2]), d[3] << 16 | d[4] << 8 | d[5]); C.ecc[0] = e >> 8; C.ecc[1] = e; C.pide_ecc = 4; break; }
    case 0x08: C.app = 1; C.tapp = T + 60000; break; }
}
/* ---------- controlador SPI2 + GPIO, a nivel de registros ---------- */
#define TC_SPI 0x1000UL
#define TC_APB_EB_SET 0x2000UL
#define TC_AP_CLK 0x3000UL
#define TC_GPIO 0x4000UL
static u32 R[0x1400]; static u8 fifo[64]; static int fi, fo;
static u32 rd(unsigned long a) { if (a == TC_SPI + 0x28) return 0x300; return R[a / 4]; }
static void wr(unsigned long a, u32 v) {
  R[a / 4] = v;
  if (a == TC_SPI + 8) { int act = !(v & 0x100); if (act && !cs) { tn = 0; fi = fo = 0; if ((v & (1u<<13 | 3)) != 2) modo_malo++; } if (!act && cs) fin(); cs = act; }
  if (a == TC_GPIO + 0x480) reset(v >> 1 & 1);
}
static void wr8(unsigned long a, u8 v) { (void)a; if (!cs) { puts("dato sin CS"); exit(1); } u8 r = mueve(v); if (R[(TC_SPI + 0xC) / 4] & 1u << 12) { if (fi - fo >= 32) { puts("FIFO desbordada"); exit(1); } fifo[fi++ & 63] = r; } }
static u8 rd8(unsigned long a) { (void)a; if (fo >= fi) { puts("FIFO vacia"); exit(1); } return fifo[fo++ & 63]; }
#define TC_RD32(a) rd(a)
#define TC_WR32(a, v) wr(a, v)
#define TC_RD8(a) rd8(a)
#define TC_WR8(a, v) wr8(a, v)
#define TC_UDELAY(us) (T += (us))
#define TC_FN static __attribute__((unused))
#include "WinsocTouchCore.h"
#define FT_CARGA
#include "WinsocTouchFts.h"

static int malas, hechas;
#define VE(x, t) do { hechas++; if (!(x)) { malas++; printf("MAL   %s\n", t); } else printf("bien  %s\n", t); } while (0)
static u8 fw[131072]; 
static void limpia(void) { memset(&C, 0, sizeof C); f_estado = f_bit = f_ram = 0; cs = 0; R[(TC_SPI + 8) / 4] = 0xF00; }
static u32 firm(u32 mitad) { for (u32 i = 0; i < sizeof fw; i++) fw[i] = rand(); fw[0x100] = mitad >> 8; fw[0x101] = mitad; fw[0x102] = ~mitad >> 8; fw[0x103] = ~mitad; return mitad * 2; }
static void dedo(int k, int ev, int id, int x, int y) { u8 *e = C.tq + 2 + k * 6; e[0] = ev << 6 | x >> 8; e[1] = x; e[2] = id << 4 | y >> 8; e[3] = y; }
#ifdef SAMSUNG
#include SAMSUNG
#endif
int main(void)
{
  setvbuf(stdout, 0, _IONBF, 0);
  u32 n = firm(0x999A); HX_POINTS p; u8 b[62]; int i;
  VE(FtEsPanel("lcd_ft8201ab_boe_boe_mipi_hdp") && !FtEsPanel("lcd_hx83102e_xy_hsd_mipi_hdp") && !FtEsPanel("lcd_nt36523b_qc_inx_mipi_hdp") && !FtEsPanel(""), "reconoce el panel por su nombre");
  limpia(); FtSpiInit(); VE(FtLoadFirmware(fw, n) == 0 && !memcmp(C.ram, fw, n), "carga normal: el firmware llega completo y arranca");
  VE(modo_malo == 0, "siempre en modo SPI 0");
  limpia(); FtSpiInit(); f_ram = 2; VE(FtLoadFirmware(fw, n) == 0 && !memcmp(C.ram, fw, n), "RAM danada en el primer intento: repite y queda bien");
  limpia(); FtSpiInit(); f_estado = 2; VE(FtLoadFirmware(fw, n) == 0, "chip ocupado dos veces: insiste");
  limpia(); FtSpiInit(); C.muerto = 1; VE(FtLoadFirmware(fw, n) == -3, "chip que no contesta: falla en el paso 3, no se cuelga");
  limpia(); FtSpiInit(); fw[0x102] ^= 1; VE(FtLoadFirmware(fw, n) == -2, "archivo danado: no lo manda"); fw[0x102] ^= 1;
  VE(FtLoadFirmware(fw, 1000) == -2 && FtLoadFirmware(fw, 10) == -1, "archivo cortado: no lo manda");
  for (i = 0; i < 40; i++) { u32 m = firm(0x90 + rand() % (48 * 1024 - 0x90)); limpia(); FtSpiInit(); if (FtLoadFirmware(fw, m) || memcmp(C.ram, fw, m)) break; } VE(i == 40, "40 firmwares de largos al azar");
  n = firm(0x999A); limpia(); FtSpiInit(); FtLoadFirmware(fw, n); T += 100000;
  memset(C.tq, 0xFF, 62); C.tq[1] = 0; VE(!FtLee(1, b, 62) && !FtPuntos(b, &p) && p.n == 0, "sin dedos");
  memset(C.tq, 0xFF, 62); C.tq[1] = 1; dedo(0, 0, 0, 0, 0); VE(!FtLee(1, b, 62) && !FtPuntos(b, &p) && p.n == 1 && !p.x[0] && !p.y[0], "un dedo en la esquina 0,0");
  C.tq[1] = 10; for (i = 0; i < 10; i++) dedo(i, 2, 9 - i, 1199 - i * 100, 1919 - i * 200); VE(!FtLee(1, b, 62) && !FtPuntos(b, &p) && p.n == 10 && p.x[0] == 1199 && p.y[0] == 1919 && p.id[0] == 9 && p.x[9] == 299 && p.y[9] == 119 && p.id[9] == 0, "diez dedos");
  memset(C.tq, 0xFF, 62); C.tq[1] = 1; dedo(0, 1, 0, 50, 60); dedo(1, 2, 3, 700, 800); VE(!FtLee(1, b, 62) && !FtPuntos(b, &p) && p.n == 1 && p.id[0] == 3 && p.x[0] == 700, "uno levantado y otro apoyado");
  C.tq[1] = 0x32; VE(!FtLee(1, b, 62) && !FtPuntos(b, &p) && p.n == 1, "aviso de palma en la mitad alta del conteo");
  f_bit = 1; VE(!FtLee(1, b, 62) && !memcmp(b, C.tq, 62), "bit cambiado en el cable: el CRC lo ve y relee");
  memset(C.tq, 0xEF, 62); VE(!FtLee(1, b, 62) && FtPuntos(b, &p) == -2 && p.n == 0, "chip que perdio el firmware: sin toques fantasma");
  for (i = 0; i < 200000; i++) { for (int k = 0; k < 62; k++) b[k] = rand(); FtPuntos(b, &p); if (p.n < 0 || p.n > 10) break; for (int k = 0; k < p.n; k++) if (p.x[k] > 1199 || p.y[k] > 1919 || p.id[k] > 9) i = 1 << 30; } VE(i == 200000, "200000 lecturas de basura: nada fuera de rango");
  VE(FtVivo() == 1, "el firmware sigue vivo");
#ifdef SAMSUNG
  { u8 *a; size_t an; limpia(); FtSpiInit(); graba = 1; regn = 0; i = FtLoadFirmware(fw, n); a = reg; an = regn; reg = 0; regn = 0;
    limpia(); FtSpiInit(); int j = samsung_carga(fw, n); FtVivo(); graba = 0;
    size_t q = 0; while (q < an && q < regn && a[q] == reg[q]) q++;
    /* lo nuestro repite la pregunta "sigues vivo?" mientras arranca: solo ahi puede sobrar */
    printf("      nuestro %zu bytes, Samsung %zu, iguales hasta %zu\n", an, regn, q);
    VE(!i && !j && q == regn, "mismos bytes que el driver de Samsung en toda la carga"); }
#endif
  printf("\n%d de %d pruebas bien\n", hechas - malas, hechas); return malas != 0;
}
