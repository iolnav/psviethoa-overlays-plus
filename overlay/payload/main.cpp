#include "mono_runtime.hpp"
#include "../common/log.h"
#include "../common/bootstrap.h"
#include "config.hpp"
#include "psvh_cheat_menu.hpp"
#include "psvh_tm_overlay.hpp"
#include "psvh_pad.hpp"
#include "web_server.hpp"
#include "psvh_fan.hpp"

/* PSVIETHOA: nhiet do vua doc, cho trang web lay qua /api/telemetry.
 * Chi la hai so nguyen ghi/doc nguyen tu tren x86 nen khong can khoa. */
volatile int g_psvh_cpu_temp = 0;
volatile int g_psvh_soc_temp = 0;
volatile int g_psvh_fan_pct = -1;   /* % quat that, -1 = khong doc duoc */
char g_psvh_live_ip[24] = "127.0.0.1";

/* PSVIETHOA: so lieu THO cua tung mien bo nho, de soi qua /api/telemetry.
 * Phai doc tu TRONG SceShellUI moi dung — payload chay rieng mot tien trinh
 * thi get_page_table_stats cho con so khac han. */
char g_psvh_model[64] = "(chua doc duoc)";
volatile int g_psvh_ram_gb = 0;
volatile unsigned long long g_psvh_physmem = 0;
volatile int g_psvh_mem_used[2][3] = {{0, 0, 0}, {0, 0, 0}};
volatile int g_psvh_mem_total[2][3] = {{0, 0, 0}, {0, 0, 0}};
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>

#include "telemetry.h"

/* Can cho cach do tai CPU toan may o sample_cpu_load() */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <dlfcn.h>

extern "C" {
    int (*sceKernelMprotect)(void *addr, size_t len, int prot) = nullptr;
    int (*sceKernelGetSocSensorTemperature)(int sensorId, int* soctime) = nullptr;
    int (*get_page_table_stats)(int vm, int type, int* total, int* free) = nullptr;
    int (*sceKernelGetCpuUsage)(void* out, int32_t* size) = nullptr;
    int (*sceKernelGetThreadName)(uint32_t id, char* out) = nullptr;
    int (*sceKernelGetCpuTemperature)(int* cputemp) = nullptr;
    /* PSVIETHOA: de phan biet PS5 Pro (18 GB) voi ban thuong (16 GB). */
    int (*sceKernelGetHwModelName)(char* out) = nullptr;
    int (*sceKernelClockGettime)(int clockId, void* tp) = nullptr;
    int (*sceKernelGetCurrentFanDuty)(uint16_t* duty, uint64_t* chassis) = nullptr;
    int (*sceNetCtlGetInfo)(int code, void* info) = nullptr;
    int (*sys_ioctl)(int fd, unsigned long req, ...) = nullptr;
    int (*sceKernelGetSocClock)(uint32_t* out_raw_domains) = nullptr;
    int (*sceKernelGetSocPowerConsumption)(void* out_raw) = nullptr;
    int (*sceKernelGetCpuCoreClock)(int* out_mhz_per_core) = nullptr;
    long (*sceKernelGetCpuFrequency)(void) = nullptr;
}

__attribute__((section(".data"))) PayloadBootstrapArgs g_bargs = {0};
bool has_hv_bypass = false;

static bool resolve_telemetry_symbols(pid_t pid, int libkernelsys, uintptr_t libkernelsys_mb) {
    LOG_INFO("Resolving telemetry symbols...");
    if (g_bargs.sceKernelGetCpuTemperature) {
        *(void**)&sceKernelGetCpuTemperature = (void*)g_bargs.sceKernelGetCpuTemperature;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetCpuTemperature = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetCpuTemperature");
    }

    if (g_bargs.sceKernelGetSocSensorTemperature) {
        *(void**)&sceKernelGetSocSensorTemperature = (void*)g_bargs.sceKernelGetSocSensorTemperature;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetSocSensorTemperature = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetSocSensorTemperature");
    }

    if (g_bargs.get_page_table_stats) {
        *(void**)&get_page_table_stats = (void*)g_bargs.get_page_table_stats;
    } else if (libkernelsys > 0) {
        *(void**)&get_page_table_stats = resolve_symbol(libkernelsys, libkernelsys_mb, "get_page_table_stats");
    }

    if (g_bargs.sceKernelGetCpuUsage) {
        *(void**)&sceKernelGetCpuUsage = (void*)g_bargs.sceKernelGetCpuUsage;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetCpuUsage = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetCpuUsage");
    }

    if (g_bargs.sceKernelGetThreadName) {
        *(void**)&sceKernelGetThreadName = (void*)g_bargs.sceKernelGetThreadName;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetThreadName = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetThreadName");
    }

    if (g_bargs.sceKernelClockGettime) {
        *(void**)&sceKernelClockGettime = (void*)g_bargs.sceKernelClockGettime;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelClockGettime = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelClockGettime");
    }

    if (g_bargs.sceKernelGetCurrentFanDuty) {
        *(void**)&sceKernelGetCurrentFanDuty = (void*)g_bargs.sceKernelGetCurrentFanDuty;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetCurrentFanDuty = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetCurrentFanDuty");
    }

    if (g_bargs.sceNetCtlGetInfo) {
        *(void**)&sceNetCtlGetInfo = (void*)g_bargs.sceNetCtlGetInfo;
    } else {
        uintptr_t libnetctl_mb = 0;
        int libnetctl = get_module_handle(pid, "libSceNetCtl.sprx", &libnetctl_mb);
        if (libnetctl > 0) {
            *(void**)&sceNetCtlGetInfo = resolve_symbol(libnetctl, libnetctl_mb, "sceNetCtlGetInfo");
        }
    }

    if (libkernelsys > 0) {
        *(void**)&sys_ioctl = resolve_symbol(libkernelsys, libkernelsys_mb, "ioctl");
        if (!sys_ioctl) {
            *(void**)&sys_ioctl = resolve_symbol(libkernelsys, libkernelsys_mb, "_ioctl");
        }
    }

    if (g_bargs.sceKernelGetSocClock) {
        *(void**)&sceKernelGetSocClock = (void*)g_bargs.sceKernelGetSocClock;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetSocClock = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetSocClock");
    }

    if (g_bargs.sceKernelGetSocPowerConsumption) {
        *(void**)&sceKernelGetSocPowerConsumption = (void*)g_bargs.sceKernelGetSocPowerConsumption;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetSocPowerConsumption = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetSocPowerConsumption");
    }

    if (g_bargs.sceKernelGetCpuCoreClock) {
        *(void**)&sceKernelGetCpuCoreClock = (void*)g_bargs.sceKernelGetCpuCoreClock;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetCpuCoreClock = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetCpuCoreClock");
    }

    /* Ham nay khong chac nam o libkernel_sys — thu ca libkernel. */
    if (!sceKernelGetHwModelName && g_bargs.libkernel_handle) {
        *(void**)&sceKernelGetHwModelName =
            resolve_symbol((int)g_bargs.libkernel_handle,
                           (uintptr_t)g_bargs.libkernel_mapbase,
                           "sceKernelGetHwModelName");
    }
    if (!sceKernelGetHwModelName && libkernelsys > 0) {
        *(void**)&sceKernelGetHwModelName =
            resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetHwModelName");
    }

    if (g_bargs.sceKernelGetCpuFrequency) {
        *(void**)&sceKernelGetCpuFrequency = (void*)g_bargs.sceKernelGetCpuFrequency;
    } else if (libkernelsys > 0) {
        *(void**)&sceKernelGetCpuFrequency = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelGetCpuFrequency");
    }

    LOG_INFO("Telemetry resolved: cpu_temp=%p, soc_temp=%p, pt_stats=%p, fan=%p, ioctl=%p, soc_clk=%p, soc_pwr=%p, cpu_clk=%p, cpu_freq=%p",
             (void*)sceKernelGetCpuTemperature, (void*)sceKernelGetSocSensorTemperature,
             (void*)get_page_table_stats, (void*)sceKernelGetCurrentFanDuty, (void*)sys_ioctl,
             (void*)sceKernelGetSocClock, (void*)sceKernelGetSocPowerConsumption,
             (void*)sceKernelGetCpuCoreClock, (void*)sceKernelGetCpuFrequency);

    return true;
}


/* PSVIETHOA: chon dung mien bo nho dang duoc dung.
 *
 * `get_page_table_stats(vm, type, &total, &free)` co nhieu MIEN. Do tren
 * may that luc mot game PS4 (che do tuong thich) dang chay:
 *
 *     vm=0 type=1  tong 9216  dung 5096 MB   <- game PS4 nam o day
 *     vm=0 type=2  tong 9216  dung  336 MB
 *     vm=1 type=1  tong 6144  dung 1818 MB
 *     vm=1 type=2  tong 10240 dung    3 MB
 *
 * Ban goc hoi cung vm=1, nen game PS4 ra VRAM 0.0 GB va RAM thieu mot nua.
 * Game PS5 thi vm=1 moi la mien dung. Khong co co nao bao "dang chay game
 * PS4 hay PS5", nen lay mien nao DANG DUNG NHIEU HON — tu dung cho ca hai.
 */
extern volatile int g_psvh_mem_used[2][3];
extern volatile int g_psvh_mem_total[2][3];


/* PSVIETHOA: tong RAM tuy doi may.
 *
 * PS5 Pro co 18 GB (16 GB GDDR6 + 2 GB DDR5), ban thuong va ban slim co
 * 16 GB. Ban goc ghi cung "/16 GB" nen tren Pro la sai.
 *
 * Khong lay tu get_page_table_stats duoc: ham do tra ve tung MIEN rieng
 * (do that tren may Pro: mien 0 = 9216 MB, mien 1 = 6144 MB), khong phai
 * tong RAM cua may. Nen suy tu ten may: CFI-7xxx la Pro.
 * Vi du chuoi that doc duoc tren may nay: "CFI-7000 B01".
 */
