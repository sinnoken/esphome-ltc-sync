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
| 時間來源（`source`，接收器用） | `hotspot`（預設）/ `espnow`（基地台）/ `auto`（熱點優先、沒有熱點用基地台；尚未實機測試，所以預設仍是 `hotspot`）/ `wifi`（任何已連線的 AP，例如路由器） | 每台各自，不同步；HA 的「Time Source」下拉選單；同樣改了就重開機套用 |
| 電源（`power_mode`） | `hybrid`（預設：開機上線 N 分鐘後省電，預設 30 分）/ `always_online`（一直上線）/ `low_power`（不上線） | 取代原本的混合版、online 版、純省電版；每台各自，不同步，HA 的「Power Mode」下拉選單 |
| 輸出準位 | mic / line | 每台各自，不同步 |
| fps、對時間隔、上線時間 | — | 全組同步 |
| 參考音 | 開 / 關、輸出模式 1 / 2、播第幾軌 | 之後實作 |

## 時間怎麼來（第 2 步，已實作、已編譯，尚未實機測試）

> 以下行為已經寫進程式，也通過編譯，**還沒有在實機測試**（測試項目見 [functional-tests.md](functional-tests.md) 第 14–16 項）。接收器的 `source: auto` 是選用的，預設仍是 `hotspot`，實機測試通過之前不改預設。ESP-NOW 接收器和熱點接收器一樣有 `power_mode`：上線時在熱點的頻道聽基地台，省電時用自己的無線電聽（頻道用上線時學到的，沒有就用 `channel:`，再沒有就是 1）。

- **接收器（`source: auto`）**：每個對時窗同時聽手機熱點的 beacon（TSF）與基地台的 ESP-NOW 廣播。
  - 窗內只要收到一筆熱點 beacon，這一窗就只用熱點；沒有熱點才用基地台。
  - 時間軸跟著來源：熱點 → 這一組同步的設定（`start_timecode` / 同步來的起點、fps）；基地台 → 基地台廣播的內容。兩者之間切換會讓 timecode 跳一次。
  - 沒有熱點時的頻道：上次熱點的頻道，沒有就用 `channel:`，再沒有就是 1。跟著基地台時，只有每第 6 個對時窗才去掃一次熱點（一次掃描約 2 秒）。
  - 都聽不到 → 靠自己學到的頻率與溫度補償繼續走（現有行為）。
- **基地台（`role: base`）**：
  - 有熱點（ESPHome：Wi-Fi 連著熱點；或用自己的無線電依名稱找到）→ 把自己的時鐘校到熱點的時間軸（像接收器一樣跑對時窗，ESP-NOW 廣播照常），並用熱點時間廣播；記住熱點名稱與頻道。跟著基地台和跟著熱點的接收器在同一條時間軸上。在熱點時間軸上，基地台參與設定同步（它改的 fps 會存起來並同步，Jam 讓全組重新開始）；有 `time_id`（SNTP）且這一組還沒有起點時，一次性把起點設成當地時刻。
  - 熱點之後消失 → 沿熱點時間軸 free-run，不跳號。
  - 開機後從沒看過熱點 → 自己當時鐘（和以前相同），在上次熱點的頻道（沒有就 `channel:`，再沒有就 1）廣播。
  - ESPHome 基地台 30 秒沒有 Wi-Fi 連線 → 關掉 Wi-Fi 元件（掃描中的 Wi-Fi 會一直換頻道）、用自己的無線電廣播；之後每 60 秒依名稱被動掃一次熱點（廣播暫停約 2 秒）。找到 → ESPHome 重新連線（Home Assistant 也回來）；原生韌體在自己的無線電上跟著熱點。
  - 第一次從自己的時鐘換到熱點時間軸：基地台的 LTC 輸出暫停到第一個對時窗成功（約 12 秒），全組跳號一次（只會有一條時間軸；2026-12-07 使用者確認），接收器自動重新配對（新的廣播 session）。
  - 沒有任何熱點名稱（沒設、也沒學到）→ 從不掃描，行為就是原本的 master（`examples/ltc-master.yaml` 現在就是這樣）。
- 已知限制：接收器聽得到熱點、基地台卻聽不到（而且基地台開機後從沒看過熱點）時，全組分成兩條時間軸，直到基地台找到熱點；基地台請放在收得到熱點的地方。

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
| `examples/ltc-master.yaml` | 暫時保留：沒有熱點、固定頻道的基地台（原版 ESP32，不接 `wifi:`）。實機測試通過之前保留為範例，之後併入 `ltc-node.yaml` |

舊 YAML 已刪除，不再保留。

