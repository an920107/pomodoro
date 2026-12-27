# 報告一：純粹使用 LLM 生成專案開發報告（智慧無觸控番茄鐘）

> **專案名稱**：Smart Pomodoro 智慧無觸控番茄鐘（ESP32-C6 韌體 + Flutter App）  
> **開發模式**：純粹使用大型語言模型（Pure LLM / Prompt-Driven Generation）  
> **本份文件負責範圍**：**全系統雙組員完整合併版** — 韌體測距與顯示子系統（VL53 ToF 測距、OLED 雙模式顯示）＋ **App 與 ESP32 雙端 BLE 通訊子系統**（NimBLE GATT Server、JSON 協定分派、Flutter BLE 驅動、序列命令佇列與五步驟握手同步）  
> **協作分工說明**：本組為兩人合作，第 2–5 節為組員 A 負責之「韌體測距端與螢幕顯示端」；第 6 節為組員 B 負責之「App 與 ESP32 雙端 BLE 通訊端」；第 7 節為全專案純 LLM 模式整合總評。

---

## 1. 專案背景與分工概述

本專案目標為開發一套具備離線運作能力之「智慧無觸控番茄鐘（Smart Pomodoro）」，硬體核心採用 **ESP32-C6（ESP-IDF v5.4.5）**，透過 Time-of-Flight（ToF）距離感測器自動偵測使用者是否離開座位並觸發專注暫停/恢復，同時透過 128×64 單色 OLED 螢幕顯示倒數計時與待辦事項清單。

| 團隊成員分工 | 負責子系統 | 對應專案模組 |
| :--- | :--- | :--- |
| **組員 A** | **韌體測距端** | `sensor_vl53.h/.c`、`presence_detector.h/.c` |
| **組員 A** | **螢幕顯示端** | `display_oled.h/.c`、`font5x7.h`、`ui_renderer.h/.c` |
| **組員 B** | **App 與 ESP32 雙端 BLE 通訊端** | `firmware/main/protocol.h`、`ble_service.h/.c`、`proto_handler.h/.c`、`app/lib/core/protocol/*`、`app/lib/data/ble/*`、`app/lib/data/models/*`、`app/lib/state/ble_providers.dart` |

---

## 2. 純 LLM 開發流程與 Prompt 互動模式

在「純粹使用 LLM 生成專案」的開發模式下，開發者**不先進行正式的階層式功能分解（IDEF0）或離散事件行為建模（GRAFCET）**，而是直接以自然語言描述功能需求，要求 LLM 直接產出 ESP32-C6 的 C 語言程式碼，並透過「生成 → 編譯/實測報錯 → 貼回錯誤訊息修正」的試誤循環（Trial-and-Error Loop）推進專案。

### 2.1 典型開發流程

```mermaid
flowchart LR
    A["自然語言需求描述<br/>(Ad-hoc Prompt)"] --> B["LLM 直接生成完整 C 檔<br/>(驅動 + 邏輯混合)"]
    B --> C["編譯 / 硬體實測"]
    C -->|"API 版本錯誤 / 閃爍 / 誤觸"| D["貼回錯誤或現象<br/>要求 LLM 局部修補"]
    D --> B
    C -->|"功能勉強可運作"| E["人工整合至 main.c"]
```

### 2.2 韌體測距端：純 LLM 生成歷程與典型問題

當直接要求 LLM「寫一個 ESP32-C6 的 VL53L0X/VL53L1X 測距程式，離開座位 80cm 超過 5 秒就暫停番茄鐘」時，純 LLM 生成階段出現以下典型現象：

1. **ESP-IDF API 版本幻覺與過時呼叫**：
   * LLM 經常混用舊版 ESP-IDF v4 的 `driver/i2c.h`（`i2c_param_config`、`i2c_master_cmd_begin`）與新版 ESP-IDF v5.4.5 的 `driver/i2c_master.h`（`i2c_new_master_bus`、`i2c_master_transmit_receive`），導致首次編譯即出現標頭檔棄用警告或型別不符。
