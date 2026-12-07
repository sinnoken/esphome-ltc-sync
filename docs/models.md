# 型號與角色

> 2026-12-07 定案的命名與分工。硬體只分兩種，韌體只有一種，其他都是設定。實作狀態見文末。

## 硬體

| 型號 | 中文 | 是什麼 | 組成 |
|---|---|---|---|
| **Receiver** | 接收器 | 裝在每台相機 / 錄音機上，輸出 LTC（之後加參考音） | XIAO ESP32C3 + U.FL 天線 + 底板：LTC 輸出（mic / line）、麥克風直通、電池、LED、USB 與電池偵測；參考音的 9 顆被動元件預留，不需要時不焊 |
| **Base** | 基地台 | 放在現場中央，廣播時間（之後加參考音）；常駐供電 | 只廣播時間：任何 ESP32，不用底板。廣播參考音：XIAO ESP32C3 + line-in（I2S ADC 模組或 S3 USB 主機，實作音訊時再定） |

只有接收器需要做 PCB；所有接收器是同一塊板。

## 韌體

**只有一種韌體**，用設定決定角色與行為：

| 設定 | 選項 | 說明 |
|---|---|---|
| 角色（`role`） | `receiver`（預設）/ `base`；舊名稱 `node` / `master` 仍可用 | 見下方「時間怎麼來」。每台各自，不同步；HA 的「Role」下拉選單；YAML 的值是第一次開機的預設值；改了存進這台的 flash，1 秒後自動重開機套用 |
| 時間來源（`source`，接收器用） | `hotspot`（預設）/ `espnow`（基地台）/ `wifi`（任何已連線的 AP，例如路由器） | 每台各自，不同步；HA 的「Time Source」下拉選單；同樣改了就重開機套用 |
| 電源（`power_mode`） | `hybrid`（預設：開機上線 N 分鐘後省電，預設 30 分）/ `always_online`（一直上線）/ `low_power`（不上線） | 取代原本的混合版、online 版、純省電版；每台各自，不同步，HA 的「Power Mode」下拉選單 |
| 輸出準位 | mic / line | 每台各自，不同步 |
| fps、對時間隔、上線時間 | — | 全組同步 |
| 參考音 | 開 / 關、輸出模式 1 / 2、播第幾軌 | 之後實作 |

## 時間怎麼來（規劃，第 2 步，尚未實作）

> 以下是第 2 步的目標設計，**程式還沒做**。目前的行為：接收器依 `source` 只聽一種來源（`hotspot` 只聽熱點、`espnow` 只聽基地台、`wifi` 跟著已連線的 AP），不會自動切換；基地台（`role: base`）在 `ltc-node.yaml` 要有熱點（在熱點的頻道上廣播），而且有自己的時鐘，不會跟隨熱點。ESP-NOW 接收器已經和熱點接收器一樣有 `power_mode`：上線時在熱點的頻道聽基地台，省電時用自己的無線電聽（頻道用上線時學到的，沒有就用 `channel:`，再沒有就是 1）。實作進度見文末「實作狀態」。

- **接收器**：每次醒來對時，在同一個頻道上同時聽手機熱點的 beacon 與基地台的 ESP-NOW 廣播。
  - 有熱點 → 跟熱點。
  - 沒有熱點、有基地台 → 跟基地台。找不到熱點時留在原頻道聽基地台，不去掃其他頻道。
  - 都沒有 → 靠自己學到的頻率與溫度補償繼續走（現有行為）。
- **基地台**：開機先找熱點。
  - 有熱點 → 跟隨熱點的時間軸，並在**熱點的頻道**上轉播同一條時間；熱點中途消失時沿同一條時間軸繼續走、繼續廣播。
  - 沒有熱點 → 自己當時鐘，在固定頻道（預設 1）廣播。
  - 之後熱點出現 → 改跟熱點，全組一起跳號一次（只會有一條時間軸；2026-12-07 使用者確認）。
- 因為熱點和基地台在同一個頻道、同一條時間軸，接收器在兩者之間切換不會跳號；接收器上線時連的也是同一個熱點，上線期間一樣聽得到基地台。

## 對外的兩種用法

