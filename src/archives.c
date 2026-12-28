// SPDX-License-Identifier: MIT
/* GNU ar symbol index. Use TinyCC's ELF reader for the objects produced by -c. */
static unsigned char *input_bytes(const char *path, size_t *size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    long len = fseek(fp, 0, SEEK_END) ? -1 : ftell(fp);
    rewind(fp);
    unsigned char *data = NULL;
    if (len > 0 && len <= EDOS_MAX_IMAGE) {
        data = tcc_malloc(len);
        if (fread(data, 1, len, fp) != (size_t)len) {
            tcc_free(data);
            data = NULL;
        }
    }
    fclose(fp);
    *size = len;
    return data;
}

// Import by soname. Keep only the export index, never a copy of the DSO code.
static struct {
    char name[64];
    unsigned count;
    EdosExport *exports;
} libraries[24];
static unsigned library_count;

static int link_shared(const char *path,const unsigned char *buf,size_t len)
{
    const EdosExecHeader *h=(const void *)buf;
    const char *name=tcc_basename(path);
    if (static_only || library_count==24 || strlen(name)>=64 || len<sizeof *h ||
        h->version!=EDOS_VERSION || !(h->flags&EDOS_FLAG_LIBRARY) ||
        !(h->flags&EDOS_FLAG_DYNAMIC) || h->reloc_offset>len) return -1;
    uint64_t off=h->reloc_offset+8ull*h->reloc_count;
    if (off+sizeof(EdosDynamic)>len) return -1;
    const EdosDynamic *d=(const void *)(buf+off);
    const EdosExport *e=(const void *)(d+1);
    if (d->magic!=EDOS_DYN_MAGIC || d->exports>16384 || d->imports>65536 ||
        off+sizeof *d+d->exports*sizeof *e+d->imports*sizeof(EdosImport)!=len) return -1;
    for (unsigned i=0;i<d->exports;i++)
        if (!memchr(e[i].name,0,sizeof e[i].name) || e[i].rva>=h->mem_size) return -1;
    unsigned k=library_count++;
    strcpy(libraries[k].name,name);
    libraries[k].count=d->exports;
    libraries[k].exports=tcc_malloc((d->exports+1)*sizeof *e);
    memcpy(libraries[k].exports,e,d->exports*sizeof *e);
    return 0;
}

static const char *provider(const char *name)
{
    for (unsigned i=0;i<library_count;i++)
        for (unsigned j=0;j<libraries[i].count;j++)
            if (!strcmp(name,libraries[i].exports[j].name)) return libraries[i].name;
    return NULL;
}

static int link_input(TCCState *s, const char *path)
{
    const char *ext = strrchr(path, '.');
    if (ext && !strcmp(ext, ".s"))
        return tcc_add_file_internal(s, path, AFF_TYPE_ASM | AFF_PRINT_ERROR);
    if (!ext || !strcmp(ext, ".c") || !strcmp(ext, ".C"))
        return tcc_add_file(s, path);
    size_t len;
    unsigned char *buf = input_bytes(path, &len);
    if (!buf) return -1;
    int result = -1;
    int elf = len >= 64 && !memcmp(buf, "\177ELF", 4);
    if (len>=4 && !memcmp(buf,"EDOS",4)) {
        result=link_shared(path,buf,len);
    } else if (len >= 76 && !memcmp(buf, "!<arch>\n/ ", 10)) {
        size_t first = get_be(buf + 72, 4);
        if (first <= len && len - first >= 64 && !memcmp(buf + first + 60, "\177ELF", 4))
            elf = 1;
        else {
            do result = coff_archive(s, buf, len); while (result > 0);
        }
    } else if (!elf) {
        result = coff_object(s, buf, len);
    }
    tcc_free(buf);
    if (elf) result = tcc_add_file_internal(s, path, AFF_TYPE_BIN | AFF_PRINT_ERROR);
    return result;
}

