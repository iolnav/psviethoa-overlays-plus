#include "web_server.hpp"
#include "psvh_qr.hpp"
#include "psvh_fan.hpp"
#include "config.hpp"
#include "psvh_pad.hpp"
#include "psvh_cheat_menu.hpp"
#include "../common/log.h"
#include "../common/bootstrap.h"
#include "psvh_lang.h"
#include <cstdio>

extern PayloadBootstrapArgs g_bargs;
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <unistd.h>

extern "C" {
    long __syscall(long sysno, ...);
}

typedef int (*pthread_create_fn)(void** thread, void* attr, void* (*start_routine)(void*), void* arg);

static volatile bool g_web_running = false;
static volatile int g_actual_web_port = 8386;
volatile bool g_should_unload = false;
static long g_server_fd = -1;
static void* g_web_thread = nullptr;

#define SYS_read        3
#define SYS_write       4
#define SYS_close       6
#define SYS_accept      30
#define SYS_socket      97
#define SYS_connect     98
#define SYS_bind        104
#define SYS_setsockopt  105
#define SYS_listen      106

#define AF_INET         2
#define SOCK_STREAM     1
#define SOL_SOCKET      0xffff
#define SO_REUSEADDR    0x0004
#define SO_SNDTIMEO     0x1005
#define SO_RCVTIMEO     0x1006

struct bsd_sockaddr_in {
    uint8_t  sin_len;
    uint8_t  sin_family;
    uint16_t sin_port;
    uint32_t sin_addr;
    char     sin_zero[8];
};

struct bsd_timeval {
    long tv_sec;
    long tv_usec;
};

// ---------------------------------------------------------------------------
// Embedded HTML/CSS/JS Page
// ---------------------------------------------------------------------------
static const char s_html_page[] = R"rawhtml(<!DOCTYPE html>
<html lang="vi">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>PSVIETHOA OSD</title>
<link rel="icon" type="image/png" href="data:image/png;base64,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">
<style>
/* UI design system adapted from unslop by Damir Sokolovsky (@heydamir), CC BY 4.0 */
:root {
  --bg-deep: #0f0f10;
  --bg-main: #141415;
  --bg-card: #19191b;
  --bg-card-hover: #232325;
  --bg-raised: #232325;
  --border-color: rgba(237, 237, 237, 0.08);
  --border-strong: rgba(237, 237, 237, 0.16);
  --accent: #e5b84b;
  --accent-blue: #ededed;
  --accent-glow: #ededed;
  --accent-green: #4cc38a;
  --danger: #e5484d;
  --text-main: #ededed;
  --text-sec: #a1a1a6;
  --text-dim: #85858b;
  --ease-out: cubic-bezier(0.22, 1, 0.36, 1);
  --font-sans: Inter, -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "Helvetica Neue", Arial, sans-serif;
  --font-mono: ui-monospace, "SFMono-Regular", Menlo, Consolas, monospace;
}
* { box-sizing: border-box; margin: 0; padding: 0; }
body {
  background-color: var(--bg-main);
  color: var(--text-main);
  font-family: var(--font-sans);
  font-size: 14px;
  line-height: 1.5;
  padding: 20px 16px 40px;
  display: flex;
  justify-content: center;
  -webkit-font-smoothing: antialiased;
}
.container {
  width: 100%;
  max-width: 1280px;
  display: flex;
  flex-direction: column;
  gap: 16px;
}
.header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 12px;
  padding-bottom: 16px;
  border-bottom: 1px solid var(--border-color);
}
.title-group h1 {
  font-size: 20px;
  font-weight: 600;
  line-height: 1.2;
  letter-spacing: -0.01em;
  color: var(--text-main);
}
.title-group p {
  color: var(--text-dim);
  font-size: 13px;
  margin-top: 4px;
}
.status-pill {
  display: inline-flex;
  align-items: center;
  gap: 8px;
  background: var(--bg-card);
  border: 1px solid var(--border-color);
  color: var(--text-sec);
  padding: 6px 12px;
  border-radius: 8px;
  font-size: 13px;
  font-weight: 500;
}
.status-dot {
  width: 8px;
  height: 8px;
  background: var(--accent-green);
  border-radius: 50%;
}

/* Top navigation bar — nested radius: 12px bar with 4px padding -> 8px items */
.tabbar {
  display: flex;
  align-items: center;
  gap: 4px;
  background: var(--bg-deep);
  border: 1px solid var(--border-color);
  border-radius: 12px;
  padding: 4px;
}
.tabbar .lr {
  flex: 0 0 auto;
  font: 500 12px/1 var(--font-mono);
  color: var(--text-dim);
  border: 1px solid var(--border-strong);
  border-radius: 6px;
  padding: 6px 8px;
  background: var(--bg-card);
  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.08);
}
.tabbar button {
  flex: 1 1 auto;
  min-width: 84px;
  height: 36px;
  cursor: pointer;
  background: transparent;
  border: 1px solid transparent;
  color: var(--text-sec);
  padding: 0 12px;
  border-radius: 8px;
  font-family: inherit;
  font-size: 14px;
  font-weight: 500;
  white-space: nowrap;
  transition: background-color 150ms var(--ease-out), color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.tabbar button:hover {
  color: var(--text-main);
  background: rgba(255, 255, 255, 0.04);
}
.tabbar button.on {
  background: var(--bg-raised);
  border-color: var(--border-strong);
  color: var(--text-main);
  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.10);
}

.tabpane { display: none; }
.tabpane.on { display: block; }
.tabpane > .card + .card { margin-top: 16px; }
@media (min-width: 1000px) {
  .tabpane[data-tab="overview"].on {
    display: grid;
    grid-template-columns: minmax(0, 1.05fr) minmax(0, 1fr);
    gap: 16px;
    align-items: start;
  }
  .tabpane[data-tab="overview"].on > .card:first-child {
    grid-row: span 2;
    position: sticky;
    top: 16px;
  }
  .tabpane[data-tab="overview"].on > .card + .card { margin-top: 0; }
}

.card {
  background: var(--bg-card);
  border: 1px solid var(--border-color);
  border-radius: 12px;
  padding: 20px;
}
.card-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  margin-bottom: 16px;
  gap: 12px;
}
.card-title {
  font-size: 16px;
  font-weight: 600;
  line-height: 1.3;
  letter-spacing: -0.01em;
  color: var(--text-main);
  display: flex;
  align-items: center;
  gap: 8px;
}

/* Stat cards — shared height, sentence case labels, tabular numbers */
.fan-live {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  gap: 12px;
  margin-bottom: 16px;
}
@media (max-width: 720px) {
  .fan-live { grid-template-columns: repeat(2, minmax(0, 1fr)); }
}
.fan-live div {
  background: var(--bg-deep);
  border: 1px solid var(--border-color);
  border-radius: 8px;
  padding: 12px 16px;
  display: flex;
  flex-direction: column;
  justify-content: space-between;
  gap: 4px;
}
.fan-live small {
  display: block;
  font-size: 12px;
  font-weight: 400;
  color: var(--text-dim);
}
.fan-live b {
  font-size: 22px;
  font-weight: 500;
  line-height: 1.15;
  color: var(--text-main);
  font-variant-numeric: tabular-nums;
}

/* Cooling semicircular gauge */
.fan-wrap {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 8px;
  padding: 8px 0 4px;
}
.fan-gauge { position: relative; width: 240px; height: 128px; }
.fan-gauge svg { width: 240px; height: 128px; display: block; }
.fan-read { position: absolute; left: 0; right: 0; top: 52px; text-align: center; }
.fan-read b {
  display: block;
  font-size: 32px;
  font-weight: 500;
  line-height: 1;
  color: var(--accent);
  font-variant-numeric: tabular-nums;
}
.fan-read span { font-size: 12px; color: var(--text-dim); margin-top: 4px; display: block; }
.fan-now { font-size: 13px; color: var(--text-sec); }
.fan-scale {
  display: flex;
  justify-content: space-between;
  width: 100%;
  font-size: 12px;
  font-weight: 500;
  color: var(--text-dim);
  margin-top: 4px;
}

/* Screen Preview */
.preview-container {
  position: relative;
  width: 100%;
  aspect-ratio: 16 / 9;
  background: var(--bg-deep);
  border: 1px solid var(--border-color);
  border-radius: 8px;
  overflow: hidden;
}
.preview-screen-label {
  position: absolute;
  top: 50%;
  left: 50%;
  transform: translate(-50%, -50%);
  color: rgba(237, 237, 237, 0.08);
  font-size: 24px;
  font-weight: 500;
  letter-spacing: -0.01em;
  pointer-events: none;
}
.preview-overlay-bar {
  position: absolute;
  left: 0;
  width: 100%;
  display: flex;
  align-items: center;
  transition: top 160ms var(--ease-out), bottom 160ms var(--ease-out), left 160ms var(--ease-out), right 160ms var(--ease-out);
  pointer-events: none;
  white-space: nowrap;
  font-variant-numeric: tabular-nums;
}
.preview-metric {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-weight: 500;
}
.preview-metric-val { color: var(--text-main); }
.preview-sep { color: rgba(237, 237, 237, 0.28); margin: 0 8px; }

/* Metrics List & Reordering */
.metrics-list { display: flex; flex-direction: column; gap: 8px; }
.metric-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  background: var(--bg-deep);
  border: 1px solid var(--border-color);
  border-radius: 8px;
  padding: 12px 16px;
  transition: background-color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.metric-row:hover { background: rgba(255, 255, 255, 0.03); }
