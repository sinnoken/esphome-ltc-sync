[English](README.md) | 繁體中文

# esphome-ltc-sync

用 ESP32 + ESPHome 做的**無線同步 SMPTE LTC timecode 產生器**。每台相機（和錄音機）各掛一顆，用 AP（手機熱點或路由器）或一顆 ESP32 base 當時間基準，校正後**關掉無線電自己跑**，靠電池就能撐一整天以上。

> ⚠️ 狀態：所有 YAML 都在 GitHub CI 完整編譯；核心演算法有主機端測試與 24 小時閉迴路模擬。2026-12-06 起在兩塊 XIAO ESP32C3 上做功能測試，AP 與 ESP-NOW 對時等已通過，**LTC 錄音比對（多台實際同步誤差）還沒做**。XIAO ESP32C3 一定要接 U.FL 天線。正式拍攝前請先照 [docs/dev/functional-tests.md](docs/dev/functional-tests.md) 做功能測試；進度見 [docs/dev/status.md](docs/dev/status.md) 與 [GitHub issues](https://github.com/sinnoken/esphome-ltc-sync/milestones)。

![LTC 同步架構：手機熱點 beacon → 各 node（RMT 產生 LTC）→ 相機 mic in / 錄音機空軌 → 後製用 LTC 自動對齊](docs/img/architecture.png)

## 快速開始

1. **準備**：XIAO ESP32C3（建議 3 塊：兩塊當 node 互相比對、一塊備用；**一定要接隨附的 U.FL 天線**，板上沒有天線）、LiPo 電池；開發期功能測試不用任何電阻電容，見 [docs/dev/verify.md 的免元件接線](docs/dev/verify.md#component-free-wiring-for-development-functional-tests-only)。正式接相機時再照 [docs/manual/hardware.md](docs/manual/hardware.md) 加電阻分壓與隔直電容（220 kΩ、4.7 kΩ、1 kΩ、22 nF、1 µF、3.5 mm 插座）。
2. **燒錄**：到 [GitHub Releases](https://github.com/sinnoken/esphome-ltc-sync/releases) 下載 `ltc-node-esphome-esp32c3-<版本>.factory.bin`，用 [web.esphome.io](https://web.esphome.io) 燒進去；或自己編譯（見下方「燒錄」）。Release 只附 `ltc-node.yaml` 的韌體；要改預設的電源模式（`power_mode`）或其他 substitutions 就自己編，或燒錄後在 HA 改。
3. **設定 Wi-Fi（混合版第一次）**：用 [web.esphome.io](https://web.esphome.io) 的 improv（USB），或連 node 自己開的備援熱點（ESPHome 預設名稱，含裝置名稱），把 Wi-Fi 設成你的手機熱點；node 上線時會學到 AP 名稱，之後 `power_mode: low_power` 也不用再上線。
4. **開熱點**：手機熱點設成 2.4 GHz，node 開機後約 30 秒鎖定（LED 亮，實測 26–29 秒：初始視窗 12 秒加 Wi-Fi 連線）。
5. **功能測試**：照 [docs/dev/functional-tests.md](docs/dev/functional-tests.md) 逐項確認（進度見 [GitHub issue](https://github.com/sinnoken/esphome-ltc-sync/milestones) 與 [docs/dev/status.md](docs/dev/status.md)）。

## 特色

- **兩種時間來源**：`source: ap`（預設，AP（例如手機熱點）beacon 的 TSF，不需要基地台）、`source: auto`（選用，尚未實機測試：聽得到 AP 就用 AP，沒有才用基地台 `role: base` 每 100 ms 廣播的 ESP-NOW 信標；舊值 `espnow` 等同 `auto`）。角色與時間來源都是每台各自的執行時設定，可在 HA 改；基地台沒有時間來源。
- **省電的對時排程**：開機聽 12 秒 → 第 1、5、15 分鐘各再對一次（學 ppm）→ 之後每 `resync_interval` 醒來對一次（視窗最長 3 秒；可設 `0s` 只校正一次）。
- **軟體 TCXO**：C3/S3/C6 內建溫度感測器，每次對時記錄「溫度 ↔ ppm」，學出曲線後自己跑時依溫度修正；曲線存在 flash，隔天開機直接沿用。
- **RMT 硬體輸出**：LTC 雙相波形由 RMT 產生，不吃 CPU 時序；相位控制器帶傳輸延遲補償，速度修正限制在 ±2 %。
- 支援 24 / 25 / 29.97 DF / 30 fps；LTC 編碼與 libltc **逐位元比對一致**，並經 libltc 解碼驗證。
- 附 `tools/ltc_compare.py`：兩顆 node 錄進同一個立體聲檔，直接量出彼此的偏移與飄移，不需示波器。
- 其他行為（電源模式、設定同步、時刻當 timecode、電池保護、基地台備援）見 [docs/manual/usage.md](docs/manual/usage.md)；24 小時模擬結果見 [docs/dev/accuracy.md](docs/dev/accuracy.md)。

## 推薦用法

| 優先 | 模式 | 設定 | 一天誤差（模擬） |
|---|---|---|---|
| **1（首選）** | 手機熱點整天開著 + 定期對時 | `source: ap`、`resync_interval: 10min`（預設） | 約 0.14 ms |
| 2 | 只校正一次 + 溫度補償 | `resync_interval: 0s` | 約 4 ms |
| 3 | ESP-NOW 基地台 | 接收器 `source: auto`（舊值 `espnow`），另一顆 `role: base` | 約 0.14 ms |
| 4 | 一直連著 AP | `power_mode: always_online`（舊值 `source: wifi`） | 未模擬 |

模式 1 要注意：手機接行動電源、熱點不能自己關掉或隱藏（iPhone 可讓一台 node 設成 `always_online`）、拍攝中不要重開熱點。各模式的細節見 [docs/manual/usage.md](docs/manual/usage.md#recommended-modes)。

## 燒錄

1. 改 `ltc-node.yaml` 最上面的 `substitutions`（元件會從 `github://sinnoken/esphome-ltc-sync` 下載）。
2. 第一次用 USB：ESPHome Dashboard *Install → Manual download → Factory format*，到 [web.esphome.io](https://web.esphome.io) 每顆燒同一個 `.bin`；或 `esphome run ltc-node.yaml`。
3. 之後混合版可以在上線期間 OTA；`power_mode: low_power` 的 node 沒有上線期間，要 OTA 請插電腦 USB（會保持上線）。

發版檔案、網頁燒錄、完整安裝與增量更新的差別：見 [docs/manual/flashing.md](docs/manual/flashing.md)。

## 拍攝現場

1. 手機熱點設成 **2.4 GHz**（iPhone：「最大化相容性」；Android：選 2.4 GHz 頻段、關閉「自動關閉熱點」）。
2. 接線：見 [docs/manual/hardware.md](docs/manual/hardware.md)（GPIO → 電阻分壓 + 隔直電容 → 相機 mic 輸入）。
3. 開熱點（iPhone 保持在「個人熱點」設定頁，或讓一台裝置連著），node 開機，約 30 秒後鎖定（LED 亮）。之後 15 分鐘內完成 ppm 校正。
4. 相機關閉 AGC，把 LTC 錄在一個聲道，電平約 -20 dBFS；錄音機那台把 Output Level 切到 line。
5. 後製：DaVinci Resolve 選片段 → *Clip Attributes / Update Timecode from Audio Track*，或用 Tentacle Sync Studio 等工具依 LTC 對齊。

沒有手機時改用 ESP-NOW 基地台：見 [docs/manual/usage.md](docs/manual/usage.md#on-set-using-esp-now)。

## 在你自己的 YAML 裡使用

```yaml
external_components:
  - source: github://sinnoken/esphome-ltc-sync
    components: [ltc_gen]

esp32:
  board: seeed_xiao_esp32c3
  cpu_frequency: 80MHZ
  framework:
    type: esp-idf

ltc_gen:
  id: ltc
  pin: GPIO5
  ap_ssid: "My iPhone"
  fps: "25"
```

## 設定與行為

- 選項、預設值、lambda API 與限制：[docs/manual/config-reference.md](docs/manual/config-reference.md)
- 電源模式、角色與時間來源、混合版狀態切換、時刻當 timecode、電池保護、設定同步：[docs/manual/usage.md](docs/manual/usage.md)
- `source: auto`、基地台備援、兩種使用方式：[docs/manual/usage.md](docs/manual/usage.md#where-the-time-comes-from-auto-and-the-base)
- 開發、主機測試與本機 CI：[docs/dev/development.md](docs/dev/development.md)

## 文件

**使用說明**（`docs/manual/`，英文）

- [usage.md](docs/manual/usage.md)：timecode 從哪裡來（不用設起點）、推薦模式、角色與時間來源、電源模式、狀態切換、時刻當 timecode、電池保護、設定同步
- [config-reference.md](docs/manual/config-reference.md)：所有 YAML 選項、lambda API 與限制
- [hardware.md](docs/manual/hardware.md)：接線（裸 XIAO 與載板）、電池、輸出電平、腳位
- [flashing.md](docs/manual/flashing.md)：燒錄檔、燒錄方式、更新與設定保留

**開發文件**（`docs/dev/`、各資料夾的 README，英文）

- [status.md](docs/dev/status.md)：各功能的實機驗證狀態；任務與進度在 [GitHub issue](https://github.com/sinnoken/esphome-ltc-sync/milestones)（依 milestone 分組）
- [architecture.md](docs/dev/architecture.md)：裝置層的任務、狀態圖（電源／時間來源／起點）與待查問題
- [models.md](docs/dev/models.md)：型號與角色的設計、發版方式、實作狀態
- [functional-tests.md](docs/dev/functional-tests.md)：實機測試的步驟；結果摘要在 GitHub issue，原始紀錄只存在本機 `local/test-results/`（不進 repo）
- [verify.md](docs/dev/verify.md)、[accuracy.md](docs/dev/accuracy.md)：量測方法、誤差來源與模擬
- [audio-reference.md](docs/dev/audio-reference.md)：音訊參考軌的設計
- [decisions.md](docs/dev/decisions.md)、[investigations.md](docs/dev/investigations.md)：設計決策與調查紀錄
- [development.md](docs/dev/development.md)：主機測試與本機 CI
- [boards/README.md](boards/README.md)、[hardware/README.md](hardware/README.md)：板子設定檔、載板 PCB 與外殼
- 版本紀錄：[GitHub Releases](https://github.com/sinnoken/esphome-ltc-sync/releases)（由各版 milestone 已完成的 issue 自動產生）

## 授權

MIT。測試時使用的 [libltc](https://github.com/x42/libltc)（LGPL-3.0）只在主機端測試中編譯，不包含在韌體內。
