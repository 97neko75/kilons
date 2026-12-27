#include "../system/gui/client.h"
#include <assert.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    char source[KG_CLIPBOARD_MAX],result[KG_CLIPBOARD_MAX];
    size_t length=0;
    uint32_t before=0,after=0,readback=0;
    assert(kg_clipboard_get(result,sizeof result,&length,&before)==0);
    struct kg_client window;
    assert(kg_client_open(&window,"Clipboard test",80,48)==0);
    for(size_t i=0;i<sizeof source;i++)source[i]=(char)('a'+i%26);
    assert(kg_clipboard_set(source,sizeof source,&after)==0 && after!=before);
    assert(kg_clipboard_get(result,sizeof result,&length,&readback)==0);
    assert(length==sizeof source && readback==after && !memcmp(source,result,length));
    assert(kg_clipboard_set(source,sizeof source+1,&readback)<0);
    assert(kg_clipboard_get(result,1,&length,&readback)<0);
    int notified=0;
    for(int tries=0;tries<16 && !notified;tries++) {
        struct pollfd p={window.fd,POLLIN,0};
        if(poll(&p,1,1000)<=0)continue;
        struct kg_message event;
        int rc;
        while((rc=kg_client_event(&window,&event))>0)
            if(event.type==KG_EVENT_CLIPBOARD && (uint32_t)event.a==after)notified=1;
        assert(rc>=0);
    }
    assert(notified);
    assert(kg_clipboard_set(NULL,0,&readback)==0);
    assert(kg_clipboard_get(result,sizeof result,&length,&readback)==0 && length==0);
    kg_client_close(&window);
    puts("Desktop clipboard bounds, persistence and notification PASS");
}
