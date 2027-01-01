#ifndef KILONS_NET_CONTROL_H
#define KILONS_NET_CONTROL_H
#include <stdint.h>
#include "net6.h"
/* Kilons native network administration ABI. IPv4 values use host order,
 * with the first octet in bits 31..24. All structures have fixed widths. */
#define KILONS_SYS_NET_CONTROL 621
#define KILONS_SYS_NET_PING 622
#define KILONS_SYS_NET_PING6 623
#define KILONS_SYS_RESOLVE6 624
#define KILONS_SYS_RESOLVE_PTR 633
#define KILONS_NET_INFO 1
#define KILONS_NET_STATIC 2
#define KILONS_NET_DHCP 3
#define KILONS_NET_INFO6 4
#define KILONS_NET_LINK 5
#define KILONS_NET_ADDR6_ADD 6
#define KILONS_NET_ADDR6_DEL 7
#define KILONS_NET_ROUTES6 8
/* Upper 16 bits select an Ethernet interface, starting at zero. */
#define KILONS_NET_IFACE_SHIFT 16U
#define KILONS_NET_IFACE_COUNT 9
#define KILONS_NET_DEVICE 1U
#define KILONS_NET_UP 2U
struct kilons_net_info {
    uint32_t flags,dhcp_phase,address,mask,gateway,dns,mtu,reserved;
    uint64_t rx_frames,tx_frames,rx_bytes,tx_bytes,invalid_ip,arp_timeouts;
};
struct kilons_net_static { uint32_t address,mask,gateway,dns; };
struct kilons_net_ping_reply { uint32_t address,ttl; uint64_t elapsed_ticks; };
struct kilons_net_addr6 { struct net6_addr address; uint32_t prefix; };
struct kilons_net_ping6_request { struct net6_addr address; uint32_t timeout,reserved; };
struct kilons_net_ping6_reply { uint32_t hop_limit,reserved; uint64_t elapsed_ticks; };
#define KILONS_NET_HZ 100U
#endif
