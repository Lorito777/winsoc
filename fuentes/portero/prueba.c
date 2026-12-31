#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "reglas.h"
int main(int c,char**v){ PORTERO p; memset(&p,0,sizeof p); int h,m,s,mv,ma,pc,o,n; FILE*f=fopen(v[1],"r");
 while(fscanf(f,"%d:%d:%d %d %d %d %d",&h,&m,&s,&mv,&ma,&pc,&o)==7){ unsigned t=h*3600+m*60+s; int cab=ma>0; unsigned oo=o|((t<21*3600+44*60)?8:0); n=PoPaso(&p,t,mv,ma,oo,cab); if(n)printf("%02d:%02d:%02d aviso %d  %d mV %d mA %d.%d %%  quedan %d min\n",h,m,s,n,mv,ma,pc/10,pc%10,PoMinutos(&p,pc,6804)); }
 #define R memset(&p,0,sizeof p)
 int i,k; R; for(i=k=0;i<100;i++)k+=PoPaso(&p,100+i*10,3400,-900,0,0); assert(!k);            /* sin USB no molesta */
 R; for(i=k=0;i<20;i++)k+=PoPaso(&p,100+i*10,3300,-900,PO_PAUSA,0); assert(!k);                   /* menos de 8 % sin nada conectado */
 R; for(i=k=0;i<400;i++)k+=PoPaso(&p,100+i*10,3900,-2500,0,0)==4; assert(k==2);                    /* una vez por hora */
 R; k=PoPaso(&p,1,3900,-900,PO_MAL|PO_PIDE,0); assert(k==5); assert(!PoPaso(&p,11,3900,-900,PO_MAL|PO_PIDE,0));
 R; for(i=k=0;i<9;i++)k+=PoPaso(&p,i*10+1,i%2?3640:3660,-2000,9,0); assert(!k);                    /* temblor */
 for(i=0;i<3;i++)k+=PoPaso(&p,200+i*10,3640,-2000,9,0); assert(k==1); PoPaso(&p,300,4000,1500,9,1); for(i=0;i<3;i++)k+=PoPaso(&p,400+i*10,3640,-2000,9,0); assert(k==2); /* cargo y vuelve a avisar */
 puts("reglas: todo bien"); }