static int psvh_total_ram_gb(void) {
    static int cached = 0;
    if (cached) return cached;
    cached = 16;
    extern char g_psvh_model[64];
    extern volatile int g_psvh_ram_gb;

    /* Da loai 3 huong, ghi lai de khong ai thu lai:
     *   - resolve_symbol(libkernel*, "sceKernelGetHwModelName") -> nullptr
     *   - sysctl hw.physmem / hw.realmem / hw.memsize          -> errno 2
     *   - sceKernelIsTrinityMode()  -> tra ve 0 NGAY TREN MAY PRO
     *     (do la co cua tien trinh, khong phai co phan cung), IsNeoMode cung 0
     *
     * Con lai hai duong deu da thu chay tren may Pro CFI-7000:
     *   1. dlopen("libkernel.sprx") + dlsym -> sceKernelGetHwModelName()
     *      tra ve "CFI-7000 B01".
     *   2. sysctl "hw.model" -> "100-000000735", ma linh kien APU.
     *
     * Uu tien (1) vi ten may ro rang; (2) de du phong neu tien trinh bi
     * tiem khong dlopen duoc. */
    void* handle = dlopen("libkernel.sprx", 2 /* RTLD_NOW */);
    if (handle) {
        int (*get_model)(char*) = (int (*)(char*))dlsym(handle, "sceKernelGetHwModelName");
        if (get_model) {
            char model[256];
            memset(model, 0, sizeof(model));
            if (get_model(model) == 0 && model[0]) {
                snprintf(g_psvh_model, sizeof(g_psvh_model), "%s", model);
                const char* c = strstr(model, "CFI-");
                if (c && c[4] == '7') cached = 18;   /* CFI-7xxx = Pro */
                g_psvh_ram_gb = cached;
                return cached;
            }
        }
    }

    /* Du phong: ma APU. Chi nhan dien bang danh sach da do tan tay — may nao
     * khong co trong danh sach thi coi la ban thuong 16 GB, tha bao thieu
     * con hon bao bua. */
    char hw[80];
    size_t size = sizeof(hw);
    memset(hw, 0, sizeof(hw));
    int mib_ok = sysctlbyname("hw.model", hw, &size, (void*)0, 0) == 0;
    if (mib_ok && hw[0]) {
        snprintf(g_psvh_model, sizeof(g_psvh_model), "APU %s", hw);
        if (strstr(hw, "100-000000735")) cached = 18;   /* PS5 Pro */
    }
    g_psvh_ram_gb = cached;
    return cached;
}

static bool read_memory_domain(int type, int* total_out, int* used_out) {
    if (!get_page_table_stats) return false;
    int best_total = 0, best_used = -1;
    for (int vm = 0; vm <= 1; ++vm) {
        int total = 0, freemb = 0;
        if (get_page_table_stats(vm, type, &total, &freemb) != 0) continue;
        if (total <= 0) continue;
        int used = total - freemb;
        if (type >= 1 && type <= 2) {
            g_psvh_mem_total[vm][type] = total;
            g_psvh_mem_used[vm][type] = used;
        }
        if (used > best_used) { best_used = used; best_total = total; }
    }
    if (best_used < 0) return false;
    *total_out = best_total;
    *used_out = best_used;
    return true;
}

struct OverlayHudContext {
    MonoObject* hud_root = nullptr;
    MonoObject* bg_panel = nullptr;
    MonoObject* title_cells[METRIC_COUNT] = {nullptr};
    MonoObject* metric_cells[METRIC_COUNT] = {nullptr};
    MonoObject* metric_val_labels[METRIC_COUNT] = {nullptr};
    MonoObject* sep_cells[METRIC_COUNT] = {nullptr};
    int active_metric_count = 0;
};

static MonoObject* create_hud_cell(MonoDomain* domain, MonoClass* panel_class,
                                   MonoObject* root, const char* name,
                                   float x, float y, float w, float h) {
    MonoObject* cell = mono_object_new(domain, panel_class);
    if (!cell) return nullptr;
    mono_runtime_object_init(cell);

    float safe_w = (w < 200.0f) ? 200.0f : w;
    Set_Property(panel_class, cell, "Name", mono_string_new(domain, name));
    Set_Property(panel_class, cell, "X", x);
    Set_Property(panel_class, cell, "Y", y);
    Set_Property(panel_class, cell, "Width", safe_w);
    Set_Property(panel_class, cell, "Height", h);
    Set_Property(panel_class, cell, "BackgroundVisibility", false);
    Widget_Append_Child(root, cell);
    return cell;
}

static MonoObject* create_hud_label(MonoDomain* domain, MonoClass* label_class,
                                    MonoObject* parent, const char* name,
                                    float x, float y, float w, float h,
                                    const char* text, MonoObject* font,
                                    float r, float g, float b, float a = 1.0f) {
    MonoObject* label = mono_object_new(domain, label_class);
    if (!label) return nullptr;
    mono_runtime_object_init(label);

    float safe_w = (w < 200.0f) ? 200.0f : w;
    Set_Property(label_class, label, "Name", mono_string_new(domain, name));
    Set_Property(label_class, label, "PositionType", 1);
    Set_Property(label_class, label, "MarginLeft", x);
    Set_Property(label_class, label, "MarginTop", y);
    Set_Property(label_class, label, "Width", safe_w);
    Set_Property(label_class, label, "Height", h);
    Set_Property(label_class, label, "Text", mono_string_new(domain, text));
    if (font) {
        Set_Property_Invoke(label_class, label, "Font", font);
    }
    Set_Property(label_class, label, "HorizontalAlignment", 0);
    Set_Property(label_class, label, "VerticalAlignment", 0);
    Set_Property(label_class, label, "FitWidthToText", false);
    Set_Property(label_class, label, "FitHeightToText", true);
    Set_Property(label_class, label, "NumberOfLines", 1);
    Set_Property(label_class, label, "EnableThemedTextShadow", true);

    MonoObject* text_color = CreateUIColor(r, g, b, a);
    if (text_color) {
        Set_Property_Invoke(label_class, label, "TextColor", text_color);
    }

    Widget_Append_Child(parent, label);
    return label;
}

/* PSVIETHOA: doi mau gia tri theo CAP DO.
 *
 * Bon doi tuong UIColor duoc tao MOT LAN roi dung lai: vong cap nhat chay
 * vai lan moi giay, tao moi moi lan la nem rac cho GC cua Mono khong can
 * thiet.
 *
 * Nguong nhiet  : <60 mat, <70 am, <80 nong, >=80 bao dong
 * Nguong tai CPU: <40 nhe, <70 vua, <90 nang, >=90 kich tran
 */
struct LevelColor { float r, g, b; };
static const LevelColor k_level_colors[4] = {
    {124 / 255.0f, 252 / 255.0f,  60 / 255.0f},  // xanh la — mat / nhe
    {255 / 255.0f, 221 / 255.0f,  64 / 255.0f},  // vang    — am / vua
    {255 / 255.0f, 158 / 255.0f,  38 / 255.0f},  // cam     — nong / nang
    {255 / 255.0f,  69 / 255.0f,  58 / 255.0f},  // do      — bao dong
};

static int level_for(float value, bool is_temp) {
    const float t1 = is_temp ? 60.0f : 40.0f;
    const float t2 = is_temp ? 70.0f : 70.0f;
    const float t3 = is_temp ? 80.0f : 90.0f;
    if (value < t1) return 0;
    if (value < t2) return 1;
    if (value < t3) return 2;
    return 3;
}

static void set_value_leveled(MetricType mt, MonoClass* label_class, MonoObject* label,
                              const char* text, float value, bool is_temp) {
    if (!label) return;
    Set_Property(label_class, label, "Text", mono_string_new(Root_Domain, text));
    /* Nguoi dung tat "doi mau theo muc" -> giu mau so lieu da chon luc dung
     * widget, khong ghi de TextColor nua. */
    if (!g_config.metrics[mt].val_auto) return;

    /* Tao doi tuong mau MOI moi lan. Lan truoc tao giu lai 4 doi tuong
     * UIColor dung chung cho moi khung — sai: khong co duong ghim (payload
     * nay khong resolve mono_gchandle_*), nen GC cua Mono don hoac doi cho
     * chung, lan sau gan vao TextColor la ra mau rac va chu BIEN MAT. Doan
     * code con lai cua du an cung tao moi moi lan, cu theo vay. */
    const LevelColor& c = k_level_colors[level_for(value, is_temp)];
    MonoObject* color = CreateUIColor(c.r, c.g, c.b, 1.0f);
    if (color) Set_Property_Invoke(label_class, label, "TextColor", color);
}

static void destroy_hud(MonoObject* root_widget, OverlayHudContext* ctx, MonoClass* widget_class) {
    (void)root_widget;
    if (!ctx) return;
    MonoMethod* remove_from_parent = widget_class ? mono_class_get_method_from_name(widget_class, "RemoveFromParent", 0) : nullptr;
    if (!remove_from_parent) {
        LOG_WARN("Widget.RemoveFromParent method not found!");
        return;
    }

    /* Single atomic RemoveFromParent on hud_root instead of 36 concurrent
     * mutations on live root_widget.m_children (prevents SceShellUI race crash). */
    MonoObject* exc = nullptr;
    if (ctx->hud_root) {
        mono_runtime_invoke(remove_from_parent, ctx->hud_root, nullptr, &exc);
        ctx->hud_root = nullptr;
    }
    ctx->bg_panel = nullptr;
    for (int i = 0; i < METRIC_COUNT; i++) {
        ctx->title_cells[i] = nullptr;
        ctx->metric_cells[i] = nullptr;
        ctx->sep_cells[i] = nullptr;
        ctx->metric_val_labels[i] = nullptr;
    }
    ctx->active_metric_count = 0;
    LOG_INFO("Previous HUD destroyed and detached from RootWidget successfully");
}

/* PSVIETHOA: kieu xep NGANG — moi chi so [NHAN gia tri] noi tiep nhau tren
 * mot hang, ngan bang "|" mau xam. Hang dai qua be ngang man hinh (tru le
 * hai ben) thi xuong dong. Tung dong canh trai / giua / phai theo pos_h.
 * O gia tri chi rong vua du cho gia tri dai nhat cua chinh chi so do (khong
 * phai cot chung nhu kieu doc), de hang khong bi ho lon. */