2. **單一型號寫死與暫存器位址混淆**：
   * VL53L0X 使用 **8-bit 暫存器定址**（Model ID 位於 `0xC0 = 0xEE`，有效狀態碼為 `11`），而 VL53L1X 使用 **16-bit 暫存器定址**（Model ID 位於 `0x010F = 0xEA, 0xCC`，有效狀態碼為 `9`）。
   * 純 LLM 在未經模組隔離的情況下，容易將兩者的暫存器長度與初始化序列混寫，或在超出量測範圍（Out-of-Range）時直接回傳 `0 cm`，反而被誤判為「距離極近（使用者在座位上）」。
3. **阻塞式輪詢（Blocking Polling）與 FreeRTOS 耦合**：
   * 純 LLM 預設使用 `while (!data_ready) vTaskDelay(...)` 阻塞等待量測完成，並直接呼叫 FreeRTOS API，無法直接融入本專案的自製協同式排程器（Mini-Kernel `k_sched`），若感測器拔除或 I2C NACK，容易拖垮整個排程週期。
4. **邊界抖動與缺乏防誤觸狀態機**：
   * 初版純 LLM 生成程式多以單次讀值 `if (cm > 80)` 或簡易移動平均判斷離位，實測時遇到單次雷射反射異常尖峰（Spike，例如 `250 cm`）或在 `80 cm` 邊界微幅移動時，極易反覆觸發離位/回座事件；且常遺漏「離位寬限期（5 秒）」與「回座確認期（2 秒）」的不對稱計數器重置邏輯。

### 2.3 螢幕顯示端：純 LLM 生成歷程與典型問題

當直接要求 LLM「寫一個 ESP32-C6 驅動 SSD1309 SPI OLED 的程式，顯示番茄鐘倒數大字體和 To-Do 清單」時，純 LLM 生成階段出現以下典型問題：

1. **第三方函式庫依賴幻覺**：
   * LLM 傾向呼叫 Arduino 的 `Adafruit_SSD1306`、`U8g2` 或不存在的 ESP-IDF 內建字型元件，而非針對無外部相依的純 C 靜態 Framebuffer 實作。
2. **動態記憶體配置與 DMA 緩衝區風險**：
   * 純 LLM 常在 `init()` 或繪圖函式中使用 `malloc(1024)` 配置 Framebuffer，或直接將區域變數（Stack Buffer）送入 SPI DMA 傳輸，違反嵌入式系統「零 Heap 碎片化」與 `DMA_ATTR` 對齊原則。
3. **字型與文字截斷邊界漏洞**：
   * 在 128×64 畫素限制下，純 LLM 生成的倒數畫面常未考慮三位數分鐘（如 `120:00`，對應規格上限 `PROTO_FOCUS_MIN_MAX = 120`）導致字元超出 `x >= 128` 截斷；To-Do 標題若未做 ASCII 範圍檢查（`0x20`~`0x7E`）與長度裁切，易導致陣列越界讀取。
4. **過度重繪與狀態耦合**：
   * 純 LLM 常在 200ms 週期迴圈中無條件清除並全畫面刷寫（Flush）8 個 Page（1024 bytes）至 SPI/I2C，造成不必要的匯流排佔用與畫面微閃，且將 OLED 繪圖與按鈕/BLE 狀態直接寫死在單一檔案中，導致與組員的通訊介面難以對齊。

---

## 3. 韌體測距端與螢幕顯示端功能檢視（純 LLM 基準分析）

為與「MIAT 方法論 + LLM 協作」進行公平比較，以下列出本專案最終規格（[`docs/spec.md`](../docs/spec.md) v1.2）對我方負責模組的核心要求，以及純 LLM 模式在無架構約束下的達成痛點：

| 子系統 | 核心功能需求（依據 `docs/spec.md` v1.2） | 純 LLM 生成常見缺漏 |
| :--- | :--- | :--- |
| **測距硬體驅動** | I2C 自動偵測 VL53L0X / VL53L1X、非阻塞讀取、無硬體時自動降級 | 寫死單一型號、阻塞等待、無 I2C Bus 掃描診斷 |
| **離位防誤觸演算法** | 5 點中位數濾波 + ±5 cm 遲滯區間 + 可調離位寬限（預設 5s）+ 2s 回座確認 | 僅用單次讀值或平均濾波、邊界震盪、計數器未正確歸零 |
| **OLED 硬體驅動** | 支援 SSD1309 (4-wire SPI) / SSD1306 (I2C) 條件編譯、靜態 1024B Framebuffer | 依賴外部套件、使用 `malloc`、SPI/I2C 切換需大幅重寫 |
| **UI 雙模式渲染** | 倒數模式（含進度條、狀態/靜音/BLE 徽章）與 To-Do 模式（每頁 4 筆、4 秒自動翻頁、綁定項反白） | 缺乏 Dirty-Flag 節流、3 位數分鐘爆版、未區分綁定項目高亮 |
| **可驗證性** | 內建無硬體開機自測（Self-Test）驗證邊界條件 | 幾乎不主動產出自測案例，需人工反覆上機實測 |

