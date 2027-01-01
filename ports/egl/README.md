# kilons EGL 适配

`libkilons-egl.a` 提供基于 kilons GLES2/virgl 的 EGL 1.4 常用入口子集。
头文件位于 `ports/egl/include/EGL`，`make sysroot` 将头文件和静态库安装到
`build/sysroot/usr`。应用还需链接 `libkilons-gles2.a` 和 `libc.a`。

支持单一默认显示、ES 2 上下文、Pbuffer、原生窗口、配置查询、交换、
线程绑定和释放、延迟销毁及常用过程地址查询。原生窗口使用
`EGL/kilons.h` 的 `kilons_egl_window`。调用者持有该记录，窗口存续期间
保持记录有效，在 `present` 回调返回前复制 RGBA8 像素。窗口大小变化后
再次调用 `eglMakeCurrent` 更新渲染目标。

实现限制包括每个目标不超过 1024×1024 且不超过 262144 像素，读写表面
必须相同，暂不支持共享上下文、Pixmap、扩展及显示同步。窗口通过读回像素
提交，未实现零复制。此库未通过 EGL 或 OpenGL ES 官方一致性认证。

`make check-egl` 使用模拟设备测试配置、交换、线程错误状态和对象生命周期。
`make check-sysroot` 检查目标头文件与静态链接。真实 virgl 客机测试见 `make check-virgl-guest`。目标 Qt Widgets 已通过
栅格客机测试，目标 Qt OpenGL 集成仍需验证。