static const char* hud_title_for(MetricType mt, const char** def_val, int* h_len) {
    const char* title = "";
    const char* dv = "--";
    int len = 5;
    switch (mt) {
        case METRIC_FPS:      title = "FPS";  dv = "--";              len = 3;  break;
        case METRIC_CPU:      title = "CPU";  dv = "--°C";            len = 5;  break;
        case METRIC_CPU_LOAD: title = "LOAD"; dv = "--%";             len = 5;  break;
        case METRIC_CPU_CLK:  title = "CCLK"; dv = "---- MHz";        len = 8;  break;
        case METRIC_GPU:      title = "GPU";  dv = "--°C";            len = 5;  break;
        case METRIC_GPU_CLK:  title = "GCLK"; dv = "---- MHz";        len = 8;  break;
        case METRIC_RAM:      title = "RAM";  dv = "-- GB";           len = 9;  break;
        case METRIC_VRAM:     title = "VRAM"; dv = "-- GB";           len = 6;  break;
        case METRIC_SSD:      title = "SSD";  dv = "--°C";            len = 5;  break;
        case METRIC_FAN:      title = "FAN";  dv = "--%";             len = 5;  break;
        case METRIC_POWER:    title = "PWR";  dv = "--- W";           len = 5;  break;
        case METRIC_IP:       title = "IP";   dv = "---.---.---.---"; len = 13; break;
        default: break;
    }
    if (def_val) *def_val = dv;
    if (h_len) *h_len = len;
    return title;
}

static void build_hud_horizontal(MonoDomain* domain, MonoClass* panel_class,
                                 MonoClass* label_class, MonoObject* root_widget,
                                 OverlayHudContext* ctx, MonoObject* hud_font) {
    const float fs = (float)g_config.font_size;
    const float row_h = fs * 1.28f;
    const float char_w = fs * 0.66f;
    const float gap_title_val = fs * 0.40f;
    const float sep_w = fs * 1.20f;          /* khoang " | " giua hai chi so */

    float max_w = 1920.0f - 2.0f * g_config.offset_x;
    if (max_w < 400.0f) max_w = 400.0f;

    /* Luot 1: chia dong. */
    MetricType items[METRIC_COUNT];
    float t_w[METRIC_COUNT], v_w[METRIC_COUNT], x_in_line[METRIC_COUNT];
    int line_of[METRIC_COUNT];
    float line_w[METRIC_COUNT] = {0};
    int n = 0, lines = 0;
    float cursor = 0.0f;
    for (int i = 0; i < METRIC_COUNT; i++) {
        MetricType mt = (MetricType)g_config.order[i];
        if (mt < 0 || mt >= METRIC_COUNT) continue;
        if (!g_config.metrics[mt].enabled) continue;
        int h_len = 5;
        const char* title = hud_title_for(mt, nullptr, &h_len);
        t_w[n] = (float)strlen(title) * fs * 0.72f;
        v_w[n] = (float)h_len * char_w;
        float item_w = t_w[n] + gap_title_val + v_w[n];
        if (lines == 0) lines = 1;
        if (cursor > 0.0f && cursor + sep_w + item_w > max_w) {
            line_w[lines - 1] = cursor;
            lines++;
            cursor = 0.0f;
        }
        if (cursor > 0.0f) cursor += sep_w;
        x_in_line[n] = cursor;
        line_of[n] = lines - 1;
        cursor += item_w;
        items[n] = mt;
        n++;
    }
    if (n == 0) return;
    line_w[lines - 1] = cursor;

    const float block_h = (float)lines * row_h;
    float block_y = g_config.position_vertical == 1
        ? 1080.0f - block_h - g_config.offset_y : g_config.offset_y;
    if (block_y < 0.0f) block_y = 0.0f;

    float line_x[METRIC_COUNT];
    float min_x = 1920.0f, max_r = 0.0f;
    for (int l = 0; l < lines; l++) {
        if (g_config.position_horizontal == 1)      line_x[l] = (1920.0f - line_w[l]) * 0.5f;
        else if (g_config.position_horizontal == 2) line_x[l] = 1920.0f - line_w[l] - g_config.offset_x;
        else                                        line_x[l] = g_config.offset_x;
        if (line_x[l] < 0.0f) line_x[l] = 0.0f;
        if (line_x[l] < min_x) min_x = line_x[l];
        if (line_x[l] + line_w[l] > max_r) max_r = line_x[l] + line_w[l];
    }

    ctx->bg_panel = nullptr;
    if (g_config.bg_visible) {
        ctx->bg_panel = mono_object_new(domain, panel_class);
        if (ctx->bg_panel) {
            mono_runtime_object_init(ctx->bg_panel);
            Set_Property(panel_class, ctx->bg_panel, "Name", mono_string_new(domain, "id_onion_overlay_bg"));
            Set_Property(panel_class, ctx->bg_panel, "X", min_x - 12.0f);
            Set_Property(panel_class, ctx->bg_panel, "Y", block_y - 6.0f);
            Set_Property(panel_class, ctx->bg_panel, "Width", max_r - min_x + 24.0f);
            Set_Property(panel_class, ctx->bg_panel, "Height", block_h + 12.0f);
            MonoObject* bg_color = CreateUIColor(g_config.bg_r, g_config.bg_g, g_config.bg_b, g_config.bg_opacity);
            if (bg_color) Set_Property_Invoke(panel_class, ctx->bg_panel, "BackgroundColor", bg_color);
            Set_Property(panel_class, ctx->bg_panel, "BackgroundVisibility", true);
            Set_Property(panel_class, ctx->bg_panel, "BackgroundOpacity", 1.0f);
            Set_Property(panel_class, ctx->bg_panel, "BackgroundStyle", 1);
            Widget_Append_Child(root_widget, ctx->bg_panel);
        }
    }

    /* Luot 2: tao widget. */
    for (int k = 0; k < n; k++) {
        MetricType mt = items[k];
        const char* def_val = "--";
        const char* title = hud_title_for(mt, &def_val, nullptr);
        const float x = line_x[line_of[k]] + x_in_line[k];
        const float y = block_y + (float)line_of[k] * row_h;
        const char* key = metric_type_to_str(mt);
        char name[64];

        if (x_in_line[k] > 0.0f) {
            snprintf(name, sizeof(name), "id_%s_scell", key);
            MonoObject* scell = create_hud_cell(domain, panel_class, root_widget, name,
                                                x - sep_w, y, sep_w, row_h);
            ctx->sep_cells[mt] = scell;
            if (scell) {
                snprintf(name, sizeof(name), "id_%s_sep", key);
                create_hud_label(domain, label_class, scell, name,
                                 sep_w * 0.36f, 0.0f, sep_w, row_h, "|", hud_font,
                                 0.55f, 0.60f, 0.68f, 1.0f);
            }
        }

        snprintf(name, sizeof(name), "id_%s_tcell", key);
        MonoObject* tcell = create_hud_cell(domain, panel_class, root_widget, name,
                                            x, y, t_w[k], row_h);
        ctx->title_cells[mt] = tcell;
        if (tcell) {
            snprintf(name, sizeof(name), "id_%s_lbl", key);
            create_hud_label(domain, label_class, tcell, name,
                             0.0f, 0.0f, t_w[k], row_h, title, hud_font,
                             g_config.metrics[mt].r, g_config.metrics[mt].g,
                             g_config.metrics[mt].b, 1.0f);
        }

        snprintf(name, sizeof(name), "id_%s_vcell", key);
        MonoObject* vcell = create_hud_cell(domain, panel_class, root_widget, name,
                                            x + t_w[k] + gap_title_val, y, v_w[k], row_h);
        ctx->metric_cells[mt] = vcell;
        if (vcell) {
            snprintf(name, sizeof(name), "id_%s_val", key);
            ctx->metric_val_labels[mt] = create_hud_label(domain, label_class, vcell, name,
                                                          0.0f, 0.0f, v_w[k], row_h,
                                                          def_val, hud_font,
                                                          g_config.metrics[mt].vr, g_config.metrics[mt].vg,
                                                          g_config.metrics[mt].vb, 1.0f);
        }
    }
    ctx->active_metric_count = n;
    LOG_INFO("HUD ngang: %d chi so, %d dong, Y=%.1f", n, lines, block_y);
}

