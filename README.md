# GL30 · A desktop dial you can feel

[简体中文](README_CN.md) · [First power-up and wiring (中文)](docs/firmware-r31-cn.md) · [Desktop preview](firmware-esp32/ui/kk-preview/README_CN.md)

I wanted a volume knob I could turn all the way down without looking at a screen. The same motor can give the knob a different feel for each job. Set a timer and it turns back like an oven dial. Turn it by hand to add a few minutes.

<p>
  <img src="docs/images/r31/home.png" width="30%" alt="Clock / 表盘">
  <img src="docs/images/r31/menu.png" width="30%" alt="Menu / 循环菜单">
  <img src="docs/images/r31/timer.png" width="30%" alt="Countdown / 倒计时">
</p>

These frames come from the firmware's desktop renderer. **OFFLINE** means the motor board is disconnected.

## Try it

Tap the clock to open the menu. Turn to choose an app, tap to select, double-tap to go back, or hold for settings. A swipe around the rim works without a motor.

The menu has eight stops per turn. In the timer, one turn is one hour. In volume mode, tap to mute. The stopwatch and timer keep running when you leave their screens.

## What's on the bench

- [STM32G474 on A R11](firmware-stm32) reads the encoder, drives the motor and checks the B R2 power board over I²C.
- [ESP32-S3](firmware-esp32) runs the 466 × 466 touchscreen and the optional light ring.
- [USB helper](firmware-esp32/tools/usb_clock.py) sets the clock. Windows volume control and weather are opt-in.

Both firmware builds and the host tests pass. Motor feel, braking under backdrive, temperature and frame rate still need measurements on this board pair. Start with **R11_LOGIC_ONLY**, leave the battery disconnected and calibrate each motor before enabling torque.

[Project notes](PROJECT_INDEX_CN.md) · [Contributing](CONTRIBUTING.md) · [Apache 2.0](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)
