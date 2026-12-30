// SPDX-License-Identifier: MIT
/* Import AMD64 COFF objects into TinyCC's section and relocation tables.
 * The SDK stores its MS-ABI Newlib code in indexed COFF archives. */
#undef text_section
#undef data_section
#undef bss_section
typedef struct {
    Section *dest;
    uint64_t start;
    unsigned len;
} CoffPart;

static int coff_object(TCCState *s, const unsigned char *buf, size_t len)
{
    if (len < 20 || read16le((unsigned char *)buf) != 0x8664) return -1;
    unsigned char *p = (unsigned char *)buf;
    unsigned count = read16le(p + 2), table = read32le(p + 8), n = read32le(p + 12);
    if (read16le(p + 16) || 20 + count * 40 > len || table > len ||
        n > (len - table) / 18 || len - table - n * 18 < 4) return -1;
    const char *strings = (const char *)p + table + n * 18;
    size_t limit = len - table - n * 18;
    CoffPart *parts = tcc_mallocz((count + 1) * sizeof(*parts));
    int *map = tcc_mallocz((n + 1) * sizeof(*map));
    int result = -1;
    for (unsigned i = 1; i <= count; i++) {
        unsigned char *sh = p + 20 + (i - 1) * 40;
        unsigned flags = read32le(sh + 36), align = (flags >> 20) & 15;
        unsigned size = read32le(sh + 16), off = read32le(sh + 20);
        if (!(flags & 0xe0) || (flags & 0x02000800) ||
            !memcmp(sh, ".pdata", 6) || !memcmp(sh, ".xdata", 6)) continue;
        if (!memcmp(sh, ".tls", 4) || !memcmp(sh, ".CRT", 4) || align > 13 ||
            size > EDOS_MAX_IMAGE) goto done;
        Section *sec = flags & 0x80 ? s->bss_section :
                       flags & 0x20 ? s->text_section : s->data_section;
        if (sec->data_offset + size > EDOS_MAX_IMAGE) goto done;
        size_t start = section_add(sec, size, align ? 1u << (align - 1) : 16);
        parts[i] = (CoffPart){sec, start, size};
        if (size && !(flags & 0x80)) {
            if (off > len || size > len - off) goto done;
            memcpy(sec->data + start, p + off, size);
        }
    }
    for (unsigned i = 0; i < n;) {
        unsigned char *sym = p + table + i * 18;
        int section = (int16_t)read16le(sym + 12);
        unsigned idx = i, storage = sym[16], value = read32le(sym + 8);
        i += 1 + sym[17];
        if (i > n || section > (int)count) goto done;
        if (section < 0 || (section && !parts[section].dest)) continue;
        if (storage != 2 && storage != 3 && storage != 6) continue;
        char small[9] = {0};
        const char *name = small;
        if (read32le(sym)) memcpy(small, sym, 8);
        else {
            unsigned off = read32le(sym + 4);
            if (off >= limit || !memchr(strings + off, 0, limit - off)) goto done;
            name = strings + off;
        }
        int bind = storage == 2 ? STB_GLOBAL : STB_LOCAL;
        int type = (sym[14] & 32) ? STT_FUNC : STT_NOTYPE;
        int dest = SHN_UNDEF;
        unsigned size = 0;
        if (section) {
            if (value > parts[section].len) goto done;
            /* NASM emits untyped external labels. Accept main only when
             * it points inside an actual executable section. */
            if (storage == 2 && type == STT_NOTYPE && !strcmp(name,"main") &&
                parts[section].dest == s->text_section && value < parts[section].len)
                type = STT_FUNC;
            dest = parts[section].dest->sh_num;
            value += parts[section].start;
            if (storage == 2 && (read32le(p + 20 + (section-1)*40 + 36) & 0x1000))
                bind = STB_WEAK; /* duplicate COMDAT constants */
        } else if (value) {
            dest = SHN_COMMON;
            size = value;
            value = 16;
        }
        map[idx] = set_elf_sym(s->symtab, value, size, ELFW(ST_INFO)(bind, type), 0, dest, name);
    }
    for (unsigned i = 1; i <= count; i++) {
        if (!parts[i].dest) continue;
        unsigned char *sh = p + 20 + (i - 1) * 40;
        unsigned off = read32le(sh + 24), nr = read16le(sh + 32);
        if (off > len || nr > (len - off) / 10) goto done;
        for (unsigned j = 0; j < nr; j++) {
            unsigned char *r = p + off + j * 10;
            unsigned loc = read32le(r), idx = read32le(r + 4), kind = read16le(r + 8);
            if (idx >= n || !map[idx] || loc > parts[i].len ||
                parts[i].len - loc < (kind == 1 ? 8 : 4)) goto done;
            if (kind != 1 && (kind < 4 || kind > 9)) goto done;
            put_elf_reloca(s->symtab, parts[i].dest, parts[i].start + loc,
                           kind == 1 ? R_X86_64_64 : R_X86_64_PC32, map[idx],
                           kind == 1 ? 0 : -(int)kind);
        }
    }
    result = s->nb_errors ? -1 : 0;
done:
    tcc_free(map);
    tcc_free(parts);
    return result;
}

