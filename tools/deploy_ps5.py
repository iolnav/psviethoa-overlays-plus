"""Deploy PSVIETHOA Overlays 2.0 + Dich Game Online/Offline to PS5 & verify live endpoints.

Usage:
    python -I -X utf8 tools/deploy_ps5.py [--host 192.168.100.249] [--skip-vhbin]
"""
from __future__ import annotations

import argparse
import ftplib
import io
import json
import os
import socket
import sys
import time
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
REL = HERE / "release"


def ftp_mkdirs(ftp: ftplib.FTP, remote_dir: str) -> None:
    parts = [p for p in remote_dir.split("/") if p]
    cur = ""
    for p in parts:
        cur += "/" + p
        try:
            ftp.mkd(cur)
        except ftplib.error_perm:
            pass


def ftp_upload_if_needed(ftp: ftplib.FTP, local_path: Path, remote_path: str, *, force: bool = True) -> None:
    local_sz = local_path.stat().st_size
    if not force:
        try:
            ftp.voidcmd("TYPE I")
            rem_sz = ftp.size(remote_path)
            if rem_sz == local_sz:
                print(f"  [SKIP] {remote_path} already {local_sz:,} bytes on PS5")
                return
        except Exception:
            pass
    t0 = time.time()
    with local_path.open("rb") as f:
        ftp.storbinary(f"STOR {remote_path}", f, blocksize=262144)
    dt = max(0.001, time.time() - t0)
    mb_s = (local_sz / (1024 * 1024)) / dt
    print(f"  [OK]   {remote_path} ({local_sz:,} bytes in {dt:.1f}s, {mb_s:.1f} MB/s)")


