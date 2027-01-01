#ifndef KILONS_NET_H
#define KILONS_NET_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* Serialized, polled network stack. IPv4 addresses are host-order numbers with the
 * first octet in bits 31..24. Ports and ticks are also in host order.
 * Transmit must copy the frame before returning and must never call back into
 * the stack. All entry points must be serialized by the kernel network lock. */
#define NET_IPV4(a,b,c,d) (((uint32_t)(a)<<24)|((uint32_t)(b)<<16)|((uint32_t)(c)<<8)|(uint32_t)(d))
#define NET_BROADCAST UINT32_C(0xffffffff)
#define NET_LOOPBACK UINT32_C(0x7f000001)
#define NET_HZ 100U
#define NET_MAX_INTERFACES 4U
#define NET_MTU 1500U
#define NET_UDP_MAX 8192U
#define NET_FRAME_MAX 1514U
struct net_device {
    uint8_t mac[6];
    int (*transmit)(void *context,const uint8_t *frame,size_t length);
    void (*poll)(void *context);
    void *context;
};
struct net_config {
    uint32_t address,mask,gateway,dns;
};
#include "../../../include/net6.h"
struct net_peer {
    uint32_t address;
    uint16_t port;
    bool ipv6;
    struct net6_addr v6;
};
int net6_info_get(struct net6_info *);
int net6_routes_get(struct net6_routes *);
int net_link_set(bool up);
bool net_link_up(void);
int net6_address_add(const struct net6_addr *,unsigned prefix);
int net6_address_del(const struct net6_addr *);
int net6_source(const struct net6_addr *destination,struct net6_addr *source);
bool net6_is_local(const struct net6_addr *);
int net6_echo_start(const struct net6_addr *,unsigned timeout);
int net6_echo_result(int handle,uint32_t *hop_limit,uint64_t *elapsed);
void net6_echo_cancel(int handle);
int net_udp6_bind(const struct net6_addr *,uint16_t);
int net_udp6_connect(int,const struct net6_addr *,uint16_t);
int net_udp6_sendto(int,const void *,size_t,const struct net6_addr *,uint16_t);
int net_tcp6_open(void);
int net_tcp6_bind(int,const struct net6_addr *,uint16_t);
int net_tcp6_connect(int,const struct net6_addr *,uint16_t);
#define NET_EVENT_READ  1U
#define NET_EVENT_WRITE 2U
#define NET_EVENT_ERROR 4U
#define NET_EVENT_HUP   8U

/* Return negative Linux-numbered errno on failure. Initialization resets all
 * handles. The device structure is copied. net_receive is called by poll. */
int net_init(const struct net_device *device,uint64_t ticks);
/* Initialize the software loopback before probing physical devices. */
void net_init_loopback(uint64_t ticks);
/* Registration preserves existing interfaces and their protocol state.
 * Index zero is the default interface. Selection is internal to serialized
 * kernel operations and must be restored after a scoped operation. */
int net_register(const struct net_device *,uint64_t ticks);
unsigned net_interface_count(void);
unsigned net_current_index(void);
int net_context_select(unsigned index);
int net_interface_find4(uint32_t address);
int net_interface_find6(const struct net6_addr *address);
int net_route4(uint32_t destination);
int net_route6(const struct net6_addr *destination);
bool net_has_device(void);
bool net_is_loopback(uint32_t address);
bool net_ready(void);
void net_poll(uint64_t ticks);
void net_receive(const void *frame,size_t length);
void net_config_set(const struct net_config *config);
struct net_config net_config_get(void);
/* Validate a static IPv4 configuration before replacing a DHCP lease. */
int net_config_static(const struct net_config *config);
enum net_dhcp_phase {
    NET_DHCP_OFF, NET_DHCP_SELECT, NET_DHCP_REQUEST, NET_DHCP_BOUND,
    NET_DHCP_RENEW, NET_DHCP_REBIND
};
enum net_dhcp_phase net_dhcp_phase(void);
struct net_counters {
    uint64_t rx_frames,tx_frames,rx_bytes,tx_bytes,invalid_ip,arp_timeouts;
};
struct net_counters net_counters_get(void);
struct net_echo_reply { uint32_t address,ttl; uint64_t elapsed_ticks; };
/* Echo probes are bounded and must be cancelled after use, including errors.
 * result returns -EAGAIN while waiting, -ETIMEDOUT at the deadline. */
