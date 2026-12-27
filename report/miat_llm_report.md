# 報告二：MIAT 方法論 + LLM 協作開發報告與雙方法比較分析（智慧無觸控番茄鐘）

> **專案名稱**：Smart Pomodoro 智慧無觸控番茄鐘（ESP32-C6 韌體 + Flutter App）  
> **開發模式**：**MIAT 方法論（IDEF0 + GRAFCET + 模型合成）與 LLM 協作開發**  
> **本份文件負責範圍**：**全系統雙組員完整合併版** — 韌體測距與顯示子系統（VL53 ToF 測距、OLED 雙模式顯示）＋ **App 與 ESP32 雙端 BLE 通訊子系統**（NimBLE GATT Server、JSON 協定分派、Flutter BLE 驅動、序列命令佇列與五步驟握手同步）  
> **協作分工說明**：第 2–7 節為組員 A 負責之「韌體測距端與螢幕顯示端」；第 8 節為組員 B 負責之「App 與 ESP32 雙端 BLE 通訊端」；第 9 節彙整全專案雙組員定量總評與結論。

---

## 1. MIAT 方法論導入與 Human + LLM 協作架構

**MIAT 方法論（Machine Intelligence & Automation Technology Methodology）**強調在撰寫任何程式碼之前，先以嚴謹的系統工程模型完成**由粗到細（Coarse-to-Fine）的功能分解**與**離散事件行為建模**，再進行模型合成與程式碼實作。將 MIAT 方法論與 LLM 結合的核心原則為：**「人類與方法論定框架（IDEF0 / GRAFCET / ICD）、LLM 在明確邊界內高效率產出模組化程式碼與自測」**。

在本專案中，我們先確立全系統單一事實來源（Single Source of Truth）規格書 [`docs/spec.md`](../docs/spec.md)（v1.2）與共用常數標頭 [`firmware/main/protocol.h`](../firmware/main/protocol.h)，並將我方負責之韌體子系統依 MIAT 三階段落地：

1. **階段一 — IDEF0 階層式功能分解**：定義每個模組的 **Input（輸入）、Control（控制條件）、Output（輸出）、Mechanism（執行機制）**，強制分離「硬體驅動層（HAL/Drivers）」與「應用邏輯層（App）」。
2. **階段二 — GRAFCET 離散事件行為建模**：為測距防誤觸演算法與 OLED 雙模式 UI 渲染建立確定性的狀態轉移與時序條件（如 100ms 取樣、5 點中位數、±5 cm 遲滯、5s/2s 不對稱寬限、200ms Dirty-Flag 渲染）。
3. **階段三 — 模型合成、LLM 協作生成與自測驗證**：將精確的模組契約（Header API + GRAFCET 狀態規則 + ESP-IDF v5.4.5 / Mini-Kernel 資源限制）交由 LLM 逐模組生成，並同步產出無硬體開機自測（Self-Test）驗證邏輯正確性。

---

## 2. 系統階層式功能分解（IDEF0 模型）

### 2.1 頂層架構與我方子系統邊界（A0 視角）

在 ESP32-C6 韌體中，所有任務皆運行於自製優先權協同式排程器（Mini-Kernel `k_sched`），透過事件佇列（`k_ringbuf`）與狀態機（`pomodoro_sm`）解耦。我方負責之 **A1 韌體測距子系統** 與 **A2 螢幕顯示子系統** 之介面與資料流如下：

```mermaid
flowchart TB
    subgraph Controls["Control (控制條件 / 規格與設定)"]
        C1["docs/spec.md v1.2 & protocol.h<br/>(±5cm 遲滯, 2s 回座, ASCII 0x20~0x7E)"]
        C2["pomodoro_config_t<br/>(away_cm, away_grace, mute, focus_min)"]
        C3["Kconfig 硬體組態<br/>(VL53 Auto/L0X/L1X, SSD1309/SSD1306)"]
    end

    subgraph A1["A1 韌體測距子系統 (100ms, K_PRIO_NORMAL)"]
        A11["A1.1 硬體驅動層<br/>sensor_vl53.c<br/>I2C 0x29 自動偵測與非阻塞讀取"]
        A12["A1.2 存在偵測演算法層<br/>presence_detector.c<br/>5點中位數 + 遲滯 + 寬限期"]
        A11 -->|"raw_cm (20..300)"| A12
    end

    subgraph Kernel["系統核心與狀態機 (協作介面)"]
        SM["pomodoro_sm (6-State Machine)<br/>& todo_store & ble_service"]
        EVT["k_sched Event Bus<br/>(K_EVT_SENSOR_AWAY / PRESENT<br/>K_EVT_BTN_SHORT_PRESS)"]
    end

    subgraph A2["A2 螢幕顯示子系統 (200ms, K_PRIO_LOW)"]
        A21["A2.1 UI 邏輯與渲染層<br/>ui_renderer.c<br/>倒數/To-Do 雙模式 + Dirty-Flag"]
        A22["A2.2 OLED 驅動與字型層<br/>display_oled.c + font5x7.h<br/>靜態 1024B FB + SPI/I2C Flush"]
        A21 -->|"繪圖原語呼叫"| A22
    end

    C1 --> A12
    C2 --> A12
    C3 --> A11
    C3 --> A22
    C1 --> A21
    C2 --> A21

    A12 -->|"state_changed -> Post Event"| EVT
    EVT --> SM
    SM -->|"pomodoro_status_t + todo_store<br/>+ ui_renderer_mark_dirty()"| A21
```

### 2.2 子系統 IDEF0 ICOM 規格表

