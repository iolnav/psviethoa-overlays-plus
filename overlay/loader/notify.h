#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Logo PSVIETHOA cho icon thong bao. Ghi o /user/data vi SceShellUI (noi ve
 * thong bao) doc duoc cho nay — OnionHEN de logo cua no o day va hien duoc.
 * /data cua loader thi SceShellUI nhin thay mot /data khac. */
#define PSVH_LOGO_PATH "/user/data/PSVIETHOA/logo.png"

/* Gui thong bao he thong kem logo PSVIETHOA; khong duoc thi quay ve kieu cu
 * (icon he thong). Dong dau la tieu de, phan sau dau xuong dong la dong phu. */
void notify_send(const char* fmt, ...);

#ifdef __cplusplus
}
#endif
