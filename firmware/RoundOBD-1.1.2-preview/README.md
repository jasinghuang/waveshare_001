# RoundOBD 1.1.2-preview 刷机包

适用 **Waveshare ESP32-S3-Touch-AMOLED-1.75-G（SKU31264，16MB Flash / 8MB OPI PSRAM）**。本版完成目标编译、桌面绘图与 BLE 模拟测试；尚未刷入实机，实际 OBD 兼容性和帧率等待复测。

完整镜像 `RoundOBD-1.1.2-preview-ESP32S3-175G-full.bin` 写入 **0x0**，包含字体与音效。会重置 NVS 设置、蓝牙绑定和片上文件分区，microSD 不受影响。

## 此次改动

- 针对 Vgate iCar Pro 2S / IOS-VLINK，连接时保留扫描地址类型；按设备属性选择写入和通知方式，检查每条 AT 初始化结果。手动断开后不会立即自动重连。
- 新日志区分蓝牙建链、GATT、ELM 握手，保留 NimBLE 的连接/断开事件码。当前尚无这台适配器的实际失败码，因此没有宣称已确认唯一原因或已连接成功。
- 缓存时钟、数字/模拟仪表的静态底图；圆环和指针减少无效像素计算；按变化区域刷新面板。QSPI 仍为 80MHz，传输块由 1024 增至 8192 像素，以减少驱动事务开销。
- 保留 1.1.1 的 I2C 崩溃回移补丁、连续扫秒时间轴与设置只读信息项。

`performance-before.log` 是旧 1.1.1 的实测：时钟约 18–19fps，整屏传输约 24.2ms；**不是本版实测**。新版以仪表与切屏接近 60fps 为目标，尚未完成上板验收。底图与已提交帧额外占用约 848KiB PSRAM，QSPI 内部 DMA 缓冲额外约 28KiB；需要观察运行时余量。

## 刷写命令（macOS）

USB 连接开发板，在终端执行：

```sh
cd "/Users/jasing/Documents/Work/waveshare_001/firmware/RoundOBD-1.1.2-preview"
ls /dev/cu.usbmodem*
bash ./flash.sh /dev/cu.usbmodem1101
```

如果第二行显示不同端口，将第三行替换为实际端口。仅连接一块板时也可执行 `bash ./flash.sh`。脚本只刷随包镜像，不重新编译；使用 `watchdog-reset` 避免 macOS 原生 USB 刷后停在下载模式。

若连接失败，按住 BOOT 再插 USB，开始连接后松开。若串口被占用，先关掉旧串口监视器。刷写后黑屏可断电重上电。保留的官方恢复镜像位于工程根目录 `factory_1.75.bin`，同样写到 0x0。

## 连接 IOS-VLINK 并复测

1. 在停车状态下给车辆通电，保证 OBD 适配器工作；退出手机上的 Car Scanner、ABRP 等 OBD App，必要时临时关闭手机蓝牙，让开发板单独连接。
2. 固件设置 → 蓝牙 OBD → 重新扫描 → 点选 **IOS-VLINK**。成功握手会自动关闭桌面演示；未连接时可手动关闭“模拟试驾”查看真实无数据状态。
3. 若要一起采集蓝牙和帧率日志，刷完之后先执行下列命令，再在 90 秒内重新扫描、点击连接，然后在数字/模拟仪表分别停留至少 10 秒，最后连续左右切屏。命令只读串口，不请求 DTR/RTS 复位，按 Ctrl-C 可提前结束。

```sh
python3 ./monitor.py /dev/cu.usbmodem1101
```

日志保存在本目录 `RoundOBD-日期-时间.log`。把这个文件交回即可继续定位。若还失败，请保留设备屏幕上的具体提示。

- `[BLE] LINK status=...`：蓝牙链路事件码；`GATT`：匹配服务和读写属性；`ELM`：命令是否收到及被接受；`DISCONNECT`：断开原因。扫描只看到名称并不等于握手成功。
- `[PERF] fps` 为渲染循环频率，`updates` 为实际写屏频率，`wire` 为平均发送的画面比例；静态页不必每帧写屏，不能用静态循环频率代表动画帧率。`draw/flush/worst` 为绘图、提交及最差渲染耗时；每 5 秒汇总，切屏时可能含多个页面。

## 验证与边界

`build.log`、`host-tests.log`、`graphics-regression.log`、`image-info.log` 和 `manifest.json` 记录验证结果；`SHA256SUMS` 校验随包文件。`ui-preview.png` 是相同固件代码在桌面的输出，并非板上照片。字体许可证在 `font-licenses/`，I2C 驱动补丁及许可证在 `i2c-backport/`。

功能与视觉沿用原型的车载/徒步模式、六款时钟和合成音效。GNSS 要连接天线，GPX 需 FAT/FAT32 microSD；轨迹最多 512 点，没有地图导入或断电恢复。SOS 仅为本地声光提示。完整边界和编译方法见工程 `RoundOBD/README.md`。
