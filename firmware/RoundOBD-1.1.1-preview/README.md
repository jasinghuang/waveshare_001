# RoundOBD 1.1.1-preview 刷机包

适用：**Waveshare ESP32-S3-Touch-AMOLED-1.75-G，SKU 31264，16MB Flash / 8MB OPI PSRAM**。这是已通过编译与桌面状态机/绘图测试的体验版，本轮尚未烧录实机。不要用于名称相似的 1.75C 等其他板型。

完整镜像 `RoundOBD-1.1.1-preview-ESP32S3-175G-full.bin` 的烧录地址是 **0x0**。它包含 bootloader、分区、程序、字体与合成音效所需代码，不需要另拷字体或音频到 SD 卡。

## 本版修复

- 旧版已实机捕获 I2C 接收中断空指针崩溃。此版在项目内回移 ESP-IDF 上游的事务状态/中断清理及接收完成通知顺序修复，已确认链接生效；未修改全局 Arduino 安装。
- 徒步扫秒使用同一连续时间基准，消除 RTC 整秒与开机毫秒相位不一致造成的每秒回摆。
- 设置页移除顶部状态胶囊，电源、卫星和 OBD/轨迹状态改为列表中的只读信息项；点击不会修改配置或播放操作提示音。HTML 原型同步修改。
- 字库绘制减少逐像素除法与取模，线段内部减少开平方；数字仪表和诊断页与优化前的桌面图逐像素一致。新增串口日志页面编号，便于归因性能。

新版尚未刷入本机开发板；需要刷入后复测稳定性。旧版崩溃定位见 `reboot-analysis.md`，驱动源码、补丁与许可证在 `i2c-backport/`。

## 刷写

完整镜像会覆盖板上现有固件、NVS 设置与片上文件分区；如需保留原有片上数据，请先备份。microSD 不在这份镜像内。工程根目录的 `factory_1.75.bin` 是保留的官方恢复镜像，恢复时同样烧录到 `0x0`。

macOS/Linux，在终端进入解压后的目录：

```sh
./flash.sh /dev/cu.usbmodemXXXX
```

把端口替换成实际设备端口；仅连接一块板时也可以直接 `./flash.sh`。脚本只刷随包提供的 BIN，不会重新编译。

安装了 Python esptool 5.x 时，可手动执行：

```sh
python3 -m esptool --chip esp32s3 --port /dev/cu.usbmodemXXXX --baud 921600 --after watchdog-reset write-flash 0x0 RoundOBD-1.1.1-preview-ESP32S3-175G-full.bin
```

Windows 使用相同命令，将 `python3` 换成 `python`，端口换成 `COM5` 等。也可以在 Espressif Flash Download Tool 中选择 ESP32-S3、16MB Flash，将完整 BIN 添加到 `0x0`。

若串口连接失败，按住 BOOT 再插 USB，开始连接后松开。若传输不稳定，将波特率改成 115200。若显示刷写成功却黑屏，先完全断电再上电；macOS 原生 USB 下载模式问题已用 `--after watchdog-reset` 规避。

## 第一次使用

- 首次完整烧录进入车载时钟。左右滑动切页面，点击时钟切换表盘。
- 设置 → 使用场景，可切到暖纸色徒步模式；徒步画面可切换夜间配色。
- 默认开启桌面演示。真实接车或户外验证前，可在设置 → 模拟试驾关闭它。
- 设置 → 提示音效，选择静音/低/中/高；音效需已连接兼容扬声器。
- 徒步 BOOT 短按打点（需有效定位）、按住 5 秒返航、10 秒本地 SOS；SOS 大按钮可停止。
- GPS 无有效定位时，应急卡片显示“等待定位”，不会显示模拟坐标。SOS 仅为本地声光提示，不会拨号或联网呼救。
- BLE 需兼容 BLE ELM327 适配器；不支持只提供经典蓝牙 SPP 的设备。GNSS 需连接天线并在开阔处测试。GPX 写卡需 FAT/FAT32 microSD。

## 已验证与待验收

已完成目标编译、ESP32-S3 镜像结构/分区核查、桌面 UI 渲染及 AddressSanitizer/UndefinedBehaviorSanitizer 测试。`ui-preview.png` 是实际固件绘图代码的桌面输出，并非上板照片。桌面测试记录见 `host-tests.log`，编译记录见 `build.log`，镜像信息及 SHA-256 见 `manifest.json`、`SHA256SUMS`。

仍需上板验证：触控方向与边缘、PWR/BOOT、扬声器音量/底噪、实际 BLE 适配器、GNSS 定位、SD 轨迹、显示帧率和充电。串口 115200 每 5 秒输出 `[PERF]` 的 fps、绘图/传输时间、最差帧时间及剩余内存。

性能验收目标为常用动态仪表平均 ≥30fps、触摸响应 ≤100ms、BLE/GNSS/音效同时工作 5 分钟无重启和持续内存下降；本版没有实测帧率或“零撕裂”承诺。

本版保留原型的两种模式、六款时钟、字体与色彩层级。光晕、投影和部分插画为原生近似，尚非逐像素还原。真实轨迹最多 512 点（约每 8 米记录）；不支持导入地图、断电恢复路线。完整设计、功能边界、编译步骤和优化参考见源工程 `RoundOBD/README.md`。
