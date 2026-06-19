# stock_radio 固件构建与测试总结

## 项目概况

**硬件平台**: Waveshare ESP32-S3-Touch-ePaper-1.54 V2  
**SoC**: ESP32-S3-PICO-1-N8R8 (8MB Flash + 8MB PSRAM)  
**显示屏**: 200×200 黑白墨水屏 (SPI, Waveshare 1.54")  
**音频**: ES8311 音频编解码器 + I2S 输出  
**触摸**: FT6336 电容触摸控制器 (I2C)  
**其他外设**: SD 卡槽、RTC (PCF85063)、温湿度传感器 (SHTC3)、VBAT 检测

**ESP-IDF 版本**: v5.5.4

---

## 固件架构

```
main/
├── main.c              # 入口，事件循环，模式切换
├── user_config.h       # 所有引脚/外设配置 + 事件/模式枚举
├── app_event.c/.h      # 应用层事件总线 (基于 esp_event)
├── app_display.c/.h    # EPD 显示驱动封装 (显示文字、价格、状态栏)
├── app_input.c/.h      # 触摸 + BOOT 按钮输入轮询任务
├── app_stock.c/.h      # 股票模式骨架
├── app_radio.c/.h      # 收音机模式骨架 (I2S 音频初始化)
└── CMakeLists.txt      # 组件依赖声明

components/
├── epaper_driver/      # 200×200 墨水屏驱动 (SPI, 全/局部刷新)
├── board_power/        # 板级电源控制 (EPD/音频/ADC 使能)
├── i2c_bsp/            # I2C 总线初始化
├── es8311_codec/       # ES8311 音频编解码器驱动
└── ft6336_touch/       # FT6336 触摸控制器驱动
```

**当前阶段**: Phase 1 完成 — 基础骨架、显示、I2S 音频、触摸输入均已就绪。

---

## 构建修复记录

### 1. 组件依赖缺失

| 文件 | 问题 | 修复 |
|------|------|------|
| `CMakeLists.txt` | `esp_event.h` 找不到 | 添加 `esp_event` 到 REQUIRES |
| `CMakeLists.txt` | `nvs_flash.h` 找不到 | 添加 `nvs_flash` 到 REQUIRES |
| `CMakeLists.txt` | I2S 驱动头文件找不到 | 添加 `esp_driver_i2s` 到 REQUIRES |

### 2. 宏定义缺失

| 文件 | 问题 | 修复 |
|------|------|------|
| `user_config.h:17` | `SPI3_HOST` 未声明 | 添加 `#include <hal/spi_types.h>` (定义了 `spi_host_device_t` 枚举) |
| `epaper_driver.c` | `EPD_WIDTH`/`EPD_HEIGHT` 未定义 | 添加 `#define EPD_WIDTH 200` / `EPD_HEIGHT 200` |

### 3. C 标准库缺失

| 文件 | 问题 | 修复 |
|------|------|------|
| `font_8x16_data.c` | `NULL` 未声明 | 添加 `#include <stddef.h>` |

### 4. FreeRTOS 头文件缺失

| 文件 | 问题 | 修复 |
|------|------|------|
| `app_display.c:20` | 隐式声明 `vTaskDelay`/`pdMS_TO_TICKS` | 添加 `#include <freertos/FreeRTOS.h>` 和 `<freertos/task.h>` |

### 5. ESP-IDF v5.5 API 不兼容

| 文件 | 问题 | 修复 |
|------|------|------|
| `app_radio.c:48-49` | `i2s_std_slot_config_t` 无 `bit_width`/`std_slot` 成员 | ESP-IDF v5.5 改用了 `data_bit_width`/`slot_bit_width`/`slot_mask`，移除了 `std_slot` 字段。同时补充了 `ws_pol`/`bit_shift`/`left_align`/`big_endian`/`bit_order_lsb` 字段 |

### 6. 编译警告转错误

| 文件 | 问题 | 修复 |
|------|------|------|
| `epaper_driver.c:60` | `WF_PARTIAL_1IN54` 定义了但未使用 | 添加 `__attribute__((unused))` (保留波形表供后续局部刷新优化) |

---

## 烧录与运行测试

**烧录命令**: `idf.py -p COM3 -b 460800 flash`  
**串口**: COM3 @ 115200 baud  
**结果**: ✅ 烧录成功，所有数据校验通过

### 启动日志

```
I (2276) EPD: Full refresh done
I (2276) AppDisplay: Display ready (200x200)
I (2276) AppStock: Stock module initialized (skeleton)
I (2286) AppRadio: Radio module initialized (I2S ready, rate=24000 Hz)
I (2286) AppInput: Input subsystem initialized
I (2286) AppInput: Input task started
I (2296) AppStock: Stock mode started
I (4056) EPD: Partial refresh done
I (5806) EPD: Full refresh done
I (5806) main: System ready. Mode: 0
```

**结论**: 
- 固件正常启动，所有模块初始化成功
- 墨水屏正常刷新（全刷 + 局部刷新）
- I2S 音频通道初始化成功（24kHz 采样率）
- 触摸控制器和 BOOT 按钮轮询任务正常运行
- 日志无任何错误或警告

---

## 已知问题与后续计划

### 当前已知问题
1. **局部刷新效率**: 当前 `epd_refresh_partial()` 每次仍发送完整帧缓冲区数据，未使用局部 LUT。后期可调用 `EPD_Init_Partial()` (即设置 `WF_PARTIAL_1IN54` 波形表) 来加速局部刷新。
2. **SPI 时钟**: 当前配置为 40MHz，部分 Waveshare 墨水屏模块可能需要降至 20MHz。

### 后续阶段计划 (Phase 2-5)
- **Phase 2**: 实现 HTTP 股票数据获取 (qt.gtimg.cn) + 显示更新
- **Phase 3**: HTTP 音频流 + MP3 解码 + I2S 播放
- **Phase 4**: SoftAP + Web 服务器配置界面 (手机输入股票代码)
- **Phase 5**: 深度睡眠、低功耗优化、界面打磨

---

## 文件变更清单

| 文件 | 变更类型 | 说明 |
|------|----------|------|
| `main/CMakeLists.txt` | 修改 | 添加 esp_event, nvs_flash, esp_driver_i2s 依赖 |
| `main/user_config.h` | 修改 | 添加 `#include <hal/spi_types.h>` |
| `main/app_display.c` | 修改 | 添加 FreeRTOS 头文件包含 |
| `main/app_radio.c` | 修改 | 修复 I2S slot 配置结构体字段名 |
| `components/epaper_driver/epaper_driver.c` | 修改 | 添加 EPD_WIDTH/HEIGHT 定义，WF_PARTIAL_1IN54 加 unused 属性 |
| `components/epaper_driver/font_8x16_data.c` | 修改 | 添加 `#include <stddef.h>` |
