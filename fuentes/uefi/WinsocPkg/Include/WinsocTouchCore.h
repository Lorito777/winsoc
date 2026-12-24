/** @file
  WINSOC - nucleo del tactil (Himax HX83102E por SPI2 del Unisoc T618).
  Codigo C puro: lo usan el UEFI (diagnostico) y, mas adelante, el driver
  de Windows. Antes de incluirlo hay que definir:
    TC_RD32(addr) / TC_WR32(addr, val)   acceso MMIO de 32 bits
    TC_RD8(addr)  / TC_WR8(addr, val)    acceso MMIO de 8 bits (FIFO del SPI)
    TC_UDELAY(us)                        espera en microsegundos
  y las direcciones base ya mapeadas: TC_SPI, TC_APB_EB_SET, TC_AP_CLK.

  Fuente de referencia: kernel de Samsung (drivers/spi/spi-sprd.c y
  drivers/input/touchscreen/Tab_A8/hxchipset). Solo transferencias por
  FIFO (sin DMA ni interrupciones).

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef WINSOC_TOUCH_CORE_H_
#define WINSOC_TOUCH_CORE_H_

#ifndef TC_FN
#define TC_FN static
#endif

// ---------------------------------------------------------------- SPI2 ------
#define TC_SPI2_PHYS        0x70A00000UL
#define TC_APB_EB_SET_PHYS  0x71001000UL    // AP APB "enable" (registro set)
#define TC_AP_CLK_PHYS      0x20200000UL    // ap_clk: ap-spi2-clk en +0x50
#define TC_SPI2_EB          (1u << 7)

#define SPI_TXD             0x00
#define SPI_CLKD            0x04
#define SPI_CTL0            0x08
#define SPI_CTL1            0x0C
#define SPI_CTL2            0x10
#define SPI_CTL3            0x14
#define SPI_CTL4            0x18
#define SPI_CTL5            0x1C
#define SPI_INT_EN          0x20
#define SPI_INT_CLR         0x24
#define SPI_INT_RAW         0x28
#define SPI_STS2            0x34
#define SPI_CTL6            0x40
#define SPI_FIFO_RST        0x48
#define SPI_CTL7            0x4C
#define SPI_CTL8            0x54
#define SPI_CTL9            0x58
#define SPI_CTL10           0x5C
#define SPI_CTL11           0x60

#define SPI_SCK_REV         (1u << 13)
#define SPI_NG_TX           (1u << 1)
#define SPI_NG_RX           (1u << 0)
#define SPI_CSN_MASK        (0xFu << 8)
#define SPI_CS0_VALID       (1u << 8)
#define SPI_RX_MODE         (1u << 12)
#define SPI_TX_MODE         (1u << 13)
#define SPI_RTX_MASK        (3u << 12)
#define SPI_DO_STAY_MASK    (3u << 14)
#define SPI_TX_END          (1u << 8)
#define SPI_RX_END          (1u << 9)
#define SPI_TX_BUSY         (1u << 8)
#define SPI_FIFO            32
#define SPI_SRC_HZ          26000000u       // fuente: 26 MHz (ext-26m)

TC_FN int TcSpiWaitRaw (unsigned bit)
{
  unsigned t;
  for (t = 0; t < 20000; t++) {
    if (TC_RD32 (TC_SPI + SPI_INT_RAW) & bit) {
      TC_WR32 (TC_SPI + SPI_INT_CLR, SPI_TX_END | SPI_RX_END);
      return 0;
    }
    TC_UDELAY (1);
  }
  return -1;
}

// Enciende el reloj del SPI2 y lo configura: modo 3, 8 bits, ~4,3 MHz.
TC_FN void TcSpiInit (void)
{
  unsigned v;

  TC_WR32 (TC_APB_EB_SET, TC_SPI2_EB);            // habilitar SPI2
  v = TC_RD32 (TC_AP_CLK + 0x50);                 // fuente 26 MHz, divisor 1
  v &= ~0x703u;
  TC_WR32 (TC_AP_CLK + 0x50, v);
  TC_UDELAY (10);

  v = TC_RD32 (TC_SPI + SPI_CTL0);
  v &= ~(SPI_SCK_REV | SPI_NG_TX | SPI_NG_RX | (0x1Fu << 2));
  v |= SPI_SCK_REV | SPI_NG_RX;                   // CPOL=1, CPHA=1 (SPI_MODE_3)
  v |= (8u << 2);                                 // 8 bits por palabra
  v |= SPI_CSN_MASK;                              // CS sin activar
  TC_WR32 (TC_SPI + SPI_CTL0, v);
  TC_WR32 (TC_SPI + SPI_CTL5, 9);                 // pausa entre palabras
  TC_WR32 (TC_SPI + SPI_FIFO_RST, 1);
  TC_WR32 (TC_SPI + SPI_FIFO_RST, 0);
  v = TC_RD32 (TC_SPI + SPI_CTL7);
  v &= ~((7u << 3) | (1u << 15));                 // 4 hilos, una linea
  TC_WR32 (TC_SPI + SPI_CTL7, v);
  TC_WR32 (TC_SPI + SPI_INT_EN, 0);
  TC_WR32 (TC_SPI + SPI_INT_CLR, 0x33F);
  TC_WR32 (TC_SPI + SPI_CTL6, (2u << 8) | 8u);
  TC_WR32 (TC_SPI + SPI_CTL3, (2u << 8) | 8u);
  TC_WR32 (TC_SPI + SPI_CLKD, (SPI_SRC_HZ + 2 * 4800000u - 1) / (2 * 4800000u) - 1);
}

TC_FN void TcSpiCs (int on)
{
  unsigned v = TC_RD32 (TC_SPI + SPI_CTL0);
  if (on) v &= ~SPI_CS0_VALID; else v |= SPI_CSN_MASK;
  TC_WR32 (TC_SPI + SPI_CTL0, v);
}

// Transferencia full-duplex (tx y/o rx pueden ser NULL). CS activo todo el rato.
TC_FN int TcSpiXfer (const unsigned char *tx, unsigned char *rx, unsigned len)
{
  unsigned v, i, n, mode = 0;
  int ret = 0;

  if (tx) mode |= SPI_TX_MODE;
  if (rx) mode |= SPI_RX_MODE;
  if (!tx) mode |= SPI_TX_MODE;      // sin datos: mandamos ceros para generar reloj
  v = TC_RD32 (TC_SPI + SPI_CTL1);
  v &= ~(SPI_RTX_MASK | SPI_DO_STAY_MASK);
  TC_WR32 (TC_SPI + SPI_CTL1, v | mode | SPI_DO_STAY_MASK);

  TcSpiCs (1);
  while (len) {
    n = len > SPI_FIFO ? SPI_FIFO : len;
    TC_WR32 (TC_SPI + SPI_CTL8, (TC_RD32 (TC_SPI + SPI_CTL8) & ~0xFu) | (n >> 16));
    TC_WR32 (TC_SPI + SPI_CTL9, n & 0xFFFF);
    if (rx) {
      TC_WR32 (TC_SPI + SPI_CTL10, (TC_RD32 (TC_SPI + SPI_CTL10) & ~0xFu) | (n >> 16));
      TC_WR32 (TC_SPI + SPI_CTL11, n & 0xFFFF);
    }
    for (i = 0; i < n; i++) TC_WR8 (TC_SPI + SPI_TXD, tx ? tx[i] : 0);
    if (rx) {
      if (TcSpiWaitRaw (SPI_RX_END)) { ret = -1; break; }
      for (i = 0; i < n; i++) rx[i] = TC_RD8 (TC_SPI + SPI_TXD);
    } else {
      if (TcSpiWaitRaw (SPI_TX_END)) { ret = -1; break; }
      for (i = 0; i < 20000 && (TC_RD32 (TC_SPI + SPI_STS2) & SPI_TX_BUSY); i++) TC_UDELAY (1);
    }
    if (tx) tx += n;
    if (rx) rx += n;
    len -= n;
  }
  TcSpiCs (0);
  v = TC_RD32 (TC_SPI + SPI_CTL1);
  TC_WR32 (TC_SPI + SPI_CTL1, v & ~SPI_RTX_MASK);
  return ret;
}

// ------------------------------------------------------- Himax por SPI ------
// Escritura: F2 cmd datos... | Lectura: F3 cmd 00 + datos
#define HX_BUF_MAX  (4 + 4096)
static unsigned char mHxTx[HX_BUF_MAX + 3], mHxRx[HX_BUF_MAX + 3];

TC_FN int HxBusWrite (unsigned char cmd, const unsigned char *d, unsigned len)
{
  unsigned i;
  if (len > HX_BUF_MAX) return -1;
  mHxTx[0] = 0xF2;
  mHxTx[1] = cmd;
  for (i = 0; i < len; i++) mHxTx[2 + i] = d[i];
  return TcSpiXfer (mHxTx, 0, len + 2);
}

TC_FN int HxBusRead (unsigned char cmd, unsigned char *d, unsigned len)
{
  unsigned i;
  if (len > HX_BUF_MAX) return -1;
  for (i = 0; i < len + 3; i++) mHxTx[i] = 0;
  mHxTx[0] = 0xF3;
  mHxTx[1] = cmd;
  if (TcSpiXfer (mHxTx, mHxRx, len + 3)) return -1;
  for (i = 0; i < len; i++) d[i] = mHxRx[3 + i];
  return 0;
}

TC_FN void HxBurst (int incr4)
{
  unsigned char b = 0x31;
  HxBusWrite (0x13, &b, 1);
  b = (unsigned char)(0x10 | (incr4 ? 1 : 0));
  HxBusWrite (0x0D, &b, 1);
}

// Lee 'len' bytes de un registro AHB de 32 bits del chip
TC_FN int HxRegRead (unsigned addr, unsigned char *buf, unsigned len)
{
  unsigned char a[4] = { (unsigned char)addr, (unsigned char)(addr >> 8),
                         (unsigned char)(addr >> 16), (unsigned char)(addr >> 24) };
  unsigned char dir = 0x00;
  HxBurst (len > 4);
  if (HxBusWrite (0x00, a, 4)) return -1;
  if (HxBusWrite (0x0C, &dir, 1)) return -1;
  if (HxBusRead (0x08, buf, len)) return -1;
  if (len > 4) HxBurst (0);
  return 0;
}

// Escribe un registro AHB (addr + datos en una sola rafaga)
TC_FN int HxRegWrite (unsigned addr, const unsigned char *val, unsigned len)
{
  unsigned char b[4 + 256];
  unsigned i;
  if (len > 256) return -1;
  b[0] = (unsigned char)addr; b[1] = (unsigned char)(addr >> 8);
  b[2] = (unsigned char)(addr >> 16); b[3] = (unsigned char)(addr >> 24);
  for (i = 0; i < len; i++) b[4 + i] = val[i];
  HxBurst (len > 4);
  return HxBusWrite (0x00, b, len + 4);
}

// Identificacion: 0x900000D0 -> [3]=0x83 [2]=0x10 [1]=0x2E (HX83102E)
TC_FN unsigned HxReadId (void)
{
  unsigned char d[4] = { 0, 0, 0, 0 };
  if (HxRegRead (0x900000D0, d, 4)) return 0;
  return ((unsigned)d[3] << 16) | ((unsigned)d[2] << 8) | d[1];
}

// ------------------------------------------- reset del tactil (GPIO 145) ---
// Hace falta definir TC_GPIO (base 0x32070000 mapeada).
#define TC_GPIO_PHYS     0x32070000UL
#define TC_RST_BANK      ((145 / 16) * 0x80)
#define TC_RST_BIT       (1u << (145 % 16))

TC_FN void TcRst (int high)
{
  TC_WR32 (TC_GPIO + TC_RST_BANK + 0x04, TC_RD32 (TC_GPIO + TC_RST_BANK + 0x04) | TC_RST_BIT);  // DMSK
  TC_WR32 (TC_GPIO + TC_RST_BANK + 0x08, TC_RD32 (TC_GPIO + TC_RST_BANK + 0x08) | TC_RST_BIT);  // salida
  if (high) TC_WR32 (TC_GPIO + TC_RST_BANK, TC_RD32 (TC_GPIO + TC_RST_BANK) | TC_RST_BIT);
  else      TC_WR32 (TC_GPIO + TC_RST_BANK, TC_RD32 (TC_GPIO + TC_RST_BANK) & ~TC_RST_BIT);
}

TC_FN void HxPinReset (void)
{
  TcRst (0);
  TC_UDELAY (10000);
  TcRst (1);
  TC_UDELAY (50000);
}

// ------------------------------------------------ registros (4 bytes) ------
TC_FN unsigned HxRd (unsigned addr)
{
  unsigned char d[4] = { 0, 0, 0, 0 };
  HxRegRead (addr, d, 4);
  return d[0] | ((unsigned)d[1] << 8) | ((unsigned)d[2] << 16) | ((unsigned)d[3] << 24);
}

TC_FN void HxWr (unsigned addr, unsigned val)
{
  unsigned char d[4] = { (unsigned char)val, (unsigned char)(val >> 8),
                         (unsigned char)(val >> 16), (unsigned char)(val >> 24) };
  HxRegWrite (addr, d, 4);
}

// Escribe un bloque largo a SRAM del chip (rafagas de 256 bytes)
TC_FN void HxWriteSram (unsigned addr, const unsigned char *data, unsigned len)
{
  unsigned n;
  while (len) {
    n = len > 256 ? 256 : len;
    HxRegWrite (addr, data, n);
    addr += n; data += n; len -= n;
  }
}

TC_FN void HxInterfaceOn (void)
{
  unsigned char d[4], a, b;
  int i;
  HxBusRead (0x08, d, 4);                 // despertar el bus
  for (i = 0; i < 10; i++) {
    a = 0x31; HxBusWrite (0x13, &a, 1);
    a = 0x10; HxBusWrite (0x0D, &a, 1);
    HxBusRead (0x13, &a, 1);
    HxBusRead (0x0D, &b, 1);
    if (a == 0x31 && b == 0x10) break;
    TC_UDELAY (1000);
  }
}

// Detiene el firmware del chip y entra en "modo seguro" (para cargar SRAM)
TC_FN int HxSenseOff (void)
{
  unsigned char b;
  int i;
  HxWr (0x9000005C, 0xA5);                // pedir al FW que pare
  TC_UDELAY (100);
  for (i = 0; i < 6; i++) {
    b = 0x27; HxBusWrite (0x31, &b, 1);
    b = 0x95; HxBusWrite (0x32, &b, 1);
    if ((HxRd (0x900000A8) & 0xFF) == 0x0C) {
      HxWr (0x80020020, 0);                // reset TCON
      return 0;
    }
    TC_UDELAY (5000);
    HxPinReset ();
  }
  return -1;
}

// CRC por hardware del chip sobre 'len' bytes de su memoria
TC_FN unsigned HxHwCrc (unsigned addr, unsigned len)
{
  unsigned n = len / 4, st, i;
  HxWr (0x80050020, addr);
  HxWr (0x80050028, 0x00990000u | (n & 0xFFFF));
  for (i = 0; i < 100; i++) {
    st = HxRd (0x80050000);
    if (!(st & 1)) return HxRd (0x80050018);
    TC_UDELAY (1000);
  }
  return 0xFFFFFFFFu;
}

// El mismo CRC calculado aqui (Castagnoli reflejado, palabras de 32 bits)
TC_FN unsigned HxSwCrc (const unsigned char *p, unsigned len)
{
  unsigned crc = 0xFFFFFFFFu, w, i, j;
  for (i = 0; i < len / 4; i++) {
    w = p[i*4] | ((unsigned)p[i*4+1] << 8) | ((unsigned)p[i*4+2] << 16) | ((unsigned)p[i*4+3] << 24);
    crc ^= w;
    for (j = 0; j < 32; j++) crc = (crc & 1) ? ((crc >> 1) ^ 0x82F63B78u) : (crc >> 1);
  }
  return crc;
}

TC_FN int HxWriteChecked (unsigned addr, const unsigned char *data, unsigned len)
{
  int r;
  for (r = 0; r < 3; r++) {
    HxWriteSram (addr, data, len);
    if (HxHwCrc (addr, len) == 0) return 0;      // el CRC de un bloque con su CRC al final da 0
  }
  return -1;
}

// Carga el firmware "zero-flash" (128 KB, con tabla de particiones en 0x10400)
// Devuelve 0 si todo bien; <0 en el paso que fallo.
#define HX_CFG_TABLE   0x10400
#define HX_CFG_MAX     0x8000
static unsigned char mHxCfg[HX_CFG_MAX];

TC_FN int HxLoadFirmware (const unsigned char *fw, unsigned size)
{
  unsigned pnum, i, sram, wsz, fa, base = 0xFFFFFFFFu, top = 0, cfgsz, sw, r;
  const unsigned char *e;

  if (size < HX_CFG_TABLE + 16) return -1;
  HxPinReset ();
  pnum = fw[HX_CFG_TABLE + 12];
  if (pnum < 2 || pnum > 16) return -2;

  HxWr (0x90000018, 0x55);                       // reset del sistema
  if (HxSenseOff ()) return -3;

  for (i = 1; i < pnum; i++) {                   // rango de la configuracion
    e = fw + HX_CFG_TABLE + i * 16;
    sram = (e[0] | (e[1] << 8) | (e[2] << 16) | ((unsigned)e[3] << 24)) & ~3u;
    wsz  = e[4] | (e[5] << 8) | (e[6] << 16) | ((unsigned)e[7] << 24);
    if (sram < base) base = sram;
    if (sram + wsz > top) top = sram + wsz;
  }
  cfgsz = (top - base + 15) & ~15u;
  if (cfgsz > HX_CFG_MAX) return -4;
  for (i = 0; i < cfgsz; i++) mHxCfg[i] = 0;
  for (i = 1; i < pnum; i++) {
    e = fw + HX_CFG_TABLE + i * 16;
    sram = (e[0] | (e[1] << 8) | (e[2] << 16) | ((unsigned)e[3] << 24)) & ~3u;
    wsz  = e[4] | (e[5] << 8) | (e[6] << 16) | ((unsigned)e[7] << 24);
    fa   = e[8] | (e[9] << 8) | (e[10] << 16) | ((unsigned)e[11] << 24);
    if (fa + wsz > size) return -5;
    for (r = 0; r < wsz; r++) mHxCfg[sram - base + r] = fw[fa + r];
  }

  // 1) codigo del firmware (particion 0)
  e = fw + HX_CFG_TABLE;
  sram = e[0] | (e[1] << 8) | (e[2] << 16) | ((unsigned)e[3] << 24);
  wsz  = e[4] | (e[5] << 8) | (e[6] << 16) | ((unsigned)e[7] << 24);
  fa   = e[8] | (e[9] << 8) | (e[10] << 16) | ((unsigned)e[11] << 24);
  if (fa + wsz > size) return -6;
  if (HxWriteChecked (sram, fw + fa, wsz)) return -7;

  // 2) configuracion
  sw = HxSwCrc (mHxCfg, cfgsz);
  for (r = 0; r < 3; r++) {
    HxWriteSram (base, mHxCfg, cfgsz);
    if (HxHwCrc (base, cfgsz) == sw) break;
  }
  if (r == 3) return -8;

  // 3) arrancar ("power on init" + "sense on" del driver de Linux)
  HxWr (0x10007F00, 0);                          // reload habilitado
  HxWr (0x800204B4, 0);                          // raw out sel
  HxWr (0x10007F04, 0);                          // modo normal
  HxWr (0x10007294, 1);                          // N frame = 1
  HxWr (0x100072C0, 0);                          // "reload done" = 0
  HxInterfaceOn ();
  HxWr (0x9000005C, 0);
  TC_UDELAY (100);
  HxPinReset ();
  for (r = 0; r < 10; r++) {                     // reload_to_active
    HxWr (0x90000048, 0xEC);
    TC_UDELAY (1000);
    if ((HxRd (0x90000048) & 0xFFFF) == 0x01EC) break;
  }
  for (r = 0; r < 30; r++) {
    if (HxRd (0x100072C0) == 0x000072C0) return 0;
    TC_UDELAY (5000);
  }
  return -9;
}

// --------------------------------------------------- lectura de toques -----
// Pila de eventos (comando 0x30): 10 puntos x 4 bytes (x_hi x_lo y_hi y_lo),
// 0xFFFF = sin dedo. Coordenadas del panel: x 0..1199, y 0..1919 (vertical).
#define HX_EVENT_SZ  128
#define HX_MAX_PT    10

typedef struct { int n; unsigned short x[HX_MAX_PT], y[HX_MAX_PT]; unsigned char id[HX_MAX_PT]; } HX_POINTS;

TC_FN int HxReadPoints (HX_POINTS *p)
{
  unsigned char b[HX_EVENT_SZ];
  unsigned i, x, y;
  p->n = 0;
  if (HxBusRead (0x30, b, HX_EVENT_SZ)) return -1;
  for (i = 0; i < HX_MAX_PT; i++) {
    x = ((unsigned)b[i*4] << 8) | b[i*4+1];
    y = ((unsigned)b[i*4+2] << 8) | b[i*4+3];
    if (x < 1200 && y < 1920) {
      p->x[p->n] = (unsigned short)x; p->y[p->n] = (unsigned short)y; p->id[p->n] = (unsigned char)i;
      p->n++;
    }
  }
  return 0;
}


#endif
