#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "radio_ini.h"
static char b[65536]; static unsigned L;
static void R(const char *d, const char *n) { char p[512]; FILE *f; snprintf(p, 512, "%s/%s", d, n); f = fopen(p, "rb"); L = 0; if (f) { L = fread(b, 1, sizeof b, f); fclose(f); } else printf("FALTA %s\n", p); }
static void H(const char *n, const unsigned char *o, unsigned l, int c) { unsigned long long h = 1469598103934665603ULL; unsigned i; for (i = 0; i < l; i++) h = (h ^ o[i]) * 1099511628211ULL; printf("%-10s %4u campos/bytes %3d  %016llx\n", n, l, c, h); }
int main(int c, char **v) {
  static unsigned char o[2048]; int k; const char *w[2] = { "wifi_board_config.ini", "wifi_board_config_aa.ini" }; int i;
  for (i = 0; i < 2; i++) { R(v[1], w[i]);
    memset(o,0,2048); k = RiLee(b,L,kRiW1,1,0,o,RI_S1); H(i?"Aa1":"Norm1",o,RI_S1,k);
    memset(o,0,2048); k = RiLee(b,L,kRiW2,2,0,o,RI_S2); H(i?"Aa2":"Norm2",o,RI_S2,k);
    memset(o,0,2048); k = RiLee(b,L,0,0,"rf_config",o,RI_S3); H(i?"Aa3":"Norm3",o,k,k); }
  R(v[2],"bt_configure_pskey.ini"); memset(o,0,2048); k = RiLee(b,L,kRiPs,0,0,o,RI_PS); H("Pskey",o,176,k);
  R(v[2],"bt_configure_rf.ini"); memset(o,0,2048); k = RiLee(b,L,kRiRf,0,0,o,RI_RF); H("RfPara",o,RI_RF,k);
  return 0; }
