#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <unistd.h>
#include <sched.h>
typedef unsigned char UCHAR,BOOLEAN; typedef uint32_t ULONG; typedef void*PVOID; typedef int NTSTATUS; typedef void VOID;
#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(s) ((s)>=0)
#define STATUS_SUCCESS 0
#define STATUS_BUFFER_TOO_SMALL -1
#define FIELD_OFFSET(t,f) ((ULONG)offsetof(t,f))
#define RtlCopyMemory memcpy
enum{HciPacketAclData=2,HciPacketEvent=4};
typedef struct{ULONG DataLen;UCHAR Type;UCHAR Data[1200];}BTHX_HCI_READ_WRITE_CONTEXT,*PBTHX_HCI_READ_WRITE_CONTEXT;
typedef struct R{BTHX_HCI_READ_WRITE_CONTEXT c;struct R*n;int tipo;}*WDFREQUEST; typedef struct{pthread_mutex_t m;WDFREQUEST h,t;}Q,*WDFQUEUE; typedef pthread_mutex_t*WDFSPINLOCK;
static void WdfSpinLockAcquire(WDFSPINLOCK l){pthread_mutex_lock(l);} static void WdfSpinLockRelease(WDFSPINLOCK l){pthread_mutex_unlock(l);}
static pthread_mutex_t L=PTHREAD_MUTEX_INITIALIZER; 
static void pon(WDFQUEUE q,WDFREQUEST r){pthread_mutex_lock(&q->m);r->n=0;if(q->t)q->t->n=r;else q->h=r;q->t=r;pthread_mutex_unlock(&q->m);}
static int WdfIoQueueRetrieveNextRequest(WDFQUEUE q,WDFREQUEST*r){pthread_mutex_lock(&q->m);*r=q->h;if(q->h){q->h=q->h->n;if(!q->h)q->t=0;}pthread_mutex_unlock(&q->m);return *r?0:-1;}
static int WdfRequestRetrieveOutputBuffer(WDFREQUEST r,size_t m,PVOID*o,size_t*c){*o=&r->c;*c=sizeof r->c;return 0;}
static void Completa(WDFREQUEST r); 
#define WdfRequestCompleteWithInformation(r,s,i) Completa(r)
#define WdfRequestComplete(r,s) Completa(r)
#define PKT_MAX 1100
#define NTX 64
#define NRX 64
typedef struct { ULONG Len; UCHAR B[PKT_MAX]; } PKT;   // B[0] = tipo H4

static WDFSPINLOCK gLock;
static PKT gTx[NTX]; static ULONG gTxR, gTxW;          // Windows -> chip
static PKT gRx[NRX]; static ULONG gRxR, gRxW;          // chip -> Windows (todo pasa por aqui, en orden)
static BOOLEAN gRxOcupado, gRxOtra;                    // solo un hilo reparte a la vez; los demas dejan dicho que falta otra vuelta

static Q qe={PTHREAD_MUTEX_INITIALIZER},qa={PTHREAD_MUTEX_INITIALIZER}; static WDFQUEUE gEvtQ=&qe,gAclQ=&qa; static void*gPdo=(void*)1; static WDFSPINLOCK gLockX;
static BOOLEAN Deliver(const UCHAR *p, ULONG len)
{
    WDFREQUEST r; NTSTATUS st; PBTHX_HCI_READ_WRITE_CONTEXT c; size_t cap; ULONG n = len - 1;
    WDFQUEUE q = (p[0] == HciPacketEvent) ? gEvtQ : (p[0] == HciPacketAclData) ? gAclQ : NULL;
    if (!gPdo) return TRUE;                              // no hay Bluetooth en Windows ahora: se bota
    if (!q) return TRUE;                                 // tipo raro: se bota
    if (!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(q, &r))) return FALSE;
    st = WdfRequestRetrieveOutputBuffer(r, FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data), (PVOID *)&c, &cap);
    if (NT_SUCCESS(st) && cap >= FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data) + n) {
        c->DataLen = n; c->Type = p[0]; RtlCopyMemory(c->Data, p + 1, n);
        WdfRequestCompleteWithInformation(r, STATUS_SUCCESS, FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data) + n);
    } else WdfRequestComplete(r, STATUS_BUFFER_TOO_SMALL);
    return TRUE;
}
// v1.0.0.5: antes dos hilos (lo que llega del chip y una lectura nueva de BthMini) podian repartir el mismo paquete y saltarse otro,
// o dejar un paquete esperando con la lectura ya puesta. Se completa SIN el candado: BthMini pide otra lectura en el mismo hilo.
static VOID FlushRx(void)
{
    BOOLEAN ok;
    WdfSpinLockAcquire(gLock);
    if (gRxOcupado) { gRxOtra = TRUE; WdfSpinLockRelease(gLock); return; }
    gRxOcupado = TRUE;
    do {
        gRxOtra = FALSE;
        while (gRxR != gRxW) {
            PKT *k = &gRx[gRxR % NRX];                   // nadie mas la mueve ni la pisa mientras gRxOcupado
            WdfSpinLockRelease(gLock);
            ok = Deliver(k->B, k->Len);
            WdfSpinLockAcquire(gLock);
            if (!ok) break;                              // la cabeza espera su lectura (mantiene el orden)
            if (gRxR != gRxW) gRxR++;                    // (por si se vacio la cola mientras tanto)
        }
    } while (gRxOtra);
    gRxOcupado = FALSE;
    WdfSpinLockRelease(gLock);
}


