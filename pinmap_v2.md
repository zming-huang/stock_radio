# ESP32-S3-Touch-ePaper-1.54 引脚映射表 (V2 定稿版)

> 来源: 
> - `11_FactoryProgram/components/port_bsp/epaper_config.h` (FactoryProgram 工厂测试固件)
> - `08_Audio_Test/components/codec_board/board_cfg.txt` Section: `S3_ePaper_1_54` (Audio Test 可运行代码)
> - `08_Audio_Test/main/user_config.h` (Audio Test 可运行代码)
> - `08_Audio_Test/components/board_power_bsp/board_power_bsp.cpp` (电源控制实测逻辑)
> - 交叉核验: XiaoZhi / 08_Audio_Test / 11_FactoryProgram 三套独立可运行固件一致
> - 硬件版本: V2 (ESP32-S3-PICO-1-N8R8, 8MB Flash + 8MB PSRAM)

---

## 1. 主控与基本 I/O

| 信号名称 | 绝对GPIO | 方向 | 电气约束与行为 |
|:---|:---:|:---:|:---|
| **Button BOOT** | **GPIO0** | 输入 | 板载侧边按键，兼具下载烧录引脚。内部上拉，低电平触发。 |
| **Button PWR** | **GPIO18** | 输入 | 电源管理状态按键。 |
| **Status LED** | **GPIO3** | 输出 | 板载可编程指示灯，高电平点亮。可用于触摸反馈闪烁。 |

---

## 2. 共享 I2C 总线 (I2C_NUM_0)

| 信号名称 | 绝对GPIO | 方向 | 说明 |
|:---|:---:|:---:|:---|
| **I2C SDA** | **GPIO47** | 开漏双向 | 核心总线数据线，需 FreeRTOS Mutex 保护 |
| **I2C SCL** | **GPIO48** | 开漏输出 | 核心总线时钟线 |

### 挂载设备

| 设备 | I2C 地址 | 功能 |
|:---|---:|:---|
| **FT6336** (触摸) | **0x38** | 电容触摸控制器 |
| **ES8311** (音频) | **0x18** | 音频编解码器配置接口 |
| **PCF85063** (RTC) | **0x51** | 实时时钟 |
| **SHTC3** (温湿度) | **0x70** | 温度湿度传感器 |

---

## 3. 电子纸 EPD (SPI2_HOST)

| 信号名称 | 绝对GPIO | 方向 | 说明 |
|:---|:---:|:---:|:---|
| **EPD SCK** | **GPIO12** | 输出 | SPI 时钟 (专用硬件 SPI，与音频/I2C 物理隔离) |
| **EPD MOSI** | **GPIO13** | 输出 | SPI 数据 |
| **EPD CS** | **GPIO11** | 输出 | SPI 片选 |
| **EPD DC** | **GPIO10** | 输出 | 数据/命令选择 |
| **EPD RST** | **GPIO9** | 输出 | 电子纸复位 |
| **EPD BUSY** | **GPIO8** | 输入 | 忙检测，刷写期间不可操作 |
| **EPD PWR_EN** | **GPIO6** | 输出 | 电子纸电源使能。**低电平有效**（拉低=供电，拉高=断电） |
| **EPD TP_RST** | **GPIO7** | 输出 | 触摸 IC 复位 (与 FT6336 共用) |

---

## 4. FT6336 电容触摸

| 信号名称 | 绝对GPIO | 方向 | 说明 |
|:---|:---:|:---:|:---|
| **Touch INT** | **GPIO21** | 输入 | 触摸中断引脚，下降沿触发 |
| **TP_RST** | **GPIO7** | 输出 | 复用 EPD TP_RST |

> I2C 通过共享总线 (GPIO47/48)，地址 **0x38**。

---

## 5. ES8311 音频编解码器 (I2S + I2C)

### I2S 音频数据接口

| 信号名称 | 绝对GPIO | 方向 | 说明 |
|:---|:---:|:---:|:---|
| **I2S MCLK** | **GPIO14** | 输出 | 主时钟 (Master Clock) |
| **I2S BCLK** | **GPIO15** | 输出 | 位时钟 (Bit Clock) |
| **I2S WS** | **GPIO38** | 输出 | 字选择 / LRCLK |
| **I2S DOUT** | **GPIO45** | 输出 | 音频数据输出 (ESP32 → ES8311) |
| **I2S DIN** | **GPIO16** | 输入 | 音频数据输入 (MIC → ES8311 → ESP32，本期预留) |

### 电源与功放控制

