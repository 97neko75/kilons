#include "../system/gui/font_catalog.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    assert(!kg_font_catalog_open("/no/such/kilons/font/directory"));
    struct kg_font_catalog *catalog=kg_font_catalog_open("vendor/fonts");
    assert(catalog && kg_font_catalog_count(catalog)>=3);
    const struct kg_font_info *regular=kg_font_catalog_find(catalog,"dejavu sans",0);
    const struct kg_font_info *bold=kg_font_catalog_find(catalog,"DejaVu Sans",KG_FONT_BOLD);
    const struct kg_font_info *mono=kg_font_catalog_find(catalog,"DejaVu Sans Mono",KG_FONT_MONOSPACE);
    assert(regular && !(regular->flags&KG_FONT_BOLD));
    assert(bold && (bold->flags&KG_FONT_BOLD) && strcmp(bold->path,regular->path));
    assert(mono && (mono->flags&KG_FONT_MONOSPACE));
    assert(!kg_font_catalog_find(catalog,"missing",0));
    assert(!kg_font_catalog_get(catalog,kg_font_catalog_count(catalog)));
    kg_font_catalog_close(catalog);
    puts("FreeType font directory, family, style and bounds PASS");
}
