/* PSVIETHOA: nhan dien ngon ngu o phia loader. */
#pragma once

#include "psvh_lang.h"

#define PSVH_LANG_CONFIG_FILE "/data/PSVIETHOA/config.ini"

/* Ma ngon ngu he thong PS5 (28 = tieng Viet), -1 neu khong doc duoc. */
int psvh_lang_sys_code(void);

/* Doc config.ini roi dat g_psvh_lang. Goi som nhat trong main(). */
void psvh_lang_init(void);

/* Dat lai g_psvh_lang tu noi dung config moi (khi web luu cau hinh). */
void psvh_lang_apply_ini(const char *ini_text);
