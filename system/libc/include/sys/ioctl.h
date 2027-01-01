#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_IOCTL_H
#define KILONS_SYS_IOCTL_H
#include "bits/terminal_requests.h"
#include "bits/block_identity.h"
/* Request encoding for declarations in portable software. Kilons device
 * requests retain their own values from bits/terminal_requests.h. */
#ifndef _IO
#define _IOC(dir,type,nr,size) (((unsigned long)(dir)<<30)|((unsigned long)(size)<<16)|((unsigned long)(type)<<8)|(nr))
#define _IO(type,nr) _IOC(0,type,nr,0)
#define _IOR(type,nr,data_type) _IOC(2,type,nr,sizeof(data_type))
#define _IOW(type,nr,data_type) _IOC(1,type,nr,sizeof(data_type))
#define _IOWR(type,nr,data_type) _IOC(3,type,nr,sizeof(data_type))
#endif
#define BLKGETSIZE64 KILONS_BLKGETSIZE64
#define TIOCGPTN KILONS_TIOCGPTN
#define TIOCSPTLCK KILONS_TIOCSPTLCK
#define TIOCGPTLCK KILONS_TIOCGPTLCK
#define TIOCGWINSZ KILONS_TIOCGWINSZ
#define TIOCSWINSZ KILONS_TIOCSWINSZ
#define TIOCSCTTY KILONS_TIOCSCTTY
#define FIONREAD KILONS_FIONREAD
#define TIOCINQ FIONREAD
#define TIOCNOTTY KILONS_TIOCNOTTY
#include "bits/winsize.h"
int ioctl(int,unsigned long,...);
#endif

#ifdef __cplusplus
}
#endif
