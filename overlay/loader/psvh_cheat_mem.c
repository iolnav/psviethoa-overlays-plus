/* PSVIETHOA: xem psvh_cheat_mem.h.
 *
 * Phan di bang trang doc tu cr_mdbg.c cua CheatRunner (MIT) — da chay that
 * tren pho FW nay. Khong tu mo lai vi sai mot buoc la ghi vao dau khong biet.
 */
#include "psvh_cheat_mem.h"
#include "psvh_lang.h"

#include "../common/log.h"

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include <stdio.h>
#include <string.h>

/* Co cua bang trang x86-64. machine/pmap.h co san nhung keo theo mot mo header
 * ma SDK thieu, nen chi khai bao 3 cai thuc su dung. */
#define PG_FRAME  (0x000ffffffffff000ul)
#define X86_PG_V  0x001ul
#define X86_PG_PS 0x080ul

/* pm_pml4 (dia chi ao cua kernel) va pm_cr3 (dia chi vat ly) nam ke nhau o
 * +32 va +40 trong struct pmap. Doc mot lan ca hai thi suy ra luon duoc goc
 * cua direct map: dmap_base = pml4_kva - cr3_phys. */
#define PMAP_OFF_PM_PML4 32

static char s_last_error[160] = "";
static unsigned long s_dmap_base;

const char *psvh_mem_last_error(void) {
  return s_last_error[0] ? s_last_error : PSVH_T("(không có lỗi)", "(no error)");
}

static unsigned int fw_version(void) {
  static unsigned int cached;
  if (!cached) cached = kernel_get_fw_version() >> 16;
  return cached;
}

static unsigned long proc_cr3(pid_t pid) {
  intptr_t proc = kernel_get_proc(pid);
  if (!proc) {
    snprintf(s_last_error, sizeof(s_last_error),
             PSVH_T("Không tìm được proc của pid %d", "Cannot find proc for pid %d"),
             (int)pid);
    return 0;
  }

  unsigned long vmspace =
      (unsigned long)kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
  if (!vmspace) {
    snprintf(s_last_error, sizeof(s_last_error),
             PSVH_T("pid %d không có vmspace", "pid %d has no vmspace"),
             (int)pid);
    return 0;
  }

  unsigned long pmap_off = (unsigned long)KERNEL_OFFSET_VMSPACE_VM_PMAP;
  if (!pmap_off) {
    /* SDK tra ve 0 khi no khong biet ban firmware nay. Doan mo thi ghi vao
     * giua kernel, nen dung han. */
    snprintf(s_last_error, sizeof(s_last_error),
             PSVH_T("SDK không biết offset pmap cho FW 0x%x",
                    "SDK has no pmap offset for FW 0x%x"), fw_version());
    return 0;
  }

  unsigned long data[2] = {0, 0};
  if (kernel_copyout((intptr_t)(vmspace + pmap_off + PMAP_OFF_PM_PML4), data,
                     sizeof(data))) {
    snprintf(s_last_error, sizeof(s_last_error),
             PSVH_T("Không đọc được pmap của pid %d", "Cannot read pmap of pid %d"),
             (int)pid);
    return 0;
  }
  if (!data[0] || !data[1]) {
    snprintf(s_last_error, sizeof(s_last_error),
             PSVH_T("pmap của pid %d rỗng (pml4=0x%lx cr3=0x%lx)",
                    "pmap of pid %d is empty (pml4=0x%lx cr3=0x%lx)"), (int)pid, data[0],
             data[1]);
    return 0;
  }

  s_dmap_base = data[0] - data[1];
  return data[1];
}

/* Dich mot dia chi ao sang vat ly. *limit nhan dia chi vat ly ngay sau trang
 * dang chua no, de nguoi goi biet cat khuc ghi o dau. */
static unsigned long virt2phys(unsigned long cr3, unsigned long va,
                               unsigned long *limit) {
  unsigned long dmap = s_dmap_base;
  cr3 &= PG_FRAME;

  /* PML4 (bit 39) -> PDP (30) -> PD (21) -> PT (12) */
  for (int shift = 39; shift >= 12; shift -= 9) {
    unsigned long index = (va >> shift) & 0x1fful;
    cr3 = (unsigned long)kernel_getlong(
        (intptr_t)(dmap + cr3 + index * sizeof(unsigned long)));

    if (!(cr3 & X86_PG_V)) return (unsigned long)-1; /* trang khong co mat */

    if ((cr3 & X86_PG_PS) || shift == 12) {
      cr3 &= (1ul << 52) - (1ul << shift);
      cr3 |= va & ((1ul << shift) - 1);
      if (limit) *limit = (cr3 | ((1ul << shift) - 1)) + 1;
      return cr3;
    }
    cr3 &= PG_FRAME;
  }
  return (unsigned long)-1;
}

