/* PSVIETHOA: xem psvh_crypto.h. AES o day la ban rut gon cua tiny-AES-c
 * (kokke, public domain) — chi giu phan GIAI MA, vi file cheat chi can doc. */
#include "psvh_crypto.h"

#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- base64 -- */

static int b64_val(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

long psvh_base64_decode(const char *in, size_t in_len, uint8_t *out,
                        size_t out_cap) {
  if (!in || !out) return -1;

  uint32_t acc = 0;
  int bits = 0;
  size_t written = 0;

  for (size_t i = 0; i < in_len; i++) {
    unsigned char c = (unsigned char)in[i];
    if (c == '=') break;
    /* Khoang trang, xuong dong, BOM va rac khac: bo qua chu khong bao loi —
     * file cheat tai ve tu cac nguon khac nhau hay bi them \r\n. */
    int v = b64_val(c);
    if (v < 0) continue;

    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (written >= out_cap) return -1;
      out[written++] = (uint8_t)((acc >> bits) & 0xff);
    }
  }
  return (long)written;
}

/* ------------------------------------------------------------------- AES -- */

#define AES_NB 4  /* so cot cua state */
#define AES_NK 8  /* 256 bit = 8 word */
#define AES_NR 14 /* so vong cho AES-256 */

typedef uint8_t aes_state_t[4][4];

static const uint8_t k_sbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b,
    0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0,
    0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26,
    0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2,
    0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0,
    0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed,
    0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f,
    0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5,
    0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec,
    0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14,
    0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c,
    0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d,
    0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f,
    0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e,
    0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11,
    0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f,
    0xb0, 0x54, 0xbb, 0x16};

static const uint8_t k_rsbox[256] = {
    0x52, 0x09, 0x6a, 0xd5, 0x30, 0x36, 0xa5, 0x38, 0xbf, 0x40, 0xa3, 0x9e,
    0x81, 0xf3, 0xd7, 0xfb, 0x7c, 0xe3, 0x39, 0x82, 0x9b, 0x2f, 0xff, 0x87,
    0x34, 0x8e, 0x43, 0x44, 0xc4, 0xde, 0xe9, 0xcb, 0x54, 0x7b, 0x94, 0x32,
    0xa6, 0xc2, 0x23, 0x3d, 0xee, 0x4c, 0x95, 0x0b, 0x42, 0xfa, 0xc3, 0x4e,
    0x08, 0x2e, 0xa1, 0x66, 0x28, 0xd9, 0x24, 0xb2, 0x76, 0x5b, 0xa2, 0x49,
    0x6d, 0x8b, 0xd1, 0x25, 0x72, 0xf8, 0xf6, 0x64, 0x86, 0x68, 0x98, 0x16,
    0xd4, 0xa4, 0x5c, 0xcc, 0x5d, 0x65, 0xb6, 0x92, 0x6c, 0x70, 0x48, 0x50,
    0xfd, 0xed, 0xb9, 0xda, 0x5e, 0x15, 0x46, 0x57, 0xa7, 0x8d, 0x9d, 0x84,
    0x90, 0xd8, 0xab, 0x00, 0x8c, 0xbc, 0xd3, 0x0a, 0xf7, 0xe4, 0x58, 0x05,
    0xb8, 0xb3, 0x45, 0x06, 0xd0, 0x2c, 0x1e, 0x8f, 0xca, 0x3f, 0x0f, 0x02,
    0xc1, 0xaf, 0xbd, 0x03, 0x01, 0x13, 0x8a, 0x6b, 0x3a, 0x91, 0x11, 0x41,
    0x4f, 0x67, 0xdc, 0xea, 0x97, 0xf2, 0xcf, 0xce, 0xf0, 0xb4, 0xe6, 0x73,
    0x96, 0xac, 0x74, 0x22, 0xe7, 0xad, 0x35, 0x85, 0xe2, 0xf9, 0x37, 0xe8,
    0x1c, 0x75, 0xdf, 0x6e, 0x47, 0xf1, 0x1a, 0x71, 0x1d, 0x29, 0xc5, 0x89,
    0x6f, 0xb7, 0x62, 0x0e, 0xaa, 0x18, 0xbe, 0x1b, 0xfc, 0x56, 0x3e, 0x4b,
    0xc6, 0xd2, 0x79, 0x20, 0x9a, 0xdb, 0xc0, 0xfe, 0x78, 0xcd, 0x5a, 0xf4,
    0x1f, 0xdd, 0xa8, 0x33, 0x88, 0x07, 0xc7, 0x31, 0xb1, 0x12, 0x10, 0x59,
    0x27, 0x80, 0xec, 0x5f, 0x60, 0x51, 0x7f, 0xa9, 0x19, 0xb5, 0x4a, 0x0d,
    0x2d, 0xe5, 0x7a, 0x9f, 0x93, 0xc9, 0x9c, 0xef, 0xa0, 0xe0, 0x3b, 0x4d,
    0xae, 0x2a, 0xf5, 0xb0, 0xc8, 0xeb, 0xbb, 0x3c, 0x83, 0x53, 0x99, 0x61,
    0x17, 0x2b, 0x04, 0x7e, 0xba, 0x77, 0xd6, 0x26, 0xe1, 0x69, 0x14, 0x63,
    0x55, 0x21, 0x0c, 0x7d};

