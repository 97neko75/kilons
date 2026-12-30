#ifndef KILONS_ATFORK_INTERNAL_H
#define KILONS_ATFORK_INTERNAL_H
#define KILONS_ATFORK_MAX 64
struct kilons_atfork_entry {void (*prepare)(void),(*parent)(void),(*child)(void);};
struct kilons_atfork_set {unsigned count;struct kilons_atfork_entry entries[KILONS_ATFORK_MAX];};
void k_atfork_prepare(struct kilons_atfork_set *);
void k_atfork_lock(void);
void k_atfork_complete(struct kilons_atfork_set *,int);
#endif
