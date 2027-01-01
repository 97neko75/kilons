#include <kilons/exec_args.h>
#include <kilons/kerrno.h>
#include <limits.h>

/* Copy into kernel memory while the old mapping is still valid. */
static int append_vector(struct exec_args *args,const struct vm_space *source,uint64_t vector) {
    if(!vector)return 0;
    for(;;) {
        uint64_t ptr;
        if(vector>UINT64_MAX-sizeof ptr)return -K_EFAULT;
        if(!vm_space_copyin(source,&ptr,vector,sizeof ptr))return -K_EFAULT;
        if(!ptr)return 0;
        if(args->count>UINT_MAX/sizeof ptr-1U)return -7;
        size_t pointer_bytes=((size_t)args->count+1U)*sizeof ptr;
        for(;;) {
            if(args->used>=EXEC_ARG_BYTES || pointer_bytes>=EXEC_ARG_BYTES-args->used)return -7;
            size_t n=EXEC_ARG_BYTES-args->used-pointer_bytes;
            size_t page_left=4096U-(size_t)(ptr&4095U);
            if(n>page_left)n=page_left;
            if(!vm_space_copyin(source,args->text+args->used,ptr,n))return -K_EFAULT;
            size_t j=0;
            while(j<n && args->text[args->used+j])j++;
            if(j<n) { args->used+=(unsigned)j+1U; break; }
            args->used+=(unsigned)n;
            if(ptr>UINT64_MAX-n)return -K_EFAULT;
            ptr+=n;
        }
        args->count++;
        if(vector>UINT64_MAX-sizeof ptr)return -K_EFAULT;
        vector+=sizeof ptr;
    }
}
int exec_args_read(struct exec_args *args,const struct vm_space *source,uint64_t argv,uint64_t envp) {
    if(!args||!source)return -K_EFAULT;
    args->used=0;
    args->count=0;
    int rc=append_vector(args,source,argv);
    if(rc<0)return rc;
    args->argc=args->count;
    return append_vector(args,source,envp);
}
int exec_args_script(struct exec_args *args,const char *interpreter,const char *option,const char *script) {
    static struct exec_args result;
    if(!args || !interpreter || !script || args->argc>args->count || args->used>EXEC_ARG_BYTES)return -K_EFAULT;
    result.argc=result.count=result.used=0;
    const char *prefix[]={interpreter,option,script};
    for(unsigned i=0;i<3;i++)if(prefix[i]) {
        const char *p=prefix[i];
        do {
            if(result.used+(result.count+1)*sizeof(uint64_t)>=EXEC_ARG_BYTES)return -7;
            result.text[result.used++]=*p;
        } while(*p++);
        result.count++;
    }
    unsigned pos=0;
    for(unsigned i=0;i<args->count;i++) {
        unsigned begin=pos;
        do {if(pos>=args->used)return -K_EFAULT;} while(args->text[pos++]);
        if(i==0 && args->argc)continue;
        unsigned n=pos-begin;
        if(result.used+n+(result.count+1)*sizeof(uint64_t)>EXEC_ARG_BYTES)return -7;
        for(unsigned j=0;j<n;j++)result.text[result.used++]=args->text[begin+j];
        result.count++;
    }
    result.argc=2+(option!=NULL)+(args->argc?args->argc-1:0);
    *args=result;
    return 0;
}
bool exec_args_stack(const struct exec_args *args,struct vm_space *space,uint64_t top,uint64_t *rsp) {
    return exec_args_stack_aux(args,space,top,rsp,NULL,0);
}
bool exec_args_stack_aux(const struct exec_args *args,struct vm_space *space,uint64_t top,
                         uint64_t *rsp,const struct exec_aux *aux,unsigned count) {
    if(!args||!space||!rsp || args->used>EXEC_ARG_BYTES || args->argc>args->count)return false;
    if(count>20 || (count && !aux))return false;
    uint64_t header=((uint64_t)args->count+5U+2U*count)*sizeof(uint64_t);
    if(top<args->used) return false;
    uint64_t strings=top-args->used;
    if(strings<header)return false;
    uint64_t frame=(strings-header) & ~UINT64_C(15);
    if(args->used && !vm_space_copyout(space,strings,args->text,args->used))return false;
    uint64_t argc=args->argc;
    if(!vm_space_copyout(space,frame,&argc,sizeof argc))return false;
    uint64_t slot=frame+sizeof argc;
    unsigned offset=0;
    for(unsigned i=0;i<=args->count;i++) {
        uint64_t zero=0;
        if(i==args->argc) {
            if(!vm_space_copyout(space,slot,&zero,sizeof zero))return false;
            slot+=sizeof zero;
        }
        if(i==args->count)break;
        if(offset>=args->used)return false;
        uint64_t address=strings+offset;
        if(!vm_space_copyout(space,slot,&address,sizeof address))return false;
        slot+=sizeof address;
        do {
            if(offset>=args->used)return false;
        } while(args->text[offset++]);
    }
    uint64_t zero=0;
    if(!vm_space_copyout(space,slot,&zero,sizeof zero))return false; /* envp terminator */
    slot+=sizeof zero;
    if(count && !vm_space_copyout(space,slot,aux,count*sizeof *aux))return false;
    slot+=count*sizeof *aux;
    struct exec_aux end={0};
    if(!vm_space_copyout(space,slot,&end,sizeof end))return false;
    *rsp=frame;
    return true;
}