static void build_hud(MonoDomain* domain, MonoImage* pui_img,
                      MonoClass* widget_class, MonoClass* panel_class, MonoClass* label_class,
                      MonoObject* root_widget, OverlayHudContext* ctx) {
    if (!domain || !root_widget || !panel_class || !label_class || !ctx) return;

    for (int i = 0; i < METRIC_COUNT; i++) {
        ctx->title_cells[i] = nullptr;
        ctx->metric_cells[i] = nullptr;
        ctx->metric_val_labels[i] = nullptr;
        ctx->sep_cells[i] = nullptr;
    }
    ctx->hud_root = nullptr;
    ctx->bg_panel = nullptr;
    ctx->active_metric_count = 0;

    if (!g_config.enabled) {
        LOG_INFO("Overlay is disabled in config. Skipping HUD creation.");
        return;
    }

    /* Build all HUD widgets inside a DETACHED 1920x1080 container first (pinned on
     * stack via ctx->hud_root), then append to live root_widget in ONE atomic call! */
    MonoObject* hroot = mono_object_new(domain, panel_class);
    if (!hroot) return;
    ctx->hud_root = hroot;
    mono_runtime_object_init(hroot);
    Set_Property(panel_class, hroot, "Name", mono_string_new(domain, "id_psvh_hud_root"));
    Set_Property(panel_class, hroot, "X", 0.0f);
    Set_Property(panel_class, hroot, "Y", 0.0f);
    Set_Property(panel_class, hroot, "Width", 1920.0f);
    Set_Property(panel_class, hroot, "Height", 1080.0f);
    Set_Property(panel_class, hroot, "BackgroundVisibility", false);

    /* PSVIETHOA: xep COT DOC kieu MSI Afterburner / RTSS thay vi mot thanh
     * ngang chay het be rong man hinh. Moi do mot dong:
     *
     *     [NHAN]   [gia tri]
     *
     * Nhan canh trai trong cot nhan, gia tri canh trai trong cot gia tri,
     * hai cot deu rong bang phan tu dai nhat nen cac dong thang hang. Khong
     * con dau "|" vi xep doc thi khong can ngan cach. */
    const float row_h = (float)g_config.font_size * 1.28f;
    float block_y = 0.0f;  // dat sau khi biet so dong

    // 2. Font
    MonoObject* hud_font = CreateUIFont(g_config.font_size, 1, 900);
    if (g_config.hud_layout == 1) {
        build_hud_horizontal(domain, panel_class, label_class, hroot, ctx, hud_font);
        Widget_Append_Child(root_widget, hroot);
        return;
    }
    float scale = (float)g_config.font_size / 18.0f;
    float char_w = (float)g_config.font_size * 0.70f;
    float gap_title_val = 8.0f * scale;
    float label_margin_top = (g_config.bar_height - (float)g_config.font_size) * 0.5f - 1.0f;
    if (label_margin_top < 0.0f) label_margin_top = 0.0f;

    // Calculate total width of enabled metrics
    float total_content_w = 0.0f;
    int enabled_count = 0;
    float title_widths[METRIC_COUNT] = {0};
    float val_widths[METRIC_COUNT] = {0};

    for (int i = 0; i < METRIC_COUNT; i++) {
        MetricType mt = (MetricType)g_config.order[i];
        if (mt < 0 || mt >= METRIC_COUNT) continue;
        if (!g_config.metrics[mt].enabled) continue;

        const char* title = "";
        int val_len = 0;
        switch (mt) {
            case METRIC_FPS:      title = "FPS";  val_len = 5; break;
            case METRIC_CPU:      title = "CPU";  val_len = 5; break;
            case METRIC_CPU_LOAD: title = "LOAD"; val_len = 5; break;
            case METRIC_CPU_CLK:  title = "CCLK"; val_len = 9; break;
            case METRIC_GPU:      title = "GPU";  val_len = 5; break;
            case METRIC_GPU_CLK:  title = "GCLK"; val_len = 9; break;
            case METRIC_RAM:      title = "RAM";  val_len = 10; break;
            case METRIC_VRAM:     title = "VRAM"; val_len = 9; break;
            case METRIC_SSD:      title = "SSD";  val_len = 5; break;
            case METRIC_FAN:      title = "FAN";  val_len = 5; break;
            case METRIC_POWER:    title = "PWR";  val_len = 6; break;
            case METRIC_IP:       title = "IP";   val_len = 16; break;
            default: break;
        }
        float t_w = (float)strlen(title) * char_w + 6.0f * scale;
        float v_w = (float)val_len * char_w + 8.0f * scale;

        title_widths[mt] = t_w;
        val_widths[mt] = v_w;
        enabled_count++;
    }

    /* Hai cot rong bang phan tu dai nhat -> cac dong thang hang nhau. */
    float title_col_w = 0.0f, value_col_w = 0.0f;
    for (int i = 0; i < METRIC_COUNT; i++) {
        MetricType mt = (MetricType)g_config.order[i];
        if (mt < 0 || mt >= METRIC_COUNT) continue;
        if (!g_config.metrics[mt].enabled) continue;
        if (title_widths[mt] > title_col_w) title_col_w = title_widths[mt];
        if (val_widths[mt] > value_col_w) value_col_w = val_widths[mt];
    }
    total_content_w = title_col_w + gap_title_val + value_col_w;

    /* PSVIETHOA: le hoan toan do offset_x/offset_y quyet dinh, khong con
     * cong them 24px cung nhu ban goc — co vay dat offset nho moi that su
     * sat duoc vao goc man hinh. Goc duoi/phai thi le tinh nguoc vao trong.
     *
     * Bon goc = pos_v (0 tren / 1 duoi) x pos_h (0 trai / 2 phai);
     * pos_h = 1 van la canh giua neu ai muon. */
    const float block_h = (float)enabled_count * row_h;
    if (g_config.position_vertical == 1) {   // duoi
        block_y = 1080.0f - block_h - g_config.offset_y;
    } else {                                  // tren
        block_y = g_config.offset_y;
    }
    if (block_y < 0.0f) block_y = 0.0f;

    float origin_x;
    if (g_config.position_horizontal == 1) {        // giua
        origin_x = (1920.0f - total_content_w) * 0.5f;
    } else if (g_config.position_horizontal == 2) { // phai
        origin_x = 1920.0f - total_content_w - g_config.offset_x;
    } else {                                        // trai
        origin_x = g_config.offset_x;
    }
    if (origin_x < 0.0f) origin_x = 0.0f;

    /* PSVIETHOA: mac dinh KHONG co nen — chu doc duoc nho vien bong cua
     * chinh Label (EnableThemedTextShadow), dung cach RTSS lam. Van giu
     * duong ve nen de cai nut bat/tat tren trang web khong thanh nut chet;
     * neu co bat thi tam nen chi om lay khoi chu chu khong keo het be rong
     * man hinh nhu ban goc. */
    ctx->bg_panel = nullptr;
    if (g_config.bg_visible) {
        ctx->bg_panel = mono_object_new(domain, panel_class);
        if (ctx->bg_panel) {
            mono_runtime_object_init(ctx->bg_panel);
            Set_Property(panel_class, ctx->bg_panel, "Name", mono_string_new(domain, "id_onion_overlay_bg"));
            Set_Property(panel_class, ctx->bg_panel, "X", origin_x - 10.0f);
            Set_Property(panel_class, ctx->bg_panel, "Y", block_y - 6.0f);
            Set_Property(panel_class, ctx->bg_panel, "Width", total_content_w + 20.0f);
            Set_Property(panel_class, ctx->bg_panel, "Height", block_h + 12.0f);

            MonoObject* bg_color = CreateUIColor(g_config.bg_r, g_config.bg_g, g_config.bg_b, g_config.bg_opacity);
            if (bg_color) {
                Set_Property_Invoke(panel_class, ctx->bg_panel, "BackgroundColor", bg_color);
            }
            Set_Property(panel_class, ctx->bg_panel, "BackgroundVisibility", true);
            Set_Property(panel_class, ctx->bg_panel, "BackgroundOpacity", 1.0f);
            Set_Property(panel_class, ctx->bg_panel, "BackgroundStyle", 1);
            Widget_Append_Child(hroot, ctx->bg_panel);
        }
    }

    // 3. Create items in configured order with separate cells for Title and Value
    int placed_count = 0;
    for (int i = 0; i < METRIC_COUNT; i++) {
        MetricType mt = (MetricType)g_config.order[i];
        if (mt < 0 || mt >= METRIC_COUNT) continue;
        if (!g_config.metrics[mt].enabled) continue;

        const char* title = "";
        const char* def_val = "--";
        switch (mt) {
            case METRIC_FPS:      title = "FPS";  def_val = "--"; break;
            case METRIC_CPU:      title = "CPU";  def_val = "--°C"; break;
            case METRIC_CPU_LOAD: title = "LOAD"; def_val = "--%"; break;
            case METRIC_CPU_CLK:  title = "CCLK"; def_val = "---- MHz"; break;
            case METRIC_GPU:      title = "GPU";  def_val = "--°C"; break;
            case METRIC_GPU_CLK:  title = "GCLK"; def_val = "---- MHz"; break;
            case METRIC_RAM:      title = "RAM";  def_val = "-- GB"; break;
            case METRIC_VRAM:     title = "VRAM"; def_val = "-- GB"; break;
            case METRIC_SSD:      title = "SSD";  def_val = "--°C"; break;
            case METRIC_FAN:      title = "FAN";  def_val = "--%"; break;
            case METRIC_POWER:    title = "PWR";  def_val = "--- W"; break;
            case METRIC_IP:       title = "IP";   def_val = "---.---.---.---"; break;
            default: break;
        }

        /* Gia tri thuong mau VANG. Rieng nhiet va LOAD thi mau nay chi la
         * mau luc moi dung widget — moi lan cap nhat set_value_leveled()
         * ghi de bang mau theo cap do. */
        float vr = g_config.metrics[mt].vr, vg = g_config.metrics[mt].vg,
              vb = g_config.metrics[mt].vb;

        const float row_y = block_y + (float)placed_count * row_h;

        // 1. O chua NHAN, gan vao container hroot
        char title_cell_name[64];
        snprintf(title_cell_name, sizeof(title_cell_name), "id_%s_tcell", metric_type_to_str(mt));
        MonoObject* tcell = create_hud_cell(domain, panel_class, hroot, title_cell_name,
                                            origin_x, row_y, title_col_w, row_h);
        ctx->title_cells[mt] = tcell;
        if (tcell) {
            char title_name[64];
            snprintf(title_name, sizeof(title_name), "id_%s_lbl", metric_type_to_str(mt));
            create_hud_label(domain, label_class, tcell, title_name,
                             0.0f, 0.0f, title_col_w, row_h,
                             title, hud_font,
                             g_config.metrics[mt].r, g_config.metrics[mt].g, g_config.metrics[mt].b, 1.0f);
        }

        // 2. O chua GIA TRI, cung dong, lech sang phai mot cot
        char val_cell_name[64];
        snprintf(val_cell_name, sizeof(val_cell_name), "id_%s_vcell", metric_type_to_str(mt));
        MonoObject* vcell = create_hud_cell(domain, panel_class, hroot, val_cell_name,
                                            origin_x + title_col_w + gap_title_val, row_y,
                                            value_col_w, row_h);
        ctx->metric_cells[mt] = vcell;
        if (vcell) {
            char val_name[64];
            snprintf(val_name, sizeof(val_name), "id_%s_val", metric_type_to_str(mt));
            ctx->metric_val_labels[mt] = create_hud_label(domain, label_class, vcell, val_name,
                                                          0.0f, 0.0f, value_col_w, row_h,
                                                          def_val, hud_font,
                                                          vr, vg, vb, 1.0f);
        }

        /* Khong con o ngan cach "|": xep doc thi khong can. */
        ctx->sep_cells[mt] = nullptr;
        placed_count++;
    }

    ctx->active_metric_count = placed_count;
    Widget_Append_Child(root_widget, hroot);
    LOG_INFO("HUD doc: %d dong, X=%.1f Y=%.1f, cot nhan=%.1f cot gia tri=%.1f",
             placed_count, origin_x, block_y, title_col_w, value_col_w);
    (void)label_margin_top;
    (void)scale;
}

static float parse_float_simple(const char* s) {
    if (!s) return 0.0f;
    float res = 0.0f;
    float fact = 1.0f;
    bool point = false;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    for (; *s; s++) {
        if (*s == '.') {
            point = true;
            continue;
        }
        int d = *s - '0';
        if (d >= 0 && d <= 9) {
            if (point) fact /= 10.0f;
            res = res * 10.0f + (float)d;
        } else {
            break;
        }
    }
    return res * fact;
}

struct OrbisKernelTimespec {
    int64_t tv_sec;
    int64_t tv_nsec;
};

struct Proc_Stats {
    int32_t lo_data;
    uint32_t td_tid;
    OrbisKernelTimespec user_cpu_usage_time;
    OrbisKernelTimespec system_cpu_usage_time;
};

