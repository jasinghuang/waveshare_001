# waveshare_001 (RoundOBD)

面向 **Waveshare ESP32-S3-Touch-AMOLED-1.75-G**（16MB Flash / 8MB PSRAM / 466×466 AMOLED / BLE 5.0 / LC76G GNSS / QMI8658 IMU / microSD）的开发与原型仓库。

- **在线体验交互原型（GitHub Pages）**：https://jasinghuang.github.io/waveshare_001/

## 仓库目录

- [`obd-prototype/index.html`](obd-prototype/index.html) — **RoundOBD 1:1 圆屏交互原型**（Dieter Rams × Leica 风格，支持「车载 OBD 9 屏 ↔ 户外徒步 6 屏」双模式切换，含 F1 五灯直线加速、极品飞车 9 换挡判定、极简转速表、离线面包屑轨迹导航、海拔日落与应急 SOS）。
- [TamaPoke R6.7 磁吸版](TamaPoke%20Rear%20R6.7%20磁吸版/试装说明.md) · USB 槽底加厚，后盖适配 Ø54 / Ø46 × 1.20 mm 磁环，配 Ø4.48 mm 外帽圆键，提供独立 STEP、STL 和 Blender 装配。
- [TamaPoke R6.7 原版比例磁吸版](TamaPoke%20Rear%20R6.7%20原版比例磁吸版/试装说明.md) · 红白各 15 mm，黑色中框外露 4.5 mm，402535 电池固定在白盖内侧。
- `factory_1.75.bin` · 微雪官方出厂恢复固件。
- [RoundOBD 1.2.19 固件体验版](firmware/RoundOBD-1.2.19-preview/README.md) · 修正圆屏药丸与长标签裁切，接回 USB 即可完整导出 TF 日志，车载 BOOT 翻页，徒步长按松手切换返航。
- [固件设计与实机状态](RoundOBD/README.md) · [下载刷机包](firmware/RoundOBD-1.2.19-preview.zip)。
- `vendor/ESP32-S3-Touch-AMOLED-1.75/` — 已下载的官方项目，独立 Git checkout，未修改上游代码（本地目录，不纳入本仓库跟踪）。
