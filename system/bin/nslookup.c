#include "netcontrol.h"

int main(int argc,char **argv) {
    if(argc!=2)return usage("nslookup host");
    struct addrinfo hints={.ai_family=AF_INET,.ai_socktype=SOCK_STREAM},*result=NULL;
    int rc=getaddrinfo(argv[1],NULL,&hints,&result);
    if(rc){dprintf(2,"nslookup: %s: %s\n",argv[1],gai_strerror(rc));return 1;}
    struct kilons_net_info info;
    if(!net_control(KILONS_NET_INFO,&info,sizeof info) && info.dns) {
        char dns[INET_ADDRSTRLEN];printf("Server: %s\n",net_address(info.dns,dns));
    }
    printf("Name: %s\n",argv[1]);
    for(struct addrinfo *a=result;a;a=a->ai_next) {
        char address[INET_ADDRSTRLEN];
        uint32_t ip=ntohl(((struct sockaddr_in *)a->ai_addr)->sin_addr.s_addr);
        printf("Address: %s\n",net_address(ip,address));
    }
    freeaddrinfo(result);return finish_output();
}
