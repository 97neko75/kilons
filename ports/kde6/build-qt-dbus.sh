#!/bin/sh
# Build target QtDBus and a native client against the upstream libdbus SDK.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
: "${QT_HOST_PATH:?Set QT_HOST_PATH to the matching host Qt 6.8.2 prefix}"
: "${KILONS_SDK:=$root/build/sysroot}"
: "${KILONS_DBUS_PREFIX:=$root/build/native-dbus/prefix}"
: "${QT_BUILD_DIR:=$root/build/native-qt-dbus/qt}"
: "${QT_DBUS_OUTPUT:=$root/build/native-qt-dbus}"
export KILONS_SDK KILONS_DBUS_PREFIX QT_BUILD_DIR QT_HOST_PATH
KILONS_QT_DBUS=1 KILONS_QT_DBUS_ONLY=1 sh "$root/ports/qt6/build-qtbase.sh"
qt="$QT_BUILD_DIR/build"
host_cmake="$QT_HOST_PATH/lib/cmake"
if [ ! -f "$host_cmake/Qt6/Qt6Config.cmake" ]; then
    host_cmake="$QT_HOST_PATH/lib/x86_64-linux-gnu/cmake"
fi
export PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$KILONS_DBUS_PREFIX/lib/pkgconfig"
cmake -S "$root/ports/kde6/qt-dbus" -B "$QT_DBUS_OUTPUT/check" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$root/ports/qt6/toolchain/kilons.cmake" \
    -DKILONS_SDK="$KILONS_SDK" -DKILONS_TARGET_PREFIXES="$qt;$KILONS_DBUS_PREFIX" \
    -DCMAKE_MODULE_PATH="$qt/lib/cmake/Qt6;$QT_BUILD_DIR/source/qtbase-6.8.2/cmake" \
    -DQt6_DIR="$qt/lib/cmake/Qt6" -DQt6Core_DIR="$qt/lib/cmake/Qt6Core" \
    -DQt6DBus_DIR="$qt/lib/cmake/Qt6DBus" -DDBus1_DIR="$KILONS_DBUS_PREFIX/lib/cmake/DBus1" \
    -DQT_HOST_PATH="$QT_HOST_PATH" -DQT_HOST_PATH_CMAKE_DIR="$host_cmake"
cmake --build "$QT_DBUS_OUTPUT/check" --parallel "${JOBS:-4}"
mkdir -p "$QT_DBUS_OUTPUT/stage/bin"
cp "$QT_DBUS_OUTPUT/check/qt-dbus-check" "$QT_DBUS_OUTPUT/stage/bin/qt-dbus-check"
strip "$QT_DBUS_OUTPUT/stage/bin/qt-dbus-check"