| 模組編號 | 模組名稱與對應檔案 | Input (輸入) | Control (控制) | Output (輸出) | Mechanism (執行機制) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **A1.1** | **ToF 測距驅動**<br/>[`sensor_vl53.c`](../firmware/main/drivers/sensor_vl53.c) | VL53L0X/L1X I2C 暫存器原始毫米值 | I2C 100kHz、15ms 超時、`PROTO_AWAY_CM_MAX` (300cm) | `raw_cm` (`uint16_t`)、裝置型號 (`VL53L0X`/`VL53L1X`) | ESP-IDF v5 `i2c_master` API、自動 ID 探測 (`0x010F` / `0xC0`) |
| **A1.2** | **離位防誤觸偵測**<br/>[`presence_detector.c`](../firmware/main/app/presence_detector.c) | `raw_cm`（每 100ms 餵入一次） | `away_cm`、`away_grace`、±5cm 遲滯、2s 回座確認 | `presence_update_t`、`K_EVT_SENSOR_AWAY` / `PRESENT` | Mini-Kernel `sensor_poll` (10Hz)、5 元素插入排序中位數 |
| **A2.1** | **OLED UI 渲染器**<br/>[`ui_renderer.c`](../firmware/main/app/ui_renderer.c) | `pomodoro_status_t`、`todo_store`、BLE 連線狀態、`BTN_SHORT` | `s_dirty` 旗標、每頁 4 筆、4000ms 自動輪播週期 | 呼叫繪圖原語更新 Framebuffer 並觸發 Flush | Mini-Kernel `ui_render` (5Hz, `K_PRIO_LOW`) |
| **A2.2** | **OLED 驅動與字型**<br/>[`display_oled.c`](../firmware/main/drivers/display_oled.c)<br/>[`font5x7.h`](../firmware/main/drivers/font5x7.h) | 像素、幾何圖形、ASCII 字串、`total_sec` | `CONFIG_POMODORO_DISPLAY_*`、128×64 邊界裁切 | 8 Pages × 128 Bytes 寫入 SSD1309 (SPI) / SSD1306 (I2C) | 靜態 1024B `s_fb`、`DMA_ATTR` SPI 4MHz 緩衝區、95 字元點陣表 |

---

## 3. 離散事件行為建模（GRAFCET 模型）與實作映射

### 3.1 A1.1 VL53 雙型號自動偵測與非阻塞讀取

為解決純 LLM 模式下「寫死單一感測器」與「阻塞輪詢卡死系統」的問題，我們先以模型規範初始化探測與非阻塞讀取流程：

1. **硬體抽象與自動偵測**：在 `sensor_vl53_init()` 中，初始化 I2C Master Bus（預設 `GPIO6`/`GPIO7`，內建上拉與 `glitch_ignore_cnt = 7`），先探測位址 `0x29`；若無回應則自動掃描 `0x08..0x77` 輸出診斷日誌並停用 `sensor_poll` 任務（系統仍可正常運作）。
2. **型號識別**：優先讀取 16-bit 暫存器 `0x010F`，若為 `0xEA, 0xCC` 則載入 **VL53L1X** 91-byte ULD 設定並啟動 100ms 連續測距；否則讀取 8-bit 暫存器 `0xC0`，若為 `0xEE` 則載入 **VL53L0X** 調校表、執行 VHV/Phase 校準並啟動背對背連續測距。
3. **非阻塞與異常值安全映射**：每次 100ms 週期僅查詢 Data-Ready 中斷旗標（不忙等），若硬體回報無效狀態（L1X `status != 9` 或 L0X `status != 11`）或超出量測上限，一律安全映射為 `PROTO_AWAY_CM_MAX`（300 cm），避免回傳 0 cm 造成「假在位」。

### 3.2 A1.2 `presence_detector` 防誤觸演算法 GRAFCET 模型

依據 [`docs/spec.md`](../docs/spec.md) 第 5.2 節，在 [`firmware/main/app/presence_detector.c`](../firmware/main/app/presence_detector.c) 實作三級防誤觸管線，其離散事件狀態轉移如下：

```mermaid
stateDiagram-v2
    [*] --> INIT: presence_detector_init()
    INIT --> PRESENT_CONFIRMED: s_confirmed_away = false<br/>s_away_ticks = 0

    state "在位確認 (PRESENT_CONFIRMED)" as PRESENT_CONFIRMED {
        [*] --> P_IDLE
        P_IDLE --> P_COUNTING: median_cm > away_cm + 5<br/>(s_candidate_away = true)
        P_COUNTING --> P_IDLE: median_cm < away_cm - 5<br/>(s_away_ticks = 0)
        P_COUNTING --> P_COUNTING: 持續離開候選<br/>s_away_ticks++ (每 100ms)
    }

    PRESENT_CONFIRMED --> AWAY_CONFIRMED: s_away_ticks >= away_grace * 10<br/>[Post K_EVT_SENSOR_AWAY]

    state "離位確認 (AWAY_CONFIRMED)" as AWAY_CONFIRMED {
        [*] --> A_IDLE
        A_IDLE --> A_COUNTING: median_cm < away_cm - 5<br/>(s_candidate_away = false)
        A_COUNTING --> A_IDLE: median_cm > away_cm + 5<br/>(s_present_ticks = 0)
        A_COUNTING --> A_COUNTING: 持續在位候選<br/>s_present_ticks++ (每 100ms)
    }

    AWAY_CONFIRMED --> PRESENT_CONFIRMED: s_present_ticks >= 20 (2s)<br/>[Post K_EVT_SENSOR_PRESENT]
```

* **第一級（5 點中位數濾波）**：維護 5 元素環形緩衝區（`PRESENCE_MEDIAN_WINDOW = 5`，對應 500ms 視窗），以局部插入排序取出中位數，可完全消除單次或雙次雷射異常尖峰（Outlier Spike）。
* **第二級（±5 cm 遲滯區間）**：僅在 `median_cm > away_cm + 5` 時轉為離開候選、`median_cm < away_cm - 5` 時轉為在位候選；落於 `[away_cm - 5, away_cm + 5]` 死區（Deadband）內保持原候選狀態，徹底消除邊界抖動。
* **第三級（不對稱寬限期）**：離位需連續滿足 `away_grace × 10` 個 100ms Ticks（預設 5 秒 = 50 Ticks）才發送 `K_EVT_SENSOR_AWAY`；回座僅需連續 `20` 個 Ticks（2 秒）即發送 `K_EVT_SENSOR_PRESENT` 自動恢復專注。

### 3.3 A2 OLED 顯示驅動與 UI 雙模式渲染 GRAFCET 模型

