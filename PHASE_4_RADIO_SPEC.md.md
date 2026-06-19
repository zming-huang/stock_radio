# StockRadio 项目规划书：Phase 4 网络收音机核心架构与全栈开发路线

> **文档状态**: 架构评审稿 (用于指导 OpenCode 团队实质性开发)  
> **基准硬件**: Waveshare ESP32-S3-Touch-ePaper-1.54 V2 (ESP32-S3-PICO-1-N8R8)  
> **软件体系**: ESP-IDF v5.5.4 + ESP-ADF 音频开发框架  
> **核心架构核心**: 强隔离、防抖动、总线互斥、零代码重入、高稳定实时流播放  

---

## 一、 项目概述与开发目标

在 Phase 3/3.5 攻克了“手机 SoftAP 交互配网”与“多股手势切换”的稳定性地基后，系统正式进入 **Phase 4 网络收音机（Network Radio）** 开发阶段。  

网络收音机涉及**长连接网络音频流拉取、软实时音频解码（MP3）以及硬件 I2S DMA 持续输出**。由于高频网络 I/O 与密集 CPU 计算并存，本阶段的目标是在不破坏墨水屏驱动和系统稳定性的前提下，高标准打通 **HTTP 流 $\rightarrow$ 内存缓冲区 $\rightarrow$ 软件解码 $\rightarrow$ I2S 硬件输出 $\rightarrow$ ES8311 Codec** 的全链路，并实现人性化的电台切台与音量手势交互。

---

## 二、 顶层架构：模式隔离与资源分配

为了防止音频流受到股票网络轮询的干扰（导致爆音、卡顿），也为了防止双核算力过载，系统强制执行**双模式物理隔离机制**。

### 2.1 状态迁移与任务销毁
* **模式硬隔离**：系统划分 `MODE_STOCK`（股票模式）与 `MODE_RADIO`（收音机模式）。
* **资源彻底释放**：当用户触发手势进入 `MODE_RADIO` 时，主事件循环必须显式**暂停或销毁** `app_stock.c` 中的行情轮询定时器与 `chart_worker_task` 线程，完全断开与腾讯股票服务器的连接，将全部网络带宽与 CPU 算力独占式向音频流倾斜。

### 2.2 CPU 双核算力分配调度
* **Core 0 (系统与交互核心)**：承载 Wi-Fi 协议栈、TCP/IP 状态机、FT6336 触摸轮询任务（`input_task`）以及主事件循环（系统事件路由、墨水屏刷新控制）。
* **Core 1 (音频硬实时核心)**：承载 ESP-ADF 的音频流水线（Pipeline）任务、包括 HTTP 拉流线程、MP3 软件解码线程、I2S 写入线程。通过硬件多核物理隔离，确保音频解码时钟不受 UI 刷新的任何干扰。

---

## 三、 ESP-ADF 音频流水线 (Pipeline) 拓扑设计

音频处理核心采用 ESP-ADF 标准的链式流控模型，各节点通过无锁环形缓冲区（Ring Buffer）实现异步解耦生产与消费：

┌──────────────────────┐      ┌──────────────────────┐
│  http_stream_reader  │ ──>  │  PSRAM Ring Buffer   │
│   (HTTP 异步拉流)     │      │   (512KB 动态抗抖动) │
└──────────────────────┘      └──────────────────────┘
│
▼
┌──────────────────────┐      ┌──────────────────────┐
│  i2s_stream_writer   │ <──  │     mp3_decoder      │
│  (I2S 硬件 DMA 驱动)  │      │    (Core 1 软解码)   │
└──────────────────────┘      └──────────────────────┘
│
▼
┌──────────────────────┐
│  ES8311 Audio Codec  │  <── 物理 I2C (0x11) + I2S 物理总线
└──────────────────────┘


### 3.1 核心组件节点技术规格

1. **HTTP Stream Reader (`http_stream`)**
   * **职责**：建立对蜻蜓FM等电台提供的音频 URL 的 HTTP GET 持续流连接。
   * **配置**：堆栈大小分拨 `stack_size >= 6KB`。使能 `enable_playlist_parser` 以增强对流媒体重定向和 M3U8 的弹性支持。
2. **MP3 Decoder (`mp3_decoder`)**
   * **职责**：将网络流中消费的 MP3 原始帧实时解码为 PCM 二进制音频。
   * **配置**：固定绑定调度在系统 `Core 1` 运行。
