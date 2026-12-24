#include <stdio.h>
#include <stdlib.h>
#include "temp_bateria.h"
/* referencia: copia de las cuentas del kernel (interpolate, vol_to_temp, comp) con la tabla del DTS en hex */
static unsigned dt[]={0x10a9a0,0x320,0xf03c0,0x352,0xd65b0,0x384,0xbd740,0x3b6,0xa5c58,0x3e8,0x90498,0x41a,0x7cc18,0x44c,0x6baa8,0x47e,0x5c878,0x4b0,0x4f588,0x4e2,0x43df0,0x514,0x3a1b0,0x546,0x31ce0,0x578,0x2ab98,0x5aa,0x249f0,0x5dc,0x1f7e8,0x60e,0x1b580,0x640,0x17ae8,0x672,0x14820,0x6a4,0x11d28,0x6d6,0xf618,0x708,0xd6d8,0x73a};
static int interp(int x,int x1,int y1,int x2,int y2){ if(x>=x1&&x1>x2)return y1+(y2-y1)*(x-x1)/(x2-x1); return y1+(y2-y1)*(x-x1)/(x2-x1);}
static int ref(int raw,int a0,int a1,int cur){ int v=(1000-100)*(raw-a1); v/=(a0-a1); v+=100; if(v<0)v=0; int rv=cur*26/1000; v=v-rv+(rv*(v-rv))/(1850-rv); if(v<0)v=0; v*=1000;
 int i; for(i=0;i<22;i++) if(v>(int)dt[2*i]) break; if(i==0) return dt[1]-1000; if(i==22) return dt[43]-1000; return interp(v,dt[2*i],dt[2*i+1],dt[2*i-2],dt[2*i-1])-1000;}
int main(){ int i,mx=0,a,b,n=0; for(i=0;i<22;i++) if((int)dt[2*i]!=g_TbUv[i]||(int)dt[2*i+1]-1000!=-200+50*i){printf("TABLA MAL %d %d %d\n",i,dt[2*i],g_TbUv[i]);return 1;}
 TbCalibra(1,0x8080,&a,&b); printf("calib nominal %d %d\n",a,b);
 for(int raw=0;raw<4096;raw++) for(int ma=-3000;ma<=2000;ma+=50){int d=abs(TbTempX10(raw,a,b,ma,26)-ref(raw,a,b,ma)); if(d>mx)mx=d; n++;}
 printf("%d casos, diferencia maxima %d decimas\n",n,mx);
 for(i=0;i<22;i++){int raw=b+(g_TbUv[i]/1000-100)*(a-b)/900; printf("%d ",TbTempX10(raw,a,b,0,26));} puts("");
 int z=2,p=-1; for(int t=250;t<=560;t++){z=TbZona(z,t); if(z!=p)printf("sube %d->z%d ",t,z); p=z;} for(int t=560;t>=-50;t--){z=TbZona(z,t); if(z!=p)printf("baja %d->z%d ",t,z); p=z;} for(int t=-50;t<=250;t++){z=TbZona(z,t); if(z!=p)printf("sube %d->z%d ",t,z); p=z;} puts(""); 
 z=5; printf("desde sinsensor: 250->%d 480->%d 30->%d\n",TbZona(5,250),TbZona(5,480),TbZona(5,30)); return 0;}
