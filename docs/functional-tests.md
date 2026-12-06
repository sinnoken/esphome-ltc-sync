# 功能測試

功能測試的唯一入口：環境準備、每一項的步驟與通過條件、實測紀錄都在這份。進度總表在 [PROGRESS.md 階段 1](../PROGRESS.md)，那裡只打勾、附一行摘要，細節記在本文最後的「實測紀錄」。

## 原則

- **功能測試是證明功能會動，不是量誤差。** 每項只看「有沒有動作、log 對不對」。精度、漂移、溫度補償的效果、耗電等數值放到 [PROGRESS.md 階段 2（量測基準）](../PROGRESS.md)。
- 例外：**頻寬基準（R2）** 現在就量，因為之後的音訊參考軌和任何無線電設定變更都要拿它來比。量測時順便記晶片溫度，只當參考。
- **實機狀態只依實測數據或 log 標 ✅**；模擬或編譯通過不算。
- 每一項記下：日期、韌體（commit 或版本）、硬體、手機型號、結果與 log 摘要。

## 準備

### 硬體

- 兩塊 **Seeed XIAO ESP32C3**。
- ⚠️ **一定要接天線。** XIAO ESP32C3 板上沒有天線，只有 U.FL 座（USB 旁邊），要接盒子附的軟性天線，壓到「咔」一聲。沒接天線時 Wi-Fi 只剩幾公分的距離：2026-12-06 第一次實測，熱點只收到 -80 到 -88 dBm、一直斷線，ESP-NOW 一筆都收不到。U.FL 不耐反覆插拔，接上後盡量不要再拔；天線攤平，不要折、不要壓在板子或金屬下。
- 接線：開發期不用任何電阻電容，見 [verify.md 的免元件接線](verify.md#開發期的免元件接線只做功能測試)。只測無線與時脈（R1–R4、第 2 項）時，什麼都不用接，USB 就好。

### 編譯與燒錄

- 用和 CI 相同的 ESPHome 版本（`.github/workflows/ci.yml` 的 `ESPHOME_VERSION`）。根目錄 YAML 用本機元件：`esphome -s ltc_source components run ltc-node.yaml`。
- **熱點帳密不要進 repo。** 本機測試檔放在 repo 裡的 `local/`（已在 `.gitignore`）：把 `ltc-node.yaml` 複製成 `local/hotspot-test.yaml`，在 `wifi:` 下加 `ssid` / `password`，編譯時用 `esphome -s ltc_source ../components run local/hotspot-test.yaml`。`tools/serial_log.py` 的 log 檔（`log_*.txt`）也不會進 repo。
- 網路擋 github.com 時（ESP-IDF 框架和工具都從 GitHub Release 下載）：
  - 工具改走 Espressif 鏡像：`export IDF_GITHUB_ASSETS="dl.espressif.com/github_assets"`。
  - 框架檔 `esp-idf-v<版本>.tar.xz`（`esphome-libs/esp-idf` 的 Release）從別處下載後，本機開一個 HTTP 伺服器，指給 ESPHome：`export ESPHOME_IDF_FRAMEWORK_MIRRORS="http://127.0.0.1:8765/esp-idf-v{VERSION}.tar.xz"`。
  - 裝好一次後就不用再下載。
- 燒錄 factory 檔：`esptool --chip esp32c3 -p <port> write-flash 0x0 .esphome/build/<name>/build/firmware.factory.bin`（換韌體類型時加 `--erase-all` 清掉舊設定）。

### 看 log

- 同時錄多塊：`python3 tools/serial_log.py <秒數> <port A> <port B>`，寫成 `log_A.txt`、`log_B.txt`，每行前面是電腦的時間。
- ⚠️ **電腦時間只能看「發生了什麼」，不能拿來量兩塊之間差多少**（USB 與作業系統延遲有 ms 等級的抖動）。兩塊的時間差要用錄音（`ltc_compare.py`）或硬體打點量。
- 打開序列埠時 C3 可能會重開機一次，開機 log 也會被錄到。
- ESPHome 2026.10 起，感測器數值**不會**印在 DEBUG log 上（只送 HA / 網頁）。要在序列埠看 ppm、對時誤差、溫度，在本機測試檔的感測器加上：

  ```yaml
    ppm:
      name: "Clock Error"
      filters:
        - throttle: 10s
      on_value:
        - logger.log:
            format: "CAL ppm=%.3f"
            args: [x]
            level: INFO
  ```

  `sync_error`、`phase_error`、`temperature` 同樣做法。

## 測試項目

| 編號 | 項目 | 狀態 |
|---|---|---|
| 1 | LTC 輸出 | ⬜ |
| 2 | 熱點對時 | ✅ 2026-12-06（當時沒接天線，接上後再確認一次） |
| 3 | 兩顆同步 | ⬜ |
| 4 | 混合版切換 | ⬜ |
| 5 | 設定同步 | ⬜ |
| 6 | OTA | ⬜ |
| 7 | 輸出電平 | ⬜（電壓屬統一量測） |
| 8 | 麥克風直通雜訊 | ⬜（統一量測） |
| R1 | ESP-NOW 對時 | ✅ 2026-12-06 |
| R2 | ESP-NOW 頻寬基準 | ✅ 2026-12-06（基準已記錄） |
| R3 | 參考中斷與恢復 | ⬜ |
| R4 | 溫度補償功能（讀值、存、讀回） | ⬜ |
| R5 | ESP-NOW 時間戳（兩段式與硬體接收時間） | ✅ 2026-12-06 |
| A1 | 編解碼在 C3 上跑不跑得動（實驗 1） | ✅ 2026-12-06（品質聆聽待做） |
| A2 | 編解碼的時間細節（LTC 壓力測試） | ✅ 2026-12-06 |

### 1. LTC 輸出

- 步驟：單顆 node 照免元件接線接 line-in，錄 1–2 分鐘；用 DaVinci Resolve 的 *Update Timecode from Audio Track*，或 `ltc_compare.py`（同一顆接左右兩聲道）解碼。
- 通過：解得出連續的 timecode，fps 和設定一致（24 / 25 / 29.97DF / 30 各試一次，可在 HA 的 Frame Rate 切換）。

### 2. 熱點對時

- 步驟：開手機熱點（2.4 GHz；iPhone 要開「最大化相容性」，並停在個人熱點畫面），node 開機，看序列埠。
- 預期 log：
  - 純省電版：「Hotspot '…' on channel …」→「Initial sync done, free-running」。
  - 混合版（上線中，已連上熱點）：直接出現「Initial sync done, free-running」（沿用 Wi-Fi 連線的頻道，不會印 Hotspot 那行）。
  - 兩者 LED 都會亮。
- 通過：開機後約 30 秒內鎖定（LT-2）。
- 失敗時常見 log：「Hotspot '…' not found (2.4 GHz? hotspot screen open?)」、「No beacons from hotspot '…' yet」；混合版連不上時是 Wi-Fi 的「No matching network found」或「Probe Request Unsuccessful」（熱點沒開、不在 2.4 GHz，或沒接天線）。

### 3. 兩顆同步

- 步驟：見 [verify.md「兩顆比對步驟」](verify.md#兩顆比對步驟) 與 `ltc_compare.py`，錄 30 分鐘以上。
- 供電：要測省電模式下的同步，進省電的那顆不能接電腦 USB（會一直上線）。用電池，或沒有資料線的行動電源 / 充電器供電，共地靠音訊線的 Sleeve；或在本機測試檔的 `ltc_gen:` 暫時設 `usb_keeps_online: false`，就能邊看 log 邊進省電。
- 通過：`matched frames` 接近 100 %；offset 的峰對峰值遠小於 15 ms（定期對時下應在 1 ms 以內）。
- 順便檢查：錄超過 30 分鐘，對照 log 的「Saved temperature model」時間點，看 offset 在那一刻有沒有尖峰或掉幀（寫 flash 時中斷會被延後，見 PROGRESS.md「調查紀錄」）。

### 4. 混合版切換

- 步驟：混合版開機上線 → 在 HA 按「Enter Low Power」（或等 `online_timeout`）→ 插上電腦 USB。可和第 3 項同時錄。
- 供電：測試開始時不能接電腦 USB（見第 3 項），最後一步才插上，確認它回到上線。
- 預期 log：「Entering low-power mode (hotspot '…', channel …)」→「Going online (Wi-Fi, API, OTA)」。
- 通過：LTC 錄音在切換前後不中斷、不跳號；省電時 HA 顯示裝置離線。

### 5. 設定同步

- 步驟：兩顆都上線，在 A 的 HA 改 Frame Rate；再讓 B 進省電，在 A 改一次，等 B 下一次對時。
- 預期 log：A「Settings changed locally -> rev N, broadcasting」，B「Adopting settings rev N from …」。
- 供電：B 要進省電，同第 3 項。
- 通過：B 套用新的 fps（省電中的最慢一個對時間隔內）；兩顆重開機後設定仍在（「Restored synced settings rev N」）。設定改完會立即寫入 flash，直接斷電再開也應保留。

### 6. OTA

- 步驟：混合版上線期間，用 ESPHome Dashboard 或 `esphome run` 走 OTA 更新一次。
- 通過：更新成功、重開機後正常鎖定；OTA 進行中沒有進入省電。

### 7. 輸出電平

- 功能測試只確認 HA 的 Output Level 切換 mic / line 後 LTC 仍能解碼，且重開機後設定保留。免元件接線時，切到 line 後輸出會換到 GPIO6、GPIO5 變高阻抗，所以把 GPIO5 和 GPIO6 短接後再進 line-in（沒在輸出的那支是高阻抗，可以直接並接）。
- 電壓（mic 約 15 mV p-p、line 約 0.6 V p-p）需要正式的輸出級（[hardware.md](hardware.md)），屬於統一量測。

### 8. 麥克風直通雜訊

- 屬於實體量測，等電路穩定後統一做；方法見 [hardware.md 的驗證方法](hardware.md)。

### R1. ESP-NOW 對時

- 設定：A 跑 master（[examples/ltc-master.yaml](../examples/ltc-master.yaml)；用 XIAO 時把 `board` 改成 `seeed_xiao_esp32c3`、`pin` 改成 `GPIO5`、拿掉 GPIO37 的 Jam 按鈕），B 跑 [examples/ltc-node-espnow.yaml](../examples/ltc-node-espnow.yaml)。兩邊同頻道（預設 1）。
- 預期 log：B「Initial sync done, free-running」；之後 1、5、15 分鐘各對時一次，再每 `resync_interval` 一次。master 沒開時 B 每次對時窗結束印「No master beacons received yet (channel 1)」。
- 通過：B 鎖定；每個 3 秒的對時窗收到接近 30 筆 beacon（master 每秒 10 筆）。

### R2. ESP-NOW 頻寬基準

- 工具：[test/hw/espnow_bench](../test/hw/espnow_bench)。A 燒 `bw-tx.yaml`、B 燒 `bw-rx.yaml`（在那個資料夾裡 `esphome run`），錄 log 至少 3 輪（一輪 12 種情境、約 72 秒），再 `python3 bwsum.py log_B.txt` 彙整成表。
- 情境：
  - 灌滿（送完一筆、等送出回呼就送下一筆）：PHY 速率 1M / 11M / 24M / MCS7，酬載 250 B 與 1470 B（ESP-NOW v2 上限）。
  - 固定節奏：100 筆/秒 × 250 B（200 kbps）、50 筆/秒 × 1000 B（400 kbps），各在 1M 與 24M。
  - 都是廣播（沒有 ACK、沒有重送），所以掉包率就是鏈路本身的掉包。
  - 兩塊每 5 秒印一次晶片溫度（「TEMP」），只當參考。
- 記錄：每種情境的掉包率、實際吞吐量、每秒筆數、RSSI；兩塊距離與擺放。
- 這是基準，不設通過門檻；之後改無線電設定、加音訊串流時重跑同一套比較。

### R3. 參考中斷與恢復

- 步驟（ESP-NOW）：R1 鎖定後拔掉 master 的電源 1 分鐘以上再接回（master 重開機會換 session）。
- 步驟（熱點）：第 2 項鎖定後關掉手機熱點 1 分鐘以上再打開（BSSID、頻道可能改變）。
- 預期：中斷期間 node 印對時失敗（「Sync window failed, retrying in 60 s」或等待 master / 熱點的訊息），LTC 持續輸出；參考回來後在下一次對時窗重新鎖定。
- 通過：不用重開 node 就自己接回來。

### R4. 溫度補償功能

- 步驟：node 鎖定後持續跑 30 分鐘以上，再重開機一次。
- 預期 log：開機後約 30 分鐘「Saved temperature model c0=… c1=… c2=…」；重開機後「Loaded temperature model c0=…」，數值和存的一致。溫度讀值（`temperature` 感測器）有在更新。
- 通過：會存、會讀回。補償效果好不好屬於階段 2。

### R5. ESP-NOW 時間戳

- 目的：驗證 [audio-reference.md](audio-reference.md) 待確認的兩項：`rx_ctrl.timestamp` 能不能用、是哪個時間基準；兩段式修正用的發送回呼時刻有沒有 µs 精度。並確認在接近音訊串流的負載下，對時仍然成立。
- 工具：[test/hw/espnow_ts](../test/hw/espnow_ts)。A 燒 `ts-tx.yaml`、B 燒 `ts-rx.yaml`，用 `tools/serial_log.py` 錄兩塊的 log。
- 做法：
  - TX 一次只送一筆（等上一筆的送出回呼回來才送下一筆），每筆帶上一筆的送出請求時刻與送出回呼時刻。
  - RX 對每筆封包蓋兩個戳：接收回呼開頭的 esp_timer（軟體），和 `rx_ctrl.timestamp`（硬體）。
- 6 個階段，每段 10 秒：10 筆/秒 × 64 B 1M（和現在的 beacon 一樣）、50 筆/秒 × 250 B 1M、100 筆/秒 × 250 B 1M、灌滿 250 B 1M、50 筆/秒 × 1000 B 11M、灌滿 1470 B 11M。
- 指標：
  - hw-cb / sw-cb 殘差：RX 的硬體 / 軟體戳減掉 TX 回呼時刻，扣掉一條直線（兩顆晶振的速率差）後剩下的，就是每個 RX 戳相對 TX 回呼時刻的抖動。
  - sw-hw：兩種 RX 戳的差，看時間基準的偏移。
  - TX cb-req：送出請求到回呼的延遲（排隊 + 空中時間 + 回呼延遲）。
- 通過：這是基準，沒有硬門檻。抖動要遠低於 15 ms 預算，而且不能隨負載變大。

### A1. 編解碼跑分

- 目的：量 SBC、Opus、LC3、IMA-ADPCM 在 XIAO ESP32C3 上的 CPU、記憶體、幀大小，決定音訊參考軌（[audio-reference.md](audio-reference.md) 實驗 1）能用哪些編碼。
- 工具：[test/hw/codec_bench](../test/hw/codec_bench)。只要一塊板子，Wi-Fi 關閉；在那個資料夾裡 `esphome run codec-bench.yaml`，再用 `python3 tools/serial_log.py 200 <port>` 錄約 200 秒的 log，找 `RESULT` 開頭的行。
- 條件：160 MHz、每種設定跑 3 秒、2 聲道 16-bit。測試訊號 L：5 個單音加白噪音（-26 dBFS），R：階梯單音加同準位白噪音。
- `RESULT` 欄位：
  - 每幀位元組數、幀長、碼率：實際要在空中送的量。
  - enc % / dec %：編碼 / 解碼耗時除以真實時間（CPU 佔用）；max：單幀最慢的一次，決定緩衝與延遲下限。
  - heap：編碼器 + 解碼器占用的記憶體。
  - SNR L / R：解碼後對原始訊號、對齊延遲與增益後的波形訊噪比。
  - loss=5：隨機丟 5% 的幀；解碼器有 PLC 就用 PLC，沒有就播靜音。
- ⚠️ **SNR 的限制**：波形 SNR 只對 SBC / ADPCM、以及同一種編碼的不同設定之間比較有意義。Opus 和 LC3 會用感知方式取代噪音，聽起來沒問題波形 SNR 也會很低（例如 Opus 32 kbps 是負值）。音質要靠聆聽或感知指標判斷。
- 通過：CPU 與記憶體要留餘裕給 node 上的 Wi-Fi 加 LTC。粗略標準：解碼 ≤ 約 30–40%（依 audio-reference.md 實驗 1）。

### A2. 編解碼的時間細節

- 目的：把我們自己的 25 fps LTC 放在左聲道，經過編解碼後，檢查每一個邊緣的時間有沒有被保留，以及掉包會怎樣。回答「編解碼留不留得住尖銳的暫態與時間細節」。**這不是產品路徑**：音訊模式下 node 用 RMT 在本地產生 LTC 直接從 L 輸出，LTC 不會經過編解碼；這裡是故意用方波（有尖銳邊緣和很多諧波）當壓力測試。
- 工具：[test/hw/codec_bench](../test/hw/codec_bench) 的 `codec-bench-ltc.yaml`（`ltc_left: true`）。做法同 A1：`esphome run codec-bench-ltc.yaml`，錄 log，找 `RESULT` 與 `LTC` 開頭的行。條件：160 MHz、Wi-Fi 關閉、每種設定 3 秒。
- L 聲道是產品用的 `ltc_core.h` 編碼器做出的 25 fps LTC（方波、半滿幅、無噪音）；R 聲道同 A1。
- `LTC` 行欄位：
  - 找到的邊緣數 / 預期邊緣數，漏掉（missed）、多出（extra）的邊緣數。
  - 邊緣誤差：解碼後 L 每個邊緣（過零加遲滯、內插）對原始邊緣時間，扣掉固定的編解碼延遲後的 std 與範圍。
- 通過：沒有門檻，是基準。邊緣誤差要遠低於 15 ms 預算（這項看的是暫態保真度，不是同步）。
- 這次的波形 SNR 因為 L 是方波，不能跟 A1 比，不列。

## 實測紀錄

### 2026-12-06：第一次實機（兩塊 XIAO ESP32C3）

環境：兩塊 XIAO ESP32C3（A：MAC 1c:db:d4:ee:c8:58，B：ac:27:6e:82:52:bc），都插在同一台 Mac 的 USB 上，免元件、沒接任何輸出。韌體 main（`8333154`，Mac 本機用 ESPHome 2026.10.2 編譯）。

**第 2 項 熱點對時（✅，但當時沒接天線）**

- 混合版加本機熱點帳密。兩塊都連上熱點，開機約 29 秒後印出「Initial sync done, free-running」。手機型號未記錄。
- 熱點訊號只有 -80 到 -88 dBm，每隔幾分鐘斷線重連；事後發現是兩塊都沒接天線。
- 第一次嘗試時熱點不在 2.4 GHz 可見範圍，log 為「No matching network found」與「Probe Request Unsuccessful」。
- 斷線重連期間有「ltc_gen took a long time for an operation (79–258 ms)」警告，出現在 Wi-Fi 重連時。LTC 由 RMT 硬體送出，不受影響；接天線後是否還會出現待觀察。
- 這組的 ppm 與溫度數據（A 約 -0.3 至 +0.6 ppm、B 約 +4.4 ppm，相對手機；晶片 60–76 °C 且跳動大）是在沒接天線、Wi-Fi 一直重連下量的，**不採用**，接天線後重量。

**R1 ESP-NOW 對時（✅）**

- A：master（ltc-master.yaml 改成 XIAO，`pin: GPIO5`），B：ltc-node-espnow.yaml。
- 沒接天線：master 每秒送出 10 筆、送出全部成功，B 一筆都收不到（加了診斷計數確認是接收端完全沒收到）。
- 接上天線後：每個 3 秒對時窗收到 30／30 筆，B 印出「Initial sync done, free-running」，之後 1、5 分鐘的校正都成功。
- 參考數字（還在暖機、降溫中，不當基準）：相位誤差 RMS 約 119 µs；B 相對 A 的 ppm 估計 5.8 → 3.9 → 1.1；B 晶片溫度 57 °C 降到 34.5 °C（無線電大多關著）。
- 這次的鎖定時間不算數（中途才接天線）；乾淨的開機到鎖定時間待量。

**R2 ESP-NOW 頻寬基準（✅ 已記錄）**

條件：兩塊都接天線、放在同一張桌上（距離未記錄），頻道 1，RSSI 約 -31 dBm。3 輪以上，數值為平均（括號內為最小到最大）。

| PHY 速率 | 酬載 | 節奏 | 掉包率 % | 實際吞吐量 kbps | 筆/秒 |
|---|---|---|---|---|---|
| 1M | 250 B | 灌滿 | 0.04（0–0.07） | 541 | 270 |
| 11M | 250 B | 灌滿 | 0.00 | 1,942 | 971 |
| 24M | 250 B | 灌滿 | 0.49（0.43–0.56） | 2,873 | 1,436 |
| MCS7 | 250 B | 灌滿 | 0.70（0.59–0.93） | 3,093 | 1,546 |
| 1M | 1470 B | 灌滿 | 0.10（0–0.31） | 778 | 66 |
| 11M | 1470 B | 灌滿 | 0.05（0–0.14） | 5,267 | 448 |
| 24M | 1470 B | 灌滿 | 0.68（0.45–0.88） | 9,157 | 779 |
| MCS7 | 1470 B | 灌滿 | 0.72（0.59–0.95） | 14,209 | 1,208 |
| 1M | 250 B | 100 筆/秒 | 0.00 | 200 | 100 |
| 24M | 250 B | 100 筆/秒 | 0.67（0.60–0.80） | 199 | 100 |
| 1M | 1000 B | 50 筆/秒 | 0.00 | 401 | 50 |
| 24M | 1000 B | 50 筆/秒 | 1.20（0–2.39） | 397 | 50 |

- 發送端：所有情境送出錯誤 0、回呼失敗 0。
- 觀察（未下結論）：DSSS 速率（1M、11M）幾乎不掉包；OFDM 速率（24M、MCS7）在訊號很強（-31 dBm）、甚至只有 100 筆/秒時也有 0.5–1.2 % 掉包。可能是近距離訊號太強造成接收飽和，要在不同距離下重跑才能判斷。
- 晶片溫度（參考）：接收端 41.5 °C 持續升到 55.5 °C（無線電一直在收）；發送端 59–70 °C，跟著發送負載上下。

### 2026-12-06：R5 ESP-NOW 時間戳（同樣兩塊 XIAO ESP32C3）

條件：兩塊都接天線、放在同一張桌上，3 輪。所有階段都沒掉包、`cb_timeout` 0、`cb_fail` 0。

| 階段 | hw-cb 殘差 std | hw-cb p99 | hw-cb 峰對峰 | sw-cb 殘差 std | sw-cb p99 | sw-cb 峰對峰 |
|---|---|---|---|---|---|---|
| 10/s × 64 B, 1M | 5.7–7.8 µs | 20–34 µs | 29–42 µs | 20–30 µs | 92–218 µs | 110–243 µs |
| 50/s × 250 B, 1M | 3.5–4.3 µs | 12 µs | 31–33 µs | 11–14 µs | 33–47 µs | 198–252 µs |
| 100/s × 250 B, 1M | 4.6–6.7 µs | 14–20 µs | 40–42 µs | 10–13 µs | 25–38 µs | 165–242 µs |
| 灌滿 250 B, 1M | 4.3–4.8 µs | 11–12 µs | 29–31 µs | 8–11 µs | 20–24 µs | 215–271 µs |
| 50/s × 1000 B, 11M | 3.6 µs | 10–13 µs | 37 µs | 13–14 µs | 45–51 µs | 244–252 µs |
| 灌滿 1470 B, 11M | 3.7–4.0 µs | 11 µs | 30 µs | 8 µs | 20–21 µs | 86–206 µs |

- 硬體接收戳對發送回呼時刻：抖動約 4–8 µs（std），峰對峰 ≤ 42 µs，負載變大也沒有變差（灌滿和 10 筆/秒一樣好）。所以兩段式（TX 回呼時刻）加硬體接收戳可以到 µs 等級，[audio-reference.md](audio-reference.md) 待確認的兩項答案都是可以。
- 軟體戳（接收回呼開頭的 esp_timer）差 2–4 倍，偶有約 200 µs 的離群值，閒置的 10 筆/秒階段最明顯；仍比 15 ms 預算小約 50 倍，所以現行只有 LTC 的程式碼沒問題，但音訊模式應照設計用硬體戳。
- `rx_ctrl.timestamp` 不在 esp_timer 的時間基準上：sw-hw 是固定偏移約 -155.7 到 -157.2 ms，階段內 std 約 7–30 µs，但階段之間偏移會跳最多約 1.5 ms（原因不明；階段之間停 1 秒、流量也不同）。速率和 esp_timer 在量測誤差內一致（10 秒內斜率差 < 1.6 ppm，小於軟體戳雜訊）。所以實作要持續把硬體戳換算到 esp_timer（例如取最近幾筆 sw-hw 的中位數），並偵測偏移跳動；已列入 audio-reference.md 待確認。
- TX cb-req（排隊 + 空中時間 + 回呼）：平均 2–4.4 ms，最大到 31 ms。因為是兩段式所以不影響對時，但也證明不能在送出當下打時間戳。
- 兩塊晶振的相對速率：B 相對 A 約 -3 ppm，各階段一致。

### 2026-12-06：A1 編解碼跑分（一塊 XIAO ESP32C3）

條件：160 MHz、Wi-Fi 關閉、esp_audio_codec 2.6.2、ESP-IDF 5.5.6，每種設定 3 秒。開機時可用記憶體 243 KB；編解碼工作的堆疊 48 KB，所有設定都剩至少 15 KB；沒有錯誤。

| 編碼與設定 | 每幀 / 碼率 | 編碼 CPU（單幀最大） | 解碼 CPU（單幀最大） | 記憶體 | SNR L / R（dB） |
|---|---|---|---|---|---|
| SBC dual，48k，bitpool 12 | 60 B、2.7 ms、180 kbps | 8.4%（475 µs） | 8.5%（577 µs） | 4.0 KB | 7.6 / 19.4 |
| SBC，48k，bitpool 20 | 92 B、276 kbps | 9.2%（494 µs） | 9.2%（604 µs） | 4.0 KB | 17.1 / 22.9 |
| SBC，48k，bitpool 32 | 140 B、420 kbps | 9.9%（509 µs） | 9.8%（615 µs） | 4.0 KB | 24.3 / 30.0 |
| SBC，32k，bitpool 20 | 92 B、4 ms、184 kbps | 6.3% | 6.2% | 4.0 KB | 18.5 / 19.5 |
| SBC，16k，bitpool 20 | 92 B、8 ms、92 kbps | 3.2% | 3.2% | 4.0 KB | 12.4 / 21.5 |
| SBC，48k，bitpool 20，掉 5%（播靜音） | 同上 | — | — | — | 9.6 / 10.8 |
| Opus，48k，32 kbps，20 ms | 80 B | 36.0%（7.3 ms） | 23.8%（4.8 ms） | 56.4 KB | -4.8 / 2.5 |
| Opus，48k，64 kbps，20 ms | 160 B | 38.7%（7.9 ms） | 24.9%（5.0 ms） | 56.4 KB | 11.0 / 14.4 |
| Opus，48k，96 kbps，20 ms | 240 B | 42.2%（8.5 ms） | 26.1%（5.3 ms） | 56.4 KB | 12.4 / 15.1 |
| Opus，48k，64 kbps，10 ms | 80 B | 52.5%（5.4 ms） | 34.0%（3.5 ms） | 56.4 KB | 6.0 / 14.3 |
| Opus，24k，48 kbps，20 ms | 120 B | 34.5% | 23.1% | 56.4 KB | 12.3 / 14.6 |
| Opus，16k，32 kbps，20 ms | 80 B | 31.8% | 21.7% | 56.4 KB | -2.2 / 1.6 |
| Opus，48k，64 kbps，掉 5%（PLC 旗標） | 160 B | — | — | — | 11.0 / 14.4（**無效**，見下） |
| LC3，48k，10 ms，每聲道 40 B | 80 B、64 kbps | 158.1%（16.6 ms） | 63.6%（7.6 ms） | 33.5 KB | 13.0 / 14.7 |
| LC3，48k，10 ms，每聲道 60 B | 96 kbps | 161.7% | 65.2% | 33.5 KB | 15.4 / 15.5 |
| LC3，48k，10 ms，每聲道 100 B | 160 kbps | 163.4% | 66.7% | 33.5 KB | 18.5 / 19.4 |
| LC3，32k，10 ms，每聲道 40 B | 64 kbps | 133.4% | 41.4% | 23.8 KB | 12.7 / 14.1 |
| LC3，48k，7.5 ms，每聲道 45 B | 96 kbps | 181.8% | 77.2% | 30.4 KB | 14.9 / 15.1 |
| LC3，48k，每聲道 60 B，掉 5%（PLC） | 96 kbps | — | — | — | 10.9 / 11.4 |
| IMA-ADPCM，16k，512 B 區塊 | 31.6 ms、130 kbps | 1.8% | 1.4% | 0.2 KB | 17.9 / 19.4 |
| IMA-ADPCM，32k | 15.8 ms、260 kbps | 3.5% | 2.8% | 0.2 KB | 18.3 / 19.2 |
| IMA-ADPCM，48k | 10.5 ms、389 kbps | 5.3% | 4.2% | 0.2 KB | 20.9 / 21.3 |
| IMA-ADPCM，32k，掉 5%（播靜音） | 同上 | — | — | — | 12.2 / 12.4 |

（SBC 的 8 子頻帶、16 區塊、loudness 配置；Opus 為 AUDIO 模式、complexity 0、CBR；LC3 兩聲道、PLC 開。未列出的欄位與同系列相同或未量。）

- **Opus 掉包測試無效**：結果與沒掉包完全一樣，應是測試程式在掉包的幀仍把真實資料連同 PLC 旗標送進解碼器，解碼器照常解了。已在 A2 修正並重做（掉包時不給資料），見下。上表 Opus 掉 5% 那一列作廢。

結論：

- C3 上 SBC（編解碼各約 10%）和 ADPCM（約 5%）毫無壓力。
- Opus 可行：48 kHz 20 ms 編碼約 36–42%、解碼約 24–26%；10 ms 幀約貴 1.4 倍；要 56 KB 記憶體。
- **LC3 在 C3 上不能用**：編碼比即時慢 1.3–1.8 倍，解碼要 41–77%（C3 大概沒有浮點單元）。C3 不採用 LC3。
- 波形 SNR 只對 SBC / ADPCM 和同一編碼的設定比較有意義；Opus、LC3 以感知方式取代噪音，聽起來沒問題波形 SNR 也低（Opus 32 kbps 甚至是負值）。音質要靠聆聽或感知指標，下一步是把解碼後的音訊輸出成 WAV 傳到 Mac 聽。
- Espressif 的 SBC 解碼器只有 mSBC 模式（16 kHz 單聲道）有 PLC；兩聲道音樂要用的標準 SBC 沒有，掉的幀要自己補償，或用冗餘 / 重送保護。
- 給無線電端的幀大小：SBC 一幀 2.7 ms，一包要放好幾幀；Opus 20 ms 在 32 / 64 / 96 kbps 分別是每包 80 / 160 / 240 B；ADPCM 一區塊 512 B。
- 尚未量：Wi-Fi 接收開著時的負擔、聆聽音質。

### 2026-12-06：A2 編解碼的時間細節（同一塊 XIAO ESP32C3）

條件：160 MHz、Wi-Fi 關閉、每種設定 3 秒；L 是自家 25 fps LTC 方波（半滿幅），共 6369 個邊緣。這次也修好 Opus 掉包測試（掉的幀不給解碼器資料，只走 PLC）。

| 編碼與設定 | 漏掉 | 多出 | 邊緣誤差 std | 範圍（扣固定延遲） |
|---|---|---|---|---|
| SBC，48k，bitpool 12 | 0（6369/6369） | 0 | 7.8 µs | -8.5..20 µs |
| SBC，48k，bitpool 20 | 0 | 0 | 0.6 µs | -0.8..1.0 µs |
| SBC，48k，bitpool 32 | 0 | 0 | 0.2 µs | -0.5..0.3 µs |
| SBC，32k，bitpool 20 | 0 | 0 | 1.7 µs | -3.8..4.7 µs |
| SBC，16k，bitpool 20 | 0 | 0 | 2.3 µs | -8.8..11 µs |
| SBC，48k，bitpool 20，掉 5%（播靜音） | 354 | 62 | — | — |
| Opus，48k，32 kbps，20 ms | 0 | 844 | 40 µs | -130..114 µs |
| Opus，48k，64 kbps，20 ms | 0 | 17 | 15.6 µs | -113..121 µs |
| Opus，48k，96 kbps，20 ms | 0 | 1 | 7.0 µs | -105..41 µs |
| Opus，48k，64 kbps，10 ms | 0 | 6 | — | — |
| Opus，24k，48 kbps | 0 | 19 | 20 µs | -108..130 µs |
| Opus，16k，32 kbps | 301 | 195 | 32 µs | -98..134 µs |
| Opus，48k，64 kbps，掉 5%（PLC，修正後） | 589 | 618 | — | — |
| LC3，每聲道 40 B（C3 已捨棄） | 0 | 2 | 13 µs | -77..79 µs |
| LC3，每聲道 60 B | 0 | 0 | 6.6 µs | -31..40 µs |
| LC3，每聲道 100 B | 0 | 0 | 1.4 µs | -4..21 µs |
| LC3，掉 5%（PLC） | 22 | 56 | 8.2 µs | -106..123 µs |
| IMA-ADPCM，16k | 0 | 0 | 4.3 µs | — |
| IMA-ADPCM，32k | 0 | 0 | 10.3 µs | — |
| IMA-ADPCM，48k | 0 | 0 | 11.8 µs | — |
| IMA-ADPCM，32k，掉 5%（播靜音） | 265 | 1 | — | — |

（「—」表示沒記錄該欄；SBC、ADPCM 沒掉包的列邊緣都找齊。）

結論：

- SBC 從 bitpool 20（48 kHz 雙聲道，276 kbps）起，邊緣誤差約 ±1 µs，對時間來說幾乎透明；bitpool 12 已經多約 8 µs 的散布。
- Opus 要約 96 kbps（48 kHz、20 ms）才能讓 LTC 保持乾淨（3 秒內 1 個多餘邊緣）；64 kbps 有少數多餘邊緣，32 kbps 就崩了。低碼率的感知編碼不保留尖銳暫態。
- ADPCM 每個邊緣都保留（±10 µs 等級）。
- 任何掉包都會毀掉那一幀的時間細節，有沒有 PLC 都一樣（PLC 只是聽起來合理，不帶時間）。所以參考軌若要保持完整，要靠保護（冗餘 / 重送）；PLC 只用來讓聽感舒服。
- 所有邊緣誤差（約 0.1 ms 以內）都遠低於 15 ms 預算；這項測的是暫態保真度，不是同步。