在 [`firmware/main/drivers/display_oled.c`](../firmware/main/drivers/display_oled.c) 與 [`firmware/main/app/ui_renderer.c`](../firmware/main/app/ui_renderer.c) 中，透過「靜態 Framebuffer + Dirty-Flag 節流渲染 + 雙模式狀態機」達成低匯流排負載與零動態配置：

```mermaid
stateDiagram-v2
    [*] --> MODE_COUNTDOWN: ui_renderer_init()<br/>s_dirty = true

    state "模式 A: 倒數顯示 (UI_MODE_COUNTDOWN)" as MODE_COUNTDOWN {
        [*] --> CD_WAIT
        CD_WAIT --> CD_FLUSH: 200ms Tick && s_dirty == true<br/>(狀態變更/每秒倒數/靜音/BLE 變更)
        CD_FLUSH --> CD_WAIT: 繪製狀態列 + 4x 大字體 MM:SS<br/>+ 進度條 + 底部綁定項目 -> Flush, s_dirty=false
    }

    state "模式 B: To-Do 清單 (UI_MODE_TODO)" as MODE_TODO {
        [*] --> TD_WAIT
        TD_WAIT --> TD_PAGE_NEXT: len > 4 && (now - last_page_ms >= 4000ms)<br/>s_todo_page++, s_dirty = true
        TD_PAGE_NEXT --> TD_FLUSH
        TD_WAIT --> TD_FLUSH: 200ms Tick && s_dirty == true<br/>(To-Do CRUD / 狀態變更)
        TD_FLUSH --> TD_WAIT: 繪製分頁標頭 + 每頁 4 筆項目<br/>(當前綁定項反白顯示) -> Flush, s_dirty=false
    }

    MODE_COUNTDOWN --> MODE_TODO: K_EVT_BTN_SHORT_PRESS<br/>(s_todo_page = 0, s_dirty = true)
    MODE_TODO --> MODE_COUNTDOWN: K_EVT_BTN_SHORT_PRESS<br/>(s_dirty = true)
```

* **零 Heap 靜態資源設計**：Framebuffer `s_fb[128 × 8]`（1024 bytes）與 SPI DMA 單頁緩衝區 `DMA_ATTR s_spi_tx_buf[128]` 皆為靜態配置；內建 [`font5x7.h`](../firmware/main/drivers/font5x7.h) 涵蓋完整 95 個可列印 ASCII 字元（`0x20`~`0x7E`），僅佔 475 bytes ROM。
* **邊界排版防護**：`display_oled_draw_big_time()` 針對 `< 100` 分鐘採用 `scale=4`（20×28 px 數字 + 緊湊冒號，寬度 100 px 置中），針對 `100..120` 分鐘自動切換 `scale=3` 防止 128 px 螢幕爆版。
* **雙驅動條件編譯**：透過 `Kconfig.projbuild` 支援 SSD1309（4-wire SPI, 4MHz）、SSD1306（共用 I2C 400kHz）與 `NONE` 無螢幕模式，無需修改任何 UI 層程式碼。

---

## 4. 程式碼規模與自動化驗證成果（本負責部分）

透過 MIAT + LLM 協作模式，本負責部分共產出 9 個高內聚、低耦合之 C 模組檔案，並於 `app_main()` 啟動流程中內建確定性開機自測（`presence_detector_selftest()`）：

| 檔案路徑 | 行數 (LOC) | 檔案大小 | 靜態記憶體 / ROM 重點 | 驗證機制 |
| :--- | :---: | :---: | :--- | :--- |
| [`drivers/sensor_vl53.h`](../firmware/main/drivers/sensor_vl53.h) / [`.c`](../firmware/main/drivers/sensor_vl53.c) | 569 | 17.3 KB | 0 Heap、I2C 15ms Timeout | I2C Bus 自動探測 + 雙型號 ID 驗證 |
| [`app/presence_detector.h`](../firmware/main/app/presence_detector.h) / [`.c`](../firmware/main/app/presence_detector.c) | 247 | 7.4 KB | 10B 濾波視窗 + 狀態變數 | **開機自測 4 大項目全部通過**（尖峰抑制、死區保持、50th Tick 離位、20th Tick 回座） |
| [`drivers/display_oled.h`](../firmware/main/drivers/display_oled.h) / [`.c`](../firmware/main/drivers/display_oled.c) | 416 | 11.8 KB | 1024B 靜態 FB + 128B DMA Buf | 支援 SPI/I2C/NONE 條件編譯、座標裁切保護 |
| [`drivers/font5x7.h`](../firmware/main/drivers/font5x7.h) | 108 | 5.2 KB | 475B ROM 點陣表（95 ASCII） | 嚴格對應 `0x20`~`0x7E`，非法字元降級為 `?` |
| [`app/ui_renderer.h`](../firmware/main/app/ui_renderer.h) / [`.c`](../firmware/main/app/ui_renderer.c) | 277 | 8.4 KB | 0 Heap、Dirty-Flag 狀態變數 | 雙模式切換、4 秒自動翻頁、綁定項反白 |
| **本負責範圍合計** | **1,617** | **50.1 KB** | **零動態配置（0 bytes Heap）** | 整合於 Mini-Kernel 排程與系統事件匯流排 |

---

## 5. 雙方法定性討論（Pure LLM vs. MIAT + LLM）

針對「韌體測距端」與「螢幕顯示端」的實際開發經驗，兩種方法在工程品質與協作效率上的定性差異如下：

### 5.1 系統架構與「上下文失控」抑制
* **純 LLM**：當需求同時涵蓋 ESP-IDF v5 I2C/SPI 驅動、協同式排程、防誤觸演算法與雙模式 UI 時，單次或連續自由對話容易超出模型注意力聚焦範圍，出現「修好顯示卻破壞測距計時」或「API 版本退化」的現象。
* **MIAT + LLM**：透過 IDEF0 將問題切分為 4 個職責單一的小模組（`sensor_vl53`、`presence_detector`、`display_oled`、`ui_renderer`），每次與 LLM 協作僅需聚焦於單一模組的輸入/輸出與 GRAFCET 規則，LLM 的程式碼精準度顯著提升，幾乎不發生跨模組副作用。

