# JLCPCB 選料與下單參考

整理於 2026-12。用在底板打樣（[hardware/README.md](../hardware/README.md)「在 JLCPCB 下單」）前的料件檢查。

## 結論

- JLCPCB 目前看不出有官方 MCP server，現有的都是社群開源專案。
- 功能幾乎都只有「查元件」：搜尋零件、即時庫存、階梯價格、datasheet、Basic / Extended 判別。
- 沒有能直接下 PCB / PCBA 訂單的 MCP，下單仍要到 JLCPCB 網站手動操作。
- 這些都裝在本機（npx、pip、cargo），要裝進 Mac 上的 Claude Desktop 或 Claude Code，雲端工作階段用不到；claude.ai 的連接器目錄裡也沒有。

## 可用選項

| 專案 | 類型 | 安裝 | 備註 |
|---|---|---|---|
| `jlcpcb-mcp`（npm，Eyalm321）**首選** | 本地 SQLite 目錄（資料來自 yaqwsx/jlcparts）＋ JLCPCB API 取即時庫存、價格、datasheet、規格、圖片 | Claude Code：`claude mcp add jlcpcb -- npx -y jlcpcb-mcp`；Claude Desktop：`{ "mcpServers": { "jlcpcb": { "command": "npx", "args": ["-y", "jlcpcb-mcp"] } } }` | |
| `averyy/jlcpcb-mcp` | 宣稱可搜 150 萬以上零件，即時庫存與價格 | — | 不需要 API key 或登入 |
| `jlcpcb-search-mcp`（PyPI，peterb154） | Python，`search_components` 等四個工具 | `git clone https://github.com/peterb154/jlcpcb-search-mcp.git && pip install -e .` | 第一次啟動下載並建立資料庫（壓縮約 50 MB、解壓約 900 MB，5–10 分鐘，只跑一次）；uv 專案要裝在專案環境，用 `claude mcp list` 確認 ✓ Connected |
| `@jlcpcb/mcp`（jlc-mcp） | 元件查詢＋把 JLC / LCSC 元件轉成 KiCad 庫 | — | 名字在 `@jlcpcb` 底下但未確認是官方，使用前先查作者 |
| `jlcpcb-mcp`（Rust，shubhxho） | — | cargo 安裝（執行檔在 `~/.cargo/bin`），`claude mcp add jlcpcb -- jlcpcb-mcp` | |

搭配：KiCAD-MCP-Server（mixelpixx）讓 AI 直接操作 KiCad；接上述任一 JLCPCB MCP，可以在同一個流程完成「設計 → 選料」。本專案的 PCB 是腳本產生（`hardware/pcb/ltc_node_pcb.py`），不一定需要它。

## 使用提醒

- 新增 MCP 後要完全重啟 Claude Code / Claude Desktop，工具才會出現。
- Extended parts 在 JLCPCB 組裝會另收費用（每種料一次換料費），選料優先 Basic parts。
- 都是第三方專案，資料與 API 可能隨 JLCPCB 改版失效；出錯先看專案是否還在維護。

## 本專案下單前要查的料（底板 v0.4）

JLCPCB 代焊（`hardware/pcb/out/bom_jlcpcb.csv`，全部 0603）：

| 料號 | 內容 | 位置 | 要查 |
|---|---|---|---|
| C15849 | 1 µF | C1 | 庫存、Basic / Extended |
| C77571 | 22 nF | C2 | 庫存、Basic / Extended |
| C2286 | 紅色 LED | D1 | 庫存、Basic / Extended、極性標示 |
| C22961 | 220 kΩ | R1、R8、R9 | 庫存、Basic / Extended |
| C23162 | 4.7 kΩ | R2 | 庫存、Basic / Extended |
| C21190 | 1 kΩ | R3 | 庫存、Basic / Extended |
| C25803 | 100 kΩ | R4、R5 | 庫存、Basic / Extended |
| C23138 | 330 Ω | R7 | 庫存、Basic / Extended |

自己焊（`hardware/pcb/out/bom_handsolder.csv`）：

| 料號 | 內容 | 要查 |
|---|---|---|
| C4992459 | CUI SJ1-3533NG 3.5 mm 插座 ×2 | 庫存、價格 |
| C131337 | JST B2B-PH-K-S 電池座 | 庫存、價格 |
| （沒有 LCSC 料號） | C&K OS102011MS2QN1 電源開關 | 找 LCSC 上同腳位的替代料，一起在 LCSC 買 |

查完把結果（日期、庫存、Basic / Extended、單價）記在這裡；有 Extended 的料，評估換成同規格的 Basic 料（改 `ltc_node_pcb.py` 的料號後重新產生 BOM），並記進 [decisions.md](decisions.md) 的設計決策。
