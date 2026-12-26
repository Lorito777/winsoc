/* Prueba de FtTurno (lectura por avisos). gcc -I. prueba_turnos.c && ./a.out */
#include <stdio.h>
#include <string.h>
typedef unsigned char u8;
static u8 dato[62]; static int falla, lect;
#define TC_FN static __attribute__((unused))
#define TC_RD32(a) 0u
#define TC_WR32(a,v) ((void)0)
#define TC_RD8(a) 0
#define TC_WR8(a,v) ((void)0)
#define TC_UDELAY(u) ((void)0)
#define TC_SPI 0ul
#define TC_APB_EB_SET 0ul
#define TC_AP_CLK 0ul
#define TC_GPIO 0ul
#include "WinsocTouchCore.h"
static int lee(u8 *d) { lect++; if (falla) return -1; memcpy(d, dato, 62); return 0; }
#define FT_EVENTOS(b) lee(b)
#include "WinsocTouchFts.h"
static int bien, mal; static HX_POINTS p;
#define VE(x,t) do { if (x) { bien++; printf("bien  %s\n", t); } else { mal++; printf("MAL   %s\n", t); } } while (0)
static void dedo(int si) { static u8 k; memset(dato, 0xFF, 62); dato[1] = si; if (si) { dato[2] = 0x80 | 2; dato[3] = ++k; dato[4] = 1; dato[5] = 9; dato[6] = 0x30; dato[7] = 0x90; } }
int main(void) { int i;
  dedo(0); for (i = 0; i < 700; i++) FtTurno(0, &p); VE(lect == 100 && !p.n && !mFt.siempre, "quieta: una lectura cada 7 turnos, no 700");
  dedo(1); FtTurno(1, &p); VE(p.n == 1 && mFt.toques == 1, "aviso con dedo: lo ve en el mismo turno");
  lect = 0; for (i = 0; i < 5; i++) FtTurno(0, &p); VE(p.n == 1 && !lect, "sin avisos nuevos el dedo sigue apoyado");
  dedo(0); FtTurno(1, &p); VE(!p.n, "aviso sin dedo: lo suelta");
  dedo(1); FtTurno(1, &p); dedo(0); for (i = 0; i < 7; i++) FtTurno(0, &p); VE(!p.n, "se perdio el aviso de soltar: lo suelta solo");
  for (i = 0; i < 50; i++) { dedo(1); FtTurno(1, &p); dedo(0); FtTurno(1, &p); } VE(mFt.toques == 52 && !mFt.siempre, "50 toques rapidos: cuenta los 50");
  for (i = 0; i < 3; i++) { int j; dedo(1); for (j = 0; j < 7; j++) FtTurno(0, &p); dedo(0); for (j = 0; j < 7; j++) FtTurno(0, &p); } VE(mFt.siempre, "si la linea INT no sirve, vuelve a preguntar siempre");
  lect = 0; for (i = 0; i < 20; i++) FtTurno(0, &p); VE(lect == 20, "y entonces lee en todos los turnos");
  dedo(1); FtTurno(0, &p); falla = 1; for (i = 0; i < 9; i++) FtTurno(0, &p); VE(p.n == 1, "9 lecturas malas: aguanta"); FtTurno(0, &p); VE(!p.n, "10 malas: suelta el dedo"); falla = 0;
  dedo(1); for (i = 0; i < 320; i++) FtTurno(0, &p); VE(!p.n, "300 lecturas identicas: no es un dedo");
  printf("\n%d bien, %d mal\n", bien, mal); return mal; }