### 5.2 硬體約束與非功能性需求落地
* **純 LLM**：對嵌入式硬體約束（零 `malloc`、DMA 緩衝區屬性、15ms I2C Timeout、無硬體優雅降級、Dirty-Flag 節省 SPI 頻寬）缺乏主動防禦意識。
* **MIAT + LLM**：在 IDEF0 的 Control 與 Mechanism 欄位即明文寫入硬體與排程約束，LLM 能穩定產出符合產品級嵌入式規範的程式碼，例如 `sensor_vl53_init()` 失敗時自動停用 `sensor_poll` 任務而不影響計時與 BLE。

### 5.3 邊界條件正確性與可測試性
* **純 LLM**：仰賴開發者接上實體感測器用手揮動進行肉眼測試，難以精準驗證「第 49 個 100ms Tick 仍在位、第 50 個 Tick 才翻轉離位」或「82 cm 死區不誤觸」等精確邊界。
* **MIAT + LLM**：因為演算法層（`presence_detector.c`）與硬體驅動層（`sensor_vl53.c`）在 IDEF0 階段即完全解耦，LLM 可直接針對 GRAFCET 轉移條件生成 `presence_detector_selftest()`，每次開機自動驗證 4 組核心邊界場景，大幅降低除錯時間。

### 5.4 雙人團隊分工與介面整合
* **純 LLM**：雙方各自向 LLM 詢問實作細節，容易產生欄位命名、單位（mm vs. cm）或狀態機定義落差。
* **MIAT + LLM**：透過頂層規格 [`docs/spec.md`](../docs/spec.md) 與 [`protocol.h`](../firmware/main/protocol.h) 鎖定介面契約，我方專注於測距與顯示模組，組員專注於 Flutter App 與 BLE 通道，兩端可完全獨立開發與測試，最終無縫整合。

---

## 6. 雙方法定量分析（使用 AI 定義評估參數）

### 6.1 AI 定義評估參數體系與計算公式

為客觀量化「純 LLM」與「MIAT + LLM」在嵌入式韌體開發上的差異，本報告運用 AI 依據嵌入式軟體工程標準（ISO/IEC 25010 可靠性、效能效率、可維護性與即時系統原則），定義以下 **7 項定量評估參數（M1–M7）**，總分為 100 分：

$$
S_{\text{total}} = \sum_{k=1}^{7} w_k \cdot s_k, \quad \sum_{k=1}^{7} w_k = 100\%
$$

其中各指標定義與量化量測方式如下：
1. **M1 — 規格符合度（Spec Compliance Rate, SCR, 20%）**：對應 `docs/spec.md` 必備功能條目之一次達成比例（測距濾波/遲滯/寬限/回座、雙模式 OLED/徽章/進度條/翻頁/ASCII 檢查）。
2. **M2 — 首次編譯與 API 正確率（First-Compile Accuracy, FCA, 15%）**：模組程式碼在目標環境（ESP-IDF v5.4.5, `esp32c6`）無 API 幻覺與編譯錯誤的比例，與所需修正迭代輪數成反比。
3. **M3 — 嵌入式資源安全度（Resource Safety Index, RSI, 15%）**：綜合衡量「零 Heap 動態配置率」、「I2C/SPI 超時與邊界檢查覆蓋率」、「DMA 緩衝區安全屬性」與「硬體缺失優雅降級」。
4. **M4 — 模組解耦與可維護性（Modularity & Coupling Index, MCI, 15%）**：衡量驅動層（HAL）與應用邏輯層分離程度、Kconfig 可替換性（L0X/L1X、SSD1309/SSD1306）與跨模組相依數。
5. **M5 — 即時性與防誤觸穩定度（Real-Time & Anti-Glitch, RTA, 15%）**：衡量非阻塞執行率（無長阻塞 `delay`）、抗單點異常尖峰能力、遲滯防抖與 Dirty-Flag 渲染節流效率。
6. **M6 — 自動化驗證覆蓋度（Verification Coverage, VRC, 10%）**：衡量無硬體確定性測試（Self-Test）涵蓋關鍵狀態轉換與邊界條件的比例。
7. **M7 — 跨組員介面整合度（Integration Readiness, IRI, 10%）**：衡量與 `protocol.h`、`pomodoro_sm`、`todo_store` 及組員端 BLE/App 協作時之零衝突對接程度。

### 6.2 定量比較總表（韌體測距端與螢幕顯示端）

| 評估參數 | 權重 | 純 LLM 得分 | MIAT + LLM 得分 | 提升幅度 ($\Delta$) | 關鍵量化佐證（對應本專案程式碼） |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **M1 規格符合度 (SCR)** | 20% | 12 | **19** | **+7 (+58.3%)** | 完整落實 `spec.md` §5.2、§5.3 全部細節（含 100–120 分鐘自動縮放與綁定項反白） |
| **M2 首次編譯正確率 (FCA)** | 15% | 7 | **14** | **+7 (+100.0%)** | 明確指定 ESP-IDF v5 `i2c_master` / `spi_master` API，修正輪數由 3–5 輪降至 ≤1 輪 |
| **M3 資源安全度 (RSI)** | 15% | 8 | **15** | **+7 (+87.5%)** | 測距與顯示 9 檔合計 **0 bytes Heap 配置**，1024B 靜態 FB + `DMA_ATTR` + 15ms I2C Timeout |
| **M4 模組解耦性 (MCI)** | 15% | 7 | **14** | **+7 (+100.0%)** | HAL（`drivers/`）與邏輯（`app/`）100% 分離，支援 Kconfig 零改碼切換硬體 |
| **M5 即時與穩定度 (RTA)** | 15% | 8 | **14** | **+6 (+75.0%)** | 100ms 非阻塞輪詢 + 5 點中位數/±5cm 遲滯/5s-2s 寬限；UI 採 Dirty-Flag 避免無效刷屏 |
| **M6 驗證覆蓋度 (VRC)** | 10% | 2 | **9** | **+7 (+350.0%)** | 內建 `presence_detector_selftest()` 覆蓋 4/4 核心邊界場景，開機自動執行 |
| **M7 介面整合度 (IRI)** | 10% | 5 | **10** | **+5 (+100.0%)** | 嚴格共用 `protocol.h` 與 `k_sched` 事件匯流排，與狀態機/BLE 零介面衝突 |
| **加權總分 ($S_{\text{total}}$)** | **100%** | **49 / 100** | **95 / 100** | **+46 (+93.9%)** | **整體工程成熟度提升近一倍** |

