#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_TERMIOS_H
#define KILONS_TERMIOS_H
#include <sys/types.h>
#include "bits/terminal.h"
#include "bits/winsize.h"

int tcgetwinsize(int,struct winsize *);
int tcsetwinsize(int,const struct winsize *);
int tcgetattr(int,struct termios *);
int tcsetattr(int,int,const struct termios *);
int tcdrain(int);
int tcflush(int,int);
pid_t tcgetpgrp(int);
int tcsetpgrp(int,pid_t);
pid_t tcgetsid(int);
speed_t cfgetispeed(const struct termios *);
speed_t cfgetospeed(const struct termios *);
int cfsetispeed(struct termios *,speed_t);
int cfsetospeed(struct termios *,speed_t);
#endif

#ifdef __cplusplus
}
#endif
