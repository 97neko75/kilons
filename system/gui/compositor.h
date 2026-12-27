#ifndef KILONS_COMPOSITOR_H
#define KILONS_COMPOSITOR_H
#include "protocol.h"
#define KG_WINDOWS 12
struct kg_window {
    struct kg_surface surface;
    int x,y,visible;
    char title[KG_TITLE+1];
};
/* Returns 0 for a valid operation, -1 for invalid input or allocation failure.
 * A zero window can only receive CREATE. The caller owns window destruction. */
int kg_window_apply(struct kg_window *,struct kg_message,const unsigned char *);
void kg_window_destroy(struct kg_window *);
int kg_window_hit(const struct kg_window *,int,int);
#endif
