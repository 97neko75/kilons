#include "admin.h"
#include "../../include/memory_abi.h"

int main(int argc,char **argv)
{
    if(argc!=1)return usage("memstat");
    (void)argv;
    struct kilons_memory_info m;
    if(admin_call(KILONS_SYS_MEMORY_INFO,(long)&m,0,0)<0)return complain("memstat");
    printf("Physical memory (4 KiB pages)\n");
    printf("  Firmware usable  %llu\n",(unsigned long long)m.firmware_usable_pages);
    printf("  Bitmap metadata  %llu\n",(unsigned long long)m.metadata_pages);
    printf("  Managed          %llu\n",(unsigned long long)m.managed_pages);
    printf("  Free             %llu\n",(unsigned long long)m.free_pages);
    printf("  Allocated        %llu\n",(unsigned long long)m.allocated_pages);
    printf("  Mapped claims    %llu\n",(unsigned long long)m.mapped_pages);
    printf("  RAM regions      %llu\n",(unsigned long long)m.regions);
    printf("  Highest end      0x%llx\n",(unsigned long long)m.highest_address);
    printf("VM events (since boot)\n");
    printf("  Demand pages     %llu\n",(unsigned long long)m.demand_pages);
    printf("  COW faults       %llu\n",(unsigned long long)m.cow_faults);
    printf("  COW copies       %llu\n",(unsigned long long)m.cow_copies);
    return finish_output();
}
