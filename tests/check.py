"""Check EDOS output using the host compiler, without a VM."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
demo = Path(__file__).resolve().parents[1] / "examples" / "DEMO.C"
header = struct.Struct("<4sHHQQQQIIQQ")


def compile_image(*args, valid=True):
    result = subprocess.run([compiler, *args, "-o", "out.exe"], cwd=work,
                            capture_output=True, text=True)
    assert (result.returncode == 0) == valid, (args, result.stderr)
    if not valid:
        return result.stderr
    data = (work / "out.exe").read_bytes()
    magic, version, flags, entry, size, span, off, n, stack, base, pad = header.unpack_from(data)
    assert (magic, version, flags, base) == (b"EDOS", 1, 31, 0)
    assert entry < pad <= size and pad % 4096 == 0
    assert entry < size <= span and off == 64 + size
    assert len(data) == off + 8 * n
    sites = struct.unpack_from(f"<{n}Q", data, off)
    assert all(a + 8 <= b for a, b in zip(sites, sites[1:]))
    assert all(site + 8 <= size for site in sites)
    assert b"__imp_" not in data and b".dll" not in data.lower()
    return data[64:off], span, sites, stack


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    image, span, sites, stack = compile_image("--target=x86_64-efi64dos", demo)
    assert stack == 0 and span > len(image) and len(sites) > 1
    targets = [struct.unpack_from("<Q", image, site)[0] for site in sites]
    assert image.index(b"Hello from EDOS\0") in targets
    (work / "unit.c").write_text("int value(void) {return VALUE;}\n")
    (work / "main.c").write_text("int value(void); int main(void) {return value();}\n")
    _, _, sites, stack = compile_image("--stack", "131072", "-DVALUE=42", "unit.c", "main.c")
    assert stack == 131072 and sites
    assert "undefined symbol" in compile_image("main.c", valid=False)
    compile_image("--stack", "1", demo, valid=False)
    compile_image("--target=x86_64-windows", demo, valid=False)
    (work / "bad.c").write_text("int main( {\n")
    compile_image("bad.c", valid=False)
    def run(*args):
        subprocess.run([compiler, *args], check=True, cwd=work)

    run("-c", "-DVALUE=42", "unit.c", "-o", "unit.o")
    (work / "unused.c").write_text("extern int missing(void); int unused(void){return missing();}")
    run("-c", "unused.c", "-o", "unused.o")
    run("-ar", "rcs", "libvalue.a", "unused.o", "unit.o")
    assert (work / "unit.o").read_bytes().startswith(b"\x7fELF")
    assert (work / "libvalue.a").read_bytes().startswith(b"!<arch>\n")
    compile_image("main.c", "-L.", "-lvalue")
    compile_image("main.c", "libvalue.a")
    compile_image("main.c", "unit.o")
    compile_image("main.c", "-lmissing", valid=False)
    (work / "newlib.c").write_text("""
#include <stdio.h>
#include <math.h>
#include <stdint.h>
#include <setjmp.h>
#include <wchar.h>
#include <time.h>
#include <efi64dos.h>
int main(void) {
    struct timespec t;
    jmp_buf env;
    volatile double x = 9.0;
    if (!setjmp(env)) longjmp(env, 1);
    printf("%f %d %u",sqrt(x),clock_gettime(CLOCK_MONOTONIC,&t),fb_width());
    return wcslen(L"ABC") != 3;
}
""")
    compile_image("newlib.c", "-lm", "-lc")
