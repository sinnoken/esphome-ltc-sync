# 專案進度

最後更新：2026-12-21（文件整理與 ltc_device.cpp 拆檔）

## 目標與原則

- **唯一硬指標**：24 小時內，多台之間的 timecode 誤差 ≤ 15 ms（兩台往相反方向飄的最壞情況，所以每台約分到 7.5 ms）。
- **其他一律省電優先**：對時間隔、視窗長度、CPU 頻率、上線時間、LED、log 等級，只要實測還守得住 15 ms 就往省電調。
- **drift 在最底層消除**：只有 `SyncClock`（偏移、速度、溫度）做時間判斷；波形引擎只把共同時間換成 RMT tick；LTC 編碼、輸出準位、ESPHome、設定同步只做轉換，不能影響時序。
- **時間來源**：手機熱點 beacon 的 TSF 為主，一般 Wi-Fi AP 次之，ESP-NOW master 備用。不用 GPS。
- **實機狀態只依實測數據標 ✅**；模擬或編譯通過不算。
- **實體量測集中做**：電流、底噪、串音、電路準位這類類比 / 實體量測，等韌體與電路穩定後統一量一輪，不在設計還在變時零散量；在那之前只做功能確認。

## 目前版本

- **v0.4.0**：已發布（2026-12-07 02:53 UTC，正式版、Latest；Release workflow 第一次用新版面跑成功，附 ESPHome factory / ota、原生 merged / app 四個 C3 韌體與兩份 manifest）。這版的重構部分尚未做開機冒煙確認，新功能（auto、基地台自動切換）尚未實測。前一版 v0.3.0（2026-12-06）。
- GitHub CI：全部通過（主機測試 + 所有 YAML 完整編譯，ESP-IDF 5.5.6 / ESPHome 2026.10.2，版本已固定）。CI 只在程式碼或 YAML 變動時執行。
- 實機：功能測試第 2、5 項與 R1–R5、A1–A4 已通過（見下方階段 1）；1、3、4（要錄音機）與 7、8（要類比電路）待測。

## 交接（2026-12-21）：下一步

給接手的 session：照這一節的順序做；細節在下方各節與 docs/functional-tests.md。

**原則**
- **修正優先於新增**：明確是 bug 的先處理。新增功能延到 v0.5.0 之後，避免和實機驗證混在一起。
- **實機驗證期間凍結功能**：只修 bug。v0.3.0 之後就沒上過實機，未驗證的改動不要再累積。

**目前狀態**
- main 最新是 8c2e1a9（修正開音訊基地台每分鐘斷音），CI 四個 job 全過。
- 已知的明確 bug 都已修完。
- 2026-12-21 整理（使用者決定在 rc1 前做，行為不變）：`ltc_device.cpp` 按功能拆成 5 個 .cpp + `ltc_device_priv.h`（純搬移，逐行比對無增減；本機 ESPHome `ltc-node.yaml` 與原生 IDF 都編譯通過、0 警告）。文件：設計決策移到 docs/decisions.md、調查紀錄到 docs/investigations.md、省電估算到 docs/power.md、測試基準到 docs/accuracy.md、2026-12-06 實測原始紀錄到 docs/test-results/2026-12-06.md。rc1 的實機驗證會一併涵蓋這次拆檔。
- `test/hw/espnow_bench` 的 R2b 工具（25f0f94）**還沒編譯過**。它不在 CI 裡，要在 Mac 上 `esphome compile bw-tx-phy.yaml` 和 `bw-rx.yaml`。

**階段 1：進實機前（不用硬體）**
1. 在 Mac 編譯 R2b 工具（見上），有錯就修。
2. 決定 A1 要不要在實機前做。A1 是 ESP-NOW beacon 與音訊封包加 `sync_group` 雜湊。
   - 性質：功能沒做完整（目前只有設定封包分組；同頻道兩台基地台時，node 會在兩台之間切換）。
   - 要改封包格式、版本號加一，新舊韌體不能混用；所以要做就在實機前做，否則要重測。
   - **等使用者決定。**
3. 標 v0.5.0-rc1（使用者在 GitHub 執行 Release workflow，勾 prerelease）。

**階段 2：韌體實機驗證（對應 rc1，使用者動手）**
- 順序：F1 → R2b → F2 → F3 / AU（見下方「統一實測階段」與 functional-tests.md）。
- F1 從開機冒煙確認開始。

