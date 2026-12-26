/** @file
  WINSOC - tactil Focaltech FT8201AB (panel BOE), "Handsum fix".
  Algunas SM-X200 traen este tactil en vez del Himax. Va por el mismo SPI2 y el mismo pin de reset (GPIO 145),
  pero con otro protocolo y en modo SPI 0. Se incluye despues de WinsocTouchCore.h.
  Con FT_CARGA definido (UEFI) trae ademas la carga del firmware, que este chip tampoco guarda.

  Fuente de referencia: kernel de Samsung, drivers/input/touchscreen/Tab_A8/focaltech_touch.
  Sin probar en una tablet: comprobado solo con un chip simulado (prueba_fts.c).

  SPDX-License-Identifier: GPL-2.0-only
**/
#ifndef WINSOC_TOUCH_FTS_H_
#define WINSOC_TOUCH_FTS_H_

#define FT_ESPERA_CS   150            // us con el CS suelto entre transferencias
#define FT_REINTENTOS  3
#define FT_LEE         0xA0           // leer (0x80) con CRC al final (0x20)
#ifdef FT_CARGA
#define FT_PAQUETE     (32 * 1024 - 16)
#else
#define FT_PAQUETE     128
#endif
#define FT_BUF         (FT_PAQUETE + 16)
static unsigned char mFtTx[FT_BUF], mFtRx[FT_BUF];

// El bootloader dice que panel es: "lcd_ft8201ab_boe_boe_mipi_hdp"
TC_FN int FtEsPanel (const volatile char *s)
{
  static const char k[] = "ft8201";
  unsigned i, j;
  for (i = 0; i < 200 && s[i]; i++) {
    for (j = 0; j < 6 && s[i + j] == k[j]; j++) { }
    if (j == 6) return 1;
  }
  return 0;
}

// Igual que TcSpiInit, pero en modo 0 (CPOL = 0, CPHA = 0)
TC_FN void FtSpiInit (void)
{
  unsigned v;
  TcSpiInit ();
  v = TC_RD32 (TC_SPI + SPI_CTL0);
  v &= ~(SPI_SCK_REV | SPI_NG_RX);
  v |= SPI_NG_TX;
  TC_WR32 (TC_SPI + SPI_CTL0, v);
}

TC_FN int FtEscribe (const unsigned char *d, unsigned len)     // d[0] = comando
{
  unsigned i, n = 4, r;
  if (len < 1 || len - 1 > FT_PAQUETE) return -1;
  mFtTx[0] = d[0]; mFtTx[1] = 0x00;
  mFtTx[2] = (unsigned char)((len - 1) >> 8); mFtTx[3] = (unsigned char)(len - 1);
  if (len > 1) {
    mFtTx[4] = mFtTx[5] = mFtTx[6] = 0;                        // 3 bytes de relleno
    for (i = 1; i < len; i++) mFtTx[6 + i] = d[i];
    n = 6 + len;
  }
  for (r = 0; r < FT_REINTENTOS; r++) {
    int e = TcSpiXfer (mFtTx, mFtRx, n);
    TC_UDELAY (FT_ESPERA_CS);
    if (e == 0 && (mFtRx[3] & 0xA0) == 0) return 0;
  }
  return -1;
}

TC_FN unsigned FtCrc (const unsigned char *d, unsigned len)
{
  unsigned c = 0xFFFF, i, j;
  for (i = 0; i < len; i++) {
    c ^= d[i];
    for (j = 0; j < 8; j++) c = (c & 1) ? ((c >> 1) ^ 0x8408) : (c >> 1);
  }
  return c;
}

TC_FN int FtLee (unsigned char cmd, unsigned char *d, unsigned len)
{
  unsigned i, r;
  if (len < 1 || len + 9 > FT_BUF) return -1;
  for (r = 0; r < FT_REINTENTOS; r++) {
    int e;
    for (i = 0; i < len + 9; i++) mFtTx[i] = 0;
    mFtTx[0] = cmd; mFtTx[1] = FT_LEE; mFtTx[2] = (unsigned char)(len >> 8); mFtTx[3] = (unsigned char)len;
    e = TcSpiXfer (mFtTx, mFtRx, len + 9);                     // 4 + 3 de relleno + datos + CRC
    TC_UDELAY (FT_ESPERA_CS);
    if (e == 0 && (mFtRx[3] & 0xA0) == 0 &&
        FtCrc (mFtRx + 7, len) == (mFtRx[7 + len] | ((unsigned)mFtRx[8 + len] << 8))) {
      for (i = 0; i < len; i++) d[i] = mFtRx[7 + i];
      return 0;
    }
  }
  return -1;
}

// El firmware esta corriendo? (registro 0xA3 = 0x82)
TC_FN int FtVivo (void)
{
  unsigned char v = 0;
  return FtLee (0xA3, &v, 1) == 0 && v == 0x82;
}

