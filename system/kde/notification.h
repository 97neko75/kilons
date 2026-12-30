#ifndef KILONS_NOTIFICATION_H
#define KILONS_NOTIFICATION_H
#include <stdint.h>
struct kw_reader;
#define KN_ACTIONS 8
#define KN_SLOTS 16
struct kn_note {
    uint32_t id;
    uint64_t deadline; /* monotonic milliseconds, 0 for persistent */
    char app[128],summary[256],body[1024],icon[256],actions[KN_ACTIONS][2][64];
    unsigned action_count;
};
/* -1 on invalid call, 0 on success. Explicit replacement preserves the ID. */
int kn_parse_notify(struct kn_note *,struct kw_reader *,uint64_t);
uint64_t kn_deadline(int32_t,uint64_t);
#endif
