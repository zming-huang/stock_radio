# StockRadio Phase 4 网络收音机 — 架构评审报告

> **评审日期**: 2026-06-19  
> **评审依据**: `PHASE_4_RADIO_SPEC.md`  
> **硬件平台**: Waveshare ESP32-S3-Touch-ePaper-1.54 V2 (N8R8)  
> **当前固件**: ESP-IDF v5.5.4, Phase 1-3 完成  
> **评审者**: Sisyphus (OpenCode Orchestrator)

---

## 一、整体评价

| 维度 | 评分 | 说明 |
|------|------|------|
| 架构完整性 | ⭐⭐⭐⭐⭐ | 模式隔离、内存管理、互斥锁、异步刷新均考虑到位 |
| 硬件约束覆盖 | ⭐⭐⭐⭐⭐ | I2C 总线冲突、PSRAM 水位线、双核分配全部覆盖 |
| 可行性 | ⭐⭐⭐⭐☆ | ESP-ADF 兼容性存疑，核心路线需确认 |
| 风险识别 | ⭐⭐⭐⭐☆ | 缺少 MP3 解码库选型和 ESP-ADF 兼容性分析 |

---

## 二、确认设计亮点（无需改动）

下列设计决策已在 spec 中准确定义，与当前项目架构一致，可直接落地：

### 2.1 双模硬隔离

```
MODE_STOCK ↔ MODE_RADIO
```

当前 `app_radio_start/stop()` 已有骨架，`main.c` `on_mode_switch()` 已经处理了 `app_stock_start/stop` 和 `app_radio_start/stop` 的切换。需要确认的是进入 RADIO 模式时**彻底销毁股票轮询任务和 HTTP 连接**（当前 `app_stock_stop()` 已调用 `vTaskDelete`，但 HTTP client 未显式关闭）。

### 2.2 双核分配

| Core | 分配 | 当前状态 |
|------|------|---------|
| Core 0 | Wi-Fi 协议栈、FT6336 触摸轮询、事件循环、EPD 刷新 | `input_task` 已在 Core 1, 需要迁至 Core 0 |
| Core 1 | 音频 Pipeline（HTTP 拉流 → MP3 解码 → I2S 写入） | 当前 `stock_poll_task` 在 Core 1，Radio 模式需抢占 |

**问题**：当前 `input_task` 跑在 Core 1 (`xTaskCreatePinnedToCore(..., 1)`)，与 spec 的 Core 0 分配冲突。Radio 模式下需要将触摸轮询绑定到 Core 0，把 Core 1 完全让给音频。

### 2.3 ICY 元数据异步更新

spec 规定"严禁在音频解码线程中直接调用 EPD 刷新"，当前项目已有 `app_event` 事件总线，可新增：

```c
// user_config.h 新增
APP_EVENT_RADIO_META_UPDATE,  // ICY 元数据到达
```

音频线程仅做 `strncpy` 锁入静态区 + `app_event_post`，主循环事件处理器负责 `app_display_radio_show()` 局部刷新。

### 2.4 切台保护锁

```c
static bool s_radio_switching = false;  // 切台期间忽略手势
```

实现位置：`app_radio.c` 内部状态变量。

---

## 三、关键风险与决策项

### 3.1 🔴 ESP-ADF 兼容性风险（最高优先级）

| 项目 | 数据 |
|------|------|
| 当前 ESP-IDF | **v5.5.4** |
| ESP-ADF 最新版 | release/v2.6 |
| ADF 官方支持上限 | ESP-IDF **v5.3.x** |

ESP-ADF v2.6 基于 ESP-IDF v5.1.x/v5.3.x 构建。IDF v5.4+ 引入了大量 API 变更（I2C master 新架构、SPI 分离、WiFi 配置变化），直接编译 ADF 很可能失败。

#### 方案 A（推荐）：手动 Pipeline + minimp3

```
┌──────────────────┐    ┌──────────────────┐    ┌──────────────────┐
│  esp_http_client  │ → │  PSRAM RingBuf   │ → │   minimp3 解码   │
│  (已有, app_stock)│    │  (512KB, SPIRAM) │    │  (单文件头文件库) │
└──────────────────┘    └──────────────────┘    └────────┬─────────┘
                                                         │
                                                         ▼
                                                  ┌──────────────────┐
                                                  │  I2S DMA 输出    │
                                                  │  (已有, app_radio)│
                                                  └──────────────────┘
```

**优点**：
- 零版本依赖，不与 IDF v5.5 冲突
- 固件体积增量 ~40KB（minimp3），远小于 ADF 的 ~500KB+
- 高度可控，pipeline 状态机自定义
- 当前项目已有 `esp_http_client` 代码可直接复用

**缺点**：
- 手动管理 Ring Buffer 水位线
- 没有 ADF 的 `audio_event_iface` 事件框架（但可用现有 `app_event` 替代）

#### 方案 B：验证 ESP-ADF 兼容性

