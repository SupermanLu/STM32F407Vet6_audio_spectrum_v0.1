# STM32F407 音频频谱与音高跟随器（Music-v0.1）

基于 **STM32F407VGT6** 的音频频率检测 / 音高合成学习项目：INMP441 数字麦克风采集 → I2S2 + DMA → CMSIS-DSP FFT 音高检测 → LCD 频谱与音名显示 → PWM 驱动喇叭跟音。

当前主线版本：**I2S 采集 + FFT 音高检测 + LCD 频谱/音名文字 + 跟音器**。
语音录放（PWM 音频 DAC）方案已开发但暂时搁置，代码备份在 [`extras/voice/`](extras/voice/)，未参与编译。

## 功能

- **音频采集**：INMP441（I2S，24bit，16kHz），I2S2_RX + DMA1 Stream3 循环双缓冲，半/全传输中断只置标志
- **FFT 音高检测**：CMSIS-DSP `arm_rfft_fast_f32`，Hann 窗、去直流、幅度谱、谐波修正、抛物线插值
- **LCD 显示**：ILI9488 3.5" SPI TFT（横屏 480×320），80 柱频谱、音名、频率、音分、电平条
- **跟音器**：TIM4_CH1（PB6）PWM 输出检测到的音高，经 8002A 功放推动喇叭；带静音门限、稳定确认和自激保护
- **串口调试**：USART1（PA9，115200 8N1），每 500ms 打印 `freq / note / cents / level`

## 硬件

| 模块 | 接线 |
|---|---|
| INMP441 SCK | PB10（I2S2_CK） |
| INMP441 WS | PB12（I2S2_WS） |
| INMP441 SD | PC3（I2S2_SD） |
| INMP441 GND / VDD | 共地 / **3.3V**（严禁 5V） |
| LCD SCK / MISO / MOSI | PA5 / PA6 / PA7（SPI1） |
| LCD DC / RST / CS | PA3 / PA2 / PA4 |
| LCD 背光 | PA1（TIM2_CH2 PWM） |
| 喇叭功放输入 | PB6（TIM4_CH1 PWM）→ 100kΩ → 104 电容 → 8002A HPOUT |
| 串口 TX / RX | PA9 / PA10 |

**注意**：板载 HSE 晶振是 **8MHz**，工程中 `HSE_VALUE=8000000`、`PLLM=8`、`PLLQ=7`，系统时钟 168MHz，I2S 时钟 86MHz。

跟音器接线（当前主线）：

```
PB6 ──[100kΩ]──[104 电容]── 8002A HPOUT
```

喇叭要远离麦克风，否则会形成声学正反馈（咳嗽一声后一直响个不停）。代码里也有自激保护：同一音连续响超过 1.5 秒会强制静音，等环境安静后再恢复。

## 构建与烧录

工具链：VSCode + CMake Tools + STM32CubeCLT（arm-none-eabi-gcc / Ninja / STM32CubeProgrammer）。

```powershell
cmake --preset Debug          # 配置工程（CMakeCache 丢失时执行）
cmake --build build/Debug     # 编译
```

VSCode 中直接按 **Ctrl+Shift+B**：配置 → 编译 → 烧录 → 复位运行（`.vscode/tasks.json` 已配置）。

命令行烧录：

```powershell
& "C:\ST\STM32CubeCLT_1.18.0\STM32CubeProgrammer\bin\STM32_Programmer_CLI.exe" `
  -c port=SWD -d build/Debug/Music-v0.1.elf -rst
```

编译产物：`build/Debug/Music-v0.1.elf`。

## 工程结构

```
BSP/LCD/          ILI9488 LCD 驱动（按本工程引脚名做了兼容修改）
Core/Inc/         audio.h / scope.h / speaker.h 等头文件
Core/Src/         main.c / audio.c / scope.c / speaker.c
Drivers/CMSIS/DSP CMSIS-DSP 源码（按需裁剪）
extras/voice/     语音录放方案备份（未参与编译）
cmake/            工具链与 CubeMX 生成配置
.vscode/          CMake / 串口 / 一键烧录任务配置
```

## 关键参数

- `Core/Inc/audio.h`：`FFT_SIZE=1024`、`AUDIO_FS=16000`、`AUDIO_FREQ_MIN/MAX=50/4000Hz`、`AUDIO_GATE_LEVEL=0.001`、`AUDIO_USE_LEFT_CHANNEL=1`
- `Core/Inc/scope.h`：`SCOPE_MODE=1`（频谱柱状图，改 0 可切换时域波形）、`SCOPE_SPEC_BARS=80`、`SCOPE_SPEC_DB_MIN/MAX=-80/-10`
- `Core/Inc/speaker.h`：`SPEAKER_ENABLE=1`、`SPEAKER_MIN_DB=-55`、`SPEAKER_TOL_PCT=0.06`、`SPEAKER_MAX_MS=1500`

## 设计约束（必须遵守）

1. 严禁 `HAL_Delay` 或长耗时 `while` 阻塞主循环
2. DMA 中断回调只置标志，FFT / 数据处理全部放主循环
3. 大数组全部静态分配（栈仅 8KB：`_Min_Stack_Size=0x2000`）
4. 优化等级 `-O2`

## 已知坑（面试可讲）

- **F4 HAL 回调名是 `HAL_I2S_RxHalfCpltCallback` / `HAL_I2S_RxCpltCallback`**（"Cplt" 不是 "Complete"），写错会静默链到 weak 空实现
- **`HAL_I2S_Receive_DMA` 的 `Size` 在 24bit 格式下是“24bit 采样数”**，HAL 内部会 `<<1`；传 1024 会让 DMA 搬 2048 halfword 越界覆盖后续变量（曾导致 `htim4.Instance` 被冲成野指针 → HardFault）。正确传 **512**
- **newlib-nano 的 printf 不支持 `%f`**，串口输出用手动拆整数方式
- **CubeMX 重新生成 main.c 时**，`USER CODE END` 注释不要放进循环体内，否则用户代码提取会吞掉花括号
- **LCD 复位脚本**：本工程叫 `LCD_REST`，参考工程叫 `LCD_RSET`；驱动里已做兼容
- **CMSIS-DSP 已按需裁剪**：`ARM_DSP_CONFIG_TABLES` + `ARM_TABLE_*` 只生成 f32 16~2048 点表，避免几百 KB Flash 浪费

## 后续可做

- 恢复 `extras/voice/` 的语音录放方案（按 `voice.h` 顶部说明改 RC 滤波接线）
- 改用外部 I2S DAC 模块（MAX98357A / PCM5102A）获得更好音质
- RTOS 化：把 FFT 和 LCD 刷新拆成独立任务
