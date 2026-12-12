/* PSVIETHOA: doc/ghi bo nho tien trinh game, va tim base cua module.
 *
 * KHONG dung ptrace o day. mdbg_copyin cua SDK chet tu FW 8.20 tro len (may
 * nay 10.01), nen duong chinh la: di bang bang trang cua tien trinh dich tu
 * CR3 ra dia chi vat ly, roi ghi qua direct map cua kernel. Cach nay bo qua
 * luon quyen cua trang nen khong can mprotect, va khong phai dung game lai
 * mot nhip nao.
 *
 * Vi sao khong them ptrace lam phuong an du phong: pt_attach vao game dang
 * chay kstuff/APR la nguon treo may. PHU cung tu tat duong do ("DMAP-only
 * mode"). Ghi that bai thi bao loi, chu khong doi sang duong de treo.
 *
 * Luu y ve pham vi: ghi qua DMAP la ghi vao TRANG VAT LY, nen neu trang do
 * dang duoc chia se giua nhieu tien trinh thi ca nhung tien trinh kia cung
 * thay. Cheat chi nham vao eboot cua game — anh xa rieng cua tien trinh do —
 * nen trong thuc te khong rỉ. Dung ham nay de va vao .sprx dung chung thi se.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Doc len. Tra ve 0 neu duoc. */
int psvh_mem_read(pid_t pid, uintptr_t va, void *buf, size_t len);

/* Ghi xuong. Tra ve 0 neu duoc. */
int psvh_mem_write(pid_t pid, uintptr_t va, const void *buf, size_t len);

/* Base (mapbase) cua module dau tien co duong dan chua `substr`.
 * Tra ve 0 neu khong thay. Truyen "eboot.bin" de lay base cua game. */
uintptr_t psvh_module_base(pid_t pid, const char *substr);

/* Base cua module theo CHI SO handle trong danh sach dynlib (0 = eboot).
 * Dung cho truong <Section> cua file .shn. Tra ve 0 neu khong co. */
uintptr_t psvh_module_base_by_index(pid_t pid, int index);

/* Ly do that bai gan nhat cua psvh_mem_write, de hien len web. */
const char *psvh_mem_last_error(void);

#ifdef __cplusplus
}
#endif