struct thread_usages {
    OrbisKernelTimespec current_time;
    int Thread_Count;
    char padding0[0x4];
    Proc_Stats Threads[3072];
};

static float s_cpu_usage_pct = 0.0f;

static float sample_cpu_load(void) {
    /* Do tai CPU TOAN MAY, khong phai cua rieng SceShellUI.
     *
     * Cach cu dung sceKernelGetCpuUsage: goi tu trong SceShellUI thi ham do
     * CHI tra ve thread cua chinh tien trinh do, nen game chay o tien trinh
     * khac la LOAD ra 0%. `kern.cp_time` thi PS5 khong co (errno 2).
     *
     * Cach nay: sysctl KERN_PROC_PROC lay moi tien trinh, cong `ki_runtime`.
     * Do tren may that cho thay tong luon dung bang so CPU (16.03 loi tren
     * 16 CPU), va rieng tien trinh ten "idle" chiem phan nhan roi
     * (13.79 loi). Nen:
     *
     *     tai = (1 - d_idle / d_tong) x 100
     *
     * Lay ti le nen khong can biet so CPU, va khong bao gio vuot 100%.
     *
     * Luu y: phai nhay buoc bang `ki_structsize` o dau moi ban ghi, KHONG
     * dung sizeof(struct kinfo_proc) — kich thuoc trong header SDK (1088)
     * khong chac bang cai kernel tra ve, dung sai la doc ra rong het.
     */
    static unsigned char s_proc_buffer[320 * 1024];
    static unsigned long long s_prev_total = 0, s_prev_idle = 0;
    static bool s_have_prev = false;

    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t size = sizeof(s_proc_buffer);
    if (__syscall(202 /* SYS___sysctl */, mib, 4, s_proc_buffer, &size,
                  (void *)0, (size_t)0) != 0) {
        return s_cpu_usage_pct;
    }

    unsigned long long total = 0, idle = 0;
    size_t offset = 0;
    while (offset + sizeof(int) <= size) {
        const unsigned char *record = s_proc_buffer + offset;
        int structsize = 0;
        memcpy(&structsize, record, sizeof(structsize));
        if (structsize <= 0 || offset + (size_t)structsize > size) break;

        const struct kinfo_proc *proc = (const struct kinfo_proc *)record;
        unsigned long long runtime = (unsigned long long)proc->ki_runtime;
        total += runtime;
        if (strcmp(proc->ki_comm, "idle") == 0) idle += runtime;

        offset += (size_t)structsize;
    }

    if (total == 0) return s_cpu_usage_pct;

    if (!s_have_prev) {
        s_prev_total = total;
        s_prev_idle = idle;
        s_have_prev = true;
        return s_cpu_usage_pct;
    }

    unsigned long long d_total = total > s_prev_total ? total - s_prev_total : 0;
    unsigned long long d_idle = idle > s_prev_idle ? idle - s_prev_idle : 0;
    s_prev_total = total;
    s_prev_idle = idle;

    /* Khoang qua ngan thi ti le nhieu nhieu, giu lai gia tri cu. */
    if (d_total < 50000ULL) return s_cpu_usage_pct;
    if (d_idle > d_total) d_idle = d_total;

    double load = (1.0 - (double)d_idle / (double)d_total) * 100.0;
    if (load < 0.0) load = 0.0;
    if (load > 100.0) load = 100.0;
    s_cpu_usage_pct = (float)load;
    return s_cpu_usage_pct;
}

struct DceIoctlArg {
    uint64_t selector;
    uint64_t mask;
    uint64_t output;
    uint64_t reserved[3];
};

static int s_dce_fd = -1;
static uint64_t s_prev_flip_count = 0;
static uint64_t s_prev_time_ns = 0;
static float s_dce_fps = 0.0f;
static bool s_dce_logged_open = false;
static bool s_dce_logged_ioctl = false;
static int s_fps_source_logged = -1;

static float sample_dce_hardware_fps(void) {
    if (!ptr_syscall) return 0.0f;
    if (s_dce_fd < 0 && !s_dce_logged_open) {
        s_dce_fd = (int)__syscall(5 /* SYS_open */, "/dev/dce", 2 /* O_RDWR */, 0);
        if (s_dce_fd < 0) {
            s_dce_fd = (int)__syscall(5 /* SYS_open */, "/dev/dce", 0 /* O_RDONLY */, 0);
        }
        LOG_INFO("DCE: open(/dev/dce) -> fd=%d", s_dce_fd);
        s_dce_logged_open = true;
    }
    if (s_dce_fd >= 0) {
        uint8_t out[0x60];
        memset(out, 0, sizeof(out));

        DceIoctlArg arg;
        memset(&arg, 0, sizeof(arg));
        arg.selector = 0x10000000AULL;
        arg.mask = 0x8000000000ULL;
        arg.output = (uint64_t)out;

        int rc = -1;
        if (sys_ioctl) {
            rc = sys_ioctl(s_dce_fd, 0x80308217UL, &arg);
            if (rc != 0) {
                rc = sys_ioctl(s_dce_fd, (unsigned long)0xFFFFFFFF80308217ULL, &arg);
            }
        }
        if (rc != 0) {
            long sys_rc = __syscall(54 /* SYS_ioctl */, s_dce_fd, 0x80308217UL, &arg);
            if (sys_rc != 0) {
                sys_rc = __syscall(54 /* SYS_ioctl */, s_dce_fd, 0xFFFFFFFF80308217UL, &arg);
            }
            if (sys_rc == 0) rc = 0;
        }

        if (!s_dce_logged_ioctl) {
            uint64_t initial_count = *(uint64_t*)(out + 8);
            LOG_INFO("DCE: ioctl result rc=%d, initial flip_count=%llu (sys_ioctl=%p)",
                     rc, (unsigned long long)initial_count, (void*)sys_ioctl);
            s_dce_logged_ioctl = true;
        }

        if (rc == 0) {
            uint64_t flip_count = *(uint64_t*)(out + 8);
            struct { long tv_sec; long tv_nsec; } ts = {0, 0};
            // FreeBSD CLOCK_MONOTONIC is 4 (not 1!). 1 is CLOCK_VIRTUAL.
            if (sceKernelClockGettime) {
                sceKernelClockGettime(4 /* CLOCK_MONOTONIC */, &ts);
            } else {
                __syscall(232 /* SYS_clock_gettime */, 4, &ts);
            }
            if (ts.tv_sec == 0 && ts.tv_nsec == 0) {
                if (sceKernelClockGettime) {
                    sceKernelClockGettime(0 /* CLOCK_REALTIME */, &ts);
                } else {
                    __syscall(232, 0, &ts);
                }
            }
            uint64_t now_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;

            if (s_prev_time_ns != 0 && now_ns > s_prev_time_ns) {
                double dt = (double)(now_ns - s_prev_time_ns) * 1e-9;
                if (dt >= 0.20) {
                    if (flip_count >= s_prev_flip_count) {
                        uint64_t delta = flip_count - s_prev_flip_count;
                        float raw = (float)((double)delta / dt);
                        if (raw >= 0.0f && raw <= 245.0f) {
                            s_dce_fps = raw;
                        }
                    }
                    s_prev_flip_count = flip_count;
                    s_prev_time_ns = now_ns;
                }
            } else {
                s_prev_flip_count = flip_count;
                s_prev_time_ns = now_ns;
            }
            return s_dce_fps;
        }
    }
    return 0.0f;
}

static float get_fps_reading(void) {
    if (!ptr_syscall) return 0.0f;

    // 1. Try reading OnionHEN / kstuff seqlock sampler file
    const char* sample_paths[] = {
        "/system_tmp/onionhen/fps_sample",
        "/system_tmp/fps_sample"
    };
    for (size_t i = 0; i < sizeof(sample_paths) / sizeof(sample_paths[0]); i++) {
        long fd = __syscall(5, sample_paths[i], 0 /* O_RDONLY */, 0);
        if (fd >= 0) {
            uint8_t buf[128] = {0};
            long n = __syscall(3, fd, buf, sizeof(buf));
            __syscall(6, fd);
            if (n >= 32) {
                uint32_t magic = *(uint32_t*)buf;
                if (magic == 0x4F465053u) { /* 'OFPS' */
                    uint8_t valid = buf[12];
                    if (valid) {
                        float fps = *(float*)(buf + 16);
                        if (fps > 0.0f && fps <= 245.0f) {
                            if (s_fps_source_logged != 1) {
                                LOG_INFO("FPS source: seqlock file %s (fps=%.1f)", sample_paths[i], fps);
                                s_fps_source_logged = 1;
                            }
                            return fps;
                        }
                    }
                }
            }
        }
    }

    // 2. Try reading /system_tmp or /data txt files
    const char* txt_paths[] = {
        "/system_tmp/ps5_fps.txt",
        "/system_tmp/fps.txt",
        "/data/overlay/fps.txt"
    };
    for (size_t i = 0; i < sizeof(txt_paths) / sizeof(txt_paths[0]); i++) {
        long fd = __syscall(5, txt_paths[i], 0 /* O_RDONLY */, 0);
        if (fd >= 0) {
            char txt[32] = {0};
            long n = __syscall(3, fd, txt, sizeof(txt) - 1);
            __syscall(6, fd);
            if (n > 0) {
                float f = parse_float_simple(txt);
                if (f > 0.0f && f <= 245.0f) {
                    if (s_fps_source_logged != 2) {
                        LOG_INFO("FPS source: txt file %s (fps=%.1f)", txt_paths[i], f);
                        s_fps_source_logged = 2;
                    }
                    return f;
                }
            }
        }
    }

    // 3. Hardware Display Controller Engine fallback (/dev/dce flip counter)
    float dce_fps = sample_dce_hardware_fps();
    if (dce_fps > 0.0f && dce_fps <= 245.0f) {
        if (s_fps_source_logged != 3) {
            LOG_INFO("FPS source: /dev/dce hardware flips active (fps=%.1f)", dce_fps);
            s_fps_source_logged = 3;
        }
        return dce_fps;
    }

    return 0.0f;
}

