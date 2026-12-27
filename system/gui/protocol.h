#ifndef KILONS_GUI_PROTOCOL_H
#define KILONS_GUI_PROTOCOL_H
#include <stdint.h>
#include <stddef.h>
#include "graphics.h"
/* Local stream protocol. Every word and pixel is little-endian (amd64).
 * Payloads are bounded to one tile, so a slow client cannot force allocation
 * of an unbounded receive buffer. One connection owns one window. */
#define KG_MAGIC UINT32_C(0x4b473031)
#define KG_MAX_W 1024
#define KG_MAX_H 768
#define KG_TITLE 63
#define KG_TILE_W 64
#define KG_TILE_H 16
#define KG_PAYLOAD (KG_TILE_W*KG_TILE_H*4)
#define KG_CLIPBOARD_MAX KG_PAYLOAD
enum {KG_CREATE=1,KG_TILE=2,KG_TITLE_SET=3,KG_CLOSE=4,KG_RESIZE=5,KG_QUERY=6,KG_MOVE=7,KG_ACTIVATE=8,
      KG_CLIPBOARD_GET=9,
      KG_EVENT_KEY=10,KG_EVENT_POINTER=11,KG_EVENT_CLOSE=12,KG_EVENT_FOCUS=13,KG_EVENT_SCREEN=14,KG_EVENT_CONFIGURE=15,
      KG_EVENT_ENTER=16,KG_EVENT_LEAVE=17,KG_EVENT_WHEEL=18,KG_CLIPBOARD_SET=19,
      KG_EVENT_CLIPBOARD=20,KG_CLIPBOARD_REPLY=21};
struct kg_message {uint32_t magic,type;int32_t a,b,c,d;uint32_t bytes;};
#ifdef __cplusplus
static_assert(sizeof(struct kg_message)==28,"graphics protocol header");
#else
_Static_assert(sizeof(struct kg_message)==28,"graphics protocol header");
#endif
#ifndef KG_SOCKET
#define KG_SOCKET "/tmp/kilons-display.sock"
#endif
#ifdef KG_HOST_TEST
#include <stdlib.h>
/* Hosted integration tests use a private socket inside their temporary directory. */
static inline const char *kg_socket_path(void) {
    const char *path=getenv("KILONS_TEST_SOCKET");
    return path && *path?path:KG_SOCKET;
}
#else
static inline const char *kg_socket_path(void) {return KG_SOCKET;}
#endif
#endif
