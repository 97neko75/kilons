#include "font.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define CACHE_SIZE 128U
#define GLYPH_LIMIT 256
struct glyph {
    uint32_t code;
    FT_UInt index;
    unsigned char *bitmap;
    int width,height,left,top,advance,valid;
};
static struct glyph cache[CACHE_SIZE];
static FT_Library library;
static FT_Face face;
static int ascent;

static uint32_t next_code(const unsigned char **input) {
    const unsigned char *p=*input;
    unsigned c=*p++;
    if(c<128){*input=p;return c;}
    unsigned count=c>=0xc2 && c<=0xdf?1:c>=0xe0 && c<=0xef?2:c>=0xf0 && c<=0xf4?3:0;
    if(!count){*input=p;return 0xfffd;}
    uint32_t value=c&((1U<<(6-count))-1U);
    for(unsigned i=0;i<count;i++) {
        if((*p&0xc0)!=0x80){*input=p;return 0xfffd;}
        value=(value<<6)|(*p++&0x3f);
    }
    *input=p;
    if((count==1 && value<0x80) || (count==2 && value<0x800) ||
       (count==3 && value<0x10000) || value>0x10ffff ||
       (value>=0xd800 && value<=0xdfff))return 0xfffd;
    return value;
}
static struct glyph *lookup(uint32_t code) {
    struct glyph *g=&cache[(code*2654435761U)>>(32-7)];
    if(g->valid && g->code==code)return g;
    free(g->bitmap);*g=(struct glyph){0};
    FT_UInt index=FT_Get_Char_Index(face,code);
    if(!index && code!=0xfffd)index=FT_Get_Char_Index(face,0xfffd);
    if(FT_Load_Glyph(face,index,FT_LOAD_RENDER|FT_LOAD_TARGET_NORMAL))return NULL;
    FT_GlyphSlot slot=face->glyph;
    FT_Bitmap *b=&slot->bitmap;
    if(b->width>GLYPH_LIMIT || b->rows>GLYPH_LIMIT ||
       (b->pixel_mode!=FT_PIXEL_MODE_GRAY && b->pixel_mode!=FT_PIXEL_MODE_MONO && b->width && b->rows))
        return NULL;
    size_t n=(size_t)b->width*b->rows;
    unsigned char *bits=n?malloc(n):NULL;
    if(n && !bits)return NULL;
    for(unsigned y=0;y<b->rows;y++) {
        const unsigned char *row=b->buffer+(b->pitch>=0?y:b->rows-1-y)*(size_t)(b->pitch>=0?b->pitch:-b->pitch);
        for(unsigned x=0;x<b->width;x++)
            bits[(size_t)y*b->width+x]=b->pixel_mode==FT_PIXEL_MODE_MONO?
                ((row[x/8]&(0x80U>>(x%8)))?255:0):
                (unsigned char)(b->num_grays>1?(unsigned)row[x]*255/(b->num_grays-1):0);
    }
    *g=(struct glyph){code,index,bits,(int)b->width,(int)b->rows,slot->bitmap_left,
                      slot->bitmap_top,(int)(slot->advance.x>>6),1};
    return g;
}
static uint32_t blend(uint32_t dst,uint32_t color,unsigned coverage) {
    unsigned alpha=(color>>24)*coverage/255,inv=255-alpha;
    unsigned r=(((color>>16)&255)*alpha+((dst>>16)&255)*inv+127)/255;
    unsigned g=(((color>>8)&255)*alpha+((dst>>8)&255)*inv+127)/255;
    unsigned b=((color&255)*alpha+(dst&255)*inv+127)/255;
    return 0xff000000U|(r<<16)|(g<<8)|b;
}
static int render(struct kg_surface s,int x,int y,const char *text,uint32_t color,struct kg_rect clip) {
    if(!face || !s.pixels || s.width<=0 || s.height<=0 || s.stride<s.width || !text)return 0;
    clip=kg_clip(clip,(struct kg_rect){0,0,s.width,s.height});
    int64_t pen=x,base=(int64_t)y+ascent,right=(int64_t)clip.x+clip.w,bottom=(int64_t)clip.y+clip.h;
    const unsigned char *p=(const unsigned char *)text;
    FT_UInt prev=0;
    while(*p && pen<right) {
        uint32_t code=next_code(&p);
        if(code=='\n'){pen=x;base+=(face->size->metrics.height+63)>>6;prev=0;continue;}
        struct glyph *g=lookup(code);
        if(!g){pen+=8;prev=0;continue;}
        if(prev && g->index && FT_HAS_KERNING(face)) {
            FT_Vector k={0};
            if(!FT_Get_Kerning(face,prev,g->index,FT_KERNING_DEFAULT,&k))pen+=k.x>>6;
        }
        int64_t left=pen+g->left,top=base-g->top;
        for(int j=0;j<g->height;j++)for(int i=0;i<g->width;i++) {
            int64_t xx=left+i,yy=top+j;
            if(xx<clip.x || xx>=right || yy<clip.y || yy>=bottom)continue;
            unsigned coverage=g->bitmap[(size_t)j*g->width+i];
            if(coverage) {
                size_t off=(size_t)yy*s.stride+(size_t)xx;
                s.pixels[off]=blend(s.pixels[off],color,coverage);
            }
        }
        pen+=g->advance;prev=g->index;
    }
    return 1;
}
int kg_font_init_face(const char *path,long face_index,unsigned pixels) {
    kg_font_shutdown();
    if(!path || face_index<0 || pixels<6 || pixels>96 || FT_Init_FreeType(&library))return -1;
    if(FT_New_Face(library,path,face_index,&face) || FT_Set_Pixel_Sizes(face,0,pixels)) {
        kg_font_shutdown();return -1;
    }
    ascent=(int)((face->size->metrics.ascender+63)>>6);
    kg_set_text_renderer(render);return 0;
}
int kg_font_init(const char *path,unsigned pixels) {
    return kg_font_init_face(path,0,pixels);
}
void kg_font_shutdown(void) {
    kg_set_text_renderer(NULL);
    for(unsigned i=0;i<CACHE_SIZE;i++){free(cache[i].bitmap);cache[i]=(struct glyph){0};}
    if(face){FT_Done_Face(face);face=NULL;}
    if(library){FT_Done_FreeType(library);library=NULL;}
}
int kg_font_width(const char *text) {
    if(!face || !text)return -1;
    const unsigned char *p=(const unsigned char *)text;
    int64_t width=0,max=0;FT_UInt prev=0;
    while(*p) {
        uint32_t code=next_code(&p);
        if(code=='\n'){if(width>max)max=width;width=0;prev=0;continue;}
        struct glyph *g=lookup(code);if(!g){width+=8;prev=0;continue;}
        if(prev && g->index && FT_HAS_KERNING(face)) {
            FT_Vector k={0};if(!FT_Get_Kerning(face,prev,g->index,FT_KERNING_DEFAULT,&k))width+=k.x>>6;
        }
        width+=g->advance;prev=g->index;
        if(width>INT_MAX)return INT_MAX;
    }
    if(width>max)max=width;
    return (int)max;
}
