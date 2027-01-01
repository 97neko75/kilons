#include "admin.h"
int main(int argc,char **argv)
{
    const char *type="kilofs";int c;
    while((c=getopt(argc,argv,"t:"))!=-1)
        if(c=='t')type=optarg;else return usage("mount [-t kilofs|vfat|exfat|iso9660] [device directory]");
    if(optind==argc){
        for(unsigned i=0;;i++){
            struct kilons_mount_info m;long rc=admin_call(KILONS_SYS_MOUNT_INFO,i,(long)&m,0);
            if(rc<0)return complain("mount");
        if(!rc)break;
            printf("%s (%s)\n",m.path,m.readonly?"ro":"rw");
        }
        return finish_output();
    }
    if(argc-optind!=2)return usage("mount [-t kilofs|vfat|exfat|iso9660] [device directory]");
    unsigned fs=!strcmp(type,"kilofs")?KILONS_FS_KILOFS:!strcmp(type,"vfat") || !strcmp(type,"fat32")?KILONS_FS_FAT32:!strcmp(type,"exfat")?KILONS_FS_EXFAT:!strcmp(type,"iso9660")?KILONS_FS_ISO9660:0;
    if(!fs){dprintf(2,"mount: unsupported filesystem: %s\n",type);return 1;
        }
    return admin_call(KILONS_SYS_MOUNT,(long)argv[optind],(long)argv[optind+1],fs)<0?complain(argv[optind+1]):0;
}
