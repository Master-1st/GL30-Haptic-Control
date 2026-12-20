# GL30 · 有手感的桌面旋钮

[English](README.md) · [接线和第一次上电](docs/firmware-r31-cn.md) · [电脑预览](firmware-esp32/ui/kk-preview/README_CN.md)

我想做一个能放在桌上、闭着眼也好用的旋钮。调音量时，拧到零就有个止挡。换成计时器，它会像烤箱的旋钮一样慢慢往回走，想多加五分钟，伸手拧一下就行。

<p>
  <img src="docs/images/r31/home.png" width="30%" alt="Clock / 表盘">
  <img src="docs/images/r31/menu.png" width="30%" alt="Menu / 循环菜单">
  <img src="docs/images/r31/timer.png" width="30%" alt="Countdown / 倒计时">
</p>

上面三张图来自固件的电脑预览。底部的 OFFLINE 表示没有接电机板。

## 怎么用

轻点表盘打开菜单，转动选功能，单击确认，双击返回。长按能打开设置。没有电机板时，也可以沿着屏幕边缘滑动。

- 菜单每圈八档，计时器每圈一小时。调音量时，单击可以静音。
- 秒表和倒计时可以在后台继续走。闹钟到点会亮屏，点一下就能关掉。
- 想改阻尼和档位感，进「手感」。灯光颜色、亮度和效果在「设置」里。

## 做到哪了

这版固件配 **A R11 + B R2 + 1.32 英寸 ESP32-S3 圆屏**。[STM32](firmware-stm32) 控制电机，也负责检查 B 板供电。[ESP32](firmware-esp32) 负责画面、触摸和灯环。[电脑小工具](firmware-esp32/tools/usb_clock.py) 通过 USB 校时，还可以选开 Windows 音量和天气。

**代码已编译，主机测试已通过。** 新板的电机手感、反拖保护、温升和屏幕帧率还要上机测。第一次上电先用 `R11_LOGIC_ONLY`，不接电池。电机出力前需要给这台机器单独校准。

[首次调试指南](docs/firmware-r31-cn.md) · [项目资料与旧版记录](PROJECT_INDEX_CN.md) · [Apache 2.0](LICENSE) · [第三方许可](THIRD_PARTY_NOTICES.md)
