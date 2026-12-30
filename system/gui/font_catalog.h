#ifndef KILONS_FONT_CATALOG_H
#define KILONS_FONT_CATALOG_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define KG_FONT_BOLD 1U
#define KG_FONT_ITALIC 2U
#define KG_FONT_MONOSPACE 4U
#define KG_FONT_PATH_MAX 256
struct kg_font_info {
    char path[KG_FONT_PATH_MAX];
    char family[64],style[48];
    long face_index;
    unsigned flags;
};
struct kg_font_catalog;
/* Scan a directory and up to four levels of subdirectories. */
struct kg_font_catalog *kg_font_catalog_open(const char *directory);
size_t kg_font_catalog_count(const struct kg_font_catalog *);
const struct kg_font_info *kg_font_catalog_get(const struct kg_font_catalog *,size_t);
/* Returns NULL when the requested family is absent. */
const struct kg_font_info *kg_font_catalog_find(const struct kg_font_catalog *,const char *family,unsigned flags);
void kg_font_catalog_close(struct kg_font_catalog *);
#ifdef __cplusplus
}
#endif
#endif
