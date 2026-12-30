#ifndef KILONS_DBUS_SERVICE_H
#define KILONS_DBUS_SERVICE_H
#include "dbus_wire.h"
int kw_bus_method(int,const char *,const char *,const char *,const char *,uint32_t *);
int kw_bus_request_name(int,const char *);
int kw_bus_owner(int,const char *,char [256]);
int kw_bus_match(int,const char *);
#endif