static int dmap_copy(pid_t pid, uintptr_t va, void *buf, size_t len,
                     int writing) {
  unsigned long cr3 = proc_cr3(pid);
  if (!cr3) return -1;
  if (!s_dmap_base) {
    snprintf(s_last_error, sizeof(s_last_error), "%s",
             PSVH_T("Chưa suy ra được gốc direct map", "Direct map base not resolved yet"));
    return -1;
  }

  unsigned char *p = buf;
  unsigned long addr = (unsigned long)va;

  while (len) {
    unsigned long limit = 0;
    unsigned long phys = virt2phys(cr3, addr, &limit);
    if (phys == (unsigned long)-1) {
      snprintf(s_last_error, sizeof(s_last_error),
               PSVH_T("Địa chỉ 0x%lx chưa được ánh xạ trong pid %d",
                      "Address 0x%lx is not mapped in pid %d"), addr, (int)pid);
      return -1;
    }

    size_t chunk = (size_t)(limit - phys);
    if (chunk > len) chunk = len;

    int rc = writing ? kernel_copyin(p, (intptr_t)(s_dmap_base + phys), chunk)
                     : kernel_copyout((intptr_t)(s_dmap_base + phys), p, chunk);
    if (rc) {
      snprintf(s_last_error, sizeof(s_last_error),
               PSVH_T("%s qua direct map thất bại ở 0x%lx",
                      "%s through the direct map failed at 0x%lx"),
               writing ? PSVH_T("Ghi", "Write") : PSVH_T("Đọc", "Read"),
               addr);
      return -1;
    }

    addr += chunk;
    p += chunk;
    len -= chunk;
  }
  return 0;
}

int psvh_mem_read(pid_t pid, uintptr_t va, void *buf, size_t len) {
  if (!buf || !len) return -1;

  /* Doc thi mdbg con chay tot o moi ban firmware; thu no truoc vi re hon. */
  if (mdbg_copyout(pid, (intptr_t)va, buf, len) == 0) return 0;
  return dmap_copy(pid, va, buf, len, 0);
}

int psvh_mem_write(pid_t pid, uintptr_t va, const void *buf, size_t len) {
  if (!buf || !len) return -1;
  s_last_error[0] = '\0';

  if (fw_version() <= 0x820) {
    if (mdbg_copyin(pid, buf, (intptr_t)va, len) == 0) return 0;
    /* Khong return: tren FW cu ma mdbg tu choi thi vẫn thu duong DMAP. */
  }

  return dmap_copy(pid, va, (void *)buf, len, 1);
}

/* ---------------------------------------------------- base cua module ------ */

/* Di danh sach dynlib trong kernel. Cung cach ma injector.c cua overlay dung
 * de tim libmono trong SceShellUI, chi doi tien trinh dich. */
static uintptr_t walk_dynlib(pid_t pid, const char *substr, int want_index) {
  intptr_t kproc = kernel_get_proc(pid);
  if (!kproc) return 0;

  intptr_t node = 0;
  if (kernel_copyout(kproc + 0x3e8, &node, sizeof(node)) < 0 || !node) return 0;

  char path[1024];
  int index = 0;

  /* 256 la de ngan vong lap vo tan neu danh sach bi hong. */
  for (int guard = 0; guard < 256; guard++) {
    if (kernel_copyout(node, &node, sizeof(node)) < 0 || !node) break;

    intptr_t kpath = 0;
    if (kernel_copyout(node + 0x08, &kpath, sizeof(kpath)) < 0 || !kpath) {
      index++;
      continue;
    }
    if (kernel_copyout(kpath, path, sizeof(path)) < 0) {
      index++;
      continue;
    }
    path[sizeof(path) - 1] = '\0';

    int hit = substr ? (strstr(path, substr) != NULL) : (index == want_index);
    if (hit) {
      intptr_t mapbase = 0;
      if (kernel_copyout(node + 0x30, &mapbase, sizeof(mapbase)) < 0) return 0;
      LOG_INFO("psvh_cheat: module #%d mapbase=0x%lx path=%s", index,
               (unsigned long)mapbase, path);
      return (uintptr_t)mapbase;
    }
    index++;
  }
  return 0;
}

uintptr_t psvh_module_base(pid_t pid, const char *substr) {
  if (!substr || !*substr) return 0;
  return walk_dynlib(pid, substr, -1);
}

uintptr_t psvh_module_base_by_index(pid_t pid, int index) {
  if (index < 0) return 0;

  /* Duong chinh thuc cua SDK truoc; no nhanh va dung handle that. */
  intptr_t base = kernel_dynlib_mapbase_addr(pid, (uint32_t)index);
  if (base) return (uintptr_t)base;

  return walk_dynlib(pid, NULL, index);
}
