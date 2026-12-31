// pd.h - carga rapida USB PD, solo recibir corriente (contrato fijo). Registros y orden: drivers/usb/typec/tcpm/sc27xx_pd.c (GPL-2.0, Spreadtrum/Samsung).
// Quien lo incluye define: PD_LEE(x,reg,&v) -> bool; PD_BITS(x,reg,mask,val); PD_PON(x,reg,val); PD_US(x,us); PD_MS(x,ms); PD_YA(x) en ms.
#define PDB 0xE00                     // bloque PD del PMIC
#define TCB 0x380                     // bloque del conector
#define PD_TX 0x00
#define PD_RX 0x04
#define PD_HEAD 0x08
#define PD_CTRL 0x0C
#define PD_CFG0 0x10
#define PD_CFG1 0x14
#define PD_ID 0x18
#define PD_STS1 0x20
#define PD_FLG 0x28
#define PD_CLR 0x2C
#define PD_IEN 0x30
typedef struct { unsigned Caps[7]; int N, Id, Rev, Vivo, Paso, Err, Mv, Ma, Log; unsigned L[24], Vistos, Crudos, Errores; } PDS;      // Rev: 1 = PD 2.0, 2 = PD 3.0
static void PdNota(PDS *p, unsigned v) { if (p->Log < 24) p->L[p->Log++] = v; }
static void PdLimpia(PD_CTX x, PDS *p) { PD_BITS(x, PDB + PD_CTRL, 0x10, 0x10); PD_BITS(x, PDB + PD_CTRL, 0x08, 0x08); PD_BITS(x, PDB + PD_CTRL, 0x100, 0x100); PD_BITS(x, PDB + PD_ID, 7, 0); p->Id = 0; }
static void PdCalibra(PD_CTX x, unsigned rc, unsigned delta, unsigned ref)
{
    static const unsigned char VT[5][4] = { {0,0,2,0}, {0,1,1,1}, {0,1,1,0}, {1,1,1,0}, {0,2,0,0} };      // cfg2 bit7, vth, vtl, ibias
    unsigned v = (rc >> 9) & 0x7F, r = (ref >> 12) & 7, t, a, b, d = ((delta >> 7) & 0x7F) * 2 + 1000;
    t = v <= 26 ? 0 : v <= 37 ? 1 : v <= 48 ? 2 : v <= 59 ? 3 : v <= 69 ? 4 : v <= 80 ? 5 : v <= 90 ? 6 : 7;
    if (r > 4) r = 0;
    if (d >= 1125) { a = 0; b = d >= 1185 ? 0 : (1194 - d) / 10; } else if (d >= 1075) { a = 1; b = 2 + (1124 - d) / 10; } else if (d >= 1025) { a = 2; b = 2 + (1074 - d) / 10; } else { a = 3; b = 2 + (1024 - d) / 10; }
    PD_BITS(x, PDB + 0x54, 0x70CC, 0x0C | a << 6 | b << 12);
    PD_BITS(x, TCB + 0x70, 0x80, VT[r][3] ? 0x80 : 0);
    PD_BITS(x, PDB + 0x50, 0x1CF, t << 6 | (unsigned)VT[r][2] << 2 | VT[r][1]);
    PD_BITS(x, PDB + 0x58, 0xC0, 0x40 | (unsigned)VT[r][0] << 7);
}
static void PdAbre(PD_CTX x, PDS *p)
{
    p->Vistos = p->Crudos = p->Errores = 0; p->N = p->Vivo = p->Err = p->Paso = p->Log = 0; p->Rev = 1;
    PD_BITS(x, 0x1808, 0x2000, 0x2000); PD_BITS(x, 0x180C, 0x200, 0x200); PD_BITS(x, 0x1B78, 0x100, 0x100);
    PD_BITS(x, PDB + PD_CFG1, 0x806, 0x806);                    // 13 MHz, 3 reintentos
    PD_BITS(x, TCB + 0x08, 1, 1);                               // el conector sabe que hay PD
    PD_BITS(x, PDB + PD_CFG0, 0x800, 0x800);
    PD_PON(x, PDB + PD_CLR, 0x3FFF); PD_PON(x, PDB + PD_IEN, 0x85FF);
    PD_BITS(x, PDB + PD_HEAD, 0x120, 0); PD_BITS(x, PDB + PD_CFG0, 0x200, 0);      // recibimos corriente
    PdLimpia(x, p);
    PD_BITS(x, PDB + PD_CFG1, 0x200, 0x200);                    // que conteste solo los "recibido"
    PD_BITS(x, PDB + PD_CFG0, 0x400, 0x400); p->Vivo = 1;
}
static void PdCierra(PD_CTX x, PDS *p)
{
    PD_BITS(x, PDB + PD_CFG0, 0x400, 0); PD_PON(x, PDB + PD_IEN, 0); PD_BITS(x, PDB + PD_CFG1, 0x200, 0);
    PD_BITS(x, TCB + 0x08, 0x40, 0); PD_PON(x, PDB + PD_CLR, 0x3FFF); p->Vivo = 0; p->N = 0;
}
static int PdOye(PD_CTX x, PDS *p, unsigned *Cab, unsigned *Dat, int ms)    // 1 = mensaje, 2 = se envio bien, 0 = nada, -1 = reinicio duro, -2 = no se pudo enviar
{
    unsigned f, s, a, b, i, n; unsigned long long fin = PD_YA(x) + ms;
    for (;;) {
        if (PD_LEE(x, PDB + 0x24, &s)) p->Crudos |= s;
        if (PD_LEE(x, PDB + PD_FLG, &f) && (f & 0x7FF)) {
            p->Vistos |= f; if (f & 0x100) p->Errores++;
            if (f & 1) { PD_BITS(x, PDB + PD_CLR, 1, 1); PdLimpia(x, p); PdNota(p, 0xAAAA0001); return -1; }
            if (f & 0x10) {
                PD_BITS(x, PDB + PD_CLR, 0x10, 0x10); PD_US(x, 500);
                for (i = 0; i < 40; i++) { if (PD_LEE(x, PDB + PD_STS1, &s) && (s & 0x1FF)) break; PD_US(x, 50); }
                if (i < 40 && PD_LEE(x, PDB + PD_RX, Cab)) {
                    *Cab &= 0xFFFF; n = (*Cab >> 12) & 7;
                    for (i = 0; i < n; i++) { a = b = 0; PD_LEE(x, PDB + PD_RX, &a); PD_LEE(x, PDB + PD_RX, &b); Dat[i] = (a & 0xFFFF) | b << 16; }
                    PD_BITS(x, PDB + PD_CTRL, 0x10, 0x10);
                    if (n == 0 && (*Cab & 0x1F) == 1) return 2;                 // "recibido" de lo que mandamos
                    PdNota(p, *Cab); return 1;
                }
            }
            if (f & 0x20) { PD_BITS(x, PDB + PD_CLR, 0x20, 0x20); return 2; }
            if (f & 0xC0) { PD_BITS(x, PDB + PD_CLR, 0xC0, 0xC0); PdNota(p, 0xAAAA0000 | f); return -2; }
            if (f & 0x70E) PD_BITS(x, PDB + PD_CLR, f & 0x70E, f & 0x70E);
        }
        if (PD_YA(x) >= fin) return 0;
        PD_MS(x, 1);
    }
}
static void PdDice(PD_CTX x, PDS *p, int Tipo, int N, const unsigned *Dat)
{
    int i; unsigned h = (unsigned)(Tipo | p->Rev << 6 | p->Id << 9 | N << 12);
    PD_BITS(x, PDB + PD_CTRL, 0x08, 0x08);
    PD_PON(x, PDB + PD_HEAD, h);
    for (i = 0; i < N; i++) { PD_PON(x, PDB + PD_TX, Dat[i] & 0xFFFF); PD_PON(x, PDB + PD_TX, Dat[i] >> 16); }
    PD_BITS(x, PDB + PD_CTRL, 1, 1); PdNota(p, 0x80000000 | h);
}
static int PdManda(PD_CTX x, PDS *p, int Tipo, int N, const unsigned *Dat, unsigned *Cab, unsigned *Llego)      // lo repite si choca. 1 = ademas ya llego un mensaje
{
    int i, r;
    for (i = 0; i < 3; i++) {
        PdDice(x, p, Tipo, N, Dat);
        r = PdOye(x, p, Cab, Llego, 15);
        if (r == 2) { p->Id = (p->Id + 1) & 7; return 0; }
        if (r == 1) { p->Id = (p->Id + 1) & 7; return 1; }
        if (r == -1) return -1;
    }
    return -2;
}
static int PdElige(PDS *p, int Mv)       // que renglon del menu (1..7) da ese voltaje fijo; 0 = ninguno
{
    int i; for (i = 0; i < p->N; i++) if ((p->Caps[i] >> 30) == 0 && (int)((p->Caps[i] >> 10) & 0x3FF) * 50 == Mv) return i + 1;
    return 0;
}
// Pide un voltaje. Espera el menu hasta EsperaMs si todavia no lo tiene. 0 = listo, contrato hecho; >0 = en que paso fallo
static int PdPide(PD_CTX x, PDS *p, int Mv, int TopeMa, int EsperaMs)
{
    unsigned cab = 0, d[8], rdo; int r = 0, k = 0, ma, vueltas = 0, pedido = 0, ok = 0, pregunto = 0; unsigned long long fin = PD_YA(x) + EsperaMs, plazo = 0;
    const unsigned sink = 100u << 10 | 200u;                     // "yo uso 5 V a 2 A" por si pregunta
    p->Paso = 1; if (p->N && PdElige(p, Mv)) goto pedir;
    for (; vueltas < 400; vueltas++) {
        long long q = (long long)((pedido ? plazo : fin) - PD_YA(x)); if (q <= 0) break;
        if (!pedido && !p->N && pregunto < 3 && q < EsperaMs / 3 - pregunto * 400) { pregunto++; r = PdManda(x, p, 7, 0, 0, &cab, d); if (r == 1) goto otra; if (r) PdNota(p, 0xBBBB0000 | (unsigned)(-r)); continue; }      // muy callada: preguntarle el menu
        r = PdOye(x, p, &cab, d, (int)(q > 200 ? 200 : q));
otra:
        if (r == -1) { pedido = 0; p->N = 0; ok = 0; continue; }
        if (r != 1) continue;
        { int n = (cab >> 12) & 7, t = cab & 0x1F, ext = (cab >> 15) & 1;
          if (ext) continue;
          if (n && t == 1) { p->Rev = ((cab >> 6) & 3) >= 2 ? 2 : 1; p->N = n; for (k = 0; k < n; k++) p->Caps[k] = d[k]; goto pedir; }
          if (!n && t == 13) { PdLimpia(x, p); r = PdManda(x, p, 3, 0, 0, &cab, d); pedido = 0; if (r == 1) goto otra; continue; }      // reinicio suave
          if (!n && t == 8) { r = PdManda(x, p, 4, 1, &sink, &cab, d); if (r == 1) goto otra; continue; }
          if (!n && pedido && t == 3) { p->Paso = 4; ok = 1; plazo = PD_YA(x) + 700; continue; }                                    // acepto
          if (!n && pedido && (t == 4 || t == 12)) { p->Paso = 5; return 5; }                                                         // no quiso
          if (!n && ok && t == 6) { PD_BITS(x, TCB + 0x08, 0x40, 0x40); p->Paso = 9; p->Mv = Mv; return 0; }                             // listo: ya puso el voltaje
          if (!n && p->Rev == 2 && (t == 7 || t == 9 || t == 10 || t == 11 || t > 16)) { r = PdManda(x, p, 16, 0, 0, &cab, d); if (r == 1) goto otra; }
        }
        continue;
pedir:
        k = PdElige(p, Mv); p->Paso = 2; if (!k) return 2;       // no tiene ese voltaje en el menu
        ma = (int)(p->Caps[k - 1] & 0x3FF) * 10; if (ma > TopeMa) ma = TopeMa; p->Ma = ma;
        rdo = (unsigned)k << 28 | 1u << 24 | (unsigned)(ma / 10) << 10 | (unsigned)(ma / 10);
        pedido = 1; ok = 0; plazo = PD_YA(x) + 60; p->Paso = 3;
        r = PdManda(x, p, 2, 1, &rdo, &cab, d);
        if (r == 1) goto otra;
        if (r < 0) { pedido = 0; if (r == -2) return 3; }
    }
    return p->Paso;
}
// Despues del contrato la marrana puede preguntar cosas: contestarle un rato. -1 = reinicio duro (vuelve a 5 V)
static int PdAtiende(PD_CTX x, PDS *p, int ms)
{
    unsigned cab, d[8]; const unsigned sink = 100u << 10 | 200u; int r; unsigned long long fin = PD_YA(x) + ms;
    while (PD_YA(x) < fin || ms == 0) {
        r = PdOye(x, p, &cab, d, ms ? 50 : 0); if (r == -1) return -1;
        if (r == 1 && !(cab & 0xF000)) {
            int t = cab & 0x1F;
            if (t == 8) PdManda(x, p, 4, 1, &sink, &cab, d);
            else if (t == 13) { PdLimpia(x, p); PdManda(x, p, 3, 0, 0, &cab, d); return 1; }        // reinicio suave: vuelve a ofrecer el menu
            else if (p->Rev == 2 && t != 3 && t != 6 && t != 1 && t != 14 && t != 16) PdManda(x, p, 16, 0, 0, &cab, d);
        } else if (r == 1 && !(cab & 0x8000) && (cab & 0x1F) == 1) return 1;                        // menu nuevo
        if (!ms) break;
    }
    return 0;
}
