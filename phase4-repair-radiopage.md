StockRadio 管理员最高执行训令：解决 Radio 界面切换失效的架构对齐指引
文件状态：最终执行稿（管理员签发，OpenCode 团队立即无条件执行）

核心约束：本训令属于高层架构指导，严禁包含任何具体的 C 语言功能代码片段。OpenCode 团队必须通过查阅官方及开源资源，自主完成逻辑重构与状态机对齐。

一、 问题根因定性分析
目前固件虽已攻克 ES8311 底层驱动死锁，但设备在上电后无法从“股票界面”成功切换至“收音机界面”。根据 Phase 1-4 的现有代码骨架与事件流，管理层将问题锁定在以下三个潜在的架构断裂点：

手势事件未正确映射/被拦截：在 app_input.c 中，触发模式切换的特定手势（如长按、双击或特定方向滑屏）可能在进入事件总线前，被现有的股票手势（STOCK_NEXT/STOCK_PREV）逻辑误拦截或消费掉，导致模式切换事件压根没有派发。

全局状态机（UI State）未联动同步：在 main.c 中，虽然可能执行了 app_radio_start() 的音频流初始化，但负责指导墨水屏刷新的全局 UI 变量（例如 current_screen 或 display_mode）未发生物理迁移。

墨水屏画布刷新逻辑（Canvas Update）缺失或挂起：电子墨水屏（EPD）具有高延迟特性。如果从股票模式的 K 线图画布切换到收音机控制台画布时，未执行清屏（Clear）或全屏刷新（Full Refresh）以清除缓存残影，或者刷新任务在双核调度中被阻塞，UI 就会在视觉上“卡死”在股票界面。

二、 可借鉴的官方及 GitHub 开源源文件方案
为了彻底打通界面切换，指令 OpenCode 团队立即查阅并对齐以下开源项目的 BSP（板级支持包）及 UI 框架设计：

1. 微雪官方 Touch-ePaper-1.54 工厂演示工程（Waveshare Official Demo）
重点借鉴源文件：main/app_touch.c 与 main/app_epaper.c（或相关 UI 调度文件）

架构方案借鉴：

多页面调度机制（Page Manager）：官方 Demo 面对 200×200 分辨率屏幕，通常采用基于函数指针数组的页面调度。通过一个全局 uint8_t page_index 变量来控制当前的渲染上下文。

手势去抖与分发：查看其如何在处理高频触摸数据（FT6336）时，通过状态机剥离出“普通滑动（切股）”与“长按/特殊滑屏（切模式）”，并确保切换发生时立即挂起旧页面的所有定时刷新定时器。

2. 微雪“小智”（XiaoZhi）AI 助手开源项目
重点借鉴源文件：main/app_management.c、components/ui/ 或 core/manager/

架构方案借鉴：

业务与 UI 的解耦（Event-Driven UI）：小智项目在切换“配置模式”、“听音模式”和“休眠模式”时，核心业务层绝不直接调用显示屏绘制函数。它完全依赖 esp_event_post_to 派发系统级事件，由一个专职的 ui_task 监听并负责页面的销毁与重建。

音视频与屏幕刷新的双核错峰：小智在进行大面积 UI 刷新时，会短暂对音频任务的 I2C/SPI 操作实施同步屏障，防止屏幕刷写影响音频 DMA 连续性。

3. 经典 ESP-IDF 官方示例：peripherals/touch_sensor/ 及 system/esp_event
重点借鉴源文件：标准事件总线架构范例

架构方案借鉴：

应用事件循环（Application Event Loop）：审查如何注册自定义事件基（Event Base），确保 APP_EVENT_MODE_SWITCH 事件具备最高优先级，能强制中断 Core 0 正在进行的股票 HTTP 轮询。

三、 OpenCode 团队执行盘查与重构路径
OpenCode 团队必须严格按照以下三个步骤对现有代码进行重构审计，严禁盲目猜测：

Step 1：审计 app_input.c — 手势分发闭环
检查点：确认 FT6336 检测到切换模式的手势后，是否真的向系统总线抛出了事件。

重构要求：设置手势互斥逻辑。当设备处于 MODE_STOCK 时，左右滑动为切股；必须定义一个与切股完全不冲突的全局手势（例如：双击屏幕中央、长按 2 秒或向上滑屏）作为模式切换的唯一凭证。

Step 2：审计 main.c — 事件响应与状态迁移
检查点：检查全局事件回调函数（Event Handler）中对模式切换事件的捕获状态。

重构要求：在收到模式切换信号时，执行硬性断开序列：

调用 app_stock_stop()：显式销毁股票 HTTP 客户端，断开连接，释放套接字。

更新全局状态变量：例如将 g_sys_state.mode 改为 RADIO。

调用 app_radio_start()：启动音频接收 Pipeline。

向 UI 任务发送同步通知，声明画布主权已转移。

Step 3：审计 app_display.c — 画布擦除与重绘
检查点：收音机界面的主体绘制函数是否被正确调度，以及墨水屏的刷新时序是否合规。

重构要求：由于股票 K 线图占用了全屏区域，在切换至收音机界面时，第一步必须执行全屏擦除或反色重置，彻底消除股票图表的残影。随后切换至收音机控制台文本域，并强制执行一次物理刷新。

四、 验收标准
修复完成后，交付的固件必须满足以下物理表现与日志闭环：

物理表现：在股票界面执行特定手势后，墨水屏必须出现明显的“全屏闪烁擦除”动作，随后清空 K 线图，并渲染出收音机控制台（包含电台名称、音量条等要素）。

控制台日志闭环：串口必须按顺序输出以下状态迁移日志：

[Input] Mode switch gesture detected.

[Event] Dispatched Mode Switch Event.

[Stock] Stopping stock worker, clearing timers.

[Display] Switching Canvas context to RADIO_MODE.

[Display] EPD triggering full refresh to clear stock artifacts.

[Radio] Initializing custom audio pipeline.