3. **I2S Stream Writer (`i2s_stream`)**
   * **职责**：利用 ESP32-S3 的 I2S 硬件外设，将 PCM 数据通过 DMA 发送至 ES8311 音频芯片。
   * **配置**：基于 ESP-IDF v5.5 最新 API 进行 Slot 配置（`ws_width`, `ws_pol`, `bit_shift` 参数匹配）。配置 DMA 缓冲区为 `dma_buf_count = 3`, `dma_buf_len = 512`，在低延迟与防断流间取得最佳平衡。

---

## 四、 内存管理与抗网络抖动策略 (Anti-Jitter)

网络流媒体由于公网网速波动，极易产生间歇性断流导致喇叭发出“哒哒”空载声。本项目深度压榨硬件 **8MB 片外 PSRAM** 能力，构建高级防抖护城河。

### 4.1 PSRAM 托管大环形缓冲区
* **严禁片内开辟**：严禁将音频缓冲区分配在宝贵的片内 SRAM 中。
* **分配规格**：显式指定内存分配标志位（`MALLOC_CAP_SPIRAM`），在 PSRAM 中开辟一个容量高达 **512KB** 的独立无锁环形缓冲区（Ring Buffer），承接在 HTTP 拉流节点与解码节点之间。

### 4.2 延迟启动水位线控制（Watermark Control）
* **冷启动挂起**：当 Pipeline 启动或切换电台时，解码器（`mp3_decoder`）默认进入阻塞/挂起态。
* **水位线拦截**：HTTP 拉流节点持续向 PSRAM 缓冲区注入数据，直至**环形缓冲区内数据存量达到 50%（256KB）以上时**，触发自定义水位线事件（Watermark Event）。
* **唤醒解码**：主控捕获该事件后，方可唤醒解码器和 I2S 持续输出。该机制确保了设备拥有对抗至少 3~5 秒公网瞬时断网/网络抖动的能力。

---

## 五、 硬件守卫：I2C 共享总线强互斥隔离 (Anti-Collision)

这是本阶段最致命的底层硬件冲突隐患，开发团队必须执行**零容忍**的硬性隔离设计。

### 5.1 物理冲突点深度剖析
硬件电路上，**FT6336 电容触摸芯片（I2C 地址 `0x38`）** 与 **ES8311 音频编解码芯片（I2C 地址 `0x11`）** 挂载在**同一组物理 I2C 总线**上。  
* **死锁风险**：用户在滑动屏幕调节音量或切台时（`input_task` 中断高频读取触摸 I2C 坐标），音频切台任务或 ADF 框架可能同时在另一个线程调用 I2C 去改写 ES8311 的音量寄存器，导致 I2C 控制器硬件死锁或发生系统 Panic 崩溃。

### 5.2 解决方案：总线级互斥锁 (Bus Mutex)
* **抽象 BSP 隔离**：要求 OpenCode 严禁在各自模块（`app_input.c` 或 `app_radio.c`）中私自调用底层的 `i2c_master_transmit` API。
* **互斥锁封装**：在 `i2c_bsp.c` 中必须初始化一个 FreeRTOS 互斥信号量 `s_i2c_bus_mutex`。所有对 I2C 总线的写、读操作，必须采用统一的、被 Mutex 包裹的公共 BSP 接口。
* **切台保护锁**：引入状态保护。切换电台（涉及 Pipeline 销毁与重建，耗时较长）期间，必须置位全局状态忙碌锁 `s_radio_switching = true`，此状态下忽略一切手势误触。

---

## 六、 交互控制、ICY 元数据解析与墨水屏刷新

### 6.1 ICY 流媒体节目单异步解析
* **元数据拦截**：在 `http_stream` 中开启 ICY 元数据侦听。当流中穿插有当前播放的电台名称或正在播放的曲目名时，触发 `AUDIO_STREAM_GET_META` 回调。
* **跨线程解耦红线**：严禁在音频解码线程的回调函数中直接调用墨水屏（EPD）的刷新函数（因为 EPD 刷写是高延时阻塞操作）。
* **异步总线路由**：回调函数内仅将节目字符串通过安全拷贝（`strncpy`）锁入静态区，随后向主事件总线发送自定义事件 `APP_EVENT_RADIO_META_UPDATE`。
* **局刷防闪烁**：主线程事件循环捕捉到元数据事件后，计算好屏幕下半部分的“当前电台/节目单”文本物理区域，**强制采用快速局部刷新（Partial Refresh）**动态更新文字，屏幕上半部分UI维持不动，杜绝全屏黑白闪烁。

