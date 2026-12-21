# 原生 ESP-IDF 韌體

不使用 ESPHome 的 LTC node / master 韌體，目標晶片 ESP32-C3（Seeed XIAO ESP32C3）。
和 ESPHome 版在同一個 repo、不同資料夾（不是分支），核心共用 `components/ltc_gen/`：

- `ltc_core.h`：LTC 編碼、SyncClock、溫度模型、相位控制、ESP-NOW 封包
- `ltc_params.h`：參數定義、預設值、驗證、儲存 key、`Store` 介面
- 之後的裝置層 `ltc_device.h` 與 `ltc_device*.cpp`（`ltc_device::LtcDevice`；`ltc_device.cpp` 啟動、即時任務、RMT 輸出、主迴圈，`_radio` 無線電與 ESP-NOW，`_sched` 對時排程、電源管理、base，`_settings` 設定同步，`_status` 溫度、狀態、LED、電池；共用常數在 `ltc_device_priv.h`）

`main/CMakeLists.txt` 以相對路徑 `../../../components/ltc_gen` 引用，不複製、不用 symlink
（ESPHome 要從 `components/ltc_gen` 抓 external component）。

## 狀態

已接上裝置層：開機初始化 NVS、從 Kconfig 預設值加 NVS 設定檔組出設定並驗證（含 start timecode 與 drop-frame 標號檢查），提供 USB 序列埠主控台、
把設定摘要印到 log，然後啟動 `ltc_device::LtcDevice`（與 ESPHome 版同一份 `components/ltc_gen/ltc_device*.cpp`：
RMT 輸出、熱點 beacon / ESP-NOW 對時、溫度模型、設定同步）。已用 ESP-IDF 5.5.6 編譯通過（Mac 本機），
**尚未實機驗證**。

## 設定的來源與層次

由低到高：

1. **內建預設值**：menuconfig 的 `LTC node`（Kconfig）。**Kconfig 只提供內建預設值**，改了要重新編譯燒錄才生效。
2. **設定檔**：NVS（namespace `ltc`、key `settings`）裡的一段 JSON，內容就是 `ltc_params::to_json`；
   參數表在 `components/ltc_gen/ltc_settings.h`。開機時蓋在預設值上；沒寫到的 key 沿用預設值。
3. **裝置自己保存的值**：同組同步來的 SYNCED 值（fps、對時間隔等）、NODE 值（輸出位準）。
   這些由 `LtcDevice` 用 `NvsStore` 存，優先於設定檔。

開機流程：Kconfig 預設值 → 讀設定檔並套用 → `finalize()` 與原生專屬檢查 → 啟動裝置。
設定檔解析失敗、有不合法的值（log 會印原因與 key）或通不過檢查時，**整份設定檔被忽略**，用 Kconfig 預設值開機；
連預設值都不合法才會停機。未知的 key 只記一行警告。

原生專屬檢查（`main/native_check.h`）：hotspot 來源必須有 `hotspot_ssid`；master 或 espnow 來源必須指定頻道 1..13；
`wifi` 來源原生版不支援。**不需要熱點密碼**：只被動擷取 beacon，不連線。

預設腳位與 `ltc-node.yaml` 相同：LTC 在 GPIO5（D3）、line 腳 GPIO6（D4）、PPS 不用（-1）、
鎖定 LED GPIO20（D7）、電池 ADC GPIO3（D1，分壓比 2.0）。

`sync_group` 與 ESPHome 版用同一個 FNV-1 雜湊，同組的原生版與 ESPHome 版 node 會互相同步設定。

## 序列埠主控台

主控台走 XIAO ESP32C3 的 USB-Serial-JTAG（`sdkconfig.defaults` 已設 `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`；
若專案資料夾裡已有舊的 `sdkconfig`，要刪掉重建或在 menuconfig 改）。用 `idf.py monitor` 或任何序列終端機（提示字元 `ltc> `）。
主控台 task 優先權 1，遠低於裝置的即時 task；所有對 `LtcDevice` 的呼叫都丟給主迴圈執行，不影響 LTC 計時。

| 指令 | 說明 |
|---|---|
| `show` | 列出所有參數：設定檔的值、未存檔的修改（`*`）、live 參數的裝置目前值（`[running: ...]`）、scope、說明 |
| `get <key>` | 看一個參數 |
| `set <key> <value...>` | 改暫存的設定；整行剩下的都是值（SSID 可含空格；要保留連續空格請用雙引號包起來）。live 參數同時套用到執行中的裝置，其他需要重開機 |
| `save` | 檢查暫存的設定（`finalize` + 原生專屬檢查）通過後寫入 NVS，並列出需要重開機才生效的項目 |
| `export` | 印出設定檔（漂亮 JSON）與一行可直接貼到別台 `import` 的指令 |
| `import "<json>"` | 把 JSON 套到暫存設定（全部成功或全部不套）；不會自動存檔，要再 `save` |
| `reset` | 刪除 NVS 裡的設定檔（重開機後回到 Kconfig 預設值） |
| `restart` | 重開機 |
| `status` | 狀態、timecode、是否鎖定、ppm、對時誤差、溫度、電池電壓、設定 rev |
| `jam` / `sync` | 重新取時間（master）或全組重啟 timecode / 立刻開一個對時視窗 |

live 參數（`ParamDef.live`）：`fps`、`output_level`、`resync_interval`、`online_timeout`、`power_mode`。
`online_timeout` 與 `power_mode` 只有混合版（有 Wi-Fi）用得到，原生版沒有效果。
其餘參數改了要 `save` 再 `restart`。

範例：

```text
ltc> show
settings file: none (Kconfig defaults)
  role                       = node  (build) node or master
  ...
  fps                        = 30  (synced, live) 24, 25, 29.97df or 30
ltc> set hotspot_ssid My Phone
hotspot_ssid = My Phone
needs a restart to take effect.
type save to keep it across reboots.
ltc> set fps 25
fps = 25
applied to the running device now.
type save to keep it across reboots.
ltc> save
saved.
restart to apply: hotspot_ssid
ltc> restart
```

### 批次設定多台

1. 在第一台用 `set` / `save` 設好，再 `export`。
2. 複製 `export` 印出的 `import "{...}"` 那一行，貼到其他台的主控台。
3. 每台 `show` 確認，`save`，`restart`。

換一組只需要改的值（例如另一台的 `pin`）時，先 `import` 再 `set`。
`import` 的 JSON 要放在雙引號內、內部的 `"` 與 `\` 要跳脫，`export` 印出的那一行已經處理好。
JSON 單行上限約 1000 字元。

## 編譯

需要 ESP-IDF 5.5.x（CI 與 ESPHome 版固定用 5.5.6）。

```bash
cd firmware/idf
idf.py set-target esp32c3
idf.py menuconfig        # "LTC node" 選單：內建預設值
idf.py build flash monitor
```

純邏輯的主機測試（原生專屬規則與設定檔來回）：
`cd firmware/idf/host_test && g++ -std=c++17 -I../../../components/ltc_gen -I../main test_native_check.cpp -o /tmp/t && /tmp/t`

## v1 不支援

- Home Assistant、web UI、OTA
- 混合版的上線模式（開機後上線、再轉低功耗）
- `wifi` 時間來源（連 AP 取 TSF）
- 網頁設定介面（目前只有序列埠主控台）；ESP-NOW 設定同步照常運作
