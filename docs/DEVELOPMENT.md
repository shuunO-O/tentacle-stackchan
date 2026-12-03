# 开发与维护指南

本文档面向 `tentacle-stackchan` 固件的后续开发与维护，记录模块架构、硬件与编译不变量、云端/蓝牙协议规格以及发版流程。

---

## 1. 模块架构与职责

源码全部位于 `src/`，单线程 Arduino `loop()` 驱动，NimBLE 回调通过互斥锁队列投递回主循环处理：

| 文件 | 职责 |
| --- | --- |
| `src/main.cpp` | 顶层编排、Wi-Fi / BLE 互斥射频状态机、长按 2.5s 打开菜单、看门狗（30s）与事件路由 |
| `src/config_store.{h,cpp}` | `Preferences` (NVS) 持久化（多组 Wi-Fi、云端地址、设备密钥、`ble_pair_key`、`net_mode`、舵机零偏）与 115200 串口 CLI |
| `src/ws_client.{h,cpp}` | 云端协议收发（`hello` / `telemetry` / `event` / `ack` / `photo_chunk`）、Wi-Fi 多槽位轮询建连，以及 BLE 透传回调桥接 |
| `src/ble_transport.{h,cpp}` | 内置 NimBLE GATT 服务、6 字节二进制分片/重组、60s 6 位 PIN 配对、HMAC-SHA256 静默鉴权与控制帧处理 |
| `src/menu.{h,cpp}` | 320×240 单页大卡片滑动触控菜单（4 页轮播 + 配对码页 + 按压/拖动视觉反馈） |
| `src/hardware.{h,cpp}` | `M5StackChan` 舵机运动控制与预设动作、顶部三区电容触摸手势、IMU 晃动/拿起、LTR-553 光线与接近传感、INA226 电量读取 |
| `src/camera_capture.{h,cpp}` | GC0308 按需拍照（临时接管内部 I2C、AEC/AWB 预热、PSRAM JPEG 编码、拍完即反初始化） |
| `src/face.{h,cpp}` | 双缓冲 `M5Canvas` 表情渲染（9 种表情、眨眼/眼神、顶部状态灯、`efontCN_16` 短句、菜单暂停与深度熄屏） |
| `src/idle_behavior.{h,cpp}` | `Active / Idle / Sleep / LowBattery` 四档电源状态机、电池 Sleep 2 分钟自动熄屏、待机微动作与低电锁保护 |
| `src/led_player.{h,cpp}` | 12 颗 WS2812C 灯珠 30fps 关键帧插值播放器（最多 32 步） |
| `src/ca_certs.h` | 内置公共根 CA 证书包（Let's Encrypt / Google Trust Services / DigiCert 等） |

---

## 2. 核心不变量与避坑指南

### 2.1 编译环境与平台版本
- **必须锁定 `platform = espressif32 @ 8.0.0`**（见 `platformio.ini`）：
  - 该版本对应 **Arduino-ESP32 3.3.12**，内置基于 **NimBLE** 的 `BLE` 库（`BLEDevice.h`、`CONFIG_BT_NIMBLE_ENABLED=1`）。
  - **不要**升级到未验证的 `espressif32 @ 9.0.0`（Arduino-ESP32 4.0.0），其内置 BLE 头文件组织有变动会导致 `BLEDevice.h` 找不到。
  - NimBLE 后端会自动为 `PROPERTY_NOTIFY` 特征创建 CCCD，**不要**引入或使用 `BLE2902`。
- **保护本地编译缓存**：在 Windows 上首次全量编译 Arduino-ESP32 + M5Unified/M5StackChan 非常耗时。日常改 `src/` 增量编译仅需数十秒；非必要不要改动 `platformio.ini` 的 `build_flags` 或顶层依赖，以免触发全量重编。

