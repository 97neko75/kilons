#ifndef KILONS_BLOCK_IDENTITY_H
#define KILONS_BLOCK_IDENTITY_H
#include <stdint.h>
enum block_table { BLOCK_TABLE_NONE, BLOCK_TABLE_MBR, BLOCK_TABLE_GPT };
enum { BLOCK_ID_WRITABLE=1, BLOCK_ID_FLUSH=2, BLOCK_ID_BACKUP=4,
       BLOCK_ID_DEGRADED=8, BLOCK_ID_CONFLICT=16, BLOCK_ID_INSTALLABLE=32,
       BLOCK_ID_INSTALL_SOURCE=64, BLOCK_ID_OFFLINE=128 };
/* UUID bytes follow the on-disk GPT encoding. Zero means unavailable. */
struct block_identity {
    uint8_t disk_uuid[16], type_uuid[16], partition_uuid[16];
    uint64_t first, sectors;
    uint32_t parent, number, table, flags;
    char name[37];
};
#define KILONS_BLKGETSIZE64 0x80081272UL
#define KILONS_BLKGETIDENTITY 0x804c1273UL
#define KILONS_BLKINSTALLCLAIM 0x1274UL
#define KILONS_BLKINSTALLRECOVER 0x1275UL
/* Explicitly authorize replacing an existing, unmounted target. */
#define KILONS_BLKINSTALLOVERWRITE 0x1276UL
#endif
