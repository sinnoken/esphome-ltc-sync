# esphome-ltc-sync

用 ESP32 + ESPHome 做的**無線同步 SMPTE LTC timecode 產生器**。每台相機（和錄音機）各掛一顆，用手機熱點或一顆 ESP32 master 當時間基準，校正後**關掉無線電自己跑**，靠電池就能撐一整天以上。

> ⚠️ 狀態：所有 YAML 都在 GitHub CI 完整編譯（ESP-IDF 5.5.6 / ESPHome 2026.10.2）；核心演算法有主機端測試與 24 小時閉迴路模擬。2026-12-06 起在兩塊 XIAO ESP32C3 上做功能測試：熱點與 ESP-NOW 對時、斷線恢復、設定同步、溫度模型存讀都已通過；**LTC 錄音比對（多台實際同步誤差）還沒做**。XIAO ESP32C3 一定要接 U.FL 天線。請先照 [docs/functional-tests.md](docs/functional-tests.md) 做功能測試，再拿去正式拍攝。進度見 [PROGRESS.md](PROGRESS.md)。

![LTC 同步架構：手機熱點 beacon → 各 node（RMT 產生 LTC）→ 相機 mic in / 錄音機空軌 → 後製用 LTC 自動對齊](docs/img/architecture.png)

## 快速開始