---

## 4. 純 LLM 模式之定性觀察（本負責部分）

1. **初期產出速度極快，但後期整合成本劇增**：
   * 在單檔、獨立功能（例如「單獨點亮 OLED」或「單獨讀出一個距離值」）的原型驗證階段，純 LLM 可在數分鐘內產出可執行範例。
   * 然而一旦需要整合進 6 狀態機（`IDLE` / `FOCUS_RUNNING` / `FOCUS_PAUSED_USER` / `FOCUS_PAUSED_AWAY` / `BREAK_RUNNING` / `BREAK_PAUSED_USER`）與 Mini-Kernel 協同排程時，由於前期缺乏統一介面與資料流設計，跨模組變數耦合嚴重，修改一處往往引發另一處非預期行為。
2. **隱性非功能需求（Non-Functional Requirements）容易被忽略**：
   * 嵌入式系統重視的「零動態配置」、「I2C/SPI 超時保護（15ms Timeout）」、「Out-of-Range 映射為 `PROTO_AWAY_CM_MAX`（300 cm）」、「Dirty-Flag 降低匯流排負擔」等工程細節，在純 LLM 模式下除非開發者逐條反覆提示，否則幾乎不會自動具備。
3. **雙人團隊協作介面容易漂移**：
   * 在未先鎖定規格與模組邊界前，韌體測距/顯示端與組員的 BLE/App 端對於 `away_cm`、`away_grace`、`todo_id` 與錯誤碼的定義容易各自表述，造成聯調階段返工。

---

## 5. 定量評估基準（純 LLM 模式 — AI 定義評估參數）

> **說明**：為使「報告一（純 LLM）」與「報告二（MIAT + LLM）」具備一致的量化比較基礎，本專案使用 AI 定義 7 項嵌入式軟韌體工程評估參數（總分 100 分），針對本負責範圍（韌體測距端與螢幕顯示端）進行基準評分；完整雙方法對照分析與總結見 [report/miat_llm_report.md](./miat_llm_report.md)。

| 評估參數代號 | 參數名稱 | 權重 | 純 LLM 模式評分（測距 + 顯示） | 評分依據與觀測事實 |
| :--- | :--- | :---: | :---: | :--- |
| **M1** | **規格符合度（Spec Compliance Rate, SCR）** | 20% | **12 / 20** | 基礎測距與顯示可達成，但常漏掉 ±5 cm 遲滯、2s 回座確認、3 位數分鐘排版與純 ASCII 邊界防護 |
| **M2** | **首次編譯與 API 正確率（First-Compile Accuracy, FCA）** | 15% | **7 / 15** | 易混用 ESP-IDF v4/v5 I2C/SPI API 或假設外部繪圖函式庫，平均需 3–5 輪錯誤貼回修正 |
| **M3** | **嵌入式資源安全度（Resource Safety Index, RSI）** | 15% | **8 / 15** | 傾向使用 `malloc`、區域變數直傳 DMA、缺乏 I2C 超時保護與阻塞式 `delay` |
| **M4** | **模組解耦與可維護性（Modularity & Coupling, MCI）** | 15% | **7 / 15** | 驅動層與應用邏輯常混寫於單一檔案，更換感測器（L0X/L1X）或螢幕（SSD1309/SSD1306）修改成本高 |
| **M5** | **即時性與防誤觸穩定度（Real-Time & Anti-Glitch, RTA）** | 15% | **8 / 15** | 欠缺非阻塞狀態機與不對稱寬限計數器，感測雜訊易造成誤判、畫面無 Dirty-Flag 造成多餘刷屏 |
| **M6** | **自動化驗證覆蓋度（Verification Coverage, VRC）** | 10% | **2 / 10** | 純 LLM 預設不產出確定性單元/開機自測（Self-Test），邊界條件仰賴人工手測 |
| **M7** | **跨組員介面整合度（Integration Readiness, IRI）** | 10% | **5 / 10** | 與組員 BLE/App 端共用之狀態與設定欄位易不一致，聯調需多次修正介面 |
| **總計** | **加權綜合得分（Weighted Total Score）** | **100%** | **49 / 100** | 適合快速 PoC 原型，但不適合直接交付高可靠度嵌入式系統 |

