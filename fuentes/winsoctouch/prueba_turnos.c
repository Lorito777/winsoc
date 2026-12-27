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
static unsigned reloj;
#define FT_AHORA() reloj
#include "WinsocTouchFts.h"
static int bien, mal; static HX_POINTS p;
#define VE(x,t) do { if (x) { bien++; printf("bien  %s\n", t); } else { mal++; printf("MAL   %s\n", t); } } while (0)
static void dedo(int si) { static u8 k; memset(dato, 0xFF, 62); dato[1] = si; if (si) { dato[2] = 0x80 | 2; dato[3] = ++k; dato[4] = 1; dato[5] = 9; dato[6] = 0x30; dato[7] = 0x90; } }
static void turno(int a) { reloj += 15; FtTurno(a, &p); }
static void cero(void) { memset(&mFt, 0, sizeof mFt); falla = lect = 0; dedo(0); }
int main(void) { int i, j, n;
  cero(); for (i = 0; i < 700; i++) turno(0); VE(lect == 100 && !p.n, "quieta: una lectura cada 7 turnos, solo para contar");
  dedo(1); turno(1); VE(p.n == 1 && mFt.toques == 1, "aviso con dedo: lo ve en el mismo turno");
  dedo(0); turno(1); VE(!p.n && mFt.tz[0].fin == 1, "aviso sin dedo: lo suelta al instante");
  /* lo de Handsum: el chip se calla y deja el ultimo dedo escrito */
  cero(); dedo(1); for (i = 0; i < 6; i++) turno(1); for (i = 0; i < 6; i++) turno(0);
  VE(!p.n && mFt.tz[0].fin == 2, "dedo pegado en el registro: lo suelta en 6 turnos (~90 ms)");
  for (i = n = 0; i < 1000; i++) { turno(0); n += p.n; } VE(!n && mFt.toques == 1 && mFt.pegados > 100, "y no vuelve a aparecer solo: antes esto era el clic sostenido");
  cero(); for (i = 0; i < 50; i++) { for (j = 0; j < 5; j++) { dedo(1); turno(1); } for (j = 0; j < 12; j++) turno(0); }
  VE(mFt.toques == 50 && !mFt.siempre, "50 toques con dedo pegado: cuenta 50"); for (i = n = 0; i < 16; i++) if (mFt.tz[i].dura > 200) n++; VE(!n, "ninguno dura mas de 200 ms");
  cero(); dedo(1); for (i = n = 0; i < 400; i++) { turno(1); n += p.n == 1; } VE(n == 400, "dedo quieto 6 segundos con avisos: sigue apoyado (clic derecho a proposito)");
  cero(); dedo(1); turno(1); for (i = n = 0; i < 60; i++) { turno(i % 5 == 4); n += p.n == 1; } VE(n == 60, "avisos perdidos de a 4: no corta el dedo");
  cero(); dedo(1); turno(1); dato[1] = 0; turno(1); VE(p.n == 1 && mFt.raras == 1, "cuadro raro (apoyado con cero dedos): lo ignora, como Samsung"); for (i = 0; i < 6; i++) turno(0); VE(!p.n, "pero si despues se calla, lo suelta");
  cero(); for (i = 0; i < 40 && !mFt.siempre; i++) { dedo(1); for (j = 0; j < 7; j++) turno(0); } VE(mFt.siempre, "la linea no avisa nunca: vuelve a preguntar siempre");
  dedo(1); turno(0); VE(p.n == 1, "y asi tambien ve el dedo"); for (i = 0; i < 320; i++) turno(0); VE(!p.n, "preguntando siempre, 300 identicas: lo suelta");
  /* reporte de Handsum del 26-dic 19:20: se toco la pantalla mientras Windows arrancaba y quedo un dedo viejo antes del primer aviso */
  cero(); dedo(1); for (i = n = 0; i < 1000; i++) { turno(0); n += p.n; } VE(!n && !mFt.siempre && mFt.pegados > 100, "dedo viejo desde el arranque: no lo cree ni se pone a preguntar siempre");
  for (i = 0; i < 40; i++) { for (j = 0; j < 8; j++) { dedo(1); turno(1); } dato[1] = 0; dato[2] |= 0x40; turno(1); dedo(1); for (j = 0; j < 4; j++) turno(0); dedo(1); for (j = 0; j < 12; j++) turno(0); }
  VE(mFt.toques == 40 && mFt.revive == 0, "y despues 40 toques cuentan 40, sin revivir");
  cero(); for (i = 0; i < 40; i++) { dedo(1); for (j = 0; j < 7; j++) turno(0); } n = mFt.siempre; turno(1); VE(n && !mFt.siempre, "si estaba preguntando siempre y llega un aviso: vuelve a los avisos");
  cero(); dedo(1); turno(1); falla = 1; for (i = 0; i < 9; i++) turno(1); VE(p.n == 1, "9 lecturas malas: aguanta"); turno(1); VE(!p.n, "10 malas: suelta el dedo");
  printf("\n%d bien, %d mal\n", bien, mal); return mal; }
