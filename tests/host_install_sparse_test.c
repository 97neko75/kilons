#include <kilons/install_sparse.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc,char **argv) {
    assert(argc==3 || argc==4);
    FILE *module=fopen(argv[1],"rb");assert(module);
    assert(!fseek(module,0,SEEK_END));
    long size=ftell(module);assert(size>0);
    rewind(module);
    uint8_t *bytes=malloc((size_t)size);assert(bytes);
    assert(fread(bytes,1,(size_t)size,module)==(size_t)size);
    fclose(module);
    struct ki_sparse sparse={0};
    bool valid=ki_sparse_open(&sparse,bytes,(uint64_t)size);
    if(!strcmp(argv[2],"--reject")){assert(!valid);free(bytes);return 0;}
    assert(valid && argc==4);
    FILE *image=fopen(argv[2],"rb");assert(image);
    uint32_t crc=(uint32_t)strtoul(argv[3],NULL,16);
    uint8_t actual[512],expected[512];
    assert(ki_sparse_read(&sparse,0,actual));
    assert(!memcmp(actual,"KILINST1",8));
    assert(ki_sparse_u64(actual+8)==sparse.image_bytes);
    assert(ki_sparse_u32(actual+16)==crc);
    for(uint64_t lba=1;lba<=sparse.image_bytes/512;lba++) {
        assert(fread(expected,1,512,image)==512);
        assert(ki_sparse_read(&sparse,lba,actual));
        assert(!memcmp(actual,expected,512));
    }
    assert(fgetc(image)==EOF && !ferror(image));
    assert(!ki_sparse_read(&sparse,sparse.image_bytes/512+1,actual));
    fclose(image);free(bytes);return 0;
}
