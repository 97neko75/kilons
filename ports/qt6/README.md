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

此测试运行在 Linux 主机上，覆盖 Qt Widgets、QPA 和 kilons 桌面协议。尚未验证在 kilons 内核、目标 C/C++ 运行库或目标图形设备上的运行。

启用 virgl OpenGL 测试需要 Qt OpenGL、virglrenderer 和 EGL 开发库。

```bash
cmake -S ports/qt6 -B build/qt6-gl-host \
  -DKILONS_QT_HOST_TEST=ON -DKILONS_QT_HOST_VIRGL=ON
cmake --build build/qt6-gl-host -j4
ctest --test-dir build/qt6-gl-host --output-on-failure
```

测试通过真实 Qt OpenGL 离屏表面和窗口创建上下文、使用帧缓冲对象并绘制三角形，
由宿主 virglrenderer 执行，随后检查桌面帧缓冲中的像素。插件通过
kilons GLES 库提供函数入口。每个上下文的默认目标为 512×512，设备目前
只允许一个独占会话，窗口尺寸超过该范围时无法使用此路径。

## 目标平台构建

需要目标平台的 Qt、完整 C++ 运行库及工具链。kilons 的 `make sysroot` 可生成 FreeType 静态库、头文件和有限的 C++ ABI 支持。Qt 本身、完整 C++ 标准库及目标工具链未包含在本包中。

默认构建静态 QPA 插件并将其链接到示例。具备目标 SDK 后，使用其 CMake 工具链文件和 Qt 安装前缀配置

```bash
cmake -S ports/qt6 -B build/qt6 \
  -DCMAKE_TOOLCHAIN_FILE=/path/to/kilons-toolchain.cmake \
  -DCMAKE_PREFIX_PATH=/path/to/kilons-qt6
cmake --build build/qt6 -j4
```

可通过 `-DKILONS_QT_WIDGETS_DEMO=OFF` 仅构建插件。完成目标链接及镜像安装后，可在桌面会话内以 `kilons-qt-demo -platform kilons` 启动示例。目标平台编译和运行仍需单独验证。

## KDE 与 Qt Quick

`-DKILONS_QT_QUICK=ON` 可构建 Qt Quick 示例，使用软件场景图。在 Linux 宿主上测试可同时设置 `-DKILONS_QT_HOST_TEST=ON`，然后运行 CTest。测试检查画面、鼠标与键盘输入。目标端需要实际的 Qt Qml、Quick 和对应插件。

`ports/kde6` 提供使用真实 KF6 API 的会话设置程序。宿主验证覆盖 KConfig、KService、KColorScheme、KXmlGui、KNotification 和 QtDBus。目标程序需用 kilons 交叉 SDK 构建。完整原生 KDE、KWin 和 Plasma 尚未移植。原生 Xwayland 仍需单独提供。