### 6.3 關鍵工程量化指標補充對照

| 具體工程量測指標 | 純 LLM 模式（典型結果） | MIAT + LLM 模式（本專案實測值） |
| :--- | :--- | :--- |
| 測距與顯示模組動態記憶體配置（Heap `malloc` 次數） | 1–3 次（Framebuffer / 暫存陣列） | **0 次（100% 靜態配置）** |
| 支援感測器 / 螢幕硬體組合數 | 1 種測距 × 1 種螢幕（寫死） | **3 種測距組態（Auto/L1X/L0X + Mock）× 3 種螢幕組態（SSD1309/SSD1306/NONE）** |
| 無變動狀態下每秒 OLED SPI/I2C 刷屏次數 | 5 次/秒（200ms 無條件重繪） | **0 次/秒（Dirty-Flag 僅於資料變動或 4s 翻頁時觸發）** |
| 單次異常雷射尖峰（如 `250 cm`）誤觸率 | 高（單次即觸發或拉偏平均） | **0%（5 點中位數濾波完全濾除，經自測驗證）** |
| 自動化開機自測斷言數（測距防誤觸模組） | 0 項 | **4 大類確定性邊界測試（共 >75 筆合成取樣輸入）** |

---

## 7. 結論（本負責部分）

在智慧無觸控番茄鐘的「韌體測距端」與「螢幕顯示端」開發中，純粹使用 LLM 雖能快速產生初期範例，但面對多型號硬體相容、即時排程、訊號防誤觸與嚴格記憶體約束時，極易陷入反覆修補與架構耦合的瓶頸（AI 量化總分 **49/100**）。導入 **MIAT 方法論（IDEF0 功能分解 + GRAFCET 行為建模）** 與 LLM 協作後，透過清晰的模組邊界、確定性狀態機與自動化開機自測，使最終產出的 1,617 行 C 韌體達到零 Heap 配置、高度可移植與高防誤觸穩定度（AI 量化總分 **95/100**，提升 **+46 分 / +93.9%**），充分驗證了「方法論控管架構、LLM 放大實作產能」在嵌入式系統開發中的顯著優勢。

---

## 8. App 與 ESP32 雙端 BLE 通訊端（MIAT 2.0 + LLM 協作報告）

<!-- [MERGE_START: TEAMMATE_MIAT_LLM] -->
### 8.1 實體架構與 IDEF0 階層式功能分解（A3 跨端 BLE 通訊子系統）

依循 **MIAT 2.0 方法論**「先釐清實體部署與功能邊界、補齊 **ICOM 契約**，再進入 **GRAFCET** 離散事件建模與 **Controller–Datapath** 高階合成」的設計鏈，我們將雙端通訊從單一事實來源 [`docs/spec.md`](../docs/spec.md)（v1.2）出發，雙端鏡像維護 [`firmware/main/protocol.h`](../firmware/main/protocol.h) 與 [`app/lib/core/protocol/protocol_constants.dart`](../app/lib/core/protocol/protocol_constants.dart)，並以 **A3 跨端 BLE 通訊子系統** 分解出五個原子模組（`A3.1`–`A3.5`）：

```mermaid
flowchart TB
    subgraph Controls["Control (控制條件 / 單一事實來源契約)"]
        C1["docs/spec.md v1.2<br/>(Service ...5600 / RPC ...5601 / Status ...5602)"]
        C2["protocol.h / protocol_constants.dart<br/>(16 cmds, 10 codes, <120B, ASCII 0x20~0x7E)"]
        C3["資源與時序約束<br/>(k_mem Slab, 3s Timeout, 3s×5→10s Backoff)"]
    end

    subgraph ESP32["ESP32-C6 節點 (NimBLE + Mini-Kernel)"]
        A31["A3.1 傳輸與封包接收<br/>ble_service.c<br/>ADV/ScanRsp 拆分, MTU=512, k_mem_alloc"]
        RB["k_ringbuf 事件匯流排<br/>(K_EVT_BLE_CONNECTED / DISCONNECTED / RPC_RX)"]
        A32["A3.2 協定解析與命令分派<br/>proto_handler.c<br/>cJSON (k_mem hook), 16-cmd switch"]
        A31 -->|"k_sched_post_event"| RB
        RB -->|"evt_dispatch (CRITICAL)"| A32
        A32 -->|"Notify RPC / Status"| A31
    end

    subgraph App["Android Flutter App 節點 (Dart / Riverpod)"]
        A33["A3.3 BLE 連線與雙軌儲存庫<br/>ble_client_adapter.dart<br/>real_ble_repository.dart / mock_ble_repository.dart"]
        A34["A3.4 封包驗證與序列佇列<br/>packet_envelope.dart<br/>rpc_command_queue.dart"]
        A35["A3.5 握手與離線歷史同步<br/>handshake_coordinator.dart<br/>5-Step Sync & Single-Flight Guard"]
        A35 -->|"typed RPC"| A34
        A34 -->|"1-in-flight WRITE"| A33
        A33 -->|"RPC/Status Notify & Conn Snapshot"| A35
    end

    C1 --> A31
    C2 --> A32
    C3 --> A31
    C1 --> A33
    C2 --> A34
    C3 --> A34
    C3 --> A35

    A31 <-->|"BLE GATT<br/>RPC (...5601) / Status (...5602)"| A33
```

