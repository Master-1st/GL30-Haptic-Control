# GL30 第一次上电

适用 A R11 电机板、B R2 电源板、GL30 七对极电机、AS5048A 编码器和 Waveshare ESP32-S3-Touch-AMOLED-1.32。当前版本按 **USB PD 供电、无电池、禁止充电**设计。

只想看画面，直接开[电脑预览](../firmware-esp32/ui/kk-preview/README_CN.md)，也可以单独接屏幕的 USB。想让实物旋钮转起来，按下面的顺序做。新板还没有做过整机带电验收。

## 1. 断电核线

第一轮让板子摊开放在绝缘台面，固定电机，先拆下同步带。备好限流和随手可断的电源。先核对电源极性、相邻脚短路、制动电阻焊接和 5 V 支路保护。**B.J2 保持空置，B.R10 装 10 kΩ，B.R11 不装。** 测 CE 为高，保留独立硬件禁充。若电机、编码器或电源板不同，先核对参数和接口。

| 从哪里接 | 接到哪里 | 怎么核对 |
|---|---|---|
| B.J5 | A.J5 | 10P、0.5 mm、异面排线，逐针测通 1 对 1 到 10 对 10。第 1 脚 5V_LOGIC 按 0.5 A 触点能力限制支路电流，3、4 为 I²C。 |
| B.J6 | A.J1 | 独立动力线，1 对 1 为正，2 对 2 为地。**第一轮逻辑检查先断开。** |
| B.J3 | 屏幕 USB | 1 至 4 为 5 V、GND、D−、D+。单独接屏幕 USB 时断开这组线，整机只接一个 USB 主机。 |
| A.J4 | ST-LINK | 1 至 5 为 VTref、SWDIO、GND、SWCLK、NRST。板子独立供电，VTref 只接探头电平参考。 |
| A.J3 | 编码器 | 1 至 6 为 GND、5V_ENC、MISO、MOSI、SCK、CS_N。按实际电机线序转接。先独立确认 MISO 电平适合 A 板 PA6，遇到 5 V 逻辑须先做电平转换。 |
| A.J2、A.J7 | 三相电机、温度探头 | 按 U/V/W 接线，NTC 模型为 10 kΩ、B3950。温度读数应与室温相符。 |

屏幕通信线短接如下。接口名里的 RX 和 TX 以屏幕为准。A.J6 的 6、7、8 脚本版留空。

| A.J6 | 屏幕 J1 | 含义 |
|---|---|---|
| 1、4、10 | 1 | 公共地 |
| 2 | 12 / GPIO44 | 屏幕接收 |
| 3 | 11 / GPIO43 | 屏幕发送 |
| 5 | 5 / GPIO1 | 电机未就绪或故障时为低电平，逻辑版保持低电平 |
| 9 | 3 / 3V3 | 由屏幕提供电平转换参考 |

两板之间为 5 Mbit/s、8N1。屏幕 USB 调试串口单独使用，终端可设 115200，发送大写命令并以换行结束。

## 2. 先确认屏幕和逻辑板

1. 屏幕用 ESP-IDF 5.5.1。在 `firmware-esp32` 内运行 `idf.py build`。自己编译时保留旁边的 `firmware-stm32`。选定屏幕的实际串口后用 `idf.py -p COM号 flash`。首次构建需要下载锁定的组件。
2. 用 Keil MDK、Arm Compiler 6.21、STM32G4xx_DFP 2.2.0 打开 [GL30_A_R11.uvprojx](../firmware-stm32/cubemx/GL30_AMOLED_V7/MDK-ARM/GL30_A_R11.uvprojx)。先选 **R11_LOGIC_ONLY**，Rebuild 后通过 SWD 下载。这个版本不请求 B 板开通动力，也不写充电芯片。
3. 屏幕能进菜单，`STATUS` 能回读 JSON。手转电机，观察 Keil 的 `g_gl30_r10`。旧变量名保留以方便已有监视窗口，`revision` 应为 11、`logic_only` 为 1、`encoder_samples` 递增、`encoder_angle_raw` 随轴转动、`motor_c` 接近实测。未就绪时不要发送使能命令。
4. 准备动力试验前，先独立检查供电、空载电流、分相采样极性、过流比较器、硬件 BKIN 关桥和制动支路。任一项异常，保持动力断开。两组制动电阻均在 B 板，R90–R93 和 R94–R97 每组标称并联约 140 Ω。板上比较器和开关承担反拖制动，固件监测母线并处理异常。实板回灌峰值和热余量需要用示波器和温度探头测量。

