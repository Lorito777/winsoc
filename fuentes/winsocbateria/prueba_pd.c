#include <stdio.h>
#include <string.h>
#include <assert.h>
typedef unsigned long long U;
/* PMIC y marrana de mentiras, registro por registro */
typedef struct{U us;unsigned r[0x2000];unsigned rx[64];int rxn,rxi;unsigned tx[16];int txn;unsigned flg; int modo; int caps,estado; U prox; int sid; int mv; unsigned rdo; int cola[8],nc; U cuando; int hard,cobros,noreq;U lim;int pierde;} S; static S s;
static unsigned C[]={0x0A01912C,0x0002D115,0xC0DC213C}; static int nC=3; /* 5V3A, 9V2.77A, PPS */
static void llega(int tipo,int n,const unsigned*d){ s.rxn=s.rxi=0; unsigned h=tipo|2<<6|1<<8|1<<5|s.sid<<9|n<<12; s.sid=(s.sid+1)&7; s.rx[s.rxn++]=h; for(int i=0;i<n;i++){s.rx[s.rxn++]=d[i]&0xFFFF;s.rx[s.rxn++]=d[i]>>16;} s.flg|=0x10; }
static void paso(U us){ s.us+=us; int en=s.r[0xE10]&0x400; if(!en||s.modo==0)return;
 if(s.estado==0&&s.us>=s.prox&&s.caps<50){ if(!(s.flg&0x10)){llega(1,nC,C); s.caps++; s.prox=s.us+150000; s.lim=s.us+27000; s.estado=1;} }
 else if(s.estado==1&&s.us>s.lim){ s.noreq++; s.estado=0; s.hard++; s.flg|=1; s.sid=0; s.caps=0; s.mv=5000; s.prox=s.us+800000; }
 if(s.nc&&s.us>=s.cuando&&!(s.flg&0x10)){ int t=s.cola[0]; memmove(s.cola,s.cola+1,28); s.nc--; if(t==6)s.mv=((C[(s.rdo>>28)-1]>>10)&0x3FF)*50; llega(t,0,0); s.cuando=s.us+(t==3?120000:5000); if(t==8)s.estado=3; }
}
static void tx(void){ unsigned h=s.r[0xE08]; int t=h&31,n=(h>>12)&7; assert(n*2==s.txn); if(s.pierde>0){s.pierde--;s.flg|=0x40;s.txn=0;return;} s.flg|=0x20; assert(!(h&0x120)); if(n&&t==2){ assert(s.estado>=1); s.rdo=s.tx[0]|s.tx[1]<<16; int k=(s.rdo>>28)&7; assert(k>=1&&k<=nC); s.estado=2; s.nc=0; if(s.modo==3)s.cola[s.nc++]=4; else {s.cola[s.nc++]=3;s.cola[s.nc++]=6; if(s.modo==4)s.cola[s.nc++]=8;} s.cuando=s.us+3000; } if(n&&t==4){s.cobros++;} s.txn=0; }
static int lee(unsigned g,unsigned*v){ paso(4); if(g==0xE28)*v=s.flg; else if(g==0xE20)*v=s.rxn-s.rxi>0?(s.rxn-s.rxi)*2:0x2000; else if(g==0xE04)*v=s.rxi<s.rxn?s.rx[s.rxi++]:0; else *v=s.r[g]; return 1; }
static void pon(unsigned g,unsigned v){ paso(4); if(g==0xE2C){s.flg&=~v;return;} if(g==0xE00){s.tx[s.txn++]=v;return;} s.r[g]=v; if(g==0xE0C){ if(v&8)s.txn=0; if(v&0x10)s.rxn=s.rxi=0; if(v&1)tx(); s.r[g]=0; } }
static void bits(unsigned g,unsigned m,unsigned v){ unsigned x=0; if(g==0xE2C){pon(g,v&m);return;} lee(g,&x); pon(g,(x&~m)|(v&m)); }
#define PD_CTX void*
#define PD_LEE(x,g,v) lee(g,v)
#define PD_BITS(x,g,m,v) bits(g,m,v)
#define PD_PON(x,g,v) pon(g,v)
#define PD_US(x,u) paso(u)
static int gran=1; 
#define PD_MS(x,m) paso((m)*1000*gran)
static U ya(void){return s.us/1000;}
#define PD_YA(x) ya()
#include "pd.h"
static PDS p; static void ini(int m){memset(&s,0,sizeof s);memset(&p,0,sizeof p);s.modo=m;s.mv=5000;s.prox=130000;nC=3;gran=1;}
/* calibracion: copia de la escalera de Samsung */
static void sam(unsigned delta,unsigned*a,unsigned*b){int v=((delta>>7)&0x7f)*2+1000;*a=*b=0;
 if(v>=1185&&v<=1195){*a=0;*b=0;}else if(v>=1175&&v<1185){*a=0;*b=1;}else if(v>=1165&&v<1175){*b=2;}else if(v>=1155&&v<1165){*b=3;}else if(v>=1145&&v<1155){*b=4;}else if(v>=1135&&v<1145){*b=5;}else if(v>=1125&&v<1135){*b=6;}else if(v>=1115&&v<1125){*a=1;*b=2;}else if(v>=1105&&v<1115){*a=1;*b=3;}else if(v>=1095&&v<1105){*a=1;*b=4;}else if(v>=1085&&v<1095){*a=1;*b=5;}else if(v>=1075&&v<1085){*a=1;*b=6;}else if(v>=1065&&v<1075){*a=2;*b=2;}else if(v>=1055&&v<1065){*a=2;*b=3;}else if(v>=1045&&v<1055){*a=2;*b=4;}else if(v>=1035&&v<1045){*a=2;*b=5;}else if(v>=1025&&v<1035){*a=2;*b=6;}else if(v>=1015&&v<1025){*a=3;*b=2;}else if(v>=1005&&v<1015){*a=3;*b=3;}else if(v>=1000&&v<1005){*a=3;*b=4;}}
