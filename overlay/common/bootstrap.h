#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t getpid_addr;
    uint64_t dlsym_addr;
    uint64_t debug_out_addr;
    uint64_t pthread_create_addr;

    uint32_t libkernel_handle;
    uint64_t libkernel_mapbase;

    uint32_t libkernelsys_handle;
    uint64_t libkernelsys_mapbase;

    uint32_t libmono_handle;
    uint64_t libmono_mapbase;

    uint32_t libnetctl_handle;
    uint64_t libnetctl_mapbase;

    uint64_t mprotect_addr;

    /* PSVIETHOA: doc tay cam de mo menu cheat trong game.
     *
     * KHONG hook gi ca — chi scePadOpen roi poll scePadReadState. Da kiem
     * chung qua PHU Games Tools: chuoi log cua no cho thay dung dung bo nay,
     * va combo cua no chay duoc trong game tren may nay.
     *
     * Chi doc duoc tu TRONG SceShellUI; tien trinh phu goi scePadOpen la bi
     * tu choi (PHU cung ghi nhan vay). May man la payload nam dung cho. */
    uint32_t libpad_handle;
    uint32_t libuserservice_handle;
    uint64_t scePadInit;
    uint64_t scePadOpen;
    uint64_t scePadClose;
    uint64_t scePadReadState;
    uint64_t sceUserServiceGetForegroundUser;

    // Pre-resolved Telemetry symbols
    uint64_t sceKernelGetCpuTemperature;
    uint64_t sceKernelGetSocSensorTemperature;
    uint64_t get_page_table_stats;
    uint64_t sceKernelGetCpuUsage;
    uint64_t sceKernelGetThreadName;
    uint64_t sceKernelClockGettime;
    uint64_t sceKernelGetCurrentFanDuty;
    uint64_t sceNetCtlGetInfo;
    uint64_t sceKernelGetSocClock;
    uint64_t sceKernelGetSocPowerConsumption;
    uint64_t sceKernelGetCpuCoreClock;
    uint64_t sceKernelGetCpuFrequency;

    // Pre-resolved Mono runtime symbols
    uint64_t mono_get_root_domain;
    uint64_t mono_domain_get;
    uint64_t mono_domain_assembly_open;
    uint64_t mono_assembly_get_image;
    uint64_t mono_class_from_name;
    uint64_t mono_class_get_method_from_name;
    uint64_t mono_class_get_property_from_name;
    uint64_t mono_property_get_get_method;
    uint64_t mono_property_get_set_method;
    uint64_t mono_compile_method;
    uint64_t mono_runtime_invoke;
    uint64_t mono_runtime_object_init;
    uint64_t mono_object_new;
    uint64_t mono_object_unbox;
    uint64_t mono_string_new;
    uint64_t mono_string_to_utf8;
    uint64_t mono_thread_attach;
    uint64_t mono_thread_current;
    uint64_t mono_thread_detach;

    /* PSVIETHOA: lay lai handle tay cam da mo san (vd payload truoc bi go ma
     * chua dong) — scePadOpen luc do tra 0x80920004. De CUOI struct de khong
     * xo lech cac truong cu. */
    uint64_t scePadGetHandle;

    /* PSVIETHOA: ma ngon ngu he thong PS5 (28 = tieng Viet, -1 = khong doc
     * duoc). Loader doc giup vi payload trong SceShellUI khong dlopen duoc. */
    int32_t psvh_sys_lang;

    /* PSVIETHOA Thuyet Minh: phat am thanh TTS ngay ben trong SceShellUI
     * (tien trinh he thong co audio focus, luon phat de len game qua HDMI). */
    uint64_t sceAudioOutInit;
    uint64_t sceAudioOutOpen;
    uint64_t sceAudioOutOutput;
    uint64_t sceAudioOutSetVolume;
    uint64_t sceAudioOutClose;
    uint64_t sceAudioOutGetPortState;

    /* PSVIETHOA: chan tay cam vao game khi menu/chinh vung tren TV dang mo. */
    uint64_t scePadSetProcessFocus;
    uint64_t scePadSetProcessPrivilege;
} PayloadBootstrapArgs;

#ifdef __cplusplus
}
#endif