- **手機模式**：接收器 × N，加一支開熱點的手機。iPhone 沒有裝置連著時可能收起熱點：讓手機停在熱點畫面，或把一台接收器的 Power Mode 設成 `always_online`。
- **基地台模式**：接收器 × N，加一台基地台；有手機熱點時基地台當備援，沒有手機時基地台當時鐘。要參考音就用有 line-in 的基地台。

## 和現有檔案的對應（過渡期）

| 現在 | 之後 |
|---|---|
| `ltc-node.yaml` | 唯一的產品 YAML（預設 `power_mode: hybrid`）；之後接收器 / 基地台用設定切換 |
| `ltc-node-lowpower.yaml`（純省電版） | 已移除（2026-12-07），改用 `power_mode: low_power` |
| `ltc-node-online.yaml`（online 版） | 已移除（2026-12-07），改用 `power_mode: always_online`（舊檔用 `source: wifi`；接手機熱點時效果相同） |
| `examples/ltc-node-espnow.yaml` | 已移除（2026-12-07），改用 `ltc-node.yaml` 的 Time Source 選 `espnow` |
| `examples/ltc-master-wifi.yaml` | 已移除（2026-12-07），改用 `ltc-node.yaml` 的 Role 選 `base`（`time_id: sntp_time`，SNTP 對上時間後 timecode 錨定當地時刻） |
| `examples/ltc-master.yaml` | 暫時保留：沒有熱點、固定頻道的基地台（原版 ESP32，不接 `wifi:`）。第 2 步的自動換時間來源做完後併入 |

舊 YAML 已刪除，不再保留。

## 兩種韌體

同一個 repo 有兩種韌體建置，用資料夾區分，不是分支：

- ESPHome 版：根目錄 YAML 與 `examples/`（目前只剩 `ltc-master.yaml` 和 `secrets.example.yaml`），元件在 `components/ltc_gen/`。
- 原生 ESP-IDF 版：`firmware/idf/`，不用 ESPHome，設定走 Kconfig（見該資料夾的 README，目前是骨架）。

共用的核心（`ltc_core.h`、`ltc_params.h`，以及之後的裝置層）都留在 `components/ltc_gen/`，
因為 ESPHome 從那裡抓 external component；原生版以相對路徑引用，不複製。
兩種韌體用同一個 sync group 雜湊與 ESP-NOW 封包，可以在同一群組互通。

## 實作狀態

- [x] 移除熱點保持器（2026-12-07）。
- [x] Always Online 設定與開關（2026-12-07，`1a8ff3b`）；之後改成 `power_mode`（見下）。
- [x] 第 1 步：純省電版、online 版併入（改成設定；兩份舊 YAML 已刪除）（2026-12-07，`17f75fb`）。
- [x] 電源模式 `power_mode`（hybrid / low_power / always_online，每台各自存 flash、可隨時改；HA 的「Power Mode」取代「Always Online」開關）；鎖定 LED（`led_pin`）與電池電壓（`battery_pin` / `battery_voltage`）搬進元件，原生韌體共用（2026-12-07；尚未實機驗證）。參數表集中在 `ltc_settings.h`。
- [x] 角色與時間來源改成每台各自的執行時設定（`role`：receiver / base；`source`：hotspot / espnow / wifi；HA 的「Role」、「Time Source」；改了存 flash 並在 1 秒後重開機套用）；ESP-NOW 接收器有和熱點接收器一樣的 `power_mode`（上線時在熱點頻道聽基地台，省電時用自己的無線電）；混合版上線但連不到 Wi-Fi 滿 2 分鐘就進省電去對時；`time_id` 不限角色；移除 `examples/ltc-node-espnow.yaml`、`examples/ltc-master-wifi.yaml`（2026-12-07；尚未實機驗證）。
- [ ] 第 2 步（還沒做的部分）：基地台跟隨熱點並在熱點頻道轉播（沒有熱點時自己當時鐘、固定頻道）；接收器同一窗收兩種訊號、熱點優先、找不到熱點不換頻道；基地台參與設定同步（目前基地台改的 Frame Rate 重開機後不會保留）；`examples/ltc-master.yaml` 併入。實機測試：關熱點 → 接收器改跟基地台且不跳號 → 熱點回來切回。
- [ ] 待定：熱點重開（TSF 歸零）時，基地台是否維持原時間軸，讓 timecode 不跳號（可能順便解決「熱點重開會跳號」）。
