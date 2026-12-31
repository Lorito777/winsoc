// medidor.h - medidor de bateria de la SM-X200 como lo hace el kernel GPL de Samsung (sc27xx_fuel_gauge.c + charger-manager.c).
//  1. contador de corriente del PMIC SC2730 (2 muestras por segundo, sigue contando aunque nadie mire)
//  2. "libreta": el ultimo % queda en dos registros del PMIC que sobreviven apagado; la comparten Windows y el UEFI (formato de Samsung)
//  3. el voltaje solo decide la primera vez y corrige cuando esta casi vacia
//  4. filtro de pantalla: maximo 1 % cada 30 s; cargando no baja, gastando no sube
// Quien lo incluye define: MB_RD(ctx, reg, ptr) -> distinto de 0 si leyo; MB_WR(ctx, reg, val); MB_US(us)
#define MB_BASE      0xC00
#define MB_START     (MB_BASE + 0x00)
#define MB_POCV      (MB_BASE + 0x28)
#define MB_SETH      (MB_BASE + 0x50)
#define MB_SETL      (MB_BASE + 0x54)
#define MB_VALH      (MB_BASE + 0x68)
#define MB_VALL      (MB_BASE + 0x6C)
#define MB_QMAXL     (MB_BASE + 0x74)
#define MB_AREA0     (MB_BASE + 0xA0)    // +0 poner, +4 borrar, +8 leer: % en pantalla (y modo de arranque de Android, que no se toca)
#define MB_AREA1     (MB_BASE + 0xC0)    // igual: % real. Los 4 bits altos no los usa Android: ahi va nuestra marca
#define MB_MARCA     0x6000
#define MB_LLENO_MV  4340

typedef struct { int R25, Masa, Mah; short RT[6]; } MB_PILA;          // R a 25 C y de la masa del sensor (mOhm); % de R a 45,25,10,0,-10,-20 C
static const MB_PILA g_MbPila[3] = {
    { 120, 26, 6804, { 88, 100, 156, 541,  683,  756 } },             // ATL/NVT (la de fabrica por defecto)
    { 116, 12, 6785, { 67, 100, 371, 609,  718,  794 } },             // SCUD/BYD
    { 101, 16, 6799, { 87, 100, 249, 857, 1184, 1311 } } };           // SCUD/ATL
static const short g_MbTemp[6] = { 450, 250, 100, 0, -100, -200 };
static const short g_MbCapT[6] = { 990, 1000, 1000, 980, 910, 750 };  // cuanto rinde segun la temperatura (por mil)
static const short g_MbOcv[21] = { 4354,4293,4236,4180,4126,4075,4027,3985,3942,3887,3854,3830,3811,3796,3782,3765,3746,3722,3693,3681,3400 };

typedef struct {
    int Pila, Cur1000, Vol1000;
    int Hay, Fuente;                 // Fuente: 1 libreta, 2 contador del chip, 3 voltaje al prender, 4 voltaje de ahora
    long long Q0, QHw, QSw, QHwV, QSwV;          // mA*s: base, y lo sumado por el chip y por nuestra cuenta (total y ventana de 60 s)
    unsigned Clb, Meta; int Espera, UsaSw, Golpes, VentMs;
    int Uusoc, LentoMs, LlenoMs, Lleno, UvloN;
    int Pant, PantMs, Guardado, LibretaMal;
} MEDIDOR;