### 2.2 射频互斥与低功耗约束
- **Wi-Fi 与 BLE 严格互斥**：任一时刻只允许一种射频开启。
  - Wi-Fi 态：`160MHz`，关闭 BLE；BLE 态：`80MHz`，调用 `WiFi.mode(WIFI_OFF)`。
  - 从 BLE 切回 Wi-Fi 时**必须调用 `BLEDevice::deinit(false)`**（严禁传 `true`），保留蓝牙控制器内存以便后续无需重启即可切回 BLE。
- **自动射频策略（`net_mode == "auto"`）**：
  - 插电：优先尝试 Wi-Fi 直连，超过 `15s` 未连上自动回落 BLE。
  - 拔电：防抖 `3s` 后关闭 Wi-Fi 切入低功耗 BLE。
  - 蓝牙配对窗口开启期间强制保持 BLE，不被策略打断；配对完成或蓝牙下发配置后延迟 `2.5s` 再重新评估策略，确保回执完整发出。
- **深度省电链路**：
  - 电池无交互 `2min -> Idle`，`5min -> Sleep`（自动调用 `M5StackChan.setServoPowerEnabled(false)` 切断舵机供电），电池 `Sleep` 持续 `2min -> ScreenOff`（背光关 + 暂停渲染 + `50ms` 循环间隔）。
  - 轻触屏幕、摸头、插电或收到云端指令都会立即唤醒并恢复显示；`LowBattery`（`<= 15%` 进入，`>= 22%` 或充电退出）会锁死非 `off` 灯效与高耗电动作。

### 2.3 硬件安全与 I2C 复用
- **舵机俯仰角硬限位**：协议俯仰角经 `pitch_zero` 映射后强制钳位在 **`5.0° ~ 85.0°`**（`50 ~ 850` 十分之一度），偏航钳位 `-128.0° ~ +128.0°`，防止堵转；动作到位默认释放力矩。
- **GC0308 摄像头与内部 I2C 复用**：CoreS3 摄像头 SCCB 与板载传感器共用内部 I2C。每次调用 `captureCameraJpeg()` 后**必须立即调用 `HardwareController::reinitAfterCamera()`** 恢复传感器，并调用 `PhotoResult::release()` 释放 PSRAM 缓冲区。
- **BLE 拍照临时升频**：在 80MHz BLE 模式下收到 `take_photo` 时，会临时升频到 `240MHz` 完成采集压缩再恢复原频；JPEG Base64 分片在 BLE 模式下使用 `2400B` 小块以避免 GATT 拥塞。

---

## 3. 协议规格速查

