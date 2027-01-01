#ifndef KILONS_WAYLAND_SERVER_H
#define KILONS_WAYLAND_SERVER_H
#include "wayland_wire.h"
#include <poll.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KWL_MAX_CLIENTS 64
#define KWL_POLL_COUNT (1+KWL_MAX_CLIENTS)
#define KWL_MAX_WIDTH 1024
#define KWL_MAX_HEIGHT 768

struct kwl_server;
struct kwl_surface;

/* commit receives an immutable, tightly packed, straight-alpha ARGB snapshot.
 * Return a positive desktop window token, or zero on failure. The token is
 * passed back on later commits. Popup coordinates are relative to the parent.
 * origin_x and origin_y locate the root inside the composed surface.
 * unmap must release the token. The server owns all surface pointers. */
struct kwl_ops {
    int (*commit)(void *,struct kwl_surface *,int token,const uint32_t *,
                  int width,int height,const char *title,int parent,
                  int x,int y,int popup,int origin_x,int origin_y);
    void (*unmap)(void *,int token);
    void (*title)(void *,int token,const char *);
    void (*interactive)(void *,int token,int resize,uint32_t edges);
    /* width zero restores the desktop cursor, negative hides it. */
    void (*cursor)(void *,const uint32_t *,int width,int height,int hot_x,int hot_y);
};

struct kwl_server *kwl_server_create(const struct kwl_ops *,void *,int,int);
void kwl_server_destroy(struct kwl_server *);
int kwl_server_listen(struct kwl_server *,const char *path);
/* Takes ownership of fd on success. Also useful for embedded connections. */
int kwl_server_add_client(struct kwl_server *,int fd);
/* Register the private Wayland connection inherited by Xwayland. Only this
 * connection may associate wl_surfaces with X11 windows. */
int kwl_server_add_xwayland_client(struct kwl_server *,int fd);
void kwl_server_remove_xwayland_client(struct kwl_server *);
/* Associate the legacy WL_SURFACE_ID with an X11 window. Returns 1 if the
 * surface has not arrived yet, 0 on success, and -1 for an invalid role. */
int kwl_xwayland_associate(struct kwl_server *,uint32_t surface_id,const char *title);
void kwl_xwayland_disassociate(struct kwl_server *,uint32_t surface_id);
/* Modern Xwayland associates windows using a commit-synchronized serial.
 * Return 1 while the matching commit is pending, 0 on success, -1 on error. */
int kwl_xwayland_associate_serial(struct kwl_server *,uint64_t serial,
                                  const char *title,uint32_t *surface_id);
void kwl_xwayland_disassociate_serial(struct kwl_server *,uint64_t serial);
/* Returns the private Xwayland wl_surface ID, or zero for other surfaces. */
uint32_t kwl_xwayland_surface_id(const struct kwl_surface *);
void kwl_server_pollfds(struct kwl_server *,struct pollfd [KWL_POLL_COUNT]);
void kwl_server_dispatch(struct kwl_server *,const struct pollfd [KWL_POLL_COUNT]);
void kwl_server_present(struct kwl_server *,uint32_t time_ms);

void kwl_keyboard_focus(struct kwl_server *,struct kwl_surface *);
void kwl_key_state(struct kwl_server *,uint32_t key,int value);
void kwl_key_send(struct kwl_server *,uint32_t key,int value,uint32_t time_ms);
void kwl_pointer_enter(struct kwl_server *,struct kwl_surface *,int x,int y);
void kwl_pointer_leave(struct kwl_server *,struct kwl_surface *);
void kwl_pointer_leave_root(struct kwl_server *,struct kwl_surface *);
void kwl_pointer_motion(struct kwl_server *,int x,int y,uint32_t time_ms);
void kwl_pointer_button(struct kwl_server *,uint32_t button,int pressed,uint32_t time_ms);
void kwl_pointer_axis(struct kwl_server *,int wheel,uint32_t time_ms);
void kwl_surface_close(struct kwl_server *,struct kwl_surface *);
void kwl_surface_configure(struct kwl_server *,struct kwl_surface *,int width,int height,int resizing);
int kwl_surface_accepts(const struct kwl_surface *,int x,int y);
/* Route coordinates relative to the root, including its subsurfaces. */
void kwl_pointer_route(struct kwl_server *,struct kwl_surface *,int x,int y,uint32_t time_ms);
int kwl_surface_tree_accepts(struct kwl_surface *,int x,int y);

#ifdef __cplusplus
}
#endif

/* kdesktop includes the implementation so its existing build rule remains
 * sufficient. Standalone hosts can define KWL_IMPLEMENTATION in one C file. */
#ifdef KWL_IMPLEMENTATION
#include "wayland_server_impl.h"
#endif
#endif
