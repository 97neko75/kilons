#ifndef KILONS_NET_CONTROL_H
#define KILONS_NET_CONTROL_H
#include <stdint.h>
/* Kilons native network administration ABI. IPv4 values use host order,
 * with the first octet in bits 31..24. All structures have fixed widths. */
#define KILONS_SYS_NET_CONTROL 621
#define KILONS_SYS_NET_PING 622
#define KILONS_NET_INFO 1
#define KILONS_NET_STATIC 2
#define KILONS_NET_DHCP 3
#define KILONS_NET_DEVICE 1U
struct kilons_net_info {
    uint32_t flags,dhcp_phase,address,mask,gateway,dns,mtu,reserved;
    uint64_t rx_frames,tx_frames,rx_bytes,tx_bytes,invalid_ip,arp_timeouts;
};
struct kilons_net_static { uint32_t address,mask,gateway,dns; };
struct kilons_net_ping_reply { uint32_t address,ttl; uint64_t elapsed_ticks; };
#define KILONS_NET_HZ 100U
#endif
