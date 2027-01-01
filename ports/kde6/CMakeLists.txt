cmake_minimum_required(VERSION 3.21)
project(kilons_kde_session VERSION 0.6.48 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
option(KILONS_KDE_HOST_TEST "Exercise the KDE application on a hosted kilons desktop" OFF)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets DBus)
add_executable(kilons-kde-session kde_session.cpp)
if(KILONS_KDE_HOST_TEST AND KILONS_KF6_HOST_SDK)
    # Optional unpacked SDK for hosted testing. Libraries are the host's
    # matching KF6 runtime, and never become part of a kilons image.
    file(GLOB kf_includes LIST_DIRECTORIES true "${KILONS_KF6_HOST_SDK}/include/KF6/*")
    target_include_directories(kilons-kde-session PRIVATE ${kf_includes})
    foreach(lib CoreAddons ConfigCore ConfigGui ConfigWidgets ColorScheme Service XmlGui Notifications)
        find_library(kf_${lib} NAMES KF6${lib} REQUIRED)
        target_link_libraries(kilons-kde-session PRIVATE "${kf_${lib}}")
    endforeach()
else()
    find_package(KF6CoreAddons 6.13 REQUIRED)
    find_package(KF6Config 6.13 REQUIRED)
    find_package(KF6ConfigWidgets 6.13 REQUIRED)
    find_package(KF6ColorScheme 6.13 REQUIRED)
    find_package(KF6Service 6.13 REQUIRED)
    find_package(KF6XmlGui 6.13 REQUIRED)
    find_package(KF6Notifications 6.13 REQUIRED)
    target_link_libraries(kilons-kde-session PRIVATE
        KF6::CoreAddons KF6::ConfigCore KF6::ConfigGui KF6::ConfigWidgets KF6::ColorScheme KF6::Service KF6::XmlGui KF6::Notifications)
endif()
target_link_libraries(kilons-kde-session PRIVATE Qt6::Widgets Qt6::DBus)
if(KILONS_KDE_HOST_TEST)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "Hosted testing requires native Linux")
    endif()
    if(NOT KILONS_QPA_BUILD)
        message(FATAL_ERROR "Set KILONS_QPA_BUILD to the hosted ports/qt6 build directory")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(kilons-kde-host-bus "${CMAKE_CURRENT_SOURCE_DIR}/../../system/services/session_bus.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../system/kde/desktop_entry.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../system/kde/application_activation.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../system/kde/dbus_wire.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../system/kde/service.c")
    set_target_properties(kilons-kde-host-bus PROPERTIES AUTOMOC OFF)
    target_compile_definitions(kilons-kde-host-bus PRIVATE _GNU_SOURCE KILONS_BUS_HOST_TEST)
    set(kroot "${CMAKE_CURRENT_SOURCE_DIR}/../..")
    add_executable(kilons-kde-host-notify "${kroot}/system/services/knotify.c"
        "${kroot}/system/kde/dbus_wire.c" "${kroot}/system/kde/notification.c"
        "${kroot}/system/gui/graphics.c" "${kroot}/system/gui/client.c"
        "${kroot}/tests/host_gui_socket.c")
    set_target_properties(kilons-kde-host-notify PROPERTIES AUTOMOC OFF)
    target_compile_definitions(kilons-kde-host-notify PRIVATE
        _GNU_SOURCE KILONS_DBUS_HOST_TEST KG_HOST_TEST)
    target_compile_options(kilons-kde-host-notify PRIVATE "SHELL:-idirafter \"${kroot}/include\"")
    target_link_options(kilons-kde-host-notify PRIVATE
        -Wl,--wrap=socket,--wrap=bind,--wrap=connect)
    enable_testing()
    add_test(NAME kde6-session-qpa-host COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/host_kde_session.py"
        "${KILONS_QPA_BUILD}/kilons-qt-host-desktop"
        "$<TARGET_FILE:kilons-kde-session>" "${KILONS_QPA_BUILD}/platforms"
        "$<TARGET_FILE:kilons-kde-host-bus>" "$<TARGET_FILE:kilons-kde-host-notify>"
        "${CMAKE_CURRENT_SOURCE_DIR}/data/kilons-kde-session.notifyrc")
    set_tests_properties(kde6-session-qpa-host PROPERTIES TIMEOUT 60)
else()
    # A target SDK must supply target-built Qt and KF6 libraries. Never use
    # host libraries in the target image.
    if(NOT CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "Use a kilons target toolchain or enable KILONS_KDE_HOST_TEST")
    endif()
    find_package(Qt6 REQUIRED COMPONENTS Gui)
    if(NOT TARGET qkilons)
        set(KILONS_QT_WIDGETS_DEMO OFF CACHE BOOL "" FORCE)
        set(KILONS_QT_VIRGL OFF CACHE BOOL "" FORCE)
        add_subdirectory(../qt6 "${CMAKE_CURRENT_BINARY_DIR}/kilons-qpa")
    endif()
    target_link_libraries(kilons-kde-session PRIVATE qkilons)
    target_compile_definitions(kilons-kde-session PRIVATE KILONS_KDE_TARGET=1)
    qt_import_plugins(kilons-kde-session NO_DEFAULT INCLUDE qkilons)
endif()
install(TARGETS kilons-kde-session RUNTIME DESTINATION bin)
install(FILES data/kilons-kde-session.notifyrc DESTINATION share/knotifications6)
install(FILES data/kilons-kde-session.desktop DESTINATION share/applications)
