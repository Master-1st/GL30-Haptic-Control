# A 板固件 · STM32G474CET6

打开 [GL30_A_R11.uvprojx](cubemx/GL30_AMOLED_V7/MDK-ARM/GL30_A_R11.uvprojx)。使用 Keil MDK、Arm Compiler 6.21 和 STM32G4xx_DFP 2.2.0。先按[整机指南](../docs/firmware-r31-cn.md)确认接线。

| 目标 | 什么时候用 |
|---|---|
| `R11_LOGIC_ONLY` | 第一次上电。检查通信、编码器、ADC 和温度，保持动力关闭。 |
| `R11_CALIBRATE` | 拆掉同步带后，通过 SWD 对固定好的空载电机做一次正反向校准。 |
| `R11_PRODUCT` | 使用本机校准结果。无校准时，允许检查供电和驱动自检，禁止输出扭矩。 |

[主循环和中断](app/gl30_app.c) · [参数与引脚](config/board_config.h) · [相位校准](control/phase_align.c) · [电源板](drivers/bq25798.c) · [手感](haptics/haptics.c) · [保护](safety/safety_supervisor.c)

软件设定为 40 kHz PWM、4 kHz 角度观测、2 kHz 手感更新。调试窗口保留原变量名 `g_gl30_r10`，其中 `revision` 应为 11。逐机生成的 `config/commissioned.local.h` 仅在本机保存，避免将校准值带到另一块板上。

旧的 GL30_AMOLED_V7 工程只保留逻辑检查。若使用 NUCLEO-G474RE 和 DRV8316REVM，另见[早期评估板工程](bench/NUCLEO_G474RE_FOC/README_CN.md)。