static void* payload_thread_main(void* arg) {
    (void)arg;
    // Allow SceShellUI threads to settle after ptrace detach before touching internal Mono state
    usleep(300000); // 300ms safety stabilization delay

    const pid_t pid = getpid();
    LOG_INFO("PS5 Overlay Payload thread started in SceShellUI (PID: %d)", pid);

    uintptr_t libkernelsys_mb = 0;
    LOG_INFO("Getting module handle for libkernel_sys.sprx...");
    int libkernelsys = get_module_handle(pid, "libkernel_sys.sprx", &libkernelsys_mb);
    if (libkernelsys <= 0) {
        LOG_ERROR("Failed to get module handle for libkernel_sys.sprx");
        return nullptr;
    }
    LOG_INFO("libkernel_sys.sprx: handle=%d, mapbase=0x%lx", libkernelsys, (unsigned long)libkernelsys_mb);

    if (g_bargs.mprotect_addr) {
        sceKernelMprotect = (int(*)(void*, size_t, int))g_bargs.mprotect_addr;
    } else {
        *(void**)&sceKernelMprotect = resolve_symbol(libkernelsys, libkernelsys_mb, "sceKernelMprotect");
    }
    LOG_INFO("sceKernelMprotect resolved: %p", (void*)sceKernelMprotect);

    char probe[100];
    has_hv_bypass = (sceKernelMprotect && sceKernelMprotect(probe, sizeof(probe), 7) == 0);
    LOG_INFO("sceKernelMprotect test: has_hv_bypass=%d", has_hv_bypass ? 1 : 0);

    LOG_INFO("Resolving telemetry symbols...");
    resolve_telemetry_symbols(pid, libkernelsys, libkernelsys_mb);

    uintptr_t libmono_mb = 0;
    LOG_INFO("Getting module handle for libmonosgen-2.0.sprx...");
    int libmono = get_module_handle(pid, "libmonosgen-2.0.sprx", &libmono_mb);
    if (libmono <= 0 && libmono_mb == 0) {
        LOG_ERROR("Failed to get module handle for libmonosgen-2.0.sprx");
        return nullptr;
    }
    LOG_INFO("libmonosgen-2.0.sprx: handle=%d, mapbase=0x%lx", libmono, (unsigned long)libmono_mb);
    g_libmono_mapbase = libmono_mb;

    LOG_INFO("Resolving mono symbols...");
    if (!resolve_mono_symbols(libmono, libmono_mb)) {
        LOG_ERROR("Failed to resolve mono symbols");
        return nullptr;
    }
    LOG_INFO("Mono symbols resolved successfully");

    // Critical: Attach native worker pthread to Mono runtime before calling Mono functions
    if (!Root_Domain) {
        Root_Domain = mono_get_root_domain();
    }
    if (!Root_Domain) {
        LOG_ERROR("Root domain is NULL!");
        return nullptr;
    }
    LOG_INFO("Root Domain: %p. Attaching worker pthread...", Root_Domain);
    void* attached_mono_thread = mono_thread_attach(Root_Domain);
    auto detach_mono_worker = [&]() {
        void* mt = attached_mono_thread;
        if (!mt && mono_thread_current) mt = mono_thread_current();
        if (mono_thread_detach && mt) {
            LOG_INFO("Detaching worker pthread (%p) from Mono SGen GC...", mt);
            mono_thread_detach(mt);
            attached_mono_thread = nullptr;
        }
    };
    LOG_INFO("Attached worker pthread (%p) to Mono Root Domain (%p)", attached_mono_thread, Root_Domain);

    // Load Core dll and patch main thread check
    LOG_INFO("Loading Sce.PlayStation.Core.dll...");
    Core_img = getDLLimage("Sce.PlayStation.Core.dll");
    if (!Core_img) {
        LOG_ERROR("Failed to load Sce.PlayStation.Core.dll");
        detach_mono_worker();
        return nullptr;
    }
    LOG_INFO("Patching Main thread Check in Core.dll...");
    Patch_Main_thread_Check(Core_img);

    LOG_INFO("Loading PUI and AppSystem assemblies...");
    for (int retry = 0; retry < 15 && (!pui_img || !AppSystem_img); retry++) {
        if (!pui_img) pui_img = getDLLimage("Sce.PlayStation.PUI.dll");
        if (!AppSystem_img) AppSystem_img = getDLLimage("Sce.Vsh.ShellUI.AppSystem.dll");
        if (!pui_img || !AppSystem_img) {
            LOG_INFO("Waiting for PUI / AppSystem assemblies (%d/15)...", retry + 1);
            sleep(1);
        }
    }

    if (!pui_img || !AppSystem_img) {
        LOG_ERROR("Failed to load required Mono assemblies (pui=%p, AppSystem=%p)", pui_img, AppSystem_img);
        detach_mono_worker();
        return nullptr;
    }
    LOG_INFO("Assemblies loaded: pui=%p, AppSystem=%p", pui_img, AppSystem_img);

    MonoClass* layer_mgr_class = mono_class_from_name(AppSystem_img, "Sce.Vsh.ShellUI.AppSystem", "LayerManager");
    MonoClass* scene_class = mono_class_from_name(pui_img, "Sce.PlayStation.PUI.UI2", "Scene");
    MonoClass* widget_class = mono_class_from_name(pui_img, "Sce.PlayStation.PUI.UI2", "Widget");
    MonoClass* panel_class = mono_class_from_name(pui_img, "Sce.PlayStation.PUI.UI2", "Panel");
    MonoClass* label_class = mono_class_from_name(pui_img, "Sce.PlayStation.PUI.UI2", "Label");

    if (!layer_mgr_class || !scene_class || !widget_class || !panel_class || !label_class) {
        LOG_ERROR("Required PUI classes not found in assemblies!");
        detach_mono_worker();
        return nullptr;
    }

    MonoMethod* find_scene = mono_class_get_method_from_name(layer_mgr_class, "FindContainerSceneByPath", 1);
    MonoProperty* root_prop = mono_class_get_property_from_name(scene_class, "RootWidget");
    MonoMethod* get_root = root_prop ? mono_property_get_get_method(root_prop) : nullptr;

    if (!find_scene || !get_root) {
        LOG_ERROR("FindContainerSceneByPath or RootWidget property getter not found!");
        detach_mono_worker();
        return nullptr;
    }

    // Signal readiness via /system_tmp/ps5_overlay_ready
    long rfd = __syscall(5, "/system_tmp/ps5_overlay_ready", 0x0209 /* O_WRONLY|O_CREAT|O_TRUNC */, 0666);
    if (rfd >= 0) {
        char pid_str[16];
        int plen = snprintf(pid_str, sizeof(pid_str), "%d\n", pid);
        if (plen > 0) __syscall(4, rfd, pid_str, plen);
        __syscall(6, rfd);
    }

    // Doc cau hinh tu /data/PSVIETHOA/config.ini (chua co thi tao mac dinh)
    config_load(&g_config, PSVH_CONFIG_PATH);
    psvh_lang_refresh(); /* tieng Viet neu may de tieng Viet, con lai tieng Anh */

    // Launch embedded HTTP web server on non-standard port (default 8386, configurable in config.ini)
    int web_port = (g_config.web_port >= 1024 && g_config.web_port <= 65535) ? g_config.web_port : 8386;
    if (g_bargs.pthread_create_addr) {
        LOG_INFO("Starting embedded HTTP web settings server on port %d...", web_port);
        web_server_start(web_port, g_bargs.pthread_create_addr);
    } else {
        LOG_WARN("pthread_create_addr is null; cannot start web server");
    }

    LOG_INFO("Overlay ready! Entering continuous game monitoring loop in SceShellUI...");

    OverlayHudContext hud_ctx;
    /* PSVIETHOA: con tro widget cua menu cheat cung phai nam tren stack nhu
     * hud_ctx — GC cua Mono chi ghim doi tuong ma no thay tro tu stack cua
     * luong da attach. De trong bien static thi bi doi cho -> SIGSEGV. */
    PsvhCheatMenuRoots cheat_menu_roots;
    psvh_cheat_menu_bind_roots(&cheat_menu_roots);
    /* PSVIETHOA Thuyet Minh: khung vung + trinh chinh vung, cung ly do GC. */
    PsvhTmRoots tm_roots;
    psvh_tm_overlay_bind_roots(&tm_roots);
    /* Cung ly do: chuoi "Game" dung lai moi nhip phai song tren stack. */
    MonoString* game_str = mono_string_new(Root_Domain, "Game");
    /* PSVIETHOA: nhip thich ung (32 ms khi mo Menu/Editor, 80 ms khi choi game)
     * va chi do nhiet/kiem tra Scene moi ~1 giay de nhe va muot tren Slim & Pro. */
    int metric_accum_ms = 1000; /* trigger immediate sample & scene check on tick 0 */
    bool attached_to_game = false;
    MonoObject* last_attached_scene = nullptr;
    MonoObject* root_widget = nullptr;
    char live_ip[24] = "127.0.0.1";

    while (true) {
        if (g_should_unload) {
            LOG_INFO("Unload requested via Web UI! Cleaning up HUD and exiting payload thread...");
            if (attached_to_game && root_widget) {
                psvh_cheat_menu_destroy(root_widget, widget_class);
                psvh_tm_overlay_destroy(widget_class);
                destroy_hud(root_widget, &hud_ctx, widget_class);
            }
            memset(&hud_ctx, 0, sizeof(hud_ctx));
            memset(&cheat_menu_roots, 0, sizeof(cheat_menu_roots));
            memset(&tm_roots, 0, sizeof(tm_roots));
            game_str = nullptr;
            last_attached_scene = nullptr;
            root_widget = nullptr;
            if (s_dce_fd >= 0) {
                __syscall(6 /* SYS_close */, s_dce_fd);
                s_dce_fd = -1;
            }
            web_server_stop();
            /* PSVIETHOA: tra tay cam lai — de handle mo thi payload nap sau
             * khong mo duoc tay cam loai thuong nua. */
            psvh_pad_shutdown();
            psvh_fan_shutdown();
            __syscall(10 /* SYS_unlink */, "/system_tmp/ps5_overlay_ready");
            /* CRITICAL: Detach pthread khoi Mono SGen GC truoc khi thoat de lan
             * inject sau vao cung SceShellUI PID khong bi crash khi GC stop-world! */
            detach_mono_worker();
            usleep(300000);
            LOG_INFO("PS5 Overlay payload thread exiting cleanly.");
            return nullptr;
        }

        const bool one_sec = (metric_accum_ms >= 1000);
        if (one_sec) metric_accum_ms = 0;

        /* Chi goi FindContainerSceneByPath("Game") moi ~1 giay thay vi 20 lan/giay
         * de giam >90% chi phi mono_runtime_invoke tren ca PS5 Slim & PS5 Pro. */
        if (one_sec) {
            void* scene_args[1] = { game_str };
            MonoObject* exc = nullptr;
            MonoObject* game_scene = mono_runtime_invoke(find_scene, nullptr, scene_args, &exc);

            if (game_scene && game_scene != last_attached_scene) {
                LOG_INFO("Found active Game container scene: %p", game_scene);
                if (attached_to_game && root_widget) {
                    psvh_cheat_menu_destroy(root_widget, widget_class);
                    psvh_tm_overlay_destroy(widget_class);
                    destroy_hud(root_widget, &hud_ctx, widget_class);
                }
                root_widget = mono_runtime_invoke(get_root, game_scene, nullptr, &exc);

                if (root_widget) {
                    LOG_INFO("Game RootWidget: %p. Building dynamic HUD...", root_widget);
                    build_hud(Root_Domain, pui_img, widget_class, panel_class, label_class, root_widget, &hud_ctx);
                    last_attached_scene = game_scene;
                    attached_to_game = true;
                    g_config_changed = false;
                    LOG_INFO("HUD attached to Game Scene RootWidget successfully!");
                }
            } else if (!game_scene && attached_to_game) {
                /* Game closed */
                LOG_INFO("Game closed, cleaning up HUD...");
                if (root_widget) {
                    psvh_cheat_menu_destroy(root_widget, widget_class);
                    psvh_tm_overlay_destroy(widget_class);
                    destroy_hud(root_widget, &hud_ctx, widget_class);
                }
                attached_to_game = false;
                last_attached_scene = nullptr;
                root_widget = nullptr;
            }
        }

        /* Check for live configuration changes requested via Web Settings */
        if (attached_to_game && g_config_changed && root_widget) {
            LOG_INFO("Dynamic configuration change detected! Rebuilding HUD...");
            destroy_hud(root_widget, &hud_ctx, widget_class);
            build_hud(Root_Domain, pui_img, widget_class, panel_class, label_class, root_widget, &hud_ctx);
            g_config_changed = false;
            LOG_INFO("Dynamic HUD rebuild completed");
        }

        /* PSVIETHOA: nhiet + quat moi giay, KE CA ngoai game va khi tat HUD —
         * truoc day quat chi duoc chinh luc dang trong game va HUD bat. */
        if (one_sec) {
            int cpu_now = 0;
            if (sceKernelGetCpuTemperature) sceKernelGetCpuTemperature(&cpu_now);
            g_psvh_cpu_temp = cpu_now;
            int soc_now = 0;
            if (sceKernelGetSocSensorTemperature &&
                sceKernelGetSocSensorTemperature(0, &soc_now) == 0)
                g_psvh_soc_temp = soc_now;
            else
                soc_now = 0;
            int duty_pct = -1;
            if (sceKernelGetCurrentFanDuty) {
                uint16_t duty = 0;
                uint64_t chassis = 0;
                if (sceKernelGetCurrentFanDuty(&duty, &chassis) == 0)
                    duty_pct = ((int)duty * 100 + 512) / 1024;
            }
            g_psvh_fan_pct = duty_pct;

            psvh_fan_tick(g_config.fan_auto, g_config.fan_target,
                          cpu_now, soc_now);

            /* Cap nhat IP LAN moi giay ke ca khi o Home hoac tat HUD de QR luon dung */
            {
                union {
                    char ip_address[16];
                    char buffer[256];
                } net_info;
                memset(&net_info, 0, sizeof(net_info));
                if (sceNetCtlGetInfo &&
                    sceNetCtlGetInfo(14 /* SCE_NET_CTL_INFO_IP_ADDRESS */, &net_info) == 0 &&
                    net_info.ip_address[0] != '\0') {
                    net_info.ip_address[15] = '\0';
                    snprintf(live_ip, sizeof(live_ip), "%s", net_info.ip_address);
                    snprintf(g_psvh_live_ip, sizeof(g_psvh_live_ip), "%s", net_info.ip_address);
                }
            }
        }

        /* Update metrics if attached and overlay is enabled */
        if (attached_to_game && g_config.enabled && one_sec) {
            char buf[32];

            static bool s_logged_hwinfo_sample = false;
            if (!s_logged_hwinfo_sample) {
                LOG_INFO("HWINFO first sample pointers: soc_clk=%p, soc_pwr=%p, cpu_core_clk=%p, cpu_freq=%p",
                         (void*)sceKernelGetSocClock, (void*)sceKernelGetSocPowerConsumption,
                         (void*)sceKernelGetCpuCoreClock, (void*)sceKernelGetCpuFrequency);
                if (sceKernelGetSocClock) {
                    uint32_t dbg_clks[32] = {0};
                    int rc = sceKernelGetSocClock(dbg_clks);
                    LOG_INFO("sceKernelGetSocClock rc=%d, GFXCLK[20]=%u MHz, UCLK[23]=%u, FCLK[24]=%u",
                             rc, dbg_clks[20], dbg_clks[23], dbg_clks[24]);
                }
                if (sceKernelGetCpuCoreClock) {
                    int dbg_cc[16] = {0};
                    int rc = sceKernelGetCpuCoreClock(dbg_cc);
                    LOG_INFO("sceKernelGetCpuCoreClock rc=%d, core0=%d MHz, core1=%d MHz", rc, dbg_cc[0], dbg_cc[1]);
                }
                if (sceKernelGetCpuFrequency) {
                    long hz = sceKernelGetCpuFrequency();
                    LOG_INFO("sceKernelGetCpuFrequency hz=%ld", hz);
                }
                if (sceKernelGetSocPowerConsumption) {
                    uint32_t pwr_dbg[28] = {0};
                    int rc = sceKernelGetSocPowerConsumption(pwr_dbg);
                    LOG_INFO("sceKernelGetSocPowerConsumption rc=%d, lane0_mw=%u, lane1_mw=%u, lane2_mw=%u",
                             rc, pwr_dbg[0], pwr_dbg[3], pwr_dbg[6]);
                }
                if (sceKernelGetSocSensorTemperature) {
                    int s0 = -1, s1 = -1, s2 = -1, s3 = -1;
                    sceKernelGetSocSensorTemperature(0, &s0);
                    sceKernelGetSocSensorTemperature(1, &s1);
                    sceKernelGetSocSensorTemperature(2, &s2);
                    sceKernelGetSocSensorTemperature(3, &s3);
                    LOG_INFO("SoC Sensors: ch0(GPU)=%d, ch1=%d, ch2(M.2 SSD)=%d, ch3=%d", s0, s1, s2, s3);
                }
                s_logged_hwinfo_sample = true;
            }

            // FPS
            if (hud_ctx.metric_val_labels[METRIC_FPS]) {
                float fps = get_fps_reading();
                if (fps > 0.5f) {
                    snprintf(buf, sizeof(buf), "%.0f", fps);
                } else {
                    snprintf(buf, sizeof(buf), "--");
                }
                Set_Property(label_class, hud_ctx.metric_val_labels[METRIC_FPS], "Text", mono_string_new(Root_Domain, buf));
            }

            /* PSVIETHOA: nhiet CPU vua doc o khoi quat ben tren. */
            int cpu_temp = g_psvh_cpu_temp;

            // CPU
            if (hud_ctx.metric_val_labels[METRIC_CPU]) {
                snprintf(buf, sizeof(buf), "%d°C", cpu_temp);
                set_value_leveled(METRIC_CPU, label_class, hud_ctx.metric_val_labels[METRIC_CPU],
                                  buf, (float)cpu_temp, true);
            }

            // CPU Load %
            if (hud_ctx.metric_val_labels[METRIC_CPU_LOAD]) {
                float load = sample_cpu_load();
                snprintf(buf, sizeof(buf), "%.0f%%", load);
                set_value_leveled(METRIC_CPU_LOAD, label_class, hud_ctx.metric_val_labels[METRIC_CPU_LOAD],
                                  buf, load, false);
            }

            // CPU Clock (CCLK)
            if (hud_ctx.metric_val_labels[METRIC_CPU_CLK]) {
                int cpu_mhz = 0;
                int core_clocks[16] = {0};
                if (sceKernelGetCpuCoreClock && sceKernelGetCpuCoreClock(core_clocks) == 0) {
                    for (int c = 0; c < 16; c++) {
                        if (core_clocks[c] > cpu_mhz) cpu_mhz = core_clocks[c];
                    }
                }
                if (cpu_mhz <= 0 && sceKernelGetCpuFrequency) {
                    long hz = sceKernelGetCpuFrequency();
                    if (hz > 0) cpu_mhz = (int)(hz / 1000000L);
                }
                if (cpu_mhz > 0) {
                    snprintf(buf, sizeof(buf), "%d MHz", cpu_mhz);
                } else {
                    snprintf(buf, sizeof(buf), "-- MHz");
                }
                Set_Property(label_class, hud_ctx.metric_val_labels[METRIC_CPU_CLK], "Text", mono_string_new(Root_Domain, buf));
            }

            // GPU
            if (hud_ctx.metric_val_labels[METRIC_GPU]) {
                int gpu_temp = 0;
                if (sceKernelGetSocSensorTemperature) {
                    sceKernelGetSocSensorTemperature(0, &gpu_temp);
                }
                snprintf(buf, sizeof(buf), "%d°C", gpu_temp);
                set_value_leveled(METRIC_GPU, label_class, hud_ctx.metric_val_labels[METRIC_GPU],
                                  buf, (float)gpu_temp, true);
            }

            // GPU Clock (GCLK)
            if (hud_ctx.metric_val_labels[METRIC_GPU_CLK]) {
                uint32_t gpu_mhz = 0;
                if (sceKernelGetSocClock) {
                    uint32_t soc_clocks[32] = {0};
                    if (sceKernelGetSocClock(soc_clocks) == 0) {
                        gpu_mhz = soc_clocks[20]; // GFXCLK
                    }
                }
                if (gpu_mhz > 0) {
                    snprintf(buf, sizeof(buf), "%u MHz", gpu_mhz);
                } else {
                    snprintf(buf, sizeof(buf), "-- MHz");
                }
                Set_Property(label_class, hud_ctx.metric_val_labels[METRIC_GPU_CLK], "Text", mono_string_new(Root_Domain, buf));
            }

            // RAM
            if (hud_ctx.metric_val_labels[METRIC_RAM]) {
                int ram_total = 0, used_mb = 0;
                if (read_memory_domain(1, &ram_total, &used_mb)) {
                    snprintf(buf, sizeof(buf), "%.1f/%d GB",
                             (float)used_mb / 1024.0f, psvh_total_ram_gb());
                } else {
                    snprintf(buf, sizeof(buf), "N/A");
                }
                Set_Property(label_class, hud_ctx.metric_val_labels[METRIC_RAM], "Text", mono_string_new(Root_Domain, buf));
            }

            // VRAM
            if (hud_ctx.metric_val_labels[METRIC_VRAM]) {
                int vram_total = 0, used_mb = 0;
                if (read_memory_domain(2, &vram_total, &used_mb)) {
                    snprintf(buf, sizeof(buf), "%.1f GB", (float)used_mb / 1024.0f);
                } else {
                    snprintf(buf, sizeof(buf), "N/A");
                }
                Set_Property(label_class, hud_ctx.metric_val_labels[METRIC_VRAM], "Text", mono_string_new(Root_Domain, buf));
            }

            // SSD (M.2 NVMe Temp via SoC Sensor 2)
            if (hud_ctx.metric_val_labels[METRIC_SSD]) {
                int ssd_temp = 0;
                if (sceKernelGetSocSensorTemperature &&
                    sceKernelGetSocSensorTemperature(2, &ssd_temp) == 0 &&
                    ssd_temp >= 20 && ssd_temp <= 130) {
                    snprintf(buf, sizeof(buf), "%d°C", ssd_temp);
                } else {
                    snprintf(buf, sizeof(buf), "N/A");
                }
                /* "N/A" thi coi nhu 0 -> mau muc thap, khong bao dong hao. */
                set_value_leveled(METRIC_SSD, label_class, hud_ctx.metric_val_labels[METRIC_SSD],
                                  buf, (float)ssd_temp, true);
            }

            // FAN
            if (hud_ctx.metric_val_labels[METRIC_FAN]) {
                int fan_pct = g_psvh_fan_pct < 0 ? 0 : g_psvh_fan_pct;
                snprintf(buf, sizeof(buf), "%d%%", fan_pct);
                Set_Property(label_class, hud_ctx.metric_val_labels[METRIC_FAN], "Text", mono_string_new(Root_Domain, buf));
            }

            // POWER (SoC Power in Watts)
            if (hud_ctx.metric_val_labels[METRIC_POWER]) {
                float power_w = 0.0f;
                if (sceKernelGetSocPowerConsumption) {
                    struct {
                        uint32_t u32[28];
                    } sample;
                    memset(&sample, 0, sizeof(sample));
                    if (sceKernelGetSocPowerConsumption(&sample) == 0) {
                        uint32_t total_mw = 0;
                        for (int lane = 0; lane < 8; ++lane) {
                            total_mw += sample.u32[lane * 3];
                        }
                        if (total_mw > 0) {
                            power_w = (float)total_mw / 1000.0f;
                        }
                    }
                }
                if (power_w > 0.1f) {
                    snprintf(buf, sizeof(buf), "%.0f W", power_w);
                } else {
                    snprintf(buf, sizeof(buf), "-- W");
                }
                Set_Property(label_class, hud_ctx.metric_val_labels[METRIC_POWER], "Text", mono_string_new(Root_Domain, buf));
            }

            // IP
            if (hud_ctx.metric_val_labels[METRIC_IP]) {
                if (live_ip[0] && strcmp(live_ip, "127.0.0.1") != 0) {
                    snprintf(buf, sizeof(buf), "%s", live_ip);
                } else {
                    snprintf(buf, sizeof(buf), "Offline");
                }
                Set_Property(label_class, hud_ctx.metric_val_labels[METRIC_IP], "Text", mono_string_new(Root_Domain, buf));
            }
        }

        /* PSVIETHOA: menu cheat. Chay cung luong nay vi no tao doi tuong
         * Mono, ma luong nay la luong da mono_thread_attach. root_widget la
         * nullptr khi khong co game -> menu tu don sach. */
        bool menu_open = psvh_cheat_menu_tick(Root_Domain, widget_class, panel_class,
                             label_class,
                             attached_to_game ? root_widget : nullptr);

        /* PSVIETHOA Thuyet Minh & Dich Game: QR khoi dong, phu de Tieng Viet tren TV,
         * khung vung debug va trinh chinh vung tren TV. */
        bool tm_open = psvh_tm_overlay_tick(Root_Domain, widget_class, panel_class, label_class,
                             attached_to_game ? root_widget : nullptr, menu_open,
                             live_ip, web_server_get_port(), attached_to_game);

        /* Khoa tay cam vao SceShellUI khi menu hoac trinh chinh vung dang mo
         * de D-pad / X / O khong di chuyen nhan vat trong game. */
        psvh_pad_set_game_block(menu_open || tm_open);

        /* Adaptive cadence: ~31 FPS (32ms) when Menu/Editor is open for instant DualSense
         * response, and 12.5 Hz (80ms) during normal gameplay for near-zero CPU overhead. */
        const int step_ms = (menu_open || tm_open) ? 32 : 80;
        metric_accum_ms += step_ms;
        usleep((unsigned)(step_ms * 1000));
    }

    return nullptr;
}

