/* PSVIETHOA: tu dang ky mot tile ngoai man hinh chinh, chi bang ELF.
 *
 * Cach nay doc tu src/sm_shell_icon.c cua ShadowMount+ (dang chay that tren
 * may nay voi title FAKE10101). KHONG can dong fPKG, khong can eboot.bin:
 *
 *   1. tao  /user/app/<TITLE>/sce_sys/
 *   2. ghi  icon0.png va param.json vao do
 *   3. goi  sceAppInstUtilAppInstallTitleDir(<TITLE>, "/user/app/", &rc)
 *
 * Mau chot nam o param.json:
 *
 *   "applicationCategoryType": 66048   -> app dang WEB, nen no hien o muc
 *                                         "Da phuong tien"
 *   "deeplinkUri": "http://127.0.0.1:8386/"
 *                                      -> bam vao tile la mo thang trang
 *                                         cau hinh cua overlay
 *
 * Nghia la tile khong chay ELF nao ca, no chi mo trinh duyet vao dia chi do.
 * Overlay phai dang chay thi trang moi len.
 *
 * Lam o LOADER chu khong lam trong payload, vi loader chay nhu mot tien
 * trinh binh thuong — giong ShadowMount+ — con payload thi bi tiem vao
 * SceShellUI, noi da chung minh duoc la khong dlopen va khong resolve duoc
 * may ham nay.
 */
#include <sys/stat.h>
#include <sys/types.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "psvh_tile.h"
#include "psvh_tile_assets.h"

/* Giu nguyen ten nay du cong da doi sang 8386: day chi la ma dinh danh,
 * doi no se de lai mot tile cu da dang ky nam chet tren man hinh chinh. */
#define TILE_TITLE_ID "FAKE08585"
#define APP_BASE "/user/app"
#define TILE_DIR APP_BASE "/" TILE_TITLE_ID
#define TILE_SCE_SYS TILE_DIR "/sce_sys"

/* KHONG link -lSceAppInstUtil va KHONG khai bao extern weak.
 *
 * Da thu cach do: ELF nap xong thi im lang hoan toan, khong tao thu muc,
 * overlay cung khong len — tuc la tien trinh chet ngay luc nap vi khong
 * giai duoc import toi libSceAppInstUtil. Lay bang dlopen luc chay thi
 * module nao thieu cung chi lam hong moi cai tile. */
typedef int (*app_install_title_dir_t)(const char *title_id,
                                       const char *install_path,
                                       void *reserved);

static app_install_title_dir_t resolve_app_install(void) {
    static const char *const modules[] = {
        "libSceAppInstUtil.sprx", "libSceAppInstUtil.prx",
    };
    for (size_t i = 0; i < sizeof(modules) / sizeof(*modules); ++i) {
        void *handle = dlopen(modules[i], RTLD_NOW);
        if (!handle) continue;
        void *fn = dlsym(handle, "sceAppInstUtilAppInstallTitleDir");
        if (fn) return (app_install_title_dir_t)fn;
    }
    return 0;
}

static int ensure_directory(const char *path) {
  struct stat st;
  if (stat(path, &st) == 0) return S_ISDIR(st.st_mode) ? 0 : -1;
  if (errno != ENOENT) return -1;
  return mkdir(path, 0755);
}

static int write_file(const char *path, const unsigned char *data,
                      unsigned int size) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return -1;
  unsigned int offset = 0;
  while (offset < size) {
    ssize_t n = write(fd, data + offset, size - offset);
    if (n < 0) {
      if (errno == EINTR) continue;
      close(fd);
      unlink(path);
      return -1;
    }
    if (n == 0) break;
    offset += (unsigned int)n;
  }
  int ok = (offset == size) ? 0 : -1;
  if (close(fd) != 0) ok = -1;
  if (ok != 0) unlink(path);
  return ok;
}