// Lectura de toques: 2 bytes de cabecera + 10 puntos x 6 bytes desde el registro 0x01.
// 0 = bien, -1 = no contesto, -2 = el chip perdio el firmware
#define FT_EVENT_SZ  62
TC_FN int FtPuntos (const unsigned char *b, HX_POINTS *p)       // b[0] = registro 0x01
{
  unsigned i, x, y, id, cuantos = b[1] & 0x0F;
  const unsigned char *e;
  p->n = 0;
  if (b[1] == 0xEF && b[2] == 0xEF && b[3] == 0xEF) return -2;
  if (cuantos == 0 || cuantos > HX_MAX_PT) return 0;
  for (i = 0; i < HX_MAX_PT; i++) {
    e = b + 2 + i * 6;
    id = e[2] >> 4;
    if (id >= HX_MAX_PT) break;
    if ((e[0] >> 6) & 1) continue;                              // 1 = dedo levantado
    x = ((unsigned)(e[0] & 0x0F) << 8) | e[1];
    y = ((unsigned)(e[2] & 0x0F) << 8) | e[3];
    if (x >= 1200 || y >= 1920) continue;
    p->x[p->n] = (unsigned short)x; p->y[p->n] = (unsigned short)y; p->id[p->n] = (unsigned char)id;
    p->n++;
  }
  return 0;
}

#ifdef FT_CARGA
// ------------------------------------------------- carga del firmware -----
static unsigned char mFtCmd[1 + FT_PAQUETE];

TC_FN void FtReset (void) { TcRst (0); TC_UDELAY (1000); TcRst (1); }

TC_FN int FtEntraBoot (void)                                    // el chip queda esperando firmware (ID 0x8201)
{
  unsigned i, j;
  unsigned char c = 0x55, id[2];
  for (i = 0; i < 10; i++) {
    FtReset ();
    TC_UDELAY (8000);
    for (j = 0; j < 3; j++) {
      if (FtEscribe (&c, 1)) continue;
      TC_UDELAY (8000);
      if (FtLee (0x90, id, 2) == 0 && id[0] == 0x82 && id[1] == 0x01) return 0;
    }
  }
  return -1;
}

TC_FN unsigned FtEcc (const unsigned char *d, unsigned len)
{
  unsigned e = 0, i, j;
  for (i = 0; i < len; i += 2) {
    e ^= ((unsigned)d[i] << 8) | d[i + 1];
    for (j = 0; j < 16; j++) e = (e & 1) ? ((e >> 1) ^ 0x8408) : (e >> 1);
  }
  return e & 0xFFFF;
}

// Devuelve 0 si todo bien; <0 en el paso que fallo.
TC_FN int FtUnaCarga (const unsigned char *fw, unsigned n)
{
  unsigned a, k, i;
  unsigned char c[7], v[2] = { 0, 0 };

  if (FtEntraBoot ()) return -3;
  for (a = 0; a < n; a += k) {
    k = n - a > FT_PAQUETE ? FT_PAQUETE : n - a;
    c[0] = 0xAD; c[1] = (unsigned char)(a >> 16); c[2] = (unsigned char)(a >> 8); c[3] = (unsigned char)a;
    if (FtEscribe (c, 4)) return -4;
    mFtCmd[0] = 0xAE;
    for (i = 0; i < k; i++) mFtCmd[1 + i] = fw[a + i];
    if (FtEscribe (mFtCmd, 1 + k)) return -5;
  }

  c[0] = 0xCC; c[1] = c[2] = c[3] = 0;                          // que el chip sume lo que recibio
  c[4] = (unsigned char)(n >> 16); c[5] = (unsigned char)(n >> 8); c[6] = (unsigned char)n;
  if (FtEscribe (c, 7)) return -6;
  TC_UDELAY (2000);
  for (i = 0; i < 100; i++) {
    if (FtLee (0xCE, v, 1)) return -6;
    if (v[0] == 0xA5) break;
    TC_UDELAY (1000);
  }
  if (i == 100 || FtLee (0xCD, v, 2)) return -6;
  if ((((unsigned)v[0] << 8) | v[1]) != FtEcc (fw, n)) return -7;

  c[0] = 0x08;                                                  // arrancar el firmware
  if (FtEscribe (c, 1)) return -8;
  TC_UDELAY (10000);
  for (i = 0; i < 50; i++) {
    if (FtVivo ()) return 0;
    TC_UDELAY (20000);
  }
  return -9;
}

TC_FN int FtLoadFirmware (const unsigned char *fw, unsigned size)
{
  unsigned l, m, i;
  int r = -1;
  if (size < 0x120) return -1;
  l = ((unsigned)fw[0x100] << 8) | fw[0x101];
  m = ((unsigned)fw[0x102] << 8) | fw[0x103];
  if (l + m != 0xFFFF || l * 2 < 0x120 || l * 2 > size || l * 2 > 96 * 1024) return -2;
  for (i = 0; i < 3 && r != 0; i++) r = FtUnaCarga (fw, l * 2);
  return r;
}
#endif

#endif
