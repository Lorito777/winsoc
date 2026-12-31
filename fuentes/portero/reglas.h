// reglas.h - cuando avisa el Portero de energia. Cuentas puras, se prueban en el PC con prueba.c.
// Entrada: la caja negra de WinsocBateria (una lectura cada 10 s).
#define PO_PUESTO 1      // el USB esta dando corriente
#define PO_MAL    2      // el chip lo corto: demasiada corriente o corto
#define PO_PAUSA  4      // el driver lo corto: bateria floja
#define PO_PIDE   8      // hay un aparato conectado
typedef struct { int bajo, critico, a1, a2, a3, a5, sinUsb, alta, n; unsigned ult4; int ma[30]; } PORTERO;

// s = segundos desde que prendio la tablet; ma negativa = gastando. Devuelve 0 o el numero del aviso.
static int PoPaso(PORTERO *p, unsigned s, int mv, int ma, unsigned otg, int cargador)
{
    int i;
    if (cargador) { unsigned u = p->ult4; for (i = 0; i < (int)sizeof(*p); i++) ((volatile char *)p)[i] = 0; p->ult4 = u; return 0; }      // con cargador se perdona todo
    for (i = 29; i > 0; i--) p->ma[i] = p->ma[i - 1];
    p->ma[0] = -ma; if (p->n < 30) p->n++;
    if (otg & (PO_PUESTO | PO_PIDE)) p->sinUsb = 0;
    else if (++p->sinUsb >= 3) { p->a1 = p->a2 = p->a3 = p->a5 = p->bajo = p->critico = 0; }                                                   // desconectaron el aparato
    if ((otg & PO_MAL) && !p->a5) { p->a5 = 1; return 5; }
    if ((otg & PO_PAUSA) && (otg & PO_PIDE) && !p->a3) { p->a1 = p->a2 = p->a3 = 1; return 3; }
    if (otg & PO_PUESTO) {
        p->bajo = mv <= 3650 ? p->bajo + 1 : 0; p->critico = mv <= 3580 ? p->critico + 1 : 0;
        if (p->critico >= 2 && !p->a2) { p->a1 = p->a2 = 1; return 2; }
        if (p->bajo >= 2 && !p->a1) { p->a1 = 1; return 1; }
    }
    p->alta = -ma >= 2300 ? p->alta + 1 : 0;
    if (p->alta >= 3 && (!p->ult4 || s - p->ult4 >= 3600)) { p->ult4 = s ? s : 1; return 4; }
    return 0;
}
// minutos que quedan, redondeados a 10; 0 = no se sabe. pct en decimas, mah = lo que le cabe a la bateria
static int PoMinutos(const PORTERO *p, int pct, int mah)
{
    int i, t = 0, m;
    if (p->n < 3 || pct <= 20) return 0;
    for (i = 0; i < p->n; i++) t += p->ma[i];
    t /= p->n; if (t < 100) return 0;
    m = (int)((long long)(pct - 20) * mah * 60 / 1000 / t);          // la tablet se apaga en 2 %
    return m < 10 ? 10 : (m + 5) / 10 * 10;
}
