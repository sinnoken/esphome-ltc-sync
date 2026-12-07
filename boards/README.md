# 板子設定檔（board profile）

韌體只跟**晶片**有關（C3、之後的 S3 / 經典 ESP32），功能、角色、電源模式和腳位都是設定。
**板子設定檔**就是「這塊硬體的腳位與板上功能」：硬體（PCB）用 `hw-*` tag 另外發版，
板子設定檔把硬體版本和韌體接起來。

## 內容

設定檔只放 `components/ltc_gen/ltc_settings.h` 參數表裡 scope 為 `BOARD` 的 key，加上 `"version": 1`：

| key | 說明 |
|---|---|
| `pin` | LTC 輸出 GPIO（mic 抽頭），必填 |
| `line_pin` | line 抽頭的 GPIO；-1 = 沒有（沒有就不能選 `output_level: line`） |
| `pps_pin` | 每秒一個脈衝（量測用）；-1 = 不用 |
| `led_pin` | 鎖定 LED；-1 = 沒有 |
| `battery_pin` | 電池分壓的 ADC GPIO；-1 = 沒有 |
| `battery_divider` | 電池電壓 = ADC 電壓 × 這個值（1..10，用字串寫，例如 `"2.0"`） |

檔案是一份**局部的設定檔**：格式與原生韌體的 `export` 相同，`ltc_params::from_json` 直接吃；
沒寫到的 key 不變。JSON 不能放註解，說明都寫在這份 README。同一個 GPIO 不能給兩個功能；
避免用 strapping pin（C3 的 GPIO2、8、9）。

## 現有的設定檔

| 檔案 | 硬體 | 腳位 |
|---|---|---|
| `xiao-esp32c3-carrier-v0.4.json` | XIAO ESP32C3 加[底板 PCB](../hardware/README.md)（尚未打樣） | pin GPIO5（D3）、line_pin GPIO6（D4）、led_pin GPIO20（D7）、battery_pin GPIO3（D1，分壓 2.0）、pps 不用 |
| `xiao-esp32c3-bare.json` | 只有 XIAO、洞洞板接線（[docs/hardware.md](../docs/hardware.md)、[免元件接線](../docs/verify.md#開發期的免元件接線只做功能測試)） | pin GPIO5、line_pin GPIO6（功能測試切 line 時用）、其餘 -1：沒有 LED、沒有電池分壓 |

`ltc-node.yaml` 和原生韌體的 Kconfig 預設值都等於 `xiao-esp32c3-carrier-v0.4.json`。
`tools/check_boards.py`（CI 會跑）檢查：只有 BOARD 的 key、`pin` 必填、GPIO 不重複、值在範圍內，
以及 `ltc-node.yaml` 的預設腳位與 carrier 設定檔一致。

## 怎麼用

### 原生 ESP-IDF 韌體

在序列埠主控台用 `import`，再存檔重開機（設定檔存在 NVS，腳位要重開機才生效）：

```text
ltc> import "{\"version\": 1, \"pin\": 5, \"line_pin\": 6, \"pps_pin\": -1, \"led_pin\": 20, \"battery_pin\": 3, \"battery_divider\": \"2.0\"}"
ltc> show
ltc> save
ltc> restart
```

`import` 的 JSON 要放在雙引號內，內部的 `"` 要跳脫（`\"`）；單行上限約 1000 字元，設定檔都在範圍內。
也可以把設定檔內容壓成一行貼上。

### ESPHome 韌體

把 `ltc-node.yaml` 最上面 `substitutions` 的腳位換成設定檔的值（`pin` → `ltc_pin`）：

```yaml
substitutions:
  ltc_pin: GPIO5        # pin
  line_pin: GPIO6       # line_pin          (沒有就刪掉這行與 ltc_gen 裡的對應行)
  led_pin: GPIO20       # led_pin
  battery_pin: GPIO3    # battery_pin
```

`battery_divider`、`pps_pin` 在 `ltc-node.yaml` 的 `ltc_gen:` 區塊（`battery_divider: 2.0`）。
預設值已是 carrier 板；只有換到別的板子才需要改。

## 新增一個板子

1. 複製最接近的 JSON，改檔名（`<模組>-<板子>-v<版本>.json`）與值。
2. `python3 tools/check_boards.py`。
3. 在上表加一列；硬體發版時（`hw-*` tag，見 [docs/models.md](../docs/models.md)）在 Release 說明裡寫對應的設定檔。
