# Tentacle StackChan Firmware

面向 **M5Stack StackChan（CoreS3 / ESP32-S3）** 的轻量级控制固件，通过 `wss://` 长连接接入云端 Tentacle 的内置 `stackchan` 插件。

## 特性（V1 控制闭环）

- **云端长期在线**：支持多组 2.4GHz Wi-Fi 自动轮询回连、内置公共根 CA 证书包（Let's Encrypt / Google Trust Services / DigiCert 等）、Ping/Pong 保活、指数退避重连与 30s 硬件看门狗。
- **双轴舵机安全控制**：基于 `m5stack/M5StackChan`（v1.1.1）总线反馈舵机与内置弹簧插值，俯仰角硬限位保护 `5°~85°`，到位自动释放力矩防发热与异响；支持精确角度与 5 种非阻塞预设动作（`center` / `nod` / `shake` / `tilt_head` / `look_around`）。
- **可编程 LED 关键帧播放器**：30fps 平滑插值驱动机身双排 12 颗 WS2812C 灯珠，支持云端创建并下发的命名关键帧脚本（默认关闭、思考态仅切屏幕表情不自动亮灯以省电）。
- **双缓冲表情与中文短文字**：支持 9 种表情、平滑眼神与自然眨眼、顶部在线状态指示灯，以及基于 `M5GFX` 内置 `efontCN_16` 的居中纯文字短句展示。
- **按需拍照视觉（GC0308）**：收到 `take_photo` 指令时临时接管内部 I2C 唤醒正面 0.3MP 摄像头、预热 AEC/AWB 并以 PSRAM 压缩 JPEG（支持 VGA 640×480 / QVGA 320×240）分片经 WebSocket 上传，拍完立即反初始化并恢复全部 I2C 传感器，平时零额外待机功耗。
- **物理交互与四档电源管理**：低延迟三区顶部触摸（即时表情反馈 + 点击/双击/长按/抚摸/前后滑动）、IMU 晃动与拿起检测、LTR-553（8x 增益）光线与接近传感、INA226 电量上报，以及 `active / idle / sleep / low_battery` 四档电源与低电锁定保护。
- **安全主动配网**：已配置设备在断网时**不会**自动开启开放热点，避免外带时被他人接入；需要重新配网时，随时**长按正面屏幕 5 秒**（屏幕显示倒计时）或通过串口发送 `portal` 主动打开 `StackChan-Setup-XXXX` 热点。

## 编译与烧录

```powershell
# 编译检查
pio run

# 插上 USB-C 数据线后查看串口并烧录
pio device list
pio run -t upload

# 打开串口监视器（115200，可输入 help 查看串口配置命令）
pio device monitor
```

> 如需恢复官方出厂固件，打开 [M5Burner 网页版](https://burner.m5stack.com/device/stackchan) 刷入 `StackChan-UserDemo` 即可。

## 首次配对流程

1. 在 Tentacle WebUI `/plugins` 中启用内置插件 **`stackchan`** 并重启应用。
2. 打开左侧栏 **StackChan 控制台**，点击 **签发新密钥**，复制生成的 `device_id`、`device_secret`。
   - 若服务器开启了 `DeviceAccessGate` / 设备验证，请同时准备该硬件专用的 `tentacle_device` Cookie。
3. 给 StackChan 烧录本固件并开机：
   - **方式 A（手机配网）**：未配置时（或开机长按顶部触摸区 1.2 秒）会自动开启 `StackChan-Setup-XXXX` 热点，手机连接后访问 `http://192.168.4.1` 填写 Wi-Fi（仅 2.4GHz）、`wss://<你的域名>/api/plugins/ext/stackchan/ws` 与凭证保存重启。
   - **方式 B（串口快捷写入）**：在 `pio device monitor` 中直接输入：
     ```text
     set-wifi 0 <你的2.4G_SSID> <密码>
     set-json {"server_url":"wss://your-domain/api/plugins/ext/stackchan/ws","device_id":"sc_...","device_secret":"...","device_cookie":"..."}
     reboot
     ```