// ---------------------------------------------------------------------------
// Standalone built-in memory and string primitives
// ---------------------------------------------------------------------------

extern "C" {
__attribute__((visibility("default"), noinline))
void* memset(void* dest, int c, size_t n) {
    volatile unsigned char* d = (volatile unsigned char*)dest;
    while (n--) *d++ = (unsigned char)c;
    return dest;
}

__attribute__((visibility("default"), noinline))
void* memcpy(void* dest, const void* src, size_t n) {
    volatile unsigned char* d = (volatile unsigned char*)dest;
    const volatile unsigned char* s = (const volatile unsigned char*)src;
    while (n--) *d++ = *s++;
    return dest;
}

__attribute__((visibility("default"), noinline))
void* memmove(void* dest, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dest;
    const unsigned char* s = (const unsigned char*)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dest;
}

__attribute__((visibility("default"), noinline))
int memcmp(const void* s1, const void* s2, size_t n) {
    const unsigned char* p1 = (const unsigned char*)s1;
    const unsigned char* p2 = (const unsigned char*)s2;
    while (n--) {
        if (*p1 != *p2) return (int)*p1 - (int)*p2;
        p1++; p2++;
    }
    return 0;
}

__attribute__((visibility("default"), noinline))
size_t strlen(const char* s) {
    size_t len = 0;
    while (s[len]) len++;
    return len;
}

__attribute__((visibility("default"), noinline))
int strcmp(const char* s1, const char* s2) {
    while (*s1 && (*s1 == *s2)) {
        s1++; s2++;
    }
    return (int)(unsigned char)*s1 - (int)(unsigned char)*s2;
}

__attribute__((visibility("default"), noinline))
int strncmp(const char* s1, const char* s2, size_t n) {
    while (n && *s1 && (*s1 == *s2)) {
        s1++; s2++; n--;
    }
    if (n == 0) return 0;
    return (int)(unsigned char)*s1 - (int)(unsigned char)*s2;
}

__attribute__((visibility("default"), noinline))
char* strncpy(char* dest, const char* src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i] != '\0'; i++) {
        dest[i] = src[i];
    }
    for (; i < n; i++) {
        dest[i] = '\0';
    }
    return dest;
}