.metric-left { display: flex; align-items: center; gap: 12px; }
.order-badge {
  background: var(--bg-raised);
  border: 1px solid var(--border-color);
  color: var(--text-dim);
  font: 500 12px/1 var(--font-mono);
  width: 28px;
  height: 28px;
  border-radius: 6px;
  display: flex;
  align-items: center;
  justify-content: center;
  font-variant-numeric: tabular-nums;
}
.metric-info h4 { font-size: 14px; font-weight: 600; color: var(--text-main); }
.metric-info span { font-size: 13px; color: var(--text-dim); }
.metric-right { display: flex; align-items: center; gap: 12px; }
.btn-reorder {
  background: var(--bg-raised);
  border: 1px solid var(--border-color);
  color: var(--text-sec);
  width: 32px;
  height: 32px;
  border-radius: 6px;
  display: flex;
  align-items: center;
  justify-content: center;
  cursor: pointer;
  font-family: inherit;
  font-size: 12px;
  font-weight: 500;
  transition: background-color 150ms var(--ease-out), color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.btn-reorder:hover:not(:disabled) {
  background: var(--text-main);
  border-color: var(--text-main);
  color: var(--bg-deep);
}
.btn-reorder:disabled { opacity: 0.3; cursor: not-allowed; }
.color-input-wrapper { position: relative; display: flex; align-items: center; gap: 8px; }
.swatch {
  width: 32px;
  height: 32px;
  flex: 0 0 auto;
  border-radius: 6px;
  padding: 0;
  cursor: pointer;
  border: 1px solid var(--border-strong);
}
.swatch:hover { border-color: var(--text-main); }
.color-pair { display: flex; align-items: center; gap: 8px; }
.color-pair small { font-size: 12px; color: var(--text-dim); min-width: 32px; text-align: right; }
.color-pair.off .swatch, .color-pair.off .color-hex { opacity: 0.35; }
.metric-row.mrow2 {
  display: grid;
  grid-template-columns: minmax(0, 1fr) auto;
  grid-template-areas: "info ctrl" "colors colors";
  gap: 12px;
  align-items: center;
}
.mrow2 .metric-left { grid-area: info; min-width: 0; }
.mrow2 .metric-info { min-width: 0; }
.mrow2 .metric-info h4 { line-height: 1.25; }
.mrow2 .metric-info span { display: block; line-height: 1.4; }
.mrow2 .metric-ctrl { grid-area: ctrl; display: flex; align-items: center; gap: 8px; }
.mrow2 .metric-colors {
  grid-area: colors;
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 12px 16px;
  padding: 12px 0 0 40px;
  border-top: 1px solid var(--border-color);
}
.lvl-btn {
  min-width: 96px;
  flex: 0 0 auto;
  background: var(--bg-card);
  border: 1px solid var(--border-color);
  color: var(--text-sec);
  border-radius: 6px;
  padding: 0 10px;
  height: 32px;
  font-family: inherit;
  font-size: 12px;
  font-weight: 500;
  cursor: pointer;
  white-space: nowrap;
  transition: background-color 150ms var(--ease-out), color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.lvl-btn.on {
  background: var(--bg-raised);
  color: var(--accent);
  border-color: rgba(229, 184, 75, 0.45);
}
.lvl-btn:focus-visible, .lvl-btn:hover { border-color: var(--border-strong); outline: none; }
.color-hex {
  font-family: var(--font-mono);
  font-size: 13px;
  width: 76px;
  height: 32px;
  background: var(--bg-card);
  border: 1px solid var(--border-color);
  color: var(--text-main);
  padding: 4px 8px;
  border-radius: 6px;
  text-transform: uppercase;
}

/* Inputs, Buttons & Cheat Catalog */
.hc-bar { display: flex; gap: 8px; flex-wrap: wrap; align-items: center; margin-bottom: 12px; }
.hc-input {
  flex: 1 1 240px;
  min-height: 36px;
  background: var(--bg-deep);
  border: 1px solid var(--border-color);
  color: var(--text-main);
  border-radius: 8px;
  padding: 8px 12px;
  font-family: inherit;
  font-size: 14px;
  transition: border-color 150ms var(--ease-out);
}
.hc-input::placeholder { color: var(--text-dim); }
.hc-input:focus { outline: none; border-color: var(--border-strong); }
.hc-bar .segment-group { flex: 0 0 auto; }
.hc-bar .segment-btn, .hc-bulk-row .segment-btn { white-space: nowrap; }
.hc-btn {
  background: var(--bg-raised);
  border: 1px solid var(--border-color);
  color: var(--text-main);
  border-radius: 8px;
  padding: 8px 14px;
  font-family: inherit;
  font-size: 13px;
  font-weight: 500;
  cursor: pointer;
  min-height: 36px;
  white-space: nowrap;
  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.06);
  transition: background-color 150ms var(--ease-out), color 150ms var(--ease-out), border-color 150ms var(--ease-out), transform 120ms var(--ease-out);
}
.hc-btn:hover, .hc-btn:focus-visible { border-color: var(--border-strong); background: #2c2c2f; outline: none; }
.hc-btn:active { transform: scale(0.98); }
.hc-btn.primary {
  background: var(--text-main);
  border-color: var(--text-main);
  color: var(--bg-deep);
  font-weight: 600;
  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.2);
}
.hc-btn.primary:hover { background: #ffffff; border-color: #ffffff; }
.hc-btn:disabled { opacity: 0.45; cursor: default; }

.hc-results { display: flex; flex-direction: column; gap: 8px; }
.hc-game { border: 1px solid var(--border-color); border-radius: 8px; background: var(--bg-deep); }
.hc-game-head {
  display: flex; align-items: center; gap: 12px; padding: 12px; cursor: pointer;
  width: 100%; background: none; border: 0; color: inherit; text-align: left; font: inherit;
}
.hc-game-head:focus-visible { outline: 1px solid var(--border-strong); border-radius: 8px; }
.hc-cover { width: 48px; height: 48px; border-radius: 6px; object-fit: cover; background: var(--bg-raised); flex: 0 0 auto; }
.hc-meta { min-width: 0; flex: 1; }
.hc-title { font-weight: 600; font-size: 14px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.hc-sub { font-size: 12px; color: var(--text-dim); margin-top: 2px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-variant-numeric: tabular-nums; }
.hc-plat { font-size: 11px; font-weight: 500; padding: 2px 8px; border-radius: 6px; background: var(--bg-raised); color: var(--text-sec); border: 1px solid var(--border-color); }
.hc-plat.ps4 { color: var(--text-dim); }
.hc-run { font-size: 11px; font-weight: 500; padding: 2px 8px; border-radius: 6px; background: rgba(76, 195, 138, 0.12); color: var(--accent-green); border: 1px solid rgba(76, 195, 138, 0.28); }
.hc-detail { border-top: 1px solid var(--border-color); padding: 12px; }
.hc-vers { display: flex; flex-wrap: wrap; gap: 8px; margin-bottom: 12px; }
.hc-vers .hc-btn { min-height: 32px; padding: 4px 10px; }
.hc-vers .hc-btn.on { background: var(--text-main); border-color: var(--text-main); color: var(--bg-deep); }
.hc-file {
  display: grid; grid-template-columns: minmax(0,1fr) auto; gap: 8px 12px; align-items: center;
  padding: 12px; border-radius: 8px; background: var(--bg-card); border: 1px solid var(--border-color); margin-top: 8px;
}
.hc-file .hc-fmt { font: 500 11px/1 var(--font-mono); padding: 3px 6px; border-radius: 4px; background: var(--bg-raised); color: var(--accent); margin-right: 6px; }
.hc-file .hc-issue { font-size: 11px; font-weight: 500; padding: 2px 6px; border-radius: 4px; background: rgba(229, 72, 77, 0.14); color: var(--danger); margin-right: 6px; }
.hc-file .hc-have { font-size: 11px; font-weight: 500; padding: 2px 6px; border-radius: 4px; background: rgba(76, 195, 138, 0.14); color: var(--accent-green); margin-right: 6px; }
.hc-cheats { grid-column: 1 / -1; font-size: 12px; color: var(--text-dim); line-height: 1.5; }
.hc-more { margin-top: 8px; }
.hc-bulk { margin-top: 16px; padding-top: 16px; border-top: 1px solid var(--border-color); }
.hc-bulk-row { display: flex; gap: 12px; flex-wrap: wrap; align-items: center; }
.hc-bulk-row label { display: flex; align-items: center; gap: 8px; font-size: 13px; color: var(--text-sec); }
.hc-prog { height: 8px; border-radius: 4px; background: var(--bg-deep); border: 1px solid var(--border-color); overflow: hidden; margin-top: 12px; }
.hc-prog i { display: block; height: 100%; width: 0; background: var(--accent-green); transition: width 240ms var(--ease-out); }

/* Narration & Region Stage */
.tm-tools { display: flex; gap: 8px; flex-wrap: wrap; margin-left: auto; justify-content: flex-end; }
.tm-tools .hc-btn.dirty { background: var(--accent-green); border-color: var(--accent-green); color: var(--bg-deep); font-weight: 600; }
.tm-hint { font-size: 13px; color: var(--text-dim); margin: -8px 0 12px; }
.tm-stage {
  position: relative; width: 100%; height: 0; padding-top: 56.25%;
  background: var(--bg-deep); border: 1px solid var(--border-color); border-radius: 8px;
  overflow: hidden; touch-action: none; -webkit-user-select: none; user-select: none;
  -webkit-touch-callout: none;
}
.tm-stage img { position: absolute; left: 0; top: 0; width: 100%; height: 100%; display: block; -webkit-user-drag: none; pointer-events: none; }
.tm-msg {
  position: absolute; left: 0; right: 0; top: 50%; transform: translateY(-50%);
  text-align: center; color: var(--text-dim); font-size: 14px; padding: 0 24px;
  pointer-events: none; line-height: 1.5;
}
.tm-layer { position: absolute; left: 0; top: 0; right: 0; bottom: 0; }
.tm-box { position: absolute; border: 2px solid var(--accent-green); background: rgba(76, 195, 138, 0.12); cursor: move; touch-action: none; }
.tm-box.sel { border-color: var(--accent); background: rgba(229, 184, 75, 0.12); }
.tm-box.off { border-style: dashed; border-color: var(--text-dim); background: rgba(133, 133, 139, 0.08); }
.tm-chip {
  position: absolute; left: -2px; bottom: 100%; margin-bottom: 4px; background: var(--bg-deep);
  border: 1px solid var(--border-strong); color: var(--text-main); font: 500 12px/1 var(--font-sans);
  padding: 4px 8px; border-radius: 4px; white-space: nowrap; pointer-events: none;
  max-width: 420px; overflow: hidden; text-overflow: ellipsis;
}
.tm-box.off .tm-chip { color: var(--text-dim); }
.tm-del {
  position: absolute; right: -4px; bottom: 100%; margin-bottom: 4px; width: 24px; height: 24px;
  border-radius: 6px; background: var(--danger); color: #fff; border: 1px solid rgba(0, 0, 0, 0.4);
  padding: 0; font: 600 12px/22px var(--font-sans); text-align: center; cursor: pointer; z-index: 3;
}
.tm-box.top .tm-chip { bottom: auto; top: 6px; left: 6px; margin: 0; }
.tm-box.top .tm-del { bottom: auto; top: 6px; right: 6px; margin: 0; }
.tm-h { position: absolute; width: 12px; height: 12px; background: var(--text-main); border: 2px solid var(--bg-deep); border-radius: 4px; z-index: 2; }
.tm-h:after { content: ""; position: absolute; left: -10px; top: -10px; right: -10px; bottom: -10px; }
.tm-box.off .tm-h { background: var(--text-dim); }
.tm-h.nw { left: -6px; top: -6px; cursor: nwse-resize; }
.tm-h.ne { right: -6px; top: -6px; cursor: nesw-resize; }
.tm-h.sw { left: -6px; bottom: -6px; cursor: nesw-resize; }
.tm-h.se { right: -6px; bottom: -6px; cursor: nwse-resize; }
.tm-h.n, .tm-h.s { left: 50%; margin-left: -6px; width: 12px; height: 8px; cursor: ns-resize; }
.tm-h.n { top: -4px; }
.tm-h.s { bottom: -4px; }
.tm-h.e, .tm-h.w { top: 50%; margin-top: -6px; width: 8px; height: 12px; cursor: ew-resize; }
.tm-h.e { right: -4px; }
.tm-h.w { left: -4px; }

.tm-list { display: flex; flex-direction: column; gap: 8px; margin-top: 16px; }
.tm-row {
  display: grid; grid-template-columns: auto minmax(140px, 1fr) auto auto auto;
  grid-template-areas: "num name on nums try" "last last last last last";
  gap: 8px 12px; align-items: center; background: var(--bg-deep);
  border: 1px solid var(--border-color); border-radius: 8px; padding: 12px;
}
.tm-row.sel { border-color: rgba(229, 184, 75, 0.5); }
.tm-row .order-badge { grid-area: num; }
.tm-row .tm-name { grid-area: name; min-height: 36px; padding: 6px 10px; font-size: 14px; }
.tm-row .switch { grid-area: on; }
.tm-row .tm-nums { grid-area: nums; display: flex; gap: 8px; flex-wrap: wrap; }
.tm-row .tm-try { grid-area: try; min-height: 36px; }
.tm-row .tm-last { grid-area: last; font-size: 13px; color: var(--text-dim); line-height: 1.45; overflow-wrap: anywhere; }
.tm-row .tm-last b { color: var(--text-main); font-weight: 500; }
.tm-nums label { display: flex; align-items: center; gap: 4px; font: 500 11px var(--font-mono); color: var(--text-dim); }
.tm-num {
  width: 68px; background: var(--bg-card); border: 1px solid var(--border-color);
  color: var(--text-main); border-radius: 6px; padding: 6px 8px; font: 13px var(--font-mono);
  font-variant-numeric: tabular-nums;
}
.tm-num:focus, .tm-select:focus { outline: none; border-color: var(--border-strong); }
@media (max-width: 760px) {
  .tm-row {
    grid-template-columns: auto minmax(0, 1fr) auto;
    grid-template-areas: "num name on" "nums nums nums" "try try try" "last last last";
  }
}
.tm-ocr {
  margin-top: 12px; padding: 12px 16px; border-radius: 8px; background: var(--bg-deep);
  border: 1px solid var(--border-color); font-size: 14px; line-height: 1.55;
}
.tm-ocr .tm-ocr-head { font-size: 12px; color: var(--text-dim); margin-bottom: 4px; font-variant-numeric: tabular-nums; }
.tm-ocr .tm-ocr-text { font-size: 15px; color: var(--text-main); margin-bottom: 4px; overflow-wrap: anywhere; }
.tm-ocr .tm-ocr-line { font-size: 13px; color: var(--text-sec); overflow-wrap: anywhere; font-variant-numeric: tabular-nums; }

.tm-switches { display: flex; flex-direction: column; }
.tm-pills { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; }
.tm-pill {
  padding: 6px 12px;
  border-radius: 6px;
  border: 1px solid var(--border-color);
  background: var(--bg-deep);
  color: var(--text-sec);
  font-family: inherit;
  font-size: 13px;
  font-weight: 500;
  cursor: pointer;
  transition: background-color 150ms var(--ease-out), color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.tm-pill:hover { background: var(--bg-raised); color: var(--text-main); }
.tm-pill.on {
  background: var(--text-main);
  border-color: var(--text-main);
  color: var(--bg-deep);
  font-weight: 600;
}

.tm-mtabs {
  display: flex; flex-wrap: wrap; gap: 4px; padding: 4px;
  border-radius: 10px; background: var(--bg-deep); border: 1px solid var(--border-color);
  margin-bottom: 12px;
}
.tm-mtab {
  flex: 0 0 auto; padding: 8px 12px; border-radius: 6px; border: 1px solid transparent;
  background: transparent; color: var(--text-sec); font-family: inherit; font-size: 13px; font-weight: 500;
  cursor: pointer; font-variant-numeric: tabular-nums;
  transition: background-color 150ms var(--ease-out), color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.tm-mtab:hover { color: var(--text-main); background: rgba(255, 255, 255, 0.04); }
.tm-mtab.on { background: var(--bg-raised); border-color: var(--border-strong); color: var(--text-main); }

.tm-vbar { display: flex; flex-wrap: wrap; gap: 12px; align-items: center; justify-content: space-between; margin: 12px 0; }
.tm-vgrid { display: grid; grid-template-columns: repeat(auto-fill, minmax(240px, 1fr)); gap: 8px; }
.tm-vcard {
  display: flex; align-items: center; justify-content: space-between; gap: 12px;
  padding: 12px 14px; border-radius: 8px; border: 1px solid var(--border-color);
  background: var(--bg-deep); cursor: pointer; text-align: left;
  transition: background-color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.tm-vcard:hover { border-color: var(--border-strong); background: var(--bg-raised); }
.tm-vcard.on { border-color: rgba(229, 184, 75, 0.55); background: var(--bg-raised); }
.tm-vcard-info { min-width: 0; }
.tm-vcard-name { font-weight: 500; font-size: 14px; color: var(--text-main); }
.tm-vcard-desc { font-size: 12px; color: var(--text-dim); margin-top: 2px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
.tm-vplay {
  flex: 0 0 auto; width: 32px; height: 32px; border-radius: 6px;
  border: 1px solid var(--border-color); background: var(--bg-card); color: var(--text-sec);
  cursor: pointer; display: inline-flex; align-items: center; justify-content: center;
  transition: background-color 150ms var(--ease-out), color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.tm-vplay:hover { background: var(--text-main); color: var(--bg-deep); border-color: var(--text-main); }

.tm-sw {
  display: flex; align-items: center; justify-content: space-between; gap: 12px;
  padding: 12px 0; border-bottom: 1px solid var(--border-color); font-size: 14px; color: var(--text-main);
}
.tm-sw:last-child { border-bottom: 0; }
.tm-select, #tmStable { flex: 0 0 auto; width: 100%; min-height: 36px; }
.tm-stat { display: flex; flex-direction: column; gap: 8px; font-size: 14px; line-height: 1.5; font-variant-numeric: tabular-nums; }
.tm-stat div { display: flex; gap: 10px; align-items: baseline; overflow-wrap: anywhere; }
.tm-stat i { flex: 0 0 auto; width: 8px; height: 8px; border-radius: 50%; background: var(--text-dim); display: inline-block; transform: translateY(-1px); }
.tm-stat i.ok { background: var(--accent-green); }
.tm-stat i.bad { background: var(--danger); }
.tm-stat b { font-weight: 500; color: var(--text-main); }
.tm-stat span { color: var(--text-sec); }

.tm-log { display: flex; flex-direction: column; gap: 8px; max-height: 380px; overflow: auto; }
.tm-log > div {
  display: grid; grid-template-columns: auto minmax(0, 1fr) auto; gap: 12px;
  align-items: baseline; padding: 8px 12px; border-radius: 8px;
  background: var(--bg-deep); border: 1px solid var(--border-color);
}
.tm-log b { font: 500 12px var(--font-sans); padding: 2px 8px; border-radius: 6px; background: var(--bg-raised); color: var(--text-sec); white-space: nowrap; }
.tm-log span { overflow-wrap: anywhere; font-size: 14px; color: var(--text-main); }
.tm-log small { color: var(--text-dim); font-size: 12px; white-space: nowrap; font-variant-numeric: tabular-nums; }

/* Narration Mode Preset Cards */
.tm-preset-grid { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 12px; margin-top: 12px; }
@media (max-width: 820px) { .tm-preset-grid { grid-template-columns: 1fr; } }
.tm-preset-card {
  display: flex; flex-direction: column; gap: 4px; text-align: left;
  padding: 14px 16px; border-radius: 8px; border: 1px solid var(--border-color);
  background: var(--bg-deep); color: var(--text-main); cursor: pointer; font-family: inherit;
  transition: background-color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.tm-preset-card:hover { background: var(--bg-raised); border-color: var(--border-strong); }
.tm-preset-card.on {
  background: var(--bg-raised);
  border-color: rgba(229, 184, 75, 0.55);
  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.08);
}
.tm-preset-card strong { font-size: 14px; font-weight: 600; color: var(--text-main); display: flex; align-items: center; justify-content: space-between; gap: 8px; }
.tm-preset-card.on strong { color: var(--accent); }
.tm-preset-card span { font-size: 12px; color: var(--text-sec); line-height: 1.45; }

/* Network DNS */
.dns-text {
  width: 100%; min-height: 148px; background: var(--bg-deep); border: 1px solid var(--border-color);
  color: var(--text-main); border-radius: 8px; padding: 12px; font: 13px/1.5 var(--font-mono); resize: vertical;
}
.dns-text:focus { outline: none; border-color: var(--border-strong); }
.dns-recent { display: flex; flex-direction: column; gap: 6px; max-height: 320px; overflow: auto; font: 13px/1.4 var(--font-mono); }
.dns-recent div { display: flex; gap: 10px; align-items: center; }
.dns-recent b { font: 500 11px var(--font-sans); padding: 2px 8px; border-radius: 4px; min-width: 48px; text-align: center; }
.dns-recent .k1 b { background: rgba(229, 72, 77, 0.14); color: var(--danger); }
.dns-recent .k0 b { background: rgba(76, 195, 138, 0.14); color: var(--accent-green); }
.dns-recent .k2 b { background: rgba(229, 184, 75, 0.14); color: var(--accent); }
.dns-recent span { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }

.cheat-head { font-size: 14px; color: var(--text-main); padding: 8px 0 4px; line-height: 1.5; }
.cheat-head b { color: var(--text-main); font-weight: 600; }
.cheat-note { font-size: 13px; color: var(--text-sec); line-height: 1.55; margin-top: 8px; }
.cheat-note b { color: var(--text-main); font-weight: 500; }
.cheat-note.warn { color: var(--accent); border-left: 2px solid var(--accent); padding-left: 12px; }
.cheat-name { display: flex; flex-direction: column; gap: 4px; min-width: 0; }
.cheat-name .nm { color: var(--text-main); overflow-wrap: anywhere; }
.cheat-name .sub { font-size: 12px; color: var(--text-dim); }
.cheat-master {
  font-size: 11px; color: var(--accent); border: 1px solid rgba(229, 184, 75, 0.35);
  border-radius: 4px; padding: 2px 6px; white-space: nowrap;
}

/* Switches & Segmented Controls */
.switch { position: relative; display: inline-block; width: 44px; height: 24px; flex: 0 0 auto; }
.switch input { opacity: 0; width: 0; height: 0; }
.slider {
  position: absolute; cursor: pointer; top: 0; left: 0; right: 0; bottom: 0;
  background-color: var(--bg-raised); border: 1px solid var(--border-strong);
  transition: background-color 160ms var(--ease-out), border-color 160ms var(--ease-out);
  border-radius: 24px;
}
.slider:before {
  position: absolute; content: ""; height: 18px; width: 18px; left: 2px; bottom: 2px;
  background-color: var(--text-main);
  transition: transform 160ms var(--ease-out);
  border-radius: 50%;
}
input:checked + .slider { background-color: var(--accent-green); border-color: var(--accent-green); }
input:checked + .slider:before { transform: translateX(20px); background-color: var(--bg-deep); }

.grid-2 { display: grid; grid-template-columns: 1fr 1fr; gap: 16px; }
@media (max-width: 600px) { .grid-2 { grid-template-columns: 1fr; } }

.segment-group {
  display: flex;
  background: var(--bg-deep);
  border: 1px solid var(--border-color);
  border-radius: 8px;
  padding: 4px;
  gap: 4px;
}
.segment-btn {
  flex: 1;
  background: transparent;
  border: 1px solid transparent;
  color: var(--text-sec);
  padding: 6px 12px;
  font-family: inherit;
  font-size: 13px;
  font-weight: 500;
  border-radius: 6px;
  cursor: pointer;
  transition: background-color 150ms var(--ease-out), color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.segment-btn:hover { color: var(--text-main); }
.segment-btn.active {
  background: var(--bg-raised);
  border-color: var(--border-strong);
  color: var(--text-main);
  font-weight: 600;
  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.08);
}

.form-group { display: flex; flex-direction: column; gap: 8px; }
.form-label {
  display: flex; justify-content: space-between; align-items: baseline; gap: 8px;
  font-size: 13px; font-weight: 500; color: var(--text-sec);
}
.form-label b { color: var(--text-main); font-weight: 600; }
.form-val {
  color: var(--text-main);
  font-weight: 500;
  font-family: var(--font-mono);
  font-size: 13px;
  font-variant-numeric: tabular-nums;
}
input[type="range"] {
  -webkit-appearance: none;
  width: 100%;
  height: 6px;
  background: var(--bg-deep);
  border: 1px solid var(--border-color);
  border-radius: 4px;
  outline: none;
}
input[type="range"]::-webkit-slider-thumb {
  -webkit-appearance: none;
  width: 16px;
  height: 16px;
  background: var(--text-main);
  border-radius: 50%;
  cursor: pointer;
  border: 2px solid var(--bg-deep);
}

/* Sticky Action Bar & Quiet Danger Unload */
.action-bar {
  display: flex;
  gap: 12px;
  position: sticky;
  bottom: 16px;
  z-index: 100;
}
.btn-save {
  flex: 2;
  background: var(--text-main);
  border: 1px solid var(--text-main);
  color: var(--bg-deep);
  height: 44px;
  padding: 0 20px;
  font-family: inherit;
  font-size: 14px;
  font-weight: 600;
  border-radius: 8px;
  cursor: pointer;
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.45), inset 0 1px 0 rgba(255, 255, 255, 0.25);
  transition: background-color 150ms var(--ease-out), transform 120ms var(--ease-out);
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 8px;
}
.btn-save:hover { background: #ffffff; }
.btn-save:active { transform: scale(0.98); }
.btn-reset {
  flex: 1;
  background: var(--bg-card);
  border: 1px solid var(--border-strong);
  color: var(--text-main);
  height: 44px;
  padding: 0 16px;
  font-family: inherit;
  font-size: 14px;
  font-weight: 500;
  border-radius: 8px;
  cursor: pointer;
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.45);
  transition: background-color 150ms var(--ease-out), border-color 150ms var(--ease-out);
}
.btn-reset:hover { background: var(--bg-raised); }

.btn-unload {
  width: 100%;
  height: 44px;
  background: rgba(229, 72, 77, 0.12);
  border: 1px solid rgba(229, 72, 77, 0.35);
  color: #f28b8e;
  padding: 0 20px;
  font-family: inherit;
  font-size: 14px;
  font-weight: 600;
  border-radius: 8px;
  cursor: pointer;
  transition: background-color 150ms var(--ease-out), border-color 150ms var(--ease-out), color 150ms var(--ease-out);
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 8px;
}
.btn-unload:hover {
  background: var(--danger);
  border-color: var(--danger);
  color: #ffffff;
}

/* Quiet Graphite Toast (no neon bounce) */
.toast {
  position: fixed;
  bottom: 76px;
  left: 50%;
  transform: translateX(-50%) translateY(8px);
  background: var(--bg-raised);
  color: var(--text-main);
  border: 1px solid var(--border-strong);
  border-left: 3px solid var(--accent-green);
  font-weight: 500;
  font-size: 13px;
  padding: 10px 16px;
  border-radius: 8px;
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.55);
  opacity: 0;
  pointer-events: none;
  transition: opacity 180ms var(--ease-out), transform 180ms var(--ease-out);
  z-index: 1000;
  max-width: min(720px, calc(100vw - 32px));
  text-align: center;
  line-height: 1.45;
}
.toast.bad {
  border-left-color: var(--danger);
  color: #f8b4b6;
}
.toast.show {
  opacity: 1;
  transform: translateX(-50%) translateY(0);
}

@media (min-width: 1000px) {
  .metrics-list { display: grid; grid-template-columns: 1fr 1fr; gap: 8px; }
}
@media (max-width: 860px) {
  .tabbar { justify-content: flex-start; overflow-x: auto; -webkit-overflow-scrolling: touch; }
  .tabbar .lr { display: none; }
  .tabbar button { min-width: auto; padding: 0 12px; font-size: 13px; }
}

/* Translation & QR Pairing Components */
.tm-qr-wrap {
  display: flex; gap: 16px; align-items: center; flex-wrap: wrap;
  background: var(--bg-deep); border: 1px solid var(--border-color);
  border-radius: 8px; padding: 16px; margin-bottom: 16px;
}
.tm-qr-img {
  width: 112px; height: 112px; border-radius: 8px; background: #ffffff;
  padding: 6px; flex: 0 0 auto;
}
.tm-qr-meta { flex: 1 1 220px; min-width: 0; display: flex; flex-direction: column; gap: 8px; }
.tm-qr-url {
  font: 500 15px/1.35 var(--font-mono);
  color: var(--accent);
  word-break: break-all;
}
.tm-badge-vh {
  display: inline-flex; align-items: center; gap: 4px;
  background: rgba(229, 184, 75, 0.12); color: var(--accent);
  border: 1px solid rgba(229, 184, 75, 0.30);
  padding: 2px 8px; border-radius: 4px; font-size: 11px; font-weight: 500;
}
.tm-badge-cnt {
  display: inline-flex; align-items: center;
  background: rgba(76, 195, 138, 0.12); color: var(--accent-green);
  border: 1px solid rgba(76, 195, 138, 0.28);
  padding: 2px 8px; border-radius: 4px; font-size: 11px; font-weight: 500;
  font-variant-numeric: tabular-nums;
}
.tm-badge-src {
  display: inline-block; padding: 2px 6px; border-radius: 4px;
  font: 500 11px/1.3 var(--font-mono);
  background: var(--bg-raised); color: var(--text-sec);
  border: 1px solid var(--border-color); margin-right: 6px;
}
.tm-badge-src.vh {
  background: rgba(229, 184, 75, 0.14); color: var(--accent);
  border-color: rgba(229, 184, 75, 0.32);
}
.tm-badge-src.ok {
  background: rgba(76, 195, 138, 0.14); color: var(--accent-green);
  border-color: rgba(76, 195, 138, 0.32);
}
.tm-prof-list {
  max-height: 320px; overflow-y: auto; display: flex; flex-direction: column; gap: 8px;
  margin-top: 12px; padding-right: 4px;
}
.tm-prof-item {
  display: flex; align-items: center; justify-content: space-between; gap: 12px;
  padding: 12px; border-radius: 8px;
  background: var(--bg-deep); border: 1px solid var(--border-color);
}
.tm-prof-item.on {
  background: var(--bg-raised); border-color: rgba(229, 184, 75, 0.45);
}
.tm-prof-main { min-width: 0; flex: 1 1 auto; }
.tm-prof-title { font-size: 14px; font-weight: 600; color: var(--text-main); display: flex; flex-wrap: wrap; align-items: center; gap: 8px; }
.tm-prof-sub { font-size: 12px; color: var(--text-dim); margin-top: 4px; line-height: 1.45; }
.tm-key-box {
  background: var(--bg-deep); border: 1px solid var(--border-color);
  border-radius: 8px; padding: 14px 16px; margin-top: 12px;
}
.tm-key-stat { font-size: 12px; color: var(--accent-green); font-family: var(--font-mono); }
.tm-key-stat.empty { color: var(--text-dim); }
.tm-cswatches { display: flex; gap: 8px; align-items: center; flex-wrap: wrap; }
.tm-cswatch {
  width: 28px; height: 28px; border-radius: 6px; cursor: pointer;
  border: 1px solid var(--border-strong);
  transition: border-color 150ms var(--ease-out);
}
.tm-cswatch.on { border: 2px solid var(--text-main); box-shadow: 0 0 0 2px var(--bg-deep) inset; }
.tm-test-out {
  margin-top: 12px; padding: 14px 16px; border-radius: 8px;
  background: var(--bg-deep); border: 1px solid var(--border-color);
  font-size: 13px; line-height: 1.55; color: var(--text-main);
  font-variant-numeric: tabular-nums;
}
.tm-test-vi { font-size: 16px; font-weight: 600; color: var(--accent); margin: 8px 0; }
</style>
</head>
<body>
<div class="container">
  <div class="header">
    <div class="title-group" style="display:flex;align-items:center;gap:14px">
      <img src="data:image/png;base64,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" alt="PSVIETHOA"
           style="width:40px;height:40px;border-radius:8px;flex:0 0 auto">
      <div>
        <h1>PSVietHoa Overlays</h1>
        <p>Dịch game, thuyết minh giọng đọc và quản lý phần cứng trực tiếp trên PS5</p>
      </div>
    </div>
    <div class="status-pill">
      <span class="status-dot"></span>
      <span>Đang chạy trong SceShellUI</span>
    </div>
  </div>

  <div class="tabbar" id="tabBar">
    <span class="lr">L1</span>
    <button type="button" class="on" data-tab="overview">Tổng quan</button>
    <button type="button" data-tab="translate">Dịch game</button>
    <button type="button" data-tab="tm">Thuyết minh</button>
    <button type="button" data-tab="cheat">Cheat</button>
    <button type="button" data-tab="metrics">Mục hiển thị</button>
    <button type="button" data-tab="cooling">Làm mát</button>
    <button type="button" data-tab="net">Mạng</button>
    <button type="button" data-tab="system">Hệ thống</button>
    <span class="lr">R1</span>
  </div>

  <div class="tabpane on" data-tab="overview">
  <!-- Live Screen Preview -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Xem trước trên màn hình PS5</div>
      <div style="font-size: 13px; color: var(--text-dim);">Tỉ lệ 16:9</div>
    </div>
    <div class="preview-container" id="previewContainer">
      <div class="preview-screen-label">PLAYSTATION 5</div>
      <div class="preview-overlay-bar" id="previewBar"></div>
    </div>
  </div>

  <!-- Screen Position -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Vị trí trên màn hình</div>
    </div>
    <div class="form-group" style="margin-bottom:16px">
      <label class="form-label">Kiểu xếp</label>
      <div class="segment-group" id="layoutSegment">
        <button type="button" class="segment-btn active" data-val="0">Cột dọc</button>
        <button type="button" class="segment-btn" data-val="1">Hàng ngang</button>
      </div>
    </div>
    <div class="grid-2">
      <div class="form-group">
        <label class="form-label">Theo chiều dọc</label>
        <div class="segment-group" id="posVSegment">
          <button type="button" class="segment-btn active" data-val="0">Trên</button>
          <button type="button" class="segment-btn" data-val="1">Dưới</button>
        </div>
      </div>
      <div class="form-group">
        <label class="form-label">Theo chiều ngang</label>
        <div class="segment-group" id="posHSegment">
          <button type="button" class="segment-btn active" data-val="0">Trái</button>
          <button type="button" class="segment-btn" data-val="1">Giữa</button>
          <button type="button" class="segment-btn" data-val="2">Phải</button>
        </div>
      </div>
      <div class="form-group">
        <div class="form-label">
          <span>Lề ngang</span>
          <span class="form-val" id="valOffsetX">24 px</span>
        </div>
        <input type="range" id="inputOffsetX" min="0" max="400" step="4" value="24">
      </div>
      <div class="form-group">
        <div class="form-label">
          <span>Lề dọc</span>
          <span class="form-val" id="valOffsetY">0 px</span>
        </div>
        <input type="range" id="inputOffsetY" min="0" max="200" step="2" value="0">
      </div>
    </div>
  </div>

  <!-- Appearance & Styling -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Kiểu dáng và kích thước</div>
    </div>
    <div class="grid-2">
      <div class="form-group">
        <div class="form-label">
          <span>Cỡ chữ</span>
          <span class="form-val" id="valFontSize">18 pt</span>
        </div>
        <input type="range" id="inputFontSize" min="12" max="32" step="1" value="18">
      </div>
      <div class="form-group">
        <div class="form-label">
          <span>Chiều cao dòng</span>
          <span class="form-val" id="valBarHeight">34 px</span>
        </div>
        <input type="range" id="inputBarHeight" min="24" max="56" step="2" value="34">
      </div>
      <div class="form-group">
        <div class="form-label">
          <span>Độ mờ của nền</span>
          <span class="form-val" id="valBgOpacity">70%</span>
        </div>
        <input type="range" id="inputBgOpacity" min="0" max="100" step="5" value="70">
      </div>
      <div class="form-group">
        <label class="form-label">Màu nền (mặc định tắt)</label>
        <div class="color-input-wrapper">
          <button type="button" class="swatch" id="inputBgColor" data-val="#000000" style="background:#000000" title="Bam de doi mau"></button>
          <input type="text" class="color-hex" id="inputBgColorHex" value="#000000" maxlength="7">
          <label class="switch" style="margin-left: auto;">
            <input type="checkbox" id="inputBgVisible" checked>
            <span class="slider"></span>
          </label>
        </div>
      </div>
    </div>
  </div>

  <!-- Quick Gamepad Hub & Narration Service Mode (Overview) -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Mở menu Cheat + Việt hóa bằng tay cầm</div>
      <label class="switch" style="margin-left:auto;">
        <input type="checkbox" id="inputCheatMenu">
        <span class="slider"></span>
      </label>
    </div>
    <div class="cheat-note" id="padStatus" style="margin-top:0;"></div>
    <div class="cheat-note" data-i18n-html="menuHowto" style="margin-top:0;">
      Trong game, giữ tổ hợp này để mở menu chọn nhanh: <b>Cheat</b>, <b>Cài đặt Thuyết minh</b> hoặc <b>Chỉnh vùng trên TV</b>.
      Khi mở menu tay cầm tự khóa khỏi game để nhân vật không bị di chuyển.
    </div>
    <div class="form-group" style="margin-top:12px;">
      <div class="form-label">Tổ hợp nút mở menu</div>
      <div class="segment-group" id="comboPicker" style="flex-wrap:wrap;"></div>
    </div>
    <div class="form-group" style="margin-top:12px;">
      <div class="form-label">
        Phải giữ bao lâu mới mở
        <span class="form-val" id="cheatHoldVal">0,8 giây</span>
      </div>
      <input type="range" id="inputCheatHold" min="0" max="3000" step="100" value="800">
    </div>
    <div class="tm-sw" style="margin-top:14px;border-top:1px solid rgba(255,255,255,.08);border-bottom:0;padding-top:14px;">
      <div>
        <div style="font-weight:600;">Chế độ Thuyết minh AI (OCR + Giọng đọc)</div>
        <div class="cheat-note" id="tmSvcStatusOv" style="margin-top:2px;">Tắt khi không cần đọc phụ đề để giải phóng 100% CPU/RAM cho game.</div>
      </div>
      <label class="switch"><input type="checkbox" id="tmSvcOverview" checked><span class="slider"></span></label>
    </div>
  </div>

  </div>

  <div class="tabpane" data-tab="metrics">
  <!-- Telemetry Metrics & Order -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Các mục hiển thị và thứ tự</div>
      <div style="font-size: 13px; color: var(--text-dim);">Dùng ▲ / ▼ để sắp xếp</div>
    </div>
    <div class="metrics-list" id="metricsList"></div>
  </div>

  </div>

  <div class="tabpane" data-tab="cooling">
  <!-- PSVIETHOA: quat theo nhiet -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Ghi đè quạt</div>
      <label class="switch">
        <input type="checkbox" id="inputFanAuto">
        <span class="slider"></span>
      </label>
    </div>

    <div class="fan-live">
      <div><small>Nhiệt SoC</small><b id="fanSocNow">--</b></div>
      <div><small>Nhiệt CPU</small><b id="fanCpuNow">--</b></div>
      <div><small>Quạt đang giữ SoC</small><b id="fanServo">--</b></div>
      <div><small>Tốc độ quạt</small><b id="fanPctNow">--</b></div>
    </div>

    <p data-i18n-html="fanExplain" style="font-size:13px;color:var(--text-sec);line-height:1.6;margin-bottom:12px">
      Mục tiêu là <b>nhiệt CPU</b> — đúng số hiện trên HUD. Overlay theo dõi CPU mỗi giây:
      CPU <b>chạm mục tiêu</b> thì ép quạt chạy mạnh, CPU <b>xuống dưới mục tiêu 3&deg;</b>
      thì nhả quạt về cho máy tự lo ngay. PS5 không cho đặt thẳng tốc độ quạt, và bộ
      điều khiển của máy tự giữ quạt mạnh thêm vài giây sau khi nhiệt đã xuống.
      Tắt công tắc là trả mục tiêu gốc lại cho hệ thống.
    </p>

    <div class="fan-wrap">
      <div class="fan-gauge">
        <svg viewBox="0 0 240 128">
          <path d="M20 118 A100 100 0 0 1 220 118" fill="none"
                stroke="#232325" stroke-width="14" stroke-linecap="round"/>
          <path id="fanArc" d="M20 118 A100 100 0 0 1 220 118" fill="none"
                stroke="#e5b84b" stroke-width="14" stroke-linecap="round"
                stroke-dasharray="314" stroke-dashoffset="157"/>
        </svg>
        <div class="fan-read">
          <b id="fanTargetBig">70°</b>
          <span>Mục tiêu</span>
        </div>
      </div>
      <div class="fan-now" id="fanState">Đang để hệ thống tự điều chỉnh</div>
      <input type="range" id="inputFanTarget" min="50" max="91" step="1" value="70"
             style="width:100%;margin-top:8px">
      <div class="fan-scale">
        <span>50° &middot; Quạt mạnh, máy mát</span>
        <span>70° &middot; Cân bằng</span>
        <span>91° &middot; Quạt êm, máy nóng</span>
      </div>
    </div>
  </div>

  </div>

  <div class="tabpane" data-tab="cheat">
  <!-- PSVIETHOA: cheat cua game dang chay. Danh sach den tu dich vu trong
       loader qua /api/cheat/state — payload nay khong tu doc file cheat. -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Cheat của game đang chạy</div>
      <div style="display:flex; gap:8px; margin-left:auto;">
        <button type="button" class="btn-reorder" id="cheatReload" style="width:auto; padding:6px 12px;">Đọc lại file</button>
        <button type="button" class="btn-reorder" id="cheatAllOff" style="width:auto; padding:6px 12px;">Tắt hết</button>
      </div>
    </div>
    <div class="cheat-head" id="cheatGameInfo">Đang đọc…</div>
    <div class="cheat-note" id="cheatNote"></div>
    <div class="cheat-note" data-i18n-html="cheatHowto">
      Chép file cheat vào <b>/data/PSVIETHOA/cheat</b>, đặt tên
      <b>&lt;TITLEID&gt;_&lt;phiên bản&gt;.json</b> (hoặc <b>.shn</b>,
      <b>.mc4</b>) — ví dụ <b>PPSA04264_01.005.000.mc4</b>. Thay file xong bấm
      <b>Đọc lại file</b>, không cần nạp lại ELF.
    </div>
    <div class="metrics-list" id="cheatList"></div>
  </div>

  <!-- PSVIETHOA: kho cheat online. Trinh duyet dang mo trang nay tu tai danh
       sach + file (CORS mo), roi gui file sang may qua /api/cheat/upload. -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Kho cheat online</div>
    </div>
    <div class="hc-bar">
      <input type="text" class="hc-input" id="hcSearch" placeholder="Tên game hoặc mã (PPSA…, CUSA…)" autocomplete="off">
      <div class="segment-group" id="hcPlat">
        <button type="button" class="segment-btn active" data-val="All">Tất cả</button>
        <button type="button" class="segment-btn" data-val="PS5">PS5</button>
        <button type="button" class="segment-btn" data-val="PS4">PS4</button>
      </div>
      <button type="button" class="hc-btn" id="hcRunning">Game đang chạy</button>
    </div>
    <div class="cheat-note" id="hcStatus">Gõ tên game hoặc bấm Game đang chạy để tìm cheat.</div>
    <div class="hc-results" id="hcResults"></div>
    <div class="hc-bulk" id="hcBulk">
      <div class="form-label" style="margin-bottom:8px;">Tải nguyên kho về máy</div>
      <div class="hc-bulk-row">
        <div class="segment-group" id="hcBulkPlat">
          <button type="button" class="segment-btn active" data-val="PS5">PS5</button>
          <button type="button" class="segment-btn" data-val="PS4">PS4</button>
          <button type="button" class="segment-btn" data-val="All">PS5 + PS4</button>
        </div>
        <label><input type="checkbox" id="hcBulkSkip" checked> Bỏ qua file máy đã có</label>
        <button type="button" class="hc-btn primary" id="hcBulkGo">Tải nguyên kho</button>
        <button type="button" class="hc-btn" id="hcBulkStop" hidden>Dừng</button>
      </div>
      <div class="hc-prog" id="hcBulkBar" hidden><i></i></div>
      <div class="cheat-note" id="hcBulkStatus">Tải mọi file cheat của nền tảng đã chọn vào /data/PSVIETHOA/cheat. Trùng tên thì giữ file có nhiều cheat nhất. Đừng đóng trang khi đang tải.</div>
    </div>
    <div class="cheat-note" data-i18n-html="hcHowto">
      File được tải bằng <b>trình duyệt
      đang mở trang này</b> rồi gửi sang máy, lưu vào <b>/data/PSVIETHOA/cheat</b> với
      tên <b>&lt;TITLEID&gt;_&lt;phiên bản&gt;</b> — mở trang từ PC thì PS5 không cần internet.
      Một phiên bản có nhiều file thì cheat engine dùng <b>.json</b> trước, rồi <b>.shn</b>,
      rồi <b>.mc4</b>; hai file cùng đuôi thì máy chỉ giữ được một.
    </div>
  </div>

  </div>

  <!-- ==================== TAB 1: DỊCH GAME (#translate) ==================== -->
  <div class="tabpane" data-tab="translate">
  <!-- 1. Kết nối điện thoại & Tổng quan dịch -->
  <div class="card">
    <div class="card-header">
      <div>
        <div class="card-title">Dịch game Việt hóa offline &amp; AI online</div>
        <div class="cheat-note" id="tmSvcStatusTr" style="margin-top:4px;">Chạy độc lập 100% trên PS5, không cần PC hay ứng dụng thứ ba.</div>
      </div>
      <label class="switch" style="margin-left:auto;">
        <input type="checkbox" id="tmSvcTranslate" checked>
        <span class="slider"></span>
      </label>
    </div>
    <div class="tm-qr-wrap">
      <img class="tm-qr-img" id="tmQrImg" src="/api/qr.svg" alt="Mã QR cấu hình điện thoại">
      <div class="tm-qr-meta">
        <div style="font-size:13px;color:var(--text-sec);">Quét mã QR bằng điện thoại cùng Wi-Fi để chọn 223 hồ sơ game và lưu API key</div>
        <div class="tm-qr-url" id="tmQrUrl">http://127.0.0.1:8386/#translate</div>
        <div style="display:flex;gap:8px;flex-wrap:wrap;margin-top:4px;">
          <button type="button" class="hc-btn primary" id="tmShowQrTv">Hiện mã QR trên TV</button>
          <button type="button" class="hc-btn" id="tmCopyUrl">Sao chép địa chỉ</button>
        </div>
      </div>
    </div>
    <div class="fan-live" style="margin-bottom:0;">
      <div><small>Hồ sơ game</small><b id="tmCntGames">223 game</b></div>
      <div><small>Câu đang nạp</small><b id="tmCntLines">0 câu</b></div>
      <div><small>Khớp Việt hóa</small><b id="tmCntHits">0</b></div>
      <div><small>Dịch online</small><b id="tmCntOnline">0</b></div>
    </div>
  </div>

  <!-- 2. Kho 223 Hồ sơ Game ps5tiengviet & Gói Việt Hóa Offline -->
  <div class="card">
    <div class="card-header">
      <div>
        <div class="card-title">Kho 223 hồ sơ game ps5tiengviet</div>
        <div class="cheat-note" id="tmActiveGameBanner" style="margin-top:4px;">Đang tải danh sách hồ sơ game…</div>
      </div>
      <button type="button" class="hc-btn" id="tmProfAuto" style="margin-left:auto;">Tự nhận theo game</button>
    </div>
    <div class="hc-bar" style="margin-bottom:8px;">
      <input type="text" class="hc-input" id="tmProfSearch" placeholder="Tìm game (God of War, GTA VI, Wukong, RDR2, Sekiro, PPSA…)" autocomplete="off">
      <div class="tm-pills" id="tmProfFilter">
        <button type="button" class="tm-pill on" data-pf="all">Tất cả (223)</button>
        <button type="button" class="tm-pill" data-pf="vh">Nhãn Việt hóa (78)</button>
        <button type="button" class="tm-pill" data-pf="local">Có bộ câu sẵn</button>
      </div>
    </div>
    <div class="tm-prof-list" id="tmProfList"></div>
    <div class="tm-key-box">
      <div class="form-label" style="margin-bottom:8px;">
        <span>Nạp thêm gói câu Việt hóa riêng (file <code>.tsv</code>, mỗi dòng <code>Tiếng Anh[TAB]Tiếng Việt</code>)</span>
      </div>
      <div style="display:flex;gap:8px;flex-wrap:wrap;align-items:center;">
        <input type="file" id="tmTsvFile" accept=".tsv,.txt" style="font-size:13px;color:var(--text-sec);max-width:260px;">
        <button type="button" class="hc-btn" id="tmTsvUpload">Tải gói .tsv vào PS5</button>
        <span class="cheat-note" id="tmTsvStatus" style="margin:0;">Lưu vào /data/thuyetminh/viethoa/ trên PS5.</span>
      </div>
    </div>
  </div>

  <!-- 3. Nguồn Dịch Online trực tiếp trên PS5 & Cấu hình API Key -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Nguồn dịch online &amp; API key</div>
      <span class="form-val" id="tmHttpBadge" style="margin-left:auto;color:var(--accent-green);">HTTPS PS5 sẵn sàng</span>
    </div>
    <div class="form-group">
      <div class="form-label">Chế độ dịch</div>
      <div class="segment-group" id="tmTrModeSeg">
        <button type="button" class="segment-btn active" data-mode="2">Việt hóa + Dịch online</button>
        <button type="button" class="segment-btn" data-mode="1">Chỉ Việt hóa offline</button>
        <button type="button" class="segment-btn" data-mode="0">Tắt dịch · Game sẵn Việt</button>
      </div>
    </div>
    <div class="form-group" style="margin-top:16px;">
      <div class="form-label">Nhà cung cấp AI (PS5 gọi HTTPS giữ kết nối Keep-Alive, tự lưu cache offline)</div>
      <div class="tm-pills" id="tmProviderPills">
        <button type="button" class="tm-pill on" data-pv="auto">Tự động (AI → Google Free)</button>
        <button type="button" class="tm-pill" data-pv="gemini">Google Gemini</button>
        <button type="button" class="tm-pill" data-pv="groq">Groq Cloud</button>
        <button type="button" class="tm-pill" data-pv="custom">DeepSeek / OpenAI / OpenRouter</button>
        <button type="button" class="tm-pill" data-pv="google_free">Google Free (không cần key)</button>
      </div>
    </div>

    <div class="tm-key-box">
      <div class="form-label">
        <span><b>Google Gemini API key</b> — hiểu bối cảnh nhân vật &amp; từ điển 223 game</span>
        <span class="tm-key-stat empty" id="tmGeminiStat">Chưa đặt key</span>
      </div>
      <div class="hc-bar" style="margin:8px 0;">
        <input type="password" class="hc-input" id="tmGeminiKey" placeholder="Dán mã API key Google Gemini vào đây (để trống nếu giữ nguyên)" autocomplete="off">
        <button type="button" class="hc-btn" id="tmGeminiClear">Xoá key</button>
      </div>
      <div style="display:flex;gap:8px;flex-wrap:wrap;align-items:center;">
        <span style="font-size:12px;color:var(--text-dim);">Model:</span>
        <input type="text" class="hc-input" id="tmGeminiModel" value="gemini-3.5-flash-lite" style="max-width:220px;min-height:32px;padding:4px 10px;font-size:13px;">
        <button type="button" class="tm-pill" data-gm="gemini-3.5-flash-lite">3.5-flash-lite</button>
        <button type="button" class="tm-pill" data-gm="gemini-3.5-flash">3.5-flash</button>
        <button type="button" class="tm-pill" data-gm="gemini-3.8-flash">3.8-flash</button>
      </div>
    </div>

    <div class="tm-key-box">
      <div class="form-label">
        <span><b>Groq Cloud API key</b> — độ trễ thấp</span>
        <span class="tm-key-stat empty" id="tmGroqStat">Chưa đặt key</span>
      </div>
      <div class="hc-bar" style="margin:8px 0;">
        <input type="password" class="hc-input" id="tmGroqKey" placeholder="Dán mã gsk_... vào đây" autocomplete="off">
        <button type="button" class="hc-btn" id="tmGroqClear">Xoá key</button>
      </div>
      <div style="display:flex;gap:8px;flex-wrap:wrap;align-items:center;">
        <span style="font-size:12px;color:var(--text-dim);">Model:</span>
        <input type="text" class="hc-input" id="tmGroqModel" value="llama-3.3-70b-versatile" style="max-width:230px;min-height:32px;padding:4px 10px;font-size:13px;">
        <button type="button" class="tm-pill" data-gqm="llama-3.3-70b-versatile">llama-3.3-70b</button>
        <button type="button" class="tm-pill" data-gqm="llama-3.1-8b-instant">llama-3.1-8b</button>
      </div>
    </div>

    <div class="tm-key-box">
      <div class="form-label">
        <span><b>DeepSeek / OpenAI / OpenRouter</b> — chuẩn <code>/v1/chat/completions</code></span>
        <span class="tm-key-stat empty" id="tmCustomStat">Chưa đặt key</span>
      </div>
      <div style="display:flex;gap:8px;flex-wrap:wrap;margin:8px 0;">
        <button type="button" class="tm-pill" data-cep="https://api.deepseek.com" data-cmd="deepseek-chat">Mẫu DeepSeek</button>
        <button type="button" class="tm-pill" data-cep="https://api.openai.com/v1" data-cmd="gpt-4.1-mini">Mẫu OpenAI</button>
        <button type="button" class="tm-pill" data-cep="https://openrouter.ai/api/v1" data-cmd="google/gemini-3.5-flash-lite">Mẫu OpenRouter</button>
      </div>
      <div class="grid-2" style="gap:8px;margin-bottom:8px;">
        <input type="text" class="hc-input" id="tmCustomEndpoint" placeholder="https://api.deepseek.com">
        <input type="text" class="hc-input" id="tmCustomModel" placeholder="deepseek-chat">
      </div>
      <div class="hc-bar" style="margin:0;">
        <input type="password" class="hc-input" id="tmCustomKey" placeholder="Dán mã sk-... vào đây" autocomplete="off">
        <button type="button" class="hc-btn" id="tmCustomClear">Xoá key</button>
      </div>
    </div>

    <div class="form-group" style="margin-top:16px;">
      <div class="form-label">Quy tắc dịch bổ sung (tuỳ chọn)</div>
      <input type="text" class="hc-input" id="tmExtraPrompt" placeholder="Ví dụ: Xưng hô cha - con, giữ nguyên tên địa danh và vũ khí...">
    </div>
    <div style="display:flex;gap:12px;align-items:center;flex-wrap:wrap;margin-top:16px;">
      <button type="button" class="hc-btn primary" id="tmSaveApiBtn">Lưu cấu hình dịch &amp; API key</button>
      <span class="cheat-note" id="tmLastTrErr" style="margin:0;"></span>
    </div>
  </div>

  <!-- 4. Phụ đề Tiếng Việt trên màn hình TV -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Phụ đề tiếng Việt trên màn hình TV</div>
    </div>
    <div class="tm-switches">
      <div class="tm-sw">
        <span>Hiện phụ đề tiếng Việt trực tiếp trên màn hình TV</span>
        <label class="switch"><input type="checkbox" id="tmSubEnabled" checked><span class="slider"></span></label>
      </div>
      <div class="tm-sw">
        <span>Đè trực tiếp lên hộp chữ gốc của game (tắt = thanh phụ đề đáy màn hình)</span>
        <label class="switch"><input type="checkbox" id="tmSubCover"><span class="slider"></span></label>
      </div>
      <div class="tm-sw">
        <span>Hiện kèm câu gốc phía trên câu tiếng Việt</span>
        <label class="switch"><input type="checkbox" id="tmSubShowSrc"><span class="slider"></span></label>
      </div>
    </div>
    <div class="grid-2" style="margin-top:16px;">
      <div class="form-group">
        <div class="form-label"><span>Cỡ chữ phụ đề TV</span><span class="form-val" id="tmSubSizeVal">32 px</span></div>
        <input type="range" id="tmSubSize" min="20" max="54" step="1" value="32">
      </div>
      <div class="form-group">
        <div class="form-label"><span>Độ đậm nền hộp chữ</span><span class="form-val" id="tmSubBgVal">78%</span></div>
        <input type="range" id="tmSubBg" min="0" max="100" step="2" value="78">
      </div>
      <div class="form-group">
        <div class="form-label"><span>Vị trí dọc trên TV (Y)</span><span class="form-val" id="tmSubYVal">928 px</span></div>
        <input type="range" id="tmSubY" min="580" max="1020" step="4" value="928">
      </div>
      <div class="form-group">
        <div class="form-label"><span>Màu chữ phụ đề</span><span class="form-val" id="tmSubColorVal">#FFFFFF</span></div>
        <div class="tm-cswatches" id="tmSubColors">
          <button type="button" class="tm-cswatch on" data-col="#FFFFFF" style="background:#FFFFFF" title="Trắng"></button>
          <button type="button" class="tm-cswatch" data-col="#E5B84B" style="background:#E5B84B" title="Vàng hổ phách"></button>
          <button type="button" class="tm-cswatch" data-col="#4CC38A" style="background:#4CC38A" title="Xanh ngọc"></button>
          <button type="button" class="tm-cswatch" data-col="#79C0FF" style="background:#79C0FF" title="Xanh băng"></button>
          <button type="button" class="tm-cswatch" data-col="#FFB86C" style="background:#FFB86C" title="Cam ấm"></button>
        </div>
      </div>
    </div>
  </div>

  <!-- 5. Kiểm tra dịch & Compare Text 1:1 trực tiếp trên PS5 -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Kiểm tra dịch &amp; Compare text 1:1 trên PS5</div>
    </div>
    <div style="display:flex;gap:8px;flex-wrap:wrap;margin-bottom:8px;" id="tmSamplePills">
      <button type="button" class="tm-pill" data-sample="New Story">Mẫu menu: New Story</button>
      <button type="button" class="tm-pill" data-sample="Kratos: Boy, stay close. The woods ahead are not safe.">Mẫu thoại God of War</button>
      <button type="button" class="tm-pill" data-sample="Jason: Trust?">Mẫu thoại GTA VI</button>
      <button type="button" class="tm-pill" data-sample="Lucia: The only thing that matters is who you know and what you got.">Mẫu OCR GTA VI dài</button>
    </div>
    <div class="hc-bar" style="margin-bottom:8px;">
      <input type="text" class="hc-input" id="tmTestInput" value="Kratos: Boy, stay close. The woods ahead are not safe." placeholder="Nhập câu thoại hoặc câu OCR cần kiểm tra trên PS5...">
    </div>
    <div style="display:flex;gap:8px;flex-wrap:wrap;">
      <button type="button" class="hc-btn primary" id="tmBtnTrTest">Dịch thử &amp; hiện lên TV</button>
      <button type="button" class="hc-btn" id="tmBtnTrSpeak">Dịch &amp; đọc giọng</button>
      <button type="button" class="hc-btn" id="tmBtnCmpTest">Compare text 1:1</button>
      <button type="button" class="hc-btn" id="tmBtnCmpSuite">Chạy 8 bài kiểm tra trên PS5</button>
    </div>
    <div class="tm-test-out" id="tmTestOut" hidden></div>
  </div>
  </div>

  <!-- ==================== TAB 2: THUYẾT MINH (#tm) ==================== -->
  <div class="tabpane" data-tab="tm">
  <!-- 1. Chế độ Thuyết minh & Game đã sẵn Tiếng Việt -->
  <div class="card">
    <div class="card-header" style="margin-bottom:8px;">
      <div>
        <div class="card-title">Thuyết minh giọng đọc AI trên PS5</div>
        <div class="cheat-note" id="tmSvcStatus" style="margin-top:4px;">Tắt công tắc tổng sẽ đóng hẳn tiến trình engine, giải phóng 100% CPU/RAM cho game.</div>
      </div>
      <div style="display:flex;align-items:center;gap:12px;margin-left:auto;">
        <span class="form-val" id="tmHwBadge" style="color:var(--text-dim);">PS5</span>
        <label class="switch">
          <input type="checkbox" id="tmSvcMain" checked>
          <span class="slider"></span>
        </label>
      </div>
    </div>
    <div class="form-label" style="margin-top:8px;">Chế độ thuyết minh nhanh</div>
    <div class="tm-preset-grid" id="tmNarrationPresets">
      <button type="button" class="tm-preset-card" data-np="vi_ready">
        <strong><span>Game đã sẵn tiếng Việt</span><span class="tm-badge-cnt">0 ms</span></strong>
        <span>Đọc thẳng chữ tiếng Việt trên màn hình sang giọng nói, bỏ qua bước dịch và tự ẩn hộp phụ đề đè.</span>
      </button>
      <button type="button" class="tm-preset-card on" data-np="tr_voice">
        <strong><span>Thuyết minh kèm dịch game</span><span class="tm-badge-vh">Việt hóa + AI</span></strong>
        <span>Dịch phụ đề ngoại ngữ qua kho Việt hóa hoặc AI online rồi vừa hiện phụ đề TV vừa đọc giọng nói.</span>
      </button>
      <button type="button" class="tm-preset-card" data-np="sub_only">
        <strong><span>Chỉ hiện phụ đề dịch</span><span class="tm-badge-src" style="margin:0;">Tắt giọng</span></strong>
        <span>Chỉ hiển thị phụ đề tiếng Việt trên màn hình TV, tắt phát âm thanh giọng đọc.</span>
      </button>
    </div>
  </div>

  <!-- 2. Vùng đọc chữ trên màn hình -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Vùng đọc chữ trên màn hình</div>
      <div class="tm-tools">
        <button type="button" class="hc-btn" id="tmAdd">Thêm vùng</button>
        <button type="button" class="hc-btn" id="tmSave">Lưu vùng</button>
        <button type="button" class="hc-btn" id="tmUndo">Hoàn tác</button>
        <button type="button" class="hc-btn primary" id="tmTv">Chỉnh trên TV</button>
      </div>
    </div>
    <div class="tm-hint">Kéo khung quanh khu vực game hiển thị phụ đề</div>
    <div class="tm-stage" id="tmStage">
      <img id="tmImg" alt="" draggable="false">
      <div class="tm-msg" id="tmMsg">Đang kết nối…</div>
      <div class="tm-layer" id="tmLayer"></div>
    </div>
    <div class="cheat-note warn" id="tmDirty" hidden>Có thay đổi chưa lưu — bấm Lưu vùng</div>
    <div class="cheat-note" data-i18n-html="tmHowto">
      Thuyết minh chụp khung hình game trực tiếp trên PS5, nhận dạng chữ trong vùng đã bật rồi đọc bằng giọng AI.
      Kéo góc để đổi cỡ, kéo giữa để di chuyển, hoặc bấm <b>Chỉnh trên TV</b> để chỉnh bằng tay cầm DualSense.
    </div>
    <div class="tm-list" id="tmList"></div>
    <div class="tm-ocr" id="tmOcr" hidden></div>
  </div>

  <!-- 3. Cài đặt nhận dạng & Tốc độ đọc -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Nhận dạng &amp; tốc độ đọc</div>
    </div>
    <div class="tm-switches">
      <div class="tm-sw">
        <span>Quét và nhận dạng chữ trên màn hình tự động</span>
        <label class="switch"><input type="checkbox" id="tmEnabled"><span class="slider"></span></label>
      </div>
      <div class="tm-sw">
        <span>Phát giọng đọc thuyết minh qua TV / tai nghe</span>
        <label class="switch"><input type="checkbox" id="tmTtsEnabled" checked><span class="slider"></span></label>
      </div>
      <div class="tm-sw">
        <span>Không đọc tên nhân vật ở đầu câu (Tên: lời thoại)</span>
        <label class="switch"><input type="checkbox" id="tmSkipSpeaker" checked><span class="slider"></span></label>
      </div>
      <div class="tm-sw">
        <span>Hiện viền khung vùng đọc trên màn hình TV</span>
        <label class="switch"><input type="checkbox" id="tmDebug"><span class="slider"></span></label>
      </div>
    </div>
    <div class="grid-2" style="margin-top:16px;">
      <div class="form-group" style="grid-column:1 / -1;">
        <div class="form-label">
          <span>Tốc độ đọc</span>
          <span class="form-val" id="tmSpeedVal">1.00×</span>
        </div>
        <div class="tm-pills" id="tmSpeedPills" style="margin-bottom:8px;">
          <button type="button" class="tm-pill" data-spd="1">100%</button>
          <button type="button" class="tm-pill" data-spd="1.25">125%</button>
          <button type="button" class="tm-pill" data-spd="1.5">150%</button>
          <button type="button" class="tm-pill" data-spd="1.75">175%</button>
          <button type="button" class="tm-pill" data-spd="2">200%</button>
          <button type="button" class="tm-pill" data-spd="2.5">250%</button>
          <button type="button" class="hc-btn" id="tmSpeak" style="margin-left:auto;">Đọc lại</button>
          <button type="button" class="hc-btn" id="tmStop">Dừng</button>
        </div>
        <input type="range" id="tmSpeed" min="0.5" max="2.5" step="0.05" value="1">
      </div>
      <div class="form-group">
        <div class="form-label">
          <span>Âm lượng giọng đọc</span>
          <span class="form-val" id="tmVolumeVal">80%</span>
        </div>
        <input type="range" id="tmVolume" min="0" max="100" step="1" value="80">
      </div>
      <div class="form-group">
        <div class="form-label">
          <span>Độ tin cậy OCR tối thiểu</span>
          <span class="form-val" id="tmConfVal">0.80</span>
        </div>
        <input type="range" id="tmConf" min="0.5" max="0.99" step="0.01" value="0.8">
      </div>
      <div class="form-group">
        <div class="form-label">Chờ chữ đứng yên (ms)</div>
        <input type="number" id="tmStable" class="hc-input" min="0" max="3000" step="50" value="250">
      </div>
      <select id="tmVoice" hidden></select>
    </div>
  </div>

  <!-- 4. Danh sách 30 Giọng đọc AI -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Giọng đọc AI tiếng Việt</div>
      <span class="form-val" id="tmVoiceCount" style="margin-left:auto;">0 giọng</span>
    </div>
    <div class="tm-mtabs" id="tmModelTabs">
      <button type="button" class="tm-mtab on" data-m="all">Tất cả</button>
      <button type="button" class="tm-mtab" data-m="kokoro">Kokoro 24kHz</button>
      <button type="button" class="tm-mtab" data-m="trada">Trà Đá 24kHz</button>
      <button type="button" class="tm-mtab" data-m="piper">Piper VITS</button>
      <button type="button" class="tm-mtab" data-m="vieneu">VieNeu Stream</button>
    </div>
    <div class="tm-vbar">
      <div class="tm-pills" id="tmVoiceFilter">
        <button type="button" class="tm-pill on" data-g="all">Tất cả</button>
        <button type="button" class="tm-pill" data-g="male">Nam</button>
        <button type="button" class="tm-pill" data-g="female">Nữ</button>
      </div>
      <input type="text" class="hc-input" id="tmVoiceSearch" placeholder="Tìm tên, vùng miền, phong cách…" style="max-width:280px;">
    </div>
    <div class="tm-vgrid" id="tmVoiceGrid"></div>
    <div class="hc-bar" style="margin-top:16px;margin-bottom:0;">
      <input type="text" class="hc-input" id="tmSpeakText" maxlength="300" value="Xin chào, đây là giọng đọc thuyết minh trực tiếp trên PlayStation 5.">
      <button type="button" class="hc-btn primary" id="tmSpeakTest">Nghe thử</button>
    </div>
  </div>

  <!-- 5. Tình trạng hệ thống & Nhật ký -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Tình trạng hệ thống &amp; nhật ký</div>
      <div class="tm-tools" style="margin-left:auto;">
        <button type="button" class="hc-btn" id="tmQuit">Đóng tiến trình</button>
        <button type="button" class="hc-btn" id="tmClearLog">Xoá nhật ký</button>
      </div>
    </div>
    <div class="tm-stat" id="tmStat"></div>
    <div class="form-label" style="margin:16px 0 8px;">Các dòng đã nhận dạng gần đây</div>
    <div class="tm-log" id="tmLog"></div>
  </div>
  </div>

  <div class="tabpane" data-tab="net">
  <!-- PSVIETHOA: chan DNS. May chu DNS (tu nanoDNS) chay trong tien trinh
       loader; trang nay chi doc / ghi /data/PSVIETHOA/dns.ini qua /api/dns/. -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Chặn DNS</div>
      <label class="switch" style="margin-left:auto;">
        <input type="checkbox" id="dnsEnabled">
        <span class="slider"></span>
      </label>
    </div>
    <div class="fan-live">
      <div><small>Trạng thái</small><b id="dnsState">--</b></div>
      <div><small>Truy vấn</small><b id="dnsQueries">--</b></div>
      <div><small>Đã chặn</small><b id="dnsBlocked">--</b></div>
      <div><small>Cho qua</small><b id="dnsForwarded">--</b></div>
    </div>
    <div class="cheat-note warn" id="dnsError" hidden></div>
    <div class="cheat-note" data-i18n-html="dnsHowto">
      Máy chủ DNS nhỏ chạy ngay trên PS5 ở <b>127.0.0.1</b>: tên miền trong danh sách chặn
      (mặc định là máy chủ Sony — cập nhật, PSN) bị trả về 0.0.0.0, còn lại hỏi tiếp DNS
      thật. Bật công tắc xong, vào <b>Cài đặt → Mạng → Cài đặt → Thiết lập kết nối Internet</b>,
      chọn mạng đang dùng → <b>Cài đặt nâng cao → Cài đặt DNS: Thủ công</b>, DNS chính
      <b>127.0.0.1</b>. Lưu ý: khi overlay <b>chưa nạp</b> (vừa bật máy) mà DNS vẫn là
      127.0.0.1 thì máy không vào mạng được — không dùng nữa thì đổi DNS về <b>Tự động</b>.
    </div>
  </div>

  <div class="card">
    <div class="card-header">
      <div class="card-title">Danh sách chặn</div>
    </div>
    <div class="form-group">
      <div class="form-label">Tên miền bị chặn — mỗi dòng một mẫu, dùng * cho phần bất kỳ</div>
      <textarea class="dns-text" id="dnsRules" spellcheck="false"></textarea>
    </div>
    <div class="form-group" style="margin-top:12px;">
      <div class="form-label">Ngoại lệ — luôn cho qua dù khớp danh sách chặn</div>
      <textarea class="dns-text" id="dnsExceptions" spellcheck="false" style="min-height:110px;"></textarea>
    </div>
    <div class="form-group" style="margin-top:12px;">
      <div class="form-label">DNS thật để hỏi tiếp (cách nhau bằng dấu phẩy)</div>
      <input type="text" class="hc-input" id="dnsUpstream" spellcheck="false">
    </div>
    <div style="display:flex;gap:10px;margin-top:14px;flex-wrap:wrap;">
      <button type="button" class="hc-btn primary" id="dnsSave">Áp dụng danh sách</button>
      <button type="button" class="hc-btn" id="dnsDefaults">Về danh sách mặc định</button>
    </div>
  </div>

  <div class="card">
    <div class="card-header">
      <div class="card-title">Truy vấn gần đây</div>
    </div>
    <div class="dns-recent" id="dnsRecent"></div>
  </div>
  </div>

  <div class="tabpane" data-tab="system">
  <!-- PSVIETHOA: chon ngon ngu. "auto" = theo ngon ngu may PS5 -->
  <div class="card">
    <div class="card-header">
      <div class="card-title">Ngôn ngữ</div>
    </div>
    <div class="segment-group" id="langSegment">
      <button type="button" class="segment-btn" data-val="auto">Tự động (theo máy)</button>
      <button type="button" class="segment-btn" data-val="vi">Tiếng Việt</button>
      <button type="button" class="segment-btn" data-val="en">English</button>
    </div>
    <div class="cheat-note" data-i18n-html="langNote" style="margin-top:10px;">
      <b>Tự động</b>: máy PS5 để tiếng Việt thì hiện tiếng Việt, ngôn ngữ khác thì
      hiện tiếng Anh. Áp dụng cho trang này, menu cheat trong game và thông báo.
      Bấm <b>Lưu và áp dụng lên PS5</b> để đổi.
    </div>
  </div>

  <!-- Unload / Exit Overlay Card -->
  <div class="card" style="border-color: rgba(229, 72, 77, 0.25);">
    <div class="card-header">
      <div class="card-title">Gỡ lớp hiển thị khỏi bộ nhớ</div>
    </div>
    <p style="font-size: 13px; color: var(--text-sec); line-height: 1.55; margin-bottom: 16px;">
      Gỡ hoàn toàn module ra khỏi bộ nhớ của SceShellUI, đóng tiến trình nền và trả lại cổng mạng. Gỡ xong có thể nạp bản ELF mới mà không cần khởi động lại PS5.
    </p>
    <button type="button" class="btn-unload" id="btnUnload" onclick="unloadOverlay()">
      Gỡ khỏi SceShellUI
    </button>
  </div>

  </div>

  <!-- Action Bar -->
  <div class="action-bar">
    <button class="btn-save" id="btnSave">Lưu và áp dụng lên PS5</button>
    <button class="btn-reset" id="btnReset">Về mặc định</button>
  </div>
</div>

<div class="toast" id="toast">Đã áp dụng xong</div>

<script>
/* ---------- PSVIETHOA: song ngu Viet / Anh ----------
   Tieng Viet la goc trong HTML. May PS5 khong de tieng Viet (hoac ep "en"
   trong cai dat) thi doi sang tieng Anh. Ngon ngu lay tu /api/config (truong
   "lang") — payload quyet dinh, trang chi lam theo. */
let LANG = 'vi';
let LANG_SETTING_LOADED = 'auto';

const EN = {
  'Bảng điều khiển lớp hiển thị trên màn hình PS5': 'On-screen overlay control panel for PS5',
  'Đang chạy trong SceShellUI': 'Running inside SceShellUI',
  'Tổng quan': 'Overview',
  'Mục hiển thị': 'Metrics',
  'Làm mát': 'Cooling',
  'Hệ thống': 'System',
  'Xem trước trên màn hình PS5': 'PS5 screen preview',
  'Kiểu xếp': 'Layout',
  'Mạng': 'Network',
  'Chặn DNS': 'DNS blocking',
  'TRẠNG THÁI': 'STATUS',
  'TRUY VẤN': 'QUERIES',
  'ĐÃ CHẶN': 'BLOCKED',
  'CHO QUA': 'PASSED',
  'Danh sách chặn': 'Block list',
  'Tên miền bị chặn — mỗi dòng một mẫu, dùng * cho phần bất kỳ': 'Blocked domains — one pattern per line, * matches anything',
  'Ngoại lệ — luôn cho qua dù khớp danh sách chặn': 'Exceptions — always allowed even if they match the block list',
  'DNS thật để hỏi tiếp (cách nhau bằng dấu phẩy)': 'Real DNS servers to forward to (comma separated)',
  'Áp dụng danh sách': 'Apply list',
  'Về danh sách mặc định': 'Reset to default list',
  'Truy vấn gần đây': 'Recent queries',
  'Đang chạy': 'Running',
  'Đang tắt': 'Off',
  'Lỗi cổng': 'Port error',
  'Đang khởi động': 'Starting',
  'CHẶN': 'BLOCK',
  'QUA': 'PASS',
  'LỖI': 'FAIL',
  'Chưa có truy vấn nào. Đặt DNS của PS5 về 127.0.0.1 để bắt đầu.': 'No queries yet. Set the PS5 DNS to 127.0.0.1 to start.',
  'Đã áp dụng danh sách chặn': 'Block list applied',
  'Đã bật chặn DNS': 'DNS blocking enabled',
  'Đã tắt chặn DNS': 'DNS blocking disabled',
  'Không lưu được cài đặt DNS': 'Could not save the DNS settings',
  'Kho cheat online': 'Online cheat library',
  'Tên game hoặc mã (PPSA…, CUSA…)': 'Game name or ID (PPSA…, CUSA…)',
  'Tất cả': 'All',
  'Game đang chạy': 'Running game',
  'Gõ tên game hoặc bấm Game đang chạy để tìm cheat.': 'Type a game name or press Running game to find cheats.',
  'Đang tải danh sách cheat…': 'Loading the cheat list…',
  'Không tải được danh sách cheat. Kiểm tra mạng của thiết bị đang mở trang này.': 'Could not load the cheat list. Check the network of the device showing this page.',
  'Không thấy game nào.': 'No games found.',
  'Không có game nào đang chạy.': 'No game is running.',
  'phiên bản': 'versions',
  'ĐANG CHẠY': 'RUNNING',
  'ĐÃ CÓ': 'ON CONSOLE',
  'LỖI ĐÃ BÁO': 'KNOWN ISSUE',
  'Tải về máy': 'Download to console',
  'Tải lại': 'Download again',
  'Thay bản trên máy': 'Replace the copy on console',
  'Tải nguyên kho về máy': 'Download the whole library to the console',
  'Bỏ qua file máy đã có': 'Skip files already on the console',
  'Tải nguyên kho': 'Download everything',
  'Dừng': 'Stop',
  'Tải mọi file cheat của nền tảng đã chọn vào /data/PSVIETHOA/cheat. Trùng tên thì giữ file có nhiều cheat nhất. Đừng đóng trang khi đang tải.': 'Downloads every cheat file for the chosen platform into /data/PSVIETHOA/cheat. When names clash the file with the most cheats is kept. Keep this page open while it runs.',
  'Đang lấy danh sách file…': 'Getting the file list…',
  'Không lấy được danh sách file của kho.': 'Could not get the library file list.',
  'Không có file nào cần tải.': 'Nothing to download.',
  'Tải {n} file về máy?': 'Download {n} files to the console?',
  'Đã xong': 'Done',
  'Đã dừng': 'Stopped',
  'lỗi': 'failed',
  'bỏ qua': 'skipped',

  'Đang tải…': 'Downloading…',
  'Đang tải chi tiết…': 'Loading details…',
  'Không tải được chi tiết phiên bản.': 'Could not load the version details.',
  'Xem thêm': 'Show more',
  'Đã lưu': 'Saved',
  'Tải file thất bại': 'Download failed',
  'Người làm': 'Creator',
  'Ghi chú': 'Notes',
  'Máy đã có file {name}. Ghi đè?': 'The console already has {name}. Overwrite?',
  'NHÃN': 'LABEL',
  'SỐ': 'VALUE',
  'Theo nhiệt': 'By temp',
  'Theo tải': 'By load',
  'Cột dọc': 'Vertical column',
  'Hàng ngang': 'Horizontal row',
  'Tỉ lệ 16:9': '16:9 aspect',
  'Vị trí trên màn hình': 'Screen position',
  'Theo chiều dọc': 'Vertical',
  'Trên': 'Top',
  'Dưới': 'Bottom',
  'Theo chiều ngang': 'Horizontal',
  'Trái': 'Left',
  'Giữa': 'Center',
  'Phải': 'Right',
  'Lề ngang': 'Horizontal margin',
  'Lề dọc': 'Vertical margin',
  'Kiểu dáng và kích thước': 'Style and size',
  'Cỡ chữ': 'Font size',
  'Chiều cao dòng': 'Row height',
  'Độ mờ của nền': 'Background opacity',
  'Màu nền (mặc định tắt)': 'Background color (off by default)',
  'Bam de doi mau': 'Click to change the color',
  'Các mục hiển thị và thứ tự': 'Metrics and order',
  'Dùng ▲ / ▼ để sắp xếp': 'Use ▲ / ▼ to reorder',
  'Ghi đè quạt': 'Fan override',
  'SOC HIỆN TẠI': 'SOC NOW',
  'CPU HIỆN TẠI': 'CPU NOW',
  'QUẠT ĐANG GIỮ SOC': 'FAN HOLDS SOC AT',
  'QUẠT THẬT': 'FAN NOW',
  'MỤC TIÊU': 'TARGET',
  'đang để hệ thống tự lo': 'left to the system',
  '50° · quạt mạnh, máy mát': '50° · loud fan, cool console',
  '70° · cân bằng': '70° · balanced',
  '91° · quạt êm, máy nóng': '91° · quiet fan, hot console',
  'Cheat của game đang chạy': 'Cheats for the running game',
  'Đọc lại file': 'Reload file',
  'Tắt hết': 'Turn all off',
  'Đang đọc…': 'Loading…',
  'Mở menu cheat bằng tay cầm': 'Open the cheat menu with the controller',
  'Tổ hợp nút': 'Button combo',
  'Phải giữ bao lâu mới mở': 'Hold time before it opens',
  '0,8 giây': '0.8 s',
  'Gỡ lớp hiển thị khỏi bộ nhớ': 'Unload the overlay from memory',
  'Gỡ hẳn module ra khỏi bộ nhớ của SceShellUI, xoá chữ trên màn hình và trả lại cổng mạng. Gỡ xong có thể nạp bản ELF mới mà không phải khởi động lại máy.':
    'Fully removes the module from SceShellUI memory, clears the on-screen text and frees the network port. Afterwards you can load a new ELF without rebooting.',
  'Gỡ khỏi SceShellUI': 'Unload from SceShellUI',
  'Lưu và áp dụng lên PS5': 'Save and apply to PS5',
  'Về mặc định': 'Reset to defaults',
  'Đã áp dụng xong': 'Applied',
  'Ngôn ngữ': 'Language',
  'Tự động (theo máy)': 'Auto (follow console)',
  /* Ten ngon ngu ghi bang chinh ngon ngu do — co y giu nguyen o ca hai ban. */
  'Tiếng Việt': 'Tiếng Việt',

  /* mo ta tung muc HUD */
  'Số khung hình mỗi giây': 'Frames per second',
  'Nhiệt độ CPU (Zen 2 Tctl)': 'CPU temperature (Zen 2 Tctl)',
  'Tổng tải CPU của cả máy': 'Total CPU load',
  'Xung nhịp nhân CPU': 'CPU core clock',
  'Nhiệt độ GPU (cảm biến SoC)': 'GPU temperature (SoC sensor)',
  'Xung nhịp GPU (RDNA 2)': 'GPU clock (RDNA 2)',
  'Bộ nhớ hệ thống đang dùng': 'System memory in use',
  'Bộ nhớ đồ hoạ đang dùng': 'Graphics memory in use',
  'Nhiệt độ ổ M.2 NVMe': 'M.2 NVMe drive temperature',
  'Tốc độ quay của quạt': 'Fan speed',
  'Điện năng SoC tiêu thụ (W)': 'SoC power draw (W)',
  'Địa chỉ IP của máy trong mạng': 'Console IP address on the network',

  /* chu do JS sinh ra */
  'Đang lưu...': 'Saving...',
  'Đã lưu và áp dụng lên PS5': 'Saved and applied to PS5',
  'Lưu thất bại:': 'Save failed:',
  'Lỗi mạng khi lưu': 'Network error while saving',
  'Đưa toàn bộ thiết lập về mặc định?': 'Reset all settings to defaults?',
  'Đã đưa về mặc định': 'Settings reset to defaults',
  'Đã về mặc định': 'Reset to defaults',
  'Gỡ hẳn lớp hiển thị khỏi bộ nhớ SceShellUI?': 'Fully unload the overlay from SceShellUI memory?',
  'HUD sẽ biến mất khỏi màn hình và cổng mạng được trả lại để nạp ELF mới.':
    'The HUD disappears from the screen and the network port is freed so a new ELF can be loaded.',
  'Đang gỡ...': 'Unloading...',
  'Đã gỡ xong lớp hiển thị': 'Overlay unloaded',
  'Module đã dừng trong SceShellUI. Bộ nhớ đã dọn, cổng mạng đã trả lại.':
    'The module has stopped inside SceShellUI. Memory is cleaned up and the network port is free.',
  'Giờ có thể nạp bản ELF mới mà không cần khởi động lại máy.': 'You can now load a new ELF without rebooting.',
  'Đã gửi lệnh gỡ': 'Unload command sent',
  'ưu tiên mát, quạt sẽ kêu hơn': 'cooling first, the fan will be louder',
  'cân bằng giữa mát và ồn': 'balance between cooling and noise',
  'ưu tiên yên tĩnh, máy sẽ nóng hơn': 'quiet first, the console runs hotter',
  'mở ngay khi đủ nút': 'opens as soon as all buttons are held',
  'Không gọi được dịch vụ cheat': 'Cannot reach the cheat service',
  'Nạp lại file ELF rồi thử lại.': 'Run the ELF again, then retry.',
  'Chưa có game nào đang chạy': 'No game is running yet',
  'Mở game lên là danh sách cheat tự hiện ra đây, không cần nhập gì.':
    'Start a game and its cheat list shows up here automatically.',
  'phiên bản': 'version',
  'không rõ phiên bản': 'unknown version',
  'File cheat khác phiên bản game.': 'The cheat file is for another game version.',
  'Xong': 'Done',
  'Không bật được': 'Could not enable',
  'Lỗi mạng khi đổi cheat': 'Network error while toggling the cheat',
  'Lỗi mạng': 'Network error',
  'Đã đọc lại': 'Reloaded',
  'Đã tắt hết': 'All turned off',
  'Phải chọn ít nhất một nút': 'Pick at least one button',
  'Tay cầm: đã kết nối, tổ hợp phím dùng được.': 'Controller: connected, the button combo works.',
  'Tay cầm: chưa mở được. Thường là do đang ở màn hình chính — vào game là tự mở lại (thử lại mỗi 3 giây).':
    'Controller: not opened yet. Usually because you are on the home screen — it reopens once a game starts (retries every 3 seconds).',
  'Đã đổi ngôn ngữ, đang tải lại trang…': 'Language changed, reloading the page…',
  /* PSVIETHOA: tab Thuyet minh */
  'Thuyết minh': 'Narration',
  'Dịch game': 'Translate',
  'Dịch & Thuyết minh': 'Translate & Narration',
  'Vùng đọc chữ': 'Read regions',
  'Thêm vùng': 'Add region',
  'Lưu vùng': 'Save regions',
  'Hoàn tác': 'Undo',
  'Chỉnh trên TV': 'Edit on TV',
  'Kéo khung xanh lá quanh chỗ game hiện chữ': 'Drag the green box around where the game shows text',
  'Đang kết nối…': 'Connecting…',
  'Dịch vụ thuyết minh chưa chạy — chép thư mục thuyetminh vào /data/ (FTP) rồi nạp lại ELF overlay': 'The narration service is not running — copy the thuyetminh folder to /data/ (FTP), then reload the overlay ELF',
  'Có thay đổi chưa lưu — bấm Lưu vùng': 'Unsaved changes — press Save regions',
  'Cài đặt thuyết minh': 'Narration settings',
  'Bật thuyết minh': 'Enable narration',
  'Khung vùng (debug trên màn hình)': 'Region frames (on-screen debug)',
  'Giọng đọc': 'Voice',
  'Tốc độ đọc': 'Speech rate',
  'Âm lượng': 'Volume',
  'Độ tin cậy tối thiểu': 'Minimum confidence',
  'Chờ chữ đứng yên (ms)': 'Wait for the text to settle (ms)',
  'Đọc thử giọng': 'Test voice',
  'Tình trạng và nhật ký': 'Status and log',
  'Xoá nhật ký': 'Clear log',
  'Chữ đã đọc gần đây': 'Recently read text',
  'Chưa có giọng': 'No voice yet',
  'Đọc thử': 'Test read',
  'Xoá vùng': 'Delete region',
  'Vùng': 'Region',
  'Phụ đề chính': 'Main subtitles',
  'Tối đa 8 vùng': 'At most 8 regions',
  'Đã lưu vùng': 'Regions saved',
  'Không lưu được vùng': 'Could not save the regions',
  'Chưa kết nối được dịch vụ thuyết minh': 'Not connected to the narration service',
  'Không lưu được cài đặt': 'Could not save the settings',
  'Đã bật chỉnh vùng trên TV — vào game, dùng tay cầm để chỉnh khung': 'On-TV region editor opened — go into the game and use the controller to adjust the box',
  'Không mở được trình chỉnh trên TV': 'Could not open the on-TV editor',
  'Đang đọc thử…': 'Reading…',
  'Không đọc được': 'Could not read',
  'Không thấy chữ nào trong vùng này': 'No text found in this region',
  'Đang đọc thử giọng': 'Playing the test voice',
  'Không đọc thử được': 'Could not play the test',
  'Chụp hình game': 'Game capture',
  'Nhận dạng chữ (OCR)': 'Text recognition (OCR)',
  'Hồ sơ vùng': 'Region profile',
  'Màn hình chính': 'Home screen',
  'Đang chỉnh vùng trên TV': 'Editing regions on the TV',
  'Phiên bản dịch vụ': 'Service version',
  'Chưa có chữ nào được đọc.': 'Nothing has been read yet.',
  'Chưa có vùng nào. Bấm Thêm vùng rồi kéo khung quanh chỗ game hiện chữ.': 'No regions yet. Press Add region, then drag the box around where the game shows text.',
  'giây trước': 's ago',
  'phút trước': 'min ago',
  'giờ trước': 'h ago',
  'Gần nhất': 'Last',
  'Đã xoá nhật ký': 'Log cleared',
};

/* Doan co chu dam xen giua: thay ca khoi theo khoa data-i18n-html. */
const EN_HTML = {
  dnsHowto:
    'A small DNS server runs on the PS5 itself at <b>127.0.0.1</b>: domains on the block list ' +
    '(Sony servers by default — updates, PSN) get 0.0.0.0, everything else is forwarded to a ' +
    'real DNS. After turning it on, go to <b>Settings → Network → Settings → Set Up Internet ' +
    'Connection</b>, pick your network → <b>Advanced Settings → DNS Settings: Manual</b>, primary ' +
    'DNS <b>127.0.0.1</b>. Note: while the overlay is <b>not loaded</b> (right after boot) and DNS ' +
    'is still 127.0.0.1, the console has no internet — set DNS back to <b>Automatic</b> when you ' +
    'stop using it.',
  hcHowto:
    'Files are downloaded by <b>the ' +
    'browser showing this page</b> and sent to the console, saved in <b>/data/PSVIETHOA/cheat</b> ' +
    'as <b>&lt;TITLEID&gt;_&lt;version&gt;</b> — open this page from a PC and the PS5 needs no internet. ' +
    'When a version has several files the cheat engine uses <b>.json</b> first, then <b>.shn</b>, ' +
    'then <b>.mc4</b>; two files with the same extension share one name, so only one can be kept.',
  fanExplain:
    'The target is the <b>CPU temperature</b> — the same number shown on the HUD. The overlay ' +
    'checks the CPU every second: when the CPU <b>reaches the target</b> it forces the fan up, and ' +
    'when the CPU drops <b>3&deg; below the target</b> it hands the fan straight back to the console. ' +
    'The PS5 does not let you set the fan speed directly, and its own controller keeps the fan ' +
    'fast for a few seconds after the temperature has dropped. ' +
    'Turning the switch off gives the original target back to the system.',
  cheatHowto:
    'Copy cheat files into <b>/data/PSVIETHOA/cheat</b>, named ' +
    '<b>&lt;TITLEID&gt;_&lt;version&gt;.json</b> (or <b>.shn</b>, <b>.mc4</b>) — ' +
    'e.g. <b>PPSA04264_01.005.000.mc4</b>. After replacing a file press ' +
    '<b>Reload file</b>; no need to reload the ELF.',
  menuHowto:
    'In game, hold this combo to open the menu. In the menu: <b>up/down</b> select, ' +
    '<b>X</b> toggle, <b>O</b> close, <b>L1/R1</b> page, <b>triangle</b> reload the file.',
  holdWhy:
    'Plain L1+R1 is a combo that shooters and racing games press constantly. With ' +
    '0 seconds the menu would pop up mid-game — a short hold avoids that.',
  langNote:
    '<b>Auto</b>: Vietnamese when the PS5 is set to Vietnamese, English for any ' +
    'other language. Applies to this page, the in-game cheat menu and notifications. ' +
    'Press <b>Save and apply to PS5</b> to switch.',
  tmHowto:
    'Narration runs on the PS5 itself: it captures the game frame, recognises the text inside the ' +
    'enabled regions and reads it aloud with the chosen voice. Drag a corner to resize, drag the ' +
    'middle to move, press <b>✕</b> to delete. <b>Edit on TV</b> shows the boxes on the game screen ' +
    'so you can adjust them with the controller. Every game keeps its own set of regions.',
};

function i18nKey(s) { return String(s).replace(/\s+/g, ' ').trim(); }

/* Dich mot chuoi do JS sinh ra. Tieng Viet thi tra nguyen. */
function t(s) {
  if (LANG !== 'en' || s == null) return s;
  if (Object.prototype.hasOwnProperty.call(EN, s)) return EN[s];
  const k = i18nKey(s);
  return Object.prototype.hasOwnProperty.call(EN, k) ? EN[k] : s;
}

/* Dich chu tinh trong trang. Giu ban goc de doi qua lai duoc. */
function applyI18n() {
  document.documentElement.lang = LANG;
  document.querySelectorAll('[data-i18n-html]').forEach(el => {
    if (el.__vi === undefined) el.__vi = el.innerHTML;
    const en = EN_HTML[el.dataset.i18nHtml];
    el.innerHTML = (LANG === 'en' && en) ? en : el.__vi;
  });
  const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
  let n;
  while ((n = walker.nextNode())) {
    if (n.__vi === undefined) {
      const k = i18nKey(n.nodeValue);
      if (!k || !Object.prototype.hasOwnProperty.call(EN, k)) continue;
      n.__vi = n.nodeValue;
    }
    const lead = n.__vi.match(/^\s*/)[0], trail = n.__vi.match(/\s*$/)[0];
    n.nodeValue = LANG === 'en' ? lead + EN[i18nKey(n.__vi)] + trail : n.__vi;
  }
  document.querySelectorAll('[title]').forEach(el => {
    if (el.__viTitle === undefined) el.__viTitle = el.getAttribute('title');
    el.setAttribute('title', t(el.__viTitle));
  });
}

/* O chon ngon ngu trong tab He thong. */
function paintLangSegment() {
  const seg = document.getElementById('langSegment');
  if (!seg) return;
  const v = currentConfig.language || 'auto';
  seg.querySelectorAll('.segment-btn').forEach(b =>
    b.classList.toggle('active', b.dataset.val === v));
}

function bindLang() {
  const seg = document.getElementById('langSegment');
  if (!seg) return;
  seg.addEventListener('click', (e) => {
    const b = e.target.closest('.segment-btn');
    if (!b) return;
    currentConfig.language = b.dataset.val;
    paintLangSegment();
  });
}
</script>
<script>
const METRIC_DEFS = {
  fps:  { name: 'FPS',  desc: 'Số khung hình mỗi giây', demoVal: '120' },
  cpu:  { name: 'CPU',  desc: 'Nhiệt độ CPU (Zen 2 Tctl)', demoVal: '62°C' },
  load: { name: 'LOAD', desc: 'Tổng tải CPU của cả máy', demoVal: '28%' },
  cclk: { name: 'CCLK', desc: 'Xung nhịp nhân CPU', demoVal: '3500 MHz' },
  gpu:  { name: 'GPU',  desc: 'Nhiệt độ GPU (cảm biến SoC)', demoVal: '66°C' },
  gclk: { name: 'GCLK', desc: 'Xung nhịp GPU (RDNA 2)', demoVal: '2233 MHz' },
  ram:  { name: 'RAM',  desc: 'Bộ nhớ hệ thống đang dùng', demoVal: '4.8/16 GB' },
  vram: { name: 'VRAM', desc: 'Bộ nhớ đồ hoạ đang dùng', demoVal: '3.4 GB' },
  ssd:  { name: 'SSD',  desc: 'Nhiệt độ ổ M.2 NVMe', demoVal: '44°C' },
  fan:  { name: 'FAN',  desc: 'Tốc độ quay của quạt', demoVal: '38%' },
  pwr:  { name: 'PWR',  desc: 'Điện năng SoC tiêu thụ (W)', demoVal: '185 W' },
  ip:   { name: 'IP',   desc: 'Địa chỉ IP của máy trong mạng', demoVal: '192.168.1.105' }
};

let currentConfig = {
  enabled: true,
  pos_v: 0,
  pos_h: 0,
  offset_x: 24,
  offset_y: 0,
  font_size: 18,
  bar_height: 34,
  layout: 0,
  fan_auto: false,
  fan_target: 70,
  bg_visible: false,
  bg_color: '#000000',
  bg_opacity: 0.70,
  order: ['fps', 'cpu', 'load', 'cclk', 'gpu', 'gclk', 'ram', 'vram', 'ssd', 'fan', 'pwr', 'ip'],
  metrics: {
    fps:  { enabled: true, color: '#FFEB3B', value_color: '#FFD93D', value_auto: true },
    cpu:  { enabled: true, color: '#66FF66', value_color: '#FFD93D', value_auto: true },
    load: { enabled: true, color: '#FFA726', value_color: '#FFD93D', value_auto: true },
    cclk: { enabled: true, color: '#80D8FF', value_color: '#FFD93D', value_auto: true },
    gpu:  { enabled: true, color: '#B366FF', value_color: '#FFD93D', value_auto: true },
    gclk: { enabled: true, color: '#EA80FC', value_color: '#FFD93D', value_auto: true },
    ram:  { enabled: true, color: '#FFB34D', value_color: '#FFD93D', value_auto: true },
    vram: { enabled: true, color: '#E040FB', value_color: '#FFD93D', value_auto: true },
    ssd:  { enabled: true, color: '#00E5FF', value_color: '#FFD93D', value_auto: true },
    fan:  { enabled: true, color: '#33E0FF', value_color: '#FFD93D', value_auto: true },
    pwr:  { enabled: true, color: '#FF5252', value_color: '#FFD93D', value_auto: true },
    ip:   { enabled: true, color: '#76FF03', value_color: '#FFD93D', value_auto: true }
  }
};

/* Muc tu doi mau so lieu theo muc nhiet / tai, va chu tren nut bat/tat. */
const LEVELED = { cpu: 'Theo nhiệt', gpu: 'Theo nhiệt', ssd: 'Theo nhiệt', load: 'Theo tải' };

function renderMetricsList() {
  const container = document.getElementById('metricsList');
  container.innerHTML = '';

  currentConfig.order.forEach((key, index) => {
    const def = METRIC_DEFS[key];
    const mCfg = currentConfig.metrics[key];
    const row = document.createElement('div');
    row.className = 'metric-row mrow2';
    row.innerHTML = `
      <div class="metric-left">
        <div class="order-badge">#${index + 1}</div>
        <div class="metric-info">
          <h4>${def.name}</h4>
          <span>${t(def.desc)}</span>
        </div>
      </div>
      <div class="metric-ctrl">
        <button class="btn-reorder" data-dir="up" data-idx="${index}" ${index === 0 ? 'disabled' : ''}>▲</button>
        <button class="btn-reorder" data-dir="down" data-idx="${index}" ${index === currentConfig.order.length - 1 ? 'disabled' : ''}>▼</button>
        <label class="switch">
          <input type="checkbox" data-key="${key}" ${mCfg.enabled ? 'checked' : ''}>
          <span class="slider"></span>
        </label>
      </div>
      <div class="metric-colors">
        <div class="color-input-wrapper color-pair">
          <small>${t('NHÃN')}</small>
          <button type="button" class="swatch" data-key="${key}" style="background:${mCfg.color}" title="Bam de doi mau"></button>
          <input type="text" class="color-hex" data-key="${key}" value="${mCfg.color}" maxlength="7">
        </div>
        <div class="color-input-wrapper color-pair ${LEVELED[key] && mCfg.value_auto !== false ? 'off' : ''}" data-vpair="${key}">
          <small>${t('SỐ')}</small>
          <button type="button" class="swatch" data-vkey="${key}" style="background:${mCfg.value_color || '#FFD93D'}" title="Bam de doi mau"></button>
          <input type="text" class="color-hex" data-vkey="${key}" value="${mCfg.value_color || '#FFD93D'}" maxlength="7">
        </div>
        ${LEVELED[key] ? `<button type="button" class="lvl-btn ${mCfg.value_auto !== false ? 'on' : ''}" data-lkey="${key}">${t(LEVELED[key])}</button>` : ''}
      </div>
    `;
    container.appendChild(row);
  });

  // Attach event handlers
  container.querySelectorAll('input[type="checkbox"]').forEach(cb => {
    cb.addEventListener('change', (e) => {
      currentConfig.metrics[e.target.dataset.key].enabled = e.target.checked;
      updatePreview();
    });
  });

  /* PSVIETHOA: mau so lieu. Bam o mau la tu dong tat "theo muc" de mau
     vua chon thay ngay. */
  const setValueColor = (key, hex) => {
    currentConfig.metrics[key].value_color = hex;
    const sw = container.querySelector(`button.swatch[data-vkey="${key}"]`);
    if (sw) sw.style.background = hex;
    if (LEVELED[key] && currentConfig.metrics[key].value_auto !== false) {
      currentConfig.metrics[key].value_auto = false;
      const lb = container.querySelector(`.lvl-btn[data-lkey="${key}"]`);
      if (lb) lb.classList.remove('on');
      const pair = container.querySelector(`[data-vpair="${key}"]`);
      if (pair) pair.classList.remove('off');
    }
    updatePreview();
  };
  container.querySelectorAll('button.swatch[data-vkey]').forEach(sw => {
    sw.addEventListener('click', (e) => {
      const key = e.currentTarget.dataset.vkey;
      const cur = (currentConfig.metrics[key].value_color || '#FFD93D').toUpperCase();
      const i = SWATCH_PALETTE.indexOf(cur);
      const hex = SWATCH_PALETTE[(i + 1) % SWATCH_PALETTE.length];
      container.querySelector(`input.color-hex[data-vkey="${key}"]`).value = hex;
      setValueColor(key, hex);
    });
  });
  container.querySelectorAll('input.color-hex[data-vkey]').forEach(inp => {
    inp.addEventListener('input', (e) => {
      let val = e.target.value.trim();
      if (!val.startsWith('#')) val = '#' + val;
      if (/^#[0-9A-Fa-f]{6}$/.test(val)) setValueColor(e.target.dataset.vkey, val.toUpperCase());
    });
  });
  container.querySelectorAll('.lvl-btn[data-lkey]').forEach(b => {
    b.addEventListener('click', (e) => {
      const key = e.currentTarget.dataset.lkey;
      const on = currentConfig.metrics[key].value_auto === false;
      currentConfig.metrics[key].value_auto = on;
      e.currentTarget.classList.toggle('on', on);
      const pair = container.querySelector(`[data-vpair="${key}"]`);
      if (pair) pair.classList.toggle('off', on);
      updatePreview();
    });
  });

  container.querySelectorAll('button.swatch[data-key]').forEach(sw => {
    sw.addEventListener('click', (e) => {
      const key = e.target.dataset.key;
      const cur = (currentConfig.metrics[key].color || '').toUpperCase();
      const i = SWATCH_PALETTE.indexOf(cur);
      const hex = SWATCH_PALETTE[(i + 1) % SWATCH_PALETTE.length];
      currentConfig.metrics[key].color = hex;
      e.target.style.background = hex;
      container.querySelector(`input.color-hex[data-key="${key}"]`).value = hex;
      updatePreview();
    });
  });

  container.querySelectorAll('input.color-hex[data-key]').forEach(inp => {
    inp.addEventListener('input', (e) => {
      const key = e.target.dataset.key;
      let val = e.target.value.trim();
      if (!val.startsWith('#')) val = '#' + val;
      if (/^#[0-9A-Fa-f]{6}$/.test(val)) {
        currentConfig.metrics[key].color = val.toUpperCase();
        const sw = container.querySelector(`button.swatch[data-key="${key}"]`);
        if (sw) sw.style.background = val;
        updatePreview();
      }
    });
  });

  container.querySelectorAll('.btn-reorder').forEach(btn => {
    btn.addEventListener('click', (e) => {
      const dir = e.currentTarget.dataset.dir;
      const idx = parseInt(e.currentTarget.dataset.idx, 10);
      const targetIdx = dir === 'up' ? idx - 1 : idx + 1;
      if (targetIdx >= 0 && targetIdx < currentConfig.order.length) {
        const tmp = currentConfig.order[idx];
        currentConfig.order[idx] = currentConfig.order[targetIdx];
        currentConfig.order[targetIdx] = tmp;
        renderMetricsList();
        updatePreview();
      }
    });
  });
}

function updatePreview() {
  const bar = document.getElementById('previewBar');
  const preview = document.getElementById('previewContainer');
  const pw = preview.clientWidth;
  const ph = preview.clientHeight;
  const scale = pw / 1920.0;

  // Background styling
  const r = parseInt(currentConfig.bg_color.slice(1, 3), 16) || 0;
  const g = parseInt(currentConfig.bg_color.slice(3, 5), 16) || 0;
  const b = parseInt(currentConfig.bg_color.slice(5, 7), 16) || 0;
  bar.style.backgroundColor = currentConfig.bg_visible
    ? `rgba(${r}, ${g}, ${b}, ${currentConfig.bg_opacity})`
    : 'transparent';

  /* PSVIETHOA: OSD gio xep COT DOC, moi muc mot dong — khung xem truoc
     phai dung cung cach tinh nhu build_hud() ben payload, neu khong nhin
     o day mot kieu ma tren TV mot kieu. */
  /* Chieu cao dong phai tinh tu co chu DA BI CHAN SAN, khong phai tu ti le
     tho: khung hep lai thi co chu dung o 8px nhung rowH van tut xuong 6 nen
     cac dong de len nhau. */
  const previewFont = Math.max(9, currentConfig.font_size * scale);
  const rowH = previewFont * 1.3;
  const shown = currentConfig.order.filter(k => currentConfig.metrics[k].enabled);
  const horizontal = (currentConfig.layout | 0) === 1;
  bar.style.display = 'block';
  bar.style.width = 'auto';
  bar.style.height = horizontal ? 'auto' : `${rowH * shown.length}px`;
  bar.style.maxWidth = horizontal
    ? `${Math.max(400, 1920 - 2 * currentConfig.offset_x) * scale}px` : 'none';
  bar.style.padding = '0';

  // Vertical position
  if (currentConfig.pos_v === 1) {
    bar.style.top = 'auto';
    bar.style.bottom = `${currentConfig.offset_y * scale}px`;
  } else {
    bar.style.bottom = 'auto';
    bar.style.top = `${currentConfig.offset_y * scale}px`;
  }

  // Canh ngang: bam trai / giua / phai dung nhu payload
  const scaledX = currentConfig.offset_x * scale;
  if (currentConfig.pos_h === 1) {
    bar.style.left = '50%'; bar.style.right = 'auto';
    bar.style.transform = 'translateX(-50%)';
  } else if (currentConfig.pos_h === 2) {
    bar.style.left = 'auto'; bar.style.right = `${scaledX}px`;
    bar.style.transform = 'none';
  } else {
    bar.style.left = `${scaledX}px`; bar.style.right = 'auto';
    bar.style.transform = 'none';
  }

  const fontSize = previewFont;
  bar.style.fontSize = `${fontSize}px`;

  // Moi muc mot dong: [nhan] [gia tri], hai cot thang hang
  bar.innerHTML = '';
  /* He so 0.70 la do rong ky tu cua phong tren PS5; trinh duyet PC dung
     phong khac nen tinh theo do se hep va chu de phu len nhau. Dung don vi
     `ch` cua chinh phong dang ve moi khop. */
  const labelCh = Math.max(...shown.map(k => METRIC_DEFS[k].name.length), 1);
  if (horizontal) {
    /* Chia dong y het build_hud_horizontal() ben payload (do rong uoc tinh
       theo co chu tren PS5), roi moi dong canh trai / giua / phai. Nho vay
       cho xuong dong o day trung cho xuong dong tren TV. */
    const H_LEN = { fps: 3, cpu: 5, load: 5, cclk: 8, gpu: 5, gclk: 8, ram: 9,
                    vram: 6, ssd: 5, fan: 5, pwr: 5, ip: 13 };
    const fs = currentConfig.font_size;
    const maxW = Math.max(400, 1920 - 2 * currentConfig.offset_x);
    const lines = [[]];
    let cursor = 0;
    shown.forEach((key) => {
      const w = METRIC_DEFS[key].name.length * fs * 0.72 + fs * 0.40 + (H_LEN[key] || 5) * fs * 0.66;
      if (cursor > 0 && cursor + fs * 1.20 + w > maxW) { lines.push([]); cursor = 0; }
      if (cursor > 0) cursor += fs * 1.20;
      lines[lines.length - 1].push(key);
      cursor += w;
    });
    bar.style.whiteSpace = 'nowrap';
    /* Dung DUNG ti le (khong chan 9px nhu kieu doc), neu khong chu to hon
       ti le that va dong tran ra ngoai khung. */
    const hFont = fs * scale;
    const hRow = hFont * 1.3;
    bar.style.fontSize = `${hFont}px`;
    lines.forEach((keys) => {
      const line = document.createElement('div');
      line.style.cssText = `display:flex;align-items:baseline;height:${hRow}px;line-height:1.28;`
        + `justify-content:${currentConfig.pos_h === 1 ? 'center'
          : currentConfig.pos_h === 2 ? 'flex-end' : 'flex-start'}`;
      keys.forEach((key, i) => {
        const def = METRIC_DEFS[key];
        const mCfg = currentConfig.metrics[key];
        const isTemp = (key === 'cpu' || key === 'gpu' || key === 'ssd');
        const num = parseFloat(def.demoVal);
        let valColor = mCfg.value_color || '#FFD93D';
        if ((isTemp || key === 'load') && mCfg.value_auto !== false) {
          const t1 = isTemp ? 60 : 40, t2 = 70, t3 = isTemp ? 80 : 90;
          valColor = num < t1 ? '#7CFC3C' : num < t2 ? '#FFDD40'
                   : num < t3 ? '#FF9E26' : '#FF453A';
        }
        line.insertAdjacentHTML('beforeend',
          (i ? '<span style="color:#8c99ad;padding:0 0.45em">|</span>' : '')
          + `<span style="color:${mCfg.color}">${def.name}</span>`
          + `<span style="color:${valColor};margin-left:0.4em">${def.demoVal}</span>`);
      });
      bar.appendChild(line);
    });
    return;
  }
  bar.style.whiteSpace = 'nowrap';
  shown.forEach((key) => {
    const def = METRIC_DEFS[key];
    const mCfg = currentConfig.metrics[key];
    /* Nhiet va tai doi mau theo cap do nhu tren may; con lai mau vang. */
    const isTemp = (key === 'cpu' || key === 'gpu' || key === 'ssd');
    const num = parseFloat(def.demoVal);
    let valColor = mCfg.value_color || '#FFD93D';
    if ((isTemp || key === 'load') && mCfg.value_auto !== false) {
      const t1 = isTemp ? 60 : 40, t2 = 70, t3 = isTemp ? 80 : 90;
      valColor = num < t1 ? '#7CFC3C' : num < t2 ? '#FFDD40'
               : num < t3 ? '#FF9E26' : '#FF453A';
    }
    const row = document.createElement('div');
    row.style.cssText = `display:flex;align-items:baseline;line-height:1.28;`
      + `gap:0.9em;`
      + `height:${rowH}px;white-space:nowrap`;
    row.innerHTML =
      `<span style="color:${mCfg.color};width:${labelCh + 2}ch;flex:0 0 auto">${def.name}</span>`
      + `<span style="color:${valColor}">${def.demoVal}</span>`;
    bar.appendChild(row);
  });
}

function syncInputsFromConfig() {
  document.querySelectorAll('#layoutSegment .segment-btn').forEach(btn => {
    btn.classList.toggle('active', parseInt(btn.dataset.val, 10) === (currentConfig.layout | 0));
  });
  document.querySelectorAll('#posVSegment .segment-btn').forEach(btn => {
    btn.classList.toggle('active', parseInt(btn.dataset.val, 10) === currentConfig.pos_v);
  });
  document.querySelectorAll('#posHSegment .segment-btn').forEach(btn => {
    btn.classList.toggle('active', parseInt(btn.dataset.val, 10) === currentConfig.pos_h);
  });

  document.getElementById('inputOffsetX').value = currentConfig.offset_x;
  document.getElementById('valOffsetX').textContent = `${currentConfig.offset_x} px`;
  document.getElementById('inputOffsetY').value = currentConfig.offset_y;
  document.getElementById('valOffsetY').textContent = `${currentConfig.offset_y} px`;

  document.getElementById('inputFontSize').value = currentConfig.font_size;
  document.getElementById('valFontSize').textContent = `${currentConfig.font_size} pt`;
  document.getElementById('inputBarHeight').value = currentConfig.bar_height;
  document.getElementById('valBarHeight').textContent = `${currentConfig.bar_height} px`;

  document.getElementById('inputBgOpacity').value = Math.round(currentConfig.bg_opacity * 100);
  document.getElementById('valBgOpacity').textContent = `${Math.round(currentConfig.bg_opacity * 100)}%`;

  document.getElementById('inputBgColor').style.background = currentConfig.bg_color;
  document.getElementById('inputBgColorHex').value = currentConfig.bg_color.toUpperCase();
  document.getElementById('inputBgVisible').checked = currentConfig.bg_visible;
  const fanSwitch = document.getElementById('inputFanAuto');
  if (fanSwitch) fanSwitch.checked = !!currentConfig.fan_auto;
  if (typeof fanPaint === 'function') { fanPaint(); fanPollTelemetry(); }
  if (typeof cheatPaint === 'function') { cheatPaint(); cheatRefresh(); padRefresh(); }

  renderMetricsList();
  updatePreview();
}

function bindControls() {
  document.querySelectorAll('#layoutSegment .segment-btn').forEach(btn => {
    btn.addEventListener('click', () => {
      currentConfig.layout = parseInt(btn.dataset.val, 10);
      syncInputsFromConfig();
    });
  });
  document.querySelectorAll('#posVSegment .segment-btn').forEach(btn => {
    btn.addEventListener('click', () => {
      currentConfig.pos_v = parseInt(btn.dataset.val, 10);
      syncInputsFromConfig();
    });
  });

  document.querySelectorAll('#posHSegment .segment-btn').forEach(btn => {
    btn.addEventListener('click', () => {
      currentConfig.pos_h = parseInt(btn.dataset.val, 10);
      syncInputsFromConfig();
    });
  });

  document.getElementById('inputOffsetX').addEventListener('input', (e) => {
    currentConfig.offset_x = parseFloat(e.target.value);
    document.getElementById('valOffsetX').textContent = `${currentConfig.offset_x} px`;
    updatePreview();
  });

  document.getElementById('inputOffsetY').addEventListener('input', (e) => {
    currentConfig.offset_y = parseFloat(e.target.value);
    document.getElementById('valOffsetY').textContent = `${currentConfig.offset_y} px`;
    updatePreview();
  });

  document.getElementById('inputFontSize').addEventListener('input', (e) => {
    currentConfig.font_size = parseInt(e.target.value, 10);
    document.getElementById('valFontSize').textContent = `${currentConfig.font_size} pt`;
    updatePreview();
  });

  document.getElementById('inputBarHeight').addEventListener('input', (e) => {
    currentConfig.bar_height = parseFloat(e.target.value);
    document.getElementById('valBarHeight').textContent = `${currentConfig.bar_height} px`;
    updatePreview();
  });

  document.getElementById('inputBgOpacity').addEventListener('input', (e) => {
    currentConfig.bg_opacity = parseFloat(e.target.value) / 100.0;
    document.getElementById('valBgOpacity').textContent = `${e.target.value}%`;
    updatePreview();
  });

  document.getElementById('inputBgColor').addEventListener('click', (e) => {
    const cur = (currentConfig.bg_color || '').toUpperCase();
    const i = SWATCH_PALETTE.indexOf(cur);
    const hex = SWATCH_PALETTE[(i + 1) % SWATCH_PALETTE.length];
    currentConfig.bg_color = hex;
    e.target.style.background = hex;
    document.getElementById('inputBgColorHex').value = hex;
    updatePreview();
  });
  document.getElementById('inputBgColorHex').addEventListener('input', (e) => {
    let val = e.target.value.trim();
    if (!val.startsWith('#')) val = '#' + val;
    if (/^#[0-9A-Fa-f]{6}$/.test(val)) {
      currentConfig.bg_color = val.toUpperCase();
      document.getElementById('inputBgColor').value = val;
      updatePreview();
    }
  });

  document.getElementById('inputBgVisible').addEventListener('change', (e) => {
    currentConfig.bg_visible = e.target.checked;
    updatePreview();
  });


  window.addEventListener('resize', updatePreview);
  document.getElementById('btnSave').addEventListener('click', saveConfigToServer);
  document.getElementById('btnReset').addEventListener('click', resetConfig);
}

/* ok = false thi doi sang mau do va hien lau hon: loi cua tab Cheat ("sai ban
   game, khong ghi") la thu nguoi dung phai doc het, khong phai bao thanh cong
   luot qua. */
function showToast(msg, ok) {
  const toast = document.getElementById('toast');
  toast.textContent = msg;
  toast.classList.toggle('bad', ok === false);
  toast.classList.add('show');
  clearTimeout(showToast._t);
  showToast._t = setTimeout(() => toast.classList.remove('show'),
                            ok === false ? 6000 : 2800);
}

async function loadConfigFromServer() {
  try {
    const res = await fetch('/api/config');
    if (res.ok) {
      const data = await res.json();
      currentConfig = data;
      LANG = data.lang === 'en' ? 'en' : 'vi';
      LANG_SETTING_LOADED = data.language || 'auto';
    }
  } catch (err) {
    console.log('Running in preview mode');
  }
  syncInputsFromConfig();
  applyI18n();
  paintLangSegment();
}

async function saveConfigToServer() {
  const btn = document.getElementById('btnSave');
  if (btn && btn.disabled) return;
  if (btn) {
    btn.disabled = true;
    btn.textContent = t('Đang lưu...');
  }
  try {
    const res = await fetch('/api/config', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(currentConfig)
    });
    if (res.ok) {
      /* Doi ngon ngu thi tai lai trang: payload da doi g_psvh_lang, trang
         lay lai truong "lang" moi tu /api/config. */
      if ((currentConfig.language || 'auto') !== LANG_SETTING_LOADED) {
        showToast(t('Đã đổi ngôn ngữ, đang tải lại trang…'));
        setTimeout(() => location.reload(), 900);
      } else {
        showToast(t('Đã lưu và áp dụng lên PS5'));
      }
    } else {
      showToast(t('Lưu thất bại:') + ' ' + res.status);
    }
  } catch (err) {
    showToast(t('Lỗi mạng khi lưu'));
  } finally {
    if (btn) {
      setTimeout(() => {
        btn.disabled = false;
        btn.textContent = t('Lưu và áp dụng lên PS5');
      }, 600);
    }
  }
}

async function resetConfig() {
  if (!confirm(t('Đưa toàn bộ thiết lập về mặc định?'))) return;
  try {
    const res = await fetch('/api/reset', { method: 'POST' });
    if (res.ok) {
      await loadConfigFromServer();
      showToast(t('Đã đưa về mặc định'));
      return;
    }
  } catch (err) {}
  currentConfig = {
    enabled: true,
    pos_v: 0,
    pos_h: 0,
    offset_x: 24,
    offset_y: 0,
    font_size: 18,
    bar_height: 34,
    layout: 0,
  fan_auto: false,
  fan_target: 70,
  bg_visible: false,
    bg_color: '#000000',
    bg_opacity: 0.70,
    order: ['fps', 'cpu', 'gpu', 'ram', 'fan'],
    metrics: {
      fps: { enabled: true, color: '#FFEB3B', value_color: '#FFD93D', value_auto: true },
      cpu: { enabled: true, color: '#66FF66', value_color: '#FFD93D', value_auto: true },
      gpu: { enabled: true, color: '#B366FF', value_color: '#FFD93D', value_auto: true },
      ram: { enabled: true, color: '#FFB34D', value_color: '#FFD93D', value_auto: true },
      fan: { enabled: true, color: '#33E0FF', value_color: '#FFD93D', value_auto: true }
    }
  };
  syncInputsFromConfig();
  showToast(t('Đã về mặc định'));
}

async function unloadOverlay() {
  if (!confirm(t('Gỡ hẳn lớp hiển thị khỏi bộ nhớ SceShellUI?') + '\n\n' +
               t('HUD sẽ biến mất khỏi màn hình và cổng mạng được trả lại để nạp ELF mới.'))) return;
  const btn = document.getElementById('btnUnload');
  if (btn) {
    btn.disabled = true;
    btn.textContent = t('Đang gỡ...');
  }
  try {
    await fetch('/api/unload', { method: 'POST' });
    showToast(t('Đã gỡ xong lớp hiển thị'));
    setTimeout(() => {
      document.body.innerHTML = '<div style="display:flex;flex-direction:column;align-items:center;justify-content:center;height:100vh;color:#fff;text-align:center;padding:24px;font-family:sans-serif;">' +
        '<div style="width:54px;height:54px;margin:0 auto 16px;border-radius:50%;' + 'border:4px solid #ff5252;position:relative">' + '<div style="position:absolute;left:12px;top:23px;width:26px;height:4px;' + 'background:#ff5252"></div></div>' +
        '<h1 style="color:#00e676;margin-bottom:12px;font-size:24px;">' + t('Đã gỡ xong lớp hiển thị') + '</h1>' +
        '<p style="color:#8b9bb4;max-width:540px;font-size:16px;line-height:1.5;">' + t('Module đã dừng trong SceShellUI. Bộ nhớ đã dọn, cổng mạng đã trả lại.') + '<br><br>' + t('Giờ có thể nạp bản ELF mới mà không cần khởi động lại máy.') + '</p>' +
        '</div>';
    }, 1000);
  } catch (err) {
    showToast(t('Đã gửi lệnh gỡ'));
  }
}

window.addEventListener('DOMContentLoaded', () => {
  bindControls();
  bindLang();
  loadConfigFromServer();
});

/* ---------- PSVIETHOA: chuyen tab ---------- */
(function initTabs() {
  const bar = document.getElementById('tabBar');
  if (!bar) return;
  bar.addEventListener('click', (e) => {
    const btn = e.target.closest('button[data-tab]');
    if (!btn) return;
    const want = btn.dataset.tab;
    for (const b of bar.querySelectorAll('button')) b.classList.toggle('on', b === btn);
    for (const pane of document.querySelectorAll('.tabpane'))
      pane.classList.toggle('on', pane.dataset.tab === want);
    window.scrollTo(0, 0);
    /* PSVIETHOA: giu ten tab tren dia chi (#tm ...) de tai lai trang van o
       dung tab, va bao cho tab nao can bat/tat viec nen (luong hinh song). */
    try { history.replaceState(null, '', '#' + want); } catch (err) { /* bo qua */ }
    if (typeof window.psvhTabChanged === 'function') window.psvhTabChanged(want);
  });
  /* Tile "Thuyet Minh" mo thang http://127.0.0.1:8386/#tm. */
  function fromHash() {
    const h = (location.hash || '').replace(/^#/, '');
    if (!/^[a-z]+$/.test(h)) return;
    const b = bar.querySelector('button[data-tab="' + h + '"]');
    if (b && !b.classList.contains('on')) b.click();
  }
  fromHash();
  window.addEventListener('hashchange', fromHash);
})();

/* ---------- PSVIETHOA: kho cheat online ---------- */
const HC_WEB = 'https://hencheats.vercel.app';
/* Web khong tu luu file cheat: nut tai tren web cung lay file o dia chi nay
   (hang so trong ma cua web). Tai y het cach web tai. */
const HC_FILES = 'https://raw.githubusercontent.com/TeeKay87/HEN-Cheats-Collection/master/cheats';
const hc = { entries: null, covers: {}, mode: '', plat: 'All', shown: 30, files: new Set(),
             running: null, open: null, loading: null };
/* File nao (sourceId) dang nam tren may duoi moi ten — nhieu file cung phien
   ban cung dinh dang chi giu duoc MOT ten <TITLE>_<ver>.<ext>. */
function hcSavedMap() { try { return JSON.parse(localStorage.getItem('psvh_hc_saved') || '{}'); } catch (e) { return {}; } }
function hcRemember(name, sid) {
  const m = hcSavedMap(); m[name.toLowerCase()] = sid || '';
  try { localStorage.setItem('psvh_hc_saved', JSON.stringify(m)); } catch (e) {}
}

function hcPlatOf(id) { return /^PPSA/.test(id) ? 'PS5' : /^CUSA/.test(id) ? 'PS4' : 'Other'; }
function hcEsc(v) {
  return String(v == null ? '' : v).replace(/[&<>"']/g, c =>
    ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
}
function hcSetStatus(msg) { const e = document.getElementById('hcStatus'); if (e) e.textContent = msg; }
function hcSaveName(file, sourceId) {
  /* Bo hau to _<ma 8 so hex> giong cach web dat ten khi tai ve. */
  const dot = file.lastIndexOf('.');
  const base = dot < 0 ? file : file.slice(0, dot), ext = dot < 0 ? '' : file.slice(dot);
  const suf = '_' + (sourceId || '');
  if (sourceId && base.endsWith(suf)) return base.slice(0, -suf.length) + ext;
  return base.replace(/_[0-9a-f]{8}$/i, '') + ext;
}
function hcCmpVer(a, b) {
  const pa = String(a).split(/[._]/).map(Number), pb = String(b).split(/[._]/).map(Number);
  for (let i = 0; i < Math.max(pa.length, pb.length); i++) {
    const d = (pa[i] || 0) - (pb[i] || 0);
    if (d) return d;
  }
  return 0;
}

async function hcEnsureCatalog() {
  if (hc.entries) return true;
  if (hc.loading) return hc.loading;
  hcSetStatus(t('Đang tải danh sách cheat…'));
  hc.loading = (async () => {
    try {
      const cat = await (await fetch(`${HC_WEB}/data/catalog.json`)).json();
      hc.entries = cat.entries.filter(e => !e.hidden);
      fetch(`${HC_WEB}/data/covers.json`).then(r => r.json())
        .then(c => { hc.covers = c.titles || {}; hcRender(); }).catch(() => {});
    } catch (e) {
      hcSetStatus(t('Không tải được danh sách cheat. Kiểm tra mạng của thiết bị đang mở trang này.'));
      hc.loading = null;
      return false;
    }
    hc.loading = null;
    if (!(document.getElementById('hcSearch').value || '').trim())
      hcSetStatus(`${hc.entries.length} game · ` + t('Gõ tên game hoặc bấm Game đang chạy để tìm cheat.'));
    return true;
  })();
  return hc.loading;
}

async function hcRefreshFiles() {
  try {
    const d = await (await fetch('/api/cheat/files', { cache: 'no-store' })).json();
    hc.files = new Set((d.files || []).map(f => f.toLowerCase()));
  } catch (e) { /* bo qua */ }
}

async function hcRefreshRunning() {
  try {
    const d = await (await fetch('/api/cheat/state', { cache: 'no-store' })).json();
    hc.running = d && d.title_id ? { id: d.title_id, version: d.version || '' } : null;
  } catch (e) { hc.running = null; }
}

function hcMatches() {
  const q = (document.getElementById('hcSearch').value || '').trim().toLowerCase();
  if (!hc.entries || !q) return [];
  const out = [];
  for (const e of hc.entries) {
    if (hc.plat !== 'All' && hcPlatOf(e.id) !== hc.plat) continue;
    const id = e.id.toLowerCase(), title = (e.title || '').toLowerCase();
    let score = 0;
    if (id === q) score = 100;
    else if (id.startsWith(q)) score = 80;
    else if (title.startsWith(q)) score = 60;
    else if (title.includes(q)) score = 40;
    else if (q.length > 2 && (e.versions || []).some(v => (v.creators || []).join(' ').toLowerCase().includes(q))) score = 10;
    if (score) out.push({ e, score });
  }
  out.sort((a, b) => b.score - a.score || a.e.title.localeCompare(b.e.title));
  return out.map(x => x.e);
}

function hcRender() {
  const box = document.getElementById('hcResults');
  if (!box || !hc.entries) return;
  const q = (document.getElementById('hcSearch').value || '').trim();
  if (!q) { box.innerHTML = ''; return; }
  const list = hcMatches();
  hcSetStatus(list.length ? `${list.length} game` : t('Không thấy game nào.'));
  box.innerHTML = '';
  list.slice(0, hc.shown).forEach(e => {
    const plat = hcPlatOf(e.id);
    const vers = (e.versions || []).slice().sort((a, b) => hcCmpVer(b.version, a.version));
    const creators = Array.from(new Set(vers.flatMap(v => v.creators || []))).slice(0, 2).join(', ');
    const cover = hc.covers[(e.title || '').trim().toLowerCase()];
    const isRun = hc.running && hc.running.id === e.id;
    const g = document.createElement('div');
    g.className = 'hc-game';
    g.innerHTML = `
      <button type="button" class="hc-game-head">
        ${cover ? `<img class="hc-cover" src="${hcEsc(cover)}" alt="" loading="lazy" onerror="this.style.visibility='hidden'">` : '<span class="hc-cover"></span>'}
        <span class="hc-meta">
          <span class="hc-title" style="display:block">${hcEsc(e.title)}</span>
          <span class="hc-sub" style="display:block">${hcEsc(e.id)} · ${vers.length} ${t('phiên bản')}${vers[0] ? ' · ' + hcEsc(vers[0].version) : ''}${creators ? ' · ' + hcEsc(creators) : ''}</span>
        </span>
        ${isRun ? `<span class="hc-run">${t('ĐANG CHẠY')}</span>` : ''}
        <span class="hc-plat ${plat === 'PS4' ? 'ps4' : ''}">${plat}</span>
      </button>
      <div class="hc-detail" hidden></div>`;
    g.querySelector('.hc-game-head').addEventListener('click', () => hcToggle(e, g));
    box.appendChild(g);
    if (hc.open && hc.open.id === e.id) hcToggle(e, g, hc.open.version);
  });
  if (list.length > hc.shown) {
    const more = document.createElement('button');
    more.type = 'button'; more.className = 'hc-btn hc-more'; more.textContent = t('Xem thêm');
    more.addEventListener('click', () => { hc.shown += 30; hcRender(); });
    box.appendChild(more);
  }
}

function hcToggle(e, g, forceVer) {
  const det = g.querySelector('.hc-detail');
  if (!forceVer && !det.hidden) { det.hidden = true; hc.open = null; return; }
  const vers = (e.versions || []).slice().sort((a, b) => hcCmpVer(b.version, a.version));
  let ver = forceVer || (hc.running && hc.running.id === e.id &&
            vers.some(v => v.version === hc.running.version) ? hc.running.version
            : (vers[0] ? vers[0].version : ''));
  hc.open = { id: e.id, version: ver };
  det.hidden = false;
  det.innerHTML = '<div class="hc-vers"></div><div class="hc-files"></div>';
  const vb = det.querySelector('.hc-vers');
  vers.forEach(v => {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = 'hc-btn' + (v.version === ver ? ' on' : '');
    const run = hc.running && hc.running.id === e.id && hc.running.version === v.version;
    b.textContent = v.version + (run ? ' ●' : '');
    b.addEventListener('click', () => hcToggle(e, g, v.version));
    vb.appendChild(b);
  });
  hcShowFiles(e, vers.find(v => v.version === ver), det.querySelector('.hc-files'));
}

async function hcVersionFiles(e, v) {
  if (v.files) return v.files;
  const d = await (await fetch(`${HC_WEB}/data/games/${encodeURIComponent(e.id)}/${encodeURIComponent(v.version)}.json`)).json();
  v.files = (d.files || []).filter(f => !f.hidden && f.path && /^(json|mc4|shn)$/.test(f.format || ''));
  return v.files;
}

async function hcShowFiles(e, v, box) {
  if (!v) return;
  let files = v.files;
  if (!files) {
    box.innerHTML = `<div class="cheat-note">${t('Đang tải chi tiết…')}</div>`;
    try {
      files = await hcVersionFiles(e, v);
    } catch (err) {
      box.innerHTML = `<div class="cheat-note warn">${t('Không tải được chi tiết phiên bản.')}</div>`;
      return;
    }
  }
  box.innerHTML = '';
  files.forEach(f => {
    const name = hcSaveName(f.file, f.sourceId);
    const onDisk = hc.files.has(name.toLowerCase());
    const rec = hcSavedMap()[name.toLowerCase()];
    const have = onDisk && (rec === undefined || rec === (f.sourceId || ''));
    const other = onDisk && !have;
    const cheats = f.cheats || [];
    const row = document.createElement('div');
    row.className = 'hc-file';
    row.innerHTML = `
      <div style="min-width:0">
        <div><span class="hc-fmt">${hcEsc((f.format || '').toUpperCase())}</span>${f.issue ? `<span class="hc-issue">${t('LỖI ĐÃ BÁO')}</span>` : ''}${have ? `<span class="hc-have">${t('ĐÃ CÓ')}</span>` : ''}<b>${hcEsc(name)}</b></div>
        ${(f.creators || []).length ? `<div class="hc-sub">${t('Người làm')}: ${hcEsc(f.creators.join(', '))}</div>` : ''}
        ${f.notes ? `<div class="hc-sub" style="white-space:normal">${t('Ghi chú')}: ${hcEsc(f.notes)}</div>` : ''}
      </div>
      <button type="button" class="hc-btn ${have ? '' : 'primary'}">${have ? t('Tải lại') : other ? t('Thay bản trên máy') : t('Tải về máy')}</button>
      ${cheats.length ? `<div class="hc-cheats">${cheats.slice(0, 10).map(hcEsc).join(' · ')}${cheats.length > 10 ? ` · +${cheats.length - 10}` : ''}</div>` : ''}`;
    const btn = row.querySelector('button');
    btn.addEventListener('click', () => hcDownload(e, f, name, btn));
    box.appendChild(row);
  });
}

async function hcFetchFile(path) {
  const rel = path.split('/').map(encodeURIComponent).join('/');
  /* Thu lai mot lan khi loi mang / qua tai — tai nguyen kho goi hang nghin lan. */
  for (let attempt = 0; attempt < 2; attempt++) {
    try {
      const r = await fetch(`${HC_FILES}/${rel}`);
      if (r.ok) return await r.arrayBuffer();
      if (r.status !== 429 && r.status < 500) throw new Error(String(r.status));
    } catch (err) {
      if (attempt) throw err;
    }
    await new Promise(res => setTimeout(res, 1500));
  }
  throw new Error('fetch');
}

async function hcDownload(e, f, name, btn) {
  if (hc.files.has(name.toLowerCase()) &&
      !confirm(t('Máy đã có file {name}. Ghi đè?').replace('{name}', name))) return;
  const label = btn.textContent;
  btn.disabled = true;
  btn.textContent = t('Đang tải…');
  try {
    const data = await hcFetchFile(f.path);
    const r = await fetch('/api/cheat/upload?name=' + encodeURIComponent(name), {
      method: 'POST', headers: { 'Content-Type': 'application/octet-stream' }, body: data });
    const d = await r.json();
    if (!d.ok) throw new Error(d.msg || 'upload');
    hc.files.add(name.toLowerCase());
    hcRemember(name, f.sourceId);
    showToast(`${t('Đã lưu')} ${name}`);
    if (hc.running && hc.running.id === e.id) {
      await fetch('/api/cheat/reload', { method: 'POST' }).catch(() => {});
      if (typeof cheatRefresh === 'function') cheatRefresh();
    }
    /* Ve lai ca danh sach phien ban: file cung ten khac nguon doi nhan. */
    const box = btn.closest('.hc-files');
    const v = (e.versions || []).find(x => (x.files || []).indexOf(f) >= 0);
    if (box && v) hcShowFiles(e, v, box);
  } catch (err) {
    showToast(`${t('Tải file thất bại')}: ${err.message || err}`, false);
    btn.textContent = label;
  } finally {
    btn.disabled = false;
  }
}

/* ---------- PSVIETHOA: tai nguyen kho ---------- */
const hcBulk = { running: false, stop: false };

/* Danh sach file cua ca kho, lay TU WEB: catalog -> chi tiet tung phien ban
   (6 yeu cau song song). `plat` loc truoc de khoi hoi phien ban khong can. */
async function hcBulkList(plat, onProgress) {
  if (!(await hcEnsureCatalog())) throw new Error('catalog');
  const pairs = [];
  for (const e of hc.entries) {
    const p = hcPlatOf(e.id);
    if (p === 'Other' || (plat !== 'All' && p !== plat)) continue;
    for (const v of e.versions || []) pairs.push([e, v]);
  }
  const out = [];
  let next = 0, seen = 0;
  const worker = async () => {
    while (!hcBulk.stop && next < pairs.length) {
      const [e, v] = pairs[next++];
      try {
        for (const f of await hcVersionFiles(e, v)) out.push({ e, f });
      } catch (err) { /* bo qua phien ban loi, dem o cuoi */ }
      seen++;
      if (onProgress) onProgress(seen, pairs.length);
    }
  };
  await Promise.all(Array.from({ length: 6 }, worker));
  return out;
}

function hcBulkUi(running) {
  document.getElementById('hcBulkGo').hidden = running;
  document.getElementById('hcBulkStop').hidden = !running;
  document.getElementById('hcBulkBar').hidden = false;
}

async function hcBulkRun() {
  if (hcBulk.running) return;
  const st = document.getElementById('hcBulkStatus');
  const bar = document.querySelector('#hcBulkBar i');
  const plat = (document.querySelector('#hcBulkPlat .segment-btn.active') || {}).dataset.val || 'PS5';
  const skip = document.getElementById('hcBulkSkip').checked;
  st.textContent = t('Đang lấy danh sách file…');
  hcBulk.stop = false;
  let list;
  try {
    await hcRefreshFiles();
    list = await hcBulkList(plat, (n, total) => {
      st.textContent = `${t('Đang lấy danh sách file…')} ${n} / ${total}`;
    });
  } catch (e) {
    st.textContent = t('Không lấy được danh sách file của kho.');
    return;
  }
  /* Chi PS5 (PPSA) / PS4 (CUSA) — cheat engine khong dung duoc file PS2.
     Trung ten <TITLE>_<ver>.<ext>: giu file nhieu cheat nhat, file bi bao loi
     xep sau. */
  const score = f => (f.issue ? 0 : 1e6) + (f.cheats || []).length;
  const best = new Map();
  for (const { f } of list) {
    const name = hcSaveName(f.file, f.sourceId);
    const k = name.toLowerCase();
    const cur = best.get(k);
    if (!cur || score(f) > score(cur.f)) best.set(k, { f, path: f.path, name, sid: f.sourceId || '' });
  }
  let jobs = Array.from(best.values());
  const skipped = skip ? jobs.filter(j => hc.files.has(j.name.toLowerCase())).length : 0;
  if (skip) jobs = jobs.filter(j => !hc.files.has(j.name.toLowerCase()));
  if (!jobs.length) { st.textContent = t('Không có file nào cần tải.'); return; }
  if (!confirm(t('Tải {n} file về máy?').replace('{n}', jobs.length))) {
    st.textContent = '';
    return;
  }

  hcBulk.running = true;
  hcBulk.stop = false;
  hcBulkUi(true);
  let done = 0, failed = 0, bytes = 0, next = 0;
  const t0 = Date.now();
  const paint = () => {
    const pct = Math.round((done + failed) * 100 / jobs.length);
    bar.style.width = pct + '%';
    const secs = (Date.now() - t0) / 1000;
    const rate = (done + failed) / Math.max(secs, 1);
    const left = rate > 0 ? Math.round((jobs.length - done - failed) / rate) : 0;
    st.textContent = `${done + failed} / ${jobs.length} · ${(bytes / 1e6).toFixed(1)} MB`
      + (failed ? ` · ${failed} ${t('lỗi')}` : '') + (skipped ? ` · ${skipped} ${t('bỏ qua')}` : '')
      + (left ? ` · ≈ ${Math.floor(left / 60)}:${String(left % 60).padStart(2, '0')}` : '');
  };
  const worker = async () => {
    while (!hcBulk.stop && next < jobs.length) {
      const j = jobs[next++];
      try {
        const data = await hcFetchFile(j.path);
        const r = await fetch('/api/cheat/upload?name=' + encodeURIComponent(j.name), {
          method: 'POST', headers: { 'Content-Type': 'application/octet-stream' }, body: data });
        const d = await r.json();
        if (!d.ok) throw new Error(d.msg || 'upload');
        hc.files.add(j.name.toLowerCase());
        hcRemember(j.name, j.sid);
        bytes += data.byteLength;
        done++;
      } catch (e) {
        failed++;
      }
      paint();
    }
  };
  await Promise.all([worker(), worker(), worker(), worker()]);
  hcBulk.running = false;
  hcBulkUi(false);
  paint();
  st.textContent = `${t(hcBulk.stop ? 'Đã dừng' : 'Đã xong')}: ` + st.textContent;
  showToast(t(hcBulk.stop ? 'Đã dừng' : 'Đã xong'));
  if (hc.running) {
    await fetch('/api/cheat/reload', { method: 'POST' }).catch(() => {});
    if (typeof cheatRefresh === 'function') cheatRefresh();
  }
}

(function initHenBulk() {
  const go = document.getElementById('hcBulkGo');
  if (!go) return;
  go.addEventListener('click', hcBulkRun);
  document.getElementById('hcBulkStop').addEventListener('click', () => { hcBulk.stop = true; });
  document.getElementById('hcBulkPlat').addEventListener('click', (ev) => {
    const b = ev.target.closest('.segment-btn');
    if (!b || hcBulk.running) return;
    document.querySelectorAll('#hcBulkPlat .segment-btn').forEach(x => x.classList.toggle('active', x === b));
  });
  addEventListener('beforeunload', (ev) => { if (hcBulk.running) { ev.preventDefault(); ev.returnValue = ''; } });
})();

(function initHenCheats() {
  const input = document.getElementById('hcSearch');
  if (!input) return;
  input.placeholder = t(input.getAttribute('placeholder'));
  let timer = 0;
  const go = async () => {
    if (!(await hcEnsureCatalog())) return;
    hc.shown = 30;
    hcRender();
  };
  input.addEventListener('focus', () => { hcEnsureCatalog(); hcRefreshFiles(); hcRefreshRunning(); });
  input.addEventListener('input', () => { clearTimeout(timer); timer = setTimeout(go, 250); });
  input.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') { ev.preventDefault(); go(); } });
  document.getElementById('hcPlat').addEventListener('click', (ev) => {
    const b = ev.target.closest('.segment-btn');
    if (!b) return;
    hc.plat = b.dataset.val;
    document.querySelectorAll('#hcPlat .segment-btn').forEach(x => x.classList.toggle('active', x === b));
    go();
  });
  document.getElementById('hcRunning').addEventListener('click', async () => {
    await Promise.all([hcRefreshRunning(), hcRefreshFiles()]);
    if (!hc.running) { hcSetStatus(t('Không có game nào đang chạy.')); return; }
    input.value = hc.running.id;
    hc.plat = 'All';
    document.querySelectorAll('#hcPlat .segment-btn').forEach(x => x.classList.toggle('active', x.dataset.val === 'All'));
    await go();
    const first = document.querySelector('#hcResults .hc-game');
    const det = first && first.querySelector('.hc-detail');
    if (first && det && det.hidden) first.querySelector('.hc-game-head').click();
  });
})();

/* ---------- PSVIETHOA: tab Mang — chan DNS ---------- */
const DNS_DEFAULT_RULES = ['*.playstation.com', '*.playstation.com.*', 'playstation.com',
  '*.playstation.net', '*.playstation.net.*', '*.psndl.net', 'playstation.net', 'psndl.net'];
const DNS_DEFAULT_EXC = ['feature.api.playstation.com', '*.stun.playstation.net',
  'stun.*.playstation.net', 'ena.net.playstation.net', 'post.net.playstation.net',
  'gst.prod.dl.playstation.net'];
const dnsState = { general: [], upstream: [], timeout: '1500', loaded: false };

function dnsParse(text) {
  const out = { general: [], upstream: [], timeout: '1500', rules: [], exceptions: [] };
  let sec = '';
  for (const raw of String(text).split(/\r?\n/)) {
    const line = raw.trim();
    if (!line || line[0] === '#' || line[0] === ';') continue;
    const m = line.match(/^\[(.+)\]$/);
    if (m) { sec = m[1].trim().toLowerCase(); continue; }
    if (sec === 'exceptions' || sec === 'exception') { out.exceptions.push(line.split('=')[0].trim()); continue; }
    const eq = line.indexOf('=');
    if (eq < 0) continue;
    const k = line.slice(0, eq).trim(), v = line.slice(eq + 1).trim();
    if (sec === 'general' || sec === 'settings') out.general.push([k, v]);
    else if (sec === 'upstream' || sec === 'upstreams') {
      if (k.toLowerCase() === 'server') out.upstream.push(v);
      else if (k.toLowerCase() === 'timeout_ms') out.timeout = v;
    } else if (sec === 'overrides' || sec === 'override') {
      out.rules.push(v === '0.0.0.0' ? k : `${k}=${v}`);
    }
  }
  return out;
}

function dnsBuild(enabled) {
  const gen = dnsState.general.filter(([k]) => k.toLowerCase() !== 'enabled');
  const lines = ['# PSVIETHOA: sua tu tab Mang cua trang overlay', '', '[general]',
                 `enabled=${enabled ? 1 : 0}`];
  if (!gen.some(([k]) => k.toLowerCase() === 'bind')) gen.push(['bind', '127.0.0.1']);
  gen.forEach(([k, v]) => lines.push(`${k}=${v}`));
  lines.push('', '[upstream]');
  const ups = (document.getElementById('dnsUpstream').value || '').split(/[,\s]+/).filter(Boolean);
  (ups.length ? ups : ['1.1.1.1', '8.8.8.8']).forEach(u => lines.push(`server=${u}`));
  lines.push(`timeout_ms=${dnsState.timeout || 1500}`, '', '[overrides]');
  (document.getElementById('dnsRules').value || '').split(/\r?\n/).map(x => x.trim()).filter(Boolean)
    .forEach(r => lines.push(r.includes('=') ? r : `${r}=0.0.0.0`));
  lines.push('', '[exceptions]');
  (document.getElementById('dnsExceptions').value || '').split(/\r?\n/).map(x => x.trim()).filter(Boolean)
    .forEach(x => lines.push(x));
  return lines.join('\n') + '\n';
}

async function dnsLoad() {
  try {
    const text = await (await fetch('/api/dns/ini', { cache: 'no-store' })).text();
    const p = dnsParse(text);
    dnsState.general = p.general;
    dnsState.upstream = p.upstream;
    dnsState.timeout = p.timeout;
    dnsState.loaded = true;
    const en = p.general.find(([k]) => k.toLowerCase() === 'enabled');
    document.getElementById('dnsEnabled').checked = !!(en && +en[1]);
    document.getElementById('dnsRules').value = p.rules.join('\n');
    document.getElementById('dnsExceptions').value = p.exceptions.join('\n');
    document.getElementById('dnsUpstream').value = p.upstream.join(', ');
  } catch (e) { /* dich vu chua san sang */ }
}

async function dnsSave(msg) {
  try {
    const r = await fetch('/api/dns/ini', { method: 'POST', headers: { 'Content-Type': 'text/plain' },
      body: dnsBuild(document.getElementById('dnsEnabled').checked) });
    const d = await r.json();
    if (!d.ok) throw new Error(d.msg || '');
    showToast(t(msg));
    setTimeout(dnsPoll, 800);
  } catch (e) {
    showToast(t('Không lưu được cài đặt DNS'), false);
  }
}

async function dnsPoll() {
  const pane = document.querySelector('.tabpane[data-tab="net"]');
  if (!pane || !pane.classList.contains('on')) return;
  if (!dnsState.loaded) await dnsLoad();
  try {
    const d = await (await fetch('/api/dns/status', { cache: 'no-store' })).json();
    const st = document.getElementById('dnsState');
    st.textContent = !d.enabled ? t('Đang tắt') : d.listening ? t('Đang chạy')
                   : d.error ? t('Lỗi cổng') : t('Đang khởi động');
    st.style.color = !d.enabled ? 'var(--text-dim)' : d.listening ? '#7bdc54' : '#ff6b5a';
    document.getElementById('dnsQueries').textContent = d.queries != null ? d.queries : '--';
    document.getElementById('dnsBlocked').textContent = d.blocked != null ? d.blocked : '--';
    document.getElementById('dnsForwarded').textContent = d.forwarded != null ? d.forwarded : '--';
    const er = document.getElementById('dnsError');
    er.hidden = !(d.enabled && d.error);
    er.textContent = d.error || '';
    const rec = document.getElementById('dnsRecent');
    const items = d.recent || [];
    rec.innerHTML = items.length ? items.map(x =>
      `<div class="k${x.k}"><b>${t(x.k === 1 ? 'CHẶN' : x.k === 0 ? 'QUA' : 'LỖI')}</b><span>${hcEsc(x.n)}</span></div>`).join('')
      : `<div class="cheat-note">${t('Chưa có truy vấn nào. Đặt DNS của PS5 về 127.0.0.1 để bắt đầu.')}</div>`;
  } catch (e) { /* bo qua, lan sau thu lai */ }
}

(function initDns() {
  const sw = document.getElementById('dnsEnabled');
  if (!sw) return;
  sw.addEventListener('change', () => dnsSave(sw.checked ? 'Đã bật chặn DNS' : 'Đã tắt chặn DNS'));
  document.getElementById('dnsSave').addEventListener('click', () => dnsSave('Đã áp dụng danh sách chặn'));
  document.getElementById('dnsDefaults').addEventListener('click', () => {
    document.getElementById('dnsRules').value = DNS_DEFAULT_RULES.join('\n');
    document.getElementById('dnsExceptions').value = DNS_DEFAULT_EXC.join('\n');
    document.getElementById('dnsUpstream').value = '1.1.1.1, 8.8.8.8, 77.88.8.8';
  });
  setInterval(dnsPoll, 2000);
  document.getElementById('tabBar').addEventListener('click', () => setTimeout(dnsPoll, 50));
})();

/* ---------- PSVIETHOA: dong ho muc tieu quat ---------- */
const FAN_MIN = 50, FAN_MAX = 91;
const FAN_ARC_LEN = 314;   // do dai cung ban nguyet trong SVG

function fanPaint() {
  const target = currentConfig.fan_target || 70;
  const ratio = (target - FAN_MIN) / (FAN_MAX - FAN_MIN);
  const arc = document.getElementById('fanArc');
  const big = document.getElementById('fanTargetBig');
  const slider = document.getElementById('inputFanTarget');
  const state = document.getElementById('fanState');
  if (arc) {
    arc.setAttribute('stroke-dashoffset', String(FAN_ARC_LEN * (1 - ratio)));
    /* Muc tieu thap = quat manh = do; cao = em = xanh. */
    /* Mau doc theo NHIET DO may, khong phai theo tieng quat: muc tieu
       thap = may giu mat = xanh lanh; muc tieu cao = may nong = do. */
    arc.setAttribute('stroke',
      ratio < 0.34 ? '#4fd4ff' : ratio < 0.67 ? '#ffd93d' : '#ff6b5a');
  }
  if (big) big.textContent = target + '\u00B0';
  if (slider && Number(slider.value) !== target) slider.value = target;
  if (state) {
    state.textContent = currentConfig.fan_auto
      ? t(ratio < 0.34 ? 'ưu tiên mát, quạt sẽ kêu hơn'
        : ratio < 0.67 ? 'cân bằng giữa mát và ồn'
        : 'ưu tiên yên tĩnh, máy sẽ nóng hơn')
      : t('đang để hệ thống tự lo');
  }
}

(function initFan() {
  const sw = document.getElementById('inputFanAuto');
  const slider = document.getElementById('inputFanTarget');
  if (sw) sw.addEventListener('change', (e) => {
    currentConfig.fan_auto = e.target.checked; fanPaint();
  });
  if (slider) slider.addEventListener('input', (e) => {
    currentConfig.fan_target = parseInt(e.target.value, 10); fanPaint();
  });
})();

/* Nhiet do song, 2 giay mot lan, chi khi dang o tab Lam mat. */
async function fanPollTelemetry() {
  const pane = document.querySelector('.tabpane[data-tab="cooling"]');
  if (!pane || !pane.classList.contains('on')) return;
  try {
    const d = await (await fetch('/api/telemetry', { cache: 'no-store' })).json();
    const soc = document.getElementById('fanSocNow');
    const cpu = document.getElementById('fanCpuNow');
    if (soc) soc.textContent = d.soc_c + '\u00B0C';
    if (cpu) cpu.textContent = d.cpu_c + '\u00B0C';
    const servo = document.getElementById('fanServo');
    if (servo) servo.textContent = d.fan_target > 0 ? d.fan_target + '\u00B0C' : '--';
    const pctNow = document.getElementById('fanPctNow');
    if (pctNow) pctNow.textContent = d.fan_pct >= 0 ? d.fan_pct + '%' : '--';
  } catch (e) { /* may ban thi bo qua, lan sau thu lai */ }
}
setInterval(fanPollTelemetry, 2000);

/* PSVIETHOA: tab Cheat.
   Trang nay KHONG tu doc file cheat. Danh sach den tu dich vu cheat chay trong
   tien trinh loader, qua /api/cheat/state. Game duoc nhan dang TU DONG ben do:
   no do tien trinh eboot.bin moi 2 giay, lay title id bang sceKernelGetAppInfo,
   doc phien ban tu param.json, roi tu tim file cheat khop trong
   /data/PSVIETHOA/cheat. O day chi viec hoi va ve. */
const COMBO_BUTTONS = ['L1', 'R1', 'L2', 'R2', 'L3', 'R3', 'TOUCHPAD',
  'OPTIONS', 'SQUARE', 'TRIANGLE', 'CIRCLE', 'CROSS',
  'UP', 'DOWN', 'LEFT', 'RIGHT'];

function cheatEsc(s) {
  return String(s == null ? '' : s).replace(/[&<>"]/g,
    c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
}

function comboList() {
  return String(currentConfig.cheat_combo || 'L1+R1')
    .toUpperCase().split('+').map(s => s.trim()).filter(Boolean);
}

function renderComboPicker() {
  const box = document.getElementById('comboPicker');
  if (!box) return;
  const on = comboList();
  box.innerHTML = COMBO_BUTTONS.map(b =>
    '<button type="button" class="segment-btn' + (on.includes(b) ? ' active' : '') +
    '" data-btn="' + b + '">' + b + '</button>').join('');
}

function cheatPaint() {
  const sw = document.getElementById('inputCheatMenu');
  if (sw) sw.checked = !!currentConfig.cheat_menu;

  const hold = (currentConfig.cheat_hold_ms == null) ? 800 : currentConfig.cheat_hold_ms;
  const hs = document.getElementById('inputCheatHold');
  if (hs && Number(hs.value) !== hold) hs.value = hold;
  const hv = document.getElementById('cheatHoldVal');
  if (hv) {
    hv.textContent = hold === 0 ? t('mở ngay khi đủ nút')
      : LANG === 'en' ? (hold / 1000).toFixed(1) + ' s'
      : (hold / 1000).toFixed(1).replace('.', ',') + ' giây';
  }
  renderComboPicker();
}

let cheatBusy = false;

async function cheatRefresh() {
  const info = document.getElementById('cheatGameInfo');
  const note = document.getElementById('cheatNote');
  const list = document.getElementById('cheatList');
  if (!info || !note || !list) return;

  let d;
  try {
    d = await (await fetch('/api/cheat/state', { cache: 'no-store' })).json();
  } catch (e) {
    return; /* may ban thi bo qua, lan sau thu lai */
  }

  if (d.ok === false) {
    info.innerHTML = '<b>' + t('Không gọi được dịch vụ cheat') + '</b>';
    note.className = 'cheat-note warn';
    note.textContent = d.msg || t('Nạp lại file ELF rồi thử lại.');
    list.innerHTML = '';
    return;
  }

  if (!d.pid) {
    info.innerHTML = '<b>' + t('Chưa có game nào đang chạy') + '</b>';
    note.className = 'cheat-note';
    note.textContent = t('Mở game lên là danh sách cheat tự hiện ra đây, không cần nhập gì.');
    list.innerHTML = '';
    return;
  }

  const head = ['<b>' + cheatEsc(d.game || d.title_id) + '</b>'];
  head.push(cheatEsc(d.title_id) +
    (d.version ? ' &middot; ' + t('phiên bản') + ' ' + cheatEsc(d.version)
               : ' &middot; ' + t('không rõ phiên bản')));
  if (d.file) head.push('<span style="color:var(--text-dim)">' + cheatEsc(d.file) + '</span>');
  info.innerHTML = head.join('<br>');

  const cheats = d.cheats || [];
  if (d.mismatch) {
    note.className = 'cheat-note warn';
    note.textContent = d.note || t('File cheat khác phiên bản game.');
  } else if (d.note && !cheats.length) {
    note.className = 'cheat-note warn';
    note.textContent = d.note;
  } else {
    note.className = 'cheat-note';
    note.textContent = '';
  }

  list.innerHTML = cheats.map(c =>
    '<div class="metric-row">' +
      '<div class="cheat-name">' +
        '<span class="nm">' + cheatEsc(c.name) + '</span>' +
        (c.desc ? '<span class="sub">' + cheatEsc(c.desc) + '</span>' : '') +
      '</div>' +
      (c.master ? '<span class="cheat-master">mastercode</span>' : '') +
      '<label class="switch" style="margin-left:auto;">' +
        '<input type="checkbox" data-cheat="' + c.i + '"' + (c.on ? ' checked' : '') + '>' +
        '<span class="slider"></span>' +
      '</label>' +
    '</div>').join('');
}

(function initCheat() {
  const list = document.getElementById('cheatList');
  if (list) {
    list.addEventListener('change', async (e) => {
      const box = e.target.closest('input[data-cheat]');
      if (!box) return;
      if (cheatBusy) { box.checked = !box.checked; return; }
      cheatBusy = true;
      try {
        const r = await fetch('/api/cheat/set', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ i: Number(box.dataset.cheat), on: box.checked }),
        });
        const d = await r.json();
        showToast(d.msg || t(d.ok ? 'Xong' : 'Không bật được'), d.ok !== false);
      } catch (err) {
        showToast(t('Lỗi mạng khi đổi cheat'), false);
      }
      cheatBusy = false;
      cheatRefresh();
    });
  }

  async function post(path, okMsg) {
    try {
      const d = await (await fetch(path, { method: 'POST' })).json();
      showToast(d.msg || okMsg, d.ok !== false);
    } catch (e) {
      showToast(t('Lỗi mạng'), false);
    }
    cheatRefresh();
  }

  const rl = document.getElementById('cheatReload');
  if (rl) rl.addEventListener('click', () => post('/api/cheat/reload', t('Đã đọc lại')));
  const ao = document.getElementById('cheatAllOff');
  if (ao) ao.addEventListener('click', () => post('/api/cheat/alloff', t('Đã tắt hết')));

  const picker = document.getElementById('comboPicker');
  if (picker) {
    picker.addEventListener('click', (e) => {
      const btn = e.target.closest('button[data-btn]');
      if (!btn) return;
      const name = btn.dataset.btn;
      let on = comboList();
      on = on.includes(name) ? on.filter(x => x !== name) : on.concat([name]);
      /* Combo rong thi menu khong con cach nao mo ra — giu lai it nhat mot nut. */
      if (!on.length) { showToast(t('Phải chọn ít nhất một nút')); return; }
      /* Giu dung thu tu trong COMBO_BUTTONS de chuoi luon on dinh. */
      currentConfig.cheat_combo = COMBO_BUTTONS.filter(b => on.includes(b)).join('+');
      renderComboPicker();
    });
  }

  const sw = document.getElementById('inputCheatMenu');
  if (sw) sw.addEventListener('change', (e) => {
    currentConfig.cheat_menu = e.target.checked;
  });

  const hold = document.getElementById('inputCheatHold');
  if (hold) hold.addEventListener('input', (e) => {
    currentConfig.cheat_hold_ms = parseInt(e.target.value, 10);
    cheatPaint();
  });
})();

/* Danh sach cheat lam moi khi dang mo tab Cheat, de trang thai khop voi cai
   nguoi dung vua bam trong menu tren TV. */
/* Tay cam mo duoc chua. Noi thang ra thay vi de nguoi dung ngoi bam L1+R1
   roi tu hoi sao khong len: scePadOpen co the bi tu choi o man hinh chinh ma
   vao game lai mo duoc, nen payload thu lai moi 3 giay. */
async function padRefresh() {
  const el = document.getElementById('padStatus');
  if (!el) return;
  try {
    const d = await (await fetch('/api/telemetry', { cache: 'no-store' })).json();
    if (d.pad_ok) {
      el.className = 'cheat-note';
      el.textContent = t('Tay cầm: đã kết nối, tổ hợp phím dùng được.');
    } else {
      el.className = 'cheat-note warn';
      el.textContent = t('Tay cầm: chưa mở được. Thường là do đang ở màn hình chính — '
        + 'vào game là tự mở lại (thử lại mỗi 3 giây).');
    }
  } catch (e) { /* bo qua */ }
}

setInterval(() => {
  const pane = document.querySelector('.tabpane[data-tab="cheat"]');
  if (pane && pane.classList.contains('on')) { cheatRefresh(); padRefresh(); }
}, 2000);

/* PSVIETHOA: bang mau cho nut o mau. Bam mot phat la nhay sang mau ke tiep —
   tren PS5 khong co bang chon mau nen phai lam kieu xoay vong. */
const SWATCH_PALETTE = [
  '#FFFFFF', '#FFEB3B', '#FFA726', '#FF5252', '#FF80D8',
  '#B366FF', '#80D8FF', '#4FD4FF', '#66FF66', '#7CFC3C',
  '#C3CCD8', '#000000',
];

/* Chuyen tab bang L1 / R1.
   Trinh duyet PS5 gui L1 va R1 xuong trang duoi dang BrowserBack /
   BrowserForward (keyCode 166 / 167) — khong co Gamepad API. Luu y O cung
   gui BrowserBack giong het L1, khong phan biet duoc, nen bam O o day se
   lui mot tab chu khong thoat. */
(function initTabKeys() {
  const order = ['overview', 'translate', 'tm', 'cheat', 'metrics', 'cooling', 'net', 'system'];
  function hop(step) {
    const bar = document.getElementById('tabBar');
    if (!bar) return;
    const cur = document.querySelector('.tabpane.on');
    let i = order.indexOf(cur ? cur.dataset.tab : 'overview');
    if (i < 0) i = 0;
    const want = order[(i + step + order.length) % order.length];
    const btn = bar.querySelector(`button[data-tab="${want}"]`);
    if (btn) btn.click();
  }
  /* Ma phim ĐO THẬT trên PS5 FW 10.01 bằng bộ bắt phím, không phải đoán:
   *     L1 -> F5 (keyCode 116)
   *     R1 -> F6 (keyCode 117)
   * Trước đó gán BrowserBack/BrowserForward (166/167) theo bình luận trong
   * mã nguồn SM+ thì bấm không ăn. Giữ thêm 166/167 làm dự phòng cho
   * firmware khác, vô hại.
   *
   * F5 bình thường là tải lại trang nên bắt buộc phải preventDefault, nếu
   * không mỗi lần bấm L1 là trang nạp lại. Dùng capture để chặn trước khi
   * trình duyệt kịp xử lý. */
  addEventListener('keydown', (e) => {
    const k = e.key || '';
    const c = e.keyCode || e.which || 0;
    if (k === 'F5' || c === 116 || k === 'BrowserBack' || c === 166) {
      e.preventDefault(); hop(-1);
    } else if (k === 'F6' || c === 117 || k === 'BrowserForward' || c === 167) {
      e.preventDefault(); hop(1);
    }
  }, true);
})();

/* ---------- PSVIETHOA: tab Thuyet minh ----------
   Dich vu thuyet minh (chup hinh game, OCR, giong doc) chay trong tien trinh
   LOADER, cong 8390 — trang nay goi thang sang do. Than POST la JSON nhung
   gui Content-Type text/plain de trinh duyet khong phai hoi truoc (CORS).
   Toa do vung luon theo khung 1920x1080 cua game. */
const TM_W = 1920, TM_H = 1080, TM_MAX = 8, TM_MIN = 24;
const TM_BASE = '';
const TM_BLANK = 'data:image/gif;base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7';
const tm = {
  regions: [],      /* ban dang sua tren trang */
  server: '',       /* dau van tay vung cua dich vu lan cuoi nhan */
  dirty: false, sel: -1, drag: null, state: null,
  streaming: false, gotFrame: false, retry: 0,
  loaded: false, cfgHold: 0, cfgTimer: 0, voicesKey: '', polling: false,
};

function tmEl(id) { return document.getElementById(id); }
function tmEsc(s) {
  return String(s == null ? '' : s).replace(/[&<>"']/g, c =>
    ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
}
function tmClamp(v, lo, hi) { return v < lo ? lo : v > hi ? hi : v; }
function tmPane() { return document.querySelector('.tabpane[data-tab="tm"]'); }
function trPane() { return document.querySelector('.tabpane[data-tab="translate"]'); }
function tmVisible() {
  const p = tmPane();
  return !!(p && p.classList.contains('on')) && !document.hidden;
}
function trVisible() {
  const p = trPane();
  return !!(p && p.classList.contains('on')) && !document.hidden;
}

async function tmPost(path, obj) {
  const r = await fetch(TM_BASE + path, {
    method: 'POST', cache: 'no-store',
    headers: { 'Content-Type': 'text/plain' },
    body: JSON.stringify(obj || {}),
  });
  return r.json();
}

/* ---- khung xem truoc song (MJPEG) ---- */
function tmMsg(text) {
  const m = tmEl('tmMsg');
  if (!m) return;
  m.textContent = text || '';
  m.style.display = text ? '' : 'none';
}

function tmNextFrame() {
  const img = tmEl('tmImg');
  if (!img || !tm.streaming || !tmVisible()) return;
  img.src = TM_BASE + '/frame.jpg?s=2&q=70&t=' + Date.now();
}

function tmStream(on) {
  const img = tmEl('tmImg');
  if (!img) return;
  clearTimeout(tm.retry);
  if (on) {
    if (tm.streaming) return;
    tm.streaming = true;
    tm.gotFrame = false;
    if (!tm.loaded) tmMsg(t('Đang kết nối…'));
    tmNextFrame();
  } else {
    if (!tm.streaming) return;
    tm.streaming = false;
    img.src = TM_BLANK;
  }
}

(function initTmImg() {
  const img = tmEl('tmImg');
  if (!img) return;
  img.addEventListener('load', () => {
    if (!tm.streaming || img.src.indexOf('frame.jpg') < 0) return;
    tm.gotFrame = true;
    tmMsg('');
    clearTimeout(tm.retry);
    tm.retry = setTimeout(tmNextFrame, 100);
  });
  img.addEventListener('error', () => {
    if (!tm.streaming) return;
    if (!tm.gotFrame) tmMsg(t('Chưa có khung hình game hoặc dịch vụ thuyết minh đang tắt'));
    clearTimeout(tm.retry);
    tm.retry = setTimeout(tmNextFrame, 1500);
  });
})();

/* ---- ve khung vung tren anh ---- */
function tmBoxStyle(r) {
  return 'left:' + (r.x / TM_W * 100) + '%;top:' + (r.y / TM_H * 100) +
         '%;width:' + (r.w / TM_W * 100) + '%;height:' + (r.h / TM_H * 100) + '%';
}

function tmName(r, i) {
  return r && r.name ? r.name : t('Vùng') + ' ' + (i + 1);
}

function tmRenderBoxes() {
  const layer = tmEl('tmLayer');
  if (!layer) return;
  const hs = ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w'];
  layer.innerHTML = tm.regions.map((r, i) => {
    const cls = 'tm-box' + (i === tm.sel ? ' sel' : '') + (r.on ? '' : ' off') +
                (r.y < 70 ? ' top' : '');
    return `<div class="${cls}" data-i="${i}" style="${tmBoxStyle(r)}">` +
      `<span class="tm-chip">${tmEsc(tmName(r, i))}</span>` +
      `<button type="button" class="tm-del" data-i="${i}" title="${tmEsc(t('Xoá vùng'))}">✕</button>` +
      hs.map(h => `<i class="tm-h ${h}" data-h="${h}"></i>`).join('') +
      `</div>`;
  }).join('');
}

function tmMarkSel() {
  document.querySelectorAll('#tmLayer .tm-box').forEach(b =>
    b.classList.toggle('sel', +b.dataset.i === tm.sel));
  document.querySelectorAll('#tmList .tm-row').forEach(b =>
    b.classList.toggle('sel', +b.dataset.i === tm.sel));
}

/* ---- danh sach vung duoi anh ---- */
function tmRenderList() {
  const list = tmEl('tmList');
  if (!list) return;
  if (!tm.regions.length) {
    list.innerHTML = `<div class="cheat-note">${t('Chưa có vùng nào. Bấm Thêm vùng rồi kéo khung quanh chỗ game hiện chữ.')}</div>`;
    return;
  }
  list.innerHTML = tm.regions.map((r, i) =>
    `<div class="tm-row${i === tm.sel ? ' sel' : ''}" data-i="${i}">` +
      `<span class="order-badge">${i + 1}</span>` +
      `<input type="text" class="hc-input tm-name" data-i="${i}" maxlength="40" value="${tmEsc(r.name)}">` +
      `<label class="switch"><input type="checkbox" class="tm-on" data-i="${i}"${r.on ? ' checked' : ''}><span class="slider"></span></label>` +
      `<div class="tm-nums">` + ['x', 'y', 'w', 'h'].map(k =>
        `<label>${k.toUpperCase()}<input type="number" class="tm-num" data-i="${i}" data-k="${k}" min="0" max="${k === 'x' || k === 'w' ? TM_W : TM_H}" value="${r[k]}"></label>`).join('') +
      `</div>` +
      `<button type="button" class="hc-btn tm-try" data-i="${i}">${t('Đọc thử')}</button>` +
      `<div class="tm-last" id="tmLast${i}"></div>` +
    `</div>`).join('');
  tmPaintLast();
}

function tmRenderAll() {
  tmRenderBoxes();
  tmRenderList();
}

function tmSyncRowNums(i) {
  const r = tm.regions[i];
  document.querySelectorAll(`#tmList .tm-num[data-i="${i}"]`).forEach(inp => {
    if (document.activeElement !== inp) inp.value = r[inp.dataset.k];
  });
}

function tmSetDirty(on) {
  tm.dirty = on;
  const d = tmEl('tmDirty');
  if (d) d.hidden = !on;
  const b = tmEl('tmSave');
  if (b) b.classList.toggle('dirty', on);
}

/* Giu vung nam trong khung hinh va khong nho hon TM_MIN. */
function tmFix(r) {
  r.w = tmClamp(Math.round(+r.w || 0), TM_MIN, TM_W);
  r.h = tmClamp(Math.round(+r.h || 0), TM_MIN, TM_H);
  r.x = tmClamp(Math.round(+r.x || 0), 0, TM_W - r.w);
  r.y = tmClamp(Math.round(+r.y || 0), 0, TM_H - r.h);
  return r;
}

/* Chu doc gan nhat cua tung vung (lay tu dich vu, khop theo id). */
function tmServerRegion(id) {
  const s = tm.state;
  if (!s || !s.regions || id == null) return null;
  for (const r of s.regions) if (r.id === id) return r;
  return null;
}

function tmAgo(ms) {
  const s = Math.max(0, Math.round((+ms || 0) / 1000));
  if (s < 60) return s + ' ' + t('giây trước');
  if (s < 3600) return Math.round(s / 60) + ' ' + t('phút trước');
  return Math.round(s / 3600) + ' ' + t('giờ trước');
}

function tmPaintLast() {
  tm.regions.forEach((r, i) => {
    const el = tmEl('tmLast' + i);
    if (!el) return;
    const sr = tmServerRegion(r.id);
    if (sr && sr.text) {
      const conf = sr.conf != null ? ' · ' + Math.round(sr.conf * 100) + '%' : '';
      el.innerHTML = `${t('Gần nhất')}: <b>${tmEsc(sr.text)}</b>${conf} · ${tmAgo(sr.age_ms)}`;
    } else {
      el.textContent = '';
    }
  });
}

/* ---- keo tha: chuot, cam ung va but deu qua day ---- */
function tmPoint(e) {
  const p = e.touches && e.touches.length ? e.touches[0]
          : e.changedTouches && e.changedTouches.length ? e.changedTouches[0] : e;
  return { x: p.clientX, y: p.clientY };
}

function tmDown(e) {
  if (e.button != null && e.button > 0) return;
  if (e.target.closest('.tm-del')) return; /* de click xu ly */
  const box = e.target.closest('.tm-box');
  if (!box) {
    if (tm.sel !== -1) { tm.sel = -1; tmMarkSel(); }
    return;
  }
  e.preventDefault();
  const i = +box.dataset.i;
  const hd = e.target.closest('.tm-h');
  const rect = tmEl('tmStage').getBoundingClientRect();
  const p = tmPoint(e);
  tm.drag = {
    i: i, mode: hd ? hd.dataset.h : 'move', sx: p.x, sy: p.y,
    kx: TM_W / Math.max(1, rect.width), ky: TM_H / Math.max(1, rect.height),
    r0: Object.assign({}, tm.regions[i]), el: box,
  };
  if (tm.sel !== i) { tm.sel = i; tmMarkSel(); }
}

function tmMove(e) {
  const d = tm.drag;
  if (!d) return;
  if (e.cancelable) e.preventDefault();
  const p = tmPoint(e);
  const dx = (p.x - d.sx) * d.kx, dy = (p.y - d.sy) * d.ky;
  const r0 = d.r0;
  let x = r0.x, y = r0.y, w = r0.w, h = r0.h;
  if (d.mode === 'move') {
    x = tmClamp(r0.x + dx, 0, TM_W - w);
    y = tmClamp(r0.y + dy, 0, TM_H - h);
  } else {
    if (d.mode.indexOf('w') >= 0) { x = tmClamp(r0.x + dx, 0, r0.x + r0.w - TM_MIN); w = r0.x + r0.w - x; }
    if (d.mode.indexOf('e') >= 0) { w = tmClamp(r0.w + dx, TM_MIN, TM_W - r0.x); }
    if (d.mode.indexOf('n') >= 0) { y = tmClamp(r0.y + dy, 0, r0.y + r0.h - TM_MIN); h = r0.y + r0.h - y; }
    if (d.mode.indexOf('s') >= 0) { h = tmClamp(r0.h + dy, TM_MIN, TM_H - r0.y); }
  }
  const r = tm.regions[d.i];
  if (!r) { tm.drag = null; return; }
  const nx = Math.round(x), ny = Math.round(y), nw = Math.round(w), nh = Math.round(h);
  if (nx === r.x && ny === r.y && nw === r.w && nh === r.h) return;
  r.x = nx; r.y = ny; r.w = nw; r.h = nh;
  d.el.setAttribute('style', tmBoxStyle(r));
  d.el.classList.toggle('top', r.y < 70);
  tmSyncRowNums(d.i);
  tmSetDirty(true);
}

function tmAutoSave() {
  clearTimeout(tm.autoSaveTimer);
  tm.autoSaveTimer = setTimeout(() => { if (tm.dirty && !tm.drag) tmSave(true); }, 250);
}

function tmUp() {
  const was = !!tm.drag;
  tm.drag = null;
  if (was && tm.dirty) tmAutoSave();
}

(function initTmDrag() {
  const layer = tmEl('tmLayer');
  if (!layer) return;
  if (window.PointerEvent) {
    layer.addEventListener('pointerdown', tmDown);
    window.addEventListener('pointermove', tmMove);
    window.addEventListener('pointerup', tmUp);
    window.addEventListener('pointercancel', tmUp);
  } else {
    layer.addEventListener('mousedown', tmDown);
    window.addEventListener('mousemove', tmMove);
    window.addEventListener('mouseup', tmUp);
    layer.addEventListener('touchstart', tmDown, { passive: false });
    window.addEventListener('touchmove', tmMove, { passive: false });
    window.addEventListener('touchend', tmUp);
    window.addEventListener('touchcancel', tmUp);
  }
  layer.addEventListener('click', (e) => {
    const del = e.target.closest('.tm-del');
    if (!del) return;
    e.preventDefault();
    tm.regions.splice(+del.dataset.i, 1);
    tm.sel = -1;
    tmSetDirty(true);
    tmRenderAll();
    tmAutoSave();
  });
})();

/* ---- cac o nhap trong danh sach ---- */
(function initTmList() {
  const list = tmEl('tmList');
  if (!list) return;
  list.addEventListener('input', (e) => {
    const el = e.target;
    const i = +el.dataset.i;
    const r = tm.regions[i];
    if (!r) return;
    if (el.classList.contains('tm-name')) {
      r.name = el.value;
      const chip = document.querySelector(`#tmLayer .tm-box[data-i="${i}"] .tm-chip`);
      if (chip) chip.textContent = tmName(r, i);
      tmSetDirty(true);
    } else if (el.classList.contains('tm-num')) {
      const v = parseInt(el.value, 10);
      if (isNaN(v)) return;
      r[el.dataset.k] = v;
      tmFix(r);
      const box = document.querySelector(`#tmLayer .tm-box[data-i="${i}"]`);
      if (box) { box.setAttribute('style', tmBoxStyle(r)); box.classList.toggle('top', r.y < 70); }
      tmSetDirty(true);
    }
  });
  list.addEventListener('change', (e) => {
    const el = e.target;
    const i = +el.dataset.i;
    const r = tm.regions[i];
    if (!r) return;
    if (el.classList.contains('tm-on')) {
      r.on = el.checked;
      tmSetDirty(true);
      tmRenderBoxes();
      tmAutoSave();
    } else if (el.classList.contains('tm-num')) {
      tmFix(r);
      el.value = r[el.dataset.k];
      tmSyncRowNums(i);
      tmAutoSave();
    }
  });
  list.addEventListener('click', (e) => {
    const tryBtn = e.target.closest('.tm-try');
    if (tryBtn) { tmTry(+tryBtn.dataset.i); return; }
    const row = e.target.closest('.tm-row');
    if (row && +row.dataset.i !== tm.sel) { tm.sel = +row.dataset.i; tmMarkSel(); }
  });
})();

function tmListFocused() {
  const a = document.activeElement;
  return !!(a && a.closest && a.closest('#tmList'));
}

/* Nhan danh sach vung tu dich vu. Khong de len thu nguoi dung dang sua. */
function tmTakeRegions(s, force) {
  const src = (s && s.regions) || [];
  const key = JSON.stringify(src.map(r => [r.id, r.name, r.x, r.y, r.w, r.h, !!r.on]));
  if (!force && (key === tm.server || tm.dirty || tm.drag || tmListFocused())) return;
  tm.server = key;
  tm.regions = src.map(r => tmFix({
    id: r.id, name: r.name || '', x: +r.x || 0, y: +r.y || 0,
    w: +r.w || TM_MIN, h: +r.h || TM_MIN, on: !!r.on,
  }));
  if (tm.sel >= tm.regions.length) tm.sel = -1;
  tmSetDirty(false);
  tmRenderAll();
}

/* ---- nut tren thanh cong cu ---- */
function tmAdd() {
  const n = tm.regions.length;
  if (n >= TM_MAX) { showToast(t('Tối đa 8 vùng'), false); return; }
  const r = tmFix({
    name: n === 0 ? t('Phụ đề chính') : t('Vùng') + ' ' + (n + 1),
    x: 320, y: 860 - 60 * n, w: 1280, h: 150, on: true,
  });
  tm.regions.push(r);
  tm.sel = n;
  tmSetDirty(true);
  tmRenderAll();
}

async function tmSave(quiet) {
  if (!tm.loaded) { showToast(t('Chưa kết nối được dịch vụ thuyết minh'), false); return false; }
  const body = { regions: tm.regions.map(r => ({
    name: r.name, x: r.x, y: r.y, w: r.w, h: r.h, on: !!r.on })) };
  try {
    const d = await tmPost('/api/tm/regions', body);
    if (!d.ok) throw new Error(d.msg || '');
    tmSetDirty(false);
    tm.server = '';
    if (!quiet) showToast(t('Đã lưu vùng'));
    tmPoll(true);
    return true;
  } catch (e) {
    showToast(t('Không lưu được vùng') + (e.message ? ': ' + e.message : ''), false);
    return false;
  }
}

async function tmUndo() {
  tmSetDirty(false);
  tm.server = '';
  await tmPoll(true);
}

async function tmTv() {
  if (tm.dirty && !(await tmSave(true))) return;
  try {
    const d = await tmPost('/api/tm/edit', { on: true });
    if (!d.ok) throw new Error(d.msg || '');
    showToast(t('Đã bật chỉnh vùng trên TV — vào game, dùng tay cầm để chỉnh khung'));
  } catch (e) {
    showToast(t('Không mở được trình chỉnh trên TV'), false);
  }
}

async function tmTry(i) {
  const r = tm.regions[i];
  const box = tmEl('tmOcr');
  if (!r || !box) return;
  box.hidden = false;
  box.innerHTML = `<div class="tm-ocr-head">${tmEsc(tmName(r, i))} — ${t('Đang đọc thử…')}</div>`;
  try {
    const d = await tmPost('/api/tm/ocr', { x: r.x, y: r.y, w: r.w, h: r.h });
    if (!d.ok) throw new Error(d.msg || '');
    const lines = d.lines || [];
    const ms = (d.det_ms != null ? 'det ' + Number(d.det_ms).toFixed(1) + ' ms' : '') +
               (d.rec_ms != null ? ' · rec ' + Number(d.rec_ms).toFixed(1) + ' ms' : '');
    let html = `<div class="tm-ocr-head">${tmEsc(tmName(r, i))} · ${r.x},${r.y} ${r.w}×${r.h}${ms ? ' · ' + ms : ''}</div>`;
    if (!lines.length) {
      html += `<div class="tm-ocr-line">${t('Không thấy chữ nào trong vùng này')}</div>`;
    } else {
      html += `<div class="tm-ocr-text">${tmEsc(d.text || lines.map(l => l.text).join(' '))}</div>`;
      html += lines.map(l =>
        `<div class="tm-ocr-line">${tmEsc(l.text)} · ${Math.round((+l.conf || 0) * 100)}%</div>`).join('');
    }
    box.innerHTML = html;
  } catch (e) {
    box.innerHTML = `<div class="tm-ocr-head">${tmEsc(tmName(r, i))}</div>` +
      `<div class="tm-ocr-line" style="color:#ff9a9a">${t('Không đọc được')}${e.message ? ': ' + tmEsc(e.message) : ''}</div>`;
  }
}

/* ---- cai dat ---- */
function tmPaintCfgVals() {
  const spd = Number(tmEl('tmSpeed').value);
  tmEl('tmSpeedVal').textContent = Math.round(spd * 100) + '% (' + spd.toFixed(2) + '×)';
  tmEl('tmVolumeVal').textContent = Math.round(+tmEl('tmVolume').value) + '%';
  tmEl('tmConfVal').textContent = Number(tmEl('tmConf').value).toFixed(2);
  const pills = tmEl('tmSpeedPills');
  if (pills) {
    pills.querySelectorAll('[data-spd]').forEach(b => {
      b.classList.toggle('on', Math.abs(Number(b.dataset.spd) - spd) < 0.03);
    });
  }
}

function tmVoiceMatchesModel(v, mf) {
  if (!mf || mf === 'all') return true;
  const id = (v.id || '').toLowerCase();
  if (mf === 'kokoro') return id.startsWith('kokoro:');
  if (mf === 'trada') return id.startsWith('trada:');
  if (mf === 'piper') return id.startsWith('piper:');
  if (mf === 'vieneu') return !id.includes(':');
  return true;
}

function tmRenderVoices() {
  const grid = tmEl('tmVoiceGrid');
  if (!grid) return;
  const voices = tm.voices || [];
  const cur = tmEl('tmVoice').value || (voices[0] ? voices[0].id : '');
  const mf = tm.modelFilter || 'all';
  const gf = tm.voiceFilter || 'all';
  const q = (tmEl('tmVoiceSearch') ? tmEl('tmVoiceSearch').value : '').trim().toLowerCase();

  /* Update counts on model tabs */
  const mt = tmEl('tmModelTabs');
  if (mt) {
    const lbls = { all: 'Tất cả', kokoro: 'Kokoro 24kHz', trada: 'Trà Đá 24kHz', piper: 'Piper VITS', vieneu: 'VieNeu Stream' };
    mt.querySelectorAll('[data-m]').forEach(b => {
      const k = b.dataset.m;
      const n = voices.filter(v => tmVoiceMatchesModel(v, k)).length;
      b.textContent = (lbls[k] || k) + ' (' + n + ')';
      b.classList.toggle('on', k === mf);
    });
  }

  const list = voices.filter(v => {
    if (!tmVoiceMatchesModel(v, mf)) return false;
    if (gf !== 'all' && (v.gender || '') !== gf) return false;
    if (q) {
      const hay = ((v.id || '') + ' ' + (v.desc || '') + ' ' + (v.name || '')).toLowerCase();
      if (!hay.includes(q)) return false;
    }
    return true;
  });
  const cnt = tmEl('tmVoiceCount');
  if (cnt) cnt.textContent = list.length + '/' + voices.length + ' ' + t('giọng');
  if (!list.length) {
    grid.innerHTML = `<div class="cheat-note" style="grid-column:1/-1;background:none;padding:0">${t('Không có giọng nào khớp bộ lọc hoặc dịch vụ Thuyết minh đang tắt.')}</div>`;
    return;
  }
  grid.innerHTML = list.map(v => {
    const on = v.id === cur ? ' on' : '';
    const title = (v.name && v.name.includes(' — ')) ? v.name.split(' — ')[0] : (v.name || v.id);
    return `<div class="tm-vcard${on}" data-vid="${tmEsc(v.id)}">` +
      `<div class="tm-vcard-info"><div class="tm-vcard-name">${tmEsc(title)}</div>` +
      `<div class="tm-vcard-desc">${tmEsc(v.desc || v.name || '')}</div></div>` +
      `<button type="button" class="tm-vplay" data-vplay="${tmEsc(v.id)}" title="Nghe thử" aria-label="Nghe thử"><svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><polygon points="6 4 20 12 6 20 6 4"></polygon></svg></button></div>`;
  }).join('');
}

function tmCfgFromUi(extra) {
  const modeBtn = document.querySelector('#tmTrModeSeg .segment-btn.active');
  const pvBtn = document.querySelector('#tmProviderPills .tm-pill.on');
  const colBtn = document.querySelector('#tmSubColors .tm-cswatch.on');
  const out = {
    enabled: tmEl('tmEnabled').checked,
    debug_frames: tmEl('tmDebug').checked,
    skip_speaker: tmEl('tmSkipSpeaker') ? tmEl('tmSkipSpeaker').checked : true,
    tts_enabled: tmEl('tmTtsEnabled') ? tmEl('tmTtsEnabled').checked : true,
    sub_enabled: tmEl('tmSubEnabled') ? tmEl('tmSubEnabled').checked : true,
    sub_cover: tmEl('tmSubCover') ? tmEl('tmSubCover').checked : false,
    sub_show_src: tmEl('tmSubShowSrc') ? tmEl('tmSubShowSrc').checked : false,
    sub_size: tmEl('tmSubSize') ? +tmEl('tmSubSize').value : 32,
    sub_bg: tmEl('tmSubBg') ? +tmEl('tmSubBg').value : 78,
    sub_y: tmEl('tmSubY') ? +tmEl('tmSubY').value : 928,
    sub_color: colBtn ? colBtn.dataset.col : '#FFFFFF',
    tr_mode: modeBtn ? +modeBtn.dataset.mode : 2,
    tr_provider: pvBtn ? pvBtn.dataset.pv : 'auto',
    gemini_model: tmEl('tmGeminiModel') ? tmEl('tmGeminiModel').value.trim() : 'gemini-3.5-flash-lite',
    groq_model: tmEl('tmGroqModel') ? tmEl('tmGroqModel').value.trim() : 'llama-3.3-70b-versatile',
    custom_endpoint: tmEl('tmCustomEndpoint') ? tmEl('tmCustomEndpoint').value.trim() : '',
    custom_model: tmEl('tmCustomModel') ? tmEl('tmCustomModel').value.trim() : '',
    extra_prompt: tmEl('tmExtraPrompt') ? tmEl('tmExtraPrompt').value.trim() : '',
    voice: tmEl('tmVoice').value || '',
    speed: +tmEl('tmSpeed').value,
    volume: Math.round(+tmEl('tmVolume').value),
    min_conf: +tmEl('tmConf').value,
    stable_ms: tmClamp(parseInt(tmEl('tmStable').value, 10) || 0, 0, 3000),
  };
  const gk = tmEl('tmGeminiKey') ? tmEl('tmGeminiKey').value.trim() : '';
  const qk = tmEl('tmGroqKey') ? tmEl('tmGroqKey').value.trim() : '';
  const ck = tmEl('tmCustomKey') ? tmEl('tmCustomKey').value.trim() : '';
  if (gk) out.gemini_key = gk;
  if (qk) out.groq_key = qk;
  if (ck) out.custom_key = ck;
  if (extra) Object.assign(out, extra);
  return out;
}

function tmPaintSubVals() {
  if (tmEl('tmSubSize') && tmEl('tmSubSizeVal')) tmEl('tmSubSizeVal').textContent = tmEl('tmSubSize').value + ' px';
  if (tmEl('tmSubBg') && tmEl('tmSubBgVal')) tmEl('tmSubBgVal').textContent = tmEl('tmSubBg').value + '%';
  if (tmEl('tmSubY') && tmEl('tmSubYVal')) tmEl('tmSubYVal').textContent = tmEl('tmSubY').value + ' px';
  const colBtn = document.querySelector('#tmSubColors .tm-cswatch.on');
  if (colBtn && tmEl('tmSubColorVal')) tmEl('tmSubColorVal').textContent = colBtn.dataset.col;
}

async function tmSaveCfg(extra, toastMsg) {
  try {
    const d = await tmPost('/api/tm/config', tmCfgFromUi(extra));
    if (!d.ok) throw new Error(d.msg || '');
    if (tmEl('tmGeminiKey')) tmEl('tmGeminiKey').value = '';
    if (tmEl('tmGroqKey')) tmEl('tmGroqKey').value = '';
    if (tmEl('tmCustomKey')) tmEl('tmCustomKey').value = '';
    if (toastMsg) showToast(toastMsg);
    tmPoll(true);
  } catch (e) {
    showToast(t('Không lưu được cài đặt'), false);
  }
}

function tmCfgChanged() {
  tmPaintCfgVals();
  tmPaintSubVals();
  if (!tm.loaded) { showToast(t('Chưa kết nối được dịch vụ thuyết minh'), false); return; }
  tm.cfgHold = Date.now() + 2500;
  clearTimeout(tm.cfgTimer);
  tm.cfgTimer = setTimeout(() => tmSaveCfg(), 300);
}

function tmFmtNum(n) {
  return Number(n || 0).toLocaleString('vi-VN');
}

function tmRenderProfiles() {
  const box = tmEl('tmProfList');
  if (!box) return;
  const games = tm.catalogGames || [];
  if (!games.length) {
    box.innerHTML = '<div class="cheat-note">Chưa tải được catalog_ui.json — kiểm tra /data/thuyetminh/viethoa/ trên PS5.</div>';
    return;
  }
  const q = (tmEl('tmProfSearch') ? tmEl('tmProfSearch').value : '').trim().toLowerCase();
  const pf = tm.profFilter || 'all';
  const tr = (tm.state && tm.state.translate) || {};
  const activeId = tr.active_id || tr.catalog_id || '';

  const filtered = games.filter(g => {
    if (pf === 'vh' && !g.vh_badge && !(g.viethoa > 0)) return false;
    if (pf === 'local' && !(g.viethoa > 0)) return false;
    if (q) {
      const tids = (g.title_ids || []).join(' ');
      const hay = (g.id + ' ' + g.name + ' ' + (g.genre || '') + ' ' + tids + ' ' + (g.vh_source || '')).toLowerCase();
      if (!hay.includes(q)) return false;
    }
    return true;
  });

  if (!filtered.length) {
    box.innerHTML = '<div class="cheat-note">Không tìm thấy hồ sơ game nào khớp bộ lọc.</div>';
    return;
  }

  /* Sort active game first, then games with local lines, then vh_badge */
  const sorted = filtered.slice().sort((a, b) => {
    const aa = a.id === activeId ? 1 : 0, bb = b.id === activeId ? 1 : 0;
    if (aa !== bb) return bb - aa;
    const al = a.viethoa > 0 ? 1 : 0, bl = b.viethoa > 0 ? 1 : 0;
    if (al !== bl) return bl - al;
    return 0;
  }).slice(0, 80);

  box.innerHTML = sorted.map(g => {
    const isAct = g.id === activeId;
    const vhBadge = g.vh_badge ? '<span class="tm-badge-vh">· Việt hóa</span>' : '';
    const lineBadge = g.viethoa > 0 ? `<span class="tm-badge-cnt">${tmFmtNum(g.viethoa)} câu sẵn</span>` : '';
    const termInfo = g.terms > 0 ? `${g.terms} thuật ngữ` : '';
    const meta = [g.genre, termInfo, g.vh_scope, g.vh_source].filter(Boolean).join(' · ');
    return `<div class="tm-prof-item${isAct ? ' on' : ''}">` +
      `<div class="tm-prof-main">` +
        `<div class="tm-prof-title"><span>${tmEsc(g.name)}</span>${vhBadge}${lineBadge}</div>` +
        `<div class="tm-prof-sub">${tmEsc(meta || g.summary || '')}</div>` +
      `</div>` +
      `<button type="button" class="hc-btn${isAct ? ' primary' : ''}" data-apply-prof="${tmEsc(g.id)}">${isAct ? 'Đang dùng' : 'Áp dụng'}</button>` +
    `</div>`;
  }).join('');
}

async function tmLoadProfiles() {
  try {
    const ni = await (await fetch('/api/netinfo', { cache: 'no-store' })).json();
    if (ni && ni.url && tmEl('tmQrUrl')) tmEl('tmQrUrl').textContent = ni.url;
  } catch (e) {}
  try {
    const d = await (await fetch(TM_BASE + '/api/tm/profiles', { cache: 'no-store' })).json();
    if (d && Array.isArray(d.games)) {
      tm.catalogGames = d.games;
      tm.catalogMeta = d;
      const fAll = document.querySelector('#tmProfFilter [data-pf="all"]');
      const fVh = document.querySelector('#tmProfFilter [data-pf="vh"]');
      if (fAll) fAll.textContent = `Tất cả (${d.count || d.games.length})`;
      if (fVh && d.vh_badge_count) fVh.textContent = `Nhãn Việt hóa (${d.vh_badge_count})`;
      tmRenderProfiles();
    }
  } catch (e) {}
}

function tmPaintCfg(s) {
  const st = s.settings || {};
  const tr = s.translate || {};
  const voices = s.voices || [];
  const sel = tmEl('tmVoice');
  const vkey = JSON.stringify(voices);
  if (vkey !== tm.voicesKey) {
    tm.voicesKey = vkey;
    tm.voices = voices;
    sel.innerHTML = voices.length
      ? voices.map(v => `<option value="${tmEsc(v.id)}">${tmEsc(v.name || v.id)}</option>`).join('')
      : `<option value="">${t('Chưa có giọng')}</option>`;
    sel.disabled = !voices.length;
    tmRenderVoices();
  }

  /* Update live translation counters & active profile banner */
  if (tmEl('tmCntGames')) tmEl('tmCntGames').textContent = (tr.catalog_games || 223) + ' game';
  if (tmEl('tmCntLines')) {
    const tot = (+tr.viethoa_lines || 0) + (+tr.cache_lines || 0);
    tmEl('tmCntLines').textContent = tmFmtNum(tot) + ' câu';
  }
  if (tmEl('tmCntHits')) tmEl('tmCntHits').textContent = tmFmtNum((+tr.hits_viethoa || 0) + (+tr.hits_cache || 0));
  if (tmEl('tmCntOnline')) tmEl('tmCntOnline').textContent = tmFmtNum(+tr.hits_online || 0);
  if (tmEl('tmHttpBadge')) {
    tmEl('tmHttpBadge').textContent = tr.http_ready ? 'HTTPS PS5 sẵn sàng' : 'HTTPS chờ khởi tạo';
    tmEl('tmHttpBadge').style.color = tr.http_ready ? 'var(--accent-green)' : 'var(--accent)';
  }
  if (tmEl('tmHwBadge') && s.hw) {
    tmEl('tmHwBadge').textContent = s.hw + (st.hz ? ' · ' + st.hz + ' Hz' : '');
  }
  if (tmEl('tmNarrationPresets')) {
    const curNp = (st.tts_enabled === false) ? 'sub_only' : (+tr.mode === 0 ? 'vi_ready' : 'tr_voice');
    tmEl('tmNarrationPresets').querySelectorAll('[data-np]').forEach(b =>
      b.classList.toggle('on', b.dataset.np === curNp));
  }
  if (tmEl('tmActiveGameBanner')) {
    const gTitle = s.title ? `Game đang chạy: ${s.title}` : 'Đang ở màn hình chính PS5';
    const pName = tr.active_name ? `Hồ sơ đang bật: ${tr.active_name} (${tmFmtNum(tr.viethoa_lines)} câu Việt hóa · ${tmFmtNum(tr.cache_lines)} câu cache)` : 'Chế độ tự nhận diện hồ sơ';
    tmEl('tmActiveGameBanner').textContent = gTitle + '  ·  ' + pName;
  }
  if (tmEl('tmLastTrErr')) {
    tmEl('tmLastTrErr').textContent = tr.last_error ? ('Lưu ý gần nhất: ' + tr.last_error) : (tr.last_engine ? `Gần nhất: ${tr.last_engine} · ${Number(tr.last_ms || 0).toFixed(1)} ms` : '');
  }

  const paintKeyStat = (id, has, masked) => {
    const el = tmEl(id);
    if (!el) return;
    el.textContent = has ? ('Đã lưu: ' + masked) : 'Chưa đặt key';
    el.classList.toggle('empty', !has);
  };
  paintKeyStat('tmGeminiStat', tr.has_gemini_key, tr.gemini_masked);
  paintKeyStat('tmGroqStat', tr.has_groq_key, tr.groq_masked);
  paintKeyStat('tmCustomStat', tr.has_custom_key, tr.custom_masked);

  if (tm.lastActiveProf !== (tr.active_id || '')) {
    tm.lastActiveProf = tr.active_id || '';
    tmRenderProfiles();
  }

  /* Nguoi dung vua cham vao thi de yen vai giay, khong keo thanh truot ve. */
  if (Date.now() < tm.cfgHold) return;
  const a = document.activeElement;
  if (a && a.closest && a.closest('.tabpane[data-tab="tm"], .tabpane[data-tab="translate"]') &&
      (a.tagName === 'INPUT' || a.tagName === 'TEXTAREA' || a.tagName === 'SELECT')) return;

  tmEl('tmEnabled').checked = !!s.enabled;
  tmEl('tmDebug').checked = !!s.debug_frames;
  if (tmEl('tmSkipSpeaker') && st.skip_speaker != null) tmEl('tmSkipSpeaker').checked = !!st.skip_speaker;
  if (tmEl('tmTtsEnabled') && st.tts_enabled != null) tmEl('tmTtsEnabled').checked = !!st.tts_enabled;
  if (tmEl('tmSubEnabled') && st.sub_enabled != null) tmEl('tmSubEnabled').checked = !!st.sub_enabled;
  if (tmEl('tmSubCover') && st.sub_cover != null) tmEl('tmSubCover').checked = !!st.sub_cover;
  if (tmEl('tmSubShowSrc') && st.sub_show_src != null) tmEl('tmSubShowSrc').checked = !!st.sub_show_src;
  if (tmEl('tmSubSize') && st.sub_size != null) tmEl('tmSubSize').value = st.sub_size;
  if (tmEl('tmSubBg') && st.sub_bg != null) tmEl('tmSubBg').value = st.sub_bg;
  if (tmEl('tmSubY') && st.sub_y != null) tmEl('tmSubY').value = st.sub_y;
  if (st.sub_color && tmEl('tmSubColors')) {
    const up = String(st.sub_color).toUpperCase();
    tmEl('tmSubColors').querySelectorAll('.tm-cswatch').forEach(b =>
      b.classList.toggle('on', b.dataset.col.toUpperCase() === up));
  }
  if (tr.mode != null && tmEl('tmTrModeSeg')) {
    tmEl('tmTrModeSeg').querySelectorAll('.segment-btn').forEach(b =>
      b.classList.toggle('active', +b.dataset.mode === +tr.mode));
  }
  if (tr.provider && tmEl('tmProviderPills')) {
    tmEl('tmProviderPills').querySelectorAll('.tm-pill').forEach(b =>
      b.classList.toggle('on', b.dataset.pv === tr.provider));
  }
  if (tmEl('tmGeminiModel') && tr.gemini_model) tmEl('tmGeminiModel').value = tr.gemini_model;
  if (tmEl('tmGroqModel') && tr.groq_model) tmEl('tmGroqModel').value = tr.groq_model;
  if (tmEl('tmCustomEndpoint') && tr.custom_endpoint != null) tmEl('tmCustomEndpoint').value = tr.custom_endpoint;
  if (tmEl('tmCustomModel') && tr.custom_model) tmEl('tmCustomModel').value = tr.custom_model;
  if (tmEl('tmExtraPrompt') && tr.extra_prompt != null) tmEl('tmExtraPrompt').value = tr.extra_prompt;

  if (voices.length) {
    const want = st.voice || voices[0].id;
    if (sel.value !== want) { sel.value = want; tmRenderVoices(); }
  }
  if (st.speed != null) tmEl('tmSpeed').value = st.speed;
  if (st.volume != null) tmEl('tmVolume').value = st.volume;
  if (st.min_conf != null) tmEl('tmConf').value = st.min_conf;
  if (st.stable_ms != null) tmEl('tmStable').value = st.stable_ms;
  tmPaintCfgVals();
  tmPaintSubVals();
}

(function initTmCfg() {
  if (!tmEl('tmEnabled')) return;
  ['tmEnabled', 'tmDebug', 'tmSkipSpeaker', 'tmTtsEnabled', 'tmSubEnabled', 'tmSubCover', 'tmSubShowSrc', 'tmVoice', 'tmStable'].forEach(id =>
    tmEl(id) && tmEl(id).addEventListener('change', tmCfgChanged));
  ['tmSpeed', 'tmVolume', 'tmConf', 'tmSubSize', 'tmSubBg', 'tmSubY'].forEach(id => {
    if (!tmEl(id)) return;
    tmEl(id).addEventListener('input', tmCfgChanged);
    tmEl(id).addEventListener('change', tmCfgChanged);
  });
  if (tmEl('tmSubColors')) {
    tmEl('tmSubColors').addEventListener('click', e => {
      const btn = e.target.closest('.tm-cswatch');
      if (!btn) return;
      tmEl('tmSubColors').querySelectorAll('.tm-cswatch').forEach(b => b.classList.toggle('on', b === btn));
      tmCfgChanged();
    });
  }
  if (tmEl('tmTrModeSeg')) {
    tmEl('tmTrModeSeg').addEventListener('click', e => {
      const btn = e.target.closest('[data-mode]');
      if (!btn) return;
      tmEl('tmTrModeSeg').querySelectorAll('.segment-btn').forEach(b => b.classList.toggle('active', b === btn));
      tmCfgChanged();
    });
  }
  if (tmEl('tmProviderPills')) {
    tmEl('tmProviderPills').addEventListener('click', e => {
      const btn = e.target.closest('[data-pv]');
      if (!btn) return;
      tmEl('tmProviderPills').querySelectorAll('.tm-pill').forEach(b => b.classList.toggle('on', b === btn));
      tmCfgChanged();
    });
  }
  document.querySelectorAll('[data-gm]').forEach(b => b.addEventListener('click', () => {
    if (tmEl('tmGeminiModel')) { tmEl('tmGeminiModel').value = b.dataset.gm; tmCfgChanged(); }
  }));
  document.querySelectorAll('[data-gqm]').forEach(b => b.addEventListener('click', () => {
    if (tmEl('tmGroqModel')) { tmEl('tmGroqModel').value = b.dataset.gqm; tmCfgChanged(); }
  }));
  document.querySelectorAll('[data-cep]').forEach(b => b.addEventListener('click', () => {
    if (tmEl('tmCustomEndpoint')) tmEl('tmCustomEndpoint').value = b.dataset.cep;
    if (tmEl('tmCustomModel')) tmEl('tmCustomModel').value = b.dataset.cmd || '';
    tmCfgChanged();
  }));
  if (tmEl('tmSaveApiBtn')) {
    tmEl('tmSaveApiBtn').addEventListener('click', () => tmSaveCfg(null, 'Đã lưu cấu hình Dịch & API Key lên PS5'));
  }
  if (tmEl('tmGeminiClear')) tmEl('tmGeminiClear').addEventListener('click', () => tmSaveCfg({ gemini_key: '__CLEAR__' }, 'Đã xoá Gemini API Key'));
  if (tmEl('tmGroqClear')) tmEl('tmGroqClear').addEventListener('click', () => tmSaveCfg({ groq_key: '__CLEAR__' }, 'Đã xoá Groq API Key'));
  if (tmEl('tmCustomClear')) tmEl('tmCustomClear').addEventListener('click', () => tmSaveCfg({ custom_key: '__CLEAR__' }, 'Đã xoá Custom API Key'));

  /* QR & Link helpers */
  if (tmEl('tmShowQrTv')) {
    tmEl('tmShowQrTv').addEventListener('click', async () => {
      try {
        await tmPost('/api/tm/show_qr', {});
        showToast('Đã bật mã QR lên màn hình TV (30 giây)');
      } catch (e) { showToast('Không gửi được lệnh hiện QR', false); }
    });
  }
  if (tmEl('tmCopyUrl')) {
    tmEl('tmCopyUrl').addEventListener('click', async () => {
      const u = tmEl('tmQrUrl') ? tmEl('tmQrUrl').textContent : location.href;
      try { await navigator.clipboard.writeText(u); showToast('Đã sao chép: ' + u); }
      catch (e) { prompt('Sao chép địa chỉ cấu hình:', u); }
    });
  }

  /* 223-game ps5tiengviet Profile Picker & .TSV Upload */
  if (tmEl('tmProfSearch')) tmEl('tmProfSearch').addEventListener('input', tmRenderProfiles);
  if (tmEl('tmProfFilter')) {
    tmEl('tmProfFilter').addEventListener('click', e => {
      const btn = e.target.closest('[data-pf]');
      if (!btn) return;
      tm.profFilter = btn.dataset.pf;
      tmEl('tmProfFilter').querySelectorAll('[data-pf]').forEach(b => b.classList.toggle('on', b === btn));
      tmRenderProfiles();
    });
  }
  if (tmEl('tmProfList')) {
    tmEl('tmProfList').addEventListener('click', async e => {
      const btn = e.target.closest('[data-apply-prof]');
      if (!btn) return;
      const id = btn.dataset.applyProf;
      btn.disabled = true;
      btn.textContent = 'Đang nạp...';
      try {
        const d = await tmPost('/api/tm/apply_profile', { id: id, apply_regions: true });
        if (!d.ok) throw new Error(d.msg || '');
        tm.server = '';
        showToast(`Đã áp dụng hồ sơ ${id} (${tmFmtNum(d.viethoa_lines)} câu Việt hóa)`);
        await tmPoll(true);
        tmRenderProfiles();
      } catch (err) {
        showToast('Không áp dụng được hồ sơ game', false);
      } finally {
        btn.disabled = false;
      }
    });
  }
  if (tmEl('tmProfAuto')) {
    tmEl('tmProfAuto').addEventListener('click', async () => {
      try {
        const d = await tmPost('/api/tm/apply_profile', { id: 'auto', apply_regions: false });
        if (d.ok) { showToast('Đã chuyển về chế độ tự nhận diện theo TITLE_ID game'); tmPoll(true); }
      } catch (e) {}
    });
  }
  if (tmEl('tmTsvUpload')) {
    tmEl('tmTsvUpload').addEventListener('click', async () => {
      const fi = tmEl('tmTsvFile');
      if (!fi || !fi.files || !fi.files[0]) { showToast('Hãy chọn file .tsv trước', false); return; }
      const file = fi.files[0];
      const tr = (tm.state && tm.state.translate) || {};
      const targetId = tr.active_id || tr.catalog_id || file.name.replace(/\.(tsv|txt)$/i, '');
      const stEl = tmEl('tmTsvStatus');
      if (stEl) stEl.textContent = `Đang tải ${file.name} lên PS5 cho hồ sơ "${targetId}"...`;
      try {
        const text = await file.text();
        const r = await fetch(`/api/tm/upload_viethoa?id=${encodeURIComponent(targetId)}`, {
          method: 'POST', headers: { 'Content-Type': 'text/plain; charset=utf-8' }, body: text
        });
        const d = await r.json();
        if (!d.ok) throw new Error(d.msg || 'Lỗi ghi file');
        if (stEl) stEl.textContent = `Đã nạp ${tmFmtNum(d.lines)} câu Việt hóa cho "${d.id}".`;
        showToast(`Đã nạp ${tmFmtNum(d.lines)} câu Việt hóa vào PS5`);
        await tmLoadProfiles();
        tmPoll(true);
      } catch (err) {
        if (stEl) stEl.textContent = 'Lỗi nạp TSV: ' + (err.message || err);
        showToast('Không nạp được file TSV', false);
      }
    });
  }

  /* 1-tap Narration Mode Presets (Vietnamese-ready game 0ms mode / Translate+Voice / Subtitle only) */
  if (tmEl('tmNarrationPresets')) {
    tmEl('tmNarrationPresets').addEventListener('click', async e => {
      const card = e.target.closest('[data-np]');
      if (!card) return;
      const np = card.dataset.np;
      tmEl('tmNarrationPresets').querySelectorAll('[data-np]').forEach(b => b.classList.toggle('on', b === card));
      try {
        if (np === 'vi_ready') {
          await tmPost('/api/tm/config', { vi_game_mode: true });
          showToast('Đã bật chế độ thuyết minh cho game đã sẵn tiếng Việt (0 ms)');
        } else if (np === 'tr_voice') {
          await tmPost('/api/tm/config', { vi_game_mode: false, tr_mode: 2, tts_enabled: true, sub_enabled: true, enabled: true });
          showToast('Đã bật thuyết minh kèm dịch game ngoại ngữ');
        } else {
          await tmPost('/api/tm/config', { tts_enabled: false, sub_enabled: true, tr_mode: 2, enabled: true });
          showToast('Đã chuyển sang chỉ hiện phụ đề dịch trên TV');
        }
        tmPoll(true);
      } catch (err) {
        showToast('Không đổi được chế độ thuyết minh', false);
      }
    });
  }

  /* Live Translate & Compare-Text 1:1 Test Panel */
  if (tmEl('tmSamplePills')) {
    tmEl('tmSamplePills').addEventListener('click', e => {
      const btn = e.target.closest('[data-sample]');
      if (btn && tmEl('tmTestInput')) tmEl('tmTestInput').value = btn.dataset.sample;
    });
  }
  const runTrTest = async (speak) => {
    const out = tmEl('tmTestOut');
    const txt = tmEl('tmTestInput') ? tmEl('tmTestInput').value.trim() : '';
    if (!txt || !out) return;
    out.hidden = false;
    out.innerHTML = 'Đang dịch trực tiếp trên PS5…';
    try {
      const d = await tmPost('/api/tm/translate_test', { text: txt, show_tv: true, speak: !!speak });
      const cls = (d.source === 'viethoa' || d.source === 'common_ui') ? 'tm-badge-src vh' : 'tm-badge-src ok';
      out.innerHTML =
        `<div><span class="${cls}">${tmEsc(d.source || 'none')}</span>` +
        `Kiểu khớp: <b>${tmEsc(d.match_kind || '--')}</b> · Điểm: <b>${Number(d.score || 0).toFixed(2)}</b>` +
        (d.pos >= 0 ? ` · Vị trí kịch bản: <b>#${d.pos}</b>` : '') +
        ` · Thời gian PS5: <b>${Number(d.ms || 0).toFixed(2)} ms</b></div>` +
        `<div class="tm-test-vi">${tmEsc(d.text || '(Trống)')}</div>` +
        `<div style="font-size:12px;color:var(--text-dim);">Gốc: ${tmEsc(txt)}` +
        (d.error ? ` · <span style="color:var(--danger)">Lỗi: ${tmEsc(d.error)}</span>` : ' · Đã gửi hiển thị lên màn hình TV') + `</div>`;
      tmPoll(true);
    } catch (err) {
      out.innerHTML = `<span style="color:var(--danger)">Không gọi được /api/tm/translate_test: ${tmEsc(err.message || err)}</span>`;
    }
  };
  if (tmEl('tmBtnTrTest')) tmEl('tmBtnTrTest').addEventListener('click', () => runTrTest(false));
  if (tmEl('tmBtnTrSpeak')) tmEl('tmBtnTrSpeak').addEventListener('click', () => runTrTest(true));
  if (tmEl('tmBtnCmpTest')) {
    tmEl('tmBtnCmpTest').addEventListener('click', async () => {
      const out = tmEl('tmTestOut');
      const txt = tmEl('tmTestInput') ? tmEl('tmTestInput').value.trim() : '';
      if (!txt || !out) return;
      out.hidden = false;
      out.innerHTML = 'Đang chạy thuật toán Compare text 1:1 (FrozenMemory) trên PS5…';
      try {
        const d = await tmPost('/api/tm/compare_test', { text: txt });
        out.innerHTML =
          `<div><span class="tm-badge-src ${d.hit ? 'vh' : ''}">${d.hit ? 'Khớp 1:1' : 'Không khớp'}</span>` +
          `Hồ sơ: <b>${tmEsc(d.pack_id || 'common_ui')}</b> (${tmFmtNum(d.pack_lines || 0)} câu) · ` +
          `Kiểu khớp: <b>${tmEsc(d.kind || '--')}</b> · Độ gần: <b>${Number(d.score || 0).toFixed(3)}</b> · ` +
          `Vị trí: <b>#${d.pos}</b> · Tốc độ PS5: <b>${Number(d.ms || 0).toFixed(3)} ms</b></div>` +
          `<div class="tm-test-vi">${tmEsc(d.vi || '(Không tìm thấy câu khớp trong gói Việt hóa đang nạp)')}</div>` +
          `<div style="font-size:12px;color:var(--text-dim);">Khóa chuẩn hóa OCR: <code>${tmEsc(d.query_key || d.key || '')}</code>` +
          (d.matched_key ? ` → Khớp khóa: <code>${tmEsc(d.matched_key)}</code>` : '') + `</div>`;
      } catch (err) {
        out.innerHTML = `<span style="color:var(--danger)">Lỗi Compare text: ${tmEsc(err.message || err)}</span>`;
      }
    });
  }
  if (tmEl('tmBtnCmpSuite')) {
    tmEl('tmBtnCmpSuite').addEventListener('click', async () => {
      const out = tmEl('tmTestOut');
      if (!out) return;
      out.hidden = false;
      out.innerHTML = 'Đang chạy bộ kiểm tra TranslationMemoryChecks và benchmark 400 câu trên CPU PS5…';
      try {
        const d = await tmPost('/api/tm/compare_test', { suite: true });
        const casesHtml = (d.cases || []).map(c =>
          `<div style="display:flex;gap:8px;align-items:baseline;">` +
          `<span class="tm-badge-src ${c.ok ? 'ok' : ''}" style="min-width:36px;text-align:center;">${c.ok ? 'Đạt' : 'Lỗi'}</span>` +
          `<span><b>${tmEsc(c.name)}</b>: <span style="color:var(--text-sec)">${tmEsc(c.info || '')}</span></span></div>`
        ).join('');
        out.innerHTML =
          `<div><span class="tm-badge-src ok">${d.passed}/${d.total} bài đạt</span>` +
          (d.bench_queries ? `Benchmark thực tế trên <b>${tmFmtNum(d.pack_lines)}</b> câu (${tmEsc(d.pack_id)}): ` +
            `<b>${d.bench_hits}/${d.bench_queries}</b> câu khớp · Trung bình <b>${Number((d.avg_ms || 0) * 1000).toFixed(1)} µs/câu</b> (${Number(d.avg_ms || 0).toFixed(4)} ms)` : '') +
          `</div><div style="margin-top:10px;display:grid;gap:6px;font-size:12px;">${casesHtml}</div>`;
      } catch (err) {
        out.innerHTML = `<span style="color:var(--danger)">Lỗi chạy bài kiểm tra: ${tmEsc(err.message || err)}</span>`;
      }
    });
  }
  const doSpeak = async (voiceOverride) => {
    const text = tmEl('tmSpeakText').value.trim();
    if (!text) return;
    try {
      const payload = voiceOverride ? { text: text, voice: voiceOverride } : { text: text };
      const d = await tmPost('/api/tm/speak', payload);
      if (!d.ok) throw new Error(d.msg || '');
      showToast(t('Đang đọc thử giọng'));
    } catch (e) {
      showToast(t('Không đọc thử được') + (e.message ? ': ' + e.message : ''), false);
    }
  };
  tmEl('tmSpeak').addEventListener('click', () => doSpeak(''));
  if (tmEl('tmSpeakTest')) tmEl('tmSpeakTest').addEventListener('click', () => doSpeak(''));
  if (tmEl('tmStop')) tmEl('tmStop').addEventListener('click', async () => {
    try { await tmPost('/api/tm/stop', {}); showToast(t('Đã dừng đọc')); } catch (e) {}
  });
  if (tmEl('tmSpeedPills')) {
    tmEl('tmSpeedPills').addEventListener('click', e => {
      const btn = e.target.closest('[data-spd]');
      if (!btn) return;
      tmEl('tmSpeed').value = btn.dataset.spd;
      tmCfgChanged();
    });
  }
  if (tmEl('tmModelTabs')) {
    tmEl('tmModelTabs').addEventListener('click', e => {
      const btn = e.target.closest('[data-m]');
      if (!btn) return;
      tm.modelFilter = btn.dataset.m;
      tmRenderVoices();
    });
  }
  /* Master On/Off Narration & Translation Engine Mode (saves 100% CPU/RAM when off) */
  const svcIds = ['tmSvcMain', 'tmSvcTranslate', 'tmSvcOverview'];
  const syncSvcUi = (d) => {
    const on = !!(d && (d.mode !== false));
    const run = !!(d && d.running);
    svcIds.forEach(id => { if (tmEl(id)) tmEl(id).checked = on; });
    const msg = on
      ? (run ? 'Đang hoạt động — tiến trình dịch & thuyết minh sẵn sàng.' : 'Đang khởi động tiến trình engine (~2 giây)…')
      : 'Đã tắt hoàn toàn tiến trình engine (giải phóng 100% CPU/RAM cho game).';
    if (tmEl('tmSvcStatus')) tmEl('tmSvcStatus').textContent = msg;
    if (tmEl('tmSvcStatusTr')) tmEl('tmSvcStatusTr').textContent = msg;
    if (tmEl('tmSvcStatusOv')) tmEl('tmSvcStatusOv').textContent = msg;
  };
  const pollSvc = async () => {
    try { syncSvcUi(await (await fetch('/api/tm/service', { cache: 'no-store' })).json()); } catch (e) {}
  };
  pollSvc();
  svcIds.forEach(id => {
    const el = tmEl(id);
    if (!el) return;
    el.addEventListener('change', async () => {
      const want = el.checked;
      svcIds.forEach(k => { if (tmEl(k)) tmEl(k).checked = want; });
      try {
        await tmPost('/api/tm/service', { enabled: want });
        showToast(want ? t('Đang bật tiến trình engine (~2 giây)…') : t('Đã tắt tiến trình engine (0% CPU/RAM)'));
        syncSvcUi({ mode: want, running: false });
        setTimeout(() => { pollSvc(); tmPoll(true); }, 2200);
      } catch (e) {
        showToast(t('Không đổi được trạng thái dịch vụ'), false);
      }
    });
  });
  if (tmEl('tmVoiceFilter')) {
    tmEl('tmVoiceFilter').addEventListener('click', e => {
      const btn = e.target.closest('[data-g]');
      if (!btn) return;
      tm.voiceFilter = btn.dataset.g;
      tmEl('tmVoiceFilter').querySelectorAll('[data-g]').forEach(b => b.classList.toggle('on', b === btn));
      tmRenderVoices();
    });
  }
  if (tmEl('tmVoiceSearch')) tmEl('tmVoiceSearch').addEventListener('input', tmRenderVoices);
  if (tmEl('tmVoiceGrid')) {
    tmEl('tmVoiceGrid').addEventListener('click', e => {
      const pbtn = e.target.closest('[data-vplay]');
      if (pbtn) { e.stopPropagation(); doSpeak(pbtn.dataset.vplay); return; }
      const card = e.target.closest('[data-vid]');
      if (!card) return;
      tmEl('tmVoice').value = card.dataset.vid;
      tmRenderVoices();
      tmCfgChanged();
    });
  }
  tmEl('tmAdd').addEventListener('click', tmAdd);
  tmEl('tmSave').addEventListener('click', () => tmSave(false));
  tmEl('tmUndo').addEventListener('click', tmUndo);
  tmEl('tmTv').addEventListener('click', tmTv);
  tmEl('tmClearLog').addEventListener('click', async () => {
    try {
      const d = await tmPost('/api/tm/clearlog', {});
      if (!d.ok) throw new Error('');
      showToast(t('Đã xoá nhật ký'));
      tmPoll(true);
    } catch (e) {
      showToast(t('Chưa kết nối được dịch vụ thuyết minh'), false);
    }
  });
  if (tmEl('tmQuit')) tmEl('tmQuit').addEventListener('click', async () => {
    try {
      await tmPost('/api/tm/quit', {});
      tmStream(false);
      showToast(t('Đã đóng dịch vụ thuyết minh (giải phóng cổng 8390)'));
      setTimeout(() => tmPoll(true), 400);
    } catch (e) {
      showToast(t('Dịch vụ thuyết minh đã tắt'), false);
    }
  });
})();

/* ---- tinh trang + nhat ky ---- */
function tmStatLine(ok, label, detail) {
  const cls = ok === true ? 'ok' : ok === false ? 'bad' : '';
  return `<div><i class="${cls}"></i><b>${tmEsc(label)}</b><span>${tmEsc(detail || '')}</span></div>`;
}

function tmMs(v) { return v != null && !isNaN(+v) ? Number(v).toFixed(1) + ' ms' : '--'; }

function tmPaintStatus(s) {
  const el = tmEl('tmStat');
  if (!el) return;
  const cap = s.capture || {}, ocr = s.ocr || {}, tts = s.tts || {};
  const rows = [];
  if (s.hw) rows.push(tmStatLine(true, 'Phần cứng PS5', s.hw + (s.settings && s.settings.hz ? ' · Quét ' + s.settings.hz + ' Hz' : '')));
  rows.push(tmStatLine(!!cap.ok, t('Chụp hình game'), cap.status));
  rows.push(tmStatLine(!!ocr.ready, t('Nhận dạng chữ (OCR)'),
    (ocr.status ? ocr.status + ' · ' : '') + 'det ' + tmMs(ocr.det_ms) + ' · rec ' + tmMs(ocr.rec_ms)));
  rows.push(tmStatLine(!!tts.ready, t('Giọng đọc'), tts.status));
  rows.push(tmStatLine(null, 'Game',
    (s.title || t('Màn hình chính')) + ' · ' + t('Hồ sơ vùng') + ': ' + (s.profile || 'default')));
  if (s.editing) rows.push(tmStatLine(true, t('Đang chỉnh vùng trên TV'), ''));
  rows.push(tmStatLine(null, t('Phiên bản dịch vụ'), s.version || '--'));
  el.innerHTML = rows.join('');
}

function tmPaintDead() {
  const el = tmEl('tmStat');
  if (el) el.innerHTML = tmStatLine(false, t('Dịch vụ thuyết minh chưa chạy — bật công tắc tổng ở trên hoặc chép thư mục thuyetminh vào /data/'), TM_BASE);
  if (!tm.gotFrame) tmMsg(t('Tiến trình engine đang tắt hoặc chưa có khung hình game'));
}

function tmPaintLog(s) {
  const el = tmEl('tmLog');
  if (!el) return;
  const log = s.log || [];
  if (!log.length) {
    el.innerHTML = `<div class="cheat-note" style="background:none;padding:0">${t('Chưa có chữ nào được đọc.')}</div>`;
    return;
  }
  el.innerHTML = log.map(x => {
    const sr = tmServerRegion(x.region);
    const name = sr ? tmName(sr, x.region) : t('Vùng') + ' ' + ((+x.region || 0) + 1);
    const conf = x.conf != null ? ' · ' + Math.round(x.conf * 100) + '%' : '';
    const ecls = (x.engine === 'viethoa' || x.engine === 'common_ui') ? ' vh' : (x.engine === 'vi_ready' ? ' ok' : '');
    const eng = x.engine ? `<span class="tm-badge-src${ecls}">${tmEsc(x.engine)}</span>` : '';
    const srcDiff = (x.src && x.src !== x.text) ? `<div style="font-size:11px;color:var(--text-dim);margin-top:2px;">Gốc: ${tmEsc(x.src)}</div>` : '';
    return `<div><b>${tmEsc(name)}</b><span>${eng}${tmEsc(x.text)}${srcDiff}</span><small>${tmAgo(x.ago_ms)}${conf}</small></div>`;
  }).join('');
}

async function tmPoll(force) {
  const active = tmVisible() || trVisible();
  if ((!active && !force) || (tm.polling && !force)) return;
  tm.polling = true;
  try {
    const r = await fetch(TM_BASE + '/api/tm/state', { cache: 'no-store' });
    const s = await r.json();
    tm.state = s;
    const first = !tm.loaded;
    tm.loaded = true;
    tmTakeRegions(s, first || force === true && !tm.dirty);
    tmPaintCfg(s);
    tmPaintStatus(s);
    tmPaintLog(s);
    tmPaintLast();
    if (!tm.streaming && tmVisible()) tmStream(true);
  } catch (e) {
    tmPaintDead();
  } finally {
    tm.polling = false;
  }
}

/* Tab Dịch game chỉ tải danh sách 223 hồ sơ & trạng thái JSON (siêu nhẹ trên điện thoại);
   chỉ khi sang tab Thuyết minh mới bật luồng ảnh /frame.jpg. */
function trEnter() {
  tmStream(false);
  if (!tm.catalogGames) tmLoadProfiles();
  tmPoll(true);
}
function tmEnter() {
  if (!tm.catalogGames) tmLoadProfiles();
  tmStream(true);
  tmPoll(true);
}
function tmLeave() {
  tm.drag = null;
  tmStream(false);
}

window.psvhTabChanged = function (want) {
  if (want === 'tm') tmEnter();
  else if (want === 'translate') trEnter();
  else tmLeave();
};

document.addEventListener('visibilitychange', () => {
  if (document.hidden) tmStream(false);
  else if (tmVisible()) tmEnter();
  else if (trVisible()) trEnter();
});

setInterval(() => { if (tmVisible() || trVisible()) tmPoll(false); }, 1000);
tmRenderAll();
if (tmVisible()) tmEnter();
else if (trVisible()) trEnter();
else tmLoadProfiles();
</script>
</body>
</html>
)rawhtml";

// ---------------------------------------------------------------------------
// Socket helper: write all bytes
// ---------------------------------------------------------------------------
long psvh_cheat_call(const char* cmd, char* out, unsigned out_size);
long psvh_cheat_stream(const char* head, const char* first, unsigned first_len,
                       long src_fd, unsigned remaining, char* out,
                       unsigned out_size);

static void socket_send_all(long fd, const char* data, size_t len) {
    size_t total = 0;
    while (total < len) {
        long written = __syscall(SYS_write, fd, data + total, len - total);
        if (written <= 0) break;
        total += (size_t)written;
    }
}

/* PSVIETHOA: POST /api/cheat/upload?name=<TITLE>_<ver>.<json|shn|mc4> voi than
 * la nguyen file cheat. Ten duoc dich vu kiem lai lan nua. */
static void handle_cheat_upload(long cfd, const char* req, size_t total_read,
                                size_t body_off, int content_len) {
    static const char k_json_head[] =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n";
    char name[128] = {0};
    const char* q = strstr(req, "name=");
    const char* line_end = strstr(req, "\r\n");
    if (q && line_end && q < line_end) {
        q += 5;
        size_t i = 0;
        while (q < line_end && *q != ' ' && *q != '&' && i + 1 < sizeof(name)) {
            char ch = *q++;
            bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                      (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-';
            if (!ok) { i = 0; break; }
            name[i++] = ch;
        }
        name[i] = '\0';
    }
    if (!name[0] || content_len <= 0 || content_len > 4 * 1024 * 1024) {
        static const char bad[] =
            "{\"ok\":false,\"msg\":\"Tên file hoặc kích thước không hợp lệ\"}";
        socket_send_all(cfd, k_json_head, sizeof(k_json_head) - 1);
        socket_send_all(cfd, bad, sizeof(bad) - 1);
        return;
    }
    size_t have = total_read > body_off ? total_read - body_off : 0;
    if (have > (size_t)content_len) have = (size_t)content_len;

    char head[192];
    snprintf(head, sizeof(head), "CHTPUT %s %d\n", name, content_len);
    char reply[512];
    long n = psvh_cheat_stream(head, req + body_off, (unsigned)have, cfd,
                               (unsigned)((size_t)content_len - have),
                               reply, sizeof(reply));
    socket_send_all(cfd, k_json_head, sizeof(k_json_head) - 1);
    if (n > 0) {
        socket_send_all(cfd, reply, (size_t)n);
    } else {
        static const char dead[] =
            "{\"ok\":false,\"msg\":\"Không gọi được dịch vụ trong loader. "
            "Nạp lại file ELF.\"}";
        socket_send_all(cfd, dead, sizeof(dead) - 1);
    }
}

/* Stream large POST /api/tm/upload_viethoa (.tsv up to 8 MB) directly to tm_engine.elf (127.0.0.1:8390) */
static void handle_tm_upload_stream(long cfd, const char* req, size_t total_read,
                                    size_t body_off, int content_len) {
    if (content_len <= 0 || content_len > 8 * 1024 * 1024) {
        static const char bad[] =
            "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json; charset=utf-8\r\n"
            "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n"
            "{\"ok\":false,\"msg\":\"Kích thước file không hợp lệ (tối đa 8 MB)\"}";
        socket_send_all(cfd, bad, sizeof(bad) - 1);
        return;
    }
    long s = __syscall(SYS_socket, AF_INET, SOCK_STREAM, 0);
    if (s >= 0) {
        struct bsd_timeval tv = { 20, 0 };
        __syscall(SYS_setsockopt, s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        __syscall(SYS_setsockopt, s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        struct bsd_sockaddr_in a;
        memset(&a, 0, sizeof(a));
        a.sin_len = sizeof(a);
        a.sin_family = AF_INET;
        a.sin_port = (uint16_t)(((8390u & 0xFFu) << 8) | ((8390u >> 8) & 0xFFu));
        a.sin_addr = 0x0100007Fu;
        if (__syscall(SYS_connect, s, &a, sizeof(a)) == 0) {
            socket_send_all(s, req, total_read);
            size_t have = total_read > body_off ? total_read - body_off : 0;
            size_t rem = (size_t)content_len > have ? (size_t)content_len - have : 0;
            char* buf = (char*)malloc(16384);
            if (buf) {
                while (rem > 0) {
                    size_t chunk = rem > 16384 ? 16384 : rem;
                    long rn = __syscall(SYS_read, cfd, buf, chunk);
                    if (rn <= 0) break;
                    socket_send_all(s, buf, (size_t)rn);
                    rem -= (size_t)rn;
                }
                for (;;) {
                    long rn = __syscall(SYS_read, s, buf, 16384);
                    if (rn <= 0) break;
                    socket_send_all(cfd, buf, (size_t)rn);
                }
                free(buf);
            }
            __syscall(SYS_close, s);
            return;
        }
        __syscall(SYS_close, s);
    }
    static const char dead[] =
        "HTTP/1.1 503 Service Unavailable\r\nContent-Type: application/json; charset=utf-8\r\n"
        "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n"
        "{\"ok\":false,\"msg\":\"Dịch vụ thuyết minh đang tắt\"}";
    socket_send_all(cfd, dead, sizeof(dead) - 1);
}

static void resolve_ps5_lan_ip(const char* req, char* out_ip, size_t cap) {
    if (!out_ip || cap < 8) return;
    extern char g_psvh_live_ip[24];
    if (g_psvh_live_ip[0] && strcmp(g_psvh_live_ip, "127.0.0.1") != 0 &&
        strcmp(g_psvh_live_ip, "0.0.0.0") != 0) {
        snprintf(out_ip, cap, "%s", g_psvh_live_ip);
        return;
    }
    snprintf(out_ip, cap, "127.0.0.1");
    /* Fallback to HTTP Host: header if accessed over LAN */
    if (req) {
        const char* p = req;
        while (p && *p) {
            if (strncasecmp(p, "Host:", 5) == 0) {
                const char* h = p + 5;
                while (*h == ' ' || *h == '\t') h++;
                char host[64] = {0};
                size_t i = 0;
                while (*h && *h != '\r' && *h != '\n' && *h != ':' && i + 1 < sizeof(host)) {
                    host[i++] = *h++;
                }
                host[i] = '\0';
                if (host[0] && strcmp(host, "127.0.0.1") != 0 && strcasecmp(host, "localhost") != 0) {
                    snprintf(out_ip, cap, "%s", host);
                }
                break;
            }
            p = strchr(p, '\n');
            if (p) p++;
        }
    }
}

// ---------------------------------------------------------------------------
// Lightweight JSON helper routines
// ---------------------------------------------------------------------------
static void serialize_config_json(const OverlayConfig* cfg, char* out, size_t max_len) {
    if (!cfg || !out || max_len == 0) return;
    int len = snprintf(out, max_len,
        "{"
        "\"enabled\":%s,"
        "\"pos_v\":%d,"
        "\"pos_h\":%d,"
        "\"offset_x\":%.1f,"
        "\"offset_y\":%.1f,"
        "\"font_size\":%d,"
        "\"bar_height\":%.1f,"
        "\"layout\":%d,"
        "\"fan_auto\":%s,"
        "\"fan_target\":%d,"
        "\"cheat_menu\":%s,"
        "\"cheat_combo\":\"%s\","
        "\"cheat_hold_ms\":%d,"
        "\"language\":\"%s\","
        "\"lang\":\"%s\","
        "\"sys_lang\":%d,"
        "\"bg_visible\":%s,"
        "\"bg_color\":\"%s\","
        "\"bg_opacity\":%.2f,"
        "\"order\":[",
        cfg->enabled ? "true" : "false",
        cfg->position_vertical,
        cfg->position_horizontal,
        cfg->offset_x,
        cfg->offset_y,
        cfg->font_size,
        cfg->bar_height,
        cfg->hud_layout,
        cfg->fan_auto ? "true" : "false",
        cfg->fan_target,
        cfg->cheat_menu_enabled ? "true" : "false",
        cfg->cheat_combo,
        cfg->cheat_hold_ms,
        cfg->language[0] ? cfg->language : "auto",
        g_psvh_lang == PSVH_LANG_VI ? "vi" : "en",
        (int)g_bargs.psvh_sys_lang,
        cfg->bg_visible ? "true" : "false",
        cfg->bg_hex_color,
        cfg->bg_opacity
    );

    for (int i = 0; i < METRIC_COUNT; i++) {
        MetricType mt = (MetricType)cfg->order[i];
        if (mt < 0 || mt >= METRIC_COUNT) continue;
        len += snprintf(out + len, max_len - len, "%s\"%s\"", (i > 0) ? "," : "", metric_type_to_str(mt));
    }

    len += snprintf(out + len, max_len - len, "],\"metrics\":{");
    for (int i = 0; i < METRIC_COUNT; i++) {
        MetricType mt = (MetricType)i;
        len += snprintf(out + len, max_len - len,
            "%s\"%s\":{\"enabled\":%s,\"color\":\"%s\","
            "\"value_color\":\"%s\",\"value_auto\":%s}",
            (i > 0) ? "," : "",
            metric_type_to_str(mt),
            cfg->metrics[mt].enabled ? "true" : "false",
            cfg->metrics[mt].hex_color,
            cfg->metrics[mt].val_hex,
            cfg->metrics[mt].val_auto ? "true" : "false"
        );
    }
    len += snprintf(out + len, max_len - len, "}}");
}

static const char* json_find_key(const char* json, const char* key) {
    if (!json || !key) return nullptr;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t pat_len = strlen(pat);
    const char* p = json;
    while ((p = strstr(p, pat)) != nullptr) {
        const char* val = p + pat_len;
        while (*val == ' ' || *val == '\t' || *val == '\r' || *val == '\n') val++;
        if (*val == ':') {
            val++;
            while (*val == ' ' || *val == '\t' || *val == '\r' || *val == '\n') val++;
            return val;
        }
        // Not a JSON key (might be an array string element), continue search
        p += pat_len;
    }
    return nullptr;
}

static bool json_get_bool(const char* json, const char* key, bool def) {
    const char* p = json_find_key(json, key);
    if (!p) return def;
    if (strncmp(p, "true", 4) == 0 || *p == '1') return true;
    if (strncmp(p, "false", 5) == 0 || *p == '0') return false;
    return def;
}

static int json_get_int(const char* json, const char* key, int def) {
    const char* p = json_find_key(json, key);
    if (!p) return def;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return def;
    bool neg = false;
    if (*p == '-') { neg = true; p++; }
    int val = 0;
    while (*p >= '0' && *p <= '9') {
        val = val * 10 + (*p - '0');
        p++;
    }
    return neg ? -val : val;
}

static float json_get_float(const char* json, const char* key, float def) {
    const char* p = json_find_key(json, key);
    if (!p) return def;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return def;
    bool neg = false;
    if (*p == '-') { neg = true; p++; }
    float val = 0.0f;
    float fact = 1.0f;
    bool point = false;
    while (*p) {
        if (*p == '.') { point = true; p++; continue; }
        if (*p >= '0' && *p <= '9') {
            if (point) fact /= 10.0f;
            val = val * 10.0f + (float)(*p - '0');
            p++;
        } else {
            break;
        }
    }
    val *= fact;
    return neg ? -val : val;
}

static bool json_get_string(const char* json, const char* key, char* out, size_t max_len) {
    const char* p = json_find_key(json, key);
    if (!p || *p != '"') return false;
    p++; // Skip opening quote
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < max_len) {
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static void parse_config_json(const char* json, OverlayConfig* cfg) {
    if (!json || !cfg) return;

    cfg->enabled = json_get_bool(json, "enabled", cfg->enabled);
    cfg->position_vertical = json_get_int(json, "pos_v", cfg->position_vertical);
    cfg->position_horizontal = json_get_int(json, "pos_h", cfg->position_horizontal);
    cfg->offset_x = json_get_float(json, "offset_x", cfg->offset_x);
    cfg->offset_y = json_get_float(json, "offset_y", cfg->offset_y);

    int fs = json_get_int(json, "font_size", cfg->font_size);
    if (fs >= 10 && fs <= 48) cfg->font_size = fs;

    float bh = json_get_float(json, "bar_height", cfg->bar_height);
    if (bh >= 20.0f && bh <= 80.0f) cfg->bar_height = bh;

    {
        int lay = json_get_int(json, "layout", cfg->hud_layout);
        if (lay == 0 || lay == 1) cfg->hud_layout = lay;
    }
    cfg->fan_auto = json_get_bool(json, "fan_auto", cfg->fan_auto);
    {
        /* Chan trong khoang an toan: muc tieu quat hop le 50..91 C. */
        int v;
        v = json_get_int(json, "fan_target", cfg->fan_target);
        if (v >= 50 && v <= 91) cfg->fan_target = v;
    }
    cfg->cheat_menu_enabled = json_get_bool(json, "cheat_menu", cfg->cheat_menu_enabled);
    {
        char cb[64];
        if (json_get_string(json, "cheat_combo", cb, sizeof(cb)) && cb[0]) {
            /* Chi nhan combo ma doc duoc HET ten nut; mot ten la thi
             * psvh_pad_parse_combo tra 0, luc do giu gia tri cu chu khong
             * nhan mot combo thieu nut. */
            if (psvh_pad_parse_combo(cb) != 0) {
                strncpy(cfg->cheat_combo, cb, sizeof(cfg->cheat_combo) - 1);
                cfg->cheat_combo[sizeof(cfg->cheat_combo) - 1] = 0;
            }
        }
        int hm = json_get_int(json, "cheat_hold_ms", cfg->cheat_hold_ms);
        if (hm >= 0 && hm <= 5000) cfg->cheat_hold_ms = hm;
    }
    {
        char lg[8];
        if (json_get_string(json, "language", lg, sizeof(lg)) &&
            (!strcmp(lg, "auto") || !strcmp(lg, "vi") || !strcmp(lg, "en"))) {
            strncpy(cfg->language, lg, sizeof(cfg->language) - 1);
            cfg->language[sizeof(cfg->language) - 1] = 0;
        }
    }
    cfg->bg_visible = json_get_bool(json, "bg_visible", cfg->bg_visible);

    char hex[16];
    if (json_get_string(json, "bg_color", hex, sizeof(hex)) && hex[0] == '#' && strlen(hex) >= 7) {
        strncpy(cfg->bg_hex_color, hex, 7);
        cfg->bg_hex_color[7] = '\0';
        hex_to_rgb(cfg->bg_hex_color, &cfg->bg_r, &cfg->bg_g, &cfg->bg_b);
    }

    float op = json_get_float(json, "bg_opacity", cfg->bg_opacity);
    if (op >= 0.0f && op <= 1.0f) cfg->bg_opacity = op;

    // Parse order array: "order": ["fps", "cpu", ...]
    const char* o_ptr = json_find_key(json, "order");
    if (o_ptr && *o_ptr == '[') {
        o_ptr++;
        int idx = 0;
        bool seen[METRIC_COUNT] = {false};
        while (*o_ptr && *o_ptr != ']' && idx < METRIC_COUNT) {
            while (*o_ptr == ' ' || *o_ptr == '\t' || *o_ptr == ',' || *o_ptr == '\r' || *o_ptr == '\n') o_ptr++;
            if (*o_ptr == '"') {
                o_ptr++;
                char name[16] = {0};
                int ni = 0;
                while (*o_ptr && *o_ptr != '"' && ni < 15) {
                    name[ni++] = *o_ptr++;
                }
                if (*o_ptr == '"') o_ptr++;
                MetricType mt = str_to_metric_type(name);
                if (!seen[mt]) {
                    cfg->order[idx++] = (int)mt;
                    seen[mt] = true;
                }
            } else {
                break;
            }
        }
        for (int m = 0; m < METRIC_COUNT && idx < METRIC_COUNT; m++) {
            if (!seen[m]) {
                cfg->order[idx++] = m;
                seen[m] = true;
            }
        }
    }

    // Parse each metric from "metrics": { "fps": { "enabled": true, "color": "#..." }, ... }
    const char* m_root = json_find_key(json, "metrics");
    const char* search_in = m_root ? m_root : json;

    for (int i = 0; i < METRIC_COUNT; i++) {
        MetricType mt = (MetricType)i;
        const char* key_name = metric_type_to_str(mt);
        const char* m_ptr = json_find_key(search_in, key_name);
        if (m_ptr && *m_ptr == '{') {
            const char* end_obj = strchr(m_ptr, '}');
            if (end_obj) {
                // Copy metric sub-object into buffer
                char sub[256];
                size_t sub_len = (size_t)(end_obj - m_ptr + 1);
                if (sub_len < sizeof(sub)) {
                    memcpy(sub, m_ptr, sub_len);
                    sub[sub_len] = '\0';

                    cfg->metrics[mt].enabled = json_get_bool(sub, "enabled", cfg->metrics[mt].enabled);
                    LOG_INFO("Parsed metric [%s]: enabled=%d", key_name, cfg->metrics[mt].enabled ? 1 : 0);

                    char col[16];
                    if (json_get_string(sub, "color", col, sizeof(col)) && col[0] == '#' && strlen(col) >= 7) {
                        strncpy(cfg->metrics[mt].hex_color, col, 7);
                        cfg->metrics[mt].hex_color[7] = '\0';
                        hex_to_rgb(cfg->metrics[mt].hex_color, &cfg->metrics[mt].r, &cfg->metrics[mt].g, &cfg->metrics[mt].b);
                    }
                    if (json_get_string(sub, "value_color", col, sizeof(col)) && col[0] == '#' && strlen(col) >= 7) {
                        strncpy(cfg->metrics[mt].val_hex, col, 7);
                        cfg->metrics[mt].val_hex[7] = '\0';
                        hex_to_rgb(cfg->metrics[mt].val_hex, &cfg->metrics[mt].vr, &cfg->metrics[mt].vg, &cfg->metrics[mt].vb);
                    }
                    cfg->metrics[mt].val_auto = json_get_bool(sub, "value_auto", cfg->metrics[mt].val_auto);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// HTTP Request Dispatcher
// ---------------------------------------------------------------------------
static void handle_client_http(long client_fd, const char* req, size_t req_len) {
    (void)req_len;

    // Check request method and path
    if (strncmp(req, "GET / ", 6) == 0 || strncmp(req, "GET /index.html", 15) == 0) {
        char hdr[256];
        int hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/html; charset=utf-8\r\n"
            "Content-Length: %zu\r\n"
            "Connection: close\r\n\r\n",
            sizeof(s_html_page) - 1);
        socket_send_all(client_fd, hdr, hlen);
        socket_send_all(client_fd, s_html_page, sizeof(s_html_page) - 1);
        return;
    }

    if (strncmp(req, "GET /api/netinfo", 16) == 0) {
        char ip[32];
        resolve_ps5_lan_ip(req, ip, sizeof(ip));
        int port = g_actual_web_port > 0 ? g_actual_web_port : 8386;
        char body[256];
        int blen = snprintf(body, sizeof(body),
            "{\"ok\":true,\"ip\":\"%s\",\"port\":%d,\"url\":\"http://%s:%d/#translate\"}",
            ip, port, ip, port);
        char hdr[256];
        int hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\n"
            "Cache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\n"
            "Content-Length: %d\r\nConnection: close\r\n\r\n", blen);
        socket_send_all(client_fd, hdr, (size_t)hlen);
        socket_send_all(client_fd, body, (size_t)blen);
        return;
    }

    if (strncmp(req, "GET /api/qr.svg", 15) == 0) {
        char ip[32];
        resolve_ps5_lan_ip(req, ip, sizeof(ip));
        int port = g_actual_web_port > 0 ? g_actual_web_port : 8386;
        char url[96];
        snprintf(url, sizeof(url), "http://%s:%d/#translate", ip, port);
        char* svg = (char*)malloc(16384);
        if (!svg) return;
        size_t slen = psvh_qr_svg(url, svg, 16384);
        char hdr[256];
        int hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\nContent-Type: image/svg+xml; charset=utf-8\r\n"
            "Cache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\n"
            "Content-Length: %zu\r\nConnection: close\r\n\r\n", slen);
        socket_send_all(client_fd, hdr, (size_t)hlen);
        if (slen > 0) socket_send_all(client_fd, svg, slen);
        free(svg);
        return;
    }

    if (strncmp(req, "GET /api/config", 15) == 0) {
        char* json_buf = (char*)malloc(3072);
        if (!json_buf) return;
        serialize_config_json(&g_config, json_buf, 3072);
        size_t jlen = strlen(json_buf);

        char hdr[256];
        int hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/json; charset=utf-8\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Content-Length: %zu\r\n"
            "Connection: close\r\n\r\n",
            jlen);
        socket_send_all(client_fd, hdr, hlen);
        socket_send_all(client_fd, json_buf, jlen);
        free(json_buf);
        return;
    }

    if (strncmp(req, "POST /api/config", 16) == 0) {
        const char* body = strstr(req, "\r\n\r\n");
        if (body) {
            body += 4;
            OverlayConfig new_cfg = g_config;
            parse_config_json(body, &new_cfg);
            config_save(&new_cfg, PSVH_CONFIG_PATH);
            g_config = new_cfg;
            psvh_lang_refresh();
            g_config_changed = true;
            LOG_INFO("Config updated via HTTP Web Settings and marked dirty!");
        }

        const char resp[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n{\"status\":\"ok\"}";
        socket_send_all(client_fd, resp, sizeof(resp) - 1);
        return;
    }

    /* PSVIETHOA: nhiet do song + muc tieu quat, cho the "lam mat" tren trang. */
    if (strncmp(req, "GET /api/telemetry", 18) == 0) {
        extern volatile int g_psvh_cpu_temp;
        extern volatile int g_psvh_soc_temp;
        extern volatile int g_psvh_mem_used[2][3];
        extern volatile int g_psvh_mem_total[2][3];
        extern char g_psvh_model[64];
        extern volatile int g_psvh_ram_gb;
        extern volatile unsigned long long g_psvh_physmem;
        extern volatile int g_psvh_fan_pct;
        char body[640];
        int len = snprintf(body, sizeof(body),
            "{\"cpu_c\":%d,\"soc_c\":%d,\"fan_target\":%d,"
            "\"fan_system_target\":%d,\"fan_pct\":%d,"
            "\"mem\":{\"vm0_ram\":[%d,%d],\"vm0_vram\":[%d,%d],"
            "\"vm1_ram\":[%d,%d],\"vm1_vram\":[%d,%d]},"
            "\"model\":\"%s\",\"ram_gb\":%d,\"physmem\":%llu,"
            "\"pad_ok\":%s}",
            g_psvh_cpu_temp, g_psvh_soc_temp,
            psvh_fan_current_target(), psvh_fan_system_target(),
            (int)g_psvh_fan_pct,
            g_psvh_mem_used[0][1], g_psvh_mem_total[0][1],
            g_psvh_mem_used[0][2], g_psvh_mem_total[0][2],
            g_psvh_mem_used[1][1], g_psvh_mem_total[1][1],
            g_psvh_mem_used[1][2], g_psvh_mem_total[1][2],
            g_psvh_model, g_psvh_ram_gb,
            (unsigned long long)g_psvh_physmem,
            psvh_cheat_menu_pad_ok() ? "true" : "false");
        char head[192];
        int hlen = snprintf(head, sizeof(head),
            "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
            "Access-Control-Allow-Origin: *\r\nCache-Control: no-store\r\n"
            "Content-Length: %d\r\nConnection: close\r\n\r\n", len);
        socket_send_all(client_fd, head, hlen);
        socket_send_all(client_fd, body, len);
        return;
    }

    if (strncmp(req, "POST /api/reset", 15) == 0) {
        OverlayConfig new_cfg;
        config_set_defaults(&new_cfg);
        config_save(&new_cfg, PSVH_CONFIG_PATH);
        g_config = new_cfg;
        psvh_lang_refresh();
        g_config_changed = true;
        LOG_INFO("Config reset to defaults via HTTP Web Settings!");

        const char resp[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n{\"status\":\"ok\"}";
        socket_send_all(client_fd, resp, sizeof(resp) - 1);
        return;
    }

    // PSVIETHOA: bat/tat dich vu tm_engine.elf (tiet kiem CPU/RAM) qua loader (cong 8387).
    if (strstr(req, " /api/tm/service") != nullptr) {
        const char* body = strstr(req, "\r\n\r\n");
        if (body) body += 4;
        const bool is_post = strncmp(req, "POST ", 5) == 0;
        const char* cmd = "TMSTAT\n";
        if (is_post) {
            bool want = body ? json_get_bool(body, "enabled", true) : true;
            cmd = want ? "TMSTART\n" : "TMSTOP\n";
        }
        static char svcbuf[1024];
        long rn = psvh_cheat_call(cmd, svcbuf, sizeof(svcbuf));
        if (rn <= 0) snprintf(svcbuf, sizeof(svcbuf), "{\"ok\":false,\"mode\":false,\"running\":false}");
        char hdr[256];
        int hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\n"
            "Cache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\n"
            "Content-Length: %zu\r\nConnection: close\r\n\r\n", strlen(svcbuf));
        socket_send_all(client_fd, hdr, (size_t)hlen);
        socket_send_all(client_fd, svcbuf, strlen(svcbuf));
        return;
    }

    // PSVIETHOA: gop chung 1 cong 8386 — chuyen tiep /api/tm/*, /frame.jpg, /debug/*
    // sang tm_engine.elf noi bo (127.0.0.1:8390).
    if (strstr(req, " /api/tm/") != nullptr ||
        strstr(req, " /frame.jpg") != nullptr ||
        strstr(req, " /debug/") != nullptr) {
        long s = __syscall(SYS_socket, AF_INET, SOCK_STREAM, 0);
        if (s >= 0) {
            const bool long_op =
                (strstr(req, "translate_test") != nullptr ||
                 strstr(req, "compare_test") != nullptr ||
                 strstr(req, "apply_profile") != nullptr ||
                 strstr(req, "upload_vh") != nullptr);
            struct bsd_timeval tv = { long_op ? 22 : 4, 0 };
            __syscall(SYS_setsockopt, s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            __syscall(SYS_setsockopt, s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            struct bsd_sockaddr_in a;
            memset(&a, 0, sizeof(a));
            a.sin_len = sizeof(a);
            a.sin_family = AF_INET;
            a.sin_port = (uint16_t)(((8390u & 0xFFu) << 8) | ((8390u >> 8) & 0xFFu));
            a.sin_addr = 0x0100007Fu; /* 127.0.0.1 in network byte order */
            size_t total_fwd = 0;
            if (__syscall(SYS_connect, s, &a, sizeof(a)) == 0) {
                socket_send_all((int)s, req, req_len);
                char* pbuf = (char*)malloc(16384);
                if (pbuf) {
                    for (;;) {
                        long rn = __syscall(SYS_read, s, pbuf, 16384);
                        if (rn <= 0) break;
                        socket_send_all(client_fd, pbuf, (size_t)rn);
                        total_fwd += (size_t)rn;
                    }
                    free(pbuf);
                }
            }
            __syscall(SYS_close, s);
            if (total_fwd > 0) return;
        }
        static const char k_tm_dead[] =
            "HTTP/1.1 503 Service Unavailable\r\n"
            "Content-Type: application/json; charset=utf-8\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n\r\n"
            "{\"ok\":false,\"msg\":\"Dịch vụ thuyết minh đang tắt\"}";
        socket_send_all(client_fd, k_tm_dead, sizeof(k_tm_dead) - 1);
        return;
    }

    /* PSVIETHOA: /api/cheat/... chi la ONG DAN sang dich vu cheat trong tien
     * trinh loader (127.0.0.1:8387). Moi viec that — doc file cheat, ghi byte
     * vao bo nho game — xay ra ben do, vi ghi bo nho can kernel R/W ma payload
     * nay khong co.
     *
     * Chuyen tiep thay vi cho trang web goi thang cong 8387, de nguoi dung chi
     * mo mot cong, va de cong 8387 giu nguyen tinh chat chi-loopback. */
    if (strstr(req, " /api/cheat/") != nullptr) {
        const char* path = strstr(req, "/api/cheat/");
        const char* body = strstr(req, "\r\n\r\n");
        if (body) body += 4;

        char cmd[64] = {0};

        if (strncmp(path, "/api/cheat/state", 16) == 0) {
            snprintf(cmd, sizeof(cmd), "STATE\n");
        } else if (strncmp(path, "/api/cheat/alloff", 17) == 0) {
            snprintf(cmd, sizeof(cmd), "ALLOFF\n");
        } else if (strncmp(path, "/api/cheat/reload", 17) == 0) {
            snprintf(cmd, sizeof(cmd), "RELOAD\n");
        } else if (strncmp(path, "/api/cheat/files", 16) == 0) {
            snprintf(cmd, sizeof(cmd), "CHTLS\n");
        } else if (strncmp(path, "/api/cheat/toggle", 17) == 0) {
            int i = body ? json_get_int(body, "i", -1) : -1;
            snprintf(cmd, sizeof(cmd), "TOGGLE %d\n", i);
        } else if (strncmp(path, "/api/cheat/set", 14) == 0) {
            int i = body ? json_get_int(body, "i", -1) : -1;
            bool on = body ? json_get_bool(body, "on", false) : false;
            snprintf(cmd, sizeof(cmd), "SET %d %d\n", i, on ? 1 : 0);
        }

        static const char k_json_head[] =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/json\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n\r\n";

        if (!cmd[0]) {
            const char resp[] =
                "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
            socket_send_all(client_fd, resp, sizeof(resp) - 1);
            return;
        }

        /* Danh sach cheat co the dai; cap tu heap chu khong tu stack luong. */
        const size_t cap = 64 * 1024;
        char* buf = (char*)calloc(1, cap);
        if (!buf) {
            const char resp[] =
                "HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\n\r\n";
            socket_send_all(client_fd, resp, sizeof(resp) - 1);
            return;
        }

        long n = psvh_cheat_call(cmd, buf, (unsigned)cap);

        if (n <= 0) {
            /* Dich vu khong tra loi: noi thang ra la thieu no, chu khong de
             * trang web hien danh sach rong nhu the game khong co cheat. */
            static const char k_err[] =
                "{\"ok\":false,\"msg\":\"Không gọi được dịch vụ cheat trong "
                "loader. Nạp lại file ELF.\"}";
            socket_send_all(client_fd, k_json_head, sizeof(k_json_head) - 1);
            socket_send_all(client_fd, k_err, sizeof(k_err) - 1);
            free(buf);
            return;
        }

        socket_send_all(client_fd, k_json_head, sizeof(k_json_head) - 1);
        socket_send_all(client_fd, buf, (size_t)n);
        free(buf);
        return;
    }

    /* PSVIETHOA: chan DNS — cung la ong dan sang loader (lenh DNS*). */
    if (strstr(req, " /api/dns/") != nullptr) {
        static const char k_json_head[] =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/json\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n\r\n";
        static const char k_text_head[] =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/plain; charset=utf-8\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Cache-Control: no-store\r\n"
            "Connection: close\r\n\r\n";
        static const char k_dead[] =
            "{\"ok\":false,\"msg\":\"Không gọi được dịch vụ trong loader. "
            "Nạp lại file ELF.\"}";
        const size_t cap = 16 * 1024;
        char* buf = (char*)calloc(1, cap);
        if (!buf) return;

        if (strncmp(req, "GET /api/dns/status", 19) == 0) {
            long n = psvh_cheat_call("DNSSTAT\n", buf, (unsigned)cap);
            socket_send_all(client_fd, k_json_head, sizeof(k_json_head) - 1);
            if (n > 0) socket_send_all(client_fd, buf, (size_t)n);
            else socket_send_all(client_fd, k_dead, sizeof(k_dead) - 1);
        } else if (strncmp(req, "GET /api/dns/ini", 16) == 0) {
            long n = psvh_cheat_call("DNSGET\n", buf, (unsigned)cap);
            socket_send_all(client_fd, k_text_head, sizeof(k_text_head) - 1);
            if (n > 0) socket_send_all(client_fd, buf, (size_t)n);
        } else if (strncmp(req, "POST /api/dns/ini", 17) == 0) {
            const char* body = strstr(req, "\r\n\r\n");
            size_t blen = body ? (size_t)(req + req_len - (body + 4)) : 0;
            if (body) body += 4;
            char* cmd = (char*)calloc(1, blen + 64);
            long n = -1;
            if (cmd && body && blen > 0 && blen < 8000) {
                int h = snprintf(cmd, 64, "DNSPUT %u\n", (unsigned)blen);
                memcpy(cmd + h, body, blen);
                cmd[h + blen] = '\0';
                n = psvh_cheat_call(cmd, buf, (unsigned)cap);
            }
            free(cmd);
            socket_send_all(client_fd, k_json_head, sizeof(k_json_head) - 1);
            if (n > 0 && buf[0] == 'O') {
                static const char ok[] = "{\"ok\":true}";
                socket_send_all(client_fd, ok, sizeof(ok) - 1);
            } else if (n > 0) {
                static const char bad[] = "{\"ok\":false,\"msg\":\"Ghi dns.ini thất bại\"}";
                socket_send_all(client_fd, bad, sizeof(bad) - 1);
            } else {
                socket_send_all(client_fd, k_dead, sizeof(k_dead) - 1);
            }
        } else {
            const char resp[] = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
            socket_send_all(client_fd, resp, sizeof(resp) - 1);
        }
        free(buf);
        return;
    }

    if (strncmp(req, "POST /api/unload", 16) == 0) {
        const char resp[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n{\"status\":\"unloaded\"}";
        socket_send_all(client_fd, resp, sizeof(resp) - 1);
        __syscall(SYS_close, client_fd);
        LOG_INFO("Unload requested via Web UI. Setting g_should_unload = true...");
        g_should_unload = true;
        return;
    }

    if (strncmp(req, "GET /favicon.ico", 16) == 0) {
        const char resp[] = "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n";
        socket_send_all(client_fd, resp, sizeof(resp) - 1);
        return;
    }

    // Default 404
    const char resp[] = "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nNot Found\n";
    socket_send_all(client_fd, resp, sizeof(resp) - 1);
}

// ---------------------------------------------------------------------------
// Worker thread entry point
// ---------------------------------------------------------------------------
static void* web_server_worker(void* arg) {
    int requested_port = (int)(intptr_t)arg;
    LOG_INFO("Web server worker started. Attempting to bind port %d...", requested_port);

    int candidate_ports[] = { requested_port, 8386, 8585, 8282, 8989 };
    int num_candidates = sizeof(candidate_ports) / sizeof(candidate_ports[0]);
    int actual_port = 0;

    for (int i = 0; i < num_candidates; i++) {
        int try_port = candidate_ports[i];
        if (i > 0 && try_port == requested_port) continue;

        long s = __syscall(SYS_socket, AF_INET, SOCK_STREAM, 0);
        if (s < 0) {
            LOG_ERROR("Failed to create socket: %ld", s);
            return nullptr;
        }

        int opt = 1;
        __syscall(SYS_setsockopt, s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        struct bsd_sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_len = sizeof(addr);
        addr.sin_family = AF_INET;
        addr.sin_port = (uint16_t)(((try_port & 0xFF) << 8) | ((try_port >> 8) & 0xFF)); // htons
        addr.sin_addr = 0; // INADDR_ANY (0.0.0.0)

        long br = __syscall(SYS_bind, s, &addr, sizeof(addr));
        if (br == 0) {
            long lr = __syscall(SYS_listen, s, 10);
            if (lr == 0) {
                g_server_fd = s;
                actual_port = try_port;
                g_actual_web_port = try_port;
                LOG_INFO("Web Server listening on http://0.0.0.0:%d", actual_port);
                break;
            }
        } else {
            LOG_WARN("Port %d is busy/unavailable (code %ld). Trying next candidate...", try_port, br);
        }
        __syscall(SYS_close, s);
    }

    if (actual_port == 0 || g_server_fd < 0) {
        LOG_ERROR("Failed to bind web server to any port!");
        return nullptr;
    }
    g_web_running = true;
    const size_t kReqBufCap = 8192;
    char* req_buf = (char*)malloc(kReqBufCap);
    if (!req_buf) {
        LOG_ERROR("Failed to allocate web request buffer!");
        return nullptr;
    }

    while (g_web_running) {
        struct bsd_sockaddr_in client_addr;
        uint32_t client_len = sizeof(client_addr);
        long cfd = __syscall(SYS_accept, g_server_fd, &client_addr, &client_len);
        if (cfd < 0) {
            usleep(20000);
            continue;
        }

        // Set 3-second receive timeout on client socket
        struct bsd_timeval tv = { 3, 0 };
        __syscall(SYS_setsockopt, cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        size_t total_read = 0;
        int content_len = -1;
        const char* body_start = nullptr;

        while (total_read < kReqBufCap - 1) {
            long n = __syscall(SYS_read, cfd, req_buf + total_read, kReqBufCap - 1 - total_read);
            if (n <= 0) break;
            total_read += n;
            req_buf[total_read] = '\0';

            if (!body_start) {
                body_start = strstr(req_buf, "\r\n\r\n");
                if (body_start) {
                    body_start += 4;
                    // Find Content-Length case-insensitively
                    const char* p = req_buf;
                    while (p && p < body_start) {
                        if (strncasecmp(p, "Content-Length:", 15) == 0) {
                            p += 15;
                            while (*p == ' ' || *p == '\t') p++;
                            content_len = atoi(p);
                            break;
                        }
                        p = strchr(p, '\n');
                        if (p) p++;
                    }
                    if (content_len < 0) {
                        // No Content-Length (e.g. GET request)
                        content_len = 0;
                    }
                }
            }

            if (body_start && content_len >= 0) {
                size_t body_received = total_read - (size_t)(body_start - req_buf);
                if (body_received >= (size_t)content_len) {
                    break;
                }
            }
            /* PSVIETHOA: file cheat hoac file Viet Hoa .tsv tai ve co the toi vai MB —
             * chuyen thang sang dich vu ngay khi co phan header. */
            if (body_start && (strncmp(req_buf, "POST /api/cheat/upload", 22) == 0 ||
                               strncmp(req_buf, "POST /api/tm/upload_viethoa", 27) == 0)) {
                break;
            }
        }

        if (total_read > 0 && body_start &&
            strncmp(req_buf, "POST /api/cheat/upload", 22) == 0) {
            handle_cheat_upload(cfd, req_buf, total_read,
                                (size_t)(body_start - req_buf), content_len);
        } else if (total_read > 0 && body_start &&
                   strncmp(req_buf, "POST /api/tm/upload_viethoa", 27) == 0) {
            handle_tm_upload_stream(cfd, req_buf, total_read,
                                    (size_t)(body_start - req_buf), content_len);
        } else if (total_read > 0) {
            handle_client_http(cfd, req_buf, total_read);
        }

        __syscall(SYS_close, cfd);
    }

    free(req_buf);
    if (g_server_fd >= 0) {
        __syscall(SYS_close, g_server_fd);
        g_server_fd = -1;
    }
    LOG_INFO("Web Server worker terminated.");
    return nullptr;
}

// ---------------------------------------------------------------------------
// SceShellUI Audio Bridge (127.0.0.1:8391 -> libSceAudioOut inside SceShellUI)
// ---------------------------------------------------------------------------
static volatile bool g_audio_running = false;
static long g_audio_srv_fd = -1;
static void* g_audio_thread = nullptr;

static void* tm_audio_worker(void*) {
    typedef int (*fn_init_t)(void);
    typedef int (*fn_open_t)(int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t);
    typedef int (*fn_out_t)(int32_t, const void*);
    typedef int (*fn_vol_t)(int32_t, uint32_t, int32_t*);
    typedef int (*fn_close_t)(int32_t);
    typedef int (*fn_ps_t)(int32_t, void*);
    typedef int (*fn_fg_t)(int*);

    auto a_init  = (fn_init_t)g_bargs.sceAudioOutInit;
    auto a_open  = (fn_open_t)g_bargs.sceAudioOutOpen;
    auto a_out   = (fn_out_t)g_bargs.sceAudioOutOutput;
    auto a_vol   = (fn_vol_t)g_bargs.sceAudioOutSetVolume;
    auto a_close = (fn_close_t)g_bargs.sceAudioOutClose;
    auto a_ps    = (fn_ps_t)g_bargs.sceAudioOutGetPortState;
    auto get_fg  = (fn_fg_t)g_bargs.sceUserServiceGetForegroundUser;

    if (!a_open || !a_out) {
        LOG_WARN("tm_audio: thieu sceAudioOutOpen/Output trong SceShellUI");
        return nullptr;
    }
    if (a_init) a_init();

    long sfd = __syscall(SYS_socket, AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) return nullptr;
    int one = 1;
    __syscall(SYS_setsockopt, sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct bsd_sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = (uint16_t)(((8391u & 0xFFu) << 8) | ((8391u >> 8) & 0xFFu));
    addr.sin_addr = 0x0100007Fu; /* 127.0.0.1 */
    if (__syscall(SYS_bind, sfd, &addr, sizeof(addr)) != 0 ||
        __syscall(SYS_listen, sfd, 4) != 0) {
        __syscall(SYS_close, sfd);
        return nullptr;
    }
    g_audio_srv_fd = sfd;
    LOG_INFO("tm_audio: nghe 127.0.0.1:8391 trong SceShellUI");

    int32_t handle = -1;
    uint8_t* grain = (uint8_t*)malloc(4096);
    if (!grain) {
        __syscall(SYS_close, sfd);
        g_audio_srv_fd = -1;
        return nullptr;
    }

    while (g_audio_running) {
        struct bsd_sockaddr_in ca;
        uint32_t clen = sizeof(ca);
        long cfd = __syscall(SYS_accept, sfd, &ca, &clen);
        if (cfd < 0) {
            usleep(20000);
            continue;
        }
        if (handle < 0) {
            int fg_uid = -1;
            if (get_fg) {
                int r = get_fg(&fg_uid);
                if (r != 0 || fg_uid <= 0) fg_uid = -1;
            }
            /* Trong SceShellUI, cong SYSTEM (127) hoac MAIN (0) voi 0xFF/fg_uid luon phat ra HDMI. */
            const int32_t users[2] = {0xFF, fg_uid};
            const int32_t types[3] = {127, 0, 1};
            int32_t fb = -1;
            for (int ui = 0; ui < 2 && handle < 0; ui++) {
                if (users[ui] < 0) continue;
                for (int ti = 0; ti < 3 && handle < 0; ti++) {
                    int32_t h = a_open(users[ui], types[ti], 0, 1024, 48000, 1);
                    if (h < 0) continue;
                    uint16_t st[16] = {};
                    if (a_ps) a_ps(h, st);
                    LOG_INFO("tm_audio: SceShellUI open(u=0x%x,t=%d)->0x%x out=%u ch=%u",
                             (unsigned)users[ui], (int)types[ti], (unsigned)h,
                             (unsigned)st[0], (unsigned)st[1]);
                    if (st[0] != 0) {
                        handle = h;
                    } else if (fb < 0) {
                        fb = h;
                    } else if (a_close) {
                        a_close(h);
                    }
                }
            }
            if (handle < 0) handle = fb;
            else if (fb >= 0 && a_close) a_close(fb);
            if (handle >= 0 && a_vol) {
                int32_t vol[2] = {32768, 32768};
                a_vol(handle, 0x3, vol);
            }
        }

        if (handle >= 0) {
            size_t filled = 0;
            for (;;) {
                long n = __syscall(SYS_read, cfd, grain + filled, 4096 - filled);
                if (n <= 0) break;
                filled += (size_t)n;
                if (filled == 4096) {
                    a_out(handle, grain);
                    filled = 0;
                }
            }
            if (filled > 0) {
                memset(grain + filled, 0, 4096 - filled);
                a_out(handle, grain);
            }
            memset(grain, 0, 4096);
            a_out(handle, grain);
        }
        __syscall(SYS_close, cfd);
    }

    if (handle >= 0 && a_close) a_close(handle);
    free(grain);
    if (g_audio_srv_fd >= 0) {
        __syscall(SYS_close, g_audio_srv_fd);
        g_audio_srv_fd = -1;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
bool web_server_start(int port, uint64_t pthread_create_addr) {
    if (g_web_running) {
        LOG_WARN("Web Server is already running!");
        return true;
    }

    if (!pthread_create_addr) {
        LOG_ERROR("web_server_start: pthread_create_addr is null!");
        return false;
    }

    pthread_create_fn p_create = (pthread_create_fn)pthread_create_addr;
    int rc = p_create(&g_web_thread, nullptr, web_server_worker, (void*)(intptr_t)port);
    if (rc != 0) {
        LOG_ERROR("pthread_create failed for web server worker: %d", rc);
        return false;
    }

    g_audio_running = true;
    p_create(&g_audio_thread, nullptr, tm_audio_worker, nullptr);

    LOG_INFO("Web Server pthread created successfully (thread=%p)", g_web_thread);
    return true;
}

int web_server_get_port(void) {
    return g_actual_web_port > 0 ? g_actual_web_port : 8386;
}

void web_server_stop(void) {
    g_audio_running = false;
    if (g_audio_srv_fd >= 0) {
        __syscall(SYS_close, g_audio_srv_fd);
        g_audio_srv_fd = -1;
    }
    /* Dong luon tm_engine.elf (127.0.0.1:8390) khi go overlay de khoi chiem cong. */
    long s = __syscall(SYS_socket, AF_INET, SOCK_STREAM, 0);
    if (s >= 0) {
        struct bsd_timeval tv = { 1, 0 };
        __syscall(SYS_setsockopt, s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        __syscall(SYS_setsockopt, s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        struct bsd_sockaddr_in a;
        memset(&a, 0, sizeof(a));
        a.sin_len = sizeof(a);
        a.sin_family = AF_INET;
        a.sin_port = (uint16_t)(((8390u & 0xFFu) << 8) | ((8390u >> 8) & 0xFFu));
        a.sin_addr = 0x0100007Fu;
        if (__syscall(SYS_connect, s, &a, sizeof(a)) == 0) {
            static const char q[] = "POST /api/tm/quit HTTP/1.0\r\nContent-Length: 0\r\n\r\n";
            socket_send_all((int)s, q, sizeof(q) - 1);
        }
        __syscall(SYS_close, s);
    }
    g_web_running = false;
    if (g_server_fd >= 0) {
        __syscall(SYS_close, g_server_fd);
        g_server_fd = -1;
    }
}
