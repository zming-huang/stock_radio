# StockRadio Phase 3 & 3.5 架构设计报告

## 概述

本文档涵盖两个战线的前端架构设计：

- **战线一 (Phase 3)**：SoftAP + Web 配网状态机 —— 解决首次开机无凭据时的引导流程
- **战线二 (Phase 3.5)**：FT6336 触摸手势 + 多股切换 —— 实现左右滑动切换股票代码

两阶段均遵循「理清思路与机制，拒绝盲目堆砌代码」原则，仅输出设计。

---

## 战线一：SoftAP + Web 配网状态机

### 现状分析

当前 `app_wifi.c` 的初始化流程：

```
app_wifi_init()
  ├── esp_netif_create_default_wifi_sta()
  ├── esp_netif_create_default_wifi_ap()
  ├── esp_wifi_set_mode(WIFI_MODE_APSTA)    ← 始终双模
  ├── esp_wifi_start()
  └── WIFI_EVENT_STA_START 回调
        ├── NVS 有凭据 → 连接保存的 SSID
        └── NVS 无凭据 → 连接 debug 凭据 (wwnm/huang...)
```

**四个问题**：

1. **无"裸机引导"状态**：首次开机（NVS 空）STA 仍会启动并尝试连接 debug 凭据，若信号不可达则反复重试显示 "ERR"
2. **Web 服务器无状态依赖**：`app_web_init()` 在任何 WiFi 状态都启动，用户可能不知道何时该连 AP 配置
3. **保存凭据后无状态切换**：`app_web.c` POST `/config` 调用 `app_wifi_save_sta_creds()` + `app_wifi_sta_reconnect()`，但此时 STA 配置仍是 debug 凭据，reconnect 只是重试旧的
4. **AP 无保活保证**：用户配网成功后 AP 应持续可用，以便后续修改配置

### 设计方案：三态机

```
                         ┌──────────────────────────┐
                         │    STATE_NO_CRED          │
                         │    (首次开机/NVS 无凭据)    │
                         │                          │
                         │    WiFi 模式: WIFI_MODE_AP │
                         │    AP SSID:  "StockRadio"  │
                         │    Web: 已启动 :8080       │
                         │    屏幕: 显示 "192.168.4.1 │
                         │          :8080" 等待配置   │
                         │    STA: 不初始化            │
                         └───────────┬──────────────┘
                                     │
                                     │ POST /config
                                     │ ssid + pass + stock codes
                                     ▼
                         ┌──────────────────────────┐
                         │    STATE_CRED_SAVED        │
                         │    (凭据已保存，切换中)      │
                         │                          │
                         │    1. 写 NVS               │
                         │    2. 发 APP_EVENT_CRED_SAVED│
                         │    3. 停止 Web (可选，     │
                         │       继续 HTTPD)          │
                         │    4. 切换 WiFi:           │
                         │       WIFI_MODE_APSTA     │
                         │       设置 STA 凭据         │
                         │       esp_wifi_connect()  │
                         │    屏幕: "Connecting..."   │
                         └───────────┬──────────────┘
                                     │
                                     │ IP_EVENT_STA_GOT_IP
                                     ▼
                         ┌──────────────────────────┐
                         │    STATE_STA_CONNECTED     │
                         │    (在线工作状态)            │
                         │                          │
                         │    WiFi 模式: WIFI_MODE_APSTA│
                         │    AP: StockRadio (持续)   │
                         │    STA: 已连接 + IP        │
                         │    屏幕: 股票行情+图表      │
                         │    轮询: 60s 价格/5min 图表│
                         └──────────────────────────┘
```

### 新增/修改 API

```c
// app_wifi.h — 新增
bool app_wifi_is_configured(void);          // NVS 有 sta_ssid?
bool app_wifi_switch_to_apsta(const char *ssid, const char *pass);  // AP-only → APSTA 切换

// user_config.h — 新增事件
APP_EVENT_CRED_SAVED,   // POST /config 成功后发出
```

### 修改点清单

| 文件 | 修改内容 |
|---|---|
| `app_wifi.c` | `app_wifi_init()` 增加 NVS 检查；无凭据时用 `WIFI_MODE_AP`，不初始化 STA netif；新增 `app_wifi_is_configured()` / `app_wifi_switch_to_apsta()` |
| `app_web.c` | POST `/config` 后发 `APP_EVENT_CRED_SAVED` 事件，交由事件处理器做状态切换 |
| `main.c` | 注册 `APP_EVENT_CRED_SAVED` handler；根据当前状态显示不同 UI（等待配网 vs 股票行情） |
| `app_display.c` | 新增配网引导界面（全屏显示 AP IP + 端口） |

### 边界情况

