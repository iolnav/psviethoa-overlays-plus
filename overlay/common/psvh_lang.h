/* PSVIETHOA: song ngu Viet / Anh cho loader va payload.
 *
 * Ngon ngu theo may PS5: ma he thong 28 (tieng Viet — DO tren may that, xem
 * _osd/_archive/probes/src/lang_probe.c) thi dung tieng Viet, ma khac thi
 * tieng Anh. Ep tay duoc bang `language = vi | en | auto` trong config.ini.
 *
 * Moi chuoi nguoi dung thay viet ca hai ban ngay tai cho dung:
 *     snprintf(msg, n, PSVH_T("Đã bật \"%s\"", "Enabled \"%s\""), name);
 * Hai ban PHAI co cung dinh dang printf (cung so va kieu %). */
#pragma once

#define PSVH_LANG_VI 0
#define PSVH_LANG_EN 1

/* sceSystemServiceParamGetInt(SCE_SYSTEM_SERVICE_PARAM_ID_LANG = 1, ...) */
#define PSVH_SYS_PARAM_LANG 1
#define PSVH_SYS_LANG_VIETNAMESE 28

#ifdef __cplusplus
extern "C" {
#endif

/* Ngon ngu dang dung. Moi binary (loader, payload) tu dinh nghia mot ban. */
extern int g_psvh_lang;

#ifdef __cplusplus
}
#endif

#define PSVH_T(vi, en) (g_psvh_lang == PSVH_LANG_VI ? (vi) : (en))

/* Chon ngon ngu tu gia tri cau hinh ("auto" / "vi" / "en") va ma he thong.
 * sys_code < 0 nghia la khong doc duoc ma he thong -> tieng Anh. */
static inline int psvh_lang_pick(const char *setting, int sys_code) {
    if (setting) {
        while (*setting == ' ' || *setting == '\t') setting++;
        if ((setting[0] == 'v' || setting[0] == 'V') &&
            (setting[1] == 'i' || setting[1] == 'I'))
            return PSVH_LANG_VI;
        if ((setting[0] == 'e' || setting[0] == 'E') &&
            (setting[1] == 'n' || setting[1] == 'N'))
            return PSVH_LANG_EN;
    }
    return sys_code == PSVH_SYS_LANG_VIETNAMESE ? PSVH_LANG_VI : PSVH_LANG_EN;
}

/* Tim gia tri `language = ...` trong noi dung file config.ini. Ghi vao `out`
 * ("auto" neu khong co dong do). */
static inline void psvh_lang_setting_from_ini(const char *ini, char *out,
                                              unsigned out_size) {
    const char *val = "auto";
    unsigned vlen = 4;
    for (const char *p = ini; p && *p;) {
        const char *line = p;
        while (*p && *p != '\n') p++;
        const char *end = p;
        if (*p) p++;
        while (line < end && (*line == ' ' || *line == '\t')) line++;
        const char *k = "language";
        unsigned i = 0;
        while (k[i] && line + i < end && line[i] == k[i]) i++;
        if (k[i]) continue;
        const char *q = line + i;
        while (q < end && (*q == ' ' || *q == '\t')) q++;
        if (q >= end || *q != '=') continue;
        q++;
        while (q < end && (*q == ' ' || *q == '\t')) q++;
        const char *e = q;
        while (e < end && *e != ' ' && *e != '\t' && *e != '\r' && *e != ';' &&
               *e != '#')
            e++;
        val = q;
        vlen = (unsigned)(e - q);
    }
    if (!out || !out_size) return;
    if (vlen >= out_size) vlen = out_size - 1;
    for (unsigned i = 0; i < vlen; i++) out[i] = val[i];
    out[vlen] = '\0';
}
