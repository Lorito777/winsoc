// afc.h - carga rapida de Samsung (AFC, 9 V) por un hilo. Misma secuencia que drivers/afc/gpio_afc.c (GPL-2.0, Samsung).
// Quien lo incluye define: AFC_SAL(x,v) poner el hilo en v; AFC_ENT(x) soltar el hilo y escuchar; AFC_LEE(x) -> 0/1; AFC_NS(x,ns) esperar.
// Los tiempos van contra un reloj absoluto: si una vuelta se demora, la siguiente no arrastra el atraso.
#define AFC_UI 160                       // us
#define AFC_9V 0x46                      // 9 V, 1.65 A
#define AFC_5V 0x08
static void AfcPulso(AFC_CTX x) { AFC_SAL(x, 1); AFC_NS(x, 16 * AFC_UI * 1000); AFC_SAL(x, 0); }
static int AfcOye(AFC_CTX x)             // la respuesta del cargador: el hilo arriba entre 10 y 20 UI
{
    int i = 0, n = 0;
    AFC_ENT(x);
    for (;;) { AFC_NS(x, AFC_UI * 1000); if (AFC_LEE(x)) break; if (5 < i++) return 0; }
    do { if (20 < n++) return 0; AFC_NS(x, AFC_UI * 1000); } while (AFC_LEE(x));
    return n >= 10;
}
static void AfcCiclo(AFC_CTX x, int us) { AFC_SAL(x, 1); AFC_NS(x, us * 1000); AFC_SAL(x, 0); AFC_NS(x, us * 1000); }
static void AfcByte(AFC_CTX x, int v)
{
    int i, unos = 0;
    AFC_NS(x, AFC_UI * 1000);
    AfcCiclo(x, AFC_UI / 4);
    if (!(v & 0x80)) { AFC_SAL(x, 1); AFC_NS(x, AFC_UI / 4 * 1000); }
    for (i = 0x80; i; i >>= 1) { AFC_SAL(x, (v & i) != 0); unos += (v & i) != 0; AFC_NS(x, AFC_UI * 1000); }
    AFC_SAL(x, !(unos & 1)); AFC_NS(x, AFC_UI * 1000);                 // paridad impar
    if (unos & 1) { AFC_SAL(x, 0); AFC_NS(x, AFC_UI / 4 * 1000); AfcCiclo(x, AFC_UI / 4); }
    else { AFC_NS(x, AFC_UI / 4 * 1000); AfcCiclo(x, AFC_UI / 4); }
}
static int AfcHabla(AFC_CTX x, int v)    // 0 = bien; 1..4 = en que respuesta se callo el cargador. Son ~25 ms con todo quieto
{
    AfcPulso(x); if (!AfcOye(x)) return 1;
    AfcByte(x, v); AfcPulso(x);
    if (!AfcOye(x)) return 2;
    AFC_NS(x, 2000000);
    if (!AfcOye(x)) return 3;
    AFC_NS(x, 200000);
    AfcPulso(x); if (!AfcOye(x)) return 4;
    return 0;
}
