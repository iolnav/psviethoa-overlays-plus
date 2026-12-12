#include "proc.h"
#include "psvh_cheat_daemon.h"
#include "psvh_tile.h"
#include "psvh_tm_launch.h"
#include "ucred.h"
#include "injector.h"
#include "notify.h"
#include "psvh_lang_loader.h"
#include "psvh_dns.h"
#include "psvh_mvfg.h"
#include "../common/log.h"
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

/* PSVIETHOA: thong bao va tile chay o luong RIENG.
 *
 * Ca hai deu la loi goi IPC sang dich vu he thong, va ca hai da tung LAM
 * TREO loader o nhung lan nap khac nhau — mot lan dung o notify, mot lan
 * dung o sceAppInstUtilAppInstallTitleDir. Chung chi la trang tri, khong
 * duoc phep chan duong cua dich vu cheat. De o luong rieng thi chung co
 * dung ca ngay cung khong anh huong gi. */
static volatile int g_cosmetics_done = 0;

static void *cosmetics_thread(void *arg) {
    (void)arg;

    /* Cho luong cua SceShellUI on dinh sau khi ptrace detach roi moi gui IPC. */
    usleep(300000);

    notify_send(PSVH_T(
        "PSVIETHOA OVERLAYS 2.0 + Dịch Game Online/Offline đang chạy!\nQuét mã QR trên TV hoặc vào cổng :8386/#translate trên điện thoại.",
        "PSVIETHOA OVERLAYS 2.0 + Game Translator is running!\nScan the TV QR code or open :8386/#translate on your phone."));
    LOG_INFO("Da gui thong bao");

    char tile_msg[160] = {0};
    int tile_rc = psvh_tile_install(tile_msg, sizeof(tile_msg));
    if (tile_rc == 0) LOG_INFO("Tile PSVIETHOA OVERLAYS 2.0: %s", tile_msg);
    else LOG_WARN("Tile PSVIETHOA OVERLAYS 2.0 chua tao duoc (%d): %s", tile_rc, tile_msg);

    g_cosmetics_done = 1;
    return NULL;
}

extern uint8_t overlay_payload_start[];
extern uint32_t overlay_payload_size;

int main(int argc, char const* argv[]) {
    (void)argc;
    (void)argv;

    overlay_log_init();
    LOG_INFO("==================================================");
    LOG_INFO("PS5 Overlay Loader Started");
    LOG_INFO("==================================================");
    LOG_INFO("Embedded payload size: %u bytes", overlay_payload_size);

    pid_t self = getpid();
    LOG_INFO("Current loader PID: %d. Escalating privileges...", self);

    jailbreak_process(self);
    LOG_INFO("jailbreak_process completed for PID: %d", self);

    /* Chon ngon ngu (tieng Viet neu may de tieng Viet, con lai tieng Anh)
     * truoc moi thong bao. Phai sau jailbreak de doc duoc /data. */
    psvh_lang_init();

    uint64_t orig_authid = set_ucred_to_ptrace();
    LOG_INFO("set_ucred_to_ptrace original_authid: 0x%lx", (unsigned long)orig_authid);

    LOG_INFO("Searching for SceShellUI process...");
    pid_t shellui_pid = find_process_by_name("SceShellUI");
    if (shellui_pid <= 0) {
        LOG_ERROR("Could not find SceShellUI process!");
        restore_authid(orig_authid);
        notify_send(PSVH_T("PSVIETHOA OSD: không tìm thấy SceShellUI.",
                           "PSVIETHOA OSD: SceShellUI not found."));
        return -1;
    }

    LOG_INFO("Found SceShellUI PID: %d. Injecting overlay payload...", shellui_pid);
    if (!inject_elf_into_pid(shellui_pid, overlay_payload_start)) {
        LOG_ERROR("Failed to inject overlay payload into SceShellUI!");
        restore_authid(orig_authid);
        notify_send(PSVH_T("PSVIETHOA OSD: nạp vào SceShellUI thất bại.\nThử nạp lại một lần nữa.",
                           "PSVIETHOA OSD: failed to load into SceShellUI.\nPlease run the ELF again."));
        return -1;
    }

    LOG_INFO("Overlay successfully injected into SceShellUI!");

    /* PSVIETHOA: BAT DICH VU CHEAT TRUOC MOI THU KHAC.
     *
     * Truoc do no nam cuoi, sau notify va tile, va ket qua la khong bao gio
     * chay: klog cho thay loader im bat ngay sau dong "injected" o tren,
     * khong mot dong nao nua, khong dau vet sap — tuc la no DUNG LAI chu
     * khong chet, o buoc gui thong bao IPC sang SceShellUI vua bi ptrace
     * detach xong.
     *
     * Dua len day thi thu tu uu tien dung voi muc do quan trong: dich vu
     * cheat la thu that, thong bao va tile chi la trang tri. Cac luong cua
     * dich vu la detached, nen du main() co treo o notify ben duoi thi tien
     * trinh van song va cong 8387 van phuc vu. */
    psvh_cheat_daemon_ask_old_to_quit();
    LOG_INFO("Da yeu cau dich vu cheat cu (neu co) tu tat");

    int cheat_ok = (psvh_cheat_daemon_start() == 0);
    LOG_INFO("Dich vu cheat: %s (cong %d)",
             cheat_ok ? "DANG CHAY" : "KHONG BAT DUOC", PSVH_CHEAT_PORT);

    /* Thong bao + tile chay o luong rieng; xem chu thich o cosmetics_thread.
     * Chung can authid cao (tile) nen main doi toi 5 giay cho xong roi moi
     * tra authid ve — doi CO HAN, treo bao lau cung khong giu chan main. */
    {
        pthread_t t;
        if (pthread_create(&t, NULL, cosmetics_thread, NULL) == 0) {
            pthread_detach(t);
            for (int i = 0; i < 50 && !g_cosmetics_done; i++) usleep(100000);
            LOG_INFO("Thong bao/tile: %s",
                     g_cosmetics_done ? "xong" : "chua xong, khong cho nua");
        } else {
            LOG_WARN("Khong tao duoc luong thong bao/tile");
        }
    }

    /* PSVIETHOA Thuyet Minh: kiem tra /data/thuyetminh va bat engine (gui
     * tm_engine.elf cho elfldr). Luong rieng, khong chan gi. */
    psvh_tm_autostart();

    /* Tra authid ve truoc khi chay lau dai: duong DMAP chi can kernel R/W,
     * khong can quyen ptrace. Giu quyen cao suot phien la rui ro khong can. */
    restore_authid(orig_authid);

    if (!cheat_ok) {
        LOG_WARN("Khong co dich vu cheat — loader thoat, overlay van chay");
        return 0;
    }

    /* Loader o lai lam dich vu cheat: ghi bo nho game can kernel R/W, ma
     * payload trong SceShellUI khong co (no chi nhan PayloadBootstrapArgs).
     * Cac luong cua dich vu la detached nen main() phai chan lai o day,
     * khong thi ca tien trinh chet theo. */
    LOG_INFO("Loader o lai lam dich vu cheat (cong %d)", PSVH_CHEAT_PORT);

    /* PSVIETHOA: chan DNS chay o luong rieng trong tien trinh nay. Bat SAU
     * khi tra authid: luong DNS chi nang authid tam luc bind cong 53. */
    psvh_dns_init();

    /* PSVIETHOA: "tu chay mvfg cung overlay" (menu cheat, tab GTA VI). */
    psvh_mvfg_autostart();
    while (psvh_cheat_daemon_alive()) {
        sleep(1);
    }

    LOG_INFO("Dich vu cheat da tat, loader thoat");
    return 0;
}