static int MbInterp(const short *X, const short *Y, int N, int V)     // X de mayor a menor
{
    int i;
    if (V >= X[0]) return Y[0];
    for (i = 1; i < N; i++) if (V >= X[i]) return Y[i] + (V - X[i]) * (Y[i - 1] - Y[i]) / (X[i - 1] - X[i]);
    return Y[N - 1];
}
static int MbOcvPct(int Mv)                                           // voltaje en reposo -> % * 10
{
    int i;
    if (Mv >= g_MbOcv[0]) return 1000;
    for (i = 1; i < 21; i++) if (Mv >= g_MbOcv[i]) return 1000 - 50 * i + (Mv - g_MbOcv[i]) * 50 / (g_MbOcv[i - 1] - g_MbOcv[i]);
    return 0;
}
static int MbPctOcv(int X10) { int i = 20 - X10 / 50; return i <= 0 ? g_MbOcv[0] : g_MbOcv[i] + (g_MbOcv[i - 1] - g_MbOcv[i]) * (X10 % 50) / 50; }   // al reves
static int MbPilaDe(int IdMv)                                         // resistencia de identificacion (canal 3 del ADC)
{
    if (IdMv >= 1023 && IdMv <= 1182) return 1;
    if (IdMv >= 263 && IdMv <= 435) return 2;
    return 0;
}
static long long MbTotal(MEDIDOR *m) { return (long long)g_MbPila[m->Pila].Mah * 3600; }
static int MbReposo(MEDIDOR *m, int Mv, int Ma, int T10) { return Mv - (int)((long long)Ma * g_MbPila[m->Pila].R25 * MbInterp(g_MbTemp, g_MbPila[m->Pila].RT, 6, T10) / 100000); }