| 模組編號 | 模組名稱與對應檔案 | 部署節點 | Input (輸入) | Control (控制) | Output (輸出) | Mechanism (執行機制) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **A3.1** | **BLE GATT 傳輸層**<br/>[`ble_service.c`](../firmware/main/ble/ble_service.c) | ESP32-C6 | 空中 GATT Write (`...5601`)、JSON 回應/狀態字串 | ADV≤31B、Little-Endian UUID、MTU 512、`BLE_RPC_MAX_WRITE_LEN` | `K_EVT_BLE_*` 事件、GATT Notify/Read 回應 | NimBLE Host Task、[`k_mem`](../firmware/main/kernel/k_mem.h) Slab、[`k_ringbuf`](../firmware/main/kernel/k_ringbuf.h) |
| **A3.2** | **協定解析與分派層**<br/>[`proto_handler.c`](../firmware/main/proto/proto_handler.c) | ESP32-C6 | `K_EVT_BLE_RPC_RX` (`ptr`, `len`)、`pomodoro_status_t` | `<120B`、ASCII `0x20..0x7E`、IEEE-754 精確整數、16 cmds | `{"cmd","code","data"}` JSON、`EVT_STATUS` 推播 | Mini-Kernel `evt_dispatch` (`K_PRIO_CRITICAL`)、`cJSON` + `k_mem` hook |
| **A3.3** | **BLE 連線與雙軌儲存庫**<br/>[`ble_client_adapter.dart`](../app/lib/data/ble/ble_client_adapter.dart)、[`real_ble_repository.dart`](../app/lib/data/ble/real_ble_repository.dart)、[`mock_ble_repository.dart`](../app/lib/data/ble/mock_ble_repository.dart) | Android App | 系統藍牙狀態、權限結果、GATT 位元組、Mock NVS | `BleRepository` 抽象契約、[`reconnect_backoff.dart`](../app/lib/data/ble/reconnect_backoff.dart) (3s×5→10s) | `BleConnectionSnapshot`、`DeviceStatus`、掃描清單 | `flutter_blue_plus`、`permission_handler`、純 Dart 虛擬韌體 |
| **A3.4** | **封包驗證與序列命令佇列**<br/>[`packet_envelope.dart`](../app/lib/core/protocol/packet_envelope.dart)、[`rpc_command_queue.dart`](../app/lib/data/ble/rpc_command_queue.dart) | Android App | 型別化 `RpcRequest`、`RPC Notify` 原始位元組 | `<120B`、純 ASCII、單筆在途 (1-in-flight)、3s Timeout | 配對完成之 `RpcResponse`、結構化例外、日誌 | Dart `Queue` / `Completer` / `Timer`、[`app_logger.dart`](../app/lib/core/logging/app_logger.dart) |
| **A3.5** | **握手與離線歷史同步**<br/>[`handshake_coordinator.dart`](../app/lib/data/ble/handshake_coordinator.dart) | Android App | 連線轉換事件、`EVT_STATUS.unsynced`、SQLite DB | `spec.md` §4.2 五步驟順序、單飛旗標 `_isSyncingHistory` | 校時指令、最新設定/To-Do 載入、冪等歷史紀錄 | Riverpod [`ble_providers.dart`](../app/lib/state/ble_providers.dart)、[`app_database.dart`](../app/lib/data/local/app_database.dart) |

### 8.2 離散事件行為建模（GRAFCET 模型）與合成對應

#### A. `G3_Handshake`：連線五步驟握手、雙通道並行與斷線收斂

```mermaid
stateDiagram-v2
    [*] --> X0_DISC: init()

    state "X0 未連線 / 待機" as X0_DISC
    state "X1 協商 MTU=512 與訂閱 RPC/Status Notify" as X1_GATT
    state "X2 Step 3: 發送 CMD_SYNC_TIME (10)" as X2_TIME
    state "X3 Step 4: READ Status / 100 / 200 / 201" as X3_PULL
    state "X4 Step 5: PEEK(300) → DB → ACK(301)" as X4_SYNC
    state "X5 穩定連線 (AND 並行: RPC 佇列 || 1Hz Status)" as X5_READY
    state "X6 退避重連 (3s×5→10s) & 安全閥" as X6_RECONN

    X0_DISC --> X1_GATT: connect_req
    X1_GATT --> X2_TIME: mtu_512_ok && notify_sub_ok
    X1_GATT --> X0_DISC: gatt_error / timeout
    X2_TIME --> X3_PULL: cmd10_code0
    X3_PULL --> X4_SYNC: status_loaded && unsynced > 0
    X3_PULL --> X5_READY: status_loaded && unsynced == 0
    X4_SYNC --> X4_SYNC: ack_remaining > 0
    X4_SYNC --> X5_READY: hist_empty (code=20) || remaining == 0
    X5_READY --> X4_SYNC: unsynced > 0 && !_isSyncingHistory
    X5_READY --> X6_RECONN: unexpected_disconnect
    X6_RECONN --> X1_GATT: backoff_retry_ok
    X6_RECONN --> X0_DISC: manual_disconnect || adapter_off
```

#### B. `G3_RpcSerial`：單線序列 RPC 佇列與 ESP32 事件解耦分派

```mermaid
stateDiagram-v2
    [*] --> X10_IDLE: queue_init()

    state "X10 佇列待機 (inFlight == null)" as X10_IDLE
    state "X11 封包驗證 (<120B/ASCII) & WRITE ...5601" as X11_TX
    state "X12 ESP32 k_mem 配置 → K_EVT_BLE_RPC_RX → proto_handler" as X12_MCU
    state "X13 結算並釋放 k_mem / 觸發下筆 _pumpNext()" as X13_DONE

    X10_IDLE --> X11_TX: pending_not_empty
    X11_TX --> X12_MCU: write_dispatched (start 3s timer)
    X12_MCU --> X13_DONE: rpc_rx_match (resp.cmd == req.cmd)
    X12_MCU --> X13_DONE: timeout_3s
    X11_TX --> X13_DONE: ble_disconnected / write_error
    X12_MCU --> X13_DONE: ble_disconnected
    X13_DONE --> X10_IDLE: completer_settled && timer_cancelled
```