__attribute__((visibility("default"), noinline))
char* strchr(const char* s, int c) {
    while (*s != (char)c) {
        if (!*s++) return nullptr;
    }
    return (char*)s;
}

__attribute__((visibility("default"), noinline))
char* strstr(const char* haystack, const char* needle) {
    if (!*needle) return (char*)haystack;
    for (; *haystack; haystack++) {
        if (*haystack == *needle) {
            const char* h = haystack;
            const char* n = needle;
            while (*h && *n && *h == *n) {
                h++; n++;
            }
            if (!*n) return (char*)haystack;
        }
    }
    return nullptr;
}

__attribute__((visibility("default"), noinline))
int kernel_mprotect(pid_t pid, intptr_t addr, size_t size, int prot) {
    (void)pid;
    if (sceKernelMprotect) {
        return sceKernelMprotect((void*)addr, size, prot);
    }
    return 0;
}
}

// ---------------------------------------------------------------------------
// Standalone ELF entry point (replaces SDK crt1.o)
// ---------------------------------------------------------------------------

extern "C" {
    extern unsigned char __bss_start[] __attribute__((weak));
    extern unsigned char __bss_end[] __attribute__((weak));

    typedef void (*init_fn)(void);
    extern init_fn __init_array_start[] __attribute__((weak));
    extern init_fn __init_array_end[] __attribute__((weak));

    void* _start(void* arg) {
        // 1. Initialize syscall gadget & dynamic linker pointer from bootstrap args first
        PayloadBootstrapArgs* bargs = (PayloadBootstrapArgs*)arg;
        if (bargs) {
            memcpy(&g_bargs, bargs, sizeof(PayloadBootstrapArgs));
            if (bargs->getpid_addr) {
                ptr_syscall = bargs->getpid_addr + 0x0A;
            }
            if (bargs->dlsym_addr) {
                p_sceKernelDlsym = (sceKernelDlsym_t)bargs->dlsym_addr;
            }
        }

        overlay_log_init();
        LOG_INFO("==================================================");
        LOG_INFO("PS5 Overlay Payload _start entered (arg=%p)", arg);
        LOG_INFO("==================================================");
        LOG_INFO("ptr_syscall=0x%lx, p_sceKernelDlsym=%p",
                 (unsigned long)ptr_syscall, (void*)p_sceKernelDlsym);

        // 3. Run C++ global constructors (.init_array)
        if (__init_array_start && __init_array_end) {
            LOG_INFO("Running .init_array constructors...");
            for (init_fn* fn = __init_array_start; fn < __init_array_end; fn++) {
                if (*fn) (*fn)();
            }
            LOG_INFO(".init_array constructors executed");
        }

        // 4. Run main payload thread logic
        LOG_INFO("Launching payload_thread_main...");
        payload_thread_main(arg);

        // 5. Clean exit when unload is signaled
        LOG_INFO("payload_thread_main completed. Exiting injected thread cleanly.");
        return nullptr;
    }
}