## 兩種韌體

同一個 repo 有兩種韌體建置，用資料夾區分，不是分支：

- ESPHome 版：根目錄 YAML 與 `examples/`（目前只剩 `ltc-master.yaml` 和 `secrets.example.yaml`），元件在 `components/ltc_gen/`。
- 原生 ESP-IDF 版：`firmware/idf/`，不用 ESPHome，設定走 Kconfig（見該資料夾的 README，目前是骨架）。

共用的核心（`ltc_core.h`、`ltc_params.h`，以及之後的裝置層）都留在 `components/ltc_gen/`，
因為 ESPHome 從那裡抓 external component；原生版以相對路徑引用，不複製。
兩種韌體用同一個 sync group 雜湊與 ESP-NOW 封包，可以在同一群組互通。

## 發版

- **韌體依晶片分檔**：功能、角色、電源模式與腳位都是設定，所以韌體檔只跟晶片有關。每個 `v*` tag 的 Release 附 `ltc-node-<平台>-<晶片>-<tag>` 系列檔案（平台：`esphome`、`idf`），並附兩份 ESP Web Tools manifest。目前只有 `esp32c3`；S3、經典 ESP32 等有硬體時才加，加一顆晶片只要在 `release.yml` 兩個 matrix 各加一行（manifest 與 Release 說明自動帶出）。
- **硬體另外發版**：PCB 與外殼用 `hw-*` tag（例如 `hw-carrier-v0.4`），手動執行 *Actions → Hardware release*，附 `<tag>-pcb.zip`、`<tag>-enclosure.zip`，說明寫對應的板子設定檔與最低韌體版本。
- **板子設定檔連接兩者**：[`boards/`](../boards/README.md) 的 JSON 是腳位與板上功能的局部設定檔。硬體改版（腳位變動）就新增一個設定檔，不需要重編韌體。
- 發版步驟：韌體見 CLAUDE.md（更新 `project_version`、CHANGELOG，再執行 *Actions → Release*）；硬體見上。

## 實作狀態

- [x] 移除熱點保持器（2026-12-07）。
- [x] Always Online 設定與開關（2026-12-07，`1a8ff3b`）；之後改成 `power_mode`（見下）。
- [x] 第 1 步：純省電版、online 版併入（改成設定；兩份舊 YAML 已刪除）（2026-12-07，`17f75fb`）。
- [x] 電源模式 `power_mode`（hybrid / low_power / always_online，每台各自存 flash、可隨時改；HA 的「Power Mode」取代「Always Online」開關）；鎖定 LED（`led_pin`）與電池電壓（`battery_pin` / `battery_voltage`）搬進元件，原生韌體共用（2026-12-07；尚未實機驗證）。參數表集中在 `ltc_settings.h`。
- [x] 角色與時間來源改成每台各自的執行時設定（`role`：receiver / base；`source`：hotspot / espnow / wifi；HA 的「Role」、「Time Source」；改了存 flash 並在 1 秒後重開機套用）；ESP-NOW 接收器有和熱點接收器一樣的 `power_mode`（上線時在熱點頻道聽基地台，省電時用自己的無線電）；混合版上線但連不到 Wi-Fi 滿 2 分鐘就進省電去對時；`time_id` 不限角色；移除 `examples/ltc-node-espnow.yaml`、`examples/ltc-master-wifi.yaml`（2026-12-07；尚未實機驗證）。
- [x] 第 2 步（2026-12-07；已編譯，尚未實機驗證）：接收器 `source: auto`（同一窗聽熱點與基地台、熱點優先、沒有熱點不換頻道、跟著基地台時每第 6 窗掃一次熱點）；基地台跟隨熱點並用熱點時間廣播（沒有熱點時自己當時鐘、用上次熱點頻道 / `channel:` / 1）；基地台在熱點時間軸上參與設定同步（fps 會保留）；ESPHome 基地台 30 秒沒有 Wi-Fi 就關掉 Wi-Fi 元件、之後每 60 秒找一次熱點。
- [ ] 第 2 步的實機測試：關熱點 → 接收器改跟基地台（跳一次）→ 熱點回來切回；基地台沒有熱點時當時鐘、熱點出現後全組跳一次；熱點消失後基地台沿用時間軸。
- [ ] 第 2 步：`examples/ltc-master.yaml` 併入 `ltc-node.yaml`（實機測試通過後再做，現在保留為範例）。
- [ ] 待定：熱點重開（TSF 歸零）時，基地台是否維持原時間軸，讓 timecode 不跳號（可能順便解決「熱點重開會跳號」）。
