#ifndef KILONS_CORE_ADMIN_H
#define KILONS_CORE_ADMIN_H
#include <stdint.h>
#define KILONS_SYS_PROC_SNAPSHOT 625
#define KILONS_SYS_MOUNT 626
#define KILONS_SYS_UMOUNT 627
#define KILONS_SYS_MOUNT_INFO 628
#define KILONS_FS_KILOFS 1
#define KILONS_FS_FAT32 2
#define KILONS_FS_EXFAT 3
#define KILONS_FS_ISO9660 4
/* Stable fixed-size records for copying across the kernel boundary. */
struct kilons_proc_info {
    uint32_t pid,ppid,uid,state;
    uint64_t user_ticks,system_ticks;
    char name[64];
};
struct kilons_mount_info {
    char path[256];
    uint32_t readonly,open_descriptors;
};
#endif
