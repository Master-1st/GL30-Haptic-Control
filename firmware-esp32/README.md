# ESP32-S3 圆屏

硬件为 Waveshare ESP32-S3-Touch-AMOLED-1.32，分辨率 466 × 466。屏幕可以单独运行，未连接 A 板时显示 OFFLINE。用 ESP-IDF 5.5.1，在这个目录运行 `idf.py build`。保留同级的 `firmware-stm32`，两端共用协议和状态定义。

- [电脑预览](ui/kk-preview/README_CN.md)可以用鼠标操作同一套画面和菜单。
- [整机指南](../docs/firmware-r31-cn.md)包含接线、烧录、USB 校时、音量控制、天气和灯环的用法。
- [界面与手势](components/gl30_ui/src)处理计时、设置和绘图。[电机通信](components/gl30_motor/src)把页面切换和旋钮位置变成命令。[主程序](main/app_main.c)安排触控采样、显示、USB 和偏好保存。

目标刷新率为 60 fps。静止画面会跳过重复提交。用 `STATUS` 查看提交帧、错过的截止时间和电机状态。计时器和闹钟可以在屏幕端运行，闹钟需要先校时。电机使能状态不随偏好恢复。
