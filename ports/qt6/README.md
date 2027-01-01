# Qt 6 图形适配

此目录提供 kilons 原生窗口协议的 QPA 插件源码和 Widgets 示例。适配层包含栅格 backing store、窗口事件、字体目录、键盘、鼠标和文本剪贴板。插件使用 Qt 私有接口，必须与所用 Qt 版本匹配并重新编译。

## Linux 主机集成测试

需要小端序 Linux、C/C++ 编译器、CMake 3.21 或更新版本、Python 3，以及带 Widgets、FreeType 和 Core/Gui 私有开发头文件的共享 Qt 6.8 或更新版本。若 Qt 的私有 Gui 目标依赖 XKB，还需要 xkbcommon 开发包。主机应安装可供 Qt 读取的字体，例如 DejaVu Sans，并允许本机回环 TCP 连接。

从项目根目录运行

```bash
cmake -S ports/qt6 -B build/qt6-host -DKILONS_QT_HOST_TEST=ON
cmake --build build/qt6-host -j4
ctest --test-dir build/qt6-host --output-on-failure
```

如 Qt 安装在非默认位置，可在配置时添加 `-DCMAKE_PREFIX_PATH=/path/to/qt6`。使用 Qt 私有 API 时，开发头文件和运行库必须来自兼容的同一 Qt 构建。

测试构建可由 Qt 动态加载的 `kilons` 平台插件、真实 Widgets 示例和 kilons 桌面进程。Python 驱动使用临时帧缓冲与输入 FIFO，并通过现有主机 socket 适配层使用回环 TCP。测试检查实际绘制的像素和文字，注入鼠标与键盘事件，验证剪贴板双向交换及变更通知，拖动窗口调整大小，最后关闭窗口和桌面。失败时会输出桌面和 Qt 日志。`--self-test` 由驱动使用，单独启动该模式不会自动完成测试。

此测试运行在 Linux 主机上，覆盖 Qt Widgets、QPA 和 kilons 桌面协议。原生 Qt Widgets 的客机验证见下节。

启用 virgl OpenGL 测试需要 Qt OpenGL、virglrenderer 和 EGL 开发库。

```bash
cmake -S ports/qt6 -B build/qt6-gl-host \
  -DKILONS_QT_HOST_TEST=ON -DKILONS_QT_HOST_VIRGL=ON
cmake --build build/qt6-gl-host -j4
ctest --test-dir build/qt6-gl-host --output-on-failure
```

测试通过真实 Qt OpenGL 离屏表面和窗口创建上下文、使用帧缓冲对象并绘制三角形，
由宿主 virglrenderer 执行，随后检查桌面帧缓冲中的像素。插件通过
kilons GLES 库提供函数入口。每个目标的宽高分别不超过 1024，像素总数不超过 262144。设备最多提供 8 个 virgl 会话，窗口调整会重新分配默认目标。

## 目标平台构建

使用随源码提供的 Qt Base 6.8.2 归档和平台补丁。需要 Linux 构建主机、
GCC/G++ 14、CMake 3.21+、Ninja、patch、tar、gzip、sha256sum，以及与目标源码
版本匹配的宿主 Qt 6.8.2 开发包和主机工具。宿主 Qt 安装前缀由
`QT_HOST_PATH` 指定。先生成 kilons sysroot，再构建目标 Qt Core、Gui、
Widgets 和静态 QPA 示例。

```bash
export CC=gcc-14 CXX=g++-14 HOSTCC=gcc-14
make -j4 sysroot
export QT_HOST_PATH=/path/to/host/qt-6.8.2
export KILONS_SDK="$PWD/build/sysroot"
export KILONS_CC=gcc-14 KILONS_CXX=g++-14
JOBS=4 sh ports/qt6/build-qt-demo.sh
make check-qt-guest
```

默认示例位于 `build/qtbase-kilons/demo/kilons-qt-demo`。可用
`QT_BUILD_DIR` 更改构建目录，并通过
`make check-qt-guest QT_DEMO=/absolute/path/to/kilons-qt-demo` 指定示例。
客机测试生成独立诊断 ISO，验证原生 Widgets 窗口提交和字体加载。日志保存在
`build/guest-logs/`。此构建默认使用栅格渲染，目标 Qt Quick 和动态插件仍需单独移植与验证。

## 目标 Qt OpenGL ES 与 virgl

先按上节生成 sysroot，并设置匹配的宿主 Qt 工具路径。启用后构建 Qt
OpenGL 模块和使用 virgl 的原生示例。kilons 的 GLES 实现目前仅覆盖部分
OpenGL ES 2.0 入口与着色器语法，窗口最大为 262144 像素。上下文共享尚未实现。

```bash
KILONS_QT_OPENGL=1 JOBS=4 sh ports/qt6/build-qt-demo.sh
make check-qt-gl-guest \
  QT_GL_DEMO="$PWD/build/qtbase-kilons/demo/kilons-qt-3d-demo"
```

客机测试需要支持 virtio-vga-gl 的 QEMU 和可用的宿主 OpenGL 显示。
可用 `KILONS_QEMU_DISPLAY` 指定显示后端，例如 `sdl,gl=on`。
测试检查离屏帧缓冲、窗口绘制读回和桌面呈现。串口日志保存在
`build/guest-logs/`。该诊断镜像不会改动常规安装镜像。

## KDE 与 Qt Quick

`-DKILONS_QT_QUICK=ON` 可构建 Qt Quick 示例，使用软件场景图。在 Linux 宿主上测试可同时设置 `-DKILONS_QT_HOST_TEST=ON`，然后运行 CTest。测试检查画面、鼠标与键盘输入。目标端需要实际的 Qt Qml、Quick 和对应插件。

`ports/kde6` 提供使用真实 KF6 API 的会话设置程序。宿主验证覆盖 KConfig、KService、KColorScheme、KXmlGui、KNotification 和 QtDBus。目标程序需用 kilons 交叉 SDK 构建。完整原生 KDE、KWin 和 Plasma 尚未移植。原生 Xwayland 可通过 `NATIVE_XWAYLAND=1` 构建，QtDBus 可通过 `NATIVE_QT_DBUS=1` 构建。详见 [v0.6.48-a 发布记录](../../RELEASE-0.6.48-a.md)。
