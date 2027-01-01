# Native desktop services

`build-dbus.py` cross-builds the pinned upstream expat and D-Bus
sources, producing a native static SDK and a target runtime stage.
`build-qt-dbus.sh` uses that SDK with the bundled Qt 6.8.2 source
and kilons toolchain to build QtDBus and a native test client. Set
`QT_HOST_PATH` to a matching host Qt 6.8.2 installation.

```sh
make NATIVE_DBUS=1 iso
make check-native-dbus-guest
make NATIVE_QT_DBUS=1 iso
make check-native-qt-dbus-guest
```

The tests start dbus-daemon in a writable guest and issue a real
GetId request through libdbus or QtDBus. The built-in kilons desktop
and its session bus remain available. Native KWin and Plasma are
not yet included. The host-only KF6 test program is separate.