---

## 6. App 與 ESP32 雙端 BLE 通訊端（純 LLM 開發報告）

<!-- [MERGE_START: TEAMMATE_PURE_LLM] -->
### 6.1 純 LLM 跨端通訊開發流程與典型問題

在「純粹使用 LLM 生成」模式下，開發者未事先建立 **IDEF0 介面邊界與 ICOM 契約**，也未針對非同步 BLE 握手與 RPC 併發進行 **GRAFCET 行為建模**，而是分別以自然語言要求 LLM 產生 ESP32-C6 NimBLE Server 程式碼與 Flutter `flutter_blue_plus` 客戶端程式。此種 Ad-hoc 試誤開發在雙端聯調時暴露以下典型問題：

#### A. ESP32-C6 BLE 與 JSON 協定端（`ble_service.c`、`proto_handler.c`）

1. **BLE 廣播封包（ADV）超過 31-byte 上限**：
   * LLM 常將 `Flags (3B)`、`128-bit Service UUID (18B)` 與完整裝置名稱 `"SmartPomodoro" (15B)` 同時塞進 Primary Advertising Payload（合計 36B > 31B），導致 `ble_gap_adv_set_fields()` 回傳錯誤，未依 BLE 規範將裝置名稱拆分至 Scan Response Data。
2. **128-bit UUID 大小端序（Endianness）反轉**：
   * NimBLE 的 `BLE_UUID128_INIT(...)` 採用 **Little-Endian** 位元組排列，但純 LLM 常直接依字串 `"a0b1c2d3-...-def012345600"` 由左至右填入 Big-Endian 陣列，造成手機端 `flutter_blue_plus` 掃描時無法匹配服務 UUID `...5600`。
3. **NimBLE Callback 阻塞與記憶體釋放風險**：
   * 純 LLM 習慣直接在 `gatt_chr_access_cb()` 內執行 `malloc`、解析 JSON、甚至寫入 NVS，違反本專案 Mini-Kernel「零系統 Heap 碎片」與「單線協同執行」架構；此外，呼叫 `ble_gatts_notify_custom()` 後若誤以為失敗時仍需手動釋放 `os_mbuf`，會觸發 Double-Free 崩潰（NimBLE 無論成敗皆會接管並釋放 `om`）。
4. **斷線未重啟廣播與 JSON 邊界校驗缺漏**：
   * LLM 常遺漏在 `BLE_GAP_EVENT_DISCONNECT` 事件內重新呼叫 `ble_start_advertising()`，導致手機一旦離開範圍斷線就再也連不回來；且未嚴格攔截 `>= 120 B` 封包、非純 ASCII 字元（`0x20`–`0x7E`）與浮點數偽裝整數的 JSON 輸入。

#### B. Flutter App BLE 與跨端同步端（`real_ble_repository.dart`、`rpc_command_queue.dart`、`handshake_coordinator.dart`、`ble_client_adapter.dart`）

1. **併發寫入與雙通道競態（Race Condition）**：
   * 純 LLM 生成的 Flutter BLE 服務多半在 UI 按鈕或初始化函式中直接呼叫 `write()`，缺乏單筆在途（In-Flight）的序列命令佇列；一旦握手階段連續發送 `CMD_SYNC_TIME (10)`、`CMD_CFG_GET (100)`、`CMD_TODO_GET_LEN (200)` 與迴圈 `CMD_TODO_GET (201)`，極易出現 GATT Busy 失敗，或回應封包與每秒 `EVT_STATUS` 推播混淆錯配。
2. **Android BLE 平台細節遺漏**：
   * 未於連線後主動呼叫 `device.requestMtu(512)`，導致 Android 停留在預設 23B ATT MTU（可用 payload 僅 20B），JSON 封包遭截斷無法解析；也常混淆 Android 12+ 權限（`BLUETOOTH_SCAN` / `BLUETOOTH_CONNECT`）與 Android ≤ 11 舊版位置權限回退邏輯。