| 信号名称 | 绝对GPIO | 方向 | 电气约束 |
|:---|:---:|:---:|:---|
| **AUDIO_PWR_EN** | **GPIO42** | 输出 | **音频编解码器电源使能**。**低电平有效**（拉低=供电，拉高=断电）。初始化时必须先拉低，再配置 I2C 寄存器。 |
| **PA_EN** | **GPIO46** | 输出 | **喇叭功放使能**。**高电平有效**。开机必须固化拉低(静音)，播放流稳定后再拉高。 |

> ES8311 I2C 配置接口 (地址 0x18) 复用共享 I2C 总线 (GPIO47/48)。

### 上电时序

```
1. AUDIO_PWR_EN = LOW           (GPIO42=0 → ES8311 供电导通，低电平有效)
2. 延时 10ms (等待电源稳定)
3. I2C 初始化 ES8311 寄存器 (地址 0x18，通过共享 I2C 总线)
4. I2S 启动音频流 (MCLK/BCLK/WS/DOUT)
5. PA_EN = HIGH                  (GPIO46=1 → 开功放出声)
```

---

## 6. TF 卡 (SDMMC 1-bit 模式)

| 信号名称 | 绝对GPIO | 方向 | 说明 |
|:---|:---:|:---:|:---|
| **SD CLK** | **GPIO39** | 输出 | SDMMC 时钟 |
| **SD CMD (MOSI)** | **GPIO41** | 双向 | SDMMC 命令/响应线 |
| **SD D0 (MISO)** | **GPIO40** | 双向 | SDMMC 数据线 0 |

> 注意：该板只连接了 CLK+CMD+D0 三根线，运行在 **SDMMC 1-bit 模式**（不是 SPI 模式），速度远高于 SPI。TF 卡需格式化为 FAT32。

---

## 7. 电池与电源管理

| 信号名称 | 绝对GPIO | 方向 | 说明 |
|:---|:---:|:---:|:---|
| **VBAT_MEAS** | **GPIO17** | ADC输入 | 电池电压检测 (ADC 采样)。**VBAT_PWR 高电平有效**（拉高=开启 VBAT 供电） |
| **EPD_PWR_EN** | **GPIO6** | 输出 | 电子纸电源使能 |
| **AUDIO_PWR_EN** | **GPIO42** | 输出 | 音频电源使能 |
| **Deep Sleep Wake** | **GPIO0** | 输入 | RTC GPIO 唤醒引脚 (复用 BOOT 按键) |

---

## 8. 引脚分配汇总

| GPIO | 功能 | 复用/注意事项 |
|:----:|:----|:----|
| 0 | BOOT Button / Wakeup | Strapping pin，下载模式 |
| 3 | Status LED | — |
| 6 | EPD PWR_EN | — |
| 7 | EPD TP_RST (FT6336共用) | — |
| 8 | EPD BUSY | — |
| 9 | EPD RST | — |
| 10 | EPD DC | — |
| 11 | EPD CS | — |
| 12 | EPD SCK | 硬件 SPI |
| 13 | EPD MOSI | 硬件 SPI |
| 14 | I2S MCLK | 音频 |
| 15 | I2S BCLK | 音频 |
| 16 | I2S DIN | 音频(麦克风输入，预留) |
| 17 | VBAT_MEAS | ADC |
| 18 | PWR Button | — |
| 21 | Touch INT | FT6336 中断 |
| 38 | I2S WS | 音频 |
| 39 | SD CLK | TF卡 |
| 40 | SD MISO | TF卡 |
| 41 | SD MOSI/CMD | TF卡 |
| 42 | AUDIO_PWR_EN | 音频电源 |
| 45 | I2S DOUT | 音频 |
| 46 | PA_EN | 功放使能 |
| 47 | I2C SDA | 共享总线 |
| 48 | I2C SCL | 共享总线 |

**未占用**: GPIO1-2, 4-5, 33-37, 43-44 等可用作未来扩展。

---

> 文档版本: v1.1
> 变更: v1.0 → v1.1
>   - 修正 AUDIO_PWR_EN 极性 (低电平有效，原误写为高电平)
>   - 修正上电时序第1步 (GPIO42=0 → 供电导通)
>   - 补充 EPD_PWR_EN 极性 (低电平有效)
>   - 明确 SD 卡运行于 SDMMC 1-bit 模式
>   - 交叉核验: 08_Audio_Test / 11_FactoryProgram / XiaoZhi 三套独立可运行固件引脚定义一致
> 校验依据: Waveshare 官方 ESP-IDF V2 源码 (commit 2026-04-16)，Audio Test / FactoryProgram 实测可运行代码
> 硬件兼容: ESP32-S3-Touch-ePaper-1.54 (V2 版, PICO-N8R8)
