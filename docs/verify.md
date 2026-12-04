# 上線前實測

這份分三部分：開發期的免元件接線、[功能測試逐項](#功能測試逐項對應-progressmd-階段-1)（對應 PROGRESS.md 階段 1 的 8 項），以及用 `ltc_compare.py` 做兩顆比對的詳細步驟。

## 需要的東西

- 兩顆燒好 node 韌體的板子（同樣的設定、不同的 `name`）
- 一台能錄立體聲的錄音機，或電腦的 line-in（48 kHz 以上）
- 兩條衰減線（line level 版，見 [hardware.md](hardware.md)）；開發期只做功能測試時可以不用，見下方免元件接線

## 開發期的免元件接線（只做功能測試）

開發和功能測試時可以不接任何電阻電容，GPIO 直接進錄音機或電腦的 **line-in**：

![開發用：GPIO 直接接 line-in](img/dev-test.png)

- **不考慮雜訊、訊雜比和電平**，只確認功能：LTC 能不能解碼、兩顆是否同步、模式切換、設定同步、OTA。底噪、串音、準位等實體量測等電路穩定後統一做，要用正式的輸出級。
- 只能接 **line 輸入**（3.3 V p-p 方波；削波不影響 LTC 解碼）。
- **絕對不要接相機的 mic 輸入或任何有 plug-in power 的輸入**：2–5 V 的偏壓會灌進 GPIO。
- 兩顆板子從同一台電腦或同一個 USB hub 供電，地線才是共用的。
- 只測一顆時接 Tip 就好。音訊參考軌模式的功能測試，用 PDM / SDM 腳取代 GPIO5。

## 步驟

1. node A 接錄音機左聲道，node B 接右聲道。兩個聲道用**同一台**錄音機錄，錄音機自己的時脈誤差會互相抵銷。
2. 開手機熱點，兩顆 node 開機，確認 LED 都亮（locked）。
3. 開始錄音，一直錄到你想驗證的時間長度：
   - 想驗證**定期對時**：錄 1–2 小時，看整段的最大誤差。
   - 想驗證**只校正一次**：設 `resync_interval: 0s`，第 15 分鐘後**關掉熱點**，錄一整個工作天。最好帶到實際拍攝環境（溫度會變）。
4. 分析：

   ```bash
   pip install numpy matplotlib
   python3 tools/ltc_compare.py recording.wav --plot offset.png --csv offset.csv
   ```

   輸出範例：

   ```
   recording.wav: 480.0 min at 48000 Hz
     channel A: 719998 frames decoded, channel B: 719999 frames decoded
     matched frames: 719998  (100.0 % of A)
     (positive offset = B starts its frames later than A)
     offset B-A: median 12.4 us, min -310.2 us, max 402.0 us
     peak-to-peak 712.2 us, std 140.3 us
     trend +0.0004 us/s = +0.03 ms/day (B vs A: -0.0004 ppm fast)
     (1 frame = 40000 us)
   ```

5. 判斷：
   - `matched frames` 接近 100 %：兩顆的幀號一致。
   - `offset` 的範圍就是兩顆之間的同步誤差。兩顆對同一個參考，所以「單顆相對參考的誤差」大約是這個值的一半到 0.7 倍。
   - `median` 不為 0 而且一直固定：是常數延遲，可以用 `output_offset_us` 修掉（例如 B 設 `-12`）。
   - `trend` 換算成 ms/day，就是只校正一次時的實際飄移速度。

## 單機檢查（示波器）

設定 `pps_pin`，每秒第 0 幀開始時輸出一個寬 1 幀的高電位。兩顆接示波器兩個通道、用 CH1 觸發，就能直接看到兩顆之間的時間差。

## 序列埠 log

診斷資訊在 USB 序列埠：`esphome logs <yaml 檔>`（插著電腦 USB 時混合版會保持上線，HA / 網頁也看得到）。純省電版沒有 Wi-Fi，只能看序列埠。
`timecode`、`ppm`、`sync_error`（每次對時量到的預測誤差）、`temperature` 都會每秒印出。`sync_error` 長期在 ±200 µs 以內代表一切正常。

## 功能測試逐項（對應 PROGRESS.md 階段 1）

每一項記下：日期、韌體版本、硬體、手機型號、結果與 log 摘要，填回 PROGRESS.md。以下引號內是韌體實際會印的 log 字串。

### 1. LTC 輸出

- 步驟：單顆 node 照上方免元件接線接 line-in，錄 1–2 分鐘；用 DaVinci Resolve 的 *Update Timecode from Audio Track*，或 `ltc_compare.py`（同一顆接左右兩聲道）解碼。
- 通過：解得出連續的 timecode，fps 和設定一致（24 / 25 / 29.97DF / 30 各試一次，可在 HA 的 Frame Rate 切換）。

### 2. 熱點對時

- 步驟：開手機熱點（2.4 GHz），node 開機，看序列埠。
- 預期 log：「Hotspot '…' on channel …」→「Initial sync done, free-running」；LED 亮。
- 通過：開機後約 15 秒內鎖定；之後第 1、5、15 分鐘各有一次對時，`sync_error` 收斂到數百 µs 以內。
- 失敗時常見 log：「Hotspot '…' not found (2.4 GHz? hotspot screen open?)」、「No beacons from hotspot '…' yet」。

### 3. 兩顆同步

- 步驟：見上方「步驟」與 `ltc_compare.py`，錄 30 分鐘以上。
- 通過：`matched frames` 接近 100 %；offset 的峰對峰值遠小於 15 ms（定期對時下應在 1 ms 以內）。

### 4. 混合版切換

- 步驟：混合版開機上線 → 在 HA 按「Enter Low Power」（或等 `online_timeout`）→ 插上電腦 USB。可和第 3 項同時錄。
- 預期 log：「Entering low-power mode (hotspot '…', channel …)」→「Going online (Wi-Fi, API, OTA)」。
- 通過：LTC 錄音在切換前後不中斷、不跳號；省電時 HA 顯示裝置離線。

### 5. 設定同步

- 步驟：兩顆都上線，在 A 的 HA 改 Frame Rate；再讓 B 進省電，在 A 改一次，等 B 下一次對時。
- 預期 log：A「Settings changed locally -> rev N, broadcasting」，B「Adopting settings rev N from …」。
- 通過：B 套用新的 fps（省電中的最慢一個對時間隔內）；兩顆重開機後設定仍在（「Restored synced settings rev N」）。

### 6. OTA

- 步驟：混合版上線期間，用 ESPHome Dashboard 或 `esphome run` 走 OTA 更新一次。
- 通過：更新成功、重開機後正常鎖定；OTA 進行中沒有進入省電。

### 7. 輸出電平

- 步驟：需要正式的輸出級（[hardware.md](hardware.md) 的電阻分壓），屬於實體量測，等電路穩定後統一做。功能測試階段只確認 HA 的 Output Level 切換 mic / line 後 LTC 仍能解碼，且重開機後設定保留。
- 通過（統一量測時）：mic 約 15 mV p-p、line 約 0.6 V p-p。

### 8. 麥克風直通雜訊

- 屬於實體量測，等電路穩定後統一做；方法見 [hardware.md 的驗證方法](hardware.md)（`resync_interval` 暫設 1–2 分鐘，用 log 時間點對照錄音）。
