# Toybox port

Source: [Toybox](https://github.com/landley/toybox), pinned to
[887dc6590e76e48f0f0d114730883ca2a3631cde](https://github.com/landley/toybox/commit/887dc6590e76e48f0f0d114730883ca2a3631cde).

The selected upstream applets, option parser, list helpers and extracted runtime
functions are included under `src/`. Copyright notices remain in their source
files. The upstream 0BSD license is in `src/LICENSE` and is installed into
`/usr/share/licenses/toybox/LICENSE`. The upstream build system, unrelated
applets and GPL-licensed kconfig code are excluded.

Kilons supplies the dispatcher, selected option and help tables, compatibility
header, build rules and libc adaptations. The uname applet reads the kilons
utsname structure explicitly. The pwd applet uses a caller-provided buffer.
The runtime's line reader uses a separate size variable. No Linux syscall ABI is
used by the port. Applet behavior depends on the target libc and kernel.

The selection is listed in `applets.txt`. The generated tables in `compat/`
are checked in so builds do not require Python or upstream generation tools.

The optional `kilons.config` records the upstream selection used during porting.
The authoritative build selection is the checked-in source list and
`compat/applets.h`. Changing the config alone does not rebuild the tables.
