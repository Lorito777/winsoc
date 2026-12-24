// Ataque de mentira a wifid: paquetes al azar y deformados por la misma puerta que usa el chip (RxPoll), con ASan/UBSan.
#define CLV_PRUEBA
#include "../wifid.c"
#include <time.h>
BOOL CryptProtectData(CLV_BLOB*a,LPCWSTR b,CLV_BLOB*c,void*d,void*e,DWORD f,CLV_BLOB*g){return 0;} BOOL CryptUnprotectData(CLV_BLOB*a,LPWSTR*b,CLV_BLOB*c,void*d,void*e,DWORD f,CLV_BLOB*g){return 0;}
BOOLEAN SystemFunction036(PVOID p,ULONG n){memset(p,7,n);return 1;} LONG RtlAdjustPrivilege(ULONG a,BOOLEAN b,BOOLEAN c,PBOOLEAN d){return 0;} UINT timeBeginPeriod(UINT u){return 0;}
static u64 S=88172645463325252ULL; static u32 rn(void){S^=S<<13;S^=S>>7;S^=S<<17;return (u32)(S>>16);} static u32 R(u32 n){return n?rn()%n:0;}
static u8 F[2520]; static int Hay; static u64 nPk;
static u32 ies(u8*p,u32 max){u32 o=0,k=R(9);while(k--&&o+40<max){static const u8 ids[]={0,48,221,3,1,7,45};u8 id=ids[R(7)],l=R(4)?R(33):R(256);p[o]=id;p[o+1]=l;for(u32 i=0;i<l&&o+2+i<max;i++)p[o+2+i]=rn();if(id==48&&R(2)){static const u8 r[]={1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};memcpy(p+o+2,r,l<20?l:20);if(!R(4))p[o+2+R(20)]=rn();}if(id==0&&R(2))for(u32 i=0;i<l;i++)p[o+2+i]=32+R(90);o+=2+l;}return o;}
static u32 eth(u8*e,u32 max){u32 n=R(8)?14+R(200):R(max),i;if(n<14)n=14;for(i=0;i<n;i++)e[i]=rn();switch(R(6)){
 case 0:e[12]=0x88;e[13]=0x8E;if(n>18){e[15]=3;pbe16(e+16,(u16)(R(3)?n-18:rn()));e[18]=2;e[19]=R(2)?0:rn();e[20]=R(3)?0x8A:rn();if(n>113)pbe16(e+111,(u16)(R(3)?n-113:rn()));}break;
 case 1:case 2:e[12]=8;e[13]=0;if(n>40){e[14]=R(4)?0x45:rn();pbe16(e+16,(u16)(R(3)?n-14:rn()));e[23]=R(2)?17:1;if(R(2)){pbe16(e+34,67);pbe16(e+36,68);wr32(e+46,gXid);e[42]=2;}else{pbe16(e+34,53);pbe16(e+36,5353);e[42]=0x57;e[43]=0x53;}}break;
 case 3:e[12]=8;e[13]=6;break;} return n;}
static void arma(void){u32 len=0,ch,i;u8*d=F+4;memset(F,0xEE,sizeof F);
 switch(R(10)){
 case 0:ch=22;len=R(1700);for(i=0;i<len;i++)d[i]=rn();break;
 case 1:case 2:case 3:{ch=22;d[0]=1;d[1]=0x83;for(i=2;i<60;i++)d[i]=rn();u32 fl=36+ies(d+12+12+36,1500);len=12+12+fl;wr16(d+12+10,(u16)(R(6)?fl:rn()));if(!R(5)&&len>30)len-=R(30);break;}
 case 4:{static const u8 id[]={0x80,0x81,0x82,0xF5,0xB3,0x83};ch=22;d[0]=1;d[1]=id[R(6)];len=12+R(20);for(i=2;i<len;i++)d[i]=rn();if(d[1]==0x81&&R(50))d[1]=0x82;break;}
 case 5:case 6:case 7:{u32 num=1+(R(3)?0:R(6)),p=0;ch=24;for(u32 k=0;k<num&&p<1200;k++){u32 n;for(i=0;i<28;i++)d[p+i]=rn();u32 off=R(5)?28:R(256);n=eth(d+p+(off<28?28:off),p+off+400<1640?400:100);d[p]=R(8);d[p+1]=off;wr16(d+p+2,(u16)(R(8)?n:rn()));d[p+8]=R(6)?num:rn();p+=(off+n+35)&~7u;}len=p>1676?1676:p;if(!R(6))len=R(1700);break;}
 default:{ch=17;len=1+R(R(3)?60:1676);for(i=0;i<len;i++)d[i]=rn();static const u8 t[]={4,4,2,3,9};d[0]=t[R(5)];if(d[0]==4){static const u8 v[]={0x0E,0x18,0x3E,2,0xFF,0x13};d[1]=v[R(6)];if(R(2)&&len>3)d[2]=len-3;}else if(d[0]==2&&R(2)&&len>5){d[3]=len-5;d[4]=(len-5)>>8;}}
 }
 wr32(F,(len<<7)|((ch-12)<<24));wr32(F+sizeof F-4,R(2)); Hay=1;nPk++;}
BOOL DeviceIoControl(HANDLE h,DWORD c,LPVOID in,DWORD il,LPVOID out,DWORD ol,DWORD*r,void*o){ static u8 v; for(DWORD i=0;in&&i<il;i++)v+=((u8*)in)[i]; *r=0;
 if(c==IOCTL_W_RXPOLL){u8*g=out; if(!Hay){wr32(g+20,1);*r=32;return 1;} Hay=0; wr32(g+20,0); memcpy(g+32,F,sizeof F); *r=ol; return 1;}
 if(c==IOCTL_W_CMD53){wr32((u8*)out+20,0);return 1;} return 1;}
int main(int ac,char**av){ u64 N=ac>1?strtoull(av[1],0,10):200000,i; if(ac>2)S^=strtoull(av[2],0,10)*0x9E3779B97F4A7C15ULL; u8 pmk[32]={1},ie[22]={48,20},sn[32]={3};
 QueryPerformanceFrequency(&gQf); gXid=0x11223344; gLogH=(HANDLE)8; gRadioBt=1; gBtTested=1; gBt=(HANDLE)8; gDhcpState=1; gMyIp[0]=10;
 for(i=0;i<N;i++){ if(!(i%64)){memcpy(gAp,"\2\2\2\2\2\2",6);wpa_init(&gWpa,pmk,gMac,gAp,ie,22,sn);gWpaOn=1;gWpaErr=0;gBridge=R(2);gDhcpState=1+R(4);gRxLogN=0;gBtLogN=0;gNetCount=R(3)?gNetCount:0;gScSwallow=0;gScWant=R(2);if(gTxtN>60000)gTxtN=0;}
  arma(); if(R(2))PumpAvail(); else WfPump(R(4)?0:F[5],3,R(2)); if(!(i%256)){WriteRedes();EstadoApp("X",gNetCount?&gNets[0]:0);NetFlush();} if(!R(20)){u8 e[1700];u32 n=R(1700);for(u32 k=0;k<n;k++)e[k]=rn();if(n>40&&R(2)){e[12]=8;e[13]=0;e[23]=17;}FixDhcp(e,n);SendData(e,n);} }
 printf("%llu paquetes, %u beacons, %u EAPOL, %u datos, %u BT: sin fallos\n",(unsigned long long)nPk,gFrames,gRxEapol,gRxData,gBtRx); return 0;}
