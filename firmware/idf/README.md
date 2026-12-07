# 原生 ESP-IDF 韌體

不使用 ESPHome 的 LTC node / master 韌體，目標晶片 ESP32-C3（Seeed XIAO ESP32C3）。
和 ESPHome 版在同一個 repo、不同資料夾（不是分支），核心共用 `components/ltc_gen/`：

- `ltc_core.h`：LTC 編碼、SyncClock、溫度模型、相位控制、ESP-NOW 封包
- `ltc_params.h`：參數定義、預設值、驗證、儲存 key、`Store` 介面
- 之後的裝置層 `ltc_device.{h,cpp}`（`ltc_device::LtcDevice`）

`main/CMakeLists.txt` 以相對路徑 `../../../components/ltc_gen` 引用，不複製、不用 symlink
（ESPHome 要從 `components/ltc_gen` 抓 external component）。

## 狀態

已接上裝置層：開機初始化 NVS、從 Kconfig 讀設定並驗證（含 start timecode 與 drop-frame 標號檢查）、
把設定摘要印到 log，然後啟動 `ltc_device::LtcDevice`（與 ESPHome 版同一份 `components/ltc_gen/ltc_device.cpp`：
RMT 輸出、熱點 beacon / ESP-NOW 對時、溫度模型、設定同步）。已用 ESP-IDF 5.5.6 編譯通過（Mac 本機），
**尚未實機驗證**。

## 編譯

需要 ESP-IDF 5.5.x（CI 與 ESPHome 版固定用 5.5.6）。

```bash
cd firmware/idf
idf.py set-target esp32c3
idf.py menuconfig        # "LTC node" 選單：角色、時間來源、SSID、頻道、fps、timecode、腳位等
idf.py build flash monitor
```

`sdkconfig.defaults` 只放必要項目（目標晶片、160 MHz、tick 1000 Hz、log INFO）。

## 設定

全部在 menuconfig 的 `LTC node`，對應 `ltc_params::Config` 與 `Hardware`：

- 預設腳位與 `ltc-node.yaml` 相同：LTC 在 GPIO5（D3）、line 腳在 GPIO6（D4）、PPS 不用（-1）。
- 時間來源 `hotspot` 必須填熱點名稱（SSID）。**不需要熱點密碼**：只被動擷取 beacon，不連線。
- 角色 master 或來源 `espnow` 必須指定頻道 1..13，且全組要一致。
- `sync_group` 與 ESPHome 版用同一個 FNV-1 雜湊（`ltc_params::fnv1_hash`），
  同組的原生版與 ESPHome 版 node 會互相同步設定（ESP-NOW settings sync）。
- NVS 的 key 上限 15 字元，所以用 `fnv1_hash(key)` 的 8 位十六進位當 key，存成 blob。

## v1 不支援

- Home Assistant、web UI、OTA
- 混合版的上線模式（開機後上線、再轉低功耗）
- `wifi` 時間來源（連 AP 取 TSF）
- 執行中改設定：設定只能用 Kconfig（重新編譯燒錄）；但仍會收 ESP-NOW 設定同步（fps、對時間隔等）
