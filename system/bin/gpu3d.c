/* Render a virgl triangle and present its readback via fbdev. */
#include <sys/fb.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "../gui/virgl_client.h"
#include "../gui/virgl_triangle.h"

int main(void) {
    enum {W=320,H=240};
    struct kgpu_submit commands;
    struct kgpu_caps caps;
    float vertices[24];
    unsigned char *pixels=NULL;
    int result=1;
    virgl_client *gpu=virgl_client_open(NULL);
    if(!gpu){perror("open /dev/gpu0 (use QEMU virtio-vga-gl)");return 1;}
    if(virgl_client_get_caps(gpu,&caps)<0)goto fail;
    printf("virgl capset %u version %u, %u bytes\n",caps.id,caps.version,caps.size);
    if(virgl_client_resource_create(gpu,2,W,H,KGPU_BGRA8)<0 ||
       virgl_client_resource_create(gpu,3,sizeof vertices,1,KGPU_BUFFER)<0)goto fail;
    kgpu_triangle_vertices(vertices);
    if(virgl_client_resource_write(gpu,3,0,vertices,sizeof vertices)<0 ||
       virgl_client_resource_transfer(gpu,3,KGPU_TO_HOST)<0)goto fail;
    if(kgpu_triangle_commands(&commands,W,H)<0){errno=EINVAL;goto fail;}
    if(virgl_client_submit(gpu,commands.words,commands.count,NULL)<0 ||
       virgl_client_resource_transfer(gpu,2,KGPU_FROM_HOST)<0)goto fail;
    pixels=malloc(W*H*4);
    if(!pixels || virgl_client_resource_read(gpu,2,0,pixels,W*H*4)<0)goto fail;
    /* Validate a pixel inside the triangle differs from the clear color. */
    if(!memcmp(pixels+(H/2*W+W/2)*4,pixels,3)) {
        puts("triangle readback failed");
        goto done;
    }
    int fb=open("/dev/fb0",O_RDWR);
    if(fb>=0) {
        struct fb_var_screeninfo var;
        struct fb_fix_screeninfo fix;
        if(ioctl(fb,FBIOGET_VSCREENINFO,&var)==0 && ioctl(fb,FBIOGET_FSCREENINFO,&fix)==0 &&
           var.bits_per_pixel==32 && var.red.offset==16 && var.green.offset==8 &&
           var.blue.offset==0 && var.xres>=W+32 && var.yres>=H+32) {
            for(unsigned y=0;y<H;y++) {
                if(lseek(fb,(long)(y+32)*fix.line_length+32*4,SEEK_SET)<0 ||
                   write(fb,pixels+y*W*4,W*4)!=W*4)break;
            }
        }
        close(fb);
    }
    result=0;
    goto done;
fail:
    perror("virgl");
done:
    free(pixels);
    if(virgl_client_close(gpu)<0) {
        perror("close virgl");
        result=1;
    }
    if(!result)puts("virgl 3D triangle readback PASS");
    return result;
}
