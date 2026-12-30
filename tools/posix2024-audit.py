#!/usr/bin/env python3
"""Inventory selected Issue 8 library symbols. Presence is not conformance."""
import argparse
import subprocess

# Representative callable interfaces added or standardized in Issue 8.
# C macros, header-only interfaces, utilities and optional profiles need
# separate checks against the standard and behavioral tests.
GROUPS = {
    "strings and memory": """
        memccpy memmem strlcpy strlcat wcslcpy wcslcat reallocarray
        aligned_alloc posix_memalign qsort_r strerror_l
    """,
    "threads and synchronization": """
        _Fork pthread_atfork pthread_cond_clockwait pthread_mutex_clocklock
        pthread_rwlock_clockrdlock pthread_rwlock_clockwrlock sem_clockwait
        thrd_create thrd_current thrd_equal thrd_join thrd_detach thrd_exit
        thrd_sleep thrd_yield mtx_init mtx_destroy mtx_lock mtx_trylock
        mtx_timedlock mtx_unlock cnd_init cnd_destroy cnd_wait cnd_timedwait
        cnd_signal cnd_broadcast call_once tss_create tss_delete tss_get tss_set
    """,
    "process, time and signals": """
        ppoll posix_close posix_devctl posix_getdents getentropy
        getresuid getresgid setresuid setresgid sig2str str2sig
        timespec_get timespec_getres quick_exit at_quick_exit
    """,
    "locale and messages": """
        gettext dgettext dcgettext ngettext dngettext dcngettext
        gettext_l dgettext_l dcgettext_l ngettext_l dngettext_l dcngettext_l
        textdomain bindtextdomain bind_textdomain_codeset getlocalename_l
    """,
    "multibyte": "mbrtoc16 mbrtoc32 c16rtomb c32rtomb",
}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", nargs="?", default="build/libc.a")
    args = parser.parse_args()
    output = subprocess.check_output(["nm", "-g", "--defined-only", args.archive], text=True)
    symbols = {fields[-1] for line in output.splitlines()
               if len(fields := line.split()) == 3 and fields[1] in ("T", "W")}
    total = present = 0
    for name, functions in GROUPS.items():
        entries = functions.split()
        found = [f for f in entries if f in symbols]
        missing = [f for f in entries if f not in symbols]
        total += len(entries)
        present += len(found)
        print(f"{name}: {len(found)}/{len(entries)} symbols")
        print("  missing:", ", ".join(missing) or "none")
    print(f"Selected symbols: {present}/{total}")
    print("Symbol presence only; this is not a POSIX conformance percentage.")

if __name__ == "__main__":
    main()
