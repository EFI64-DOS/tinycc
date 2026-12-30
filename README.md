# TinyCC for EFI64-DOS

Both compilers emit x86-64 EDOS v1 programs. The host compiler runs on Apple Silicon. The guest compiler is itself a statically linked EDOS executable. Clang compiles the compiler to an x64 object and the host edos-tcc links that object directly into TCC.EXE. Neither compiler needs Windows import libraries to produce a program.

## Build on macOS

Keep the `tinycc`, `shared` and `system` repositories side by side. Run these commands from their parent directory with Apple Clang, CMake, Git, patch, Python 3 and Homebrew LLVM installed. Standalone builds use the installed musl SDK at `/usr/local/efi64dos-sdk`. Select a staged installation with `-DEFI64DOS_SDK_ROOT=/path/to/sdk`. The combined OS build uses the in-tree runtime.

```sh
cmake -S tinycc -B tinycc/build
cmake --build tinycc/build
ctest --test-dir tinycc/build --output-on-failure
tinycc/build/edos-tcc --target=x86_64-efi64dos tinycc/examples/DEMO.C -o DEMO.EXE
```

Copy the output onto an EFI64-DOS volume to run it. The host compiler targets EFI64-DOS exclusively. To include a host-built executable when creating a test image, pass `--app DEMO.EXE` to the workspace's `qemu/make_boot_disk.py` command.

## Compile inside EFI64-DOS

