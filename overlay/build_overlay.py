# Build overlay PS5 (loader + payload tiem vao SceShellUI) tren Windows.
#
# Du an goc (smoxa/ps5-new-overlay) dung GNU make + wrapper bash prospero-*,
# ca hai deu khong chay o day. Hai cach de link deu KHONG dung duoc:
#   - `-fuse-ld=lld` : target x86_64-sie-ps5 khong nhan co nay.
#   - dat mot ban sao ld.lld ten `prospero-lld.exe` len PATH : lld chon che do
#     theo ten chuong trinh, doi ten la no thanh "generic driver" va tu choi.
# Nen o day bien dich tung file thanh .o roi goi THANG ld.lld, giong het
# cong thuc da chay duoc cua klogsrv_psviethoa/build.py va _osd/build.py.
#
# Co bien dich lay tu chinh wrapper D:/ps5sdk/bin/prospero-clang++.
# Voi clang >= 20 wrapper bo crt1.o va dat SCE_PROSPERO_SDK_DIR; clang o day
# la 22 nen lam y vay cho buoc bien dich, con luc link thi tu them crt1.o cho
# loader (payload dung -nostartfiles nen khong co).
#
# Payload duoc nhung vao loader bang .incbin. File .S goc tro vao duong dan
# tuong doi "bin/overlay_payload.elf", tuc phai chay compiler voi cwd nam
# trong cay nguon tai ve. Thay vi the, script sinh .S rieng o thu muc build
# cua minh voi duong dan tuyet doi, khong can cd vao thu muc clone.
# SPDX-License-Identifier: GPL-3.0-only
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
_default_sdk = Path(r'D:\ps5sdk') if Path(r'D:\ps5sdk').exists() else (HERE.parent / 'tools/ps5sdk/ps5-payload-sdk')
SDK = Path(os.environ.get('PS5_SDK', str(_default_sdk)))
SYS = SDK / 'target'
HBROOT = SYS / 'user/homebrew'
LLVM_BIN = Path(os.environ.get('LLVM_BIN', r'C:\Program Files\LLVM\bin'))


def tool(name):
    cand = LLVM_BIN / (name + '.exe')
    if cand.exists():
        return str(cand)
    path = shutil.which(name) or shutil.which(name + '.exe')
    if not path:
        raise SystemExit(f'Thieu tren PATH: {name}')
    return path


def run(args, env=None, quiet=False):
    args = [str(a) for a in args]
    if not quiet:
        print('  ' + Path(args[0]).name + ' ' + ' '.join(
            a for a in args[1:]
            if not a.startswith(('-I', '-L', '-isystem')))[:170], flush=True)
    # Nguon co chuoi tieng Viet UTF-8; clang in lai chung trong canh bao,
    # doc bang bang ma mac dinh cua Windows la vo.
    result = subprocess.run(args, env=env, capture_output=True, text=True,
                            encoding='utf-8', errors='replace')
    if result.returncode != 0:
        sys.stdout.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f'That bai (ma {result.returncode})')
    if result.stderr.strip():
        sys.stderr.write(result.stderr)
    return result


def sdk_env():
    env = dict(os.environ)
    env['SCE_PROSPERO_SDK_DIR'] = str(SDK) + os.sep
    return env


# Chi `-isysroot`, dung y nhu wrapper prospero-clang++. KHONG them
# `-isystem <sdk>/target/include`: lam vay la dat header C truoc libc++, ma
# libc++ <cmath> lai `#include_next <math.h>` roi dinh nghia lai isinf/isnan
# — sai thu tu la vo hang loat loi "no return statement in constexpr
# function" trong chinh header cua SDK.
COMPILE_COMMON = ['--no-default-config', '-target', 'x86_64-sie-ps5',
                  '-fvisibility-nodllstorageclass=default',
                  '-isysroot', SDK,
                  '-fno-stack-protector', '-fno-plt', '-femulated-tls',
                  '-fPIC', '-O2']


def link(output, objects, env, *, cxx, startfiles, extra_libs=()):
    libs = []
    if cxx:
        libs += ['-lunwind', '-lc++abi', '-lc++']
    libs += ['-lc', '-lkernel_sys', '-lSceLibcInternal', '-lSceNet']
    # SDK v0.50 khong con libm rieng (ham toan nam trong libc/SceLibcInternal).
    if (SYS / 'lib/libm.a').exists() or (SYS / 'lib/libm.so').exists():
        libs.append('-lm')
    libs += list(extra_libs)
    args = [tool('ld.lld'), '-m', 'elf_x86_64', '-pie', '-e', '_start',
            '-T', SDK / 'ldscripts/elf_x86_64.x', '--eh-frame-hdr',
            '-z', 'max-page-size=0x4000', '-mllvm', '-emulated-tls',
            '--hash-style=gnu', '-L', SYS / 'lib', '-L', HBROOT / 'lib',
            '-o', output]
    if startfiles:
        args.append(SYS / 'lib/crt1.o')
    args += objects + libs
    run(args, env=env)


