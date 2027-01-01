#ifndef KILONS_ELF_RELR_H
#define KILONS_ELF_RELR_H
#include <stdint.h>

/* Decode ELF64 DT_RELR entries. Callbacks use ELF virtual addresses.
 * The writer must validate that the target belongs to a writable segment.
 * Reject self-referential tables, unaligned targets, and excessive work. */
typedef int (*elf_relr_read_fn)(void *, uint64_t, uint64_t *);
typedef int (*elf_relr_apply_fn)(void *, uint64_t);
static inline int elf_relr_walk(void *ctx, uint64_t table, uint64_t bytes,
                                elf_relr_read_fn read_word,
                                elf_relr_apply_fn apply)
{
    if ((table & 7) || (bytes & 7) || bytes > 65536ULL * 8 ||
        bytes > UINT64_MAX - table || !read_word || !apply)
        return 0;
    uint64_t cursor = 0, end = table + bytes;
    unsigned targets = 0;
    int have_cursor = 0;
    for (uint64_t pos = table; pos < end; pos += 8) {
        uint64_t word;
        if (!read_word(ctx, pos, &word)) return 0;
        if (!(word & 1)) {
            if ((word & 7) || (have_cursor && word < cursor) ||
                word > UINT64_MAX - 8) return 0;
            if (word < end && word + 8 > table) return 0;
            if (++targets > 65536 || !apply(ctx, word)) return 0;
            cursor = word + 8;
            have_cursor = 1;
        } else {
            if (!have_cursor || cursor > UINT64_MAX - 63 * 8) return 0;
            for (unsigned bit = 1; bit < 64; bit++) {
                if (!(word & (UINT64_C(1) << bit))) continue;
                uint64_t target = cursor + (uint64_t)(bit - 1) * 8;
                if ((target < end && target + 8 > table) ||
                    ++targets > 65536 || !apply(ctx, target)) return 0;
            }
            cursor += 63 * 8;
        }
    }
    return 1;
}
#endif
