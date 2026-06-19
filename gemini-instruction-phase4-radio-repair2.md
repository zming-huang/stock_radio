# StockRadio 管理员最高执行训令：攻克 I2S 状态机死锁与金融数据脱壳加固

> **文件状态**：最终执行稿（管理员签发，OpenCode 团队立即无条件执行）
> **核心约束**：本训令属于架构级故障导向指挥，**严禁包含任何具体的 C 语言功能代码片段**。所有生命周期修复与字符串指针重构必须由 OpenCode 团队独立攻坚闭环。

---

## 一、 运行状态总评与风险定性

针对 OpenCode 团队提交的最新上电执行报告，管理层做出以下评估：

### 1. 肯定阶段性成果

系统已成功实现双模 Wi-Fi 稳定分流，ES8311 音频编解码器在 24kHz 采样率下正常激活，触摸屏（FT6336）与墨水屏（EPD）的基础驱动地基全部打通，且成功拉取到了首笔标准的茅台股票静态数据。这证明底层的多总线并发控制（I2C/SPI）架构设计是完全正确的。

### 2. 灾难级缺陷定性

报告中提出的两条 **⚠️ 发现的问题** 属于典型的嵌入式系统上层状态机偶合与数据协议边界漏洞：

* **I2S 状态崩溃（P0 级灾难）**：重复初始化抛出 `ESP_ERR_INVALID_STATE` 并引发栈溢出，导致整个系统重启，直接摧毁了收音机模式的可连续运行性。
* **K 线图解析死锁（P1 级缺陷）**：腾讯金融接口（`web.ifzq.gtimg.cn`）的数据格式不匹配，导致数字化图表完全不可用，业务链路中断。

为此，管理员现正式下达针对性的**架构修正与加固训令**：

---

## 二、 针对 I2S 重复初始化与栈溢出（P0）的架构修正令

### 1. 根因剖析

在 ESP-IDF v5.x 新版音频驱动中，I2S 通道的生命周期受到严格的内部状态机保护。当系统从股票模式切回收音机模式时，`app_radio_init()` 试图重新分配已被占用的 I2S 硬件资源，从而触发 `ESP_ERR_INVALID_STATE`。

更致命的是，由于错误处理路径中可能包含了高能耗的日志打印（如 `esp_err_to_name()` 嵌套），或在异常状态下陷入了任务内递归/频繁重试，直接瞬间撑破了 `audio_pipe` 任务分配的微型栈空间，触发了 `Stack Overflow` 硬件看门狗复位。

### 2. 解决方案：改“动态销毁”为“单例挂起”架构

指令 OpenCode 团队彻底重构 I2S 的配置生命周期，废弃在模式切换时反复调用销毁与重建的逻辑：

* **全局单例初始化（Boot Time）**：将 I2S 通道的创建（`i2s_new_channel`）与核心参数配置移出 `app_radio.c` 的启动流程，提升至系统上电的主初始化链中。整个设备生命周期内，I2S 通道只创建一次。
* **轻量化开关（Mode Switch Time）**：
* 当进入 `MODE_RADIO` 时，仅执行 I2S 通道的**显式使能**命令（如 `i2s_channel_enable`），直接拉活 DMA。
* 当切回 `MODE_STOCK` 时，仅执行 I2S 通道的**显式禁用**命令（如 `i2s_channel_disable`），安全挂起硬件，释放总线，不销毁句柄。


* **防御性防线（Stack Hardening）**：无条件将 `audio_pipe` 任务的创建栈深度（Stack Size）配置宏**扩大一倍**（建议调整至 6KB - 8KB 字空间），为底层复杂的流媒体解码网络异常留出充裕的栈帧安全水位。

---

## 三、 针对腾讯分钟线 JSONP 格式脱壳（P1）的攻坚令

### 1. 根因剖析

腾讯财经（`web.ifzq.gtimg.cn`）的接口为了适配传统 Web 端的跨域请求，其返回的并不是纯净的 JSON 字符串，而是包裹了 JavaScript 回调函数名的 **JSONP 格式**（例如：`_cb_min_sh600519({"code":0,...});`）。标准 cJSON 解析器在面对非 `{` 或 `[` 开头的非法字符时，会直接报错返回 `NULL`。

### 2. 解决方案：实现高鲁棒性的“数据脱壳提取器”

OpenCode 团队必须在 `AppStockChart` 组件的 `parse_chart_json()` 之前，前置一套纯字符指针级的物理过滤机制：

* **寻找有效边界（Pointer Search）**：利用标准 C 库函数，在接收到的 HTTP 原始缓冲区中，正向检索第一个字符 `{` 的内存指针位置，作为真正的 JSON 核心起点。
* **截断脏尾部（Tail Truncation）**：从该起点向后计算，或者反向检索最后一个字符 `}` 的位置，将其下一个字节直接写入 `\0`（空字符），从而彻底物理剥离掉 JSONP 的右括号和分号。
* **安全交付**：将这个经过“脱壳处理”的纯净子字符串指针传递给 `cJSON_Parse`，彻底解决格式不匹配引发的图表瘫痪。

---

## 四、 针对 Wi-Fi Reason=4 断连（P3）的容错策略

### 1. 根因剖析

Wi-Fi 断连错误码 `Reason=4`（`WIFI_REASON_ASSOC_EXPIRE`）通常由于局域网路由器的接入租期到期、多路由环境下的弱信号漫游踢除或 AP 侧的物理资源清理引起。

### 2. 解决方案

鉴于系统目前的底层事件循环已经成功触发了自动重连机制（Auto Reconnect），此问题归类为非致命的软环境干扰。OpenCode 仅需在 Wi-Fi 事件回调中，针对 `WIFI_REASON_ASSOC_EXPIRE` 打印一行包含 RSSI（信号强度）的 `W` 级别警告日志即可，**严禁**让此处的断连事件引发上层收音机或股票任务的 panic。

---

## 五、 下一轮交付标准与日志对齐规范

重构完成后，OpenCode 团队需提交连续切换模式 5 次以上、且成功渲染 K 线图的完整启动和运行日志。串口日志必须严格包含以下时序特征节点：

```log
I (4500) I2S_HAL: Single Instance Initialized Successfully. Handle locked.
...
I (8200) AppInput: Long press detected. Switching to RADIO mode.
I (8210) Main: Suspending stock fetching worker.
I (8220) I2S_HAL: Enabling I2S channel DMA transport... OK.
I (8230) AppRadio: Custom pipeline active. Buffer charging...
...
I (9500) AppInput: Long press detected. Switching to STOCK mode.
I (9510) I2S_HAL: Disabling I2S channel DMA transport safely... OK.
I (9520) AppStockChart: Fetching minute data from web.ifzq.gtimg.cn...
W (9600) AppStockChart: JSONP wrapper detected. Executing shell stripping...
I (9605) AppStockChart: Stripped JSON sequence confirmed. Leading '{' found.
I (9610) cJSON: JSON parsed successfully. Sliced points: 240/240.
I (9620) AppDisplay: Rendering intraday chart on EPD Canvas.

```

---

**管理员签发训令**：两处死锁的本质皆是边界未对齐。请 OpenCode 团队立刻按照“单例挂起”和“指针脱壳”两大核心指导思想开展代码重构，全面消除上电崩溃，早日交付完美的双模合流固件。立刻开工！