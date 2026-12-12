/* PSVIETHOA: chan DNS (tu nanoDNS) chay trong loader. Xem psvh_dns.c.
 * SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>

/* Goi SAU khi loader da tra authid ve. Tao dns.ini mac dinh neu chua co; bat
 * luong DNS neu dns.ini co enabled=1. */
void psvh_dns_init(void);
/* Doc lai dns.ini: bat / tat / ap cau hinh moi. */
void psvh_dns_reload(void);
int psvh_dns_read_ini(char *out, size_t out_size);
/* Ghi dns.ini (qua .tmp + rename) roi nap lai. */
int psvh_dns_write_ini(const char *text, size_t len);
int psvh_dns_status_json(char *out, size_t cap);
