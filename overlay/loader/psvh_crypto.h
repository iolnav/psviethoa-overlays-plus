/* PSVIETHOA: base64 + AES-256-CBC (chi giai ma) cho file cheat .mc4.
 *
 * .mc4 = Base64( AES-256-CBC( XML .shn ) ) voi key/IV co dinh. Key do bucanero
 * tim ra, da kiem chung bang file that cua may: CHEAT GAEM/PPSA04264_01.005.000.mc4
 * giai ra dung XML <Trainer Game="Grand theft Auto V" ...>.
 *
 * Luu y cai bay: key la 32 BYTE ASCII, khong phai hex. Trong day co chu 'l'
 * (L thuong) nen ai nhin cung tuong la hex roi di unhex -> sai.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Giai base64. Bo qua khoang trang va xuong dong. Tra ve so byte, hoac -1.
 * out phai du cho; can 3/4 do dai dau vao. */
long psvh_base64_decode(const char *in, size_t in_len, uint8_t *out,
                        size_t out_cap);

/* AES-256-CBC giai ma tai cho. len phai la boi so cua 16. */
void psvh_aes256_cbc_decrypt(const uint8_t key[32], const uint8_t iv[16],
                             uint8_t *data, size_t len);

/* Giai ma mot file .mc4 thanh van ban XML .shn.
 * Tra ve bo nho malloc() da ket thuc bang NUL (nguoi goi phai free), hoac NULL.
 * *out_len nhan do dai khong tinh NUL. */
char *psvh_mc4_to_xml(const char *cipher_text, size_t cipher_len,
                      size_t *out_len);

#ifdef __cplusplus
}
#endif
