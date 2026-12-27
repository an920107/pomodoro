# Smart Pomodoro（智慧無觸控番茄鐘）

本專案為嵌入式系統期末專題，採 **「ESP32-C6 為主、Flutter Android App 為輔」** 架構。即使手機斷線，ESP32-C6 仍可獨立完成倒數、離位自動暫停與紀錄暫存，待重連後自動補齊離線資料。雙端通訊介面與狀態機皆嚴格對齊 [`docs/spec.md`](docs/spec.md)（v1.2）純 ASCII JSON-over-BLE 協定。

---

## 主要功能

### ESP32-C6 韌體（[`firmware/`](firmware/)）
- **自製協同式 Mini-Kernel**：優先權排程器 (`k_sched`)、靜態 Slab 記憶體池 (`k_mem`) 與 ISR-safe 事件佇列 (`k_ringbuf`)，降低動態記憶體碎片。
- **狀態機與離線持久化**：完整 6 狀態番茄鐘流程（待機／專注／手動暫停／離位暫停／休息／休息暫停），設定、To-Do 清單（最多 10 筆、純 ASCII）與離線歷史紀錄佇列皆保存於 NVS。
- **ToF 離位防誤觸感測**：支援 VL53L0X / VL53L1X 自動偵測，搭配 5 點中位數濾波、±5 cm 遲滯區間、可調離位寬限（預設 5 秒）與 2 秒回座確認。
- **OLED 雙模式顯示**：支援 SSD1309 (SPI) / SSD1306 (I2C) 條件編譯與 Dirty-Flag 節流渲染，提供「倒數模式」與「To-Do 清單模式」（每頁 4 筆、自動翻頁）。
- **周邊與 BLE 通訊**：狀態 LED、蜂鳴器提示音、實體按鍵中斷消抖（短按切畫面／長按 2 秒靜音），並以 NimBLE 提供獨立 `RPC (...5601)` 與 `Status (...5602)` 兩條 GATT 特徵通道。

### Flutter Android App（[`app/`](app/)）
- **計時控制、To-Do 與裝置設定**：即時同步硬體倒數與狀態，支援純 ASCII To-Do CRUD 與拖曳排序（轉換為 `CMD_TODO_SWAP`），以及專注／休息時長、靜音與離位參數設定。
- **自動重連握手與統計報表**：連線後依序執行 5 步驟握手（MTU 協商 → Notify 訂閱 → 校時 → 拉取狀態／設定／清單 → 補帳），透過 SQLite (`pomodoro.db`) 冪等保存紀錄並呈現近 7 日統計圖表與任務時間佔比。
- **Android 原生專注守護**：專注期間自動開啟勿擾模式（DND）並偵測前景黑名單 App 顯示全螢幕鎖定遮罩；離線時啟動本地安全閥倒數，歸零自動解除鎖定。
- **隱藏開發者除錯模式**：一般啟動預設為乾淨的 Real BLE 模式；連續點擊底部導覽列「設定」分頁 **5 次**（3 秒內）可開啟 `DebugModeSheet`，切換 `Mock 虛擬韌體模擬器`、`BLE 封包即時監看器` 與自檢工具。

---

## 目錄結構

```text
pomodoro/
├── docs/       # 系統架構與 BLE v1.2 介面規格書 (spec.md)
├── firmware/   # ESP32-C6 韌體專案 (ESP-IDF v5.4.5)
├── app/        # Flutter Android 伴侶 App (FVM)
└── report/     # 專題開發報告 (Pure LLM / MIAT 2.0 + LLM)
```

---

## 編譯與執行方式

### 1. ESP32-C6 韌體（ESP-IDF v5.4.5）

在已載入 ESP-IDF 環境的終端機中執行：

```bash
cd firmware

# 初次切換目標晶片
idf.py set-target esp32c6

# 編譯
idf.py build

# 燒錄並開啟序列埠監看（請將 <PORT> 替換為實際序列埠，如 COM3 或 /dev/ttyUSB0）
idf.py -p <PORT> flash monitor
```

如需調整 GPIO 腳位或切換顯示／感測器驅動（SSD1309 SPI、SSD1306 I2C、VL53L0X / VL53L1X），可執行 `idf.py menuconfig`，進入 **Smart Pomodoro Hardware Configuration**。

### 2. Flutter Android App（FVM Flutter SDK）

```bash
cd app

# 安裝相依套件
.fvm/flutter_sdk/bin/flutter pub get

# 靜態分析與自動化測試
.fvm/flutter_sdk/bin/flutter analyze
.fvm/flutter_sdk/bin/flutter test

# 編譯 Release APK
.fvm/flutter_sdk/bin/flutter build apk --release

# 安裝至已連線的 Android 裝置
adb install -r build/app/outputs/flutter-apk/app-release.apk
```

---

## 相關文件

- 系統與協定規格：[`docs/spec.md`](docs/spec.md)
- 韌體腳位與說明：[`firmware/README.md`](firmware/README.md)
- App 開發與權限說明：[`app/README.md`](app/README.md)
- 專題報告：[`report/pure_llm_report.md`](report/pure_llm_report.md)、[`report/miat_llm_report.md`](report/miat_llm_report.md)