int net_echo_start(uint32_t address,unsigned timeout_ticks);
int net_echo_result(int handle,struct net_echo_reply *reply);
void net_echo_cancel(int handle);

/* Datagram handles are independent of file descriptors. Port zero selects an
 * ephemeral port. A successful send is atomic. A bounded queue holds packets
 * during ARP resolution or device congestion; -EAGAIN means retry after poll.
 * recv returns one datagram, including
 * zero-length datagrams. Short buffers discard the remainder unless peek. */
int net_udp_bind(uint32_t address,uint16_t port);
int net_udp_name(int handle,struct net_peer *local);
int net_udp_connect(int handle,uint32_t address,uint16_t port);
int net_udp_sendto(int handle,const void *data,size_t length,uint32_t address,uint16_t port);
int net_udp_recvfrom(int handle,void *data,size_t capacity,struct net_peer *source,bool peek);
int net_udp_events(int handle);
/* Read and clear the pending asynchronous error (zero when none). */
int net_udp_take_error(int handle);
void net_udp_close(int handle);

enum net_tcp_state {
    NET_TCP_CLOSED, NET_TCP_BOUND, NET_TCP_LISTEN, NET_TCP_SYN_SENT,
    NET_TCP_SYN_RECEIVED, NET_TCP_ESTABLISHED, NET_TCP_FIN_WAIT_1,
    NET_TCP_FIN_WAIT_2, NET_TCP_CLOSE_WAIT, NET_TCP_CLOSING,
    NET_TCP_LAST_ACK, NET_TCP_TIME_WAIT, NET_TCP_ERROR
};
/* Stream operations are nonblocking. connect returns -EINPROGRESS when
 * initiated; status reports the eventual error (negative errno), or zero.
 * send/recv return bytes or a negative errno. recv returns 0 after peer FIN
 * and all buffered bytes have been consumed. */
int net_tcp_open(void);
int net_tcp_bind(int handle,uint32_t address,uint16_t port);
int net_tcp_listen(int handle,unsigned backlog);
int net_tcp_connect(int handle,uint32_t address,uint16_t port);
int net_tcp_accept(int handle,struct net_peer *remote);
int net_tcp_status(int handle,enum net_tcp_state *state);
/* Readiness bit mask for poll/select, or a negative errno for a bad handle. */
int net_tcp_events(int handle);
int net_tcp_name(int handle,struct net_peer *local,struct net_peer *remote);
int net_tcp_send(int handle,const void *data,size_t length);
int net_tcp_recv(int handle,void *data,size_t capacity,bool peek);
int net_tcp_shutdown(int handle);
void net_tcp_close(int handle);

/* DHCP runs asynchronously and renews leases. DNS handles remain valid until
 * cancelled, including after completion. result returns 0, -EAGAIN, or an
 * error. DNS accepts an ASCII hostname, and returns an IPv4 address. */
void net_dhcp_start(void);
void net_dhcp_stop(void);
int net_dns_start(const char *name);
int net_dns6_start(const char *name);
int net_dnsptr_start(const char *name);
int net_dnsptr_result(int handle,char *name,size_t capacity);
int net_dns6_result(int handle,struct net6_addr *address);
int net_dns_result(int handle,uint32_t *address);
void net_dns_cancel(int handle);

/* Intel 82540EM PCI driver. Probe after physical memory/heap initialization.
 * A successful probe initializes the stack and starts DHCP. */
int e1000_init(uint64_t ticks);
int pcnet_init(uint64_t ticks);
#endif
