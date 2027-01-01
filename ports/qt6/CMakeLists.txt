cmake_minimum_required(VERSION 3.21)
project(kilons_qpa LANGUAGES C CXX)

set(CMAKE_AUTOMOC ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(KILONS_QT_WIDGETS_DEMO "Build the Qt Widgets demo" ON)
option(KILONS_QT_HOST_TEST "Build the Linux hosted desktop and enable the Widgets integration test" OFF)
option(KILONS_QT_HOST_VIRGL "Test the Qt OpenGL path with host virglrenderer" OFF)
if(KILONS_QT_HOST_TEST)
    set(KILONS_QT_VIRGL_DEFAULT OFF)
else()
    set(KILONS_QT_VIRGL_DEFAULT OFF)
endif()
option(KILONS_QT_VIRGL "Enable the kilons virgl OpenGL platform context" ${KILONS_QT_VIRGL_DEFAULT})

if(KILONS_QT_HOST_TEST)
    if(CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "KILONS_QT_HOST_TEST requires a native Linux build")
    endif()
    if(NOT CMAKE_C_BYTE_ORDER STREQUAL "LITTLE_ENDIAN")
        message(FATAL_ERROR "KILONS_QT_HOST_TEST requires a little-endian host")
    endif()
    if(NOT KILONS_QT_WIDGETS_DEMO)
        message(FATAL_ERROR "KILONS_QT_HOST_TEST requires KILONS_QT_WIDGETS_DEMO")
    endif()
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui)
if(NOT TARGET Qt6::GuiPrivate OR NOT TARGET Qt6::CorePrivate)
    message(FATAL_ERROR "Qt GUI and Core private development headers are required")
endif()
# Some Qt distributions expose XKB::XKB from GuiPrivate without providing
# that target. Resolve it from the matching development package when needed.
get_target_property(gui_private_links Qt6::GuiPrivate INTERFACE_LINK_LIBRARIES)
if(gui_private_links MATCHES "XKB::XKB" AND NOT TARGET XKB::XKB)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(KILONS_XKB REQUIRED IMPORTED_TARGET xkbcommon)
    add_library(XKB::XKB ALIAS PkgConfig::KILONS_XKB)
endif()