**階段 3：依結果決定，再發 v0.5.0**
- 音訊 PHY 速率改 802.11n 的哪一階 MCS（依 R2b）。
- `resync_interval` 等預設值。
- `auto` 改為預設，`examples/ltc-master.yaml` 併入 `ltc-node.yaml`。
- 熱點重開不跳號要不要做（看 F1 的實際行為）。

**硬體軌（與階段 2、3 平行，對應 hw-carrier-v0.4）**
- H1–H3、PCB 打樣、外殼試印。
- 跟著 H3 電流量測一起做的新增項目：上線期間 `MAX_MODEM` 省電選項、周邊時脈診斷 log。

**新增項目（v0.5.0 之後，未排程）**

| 項目 | 說明 |
|---|---|
| A2 找不到基地台時逐頻道搜尋 | 固定頻道、沒有熱點名稱的 node 目前會守在錯的頻道上一直等 |
| B1 改用硬體接收時間戳 | 需要持續把 `rx_ctrl.timestamp` 換算到 esp_timer，並偵測偏移跳動 |
| B2 熱點重開時 timecode 不跳號 | 見 docs/models.md 待定項目 |

暫緩：DFS 降頻、FEC / 時間分散冗餘、LE Audio、S/PDIF 輸出（見 [docs/decisions.md](docs/decisions.md)）。


## 功能狀態

實作、編譯（CI / Mac 本機）與主機測試除括號註明外都是 ✅（本機 CI `tools/local_ci.sh` 也已跑過）。實機欄 ✅ 只依使用者數據；⬜ 未驗證。

| 功能 | 實機 |
|---|---|
| LTC 編碼 24 / 25 / 29.97DF / 30（RMT 輸出；與 libltc 逐位元一致） | ⬜ |
| 熱點 beacon TSF 對時（被動、只收不發；24 h 模擬未涵蓋 TSF 擷取與排程膠水） | ✅ 第 2 項約 29 s 鎖定；R3 熱點中斷後恢復 |
| 省電排程（開機 12 s + 1/5/15 min 校正 + 定期對時） | ✅ R1、R4、第 5 項 log 有 1、5、15 分鐘校正窗 |
| 溫度補償 + 曲線存 flash（模擬用假設曲線） | ✅ R4：學到、存檔、重開讀回相同係數 |
| 混合版：上線 30 min / 改設定後 2 min → 省電；USB / 充電 / OTA 保持上線（切換本身未在主機測試涵蓋） | 部分：已看到進省電（第 5 項、R3）；USB / 充電回上線待第 4 項 |
| ESP-NOW 設定同步（fps / jam / 對時間隔 / 上線時間） | ✅ 第 5 項：fps 傳到省電中的 node、重開讀回 |
| ESP-NOW master 模式（`time_id` 當天時刻） | ✅ R1（`time_id` 未測） |
| 混合版 Always Online；選項 `power_mode`（hybrid / low_power / always_online，取代兩份舊 YAML） | ⬜ 第 9 項 |
| `log_stats` 狀態行 | ⬜ 第 10 項（已在用，未正式檢查） |
| 對時視窗提早結束 | 部分：開機到鎖定 29.3 → 26 s；常規窗筆數待第 11 項 |
| 鎖定門檻 0.5 ms 鎖定 / 2 ms 失鎖 | ✅ 修正後 R3 熱點版重新鎖定 |
| 重構：參數介面（`ltc_params.h`）、裝置層（`ltc_device`）與 ESPHome 解耦；LED / 電池搬進元件 | ⬜ 行為應不變、沿用既有存檔，待燒錄確認 |
| 原生 ESP-IDF 韌體（`firmware/idf`，Kconfig、NVS、JSON 設定檔、USB 序列埠指令） | ⬜ |
| 依晶片分檔的 release、ESP Web Tools manifest、`boards/`、硬體獨立發版（`hw-*`）；v0.4.0 Release 成功 | 瀏覽器 / 網頁燒錄需 GitHub Pages（Pages workflow 未跑）；Hardware release 未跑過 |
| 低電量保護、LED 閃燈、沒人連線早點下線、時刻當 timecode（`time_of_day`） | ⬜ 第 17–20 項 |
| 角色 receiver / base、時間來源 hotspot / espnow / wifi 為每台執行期選項；ESP-NOW 接收器也有上線 / 省電；上線連不到 Wi-Fi 滿 2 分鐘進省電 | ⬜ 第 12、13 項 |
| 接收器 `source: auto`（同窗聽熱點與基地台，熱點優先；預設仍 hotspot）；基地台自動切換（有熱點跟熱點並轉播，沒有就自己當時鐘） | ⬜ |
| 音訊參考軌第 1 步：主機端 `audio_core.h`（`test_audio`：相位 1 樣本內收斂、5 % 掉包冗餘救回 97 %） | — 第 2 步才上裝置 |
| 音訊參考軌第 2 步：韌體（選項 `audio`；基地台送 SBC 測試訊號、接收端 GPIO7 PDM 輸出） | ⬜ AU1–AU4 |
| mic / line 軟體切換；`tools/ltc_compare.py` | ⬜ |
| 底板 PCB v0.4（JLCPCB 檔案，選用）／3D 列印外殼（選用） | ⬜ 未打樣 / 未試印 |

