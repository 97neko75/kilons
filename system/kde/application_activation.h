#ifndef KILONS_APPLICATION_ACTIVATION_H
#define KILONS_APPLICATION_ACTIVATION_H
/* Invoke org.freedesktop.Application on an already registered service.
 * Returns zero only after the application acknowledges the request. */
int kd_dbus_activate(const char *desktop_id,const char *const *files,
                     const char *const *uris);
#endif
