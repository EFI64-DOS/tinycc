"""Embed the installed target headers and indexed COFF archives in both compilers."""
from pathlib import Path
import json
import subprocess
import sys

out, root, runtime, syscalls, sdk, llvm = map(Path, sys.argv[1:])
here = Path(__file__).resolve().parents[1]
libc = here.parent / 'newlib/upstream/newlib/libc'
flags = ['--target=x86_64-unknown-windows', '-ffreestanding', '-O2', '-mno-red-zone',
         '-mno-stack-arg-probe', '-fno-stack-protector', '-U_WIN32', '-U_WIN64',
         '-D__wchar_t=__newlib_wchar_t', '-D_POSIX_TIMERS=200809L',
         '-D_POSIX_MONOTONIC_CLOCK=200809L', '-I', sdk, '-I', root/'include']


def obj(src, *extra):
    path = out / (src.name + '.obj')
    subprocess.run([llvm/'clang', *flags, *extra, '-c', src, '-o', path], check=True)
    return path


if str(runtime) == 'source':
    runtime = out / 'runtime.lib'
    objects = [obj(here.parent/'newlib/src/sigaction.c'), obj(libc/'sys/efi64dos/crt0.S'), obj(libc/'sys/efi64dos/fcntl.S'), obj(libc/'sys/efi64dos/framebuffer.c'),
               obj(libc/'string/memcpy.c','-I',libc/'string'), obj(libc/'string/memset.c','-I',libc/'string'),
               obj(libc/'stdio/vfprintf.c', '-D_COMPILING_NEWLIB', '-D__sbprintf=__sbprintf_float')]
    subprocess.run([llvm/'llvm-lib', '-out:' + str(runtime), *objects], check=True)

files = {'jumps': obj(here/'src/setjmp.S'), 'startup': obj(syscalls, '-DEFI64DOS_HEAP_SIZE=16777216'), 'runtime': runtime}
for name in ('libc', 'libm'):
    files[name] = out / (name + '.a')
    subprocess.run([llvm/'llvm-objcopy', '--strip-debug', root/'lib'/(name+'.a'), files[name]], check=True)

headers = {}
for folder in (here/'upstream/include', root/'include', sdk, here/'include'):
    for h in folder.rglob('*.h'):
        headers[h.relative_to(folder).as_posix()] = h

with (out/'bundle.inc').open('w') as f:
    for name, path in files.items():
        print('static const unsigned char edos_' + name + '[] =', file=f)
        data = path.read_bytes()
        for off in range(0, len(data), 1024):
            print('"' + ''.join('\\x%02x' % b for b in data[off:off+1024]) + '"', file=f)
        print(';', file=f)
    print('static const char *edos_header(const char *name) {', file=f)
    for name, h in sorted(headers.items()):
        body = h.read_text(encoding='latin1')
        if name == 'float.h':
            body = body.replace('#if defined __i386__ || defined __x86_64__', '#if 0')
        print('if (!strcmp(name, "%s")) return %s;' % (name, json.dumps(body)), file=f)
    print('return NULL; }', file=f)
