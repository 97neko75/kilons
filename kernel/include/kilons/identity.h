#ifndef KILONS_IDENTITY_H
#define KILONS_IDENTITY_H

/* Initial userspace session identity. The local display and input devices
 * are owned by this user so the desktop can run without root privileges. */
#define KILONS_SESSION_UID 1000U
#define KILONS_SESSION_GID 1000U

#endif
