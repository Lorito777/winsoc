#ifndef WCRYPTO_H
#define WCRYPTO_H
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
void wc_sha1_v(int n, const u8 *addr[], const u32 len[], u8 out[20]);
void wc_hmac_sha1_v(const u8 *key, u32 klen, int n, const u8 *addr[], const u32 len[], u8 mac[20]);
void wc_hmac_sha1(const u8 *key, u32 klen, const u8 *data, u32 dlen, u8 mac[20]);
void wc_pbkdf2_sha1(const u8 *pass, u32 plen, const u8 *salt, u32 slen, u32 iter, u8 *out, u32 olen);
void wc_prf_sha1(const u8 *key, u32 klen, const char *label, const u8 *data, u32 dlen, u8 *out, u32 olen);
void wc_aes_encrypt(const u8 key[16], const u8 in[16], u8 out[16]);
void wc_aes_decrypt(const u8 key[16], const u8 in[16], u8 out[16]);
int  wc_aes_unwrap(const u8 kek[16], const u8 *cipher, u32 clen, u8 *plain);
#endif
