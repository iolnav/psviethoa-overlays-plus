#pragma once

#include <stddef.h>

/* Tao tile "PSVIETHOA OSD" ngoai man hinh chinh (muc Da phuong tien).
 * Tra ve 0 khi dang ky xong, 1 khi da ghi file nhung dang ky bao loi,
 * -1 khi that bai han. `message` nhan mot dong de ghi log. */
int psvh_tile_install(char *message, size_t message_size);

/* Cung cach, cho mot tile khac (vd. PSVIETHOA Thuyet Minh). */
int psvh_tile_install_custom(const char *title_id, const unsigned char *icon,
                             unsigned icon_len, const unsigned char *param,
                             unsigned param_len, char *message,
                             size_t message_size);

/* Ghi logo PSVIETHOA (cung anh voi icon cua tile / trang web) ra `path` de
 * thong bao he thong hien no lam icon. Da co va dung kich thuoc thi bo qua.
 * Tra ve 0 khi file san sang. */
int psvh_logo_install(const char *path);
