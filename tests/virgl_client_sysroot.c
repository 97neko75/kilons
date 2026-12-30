/* Compile and link against the installed headers and static archive. */
#include <kilons/gui/virgl_client.h>
#include <kilons/gui/virgl_pipeline.h>

int main(void) {
    virgl_client *client=virgl_client_open(NULL);
    if(!client)return 1;
    struct kgpu_submit stream;
    struct kv3_encoder encoder;
    kv3_begin(&encoder,&stream);
    int result=kv3_clear(&encoder,0,0,0,1);
    if(!result)result=virgl_client_submit(client,stream.words,stream.count,NULL);
    if(virgl_client_close(client)<0)result=-1;
    return result<0;
}
