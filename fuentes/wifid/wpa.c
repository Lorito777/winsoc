/*
  WINSOC - suplicante WPA2-PSK minimo (4-way handshake + group key handshake).
  Solo RSN (WPA2), AKM PSK (00-0F-AC:2), unicast CCMP, grupo CCMP o TKIP.
  IEEE 802.11-2016 12.7.6 / 12.7.7. Sin dependencias del sistema.
*/
#include "wpa.h"

static void w_cpy(u8 *d, const u8 *s, u32 n) { while (n--) *d++ = *s++; }
static void w_set(u8 *d, u8 v, u32 n) { while (n--) *d++ = v; }
static int  w_cmp(const u8 *a, const u8 *b, u32 n) { while (n--) { if (*a != *b) return *a - *b; a++; b++; } return 0; }

#define KI_VER       0x0007
#define KI_PAIRWISE  0x0008
#define KI_INSTALL   0x0040
#define KI_ACK       0x0080
#define KI_MIC       0x0100
#define KI_SECURE    0x0200
#define KI_ENCDATA   0x1000

#define OFF_INFO   1
#define OFF_KLEN   3
#define OFF_REPLAY 5
#define OFF_NONCE  13
#define OFF_IV     45
#define OFF_RSC    61
#define OFF_MIC    77
#define OFF_DLEN   93
#define OFF_DATA   95

void wpa_init(WPA_SM *sm, const u8 pmk[32], const u8 own[6], const u8 aa[6], const u8 *rsnie, u32 rsnie_len, const u8 snonce[32])
{
    w_set((u8 *)sm, 0, sizeof(*sm));
    w_cpy(sm->pmk, pmk, 32); w_cpy(sm->own, own, 6); w_cpy(sm->aa, aa, 6);
    if (rsnie_len > sizeof(sm->rsnie)) rsnie_len = sizeof(sm->rsnie);
    w_cpy(sm->rsnie, rsnie, rsnie_len); sm->rsnie_len = rsnie_len;
    w_cpy(sm->snonce, snonce, 32);
}

static void calc_mic(const u8 kck[16], u8 *eapol, u32 len, u8 out[16])
{
    u8 m[20];
    w_set(eapol + 4 + OFF_MIC, 0, 16);
    wc_hmac_sha1(kck, 16, eapol, len, m);
    w_cpy(out, m, 16);
}

static void derive_ptk(WPA_SM *sm)          /* al PTK provisional */
{
    u8 d[76];
    if (w_cmp(sm->own, sm->aa, 6) < 0) { w_cpy(d, sm->own, 6); w_cpy(d + 6, sm->aa, 6); }
    else                               { w_cpy(d, sm->aa, 6);  w_cpy(d + 6, sm->own, 6); }
    if (w_cmp(sm->snonce, sm->tanonce, 32) < 0) { w_cpy(d + 12, sm->snonce, 32); w_cpy(d + 44, sm->tanonce, 32); }
    else                                        { w_cpy(d + 12, sm->tanonce, 32); w_cpy(d + 44, sm->snonce, 32); }
    wc_prf_sha1(sm->pmk, 32, "Pairwise key expansion", d, 76, sm->tptk, 48);   /* KCK 16 | KEK 16 | TK 16 */
}

/* arma un EAPOL-Key de respuesta; devuelve el largo total (cabecera EAPOL incluida) */
static u32 build_reply(const u8 *kck, u8 ver, u16 info, const u8 replay[8], const u8 *nonce, const u8 *data, u32 dlen, u8 *out)
{
    u32 blen = OFF_DATA + dlen;
    w_set(out, 0, 4 + blen);
    out[0] = ver; out[1] = 3; out[2] = (u8)(blen >> 8); out[3] = (u8)blen;
    out[4] = 2;                                  /* descriptor RSN */
    out[4 + OFF_INFO] = (u8)(info >> 8); out[4 + OFF_INFO + 1] = (u8)info;
    w_cpy(out + 4 + OFF_REPLAY, replay, 8);
    if (nonce) w_cpy(out + 4 + OFF_NONCE, nonce, 32);
    out[4 + OFF_DLEN] = (u8)(dlen >> 8); out[4 + OFF_DLEN + 1] = (u8)dlen;
    if (dlen) w_cpy(out + 4 + OFF_DATA, data, dlen);
    calc_mic(kck, out, 4 + blen, out + 4 + OFF_MIC);
    return 4 + blen;
}

/* busca el KDE de GTK (dd len 00-0F-AC 01) en los datos descifrados. 1 = clave nueva, 0 = la misma que ya esta puesta, -1 = no hay.
 * La misma clave NO se vuelve a instalar: pondria en cero su contador y dejaria repetir tramas viejas (KRACK). */
static int parse_gtk(WPA_SM *sm, const u8 *kd, u32 n)
{
    u32 p = 0;
    while (p + 2 <= n) {
        u8 id = kd[p], l = kd[p + 1];
        if (id == 0xDD && l == 0) break;                         /* relleno */
        if (p + 2 + l > n) break;
        if (id == 0xDD && l >= 6 && kd[p+2] == 0x00 && kd[p+3] == 0x0F && kd[p+4] == 0xAC && kd[p+5] == 0x01) {
            u32 glen = l - 6;
            if (glen != 16 && glen != 32) return -1;             /* CCMP o TKIP */
            if (sm->gtk_len == glen && sm->gtk_idx == (u32)(kd[p + 6] & 3) && !w_cmp(sm->gtk, kd + p + 8, glen)) return 0;
            sm->gtk_idx = kd[p + 6] & 3;
            w_cpy(sm->gtk, kd + p + 8, glen);
            sm->gtk_len = glen;
            return 1;
        }
        p += 2 + l;
    }
    return -1;
}

