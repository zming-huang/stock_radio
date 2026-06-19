# StockRadio 最终执行训令：Phase 4 网络收音机架构决议与落地路线图

> **文件状态**: 最终定稿 (管理员签发，OpenCode 团队立即执行)
> **基准软件**: ESP-IDF v5.5.4 (禁止降级)
> **目标外设**: ES8311 Codec (I2S/I2C), FT6336 Touch (I2C), 1.54" EPD (SPI)

---

## 一、 五大核心决策项最终裁决 (Decisions)

针对评审报告第三章提出的关键风险，项目组做出如下最终技术路径裁决，不再进行二次评审：

### 【D1 & D3】音频框架与解码库：方案 A (手动组装 Pipeline + minimp3)
* **决议**：**彻底放弃引入 ESP-ADF 框架**，防止因版本不兼容破坏现有代码稳定性。
* **执行规范**：直接复用现有的 `esp_http_client` 进行流式拉取。在 `components/` 下新建 `mp3_decoder` 组件，直接植入 MIT 许可证的 **minimp3** 单头文件库。
* **性能边界**：利用 S3 的 240MHz 双核算力，将 MP3 解码开销控制在 5-10% CPU 内，输出的 PCM 数据直接喂入已有 `app_radio.c` 的 I2S DMA 驱动。

### 【D2 & D5】抗抖动缓冲区：方案 A (手动 PSRAM 循环队列，512KB)
* **决议**：避开 FreeRTOS StreamBuffer 的 64KB 容量上限限制，全面启用 8MB 片外 PSRAM 资源。
* **执行规范**：新建 `components/psram_ringbuf/` 组件，使用 `heap_caps_aligned_calloc` 分配 **512KB** 对齐内存。使用信号量（Semaphore）对消费端（解码线程）进行阻塞保护。
* **水位线控制**：冷启动或切台时，缓冲区存量 $\ge$ 256KB（50%）方可向解码线程发送唤醒信号，硬性抵抗 3-5 秒的网络局域网抖动。

### 【D4】首个测试电台选型：先 SHOUTcast 标准流，后蜻蜓 FM
* **决议**：鉴于蜻蜓 FM 部分流不携带标准 ICY 头，第一阶段必须使用标准的 SHOUTcast 目录流（如开源网络电台）作为开发验收源，确保 ICY 解析器逻辑百分之百闭环。
* **降级策略**：第二阶段接入蜻蜓 FM 时，若检测不到 `icy-metaint` 响应头，系统必须**自动优雅降级**为显示 NVS 固化的本地静态电台名称，严禁阻塞或导致长连接播放崩溃。

---

## 二、 架构纠偏与红线指标 (Architectural Corrections)

OpenCode 团队在 Stage 1 必须无条件纠正现有骨架代码中的以下三大隐患：

### 1. 触摸任务跨核搬迁 (Core Re-pinning)
* **现状错误**：当前 `input_task` 错误地跑在 Core 1 上，会与高密度的音频解码发生严重的算力抢占。
* **重构指令**：立刻将 `input_task` 修改为 `xTaskCreatePinnedToCore(..., 0)`，使其与 Wi-Fi 协议栈共同归属于 **Core 0**。将 **Core 1** 物理腾空，专供 `mp3_decoder_task` 和 `i2s_writer_task` 的硬实时音频输出。

### 2. 股票模块销毁漏洞修复 (HTTP Client Clean)
* **现状错误**：当前 `app_stock_stop()` 仅调用了 `vTaskDelete` 销毁任务，导致底层的 `esp_http_client` 句柄悬空，未显式断开 TCP 连接。
* **重构指令**：必须在销毁轮询任务前，显式调用 `esp_http_client_cleanup()`，彻底断开与腾讯股票服务器的 HTTP 长连接，释放套接字描述符和网络带宽。

### 3. I2C 总线级 Mutex 改造 (Anti-Collision)
* **重构指令**：全面封杀 `ft6336_touch.c` 和 `es8311_codec.c` 直接裸调 `i2c_master_transmit` 的行为。
* **代码规范**：在 `i2c_bsp.c` 内置 `s_i2c_mutex` 互斥锁。对外封装 `i2c_bsp_transmit()` / `i2c_bsp_receive()` 接口，内部执行 `xSemaphoreTake(s_i2c_mutex, portMAX_DELAY)` 保护。确保 50ms 频率的触摸读数与音量调节、切台写寄存器绝对互斥。

---

## 三、 落地实施路径与阶段检查点 (Milestones)

