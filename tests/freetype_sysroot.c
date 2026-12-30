/* Build only against the installed SDK and run inside the diagnostic guest. */
#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdio.h>
#include <kilons/gui/font.h>
#include <kilons/gui/font_catalog.h>

static uint32_t pixels[64*32];

int main(void) {
    FT_Library library;
    FT_Face face;
    int rc=1;
    if(FT_Init_FreeType(&library))goto done;
    if(FT_New_Face(library,"/usr/share/fonts/DejaVuSans.ttf",0,&face))goto end_library;
    if(!FT_Set_Pixel_Sizes(face,0,18) &&
       !FT_Load_Char(face,0x41,FT_LOAD_RENDER) &&
       face->glyph->bitmap.width && face->glyph->bitmap.rows)rc=0;
    FT_Done_Face(face);
end_library:
    FT_Done_FreeType(library);
    if(!rc) {
        struct kg_font_catalog *catalog=kg_font_catalog_open("/usr/share/fonts");
        const struct kg_font_info *font=kg_font_catalog_find(catalog,"DejaVu Sans",KG_FONT_BOLD);
        if(!font || kg_font_catalog_count(catalog)<3 ||
           kg_font_init_face(font->path,font->face_index,16)<0)rc=1;
        else {
            struct kg_surface surface={pixels,64,32,64};
            struct kg_rect clip={4,4,32,20};
            kg_text(surface,4,4,"Hello",0xffffffffU,clip);
            int drawn=0;
            for(unsigned y=0;y<32;y++)for(unsigned x=0;x<64;x++)if(pixels[y*64+x]) {
                if(x<4 || x>=36 || y<4 || y>=24)rc=1;
                drawn=1;
            }
            if(!drawn || kg_font_width("Hello")<=0)rc=1;
            kg_font_shutdown();
        }
        kg_font_catalog_close(catalog);
    }
done:
    puts(rc?"ftcheck: FAIL":"ftcheck: SDK FreeType glyph rendering PASS");
    return rc;
}
