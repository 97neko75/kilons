#include "dbus_wire.h"
#include "notification.h"
#include <string.h>
uint64_t kn_deadline(int32_t timeout,uint64_t now) {
    if(timeout==0)return 0;
    uint64_t delay=timeout<0?5000U:(uint32_t)timeout;
    return UINT64_MAX-now<delay?UINT64_MAX:now+delay;
}
int kn_parse_notify(struct kn_note *note,struct kw_reader *r,uint64_t now) {
    struct kn_note next={0};uint32_t replaces,timeout;
    if(kw_read_string(r,next.app,sizeof next.app,0)<0 || kw_read_u32(r,&replaces)<0 ||
       kw_read_string(r,next.icon,sizeof next.icon,0)<0 ||
       kw_read_string(r,next.summary,sizeof next.summary,0)<0 ||
       kw_read_string(r,next.body,sizeof next.body,0)<0)return -1;
    int count=kw_read_actions(r,next.actions,KN_ACTIONS);
    if(count<0 || kw_skip(r,"a{sv}")<0 || kw_read_u32(r,&timeout)<0 ||
       r->pos!=r->size)return -1;
    next.id=replaces;next.action_count=(unsigned)count;
    next.deadline=kn_deadline((int32_t)timeout,now);
    *note=next;return 0;
}