1. **準備**：XIAO ESP32C3（建議 3 塊：兩塊當 node 互相比對、一塊備用；**一定要接隨附的 U.FL 天線**，板上沒有天線）、LiPo 電池；開發期功能測試不用任何電阻電容，見 [docs/verify.md 的免元件接線](docs/verify.md#component-free-wiring-for-development-functional-tests-only)。正式接相機時再照 [docs/hardware.md](docs/hardware.md) 加電阻分壓與隔直電容（220 kΩ、4.7 kΩ、1 kΩ、22 nF、1 µF、3.5 mm 插座）。
2. **燒錄**：到 [GitHub Releases](https://github.com/sinnoken/esphome-ltc-sync/releases) 下載 `ltc-node-vX.Y.Z.factory.bin`（混合版），用 [web.esphome.io](https://web.esphome.io) 燒進去；或自己編譯（見下方「燒錄」）。Release 只附 `ltc-node.yaml` 的韌體；要改預設的電源模式（`power_mode`）或其他 substitutions 就自己編，或燒錄後在 HA 改。
3. **設定 Wi-Fi（混合版第一次）**：用 [web.esphome.io](https://web.esphome.io) 的 improv（USB），或連 node 自己開的備援熱點（ESPHome 預設名稱，含裝置名稱），把 Wi-Fi 設成你的手機熱點；node 上線時會學到熱點名稱，之後 `power_mode: low_power` 也不用再上線。
4. **開熱點**：手機熱點設成 2.4 GHz，node 開機後約 30 秒鎖定（LED 亮，實測 26–29 秒：初始視窗 12 秒加 Wi-Fi 連線）。
5. **功能測試**：照 [docs/functional-tests.md](docs/functional-tests.md) 逐項確認（進度見 [PROGRESS.md 階段 1](PROGRESS.md)）。

## 特色

- **三種時間來源**
  - `source: hotspot`（預設）：手機熱點 beacon 的 TSF。不需要基地台，接收器也不連線。
  - `source: espnow`：一顆基地台（`role: base`）每 100 ms 廣播 ESP-NOW 信標（two-step，類似 PTP 的 sync + follow-up），接收器聽它。
  - `source: auto`（選用，**已實作、已編譯，尚未實機測試**，所以預設仍是 `hotspot`）：每個對時窗同時聽熱點與基地台，聽得到熱點就用熱點，沒有才用基地台。
  - 角色（`role`）與時間來源（`source`）都是每台各自的執行時設定，可在 HA 的「Role」、「Time Source」下拉選單改；YAML 裡的值只是第一次開機的預設值。
- **省電的對時排程**：開機聽 12 秒 → 第 1、5、15 分鐘各再對一次（學 ppm）→ 之後每 `resync_interval` 醒來對一次（視窗最長 3 秒，收到 12 筆且至少 1.5 秒就提早結束；可設 `0s` 只校正一次）。
- **軟體 TCXO**：C3/S3/C6 內建溫度感測器，每次對時記錄「溫度 ↔ ppm」，學出曲線後自己跑時依溫度修正；曲線存在 flash，隔天開機直接沿用。
- **RMT 硬體輸出**：LTC 雙相波形由 RMT 產生，不吃 CPU 時序；相位控制器帶傳輸延遲補償，速度修正限制在 ±2 %。
- 支援 24 / 25 / 29.97 DF / 30 fps；LTC 編碼與 libltc **逐位元比對一致**，並經 libltc 解碼驗證。
- 附 `tools/ltc_compare.py`：兩顆 node 錄進同一個立體聲檔，直接量出彼此的偏移與飄移，不需示波器。

## 推薦用法

| 優先 | 模式 | 設定 | 一天的誤差（模擬） | 說明 |
|---|---|---|---|---|
| **1（首選）** | **手機熱點整天開著 + 定期對時** | `source: hotspot`、`resync_interval: 10min`（預設） | **約 0.14 ms** | 準度不靠晶振好壞，只要多開一個熱點，成本最低 |
| 2 | 只校正一次 + 溫度補償 | `resync_interval: 0s` | 約 4 ms（模擬，實機可能較差） | 熱點只在開機 15 分鐘內需要；熱點中途斷掉時，模式 1 也會自動退回這個模式 |
| 3 | ESP-NOW 基地台 | 接收器 `source: espnow`，另一顆 `role: base` | 約 0.14 ms | 沒有手機時使用，基地台要一直供電；有熱點時基地台自動跟熱點、沒有熱點就自己當時鐘（見下方「基地台備援」，尚未實機測試）。固定頻道、不接 Wi-Fi 的基地台也可以用 [`examples/ltc-master.yaml`](examples/ltc-master.yaml) |
| 4 | 一直連著 AP | `source: wifi` | 未模擬 | 方便（HA / OTA），但耗電約 2 倍以上；所有 node 必須連同一台 AP。接手機熱點時 `power_mode: always_online` 效果相同 |

模式 1 的注意事項：
- 手機接上行動電源。熱點開一整天，手機本身耗電會明顯增加。
- **熱點不能因為沒人連線而自己關掉或隱藏**：Android 要關掉「自動關閉熱點」；iPhone 在沒有裝置連線時可能會把熱點藏起來，請讓手機停在個人熱點畫面，或把其中一台 node 的 Power Mode 設成 `always_online`（最好是有外接電源的那台），它一直連著熱點，手機就不會收起來。
- 拍攝中不要重開熱點（TSF 會歸零，timecode 會跳號）。
- 熱點暫時消失時，node 會繼續用溫度補償自己跑，每 60 秒重試一次；只要熱點沒有重開，回來後會無縫接上。

## 模擬結果（假設值，非實測）

24 小時、晶振 +17 ppm、AT-cut 溫度曲線、日夜溫差 10 °C 的模擬（細節與假設見 [docs/accuracy.md](docs/accuracy.md)）：

| 情境 | 24 h 內最大誤差 |
|---|---|
| 每 10 分鐘對時 | **0.14 ms** |
| 只校正一次、無溫度補償、溫差 10 °C | 60 ms |
| 只校正一次、有溫度補償（曲線前一天學過） | **3.9 ms** |
| 只校正一次、恆溫 25 °C | 0.3 ms |

目標「一天 15 ms 以內」用模式 1（定期對時）最穩，因為誤差不會累積；溫度補償的實際效果取決於晶振和溫度感測器，請用 `ltc_compare.py` 實測。

## 設定方式（像 Athom 插座的 YAML 一樣）

repo 根目錄只有一份「產品 YAML」`ltc-node.yaml`，可調的東西都集中在最上面的 `substitutions:`，所有 node 共用同一份（`name_add_mac_suffix: true`，名稱自動加 MAC 後綴）。省電行為用電源模式（`power_mode`）選，每台各自存 flash、不同步，可以隨時在 HA 的「Power Mode」下拉選單改（設定類實體）：

| 電源模式（`power_mode`） | 行為 | 電流（估計） |
|---|---|---|
| `hybrid`（預設） | 開機上線 30 分鐘（HA、網頁、OTA），之後自動進省電模式；開機後 5 分鐘內沒有 HA 連進來就提早進省電（`online_idle_timeout`） | 上線時較高，省電時約 16 mA（鎖定 LED 預設閃燈，平均約 0.1 mA；常亮另加約 4 mA；[估計](docs/hardware.md#battery-estimates-measure-them-yourself)） |
| `low_power` | 開機後不上線，一直省電。只有還不知道熱點名稱時會先上線一次學名稱；插電腦 USB、「充電」偵測腳為高、OTA 進行中仍會保持上線 | 約 16 mA（LED 常亮約 20 mA；估計） |
| `always_online` | 一直上線、不進省電，連著熱點，iPhone 就不會把熱點收起來 | 約 2 倍以上 |

原本的 `ltc-node-lowpower.yaml`（純省電版）和 `ltc-node-online.yaml`（online 版）已移除（2026-12-07），分別改用 `power_mode: low_power` 和 `power_mode: always_online`。注意：舊的 online 版用 `source: wifi`（跟著任何已連線的 AP，例如路由器）；接手機熱點時，`power_mode: always_online` 的效果相同。角色與時間來源現在是每台各自的執行時設定（不同步）：

| 設定 | 選項 | HA 實體 |
|---|---|---|
| 角色（`role`） | `receiver`（跟著時間來源，預設）/ `base`（基地台：這一組的時鐘，用 ESP-NOW 廣播）；舊名稱 `node` / `master` 仍可用 | Role |
| 時間來源（`source`，接收器用） | `hotspot`（手機熱點 beacon，預設）/ `espnow`（基地台）/ `auto`（同一窗聽熱點與基地台，熱點優先；尚未實機測試）/ `wifi`（任何已連線的 AP，例如路由器） | Time Source |

- 改了其中一項會存進這台的 flash，**1 秒後自動重開機**套用（log：「Role: base (applied after restart)」、「Time source: espnow (applied after restart)」）。不同步，要每台各自改。
- `ltc-node.yaml` 最上面的 substitutions `role`、`source` 是第一次開機的預設值。
- ESP-NOW 接收器（`source: espnow`）和熱點接收器一樣有 `power_mode`：上線（連著熱點）時在熱點的頻道上聽基地台；省電時用自己的無線電聽，頻道用上線時學到的，沒有就用 `channel:`，再沒有就是 1。所以 ESP-NOW 接收器不用另外一份沒有 `wifi:` 的 YAML。
- 以下的 `source: auto` 與基地台備援**已實作、已編譯，尚未在實機測試**（測試項目見 [docs/functional-tests.md](docs/functional-tests.md) 第 14、15、16 項）。

#### 接收器 `source: auto`

- 選用，預設仍是 `hotspot`，實機測試通過之前不改預設。
- 每個對時窗同時聽手機熱點（beacon 的 TSF）和基地台（ESP-NOW）。窗內只要收到一筆熱點 beacon，這一窗就只用熱點；聽不到熱點才用基地台。
- 時間軸跟著來源走：跟熱點時用這一組同步的設定（`start_timecode` / 同步來的起點、fps）；跟基地台時用基地台廣播的內容。**兩者之間切換會讓 timecode 跳一次。**
- 切換時 log：「Time source: following the hotspot」或「Time source: following the base (ESP-NOW)」。
- 沒有熱點時的頻道：上次熱點的頻道，沒有就用 `channel:`，再沒有就是 1。
- 跟著基地台時，只有每第 6 個對時窗才去掃一次熱點（一次掃描約 2 秒），其餘的窗留在基地台的頻道上聽。
- Sync State：還沒對到時顯示「waiting for hotspot or base」；自己跑（free-run）時，如果現在跟的是基地台，字串後面多一個「, base」。
- HA 的「Time Source」下拉選單多了 `auto`。原生韌體用 `set source auto`；沒有設熱點名稱時，`auto` 就是單純跟著基地台。

#### 基地台備援（`role: base`）

- **有熱點**（ESPHome：Wi-Fi 連著熱點；或基地台用自己的無線電依名稱找到熱點）：基地台把自己的時鐘校到熱點的時間軸（它像接收器一樣跑對時窗，ESP-NOW 廣播照常），並用熱點時間廣播。所以跟著基地台的接收器和跟著熱點的接收器在同一條時間軸上。基地台會記住熱點名稱與頻道。
  - 在熱點時間軸上，基地台也參與設定同步：它改的 fps 會存起來並同步給全組，按 Jam 會讓整組一起從起點重新開始。
  - 有設 `time_id`（SNTP）時，基地台會把這一組的起點對到當地時刻，之後每分鐘檢查、偏差超過 2 幀就重新對（見下方「時刻當 timecode」，log「Timecode anchored to time of day (was off by N ms)」）。
- **熱點之後消失**：沿著熱點時間軸自己跑（free-run），不跳號。
- **開機後從沒看過熱點**：基地台自己當時鐘（和以前相同），在上次熱點的頻道廣播，沒有就用 `channel:`，再沒有就是 1。
- **ESPHome 基地台 30 秒沒有 Wi-Fi 連線**：關掉 Wi-Fi 元件（掃描中的 Wi-Fi 會一直換頻道），改用自己的無線電廣播（log「Base: no Wi-Fi for 30 s, broadcasting on channel N」）。接著每 60 秒依名稱被動掃一次熱點（廣播會暫停約 2 秒）；找到了，ESPHome 重新連線（log「Base: hotspot found, reconnecting」，Home Assistant 也跟著回來），原生韌體則在自己的無線電上跟著熱點。
- **第一次從自己的時鐘換到熱點時間軸**：基地台的 LTC 輸出會先暫停，直到第一個對時窗成功（約 12 秒），然後全組跳一次（log「Base: following the hotspot timeline (receivers jump once)」）。接收器會自動重新配對（基地台換了新的廣播 session）。
- **沒有任何熱點名稱**（沒設、也沒學到）：基地台從不掃描，行為就是原本的 master。`examples/ltc-master.yaml` 現在就是這樣。
- 基地台的 Sync State：「base, own clock」/「base, hotspot timeline」/「base, hotspot lost, free-run」（以前是「master」）；`log_stats` 那行是「stats: <狀態>, tc …」。
- 已知限制：接收器聽得到熱點、基地台卻聽不到（而且基地台開機後從沒看過熱點）時，全組會分成兩條時間軸，直到基地台找到熱點為止。請把基地台放在收得到熱點的地方。
- 原生韌體：`role`、`source` 是設定檔的值（`set role base`、`save`、重開機）。

型號與角色的整體規劃（只有一種韌體，接收器 / 基地台用設定切換）見 [docs/models.md](docs/models.md)。

### 時刻當 timecode（`time_of_day`）

`time_of_day: true`（預設 `false`；需要 `time_id`；`ltc-node.yaml` 的 substitution `time_of_day`）：timecode 等於當天時刻，每天 00:00:00:00 歸零。已實作、已編譯，**尚未實機測試**。

- 做法：熱點時間軸上，**上線中（Wi-Fi 已連線）且系統時間有效（SNTP 或 HA）的接收器**，每分鐘比對「這一組的起點」和當天時刻；偏差超過 2 幀就把起點改成對的值，當成同步設定送給整組，所以整組一起移動、彼此仍然對齊。版本號用「1970 年起的分鐘數」，所以會贏過組內原有的計數。省電中的 node 在下一個對時窗跟上。
- 觸發時機：第一次開機、熱點重開（TSF 歸零）、晶振漂移（約 ±20 ppm，一天約 1.7 秒）。log：「Timecode anchored to time of day (was off by N ms)」。
- 預期行為：因為漂移，一天會有幾次超過 2 幀的小跳號，而且是整組同時跳。
- 跟著基地台的 `auto` 接收器不會自己對時刻（基地台負責）。熱點時間軸上的基地台只要有 `time_id` 就會做同樣的檢查。
- 取代原本的設計（線性換算 TOD = a + b·TSF，見 [docs/investigations.md](docs/investigations.md)）；改成較簡單的「重新對起點」。

### 混合版（`hybrid`）的狀態切換

```
開機 ──> 上線（Wi-Fi、HA、網頁、OTA）
          │  開機 30 分鐘後、最後一次改設定 2 分鐘後、或按「Enter Low Power」
          ▼
        省電（Wi-Fi 關閉，每 10 分鐘醒來被動收熱點 beacon，最長 3 秒）
          │  插上電腦 USB、「充電」偵測腳為高、設成 power_mode: always_online、或重新開機
          ▼
        上線（可以 OTA）
```

- **開機後沒人連線**（`online_idle_timeout`，預設 `5min`，`0s` = 關）：開機上線後，這一段上線期間內一直沒有 Home Assistant（API）連進來，滿時間就進省電模式（log「No client connected for 300 s」）。這一段期間內在本機改過設定也算有人使用。USB、「充電」腳、OTA、`always_online` 照舊保持上線。用意：沒人用 HA 時，不必每次開機都上線 30 分鐘。已實作、已編譯，尚未實機測試。
- **上線但連不到 Wi-Fi 滿 2 分鐘**（熱點關了、走遠了）：不等 `online_timeout`，直接進省電模式去對時（log「No Wi-Fi connection for 120 s」，接著是一般的「Entering low-power mode」）。這條規則對所有混合版接收器都有效，包括 ESP-NOW 接收器。USB、充電、OTA、`always_online` 的保持上線條件照舊優先。

- Wi-Fi 請設定成**手機熱點**（2.4 GHz），所有 node 連同一個。上線時就在熱點的頻道上收 beacon，省電時收的也是同一個熱點，兩種模式用同一個時間基準，LTC 輸出全程不中斷。
- 第一次設定 Wi-Fi：像 Athom 插座一樣，用 ESPHome 的 improv（USB）或 node 自己開的備援熱點（captive portal；YAML 的 `ap: {}` 沒指定 ssid，名稱用 ESPHome 預設值，含裝置名稱）。
- OTA 進行中、插著電腦 USB、「充電」偵測腳為高、power_mode: always_online 時都不會進省電模式。要偵測「接上充電器」（沒有資料線也算），可以把 XIAO 的 5V 腳經 100 kΩ/100 kΩ 分壓接到 GPIO10（D10），YAML 裡已經有註解掉的範例。
- 有 `wifi:` 的設定（`ltc-node.yaml`）都需要 `api: reboot_timeout: 0s` 和 `wifi: reboot_timeout: 0s`（範本已設好；少了會在設定檢查時擋下來）。否則 Wi-Fi 關掉、現場沒有 HA 連進來、或熱點暫時消失時，ESPHome 預設 15 分鐘後會自動重開機，LTC 會中斷。

### 電池保護

需要 `battery_pin`（底板 PCB 已接好）。已實作、已編譯，**尚未實機測試**。用意：沒有自己保護電路的鋰電池深度放電會損壞，所以電壓太低時要自己停機。

- **警告**（`low_battery_warning`，預設 3.5 V，`0` = 關）：低於這個電壓，HA 的「Low Battery」二元感測器（選用，YAML `low_battery:`）變成 on，log「Low battery: X V」；回到警告電壓加 0.1 V 以上才清除。
- **停機**（`low_battery_cutoff`，預設 3.3 V，`0` = 關）：連續 3 次讀值低於它（每次間隔 5 秒），log「Battery X V below Y V: LTC off, deep sleep (charge, then power cycle)」，然後停止 LTC 與 LED、所有輸出腳改成高阻抗、執行 ESPHome 的關機 hook，進入沒有喚醒來源的 deep sleep。只有按 reset 或重新接電（充電後）才會醒。
- **不套用的情況**：接著電腦 USB（USB-Serial-JTAG）、「充電」偵測腳為高、讀值低於 0.5 V（視為沒接電池）。
- 電池平常每 60 秒讀一次；正在確認低電壓讀值時每 5 秒讀一次。
- 設定檢查：警告電壓要大於等於停機電壓；兩者都要是 `0` 或 2.5–4.5 V；`low_battery:` 需要 `battery_pin`。

### 設定同步：改一台，全部跟著變

在 **任何一台上線中的 node**（HA 或它的網頁）改下列設定，其他同一個 `sync_group` 的 node 都會跟著換，包括省電中的 node（最慢一個對時間隔內，`power_mode: low_power` 的也一樣）：

| 同步的設定 | HA 實體 |
|---|---|
| 影格率 | Frame Rate |
| 從 start_timecode 重新開始計時 | Jam Timecode（按鈕） |
| 對時間隔 | Resync Interval |
| 開機上線時間 | Online Time After Power-on |

- 上線中的 node 每秒用 ESP-NOW 在熱點頻道廣播一次設定；省電中的 node 在對時視窗被動收下，**仍然只收不發**。
- 每次修改版本號加 1，最新的版本勝出；設定存在 flash，重開機後還在。YAML 裡的值只是第一次開機的預設值；被同步的項目一旦收到其他 node 的設定，就以同步來的值為準，蓋掉該 node YAML 裡的值；要回到 YAML 的值，按「Reset Synced Settings」後重開機。注意：只要組內還有其他上線中的 node 在廣播較新的設定，重開機後又會被同步回去，所以要嘛全組一起重置，要嘛先讓其他 node 離線。
- 不要在拍攝途中改 fps 或 jam：各台套用的時間點最多差一個對時間隔。
- 至少要有一台在上線狀態才能發出設定（剛開機的 30 分鐘內，或插上 USB、設成 power_mode: always_online 的那台）。

### 燒錄

1. 改 `ltc-node.yaml` 最上面的 `substitutions`（元件會從 `github://sinnoken/esphome-ltc-sync` 下載）。
2. 第一次用 USB：ESPHome Dashboard *Install → Manual download → Factory format*，到 [web.esphome.io](https://web.esphome.io) 每顆燒同一個 `.bin`；或 `esphome run ltc-node.yaml`。
3. 之後混合版可以在上線期間 OTA；`power_mode: low_power` 的 node 沒有上線期間，要 OTA 請插電腦 USB（會保持上線）。

### 發版與燒錄檔（依晶片分檔）

韌體只跟**晶片**有關：功能、角色、電源模式與腳位都是設定。每個版本（`v*` tag）的 Release 依晶片 × 平台附上檔案；目前只有 ESP32-C3（XIAO ESP32C3），S3、經典 ESP32 等有對應硬體時才加。

| 檔案 | 用途 |
|---|---|
| `ltc-node-esphome-esp32c3-<tag>.factory.bin` | ESPHome 版第一次燒錄（offset 0） |
| `ltc-node-esphome-esp32c3-<tag>.ota.bin` | ESPHome 版 OTA 更新 |
| `ltc-node-idf-esp32c3-<tag>.bin` | 原生 ESP-IDF 版整包映像（offset 0x0） |
| `ltc-node-idf-esp32c3-<tag>.app.bin` | 原生版只有 app 分割區 |
| `manifest-esphome.json`、`manifest-idf.json` | [ESP Web Tools](https://esphome.github.io/esp-web-tools/) manifest，依晶片列出上面的整包映像 |

- 燒錄：USB 接電腦，用 [web.esphome.io](https://web.esphome.io) 選 `.factory.bin`，或 `esptool.py --chip esp32c3 write_flash 0x0 <整包映像>`。
- **腳位用板子設定檔**：[`boards/`](boards/README.md) 的 JSON 只放腳位與板上功能（`pin`、`line_pin`、`pps_pin`、`led_pin`、`battery_pin`、`battery_divider`）；原生版用 `import` 灌，ESPHome 版改 `ltc-node.yaml` 的 substitutions。預設就是 carrier 板。
- **網頁燒錄**：<https://sinnoken.github.io/esphome-ltc-sync/>（Chrome / Edge，USB 直接燒）。頁面由 `Pages` workflow 發佈最新正式版（Release workflow 發正式版時也會更新，預發行版不會），第一次要先跑過 pages workflow 才會有頁面。
- **完整安裝會動到設定**：整包映像（ESPHome 的 `.factory.bin`、原生版 offset 0x0 的 `.bin`）會重寫整個 flash，包含存放設定的區域，所以已存的設定（同步設定、電源模式、角色與時間來源、溫度模型；原生版的設定檔）可能被清除，燒完要重新設定。
- **更新請用增量檔**：ESPHome 版用 OTA（`.ota.bin`）；原生版用 `.app.bin`（寫到 0x10000，設定保留）。
- **ESPHome 版與原生版互換**：必須完整安裝，且設定要重設（兩者的設定存放方式不同，不會互相沿用）。
- 硬體（PCB、外殼）另外用 `hw-*` tag 發版（例如 `hw-carrier-v0.4`），Release 說明會寫對應的板子設定檔與最低韌體版本。見 [docs/models.md](docs/models.md#releases)。

### 拍攝現場

1. 手機熱點設成 **2.4 GHz**（iPhone：「最大化相容性」；Android：選 2.4 GHz 頻段、關閉「自動關閉熱點」）。
2. 接線：見 [docs/hardware.md](docs/hardware.md)（GPIO → 電阻分壓 + 隔直電容 → 相機 mic 輸入）。
3. 開熱點（iPhone 保持在「個人熱點」設定頁，或讓一台裝置連著），node 開機，約 30 秒後鎖定（LED 亮）。之後 15 分鐘內完成 ppm 校正。
4. 相機關閉 AGC，把 LTC 錄在一個聲道，電平約 -20 dBFS；錄音機那台把 Output Level 切到 line。
5. 後製：DaVinci Resolve 選片段 → *Clip Attributes / Update Timecode from Audio Track*，或用 Tentacle Sync Studio 等工具依 LTC 對齊。

沒有手機時改用 ESP-NOW：接收器在 HA 把「Time Source」選成 `espnow`（或 YAML 的 `source: espnow`）；基地台用 `ltc-node.yaml` 把 Role 設成 `base`（接 Home Assistant，連上 SNTP 後 timecode 對上當地時刻；有熱點就跟熱點、沒有就自己當時鐘，見上方「基地台備援」，尚未實機測試），或燒 [`examples/ltc-master.yaml`](examples/ltc-master.yaml)（沒有熱點、固定頻道、不接 Wi-Fi，原版 ESP32 也行；實機測試通過之前保留為範例）。接收器想讓熱點與基地台自動切換，把 Time Source 選成 `auto`（尚未實機測試）。原本的 `examples/ltc-node-espnow.yaml` 和 `examples/ltc-master-wifi.yaml` 已移除（2026-12-07）。

## 在你自己的 YAML 裡使用

```yaml
external_components:
  - source: github://sinnoken/esphome-ltc-sync
    components: [ltc_gen]

esp32:
  board: seeed_xiao_esp32c3
  cpu_frequency: 80MHZ
  framework:
    type: esp-idf

ltc_gen:
  id: ltc
  pin: GPIO5
  hotspot_ssid: "My iPhone"
  fps: "25"
```

## 設定參考

| 選項 | 預設 | 說明 |
|---|---|---|
| `pin` | 必填 | LTC 輸出腳位（mic 抽頭） |
| `line_pin` | — | line 抽頭腳位；設了之後可用軟體切換 mic / line（[接線](docs/hardware.md)） |
| `output_level` | `mic` | `mic` 或 `line`，每台各自記在 flash，不同步；設成 `line` 必須有 `line_pin` |
| `role` | `receiver` | `receiver`（跟著時間來源）或 `base`（基地台，用 ESP-NOW 廣播；有熱點時自動跟熱點的時間軸並用熱點時間廣播，沒有熱點就自己當時鐘，見「基地台備援」，尚未實機測試）；舊名稱 `node` / `master` 仍可用。這是第一次開機的預設值；之後以 HA 的「Role」下拉選單為準，每台各自記在 flash、不同步，改了 1 秒後自動重開機套用 |
| `source` | `hotspot` | 接收器的時間來源：`hotspot` / `espnow`（基地台）/ `auto`（同一窗聽熱點與基地台，聽得到熱點就用熱點，否則用基地台；時間軸跟著來源，切換跳一次；沒有熱點時的頻道是上次熱點的頻道，沒有就 `channel:`，再沒有就 1；跟著基地台時每第 6 個窗才掃一次熱點；已實作、尚未實機測試，所以預設仍是 `hotspot`）/ `wifi`（需要 `wifi:` 元件，讀已連線 AP 的 TSF）。第一次開機的預設值；之後以 HA 的「Time Source」下拉選單為準，每台各自記在 flash、不同步，改了 1 秒後自動重開機套用。`espnow` 可以和 `wifi:` 一起用（上線時在熱點頻道聽基地台，省電時用自己的無線電聽） |
| `hotspot_ssid` | — | 沒有 `wifi:` 時必填；有 `wifi:`（混合版）可省略，上線時自動學到已連線熱點的名稱並存進 flash（YAML 有設定則以 YAML 為準） |
| `channel` | 自動 | 1–13。hotspot：留空則掃描；espnow：須與基地台相同（省電時的頻道：上線時學到的，沒有才用這個，預設 1） |
| `fps` | `30` | `24`、`25`、`29.97df`、`30`（espnow 模式由基地台決定；`auto` 跟著基地台時也是） |
| `initial_window` | `12s` | 開機第一次對時的最長收聽時間（≥ 9 s，用來估 ppm）；提早結束的條件：視窗必須自己量頻率時（還沒有錨點、也沒有溫度模型）收到 20 筆且跨 8.5 s；已有存好的模型時，收到 12 筆且至少 1.5 s 就結束 |
| `window` | `3s` | 之後每次對時的最長收聽時間；收到 12 筆（且至少 1.5 s，確保聽到一次設定廣播）就提早結束 |
| `resync_interval` | `10min`（`wifi` 為 `1min`） | 定期對時間隔；`0s` = 只在第一次對時成功後的 0/1/5/15 分鐘校正（從第一次成功對時算起，不是從開機），之後完全自己跑；上線中的混合版與 `source: wifi` 不受此限，一律每 60 秒對一次 |
| `temperature_compensation` | `true` | 用內建溫度感測器做 ppm 補償（原版 ESP32 無此硬體，自動略過） |
| `persist_temperature_model` | `true` | 把學到的溫度曲線存進 flash |
| `output_offset_us` | `0` | 固定延遲修正（µs），用來抵銷不同板子/接法的常數差 |
| `start_timecode` | `00:00:00:00` | hotspot：TSF 0 時的 timecode；基地台自己當時鐘時：開機時的 timecode |
| `time_id` | — | `time:` 元件（`sntp` 或 `homeassistant`），給基地台與 `time_of_day` 用：熱點時間軸上的基地台在時間有效後把 timecode 對到當地時刻（`ltc-node.yaml` 設了 `time_id: sntp_time`） |
| `time_of_day` | `false` | 需要 `time_id`。timecode = 當天時刻：上線且時間有效的接收器每分鐘比對起點，偏差超過 2 幀就改起點並同步給整組（見「時刻當 timecode」，尚未實機測試）。`ltc-node.yaml` 的 substitution 也叫 `time_of_day` |
| `online_timeout` | `30min` | `hybrid`：開機後上線多久（`0s` = 直接進省電，等同 `low_power`；但還不知道熱點名稱時會先上線一次學名稱。換了熱點時，要先插電腦 USB 讓它上線重新學一次） |
| `online_idle_timeout` | `5min` | `hybrid`：開機上線後，這段時間內沒有 Home Assistant（API）連進來就進省電（log「No client connected for 300 s」）；本機改設定也算有人使用；`0s` = 關。USB、充電、OTA、`always_online` 照舊保持上線（尚未實機測試） |
| `online_after_change` | `2min` | `hybrid`：最後一次改設定後多久進省電 |
| `usb_keeps_online` | `true` | `hybrid` / `low_power`：插著電腦 USB 時保持上線 |
| `power_mode` | `hybrid` | 電源模式：`hybrid`（開機上線 `online_timeout`，之後省電）/ `low_power`（開機後不上線；還不知道熱點名稱時仍會先上線一次，USB、「充電」腳、OTA 保持上線）/ `always_online`（一直上線、不省電，約 2 倍耗電）。這是第一次開機的預設值；之後以 HA 的「Power Mode」下拉選單為準，每台各自記在 flash、不同步，可隨時改。舊版韌體存的「Always Online 打開」會自動換成 `always_online`。log：`Power mode: <模式>`。在 `always_online` 按「Enter Low Power」會把模式改成 `hybrid` 再進省電 |
| `always_online` | — | 舊寫法，仍可用，等於 `power_mode: always_online`；不能和 `power_mode` 一起寫 |
| `settings_sync` | `true` | 是否參與 ESP-NOW 設定同步（接收器；基地台在熱點時間軸上也參與，自己當時鐘時不參與） |
| `sync_group` | `ltc` | 同一組的 node 才互相同步設定 |
| `pps_pin` | — | 每秒輸出一個 1 幀寬的脈衝，給示波器驗證用 |
| `log_stats` | `0s`（關） | 每隔這段時間在序列埠印一行狀態、timecode、ppm、對時誤差、溫度與溫度模型（ESPHome 2026.10 起感測器數值不會印在 log 上） |
| `invert` | `false` | 反相輸出 |
| `timecode` / `sync_state` | — | text sensor |
| `locked` | — | binary sensor |
| `led_pin` | — | 鎖定指示燈腳位，由元件直接驅動（亮 = 已鎖定）；取代原本 YAML 的 `output:` 加 `locked: on_press / on_release`。底板 PCB：GPIO20（D7） |
| `led_mode` | `blink` | 鎖定 LED：`blink` = 鎖定時每 2 秒閃一次 60 ms（平均約 0.1 mA，計算值）；`steady` = 鎖定時恆亮（約 4 mA）。尚未實機測試 |
| `battery_pin` | — | 電池分壓的 ADC 腳位（底板 PCB：GPIO3 = D1，VBAT ÷ 2）。原版 ESP32 必須是 ADC1（ADC2 會和 Wi-Fi 衝突） |
| `battery_divider` | `2.0` | 分壓比（1–10），讀值乘上這個數字 |
| `battery_voltage` | — | sensor（V）：每 60 秒讀一次，取 8 次平均，用 eFuse 校正；需要 `battery_pin`。不能和 `adc` 平台的 sensor 同時用（兩邊都會佔用 ADC 單元） |
| `low_battery_warning` | `3.5` | 電池低於這個電壓（V）就警告（log「Low battery: X V」，高於它加 0.1 V 才清除）；`0` = 關；需要 `battery_pin`。可填 `0` 或 2.5–4.5，不能小於 `low_battery_cutoff`（尚未實機測試） |
| `low_battery_cutoff` | `3.3` | 連續 3 次讀值（間隔 5 秒）低於它就停止 LTC 與 LED、輸出腳高阻抗，進沒有喚醒來源的 deep sleep（要 reset 或重新接電才醒）；`0` = 關；接 USB、充電腳為高、讀值低於 0.5 V 時不套用。見「電池保護」（尚未實機測試） |
| `low_battery` | — | binary sensor：電池低於 `low_battery_warning` 時為 on（HA 顯示「Low Battery」）；需要 `battery_pin` |
| `ppm` / `sync_error` / `phase_error` / `temperature` | — | 診斷用 sensor |

Lambda API：`set_fps("25")`、`set_output_level("line")`、`jam()`、`sync_now()`、`set_resync_minutes(x)`、`set_online_minutes(x)`、`enter_low_power()`、`go_online()`、`set_charging(bool)`、`set_ota_active(bool)`、`reset_settings()`、`timecode()`、`is_locked()`、`is_online()`、`set_power_mode(std::string)`、`get_power_mode()`、`set_always_online(bool)`、`get_always_online()`（較舊的 API，建議改用 power_mode）、`get_fps()`、`get_output_level()`、`get_resync_minutes()`、`get_online_minutes()`、`set_role(std::string)`、`get_role()`、`set_source(std::string)`、`get_source()`（`set_role` / `set_source` 會存起來並在 1 秒後重開機套用）、`settings_rev()`（皆為 `id(ltc).…`）。

限制：`output_level: line` 需要 `line_pin`；`battery_voltage`、`low_battery` 需要 `battery_pin`；`time_of_day` 需要 `time_id`；同一個 GPIO 不能同時給兩個功能；有 `battery_pin` 時不能再用 `adc` sensor；`channel` 範圍 1–13；`hotspot` 加上 `wifi:` 就是混合版；不能與 `espnow:`、`internal_temperature` 一起用；需要 ESP-IDF framework。

## 文件

- [docs/models.md](docs/models.md)：型號與角色（接收器 / 基地台、一種韌體、時間來源自動切換）
- [docs/hardware.md](docs/hardware.md)：板子、電池、接線與電平（麵包板 / 洞洞板）
- [docs/functional-tests.md](docs/functional-tests.md)：功能測試的準備、逐項步驟與實測紀錄
- [docs/verify.md](docs/verify.md)：量測方法（免元件接線、`ltc_compare.py` 兩顆比對、序列埠 log）
- [docs/accuracy.md](docs/accuracy.md)：原理、誤差來源、模擬假設與結果
- [docs/audio-reference.md](docs/audio-reference.md)：音訊參考軌模式（規劃中，只有設計）
- [boards/README.md](boards/README.md)：板子設定檔（腳位與板上功能，連接硬體發版與韌體）
- [hardware/README.md](hardware/README.md)：底板 PCB（JLCPCB 下單檔）與 3D 列印外殼（選用，功能測試後再決定）
- [PROGRESS.md](PROGRESS.md)：目前進度、交接、功能測試清單與待辦；設計決策在 [docs/decisions.md](docs/decisions.md)，調查紀錄在 [docs/investigations.md](docs/investigations.md)
- [CHANGELOG.md](CHANGELOG.md)：版本紀錄

## 開發

核心 (`components/ltc_gen/ltc_core.h`) 不依賴 ESP-IDF，可在 PC 上測。所有選項的型別、範圍與適用範圍（同步或每台各自）集中在 `components/ltc_gen/ltc_settings.h`（key 名稱 = YAML 選項名稱，原生韌體的設定檔用它；`test/check_params.py` 檢查它和 YAML schema 一致）。測試指令：

```bash
cd test
make libltc     # 下載 x42/libltc 作為獨立參考實作
make test       # 單元測試、libltc 比對/解碼、24 h 模擬、比對工具測試
```

### 本機 CI（push 前檢查）

`tools/local_ci.sh` 鏡像 GitHub CI（主機測試 + `.github/workflows/ci.yml` 矩陣裡每個 YAML），讓錯誤在 push 前就被抓到。需要先有本機環境（`tools/setup_env.sh`，見上方），腳本會自動載入 `.tools/`。

```bash
tools/install_hooks.sh                 # 啟用 pre-push hook（git config core.hooksPath .githooks）
tools/install_hooks.sh --uninstall     # 停用

tools/local_ci.sh                      # --quick（預設）：make test + 每個 YAML 做 esphome config
tools/local_ci.sh --full               # 再加 esphome compile（首次會下載 ESP-IDF，很慢）
tools/local_ci.sh --changed origin/main  # 依 diff 自動選：改到 components/ 或矩陣 YAML 跑 full，只改文件就略過
```

- hook 只在推 `main` 時執行 `--changed <遠端 sha>`；假密碼取自 `examples/secrets.example.yaml`，不會碰真正的 secrets 或 `local/`。
- 跳過：`SKIP_LOCAL_CI=1 git push` 或 `git push --no-verify`。
- 若存在 `firmware/idf/` 且有 `idf.py`，full 模式會一併編譯，否則印出略過。
- 每步 log 在 `$TMPDIR/ltc-local-ci.*`，失敗時會顯示尾端。

## 授權

MIT。測試時使用的 [libltc](https://github.com/x42/libltc)（LGPL-3.0）只在主機端測試中編譯，不包含在韌體內。
