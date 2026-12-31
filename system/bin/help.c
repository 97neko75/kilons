#include <unistd.h>

int main(void)
{
    static const char help[]=
        "pksh shell    cd, export, unset, read, printf, umask, jobs, fg, bg, wait, trap, exit\n"
        "Scripts      command -v, type, getopts, set --, shift, eval, return\n"
        "Files        ls, pwd, stat, mkdir, rmdir, cp, mv, ln, touch, chmod, chown, mkfifo, rm\n"
        "Paths        find, readlink, realpath, basename, dirname\n"
        "Text         cat, head, tail, wc, cut, sort, uniq, tee, cmp, grep, tr, tac\n"
        "Text         comm, paste, rev, strings, nl, od, fold, expand, unexpand\n"
        "Utilities    vi, xargs, seq, yes, base32, base64, cksum, sync, printenv\n"
        "System       uname, id, env, date, getconf, sleep, kill, dmesg, ps, top\n"
        "Admin        sudo, mount, umount\n"
        "Archives     tar, gzip\n"
        "Downloads    curl, wget\n"
        "Example      printf 'b\\na\\na\\n' | sort | uniq -c\n"
        "Scripts      sh -c 'for f in /bin/c*; do echo \"$f\"; done'\n"
        "Console      clear, tty, stty, reap, shutdown\n"
        "Run ls /bin for all installed programs.\n";
    if(write(1,help,sizeof help-1)!=(long)(sizeof help-1))return 1;
    if(access("/bin/test19",X_OK)==0) {
        static const char checks[]="Checks       test19, usercheck, stress, kregress\n";
        if(write(1,checks,sizeof checks-1)!=(long)(sizeof checks-1))return 1;
    }
    return 0;
}
