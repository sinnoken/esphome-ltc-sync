# esphome-ltc-sync：給 Claude 的維護說明

ESPHome external component（`components/ltc_gen`）：ESP32 產生 SMPTE LTC，用手機熱點 beacon 的 TSF（或 ESP-NOW master）讓多台 node 同步。使用者用繁體中文溝通。

## 開始工作前

1. 先讀 `PROGRESS.md`：目前版本、交接（下一步）、哪些已在實機驗證、功能測試清單、暫緩項目。
2. 改到相關行為前查 `docs/decisions.md`（設計決策紀錄）。不要推翻裡面的決定，除非使用者明確要求；要改就在該表加一列新的決策與原因。

## 進度維護規則

- 每次工作有結果（功能完成、測試通過或失敗、使用者回報實測數據、決策改變），就更新 `PROGRESS.md`：狀態表、測試清單打勾並附一行結果摘要、最後更新日期。決策寫進 `docs/decisions.md`；實測原始數據寫進 `docs/test-results/<日期>.md`（一天一檔），不要堆在 PROGRESS.md。
- 實機狀態只能依使用者提供的數據或 log 標 ✅；沒有就維持 ⬜。模擬或編譯通過不等於實機驗證。
- 發版時同步更新 `CHANGELOG.md`、根目錄 `ltc-node.yaml` 的 `project_version`，以及 `firmware/idf/CMakeLists.txt` 的 `PROJECT_VER`。

## 結構

- `components/ltc_gen/ltc_core.h`：不依賴 ESP-IDF 的核心（LTC 編碼、SyncClock、溫度模型、相位控制、ESP-NOW 封包），可在 PC 上測試
- `components/ltc_gen/ltc_device.h` + `ltc_device*.cpp`：只依賴 ESP-IDF 的裝置層，按功能分檔：`ltc_device.cpp`（啟動、即時任務、RMT 輸出、loop）、`_radio`（無線電、beacon 擷取、ESP-NOW 收發、音訊接線）、`_sched`（對時視窗、電源管理、基地台）、`_settings`（設定同步）、`_status`（狀態、溫度模型存檔、LED、電池）；共用常數在 `ltc_device_priv.h`。新增 .cpp 要同步加進 `firmware/idf/main/CMakeLists.txt` 的 SRCS；ESPHome 版與原生版共用。需要外部提供的東西走 `Host`（Wi-Fi 元件開關、連線狀態、系統時間是否有效），儲存走 `ltc_params::Store`；log 經 `ltc_log.h`（在 ESPHome 裡用 ESPHome 的 log）
- `components/ltc_gen/ltc_gen.{h,cpp}`：ESPHome 轉接層（YAML setter、HA 實體、wifi / time 元件、preferences 版 Store、lambda API 轉呼叫）
- `components/ltc_gen/ltc_params.h`：參數定義、預設值、驗證、儲存 key 與 Store 介面（不依賴 ESPHome，供未來原生 ESP-IDF 韌體共用）
- `components/ltc_gen/audio_core.h`：音訊參考軌的主機端核心（封包、時間軸、抖動緩衝、掉包補償、重新取樣、播放相位控制、測試訊號、DAC 時脈估計），不依賴 ESP-IDF，`test/test_audio.cpp` 測試
- `components/ltc_gen/ltc_audio.{h,cpp}`：音訊參考軌的裝置端（ESP-IDF + esp_audio_codec SBC）：基地台送測試訊號、接收端解碼後 I2S PDM 輸出（GPIO7）；兩種韌體共用，選項 `audio: off / on`
- `components/ltc_gen/__init__.py`：YAML schema 與驗證
- 根目錄 `ltc-node.yaml`：唯一的產品 YAML；角色（receiver / base）、時間來源（hotspot / espnow / wifi）、電源模式（hybrid / low_power / always_online）都是每台的設定，不再分檔。型號規劃見 `docs/models.md`
- `examples/`：`ltc-master.yaml`（沒有熱點時的基地台，經典 ESP32；自動切換時間來源完成後併入 `ltc-node.yaml`）、`secrets.example.yaml`。ESP-NOW 接收器與接 HA 的基地台已併入 `ltc-node.yaml`（角色、時間來源是選項）
- `test/`：主機測試（`test_core.cpp`、`test_decode.cpp`、`test_sim.cpp`、`test_params.cpp`、`test_audio.cpp`、`gen_wav.cpp`）
- `test/hw/`：實機測試與基準用的獨立 YAML 與工具（`codec_bench`、`espnow_bench`、`espnow_proto`、`espnow_ts`、`heat`）；不在 CI 的 YAML 矩陣裡
- `firmware/idf/`：原生 ESP-IDF 韌體（不用 ESPHome），共用 `components/ltc_gen` 的核心 header（以相對路徑引用）；已接上裝置層 `ltc_device`，參數來自 Kconfig；尚未實機驗證
- `tools/`：`ltc_compare.py`（兩顆 node 立體聲比對）、`serial_log.py`（同時錄多塊序列埠 log）、`setup_env.sh` / `env.sh`（在 repo 內 `.tools/` 建立並啟用本機 ESPHome 環境）、`draw_schematics.py`（產生 `docs/img` 的接線圖）
- `boards/`：板子設定檔（只有腳位與板上功能，等於設定檔的 BOARD 範圍），原生版用 `import` 套用；`tools/check_boards.py` 檢查格式並確認 `ltc-node.yaml` 的腳位與載板設定檔一致。改 `ltc-node.yaml` 或 Kconfig 的預設腳位時要同步改 `boards/`
- `hardware/`：底板 PCB（`pcb/`）與 3D 列印外殼（`enclosure/`）的產生腳本與輸出，說明見 `hardware/README.md`
- `docs/`：`models.md`（型號與角色）、`hardware.md`、`functional-tests.md`、`verify.md`、`accuracy.md`（含測試基準 LT-*）、`audio-reference.md`、`decisions.md`（設計決策紀錄）、`investigations.md`（調查紀錄）、`power.md`（省電估算）、`test-results/`（實測原始紀錄，一天一檔）、`jlcpcb.md`（JLCPCB 選料 MCP 參考與下單前料件檢查表）、`img/`

