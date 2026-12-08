# 功能測試

功能測試的唯一入口：環境準備、每一項的步驟與通過條件、實測紀錄都在這份。進度總表在 [PROGRESS.md 階段 1](../PROGRESS.md)，那裡只打勾、附一行摘要，細節記在本文最後的「實測紀錄」。

## 統一實測階段（2026-12-07 起）

把所有還沒在實機做的測試集中成一次實測階段，分成**兩條互相獨立的軌道**，各自對應不同的版本：

| 軌道 | 證明什麼 | 對應版本 | 記錄方式 | 工具 |
|---|---|---|---|---|
| **韌體功能測試** | 軟體行為（裸 XIAO ESP32C3 + 手機熱點 + Mac 就能測；LTC 錄音測試要錄音機但不用自製電路） | 韌體版本（例如 v0.4.0，或 commit） | 每個韌體版本跑一輪，結果記在該版本 | `tools/hwtest.py --track fw` |
| **電路與硬體測試** | 電路、PCB、外殼 | 硬體版本（`hw-*` tag + 板子設定檔，例如 `hw-carrier-v0.4` = `boards/xiao-esp32c3-carrier-v0.4.json`） | **每改一版硬體就重做**，結果記在該硬體版本 | `tools/hwtest.py --track hw`（只有可腳本化的部分） |

兩條軌道不混記：韌體換版只重跑韌體軌，硬體換版只重跑硬體軌。`hwtest.py` 的 `results.md` 開頭會寫明是哪一軌與哪個版本（`--fw-version` / `--hw-version`）。

### 怎麼跑

```bash
pip install pyserial numpy                 # numpy 只有 ltc_compare 需要
python3 tools/hwtest.py --list             # 所有測試、批次、預估時間
python3 tools/hwtest.py --port A=/dev/cu.usbmodem12201 --port B=/dev/cu.usbmodem12401 \
    --batch F1 --fw-version v0.4.0 --phone "iPhone 15"      # 批次 F1 全部
python3 tools/hwtest.py --port A=... --port B=... --test smoke,9,12 --fw-version v0.4.0
python3 tools/hwtest.py --test 3 --wav 3=rec.wav --fw-version v0.4.0   # 錄音測試，不需要序列埠
python3 tools/hwtest.py --compare rec.wav                              # 只印 ltc_compare 摘要
python3 tools/hwtest.py --batch F1 --simulate A=a.log --simulate B=b.log   # 用錄好的 log 乾跑，不接硬體
```

- **測試韌體**（兩塊相同）：把 `ltc-node.yaml` 複製成 `local/hwtest.yaml`（`local/` 不進 repo），加熱點帳密，`ltc_gen:` 加 `log_stats: 10s`（腳本從 `stats:` 行讀 Sync State、timecode、locked、sync err）和 `usb_keeps_online: false`（插電腦 USB 才不會一直上線）；**裸 XIAO（沒有底板的電池分壓）再加 `low_battery_cutoff: 0`、`low_battery_warning: 0`**（電池腳浮接，讀值沒有意義，不接 USB 時可能被誤判沒電而停機）；其他保持預設（Role receiver、Time Source hotspot、Power Mode hybrid、`online_idle_timeout` 預設 5 分鐘）。第 20 項要另一份 `time_of_day: "true"` 的韌體，F2 的第 3、4 項用預設的 `usb_keeps_online: true`。腳本**不需要也不讀取** Wi-Fi 帳密，板子的 log 也不印密碼。
- 改設定（Role、Time Source、Power Mode、Frame Rate、「Enter Low Power」…）由你在板子的網頁（`http://<名稱>.local`）或 HA 操作；腳本把要做的事印出來，等你按 Enter，之後才開始看 log。**「做完再按 Enter」**：按 Enter 之前出現的 log 不計。
- 打開序列埠會讓 ESP32-C3（USB-Serial-JTAG）重開機，腳本把「開埠」當成一次開機，開機 log 一起錄；`reset` 步驟用 RTS 重設（盡力而為，不行時腳本會請你按板子的 reset 鍵）。
- 輸出在 `logs/hwtest-YYYYmmdd-HHMMSS/`（已在 `.gitignore`）：每塊板子完整 log（`log_A.txt`…，每行前是電腦時間，格式同 `serial_log.py`）、`runner.log`、`results.md`（測試 / 結果 / 證據 log 行 / 備註的表格，可直接貼進下方「實測紀錄」）。電腦時間只能看「發生了什麼」，不能量兩塊之間的時間差。
- 每一步的判斷：`expect`（log 必須在逾時內出現）、`expect_not`（一段時間內不能出現）、`ask`（目視，y / n / s 略過）、timecode 連續檢查（`stats:` 行的 timecode 隨電腦時間前進、不跳號）、`ltc_compare`（錄音，解出比例、matched、峰對峰）。逾時從**最近一次 Enter / reset** 起算（或「接續上一行」）。標「記錄」的項目失敗只記備註、不當失敗。
- **回填**：測完把 `results.md` 的表格貼進本文最後的「實測紀錄」（標日期、韌體 / 硬體版本、板子、手機），在對應項目的「實測結果」與下面的狀態表更新，再更新 [PROGRESS.md](../PROGRESS.md) 階段 1b / 1c。模擬（`--simulate`）的結果不能標 ✅。`tools/hwtest_samples/` 是人工編的假 log，只用來驗證腳本本身。

### 韌體功能測試（依韌體版本）

目前待測版本：**v0.4.0**（重構部分只做開機冒煙確認，新功能要實測）。每換一版韌體，把下表複製一欄新的版本。

| 編號 | 項目 | 批次 | 腳本 | 韌體版本 | 狀態 |
|---|---|---|---|---|---|
| smoke | v0.4.0 開機冒煙確認（含第 2 項 regression） | F1 | 全自動 + 2 個目視 | v0.4.0 | ⬜ |
| 19 / 19b | 沒人連線 5 分鐘進省電、always_online 不進省電 | F1 | 自動（要 5–6 分鐘等待） | v0.4.0 | ⬜ |
| 10 | log_stats 狀態行 | F1 | 自動 | v0.4.0 | ⬜ |
| 5 | 設定同步（regression） | F1 | 自動（最長 17 分鐘） | v0.4.0 | ⬜ |
| R1 | ESP-NOW 對時（regression） | F1 | 自動 | v0.4.0 | ⬜ |
| 12 | Role / Time Source 切換 | F1 | 自動 | v0.4.0 | ⬜ |
| 11 | 對時視窗提早結束 | F1 | 半自動（視窗長度看不到，見下） | v0.4.0 | ⬜ |
| 9 | Power Mode：always_online / hybrid | F1 | 自動 | v0.4.0 | ⬜ |
| 13 | 連不到 Wi-Fi 滿 2 分鐘進省電 | F1 | 自動 | v0.4.0 | ⬜ |
| 14 | 接收器 auto | F1 | 自動 | v0.4.0 | ⬜ |
| 16 | 基地台：熱點消失後沿用時間軸 | F1 | 自動（含 timecode 不跳號） | v0.4.0 | ⬜ |
| 15 | 基地台：沒熱點當時鐘、熱點出現後切換 | F1 | 自動 | v0.4.0 | ⬜ |
| 20 | 時刻當 timecode | F1 | 自動（timecode = Mac 當地時間） | v0.4.0 | ⬜ |
| 9b | Power Mode：low_power（最後做） | F1 | 自動 | v0.4.0 | ⬜ |
| 1 | LTC 輸出（4 種 fps） | F2 | ltc_compare | v0.4.0 | ⬜ |
| 3 | 兩顆同步 >= 30 分鐘 | F2 | ltc_compare + 1 個目視 | v0.4.0 | ⬜ |
| 4 | 混合版切換 | F2 | ltc_compare + 序列埠 | v0.4.0 | ⬜ |
| AU1 | 音訊參考軌：基地台送測試訊號、接收器開始播放 | F3 | 自動 | 音訊第 2 步的韌體（未發版） | ⬜ |
| AU2 | 音訊：10 分鐘統計（補償、超過 D、解碼負擔、LTC 不受影響） | F3 | 自動 + 1 個目視 | 同上 | ⬜ |
| AU3 | 音訊：基地台重開機後恢復（AR-7） | F3 | 自動 | 同上 | ⬜ |
| AU4 | 音訊：兩塊接收器的 click 對齊（AR-3） | F3 | 邏輯分析儀 + 輸入數值 | 同上 | ⬜ |