| 场景 | 行为 |
|---|---|
| 用户 POST 无 SSID | 忽略，返回 400，保持 STATE_NO_CRED |
| STA 连接失败（密码错/信号弱） | 保持 APSTA 模式，屏幕显示 "Connection Failed"，AP 仍可连 |
| STA 连接后掉线 | 现有重试逻辑（3次），重试期间 AP 仍可用 |
| 用户想修改配置 | 任何时候连 AP:8080 重新 POST，类似 CRED_SAVED 流程 |
| NVS 擦除/重置 | 回到 STATE_NO_CRED |

---

## 战线二：FT6336 触摸手势 + 多股切换

### 现状分析

当前触摸和股票代码管理的状态：

**触摸部分 (`app_input.c`)**：
```c
int touches = ft6336_touch_read(&touch_point, 1);
if (touches > 0) {
    app_event_post(APP_EVENT_TOUCH_TAP, &touch_point, sizeof(touch_point));
}
```
`ft6336_touch_detect_gesture()` 已在驱动层实现（支持 SWIPE_LEFT/RIGHT/UP/DOWN），但 `app_input.c` **未调用**。

**股票部分 (`app_stock.c`)**：
```c
static char s_stock_code[32] = "sh600519";

void app_stock_set_codes(const char *codes) {
    // 只取第一个逗号前的代码，丢弃其余
    const char *comma = strchr(codes, ',');
    if (comma) {
        size_t len = comma - codes;
        strncpy(s_stock_code, codes, len);
        s_stock_code[len] = '\0';
    } else {
        strncpy(s_stock_code, codes, sizeof(s_stock_code) - 1);
    }
}
```
仅支持**单股票代码**，逗号分隔的后续代码被丢弃。

**图表部分 (`app_stock_chart.c`)**：
```c
static const char *STOCK_CODE = "sh600519";  // ← 指向字面量

void app_stock_chart_set_code(const char *code) {
    STOCK_CODE = code;  // ← 悬空指针！code 是栈参数
}
```
**BUG**：`STOCK_CODE` 赋值后指向栈地址，函数返回后指针失效。

**事件部分 (`user_config.h`)**：
```c
APP_EVENT_MODE_SWITCH,      // 模式切换（股票/收音机）
APP_EVENT_STOCK_UPDATE,     // 股票数据刷新完成
APP_EVENT_TOUCH_TAP,        // 触摸点击
APP_EVENT_TOUCH_SWIPE,      // 触摸滑动（已定义但未使用）
APP_EVENT_BUTTON_PRESS,     // 物理按键
```
缺少 `APP_EVENT_STOCK_NEXT` / `APP_EVENT_STOCK_PREV`。

### 设计方案

#### 1. 股票列表管理

在 `app_stock.c` 中新增（或独立 `app_stock_list.c`）：

```c
#define MAX_STOCKS  16
#define CODE_LEN    16

static struct {
    char codes[MAX_STOCKS][CODE_LEN];
    int  count;
    int  current;
} s_stock_list;
```

解析逻辑：
```c
void app_stock_parse_codes(const char *raw) {
    // strtok(raw, ",") 逐段复制到 s_stock_list.codes[]
    // s_stock_list.count = 段数
    // s_stock_list.current = 0
    // 通知 chart 和 price 模块切换到当前代码
}
```

新增 API：
```c
int  app_stock_get_count(void);
const char *app_stock_get_code(int index);
int  app_stock_get_current(void);
esp_err_t app_stock_switch_to(int index);       // 切换到第 i 个
esp_err_t app_stock_switch_next(void);           // 下一个（循环）
esp_err_t app_stock_switch_prev(void);           // 上一个（循环）
```

#### 2. 事件扩展

```c
// user_config.h
APP_EVENT_STOCK_NEXT,      // 下一个股票（由左滑触发）
APP_EVENT_STOCK_PREV,      // 上一个股票（由右滑触发）
```

#### 3. 触摸手势接线

修改 `app_input.c` 的 `input_task()`：

```c
while (1) {
    int touches = ft6336_touch_read(&touch_point, 1);

    if (touches > 0) {
        ft6336_touch_event_t gesture = ft6336_touch_detect_gesture(&touch_point);
        switch (gesture) {
            case TOUCH_EVENT_SWIPE_LEFT:
                app_event_post(APP_EVENT_STOCK_NEXT, NULL, 0);
                break;
            case TOUCH_EVENT_SWIPE_RIGHT:
                app_event_post(APP_EVENT_STOCK_PREV, NULL, 0);
                break;
            case TOUCH_EVENT_TAP:
                app_event_post(APP_EVENT_TOUCH_TAP, &touch_point, sizeof(touch_point));
                break;
            default:
                break;
        }
    } else {
        ft6336_touch_detect_gesture(NULL);  // 重置手势追踪状态
    }

    vTaskDelay(pdMS_TO_TICKS(INPUT_POLL_MS));
}
```

