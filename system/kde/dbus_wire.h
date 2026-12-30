#ifndef KILONS_DBUS_WIRE_H
#define KILONS_DBUS_WIRE_H
#include <stddef.h>
#include <stdint.h>
#define KW_MAX 65536
struct kw_buf {unsigned char data[KW_MAX];size_t pos;int ok;};
struct kw_reader {const unsigned char *data;size_t size,pos;int little,ok;};
struct kw_message {
    unsigned type,flags;uint32_t serial,reply;
    char path[256],interface[256],member[256],sender[256],signature[256];
    struct kw_reader body;
};
void kw_start(struct kw_buf *,unsigned,uint32_t);
void kw_align(struct kw_buf *,size_t);
void kw_byte(struct kw_buf *,unsigned);
void kw_u32(struct kw_buf *,uint32_t);
void kw_string(struct kw_buf *,const char *,int);
void kw_field(struct kw_buf *,unsigned,char,const char *);
void kw_field_u32(struct kw_buf *,unsigned,uint32_t);
size_t kw_header_end(struct kw_buf *);
int kw_finish(struct kw_buf *,size_t);
int kw_parse(const unsigned char *,size_t,struct kw_message *);
int kw_read_u32(struct kw_reader *,uint32_t *);
int kw_read_string(struct kw_reader *,char *,size_t,int);
int kw_skip(struct kw_reader *,const char *);
int kw_read_actions(struct kw_reader *,char [][2][64],size_t);
int kw_connect(void);
int kw_send(int,const struct kw_buf *);
int kw_receive(int,unsigned char *,size_t,struct kw_message *);
uint32_t kw_serial(void);
#endif
