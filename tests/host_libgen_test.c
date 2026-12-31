#include <assert.h>
#include <stdio.h>
#include <string.h>

char *kilons_basename(char *);
char *kilons_dirname(char *);
int kilons_strcasecmp(const char *,const char *);
int kilons_strncasecmp(const char *,const char *,size_t);

static void path_case(const char *input,const char *base,const char *dir)
{
    char a[128],b[128];
    assert(strlen(input)<sizeof a);
    strcpy(a,input);
    strcpy(b,input);
    assert(!strcmp(kilons_basename(a),base));
    assert(!strcmp(kilons_dirname(b),dir));
}

int main(void)
{
    path_case("",".",".");
    path_case("/", "/", "/");
    path_case("///", "/", "/");
    path_case("name","name",".");
    path_case("name///","name",".");
    path_case("/name/","name","/");
    path_case("/a/b/","b","/a");
    path_case("a//b","b","a");
    path_case("a/b/c","c","a/b");
    assert(!strcmp(kilons_basename(NULL),"."));
    assert(!strcmp(kilons_dirname(NULL),"."));
    assert(kilons_strcasecmp("AbC","aBc")==0);
    assert(kilons_strcasecmp("abc","abd")<0);
    assert(kilons_strncasecmp("ABCx","abCy",3)==0);
    assert(kilons_strncasecmp("ABCx","abCy",4)<0);
    assert(kilons_strncasecmp("a","b",0)==0);
    puts("kilons libgen and case-insensitive string comparisons PASS");
}

/* This host test exercises the non-locale entry points only. */
int kilons_locale_is_valid(void *locale) { return locale != NULL; }
