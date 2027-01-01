#ifndef KILONS_BLOCK_H
#define KILONS_BLOCK_H
#include <stdbool.h>
#include <stdint.h>
#define BLOCK_SECTOR_SIZE 512U
#define BLOCK_MAX_NATIVE_SIZE 4096U
/* Block IDs are opaque. Tests explicitly register a temporary RAM disk. */
typedef bool (*block_read_fn)(void *ctx,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]);
typedef bool (*block_write_fn)(void *ctx,uint64_t lba,const uint8_t in[BLOCK_SECTOR_SIZE]);
struct block_device {uint64_t sectors;block_read_fn read;block_write_fn write;void *ctx;};
/* Native devices use one callback per native logical sector. The block API
 * continues to expose 512-byte units. Partial native writes are serialized
 * read/modify/write operations. The caller owns ctx until shutdown. */
typedef bool (*block_native_read_fn)(void *,uint64_t,void *);
typedef bool (*block_native_write_fn)(void *,uint64_t,const void *);
struct block_native_device {
    uint64_t sectors;
    unsigned sector_size;
    block_native_read_fn read;
    block_native_write_fn write;
    void *ctx;
};
int block_register_native(const struct block_native_device *dev);
unsigned block_native_sector_size(int id);
void block_init(void);
int block_register_test_ramdisk(void);
bool block_is_test_ramdisk(int id);
int block_register(const struct block_device *dev);
/* Permanently retire a removable device and its partitions. IDs are never
 * reused, so existing descriptors cannot access a newly inserted disk. */
bool block_set_offline(int id);
bool block_read(int id,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]);
bool block_write(int id,uint64_t lba,const uint8_t in[BLOCK_SECTOR_SIZE]);
unsigned block_count(void);
bool block_info(int id,uint64_t *sectors,bool *writable);
/* Flush returns false when a device cannot guarantee durable completion. */
typedef bool (*block_flush_fn)(void *ctx);
bool block_set_flush(int id,block_flush_fn flush,void *ctx);
bool block_flush(int id);
unsigned block_sector_size(int id);
bool block_selftest(void);
/* Partition writes are available only when the parent disk was registered writable. */
int block_register_mbr_partition(int disk,unsigned primary_index);
/* Find a discovered GPT/MBR partition by its 1-based table index. */
int block_partition_id(int disk,unsigned number);
#include "../../../include/block_identity.h"
bool block_identity(int id,struct block_identity *out);
/* Discover bounded GPT or MBR partitions. A valid backup GPT is accepted
 * when the primary is damaged. Conflicting valid tables are rejected. */
unsigned block_scan_partitions(int disk);
/* These capabilities are assigned only by the boot path, never by userspace. */
bool block_mark_installable(int id);
bool block_mark_install_source(int id);
/* Returns the block ID, -1 if absent, -2 if duplicated, or -3 if degraded. */
int block_find_partition_uuid(const uint8_t uuid[16]);
#endif
