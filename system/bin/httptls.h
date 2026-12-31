#ifndef KILONS_HTTPTLS_H
#define KILONS_HTTPTLS_H
#include "common.h"
#include <sys/socket.h>
#include <time.h>
#include <bearssl.h>

/* Each anchor owns a single allocation containing its DN and public key. */
struct anchors {br_x509_trust_anchor *items;size_t count,cap;};
struct cert_decode {
    br_x509_decoder_context decoder;
    unsigned char dn[4096];size_t size;int overflow;
};
static void dn_append(void *context,const void *buf,size_t n)
{
    struct cert_decode *c=context;
    if(n>sizeof c->dn-c->size){c->overflow=1;return;}
    memcpy(c->dn+c->size,buf,n);c->size+=n;
}
static void release_anchors(struct anchors *a)
{
    for(size_t i=0;i<a->count;i++)free(a->items[i].dn.data);
    free(a->items);a->items=NULL;a->count=a->cap=0;
}
static int add_anchor(struct anchors *a,const unsigned char *der,size_t len)
{
    struct cert_decode c={0};br_x509_decoder_init(&c.decoder,dn_append,&c);
    br_x509_decoder_push(&c.decoder,der,len);
    br_x509_pkey *key=br_x509_decoder_get_pkey(&c.decoder);
    if(br_x509_decoder_last_error(&c.decoder) || !key || !br_x509_decoder_isCA(&c.decoder) ||
       c.overflow || !c.size)return 0; /* Unsupported certificates are skipped. */
    size_t n=0,m=0;
    if(key->key_type==BR_KEYTYPE_RSA){n=key->key.rsa.nlen;m=key->key.rsa.elen;}
    else if(key->key_type==BR_KEYTYPE_EC)n=key->key.ec.qlen;
    else return 0;
    if(n>8192 || m>8192 || c.size+n+m>16384)return 0;
    if(a->count==a->cap){
        size_t cap=a->cap?a->cap*2:32;
        if(cap>1024){errno=EOVERFLOW;return -1;}
        void *p=realloc(a->items,cap*sizeof *a->items);if(!p)return -1;
        a->items=p;a->cap=cap;
    }
    unsigned char *mem=malloc(c.size+n+m);if(!mem)return -1;
    memcpy(mem,c.dn,c.size);
    br_x509_trust_anchor *t=&a->items[a->count++];
    memset(t,0,sizeof *t);t->dn.data=mem;t->dn.len=c.size;t->flags=BR_X509_TA_CA;
    t->pkey=*key;
    if(key->key_type==BR_KEYTYPE_RSA){
        memcpy(mem+c.size,key->key.rsa.n,n);memcpy(mem+c.size+n,key->key.rsa.e,m);
        t->pkey.key.rsa.n=mem+c.size;t->pkey.key.rsa.e=mem+c.size+n;
    }else{
        memcpy(mem+c.size,key->key.ec.q,n);t->pkey.key.ec.q=mem+c.size;
    }
    return 0;
}
struct der_buffer {unsigned char data[16384];size_t n;int overflow;};
static void der_append(void *ctx,const void *data,size_t n)
{
    struct der_buffer *b=ctx;
    if(n>sizeof b->data-b->n){b->overflow=1;return;}
    memcpy(b->data+b->n,data,n);b->n+=n;
}
static int load_anchors(struct anchors *a,const char *path)
{
    FILE *f=fopen(path,"r");if(!f)return -1;
    br_pem_decoder_context pem;struct der_buffer der={0};
    br_pem_decoder_init(&pem);
    unsigned char buf[4096];int active=0,result=0;size_t got;
    while((got=fread(buf,1,sizeof buf,f))!=0){
        size_t off=0;
        while(off<got){
            size_t n=br_pem_decoder_push(&pem,buf+off,got-off);off+=n;
            int event=br_pem_decoder_event(&pem);
            if(event==BR_PEM_BEGIN_OBJ){
                active=!strcmp(br_pem_decoder_name(&pem),"CERTIFICATE");der.n=0;der.overflow=0;
                br_pem_decoder_setdest(&pem,active?der_append:NULL,&der);
            }else if(event==BR_PEM_END_OBJ){
                if(active && !der.overflow && add_anchor(a,der.data,der.n)<0){result=-1;goto done;}
                active=0;
            }else if(event==BR_PEM_ERROR){errno=EINVAL;result=-1;goto done;}
            else if(!n){errno=EIO;result=-1;goto done;}
        }
    }
    if(ferror(f) || active || !a->count){errno=EINVAL;result=-1;}
done:
    fclose(f);return result;
}
struct tls_stream {
    br_ssl_client_context client;
    br_x509_minimal_context x509;
    unsigned char buf[BR_SSL_BUFSIZE_BIDI];
    struct anchors anchors;
};
struct transport {int fd;struct tls_stream *tls;};
static void transport_close(struct transport *t)
{
    if(t->tls){release_anchors(&t->tls->anchors);free(t->tls);t->tls=NULL;}
    if(t->fd>=0){close(t->fd);t->fd=-1;}
}
/* Advance TLS record I/O until an application buffer is available. */
static int tls_pump(struct transport *t,unsigned wanted)
{
    br_ssl_engine_context *e=&t->tls->client.eng;
    for(;;){
        unsigned state=br_ssl_engine_current_state(e);
        if(state&BR_SSL_CLOSED){
            int error=br_ssl_engine_last_error(e);
            if(!error)return 0;
            errno=error>=BR_ERR_X509_OK && error<256?EACCES:EIO;
            return -1;
        }
        if(state&BR_SSL_SENDREC){
            size_t len;unsigned char *p=br_ssl_engine_sendrec_buf(e,&len);
            ssize_t n;do{n=send(t->fd,p,len,0);}while(n<0 && errno==EINTR);
            if(n<=0){if(!n)errno=EIO;return -1;}
            br_ssl_engine_sendrec_ack(e,(size_t)n);continue;
        }
        if(state&wanted)return 1;
        if(state&BR_SSL_RECVREC){
            size_t len;unsigned char *p=br_ssl_engine_recvrec_buf(e,&len);
            ssize_t n;do{n=recv(t->fd,p,len,0);}while(n<0 && errno==EINTR);
            /* An unclean TCP EOF is a TLS truncation, even for HTTP/1.0. */
            if(n<=0){if(!n)errno=EIO;return -1;}
            br_ssl_engine_recvrec_ack(e,(size_t)n);continue;
        }
        errno=EIO;return -1;
    }
}
static int tls_start(struct transport *t,const char *host)
{
    /* BearSSL's DNS-name verification is used for names. IP literals are
     * rejected until iPAddress SAN verification is supported. */
    unsigned char ip[16];
    if(inet_pton(AF_INET,host,ip)==1 || inet_pton(AF_INET6,host,ip)==1){errno=ENOTSUP;return -1;}
    const char *ca=getenv("SSL_CERT_FILE");if(!ca || !*ca)ca="/etc/ssl/cert.pem";
    struct tls_stream *s=calloc(1,sizeof *s);if(!s)return -1;
    t->tls=s;
    if(load_anchors(&s->anchors,ca)<0)return -1;
    unsigned char entropy[32];
    if(getentropy(entropy,sizeof entropy)<0)return -1;
    time_t now=time(NULL);if(now<0 || (unsigned long long)now/86400>UINT32_MAX-719528U){errno=EIO;return -1;}
    br_ssl_client_init_full(&s->client,&s->x509,s->anchors.items,s->anchors.count);
    br_ssl_engine_set_versions(&s->client.eng,BR_TLS12,BR_TLS12);
    static const uint16_t suites[]={
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
        BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384
    };
    br_ssl_engine_set_suites(&s->client.eng,suites,sizeof suites/sizeof *suites);
    br_x509_minimal_set_time(&s->x509,(uint32_t)(now/86400)+719528U,(uint32_t)(now%86400));
    br_ssl_engine_set_buffer(&s->client.eng,s->buf,sizeof s->buf,1);
    br_ssl_engine_inject_entropy(&s->client.eng,entropy,sizeof entropy);
    memset(entropy,0,sizeof entropy);
    if(!br_ssl_client_reset(&s->client,host,0)){errno=EIO;return -1;}
    return 0;
}
static ssize_t transport_read(struct transport *t,void *buf,size_t len)
{
    if(!t->tls)return recv(t->fd,buf,len,0);
    int rc=tls_pump(t,BR_SSL_RECVAPP);if(rc<=0)return rc;
    br_ssl_engine_context *e=&t->tls->client.eng;size_t n;
    unsigned char *p=br_ssl_engine_recvapp_buf(e,&n);if(n>len)n=len;
    memcpy(buf,p,n);br_ssl_engine_recvapp_ack(e,n);return (ssize_t)n;
}
static int transport_write(struct transport *t,const void *buf,size_t len)
{
    if(!t->tls)return send_bytes(t->fd,buf,len);
    const unsigned char *src=buf;br_ssl_engine_context *e=&t->tls->client.eng;
    while(len){
        int rc=tls_pump(t,BR_SSL_SENDAPP);if(rc<=0){if(!rc)errno=EIO;return -1;}
        size_t n;unsigned char *p=br_ssl_engine_sendapp_buf(e,&n);if(n>len)n=len;
        memcpy(p,src,n);src+=n;len-=n;br_ssl_engine_sendapp_ack(e,n);
    }
    br_ssl_engine_flush(e,0);
    /* Drain the request record before waiting for the response. */
    while(br_ssl_engine_current_state(e)&BR_SSL_SENDREC){
        size_t n;unsigned char *p=br_ssl_engine_sendrec_buf(e,&n);
        if(send_bytes(t->fd,p,n)<0)return -1;
        br_ssl_engine_sendrec_ack(e,n);
    }
    return 0;
}
#endif