int psvh_logo_install(const char *path) {
  struct stat st;
  if (stat(path, &st) == 0 && S_ISREG(st.st_mode) &&
      st.st_size == (off_t)psvh_icon_png_len)
    return 0;

  /* Tao tung cap thu muc cha. */
  char dir[256];
  snprintf(dir, sizeof(dir), "%s", path);
  for (char *p = dir + 1; *p; p++) {
    if (*p != '/') continue;
    *p = '\0';
    ensure_directory(dir);
    *p = '/';
  }
  return write_file(path, psvh_icon_png, psvh_icon_png_len);
}

int psvh_tile_install_custom(const char *title_id, const unsigned char *icon,
                             unsigned icon_len, const unsigned char *param,
                             unsigned param_len, char *message,
                             size_t message_size) {
  char tile_dir[128], sce_sys[160], path[200];
  snprintf(tile_dir, sizeof(tile_dir), APP_BASE "/%s", title_id);
  snprintf(sce_sys, sizeof(sce_sys), "%s/sce_sys", tile_dir);
  /* Tile da dang ky roi thi THOI, dung goi lai.
   *
   * sceAppInstUtilAppInstallTitleDir di qua IPC toi dich vu he thong, va khi
   * title da ton tai thi cu lan nap lai la no DUNG luon o day — klog cho thay
   * loader im bat ngay sau dong "Da gui thong bao xong", khong them dong nao.
   * Tile chi can tao dung mot lan, nen bo qua la xong chuyen, khong phai danh
   * doi gi. Muon tao lai thi xoa /user/app/FAKE08585 roi nap lai. */
  {
    struct stat st;
    snprintf(path, sizeof(path), "%s/param.json", sce_sys);
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
      /* Cap nhat icon0.png / param.json neu khac kich thuoc, khong goi lai
       * sceAppInstUtilAppInstallTitleDir de tranh treo. */
      if (st.st_size != (off_t)param_len) write_file(path, param, param_len);
      snprintf(path, sizeof(path), "%s/icon0.png", sce_sys);
      if (stat(path, &st) != 0 || st.st_size != (off_t)icon_len)
        write_file(path, icon, icon_len);
      snprintf(message, message_size, "%s da dang ky tu truoc, bo qua",
               title_id);
      return 0;
    }
  }

  if (ensure_directory(APP_BASE) != 0 || ensure_directory(tile_dir) != 0 ||
      ensure_directory(sce_sys) != 0) {
    snprintf(message, message_size, "khong tao duoc %s: %s", tile_dir,
             strerror(errno));
    return -1;
  }

  snprintf(path, sizeof(path), "%s/icon0.png", sce_sys);
  if (write_file(path, icon, icon_len) != 0) {
    snprintf(message, message_size, "khong ghi duoc icon0.png: %s",
             strerror(errno));
    return -1;
  }
  snprintf(path, sizeof(path), "%s/param.json", sce_sys);
  if (write_file(path, param, param_len) != 0) {
    snprintf(message, message_size, "khong ghi duoc param.json: %s",
             strerror(errno));
    return -1;
  }

  app_install_title_dir_t install_dir = resolve_app_install();
  if (!install_dir) {
    snprintf(message, message_size,
             "da ghi file nhung khong lay duoc sceAppInstUtilAppInstallTitleDir");
    return -1;
  }

  int result = 0;
  int status = install_dir(title_id, APP_BASE "/", &result);
  /* Dang ky lai mot title da co thuong tra loi — khong phai that bai that,
   * file van dung cho va tile van o do. */
  snprintf(message, message_size, "%s: status=0x%08X result=0x%08X",
           title_id, (unsigned)status, (unsigned)result);
  return status == 0 ? 0 : 1;
}

int psvh_tile_install(char *message, size_t message_size) {
  return psvh_tile_install_custom(TILE_TITLE_ID, psvh_icon_png,
                                  psvh_icon_png_len, psvh_param_json,
                                  psvh_param_json_len, message, message_size);
}
