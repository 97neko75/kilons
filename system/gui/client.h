#ifndef KILONS_GUI_CLIENT_H
#define KILONS_GUI_CLIENT_H
#include "protocol.h"
#ifdef __cplusplus
extern "C" {
#endif
struct kg_client {int fd;struct kg_message pending;size_t received;};
int kg_client_open(struct kg_client *,const char *,int,int);
int kg_client_present(struct kg_client *,struct kg_surface,struct kg_rect);
int kg_client_activate(struct kg_client *);
int kg_client_move(struct kg_client *,int,int);
int kg_client_resize(struct kg_client *,int,int);
int kg_client_screen(int *,int *);
int kg_client_title(struct kg_client *,const char *);
int kg_client_event(struct kg_client *,struct kg_message *); /* 1 event, 0 none, -1 closed/error */
/* UTF-8 text, up to KG_CLIPBOARD_MAX bytes. Generation is returned on success. */
int kg_clipboard_get(char *,size_t,size_t *,uint32_t *);
int kg_clipboard_set(const char *,size_t,uint32_t *);
void kg_client_close(struct kg_client *);
#ifdef __cplusplus
}
#endif
#endif
