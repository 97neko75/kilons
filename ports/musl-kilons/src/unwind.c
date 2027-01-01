/* GCC's AMD64 unwinder uses this userspace lookup interface. */
#include <stdint.h>
#include <stddef.h>
#include <sys/auxv.h>
#include "../../../include/unwind_abi.h"
#include "unwind_internal.h"

extern char __kilons_text_start[] __attribute__((weak)),__kilons_text_end[] __attribute__((weak));
extern char __kilons_eh_hdr_start[] __attribute__((weak)),__kilons_eh_hdr_end[] __attribute__((weak));
extern int __kilons_find_object(void *,struct kilons_find_object *) __attribute__((weak));
int _dl_find_object(void *address,struct kilons_find_object *result) {
    if(!result)return -1;
    uintptr_t pc=(uintptr_t)address;
    if(pc>=(uintptr_t)__kilons_text_start && pc<(uintptr_t)__kilons_text_end &&
       &__kilons_eh_hdr_end[0]!=&__kilons_eh_hdr_start[0]) {
        *result=(struct kilons_find_object){.start=__kilons_text_start,.end=__kilons_text_end,
                                            .eh_frame=__kilons_eh_hdr_start};
        return 0;
    }
    const struct kilons_unwind_image *images=(void *)getauxval(KILONS_AT_UNWIND);
    unsigned long count=getauxval(KILONS_AT_UNWIND_COUNT);
    if(images && count<=64)for(unsigned long i=0;i<count;i++)
        if(pc>=images[i].start && pc<images[i].end) {
            *result=(struct kilons_find_object){.start=(void *)(uintptr_t)images[i].start,
                .end=(void *)(uintptr_t)images[i].end,.eh_frame=(void *)(uintptr_t)images[i].eh_hdr};
            return 0;
        }
    return __kilons_find_object?__kilons_find_object(address,result):-1;
}