int main(){ int r; for(unsigned d=0;d<128;d++){unsigned a,b; ini(0); sam(d<<7,&a,&b); PdCalibra(0,0,d<<7,0); if(s.r[0xE54]!=(0xC|a<<6|b<<12))printf("calibracion distinta delta %u: %x contra %x\n",d,s.r[0xE54],0xC|a<<6|b<<12);} 
 ini(1); PdAbre(0,&p); r=PdPide(0,&p,9000,1650,3000); printf("marrana de 25 W: r=%d voltaje=%d pide renglon %u a %u mA, %llu ms, reinicios %d\n",r,s.mv,s.rdo>>28,(s.rdo&0x3FF)*10,s.us/1000,s.hard); assert(!r&&s.mv==9000&&(s.rdo>>28)==2&&(s.rdo&0x3FF)==165&&!s.hard); assert(PdAtiende(0,&p,300)==0);
 r=PdPide(0,&p,5000,2000,500); printf("r=%d mv=%d N=%d paso=%d hard=%d noreq=%d estado=%d nc=%d log",r,s.mv,p.N,p.Paso,s.hard,s.noreq,s.estado,s.nc); for(int z=0;z<p.Log;z++)printf(" %x",p.L[z]); puts(""); assert(!r&&s.mv==5000); puts("volver a 5 V: bien");
 for(gran=1;gran<=16;gran+=5){ int g=gran; ini(1); gran=g; PdAbre(0,&p); r=PdPide(0,&p,9000,1650,3000); printf("reloj de %d ms: r=%d voltaje=%d reinicios=%d\n",g,r,s.mv,s.hard);} 
 ini(0); PdAbre(0,&p); r=PdPide(0,&p,9000,1650,1500); assert(r==1&&s.us<1700000); puts("cargador sin PD: se rinde en 1.5 s");
 ini(1); nC=1; PdAbre(0,&p); r=PdPide(0,&p,9000,1650,1500); assert(r==2&&s.mv==5000); puts("solo tiene 5 V: no pide nada raro");
 ini(3); PdAbre(0,&p); r=PdPide(0,&p,9000,1650,1500); assert(r==5&&s.mv==5000); puts("dice que no: queda en 5 V");
 ini(4); PdAbre(0,&p); r=PdPide(0,&p,9000,1650,1500); assert(!r); PdAtiende(0,&p,300); assert(s.cobros==1&&s.mv==9000); puts("pregunta que usamos: se le contesta");
 ini(1); s.pierde=2; PdAbre(0,&p); r=PdPide(0,&p,9000,1650,3000); assert(!r&&s.mv==9000); puts("dos mensajes perdidos: insiste y sale");
 PdCierra(0,&p); assert(!(s.r[0xE10]&0x400)&&!(s.r[0x388]&0x40)); puts("TODO BIEN"); return 0; }
