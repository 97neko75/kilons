#include "virgl_client.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define RESOURCE_COUNT (VIRGL_CLIENT_RESOURCE_ID_MAX - VIRGL_CLIENT_RESOURCE_ID_MIN + 1U)

struct resource {
    size_t size;
    uint32_t id;
};

struct virgl_client {
    int fd;
    pid_t owner;
    struct kgpu_caps caps;
    struct resource resources[RESOURCE_COUNT];
};

static int fail(int error) {
    errno=error;
    return -1;
}

static int check_client(const virgl_client *client) {
    if(!client)return fail(EINVAL);
    if(client->owner!=getpid())return fail(EPERM);
    return 0;
}

static struct resource *find_resource(virgl_client *client, uint32_t id) {
    if(id<VIRGL_CLIENT_RESOURCE_ID_MIN || id>VIRGL_CLIENT_RESOURCE_ID_MAX)return NULL;
    struct resource *r=&client->resources[id-VIRGL_CLIENT_RESOURCE_ID_MIN];
    return r->id==id?r:NULL;
}

virgl_client *virgl_client_open(const char *path) {
    virgl_client *client=calloc(1,sizeof *client);
    if(!client)return NULL;
    client->fd=open(path?path:"/dev/gpu0",O_RDWR|O_CLOEXEC);
    if(client->fd<0) {
        int saved=errno;
        free(client);
        errno=saved;
        return NULL;
    }
    client->owner=getpid();
    if(ioctl(client->fd,KGPU_GET_CAPS,&client->caps)<0)goto failed;
    if(!client->caps.id || !client->caps.size || client->caps.size>KGPU_CAP_BYTES) {
        errno=EIO;
        goto failed;
    }
    return client;

failed: {
        int saved=errno;
        close(client->fd);
        free(client);
        errno=saved;
        return NULL;
    }
}

int virgl_client_close(virgl_client *client) {
    if(!client)return fail(EINVAL);
    int saved=0;
    /* An inherited descriptor refers to the parent's session. The child only
     * releases its descriptor and its own copy of the bookkeeping. */
    if(client->owner==getpid()) {
        for(unsigned i=0;i<RESOURCE_COUNT;i++) {
            if(client->resources[i].id &&
               virgl_client_resource_destroy(client,client->resources[i].id)<0 && !saved)
                saved=errno;
        }
    }
    if(close(client->fd)<0 && !saved)saved=errno;
    free(client);
    return saved?fail(saved):0;
}

int virgl_client_get_caps(virgl_client *client, struct kgpu_caps *caps) {
    if(check_client(client)<0)return -1;
    if(!caps)return fail(EINVAL);
    *caps=client->caps;
    return 0;
}

int virgl_client_resource_create(virgl_client *client, uint32_t id,
                                 uint32_t width, uint32_t height, uint32_t format) {
    if(check_client(client)<0)return -1;
    if(id<VIRGL_CLIENT_RESOURCE_ID_MIN || id>VIRGL_CLIENT_RESOURCE_ID_MAX ||
       !width || !height)return fail(EINVAL);
    if(find_resource(client,id))return fail(EEXIST);
    size_t size;
    if(format==KGPU_BUFFER) {
        if(height!=1 || width>VIRGL_CLIENT_MAX_BUFFER_BYTES)return fail(EINVAL);
        size=width;
    } else {
        if((format!=KGPU_BGRA8 && format!=KGPU_BGRX8 && format!=KGPU_RGBA8 &&
            format!=KGPU_Z24S8) ||
           width>VIRGL_CLIENT_MAX_TEXTURE_DIMENSION ||
           height>VIRGL_CLIENT_MAX_TEXTURE_DIMENSION ||
           width>KGPU_MAX_PIXELS/height)return fail(EINVAL);
        size=(size_t)width*height*4U;
    }
    struct kgpu_texture request={id,width,height,format};
    if(ioctl(client->fd,KGPU_CREATE_TEXTURE,&request)<0)return -1;
    struct resource *r=&client->resources[id-VIRGL_CLIENT_RESOURCE_ID_MIN];
    *r=(struct resource){size,id};
    return 0;
}

int virgl_client_resource_destroy(virgl_client *client, uint32_t id) {
    if(check_client(client)<0)return -1;
    struct resource *r=find_resource(client,id);
    if(!r)return fail(EINVAL);
    struct kgpu_destroy request={id};
    if(ioctl(client->fd,KGPU_DESTROY,&request)<0)return -1;
    *r=(struct resource){0};
    return 0;
}

int virgl_client_resource_transfer(virgl_client *client, uint32_t id, uint32_t direction) {
    if(check_client(client)<0)return -1;
    if(!find_resource(client,id) ||
       (direction!=KGPU_TO_HOST && direction!=KGPU_FROM_HOST))return fail(EINVAL);
    struct kgpu_transfer request={id,direction};
    return ioctl(client->fd,KGPU_TRANSFER,&request)<0?-1:0;
}

static int backing_io(virgl_client *client, uint32_t id, size_t offset,
                      void *read_data, const void *write_data, size_t size, int writing) {
    if(check_client(client)<0)return -1;
    struct resource *r=find_resource(client,id);
    if(!r || offset>r->size || size>r->size-offset ||
       (size && !(writing?write_data:read_data)))return fail(EINVAL);
    struct kgpu_chunk chunk={0};
    size_t done=0;
    while(done<size) {
        size_t n=size-done;
        if(n>KGPU_CHUNK)n=KGPU_CHUNK;
        chunk.id=id;
        chunk.offset=(uint32_t)(offset+done);
        chunk.size=(uint32_t)n;
        if(writing) {
            memset(chunk.data,0,sizeof chunk.data);
            memcpy(chunk.data,(const uint8_t *)write_data+done,n);
        }
        if(ioctl(client->fd,writing?KGPU_WRITE:KGPU_READ,&chunk)<0)return -1;
        if(!writing)memcpy((uint8_t *)read_data+done,chunk.data,n);
        done+=n;
    }
    return 0;
}

int virgl_client_resource_read(virgl_client *client, uint32_t id, size_t offset,
                               void *data, size_t size) {
    return backing_io(client,id,offset,data,NULL,size,0);
}

int virgl_client_resource_write(virgl_client *client, uint32_t id, size_t offset,
                                const void *data, size_t size) {
    return backing_io(client,id,offset,NULL,data,size,1);
}

int virgl_client_submit(virgl_client *client, const uint32_t *words, size_t count,
                        size_t *submitted) {
    if(submitted)*submitted=0;
    if(check_client(client)<0)return -1;
    if(!words || !count || count>SIZE_MAX/sizeof *words)return fail(EINVAL);

    /* Check the complete stream before submitting any part of it. */
    for(size_t pos=0;pos<count;) {
        size_t n=(words[pos]>>16)+1U;
        if(n>KGPU_MAX_WORDS)return fail(E2BIG);
        if(n>count-pos)return fail(EINVAL);
        pos+=n;
    }

    struct kgpu_submit request;
    size_t pos=0;
    while(pos<count) {
        size_t batch=0;
        while(pos+batch<count) {
            size_t n=(words[pos+batch]>>16)+1U;
            if(n>KGPU_MAX_WORDS-batch)break;
            batch+=n;
        }
        request.count=(uint32_t)batch;
        /* The ioctl copies the full structure, including unused dwords. */
        memset(request.words,0,sizeof request.words);
        memcpy(request.words,words+pos,batch*sizeof *words);
        if(ioctl(client->fd,KGPU_SUBMIT,&request)<0)return -1;
        pos+=batch;
        if(submitted)*submitted=pos;
    }
    return 0;
}
