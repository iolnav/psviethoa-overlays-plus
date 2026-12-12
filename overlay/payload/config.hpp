#pragma once
#include <cstdint>
#include <cstddef>

/* PSVIETHOA: cau hinh nam chung mot cho voi file cheat, trong thu muc cua
 * minh. Sua tay file nay roi nap lai ELF la an — moi lan nap deu doc tu day.
 *
 * Duong cu /data/overlay/config.ini van duoc doc neu file moi chua co, de
 * thiet lap da chinh truoc do khong mat; lan luu dau tien se ghi sang cho
 * moi. */
#define PSVH_CONFIG_PATH "/data/PSVIETHOA/config.ini"
#define PSVH_CONFIG_PATH_OLD "/data/overlay/config.ini"

enum MetricType {
    METRIC_FPS = 0,
    METRIC_CPU = 1,
    METRIC_CPU_LOAD = 2,
    METRIC_CPU_CLK = 3,
    METRIC_GPU = 4,
    METRIC_GPU_CLK = 5,
    METRIC_RAM = 6,
    METRIC_VRAM = 7,
    METRIC_SSD = 8,
    METRIC_FAN = 9,
    METRIC_POWER = 10,
    METRIC_IP = 11,
    METRIC_COUNT = 12
};

struct MetricItemConfig {
    MetricType type;
    bool enabled;
    char hex_color[8]; // e.g. "#FFEB3B\0"
    float r, g, b;
    /* PSVIETHOA: mau so lieu. val_auto: CPU/GPU/SSD/LOAD doi mau theo muc. */
    char val_hex[8];
    float vr, vg, vb;
    bool val_auto;
};

struct OverlayConfig {
    bool enabled;
    int position_vertical;   // 0 = Top, 1 = Bottom
    int position_horizontal; // 0 = Left, 1 = Center, 2 = Right
    float offset_x;          // Default 24.0f
    float offset_y;          // Default 0.0f
    int font_size;           // Default 18 (range 12..36)
    int hud_layout;          // PSVIETHOA: 0 = cot doc (mac dinh), 1 = hang ngang
    float bar_height;        // Default 34.0f (range 24..60)
    bool bg_visible;         // PSVIETHOA: default false
    char bg_hex_color[8];    // Default "#000000"
    float bg_r, bg_g, bg_b;
    float bg_opacity;        // Default 0.70f (range 0.0..1.0)
    int web_port;            // PSVIETHOA: default 8386

    /* PSVIETHOA: ghi de nhiet do muc tieu cua quat.
     * Muc tieu THAP = quat manh hon. Dai hop le 50..91 C. */
    bool fan_auto;           // bat ghi de, mac dinh false
    int fan_target;          // nhiet do muc tieu, mac dinh 70

    /* PSVIETHOA: menu cheat mo bang tay cam.
     *
     * cheat_combo giu dang CHU ("L1+R1") chu khong giu mat na so, de file cau
     * hinh con doc duoc bang mat va de web hien thang ra. Mat na duoc dich
     * luc dung bang psvh_pad_parse_combo().
     *
     * cheat_hold_ms khong phai cho vui: L1+R1 tran la to hop game ban sung va
     * dua xe bam lien tuc, khong co nguong giu thi menu tu bung giua tran. */
    bool cheat_menu_enabled; // mac dinh true
    char cheat_combo[64];    // mac dinh "L1+R1"
    int cheat_hold_ms;       // mac dinh 800, pham vi 0..5000

    /* PSVIETHOA: "auto" (theo ngon ngu may PS5: tieng Viet -> Viet, con lai
     * -> Anh), "vi" hoac "en" de ep. Xem common/psvh_lang.h. */
    char language[8];

    // Metric ordering and configurations
    int order[METRIC_COUNT]; // Array of MetricType, e.g. {0, 1, 2, 3, 4}
    MetricItemConfig metrics[METRIC_COUNT];
};

extern OverlayConfig g_config;
extern volatile bool g_config_changed;

void config_set_defaults(OverlayConfig* cfg);

/* Dat lai g_psvh_lang tu g_config.language + ma ngon ngu may. Goi sau moi lan
 * nap / doi cau hinh. */
void psvh_lang_refresh(void);
bool config_load(OverlayConfig* cfg, const char* path);
bool config_save(const OverlayConfig* cfg, const char* path);
void hex_to_rgb(const char* hex, float* r, float* g, float* b);
const char* metric_type_to_str(MetricType type);
MetricType str_to_metric_type(const char* str);