static int MbContador(MB_CTX c, unsigned *V)                          // 32 bits en dos mitades: releer la alta por si cambio en medio
{
    unsigned h, l, h2; int i;
    for (i = 0; i < 4; i++) {
        if (!MB_RD(c, MB_VALH, &h) || !MB_RD(c, MB_VALL, &l) || !MB_RD(c, MB_VALH, &h2)) return 0;
        if (h == h2) { *V = (h << 16) | (l & 0xFFFF); return 1; }
    }
    return 0;
}
static int MbEscribe(MB_CTX c, unsigned Area, unsigned Mask, unsigned Val)       // borrar, poner, soltar; 200 us entre pasos (registros de reloj lento)
{
    unsigned v;
    if (!MB_RD(c, Area + 4, &v)) return 0;
    MB_WR(c, Area + 4, v | Mask); MB_US(200);
    if (!MB_RD(c, Area, &v)) { MB_WR(c, Area + 4, 0); return 0; }
    MB_WR(c, Area, (v & ~Mask) | Val); MB_US(200);
    if (!MB_RD(c, Area + 4, &v)) return 0;
    MB_WR(c, Area + 4, v & ~Mask); MB_US(200);
    return MB_RD(c, Area + 8, &v) && (v & Mask) == Val;
}
static unsigned MbCod(int X10) { return (unsigned)(X10 / 10) | ((unsigned)(X10 % 10) << 8); }
static void MbGuarda(MB_CTX c, MEDIDOR *m, int Real)
{
    int k, ok = 0;
    for (k = 0; k < 4 && !ok; k++) { if (k) MB_US(1000); ok = MbEscribe(c, MB_AREA1, 0xFFFF, MB_MARCA | MbCod(Real)); }          // esos registros a veces no toman al primer intento
    if (ok) for (ok = 0, k = 0; k < 4 && !ok; k++) { if (k) MB_US(1000); ok = MbEscribe(c, MB_AREA0, 0x0FFF, MbCod(m->Pant)); }
    m->LibretaMal = ok ? 0 : m->LibretaMal + 1;                       // seguidas: una que falle y luego entre no es una falla
    m->Guardado = Real;
}
static int MbLibreta(MB_CTX c)                                        // % * 10, o -1 si no hay nada nuestro
{
    unsigned v; int p;
    if (!MB_RD(c, MB_AREA1 + 8, &v) || (v & 0xF000) != MB_MARCA) return -1;
    p = (int)(v & 0xFF) * 10 + (int)((v >> 8) & 0xF);
    return (v & 0xFF) <= 100 && ((v >> 8) & 0xF) <= 9 && p <= 1000 ? p : -1;
}
static void MbBase(MB_CTX c, MEDIDOR *m, long long Q)                 // volver a empezar la cuenta desde Q y dejarlo escrito en el contador del chip
{
    m->Q0 = Q; m->QHw = m->QSw = m->QHwV = m->QSwV = 0; m->VentMs = 0;
    m->Meta = (unsigned)(Q * m->Cur1000 / 500);
    MB_WR(c, MB_SETL, m->Meta & 0xFFFF); MB_WR(c, MB_SETH, m->Meta >> 16);
    { unsigned v; if (MB_RD(c, MB_START, &v)) MB_WR(c, MB_START, v | 1); }
    m->Espera = 12;
}
static int MbAbs(int a) { return a < 0 ? -a : a; }
// 30-dic: recien sacada de la carga rapida el voltaje queda inflado un buen rato (48 por ciento parecia 68). Si la libreta y el contador del chip,
// que se guardan aparte, dicen lo mismo, el PMIC nunca se quedo sin corriente: se les cree mucho mas que al voltaje.
static int MbDeAcuerdo(MB_CTX c, MEDIDOR *m, int Lib)
{
    unsigned v; long long x;
    if (!MbContador(c, &v)) return 0;
    x = (long long)(int)v * 500 / m->Cur1000 * 1000 / MbTotal(m);
    return x >= 10 && x <= 1000 && MbAbs((int)x - Lib) <= 50;
}
static void MbInicio(MB_CTX c, MEDIDOR *m, int Mv, int Ma, int T10)
{
    int vivo = MbOcvPct(MbReposo(m, Mv, Ma, T10)), lib = MbLibreta(c), p = vivo; unsigned v, q;
    m->Fuente = 4;
    // la libreta vale si el voltaje no la contradice por mas de 130 mV (en % no sirve comparar: en la parte plana 15 mV son 5 %)
    if (lib >= 0 && MbAbs(MbReposo(m, Mv, Ma, T10) - MbPctOcv(lib)) <= (MbDeAcuerdo(c, m, lib) ? 300 : 130)) {
        p = lib; m->Fuente = 1;
        if (MbContador(c, &v)) {                                      // el contador incluye lo que se gasto o cargo sin nosotros (taller, Odin)
            long long x = (long long)(int)v * 500 / m->Cur1000 * 1000 / MbTotal(m);
            if (x >= 10 && x <= 1000 && MbAbs((int)x - lib) <= 150) { p = (int)x; m->Fuente = 2; }
        }
    } else if (MB_RD(c, MB_POCV, &v) && MB_RD(c, MB_QMAXL, &q)) {      // lo que midio el chip al prender, antes de que hubiera consumo
        int pv = (int)((long long)v * 1000 / m->Vol1000), pi = (int)((long long)((int)(q << 1) - 8192) * 1000 / m->Cur1000), b;
        if (pv >= 3400 && pv <= 4450 && MbAbs(pi) < 3000 && MbAbs((b = MbOcvPct(MbReposo(m, pv, pi, T10))) - vivo) <= 150) { p = b; m->Fuente = 3; }
    }
    m->Uusoc = m->LentoMs = m->LlenoMs = m->Lleno = m->UvloN = m->PantMs = m->UsaSw = m->Golpes = 0;
    MbBase(c, m, MbTotal(m) * p / 1000);
    m->Pant = p; m->Hay = 1;
    MbGuarda(c, m, p);
}
// Una lectura. Ms desde la anterior; Cable: hay cargador puesto; Fin: el cargador aviso que termino. Devuelve el % * 10 para mostrar.
static int MbPaso(MB_CTX c, MEDIDOR *m, int Mv, int Ma, int T10, int Ms, int Cable, int Fin)
{
    long long q, tot = MbTotal(m), d; unsigned v; int real, ver, ct, ocv = MbReposo(m, Mv, Ma, T10), lim, baja;
    if (!m->Hay) { MbInicio(c, m, Mv, Ma, T10); return m->Pant; }
    if (Ms < 0) Ms = 0;
    d = Ms > 60000 ? 0 : (long long)Ma * Ms / 1000;                   // si estuvo dormida, la cuenta buena es la del chip
    m->QSw += d;
    if (MbContador(c, &v)) {
        if (m->Espera) {                                              // el chip tarda en tomar el valor escrito
            d = (long long)(int)(v - m->Meta) * 500 / m->Cur1000;
            if (d < tot / 20 && d > -tot / 20) { m->Espera = 0; m->QHw = d; m->Clb = v; }
            else if (--m->Espera == 0) { m->QHw = m->QSw; m->Clb = v; }        // no lo tomo: contar desde donde este
            else m->QHw = m->QSw;
        } else {
            d = (long long)(int)(v - m->Clb) * 500 / m->Cur1000;
            if (d < tot && d > -tot) { m->QHw += d; if (Ms <= 60000) { m->QHwV += d; m->QSwV += (long long)Ma * Ms / 1000; m->VentMs += Ms; } }
            m->Clb = v;
            if (m->VentMs >= 60000) {                                 // vigilar al contador: si no se parece a la corriente leida, no usarlo
                long long dif = m->QHwV - m->QSwV, tol = (m->QSwV < 0 ? -m->QSwV : m->QSwV) * 35 / 100 + 6000;
                if (dif > tol || dif < -tol) { if (++m->Golpes >= 4) m->UsaSw = 1; } else m->Golpes = 0;
                m->QHwV = m->QSwV = 0; m->VentMs = 0;
            }
        }
    }
    q = m->Q0 + (m->UsaSw ? m->QSw : m->QHw);
    if (q < 0) { MbBase(c, m, 0); q = 0; }
    if (q > tot) { MbBase(c, m, tot); q = tot; }

    // lleno: 4.34 V con menos de 250 mA durante 30 s, o el cargador dice que termino
    if (Cable && Ma >= 0 && Mv >= MB_LLENO_MV && (Ma <= 250 || Fin)) { if ((m->LlenoMs += Ms) >= 30000 && !m->Lleno) { m->Lleno = 1; MbBase(c, m, tot); q = tot; } }
    else m->LlenoMs = 0;
    if (m->Lleno && (!Cable || ocv < 4255)) m->Lleno = 0;

    // casi vacia: el voltaje corrige, medio punto cada 15 s (solo gastando y por encima de 10 C)
    real = (int)(q * 1000 / tot);
    if (Ma < 0 && T10 > 100) {
        if ((m->LentoMs += Ms) >= 15000) {
            m->LentoMs = 0;
            if (ocv <= 3400) { MbBase(c, m, 0); }
            else if (ocv > 3456 && real <= 10) { MbBase(c, m, tot / 100); }
            else if ((ocv < 3456 && real > 10) || (ocv <= 3568 && real > 50)) { q -= ocv < 3500 || Mv < 3400 ? tot / 33 : tot / 200; MbBase(c, m, q < 0 ? 0 : q); }   // mas rapido que Samsung si ya va muy abajo (bateria gastada)
            else if (Mv < 3300 && real > 10) m->Uusoc += 5;
        }
    } else m->LentoMs = 0;
    if (Mv >= 3400) m->Uusoc = 0;
    q = m->Q0 + (m->UsaSw ? m->QSw : m->QHw);
    real = (int)(q * 1000 / tot); if (real < 0) real = 0; if (real > 1000) real = 1000;

    // lo que se muestra: ajuste por temperatura y filtro
    ct = MbInterp(g_MbTemp, g_MbCapT, 6, T10);
    ver = (real + ct - 1000) * 1000 / ct - m->Uusoc;
    if (m->Lleno) ver = 1000; else if (Cable && Ma > 0 && ver > 994) ver = 994;
    if (ver < 0) ver = 0;
    if (ver > 1000) ver = 1000;
    m->UvloN = (Mv < 3100 && Ma < 0) ? m->UvloN + 1 : 0;
    baja = Ma <= 0 && !m->Lleno;
    m->PantMs += Ms;
    if (m->PantMs >= 3000) {
        lim = m->PantMs / 3000; m->PantMs %= 3000;                    // 0.1 % cada 3 s = 1 % cada 30 s
        if (baja && Mv < 3450) lim *= 10;                              // casi muerta: que Windows se entere ya
        if (ver > m->Pant && !baja) m->Pant += ver - m->Pant < lim ? ver - m->Pant : lim;
        else if (ver < m->Pant && baja) m->Pant -= m->Pant - ver < lim ? m->Pant - ver : lim;
    }
    if (m->UvloN >= 5) { m->Pant = 0; }
    if (MbAbs(real - m->Guardado) >= 5) MbGuarda(c, m, real);
    return m->Pant;
}