步骤：
1. 在现有 IDF v5.5.4 环境下 clone ESP-ADF
2. `idf.py add-dependency esp-adf` 尝试编译
3. 如失败 → 评估是否降级 IDF 到 v5.3（涉及 sdkconfig 变更、外设驱动 API 回退）

**不推荐理由**：降级 IDF 可能破坏 Phase 1-3 已验证的外设驱动（I2C、I2S、EPD SPI 在 v5.4+ 有 API 变更），回归测试成本高。

### 3.2 🟡 PSRAM Ring Buffer 实现方式

| 方式 | 优点 | 缺点 |
|------|------|------|
| FreeRTOS `StreamBuffer` | 线程安全内置，阻塞读写 | 最大 64KB（`config.h` 可调但有限制） |
| FreeRTOS `RingBuffer` (`freertos/ringbuf.h`) | 适合定长块，无锁读 | 不适合字节流 |
| **手动实现**（`uint8_t* + head/tail + Semaphore`） | 完全控制，512KB 随意 | 需自行处理线程安全 |

**建议**：手动实现循环字节队列：

```c
typedef struct {
    uint8_t *buf;
    size_t   size;
    size_t   head;
    size_t   tail;
    SemaphoreHandle_t mutex;
    SemaphoreHandle_t data_avail;  // 消费端阻塞用
} psram_ringbuf_t;
```

- 分配：`heap_caps_aligned_calloc(16, 1, 512 * 1024, MALLOC_CAP_SPIRAM)`
- 水位线：`(s_ring.buf + s_ring.size) % ...` 计算存量

### 3.3 🟡 I2C 总线互斥锁改造

**当前问题**：
- `i2c_bsp.c`：无互斥，`i2c_master_transmit()` 直接暴露
- `ft6336_touch.c`：`touch_read()` 内部直接调 I2C
- `es8311_codec.c`：`write_reg()` 内部直接调 I2C
- `touch_read()` 每 50ms 执行一次，与 `es8311_write_reg()` 可能并发

**改造方案**：

```c
// i2c_bsp.h — 新增加锁接口
esp_err_t i2c_bsp_transmit(i2c_master_dev_handle_t dev, const uint8_t *data, size_t len, int timeout_ms);
esp_err_t i2c_bsp_receive(i2c_master_dev_handle_t dev, uint8_t *data, size_t len, int timeout_ms);

// i2c_bsp.c — 内部实现
static SemaphoreHandle_t s_i2c_mutex = NULL;

esp_err_t i2c_bsp_transmit(...) {
    xSemaphoreTake(s_i2c_mutex, portMAX_DELAY);
    esp_err_t ret = i2c_master_transmit(dev, data, len, timeout_ms);
    xSemaphoreGive(s_i2c_mutex);
    return ret;
}
```

**影响范围**：
| 文件 | 改动 |
|------|------|
| `i2c_bsp.c/h` | 新增 mutex 初始化、加锁 transmit/receive |
| `ft6336_touch.c` | 将 `i2c_master_transmit` 替换为 `i2c_bsp_transmit` |
| `es8311_codec.c` | 同上 |

### 3.4 🟢 MP3 解码库选型

| 库 | 语言 | 代码量 | ROM | RAM/帧 | 许可证 | 集成难度 |
|----|------|--------|-----|--------|--------|---------|
| **minimp3** | C89 | ~4K 行 | ~40KB | ~18KB | **MIT** | ⭐⭐⭐⭐⭐ 单文件拷贝 |
| Helix MP3 | C | ~8K 行 | ~60KB | ~25KB | RealNetworks | ⭐⭐⭐⭐ ESP 有移植版 |
| libmad | C | ~15K 行 | ~120KB | ~30KB | GPL | ⭐⭐ 需处理 GPL 合规 |

**推荐 minimp3**：
- 单头文件库（`minimp3.h` / `minimp3_ex.h`）
- 依赖零，直接 `#include "minimp3_ex.h"` 即可
- ESP32-S3 @240MHz 解码 MP3 约消耗 5-10% CPU，绰绰有余
- 输出 PCM 可直接喂 I2S

### 3.5 🟢 ICY 元数据可用性

Spec 假设 ICY 协议可用。实际调研：

