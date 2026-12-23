/* kxepack: a statically linked ELF (x86-64, linked at window offsets by
 * tools/kcc/kestrel.ld) -> .kxe (KST-88 proof of concept).
 *   kxepack ELF OUT.kxe NAME HEAP_MB module:name:sig ...
 * Allocated sections become CODE (.text, at 0x10000), RODATA and DATA
 * (writable, with bss in mem_size); the entry export is _start. Imports are
 * given in slot order. The layout of the stack and heap is the Isolator's. */
#include "kelf.h" /* <elf.h>, or its definitions inside Kestrel */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "isolator/iso_kxe.h"
#include "isolator/iso_wasm.h"

static unsigned char *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(*n);
    if (!b || fread(b, 1, *n, f) != *n) { fclose(f); free(b); return NULL; }
    fclose(f);
    return b;
}

static int die(const char *m) { fprintf(stderr, "kxepack: %s\n", m); return 1; }

int main(int argc, char **argv)
{
    if (argc < 5) return die("usage: kxepack ELF OUT.kxe NAME HEAP_MB [module:name:sig ...]");
    size_t n;
    unsigned char *b = slurp(argv[1], &n);
    if (!b || n < sizeof(Elf64_Ehdr)) return die("cannot read the ELF file");
    Elf64_Ehdr *eh = (Elf64_Ehdr *)b;
    if (memcmp(eh->e_ident, ELFMAG, 4) || eh->e_machine != EM_X86_64) return die("not an x86-64 ELF file");
    Elf64_Shdr *sh = (Elf64_Shdr *)(b + eh->e_shoff);
    kxe_image *im = kxe_image_new();
    uint32_t entry = UINT32_MAX;
    /* CODE: the one executable section; data: the load images of the
     * program headers (at their load addresses), the heap covers the rest */
    uint64_t heap_end = ISO_W_HEAP_OFF;
    for (unsigned i = 0; i < eh->e_shnum; i++) {
        Elf64_Shdr *s = &sh[i];
        if (!(s->sh_flags & SHF_ALLOC) || !s->sh_size) continue;
        if (s->sh_flags & SHF_EXECINSTR) {
            if (s->sh_addr != ISO_W_CODE_OFF) return die("code must start at 0x10000 (one .text section)");
            if (kxe_set_code(im, b + s->sh_offset, s->sh_size) < 0) return die("code");
        } else if (s->sh_addr + s->sh_size > heap_end) heap_end = s->sh_addr + s->sh_size;
    }
    /* the load images of all data segments, merged into one section */
    Elf64_Phdr *ph = (Elf64_Phdr *)(b + eh->e_phoff);
    uint64_t lo = UINT64_MAX, hi = 0;
    for (unsigned i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD || (ph[i].p_flags & PF_X) || !ph[i].p_filesz) continue;
        if (ph[i].p_paddr < lo) lo = ph[i].p_paddr;
        if (ph[i].p_paddr + ph[i].p_filesz > hi) hi = ph[i].p_paddr + ph[i].p_filesz;
    }
    if (hi) {
        uint64_t page = lo & ~4095ull;
        size_t fsz = (size_t)(hi - page);
        unsigned char *d = calloc(1, fsz);
        for (unsigned i = 0; i < eh->e_phnum; i++)
            if (ph[i].p_type == PT_LOAD && !(ph[i].p_flags & PF_X) && ph[i].p_filesz)
                memcpy(d + (ph[i].p_paddr - page), b + ph[i].p_offset, ph[i].p_filesz);
        if (kxe_add_section(im, KXE_RODATA, KXE_FLAG_R, (uint32_t)page, (uint32_t)((fsz + 4095) & ~4095ull), d, fsz) < 0)
            return die("data image");
        free(d);
    }
    /* _start */
    for (unsigned i = 0; i < eh->e_shnum; i++) {
        if (sh[i].sh_type != SHT_SYMTAB) continue;
        Elf64_Sym *sy = (Elf64_Sym *)(b + sh[i].sh_offset);
        const char *str = (const char *)b + sh[sh[i].sh_link].sh_offset;
        for (size_t j = 0; j < sh[i].sh_size / sizeof *sy; j++)
            if (!strcmp(str + sy[j].st_name, "_start")) entry = (uint32_t)(sy[j].st_value - ISO_W_CODE_OFF);
    }
    if (entry == UINT32_MAX) return die("no _start");
    for (int i = 5; i < argc; i++) {
        char *a = strdup(argv[i]), *nm = strchr(a, ':'), *sig = nm ? strchr(nm + 1, ':') : NULL;
        if (!sig) return die("import must be module:name:sig");
        *nm++ = 0;
        *sig++ = 0;
        if (kxe_add_import(im, a, nm, sig, 0) < 0) return die("import");
        free(a);
    }
    uint32_t thread = UINT32_MAX; /* __kestrel_thread: the entry of new threads (tools/kcc/rt/thread.c) */
    for (unsigned i = 0; i < eh->e_shnum; i++) {
        if (sh[i].sh_type != SHT_SYMTAB) continue;
        Elf64_Sym *sy = (Elf64_Sym *)(b + sh[i].sh_offset);
        const char *str = (const char *)b + sh[sh[i].sh_link].sh_offset;
        for (size_t j = 0; j < sh[i].sh_size / sizeof *sy; j++)
            if (!strcmp(str + sy[j].st_name, "__kestrel_thread")) thread = (uint32_t)(sy[j].st_value - ISO_W_CODE_OFF);
    }
    if (kxe_add_export(im, "$entry", "i:", entry, KXE_EXP_ENTRY) < 0) return die("export");
    im->entry_export = (int)im->nexports - 1;
    if (thread != UINT32_MAX) {
        if (thread % 32) return die("__kestrel_thread is not bundle-aligned");
        if (kxe_add_export(im, "$thread", "v:l", thread, KXE_EXP_THREAD_START) < 0) return die("export");
        kxe_add_manifest(im, 2, 0, "wasm.thread_block", "16"); /* threads allowed; the TLS is the program's own */
    }
    kxe_add_manifest(im, 2, 0, "name", argv[3]);
    kxe_add_manifest(im, 2, 0, "version", "0");
    kxe_add_manifest(im, 2, 0, "kestrel.pointers", "window"); /* x32 pointers are window offsets */
    /* whole 64 KiB pages: kestrel.mem.grow counts in them (sbrk's start must not overlap the data) */
    uint32_t heap = (uint32_t)(((heap_end - ISO_W_HEAP_OFF + 65535) & ~65535ull) + ((uint64_t)atoi(argv[4]) << 20));
    im->mem.heap_off = ISO_W_HEAP_OFF;
    im->mem.heap_initial = heap;
    im->mem.heap_max = ISO_W_HEAP_MAX;
    im->mem.stack_area_off = ISO_W_STACK_OFF;
    im->mem.stack_area_size = ISO_W_STACK_SIZE;
    im->mem.stack_size = ISO_W_STACK_DEFAULT;
    im->mem.stack_guard = ISO_W_STACK_GUARD;
    const char *dyn = getenv("KXE_DYNCODE"); /* "SIZE_MB": a JIT code region at 0x34000000 (KST-220) */
    if (dyn && atoi(dyn) > 0) {
        im->mem.dyncode_off = 0x34000000u;
        im->mem.dyncode_size = (uint32_t)atoi(dyn) << 20;
    }
    char err[256];
    size_t sz;
    uint8_t *out = kxe_write(im, &sz, err, sizeof err);
    if (!out) return die(err);
    FILE *f = fopen(argv[2], "wb");
    if (!f || fwrite(out, 1, sz, f) != sz) return die("cannot write the output");
    fclose(f);
    return 0;
}