## 驗證

```bash
cd test && make libltc && make test        # 單元測試、libltc 比對、24 h 模擬、比對工具
esphome -s ltc_source components config ltc-node.yaml   # 根目錄 YAML 用本機元件
```

改到 C++ 或 YAML 之後，推上 `main` 讓 GitHub CI 完整編譯所有 YAML（本機環境可能連不到 Espressif / PlatformIO 套件庫）。用 `curl https://api.github.com/repos/sinnoken/esphome-ltc-sync/actions/runs?per_page=1` 查結果。

## CI

- CI 只在 `components/`、根目錄 YAML、`examples/`、`test/`、`tools/`、`firmware/`、`boards/`、`ci.yml` 有變動時才跑；文件更新不會觸發。
- 把相關修改整理成一次推送，不要為了小改動連續推很多次（每次都會跑 2 個 ESPHome 韌體編譯、1 個原生 ESP-IDF 編譯（`idf-build`，`firmware/idf`）加 1 個主機測試 job）。
- ESPHome 版本固定在 workflow 的 `ESPHOME_VERSION`；升級要刻意做，並在 `docs/decisions.md` 記錄。

## Git

- 直接 commit 到 `main` 並推送；commit 訊息用英文。
- 這個環境推不了 tag。發版請使用者在 GitHub 執行 *Actions → Release → Run workflow*（填 tag），workflow 會建立 tag 與 Release 並附上韌體（依晶片分檔：`ltc-node-esphome-<chip>-<tag>.*`、`ltc-node-idf-<chip>-<tag>.bin`，加上網頁燒錄用的 manifest）。新增晶片 = `release.yml` 兩個 matrix 各加一行。
- 硬體另外發版：*Actions → Hardware release*，tag 用 `hw-…`（例如 `hw-carrier-v0.4`），附 PCB 與外殼檔，註明對應的板子設定檔與最低韌體版本。