static volatile long rec,rep,des,meta; static volatile ULONG ult; static pthread_mutex_t V=PTHREAD_MUTEX_INITIALIZER; static volatile int fin; static int extra;
static WDFREQUEST libre[4096]; static int nl; static pthread_mutex_t LM=PTHREAD_MUTEX_INITIALIZER; static long N=400000;
static UCHAR *visto;
static void Completa(WDFREQUEST r){ ULONG n; memcpy(&n,r->c.Data,4); int t=r->tipo;
 if(n<(ULONG)N){ if(__atomic_exchange_n(&visto[n],1,5))__atomic_add_fetch(&rep,1,5); else __atomic_add_fetch(&rec,1,5);} else __atomic_add_fetch(&rep,1,5);
 if((n&7)<5){ pon(t==2?gAclQ:gEvtQ,r); FlushRx(); }          /* BthMini pide otra en el mismo hilo */
 else { pthread_mutex_lock(&LM); libre[nl++]=r; pthread_mutex_unlock(&LM);} }                     /* o desde otro hilo */
static void*Lector(void*a){ while(!fin){ WDFREQUEST r=0; pthread_mutex_lock(&LM); if(nl)r=libre[--nl]; pthread_mutex_unlock(&LM); if(r){pon(r->tipo==2?gAclQ:gEvtQ,r);FlushRx();} else sched_yield(); } return 0; }
static void RxChip(UCHAR*b,size_t l){ NTSTATUS st=0;
        if (NT_SUCCESS(st) && l <= PKT_MAX) {
            WdfSpinLockAcquire(gLock);
            if (gPdo && gRxW - gRxR < NRX) { PKT *k = &gRx[gRxW % NRX]; RtlCopyMemory(k->B, b, l); k->Len = (ULONG)l; gRxW++; }
            WdfSpinLockRelease(gLock);
            FlushRx();
        }
}
#include <signal.h>
static void boom(int s){ static const char t[]="SE ESTRELLA: pila agotada repartiendo sin fin\n"; write(1,t,sizeof t-1); printf("lee %u escribe %u\n",gRxR,gRxW); fflush(stdout); _exit(3);}
static char alt[65536];
int main(void){ stack_t ss={alt,0,sizeof alt}; sigaltstack(&ss,0); struct sigaction sa={0}; sa.sa_handler=boom; sa.sa_flags=SA_ONSTACK; sigaction(SIGSEGV,&sa,0); gLock=&L; visto=calloc(N,1); pthread_t h[2]; for(int i=0;i<8;i++){WDFREQUEST r=calloc(1,sizeof*r);r->tipo=i&1?2:4;pon(i&1?gAclQ:gEvtQ,r);} for(int i=0;i<2;i++)pthread_create(&h[i],0,Lector,0);
 long atasco=0; for(long i=0;i<N;i++){ UCHAR b[64]; b[0]=(i%3)?2:4; ULONG n=i; memcpy(b+1,&n,4); 
   for(;;){ int32_t d=(int32_t)(__atomic_load_n(&gRxW,5)-__atomic_load_n(&gRxR,5)); if(d<NRX/2)break; sched_yield(); if(++atasco>200000000L)break; } RxChip(b,64); if((int)(gRxW-gRxR)<0){printf("CONTADOR PASADO DE LARGO en el paquete %ld (lee %u, escribe %u)\n",i,gRxR,gRxW);fin=1;printf("repetidos %ld\n",rep);_exit(2);} }
 for(int i=0;i<2000&&rec+rep<N;i++)usleep(1000); long q=gRxW-gRxR; int espera=(gEvtQ->h!=0)+(gAclQ->h!=0); fin=1; 
 printf("entregados %ld de %ld, repetidos %ld, perdidos %ld, dormidos en cola %ld\n",rec,N,rep,N-rec,q); return rep||rec!=N; }
