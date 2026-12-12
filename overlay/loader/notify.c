#include "notify.h"
#include "psvh_tile.h"
#include "../common/log.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef struct {
    int32_t type;
    int32_t req_id;
    int32_t priority;
    int32_t msg_id;
    int32_t target_id;
    int32_t user_id;
    int32_t unk1;
    int32_t unk2;
    int32_t app_id;
    int32_t error_num;
    int32_t unk3;
    char use_icon_image_uri;
    char message[1024];
    char uri[1024];
    char unkstr[1024];
} OrbisNotificationRequest;

extern int sceKernelSendNotificationRequest(int device, const void* req, size_t size, int blocking);

/* Thong bao cu: chu + icon he thong. Dung khi khong gui duoc kieu co logo. */
static void notify_plain(const char* text) {
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));

    req.target_id = -1;
    req.use_icon_image_uri = 1;
    strncpy(req.uri, "cxml://psnotification/tex_icon_system", sizeof(req.uri) - 1);
    snprintf(req.message, sizeof(req.message), "%s", text);

    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

/* ------------------------------------------------- thong bao kem logo ---- */

/* sceNotificationSend nhan mot JSON "rich toast" co the gan icon la mot file
 * anh — cach OnionHEN hien logo cua no. Lay bang dlopen luc chay, KHONG link
 * -lSceNotification: link thang mot module ma tien trinh khong nap duoc la
 * loader chet im lang ngay luc nap (da dinh voi AppInstUtil, xem psvh_tile.c). */
typedef int (*notification_send_t)(int user_id, int is_logged, const char* payload);

static notification_send_t resolve_rich_send(void) {
    static int tried = 0;
    static notification_send_t fn = 0;
    if (tried) return fn;
    tried = 1;

    static const char* const modules[] = {
        "libSceNotification.sprx", "libSceNotification.prx",
    };
    for (size_t i = 0; i < sizeof(modules) / sizeof(*modules); ++i) {
        void* handle = dlopen(modules[i], RTLD_NOW);
        if (!handle) continue;
        fn = (notification_send_t)dlsym(handle, "sceNotificationSend");
        if (fn) break;
    }
    if (!fn) LOG_WARN("notify: khong co sceNotificationSend — dung thong bao khong logo");
    return fn;
}

static size_t json_put(char* out, size_t n, size_t cap, const char* s) {
    for (; *s && n + 7 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = (char)c;
        } else if (c == '\n') {
            out[n++] = '\\';
            out[n++] = 'n';
        } else if (c < 0x20) {
            n += (size_t)snprintf(out + n, cap - n, "\\u%04x", c);
        } else {
            out[n++] = (char)c; /* UTF-8 di thang */
        }
    }
    out[n] = '\0';
    return n;
}

/* Dong dau lam tieu de, phan con lai lam dong phu. */
static int notify_rich(const char* text) {
    notification_send_t send = resolve_rich_send();
    if (!send) return -1;

    static int logo_ready = -1;
    if (logo_ready != 0) logo_ready = psvh_logo_install(PSVH_LOGO_PATH);
    if (logo_ready != 0) {
        LOG_WARN("notify: khong ghi duoc logo %s", PSVH_LOGO_PATH);
        return -1;
    }

    /* Kieu cua SM+: dong chinh la noi dung, dong phu la thuong hieu. Dong
     * "© PSVIETHOA.COM" cac noi goi tu them vao thi bo di — dong phu da noi. */
    char body[1024];
    size_t bl = 0;
    for (const char* line = text; *line;) {
        const char* eol = strchr(line, '\n');
        size_t len = eol ? (size_t)(eol - line) : strlen(line);
        int skip = len == 0 || !strncmp(line, "\xc2\xa9", 2); /* "©" UTF-8 */
        if (!skip && bl + len + 2 < sizeof(body)) {
            if (bl) body[bl++] = '\n';
            memcpy(body + bl, line, len);
            bl += len;
        }
        if (!eol) break;
        line = eol + 1;
    }
    body[bl] = '\0';

    /* Gio tao that, giong SM+. Khong lay duoc gio thi de mot moc co dinh. */
    char created[32] = "2026-11-22T00:00:00.000Z";
    time_t now = time(NULL);
    struct tm tmv;
    if (now > 0 && gmtime_r(&now, &tmv))
        strftime(created, sizeof(created), "%Y-%m-%dT%H:%M:%S.000Z", &tmv);
    static unsigned s_seq = 0;
    unsigned notif_id = (unsigned)now ^ (0x50564800u + s_seq++);

    char payload[3800];
    size_t n = 0, cap = sizeof(payload);

    n += (size_t)snprintf(payload + n, cap - n,
        "{\"rawData\":{\"viewTemplateType\":\"InteractiveToastTemplateB\","
        "\"channelType\":\"ServiceFeedback\",\"bundleName\":\"PSVIETHOAOSD\","
        "\"useCaseId\":\"IDC\",\"soundEffect\":\"none\","
        "\"toastOverwriteType\":\"InQueue\",\"isImmediate\":true,\"priority\":100,"
        "\"viewData\":{\"icon\":{\"type\":\"Url\",\"parameters\":{\"url\":\""
        PSVH_LOGO_PATH "\"}},\"message\":{\"body\":\"");
    n = json_put(payload, n, cap, body);
    n += (size_t)snprintf(payload + n, cap - n,
        "\"},\"subMessage\":{\"body\":\"PSVIETHOA.COM\"}},"
        "\"platformViews\":{\"previewDisabled\":{\"viewData\":{"
        "\"icon\":{\"type\":\"Predefined\",\"parameters\":{\"icon\":\"community\"}},"
        "\"message\":{\"body\":\"");
    n = json_put(payload, n, cap, body);
    n += (size_t)snprintf(payload + n, cap - n,
        "\"}}}}},\"createdDateTime\":\"%s\",\"localNotificationId\":\"%u\"}",
        created, notif_id);
    if (n + 1 >= cap) return -1;

    int rc = send(0xFE, 1, payload);
    if (rc != 0) LOG_WARN("notify: sceNotificationSend tra ve 0x%x", rc);
    return rc == 0 ? 0 : -1;
}

void notify_send(const char* fmt, ...) {
    char text[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);

    if (notify_rich(text) == 0) return;
    notify_plain(text);
}
