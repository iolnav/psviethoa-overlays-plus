/* PSVIETHOA Thuyet Minh & Dich Game PS5 TV Overlay:
 *  - Startup & Menu QR Code Card (http://<ps5_ip>:8386/#tm) right on PS5 TV screen
 *  - Live Translated Vietnamese Subtitle Overlay (Cinema Bottom Bar OR Cover Game Box)
 *  - Debug Region Outlines & On-TV DualSense Region Editor
 *
 * All Mono widget pointers live in PsvhTmRoots ON THE STACK of the attached
 * SceShellUI thread for Mono SGen GC safety.
 */
#pragma once

#include "mono_runtime.hpp"

struct PsvhTmRoots {
    void* slot[64];
};
void psvh_tm_overlay_bind_roots(PsvhTmRoots* roots);

/* Call every loop tick (~50 ms). `root_widget` is the active Scene RootWidget
 * (Game scene when in-game, or Home TopMenu scene while startup QR is shown). */
bool psvh_tm_overlay_tick(MonoDomain* domain, MonoClass* widget_class,
                          MonoClass* panel_class, MonoClass* label_class,
                          MonoObject* root_widget, bool menu_open,
                          const char* ps5_ip, int web_port, bool in_game);

void psvh_tm_overlay_destroy(MonoClass* widget_class);

void psvh_tm_overlay_request_editor();
void psvh_tm_overlay_request_qr(int seconds = 25);
bool psvh_tm_overlay_is_open();
bool psvh_tm_overlay_wants_home_root();
