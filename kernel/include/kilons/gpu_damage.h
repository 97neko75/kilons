#ifndef KILONS_GPU_DAMAGE_H
#define KILONS_GPU_DAMAGE_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Bounding rectangle of modified 32-bit pixels in a packed scanout. */
struct gpu_damage { uint32_t x,y,w,h; };
void gpu_damage_add(struct gpu_damage *,size_t offset,size_t length,
                    uint32_t width,uint32_t height);
void gpu_damage_full(struct gpu_damage *,uint32_t width,uint32_t height);
bool gpu_damage_pending(const struct gpu_damage *);

/* Bounded set of disjoint rectangles. Nearby writes are coalesced when
 * the set fills, while distant writes can remain separate. */
#define GPU_DAMAGE_REGIONS 8U
struct gpu_damage_regions {
    struct gpu_damage rect[GPU_DAMAGE_REGIONS];
    unsigned count;
};
void gpu_regions_add(struct gpu_damage_regions *,size_t,size_t,uint32_t,uint32_t);
void gpu_regions_full(struct gpu_damage_regions *,uint32_t,uint32_t);
void gpu_regions_pop(struct gpu_damage_regions *);
#endif
