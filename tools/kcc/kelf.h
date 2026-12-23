/* The ELF64 definitions kestrel-cc's tools use (KST-173): <elf.h> where
 * there is one, these where there is not (inside Kestrel: wasi-libc has
 * no elf.h). Field layout as in the ELF specification. */
#ifndef KESTREL_KELF_H
#define KESTREL_KELF_H
#if defined(__has_include) && __has_include(<elf.h>) && !defined(__kestrel_native__)
#include <elf.h>
#else
#include <stdint.h>
typedef struct {
    unsigned char e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version;
    uint64_t e_entry, e_phoff, e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Elf64_Ehdr;
typedef struct {
    uint32_t sh_name, sh_type;
    uint64_t sh_flags, sh_addr, sh_offset, sh_size;
    uint32_t sh_link, sh_info;
    uint64_t sh_addralign, sh_entsize;
} Elf64_Shdr;
typedef struct {
    uint32_t p_type, p_flags;
    uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
} Elf64_Phdr;
typedef struct {
    uint32_t st_name;
    unsigned char st_info, st_other;
    uint16_t st_shndx;
    uint64_t st_value, st_size;
} Elf64_Sym;
#define ELFMAG "\177ELF"
#define EM_X86_64 62
#define SHF_WRITE 0x1
#define SHF_ALLOC 0x2
#define SHF_EXECINSTR 0x4
#define SHT_SYMTAB 2
#define SHN_UNDEF 0
#define PT_LOAD 1
#define PT_TLS 7
#define PF_X 1
#define PF_W 2
#define PF_R 4
#endif
#endif
