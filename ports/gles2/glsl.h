#ifndef KILONS_GLSL_H
#define KILONS_GLSL_H
#include <stddef.h>

enum kgsl_kind { KGSL_ATTR, KGSL_VARYING, KGSL_UNIFORM, KGSL_SAMPLER, KGSL_COLOR };
enum kgsl_type { KGSL_FLOAT=1, KGSL_VEC2=2, KGSL_VEC3=3, KGSL_VEC4=4,
                 KGSL_MAT4=16, KGSL_SAMPLER2D=17 };
enum { KGSL_NAME=48, KGSL_VARS=32, KGSL_SOURCE=3500 };
struct kgsl_var { char name[KGSL_NAME]; int kind, type, slot; };
struct kgsl_info { unsigned count; struct kgsl_var vars[KGSL_VARS]; };
struct kgsl_binding { const char *name; unsigned slot; };
int kgsl_translate(const char *, int vertex, const struct kgsl_info *layout,
                   struct kgsl_info *, char *tgsi, size_t capacity, char *log, size_t);
int kgsl_link(const struct kgsl_info *, const struct kgsl_info *,
              const struct kgsl_binding *, size_t, struct kgsl_info *, char *, size_t);
const struct kgsl_var *kgsl_find(const struct kgsl_info *, int, const char *);
#endif