### 6.2 触摸手势映射字典 (FT6336 Gestures)
系统进入收音机模式后，`app_input.c` 自动加载收音机专属手势映射：
* **左右水平滑动 (Swipe Left / Right)**：步进 NVS 闪存中固化的电台列表（Playlist Container），触发优雅销毁当前 Pipeline $\rightarrow$ 重载新 URL $\rightarrow$ 重建 Pipeline。
* **上下垂直滑动 (Swipe Up / Down)**：触发音量调节。计算滑动位移后，调用 I2C 互斥接口改写 ES8311 寄存器，同时局部刷新屏幕上的音量百分比进度条。

---

## 七、 落地开发路线图 (Milestones)

OpenCode 团队必须严格按照以下递进步骤推进，每步完成后需提供控制台输出作为验收凭证：

* **第一阶段：基地建设与模式解耦**
  1. 重构 `main.c` 模式控制，实现进入 Radio 模式时彻底挂起股票任务，腾出 Wi-Fi。
  2. 实现 `i2c_bsp.c` 互斥锁，全局重构触摸与音频芯片的 I2C 访问入口。
* **第二阶段：ADF 流水线组装与片外缓冲**
  1. 引入 ESP-ADF 核心，组装 HTTP $\rightarrow$ PSRAM $\rightarrow$ MP3 $\rightarrow$ I2S 骨架。
  2. 调优 PSRAM 水位线控制，确保缓冲达到 256KB 前音频输出严格保持静音待命。
* **第三阶段：UI 与手势接线**
  1. 绘制收音机控制台 EPD UI。
  2. 接入 ICY 异步事件，打通局刷文字更新。
  3. 绑定左右滑动切台与上下滑动调音。

---

## 八、 验收控制台标准日志规格 (UART Log Spec)

OpenCode 团队提交的功能，在各种运行边界下必须完美契合以下串口日志输出规格，以便快速进行自动化审计：

```log
// 1. 成功执行模式平滑迁移
I (150100) main: Mode switch triggered: STOCK -> RADIO.
I (150110) app_stock: Suspending stock poll task and chart worker task. Cleared timers.
I (150150) app_wifi: Wi-Fi bandwidth fully dedicated to Audio Stream.
I (150200) app_display: Drawing Radio Controller Main Console Base UI (Full Refresh)...

// 2. 音频流水线启动与大容量 PSRAM 水位充能
I (151500) app_radio: Initializing ADF Pipeline [HTTP -> PSRAM -> MP3 -> I2S].
I (151520) app_radio: Connecting to URL: [http://live.qingting.fm/live/1234/64k.mp3](http://live.qingting.fm/live/1234/64k.mp3)
I (151800) app_radio: HTTP Stream connected. Server supports ICY Metadata.
D (151900) app_radio: Ring Buffer filling... Current watermark: 128KB / 512KB (25%)
D (152100) app_radio: Ring Buffer filling... Current watermark: 260KB / 512KB (50%)
I (152110) app_radio: Watermark threshold reached. Unblocking MP3 Decoder...
I (152120) app_radio: Pipeline running. Audio playing via ES8311 (I2S DMA active).

// 3. 异步捕获电台元数据，引发安全局部刷新
I (156000) app_radio: ICY Metadata captured: StreamTitle='Tiantai Late Night Financial Talk'
I (156010) main: Dispatching APP_EVENT_RADIO_META_UPDATE to main event loop.
I (156050) app_display: EPD Partial Refresh on Area [Y:140-180] for title text. No full flash.

// 4. 水平滑屏触发安全切台，总线互斥锁协同工作
I (182000) app_input: Touch pattern recognized: SWIPE_LEFT. Radio station next requested.
I (182010) app_radio: Destructing current pipeline gracefully... Done.
I (182050) bsp_i2c: Mutex acquired. Reconfigured ES8311 register for mute. Mutex released.
I (182100) app_radio: Switching playlist index [0] -> [1]. Fetching new URL...