# 在电脑上试用圆屏

预览直接编译屏幕端的 C 代码。浏览器显示 466 × 466 的 RGB565 帧，鼠标代替触摸和旋转。它不会连接设备或给电机发指令。

在当前目录打开终端。Windows 可用已配置 MSVC 的 x64 开发者命令行，Linux 可用 GCC。准备好 CMake、Ninja 和 Python 3 后运行以下命令。

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
python server.py
```

打开 [本地预览](http://127.0.0.1:8770/)。轻点表盘进入菜单，滚轮切换功能，单击确认，双击返回。按 Ctrl+C 退出。浏览器里的动画速度不能用来估算屏幕实测帧率。

[回到项目](../../../README_CN.md) · [接线和上机调试](../../../docs/firmware-r31-cn.md)
