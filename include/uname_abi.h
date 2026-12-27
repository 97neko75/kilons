#ifndef KILONS_UNAME_ABI_H
#define KILONS_UNAME_ABI_H
#define KILONS_UTS_SIZE 65
struct utsname {
    char sysname[KILONS_UTS_SIZE];
    char nodename[KILONS_UTS_SIZE];
    char release[KILONS_UTS_SIZE];
    char version[KILONS_UTS_SIZE];
    char machine[KILONS_UTS_SIZE];
};
#endif
