/* Exercise sparse allocation, failure rollback and inode lifetime. */
#include <kilons/ramfs.h>
#include <kilons/kerrno.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
extern void ramfs_test_allocation_budget(int);
extern unsigned ramfs_test_resident_pages(void);
int main(void)
{
    unsigned char buf[8192],out[8192];
    memset(buf,0x73,sizeof buf);
    ramfs_init();
    int fd=ramfs_open("tmp/sparse",RAMFS_READ|RAMFS_WRITE,1);
    assert(fd>=0 && ramfs_test_resident_pages()==0);
    assert(ramfs_ftruncate(fd,16*1024*1024)==0);
    assert(ramfs_test_resident_pages()==0);
    assert(ramfs_seek(fd,4090)==0);
    ramfs_test_allocation_budget(1);
    assert(ramfs_write(fd,buf,sizeof buf)==6);
    assert(ramfs_test_resident_pages()==1);
    assert(ramfs_write(fd,buf,1)==-K_ENOSPC);
    assert(ramfs_seek(fd,4088)==0);
    memset(out,0xff,sizeof out);
    assert(ramfs_read(fd,out,12)==12);
    assert(out[0]==0 && out[1]==0 && out[2]==0x73 && out[7]==0x73 && out[8]==0);
    ramfs_test_allocation_budget(-1);
    assert(ramfs_seek(fd,4096)==0 && ramfs_write(fd,buf,8192)==8192);
    assert(ramfs_test_resident_pages()==3);
    struct ramfs_info st;
    assert(!ramfs_fstat(fd,&st) && st.blocks==24 && st.size==16*1024*1024);
    assert(!ramfs_ftruncate(fd,4098) && ramfs_test_resident_pages()==2);
    assert(!ramfs_ftruncate(fd,8192) && ramfs_test_resident_pages()==2);
    assert(!ramfs_seek(fd,4096) && ramfs_read(fd,out,4096)==4096);
    assert(out[0]==0x73 && out[1]==0x73);
    for(unsigned i=2;i<4096;i++)assert(out[i]==0);
    assert(!ramfs_unlink("tmp/sparse") && ramfs_test_resident_pages()==2);
    assert(!ramfs_close(fd) && ramfs_test_resident_pages()==0);
    /* Allocation failure while creating a symlink must remove its inode. */
    ramfs_test_allocation_budget(0);
    assert(ramfs_symlink("target","tmp/link")<0);
    assert(ramfs_stat("tmp/link",&st)<0);
    ramfs_test_allocation_budget(-1);
    assert(!ramfs_symlink("target","tmp/link"));
    assert(ramfs_readlink("tmp/link",(char *)out,6)==6 && !memcmp(out,"target",6));
    assert(!ramfs_unlink("tmp/link") && ramfs_test_resident_pages()==0);
    puts("RAMFS sparse pages / allocation failure / truncate / unlink lifetime PASS");
    return 0;
}