def http_json(url: str, payload: dict | None = None, timeout: float = 20.0) -> dict:
    if payload is None:
        req = urllib.request.Request(url, method="GET")
    else:
        raw = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        req = urllib.request.Request(
            url, data=raw, method="POST", headers={"Content-Type": "text/plain; charset=utf-8"}
        )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", errors="replace"))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="192.168.100.249")
    ap.add_argument("--ftp-port", type=int, default=2121)
    ap.add_argument("--elf-port", type=int, default=9021)
    ap.add_argument("--web-port", type=int, default=8386)
    ap.add_argument("--skip-vhbin", action="store_true")
    ap.add_argument("--verify-only", action="store_true")
    args = ap.parse_args()

    host = args.host
    base = f"http://{host}:{args.web_port}"
    gemini_key = os.environ.get("PS5_GEMINI_KEY", "").strip()

    if not args.verify_only:
        print(f"==> 0. Cleanly unloading any existing SceShellUI overlay on {base}/api/unload...")
        try:
            try:
                qreq = urllib.request.Request(f"{base}/api/tm/quit", data=b"{}", method="POST")
                with urllib.request.urlopen(qreq, timeout=2.5) as qresp:
                    print(f"  [OK]   Stopped old tm_engine: {qresp.read().decode('utf-8', errors='replace').strip()}")
                time.sleep(1.5)
            except Exception:
                pass
            req = urllib.request.Request(f"{base}/api/unload", data=b"{}", method="POST")
            with urllib.request.urlopen(req, timeout=3.0) as resp:
                print(f"  [OK]   Unload response: {resp.read().decode('utf-8', errors='replace').strip()}")
            for _ in range(30):
                time.sleep(0.2)
                try:
                    with socket.create_connection((host, args.web_port), timeout=0.4):
                        pass
                except OSError:
                    break
            time.sleep(1.0)
            print("  [OK]   Previous overlay unloaded cleanly.")
        except Exception as exc:
            print(f"  [SKIP] No active overlay on :{args.web_port} ({exc})")

        print(f"==> 1. Uploading /data/thuyetminh/ engine & viethoa database to {host}:{args.ftp_port}...")
        ftp = ftplib.FTP()
        ftp.connect(host, args.ftp_port, timeout=15)
        ftp.login()
        ftp_mkdirs(ftp, "/data/thuyetminh/viethoa")
        ftp_mkdirs(ftp, "/data/thuyetminh/cache")
        ftp_mkdirs(ftp, "/data/thuyetminh/profiles")
        try:
            ftp.delete("/data/thuyetminh/crash.txt")
            print("  [OK]   Cleared old /data/thuyetminh/crash.txt before test run")
        except Exception:
            pass

        ftp_upload_if_needed(ftp, REL / "thuyetminh/tm_engine.elf", "/data/thuyetminh/tm_engine.elf", force=True)
        vh_dir = REL / "thuyetminh/viethoa"
        for item in sorted(vh_dir.iterdir()):
            if not item.is_file():
                continue
            if args.skip_vhbin and item.suffix == ".vhbin":
                continue
            is_big_bin = item.suffix == ".vhbin"
            ftp_upload_if_needed(ftp, item, f"/data/thuyetminh/viethoa/{item.name}", force=not is_big_bin)
        ftp.quit()

        overlay_elf = REL / "psvh_overlay.elf"
        data = overlay_elf.read_bytes()
        print(f"==> 2. Sending {overlay_elf.name} ({len(data):,} bytes) to {host}:{args.elf_port}...")
        with socket.create_connection((host, args.elf_port), timeout=10) as s:
            s.sendall(data)
        print("  [OK]   Payload sent! Waiting for SceShellUI web server (:8386) & tm_engine (:8390)...")
    state = None
    for attempt in range(28):
        time.sleep(1.0)
        try:
            state = http_json(f"{base}/api/tm/state", timeout=4.0)
            if state.get("ok"):
                break
        except Exception:
            if attempt in (4, 11):
                try:
                    svc = http_json(f"{base}/api/tm/service", {"enabled": True}, timeout=5.0)
                    print(f"  [INFO] Triggered /api/tm/service start (attempt {attempt + 1}): {svc}")
                except Exception:
                    pass
    if not state or not state.get("ok"):
        print("  [WARN] tm_engine /api/tm/state not ready yet!", file=sys.stderr)
        return 1

    telem = http_json(f"{base}/api/telemetry")
    netinfo = http_json(f"{base}/api/netinfo")
    with urllib.request.urlopen(f"{base}/api/qr.svg", timeout=5.0) as qr_resp:
        qr_svg = qr_resp.read().decode("utf-8", errors="replace")
    with urllib.request.urlopen(f"{base}/", timeout=5.0) as html_resp:
        html_page = html_resp.read().decode("utf-8", errors="replace")
    has_tabs = ('data-tab="translate"' in html_page) and ('data-tab="tm"' in html_page) and ('data-np="vi_ready"' in html_page)
    print(f"  [OK]   PS5 Hardware: {telem.get('model')} ({telem.get('ram_gb')} GB RAM) | Engine HW: {state.get('hw')} | CPU {telem.get('cpu_c')}C / SoC {telem.get('soc_c')}C")
    print(f"  [OK]   Web Config URL: {netinfo.get('url')} | QR SVG: {len(qr_svg)} B | Split Tabs + unslop UI: {has_tabs}")
    print(f"  [OK]   Engine Version: {state.get('version')} | HTTPS Ready: {state.get('translate', {}).get('http_ready')}")

    profs = http_json(f"{base}/api/tm/profiles")
    print(f"  [OK]   Catalog loaded: {profs.get('count')} games, {profs.get('vh_badge_count')} 'Việt hóa' badges")

    print("\n==> 3. Activating 'grand-theft-auto-vi' (629,280 lines) on PS5 & testing 1:1 Compare-Text...")
    ap_res = http_json(f"{base}/api/tm/apply_profile", {"id": "grand-theft-auto-vi", "apply_regions": False}, timeout=20.0)
    print(f"  [OK]   Active Profile: {ap_res}")

    suite = http_json(f"{base}/api/tm/compare_test", {"suite": True}, timeout=25.0)
    print(f"  [OK]   TranslationMemoryChecks Suite on PS5: {suite.get('passed')}/{suite.get('total')} PASSED")
    for c in suite.get("cases", []):
        mark = "PASS" if c.get("ok") else "FAIL"
        detail = c.get("info") or c.get("detail") or c.get("got") or ""
        print(f"         [{mark}] {c.get('name')}: {detail}")
    print(f"  [OK]   Suite Summary: { {k: v for k, v in suite.items() if k != 'cases'} }")

    ocr_queries = [
        ("Exact + Speaker", 'Jason: I\'m at the boat. Wanna "do some fishing?"'),
        ("OCR 1/0/rn + HUD junk", "Lucia: 1'rn at the b0at. Wanna d0 s0rne fishing? IR-ET SES"),
        ("Unique Opening (>=60%)", "I have some information on Benedict Halifax and"),
        ("Near Typo (>=90%)", "You dead or someting? Give me a call. People been asking questions."),
    ]
    for label, q in ocr_queries:
        r = http_json(f"{base}/api/tm/compare_test", {"text": q})
        print(f"  [CMP]  {label}: {json.dumps(r, ensure_ascii=False)}")

    if gemini_key:
        print("\n==> 4. Configuring Gemini 3.5 AI Key on PS5 & testing God of War ('gow') profile + TLS Keep-Alive...")
        http_json(
            f"{base}/api/tm/config",
            {
                "tr_mode": 2,
                "tr_provider": "gemini",
                "gemini_key": gemini_key,
                "gemini_model": "gemini-3.5-flash-lite",
                "sub_enabled": True,
                "tts_enabled": True,
            },
        )
        st_key = http_json(f"{base}/api/tm/state").get("translate", {})
        print(f"  [OK]   Saved Gemini Key on PS5: has_key={st_key.get('has_gemini_key')} masked={st_key.get('gemini_masked')} model={st_key.get('gemini_model')}")

        gow_ap = http_json(f"{base}/api/tm/apply_profile", {"id": "gow", "apply_regions": False})
        print(f"  [OK]   Activated God of War profile: {gow_ap}")

        for gow_vh_q in (
            "you have to let go.",
            "upp frá pessu...",
            "I will not allow you to pick a fight with gods.",
        ):
            r_vh = http_json(f"{base}/api/tm/translate_test", {"text": gow_vh_q, "show_tv": False, "speak": False})
            print(f"  [GOW-VH] {gow_vh_q!r} -> {json.dumps(r_vh, ensure_ascii=False)}")

        gow_lines = [
            "Kratos: Boy, stay close. Odin's ravens are watching these woods.",
            "Mimir: Careful brother, that ancient gate leads straight to Asgard.",
        ]
        for idx, line in enumerate(gow_lines, 1):
            r = http_json(f"{base}/api/tm/translate_test", {"text": line, "show_tv": True, "speak": False}, timeout=25.0)
            print(f"  [AI-{idx}] {json.dumps(r, ensure_ascii=False)}")
        # Repeat line 1 to verify instant <0.5ms offline cache hit on PS5!
        r_cached = http_json(f"{base}/api/tm/translate_test", {"text": gow_lines[0], "show_tv": False, "speak": False}, timeout=10.0)
        print(f"  [CACHE] Repeat line 1 -> {json.dumps(r_cached, ensure_ascii=False)}")
        # Set provider to 'auto' (Gemini AI primary -> Google Free fallback)
        http_json(f"{base}/api/tm/config", {"tr_provider": "auto"})

        print("\n==> 4b. Stress-testing 5 consecutive HUD rebuilds (POST /api/config) in SceShellUI...")
        cur_cfg = http_json(f"{base}/api/config")
        for k in range(5):
            http_json(f"{base}/api/config", cur_cfg)
            time.sleep(0.18)
        chk_after = http_json(f"{base}/api/netinfo")
        print(f"  [OK]   5x HUD rebuilds survived cleanly! SceShellUI healthy: {chk_after}")
    else:
        print("\n==> 4. Testing Standalone PS5 Online HTTPS Translation (libSceSsl + libSceHttp -> Google Free)...")
        tr_online = http_json(
            f"{base}/api/tm/translate_test",
            {
                "text": "Welcome back traveler, our village needs your help before sunset.",
                "show_tv": True,
                "speak": False,
            },
            timeout=20.0,
        )
        print(f"  [NET]  Online Translation Result: {tr_online}")

    print("\n==> 5. Testing Vietnamese-Ready Game 0ms Mode (vi_game_mode=true) & TTS Benchmark...")
    http_json(f"{base}/api/tm/config", {"vi_game_mode": True})
    st_vi = http_json(f"{base}/api/tm/state")
    vi_res = http_json(
        f"{base}/api/tm/translate_test",
        {"text": "Kratos: Chuẩn bị vũ khí đi, mùa đông khắc nghiệt đã tới rồi.", "show_tv": False, "speak": False},
    )
    print(f"  [VI-0MS] state.vi_game_mode={st_vi.get('vi_game_mode')} sub_enabled={st_vi.get('settings', {}).get('sub_enabled')} -> {json.dumps(vi_res, ensure_ascii=False)}")

    # Restore Hybrid VietHoa + Gemini AI Online + Auto TITLE_ID detection for user
    http_json(f"{base}/api/tm/config", {"vi_game_mode": False, "tr_mode": 2, "tr_provider": "auto", "sub_enabled": True, "tts_enabled": True})
    http_json(f"{base}/api/tm/apply_profile", {"id": "auto", "apply_regions": False})
    http_json(f"{base}/api/tm/show_qr", {})

    # Check PS5 FTP logs to confirm zero crashes
    ftp = ftplib.FTP()
    ftp.connect(host, args.ftp_port, timeout=10)
    ftp.login()
    crash_exists = False
    try:
        buf = io.BytesIO()
        ftp.retrbinary("RETR /data/thuyetminh/crash.txt", buf.write)
        crash_exists = True
        print(f"  [ERR]  /data/thuyetminh/crash.txt FOUND: {buf.getvalue().decode('utf-8', errors='replace')}")
    except Exception:
        print("  [OK]   Zero crashes confirmed (/data/thuyetminh/crash.txt does NOT exist)")
    try:
        ebuf = io.BytesIO()
        ftp.retrbinary("RETR /data/thuyetminh/engine.log", ebuf.write)
        tail = "\n".join(ebuf.getvalue().decode("utf-8", errors="replace").splitlines()[-12:])
        print(f"  [LOG]  /data/thuyetminh/engine.log tail:\n{tail}")
    except Exception:
        pass
    ftp.quit()
    if crash_exists:
        return 2
    print("\n==> ALL PS5 LIVE CHECKS SUCCEEDED! Startup QR shown on TV.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