static int ar_member(const unsigned char *ar, size_t len, size_t off, size_t *size)
{
    if (off > len || len - off < 60 || memcmp(ar + off + 58, "`\n", 2)) return -1;
    char number[11] = {0};
    memcpy(number, ar + off + 48, 10);
    *size = strtoul(number, NULL, 10);
    return *size <= len - off - 60 ? 0 : -1;
}

/* GNU and COFF archives both put a big-endian symbol index first. */
static int coff_archive(TCCState *s, const unsigned char *ar, size_t len)
{
    size_t size;
    if (len < 72 || memcmp(ar, "!<arch>\n/ ", 10) || ar_member(ar, len, 8, &size) || size < 4)
        return -1;
    const unsigned char *index = ar + 68;
    unsigned n = get_be(index, 4);
    if (n > (size - 4) / 4) return -1;
    const char *name = (const char *)index + 4 + n * 4;
    const char *end = (const char *)index + size;
    int added = 0;
    for (unsigned i = 0; i < n; ++i) {
        const char *stop = memchr(name, 0, end - name);
        if (!stop) return -1;
        int k = find_elf_sym(s->symtab, name);
        name = stop + 1;
        if (!k || ((ElfSym *)s->symtab->data)[k].st_shndx != SHN_UNDEF) continue;
        size_t off = get_be(index + 4 + 4*i, 4), bytes;
        if (ar_member(ar, len, off, &bytes) || coff_object(s, ar + off + 60, bytes) ||
            ((ElfSym *)s->symtab->data)[k].st_shndx == SHN_UNDEF) return -1;
        added++;
    }
    return added;
}

static int link_musl(TCCState *s)
{
    /* The SDK compiles syscalls.c per application to honor its heap limit.
       Standalone TinyCC inputs use the embedded implementation instead. */
    int init = find_elf_sym(s->symtab, "efi64dos_init");
    if (!init || ((ElfSym *)s->symtab->data)[init].st_shndx == SHN_UNDEF) {
        if (coff_object(s, edos_startup, sizeof(edos_startup)-1)) return -1;
    }
    if (find_elf_sym(s->symtab, "setjmp") || find_elf_sym(s->symtab, "longjmp"))
        if (coff_object(s, edos_jumps, sizeof(edos_jumps)-1)) return -1;
    const char *roots[] = { "_start", "memcpy", "memset" };
    for (unsigned i = 0; i < sizeof(roots)/sizeof(*roots); i++)
        set_elf_sym(s->symtab, 0, 0, ELFW(ST_INFO)(STB_GLOBAL, STT_FUNC), 0, SHN_UNDEF, roots[i]);
    for (;;) {
        int a = coff_archive(s, edos_runtime, sizeof(edos_runtime)-1);
        if (a <= 0) return a;
    }
}
