# Tentacle StackChan Firmware

面向 **M5Stack StackChan（CoreS3 / ESP32-S3）** 的轻量级伴侣控制固件（v0.2.0），支持 **Wi-Fi 直连** 与 **鸿蒙手机蓝牙（BLE）中转** 双模自动切换，接入云端 Tentacle 的内置 `stackchan` 插件。

## 特性

- **Wi-Fi / BLE 互斥双模与自动策略**：
  - **自动策略（默认）**：插电优先尝试 Wi-Fi 直连（15 秒连不上自动回落 BLE）；拔掉电源后防抖 3 秒关闭 Wi-Fi 射频并切入 80MHz 低功耗 BLE 手机中转模式。
  - 也支持手动固定为 `仅 Wi-Fi` 或 `仅 BLE 蓝牙`，两者严格互斥运行以控温省电。
  - Wi-Fi 模式支持多组 2.4GHz 自动轮询回连、内置公共根 CA 证书包（Let's Encrypt / Google Trust Services / DigiCert 等）、Ping/Pong 保活、指数退避重连与 30s 硬件看门狗。
- **应用层 6 位配对码与蓝牙配网**：
  - 完全移除不安全的开放热点（AP Portal），改用内置 NimBLE 自定义服务 + 应用层加密认证。
  - 配对仅在屏幕菜单手动开启的 **60 秒配对窗口** 内开放（动态 6 位 PIN，连续错 3 次自动锁定）；配对成功后生成 32 字节设备密钥，后续重连通过 **HMAC-SHA256 挑战响应** 无感鉴权。
  - 鉴权后可通过鸿蒙客户端经 BLE 远程下发 Wi-Fi、服务器地址、设备密钥及切换网络模式，同时保留串口 CLI 作为兜底。
- **单页大卡片滑动触控菜单**：
  - 长按正面屏幕 **2.5 秒** 打开菜单，采用单页大卡片设计，带即时按压高亮与拖动偏移反馈。
  - **左右滑动** 切换 4 个功能页：**网络模式**（轻点切换）、**配对手机**（开启 60s 配对码）、**设备状态**（直显电量 / CPU / 链路 / IP / 蓝牙名）、**重启设备**（二次点击确认）；**下滑** 或点击顶部栏随时退出。
- **深度省电与四档电源管理**：
  - `active / idle / sleep / low_battery` 四档电源与低电锁定保护。
  - 电池 BLE 模式降频至 **80MHz**（拍照时临时升频 240MHz 并在完成后恢复）；进入 Sleep 自动切断舵机供电；电池供电下 Sleep 持续 **2 分钟** 后自动熄屏深度待机，轻触屏幕、摸头、插电或云端指令均可一触即醒。
- **双轴舵机安全控制**：基于 `m5stack/M5StackChan`（v1.1.1）总线反馈舵机与内置弹簧插值，俯仰角硬限位保护 `5°~85°`，到位自动释放力矩；支持精确角度与 5 种非阻塞预设动作（`center` / `nod` / `shake` / `tilt_head` / `look_around`）。
- **可编程 LED 关键帧播放器**：30fps 平滑插值驱动机身双排 12 颗 WS2812C 灯珠，支持云端创建并下发命名关键帧脚本（默认关闭、思考态仅切屏幕表情不自动亮灯以省电）。
- **双缓冲表情与中文短文字**：支持 9 种表情、平滑眼神与自然眨眼、顶部 Wi-Fi / BLE / 配对状态指示灯，以及基于 `M5GFX` 内置 `efontCN_16` 的居中短句展示。
- **按需拍照视觉（GC0308）**：收到 `take_photo` 指令时临时唤醒正面 0.3MP 摄像头、预热 AEC/AWB 并以 PSRAM 压缩 JPEG（VGA 640×480 / QVGA 320×240）分片上传（自动适配 Wi-Fi 与 BLE 分片大小），拍完立即反初始化并恢复全部 I2C 传感器，平时零额外待机功耗。
- **物理交互**：低延迟三区顶部触摸（即时表情反馈 + 点击/双击/长按/抚摸/前后滑动）、IMU 晃动与拿起检测、LTR-553 光线与接近传感、INA226 电量上报。

## 刷入固件

### 方式 1：下载预编译 Release 直接刷机（推荐，免编译）

从 [Releases](https://github.com/shuunO-O/tentacle-stackchan/releases) 下载对应版本的预编译包，连接 USB-C 数据线后使用 `esptool`（`pip install esptool`）或网页版 [ESP Tool](https://espressif.github.io/esptool-js/) 刷入：

```powershell
# 首次刷机（完整合并镜像，从 0x0 写入，会清空旧 NVS 配置）
esptool --chip esp32s3 --baud 921600 write-flash 0x0 tentacle-stackchan-v0.2.0-merged.bin

# 已有配置原地升级（仅写入应用分区，保留 Wi-Fi / 服务器密钥 / 蓝牙配对）
esptool --chip esp32s3 --baud 921600 write-flash 0x10000 tentacle-stackchan-v0.2.0-firmware.bin
```

### 方式 2：从源码编译与烧录

```powershell
# 编译检查
pio run

# 插上 USB-C 数据线后查看串口并烧录
pio device list
pio run -t upload

# 打开串口监视器（115200，可输入 help 查看串口命令）
pio device monitor
```

> 如需恢复官方出厂固件，打开 [M5Burner 网页版](https://burner.m5stack.com/device/stackchan) 刷入 `StackChan-UserDemo` 即可。

## 首次配对与配置流程

1. 在 Tentacle WebUI `/plugins` 中启用内置插件 **`stackchan`** 并重启应用。
2. 打开左侧栏 **StackChan 控制台**，点击 **签发新密钥**，复制生成的 `device_id`、`device_secret`。
   - 若服务器开启了 `DeviceAccessGate` / 设备验证，Wi-Fi 直连需同时填入该硬件专用的 `tentacle_device` Cookie（BLE 手机中转会自动复用鸿蒙客户端自身的设备认证）。
3. 给 StackChan 烧录本固件并开机：
   - **方式 A（鸿蒙 App 蓝牙配对与配网，推荐）**：
     1. 长按 StackChan 正面屏幕 2.5 秒打开菜单，左滑到 **配对手机** 并点击，屏幕显示 6 位配对码（60 秒有效）。
     2. 打开鸿蒙客户端侧边栏 **StackChan** 页面，点击 **扫描配对**，选择 `StackChan-XXXX` 并输入 6 位码完成绑定。
     3. 绑定后即可直接通过手机蓝牙中转上线，也可在页面内直接下发 2.4GHz Wi-Fi、云端地址与设备密钥（供插电 Wi-Fi 直连使用）。
   - **方式 B（串口快捷写入）**：在 `pio device monitor` 中直接输入：
     ```text
     set-wifi 0 <你的2.4G_SSID> <密码>
     set-json {"server_url":"wss://your-domain/api/plugins/ext/stackchan/ws","device_id":"sc_...","device_secret":"...","device_cookie":"..."}
     net-mode auto
     reboot
     ```
     常用串口命令还包括 `status`、`pair`（开启 60s 蓝牙配对）、`pair-clear`（清除绑定）、`calibrate`（校准回中）。

## 相关仓库与文档

- 开发与协议指南：[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)
- 后端服务：[shuunO-O/tentacle](https://github.com/shuunO-O/tentacle)
- 鸿蒙客户端（BLE 手机中转）：[shuunO-O/tentacle-harmony](https://github.com/shuunO-O/tentacle-harmony)

## 开源许可

本项目基于 [MIT License](LICENSE) 开源。