def verify_elf(path):
    b = path.read_bytes()
    if b[:6] != b'\x7fELF\x02\x01':
        raise SystemExit(f'{path.name}: khong phai ELF64 LE')
    if struct.unpack_from('<H', b, 18)[0] != 62:
        raise SystemExit(f'{path.name}: khong phai x86-64')
    entry, phoff = struct.unpack_from('<QQ', b, 24)
    stride, count = struct.unpack_from('<HH', b, 54)
    loads = 0
    for i in range(count):
        typ, _fl, off, _va, _pa, fsz, msz, _al = struct.unpack_from(
            '<IIQQQQQQ', b, phoff + i * stride)
        if off + fsz > len(b):
            raise SystemExit(f'{path.name}: segment vuot qua file')
        if typ == 1:
            if fsz > msz:
                raise SystemExit(f'{path.name}: filesz > memsz')
            loads += 1
    if not loads:
        raise SystemExit(f'{path.name}: khong co PT_LOAD')
    return dict(file=path.name, size=len(b),
                sha256=hashlib.sha256(b).hexdigest(), entry=entry,
                program_headers=count, load_segments=loads)


def compile_all(sources, objdir, env, flags):
    objdir.mkdir(parents=True, exist_ok=True)
    jobs = []
    for index, source in enumerate(sources):
        obj = objdir / f'{index:02d}_{source.stem}.o'
        is_cxx = source.suffix in ('.cpp', '.cc', '.cxx')
        if source.suffix == '.S':
            args = [tool('clang')] + COMPILE_COMMON + ['-c', source, '-o', obj]
        else:
            args = [tool('clang++') if is_cxx else tool('clang')]
            args += COMPILE_COMMON
            if is_cxx:
                args += ['-stdlib++-isystem', SYS / 'include/c++/v1',
                         '-frtti', '-fexceptions']
            args += flags + ['-c', source, '-o', obj]
        jobs.append((args, obj))
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        list(pool.map(lambda j: run(j[0], env=env, quiet=True), jobs))
    return [obj for _args, obj in jobs]


def main():
    parser = argparse.ArgumentParser()
    default_src = HERE if (HERE / 'payload/main.cpp').is_file() else (HERE / '_ref/ps5-new-overlay')
    parser.add_argument('--src', default=str(default_src))
    parser.add_argument('--out', default=str(HERE.parent / 'build/overlay'))
    args = parser.parse_args()

    src = Path(args.src).resolve()
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    if not (src / 'payload/main.cpp').is_file():
        raise SystemExit(f'Khong thay nguon o {src}')
    env = sdk_env()

    payload_elf = out / 'overlay_payload.elf'
    loader_elf = out / 'psvh_overlay.elf'

    payload_sources = sorted((src / 'payload').glob('*.cpp'))
    payload_sources += [src / 'common/nid.c']

    print('==> Payload (chay ben trong SceShellUI)')
    payload_flags = ['-march=znver2', '-fPIE', '-Wall', '-Wno-unused-function',
                     '-Wno-deprecated', '-Wno-unused-command-line-argument',
                     '-I', str(src / 'payload'), '-I', str(src / 'common')]
    objects = compile_all(payload_sources, out / 'obj_payload', env,
                          payload_flags)
    link(payload_elf, objects, env, cxx=True, startfiles=False)
    payload_info = verify_elf(payload_elf)
    print(f'    {payload_info["size"]} byte  '
          f'sha256 {payload_info["sha256"][:16]}...')

    embed = out / 'embedded_payload.S'
    embed.write_text(
        '.section .rodata\n'
        '.global overlay_payload_start\n'
        '.type   overlay_payload_start, @object\n'
        '.align  16\n'
        'overlay_payload_start:\n'
        f'    .incbin "{payload_elf.as_posix()}"\n'
        'overlay_payload_end:\n\n'
        '.global overlay_payload_size\n'
        '.type   overlay_payload_size, @object\n'
        '.align  4\n'
        'overlay_payload_size:\n'
        '    .int overlay_payload_end - overlay_payload_start\n',
        encoding='utf-8')

    print('==> Loader (tim SceShellUI, nang quyen, ptrace, nhung payload)')
    loader_sources = sorted((src / 'loader').glob('*.c')) + [embed]
    loader_flags = ['-Wall', '-Wno-unused-function',
                    '-I', str(src / 'loader'), '-I', str(src / 'common')]
    objects = compile_all(loader_sources, out / 'obj_loader', env,
                          loader_flags)
    link(loader_elf, objects, env, cxx=False, startfiles=True)

    manifest = verify_elf(loader_elf)
    manifest.update(
        payload=payload_info, source=str(src),
        purpose='Overlay ve thang len game qua SceShellUI (PUI/Mono)',
        compiler=subprocess.check_output([tool('clang'), '--version'],
                                         text=True).splitlines()[0],
        console_runtime_verified=False)
    (out / 'BUILD.json').write_text(json.dumps(manifest, indent=2),
                                    encoding='utf-8')
    print(json.dumps(manifest, indent=2))
    print('OK', loader_elf)


if __name__ == '__main__':
    sys.exit(main())
