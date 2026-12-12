"""Build Thuyet Minh PS5 payloads on Windows (no make, no WSL).

    python build.py capture          -> payload/capture/tm_capture.elf
    python build.py capture --send   -> also send it to the PS5 elfldr (9021)
    python build.py ocrtest --send   -> ONNX Runtime + OCR check on the PS5

ONNX Runtime comes from a static PS5 build (see tools/build_ort.md):
set ORT_SRC / ORT_BUILD if it is not in C:\tm_build.

Same recipe as psvh_overlay/build_overlay.py: compile each file with clang
for x86_64-sie-ps5 against the ps5-payload-sdk sysroot, then call ld.lld
directly (the clang driver chokes on the space in 'Program Files').
"""
from __future__ import annotations

import argparse
import os
import shutil
import socket
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
_default_sdk = Path(r"D:\ps5sdk") if Path(r"D:\ps5sdk").exists() else (HERE / "tools" / "ps5sdk" / "ps5-payload-sdk")
SDK = Path(os.environ.get("PS5_SDK", str(_default_sdk)))
SYS = SDK / "target"
LLVM_BIN = Path(os.environ.get("LLVM_BIN", r"C:\Program Files\LLVM\bin"))
PS5_HOST = os.environ.get("PS5_HOST", "192.168.100.249")
ORT_SRC = Path(os.environ.get("ORT_SRC", r"C:\tm_build\ort"))
ORT_BUILD = Path(os.environ.get("ORT_BUILD", r"C:\tm_build\ort_min"))
MBEDTLS_DIR = Path(os.environ.get("MBEDTLS_DIR", r"C:\tm_build\mbedtls"))
TM_DIR = HERE / "overlay" / "thuyetminh"

TARGETS = {
    "capture": {
        "dir": HERE / "payload" / "capture",
        "sources": ["main.c"],
        "out": "tm_capture.elf",
        "libs": ["-lkernel_sys"],
        "cxx": False,
    },
    "engine": {
        "dir": TM_DIR,
        "sources": ["tm_engine_main.cpp", "tm_service.cpp", "tm_translate.cpp",
                    "tm_ocr.cpp", "tm_capture.c", "tm_tts.cpp"],
        "objdir": HERE / "build" / "engine",
        "out": "tm_engine.elf",
        "libs": ["-lkernel_sys"],
        "cxx": True,
        "ort": True,
    },
    "ocrtest": {
        "dir": TM_DIR,
        "sources": ["test_ocr_main.cpp", "tm_ocr.cpp", "tm_capture.c"],
        "objdir": HERE / "build" / "ocrtest",
        "out": "tm_ocrtest.elf",
        "libs": ["-lkernel_sys"],
        "cxx": True,
        "ort": True,
    },
}


def ort_libs() -> list[str]:
    """Every static library of the ORT build (+ its deps) for --start-group."""
    skip = ("gtest", "gmock", "benchmark", "onnx_test", "custom_op")
    libs = sorted(ORT_BUILD.glob("*.a")) + sorted((ORT_BUILD / "_deps").rglob("*.a"))
    return [str(p) for p in libs if not any(s in p.name for s in skip)]

COMMON = ["--no-default-config", "-target", "x86_64-sie-ps5",
          "-fvisibility-nodllstorageclass=default",
          "-isysroot", str(SDK), "-isystem", str(SYS / "include"),
          "-fno-stack-protector", "-fno-plt", "-femulated-tls",
          "-fPIC", "-O2", "-Wall"]


def tool(name: str) -> str:
    p = LLVM_BIN / (name + ".exe")
    if p.exists():
        return str(p)
    found = shutil.which(name)
    if not found:
        raise SystemExit(f"missing tool: {name}")
    return found


def run(args, env=None):
    args = [str(a) for a in args]
    r = subprocess.run(args, env=env, capture_output=True, text=True,
                       encoding="utf-8", errors="replace")
    if r.stdout.strip():
        sys.stdout.write(r.stdout)
    if r.stderr.strip():
        sys.stderr.write(r.stderr)
    if r.returncode:
        raise SystemExit(f"failed ({r.returncode}): {Path(args[0]).name}")


def build(name: str) -> Path:
    t = TARGETS[name]
    env = dict(os.environ, SCE_PROSPERO_SDK_DIR=str(SDK) + os.sep)
    objdir = t.get("objdir", t["dir"] / "obj")
    objdir.mkdir(parents=True, exist_ok=True)
    objs = []
    for src in t["sources"]:
        src_p = t["dir"] / src
        obj = objdir / (src_p.stem + ".o")
        is_cxx = src_p.suffix in (".cpp", ".cc")
        cc = tool("clang++") if is_cxx else tool("clang")
        flags = list(COMMON)
        if is_cxx:
            # libc++ headers must come before the C headers (<cmath> include_next)
            i = flags.index("-isystem")
            del flags[i:i + 2]
            flags += ["-stdlib++-isystem", str(SYS / "include/c++/v1"), "-frtti",
                      "-fexceptions", "-std=gnu++20", "-march=znver2"]
        if t.get("ort"):
            flags += ["-I", str(ORT_SRC / "include/onnxruntime/core/session"),
                      "-I", str(MBEDTLS_DIR / "include")]
        run([cc, *flags, "-I", str(t["dir"]), "-c", src_p, "-o", obj], env)
        objs.append(obj)
    out = objdir / t["out"] if "objdir" in t else t["dir"] / t["out"]
    libs = []
    if t.get("ort"):
        mbed_a = MBEDTLS_DIR / "build_ps5" / "libmbedtls_ps5.a"
        extra_a = [str(mbed_a)] if mbed_a.exists() else []
        libs += ["--start-group", *ort_libs(), *extra_a, "--end-group"]
    libs += (["-lunwind", "-lc++abi", "-lc++"] if t["cxx"] else []) + \
        ["-lc", *t["libs"], "-lSceLibcInternal", "-lSceNet"]
    gc = ["--gc-sections", "--strip-all"] if t.get("ort") else []
    run([tool("ld.lld"), "-m", "elf_x86_64", "-pie", "-e", "_start",
         "-T", SDK / "ldscripts/elf_x86_64.x", "--eh-frame-hdr",
         "-z", "max-page-size=0x4000", "-mllvm", "-emulated-tls", *gc,
         "--hash-style=gnu", "-L", SYS / "lib", "-L", SYS / "user/homebrew/lib",
         "-o", out, SYS / "lib/crt1.o", *objs, *libs], env)
    data = out.read_bytes()
    if data[:4] != b"\x7fELF":
        raise SystemExit("output is not an ELF")
    print(f"OK {out} ({len(data)} bytes)")
    return out


def send(elf: Path, host: str, port: int = 9021):
    data = elf.read_bytes()
    with socket.create_connection((host, port), timeout=10) as s:
        s.sendall(data)
    print(f"sent {elf.name} ({len(data)} bytes) to {host}:{port}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("target", choices=sorted(TARGETS))
    ap.add_argument("--send", action="store_true")
    ap.add_argument("--host", default=PS5_HOST)
    a = ap.parse_args()
    elf = build(a.target)
    if a.send:
        send(elf, a.host)
