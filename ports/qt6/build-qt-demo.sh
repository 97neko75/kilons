#!/bin/sh
# Build a native kilons Qt Widgets executable from the bundled Qt Base source.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
: "${QT_HOST_PATH:?Set QT_HOST_PATH to a matching host Qt 6.8.2 installation}"
: "${KILONS_SDK:=$root/build/sysroot}"
: "${KILONS_CC:=gcc}" "${KILONS_CXX:=g++}"
export KILONS_SDK KILONS_CC KILONS_CXX
out=${QT_BUILD_DIR:-"$root/build/qtbase-kilons"}
QT_BUILD_DIR="$out" sh "$root/ports/qt6/build-qtbase.sh"
qt="$out/build"
host_cmake="$QT_HOST_PATH/lib/cmake"
if [ ! -f "$host_cmake/Qt6/Qt6Config.cmake" ]; then
    host_cmake="$QT_HOST_PATH/lib/x86_64-linux-gnu/cmake"
fi
if [ "${KILONS_QT_OPENGL:-0}" = 1 ]; then
    KILONS_QT_GL_HEADERS="$root/ports/qt6/graphics-headers"
    export KILONS_QT_GL_HEADERS
    set -- -DKILONS_QT_VIRGL=ON -DGLESv2_LIBRARY="$KILONS_SDK/usr/lib/libkilons-gles2.a" \
        -DGLESv2_INCLUDE_DIR="$root/ports/qt6/graphics-headers"
else
    set -- -DKILONS_QT_VIRGL=OFF
fi
cmake -S "$root/ports/qt6" -B "$out/demo" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$root/ports/qt6/toolchain/kilons.cmake" \
    -DKILONS_SDK="$KILONS_SDK" -DKILONS_TARGET_PREFIXES="$qt" \
    -DCMAKE_MODULE_PATH="$qt/lib/cmake/Qt6;$out/source/qtbase-6.8.2/cmake" \
    -DQt6_DIR="$qt/lib/cmake/Qt6" -DQt6Core_DIR="$qt/lib/cmake/Qt6Core" \
    -DQt6Gui_DIR="$qt/lib/cmake/Qt6Gui" -DQt6Widgets_DIR="$qt/lib/cmake/Qt6Widgets" \
    -DQT_HOST_PATH="$QT_HOST_PATH" -DQT_HOST_PATH_CMAKE_DIR="$host_cmake" "$@"
set -- kilons-qt-demo
if [ "${KILONS_QT_OPENGL:-0}" = 1 ]; then set -- "$@" kilons-qt-3d-demo; fi
cmake --build "$out/demo" --target "$@" --parallel "${JOBS:-4}"
echo "Qt executable: $out/demo/kilons-qt-demo"
