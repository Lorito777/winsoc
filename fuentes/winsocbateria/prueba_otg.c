#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef unsigned char UCHAR,BOOLEAN; typedef unsigned int ULONG; typedef int LONG; typedef long long LONG64; typedef void VOID,*PVOID;
#define TRUE 1
#define FALSE 0
#define UNREFERENCED_PARAMETER(x) (void)(x)
#define TB_CALIENTE 5
typedef struct { BOOLEAN ChgOk,HavePct; ULONG PctX10,Zona,VbusStat; volatile LONG OtgPide; volatile LONG64 OtgHora; ULONG OtgPuesto,OtgMal,OtgVuelta,OtgFlojo,OtgPausa; LONG mV; } *PDEV_CTX;
static LONG64 T=1000000000LL; static UCHAR R[16]; static int perro, falla;
#define KeQueryInterruptTime() T
#define InterlockedExchange64(p,v) (*(p)=(v))
#define InterlockedExchange(p,v) (*(p)=(v))
#define Diag(a,b) (void)0
static BOOLEAN ChgRead(PDEV_CTX c,UCHAR r,UCHAR*v){*v=R[r]; if(r==9)R[9]&=~0x40; return 1;}
static BOOLEAN I2cMsg(PDEV_CTX c,BOOLEAN rd,UCHAR*b,ULONG n,BOOLEAN s){assert((b[1]&~0x40)==(R[1]&~0x40)); perro++; return 1;}
static BOOLEAN ChgSet(PDEV_CTX c,UCHAR r,UCHAR m,UCHAR v){assert(r==1&&m==0x20); R[r]=(R[r]&~m)|v; return 1;}
#include "otg_trozo.h"
int main(){ __typeof__(*(PDEV_CTX)0) x; PDEV_CTX c=&x; memset(c,0,sizeof x); c->ChgOk=1;c->HavePct=1;c->PctX10=700; c->mV=3900; R[1]=0x1A;
#define ON (R[1]>>5&1)
 int i; OtgTune(c,0); assert(!ON);
 OtgOido(c,(PVOID)1,0); OtgTune(c,0); assert(ON&&c->OtgPuesto); c->VbusStat=7;
 for(i=0;i<50;i++){T+=7000000;OtgOido(c,(PVOID)1,0);OtgTune(c,0);} assert(ON&&perro>=6);
 OtgOido(c,0,0); OtgTune(c,0); assert(!ON); c->VbusStat=0;
 OtgOido(c,(PVOID)1,0); OtgTune(c,0); assert(ON); for(i=0;i<16;i++){T+=7000000;OtgTune(c,0);} assert(!ON); /* dejo de avisar */
 c->VbusStat=3; OtgOido(c,(PVOID)1,0); OtgTune(c,0); assert(!ON); c->VbusStat=0; /* con cargador, no */
 OtgTune(c,0); assert(ON); R[9]|=0x40; OtgTune(c,0); assert(!ON&&c->OtgMal); OtgOido(c,(PVOID)1,0); OtgTune(c,0); assert(!ON); /* corto */
 OtgOido(c,0,0); OtgTune(c,0); OtgOido(c,(PVOID)1,0); OtgTune(c,0); assert(ON);

#define SACA OtgOido(c,0,0);OtgTune(c,0)
#define METE OtgOido(c,(PVOID)1,0);OtgTune(c,0)
 c->PctX10=79; OtgTune(c,0); assert(!ON); c->PctX10=500; for(i=0;i<9;i++)OtgTune(c,0); assert(!ON); SACA; METE; assert(ON);
 c->Zona=TB_CALIENTE; OtgTune(c,0); assert(!ON); c->Zona=0; OtgTune(c,0); assert(ON);
 c->mV=3490; OtgTune(c,0); OtgTune(c,0); assert(ON); c->mV=3600; OtgTune(c,0); c->mV=3490; OtgTune(c,0);OtgTune(c,0); assert(ON); OtgTune(c,0); assert(!ON);
 c->mV=4200; for(i=0;i<500;i++){OtgTune(c,0); assert(!ON);}            /* no vuelve solo */
 c->mV=3590; SACA; METE; assert(!ON);                                 /* lo reconectan pero sigue floja */
 c->mV=3700; OtgTune(c,0); assert(!ON); SACA; METE; assert(ON);       /* lo reconectan y hay con que */
 c->mV=3431; OtgTune(c,0); assert(ON); c->mV=3429; OtgTune(c,0); assert(!ON);  /* golpe fuerte: a la primera */
 c->mV=3800; c->PctX10=100; SACA; METE; assert(!ON); c->VbusStat=3; OtgTune(c,0); c->VbusStat=0; OtgTune(c,0); assert(ON); c->PctX10=500;
 SACA; METE; assert(ON);
 /* noche del 30-dic: descanso 3.81 V, 0.13 ohm; 0.95 A quieta, +1.05 A con la capturadora, +0.9 A golpes de sonido (solo si hay USB) */
 { int cortes=0,antes=1,k; for(k=0;k<3000;k++){ int ma=750; if(ON){ ma+=1050; if(k%40>8) ma+=(k*7919%10)<7?1000:300; } c->mV=3810-ma*13/100; T+=7000000; OtgOido(c,(PVOID)1,0); OtgTune(c,0); if(antes&&!ON)cortes++; antes=ON; } printf("35 min con sonido: %d cortes\n",cortes); 
#ifndef VIEJO
 assert(cortes==1);
#endif
 }
 OtgTune(c,1); assert(!ON); assert((R[1]&~0x20)==0x1A); puts("otg: todo bien"); }
