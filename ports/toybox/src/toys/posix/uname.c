/* uname.c - return system name
 *
 * Copyright 2008 Rob Landley <rob@landley.net>
 *
 * See https://pubs.opengroup.org/onlinepubs/9699919799/utilities/uname.html

USE_UNAME(NEWTOY(uname, "paomvrns", TOYFLAG_BIN))
USE_ARCH(NEWTOY(arch, 0, TOYFLAG_USR|TOYFLAG_BIN))

config ARCH
  bool "arch"
  default y
  help
    usage: arch

    Print machine (hardware) name, same as uname -m.

config UNAME
  bool "uname"
  default y
  help
    usage: uname [-asnrvmo]

    Print system information.

    -s	System name
    -n	Network (domain) name
    -r	Kernel Release number
    -v	Kernel Version
    -m	Machine (hardware) name
    -a	All of the above (in order)

    -o	Userspace type
*/

#define FOR_uname
#define FORCE_FLAGS
#include "toys.h"

void uname_main(void)
{
  struct utsname id;
  const char *fields[6];
  int selected[6], count = 0;

  if (uname(&id)) perror_exit("uname");
  fields[0] = id.sysname; fields[1] = id.nodename;
  fields[2] = id.release; fields[3] = id.version;
  fields[4] = id.machine; fields[5] = "kilons";
  selected[0] = FLAG(s); selected[1] = FLAG(n); selected[2] = FLAG(r);
  selected[3] = FLAG(v); selected[4] = FLAG(m); selected[5] = FLAG(o);
  if (!toys.optflags) selected[0] = 1;
  if (FLAG(a)) for (int i = 0; i < 6; i++) selected[i] = 1;
  for (int i = 0; i < 6; i++) if (selected[i])
    printf("%s%s", count++ ? " " : "", fields[i]);
  if (FLAG(p)) printf("%sunknown", count ? " " : "");
  putchar('\n');
}