set(kilons_root "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(gui_dir "${kilons_root}/system/gui")
set(host_socket "${kilons_root}/tests/host_gui_socket.c")
set(qpa_sources kilons_qpa.cpp kilons.json "${gui_dir}/client.c" "${gui_dir}/graphics.c")
if(KILONS_QT_HOST_VIRGL)
    set(KILONS_QT_VIRGL ON)
endif()
if(KILONS_QT_VIRGL)
    add_library(kilons_qt_gl STATIC kilons_gl_bridge.c
        "${kilons_root}/ports/gles2/gles2.c" "${kilons_root}/ports/gles2/glsl.c"
        "${gui_dir}/virgl_client.c" "${gui_dir}/virgl_pipeline.c")
    set_target_properties(kilons_qt_gl PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
    target_include_directories(kilons_qt_gl PRIVATE "${kilons_root}/ports/gles2/include" "${gui_dir}")
    target_compile_options(kilons_qt_gl PRIVATE "SHELL:-idirafter \"${kilons_root}/include\"")
    if(KILONS_QT_HOST_VIRGL)
        if(NOT KILONS_QT_HOST_TEST)
            message(FATAL_ERROR "KILONS_QT_HOST_VIRGL requires KILONS_QT_HOST_TEST")
        endif()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(VIRGL REQUIRED IMPORTED_TARGET virglrenderer)
        list(APPEND qpa_sources "${kilons_root}/tests/host_qt_virgl_device.c")
    endif()
endif()

if(KILONS_QT_HOST_TEST)
    # Use a loadable plugin so the test also exercises Qt's platform loader.
    if(NOT QT6_IS_SHARED_LIBS_BUILD)
        message(FATAL_ERROR "The hosted test requires a shared Qt build")
    endif()
    qt_add_plugin(qkilons SHARED CLASS_NAME KilonsPlugin PLUGIN_TYPE platforms
        ${qpa_sources} "${host_socket}")
    set_target_properties(qkilons PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/platforms")
    target_compile_definitions(qkilons PRIVATE KG_HOST_TEST _GNU_SOURCE)
    target_link_options(qkilons PRIVATE "LINKER:--wrap=socket" "LINKER:--wrap=bind" "LINKER:--wrap=connect")
else()
    # Target executables can link the platform plugin statically.
    qt_add_plugin(qkilons STATIC CLASS_NAME KilonsPlugin PLUGIN_TYPE platforms ${qpa_sources})
endif()

set_target_properties(qkilons PROPERTIES QT_PLUGIN_TYPE platforms)
target_link_libraries(qkilons PRIVATE Qt6::Core Qt6::Gui Qt6::CorePrivate Qt6::GuiPrivate)
if(KILONS_QT_VIRGL)
    target_compile_definitions(qkilons PRIVATE KILONS_QT_VIRGL)
    target_link_libraries(qkilons PRIVATE kilons_qt_gl)
    if(KILONS_QT_HOST_VIRGL)
        target_compile_options(qkilons PRIVATE "SHELL:-idirafter \"$<SHELL_PATH:${kilons_root}/include>\"")
        target_link_libraries(qkilons PRIVATE PkgConfig::VIRGL)
        target_link_options(qkilons PRIVATE "LINKER:--wrap=open" "LINKER:--wrap=close" "LINKER:--wrap=ioctl")
    endif()
endif()

if(KILONS_QT_WIDGETS_DEMO)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets)
    qt_add_executable(kilons-qt-demo qt_demo.cpp)
    target_link_libraries(kilons-qt-demo PRIVATE Qt6::Widgets)
    if(KILONS_QT_HOST_TEST)
        add_dependencies(kilons-qt-demo qkilons)
    else()
        target_link_libraries(kilons-qt-demo PRIVATE qkilons)
        qt_import_plugins(kilons-qt-demo NO_DEFAULT INCLUDE qkilons)
    endif()
endif()

option(KILONS_QT_QUICK "Build the Qt Quick software scene graph example" OFF)
if(KILONS_QT_QUICK)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Qml Quick)
    qt_add_executable(kilons-qt-quick MANUAL_FINALIZATION qt_quick_demo.cpp)
    set_target_properties(kilons-qt-quick PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
    target_link_libraries(kilons-qt-quick PRIVATE Qt6::Qml Qt6::Quick)
    if(KILONS_QT_HOST_TEST)
        add_dependencies(kilons-qt-quick qkilons)
    else()
        target_link_libraries(kilons-qt-quick PRIVATE qkilons)
        qt_import_plugins(kilons-qt-quick NO_DEFAULT INCLUDE qkilons)
    endif()
    qt_finalize_executable(kilons-qt-quick)
endif()

if(KILONS_QT_VIRGL)
    find_package(Qt6 6.8 REQUIRED COMPONENTS OpenGL)
    qt_add_executable(kilons-qt-3d-demo qt_gl_demo.cpp)
    target_link_libraries(kilons-qt-3d-demo PRIVATE Qt6::Gui Qt6::OpenGL)
    if(KILONS_QT_HOST_TEST)
        add_dependencies(kilons-qt-3d-demo qkilons)
    else()
        target_link_libraries(kilons-qt-3d-demo PRIVATE qkilons)
        qt_import_plugins(kilons-qt-3d-demo NO_DEFAULT INCLUDE qkilons)
    endif()
endif()

if(KILONS_QT_HOST_TEST)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    enable_testing()

    # The real desktop uses temporary files for its framebuffer and input.
    # The socket shim maps the desktop's Unix sockets to loopback TCP.
    add_executable(kilons-qt-host-desktop
        "${gui_dir}/kdesktop.c" "${gui_dir}/compositor.c" "${kilons_root}/system/kde/desktop_entry.c"
        "${kilons_root}/system/kde/color_scheme.c" "${kilons_root}/system/kde/breeze_icons.c"
        "${kilons_root}/system/kde/application_activation.c"
        "${kilons_root}/system/kde/dbus_wire.c" "${kilons_root}/system/kde/service.c"
        "${gui_dir}/xwayland_wm.c" "${gui_dir}/xwayland_session.c"
        "${gui_dir}/graphics.c" "${gui_dir}/client.c" "${host_socket}")
    set_target_properties(kilons-qt-host-desktop PROPERTIES AUTOMOC OFF)
    target_compile_definitions(kilons-qt-host-desktop PRIVATE KG_HOST_TEST _GNU_SOURCE
        "KG_APP_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/host-apps/\"")
    # Host libc headers must take precedence over kilons headers.
    target_compile_options(kilons-qt-host-desktop PRIVATE "SHELL:-idirafter \"${kilons_root}/include\"")
    target_link_options(kilons-qt-host-desktop PRIVATE
        "LINKER:--wrap=socket" "LINKER:--wrap=bind" "LINKER:--wrap=connect")

    add_test(NAME qt6-widgets-qpa-host
        COMMAND "${Python3_EXECUTABLE}" -B "${kilons_root}/tests/host_qt_widgets.py"
            "$<TARGET_FILE:kilons-qt-host-desktop>" "$<TARGET_FILE:kilons-qt-demo>"
            "$<TARGET_FILE_DIR:qkilons>")
    set_tests_properties(qt6-widgets-qpa-host PROPERTIES TIMEOUT 60)
    if(KILONS_QT_QUICK)
        add_test(NAME qt6-quick-qpa-host COMMAND "${Python3_EXECUTABLE}" -B
            "${kilons_root}/tests/host_qt_quick.py"
            "$<TARGET_FILE:kilons-qt-host-desktop>" "$<TARGET_FILE:kilons-qt-quick>"
            "$<TARGET_FILE_DIR:qkilons>")
        set_tests_properties(qt6-quick-qpa-host PROPERTIES TIMEOUT 60)
    endif()
    if(KILONS_QT_HOST_VIRGL)
        add_test(NAME qt6-opengl-virgl-host
            COMMAND "${Python3_EXECUTABLE}" -B "${kilons_root}/tests/host_qt_gl.py"
                "$<TARGET_FILE:kilons-qt-host-desktop>" "$<TARGET_FILE:kilons-qt-3d-demo>"
                "$<TARGET_FILE_DIR:qkilons>")
        set_tests_properties(qt6-opengl-virgl-host PROPERTIES TIMEOUT 60)
    endif()
endif()
