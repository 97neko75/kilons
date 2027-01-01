#ifndef KILONS_TERMINAL_H
#define KILONS_TERMINAL_H
/* Terminal ioctl numbers shared with the PTY driver. */
#define KILONS_FIONREAD 0x541bUL
#define KILONS_TIOCNOTTY 0x5422UL
#define KILONS_TIOCGPTN 0x80045430UL
#define KILONS_TIOCSPTLCK 0x40045431UL
#define KILONS_TIOCGPTLCK 0x80045439UL
#define KILONS_TIOCGWINSZ 0x5413UL
#define KILONS_TIOCSWINSZ 0x5414UL
#define KILONS_TIOCSCTTY 0x540eUL
typedef unsigned int tcflag_t;
typedef unsigned int speed_t;
typedef unsigned char cc_t;
#define NCCS 16
#define VEOF 0
#define VEOL 1
#define VERASE 2
#define VKILL 3
#define VMIN 4
#define VTIME 5
#define VINTR 6
#define VQUIT 7
#define VSTART 8
#define VSTOP 9
#define VSUSP 10
#define IGNCR 1U
#define ICRNL 2U
#define INLCR 4U
#define ISTRIP 8U
#define CS8 1U
#define CSIZE 3U
#define CREAD 4U
#define ISIG 1U
#define ICANON 2U
#define ECHO 4U
#define ECHOE 8U
#define ECHOK 16U
#define ECHONL 32U
#define NOFLSH 64U
#define TOSTOP 128U
#define B38400 38400U
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2
#define TCIFLUSH 0
#define TCOFLUSH 1
#define TCIOFLUSH 2
#define KILONS_TCGET 0
#define KILONS_TCSET 1
#define KILONS_TCFLUSH 4
#define KILONS_TCDRAIN 7
#define KILONS_TCGETPGRP 8
#define KILONS_TCSETPGRP 9
#define KILONS_TCGETSID 10
#define KILONS_TTYNAME 11
#define KILONS_TTYNAME_MAX 32
#define KILONS_MAX_CANON 1024
#define KILONS_SYS_TTY 16
struct termios {
    tcflag_t c_iflag,c_oflag,c_cflag,c_lflag;
    speed_t c_ispeed,c_ospeed;
    cc_t c_cc[NCCS];
};
#endif
