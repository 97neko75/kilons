#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_IOCTL_H
#define KILONS_SYS_IOCTL_H
#include "bits/terminal.h"
#include "bits/block_identity.h"
#define BLKGETSIZE64 KILONS_BLKGETSIZE64
#define TIOCGPTN KILONS_TIOCGPTN
#define TIOCSPTLCK KILONS_TIOCSPTLCK
#define TIOCGPTLCK KILONS_TIOCGPTLCK
#define TIOCGWINSZ KILONS_TIOCGWINSZ
#define TIOCSWINSZ KILONS_TIOCSWINSZ
#define TIOCSCTTY KILONS_TIOCSCTTY
#include "bits/winsize.h"
int ioctl(int,unsigned long,...);
#endif

#ifdef __cplusplus
}
#endif
