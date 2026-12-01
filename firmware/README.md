# Smart Pomodoro 韌體（ESP32-C6）

本目錄為智慧無觸控番茄鐘之 **ESP32-C6 韌體專案**，通訊介面與行為嚴格對齊 [`docs/spec.md`](../docs/spec.md) **v1.2**。

## 1. 開發環境與軟體架構

* **Target**：`esp32c6`
* **BSP / 射頻驅動層**：ESP-IDF `v5.4.5`（NimBLE 射頻協定棧、NVS、硬體周邊驅動）
* **應用程式層（自製 Mini-Kernel）**：不直接使用 FreeRTOS Task / Queue / `malloc`，改由自製 **Mini-Kernel**（優先權協同式排程器 `k_sched` + 靜態固定區塊記憶體池 `k_mem` + ISR-safe 事件佇列 `k_ringbuf`）統一管理排程與記憶體資源。

## 2. 編譯、燒錄與監看指令（Windows PowerShell）

於開啟的 **ESP-IDF PowerShell**（或先載入 ESP-IDF 環境設定腳本）執行：

```powershell
cd firmware

# 初次切換目標晶片（會依 sdkconfig.defaults 產生 sdkconfig）
idf.py set-target esp32c6

# 編譯
idf.py build

# 燒錄並開啟序列埠監看（將 COMx 替換成實際連接埠）
idf.py -p COMx flash monitor
```

調整硬體腳位或驅動選擇（SSD1309 SPI / SSD1306 I2C / VL53L1X / VL53L0X）：

```powershell
idf.py menuconfig
# 進入 Smart Pomodoro Hardware Configuration
```

## 3. 預設 GPIO 腳位規劃（ESP32-C6）

> 避開 ESP32-C6 原生 USB（GPIO12/13）、UART0（GPIO16/17）與 Flash 腳位，實際接線可於 `menuconfig` 調整。

| 周邊 | 訊號 | 預設 GPIO | 備註 |
| :--- | :--- | :--- | :--- |
| **VL53 ToF (I2C)** | `SDA` / `SCL` | `GPIO6` / `GPIO7` | 若改用 SSD1306 I2C 可共用匯流排 |
| **SSD1309 OLED (SPI)** | `MOSI` / `SCLK` | `GPIO19` / `GPIO21` | 4-wire SPI |
| **SSD1309 OLED (SPI)** | `CS` / `DC` / `RST` | `GPIO20` / `GPIO22` / `GPIO23` | 控制腳位 |
| **狀態 LED** | `LED` | `GPIO2` | 離位恆亮 / 暫停慢閃 |
| **蜂鳴器** | `BUZZER` | `GPIO3` | 預設支援被動式 PWM 蜂鳴器 |
| **實體按鈕** | `BUTTON` | `GPIO9` | 預設低電位觸發（對應板載 BOOT 鍵方便實測） |

## 4. Phase 1 (MVP) 開發里程碑

* [x] **M0**：專案骨架（`esp32c6`、`sdkconfig.defaults`）與 v1.2 協定定義（`protocol.h`）
* [x] **M1**：自製 Mini-Kernel 核心（硬體 1ms SysTick 優先權協同排程器 `k_sched`、靜態記憶體池 `k_mem` 含 `cJSON` hook、ISR-safe 事件佇列 `k_ringbuf`）
* [ ] **M2**：NimBLE GATT Server（`...5600` / `...5601` / `...5602`）、JSON 封包框架、`CMD_SYNC_TIME (10)`
* [ ] **M3**：番茄鐘狀態機（`0~5`）、1Hz 排程計時推播、歷史 FIFO 佇列（`300/301`）
* [ ] **M4**：NVS 持久化（`100~101` 設定、`200~205` To-Do CRUD、離線歷史落盤）
* [ ] **M5**：LED、蜂鳴器音效、實體按鈕中斷消抖（短按切畫面 / 長按 2 秒靜音）
* [ ] **M6**：VL53 距離感測器驅動（100ms 排程任務）+ 中位數濾波 / 遲滯區間 / 寬限期防誤觸
* [ ] **M7**：OLED 螢幕顯示（倒數模式 / To-Do 模式）與全系統整合驗收