`ft6336_touch_detect_gesture()` 内部逻辑（驱动层已实现，此处仅记录接口行为）：
- 首次触摸到点 → 记录 `start_x/start_y`，开始追踪
- 持续触摸中 → 计算 `dx = current_x - start_x`，`dy = current_y - start_y`
- 触摸释放(`point==NULL`)或超时 → 判断：
  - `|dx| < 40 && |dy| < 40` → `TOUCH_EVENT_TAP`
  - `|dx| > |dy|` 且 `dx > 0` → `SWIPE_RIGHT`，`dx < 0` → `SWIPE_LEFT`
  - `|dy| > |dx|` 且 `dy > 0` → `SWIPE_DOWN`，`dy < 0` → `SWIPE_UP`

#### 4. 事件处理器

在 `main.c` 注册 handler：

```c
// 注册
app_event_register(APP_EVENT_STOCK_NEXT, on_stock_switch, NULL);
app_event_register(APP_EVENT_STOCK_PREV, on_stock_switch, NULL);

// 处理
static void on_stock_switch(void *arg, esp_event_base_t base, int32_t id, void *data) {
    int new_idx;

    if (id == APP_EVENT_STOCK_NEXT)
        new_idx = app_stock_switch_next();
    else
        new_idx = app_stock_switch_prev();

    if (new_idx < 0) return;  // 只有一只股票，不切换

    const char *code = app_stock_get_code(new_idx);

    // 同步更新两个模块的代码
    app_stock_set_code(code);              // 价格轮询
    app_stock_chart_set_code(code);        // 图表轮询

    // 立即触发刷新
    app_stock_fetch_now();
    app_stock_chart_fetch_now();

    // 显示切换反馈
    app_display_stock_show_header(code, "");
}
```

#### 5. 修 bug：`app_stock_chart.c` 悬空指针

```c
// 改前
static const char *STOCK_CODE = "sh600519";
void app_stock_chart_set_code(const char *code) {
    STOCK_CODE = code;  // 悬空！
}

// 改后
static char s_chart_code[32] = "sh600519";
void app_stock_chart_set_code(const char *code) {
    strncpy(s_chart_code, code, sizeof(s_chart_code) - 1);
    s_chart_code[sizeof(s_chart_code) - 1] = '\0';
}
```

同时更新 `parse_chart_json()` 和 `chart_update()` 中引用 `STOCK_CODE` 的位置为 `s_chart_code`。

### 修改点清单

| 文件 | 修改内容 |
|---|---|
| `user_config.h` | 新增 `APP_EVENT_STOCK_NEXT`、`APP_EVENT_STOCK_PREV` |
| `app_stock.c` | 新增股票列表管理（`codes[MAX_STOCKS][16]` + `count` + `current`）；`app_stock_set_codes()` 改为解析全部；新增 `switch_next/prev/get_count` API |
| `app_stock.h` | 新增上述 API 声明 |
| `app_stock_chart.c` | `const char *STOCK_CODE` → `char s_chart_code[32]`；修复 `set_code` 为 strncpy；更新所有引用处 |
| `app_input.c` | `input_task` 中调用 `ft6336_touch_detect_gesture()`，左滑→`STOCK_NEXT`，右滑→`STOCK_PREV`，点击→`TOUCH_TAP` |
| `main.c` | 注册 `STOCK_NEXT/PREV` handler，调用 `switch_next/prev` 并触发刷新 |
| `app_display.c` | 切换股票时更新 header + 清除图表区域防残影 |

### 边界情况

| 场景 | 行为 |
|---|---|
| 只有一只股票 | 手势无反应（count==1 时不切换） |
| 快速连续滑动 | 每 50ms 轮询触发一次，swipe 完成后有 idle 重置 |
| 图表加载中切换 | 旧图表停止，新图表开始，worker task 通过 `STOCK_CODE` 判断目标 |
| 切换时 WiFi 离线 | 显示 "--.--" 价格，"Waiting..." 状态，WiFi 恢复后自动轮询 |
| NVS 存有代码 `sh600519,sh688018` | 解析为 2 只，index 0→1→0 循环 |

---

## 依赖关系

```
Phase 3 (SoftAP 状态机)
  ├── 必须先完成，因为配网是首次开机入口
  └── 影响：main.c 启动流程、app_wifi.c 初始化逻辑

Phase 3.5 (多股切换)
  ├── 可独立于 Phase 3 开发（不依赖配网状态）
  └── 依赖：app_stock.c 列表管理、app_input.c 手势接线、app_stock_chart.c bugfix
```

两个阶段无交叉依赖，可并行实现。

---

## 实现建议顺序

1. **Phase 3.5 优先**：修 chart 悬空指针 bug（安全，不影响其他）；接入手势检测；添加列表管理
2. **Phase 3 随后**：重构 WiFi 初始化流程，引入三态机（修改面较大，需验证 OTA）
3. 合并测试：确保配网完成后直接进入股票行情，手势切换正常