## 3. 仅在台架条件满足后校准

**这一步电机轴会动。** 断电后再接动力线，确认电机固定、轴上无负载、周边没有手和松散线缆。使用支持 15 V / 2 A 档的 PD 电源，先检查 B.J1 协商和 A.J1 实际供电。普通电脑 USB 口仅有 5 V 时不会满足动力条件。15 V 是 PD 输入，不能把它直接送到 A.J1。

将 A 板切换为 `R11_CALIBRATE`，重新编译和下载。保持处理器运行，关闭占用 ST-LINK 的调试会话。校准镜像忽略串口扭矩命令。先启动本机 OpenOCD，随后在项目根目录的另一个终端运行只读检查。

```sh
openocd -f interface/stlink.cfg -f target/stm32g4x.cfg
```

```sh
python firmware-stm32/tools/commission.py
```

脚本使用本机 Tcl 端口 6666，按本次编译生成的 `R11_CALIBRATE.map` 查找校准变量。**HEX 和 MAP 必须来自同一次编译**。只有显示 `ready=1 stage=0 faults=0x0 bridge_off=1` 才能进行下一步。先确认供电稳定、温度正常、转轴静止、随时可以断电。确认要让空载电机扫动时才执行下行。

```sh
python firmware-stm32/tools/commission.py --move-unloaded-motor
```

一次约 6 秒，先对齐，再往返一个电周期。固件检查运动方向、重复性、角度、电流和温度。校准指令电压上限 0.28 V，任一相采样绝对值超过 0.60 A 会中止，心跳超过 150 ms 未更新也会中止。数值是代码阈值，实际保护动作要测。出现异响、发热、意外运动或通信中断时直接断电检查，不能依靠电脑脚本急停。

成功后脚本在关桥状态连续两次读到相同结果，才会新建 `firmware-stm32/config/commissioned.local.h`。文件含本机 UID、电角零位和方向，已从 Git 排除。脚本不覆盖已有文件。更换电机、相序、磁铁或编码器后应归档旧文件并重做校准，即使 MCU 没换也一样。

## 4. 试手感

重新编译 **R11_PRODUCT**。未生成本机校准文件时，默认成品镜像可以检查供电和驱动，无法输出扭矩。把带校准的程序下载到另一块 MCU 会锁定启动故障。

先空载检查，确认无异常后断电装带。上电后在屏幕 USB 终端发送 `STATUS`，观察 `motor_connected`、`motor_control_ready`、`motor_zero_confirmed` 均为 true，`motor_gp1_fault` 为 false，`motor_fault_bits` 为 0。满足条件并已做好断电准备后，进入菜单，手动发送 `MOTOR ARM`。再次读取 `STATUS` 确认 `motor_armed`。先试相邻一档，确认方向和力矩正常。发送 `MOTOR OFF` 停止并核对回显，改接线前必须物理断电。

| 功能 | 操作和预期 |
|---|---|
| 表盘、菜单 | 单击确认，双击退回，长按进入设置。菜单循环八档，每档 45°。调节页每档 15°。 |
| 音量 | 一圈 0–100%，两端有止挡，单击静音。默认仅改变本机数值，联动电脑见下文。 |
| 计时器 | 一圈一小时，最多六小时。单击开始或暂停。运行中旋钮缓慢回转，持续逆着回转方向拧可接管调时，松手后继续。停在原处不会积累大幅追赶指令。 |
| 闹钟、秒表 | 闹钟按北京时间运行，默认 07:00、关闭。到点亮屏，轻点解除，无扬声器提示。秒表单击开始或暂停。 |
| 手感与灯光 | 轻柔、标准、清晰三档。已使能且静止的档位模式下，触摸可产生短促反馈。灯效从「设置」进入。 |