Follow the [system build instructions](https://github.com/EFI64-DOS/system#build) with `BUILD_BUNDLED_APPS=ON`. The `bootdisk` and `bootiso` targets include `TCC.EXE` and `DEMO.C`. On a writable C drive, run

```text
C:\> tcc demo.c -o demo.exe
C:\> demo.exe test
Hello from EDOS! argc=2, count=1, 2+3=5
```

To build the guest compiler separately against an installed SDK, run the following on macOS from the workspace directory.

```sh
cmake -S tinycc -B tinycc/build-sdk \
  -DCMAKE_TOOLCHAIN_FILE=/usr/local/efi64dos-sdk/lib/cmake/efi64dos/efi64dos-toolchain.cmake
cmake --build tinycc/build-sdk
```

When booting from a read-only CD, use a writable drive for the output. The compiler accepts one or more C sources and defaults to `a.exe`. Use `-Idir`, `-Dname=value` and `-Uname` before the affected inputs. Use `--stack 524288` to request a 512 KiB stack. Set zero for the kernel default of 256 KiB. Nonzero requests range from 64 KiB through 8 MiB.

## SDK linker

The combined SDK installs the host compiler as `bin/edos-tcc`. Its CMake toolchain invokes Clang for x64 COFF compilation and edos-tcc for final linking. SDK applications supply their own syscall object so the target's `EFI64DOS_HEAP_SIZE` definition takes effect. Install the SDK again after changing the embedded libraries.

## Target and runtime

The target defines `__EFI64DOS__` and `__EDOS__`. It uses the Microsoft x64 calling convention and LLP64 integer sizes. Write `int main(void)` or `int main(int argc, char **argv)` and return an exit code. Both compilers embed the musl port headers, the static runtime including math, and EFI64-DOS startup, framebuffer and syscall objects. No SDK directory is required on the guest disk. The linker selects archive members to resolve references. The musl heap grows on demand as the program allocates memory. Use `<efi64dos.h>` for graphics and key events.

The musl port supports fork, execve, pipes, signals and file I/O through EDOS syscalls. Native programs execute in Ring 3 with shared filesystem and console access. Only compile and run trusted inputs.

## Static libraries

Use the same commands on the Mac with `tinycc/build/edos-tcc` in place of `tcc`. For a function defined in `unit.c` and called from `main.c`, run

```text
tcc -c unit.c -o unit.o
tcc -ar rcs libunit.a unit.o
tcc main.c -L. -lunit -lm -o app.exe
```

You can also pass `libunit.a` directly after `main.c`. The driver searches archives in command order. The musl archive is searched automatically after user inputs. The `-ar` command creates or replaces an indexed archive from TinyCC ELF objects. With one source file, `tcc -c dir/unit.c` writes `unit.o` in the current directory. Use `-o` to override the output name.

For Make dependencies, use `tcc -c -MD -MP -MF unit.d -MT unit.o unit.c`.
`-MMD` skips system headers. `-MQ` quotes a Make target and `-MP` adds
empty rules for included headers. The default dependency file uses the
output basename with a .d suffix. Embedded SDK headers have no on-disk
prerequisite.

The linker accepts EDOS x86-64 ELF objects and indexed archives, plus AMD64 COFF objects and indexed COFF libraries built with the EFI64-DOS SDK calling convention. Ordinary Linux x86-64 objects use a different ABI. Windows DLL imports, thread-local storage, exception unwinding and constructor sections are unsupported. The COFF reader handles ADDR64 and REL32 through REL32_5 relocations. The compiler's embedded header overrides and setjmp assembly adapt musl to the x64 ABI.

## Native shared libraries

The host and guest TinyCC drivers accept `-shared` to build a native EDOS library. Without `-o`, shared output defaults to `a.dynll`. Library lookup prefers .dynll, then legacy .so and static .a files within each directory. Use `tcc -shared math.c -o /usr/lib64/libmathdemo.dynll` and `tcc main.c -lmathdemo -o /tmp/demo.exe`. On the host add `-L<directory>` for the build outputs, then copy the libraries into the guest. The driver prefers `.dynll` over `.a` in each search directory. Use `-static` before the library inputs to select archives only. A library exports its externally visible definitions and skips executable startup. Supply any dependencies explicitly. Use `-rdynamic` for a public symbol table in an executable.

See [the SDK guide](https://github.com/EFI64-DOS/system/blob/main/NATIVE_C.md#native-shared-libraries) for the CMake and runtime interfaces.

## Image format

[edos.h](https://github.com/EFI64-DOS/shared/blob/main/include/edos.h) defines the little-endian header. File bytes 0 through 63 hold the header. Byte 64 maps to RVA 0. The loader copies `file_size` bytes, then zeroes the tail up to `mem_size` (64 MiB maximum). The sorted array of 64-bit relocation RVAs starts at file offset `64 + file_size`. Each identifies an initialized 64-bit pointer to adjust by the load address minus `preferred_base`. The linker resolves local RIP-relative references at build time. Version 1 currently supports PIE images only.

The new `EDOS_FLAG_OS_API` bit selects musl startup. The kernel passes argc in RCX, argv in RDX and the same OsApi pointer as the SDK in R8. The entry RVA points to `_start`, which initializes musl, calls main, flushes streams and cleans up. Rebuild the kernel before running these images. The Ring 3 loader also requires `EDOS_FLAG_SPLIT` (bit 4). The 64-bit field at offset 0x38 holds the page-aligned end RVA of RX code. Data and BSS follow on separate writable pages with NX where supported. Rebuild older images, including TCC.EXE. The loader rejects unsplit images and obsolete ordinal tables with status −2.

For `EDOS_FLAG_DYNAMIC`, the relocation sites are followed by an `EDL1` header, an array of `EdosExport` records and an array of `EdosImport` records. The packed types in edos.h define the exact sizes. A library also sets `EDOS_FLAG_LIBRARY` and has no startup entry. An import names a library basename and symbol, and records the patch RVA and signed addend. ADDR64 writes symbol address plus addend. PC32 additionally subtracts the address of the patch site and requires a signed 32-bit result.

## Sources

CMake fetches [TinyCC 0.9.28rc](https://github.com/Tiny-C-Compiler/tinycc-mirror-repository/tree/ec246b34fea6d0ff5851f954194a9cfa392067ce) into the ignored upstream directory if missing. It applies [edos.patch](edos.patch) to a build-directory copy. See upstream COPYING and individual file notices for TinyCC's license terms.

## License

Original EFI64-DOS contributions use [GPL-2.0-only OR GPL-3.0-or-later](LICENSE), subject to the exceptions listed there.
