# waveshare_001 (RoundOBD)

面向 **Waveshare ESP32-S3-Touch-AMOLED-1.75-G**（16MB Flash / 8MB PSRAM / 466×466 AMOLED / BLE 5.0 / LC76G GNSS / QMI8658 IMU / microSD）的开发与原型仓库。

- **在线体验交互原型（GitHub Pages）**：https://jasinghuang.github.io/waveshare_001/

## 仓库目录

- [`obd-prototype/index.html`](obd-prototype/index.html) — **RoundOBD 1:1 圆屏交互原型**（Dieter Rams × Leica 风格，支持「车载 OBD 9 屏 ↔ 户外徒步 6 屏」双模式切换，含 F1 五灯直线加速、极品飞车 9 换挡判定、极简转速表、离线面包屑轨迹导航、海拔日落与应急 SOS）。
- [`TamaPoke/`](TamaPoke/) — 第三方 ESP32-S3 圆屏电子宠物固件源码（用于初次验证 Arduino CLI 编译与烧录流程，源自 `socquique/TamaPoke`）。
- `factory_1.75.bin` — 微雪官方 `ESP32-S3-Touch-AMOLED-1.75` 出厂恢复固件。
