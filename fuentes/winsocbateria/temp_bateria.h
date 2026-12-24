// temp_bateria.h - temperatura de la bateria: cuentas puras (sin hardware). Se prueban en el PC con prueba_temp.c.
// Numeros del arbol de dispositivo de la SM-X200 y formulas de sc27xx_adc.c / sc27xx_fuel_gauge.c / charger-manager.c (GPL).
#define TB_FRIA      0      // <= 0 C: no se carga (vuelve por encima de 3 C)
#define TB_FRESCA    1      // 0..5 C: 540 mA y 4.208 V (vuelve a normal en 8 C)
#define TB_NORMAL    2      // 5..45 C: carga normal
#define TB_TIBIA     3      // 45..50 C: 4.208 V (vuelve a normal en 42 C)
#define TB_CALIENTE  4      // >= 50 C: no se carga (vuelve por debajo de 47 C)
#define TB_SINSENSOR 5      // no se pudo leer: 480 mA y 4.208 V

static const int g_TbUv[] = { 1092000, 984000, 878000, 776000, 679000, 591000, 511000, 441000, 379000, 325000, 278000, 238000,
    204000, 175000, 150000, 129000, 112000, 97000, 84000, 73000, 63000, 55000 };      // -20, -15, ... 85 C

// calibracion del eFuse (bloque 19): lecturas del ADC a 1000 mV y a 100 mV
static void TbCalibra(int Ok, unsigned Efuse, int *A1000, int *A100)
{
    int a = (int)((Efuse & 0xFF) + 833 - 128) * 4, b = (int)(((Efuse >> 8) & 0xFF) + 80 - 128) * 4;
    if (!Ok || a < 3132 || a > 3532 || b < 220 || b > 420) { a = 833 * 4; b = 80 * 4; }   // sin calibrar: valores tipicos
    *A1000 = a; *A100 = b;
}
// lectura del ADC + corriente (mA, positiva = cargando) -> decimas de grado. Masa = mOhm de la masa segun la bateria.
static int TbMv(int Raw, int A1000, int A100) { int v = (900 * (Raw - A100)) / (A1000 - A100) + 100; return v < 0 ? 0 : v; }
static int TbTempX10(int Raw, int A1000, int A100, int Ma, int Masa)
{
    int v = TbMv(Raw, A1000, A100), r, i, n = sizeof(g_TbUv) / sizeof(g_TbUv[0]);
    r = Ma * Masa / 1000;
    v = v - r + (r * (v - r)) / (1850 - r);
    if (v < 0) v = 0;
    v *= 1000;
    for (i = 0; i < n; i++) if (v > g_TbUv[i]) break;
    if (i == 0) return -200;
    if (i == n) return 850;
    return -200 + i * 50 - ((v - g_TbUv[i]) * 50) / (g_TbUv[i - 1] - g_TbUv[i]);
}
static int TbZona(int Antes, int T)
{
    if (T >= 500) return TB_CALIENTE;
    if (T <= 0) return TB_FRIA;
    if (Antes == TB_CALIENTE && T > 470) return TB_CALIENTE;
    if (T >= 450 || ((Antes == TB_CALIENTE || Antes == TB_TIBIA) && T > 420)) return TB_TIBIA;
    if (Antes == TB_FRIA && T < 30) return TB_FRIA;
    if (T < 50 || ((Antes == TB_FRIA || Antes == TB_FRESCA) && T < 80)) return TB_FRESCA;
    return TB_NORMAL;
}
