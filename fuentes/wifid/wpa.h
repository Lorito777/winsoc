#ifndef WPA_H
#define WPA_H
#include "wcrypto.h"
typedef struct {
    u8  pmk[32], own[6], aa[6], snonce[32], anonce[32], ptk[48];
    u8  rsnie[64]; u32 rsnie_len;
    u8  replay[8]; int replay_ok;
    u8  gtk[32]; u32 gtk_len; u32 gtk_idx; u8 rsc[8];
    u8  tptk[48], tanonce[32]; int tptk_ok;      /* provisional: sale del mensaje 1, que viene sin firmar */
    int state;
} WPA_SM;
#define WPA_IGNORE        0
#define WPA_SEND          1
#define WPA_INSTALL_PTK   2
#define WPA_INSTALL_GTK   4
#define WPA_ERR_FORMAT   -1
#define WPA_ERR_VERSION  -2
#define WPA_ERR_REPLAY   -3
#define WPA_ERR_MIC      -4
#define WPA_ERR_DECRYPT  -5
void wpa_init(WPA_SM *sm, const u8 pmk[32], const u8 own[6], const u8 aa[6], const u8 *rsnie, u32 rsnie_len, const u8 snonce[32]);
int  wpa_rx_eapol(WPA_SM *sm, const u8 *eapol, u32 len, u8 *out, u32 *outlen);
#endif