正常通信中断 20 ms 时撤掉扭矩，100 ms 时锁故障。掉线后不自动恢复使能。偏好保存需要电机停用、对端确认交出控制权且显示传输排空。用 `STATUS` 检查 `preferences_pending` 和 `preferences_error`，屏幕单机时设置可能只保留到断电。

## 5. USB 校时、电脑音量和天气

在 Windows 用 Python 3 和 pyserial。USB 必须能传数据。先用下面两行找到 VID:PID 为 `303A:1001` 的屏幕序列号。把后面命令里的 `SERIAL` 换成实际值。

```powershell
python -m pip install pyserial
python -m serial.tools.list_ports -v
python firmware-esp32/tools/usb_clock.py once --device-serial SERIAL
python firmware-esp32/tools/usb_clock.py watch --device-serial SERIAL --audio
```

`once` 立即校时并回读。`watch` 持续校时，省略 `--audio` 可只校时。开启音量联动后，首次连接读取 Windows 默认播放设备的音量和静音状态，之后用旋钮控制它。没有独立 RTC 掉电保时，断电后需要重新校时。

可在 `watch` 后追加 `--weather-coords 纬度 经度`。只有指定后，电脑才把这两个数值送到 [Open-Meteo](https://open-meteo.com/en/docs) 获取温湿度，约每 15 分钟刷新，屏幕 30 分钟没有新值会隐藏旧值。音量和天气模式持续占用串口，打开调试终端前在另一窗口执行 `python firmware-esp32/tools/usb_clock.py stop`。停止电脑助手不会停电机。

## 6. 可选灯环

B.J4 的 1、2 脚只供 5 V 和 GND。数据从屏幕 J1.6（GPIO2）单独引出，经过 5 V 供电的 3.3 V 兼容电平转换器接 DIN，例如 SN74AHCT1G125。确认共地、方向、去耦、支路限流和上电时序，避免对未供电器件反灌。固件按 24 颗 WS2812B-2020-V6、GRB 顺序输出，第一颗在正上方，顺时针排列。不同型号先核对时序。

每次启动默认关闭。接好后通过 USB 发 `RING ON`，关闭用 `RING OFF`。菜单只亮一个指针，定时和音量页显示蓝色前端和已走过的彩色段。连续光带效果还要靠扩散罩和灯距。软件限亮不能替代支路保护。

## 诊断速查

| 现象 | 先看哪里 |
|---|---|
| 画面正常，底部 OFFLINE | 确认运行的是逻辑版或产品版，检查 A.J6 的 2、3、5、9 脚和地。看 `motor_rx_fast`、`motor_rx_haptic` 是否递增。 |
| 接上电源仍没动力 | 在 `g_gl30_r10` 看 `bq_result`、`bq_register`、`bq_fault`、`pd_input_mv`、`sys_mv`、`vbus_v`。逻辑版不启动电源管理。动力版在 500 mA 限流下等 PD，启动总时限 3 秒，输入 14–16 V 且状态合格才改到 1.5 A 和 10.5 V 最低系统电压，连续两次合格后才请求动力。 |
| 编码器报错 | 先检查线序、电平和磁铁。关桥后固件最多尝试三次清除 AS5048A 的 EF 错误，随后重新核验角度与诊断，整机已锁故障不会因此自动解除。 |
| 无法使能 | 查 `electrical_zero_valid`、UID、`faults` 和 `motor_zero_confirmed`。消除原因后断电复查，保持保护条件不变。 |

### 资料

电源寄存器参考 [TI BQ25798](https://www.ti.com/lit/ds/symlink/bq25798.pdf#page=59)，编码器清错参考 [AS5048A](https://look.ams-osram.com/m/287d7ad97d1ca22e/original/AS5048-DS000298.pdf#page=20)。屏幕针脚按 [Waveshare 原理图](https://files.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-1.32/ESP32-S3-Touch-AMOLED-1.32-Schematic.pdf) 核对，灯环时序参考 [WS2812B-2020-V6](https://www.tme.com/Document/f57342b0dc3e7d573aa1f8b6b5942fcf/WS2812B-2020-V6_V1.2_EN.pdf#page=4)。校准读写使用 [OpenOCD 内存命令](https://openocd.org/doc/html/General-Commands.html)。
