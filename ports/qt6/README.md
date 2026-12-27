# Qt 6 栅格适配

此目录提供 kilons 窗口协议的 QPA 插件源码和 Widgets 示例。适配层实现栅格 backing store、窗口事件、字体目录、键盘、鼠标和文本剪贴板。插件使用 Qt 私有接口，必须与目标 Qt 版本匹配并重新编译。

## 构建条件

需要先为 kilons 构建可用的 C++ 工具链和运行库、目标 Qt 6.8 或更新版本、Qt Core/Gui 私有头文件、Qt Widgets 和启用 FreeType 的 Qt Gui。Qt 自身及这些依赖的目标平台移植不包含在本源码包内。主 Makefile 不会自动构建 Qt。

具备目标 SDK 后，用其 CMake 工具链文件和 Qt 安装前缀配置。将下面两个路径替换为实际路径。

```bash
cmake -S ports/qt6 -B build/qt6 \
  -DCMAKE_TOOLCHAIN_FILE=/path/to/kilons-toolchain.cmake \
  -DCMAKE_PREFIX_PATH=/path/to/kilons-qt6
cmake --build build/qt6 -j4
```

示例静态引入 QPA 插件。完成目标链接及镜像安装后，在桌面会话内以 `kilons-qt-demo -platform kilons` 启动。当前示例未集成到 rootfs，以上步骤尚未在 kilons 上验证。

## KDE

KDE Plasma 和 KWin 未移植。还需要目标 Qt 的网络、线程、图形等依赖以及 KDE Frameworks、Qt Quick、D-Bus、会话服务和窗口系统协议适配。现有原生合成器使用独立的本地协议，尚未提供 Wayland 服务端。