static const uint8_t k_rcon[11] = {0x8d, 0x01, 0x02, 0x04, 0x08, 0x10,
                                   0x20, 0x40, 0x80, 0x1b, 0x36};

static void key_expansion(uint8_t *round_key, const uint8_t *key) {
  unsigned i, j, k;
  uint8_t tmp[4];

  for (i = 0; i < AES_NK; ++i) {
    round_key[i * 4 + 0] = key[i * 4 + 0];
    round_key[i * 4 + 1] = key[i * 4 + 1];
    round_key[i * 4 + 2] = key[i * 4 + 2];
    round_key[i * 4 + 3] = key[i * 4 + 3];
  }

  for (i = AES_NK; i < AES_NB * (AES_NR + 1); ++i) {
    k = (i - 1) * 4;
    tmp[0] = round_key[k + 0];
    tmp[1] = round_key[k + 1];
    tmp[2] = round_key[k + 2];
    tmp[3] = round_key[k + 3];

    if (i % AES_NK == 0) {
      /* RotWord */
      uint8_t t = tmp[0];
      tmp[0] = tmp[1];
      tmp[1] = tmp[2];
      tmp[2] = tmp[3];
      tmp[3] = t;
      /* SubWord */
      tmp[0] = k_sbox[tmp[0]];
      tmp[1] = k_sbox[tmp[1]];
      tmp[2] = k_sbox[tmp[2]];
      tmp[3] = k_sbox[tmp[3]];
      tmp[0] ^= k_rcon[i / AES_NK];
    } else if (i % AES_NK == 4) {
      /* Rieng AES-256 co buoc SubWord them o giua — thieu la giai ma ra rac. */
      tmp[0] = k_sbox[tmp[0]];
      tmp[1] = k_sbox[tmp[1]];
      tmp[2] = k_sbox[tmp[2]];
      tmp[3] = k_sbox[tmp[3]];
    }

    j = i * 4;
    k = (i - AES_NK) * 4;
    round_key[j + 0] = round_key[k + 0] ^ tmp[0];
    round_key[j + 1] = round_key[k + 1] ^ tmp[1];
    round_key[j + 2] = round_key[k + 2] ^ tmp[2];
    round_key[j + 3] = round_key[k + 3] ^ tmp[3];
  }
}

static void add_round_key(unsigned round, aes_state_t *state,
                          const uint8_t *round_key) {
  for (unsigned i = 0; i < 4; ++i)
    for (unsigned j = 0; j < 4; ++j)
      (*state)[i][j] ^= round_key[round * AES_NB * 4 + i * AES_NB + j];
}

static void inv_sub_bytes(aes_state_t *state) {
  for (unsigned i = 0; i < 4; ++i)
    for (unsigned j = 0; j < 4; ++j)
      (*state)[j][i] = k_rsbox[(*state)[j][i]];
}

static void inv_shift_rows(aes_state_t *state) {
  uint8_t t;

  /* hang 1 dich phai 1 */
  t = (*state)[3][1];
  (*state)[3][1] = (*state)[2][1];
  (*state)[2][1] = (*state)[1][1];
  (*state)[1][1] = (*state)[0][1];
  (*state)[0][1] = t;

  /* hang 2 dich phai 2 */
  t = (*state)[0][2];
  (*state)[0][2] = (*state)[2][2];
  (*state)[2][2] = t;
  t = (*state)[1][2];
  (*state)[1][2] = (*state)[3][2];
  (*state)[3][2] = t;

  /* hang 3 dich phai 3 */
  t = (*state)[0][3];
  (*state)[0][3] = (*state)[1][3];
  (*state)[1][3] = (*state)[2][3];
  (*state)[2][3] = (*state)[3][3];
  (*state)[3][3] = t;
}

static uint8_t xtime(uint8_t x) {
  return (uint8_t)((x << 1) ^ (((x >> 7) & 1) * 0x1b));
}

static uint8_t gmul(uint8_t x, uint8_t y) {
  uint8_t r = 0;
  for (int i = 0; i < 8; i++) {
    if (y & 1) r ^= x;
    x = xtime(x);
    y >>= 1;
  }
  return r;
}

