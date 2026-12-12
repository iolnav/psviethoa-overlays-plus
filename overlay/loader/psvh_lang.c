/* PSVIETHOA: chon ngon ngu cho loader + dich vu cheat. Xem common/psvh_lang.h. */
#include "psvh_lang.h"
#include "psvh_lang_loader.h"
#include "../common/log.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>

int g_psvh_lang = PSVH_LANG_EN;

static int s_sys_code = -1;
static int s_sys_read = 0;

/* Lay bang dlopen chu khong link -lSceSystemService: link thang mot module
 * ma tien trinh khong nap duoc la loader chet im lang luc nap. */
typedef int (*param_get_int_t)(int param_id, int32_t *value);

int psvh_lang_sys_code(void) {
    if (s_sys_read) return s_sys_code;
    s_sys_read = 1;

    static const char *const modules[] = {
        "libSceSystemService.sprx", "libSceSystemService.prx",
    };
    param_get_int_t fn = 0;
    for (unsigned i = 0; i < sizeof(modules) / sizeof(*modules) && !fn; ++i) {
        void *h = dlopen(modules[i], RTLD_NOW);
        if (h) fn = (param_get_int_t)dlsym(h, "sceSystemServiceParamGetInt");
    }
    if (!fn) {
        LOG_WARN("lang: khong co sceSystemServiceParamGetInt — dung tieng Anh");
        return s_sys_code;
    }
    int32_t v = -1;
    int rc = fn(PSVH_SYS_PARAM_LANG, &v);
    if (rc == 0) s_sys_code = (int)v;
    LOG_INFO("lang: ma ngon ngu he thong = %d (rc=0x%x)", (int)v, rc);
    return s_sys_code;
}

void psvh_lang_apply_ini(const char *ini_text) {
    char setting[16];
    psvh_lang_setting_from_ini(ini_text ? ini_text : "", setting,
                               sizeof(setting));
    g_psvh_lang = psvh_lang_pick(setting, psvh_lang_sys_code());
    LOG_INFO("lang: cai dat '%s' -> %s", setting,
             g_psvh_lang == PSVH_LANG_VI ? "tieng Viet" : "English");
}

void psvh_lang_init(void) {
    static char buf[8192];
    buf[0] = '\0';
    int fd = open(PSVH_LANG_CONFIG_FILE, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n > 0) buf[n] = '\0';
        close(fd);
    }
    psvh_lang_apply_ini(buf);
}