| 电台类型 | ICY 支持 |
|---------|---------|
| 蜻蜓 FM (http://live.qingting.fm) | **部分支持** — 部分流带 ICY，部分不带 |
| 喜马拉雅 | **不支持** — 自有协议 |
| 传统 SHOUTcast 电台 | **全支持** |

**建议**：
- 实现 ICY 解析（解析 `icy-metaint` 响应头 + 帧间元数据块）
- 对于不支持 ICY 的流，降级显示**电台名称**（从 NVS/配置文件读取）
- 不阻塞主播放流程

---

## 四、落地实施路径

### Stage 1：基础设施（可并行）

```
阶段 1A: I2C 互斥锁
  ├── i2c_bsp.c 加 mutex + 加锁接口
  ├── ft6336_touch.c 改造为加锁调用
  └── es8311_codec.c 改造为加锁调用

阶段 1B: 模式隔离加固
  ├── app_stock_stop() 显式关闭 HTTP client
  ├── app_radio_start() 前确认 stock 已完全停止
  ├── Radio 模式将 input_task 迁移到 Core 0
  └── 新增切台保护锁 s_radio_switching

阶段 1C: MP3 解码库植入
  ├── 拷贝 minimp3.h / minimp3_ex.h 到 components/mp3_decoder/
  ├── 封装 mp3_decode_frame() 接口
  └── 验证单文件解码输出 PCM
```

### Stage 2：Pipeline 骨架（在 Stage 1C 之后）

```
阶段 2A: PSRAM Ring Buffer
  ├── components/psram_ringbuf/ — 512KB 环形队列
  ├── 水位线计算 API
  └── 数据可用信号量

阶段 2B: HTTP 流读取
  ├── 基于 app_stock.c 的 esp_http_client 改造
  ├── 长连接 keep-alive + chunked 响应处理
  └── 写入 PSRAM Ring Buffer

阶段 2C: Pipeline 组装
  ├── app_radio_start() 创建三个任务：
  │   ├── http_reader_task   (Core 0)
  │   ├── mp3_decoder_task   (Core 1)
  │   └── i2s_writer_task    (Core 1)
  ├── 水位线触发解码启动（≥256KB）
  └── 播放/暂停/停止控制
```

### Stage 3：交互与 UI（在 Stage 2 之后）

```
阶段 3A: 切台逻辑
  ├── 销毁 Pipeline → 更新 URL → 重建 Pipeline
  ├── 切台期间 I2C 静音 ES8311
  └── 切台保护锁防止误触

阶段 3B: 音量控制
  ├── 上下滑动 → 调节 ES8311 DAC 音量
  ├── I2C 加锁写寄存器
  └── EPD 局部刷新音量条

阶段 3C: ICY 元数据显示
  ├── 响应头解析 icy-metaint
  ├── 帧间元数据块解析
  ├── 通过 app_event_post(APP_EVENT_RADIO_META_UPDATE) 异步通知
  └── 主循环 EPD 局部刷新
```

---

## 五、需管理员决策的事项

| # | 决策项 | 方案 A | 方案 B | 建议 |
|---|--------|--------|--------|------|
| **D1** | Pipeline 框架 | **手动组装 + minimp3** | 尝试 ESP-ADF + 可能降级 IDF | **方案 A** |
| **D2** | Ring Buffer 实现 | **手动循环队列 + 信号量** | FreeRTOS StreamBuffer（64KB 限制） | **方案 A** |
| **D3** | MP3 解码库 | **minimp3 (MIT, 40KB)** | libmad (GPL, 120KB) | **minimp3** |
| **D4** | 首个测试电台 | 蜻蜓 FM 测试流 | SHOUTcast 目录流 | **先 SHOUTcast（ICY 稳定），后蜻蜓 FM** |
| **D5** | PSRAM Ring Buffer 大小 | **512KB** | 256KB（省空间） | **512KB**（8MB PSRAM 富裕） |

---

## 六、与现有代码的边界

| 模块 | 受 Phase 4 影响 | 改动量 |
|------|----------------|--------|
| `main.c` | 模式切换逻辑加固 | 小 |
| `user_config.h` | 新增 `APP_EVENT_RADIO_META_UPDATE` | 小 |
| `app_wifi.c` | 无改动（WiFi 已双模运行） | 无 |
| `app_stock.c` | `stop()` 需显式关 HTTP client | 小 |
| `app_input.c` | 手势映射需根据模式切换 | **中** |
| `app_display.c` | 新增 radio UI 绘制函数 | **中** |
| `app_radio.c` | 骨架→完整实现 | **大** |
| `i2c_bsp.c` | 加互斥锁 | **中** |
| `ft6336_touch.c` | I2C 调用加锁 | 小 |
| `es8311_codec.c` | I2C 调用加锁 | 小 |
| 新增: `components/psram_ringbuf/` | 新组件 | **新增** |
| 新增: `components/mp3_decoder/` | 新组件（minimp3 封装） | **新增** |

---

## 七、附录：参考资源

| 资源 | 链接 |
|------|------|
| minimp3 仓库 | https://github.com/lieff/minimp3 |
| ESP-IDF I2S 文档 (v5.5) | https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/peripherals/i2s.html |
| ESP-IDF HTTP 客户端 | https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/protocols/esp_http_client.html |
| ESP-IDF Ring Buffer | https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/api-reference/system/freertos_additions.html#ring-buffers |
| 现有 I2S 初始化 | `firmware/main/app_radio.c` — 已验证 v5.5 兼容 |
| 现有 HTTP 客户端 | `firmware/main/app_stock.c` — `fetch_stock_data()`  |
| ICY 协议规范 | https://cast.readme.io/docs/icy-metadata |
