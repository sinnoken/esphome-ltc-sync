# 上線前實測

這份是量測方法：開發期的免元件接線、用 `ltc_compare.py` 做兩顆比對、示波器與序列埠 log。功能測試的項目、步驟與實測紀錄集中在 [functional-tests.md](functional-tests.md)。

## 需要的東西

- 兩顆燒好 node 韌體的板子（同一份韌體即可，名稱會自動加 MAC 後綴）
- 一台能錄立體聲的錄音機，或電腦的 line-in（48 kHz 以上）；手持錄音機可以接 Mac 當 USB 音效卡（雙聲道輸入），用 `ffmpeg -f avfoundation` 錄。錄音機的輸入要關掉 plug-in power，能選的話設成 line
- 兩條衰減線（line level 版，見 [hardware.md](hardware.md)）；開發期只做功能測試時可以不用，見下方免元件接線

## 開發期的免元件接線（只做功能測試）

開發和功能測試時可以不接任何電阻電容，GPIO 直接進錄音機或電腦的 **line-in**：

![開發用：GPIO 直接接 line-in](img/dev-test.png)

- **不考慮雜訊、訊雜比和電平**，只確認功能：LTC 能不能解碼、兩顆是否同步、模式切換、設定同步、OTA。底噪、串音、準位等實體量測等電路穩定後統一做，要用正式的輸出級。
- 只能接 **line 輸入**（3.3 V p-p 方波；削波不影響 LTC 解碼）。
- **絕對不要接相機的 mic 輸入或任何有 plug-in power 的輸入**：2–5 V 的偏壓會灌進 GPIO。
- 兩顆板子從同一台電腦或同一個 USB hub 供電，地線才是共用的。⚠️ 混合版插著電腦 USB 會一直保持上線（`usb_keeps_online`），要測省電模式時見 [functional-tests.md](functional-tests.md) 第 3–5 項的供電說明。
- 沒接電池分壓（220 kΩ / 220 kΩ）時，Battery Voltage 的讀值是浮接的，沒有意義；**`ltc_gen:` 要加 `low_battery_cutoff: 0`、`low_battery_warning: 0`**，否則不接 USB 供電時可能被誤判沒電而停機。
- 鎖定 LED 預設是閃燈（每 2 秒閃一下），不是恆亮；要恆亮設 `led_mode: steady`。
- 只測一顆時接 Tip 就好。音訊參考軌模式的功能測試，用 PDM / SDM 腳取代 GPIO5。

## 兩顆比對步驟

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

診斷資訊在 USB 序列埠：`esphome logs <yaml 檔>`（插著電腦 USB 時混合版會保持上線，HA / 網頁也看得到）。`power_mode: low_power` 的 node 平常沒有 Wi-Fi，只能看序列埠（插電腦 USB 會保持上線）。
`timecode`、`ppm`、`sync_error`（每次對時量到的預測誤差）、`temperature` 會送到 HA 和網頁介面；ESPHome 2026.10 起不會印在序列埠的 DEBUG log 上，要在序列埠看，照 [functional-tests.md「看 log」](functional-tests.md#看-log) 加 `logger.log`。`sync_error` 長期在 ±200 µs 以內代表一切正常。

不想改 YAML 加 `logger.log` 的話，在 `ltc_gen:` 設 `log_stats: 30s`（預設 `0s` = 關）就會每 30 秒在序列埠印一行狀態、timecode、ppm、對時誤差、相位誤差、溫度與溫度模型。

`sync_state`（HA 的 Sync State）會顯示：

| 字串 | 意思 |
|---|---|
| `waiting for hotspot` / `waiting for wifi` / `waiting for master`（時間來源 `espnow` 時，等基地台）/ `waiting for hotspot or base`（時間來源 `auto`） | 還沒對到時 |
| `syncing` | 對時視窗進行中 |
| `free-run (N min since sync)` | 省電中，自己跑，距上次對時 N 分鐘。時間來源 `auto` 且現在跟的是基地台時，後面多「, base」 |
| `online, low power in N min` | 混合版上線中，N 分鐘後進省電 |
| `online (always)` | `power_mode: always_online`，上線中且已對到時（不進省電） |
| `online, waiting for sync` | 混合版上線中，還沒對到時。只有「熱點名稱未知、而且從沒對時成功過」時才不會進省電；已知名稱或對時成功過就照常進省電 |
| `online (beacon sync)` | 一直連著 AP 的 node（`source: wifi`）正常運作 |
| `wifi lost, free-run` | 一直連著 AP 的 node 失去 AP，自己跑 |
| `base, own clock` | 基地台（`role: base`），自己當時鐘（從沒看過熱點，或沒有熱點名稱） |
| `base, hotspot timeline` | 基地台，時鐘已校到熱點的時間軸，用熱點時間廣播 |
| `base, hotspot lost, free-run` | 基地台，熱點消失，沿著熱點時間軸自己跑（不跳號） |

HA 實體「Low Battery」（`low_battery:`，二元感測器）：電池低於 `low_battery_warning`（預設 3.5 V）時為 on，需要 `battery_pin`。相關 log（尚未實機測試）：

| log | 意思 |
|---|---|
| `Low battery: X V` | 低於警告電壓，Low Battery 變 on（回到警告電壓加 0.1 V 以上才清除） |
| `Battery X V below Y V: LTC off, deep sleep (charge, then power cycle)` | 連續 3 次（間隔 5 秒）低於停機電壓，LTC 與 LED 關閉，進 deep sleep；要 reset 或重新接電才會醒 |
| `No client connected for 300 s` | 混合版開機上線後 `online_idle_timeout` 內沒有 HA 連進來，進省電 |
| `Timecode anchored to time of day (was off by N ms)` | `time_of_day`：起點與當天時刻差超過 2 幀，已重新對 |

`source: auto` 與基地台備援已實作、尚未實機測試，上面這幾個字串還沒在實機上確認。基地台的 `log_stats` 行是「stats: <上面的狀態>, tc …」。
