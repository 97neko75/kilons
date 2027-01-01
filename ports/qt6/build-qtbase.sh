#!/bin/sh
# Build QtCore/Gui/Widgets for the native kilons ABI using an installed host Qt.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
: "${KILONS_SDK:=$root/build/sysroot}"
: "${QT_HOST_PATH:?Set QT_HOST_PATH to the host Qt 6.8.2 installation prefix}"
export KILONS_SDK
: "${KILONS_CC:=gcc}" "${KILONS_CXX:=g++}"
export KILONS_CC KILONS_CXX
host_cmake="$QT_HOST_PATH/lib/cmake"
if [ ! -f "$host_cmake/Qt6/Qt6Config.cmake" ]; then
    host_cmake="$QT_HOST_PATH/lib/x86_64-linux-gnu/cmake"
fi
[ -f "$host_cmake/Qt6/Qt6Config.cmake" ] || { echo "Qt 6 host CMake package not found" >&2; exit 1; }
out=${QT_BUILD_DIR:-"$root/build/qtbase-kilons"}
archive="$root/vendor/qt/qtbase-6.8.2.tar.gz"
printf '%s  %s\n' 9dddbb2ea3c107e20a99b816c1c6ba1483915325918936dda2c762bd73836ad9 "$archive" | sha256sum -c -
mkdir -p "$out/source"
src="$out/source/qtbase-6.8.2"
if [ ! -f "$src/.kilons-patched" ]; then
    [ ! -e "$src" ] || { echo "Incomplete source directory: $src" >&2; exit 1; }
    tar -xzf "$archive" -C "$out/source"
    (cd "$src" && patch -p1 < "$root/ports/qt6/patches/qtbase-kilons.patch")
    cp -R "$root/ports/qt6/mkspecs/kilons-g++" "$src/mkspecs/"
    touch "$src/.kilons-patched"
fi
# Opt in to the native virgl OpenGL ES subset. The standard headers are
# separate from the kilons GLES implementation's public subset headers.
if [ "${KILONS_QT_OPENGL:-0}" = 1 ]; then
    KILONS_QT_GL_HEADERS="$root/ports/qt6/graphics-headers"
    export KILONS_QT_GL_HEADERS
    set -- -DCMAKE_CXX_FLAGS= -U HAVE_GLESv2 -DCMAKE_DISABLE_FIND_PACKAGE_EGL=ON -DINPUT_opengl=es2 -DFEATURE_opengl=ON -DFEATURE_opengles2=ON \
        -DFEATURE_egl=OFF -DGLESv2_LIBRARY="$KILONS_SDK/usr/lib/libkilons-gles2.a" \
        -DGLESv2_INCLUDE_DIR="$root/ports/qt6/graphics-headers"
else
    set -- -DINPUT_opengl=no -DFEATURE_opengl=OFF
fi
# Link the target libdbus when building the KDE runtime. Qt otherwise
# retains its existing no-D-Bus configuration.
dbus_args="-DFEATURE_dbus=OFF"
if [ "${KILONS_QT_DBUS:-0}" = 1 ]; then
    : "${KILONS_DBUS_PREFIX:?Set KILONS_DBUS_PREFIX to the native D-Bus SDK}"
    test -f "$KILONS_DBUS_PREFIX/lib/libdbus-1.a"
    export PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$KILONS_DBUS_PREFIX/lib/pkgconfig"
    dbus_args="-UPC_DBUS1* -U__pkg_config*DBUS1* -DINPUT_dbus=linked -DFEATURE_dbus=ON -DFEATURE_dbus_linked=ON -DKILONS_TARGET_PREFIXES=$KILONS_DBUS_PREFIX -DDBus1_DIR=$KILONS_DBUS_PREFIX/lib/cmake/DBus1"
fi
cmake -S "$src" -B "$out/build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$root/ports/qt6/toolchain/kilons.cmake" \
    -DKILONS_SDK="$KILONS_SDK" -DQT_QMAKE_TARGET_MKSPEC=kilons-g++ \
    -DQT_HOST_PATH="$QT_HOST_PATH" -DQT_HOST_PATH_CMAKE_DIR="$host_cmake" -DBUILD_SHARED_LIBS=OFF \
    -DQT_BUILD_TESTS=OFF -DQT_BUILD_EXAMPLES=OFF \
    -DFEATURE_x86intrin=ON -DINPUT_openssl=no \
    $dbus_args -DFEATURE_glib=OFF -DFEATURE_icu=OFF \
    -DFEATURE_xcb=OFF -DFEATURE_vulkan=OFF \
    -DFEATURE_freetype=ON -DFEATURE_system_freetype=ON \
    -DFEATURE_fontconfig=OFF -DFEATURE_inotify=OFF -DCMAKE_INSTALL_PREFIX=/usr "$@"
# Static Qt exports resource object targets separately from module archives.
if [ "${KILONS_QT_DBUS:-0}" = 1 ] && [ "${KILONS_QT_DBUS_ONLY:-0}" = 1 ]; then
    cmake --build "$out/build" --target DBus --parallel "${JOBS:-4}"
    exit 0
fi
set -- Core Gui Widgets
if [ "${KILONS_QT_DBUS:-0}" = 1 ]; then set -- "$@" DBus; fi
if [ "${KILONS_QT_OPENGL:-0}" = 1 ]; then set -- "$@" OpenGL; fi
cmake --build "$out/build" --target "$@" \
    Gui_resources_1 Gui_resources_2 Widgets_resources_1 Widgets_resources_2 \
    Widgets_resources_3 Widgets_resources_4 --parallel "${JOBS:-4}"
