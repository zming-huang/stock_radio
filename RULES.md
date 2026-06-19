# 项目开发规矩

## 铁律：开工前必须先查

**任何模块开发之前，必须先做以下三件事，缺一不可：**

### 1. 查 Skill

```
skill(name="<skill-name>")
```

在 OpenCode 的 `available_skills` 列表中找到与本模块相关的 skill，加载查看。

当前项目已发现的可用 skill:
- `china_a_share_quote` — A股行情接口 (`qt.gtimg.cn`)，协议解析可直接参考
- `esp32` — ESP32 硬件选型、引脚约束、防烧板
- `esp32-embedded-dev` — ESP-IDF 5.3.x 开发指导
- `esp32-firmware-engineer` — ESP32 固件工程最佳实践
- `esp-idf-setup` — ESP-IDF 环境搭建
- `network_radio` — 网络收音机 (待验证是否可用)

### 2. 查官方示例

```
webfetch("https://github.com/<vendor>/<repo>")
```

- **Waveshare ESP32-S3-ePaper-1.54 官方仓库**:
  `https://github.com/waveshareteam/ESP32-S3-ePaper-1.54`
  - `02_Example/ESP-IDF/V2/` — 13个 ESP-IDF 官方示例
  - `02_Example/Arduino/` — Arduino 示例
  - `02_Example/ESP-IDF/V2/11_FactoryProgram/` — 出厂固件(含BSP完整驱动)
  - `02_Example/ESP-IDF/V2/08_Audio_Test/` — ES8311 音频示例
  - `02_Example/ESP-IDF/V2/13_FT6336_Test/` — FT6336 触摸示例

- **ESP-ADF (Audio Development Framework)**:
  `https://github.com/espressif/esp-adf`
  - `components/esp_codec_dev/device/es8311/` — ES8311 官方驱动

### 3. 查 API/协议细节

已有参考:
- **A股行情**: `china_a_share_quote` skill 中 Lua 脚本完整实现了 `qt.gtimg.cn` 协议解析
- **ESP-ADF**: 官网文档 `https://docs.espressif.com/projects/esp-adf/`

### 未查清不编码

未完成以上三步，不得开始写任何实现代码。这是项目的第一优先级纪律。