static int link_named(TCCState *s, const char *name)
{
    char path[1024];
    int count = s->nb_library_paths;
#ifdef EDOS_GUEST
    static const char *const defaults[] = {
        "/usr/local/lib64", "/usr/local/lib", "/usr/lib64", "/usr/lib"
    };
    count += sizeof defaults / sizeof defaults[0];
#endif
    for (int i = 0; i < count; ++i) {
        const char *dir;
#ifdef EDOS_GUEST
        if (i >= s->nb_library_paths) dir = defaults[i - s->nb_library_paths];
        else
#endif
            dir = s->library_paths[i];
        static const char *const suffixes[]={"dynll","so","a"};
        for (int kind=static_only ? 2 : 0; kind<3; ++kind) {
            int n=snprintf(path,sizeof(path),"%s/lib%s.%s",dir,name,suffixes[kind]);
            if (n<0 || n>=(int)sizeof(path)) continue;
            FILE *fp=fopen(path,"rb");
            if (!fp) continue;
            fclose(fp);
            return link_input(s,path);
        }
    }
    /* The bundled archives are searched to a fixed point at final link. */
    return !strcmp(name, "c") || !strcmp(name, "m") || !strcmp(name, "dl") ? 0 : -1;
}

static void append_be(CString *buf, unsigned value)
{
    for (int i = 24; i >= 0; i -= 8) cstr_ccat(buf, (value >> i) & 255);
}

static void member_header(CString *buf, const char *name, unsigned len)
{
    cstr_printf(buf, "%-16s%-12d%-6d%-6d%-8d%-10u`\n", name, 0, 0, 0, 644, len);
}

static int make_archive(const char *path, int count, char **objects)
{
    CString members = {0}, names = {0}, offsets = {0}, head = {0};
    int result = 1;
    for (int i = 0; i < count; ++i) {
        size_t len;
        unsigned char *data = input_bytes(objects[i], &len);
        if (!data) goto done;
        const char *base = tcc_basename(objects[i]);
        char name[17];
        snprintf(name, sizeof(name), "%.15s/", base);
        TCCState *unit = tcc_new();
        unit->nostdlib = 1;
        tcc_set_output_type(unit, TCC_OUTPUT_OBJ);
        if (len < 64 || memcmp(data, "\177ELF", 4) ||
            tcc_add_file_internal(unit, objects[i], AFF_TYPE_BIN | AFF_PRINT_ERROR)) {
            tcc_delete(unit);
            tcc_free(data);
            goto done;
        }
        ElfSym *sym = (ElfSym *)unit->symtab->data;
        for (size_t j = 1; j < unit->symtab->data_offset / sizeof(*sym); j++) {
            if (sym[j].st_shndx && ELFW(ST_BIND)(sym[j].st_info) != STB_LOCAL) {
                const char *key = (char *)unit->symtab->link->data + sym[j].st_name;
                cstr_cat(&names, key, strlen(key) + 1);
                unsigned pos = members.size;
                cstr_cat(&offsets, (const char *)&pos, 4);
            }
        }
        tcc_delete(unit);
        member_header(&members, name, len);
        cstr_cat(&members, (const char *)data, len);
        if (len & 1) cstr_ccat(&members, '\n');
        tcc_free(data);
    }
    if (!names.size) goto done;
    unsigned index_size = 4 + offsets.size + names.size;
    unsigned first = 68 + index_size + (index_size & 1);
    cstr_cat(&head, "!<arch>\n", 8);
    member_header(&head, "/", index_size);
    append_be(&head, offsets.size / 4);
    for (int i = 0; i < offsets.size; i += 4)
        append_be(&head, first + read32le((unsigned char *)offsets.data + i));
    cstr_cat(&head, names.data, names.size);
    if (index_size & 1) cstr_ccat(&head, '\n');
    FILE *fp = fopen(path, "wb");
    if (fp) {
        int ok = fwrite(head.data, 1, head.size, fp) == head.size &&
                 fwrite(members.data, 1, members.size, fp) == members.size;
        result = fclose(fp) || !ok;
    }
done:
    if (result) fprintf(stderr, "tcc: cannot create archive %s\n", path);
    cstr_free(&head);
    cstr_free(&members);
    cstr_free(&names);
    cstr_free(&offsets);
    return result;
}
