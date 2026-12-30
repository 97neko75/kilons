#include "font_catalog.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <dirent.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define CATALOG_MAX 64
struct kg_font_catalog {
    size_t count;
    struct kg_font_info entries[CATALOG_MAX];
};
static unsigned lower(unsigned c) {
    return c>='A' && c<='Z'?c+('a'-'A'):c;
}
static int equal(const char *a,const char *b) {
    while(*a && *b && lower((unsigned char)*a)==lower((unsigned char)*b)){a++;b++;}
    return !*a && !*b;
}
static int font_name(const char *name) {
    const char *ext=strrchr(name,'.');
    return ext && (equal(ext,".ttf") || equal(ext,".otf") ||
                   equal(ext,".ttc") || equal(ext,".otc"));
}
static void copy_name(char *dest,size_t size,const char *src) {
    if(!src)src="";
    size_t n=strlen(src);if(n>=size)n=size-1;
    memcpy(dest,src,n);dest[n]=0;
}
static void add_font(struct kg_font_catalog *catalog,FT_Library library,const char *path) {
    FT_Face probe;
    if(FT_New_Face(library,path,-1,&probe))return;
    long faces=probe->num_faces;
    FT_Done_Face(probe);
    if(faces<1 || faces>CATALOG_MAX)faces=1;
    for(long index=0;index<faces && catalog->count<CATALOG_MAX;index++) {
        FT_Face face;
        if(FT_New_Face(library,path,index,&face))continue;
        if(face->family_name && *face->family_name && strlen(face->family_name)<64) {
            struct kg_font_info *entry=&catalog->entries[catalog->count++];
            copy_name(entry->path,sizeof entry->path,path);
            copy_name(entry->family,sizeof entry->family,face->family_name);
            copy_name(entry->style,sizeof entry->style,face->style_name);
            entry->face_index=index;
            entry->flags=(face->style_flags&FT_STYLE_FLAG_BOLD?KG_FONT_BOLD:0)|
                         (face->style_flags&FT_STYLE_FLAG_ITALIC?KG_FONT_ITALIC:0)|
                         (FT_IS_FIXED_WIDTH(face)?KG_FONT_MONOSPACE:0);
        }
        FT_Done_Face(face);
    }
}
static int scan(struct kg_font_catalog *catalog,FT_Library library,const char *path,unsigned depth) {
    DIR *dir=opendir(path);
    if(!dir)return -1;
    struct dirent *entry;
    while(catalog->count<CATALOG_MAX && (entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,".."))continue;
        char child[KG_FONT_PATH_MAX];
        int n=snprintf(child,sizeof child,"%s/%s",path,entry->d_name);
        if(n<0 || (size_t)n>=sizeof child)continue;
        struct stat st;
        /* Do not follow directory links while walking the font tree. */
        if(lstat(child,&st)<0)continue;
        if(S_ISDIR(st.st_mode) && depth<4)(void)scan(catalog,library,child,depth+1);
        else if(S_ISREG(st.st_mode) && font_name(entry->d_name))add_font(catalog,library,child);
    }
    closedir(dir);return 0;
}
struct kg_font_catalog *kg_font_catalog_open(const char *directory) {
    if(!directory || !*directory || strlen(directory)>=KG_FONT_PATH_MAX)return NULL;
    struct kg_font_catalog *catalog=calloc(1,sizeof *catalog);
    if(!catalog)return NULL;
    FT_Library library;
    if(FT_Init_FreeType(&library)){free(catalog);return NULL;}
    int rc=scan(catalog,library,directory,0);
    FT_Done_FreeType(library);
    if(rc<0){free(catalog);return NULL;}
    return catalog;
}
size_t kg_font_catalog_count(const struct kg_font_catalog *c){return c?c->count:0;}
const struct kg_font_info *kg_font_catalog_get(const struct kg_font_catalog *c,size_t i) {
    return c && i<c->count?&c->entries[i]:NULL;
}
const struct kg_font_info *kg_font_catalog_find(const struct kg_font_catalog *c,const char *family,unsigned flags) {
    if(!c || !family || flags&~(KG_FONT_BOLD|KG_FONT_ITALIC|KG_FONT_MONOSPACE))return NULL;
    const struct kg_font_info *best=NULL;unsigned score=4;
    for(size_t i=0;i<c->count;i++) {
        const struct kg_font_info *f=&c->entries[i];
        if(!equal(f->family,family))continue;
        unsigned diff=f->flags^flags;
        unsigned distance=!!(diff&KG_FONT_BOLD)+!!(diff&KG_FONT_ITALIC)+!!(diff&KG_FONT_MONOSPACE);
        if(!best || distance<score || (distance==score && strcmp(f->path,best->path)<0)) {
            best=f;score=distance;
        }
    }
    return best;
}
void kg_font_catalog_close(struct kg_font_catalog *c){free(c);}