R4 用新韌體重跑（溫度模型剔除變溫區間後尚未重跑）不在 `hwtest.py` 裡：要加熱器與 35 分鐘連續 log，照 [R4](#r4-溫度補償功能) 的流程，建議在 F1 跑完後另外做，仍記在 v0.4.0。

> 第 18 項（LED 閃燈）、第 17 項（低電量）、第 7、8 項屬電路與硬體軌，不在上表：裸 XIAO 沒有鎖定 LED、沒有電池分壓。

#### 批次 F1：兩塊 XIAO + 手機熱點 + Mac（全部可腳本）

準備：A、B 都是測試韌體（見上）、接 Mac USB、天線接好；手機熱點 2.4 GHz、停在熱點畫面；A、B 兩個序列埠。**照下面的順序跑**（`--batch F1` 就是這個順序，前一項的狀態是後一項的前提；每項的「結束時狀態」寫在最後一欄）。

| 順序 | 項目 | 板子 / 設定 | 你要做的 | 腳本檢查（log / Sync State）與逾時 | 通過 | 結束時狀態 |
|---|---|---|---|---|---|---|
| 1 | **smoke** | A、B：測試韌體，hybrid，剛重設；不開網頁 / HA | 熱點開著，Enter | boot log（`setup() finished` 等，20 s）；`Initial sync done, free-running` 各 45 s 內；`stats: .*locked yes` 150 s；`stats: online, low power in N min`；20 s 內沒有 `Guru Meditation`、`esp_now_init failed`、`rmt_new_tx_channel failed`、`Invalid configuration`、`Temperature sensor unavailable`、`took a long time`；讀回 `Loaded temperature model` / `Restored synced settings`（板子存過才有，記錄）；目視：LED、Battery Voltage（沒接就略過） | 兩塊約 30 s 內鎖定、無錯誤 | 兩塊上線、已鎖定 |
| 2 | **19** 沒人連線 | 接續 smoke 同一次開機，**不連任何 HA / 網頁** | 什麼都不做，等 | `No client connected for 300 s`（330 s）→ `Entering low-power mode`（20 s）→ `stats: free-run`；再重設 B，5 分鐘內連網頁 / HA 並改一個設定：6 分鐘內沒有 `No client connected for` | 無人連線 5 分鐘進省電；有人用不提早 | 兩塊省電中 / B 上線 |
| 3 | **19b** always_online 不下線 | B：重設後 Power Mode 選 always_online，關掉網頁 | 操作、關網頁 | `Power mode: always_online`；6 分鐘內沒有 `No client connected for` 或 `Entering low-power mode`；按「Enter Low Power」→ `Power mode: hybrid` → `Entering low-power mode` | 5 分鐘後仍上線；按鈕可結束 | B 省電中 |
| 4 | **10** log_stats | A、B 上線 | （重設兩塊讓它們上線再做） | 整行格式 regex（`stats: <state> \| tc … \| locked … \| ppm … \| sync err … us \| phase rms … us \| … C \| model …`）60 s 內；4 行的間隔 8–12 s；目視：數值和網頁 / HA 一致 | 格式與間隔對 | 不變 |
| 5 | **5** 設定同步 | A、B 上線，同一個 sync group，`settings_sync` 開 | A 改 Frame Rate 30；B 按 Enter Low Power；A 改 24；（等）；腳本重設 B；A 改回 25 | A `Settings changed locally -> rev N, broadcasting`（30 s）；B `Adopting settings rev N from XXXXXXXX (fps 30)`（90 s，上線中）；省電中 `(fps 24)`（最長 1020 s，下一個校正視窗）；重設後 `Restored synced settings rev N (fps 24)` | B 上線與省電都套用、重開機保留 | fps 25 |
| 6 | **R1** ESP-NOW 對時 | A：Role = base；B：Time Source = espnow | 兩次選單操作（板子自動重開機） | A `Role: base (applied after restart)`、`stats: base, (hotspot timeline\|own clock), tc`；B `Time source: espnow (applied after restart)`、`Initial sync done, free-running`（120 s）、`locked yes` | B 聽基地台鎖定 | A base、B espnow |
| 7 | **12** Role / Time Source | 接續 R1 | B Enter Low Power；之後選 wifi → hotspot；A 改 Frame Rate 24 再改回 | `Entering low-power mode` → `stats: free-run.*locked yes`（espnow 省電鎖定）；`Time source: wifi (applied after restart)` → `stats: online \(beacon sync\)`；`Time source: hotspot …` → `Initial sync done`；基地台改設定（記錄）：A `Settings changed locally`、B `Adopting settings rev`、A 重設後 `Restored synced settings rev N (fps 24)` | 三種來源都鎖定、重開機保留；第 4 點只記錄 | A base、B hotspot |
| 8 | **11** 視窗提早結束 | B 已鎖定 | B Enter Low Power，等 7 分鐘 | `Entering low-power mode`；`stats: free-run .*sync err X us`，\|X\| <= 1000（對時誤差沒變差）；目視：Sync State 的 `syncing` 約 1.5–2 s 而非 3 s | 窗提早結束、誤差沒變差 | B 省電中 |
| 9 | **9** always_online / hybrid | A、B 上線；先把「Online Time After Power-on」設 5 | A 選 always_online；按 Enter Low Power | `Power mode: always_online`；`stats: online \(always\)`；7 分鐘沒有 `Entering low-power mode`；重設後仍 `online (always)`；按鈕 → `Power mode: hybrid` → `Entering low-power mode`；重設後 `online, low power in N min` | 三種狀態都對、重開機保留 | A hybrid 上線 |
| 10 | **13** 離線 2 分鐘 | B 上線已鎖定（hotspot 或 espnow） | 關熱點；等；開熱點；再做一輪 always_online | `No Wi-Fi connection for 120 s`（200 s）→ `Entering low-power mode` → 沒有 `Going online`；熱點回來後 `stats: free-run \([01] min since sync\)`（記錄）；always_online 離線 4 分鐘沒有進省電 | 滿 2 分鐘進省電；always_online 不進 | B hybrid |
| 11 | **14** auto | A base（跟熱點）、B 改 Time Source = auto | 選單；關熱點 | `Time source: auto (applied after restart)`；`waiting for hotspot or base`（記錄）；`Time source: following the hotspot`；關熱點後 `Time source: following the base (ESP-NOW)`（900 s）；`free-run (N min since sync, base)` | 兩個方向切換各一次 | **熱點關著** |
| 12 | **16** 熱點消失後沿用 | 接續 14（熱點關著） | 等 10 分鐘；再開熱點 | A `stats: base, hotspot lost, free-run`（180 s）；A 10 分鐘的 `stats:` timecode 隨電腦時間前進，沒有 > 0.3 s 的跳動；開熱點後 A `Base: hotspot found, reconnecting` 或 `Base: following the hotspot timeline`；B `Time source: following the hotspot`（14 的第 4 步） | A 不跳號 | 熱點開著 |
| 13 | **15** 沒熱點當時鐘 | A base、B auto | 關熱點；腳本重設 A；再開熱點 | A `stats: base, own clock`；`Base: no Wi-Fi for 30 s, broadcasting on channel N`（120 s）；B 跟基地台（記錄）；開熱點後 A `Base: hotspot found, reconnecting`（180 s）→ `Base: following the hotspot timeline (receivers jump once)` → `stats: base, hotspot timeline` | 切換各一次、全組跳一次 | 熱點開著 |
| 14 | **20** 時刻當 timecode | A、B 換成 `time_of_day: "true"` 韌體，`timezone` 和 Mac 相同 | 關熱點 10 秒再開 | A `Timecode anchored to time of day (was off by N ms)`（480 s）；A、B `stats:` 的 timecode 與 Mac 當地時間差 <= 1.5 s；熱點重開後再對一次（記錄） | timecode = 當地時間、全組對齊 | 要刷回一般韌體 |
| 15 | **9b** low_power | B（一般韌體） | 選 Power Mode = low_power | `Power mode: low_power`；`Entering low-power mode`（200 s）；重設後 120 s 沒有 `Going online`；`stats: free-run\|syncing\|waiting for hotspot` | 不再自己上線、重開機保留 | ⚠️ B 回不到 hybrid |

- **順序備註**：低電量（17）屬硬體軌，不在這裡。9b 一定放最後：選了 low_power 後 B 不會再自己上線，沒有網頁 / HA 可用；要回 hybrid 就 `esptool erase-flash` 重燒（同時清掉學到的熱點名稱與溫度模型），或用 `usb_keeps_online: true` 的韌體插 USB。
- 第 11 項手動部分：開機第一窗（要 erase flash 後重燒）與 `online_idle_timeout: 0s` 要改 YAML 重燒，不在腳本內；腳本目前看不到視窗長度，只能用 `stats:` 行的 Sync State 與 sync err 間接確認（見 PROGRESS 的 open question）。
- 第 15 項沒有熱點名稱的基地台（`examples/ltc-master.yaml`）、第 20 項的跨午夜與兩顆錄音對齊，不在腳本內，照各項原文手動做。

#### 批次 F2：錄音介面 / 立體聲錄音機（第 1、3、4 項）

| 項目 | 設定 | 你要做的 | 腳本檢查 | 通過 |
|---|---|---|---|---|
| **1** LTC 輸出 | 單顆 node，同一個 LTC 腳接錄音機左右兩聲道（免元件接線，只接 line-in）；Frame Rate 24 / 25 / 29.97df / 30 各錄 1 分鐘 | 存 4 個 WAV | `--wav 1-24=… 1-25=… 1-29.97=… 1-30=…`：`ltc_compare` 解出比例 >= 99 %、1 幀長度符合 fps | 4 種 fps 都解得出、fps 對 |
| **3** 兩顆同步 | 兩顆左右聲道，同一台錄音機；**行動電源 / 電池供電**（不接電腦 USB）；測試韌體，預設 `usb_keeps_online: true` 沒關係 | 錄 >= 30 分鐘 | `--wav 3=…`：解出 >= 99 %、matched >= 99 %、峰對峰 <= 15 ms（超過 1 ms 記警告）；目視：對照「Saved temperature model」時間點有沒有尖峰 | 見 [第 3 項](#3-兩顆同步) |
| **4** 混合版切換 | 可和 3 同時錄；B 上線 → Enter Low Power → 最後插 USB 資料線 | 同上；腳本在 B 的序列埠出現後接上 | `--wav 4=…`：解出 >= 99.9 %（不中斷、不跳號）；B `Going online (Wi-Fi, API, OTA)`（60 s，記錄；開序列埠本身會重設板子，看到的也可能是開機 log）；目視：省電時 HA 顯示離線 | 見 [第 4 項](#4-混合版切換) |

#### 批次 F3：音訊參考軌第 2 步（裸 XIAO，不需要類比電路）

準備：測試韌體（同 F1，`log_stats: 10s`、`usb_keeps_online: false`），音訊建議 `cpu_frequency: 160MHZ`；手機熱點開著。A = 基地台（Role `base`、Audio `on`），B（AU4 再加 C）= 接收器（Time Source `espnow`、Audio `on`；`audio_pin` 預設 GPIO7）。設計與 log 格式見 [audio-reference.md 的「步驟 2」](audio-reference.md#步驟-2韌體2026-12-07已編譯未上實機)。

| 順序 | 項目 | 你要做的 | 腳本檢查（逾時） | 通過 |
|---|---|---|---|---|
| 1 | **AU1** 串流開始 | 選單設好角色與 Audio，Enter（程式重設 A、B） | A `Audio: sending the test signal`（30 s）、`audio tx: sent N` 格式與 N > 0（120 s）；B `Audio: receiving`、`Audio: stream XXXXXXXX`、`audio rx:` 整行格式、`audio rx: playing`（150 s）；30 s 內沒有音訊錯誤（`Audio could not start`、編解碼開啟失敗、`i2s_… failed`、`underrun` / `queue drop` 非 0）；`click ±N smp`（記錄，編解碼延遲） | B 播放、無錯誤 |
| 2 | **AU2** 10 分鐘統計 | 等 10 分鐘 | 10 分鐘內沒有音訊錯誤；`concealed` <= 1 %；`primary>D`（記錄，期望 0）；`margin min`（記錄）；`decode` 平均 <= 1067 us/幀（AR-8，40 % CPU）；最少剩餘 heap（記錄，AR-8 >= 30 KB）；A `encode` <= 1333 us/幀（AR-9）；B `stats:` 仍 `locked yes`、phase rms（記錄，與音訊關閉時比較，AR-10）；選做：GPIO7 經 RC 聽 1 kHz 與每秒 click | 掉包與負擔在門檻內、LTC 照舊 |
| 3 | **AU3** 基地台重開機 | Enter（程式重設 A） | A 重新送；B `Audio: stream`（新 session，90 s）→ `audio rx: playing`（60 s）；B `locked yes`（記錄） | 自動恢復 |
| 4 | **AU4** 兩台 click 對齊 | B、C 用加了 `audio_click_pin`（例如 GPIO4 = D2）的韌體，兩隻腳 + GND 接邏輯分析儀；`--port C=…` | C、B `audio rx: playing`；輸入 click 上升緣差（us）；目視判斷 <= 1 ms | AR-3（預期遠小於 1 ms） |

- 頻道：B 跟基地台時，上線中（混合版）在熱點頻道聽、省電中用自己的無線電在同一頻道聽；音訊開著時無線電不關，每 10 秒一個對時窗。
- AR-1（D 本身）：同一台加 `pps_pin`，click 腳應比 PPS 晚 60 ms（+「LTC 起點 mod 1 秒」，預設 0）；不在腳本內，有邏輯分析儀時順便量。
- 80 MHz 是否跑得動（PROGRESS 待測「降到 80 MHz 是否跑得動」）：AU2 用 160 MHz 通過後，再用預設 80 MHz 的韌體跑一次 AU1–AU2，記錄 `decode` 與 `underrun`。

### 電路與硬體測試（依硬體版本）

每改一版硬體都要重做。記錄單位是**硬體版本**（`hw-*` tag）+ 板子設定檔；`hwtest.py --track hw` 只覆蓋能腳本化的部分，其他是有勾選欄的清單。目前待測硬體：**hw-carrier-v0.4**（`boards/xiao-esp32c3-carrier-v0.4.json`，尚未打樣）。

| 編號 | 項目 | 批次 | 腳本 | 硬體版本 | 狀態 |
|---|---|---|---|---|---|
| 7 | 輸出電平（mic 約 15 mV p-p、line 約 0.6 V p-p） | H2 | 記錄輸入 + 錄音解碼 | hw-carrier-v0.4 | ⬜ |
| 8 | 麥克風直通雜訊（LT-11：差 <= 1 dB） | H2 | 記錄輸入與比較 | hw-carrier-v0.4 | ⬜ |
| 17 | 低電量保護門檻（3.5 V 警告、3.3 V 停機） | H1 | 讀 log + 電表比對（需要 UART log） | hw-carrier-v0.4 | ⬜ |
| bat | 電池電壓讀值準確度 | H1 | 輸入電表與 HA 讀值，比對 <= 50 mV | hw-carrier-v0.4 | ⬜ |
| usb | USB / 充電偵測腳（GPIO10） | H1 | 目視清單 | hw-carrier-v0.4 | ⬜ |
| 18 | LED 閃燈亮法與亮度（從韌體軌移來） | H1 | 目視清單 | hw-carrier-v0.4 | ⬜ |
| cur | 耗電（階段 2 量測；LED 電流差、LT-12） | H3 | 記錄輸入 | hw-carrier-v0.4 | ⬜ |
| encl | 外殼 / 連接器位置（插頭、USB-C、開關、LED 導光柱、Z_SPLIT） | H3 | 目視清單 | hw-carrier-v0.4 | ⬜ |
| pcb | 底板 PCB 打樣檢查（[PROGRESS「選用：硬體打樣」](../PROGRESS.md)） | H3 | 目視清單 | hw-carrier-v0.4 | ⬜ |

- **批次 H1（載板 + 可調電源供應器）**：電源接在 BAT；`bat` 設 4.0 / 3.7 / 3.4 V，每個電壓輸入電表值與 HA 的 Battery Voltage，差 <= 50 mV 通過。`17`：腳本從 4.0 V 慢慢降，等 `Low battery: X V`（600 s）、`Battery X V below Y V: LTC off, deep sleep (charge, then power cycle)`（180 s），X 與電表差 <= 0.1 V，停機後 60 s 沒有輸出、電壓回升不會自己開機。⚠️ 低電量保護在 USB 連著時不作用，所以**不能用 USB 序列埠看 log**：需要 USB-UART 轉接器接板子的 log 腳（測試韌體把 logger 改走 UART，避開 LED / 電池腳）；沒有轉接器就用網頁 / HA 手動記，腳本只剩目視問答。
- **批次 H2**：`7`：Output Level 選 mic、line，示波器量峰對峰（輸入 mV）、LTC 仍可解碼（`--wav 7=…`）、重開機後設定保留；`8`：關機 / 自己跑 / 對時中各錄 60 秒，輸入三段底噪（dBFS），自己跑與對時中相對關機差 <= 1 dB。方法見 [hardware.md 的驗證方法](hardware.md)。
- **批次 H3**：電流計 / 外殼 / PCB，沒有 log，腳本只當清單並產生 `results.md`。
- 用法：`python3 tools/hwtest.py --track hw --hw-version hw-carrier-v0.4 [--port A=…]`（也可 `--batch H1`、`--test 17`）。

### 腳本沒涵蓋的

- R4 用新韌體重跑（加熱器、35 分鐘連續 log）。
- 第 15 項沒有熱點名稱的基地台、第 20 項跨午夜與錄音對齊、第 11 項開機第一窗。
- 第 6 項 OTA 略過（見該項）。

## 原則

- **功能測試是證明功能會動，不是量誤差。** 每項只看「有沒有動作、log 對不對」。精度、漂移、溫度補償的效果、耗電等數值放到 [PROGRESS.md 階段 2（量測基準）](../PROGRESS.md)。
- 例外：**頻寬基準（R2、R2b）** 現在就量，因為之後的音訊參考軌和任何無線電設定變更都要拿它來比。量測時順便記晶片溫度，只當參考。
- **實機狀態只依實測數據或 log 標 ✅**；模擬或編譯通過不算。
- 每一項記下：日期、韌體（commit 或版本）、硬體、手機型號、結果與 log 摘要。

## 準備

### 硬體

- 兩塊 **Seeed XIAO ESP32C3**。
- ⚠️ **一定要接天線。** XIAO ESP32C3 板上沒有天線，只有 U.FL 座（USB 旁邊），要接盒子附的軟性天線，壓到「咔」一聲。沒接天線時 Wi-Fi 只剩幾公分的距離：2026-12-06 第一次實測，熱點只收到 -80 到 -88 dBm、一直斷線，ESP-NOW 一筆都收不到。U.FL 不耐反覆插拔，接上後盡量不要再拔；天線攤平，不要折、不要壓在板子或金屬下。
- 接線：開發期不用任何電阻電容，見 [verify.md 的免元件接線](verify.md#開發期的免元件接線只做功能測試)。只測無線與時脈（R1–R4、第 2 項）時，什麼都不用接，USB 就好。

### 編譯與燒錄

- 工具裝在 repo 裡的 `.tools/`（不進 repo，刪掉資料夾就移除乾淨）：`tools/setup_env.sh` 建立 Python 環境（ESPHome 版本自動跟 CI 一致），每次開終端機先 `source tools/env.sh`；第一次編譯時 ESPHome 會把 ESP-IDF 與工具鏈（約 3 GB）下載到 `.tools/idf`。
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
- ESPHome 2026.10 起，感測器數值**不會**印在 DEBUG log 上（只送 HA / 網頁）。v0.3.0 起在 `ltc_gen:` 加 `log_stats: 30s` 就會每 30 秒印一行狀態、timecode、ppm、對時誤差、相位誤差、溫度與溫度模型。舊做法（也可用）是在本機測試檔的感測器加上：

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
| 2 | 熱點對時 | ✅ 2026-12-06（接天線後重確認，LED 未接） |
| 3 | 兩顆同步 | ⬜ |
| 4 | 混合版切換 | ⬜ |
| 5 | 設定同步 | ✅ 2026-12-06 |
| 6 | OTA | 略過（ESPHome 內建；實際使用時順便確認） |
| 7 | 輸出電平 | ⬜（電壓屬統一量測） |
| 8 | 麥克風直通雜訊 | ⬜（統一量測） |
| 9 | Power Mode | ⬜（尚未在實機測） |
| 10 | log_stats 狀態行 | ⬜（尚未在實機測） |
| 11 | 對時視窗提早結束 | ⬜（尚未在實機測） |
| 12 | Role / Time Source 切換 | ⬜（尚未在實機測） |
| 13 | 連不到 Wi-Fi 滿 2 分鐘進省電 | ⬜（尚未在實機測） |
| 14 | 接收器 auto：熱點與基地台切換 | ⬜（已實作、已編譯，尚未在實機測） |
| 15 | 基地台：沒有熱點時當時鐘、熱點出現後切換（全組跳一次） | ⬜（已實作、已編譯，尚未在實機測） |
| 16 | 基地台：熱點消失後沿用時間軸 | ⬜（已實作、已編譯，尚未在實機測） |
| 17 | 低電量保護 | ⬜（已實作、已編譯，尚未實機測試） |
| 18 | LED 閃燈 | ⬜（已實作、已編譯，尚未實機測試） |
| 19 | 沒人連線 5 分鐘進省電 | ⬜（已實作、已編譯，尚未實機測試） |
| 20 | 時刻當 timecode（熱點模式） | ⬜（已實作、已編譯，尚未實機測試） |
| R1 | ESP-NOW 對時 | ✅ 2026-12-06 |
| R2 | ESP-NOW 頻寬基準 | ✅ 2026-12-06（基準已記錄） |
| R2b | PHY 速率、訊號強度與飽和掃描（音訊封包形狀） | ⬜（工具已就緒，尚未在實機測） |
| R3 | 參考中斷與恢復 | ✅ 2026-12-06（ESP-NOW 與熱點版；熱點版找到並修正一個 bug） |
| R4 | 溫度補償功能（讀值、存、讀回） | ✅ 2026-12-06 |
| R5 | ESP-NOW 時間戳（兩段式與硬體接收時間） | ✅ 2026-12-06 |
| A1 | 編解碼在 C3 上跑不跑得動（實驗 1） | ✅ 2026-12-06（主觀音質不測） |
| A2 | 編解碼的時間細節（LTC 壓力測試） | ✅ 2026-12-06 |
| A3 | ESP-NOW 音訊保護掃描（重送 / 冗餘 / 人工掉包） | ✅ 2026-12-06 |
| A4 | 時間分散冗餘（對連續掉包） | ✅ 2026-12-06 |

> 2026-12-07 起，尚未實機測的項目統一在上面的「統一實測階段」跑：韌體軌（smoke、1、3、4、9–16、19、20）與電路 / 硬體軌（7、8、17、18、電池讀值、USB 偵測、耗電、外殼、PCB）分開記錄；結果仍回填到各項下面的「實測結果」與這張表。

### 1. LTC 輸出

- 步驟：單顆 node 照免元件接線接 line-in，錄 1–2 分鐘；用 DaVinci Resolve 的 *Update Timecode from Audio Track*，或 `ltc_compare.py`（同一顆接左右兩聲道）解碼。
- 通過：解得出連續的 timecode，fps 和設定一致（24 / 25 / 29.97DF / 30 各試一次，可在 HA 的 Frame Rate 切換）。

### 2. 熱點對時

- 步驟：開手機熱點（2.4 GHz；iPhone 要開「最大化相容性」，並停在個人熱點畫面），node 開機，看序列埠。
- 預期 log：
  - 沒有 `wifi:`（不上線、`hotspot_ssid` 寫在 YAML）：「Hotspot '…' on channel …」→「Initial sync done, free-running」。
  - 混合版（上線中，已連上熱點）：直接出現「Initial sync done, free-running」（沿用 Wi-Fi 連線的頻道，不會印 Hotspot 那行）。
  - 兩者 LED 都會亮。
- 通過：開機後約 30 秒內鎖定（LT-2）。v0.3.0 提早結束對時視窗後，開機到「Initial sync done」實測 26 秒（19:33:42 → 19:34:08），原本 29.3 秒。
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
- 模擬改設定（不需要 HA）：兩顆都用本機測試設定（ltc-node.yaml 加熱點帳密與 logger.log 行）。A 在開機 6 分鐘後用 `id(ltc).set_fps("30")` 模擬 HA 改 fps；B 設 `online_timeout` 3 分鐘、`resync_interval` 2 分鐘、`usb_keeps_online: false`，插著 USB 也會進省電。
- 時間注意：省電中的 node 在開機後前 15 分鐘只會在 1 / 5 / 15 分鐘的校正視窗醒來，所以 B 不是下一個 `resync_interval` 就套用，而是等到下一個校正視窗；15 分鐘之後才是一個對時間隔。
- 通過：B 套用新的 fps（省電中的最慢一個對時間隔內，開機 15 分鐘內則是下一個校正視窗）；兩顆重開機後設定仍在（「Restored synced settings rev N」）。設定改完會立即寫入 flash，直接斷電再開也應保留。

> 注意：被同步的項目（fps、對時間隔、上線時間）以同步來的值為準，會蓋掉各 node YAML 裡的值。2026-12-06 B 因此用了 A 的 30 分鐘上線時間而不是自己的 3 分鐘；測試前要在本機測試設定關掉 `settings_sync`（或按「Reset Synced Settings」）。

### 6. OTA

- 2026-12-06 決定略過專門測試：OTA 是 ESPHome 內建功能；我們只加了「OTA 進行中不進省電」的旗標（與插 USB 保持上線同一條路）。失敗時留在舊版本，可重試或改 USB 燒錄。實際用 HA / Dashboard 做 OTA 時順便確認即可。

- 步驟：混合版上線期間，用 ESPHome Dashboard 或 `esphome run` 走 OTA 更新一次。
- 通過：更新成功、重開機後正常鎖定；OTA 進行中沒有進入省電。

### 7. 輸出電平

- 功能測試只確認 HA 的 Output Level 切換 mic / line 後 LTC 仍能解碼，且重開機後設定保留。免元件接線時，切到 line 後輸出會換到 GPIO6、GPIO5 變高阻抗，所以把 GPIO5 和 GPIO6 短接後再進 line-in（沒在輸出的那支是高阻抗，可以直接並接）。
- 電壓（mic 約 15 mV p-p、line 約 0.6 V p-p）需要正式的輸出級（[hardware.md](hardware.md)），屬於統一量測。

### 8. 麥克風直通雜訊

- 屬於實體量測，等電路穩定後統一做；方法見 [hardware.md 的驗證方法](hardware.md)。

### 9. Power Mode

- 步驟：
  1. 混合版開機上線，在 HA 把「Power Mode」選成 `always_online`；等過 `online_timeout`（可先把 Online Time After Power-on 調短）與「最後一次改設定後」的時間，確認不會進省電。再按「Enter Low Power」。重開機一次，看模式是否保留。
  2. 選成 `low_power`：確認不再因為時間到而上線（插電腦 USB 時仍保持上線）；重開機後保留，且開機後不上線（已知熱點名稱的情況下）。
  3. 選成 `hybrid`：回到開機上線一段時間再省電。
- 預期：`always_online` 時 Sync State 顯示「online (always)」（已對到時），log「Power mode: always_online」；按「Enter Low Power」會先把模式改回 `hybrid`（log「Power mode: hybrid」）再進省電；改成 `low_power` 時 log「Power mode: low_power」；模式每台各自存 flash，不同步。
- 通過：`always_online` 期間一直上線、HA 不離線；按鈕可結束；三種模式重開機後都保留；`low_power` 不再自己上線。iPhone 熱點在沒有其他裝置時不會被收起來。

### 10. log_stats 狀態行

- 步驟：在 `ltc_gen:` 加 `log_stats: 30s`，用 `esphome logs` 或 `tools/serial_log.py` 看序列埠。
- 預期 log：每 30 秒一行「stats: <Sync State> | tc … | locked yes/no | ppm … | sync err … us | phase rms … us | … C | model learned/not yet (N pts, X C spread)」；基地台印「stats: <狀態>, tc …」（狀態是「base, own clock」等，見 [verify.md](verify.md)）。不設或設 `0s` 則不印。
- 通過：行數與間隔正確，數值和 HA 的感測器一致。

### 11. 對時視窗提早結束

- 步驟：node 鎖定後看至少 3 個定期對時窗的 log 與 Sync State（`syncing` 的持續時間）。要測第一窗，用 erase flash 後重新燒錄的板子（沒有存好的溫度模型）開機。
- 預期：已有溫度模型時，定期窗收到 12 筆且至少 1.5 s 就結束，無線電開啟時間約 1.5 s、不是 3 s；沒有錨點也沒有模型時（開機第一窗），要 20 筆且跨 8.5 s 才結束，最長仍是 `initial_window`（12 s）。
- 通過：窗在最長時間之前結束、對時誤差（`sync_error`）沒有變差；設定廣播（每秒一次）仍然收得到（窗至少 1.5 s）。

### 12. Role / Time Source 切換

- 設定：三塊（一塊當基地台、兩塊當接收器）或兩塊輪流換角色；手機熱點開著，三塊都連上同一個熱點（`ltc-node.yaml`；基地台有熱點時跟熱點、用熱點時間廣播）。
- 步驟：
  1. 一塊在 HA 把「Role」選成 `base`；看 log「Role: base (applied after restart)」，約 1 秒後自動重開機；重開後 Role 顯示 `base`、Sync State 顯示「base, hotspot timeline」（連得上熱點時；沒有熱點是「base, own clock」）；改回 `receiver` 同樣重開機並保留。
  2. 另一塊把「Time Source」選成 `espnow`：log「Time source: espnow (applied after restart)」，重開機後保留；在上線期間（連著熱點）應該聽得到基地台並鎖定；再選 `wifi`、`hotspot` 各測一次，確認重開機後都保留。
  3. `espnow` 接收器進省電（按「Enter Low Power」或等 `online_timeout`）：Wi-Fi 關閉後仍會每個對時窗收到基地台的信標，頻道沿用上線時學到的。
  4. 基地台改 Frame Rate，記下重開機後是否保留（基地台在熱點時間軸上參與設定同步，預期會保留並同步給接收器；這項是新行為，尚未實機驗證）。
- 預期：Role / Time Source 每台各自存 flash、不同步（改一台，其他台不變）；三種 Time Source 各自對得到時；LTC 在切換重開機以外不中斷。
- 通過：兩個設定都能改、重開機後保留；`espnow` 接收器在上線與省電兩種狀態都鎖定。第 4 點只記錄、不當作失敗（細項放在第 15 項）。

### 13. 連不到 Wi-Fi 滿 2 分鐘進省電

- 步驟：混合版（任何 Time Source，含 `espnow`）開機上線、已對到時，把手機熱點關掉（或把 node 帶到收不到的地方），等 2 分鐘。接著再開熱點，確認回到上線 / 對時。另測：同樣情況下插著電腦 USB（或 `power_mode: always_online`），確認不進省電。
- 預期 log：「No Wi-Fi connection for 120 s」，接著「Entering low-power mode」；插 USB、充電、OTA、`always_online` 時不會進省電。
- 通過：關熱點滿 2 分鐘後自己進省電並繼續對時（不必等 `online_timeout`），LTC 不中斷；有保持上線條件時不進省電。

### 14. 接收器 auto：熱點與基地台切換

- 狀態：已實作、已編譯，尚未實機測試。
- 設定：三塊（一塊基地台、兩塊接收器）；接收器 Time Source 選 `auto`（改了會自動重開機）；手機熱點開著，基地台放在收得到熱點的地方。
- 步驟：
  1. 接收器開機，看 log 與 Sync State：開機還沒對到時顯示「waiting for hotspot or base」；對到熱點後 log「Time source: following the hotspot」。
  2. 關掉手機熱點，等幾個對時窗：接收器改跟基地台，log「Time source: following the base (ESP-NOW)」，timecode 跳一次；free-run 時 Sync State 後面有「, base」。
  3. 跟著基地台期間，記下掃描熱點的頻率（每第 6 個窗一次、一次約 2 秒）。
  4. 再開熱點：下一次掃到熱點後 log「Time source: following the hotspot」，timecode 再跳一次。
  5. 沒有熱點時的頻道：記下用的是上次熱點的頻道（再用 `channel:`、再用 1 的情形可用新板子或 erase flash 測）。
- 預期：窗內有熱點 beacon 就只用熱點；沒有才用基地台；兩種來源切換各跳一次，沒有來回抖動。
- 通過：兩個方向都能切換、各只跳一次、LTC 不中斷；所有接收器切換後仍對齊。
- 實測結果：（未測）

### 15. 基地台：沒有熱點時當時鐘、熱點出現後切換（全組跳一次）

- 狀態：已實作、已編譯，尚未實機測試。
- 設定：`ltc-node.yaml`，基地台和接收器各一塊以上（接收器可選 `espnow` 或 `auto`）；基地台已學過熱點名稱（先連一次熱點），或在 YAML 設 `hotspot_ssid`。
- 步驟：
  1. 熱點關著，基地台開機：Sync State 顯示「base, own clock」，ESPHome 基地台 30 秒沒有 Wi-Fi 後 log「Base: no Wi-Fi for 30 s, broadcasting on channel N」，接收器跟著基地台鎖定。
  2. 開熱點：基地台約每 60 秒找一次（廣播暫停約 2 秒），找到後 log「Base: hotspot found, reconnecting」，Home Assistant 回來。
  3. 第一個對時窗成功（約 12 秒）前基地台的 LTC 輸出暫停；成功後 log「Base: following the hotspot timeline (receivers jump once)」，Sync State 變「base, hotspot timeline」，全組 timecode 跳一次、之後對齊，接收器自動重新配對。
  4. 在熱點時間軸上，基地台改 Frame Rate：重開機後保留、同步給接收器；按 Jam 全組一起重新開始。
  5. 有 `time_id`（SNTP）且這一組還沒有起點：log「Timecode anchored to time of day (group origin)」只出現一次。
  6. 沒有任何熱點名稱的基地台（例如 `examples/ltc-master.yaml`）：確認從不掃描，Sync State 一直是「base, own clock」。
- 預期：Sync State 與 log 依上述順序出現；全組只跳一次；沒有熱點名稱的基地台行為和以前相同。
- 通過：切換後基地台與接收器、以及跟熱點的接收器，timecode 一致。
- 實測結果：（未測）

### 16. 基地台：熱點消失後沿用時間軸

- 狀態：已實作、已編譯，尚未實機測試。
- 設定：同第 15 項步驟 3 之後，基地台在熱點時間軸上（「base, hotspot timeline」）。
- 步驟：關掉手機熱點，持續錄 log 與 Sync State 幾十分鐘（含 30 秒後切到自己的無線電、每 60 秒找熱點）；再開熱點，看基地台是否回到熱點。
- 預期：Sync State 變「base, hotspot lost, free-run」，timecode 不跳號，ESP-NOW 廣播不中斷，跟著基地台的接收器不受影響；熱點回來後基地台重新校到熱點。
- 通過：熱點消失與回來的過程中，基地台與接收器的 timecode 都沒有跳號。
- 實測結果：（未測）

### 17. 低電量保護

- 狀態：已實作、已編譯，尚未實機測試。
- 設定：`ltc-node.yaml`（有 `low_battery:`，`low_battery_warning` 3.5 V、`low_battery_cutoff` 3.3 V 預設值）；用可調電源供應器接在 BAT 上代替電池，不接 USB。
- 步驟：
  1. 從 4.0 V 開始，慢慢往下調，同時看 log 與 HA 的 Low Battery。
  2. 低於 3.5 V：確認 log「Low battery: X V」，Low Battery 變 on；調回 3.6 V 以上確認清除。
  3. 再降到 3.3 V 以下並停住：確認每 5 秒讀一次，連續 3 次後 log「Battery X V below Y V: LTC off, deep sleep (charge, then power cycle)」，LTC 與 LED 都關，輸出腳高阻抗，之後沒有任何動作。
  4. 把電壓調回正常，只靠電壓回升不會醒；按 reset 或重新接電才會開機。
  5. 接上電腦 USB 後重複步驟 3：不會進 deep sleep。
  6. 另測：讀值低於 0.5 V（BAT 不接）時不會進 deep sleep。
- 預期：警告與停機分別在 3.5 V、3.3 V 附近發生（實際值受分壓與 ADC 誤差影響，記下實際觸發時的電源電壓）。
- 通過：警告、停機、接 USB 時不停機三項都符合。
- 實測結果：（未測）

### 18. LED 閃燈

- 狀態：已實作、已編譯，尚未實機測試。
- 設定：接了 LED 的板子（底板 PCB 的 GPIO20）。
- 步驟：鎖定後看 LED：預設（`led_mode: blink`）每 2 秒閃一下（約 60 ms）；改成 `led_mode: steady` 重新燒錄後恆亮。未鎖定時兩種模式都不亮。有電流表的話記下平均電流的差（預期約 0.1 mA 對約 4 mA，計算值）。
- 通過：兩種模式的亮法符合，未鎖定時熄滅。
- 實測結果：（未測）

### 19. 沒人連線 5 分鐘進省電

- 狀態：已實作、已編譯，尚未實機測試。
- 設定：混合版，`online_idle_timeout` 預設 `5min`；不接 USB，HA 不要連這一台（先關掉 HA 或讓它連不到）。
- 步驟：
  1. 開機，等 5 分鐘：確認 log「No client connected for 300 s」，接著「Entering low-power mode」，LTC 不中斷。
  2. 重開機，5 分鐘內讓 HA 連上：確認不會提早進省電，而是照 `online_timeout`（30 分鐘）。
  3. 重開機，5 分鐘內在本機（網頁）改一個設定：確認算有人使用，不提早進省電。
  4. 設 `online_idle_timeout: 0s`：確認功能關閉。
  5. 插著電腦 USB（或 `power_mode: always_online`）開機：確認 5 分鐘後仍保持上線。
- 通過：每一種情況的行為符合預期。
- 實測結果：（未測）

### 20. 時刻當 timecode（熱點模式）

- 狀態：已實作、已編譯，尚未實機測試。
- 設定：`time_of_day: "true"`（需要 `time_id`），兩塊以上接收器接同一個手機熱點，至少一塊上線、SNTP 或 HA 的時間有效。
- 步驟：
  1. 開機後等時間有效（最多幾分鐘）：確認 log「Timecode anchored to time of day (was off by N ms)」，timecode 等於當地時間。
  2. 兩塊 node 的 LTC 錄到同一台錄音機（`ltc_compare.py`），確認兩塊彼此對齊。
  3. 關掉再重開手機熱點（TSF 重設）：確認上線的 node 重新對時刻，全組一起跳一次，之後仍對齊；省電中的 node 在下一個對時窗跟上。
  4. 跑數小時，記下對時刻的次數與偏差：預期是漂移造成的少數小跳號（超過 2 幀），全組同時。
  5. 跨午夜：timecode 從 23:59:59 變回 00:00:00:00。
  6. 設成 `auto` 跟著基地台的接收器不自己對時刻（log 不會出現 anchored）。
- 通過：timecode 等於當地時間，全組對齊，跳號只在偏差超過 2 幀時發生。
- 實測結果：（未測）

### R1. ESP-NOW 對時

- 設定：A 跑基地台（沒有熱點時用 [examples/ltc-master.yaml](../examples/ltc-master.yaml)；用 XIAO 時把 `board` 改成 `seeed_xiao_esp32c3`、`pin` 改成 `GPIO5`、拿掉 GPIO37 的 Jam 按鈕），B 跑 [ltc-node.yaml](../ltc-node.yaml)，Time Source 選 `espnow`（HA 的「Time Source」，或把 substitutions 的 `source` 改成 `espnow`；改了會自動重開機）。B 的頻道：上線時在熱點頻道聽基地台，所以要測固定頻道的 `ltc-master.yaml`，B 要用 `power_mode: low_power` 並設 `channel:`（沒設就是 1，和基地台預設相同）。
- 預期 log：B「Initial sync done, free-running」；之後 1、5、15 分鐘各對時一次，再每 `resync_interval` 一次。B 還沒成功對時過、master 沒開時，每次對時窗結束印「No master beacons received yet (channel 1)」；成功對時過之後再失敗，改印「Sync window failed, retrying in 60 s」。
- 通過：B 鎖定；常規對時窗收到 12 筆（且至少 1.5 s）就提早結束，所以每窗約 12–16 筆 beacon（master 每秒 10 筆）；開機第一窗要自己量頻率，收到 20 筆且跨 8.5 s 才結束。（v0.3.0 之前窗不提早結束，每個 3 秒窗約 30 筆。）

### R2. ESP-NOW 頻寬基準

- 工具：[test/hw/espnow_bench](../test/hw/espnow_bench)。A 燒 `bw-tx.yaml`、B 燒 `bw-rx.yaml`（在那個資料夾裡 `esphome run`），錄 log 至少 3 輪（一輪 12 種情境、約 72 秒），再 `python3 bwsum.py log_B.txt` 彙整成表。
- 情境：
  - 灌滿（送完一筆、等送出回呼就送下一筆）：PHY 速率 1M / 11M / 24M / MCS7，酬載 250 B 與 1470 B（ESP-NOW v2 上限）。
  - 固定節奏：100 筆/秒 × 250 B（200 kbps）、50 筆/秒 × 1000 B（400 kbps），各在 1M 與 24M。
  - 都是廣播（沒有 ACK、沒有重送），所以掉包率就是鏈路本身的掉包。
  - 兩塊每 5 秒印一次晶片溫度（「TEMP」），只當參考。
- 記錄：每種情境的掉包率、實際吞吐量、每秒筆數、RSSI；兩塊距離與擺放。
- 這是基準，不設通過門檻；之後改無線電設定、加音訊串流時重跑同一套比較。

### R2b. PHY 速率、訊號強度與飽和掃描（音訊封包形狀）

- 目的：替音訊參考軌選 PHY 速率。原則是「在現場訊號強度下掉包仍低於門檻的最快速率」（PROGRESS.md 2026-12-08 決策）。要回答三個問題：
  1. R2 在 -31 dBm 看到的 OFDM 掉包（0.5–1.2 %）是不是接收端訊號太強造成的飽和？
  2. 各速率在不同訊號強度下的掉包率與**連續掉包長度**（冗餘只救得了隔壁 1 包，連續 2 包以上要靠補償）。
  3. 現行 11M 是 802.11b 舊速率，12M 以上的 OFDM 能不能取代它？
- 工具：[test/hw/espnow_bench](../test/hw/espnow_bench)（與 R2 同一套，接收端不變）。A 燒 `bw-tx-phy.yaml` 或 `bw-tx-sat.yaml`，B 燒 `bw-rx.yaml`（在那個資料夾 `esphome run`）。兩塊都要接天線。B 的 log 用 `tools/serial_log.py` 錄，每個位置、每個 suite 存成一個檔，再 `python3 bwsum.py <log>` 彙整。
- 封包形狀固定為現行音訊串流：1322 B（7 幀 SBC + 前 1 包冗餘）、每秒 54 包，廣播（沒有 ACK、不重送）。
- 兩個 suite：

| suite | 內容 | 每輪 |
|---|---|---|
| `phy` | 11M、6M、12M、18M、24M、36M、54M、MCS0、MCS3、MCS5、MCS7，各 20 s（約 1080 包，掉包率解析度約 0.1 %） | 約 4 分鐘 |
| `sat` | 11M、24M、MCS7，各在發射功率上限 20 / 14 / 8 / 2 dBm 下跑 10 s | 約 2.2 分鐘 |

- 接收端每個情境印一行：掉包率、RSSI 平均與最低、發射功率、**連續掉包長度分布**（`bursts=1/2/3-5/6+` 各出現幾次）和最長一次（`maxgap`）。
- 測試點以**訊號強度**區分，不記距離：用距離、牆、遮擋或發射功率，把 B 收到的 RSSI（看 11M 那一行的 `rssi_avg`）調到下表的範圍即可。測試環境比現場乾淨，現場只會更差，所以要測到比預期現場更弱的訊號，留出餘裕。

| 代號 | B 的 RSSI（11M） | 用途 | 跑什麼 |
|---|---|---|---|
| S1 | 約 -30 dBm（同一張桌上，重現 R2） | 飽和判斷 | `sat` ≥ 3 輪，`phy` ≥ 3 輪 |
| S2 | 約 -55 dBm | 正常 | `phy` ≥ 3 輪 |
| S3 | 約 -70 dBm | 偏弱 | `phy` ≥ 3 輪 |
| S4 | 約 -80 dBm（11M 開始掉包的邊緣） | 餘裕 | `phy` ≥ 3 輪 |
| S5（選用） | S2 的強度，同頻道上有另一支手機連熱點播影片 | 干擾 | `phy` ≥ 3 輪 |

- 每個測試點記錄：11M 的 RSSI 平均、用什麼方式調到這個強度（牆、遮擋、發射功率…），就夠了。
- 頻道：預設 1。選用：在 S2 把兩邊 YAML 的 `channel` 改成 6 和 11 各跑一輪 `phy`，看頻道間的差別。
- 預估時間：S1 約 20 分鐘，其他每點約 12 分鐘，全部約 1–1.5 小時（不含移動）。
- 判讀：
  1. **飽和**：S1 的 `sat` 中，如果 24M / MCS7 的掉包隨發射功率降低（RSSI 往 -45 到 -60 dBm 移動）而消失，11M 不受影響，就確認是強訊號飽和；實際使用時不必顧慮，必要時基地台調低功率即可。如果功率降了掉包還在，原因另查，OFDM 暫不採用。
  2. **選速率**：在 S3 中，掉包率 ≤ 1 %、而且連續 3 包以上（`3-5`、`6+`）幾乎不出現（暫定：每輪 ≤ 1 次）的速率裡，選最快的一個；S4 用來看它離崩潰還有多少餘裕。門檻是暫定值，實測後再定。
  3. 和同一測試點的 11M 比較：新速率在弱訊號下不應明顯比 11M 差，否則維持 11M。
  4. 不同速率需要的訊號強度不同，記錄「每個速率在哪個強度開始掉包」，就是之後判斷現場夠不夠用的依據。
- 空中時間參考（每包 1322 B 加 ESP-NOW 封包頭約 43 B，每秒 54 包；只算封包本身，不含等待空檔與退避，所以比 A3 的實測佔比低；計算值）：

| 速率 | 每包約 | 空中時間佔比 |
|---|---|---|
| 11M（DSSS / CCK，長前導碼） | 1185 µs | 6.4 % |
| 6M | 1850 µs | 10.0 % |
| 12M | 938 µs | 5.1 % |
| 18M | 634 µs | 3.4 % |
| 24M | 482 µs | 2.6 % |
| 36M | 330 µs | 1.8 % |
| 54M | 230 µs | 1.2 % |
| MCS0 | 1726 µs | 9.3 % |
| MCS3 | 466 µs | 2.5 % |
| MCS5 | 254 µs | 1.4 % |
| MCS7（短保護間隔） | 197 µs | 1.1 % |

- 這是無線電基準，不屬於韌體或硬體版本；不設通過門檻，結果決定音訊的預設速率。換天線、換外殼或改無線電設定時重跑。
- 實測結果：（未測）

### R3. 參考中斷與恢復

- 步驟（ESP-NOW）：R1 鎖定後拔掉基地台的電源 1 分鐘以上再接回（master 重開機會換 session）。
- 步驟（熱點）：第 2 項鎖定後關掉手機熱點至少 2–3 分鐘再打開（BSSID、頻道可能改變）。做兩輪：一輪兩顆都上線；一輪一顆上線、一顆在省電（混合版進省電後會記得上線時學到的 BSSID，這輪才測得到那條路徑）。
- 預期：中斷期間 node 印對時失敗（「Sync window failed, retrying in 60 s」或等待 master / 熱點的訊息），LTC 持續輸出；參考回來後在下一次對時窗重新鎖定。
- 通過：不用重開 node 就自己接回來。熱點重開後 TSF 重新計時，會看到很大的對時誤差並跳號（已知限制），但各台跳的量相同，仍然對齊。
- 測試方法的坑：用 esptool 讓 master 回來不會啟動應用程式。`--after no-reset` 會讓 C3 停在 ROM 下載模式（不發送）；`--before no-reset --after hard-reset` 也沒有真的開機。要重啟 C3 請拔插電源，或開啟序列埠（會重設 C3）。master 沒真的開機前，node 的重試會一直失敗，這不是 node 的問題。

### R4. 溫度補償功能

- 步驟：node 鎖定後持續跑 30 分鐘以上，再重開機一次。
- 預期 log：開機後約 30 分鐘「Saved temperature model c0=… c1=… c2=…」（沒學到時是「Temperature model not learned yet (…): not saved」）；重開機後「Loaded temperature model c0=…」，數值和存的一致。溫度讀值（`temperature` 感測器）有在更新。
- 存檔條件：30 分鐘存檔只在溫度項已學到時才存（TempRateModel：至少 3 個對時點、晶片溫度散布至少 2 °C）；沒學到就略過，並印出「Temperature model not learned yet (N points, X.X C spread; needs 3 points over 2 C): not saved」。
- 流程：用 [test/hw/heat](../test/hw/heat) 的加熱器讓晶片升溫。master 先跑著，在 test/hw/heat 目錄 `esphome run r4-node.yaml` 燒錄 node B（ESP-NOW 接收器加 resync 2 分鐘、logger.log 行和加熱器）；用 `tools/serial_log.py` 同一個 log 連續錄至少 35 分鐘，看到「Saved temperature model」；再重新開啟序列埠（會重設 node），找「Loaded temperature model」。開序列埠會重設 C3，所以中途不能換 log，要一次錄完。
- 加熱器：開機後 480 s 到 890 s，每 100 ms 發送 10 ms，只在晶片低於 min(開始時溫度 + 8 °C, 60 °C) 時發送；15 分鐘校正前就關掉。node 在對時視窗之間會停 Wi-Fi，所以加熱器自己啟動 Wi-Fi。
- 安全規則：加熱器一定要限制在開始溫度 + 8 °C 和 60 °C 以內，絕不能連續發送（裸板 XIAO C3 約 90 秒就從 32 °C 升到 80 °C 以上）。
- 通過：會存、會讀回。補償效果好不好屬於階段 2。
- 注意（432f905 之後）：溫度模型現在會剔除平滑後晶片溫度變化超過 3 °C 的區間，所以上述加熱器升溫那一段會被略過；模型仍會從穩定的高溫 / 低溫區間學到溫度項，但 R4 流程還沒用新韌體重跑。新存檔格式（preference v2）含學過的溫度範圍，舊存檔會被忽略並重新學一次；30 分鐘存檔被略過時會印出原因。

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
- ⚠️ **SNR 的限制**：波形 SNR 只對 SBC / ADPCM、以及同一種編碼的不同設定之間比較有意義。Opus 和 LC3 會用感知方式取代噪音，聽起來沒問題波形 SNR 也會很低（例如 Opus 32 kbps 是負值）。主觀音質不測（使用者決定）；保真度改看 A2 的 LTC 時間細節。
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

### A3. ESP-NOW 音訊保護掃描

- 目的：音訊參考軌（[audio-reference.md](audio-reference.md) 實驗 3）的無線電部分：用接近真實編碼的串流，比較「無保護 / 重送 / 冗餘」在 1M 與 11M 下的空中時間、對人為掉包的救回率，以及同步有沒有被影響。不含類比量測。
- 工具：[test/hw/espnow_proto](../test/hw/espnow_proto)。A 燒 `proto-tx.yaml`、B 燒 `proto-rx.yaml`，用 `tools/serial_log.py` 錄兩塊的 log。頻道 1，兩輪 × 12 組 × 每組 10 秒。
- 串流（形狀比照選定的編碼）：SBC 48k dual bitpool 20，每包 7 幀（644 B）、每 18.67 ms 一包；Opus 96 kbps，每包 240 B、每 20 ms 一包；另加 32 B 標頭。
- 保護方式：none；rtx2（每包送兩次，第二次晚 3 ms）；red1（每包也夾帶前一包，大小約兩倍）。PHY 1M 與 11M。
- `TXP` / `RXP` 回報：
  - TXP：空中時間佔比（送出請求到回呼的時間加總 / 實際時間）、送出失敗數。
  - RXP：RX 對同一串流同時套四種掉包模型（不丟、隨機 5 %、隨機 20 %、連續掉包：Gilbert 模型，平均一串 4 筆傳輸、整體約 4.8 %，逐筆傳輸判定），各自統計救不回來的封包 %；真實空中掉包；同步（硬體接收戳對發送回呼，同 R5，只用第 0 份副本）的 std 與 p99。
- ⚠️ 空中時間佔比包含回呼延遲，是上限，不是精確的空中時間。
- 通過：基準，沒有硬門檻。同步要維持 R5 的水準，不能因串流或保護而變差。
- 彙整：`python3 test/hw/espnow_proto/protosum.py log_A.txt log_B.txt`，把兩塊的 log 合成一張表。

### A4. 時間分散冗餘

- 目的：A3 的冗餘只夾帶前一包，對連續掉包無效。這項測夾帶更早的封包（時間分散）能不能救回連續掉包，以及要付出多少空中時間與延遲。
- 工具：[test/hw/espnow_proto](../test/hw/espnow_proto) 的 `suite: 4`。A 燒 `proto4-tx.yaml`、B 燒 `proto4-rx.yaml`，用 `protosum.py` 彙整。只測 11M，每組 10 秒，2–3 輪。
- 保護：none；red1 / red2 / red3 = 每包也夾帶第 n-1 / n-2 / n-3 包；red1+3 = 夾帶 n-1 與 n-3。增加延遲 = 最大偏移 × 封包間隔。
- 掉包模型改以時間計：不丟、隨機 5 %、連續掉包平均 20 ms、平均 60 ms（長度與間隔都是指數分布，整體約 5 % 的時間）。
- 通過：基準，沒有硬門檻；同步要維持 A3 的水準。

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

- A：master（ltc-master.yaml 改成 XIAO，`pin: GPIO5`），B：ltc-node-espnow.yaml。（當時用的 `ltc-node-espnow.yaml` 已併入 `ltc-node.yaml`，2026-12-07 移除；現在用 Time Source 選 `espnow`。）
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
- 波形 SNR 只對 SBC / ADPCM 和同一編碼的設定比較有意義；Opus、LC3 以感知方式取代噪音，聽起來沒問題波形 SNR 也低（Opus 32 kbps 甚至是負值）。主觀音質不測（使用者決定），保真度以 A2 的 LTC 時間細節為準。
- Espressif 的 SBC 解碼器只有 mSBC 模式（16 kHz 單聲道）有 PLC；兩聲道音樂要用的標準 SBC 沒有，掉的幀要自己補償，或用冗餘 / 重送保護。
- 給無線電端的幀大小：SBC 一幀 2.7 ms，一包要放好幾幀；Opus 20 ms 在 32 / 64 / 96 kbps 分別是每包 80 / 160 / 240 B；ADPCM 一區塊 512 B。
- 尚未量：Wi-Fi 接收開著時的負擔。主觀音質不測。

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

### 2026-12-06：A3 ESP-NOW 音訊保護掃描（同樣兩塊 XIAO ESP32C3，接天線、同一張桌子）

條件：頻道 1，兩輪 × 12 組 × 10 秒。每格「第 1 輪 / 第 2 輪」；救不回來的封包 % 是人為掉包後的結果。

1M：

| 串流與保護 | 空中時間佔比 | 隨機 5 % | 隨機 20 % | 連續掉包 | 同步 std |
|---|---|---|---|---|---|
| SBC 無保護（676 B） | 40.7 / 41.5 % | 6.5 / 3.2 | 19.7 / 22.0 | 3.2 / 0.2 | 5.3–6.3 µs |
| SBC rtx2 | 79.8 / 81.2 % | 0 / 0.6 | 4.5 / 4.9 | 2.2 / 3.2 | 5.2–5.7 µs |
| SBC red1（1320 B） | 72.3 / 70.1 % | 0.6 / 0.2 | 4.1 / 2.6 | 6.3 / 3.9 | 5.9 µs |
| Opus 無保護（272 B） | 23.4 / 22.6 % | 3.8 / 5.6 | 21.0 / 23.2 | 1.2 / 2.4 | 5.3–5.5 µs |
| Opus rtx2 | 41.2 / 41.0 % | 0.2 / 0 | 4.2 / 4.4 | 6.0 / 1.6 | 4.6–4.9 µs |
| Opus red1（512 B） | 33.4 / 29.8 % | 0.2 / 0 | 3.6 / 6.8 | 2.4 / 3.2 | 5.4 µs |

11M：

| 串流與保護 | 空中時間佔比 | 隨機 5 % | 隨機 20 % | 連續掉包 | 同步 std |
|---|---|---|---|---|---|
| SBC 無保護 | 11.9 / 10.6 % | 4.1 / 5.8 | 19.6 / 21.0 | 1.7 / 2.8 | 5.0 µs |
| SBC rtx2 | 21.8 / 19.0 % | 0 / 0.2 | 3.5 / 4.1 | 5.8 / 4.8 | 4.8–5.3 µs |
| SBC red1 | 14.2 / 13.6 % | 0.2 / 0 | 3.2 / 3.5 | 3.4 / 2.2 | 5.0–5.1 µs |
| Opus 無保護 | 11.1 / 7.0 % | 6.6 / 5.0 | 19.6 / 18.0 | 2.4 / 2.0 | 5.2–5.7 µs |
| Opus rtx2 | 19.3 / 15.7 % | 0.2 / 0.8 | 3.0 / 4.8 | 3.8 / 6.2 | 5.1–5.5 µs |
| Opus red1 | 9.8 / 10.8 % | 0.4 / 0.6 | 5.2 / 5.0 | 5.0 / 7.4 | 4.9–5.2 µs |

真實空中掉包（沒人為丟包）：全部組別都是 0，只有一次掉了一包（0.2 %）。送出失敗 0。同步 p99 到處都是 18–30 µs。

結論：

- 同步不受串流、大小、速率、保護影響：硬體戳抖動每組都約 5 µs std。
- 隨機掉包：重送與冗餘都能把 5 % 降到約 0–0.8 %、20 % 降到約 3–7 %，接近理論值 p² = 0.25 % / 4 %。
- 連續掉包：兩種都沒用（剩 2–7 %，沒比無保護好），因為重送（晚 3 ms）和冗餘（下一包）都落在同一串掉包裡。要防連續掉包得有時間分散：更晚的重送、夾帶更早的封包（n-2、n-3）、交錯，代價是延遲。限制：連續掉包模型以傳輸筆數計，不是以時間計。
- 空中時間：1M 對 SBC 加保護太貴（70–80 %）；11M 都放得下：SBC red1 約 14 %、Opus red1 約 10 %、rtx2 約 16–22 %。冗餘比重送省空中時間，因為 11M 下每筆傳輸的固定開銷佔大宗。
- 方向：11M 加冗餘；下一步測時間分散的冗餘 / 交錯對連續掉包的效果，並決定延遲預算 D。

### 2026-12-06：A4 時間分散冗餘（同樣兩塊，接天線、同一張桌子，只測 11M）

條件：每組 10 秒，2–3 輪取平均。數字是救不回來的音訊封包 %。

| 串流 | 保護 | 封包 B | 空中時間 % | 隨機 5 % | 連續 20 ms | 連續 60 ms | 增加延遲 ms | 同步 std µs | 輪數 |
|---|---|---|---|---|---|---|---|---|---|
| SBC bp20 | 無 | 676 | 11.8 | 4.71 | 4.65 | 5.90 | 0 | 4.4 | 3 |
| SBC bp20 | red1 | 1320 | 13.4 | 0.19 | 1.06 | 2.20 | 18.7 | 3.9 | 3 |
| SBC bp20 | red2 | 1320 | 13.2 | 0.13 | 0.69 | 3.33 | 37.3 | 3.9 | 3 |
| SBC bp20 | red3 | 1320 | 12.8 | 0.29 | 0.47 | 2.83 | 56.0 | 3.8 | 2 |
| Opus 96k | 無 | 272 | 7.4 | 3.13 | 6.16 | 5.15 | 0 | 4.5 | 2 |
| Opus 96k | red1 | 512 | 7.7 | 0.10 | 1.21 | 2.42 | 20.0 | 3.5 | 2 |
| Opus 96k | red2 | 512 | 7.2 | 0.00 | 1.11 | 3.03 | 40.0 | 3.6 | 2 |
| Opus 96k | red3 | 512 | 8.4 | 0.00 | 0.60 | 1.11 | 60.0 | 3.8 | 2 |
| Opus 96k | red1+3 | 752 | 11.2 | 0.00 | 0.30 | 2.33 | 60.0 | 3.9 | 2 |

SBC red1+3 會是 1964 B，超過 ESP-NOW v2 的 1470 B 上限，送不出去（沒有結果）。真實空中掉包 0。

結論：

- 掉包改以時間計之後，冗餘有用（A3 以傳輸筆數計的連續掉包模型看不出來）：20 ms 連續掉包從約 5–6 % 降到 red1 的約 1 %，red3 或 red1+3 約 0.3–0.6 %。
- 60 ms 連續掉包只救回一部分（剩 1–3 %），因為偏移（19–60 ms）和掉包長度差不多；要蓋住它，偏移得比掉包更長，也就是更多延遲。
- 11M 下冗餘的空中時間很便宜：SBC 11.8 → 約 13 %，Opus 7.4 → 7–8 %（red1+3 為 11 %）。同步維持約 4 µs。
- 樣本很小（每列 20–30 秒、只有幾十次連續掉包），小於約 1 % 的差異是雜訊。
- 實用選擇：偏移 2–3 包（40–60 ms）的冗餘，延遲預算 D 約 60–80 ms（含幀長與抖動）；更長的罕見連續掉包退回 PLC（Opus）或靜音 / 自行補償（SBC）。SBC 每包 644 B，1470 B 內只放得下一份冗餘；要放兩份得把每包的幀數縮小。

### 2026-12-06：R3 參考中斷與恢復、R4 溫度模型存讀（ESP-NOW；同樣兩塊 XIAO ESP32C3，接天線）

環境：A = master（ltc-master.yaml 改成 XIAO，`pin: GPIO5`），B = ltc-node-espnow.yaml 加 logger.log 行；先清除 flash；main `2994d9a`。（當時用的 `ltc-node-espnow.yaml` 已併入 `ltc-node.yaml`，2026-12-07 移除；現在用 Time Source 選 `espnow`。）

**R3（✅，ESP-NOW；熱點版見下方 2026-12-06 晚）**

- B 首次鎖定 16:30:17，1、5 分鐘校正成功。
- 16:44:17 讓 master 停止發送（esptool `--after no-reset` 把 C3 留在 ROM 下載模式）。16:45:18 的 15 分鐘校正失敗：「Sync window failed, retrying in 60 s」，之後每約 60 秒重試（16:46、16:47、16:48、16:49、16:50、16:51），LTC 持續輸出（free-run）。
- 方法的坑：用 esptool（`--before no-reset --after hard-reset`）讓 master 回來沒有啟動應用程式；約 16:52:30 開啟序列埠（重設 C3）後 master 才真的開機。在那之前的重試失敗是因為 master 還沒發送。
- 16:52:42 的下一次重試重新鎖定（master 真的回來後一個重試間隔內），node 沒重開。
- master 重開機後回報的對時誤差為 -1315509888 µs（約 -1315 s）：master 的時間軸從 start_timecode 重新開始，node 跟著新時間軸，timecode 跳號。和已知限制「熱點重開會讓 timecode 跳號」同類，已加入已知限制。

**R4（⬜，不是失敗）**

- node 開機 30 分鐘（約 17:00）沒有出現「Saved temperature model」。依設計，`save_model_()` 只在溫度項已學到時才存（至少 3 個對時點、溫度散布至少 2 °C）；R3 的中斷讓約 8 分鐘的對時沒了，模型還沒學到，存檔就被靜默略過。
- 開 Mac 序列埠會重設 C3，所以無法在不重開 node 的情況下延長；R4 需要一個連續的 log。
- 重跑計畫：本機測試設定 resync_interval 設 2 分鐘；前 20 分鐘用手指暖機一次，讓散布達到 2 °C 以上；一個 log 錄至少 35 分鐘；再重新開啟序列埠（重設 node），找「Loaded temperature model」。

### 2026-12-06：R4 重跑（加熱器）

環境：A = master 持續運行；B = test/hw/heat/r4-node.yaml（當時的 ltc-node-espnow + resync 2 分鐘 + logger.log 行 + 加熱器），先清除 flash。

**R4（✅）**

- 為什麼要加熱器：模型要學到溫度項才存（至少 3 個對時點、散布至少 2 °C），放在桌上的板子 30 分鐘內不一定變化 2 °C；改用可控的負載：node 自己的無線電發送。
- 事故（第一次嘗試）：連續發送讓晶片約 90 秒內從 32 °C 升到讀值 97.5 °C（超過 80 °C 已在感測器設定範圍外，讀值不可靠）；約 100 秒後用下載模式停掉。node 重開後正常運作。教訓：不加溫度上限絕不連續發送，無線電會讓裸板 XIAO C3 很快升溫。
- 另外發現：node 在對時視窗之間會停 Wi-Fi（`esp_wifi_stop`，為省電的設計），所以加熱器要自己啟動 Wi-Fi。
- 最終加熱器（test/hw/heat/heat.h）：開機後 480–890 s，每 100 ms 發送 10 ms，只在晶片低於 min(開始時溫度 + 8 °C, 60 °C) 時發送；開始溫度 33.5 °C，上限 41.5 °C；讀值約 39–46 °C（突發時有一筆 64.5 °C 讀值，判斷為感測器雜訊）；15 分鐘校正前關閉。
- 時間軸：首次鎖定 17:36:54；加熱 17:44:42–17:51:32；15 分鐘校正 17:51:55 成功；18:06:42（開機 30 分鐘）「Saved temperature model c0=-5.203 c1=0.3613 c2=-0.00381」；18:14:42 重新開啟序列埠重設 node →「Loaded temperature model c0=-5.203 c1=0.3613 c2=-0.00381」（完全一致），接著「Initial sync done」。
- 結果：會存、會讀回，通過。

### 2026-12-06（晚）：第 2 項重確認、第 5 項設定同步（兩塊 XIAO ESP32C3，接天線）

環境：兩塊都接天線，韌體 main `432f905`（含溫度模型小改）；本機測試設定 = ltc-node.yaml（混合版）加熱點帳密與 logger.log 行；先清除 flash。手機熱點「wide」，頻道 6。A 在開機 6 分鐘後用 `id(ltc).set_fps("30")` 模擬 HA 改 fps；B 設 `online_timeout` 3 分鐘、`resync_interval` 2 分鐘、`usb_keeps_online: false`（插著 USB 也進省電）。

**第 2 項 熱點對時，接天線後重確認（✅，LED 未接）**

- RSSI：A -56 dBm、B -50 dBm（沒接天線時 -80 到 -88 dBm）。
- 兩顆都在開機後 29.3 秒印出「Initial sync done, free-running」（18:36:51 → 18:37:20），剛好在 LT-2（≤ 30 s）內，但很貼近上限（Wi-Fi 連線加 12 秒初始視窗）。
- 接天線後 20 分鐘沒有再出現「ltc_gen took a long time」警告（只有連線時一次 ESPHome 自己 Wi-Fi 元件的「wifi took a long time 544 ms」）。所以先前 79–258 ms 的主迴圈卡頓是沒接天線的重連迴圈造成的，不需要改程式。
- LED 還沒接，未檢查。

**第 5 項 設定同步（✅）**

- 18:39:51 B 進省電：「Entering low-power mode (hotspot 'wide', channel 6)」。
- 18:42:51 A：「Settings changed locally -> rev 1, broadcasting」。
- 18:52:21 B（省電中，在 15 分鐘校正視窗）：「Adopting settings rev 1 from D4EEC858 (fps 30)」。延遲約 9.5 分鐘，是因為開機後前 15 分鐘省電中的 node 只在 1 / 5 / 15 分鐘校正視窗醒來；之後是一個對時間隔。
- 18:56:50 兩顆都重設（序列埠重開）：都印出「Restored synced settings rev 1 (fps 30)」、「Frame rate: 30」，接著「Initial sync done」。

### 2026-12-06（晚，後段）：R3 熱點版、v0.3.0 韌體檢查（兩塊 XIAO ESP32C3，接天線，手機熱點「wide」）

**R3 熱點版 第 1 輪：兩顆都上線（✅）**

- 混合版（main 69c787f 前後的韌體加本機測試設定）。19:06:50 關熱點（「Auth Leave」），兩顆約每 30 秒重試 Wi-Fi、每 60 秒重試對時，LTC 持續輸出。
- 熱點重開後 BSSID 換了（2A:29:40:E4:D6:F9 → 82:07:62:34:A1:6B），頻道 6 → 1；兩顆 19:12:17–19 重連並重新對時，沒有重開機。
- 對時誤差顯示 -14919 s：熱點的 TSF 重新計時，timecode 跳號（已知限制）；兩顆跳的量相同，仍然對齊。

**R3 熱點版 第 2 輪：B 在省電（找到 bug，修正後 ✅）**

- 用 25fd591 的第一次嘗試失敗：混合版進省電後仍用上線時學到的 BSSID 過濾 beacon（`keep_bssid_`）；手機熱點重開後 BSSID 是新的隨機值，B 雖然找到熱點（「Hotspot 'wide' on channel 1, RSSI -50」），每個視窗都失敗（「Sync window failed, retrying in 60 s」），而且不上線就永遠無法重新對時。
- 7934855 修正：視窗失敗或找不到熱點時忘掉 BSSID，改回用 SSID 比對。
- 用 7934855 重測：B 19:47:25 進省電；關熱點，19:49:54「Sync window failed」；熱點回來後 19:50:56「Hotspot 'wide' on channel 1」，同一個視窗就重新對時（狀態「free-run (0 min since sync)」，timecode 跳到 00:00:16），約 30 秒內再次鎖定。

**v0.3.0 韌體檢查（25fd591 / 7934855）**

- 「locked」（LED、HA Locked）在實機上從來沒變 true：原本要求相位誤差 < 100 µs 連續 60 幀，但實測相位誤差 RMS 約 122 µs（RMT 中斷裡取的幀結束時間戳會散開；R5 也看到 120–140 µs）。7934855 改成 0.5 ms 鎖定 / 2 ms 失鎖（仍比 15 ms 小 30 倍），之後統計行顯示「locked yes」。中斷抖動本身留到階段 3（每幀路徑放 IRAM）。
- `log_stats: 30s` 輸出例：「stats: online, low power in 2 min | tc 00:05:03:04 | locked yes | ppm -2.138 | sync err 0 us | phase rms ... | 41.5 C | model not yet (1 pts, 0.0 C spread)」。
- 提早結束對時視窗後，開機到「Initial sync done」26 秒（19:33:42 → 19:34:08），原本 29.3 秒。

**設計備註：同步來的設定優先於 YAML**

- B 用了 A 同步來的 30 分鐘上線時間，而不是自己 YAML 的 3 分鐘，直到本機測試設定關掉 `settings_sync` 才照 YAML。這是設計（見 README「設定同步」）；測試時要讓 node 用自己的 YAML 值，先關 `settings_sync` 或按「Reset Synced Settings」。
