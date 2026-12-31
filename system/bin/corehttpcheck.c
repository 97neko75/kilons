/* Guest loopback HTTP integration test. Only built into the diagnostic image. */
#include "common.h"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <signal.h>
#include <bearssl.h>
#include "../../tests/fixtures/tls/server_fixture.h"

static int send_text(int fd,const char *s)
{
    return send_bytes(fd,s,strlen(s));
}
static void serve(int listener)
{
    for(int i=0;i<3;i++){
        int fd=accept(listener,NULL,NULL);if(fd<0)_exit(1);
        char request[2048];size_t used=0;
        while(used+1<sizeof request){
            ssize_t n=read(fd,request+used,sizeof request-used-1);
            if(n<=0)_exit(2);
            used+=(size_t)n;request[used]=0;
            if(strstr(request,"\r\n\r\n"))break;
        }
        const char *reply=i==0?
            "HTTP/1.1 302 Found\r\nLocation: /body\r\nContent-Length: 0\r\nConnection: close\r\n\r\n":
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n";
        if(send_text(fd,reply)<0)_exit(3);
        close(fd);
    }
    close(listener);_exit(0);
}
/* A real TLS 1.2 server for guest-only loopback tests. The fixture key is
 * public test data and is never installed in the normal root filesystem. */
static br_ssl_server_context tls_server;
static unsigned char tls_buffer[BR_SSL_BUFSIZE_BIDI];
static br_rsa_private_key server_key={
    2048,fixture_p,sizeof fixture_p,fixture_q,sizeof fixture_q,
    fixture_dp,sizeof fixture_dp,fixture_dq,sizeof fixture_dq,fixture_iq,sizeof fixture_iq
};
static br_x509_certificate server_cert={fixture_cert,sizeof fixture_cert};
static int serve_tls_connection(int fd)
{
    unsigned char entropy[32];
    if(getentropy(entropy,sizeof entropy)<0)return 1;
    br_ssl_server_init_full_rsa(&tls_server,&server_cert,1,&server_key);
    br_ssl_engine_set_buffer(&tls_server.eng,tls_buffer,sizeof tls_buffer,1);
    br_ssl_engine_inject_entropy(&tls_server.eng,entropy,sizeof entropy);
    memset(entropy,0,sizeof entropy);
    if(!br_ssl_server_reset(&tls_server))return 1;
    const char response[]="HTTP/1.1 200 OK\r\nContent-Length: 6\r\nConnection: close\r\n\r\nabcdef";
    char request[2048];size_t used=0,sent=0;int ready=0;
    br_ssl_engine_context *e=&tls_server.eng;
    for(;;){
        unsigned state=br_ssl_engine_current_state(e);
        if(state&BR_SSL_CLOSED)return 1;
        size_t n;unsigned char *buf;
        if(state&BR_SSL_SENDREC){
            buf=br_ssl_engine_sendrec_buf(e,&n);
            if(send_bytes(fd,buf,n)<0)return 1;
            br_ssl_engine_sendrec_ack(e,n);
            if(ready && sent==sizeof response-1)return 0;
        }else if((state&BR_SSL_RECVAPP) && !ready){
            buf=br_ssl_engine_recvapp_buf(e,&n);
            if(n>=sizeof request-used)return 1;
            memcpy(request+used,buf,n);used+=n;request[used]=0;
            br_ssl_engine_recvapp_ack(e,n);
            if(strstr(request,"\r\n\r\n"))ready=1;
        }else if((state&BR_SSL_SENDAPP) && ready && sent<sizeof response-1){
            buf=br_ssl_engine_sendapp_buf(e,&n);
            if(n>sizeof response-1-sent)n=sizeof response-1-sent;
            memcpy(buf,response+sent,n);sent+=n;
            br_ssl_engine_sendapp_ack(e,n);br_ssl_engine_flush(e,0);
        }else if(state&BR_SSL_RECVREC){
            buf=br_ssl_engine_recvrec_buf(e,&n);
            ssize_t got;do{got=read(fd,buf,n);}while(got<0 && errno==EINTR);
            if(got<=0)return 1;
            br_ssl_engine_recvrec_ack(e,(size_t)got);
        }else return 1;
    }
}
static void serve_tls(int listener)
{
    for(int i=0;i<2;i++){
        int fd=accept(listener,NULL,NULL);if(fd<0)_exit(4);
        int rc=serve_tls_connection(fd);close(fd);
        if(rc)_exit(5);
    }
    close(listener);_exit(0);
}
static int client(const char *program,const char *arg,const char *url)
{
    int p[2];if(pipe(p)<0)return 0;
    pid_t child=fork();
    if(!child){
        if(setenv("SSL_CERT_FILE","/usr/share/tests/tls-ca.pem",1)<0)_exit(126);
        close(p[0]);if(dup2(p[1],1)<0)_exit(126);
        close(p[1]);
        if(!strcmp(program,"/bin/wget"))
            execl(program,program,"-q","-O","-",url,(char *)NULL);
        else execl(program,program,arg,url,(char *)NULL);
        _exit(127);
    }
    close(p[1]);if(child<0){close(p[0]);return 0;}
    char buf[32];size_t n=0;
    while(n<sizeof buf){
        ssize_t r=read(p[0],buf+n,sizeof buf-n);
        if(r<0 && errno==EINTR)continue;
        if(r<=0)break;
        n+=(size_t)r;
    }
    close(p[0]);int status;
    while(waitpid(child,&status,0)<0){if(errno!=EINTR)return 0;}
    return WIFEXITED(status) && !WEXITSTATUS(status) && n==6 && !memcmp(buf,"abcdef",6);
}
int main(void)
{
    int fd=socket(AF_INET,SOCK_STREAM,0);if(fd<0)return complain("socket");
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(18080),
                            .sin_addr={.s_addr=htonl(0x7f000001U)}};
    if(bind(fd,(struct sockaddr *)&addr,sizeof addr)<0 || listen(fd,4)<0){
        close(fd);return complain("listen");
    }
    int tlsfd=socket(AF_INET,SOCK_STREAM,0);
    addr.sin_port=htons(18081);
    if(tlsfd<0 || bind(tlsfd,(struct sockaddr *)&addr,sizeof addr)<0 || listen(tlsfd,4)<0){
        close(fd);if(tlsfd>=0)close(tlsfd);return complain("TLS listen");
    }
    pid_t tls_pid=fork();
    if(!tls_pid){close(fd);serve_tls(tlsfd);}
    close(tlsfd);
    if(tls_pid<0){close(fd);return complain("fork TLS");}
    pid_t server=fork();
    if(!server)serve(fd);
    close(fd);if(server<0)return complain("fork");
    int ok=client("/bin/curl","-L","http://127.0.0.1:18080/start") &&
           client("/bin/wget","","http://127.0.0.1:18080/body");
    ok=ok && client("/bin/curl","-L","https://localhost:18081/body") &&
             client("/bin/wget","","https://localhost:18081/body");
    if(!ok){kill(server,SIGKILL);kill(tls_pid,SIGKILL);}
    int tls_status;while(waitpid(tls_pid,&tls_status,0)<0){if(errno!=EINTR)return 1;}
    if(!WIFEXITED(tls_status) || WEXITSTATUS(tls_status))ok=0;
    int status;while(waitpid(server,&status,0)<0){if(errno!=EINTR)return 1;}
    if(!ok || !WIFEXITED(status) || WEXITSTATUS(status)){
        dprintf(2,"corehttpcheck: FAIL\n");return 1;
    }
    puts("corehttpcheck: PASS");return 0;
}