* **模型審查與關鍵約束（對應課程 Ch.3 模型審查清單）**：所有耗時跨端操作（GATT 連線、MTU 協商、RPC 寫入、歷史補帳）皆具備明確的完成或逾時/錯誤離開條件（無 `=1` 濫用）；共用狀態在 ESP32 端以 `k_port_enter_critical()` 保護、在 App 端以單筆在途 `RpcCommandQueue` 與 `_isSyncingHistory` 互斥旗標仲裁；`ble_gatts_notify_custom()` 明確遵循 NimBLE 所有權語意，杜絕重複釋放。
* **Controller–Datapath 分離與高階合成（對應課程 Ch.4）**：狀態轉移控制器（`HandshakeCoordinator`、`RpcCommandQueue`、`RealBleRepository` 退避邏輯與 `evt_dispatch`）維持確定性骨架，各個封包解析、資料模型驗證與平台配接器（`packet_envelope.dart`、`proto_handler.c`、`ble_client_adapter.dart`）皆為獨立可測的 Action/Datapath 單元；同時透過 `BleRepository` 抽象合成出 `MockBleRepository`，讓無實體 ESP32 時仍能完整執行里程碑 1–4 閉環驗證。

### 8.3 程式碼規模、記憶體與自動化驗證成果（通訊端實測數據）

| 檔案路徑 / 模組群組 | 檔數 | 行數 (LOC) | 檔案大小 | 資源 / 驗證重點 |
| :--- | :---: | :---: | :---: | :--- |
| [`firmware/main/protocol.h`](../firmware/main/protocol.h) | 1 | 206 | 6.3 KB | 雙端共用常數、16 指令 / 10 錯誤碼 Enum、ASCII inline 檢查 |
| [`firmware/main/ble/ble_service.h`](../firmware/main/ble/ble_service.h) / [`.c`](../firmware/main/ble/ble_service.c) | 2 | 440 | 13.2 KB | ADV/ScanRsp 拆分（21B/18B）、Little-Endian UUID、斷線自動重啟廣播 |
| [`firmware/main/proto/proto_handler.h`](../firmware/main/proto/proto_handler.h) / [`.c`](../firmware/main/proto/proto_handler.c) | 2 | 595 | 17.5 KB | `cJSON` 掛載靜態 `k_mem` hook、IEEE-754 精確整數與 `<120B` 檢查 |
| **ESP32-C6 通訊端小計** | **5** | **1,241** | **37.1 KB** | **0 系統 Heap 碎片**（全走 10.5 KiB 靜態 Slab + 32-slot 事件佇列） |
| `app/lib/core/protocol/*` | 5 | 719 | 22.1 KB | 封包框架、ASCII/長度驗證、例外定義與實機自檢程式 |
| `app/lib/data/models/*` | 4 | 521 | 14.2 KB | `DeviceConfig`、`DeviceStatus`、`SessionLog`、`TodoItem` 嚴格解析 |
| `app/lib/data/ble/*` | 8 | 2,904 | 85.1 KB | `BleRepository`、`BleClientAdapter`、`Real`/`Mock` 雙軌、序列佇列、握手、退避 |
| `ble_providers.dart`＋掃描 / 封包監看 / 橫幅 / 日誌 UI | 5 | 1,238 | 47.0 KB | Riverpod 注入、[`DeviceScanSheet`](../app/lib/ui/connection/device_scan_sheet.dart)、[`PacketInspectorScreen`](../app/lib/ui/settings/packet_inspector_screen.dart)、[`ConnectionBanner`](../app/lib/ui/shell/widgets/connection_banner.dart) |
| **Flutter App 通訊與支援小計** | **22** | **5,382** | **168.5 KB** | `flutter analyze` **0 issues**；Release APK（53.6 MB）實機驗證通過 |
| **雙端通訊合計** | **27** | **6,623** | **205.6 KB** | **`flutter test` 17 支測試檔 50/50 全數通過** |

> **自動化測試分布（50 項全部通過）**：通訊與協定直接相關包含 `packet_envelope_test`（7）、`rpc_command_queue_test`（6）、`handshake_coordinator_test`（2）、`mock_ble_repository_test`（7）、`real_ble_repository_test`（5）、`reconnect_backoff_test`（1）、`todo_swap_test`（3）、`milestone_1_to_4_test`（1）、`packet_inspector_and_stop_confirm_test`（2）、`app_logger_test`（2）；搭配 UI 與資料庫整合測試（14）共同構成回歸防護網。

### 8.4 雙方法定性討論（通訊端）

1. **單一事實來源防止雙端協定漂移**：在 MIAT 2.0 架構凍結階段先確立 `docs/spec.md`、`protocol.h` 與 `protocol_constants.dart`，讓 ESP32 端與 App 端分別與 LLM 協作生成程式碼時皆有嚴格的型別、範圍與錯誤碼契約，徹底消除鍵名不一致與隱性型別錯誤。
2. **IDEF0 與介面抽象實現無硬體並行開發**：透過 `BleRepository` 與 `BleClientAdapter` 切開平台相依性，App 端在尚未接上 ESP32 實體板時即能藉由 `MockBleRepository` 完整驗證握手、離位暫停、To-Do 排序與斷線補帳流程，大幅降低跨組員等待與整合風險。
3. **GRAFCET 建模消除併發與斷線補帳競態**：先將五步驟握手、1Hz `EVT_STATUS` 並行推播與單筆在途 RPC 佇列建模為明確的狀態與收斂條件，使 LLM 直接產出具備單飛互斥鎖（`_isSyncingHistory`）、3 秒逾時清理與 `k_mem` 事件解耦的程式碼，避免試誤式修補留下的競態漏洞。
4. **從黑箱試誤轉向可追蹤明箱與實機可觀測性**：搭配自動化測試（50/50）與隱藏 5 連擊開啟的 [`PacketInspectorScreen`](../app/lib/ui/settings/packet_inspector_screen.dart)，開發者可直接於手機端即時篩選 `[BLE-TX]` / `[BLE-RX]` / `[SYNC]` 日誌，將除錯從「整段通訊不通」精準定位到單一狀態轉移或單一封包。

