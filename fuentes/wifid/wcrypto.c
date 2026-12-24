/*
  WINSOC - cripto minima para WPA2-PSK (sin librerias): SHA-1, HMAC-SHA1, PBKDF2,
  PRF-SHA1 de 802.11i, AES-128 y AES key unwrap (RFC 3394).
  Escrito desde las especificaciones (FIPS 180-1, RFC 2104, RFC 2898, IEEE 802.11i, FIPS 197, RFC 3394).
*/
#include "wcrypto.h"

static void wc_cpy(u8 *d, const u8 *s, u32 n) { while (n--) *d++ = *s++; }
static void wc_set(u8 *d, u8 v, u32 n) { while (n--) *d++ = v; }

/* ---------------- SHA-1 ---------------- */
#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
static void sha1_block(u32 h[5], const u8 *p)
{
    u32 w[80], a, b, c, d, e, t; int i;
    for (i = 0; i < 16; i++) w[i] = ((u32)p[4*i] << 24) | ((u32)p[4*i+1] << 16) | ((u32)p[4*i+2] << 8) | p[4*i+3];
    for (i = 16; i < 80; i++) w[i] = ROL(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4];
    for (i = 0; i < 80; i++) {
        u32 f, k;
        if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else             { f = b ^ c ^ d;                   k = 0xCA62C1D6; }
        t = ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = ROL(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

/* SHA-1 de varios pedazos seguidos */
void wc_sha1_v(int n, const u8 *addr[], const u32 len[], u8 out[20])
{
    u32 h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    u8 blk[64]; u32 used = 0, i, j; u64 total = 0;
    for (i = 0; i < (u32)n; i++) {
        for (j = 0; j < len[i]; j++) {
            blk[used++] = addr[i][j];
            if (used == 64) { sha1_block(h, blk); used = 0; }
        }
        total += len[i];
    }
    blk[used++] = 0x80;
    if (used > 56) { wc_set(blk + used, 0, 64 - used); sha1_block(h, blk); used = 0; }
    wc_set(blk + used, 0, 56 - used);
    total *= 8;
    for (i = 0; i < 8; i++) blk[56 + i] = (u8)(total >> (56 - 8 * i));
    sha1_block(h, blk);
    for (i = 0; i < 5; i++) { out[4*i] = (u8)(h[i] >> 24); out[4*i+1] = (u8)(h[i] >> 16); out[4*i+2] = (u8)(h[i] >> 8); out[4*i+3] = (u8)h[i]; }
}

/* ---------------- HMAC-SHA1 ---------------- */
void wc_hmac_sha1_v(const u8 *key, u32 klen, int n, const u8 *addr[], const u32 len[], u8 mac[20])
{
    u8 k[64], pad[64], ih[20], kh[20];
    const u8 *a[8]; u32 l[8]; int i;
    if (klen > 64) { const u8 *ka[1] = { key }; u32 kl[1] = { klen }; wc_sha1_v(1, ka, kl, kh); key = kh; klen = 20; }
    wc_set(k, 0, 64); wc_cpy(k, key, klen);
    for (i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
    a[0] = pad; l[0] = 64;
    for (i = 0; i < n && i < 7; i++) { a[i + 1] = addr[i]; l[i + 1] = len[i]; }
    wc_sha1_v(n + 1, a, l, ih);
    for (i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5C;
    a[0] = pad; l[0] = 64; a[1] = ih; l[1] = 20;
    wc_sha1_v(2, a, l, mac);
}
void wc_hmac_sha1(const u8 *key, u32 klen, const u8 *data, u32 dlen, u8 mac[20])
{
    const u8 *a[1] = { data }; u32 l[1] = { dlen };
    wc_hmac_sha1_v(key, klen, 1, a, l, mac);
}

/* ---------------- PBKDF2-SHA1: PSK = PBKDF2(clave, SSID, 4096, 32) ---------------- */
void wc_pbkdf2_sha1(const u8 *pass, u32 plen, const u8 *salt, u32 slen, u32 iter, u8 *out, u32 olen)
{
    u32 blk = 1, i, j, k;
    while (olen) {
        u8 cnt[4] = { (u8)(blk >> 24), (u8)(blk >> 16), (u8)(blk >> 8), (u8)blk };
        u8 u[20], t[20];
        const u8 *a[2] = { salt, cnt }; u32 l[2] = { slen, 4 };
        wc_hmac_sha1_v(pass, plen, 2, a, l, u);
        wc_cpy(t, u, 20);
        for (i = 1; i < iter; i++) {
            wc_hmac_sha1(pass, plen, u, 20, u);
            for (j = 0; j < 20; j++) t[j] ^= u[j];
        }
        k = olen < 20 ? olen : 20;
        wc_cpy(out, t, k);
        out += k; olen -= k; blk++;
    }
}

/* ---------------- PRF-SHA1 de 802.11i ---------------- */
void wc_prf_sha1(const u8 *key, u32 klen, const char *label, const u8 *data, u32 dlen, u8 *out, u32 olen)
{
    u8 cnt = 0, h[20], zero = 0; u32 lablen = 0, k;
    while (label[lablen]) lablen++;
    while (olen) {
        const u8 *a[4] = { (const u8 *)label, &zero, data, &cnt };
        u32 l[4] = { lablen, 1, dlen, 1 };
        wc_hmac_sha1_v(key, klen, 4, a, l, h);
        k = olen < 20 ? olen : 20;
        wc_cpy(out, h, k);
        out += k; olen -= k; cnt++;
    }
}

/* ---------------- AES-128 ---------------- */
static const u8 sbox[256] = {
0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16 };
static u8 isbox[256];
static int isbox_ok;
static u8 xt(u8 x) { return (u8)((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }
static u8 gmul(u8 a, u8 b) { u8 r = 0; while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; } return r; }
static void aes_expand(const u8 key[16], u8 rk[176])
{
    u8 rcon = 1; int i;
    wc_cpy(rk, key, 16);
    for (i = 16; i < 176; i += 4) {
        u8 t[4] = { rk[i-4], rk[i-3], rk[i-2], rk[i-1] };
        if (i % 16 == 0) {
            u8 x = t[0]; t[0] = sbox[t[1]] ^ rcon; t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[x];
            rcon = xt(rcon);
        }
        rk[i] = rk[i-16] ^ t[0]; rk[i+1] = rk[i-15] ^ t[1]; rk[i+2] = rk[i-14] ^ t[2]; rk[i+3] = rk[i-13] ^ t[3];
    }
}
void wc_aes_encrypt(const u8 key[16], const u8 in[16], u8 out[16])
{
    u8 rk[176], s[16], t[16]; int r, i, c;
    aes_expand(key, rk);
    for (i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
    for (r = 1; r <= 10; r++) {
        for (i = 0; i < 16; i++) t[i] = sbox[s[i]];
        for (c = 0; c < 4; c++) for (i = 0; i < 4; i++) s[4*c+i] = t[(4*(c+i) + i) % 16];   /* ShiftRows */
        if (r != 10) for (c = 0; c < 4; c++) {
            u8 a0 = s[4*c], a1 = s[4*c+1], a2 = s[4*c+2], a3 = s[4*c+3];
            s[4*c]   = xt(a0) ^ (xt(a1) ^ a1) ^ a2 ^ a3;
            s[4*c+1] = a0 ^ xt(a1) ^ (xt(a2) ^ a2) ^ a3;
            s[4*c+2] = a0 ^ a1 ^ xt(a2) ^ (xt(a3) ^ a3);
            s[4*c+3] = (xt(a0) ^ a0) ^ a1 ^ a2 ^ xt(a3);
        }
        for (i = 0; i < 16; i++) s[i] ^= rk[16*r + i];
    }
    wc_cpy(out, s, 16);
}
void wc_aes_decrypt(const u8 key[16], const u8 in[16], u8 out[16])
{
    u8 rk[176], s[16], t[16]; int r, i, c;
    if (!isbox_ok) { for (i = 0; i < 256; i++) isbox[sbox[i]] = (u8)i; isbox_ok = 1; }
    aes_expand(key, rk);
    for (i = 0; i < 16; i++) s[i] = in[i] ^ rk[160 + i];
    for (r = 9; r >= 0; r--) {
        for (c = 0; c < 4; c++) for (i = 0; i < 4; i++) t[(4*(c+i) + i) % 16] = s[4*c+i];   /* InvShiftRows */
        for (i = 0; i < 16; i++) s[i] = isbox[t[i]] ^ rk[16*r + i];
        if (r != 0) for (c = 0; c < 4; c++) {
            u8 a0 = s[4*c], a1 = s[4*c+1], a2 = s[4*c+2], a3 = s[4*c+3];
            s[4*c]   = gmul(a0,14) ^ gmul(a1,11) ^ gmul(a2,13) ^ gmul(a3,9);
            s[4*c+1] = gmul(a0,9)  ^ gmul(a1,14) ^ gmul(a2,11) ^ gmul(a3,13);
            s[4*c+2] = gmul(a0,13) ^ gmul(a1,9)  ^ gmul(a2,14) ^ gmul(a3,11);
            s[4*c+3] = gmul(a0,11) ^ gmul(a1,13) ^ gmul(a2,9)  ^ gmul(a3,14);
        }
    }
    wc_cpy(out, s, 16);
}

/* ---------------- AES key unwrap (RFC 3394): n bloques de 64 bits ---------------- */
int wc_aes_unwrap(const u8 kek[16], const u8 *cipher, u32 clen, u8 *plain)
{
    u8 a[8], b[16]; u32 n = clen / 8 - 1, i; int j;
    if (clen < 24 || (clen % 8)) return -1;
    wc_cpy(a, cipher, 8);
    wc_cpy(plain, cipher + 8, 8 * n);
    for (j = 5; j >= 0; j--) {
        for (i = n; i >= 1; i--) {
            u32 t = n * (u32)j + i;
            wc_cpy(b, a, 8);
            b[7] ^= (u8)t; b[6] ^= (u8)(t >> 8); b[5] ^= (u8)(t >> 16); b[4] ^= (u8)(t >> 24);
            wc_cpy(b + 8, plain + 8 * (i - 1), 8);
            wc_aes_decrypt(kek, b, b);
            wc_cpy(a, b, 8);
            wc_cpy(plain + 8 * (i - 1), b + 8, 8);
        }
    }
    for (i = 0; i < 8; i++) if (a[i] != 0xA6) return -2;
    return 0;
}
