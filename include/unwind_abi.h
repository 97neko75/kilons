#ifndef KILONS_UNWIND_ABI_H
#define KILONS_UNWIND_ABI_H
#include <stdint.h>
/* Startup ELF images, published read-only in the initial process address space. */
#define KILONS_AT_UNWIND 0x6b09UL
#define KILONS_AT_UNWIND_COUNT 0x6b0aUL
#define KILONS_AT_ELF_IMAGES 0x6b0bUL
struct kilons_unwind_image { uint64_t start,end,eh_hdr; };
/* Validated startup program headers and names, in read-only user pages. */
struct kilons_elf_image {
    uint64_t base,phdr,phnum,tls_id;
    char name[256];
};
struct kilons_elf_catalog {
    uint64_t count;
    struct kilons_elf_image images[];
};
#endif
