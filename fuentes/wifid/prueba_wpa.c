// Router simulado (y tramposo) contra wpa.c.   gcc -o p prueba_wpa.c wpa.c wcrypto.c
#include <stdio.h>
#include <string.h>
#include "wpa.h"
static u8 pmk[32],own[6]={2,1,1,1,1,1},aa[6]={2,2,2,2,2,2},sn[32],ie[22]={48,20,1,0,0,15,172,4}; static int mal;
static void es(const char*n,int ok){printf("%s %s\n",ok?"OK ":"MAL",n);mal+=!ok;}
static void ptk(const u8*an,u8*o){u8 d[76];memcpy(d,own,6);memcpy(d+6,aa,6);if(memcmp(sn,an,32)<0){memcpy(d+12,sn,32);memcpy(d+44,an,32);}else{memcpy(d+12,an,32);memcpy(d+44,sn,32);}wc_prf_sha1(pmk,32,"Pairwise key expansion",d,76,o,48);}
static void wrap(const u8*kek,const u8*p,u32 n,u8*c){u8 a[8],b[16];memset(a,0xA6,8);memcpy(c+8,p,8*n);for(int j=0;j<6;j++)for(u32 i=1;i<=n;i++){memcpy(b,a,8);memcpy(b+8,c+8*i,8);wc_aes_encrypt(kek,b,b);u32 t=n*j+i;memcpy(a,b,8);a[7]^=t;a[6]^=t>>8;memcpy(c+8*i,b+8,8);}memcpy(c,a,8);}
static u32 msg(u8*m,int info,int rep,const u8*an,const u8*k,const u8*gtk,int idx,int glen){u32 dl=0;memset(m,0,700);m[0]=2;m[1]=3;m[4]=2;m[5]=info>>8;m[6]=info;m[4+12]=rep;m[4+11]=rep>>8;if(an)memcpy(m+17,an,32);
 if(gtk){u8 p[96]={0};u32 n=0;memcpy(p,ie,22);n=22;p[n]=0xDD;p[n+1]=6+glen;p[n+2]=0;p[n+3]=15;p[n+4]=172;p[n+5]=1;p[n+6]=idx;memcpy(p+n+8,gtk,glen);n+=8+glen;if(n%8){p[n]=0xDD;n=(n+7)&~7;}wrap(k+16,p,n/8,m+99);dl=n+8;}
 m[97]=dl>>8;m[98]=dl;m[2]=(95+dl)>>8;m[3]=95+dl;if(info&0x100){u8 h[20];wc_hmac_sha1(k,16,m,99+dl,h);memcpy(m+81,h,16);}return 99+dl;}
static int micok(u8*o,u32 n,const u8*k){u8 a[16],h[20];memcpy(a,o+81,16);memset(o+81,0,16);wc_hmac_sha1(k,16,o,n,h);return !memcmp(a,h,16);}
#define M1 0x8A
#define M3 0x13CA
#define G1 0x1382
int main(void){WPA_SM s;u8 m[700],o[700],k[48],k2[48],an[32],bad[32],g1[16],g2[16],g3[32],z[48]={0};u32 ol,n;int r;
 for(int i=0;i<32;i++){pmk[i]=i*3;sn[i]=i^0x55;an[i]=i^0xA3;bad[i]=i^0x11;g3[i]=200-i;}for(int i=0;i<16;i++){g1[i]=i+1;g2[i]=i+77;}
 wpa_init(&s,pmk,own,aa,ie,22,sn);ptk(an,k);
 n=msg(m,M3,1,z,z,g1,1,16);r=wpa_rx_eapol(&s,m,n,o,&ol);es("mensaje 3 falso con clave en ceros, antes de empezar: rechazado",r<0&&!ol&&s.state==0);
 n=msg(m,M1,1,an,0,0,0,0);r=wpa_rx_eapol(&s,m,n,o,&ol);es("mensaje 1 -> contesta 2 firmado",r==WPA_SEND&&micok(o,ol,k)&&!memcmp(o+17,sn,32));
 n=msg(m,M1,2,bad,0,0,0,0);wpa_rx_eapol(&s,m,n,o,&ol);n=msg(m,M1,3,an,0,0,0,0);r=wpa_rx_eapol(&s,m,n,o,&ol);es("mensaje 1 repetido por el router: vuelve a contestar",r==WPA_SEND&&micok(o,ol,k));
 n=msg(m,M3,4,an,k,g1,1,16);m[150]^=1;r=wpa_rx_eapol(&s,m,n,o,&ol);es("mensaje 3 alterado: MIC malo",r==WPA_ERR_MIC);
 n=msg(m,M3,4,an,k,g1,1,16);r=wpa_rx_eapol(&s,m,n,o,&ol);es("mensaje 3 bueno: instala las dos claves",r==(WPA_SEND|WPA_INSTALL_PTK|WPA_INSTALL_GTK)&&micok(o,ol,k)&&!memcmp(s.ptk,k,48)&&!memcmp(s.gtk,g1,16)&&s.state==3);
 r=wpa_rx_eapol(&s,m,n,o,&ol);es("copia exacta del 3: se ignora",r==WPA_IGNORE&&!ol);
 n=msg(m,M3,5,an,k,g1,1,16);r=wpa_rx_eapol(&s,m,n,o,&ol);es("KRACK: 3 repetido con contador nuevo: contesta SIN reinstalar",r==WPA_SEND&&micok(o,ol,k));
 n=msg(m,M1,0x7fff,bad,0,0,0,0);wpa_rx_eapol(&s,m,n,o,&ol);es("mensaje 1 falso ya conectado: la clave buena sigue",!memcmp(s.ptk,k,48));
 n=msg(m,G1,6,0,k,g1,1,16);r=wpa_rx_eapol(&s,m,n,o,&ol);es("grupo repetido: contesta sin reinstalar",r==WPA_SEND);
 n=msg(m,G1,7,0,k,g2,2,16);r=wpa_rx_eapol(&s,m,n,o,&ol);es("clave de grupo nueva (tras el mensaje falso): la instala",r==(WPA_SEND|WPA_INSTALL_GTK)&&!memcmp(s.gtk,g2,16)&&s.gtk_idx==2&&micok(o,ol,k));
 n=msg(m,G1,8,0,k,g3,1,32);r=wpa_rx_eapol(&s,m,n,o,&ol);es("clave de grupo TKIP (32)",r==(WPA_SEND|WPA_INSTALL_GTK)&&s.gtk_len==32);
 n=msg(m,G1,9,0,k,g3,1,8);r=wpa_rx_eapol(&s,m,n,o,&ol);es("clave de grupo de largo raro: rechazada",r<0&&s.gtk_len==32);
 ptk(bad,k2);n=msg(m,M1,10,bad,0,0,0,0);wpa_rx_eapol(&s,m,n,o,&ol);n=msg(m,M3,11,bad,k2,g1,1,16);r=wpa_rx_eapol(&s,m,n,o,&ol);es("el router renueva todo de verdad: instala la nueva",r==(WPA_SEND|WPA_INSTALL_PTK|WPA_INSTALL_GTK)&&!memcmp(s.ptk,k2,48));
 puts(mal?"FALLA":"TODO BIEN");return mal;}