## 測試基準（主線 LTC，暫定）

LT-1 – LT-12 與 4 h 錄音的等價換算已移到 [docs/accuracy.md](docs/accuracy.md#測試基準主線-ltc暫定)。

## 路線圖

### 階段 1：功能測試（依序進行）

硬體用 XIAO ESP32C3 加洞洞板或麵包板（[docs/hardware.md](docs/hardware.md)）；開發期可用免元件接線。功能測試是證明功能會動，不量誤差（誤差放階段 2）。每項的準備、步驟、預期 log、通過條件與詳細實測紀錄都在 [docs/functional-tests.md](docs/functional-tests.md)（原始數據：[docs/test-results/2026-12-06.md](docs/test-results/2026-12-06.md)）；這裡只打勾、附一行摘要。

- [ ] **1. LTC 輸出**：單顆 node 的 LTC 接錄音機，確認 timecode 與 fps 正確（Resolve 或 `ltc_compare.py`）。
- [x] **2. 熱點對時**：2026-12-06 接天線後兩顆約 29.3 s 鎖定（v0.3.0 提早結束視窗後 26 s）。詳見 functional-tests.md。
- [ ] **3. 兩顆同步**：兩顆接立體聲左右聲道錄 ≥ 30 分鐘，用 `ltc_compare.py` 記下 offset 範圍與 trend。
- [ ] **4. 混合版切換**：上線 → 省電 → 插 USB 回到上線，LTC 全程不中斷（可與第 3 項同時錄）。
- [x] **5. 設定同步**：2026-12-06 改 fps 傳到省電中的 B（約 9.5 分鐘後），重開機都讀回。詳見 functional-tests.md。
- [~] **6. OTA**：略過專門測試（ESPHome 內建；只多一個「OTA 中不進省電」旗標），實際使用時順便確認。
- [ ] **7. 輸出電平**：功能測試階段只確認切換 mic / line 後 LTC 能解碼、設定重開機後保留；電壓（mic 約 15 mV p-p、line 約 0.6 V p-p）等統一量測時再量。
- [ ] **8. 麥克風直通雜訊**：麥克風接好不出聲，比較 node 關機 / 自己跑 / 對時中三段的右聲道底噪。
- [x] **R1. ESP-NOW 對時**：2026-12-06，每窗 30／30 筆 beacon，1、5 分鐘校正成功。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。
- [x] **R2. ESP-NOW 頻寬基準**：2026-12-06，1M 灌滿約 0.54–0.78 Mbps、MCS7 約 3.1–14.2 Mbps；OFDM 近距離掉包 0.5–1.2 %（待 R2b）。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。
- [ ] **R2b. PHY 速率 × 訊號強度 × 發射功率掃描**（音訊封包 1322 B、54 包/秒，判斷 OFDM 掉包是否為接收飽和）：工具 `test/hw/espnow_bench` 的 `phy` / `sat` suite（2026-12-08，**尚未編譯驗證**）；步驟見 functional-tests.md R2b；結果決定音訊預設速率。
- [x] **R3. 參考中斷與恢復**：2026-12-06，ESP-NOW 與熱點版都通過（熱點版找到 BSSID bug，7934855 修正）。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。
- [x] **R4. 溫度補償功能**：2026-12-06，學到溫度項、30 分鐘存檔、重開讀回相同係數。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。
- [x] **R5. ESP-NOW 時間戳**：2026-12-06，硬體接收戳抖動約 4–8 µs。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。
- [x] **A1. 編解碼跑分**：2026-12-06，SBC 約 10 % CPU、Opus 編碼 36–42 %、LC3 不採用。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。
- [x] **A2. 編解碼的時間細節**：2026-12-06，SBC bitpool ≥ 20 邊緣誤差約 ±1 µs；Opus 要約 96 kbps。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。
- [x] **A3. ESP-NOW 音訊保護掃描**：2026-12-06，冗餘 / 重送把 5 % 隨機掉包降到 1 % 以下，對連續掉包無效。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。
- [x] **A4. 時間分散冗餘**：2026-12-06，11M 夾前 2–3 包使 20 ms 連續掉包從約 5 % 降到 0.3–0.7 %。詳見 [test-results/2026-12-06.md](docs/test-results/2026-12-06.md)。

### 階段 1b：韌體功能測試（依韌體版本；硬體到位時一次做）

尚未實機測的韌體項目集中成一次實測，用 `tools/hwtest.py` 跑，結果記在**韌體版本**上（目前 v0.4.0）。總覽、順序、每項的腳本檢查見 [docs/functional-tests.md#統一實測階段2026-12-07-起](docs/functional-tests.md#統一實測階段2026-12-07-起)；實機狀態只依該次的 `results.md` 與 log 標 ✅。

- [ ] **批次 F1**：兩塊 XIAO + 手機熱點 + Mac（全部可腳本）：開機冒煙確認（含第 2 項 regression）、5、R1、9、9b、10、11、12、13、14、15、16、19、20；R4 用新韌體重跑（不在腳本內）。
- [ ] **批次 F2**：錄音介面 / 立體聲錄音機（`ltc_compare`）：第 1、3、4 項。

### 階段 1c：電路與硬體測試（依硬體版本；每改一版硬體重做）

電路與 PCB / 外殼的測試獨立於韌體，結果記在**硬體版本**（`hw-*` tag + 板子設定檔，目前待測 `hw-carrier-v0.4` = `boards/xiao-esp32c3-carrier-v0.4.json`），`tools/hwtest.py --track hw` 支援可腳本化的部分。見 [docs/functional-tests.md#電路與硬體測試依硬體版本](docs/functional-tests.md#電路與硬體測試依硬體版本)。

- [ ] **批次 H1**：載板 + 可調電源供應器：第 17 項低電量門檻、電池電壓讀值準確度、USB / 充電偵測腳、第 18 項 LED 閃燈亮法與亮度。
- [ ] **批次 H2**：示波器 / 錄音介面：第 7 項輸出電平、第 8 項麥克風直通雜訊（統一量測）。
- [ ] **批次 H3**：電流計 / 外殼 / PCB：耗電（對應階段 2 的電流項目）、外殼連接器位置、「選用：硬體打樣」的 PCB 檢查項目。

### 階段 2：量測基準（現行設定，作為之後優化的比較基準）

- [ ] **電流**：電池端接 USB 電流計，量 80 MHz 下 ltc_gen 正常 / 拿掉 ltc_gen / 拔掉 LED 三種情況，以及對時視窗、混合版上線期間的電流。
- [ ] **周邊時脈診斷**：加一行 log，進入省電模式時印出 `SYSTEM_PERIP_CLK_EN0/EN1` 和 Wi-Fi 時脈暫存器（程式碼靜態檢查已做，見 [docs/investigations.md](docs/investigations.md)）。
- [ ] **漂移與抖動**：用 `ltc_compare.py` 記錄每次對時時量到的偏差（= 上一段的實際漂移）與幀邊緣抖動。
- [ ] **溫度補償實測**：先在不同溫度下跑定期對時學曲線 → 改成只校正一次、關掉熱點跑數小時，中間換幾次環境（室內 ↔ 室外）→ 重開熱點，看重新對時那一刻的跳動量。
  - 只在要拉長對時間隔時才需要。外推限制、剔除快速變溫樣本、略過存檔 log 已在 432f905 實作，效果待實測。基準係數見 [docs/decisions.md](docs/decisions.md) 2026-12-06。

### 階段 3：省電優化（每一步都要確認仍守得住 15 ms）

- [ ] **動態降頻（DFS）**：閒置降頻、Wi-Fi 開時自動升頻；預設關閉，用 YAML 選項開啟；預期（估計）約 15 mA → 9–11 mA（40 MHz）。**暫緩**（2026-12-07，使用者決定：效益估計不高）。做法與要實測的項目見 [docs/power.md](docs/power.md)；預估電流表也在那裡。
- [x] **沒人用就早點下線**（`online_idle_timeout` 預設 5 分鐘）、**鎖定 LED 閃燈**（`led_mode: blink`，每 2 秒閃 60 ms）、**低電量保護**（3.5 V 警告、3.3 V 停止輸出並深睡）：2026-12-07 實作，尚未實測（第 17–20 項）；細節見 [docs/decisions.md](docs/decisions.md)。
- [ ] **無線電依需要開**：對時視窗收到足夠 beacon 就提早結束已做（v0.3.0）；待做：對時間隔依「預估累積誤差」排程（用每次對時的漂移加溫度變化估殘餘 ppm，預估誤差達約 5 ms 前對時；溫度劇變提早對時）。
- [ ] 依實測決定 `resync_interval` 等預設值（以最差情況為準）。

### 階段 4：新功能

- [x] **熱點模式的 time-of-day timecode（`time_of_day`）**（2026-12-07 實作，尚未實測）：LTC 數字等於當天時刻，時間來源沿用 ESPHome `time:`（`sntp` 或 `homeassistant`）；上線中的節點每分鐘比對群組起點與當天時刻，差超過 2 幀就把起點當同步設定發出（「重新錨定起點」，見 [docs/decisions.md](docs/decisions.md) 2026-12-07）；沒有 SNTP 時維持 TSF 換算的 timecode。原本的線性換算設計（TOD = a + b·TSF）已被取代，記在 [docs/investigations.md](docs/investigations.md)。

### 選用：硬體打樣（功能測試完成後再決定）

檢查清單已移到 [hardware/README.md](hardware/README.md#打樣前後的確認選用)；全部未做。

## 之後可能做

- RMT 連續串流：改用 callback / simple encoder 讓輸出成為不中斷的長交易，消除交易之間約 10 µs 的空檔（目前輸出路徑裡唯一不由 tick 數學決定的部分）。看階段 2 的抖動數據再決定。
- C6 LP 核心產生 LTC（主核心深睡，LP 核心用 XTAL_D2 時脈翻 LP IO）：理論上可降到數 mA，但需換晶片、改純 ESP-IDF、重畫底板。只有「200 mAh 撐 24 小時」成為需求時才考慮，先做最小實驗量電流與頻率準度。
- XIAO ESP32-C5（雙頻 Wi-Fi）：如果熱點必須設 2.4 GHz 造成困擾再評估（需確認 ESPHome 支援、5 GHz 下的 TSF 行為、另購雙頻天線）。
- 23.976 fps
- 讓上線中的 node 回報其他 node 的狀態（目前省電中的 node 不發射，所以看不到）
- ESP Web Tools 網頁一鍵燒錄頁面（類似 Athom）

## 音訊參考軌模式（規劃中，設計見 [docs/audio-reference.md](docs/audio-reference.md)）

L 軌照舊 LTC，R 軌放 ESP-NOW 廣播來的導播音當參考軌；沿用 XIAO C3、不加模組（I2S PDM + RC 濾波）；音訊固定延後 D 播出。編碼、速率、保護方式的決定見 [docs/decisions.md](docs/decisions.md)；排在階段 4 之後。第 1、2 步已實作，待測項目：

- [ ] 統計超過延遲 D 才到的封包（`primary>D`、late、lost、margin min）的實機數據。
- [ ] 實機試聽掉包補償（重複上一包加交叉淡化）；master 送出鎖（`tx_acquire_`）實機確認。
- [ ] node 在 Wi-Fi 常開接收時的解碼負擔，以及降到 80 MHz 是否跑得動。
- [ ] 音訊模式下 LTC 的相位抖動是否仍在預算內（RMT 與 I2S 共存）。
- [ ] 散熱：裸板無線電滿載 90 秒內超過 80 °C；音訊模式無線電常開，外殼要留意。
- 硬體接收時間戳換算見交接的 B1（不是 bug）。

## 預估數字與調查紀錄

- 預估電流等數字：[docs/power.md](docs/power.md)。
- 調查紀錄（過熱、天線、BSSID 卡住、locked 門檻、開音訊基地台斷音等）：[docs/investigations.md](docs/investigations.md)。

## 已知限制

- 所有 node 必須用同一個 2.4 GHz 熱點；熱點重開會讓 timecode 跳號。
- master 重開機也會讓 timecode 跳號（master 從 start_timecode 重新開始）。
- 同步來的設定（fps、對時間隔、上線時間）優先於各 node 的 YAML 值。
- iPhone 熱點在沒有裝置連線時可能隱藏，Android 要關掉自動關閉熱點。
- 純省電版的熱點名稱是編譯時決定的；混合版可以在上線時學到熱點名稱。
- 一般 USB 充電器（沒有資料連線）要接分壓到 GPIO10 才偵測得到。
- 熱點模式目前的 timecode 不是當天時刻（見階段 4）。


## 設計決策紀錄

全部移到 [docs/decisions.md](docs/decisions.md)。不要推翻裡面的決定，除非使用者明確要求；要改就在那張表加一列新的決策與原因。