3. **斷線重連、離線補帳重複觸發與安全閥缺漏**：
   * 欠缺階梯式退避重連（前 5 次每 3 秒、第 6 次起每 10 秒）而以固定高頻重連耗電；當 ESP32 透過 1Hz `EVT_STATUS` 持續攜帶 `unsynced > 0` 時，若無單飛互斥鎖（Re-entrancy Guard），會同時開啟多條 `CMD_HIST_PEEK` / `CMD_HIST_ACK` 迴圈；且斷線時常忘記啟動 `(rem + 2)s` 安全閥，導致專注勿擾與 App 鎖定無法自動釋放。
4. **強耦合實機平台導致無法無硬體開發**：
   * 純 LLM 傾向讓 Widget 直接依賴 `flutter_blue_plus` 單例，未抽象出 `BleRepository` 與 `BleClientAdapter` 邊界；在沒有 ESP32 開發板時完全無法測試狀態機、To-Do 排序與離線補帳。同時，若兩端各自以自然語言向 LLM 生成封包欄位，極易出現鍵名漂移（例如 `todo_id` vs `todoId`、`dur` vs `duration`、`res` vs `result`）。

### 6.2 跨端通訊功能檢視（純 LLM 基準分析）

對照本專案最終規格書 [`docs/spec.md`](../docs/spec.md)（v1.2）對雙端通訊模組的核心要求，純 LLM 生成在無架構約束下的常見缺漏如下：

| 通訊子模組 | 核心功能需求（依據 `docs/spec.md` v1.2） | 純 LLM 生成常見缺漏 |
| :--- | :--- | :--- |
| **GATT 雙通道與廣播** | Service `...5600`、獨立 `RPC (...5601)` / `Status (...5602)`、ADV≤31B、Android `requestMtu(512)` | ADV 超長、UUID 端序顛倒、合併單一特徵導致 1Hz 推播干擾 RPC、忘記協商 MTU |
| **統一 JSON 協定層** | `{"cmd","data"}` / `{"cmd","code","data"}`、16 指令與 10 錯誤碼、`< 120B`、純 ASCII `0x20..0x7E` | 雙端欄位命名與型別不一致、缺長度與 ASCII 驗證、未檢查 IEEE-754 精確整數 |
| **單線序列 RPC 佇列** | 一次僅一筆在途 `WRITE`，依 `cmd` 1-to-1 配對 `Notify`，3 秒逾時與斷線統一清除 | 並發寫入觸發 GATT Busy、逾時未清理 Timer/Completer、錯配或殘留舊回應 |
| **五步驟握手與離線補帳** | MTU→訂閱→`cmd:10`→`READ Status`/`100`/`200`/`201`→`300`/`301` 冪等入庫 | 順序錯亂、1Hz `unsynced > 0` 重複開同步迴圈、未先落盤 DB 就 ACK 造成資料遺失 |
| **斷線復原與無硬體測試** | 斷線重啟廣播、3s×5→10s 退避重連、`BleRepository` 抽象與 `MockBleRepository`、即時封包監看 | 斷線後停擺不再廣播、UI 綁死實機套件、無 Mock 與 `PacketInspector` 除錯工具 |

### 6.3 純 LLM 模式之定性觀察（通訊端）

1. **雙端協定契約極易漂移**：當 ESP32 端 C 程式與 App 端 Dart 程式分別透過自由對話生成時，LLM 缺乏共同的「單一事實來源」，常在不同回合改變 JSON key 名稱、錯誤碼語意或型別（例如將 `todo_id` 預設值從 `-1` 改為 `null`），導致聯調階段需逐一追查封包格式。
2. **非同步與跨執行緒時序錯誤難以靠試誤收斂**：BLE 通訊同時涉及 NimBLE Host Task、Mini-Kernel 事件迴圈、Dart Event Loop 與 Android OS 藍牙狀態回呼；純 LLM 在「出現錯亂就貼回 log 請 AI 修補」的迴圈中，往往只補局部 null check 或加延遲（`delay`），無法從根本消除競態與洩漏。
3. **缺少分層抽象導致整合與測試瓶頸**：缺乏 `BleRepository` / `BleClientAdapter` / `k_ringbuf` 事件解耦時，一旦遇到硬體尚未就緒或手機藍牙環境異常，開發與驗收進度即全面停擺。

