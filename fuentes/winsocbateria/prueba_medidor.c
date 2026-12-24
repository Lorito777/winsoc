// Chip simulado + bateria simulada (resistencia, polarizacion lenta) contra medidor.h
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
typedef struct S { unsigned set, clr0, st0, set1, clr1, st1, seth, setl; double clb; int roto, noset, pocv, qmax, pend; unsigned nuevo; } SIM; typedef SIM *MB_CTX;
static int rd(SIM*s,unsigned r,unsigned*v){ r-=0xC00; switch(r){case 0:*v=0;break;case 0x28:*v=s->pocv;break;case 0x74:*v=s->qmax;break;case 0x68:*v=((unsigned)(int)floor(s->clb))>>16;break;case 0x6c:*v=((unsigned)(int)floor(s->clb))&0xffff;break;
 case 0xa0:*v=s->set;break;case 0xa4:*v=s->clr0;break;case 0xa8:*v=s->st0;break;case 0xc0:*v=s->set1;break;case 0xc4:*v=s->clr1;break;case 0xc8:*v=s->st1;break;default:printf("lee %x?\n",r);exit(1);} return 1;}
static void niv(SIM*s){ s->st0=(s->st0&~s->clr0)|(s->set&~s->clr0); s->st1=(s->st1&~s->clr1)|(s->set1&~s->clr1);} 
static void wr(SIM*s,unsigned r,unsigned v){ r-=0xC00; v&=0xffff; switch(r){case 0:if((v&1)&&!s->noset){s->nuevo=(s->seth<<16)|s->setl;s->pend=2;}break;case 0x50:s->seth=v;break;case 0x54:s->setl=v;break;case 0xa0:s->set=v;niv(s);break;case 0xa4:s->clr0=v;niv(s);break;case 0xc0:s->set1=v;niv(s);break;case 0xc4:s->clr1=v;niv(s);break;default:printf("escribe %x?\n",r);exit(1);} }
#define MB_RD(c,r,p) rd(c,r,p)
#define MB_WR(c,r,v) wr(c,r,v)
#define MB_US(u) (void)0
#include "medidor.h"
#define V1 693
#define C1 1386
static double soc,p1,p2,cap=6804; static SIM s; static MEDIDOR m; static int temp=300;
static double ocvm(double x){ if(x<=0)return 3400+x*40; if(x>=100)return 4354; int i=20-(int)(x/5); double a=g_MbOcv[i],b=g_MbOcv[i-1]; return a+(b-a)*(x-5*(20-i))/5; }
static void fis(double ma,double dt){ soc+=ma*dt/3600/cap*100; p1+=(ma*.05-p1)*(1-exp(-dt/40)); p2+=(ma*.05-p2)*(1-exp(-dt/900)); if(!s.roto) s.clb+=ma*C1/1000.*2*dt; if(s.pend&&--s.pend==0) s.clb=(int)s.nuevo; }
static double vt(double ma){return ocvm(soc)+ma*.12+p1+p2;}
static void prende(void){ memset(&m,0,sizeof m); m.Cur1000=C1; m.Vol1000=V1; s.pocv=(int)(vt(-100)*V1/1000); s.qmax=(8192-100*C1/1000)/2; }
static int paso(double ma,double dt,int cable){ fis(ma,dt); return MbPaso(&s,&m,(int)vt(ma),(int)ma,temp,(int)(dt*1000),cable,0); }
static int mal=0; static void ok(const char*n,int c){ printf("  [%s] %s\n",c?"OK":"MAL",n); if(!c)mal++; }
static double corre(int seg,double ma,int cable,int *salto,int *sube,int *baja,double *emax){ int a=m.Hay?m.Pant:-1,r=0; *salto=*sube=*baja=0; *emax=0; int hist[31]; int n=0; for(int t=0;t<seg;t++){ double i=ma; if(cable&&vt(ma)>4368){ i=(4368-ocvm(soc)-p1-p2)/.12; if(i<0)i=0; if(i<60)i=0; } r=paso(i,1,cable); if(a>=0){ if(r>a)*sube=1; if(r<a)*baja=1; } a=r; if(n>=30){ if(abs(r-hist[n%30])>*salto)*salto=abs(r-hist[n%30]); } hist[n%30]=r; n++; double e=fabs(r/10.-soc); if(e>*emax)*emax=e; } return r/10.; }
int main(){ int sa,su,ba; double e,r;
 puts("1) primera vez, enchufada en 30 %, una hora a 1028 mA"); soc=30; s.st0=0x5064|0; s.st1=0x0A05; prende(); r=corre(3600,1028,1,&sa,&su,&ba,&e); printf("  real %.1f muestra %.1f errmax %.1f salto30s %.1f fuente %d\n",soc,r,e,sa/10.,m.Fuente); ok("no brinca (max 1 %/30 s)",sa<=11); ok("cargando no baja",!ba); ok("error < 5",e<5); double err1=r-soc;
 puts("2) reinicio: sigue donde iba"); int antes=m.Pant; prende(); paso(1028,1,1); printf("  antes %d ahora %d fuente %d\n",antes,m.Pant,m.Fuente); ok("mismo numero",abs(antes-m.Pant)<=5);
 puts("3) 20 min en el taller sin medidor (-900 mA) y volver"); for(int i=0;i<1200;i++)fis(-900,1); double fr=soc; prende(); paso(-300,1,0); printf("  real %.1f muestra %.1f fuente %d\n",fr,m.Pant/10.,m.Fuente); ok("se dio cuenta",fabs(m.Pant/10.-fr-err1)<1.5);
 puts("4) cargar hasta llena"); r=corre(6*3600,1500,1,&sa,&su,&ba,&e); printf("  real %.1f muestra %.1f\n",soc,r); ok("llega a 100",r==100); ok("no baja",!ba); ok("no brinca",sa<=11);
 puts("5) descargar a -1200 mA hasta vacia"); int t=0,sub=0,sm=0,a=m.Pant; double em=0,cero=-1,dos=-1; while(vt(-1200)>3050&&t<40000){ r=paso(-1200,1,0)/10.; if(m.Pant>a)sub=1; a=m.Pant; if(fabs(r-soc)>em)em=fabs(r-soc); if(dos<0&&r<=2)dos=soc; if(t%3600==0)printf("  %dh real %.1f muestra %.1f\n",t/3600,soc,r); t++; } printf("  fin: real %.1f muestra %.1f errmax %.1f; mostro 2 %% cuando quedaba %.1f (%.0f mV)\n",soc,r,em,dos,vt(-1200)); ok("gastando no sube",!sub); ok("Windows alcanza a apagar",dos>0&&dos<12); (void)cero;(void)sm;
 puts("6) contador del chip muerto"); memset(&s,0,sizeof s); s.roto=1; s.noset=1; soc=50;p1=p2=0; prende(); r=corre(7200,1000,1,&sa,&su,&ba,&e); printf("  real %.1f muestra %.1f usaSw %d\n",soc,r,m.UsaSw); ok("pasa a la cuenta propia",m.UsaSw&&fabs(r-soc)<6);
 puts("7) el chip no acepta el valor escrito pero cuenta"); memset(&s,0,sizeof s); s.noset=1; s.clb=123456; soc=50;p1=p2=0; prende(); r=corre(3600,-800,0,&sa,&su,&ba,&e); printf("  real %.1f muestra %.1f usaSw %d\n",soc,r,m.UsaSw); ok("igual cuenta bien",fabs(r-soc)<6&&!m.UsaSw);
 puts("8) bateria vieja (4800 mAh de 6804)"); memset(&s,0,sizeof s); cap=4800; soc=100;p1=p2=0; prende(); t=0;dos=-1; while(vt(-1000)>3050&&t<40000){ r=paso(-1000,1,0)/10.; if(dos==-1&&r<=2){dos=vt(-1000);printf("  mostro 2 %% cuando quedaba %.1f %%, %.0f mV\n",soc,vt(-1000));} t++; } printf("  se vacio mostrando %.1f\n",r); ok("avisa antes de morir",dos>3250); cap=6804;
 puts("9) nadie escribio la libreta (Android): numero sin sentido"); memset(&s,0,sizeof s); s.st0=0x5914; s.st1=0x0914; soc=70;p1=p2=0; prende(); paso(-500,1,0); printf("  real %.1f muestra %.1f fuente %d\n",soc,m.Pant/10.,m.Fuente); ok("no se la cree",m.Fuente>=3&&fabs(m.Pant/10.-soc)<6); ok("modo de Android intacto",(s.st0>>12)==5);
 puts("10) batch al azar: 300 usos mezclados"); { int peor=0,feo=0,ma10=0,ma15=0; double pe=0; for(int k=0;k<300;k++){ srand(k); memset(&s,0,sizeof s); cap=5500+rand()%1400; soc=10+rand()%90; p1=p2=0; temp=150+rand()%250; prende(); int an=-1; for(int j=0;j<40;j++){ int cab=rand()%2; double i=cab?200+rand()%1300:-(200+rand()%1300); int n=60+rand()%900; if(rand()%7==0) prende(); for(int q=0;q<n;q++){ double ii=i; if(soc>=100&&i>0)ii=0; if(vt(i)<3150)break; int b=paso(ii,1,cab); if(an>=0&&abs(b-an)>10&&vt(ii)>3450)peor++; if(an>=0&&((ii>0&&b<an&&m.Hay)||(ii<0&&b>an)))feo++; an=b; } an=-1; } if(vt(-500)>3600&&fabs(m.Pant/10.-soc)>pe){ pe=fabs(m.Pant/10.-soc); if(0) printf("   k%d cap %.0f real %.1f real_medido %.1f muestra %.1f fuente %d usaSw %d\n",k,cap,soc,(m.Q0+m.QHw)*100./MbTotal(&m),m.Pant/10.,m.Fuente,m.UsaSw); } { double e2=fabs(m.Pant/10.-soc); if(e2>10)ma10++; if(e2>15)ma15++; } } printf("  de 300: %d con mas de 10, %d con mas de 15\n",ma10,ma15); printf("  saltos feos %d, al reves %d, error maximo %.1f\n",peor,feo,pe); ok("sin saltos ni reversas",!peor&&!feo); ok("menos de 3 % de los casos con mas de 15 puntos de error",ma15<9); }
 printf(mal?"FALLAN %d\n":"TODO BIEN\n",mal); return mal; }
