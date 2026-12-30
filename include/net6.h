#ifndef KILONS_NET6_H
#define KILONS_NET6_H
#include <stdint.h>
struct net6_addr { uint8_t bytes[16]; };
#define NET6_ADDR_SLOTS 4U
#define NET6_NEIGH_SLOTS 16U
enum net6_address_state { NET6_UNUSED, NET6_TENTATIVE, NET6_PREFERRED, NET6_DEPRECATED, NET6_DUPLICATE };
enum net6_neighbor_state { NET6_INCOMPLETE=1, NET6_REACHABLE, NET6_STALE, NET6_DELAY, NET6_PROBE };
struct net6_address_info {
    struct net6_addr address;
    uint64_t valid_until,preferred_until; /* absolute ticks, UINT64_MAX for infinite */
    uint8_t prefix,state;
};
struct net6_neighbor_info {
    struct net6_addr address;
    uint8_t mac[6],state,reserved;
};
struct net6_info {
    uint32_t flags,mtu;
    uint8_t mac[6],prefix_length,reserved;
    struct net6_addr router,prefix;
    uint64_t router_until;
    struct net6_address_info addresses[NET6_ADDR_SLOTS];
    struct net6_neighbor_info neighbors[NET6_NEIGH_SLOTS];
};
#define NET_LINK_PRESENT 1U
#define NET_LINK_UP 2U
#endif