### 6.4 定量評估基準（純 LLM — App 與 ESP32 通訊端）

沿用第 5 節同一套 7 項評估參數（M1–M7，總分 100 分），對組員 B 負責之「App 與 ESP32 雙端 BLE 通訊端」在純 LLM 模式下的基準表現進行評分；完整雙方法對照與總結見 [report/miat_llm_report.md](./miat_llm_report.md)。

| 評估參數代號 | 參數名稱 | 權重 | 純 LLM 模式評分（雙端通訊） | 評分依據與觀測事實 |
| :--- | :--- | :---: | :---: | :--- |
| **M1** | **規格符合度（Spec Compliance Rate, SCR）** | 20% | **11 / 20** | 基本收發可通，但常漏掉 `<120B` / ASCII 嚴格檢查、完整 10 錯誤碼與五步驟握手順序 |
| **M2** | **首次編譯與 API 正確率（First-Compile Accuracy, FCA）** | 15% | **8 / 15** | 易發生 NimBLE UUID 端序錯誤、ADV 31B 溢位、`flutter_blue_plus` 權限與 API 誤用，需多輪除錯 |
| **M3** | **嵌入式資源安全度（Resource Safety Index, RSI）** | 15% | **7 / 15** | Callback 直接 `malloc`、未走靜態記憶體池、`os_mbuf` 釋放語意誤判與佇列逾時洩漏風險 |
| **M4** | **模組解耦與可維護性（Modularity & Coupling, MCI）** | 15% | **6 / 15** | 欠缺 `BleRepository`/`BleClientAdapter` 抽象與事件佇列解耦，UI 與通訊/協定高度纏結 |
| **M5** | **即時性與防誤觸穩定度（Real-Time & Anti-Glitch, RTA）** | 15% | **7 / 15** | 併發 Write 競態、1Hz `unsynced` 重複觸發同步、缺少 3s×5→10s 退避與斷線安全閥保護 |
| **M6** | **自動化驗證覆蓋度（Verification Coverage, VRC）** | 10% | **2 / 10** | 預設不建立封包邊界、佇列逾時、握手順序與退避策略之單元/E2E 測試 |
| **M7** | **跨組員介面整合度（Integration Readiness, IRI）** | 10% | **5 / 10** | 雙端 JSON key 與狀態/錯誤碼定義易各自漂移，與測距/顯示/UI 整合需多次返工 |
| **總計** | **加權綜合得分（Weighted Total Score）** | **100%** | **46 / 100** | 跨端非同步通訊對無結構 Prompt 開發格外敏感，易產生隱性競態 |
<!-- [MERGE_END: TEAMMATE_PURE_LLM] -->

---

## 7. 全專案純 LLM 模式整合總評

| 評估項目 | 組員 A（測距＋顯示） | 組員 B（App＋ESP32 通訊） | 全專案平均 |
| :--- | :---: | :---: | :---: |
| **M1 規格符合度 (20%)** | 12 | 11 | **11.5 / 20** |
| **M2 首次編譯正確率 (15%)** | 7 | 8 | **7.5 / 15** |
| **M3 資源安全度 (15%)** | 8 | 7 | **7.5 / 15** |
| **M4 模組解耦性 (15%)** | 7 | 6 | **6.5 / 15** |
| **M5 即時與穩定度 (15%)** | 8 | 7 | **7.5 / 15** |
| **M6 驗證覆蓋度 (10%)** | 2 | 2 | **2.0 / 10** |
| **M7 介面整合度 (10%)** | 5 | 5 | **5.0 / 10** |
| **加權總分（100%）** | **49 / 100** | **46 / 100** | **47.5 / 100** |

> 整體而言，純 LLM 模式在單點功能原型階段具備高啟動速度，但缺乏跨端介面契約（IDEF0 / ICD）與離散事件行為控制（GRAFCET），在嵌入式資源安全、併發競態防護與自動化驗證方面皆明顯不足，整體綜合評分為 **47.5 / 100**。與導入 MIAT 2.0 方法論後之完整量化比較請見 [report/miat_llm_report.md](./miat_llm_report.md)。