### 3.1 云端 WebSocket JSON 协议（Wi-Fi / BLE 透传共用）
接入路径：`/api/plugins/ext/stackchan/ws`（配合 [tentacle](https://github.com/shuunO-O/tentacle) 内置 `stackchan` 插件）。

- **设备 -> 云端**：
  - `{"type":"hello","firmware":"0.2.0","board":"m5stack-cores3-stackchan","transport":"wifi|ble_relay","capabilities":[...]}`
  - `{"type":"telemetry","battery_pct":...,"charging":...,"pan":...,"tilt":...,"ambient_lux":...,"proximity":...,"power_mode":...,"mood":...,"led_script":...}`
  - `{"type":"event","kind":"touch_head|swipe_forward|...|power_mode_changed","data":{...}}`
  - `{"type":"ack","id":"...","status":"ok|error","detail":"..."}`
  - `{"type":"photo_chunk","id":"...","seq":0,"total":N,"width":...,"height":...,"data":"<base64>"}`
  - `{"type":"pong"}`
- **云端 -> 设备**：
  - `{"type":"welcome","heartbeat_ms":25000}`（BLE 中转模式下收到 `welcome` 会自动补发 `hello` 与 `telemetry`）
  - `{"type":"ping"}`
  - `{"type":"cmd","id":"...","action":"move_head|set_expression|play_led|show_text|take_photo|set_thinking","params":{...}}`

### 3.2 BLE 透传与控制协议
配合 [tentacle-harmony](https://github.com/shuunO-O/tentacle-harmony) 客户端的 `StackChanBleRelay` 使用：

- **GATT UUID**：
  - Service: `7c540001-9a6e-4c2b-8f1d-000000000001`
  - RX（手机写 -> 设备，`WRITE` / `WRITE_NR`）: `7c540002-9a6e-4c2b-8f1d-000000000001`
  - TX（设备通知 -> 手机，`NOTIFY`）: `7c540003-9a6e-4c2b-8f1d-000000000001`
  - 广播设备名：`StackChan-XXXX`（取芯片 MAC 后 2 字节十六进制，方便鸿蒙不申请持久化 MAC 权限即可识别重连）。
- **6 字节二进制分片帧头**：
  `[flags:1B][msg_id:1B][seq:LE16][total:LE16][payload...]`
  - `flags`: `START=0x01`、`END=0x02`、`CTRL=0x04`（置位表示蓝牙本地控制帧，未置位表示云端 WS 透传 JSON）。
  - 手机端 GATT 写操作需严格串行，且先 `getServices()` 再协商 MTU（建议 247）。
- **控制帧（`CTRL=0x04`）**：
  - 握手与鉴权：`challenge` / `hello_ble` / `auth` / `auth_ok` / `auth_err`
    - 连接内未鉴权时复用同一 `nonce`，已鉴权后重复收到 `hello_ble` / `auth` 幂等返回 `auth_ok`，避免订阅延迟触发的握手竞态。
  - 配对：`pair_req`（校验 60s 窗口与 6 位 PIN，错 3 次锁窗）-> `pair_ok`（下发 64-hex 随机 `pair_key` + `device_id` + `device_secret` + `server_url`） / `pair_err`。
  - 远程配置（需已鉴权）：`prov_set` -> `prov_ok`、`set_net_mode` -> `net_mode_ok`、`get_net_info` -> `net_info`。

---

## 4. 常见扩展与调试

### 4.1 给滑动菜单新增功能页
1. 在 `src/menu.h` 的 `MenuAction` 枚举中添加新动作，并递增 `TouchMenu::kPageCount`。
2. 在 `src/menu.cpp` 的 `isPageActionable()`、`update()` 点击分支、`drawPageDots()` 强调色以及 `drawMain()` 渲染分支中补齐新页卡片。
3. 在 `src/main.cpp` 的 `switch (act)` 中处理该 `MenuAction`。

### 4.2 串口 CLI 调试（115200）
`pio device monitor` 中可直接输入命令（详见 `src/config_store.cpp`）：
- `help` / `status`：查看命令与当前配置（敏感凭据自动脱敏）
- `set-wifi <0-3> <ssid> <pass>` / `set-server <url>` / `set-cred <id> <secret> [cookie]` / `set-json <json>`
- `net-mode <auto|wifi|ble>`
- `pair` / `pair-clear`：开启 60s 蓝牙配对窗口 / 清除绑定密钥
- `calibrate` / `night-dim <on|off>` / `reboot` / `factory-reset`

### 4.3 发布新版本 Release
1. 更新 `src/ws_client.h` 中的 `kFirmwareVersion`（如 `"0.2.1"`），并同步更新文档说明。
2. 提交并推送到 `main`，然后打并推送对应的 `v*` 标签：
   ```powershell
   git tag -a v0.2.1 -m "Tentacle StackChan v0.2.1"
   git -c pack.threads=1 push origin v0.2.1
   ```
3. `.github/workflows/release.yml` 会在 `ubuntu-latest` 上自动编译，合成 `tentacle-stackchan-<tag>-merged.bin`（`0x0` 完整刷机镜像）、`tentacle-stackchan-<tag>-firmware.bin`（`0x10000` 原地升级镜像）与 `SHA256SUMS.txt` 并发布 GitHub Release。
