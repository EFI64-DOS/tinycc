// SPDX-License-Identifier: MIT
/* Resolve references after merging the selected archive members. */
static int edos_symbol(TCCState *s, ElfSym *sym, uint64_t *rva)
{
    if (sym->st_shndx == SHN_UNDEF) {
        const char *name = (char *)s->symtab->link->data + sym->st_name;
        fprintf(stderr, "tcc: undefined symbol '%s'\n", name);
        return -1;
    }
    if (sym->st_shndx >= s->nb_sections) return -1;
    Section *sec = s->sections[sym->st_shndx];
    if (!(sec->sh_flags & SHF_ALLOC) || sym->st_value > sec->data_offset) return -1;
    *rva = sec->sh_addr + sym->st_value;
    return 0;
}

static int compare_sites(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static int edos_output(TCCState *s, const char *path, unsigned stack)
{
    EdosExecHeader h = { .magic = EDOS_MAGIC, .version = EDOS_VERSION,
        .flags = EDOS_FLAG_SPLIT | EDOS_FLAG_PIE | EDOS_FLAG_NEEDS_FPU | EDOS_FLAG_CONSOLE | EDOS_FLAG_OS_API,
        .stack_size = stack };
    unsigned char *image = NULL;
    uint64_t *sites = NULL;
    EdosDynamic dyn={.magic=EDOS_DYN_MAGIC};
    EdosExport *exports=NULL;
    EdosImport *imports=NULL;
    int status = 1;
#define FAIL(msg) do { fprintf(stderr, "tcc: %s\n", msg); goto cleanup; } while (0)
    if (!skip_runtime && link_musl(s)) FAIL("could not link target musl");
    resolve_common_syms(s);
    ElfSym *symbols = (ElfSym *)s->symtab->data;
    int main_index = find_elf_sym(s->symtab, "main");
    if (!skip_runtime && (!main_index || ELFW(ST_TYPE)(symbols[main_index].st_info) != STT_FUNC))
        FAIL("missing main function");

    uint64_t span = 0;
    size_t capacity = 0;
    // Resolve all relocations after arranging RX, RW and zero-fill in order.
    for (int pass = 0; pass < 3; ++pass) {
        int bss = pass == 2;
        for (int i = 1; i < s->nb_sections; ++i) {
            Section *sec = s->sections[i];
            if (!(sec->sh_flags & SHF_ALLOC) || (sec->sh_type == SHT_NOBITS) != bss)
                continue;
            if (!bss && !!(sec->sh_flags & SHF_EXECINSTR) != (pass == 0)) continue;
            if ((!bss && sec->sh_type != SHT_PROGBITS) || (sec->sh_flags & SHF_TLS))
                FAIL("unsupported allocated section");
            uint64_t align = sec->sh_addralign;
            if (!align || align > 4096 || (align & (align - 1))) FAIL("bad section alignment");
            span = (span + align - 1) & -align;
            sec->sh_addr = span;
            if (span > EDOS_MAX_IMAGE || sec->data_offset > EDOS_MAX_IMAGE - span)
                FAIL("image too large");
            span += sec->data_offset;
            if (sec->reloc) capacity += sec->reloc->data_offset / sizeof(ElfW_Rel);
        }
        if (!pass) {
            span = (span + 4095) & ~4095ull;
            if (!span && shared_output) span=4096;
            h.reserved = span;
        }
        if (!bss) h.file_size = span;
    }
    h.mem_size = span;
    h.reloc_offset = sizeof(h) + h.file_size;
    image = tcc_mallocz(h.file_size);
    sites = tcc_malloc((capacity + 1) * sizeof(*sites));
    if (shared_output) {
        h.flags=EDOS_FLAG_LIBRARY|EDOS_FLAG_SPLIT|EDOS_FLAG_PIE|EDOS_FLAG_NEEDS_FPU;
    } else {
        uint64_t entry;
        int start=find_elf_sym(s->symtab,entry_name);
        if (!start || edos_symbol(s,symbols+start,&entry) || entry>=h.reserved)
            FAIL("invalid startup");
        h.entry_offset=entry;
    }
    if (shared_output || export_main) {
        unsigned count=s->symtab->data_offset/sizeof(ElfSym);
        exports=tcc_mallocz(count*sizeof *exports);
        for (unsigned i=1;i<count;i++) {
            ElfSym *sym=symbols+i;
            if (!sym->st_shndx || sym->st_shndx>=s->nb_sections ||
                ELFW(ST_BIND)(sym->st_info)==STB_LOCAL ||
                !(s->sections[sym->st_shndx]->sh_flags&SHF_ALLOC)) continue;
            const char *name=(char *)s->symtab->link->data+sym->st_name;
            if (!*name || *name=='$' || *name=='.' || *name=='?' ||
                !strcmp(name,"_etext") || !strcmp(name,"_edata") || !strcmp(name,"_end") ||
                !strncmp(name,"__start_",8) || !strncmp(name,"__stop_",7) ||
                !strncmp(name,"__preinit_array_",16) || !strncmp(name,"__init_array_",13) ||
                !strncmp(name,"__fini_array_",13)) continue;
            uint64_t rva;
            if (edos_symbol(s,sym,&rva) || rva>=span) continue;
            if (dyn.exports==16384 || strlen(name)>=128) FAIL("EDOS export limit");
            EdosExport *e=exports+dyn.exports++;
            strcpy(e->name,name);
            e->rva=rva;
        }
    }

    for (int i = 1; i < s->nb_sections; ++i) {
        Section *sec = s->sections[i];
        if (!(sec->sh_flags & SHF_ALLOC) || sec->sh_type == SHT_NOBITS) continue;
        if (sec->data_offset) memcpy(image + sec->sh_addr, sec->data, sec->data_offset);
        if (!sec->reloc) continue;
        ElfW_Rel *rel = (ElfW_Rel *)sec->reloc->data;
        for (size_t j = 0; j < sec->reloc->data_offset / sizeof(*rel); j++, rel++) {
            unsigned type = ELFW(R_TYPE)(rel->r_info);
            unsigned index = ELFW(R_SYM)(rel->r_info);
            uint64_t site = sec->sh_addr + rel->r_offset, target;
            if (type == R_X86_64_NONE) continue;
            if (index >= s->symtab->data_offset / sizeof(ElfSym) ||
                rel->r_offset > sec->data_offset ||
                sec->data_offset - rel->r_offset < (type == R_X86_64_64 ? 8 : 4))
                FAIL("invalid relocation");
            if (symbols[index].st_shndx==SHN_UNDEF) {
                const char *name=(char *)s->symtab->link->data+symbols[index].st_name;
                const char *lib=provider(name);
                if (lib) {
                    if (dyn.imports==65536) FAIL("EDOS import limit");
                    if (!(dyn.imports%64))
                        imports=tcc_realloc(imports,(dyn.imports+64)*sizeof *imports);
                    EdosImport *r=imports+dyn.imports++;
                    memset(r,0,sizeof *r);
                    r->site=site;
                    strcpy(r->library,lib);
                    strcpy(r->name,name);
                    if (type==R_X86_64_PC32 || type==R_X86_64_PLT32) {
                        r->type=EDOS_IMPORT_PC32;
                        r->addend=(int32_t)read32le(image+site);
                    } else if (type==R_X86_64_64) {
                        r->type=EDOS_IMPORT_ADDR64;
                        memcpy(&r->addend,image+site,8);
                    } else FAIL("unsupported dynamic relocation");
                    r->addend=(uint64_t)r->addend+rel->r_addend;
                    continue;
                }
            }
            if (edos_symbol(s, symbols + index, &target)) FAIL("cannot resolve relocation");
            target += rel->r_addend;
            if (type == R_X86_64_PC32 || type == R_X86_64_PLT32) {
                add32le(image + site, target - site);
            } else if (type == R_X86_64_64) {
                add64le(image + site, target);
                sites[h.reloc_count++] = site;
            } else {
                fprintf(stderr, "tcc: unsupported x86-64 relocation %u\n", type);
                goto cleanup;
            }
        }
    }
    qsort(sites, h.reloc_count, sizeof(*sites), compare_sites);
    if (shared_output || dyn.imports || dyn.exports) h.flags|=EDOS_FLAG_DYNAMIC;
    if (driver_output) {
        if (h.flags&EDOS_FLAG_DYNAMIC) FAIL("driver must be self-contained");
        h.flags=EDOS_FLAG_DRIVER|EDOS_FLAG_SPLIT|EDOS_FLAG_PIE;
        h.stack_size=0;
    }
    FILE *out = fopen(path, "wb");
    if (!out) FAIL("cannot open output");
    int ok = fwrite(&h, 1, sizeof(h), out) == sizeof(h) &&
             fwrite(image, 1, h.file_size, out) == h.file_size &&
             fwrite(sites, sizeof(*sites), h.reloc_count, out) == h.reloc_count;
    if (h.flags&EDOS_FLAG_DYNAMIC) {
        ok=ok && fwrite(&dyn,1,sizeof dyn,out)==sizeof dyn &&
           (!dyn.exports || fwrite(exports,sizeof *exports,dyn.exports,out)==dyn.exports) &&
           (!dyn.imports || fwrite(imports,sizeof *imports,dyn.imports,out)==dyn.imports);
    }
    if (fclose(out) || !ok) FAIL("output write failed");
    status = 0;
cleanup:
    tcc_free(imports);
    tcc_free(exports);
    tcc_free(image);
    tcc_free(sites);
    return status;
#undef FAIL
}