static int decrypt_kd(const u8 *kek, u8 *body, u32 dlen, u8 *plain)
{
    if (dlen < 24 || dlen > 512 || (dlen % 8)) return -1;
    return wc_aes_unwrap(kek, body + OFF_DATA, dlen, plain) ? -1 : (int)(dlen - 8);
}

int wpa_rx_eapol(WPA_SM *sm, const u8 *in, u32 len, u8 *out, u32 *outlen)
{
    u8 buf[700], plain[520], mic[16];
    u8 *b; const u8 *k; u16 info; u32 blen, dlen; int r = 0, n, g;
    *outlen = 0;
    if (len < 4 + OFF_DATA || len > sizeof(buf)) return WPA_ERR_FORMAT;
    w_cpy(buf, in, len);
    if (buf[1] != 3) return WPA_IGNORE;                          /* no es EAPOL-Key */
    blen = ((u32)buf[2] << 8) | buf[3];
    if (blen + 4 > len || blen < OFF_DATA) return WPA_ERR_FORMAT;
    b = buf + 4;
    if (b[0] != 2) return WPA_ERR_FORMAT;                       /* solo RSN */
    info = (u16)((b[OFF_INFO] << 8) | b[OFF_INFO + 1]);
    dlen = ((u32)b[OFF_DLEN] << 8) | b[OFF_DLEN + 1];
    if (OFF_DATA + dlen > blen) return WPA_ERR_FORMAT;
    if ((info & KI_VER) != 2) return WPA_ERR_VERSION;           /* HMAC-SHA1 + AES (CCMP) */
    if (!(info & KI_ACK)) return WPA_IGNORE;
    /* contador anti-repeticion: debe crecer */
    if (sm->replay_ok && w_cmp(b + OFF_REPLAY, sm->replay, 8) <= 0) return WPA_IGNORE;      /* repetido: no es motivo para tumbar la conexion */

    if ((info & KI_PAIRWISE) && !(info & KI_MIC)) {
        /* ---- mensaje 1/4: viene sin firmar, cualquiera lo puede mandar. No toca ni la clave en uso ni el contador. ---- */
        w_cpy(sm->tanonce, b + OFF_NONCE, 32);
        derive_ptk(sm); sm->tptk_ok = 1;
        *outlen = build_reply(sm->tptk, buf[0], 2 | KI_PAIRWISE | KI_MIC, b + OFF_REPLAY, sm->snonce, sm->rsnie, sm->rsnie_len, out);
        if (sm->state < 1) sm->state = 1;
        return WPA_SEND;
    }
    if (!(info & KI_MIC)) return WPA_IGNORE;
    /* con que clave viene firmado: la provisional (mensaje 3 nuevo) o la que ya esta en uso (mensaje 3 repetido, clave de grupo) */
    if (info & KI_PAIRWISE) {
        if (sm->tptk_ok && !w_cmp(sm->tanonce, b + OFF_NONCE, 32)) k = sm->tptk;
        else if (sm->state == 3 && !w_cmp(sm->anonce, b + OFF_NONCE, 32)) k = sm->ptk;
        else return WPA_ERR_FORMAT;
    } else { if (sm->state < 3) return WPA_ERR_FORMAT; k = sm->ptk; }
    /* verificar MIC con el KCK */
    w_cpy(mic, b + OFF_MIC, 16);
    calc_mic(k, buf, 4 + blen, b + OFF_MIC);
    if (w_cmp(mic, b + OFF_MIC, 16)) return WPA_ERR_MIC;
    w_cpy(sm->replay, b + OFF_REPLAY, 8); sm->replay_ok = 1;

    if (info & KI_PAIRWISE) {
        /* ---- mensaje 3/4 ---- */
        if (!(info & KI_INSTALL) || !(info & KI_ENCDATA)) return WPA_ERR_FORMAT;
        n = decrypt_kd(k + 16, b, dlen, plain);
        if (n < 0) return WPA_ERR_DECRYPT;
        g = parse_gtk(sm, plain, (u32)n);
        if (g == 1) { r |= WPA_INSTALL_GTK; w_cpy(sm->rsc, b + OFF_RSC, 8); }
        *outlen = build_reply(k, buf[0], 2 | KI_PAIRWISE | KI_MIC | KI_SECURE, sm->replay, 0, 0, 0, out);
        if (k == sm->tptk) {
            if (sm->state != 3 || w_cmp(sm->ptk, sm->tptk, 48)) r |= WPA_INSTALL_PTK;      /* repetido: contestar, pero no reinstalar */
            w_cpy(sm->ptk, sm->tptk, 48); w_cpy(sm->anonce, sm->tanonce, 32);
            w_set(sm->tptk, 0, 48); sm->tptk_ok = 0;
        }
        sm->state = 3;
        w_set(plain, 0, sizeof(plain));
        return WPA_SEND | r;
    }
    /* ---- grupo 1/2 (cambio de clave de grupo) ---- */
    if (!(info & KI_ENCDATA)) return WPA_ERR_FORMAT;
    n = decrypt_kd(k + 16, b, dlen, plain);
    if (n < 0) return WPA_ERR_DECRYPT;
    g = parse_gtk(sm, plain, (u32)n);
    w_set(plain, 0, sizeof(plain));
    if (g < 0) return WPA_ERR_FORMAT;
    if (g == 1) { r |= WPA_INSTALL_GTK; w_cpy(sm->rsc, b + OFF_RSC, 8); }
    *outlen = build_reply(k, buf[0], 2 | KI_MIC | KI_SECURE, sm->replay, 0, 0, 0, out);
    return WPA_SEND | r;
}