static void inv_mix_columns(aes_state_t *state) {
  for (unsigned i = 0; i < 4; ++i) {
    uint8_t a = (*state)[i][0], b = (*state)[i][1];
    uint8_t c = (*state)[i][2], d = (*state)[i][3];

    (*state)[i][0] = (uint8_t)(gmul(a, 0x0e) ^ gmul(b, 0x0b) ^ gmul(c, 0x0d) ^
                               gmul(d, 0x09));
    (*state)[i][1] = (uint8_t)(gmul(a, 0x09) ^ gmul(b, 0x0e) ^ gmul(c, 0x0b) ^
                               gmul(d, 0x0d));
    (*state)[i][2] = (uint8_t)(gmul(a, 0x0d) ^ gmul(b, 0x09) ^ gmul(c, 0x0e) ^
                               gmul(d, 0x0b));
    (*state)[i][3] = (uint8_t)(gmul(a, 0x0b) ^ gmul(b, 0x0d) ^ gmul(c, 0x09) ^
                               gmul(d, 0x0e));
  }
}

static void inv_cipher(aes_state_t *state, const uint8_t *round_key) {
  add_round_key(AES_NR, state, round_key);
  for (unsigned round = AES_NR - 1;; --round) {
    inv_shift_rows(state);
    inv_sub_bytes(state);
    add_round_key(round, state, round_key);
    if (round == 0) break;
    inv_mix_columns(state);
  }
}

void psvh_aes256_cbc_decrypt(const uint8_t key[32], const uint8_t iv[16],
                             uint8_t *data, size_t len) {
  uint8_t round_key[AES_NB * 4 * (AES_NR + 1)];
  uint8_t prev[16], cur[16];

  if (!key || !iv || !data || (len % 16) != 0) return;

  key_expansion(round_key, key);
  memcpy(prev, iv, 16);

  for (size_t off = 0; off < len; off += 16) {
    /* Giu lai ban ma TRUOC khi giai, no la "prev" cua block sau. */
    memcpy(cur, data + off, 16);
    inv_cipher((aes_state_t *)(data + off), round_key);
    for (int i = 0; i < 16; i++) data[off + i] ^= prev[i];
    memcpy(prev, cur, 16);
  }
}

/* ------------------------------------------------------------------- mc4 -- */

/* 32 byte ASCII, KHONG phai hex (co chu 'l'). */
static const uint8_t k_mc4_key[32] = {'3', '0', '4', 'c', '6', '5', '2', '8',
                                      'f', '6', '5', '9', 'c', '7', '6', '6',
                                      '1', '1', '0', '2', '3', '9', 'a', '5',
                                      '1', 'c', 'l', '5', 'd', 'd', '9', 'c'};

static const uint8_t k_mc4_iv[16] = {'u', '@', '}', 'k', 'z', 'W', '2', 'u',
                                     '[', 'u', '(', '8', 'D', 'W', 'a', 'r'};

char *psvh_mc4_to_xml(const char *cipher_text, size_t cipher_len,
                      size_t *out_len) {
  if (out_len) *out_len = 0;
  if (!cipher_text || cipher_len < 16) return NULL;

  /* 3/4 dau vao la du, cong them cho NUL. */
  size_t cap = cipher_len / 4 * 3 + 8;
  uint8_t *buf = malloc(cap + 1);
  if (!buf) return NULL;

  long n = psvh_base64_decode(cipher_text, cipher_len, buf, cap);
  if (n < 16 || (n % 16) != 0) {
    free(buf);
    return NULL;
  }

  psvh_aes256_cbc_decrypt(k_mc4_key, k_mc4_iv, buf, (size_t)n);

  /* Bo padding PKCS#7 — nhung chi khi no HOP LE. Vai file ngoai kia khong
   * padding chuan, luc do giu nguyen con hon cat mat du lieu. */
  size_t len = (size_t)n;
  uint8_t pad = buf[len - 1];
  if (pad >= 1 && pad <= 16 && (size_t)pad <= len) {
    int ok = 1;
    for (size_t i = 0; i < pad; i++)
      if (buf[len - 1 - i] != pad) {
        ok = 0;
        break;
      }
    if (ok) len -= pad;
  }

  /* Bo BOM UTF-8 o dau neu co: trinh phan tich XML cua minh tim '<'. */
  size_t start = 0;
  if (len >= 3 && buf[0] == 0xef && buf[1] == 0xbb && buf[2] == 0xbf) start = 3;
  while (start < len && buf[start] != '<') start++;

  if (start >= len) {
    free(buf);
    return NULL;
  }

  size_t text_len = len - start;
  memmove(buf, buf + start, text_len);
  buf[text_len] = '\0';

  if (out_len) *out_len = text_len;
  return (char *)buf;
}