整个 Phase 4 严禁盲目大面积写代码，必须按照以下三个 Stage 递进推进，每阶段编译通过并确认串口日志后方能进入下一阶段：

### Stage 1：地基加固与库植入（预计工期：1-2天）
1. **任务 1**：重构 `i2c_bsp.c` 互斥锁，全局替换触摸与音频芯片的 I2C 读写入口。
2. **任务 2**：修复 `app_stock_stop()` 释放句柄漏洞，并将 `input_task` 绑定到 Core 0。
3. **任务 3**：新建 `components/mp3_decoder`，将 `minimp3.h` 植入，封装一个纯净的、无外部依赖的 `mp3_decode_frame()` 测试接口。
* **Stage 1 检查点**：固件编译通过，股票模式正常运行。手势滑动进入收音机模式后，串口打印 `app_stock: HTTP client cleaned up successfully`，且触摸依然响应。

### Stage 2：无 ADF 异步流水线搭建（预计工期：2-3天）
1. **任务 1**：编写 `psram_ringbuf.c`，实现基于 PSRAM 的循环字节队列及水位线查询 API。
2. **任务 2**：在 `app_radio.c` 内创建 `http_reader_task` (Core 0)，通过 `esp_http_client` 持续拉取音频流并塞入环形缓冲区。
3. **任务 3**：创建 `mp3_decoder_task` (Core 1)，阻塞等待水位线 $\ge$ 256KB 信号；唤醒后解码，并将 PCM 喂给 `i2s_writer_task` 级联输出。
* **Stage 2 检查点**：连接 SHOUTcast 测试流，喇叭成功流利发出声音。串口能清晰观测到水位线从 0% 积攒到 50% 唤醒解码器的对齐日志。

### Stage 3：异步 UI 交互与 ICY 节目单局部刷新（预计工期：1-2天）
1. **任务 1**：在 `http_reader_task` 的 HTTP 响应头解析中，拦截 `icy-metaint`。根据其给出的字节间隔，在数据流中提取元数据字符串。
2. **任务 2**：提取到节目名后，通过 `app_event_post(APP_EVENT_RADIO_META_UPDATE)` 向系统总线抛出事件。
3. **任务 3**：主循环捕获事件，调用 `app_display.c` 对墨水屏下半部控制台执行**局部刷新 (Partial Refresh)**，防止全屏闪烁。
4. **任务 4**：加入 `s_radio_switching` 切台状态锁，关联左右滑动切台与上下滑动调音。

---

## 四、 验收串口标准日志规范 (UART Log Spec)

交付时，必须通过串口控制台严格体现以下自建 Pipeline 的流转状态：

```log
// 进入收音机模式，彻底清理旧模式连接与任务搬迁
I (200100) main: Mode switch triggered: STOCK -> RADIO.
I (200110) app_stock: Disconnecting HTTP client gracefully...
I (200120) app_stock: HTTP client cleaned up successfully. Task deleted.
I (200130) app_input: Touch task repinned to Core 0.

// 自建 Pipeline 初始化与 512KB PSRAM 充能
I (201500) app_radio: Initializing Custom Pipeline [HTTP -> PSRAM_RB -> MINIMP3 -> I2S].
I (201510) psram_rb: Allocated 512KB bytes aligned buffer in SPIRAM.
I (201550) app_radio: Connecting to SHOUTcast URL: [http://example.radio.com/stream.mp3](http://example.radio.com/stream.mp3)
I (201900) app_radio: HTTP responsive. Found icy-metaint: 16000. Parsing enabled.
D (202000) psram_rb: Watermark: 64KB/512KB (12%) - Decoder sleeping...
D (202200) psram_rb: Watermark: 258KB/512KB (50%) - Watermark threshold reached!
I (202205) app_radio: Signaling and unblocking MP3 Decoder Task on Core 1.
I (202220) mp3_dec: minimp3 initialized. First frame decoded. SampleRate: 44100, Channels: 2.

// 异步接收 ICY 节目名更新并触发 EPD 局刷
I (205000) app_radio: Extracted ICY Metadata: [StreamTitle='Classic Jazz Live Night']
I (205010) main: App event posted: APP_EVENT_RADIO_META_UPDATE.
I (205050) app_display: EPD performing partial refresh on program text region [Y:140-180].

// 滑动切台互斥保护
I (212000) app_input: Swipe left detected. Switching to next station.
I (212005) app_radio: s_radio_switching set to TRUE. Ignoring touch inputs.
I (212010) bsp_i2c: Mutex acquired. Muting ES8311 via register 0x1A. Mutex released.
I (212050) app_radio: Pipeline torn down. Freeing memory...