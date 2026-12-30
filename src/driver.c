// SPDX-License-Identifier: MIT
#define ONE_SOURCE 1
#include <stddef.h>

#include "tcc.h"
#include "edos.h"

#include "bundle.inc"
#ifdef EDOS_GUEST
/* Debug paths and #pragma once only need a consistent local spelling. */
#define getcwd(buf, len) strcpy(buf, ".")
#define realpath(path, buf) tcc_strdup(path)
/* The CLI always terminates on a fatal error. Return through the
   musl startup frame, which releases descriptors and the entire heap. */
static _Noreturn void compiler_exit(int status)
{
    exit(status);
    __builtin_unreachable();
}
#define exit compiler_exit
#endif
static int driver_output;
static int skip_runtime, shared_output, static_only, export_main;
static const char *entry_name="_start";
static int edos_output(TCCState *, const char *, unsigned);
#include "libtcc.c"
#include "coff.c"
#include "archives.c"
#include "edos-link.c"

#ifdef EDOS_GUEST
static void diagnostic(void *opaque, const char *message)
{
    puts(message);
}
#endif

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "-ar")) {
        int first = argc > 2 && !strcmp(argv[2], "rcs") ? 3 : 2;
        if (argc < first + 2) { puts("tcc -ar [rcs] libname.a file.o ..."); return 1; }
        return make_archive(argv[first], argc - first - 1, argv + first + 1);
    }
    int obj = 0;
    for (int i = 1; i < argc; ++i) if (!strcmp(argv[i], "-c")) obj = 1;
    const char *output = NULL;
    unsigned long stack = 0;
    int inputs = 0, result = 1;
    TCCState *s = tcc_new();
#ifdef EDOS_GUEST
    tcc_set_error_func(s, NULL, diagnostic);
#endif
    s->nostdlib = s->nostdinc = s->nostdlib_paths = s->static_link = 1;
    s->unwind_tables = 0;
    tcc_add_sysinclude_path(s, "@edos");
#ifdef EDOS_GUEST
    tcc_add_sysinclude_path(s, "/usr/local/include");
    tcc_add_sysinclude_path(s, "/usr/include");
#endif
    tcc_set_output_type(s, obj ? TCC_OUTPUT_OBJ : TCC_OUTPUT_EXE);
    s->filetype = AFF_TYPE_C; /* DOS accepts both .c and .C */
    for (int i = 1; i < argc; i++) {
        char *arg = argv[i];
        if (!strcmp(arg, "--version")) {
            puts("TinyCC " TCC_VERSION " (x86_64-efi64dos, EDOS v1)");
            result = 0;
            goto done;
        } else if (!strcmp(arg, "-kd")) {
            driver_output=skip_runtime=static_only=1;
        } else if (!strcmp(arg, "-shared")) {
            if (obj) goto usage;
            shared_output=skip_runtime=1;
        } else if (!strcmp(arg, "-rdynamic")) {
            export_main=1;
        } else if (!strcmp(arg,"-e") && i+1<argc) {
            entry_name=argv[++i];
        } else if (!strcmp(arg,"-u") && i+1<argc) {
            const char *name=argv[++i];
            if (!find_elf_sym(s->symtab,name))
                set_elf_sym(s->symtab,0,0,ELFW(ST_INFO)(STB_GLOBAL,STT_NOTYPE),0,SHN_UNDEF,name);
        } else if (!strcmp(arg, "-nostdlib")) {
            skip_runtime=1;
        } else if (!strcmp(arg, "--target=x86_64-efi64dos")) {
            continue;
        } else if (!strcmp(arg, "-o") && i + 1 < argc) {
            output = argv[++i];
        } else if (!strcmp(arg, "--stack") && i + 1 < argc) {
            char *end;
            stack = strtoul(argv[++i], &end, 10);
            if (*end || end == argv[i] || stack > EDOS_MAX_STACK || (stack && stack < 65536))
                goto usage;
        } else if (arg[0] == '-' && (arg[1] == 'I' || arg[1] == 'D' || arg[1] == 'U') && arg[2]) {
            if (arg[1] == 'I') {
                tcc_add_include_path(s, arg + 2);
            } else if (arg[1] == 'U') {
                tcc_undefine_symbol(s, arg + 2);
            } else {
                char *key = tcc_strdup(arg + 2);
                char *value = strchr(key, '=');
                if (value) *value++ = 0;
                tcc_define_symbol(s, key, value);
                tcc_free(key);
            }
        } else if (!strcmp(arg,"-static")) {
            static_only=1;
        } else if (!strcmp(arg, "-c") || !strcmp(arg,"-fPIC")) {
            continue;
        } else if (arg[0] == '-' && (arg[1] == 'L' || arg[1] == 'l')) {
            const char *value = arg + 2;
            if (!*value && ++i < argc) value = argv[i];
            if (!*value || obj) goto usage;
            if (arg[1] == 'L') tcc_add_library_path(s, value);
            else if (link_named(s, value)) {
                fprintf(stderr, "tcc: cannot link library %s\n", value);
                goto done;
            }
        } else if (*arg == '-') {
            goto usage;
        } else {
            if (link_input(s, arg)) {
                fprintf(stderr, "tcc: cannot compile or link %s\n", arg);
                goto done;
            }
            inputs++;
        }
    }
    if (inputs) {
        if (driver_output) {
            if (obj || shared_output || export_main) goto usage;
            entry_name="edos_driver";
            if (!output) output="a.kd";
        }
        s->edos_stack = stack;
        if (!output) output = obj ? "a.o" : shared_output ? "a.dynll" : "a.exe";
        result = tcc_output_file(s, output);
        goto done;
    }
usage:
    puts("tcc [--target=x86_64-efi64dos] [-c|-shared|-kd] [-rdynamic] [-Ldir] [-lname] [-Idir] [-Dname=value] [-Uname] [--stack bytes] source.c ... [-o a.exe]");
done:
    for (unsigned i=0;i<library_count;i++) tcc_free(libraries[i].exports);
    tcc_delete(s);
    return result;
}