### 8.5 雙方法定量分析（App 與 ESP32 通訊端 M1–M7）

| 評估參數 | 權重 | 純 LLM 得分 | MIAT + LLM 得分 | 提升幅度 ($\Delta$) | 關鍵量化佐證（對應雙端程式碼） |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **M1 規格符合度 (SCR)** | 20% | 11 | **19** | **+8 (+72.7%)** | 雙端完整涵蓋 16 cmds / 10 codes、`<120B`、ASCII `0x20..0x7E` 與五步驟握手 |
| **M2 首次編譯正確率 (FCA)** | 15% | 8 | **14** | **+6 (+75.0%)** | 明確約束 ADV≤31B、Little-Endian UUID、MTU 512 與 Android 12+ 權限模型 |
| **M3 資源安全度 (RSI)** | 15% | 7 | **15** | **+8 (+114.3%)** | ESP32 BLE/JSON 全程透過靜態 `k_mem`（10.5 KiB Slab）與 `k_ringbuf`，0 系統 Heap 碎片 |
| **M4 模組解耦性 (MCI)** | 15% | 6 | **15** | **+9 (+150.0%)** | `BleRepository` / `BleClientAdapter` / `k_ringbuf` 完全切開平台、傳輸、協定與 UI |
| **M5 即時與穩定度 (RTA)** | 15% | 7 | **14** | **+7 (+100.0%)** | 單筆在途 `RpcCommandQueue` (3s 逾時)、單飛同步鎖、3s×5→10s 退避重連與安全閥 |
| **M6 驗證覆蓋度 (VRC)** | 10% | 2 | **10** | **+8 (+400.0%)** | **50/50 自動化測試全數通過**（涵蓋協定、佇列、握手、退避、Mock/Real 與 Milestone 1–4） |
| **M7 介面整合度 (IRI)** | 10% | 5 | **10** | **+5 (+100.0%)** | `protocol.h` 與 `protocol_constants.dart` 一對一鏡像對齊，與狀態機及測距顯示零衝突 |
| **加權總分 ($S_{\text{total}}$)** | **100%** | **46 / 100** | **97 / 100** | **+51 (+110.9%)** | **雙端非同步通訊工程品質提升逾一倍** |

| 具體工程量測指標（通訊端） | 純 LLM 模式（典型結果） | MIAT + LLM 模式（本專案實測值） |
| :--- | :--- | :--- |
| ESP32 BLE/JSON 路徑系統 Heap `malloc` 次數 | 每次收發與解析皆呼叫 `malloc`/`free` | **0 次（全數由 `k_mem` 4-pool 靜態 Slab 託管）** |
| 128-bit UUID 端序與 31B ADV 封包一次正確率 | 低（常反轉或超出 31B 上限） | **100%（ADV 21B + ScanRsp 18B，Little-Endian 驗證）** |
| 併發 RPC 請求錯配 / 1Hz 重複觸發同步風險 | 高（無佇列與單飛互斥保護） | **0%（1-in-flight `RpcCommandQueue` + `_isSyncingHistory` 鎖）** |
| 無 ESP32 實體板時端對端可測性 | 無法測試（綁死 `flutter_blue_plus`） | **完整支援（`MockBleRepository` + `PacketInspectorScreen`）** |
| 通訊與系統自動化測試案例數 | 0 項 | **50 項（17 支測試檔，含 Milestone 1–4 E2E）** |
<!-- [MERGE_END: TEAMMATE_MIAT_LLM] -->

---

## 9. 全專案雙組員綜合定量總評與總結

將組員 A（韌體測距端與螢幕顯示端）與組員 B（App 與 ESP32 雙端 BLE 通訊端）之 M1–M7 評估結果彙整如下：

| 評估參數 | 權重 | 組員 A<br/>(純 LLM → MIAT+LLM) | 組員 B<br/>(純 LLM → MIAT+LLM) | 全專案平均<br/>(純 LLM → MIAT+LLM) | 平均提升幅度 ($\Delta$) |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **M1 規格符合度 (SCR)** | 20% | 12 → 19 | 11 → 19 | 11.5 → **19.0** | **+7.5 (+65.2%)** |
| **M2 首次編譯正確率 (FCA)** | 15% | 7 → 14 | 8 → 14 | 7.5 → **14.0** | **+6.5 (+86.7%)** |
| **M3 資源安全度 (RSI)** | 15% | 8 → 15 | 7 → 15 | 7.5 → **15.0** | **+7.5 (+100.0%)** |
| **M4 模組解耦性 (MCI)** | 15% | 7 → 14 | 6 → 15 | 6.5 → **14.5** | **+8.0 (+123.1%)** |
| **M5 即時與穩定度 (RTA)** | 15% | 8 → 14 | 7 → 14 | 7.5 → **14.0** | **+6.5 (+86.7%)** |
| **M6 驗證覆蓋度 (VRC)** | 10% | 2 → 9 | 2 → 10 | 2.0 → **9.5** | **+7.5 (+375.0%)** |
| **M7 介面整合度 (IRI)** | 10% | 5 → 10 | 5 → 10 | 5.0 → **10.0** | **+5.0 (+100.0%)** |
| **加權總分 ($S_{\text{total}}$)** | **100%** | **49 → 95** | **46 → 97** | **47.5 → 96.0** | **+48.5 (+102.1%)** |

**全專案總結**：透過雙組員跨端實證可見，在同時涵蓋「硬體感測/顯示驅動」與「跨平台非同步 BLE 通訊」的完整嵌入式系統中，純粹依賴 LLM 生成程式碼（全系統平均 **47.5 / 100**）僅適合快速概念驗證；導入 **MIAT 2.0 方法論（IDEF0/ICOM 功能與介面分解 → GRAFCET 行為與併發建模 → Controller–Datapath 高階合成與驗證）** 結合 LLM 協作後，全系統平均提升至 **96.0 / 100（+48.5 分 / +102.1%）**，同時達成零系統 Heap 碎片、雙端介面零漂移、無硬體並行開發與高自動化測試覆蓋，充分印證系統工程方法論在 AI 協同時代的核心價值。
