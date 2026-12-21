#!/usr/bin/env python3
"""Hardware test runner: serial-log driven checks for docs/dev/functional-tests.md.

Two separate tracks (see "unified hardware test phase" in docs/dev/functional-tests.md):

  fw  firmware functional tests, recorded per firmware version
        batch F1: two bare XIAO ESP32C3 + phone hotspot + Mac (scripted): smoke only (boot smoke check)
                  (other F1-track tests stay runnable with --test)
        batch F2: one >= 30 min stereo recording (tests 1, 3, 4, listen for 8); runs tools/ltc_compare.py on the WAV
        batch F3: audio reference track step 2 (base + 1-2 receivers, bare XIAO)
  hw  circuit / hardware tests, recorded per hardware version (hw-* tag + boards/ profile)
        batch H1: carrier board + bench supply (battery reading, item 17 low battery)
        batch H2: scope / recorder (item 7 output level)
        batch H3: later / optional (USB detect, LED, current, enclosure, PCB), checklists only

    python3 tools/hwtest.py --list
    python3 tools/hwtest.py --port A=/dev/cu.usbmodem12201 --port B=/dev/cu.usbmodem12401 \\
        --batch F1 --fw-version v0.4.0
    python3 tools/hwtest.py --port A=... --port B=... --test smoke,9,12
    python3 tools/hwtest.py --test 3 --wav 3=rec.wav --fw-version v0.4.0   # no ports needed
    python3 tools/hwtest.py --batch F2 --rec --fw-version v0.4.0           # record the Mac's line-in itself
    python3 tools/hwtest.py --batch F1 --simulate A=a.log --simulate B=b.log # dry run, no hardware

Steps are declarative (see TESTS below): prompt (do this, then press Enter),
expect / expect_not (regex on a board's log with a timeout), ask (y/n/s for
visual checks), input (a number, e.g. the bench-supply voltage), checks on the
timecode printed in the `stats:` lines, record (with --rec: ffmpeg records the Mac's
stereo line-in, any USB audio interface or recorder in USB audio mode) and compare
(ltc_compare.py on a WAV).

Needs `log_stats: 10s` in the test firmware (the Sync State and timecode are
read from the `stats:` line). Opening a serial port resets an ESP32-C3
(USB Serial/JTAG), so "port opened" is a boot and the boot log is recorded;
`reset` steps pulse RTS (best effort: press the reset button if it does not work).
Line reading and host timestamps follow tools/serial_log.py (host time of
arrival: use it for "what happened when", not for board-to-board timing).

Output (logs/hwtest-YYYYmmdd-HHMMSS/): log_<board>.txt (every line, host epoch
first, same format as serial_log.py), runner.log and results.md (table ready to
paste into local/test-results/<date>.md, one file per day). Wi-Fi credentials are never needed,
printed or stored (the runner does not read them; the board logs do not print them).

Requires pyserial (not needed with --simulate), for compare steps numpy, and for --rec
ffmpeg (avfoundation, macOS; the terminal needs microphone permission once).
"""
import argparse
import bisect
import datetime
import os
import re
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

# ---------------------------------------------------------------------------
# log patterns (strings from components/ltc_gen/ltc_device*.cpp, docs/dev/verify.md)
# ---------------------------------------------------------------------------
# ESPHome's first log lines after a (re)boot. Assumption: ESPHome 2026.10 prints
# one of these; adjust here if the real boot log differs.
BOOT = r"setup\(\) finished|Running through setup|ESPHome version|ESP-ROM:|rst:0x"
SYNCED = r"Initial sync done, free-running"
STATS_FULL = (r"stats: .+ \| tc \d{2}[:;]\d{2}[:;]\d{2}[:;]\d{2} \| locked (?:yes|no) \| ppm -?[\d.]+ \| "
              r"sync err -?[\d.]+ us \| phase rms -?[\d.]+ us \| -?[\d.]+ C \| model (?:learned|not yet) "
              r"\(\d+ pts, [\d.]+ C spread\)(?: \| bat [\d.]+ V)?")
BAD = (r"Guru Meditation|abort\(\) was called|Brownout|esp_now_init failed|rmt_new_tx_channel failed|"
       r"Invalid configuration|Temperature sensor unavailable|ltc_gen took a long time|Audio could not start")
LOWPOWER = r"Entering low-power mode"
TC_RE = re.compile(r"stats: .*?\btc (\d{2}):(\d{2}):(\d{2})[:;](\d{2})")
# audio reference track (components/ltc_gen/ltc_audio.cpp; INFO with log_stats, else DEBUG every 10 s)
AU_TX = r"audio tx: sent \d+, failed \d+, restarts \d+, encode errors \d+ \| packet \d+ B \| encode \d+ us/frame avg"
AU_RX = (r"audio rx: (?:playing|waiting for stream|waiting for clock) \| packets \d+ \(queue drop \d+, bad \d+, "
         r"before sync \d+\) \| blocks \d+ played, \d+ concealed \([\d.]+%\), recovered \d+, late \d+, lost \d+, "
         r"primary>D \d+ \| margin min -?[\d.]+ ms \| decode \d+ us/frame avg, \d+ max \| phase [-+][\d.]+ smp, "
         r"ratio [-+][\d.]+ ppm, resync \d+ \| dac [-+][\d.]+ ppm, underrun \d+ \| click (?:-|[-+]\d+ smp) \| "
         r"heap free \d+, min \d+")
AU_PLAY = r"audio rx: playing \|"
AU_BAD = r"Audio could not start|SBC (?:en|de)coder open failed|i2s_\w+ failed|Audio output failed|underrun [1-9]|queue drop [1-9]"


# ---------------------------------------------------------------------------
# step constructors
# ---------------------------------------------------------------------------
def P(text, mark=True):
    """Tell the user what to do; Enter when done (also marks 'now' as the time base)."""
    return dict(k="prompt", text=text, mark=mark)


def X(board, rx, t, rel="mark", soft=False, save=None, abs_max=None, label=None, anyorder=False):
    """Expect a log line matching rx within t seconds of the last mark (rel='mark')
    or of the previous match on that board (rel='prev'). soft: miss = note, not fail.
    save: store group 1 as a float; abs_max: also require |value| <= abs_max.
    anyorder: search all lines since the mark, not only after the previous match."""
    return dict(k="expect", board=board, rx=rx, t=t, rel=rel, soft=soft, save=save, abs_max=abs_max, label=label,
                anyorder=anyorder)


def N(board, rx, w, soft=False, label=None):
    """Expect that NO line matching rx appears for w seconds from now."""
    return dict(k="expect_not", board=board, rx=rx, w=w, soft=soft, label=label)


def ASK(q, soft=False, skip_ok=True):
    return dict(k="ask", q=q, soft=soft, skip_ok=skip_ok)


def NOTE(text):
    return dict(k="note", text=text)


def R(board):
    return dict(k="reset", board=board)


def CONN(board, t=90):
    """Wait until the board's serial port exists, then open it (port opening = boot)."""
    return dict(k="connect", board=board, t=t)


def IV(board, rx, n, lo, hi, t, label=None):
    """n lines matching rx; the gaps between them must be within [lo, hi] seconds."""
    return dict(k="interval", board=board, rx=rx, n=n, lo=lo, hi=hi, t=t, label=label)


def TCJ(board, w, tol=0.3, fps=None, label=None):
    """Timecode in `stats:` lines advances like the host clock for w seconds (no jump > tol s)."""
    return dict(k="tcjump", board=board, w=w, tol=tol, fps=fps, label=label)


def TOD(board, tol=1.5, label=None):
    """Timecode in the next `stats:` line equals the Mac's local time of day (+-tol s)."""
    return dict(k="tod", board=board, tol=tol, label=label)


def INP(name, text, soft=False):
    return dict(k="input", name=name, text=text, soft=soft)


def CHK(a, b, tol, label, soft=False):
    """|var a - var b| <= tol (a, b are names saved by X(save=) or INP)."""
    return dict(k="check", a=a, b=b, tol=tol, label=label, soft=soft)


def CMP(key, label, fps=25, min_decoded=99.0, min_match=99.0, max_p2p=15000, warn_p2p=1000, pair=True):
    """Run tools/ltc_compare.py on the WAV given with --wav KEY=file (asked if missing)."""
    return dict(k="compare", key=key, label=label, fps=fps, min_decoded=min_decoded, min_match=min_match,
                max_p2p=max_p2p, warn_p2p=warn_p2p, pair=pair)


def REC(key, text, dur=None):
    """Record the WAV for compare step `key`. With --rec: ffmpeg records the line-in to
    <out>/rec_<key>.wav from now, the user does `text` meanwhile; stops after dur seconds,
    else at Enter. Without --rec (or with --wav KEY=...): a plain prompt to record yourself."""
    return dict(k="rec", key=key, text=text, dur=dur)


def T(id, title, track, batch, est, steps, requires="", long=False, doc=""):
    return dict(id=id, title=title, track=track, batch=batch, est=est, steps=steps, requires=requires, long=long,
                doc=doc)


# ---------------------------------------------------------------------------
# tests. Conventions: board A = XIAO 1 (becomes the base in test 12), board B =
# XIAO 2 (the receiver under test). "Web/HA" = the node's web page or Home Assistant.
# ---------------------------------------------------------------------------
TESTS = []

# ---- firmware track, batch F1 (order matters: state carries over, see "requires") ----
TESTS.append(T("smoke", "v0.4.0 boot smoke check (+ test 2 regression)", "fw", "F1", 4, [
    P("兩塊都接 Mac USB，手機熱點已開（2.4 GHz、停在熱點畫面）。不要開任何 HA / 網頁（接著要做 14 的準備步驟時才開）。按 Enter 後程式會重設兩塊。"),
    R("A"), R("B"),
    X("A", BOOT, 20, label="A boot log"), X("B", BOOT, 20, label="B boot log"),
    X("A", SYNCED, 45, label="A 鎖定 <= 45 s (LT-2: 30 s)"), X("B", SYNCED, 45, label="B 鎖定 <= 45 s"),
    X("A", r"stats: .*locked yes", 150, label="A locked yes"), X("B", r"stats: .*locked yes", 150, label="B locked yes"),
    X("A", r"stats: online, low power in \d+ min", 60, label="A 混合版上線狀態"),
    N("A", BAD, 20, label="A 沒有錯誤 log"), N("B", BAD, 20, label="B 沒有錯誤 log"),
    X("A", r"Loaded temperature model c0=", 60, soft=True, anyorder=True, label="A 讀回溫度模型（板子要存過才有）"),
    X("A", r"Restored synced settings rev \d+", 60, soft=True, anyorder=True, label="A 讀回同步設定（有改過才有）"),
    ASK("LED 有亮嗎？（沒接 LED 就按 s 略過；LED 亮法屬電路測試 18）", soft=True),
    ASK("網頁 / HA 的 Battery Voltage 有數值嗎？（沒接分壓就按 s 略過；準確度屬電路測試）", soft=True),
], doc="docs/dev/decisions.md 2026-12-07「重構類的變更只做開機冒煙確認」；第 2 項"))

TESTS.append(T("19", "沒人連線 5 分鐘進省電", "fw", "F1", 8, [
    NOTE("接續 smoke，同一次開機、沒有任何 HA / 網頁連線。"),
    X("A", r"No client connected for 300 s", 330, label="A 5 分鐘沒人連線"),
    X("A", LOWPOWER, 20, rel="prev", label="A 進省電"),
    X("B", r"No client connected for 300 s", 330, label="B 5 分鐘沒人連線"),
    X("B", LOWPOWER, 20, rel="prev", label="B 進省電"),
    X("A", r"stats: free-run", 60, rel="prev", label="A 省電中繼續 free-run"),
    R("B"), X("B", BOOT, 20),
    P("現在在 5 分鐘內連上 B 的網頁 / HA 並改設定，然後按 Enter（程式接著觀察 6 分鐘）。", mark=True),
    N("B", r"No client connected for", 360, label="B 有人用，不提早進省電"),
    NOTE("手動項目：`online_idle_timeout: 0s`（功能關閉）要改 YAML 重燒，不在腳本內。"),
], requires="smoke 之後立刻跑（同一次開機）", long=True, doc="#19-no-client-for-5-minutes-goes-to-low-power"))

TESTS.append(T("19b", "沒人連線：always_online 與 USB 不進省電", "fw", "F1", 8, [
    P("B 重設後上線（程式做）；你在 B 的網頁 / HA 把 Power Mode 選成 always_online，然後關掉網頁 / HA，按 Enter。"),
    R("B"), X("B", BOOT, 20),
    P("在 B 的網頁 / HA 把 Power Mode 選成 always_online，確認後關掉網頁 / HA 的連線，按 Enter。"),
    X("B", r"Power mode: always_online", 5, rel="mark", soft=True),
    N("B", r"No client connected for|" + LOWPOWER, 360, label="B 5 分鐘後仍保持上線"),
    P("在 B 的網頁 / HA 按「Enter Low Power」把模式改回 hybrid，按 Enter。"),
    X("B", r"Power mode: hybrid", 15), X("B", LOWPOWER, 20, rel="prev"),
], requires="19 之後；USB 不保持上線的韌體（usb_keeps_online: false）", long=True, doc="#19-no-client-for-5-minutes-goes-to-low-power"))

TESTS.append(T("10", "log_stats 狀態行", "fw", "F1", 2, [
    X("A", STATS_FULL, 60, label="A 狀態行格式"),
    IV("A", r"^.*stats: ", 4, 8.0, 12.0, 60, label="A 間隔約 10 s（建置設 log_stats: 10s）"),
    IV("B", r"^.*stats: ", 4, 8.0, 12.0, 60, label="B 間隔約 10 s"),
    ASK("狀態行的 ppm / sync err / 溫度和網頁 / HA 的感測器數值大致一致嗎？", soft=True),
], requires="任一台上線、已鎖定（smoke 之後）", doc="#10-log_stats-status-line"))

TESTS.append(T("5", "設定同步（regression）", "fw", "F1", 20, [
    P("兩塊都上線（需要網頁 / HA 連線；各自重設後 5 分鐘內連上）。在 A 的網頁 / HA 把 Frame Rate 改成 30，按 Enter。"),
    X("A", r"Settings changed locally -> rev (\d+), broadcasting", 30, label="A 廣播設定", save="rev"),
    X("B", r"Adopting settings rev \d+ from [0-9A-F]{8} \(fps 30\)", 90, label="B 套用 fps 30（上線中）"),
    P("B 按「Enter Low Power」；等 B 進省電後，在 A 把 Frame Rate 改成 24。按 Enter 開始等（最長 17 分鐘，B 在下一個校正視窗套用）。"),
    X("A", r"Settings changed locally -> rev \d+, broadcasting", 30),
    X("B", r"Adopting settings rev \d+ from [0-9A-F]{8} \(fps 24\)", 1020, label="B 省電中套用 fps 24"),
    P("重設 B（程式做）：預期讀回同步設定。"),
    R("B"), X("B", r"Restored synced settings rev \d+ \(fps 24\)", 20, label="B 重開機後設定還在"),
    P("在 A 的網頁 / HA 把 Frame Rate 改回 25（以免影響後面的測試），按 Enter。"),
], requires="A、B 同一個 sync group（設定同步固定開啟）", long=True, doc="#5-settings-sync"))

TESTS.append(T("R1", "ESP-NOW 對時（A 基地台、B auto 接收器跟基地台；regression）", "fw", "F1", 16, [
    NOTE("espnow 來源已併入 auto（#56）：auto 聽得到 AP 就跟 AP，所以要關掉手機熱點，B 才會跟基地台。"),
    P("在 A 的網頁 / HA 把 Role 選成 base（會自動重開機），按 Enter。"),
    X("A", r"Role: base \(applied after restart\)", 15), X("A", BOOT, 30, rel="prev"),
    X("A", r"stats: base, (?:(?:AP|ap|hotspot) timeline|own clock), tc", 120, label="A 基地台狀態"),
    P("確認 B 的 Time Source 是 auto（新韌體的預設，#10）；不是的話在 B 的網頁 / HA 選成 auto（會自動重開機）。按 Enter。"),
    X("B", r"Time source: auto \(applied after restart\)", 15, soft=True, label="B 改成 auto（已是 auto 就不會出現）"),
    X("B", BOOT, 30, rel="prev", soft=True, label="B 重開機（已是 auto 就不會出現）"),
    X("B", SYNCED, 120, label="B 鎖定（先跟 AP）"),
    P("關掉手機熱點，按 Enter（等 B 改跟基地台，最長 15 分鐘）。"),
    X("B", r"Time source: following the base \(ESP-NOW\)", 900, label="B 聽到基地台並改跟它"),
    X("B", r"stats: .*locked yes", 120, label="B locked yes"),
    P("打開手機熱點，按 Enter。"),
], requires="A、B 上線，手機熱點開著", long=True, doc="#completed-radio-and-codec-baselines-2026-12-06"))

TESTS.append(T("12", "Role / Time Source 切換", "fw", "F1", 15, [
    NOTE("接續 R1：A = base、B = auto。（wifi 來源已併入 ap + always_online，由 9 涵蓋）"),
    P("B 按「Enter Low Power」。完成按 Enter。"),
    X("B", LOWPOWER, 20, label="B 進省電（auto）"),
    X("B", r"stats: free-run \(\d+ min since sync\).*locked yes|stats: free-run.*locked yes", 240, label="auto 省電中仍鎖定"),
    R("B"), X("B", BOOT, 20),
    P("B 重開機後（上線），把 Time Source 選成 ap，按 Enter。"),
    X("B", r"Time source: (?:AP|ap|hotspot) \(applied after restart\)", 15), X("B", BOOT, 30, rel="prev"),
    X("B", SYNCED, 90, label="AP 來源鎖定"),
    P("在 A 的網頁 / HA 把 Frame Rate 改成 24（基地台改設定，第 4 點只記錄）。完成按 Enter。"),
    X("A", r"Settings changed locally -> rev \d+, broadcasting", 30, soft=True, label="基地台改設定廣播（新行為）"),
    X("B", r"Adopting settings rev \d+", 90, soft=True, label="接收器套用（新行為）"),
    R("A"), X("A", r"Restored synced settings rev \d+ \(fps 24\)", 40, soft=True, label="基地台重開機後保留"),
    P("在 A 的網頁 / HA 把 Frame Rate 改回 25，按 Enter。"),
], requires="R1 之後（A base、B auto，手機熱點開）；結束時 A base、B AP", long=True,
    doc="#12-role--time-source-switching"))

TESTS.append(T("11", "對時視窗提早結束", "fw", "F1", 10, [
    P("B 按「Enter Low Power」，按 Enter 後觀察 6 分鐘。"),
    X("B", LOWPOWER, 20),
    X("B", r"stats: free-run \(\d+ min since sync\)", 420, label="省電中", save=None),
    X("B", r"stats: free-run .*sync err (-?[\d.]+) us", 420, rel="mark", save="se", abs_max=1000,
      label="省電中對時誤差沒變差（<= 1 ms）"),
    X("B", r"Sync window closed after (\d+) ms: \d+ samples, ok", 720, rel="mark", save="wl", abs_max=2500,
      label="常規對時窗提早結束（<= 2.5 s，DEBUG log）"),
], requires="B 已鎖定（12 之後）；開機第一窗要 erase flash 後重燒才測得到，不在腳本內", long=True,
    doc="#11-sync-window-ends-early"))

TESTS.append(T("9", "Power Mode：always_online 與 hybrid", "fw", "F1", 15, [
    P("兩塊都上線（各自重設後連上網頁 / HA）。在 A 把「Online Time After Power-on」調成 5（分鐘），再把 Power Mode 選成 always_online，按 Enter。"),
    X("A", r"Power mode: always_online", 15),
    X("A", r"stats: online \(always\)", 60, label="Sync State: online (always)"),
    N("A", LOWPOWER, 420, label="超過上線時間仍不進省電"),
    R("A"), X("A", BOOT, 20),
    X("A", r"stats: online \(always\)", 120, label="重開機後 always_online 保留"),
    P("在 A 按「Enter Low Power」，按 Enter。"),
    X("A", r"Power mode: hybrid", 15, label="按鈕先改回 hybrid"),
    X("A", LOWPOWER, 20, rel="prev", label="再進省電"),
    R("A"), X("A", BOOT, 20),
    X("A", r"stats: online, low power in \d+ min", 120, label="重開機後 hybrid 保留"),
], requires="A、B 上線；USB 不保持上線的韌體", long=True, doc="#9-power-mode"))

TESTS.append(T("13", "連不到 Wi-Fi 滿 2 分鐘進省電", "fw", "F1", 12, [
    P("B（ap 或 auto 來源皆可）重設並上線已鎖定（程式重設）。確認手機熱點開著，按 Enter。"),
    R("B"), X("B", BOOT, 20), X("B", SYNCED, 60),
    P("關掉手機熱點，按 Enter。"),
    X("B", r"No Wi-Fi connection for 120 s", 200, label="離線滿 120 s"),
    X("B", LOWPOWER, 20, rel="prev", label="進省電"),
    N("B", r"Going online", 30),
    P("打開手機熱點，按 Enter。"),
    X("B", r"stats: free-run \([01] min since sync\)", 1000, soft=True, label="AP 回來後在校正視窗重新對時"),
    R("B"), X("B", BOOT, 20),
    P("B 上線後在網頁 / HA 把 Power Mode 選成 always_online；關掉手機熱點，按 Enter（觀察 4 分鐘）。"),
    N("B", r"No Wi-Fi connection for 120 s|" + LOWPOWER, 240, label="always_online 離線也不進省電"),
    P("打開手機熱點；在 B 按「Enter Low Power」（改回 hybrid），按 Enter。"),
    X("B", r"Power mode: hybrid", 30),
], requires="B 上線、已鎖定；USB 不保持上線的韌體（插 USB 那一條用 always_online 取代）", long=True,
    doc="#13-low-power-after-2-minutes-without-wi-fi"))

TESTS.append(T("20", "時刻當 timecode（AP 模式）", "fw", "F1", 15, [
    P("兩塊都換成 `time_of_day: \"true\"` 的韌體（本機 YAML 設 timezone 和 Mac 相同），AP 開著、能上網（SNTP）。按 Enter 後程式重設兩塊。"),
    R("A"), R("B"), X("A", BOOT, 20), X("B", BOOT, 20),
    X("A", r"Timecode anchored to time of day \(was off by -?\d+ ms\)", 480, label="A 對時刻"),
    TOD("A", 1.5, label="A timecode = Mac 當地時間"), TOD("B", 1.5, label="B timecode = Mac 當地時間"),
    P("關掉手機熱點 10 秒再打開，按 Enter（TSF 重設）。觀察 6 分鐘。"),
    X("A", r"Timecode anchored to time of day", 360, soft=True, label="AP 重開後重新對時刻（偏差 > 2 幀才會印）"),
    TOD("A", 1.5), TOD("B", 1.5),
    NOTE("手動項目：兩塊接錄音機對齊、跨午夜、跑數小時、auto 接收器不自己對時刻，見 #20。"),
], requires="time_of_day 韌體；這一項最後要刷回一般韌體", long=True, doc="#20-time-of-day-as-timecode-ap-mode"))

TESTS.append(T("9b", "Power Mode：low_power（最後做，沒有 USB 保持上線就回不來）", "fw", "F1", 10, [
    P("B 上線；在 B 把 Power Mode 選成 low_power，按 Enter。⚠️ 之後 B 不再自己上線，要回 hybrid 得用 --erase-all 重燒（或用 usb_keeps_online: true 的韌體插 USB）。"),
    X("B", r"Power mode: low_power", 15),
    X("B", LOWPOWER, 200, label="改 low_power 後離開上線"),
    R("B"), X("B", BOOT, 20),
    N("B", r"Going online", 120, label="重開機後不再自己上線"),
    X("B", r"stats: (?:free-run|syncing|waiting for (?:AP|ap|hotspot))", 150, label="省電狀態（含重開機後保留）"),
], requires="其他 F1 項目全做完之後", long=True, doc="#9-power-mode"))

# ---- firmware track, batch F2: LTC recordings (recorder, no custom circuit) ----
TESTS.append(T("1", "LTC 輸出（各 fps）", "fw", "F2", 15, [
    P("單顆 node 同一個 LTC 腳接 line-in 左右兩聲道（免元件接線），Frame Rate 選 24。"),
    REC("1-24", "錄 1 分鐘。", dur=60),
    CMP("1-24", "fps 24", fps=24, pair=False),
    P("Frame Rate 改 25。"),
    REC("1-25", "錄 1 分鐘。", dur=60),
    CMP("1-25", "fps 25", fps=25, pair=False),
    P("Frame Rate 改 29.97df。"),
    REC("1-29.97", "錄 1 分鐘。", dur=60),
    CMP("1-29.97", "fps 29.97 DF", fps=29.97, pair=False),
    P("Frame Rate 改 30。"),
    REC("1-30", "錄 1 分鐘。", dur=60),
    CMP("1-30", "fps 30", fps=30, pair=False),
], requires="立體聲 line-in（任何錄音介面 / 錄音機；--rec 由腳本錄 Mac 的 line-in）；不需要序列埠", doc="#1-ltc-output"))

TESTS.append(T("3", "兩顆同步 + 混合版切換（從開機錄 35 分鐘以上，最後插 USB）", "fw", "F2", 50, [
    P("A 接左聲道、B 接右聲道，同一個 line-in。板子用行動電源 / 電池供電（不接電腦 USB，省電模式才會生效），共地靠音訊線；"
      "韌體用 usb_keeps_online: true（預設）。輸入調成 line、增益讓 LTC 峰值約 -6 dBFS 不削波。兩顆先不要開機。"),
    REC("3", "**錄音已開始，現在開機**，錄 >= 35 分鐘：開機後上線 30 分鐘會自動轉省電（上線 -> 省電的切換就在錄音裡），"
             "對時視窗也會反覆開關無線電。最後在錄音中把 B 插上電腦 USB 資料線，再錄 1 分鐘後按 Enter 停止。"),
    CMP("3", "兩顆同步，切換前後 LTC 不中斷", fps=25, min_decoded=99.9, min_match=99.0, max_p2p=15000, warn_p2p=1000),
    CONN("B", 120),
    X("B", r"Going online \(Wi-Fi, API, OTA\)", 60, soft=True,
      label="插 USB 後回到上線（開序列埠會重設板子，看到的也可能是開機 log）"),
    ASK("對照 serial log 的「Saved temperature model」時間點，offset 沒有尖峰或掉幀？（沒有 log 就略過）", soft=True),
], requires="立體聲 line-in；LT-3 / LT-5；usb_keeps_online: true 的韌體（預設）", long=True, doc="#3-two-nodes-in-sync"))

# ---- firmware track, batch F3: audio reference track step 2 (bare XIAO, no analog circuit) ----
TESTS.append(T("AU1", "音訊：基地台送測試訊號、接收器開始播放", "fw", "F3", 6, [
    P("A：Role = base、Audio = on；B：Time Source = auto（或 ap，基地台跟 AP 時）、Audio = on（選單會自動重開機）。"
      "韌體要 log_stats: 10s；B 的 audio_pin 預設 GPIO7。設好後按 Enter，程式重設兩塊。"),
    R("A"), R("B"),
    X("A", r"Audio: sending the test signal", 30, label="A 開始送"),
    X("A", AU_TX, 120, label="A audio tx 統計行格式"),
    X("A", r"audio tx: sent [1-9]\d*, failed", 120, label="A 有送出封包"),
    X("B", r"Audio: receiving", 30, label="B 開始收"),
    X("B", r"Audio: stream [0-9A-F]{8}", 150, label="B 收到串流"),
    X("B", AU_RX, 150, label="B audio rx 統計行格式"),
    X("B", AU_PLAY, 150, label="B 播放中（AR-6：串流開始後 <= 30 s；這裡含開機鎖定）"),
    N("B", AU_BAD, 30, label="B 沒有音訊錯誤"),
    N("A", AU_BAD, 30, label="A 沒有音訊錯誤"),
    X("B", r"audio rx: playing .*click ([-+]\d+) smp", 60, save="click", soft=True,
      label="解碼後 click 相對取樣索引的位移（編解碼延遲，記錄）"),
], requires="兩塊相同韌體；A 基地台、B 接收器；同一個熱點（或基地台與 B 同頻道）", doc="#batch-f3-audio-reference-track-step-2-bare-xiao-no-analog-circuit-needed"))

TESTS.append(T("AU2", "音訊：10 分鐘統計（掉包、超過 D、解碼負擔、LTC 不受影響）", "fw", "F3", 12, [
    P("接續 AU1（B 播放中）。按 Enter 後程式觀察 10 分鐘。"),
    N("B", AU_BAD, 600, label="10 分鐘沒有 underrun / queue drop / 錯誤"),
    P("10 分鐘到了，按 Enter 讀統計。"),
    X("B", r"audio rx: playing .*concealed \(([\d.]+)%\)", 30, save="conc", abs_max=1.0, label="補償比例 <= 1 %（桌上）"),
    X("B", r"audio rx: playing .*primary>D (\d+)", 30, save="pod", soft=True, abs_max=0,
      label="主封包超過 D 才到（#4 待測；記錄）"),
    X("B", r"audio rx: playing .*margin min (-?[\d.]+) ms", 30, save="margin", soft=True, label="最小餘裕（記錄）"),
    X("B", r"audio rx: playing .*decode (\d+) us/frame avg", 30, save="dec", abs_max=1067,
      label="解碼 <= 40 % CPU（AR-8：每幀 2.67 ms 的 40 % = 1067 us）"),
    X("B", r"audio rx: playing .*heap free \d+, min (\d+)", 30, save="heap", soft=True, label="最少剩餘 heap（AR-8 >= 30 KB，記錄）"),
    X("A", r"audio tx: .*encode (\d+) us/frame avg", 30, save="enc", abs_max=1333, label="編碼 <= 50 % CPU（AR-9）"),
    X("B", r"stats: .*locked yes", 30, label="B 的 LTC 仍鎖定"),
    X("B", r"stats: .*phase rms ([\d.]+) us", 30, save="prms", soft=True, abs_max=500,
      label="LTC 相位 RMS（AR-10，和音訊關閉時比較；記錄）"),
], requires="AU1 之後", long=True, doc="#batch-f3-audio-reference-track-step-2-bare-xiao-no-analog-circuit-needed"))

TESTS.append(T("AU3", "音訊：基地台重開機後恢復（AR-7）", "fw", "F3", 4, [
    P("B 播放中。按 Enter 後程式重設 A（基地台）。"),
    R("A"),
    X("A", r"Audio: sending the test signal", 30, label="A 重新送"),
    X("B", r"Audio: stream [0-9A-F]{8}", 90, label="B 收到新的串流"),
    X("B", AU_PLAY, 60, rel="prev", label="B 恢復播放（AR-7：基地台恢復後 <= 5 s 出聲；這裡含重新對時）"),
    X("B", r"stats: .*locked yes", 120, soft=True, label="B 的 LTC 仍鎖定（基地台重開機 timecode 會跳號，已知）"),
], requires="AU1 之後", doc="#batch-f3-audio-reference-track-step-2-bare-xiao-no-analog-circuit-needed"))

TESTS.append(T("AU4", "音訊：兩塊接收器的 click 對齊（AR-3）", "fw", "F3", 10, [
    P("第三塊 C 同 B 的設定，兩塊都用 audio_click_pin（例如 GPIO4 = D2）的韌體；兩塊的 click 腳與 GND 接到邏輯分析儀"
      "（或示波器兩個通道）。按 Enter，程式重設 C。"),
    R("C"),
    X("C", AU_PLAY, 180, label="C 播放中"),
    X("B", AU_PLAY, 30, label="B 播放中"),
    INP("click_diff_us", "邏輯分析儀量 B、C 的 click 脈衝上升緣差（us，量 1 分鐘取峰對峰最大的一邊）"),
    ASK("B、C 的 click 差 <= 1 ms（AR-3 暫定；預期約 0.1 ms 以內）？"),
    ASK("（選做）把 C 的 Audio 關掉再打開、或重設 C，回來後差值仍相同？", soft=True),
], requires="三塊 XIAO（A 基地台、B、C 接收器）、邏輯分析儀；--port C=...", doc="#batch-f3-audio-reference-track-step-2-bare-xiao-no-analog-circuit-needed"))

# ---- hardware track (recorded per hardware version) ----
TESTS.append(T("bat", "電池電壓讀值準確度", "hw", "H1", 10, [
    P("載板 + 可調電源供應器接在 BAT，不接電池。韌體要能看到 Battery Voltage（網頁 / HA）。電源設 4.00 V。"),
    INP("m1", "三用電表量到的 BAT 電壓（V）："), X("A", r"\| bat ([\d.]+) V", 75, rel="prev", save="r1", label="狀態行的電池讀值"),
    CHK("m1", "r1", 0.05, "4.0 V 讀值誤差 <= 50 mV"),
    P("電源設 3.70 V。"),
    INP("m2", "電表（V）："), X("A", r"\| bat ([\d.]+) V", 75, rel="prev", save="r2", label="狀態行的電池讀值"), CHK("m2", "r2", 0.05, "3.7 V 讀值誤差 <= 50 mV"),
    P("電源設 3.40 V。"),
    INP("m3", "電表（V）："), X("A", r"\| bat ([\d.]+) V", 75, rel="prev", save="r3", label="狀態行的電池讀值"), CHK("m3", "r3", 0.05, "3.4 V 讀值誤差 <= 50 mV"),
], requires="載板 + 可調電源", doc="#circuit-and-hardware-tests-by-hardware-version"))

TESTS.append(T("17", "低電量保護門檻", "hw", "H1", 20, [
    NOTE("低電量保護在 USB 連著時不作用，所以不能用 USB 序列埠看 log。要腳本化，用 USB-UART 轉接器接板子的 log 腳（測試韌體把 logger 改走 UART，腳位避開 LED / 電池腳），`--port A=<那個 UART>`；沒有的話用網頁 / HA 手動記。"),
    P("可調電源接 BAT，不接 USB。電壓從 4.0 V 開始，按 Enter 後慢慢往下調（到 3.45 V 以下為止）。"),
    X("A", r"Low battery: ([\d.]+) V", 600, save="lb", label="警告 log"),
    INP("v_warn", "看到警告那一刻的電源電壓（電表，V）："),
    CHK("lb", "v_warn", 0.1, "log 的電壓和電表一致（<= 100 mV）"),
    ASK("網頁 / HA 的 Low Battery 變 on？"),
    P("把電壓調回 3.7 V，按 Enter。"),
    ASK("Low Battery 清除（變 off）？"),
    P("再往下調到 3.2 V 並停住，按 Enter。"),
    X("A", r"Battery ([\d.]+) V below ([\d.]+) V: LTC off, deep sleep \(charge, then power cycle\)", 180, save="cut",
      label="停機 log"),
    INP("v_cut", "停機那一刻的電源電壓（V）："), CHK("cut", "v_cut", 0.1, "停機讀值和電表一致"),
    N("A", r".", 60, soft=True, label="停機後沒有任何輸出", ),
    ASK("LTC 與 LED 都關、輸出腳高阻抗？"),
    P("把電壓調回 4.0 V，按 Enter：只靠電壓回升不會醒。"),
    N("A", BOOT, 30, label="電壓回升不會自己開機"),
    ASK("接上電腦 USB 後重複降到 3.2 V：不會進 deep sleep？（USB 不進保護）", soft=True),
    ASK("BAT 不接（讀值 < 0.5 V）時不會進 deep sleep？", soft=True),
], requires="載板 + 可調電源 + UART log（或手動）", doc="#17-low-battery-protection"))

TESTS.append(T("usb", "USB / 充電偵測腳（GPIO10）", "hw", "H3", 5, [
    P("載板用電池或電源供電，不接電腦 USB；韌體已啟用 USB Power 的 binary_sensor（ltc-node.yaml 註解的那段）。"),
    ASK("接上 USB 充電頭（沒有資料線）：USB Power 變 on、混合版回到上線？"),
    ASK("拔掉：USB Power 變 off？"),
], requires="載板", doc="#circuit-and-hardware-tests-by-hardware-version"))

TESTS.append(T("18", "LED 閃燈", "hw", "H3", 5, [
    P("載板的 LED（GPIO20）接好；node 已鎖定。"),
    ASK("鎖定後 LED 每 2 秒閃一下（約 60 ms）？"),
    ASK("未鎖定（開機最初幾秒或沒有 AP）時 LED 熄滅？"),
    ASK("（選用）led_mode: steady 重燒後恆亮？", soft=True),
], requires="載板 + LED", doc="#18-led-blink"))

TESTS.append(T("7", "輸出電平（mic / line）", "hw", "H2", 15, [
    P("正式輸出級（載板）接示波器，Output Level 選 mic。"),
    INP("mic_mv", "mic 的峰對峰電壓（mV，目標約 15）："),
    P("Output Level 選 line。"),
    INP("line_mv", "line 的峰對峰電壓（mV，目標約 600）："),
    ASK("兩種電平切換後 LTC 都能解碼、重開機後設定保留？"),
    CMP("7", "（選用）line 電平錄音解碼", fps=25, pair=False),
], requires="載板 + 示波器 / 錄音介面", doc="#7-output-level"))

TESTS.append(T("8", "麥克風直通雜訊（在 F2 錄音裡聽）", "hw", "F2", 20, [
    P("麥克風接好不出聲，R 軌錄音：node 關機 60 秒。"),
    P("node 開機自己跑 60 秒（對時視窗之外）。"),
    P("對時中 60 秒。錄完存成 WAV，用音訊軟體量三段底噪（RMS dBFS）。"),
    INP("n_off", "關機底噪（dBFS）："), INP("n_run", "自己跑底噪（dBFS）："), INP("n_sync", "對時中底噪（dBFS）："),
    CHK("n_off", "n_run", 1.0, "自己跑與關機相差 <= 1 dB（LT-11）"),
    CHK("n_off", "n_sync", 1.0, "對時中與關機相差 <= 1 dB"),
], requires="載板 + 麥克風 + 錄音介面", doc="#8-mic-pass-through-noise"))

TESTS.append(T("cur", "耗電（階段 2 量測）", "hw", "H3", 20, [
    P("電池端接 USB 電流計，量 80 MHz：省電自己跑、對時視窗、上線。"),
    INP("ma_run", "省電自己跑平均（mA）："), INP("ma_led", "加 LED 閃燈平均（mA）："),
    INP("ma_online", "混合版上線平均（mA）："),
    NOTE("記錄用；門檻 LT-12：省電含常亮 LED <= 20 mA。"),
], requires="電流計", doc="#circuit-and-hardware-tests-by-hardware-version"))

TESTS.append(T("encl", "外殼 / 連接器位置", "hw", "H3", 20, [
    ASK("插頭、USB-C、開關、LED 導光柱位置都對得上？"),
    ASK("插座中心高度需要調整 Z_SPLIT？（y = 需要）", soft=True),
], requires="3D 列印外殼 + 載板", doc="#circuit-and-hardware-tests-by-hardware-version"))

TESTS.append(T("pcb", "底板 PCB 打樣檢查", "hw", "H3", 30, [
    ASK("XIAO、插座、開關、電池座孔位對得上？"),
    ASK("BAT+ / BAT- 通孔對準 XIAO 背面焊盤？"),
    ASK("D1 極性與零件方向正確？"),
], requires="打樣的 PCB", doc="#circuit-and-hardware-tests-by-hardware-version"))

BATCHES = {
    "F1": "韌體：兩塊 XIAO + 手機熱點 + Mac（腳本）",
    "F2": "韌體：一份從開機錄 >= 35 分鐘的立體聲錄音（項目 1、3，含混合版切換；有載板時順便聽項目 8）",
    "F3": "韌體：音訊參考軌第 2 步（基地台 + 1–2 塊接收器，裸 XIAO；AU4 要邏輯分析儀）",
    "H1": "硬體：載板 + 可調電源供應器（電池電壓讀值 + 項目 17 低電量保護）",
    "H2": "硬體：示波器 / 錄音介面（項目 7 輸出電平）",
    "H3": "硬體（Later，選用）：電流計 / 外殼 / PCB（清單）",
}
# run order inside F1 (state carries over between tests)
# F1 batch = boot smoke check only (AP/base switching removed 2026-12-21: logic, not a hardware test); the other F1-track
# tests stay in the catalogue and run with --test, but are not in the batch.
F1_ORDER = ["smoke"]
F1_OPTIONAL = ["19", "19b", "10", "5", "R1", "12", "11", "9", "13", "20", "9b"]  # not in the batch


def test_by_id(i):
    for t in TESTS:
        if t["id"].lower() == i.lower():
            return t
    sys.exit(f"unknown test '{i}' (see --list)")


def batch_tests(b):
    ts = [t for t in TESTS if t["batch"] == b]
    if b == "F1":
        ts = [t for t in ts if t["id"] in F1_ORDER]
        ts.sort(key=lambda t: F1_ORDER.index(t["id"]))
    return ts


# ---------------------------------------------------------------------------
# boards
# ---------------------------------------------------------------------------
class Board:
    def __init__(self, tag, port=None, sim_file=None):
        self.tag = tag
        self.port = port
        self.sim_file = sim_file
        self.lines = []  # (t_rel, epoch, text)
        self.ts = []     # t_rel list for bisect
        self.cursor = 0
        self.mark_cursor = 0
        self.lock = threading.Lock()
        self.ser = None
        self.logf = None
        self.stop = False

    def add(self, t, epoch, text):
        with self.lock:
            self.lines.append((t, epoch, text))
            self.ts.append(t)
            if self.logf:
                self.logf.write(f"{epoch:.3f} {text}\n")
                self.logf.flush()

    def open(self, runner):
        import serial  # pip install pyserial

        s = serial.Serial()
        s.port = self.port
        s.baudrate = 115200
        s.timeout = 0.2
        s.dtr = False
        s.rts = False
        s.open()  # an ESP32-C3 (USB Serial/JTAG) reboots here: the boot log is captured
        self.ser = s
        threading.Thread(target=self._read, args=(runner,), daemon=True).start()

    def _read(self, runner):
        buf = b""
        while not self.stop:
            try:
                buf += self.ser.read(4096)
            except Exception as e:  # unplugged
                self.add(time.time() - runner.t0, time.time(), f"[hwtest] serial error: {e}")
                return
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                now = time.time()
                self.add(now - runner.t0, now, line.decode(errors="replace").rstrip())

    def reset(self):
        if not self.ser:
            return False
        self.ser.rts = True
        time.sleep(0.1)
        self.ser.rts = False
        return True

    def seek_time(self, t):
        """Put the cursor at the first line with t_rel >= t."""
        with self.lock:
            self.cursor = bisect.bisect_left(self.ts, t)
            self.mark_cursor = self.cursor


def load_sim(path):
    out = []
    last = 0.0
    with open(path, errors="replace") as f:
        for raw in f:
            raw = raw.rstrip("\n")
            if not raw.strip() or raw.lstrip().startswith("#"):
                continue
            head, _, rest = raw.partition(" ")
            try:
                last = float(head)
                out.append((last, rest))
            except ValueError:
                out.append((last, raw))
    return out


# ---------------------------------------------------------------------------
# runner
# ---------------------------------------------------------------------------
PASS, FAIL, WARN, SKIP = "PASS", "FAIL", "WARN", "SKIP"


class Abort(Exception):
    pass


class Runner:
    def __init__(self, args, boards, outdir):
        self.args = args
        self.boards = boards
        self.sim = bool(args.simulate)
        self.outdir = outdir
        self.vnow = 0.0
        self.t0 = time.time()
        self.mark_t = 0.0
        self.prev = {}
        self.vars = {}
        self.runlog = open(os.path.join(outdir, "runner.log"), "w")
        self.results = []

    # time ------------------------------------------------------------
    def now(self):
        return self.vnow if self.sim else time.time() - self.t0

    def say(self, s=""):
        print(s, flush=True)
        self.runlog.write(f"{datetime.datetime.now().strftime('%H:%M:%S')} {s}\n")
        self.runlog.flush()

    def wall(self, epoch):
        return datetime.datetime.fromtimestamp(epoch).strftime("%H:%M:%S.%f")[:-3]

    def mark(self):
        self.mark_t = self.now()
        self.prev = {}
        for b in self.boards.values():
            b.seek_time(self.mark_t)

    # log search ------------------------------------------------------
    def find(self, b, rx, tmax, start=None):
        """First unconsumed line matching rx with t <= tmax; waits (or advances the
        simulated clock) until tmax. Returns (t, epoch, text, match) or None."""
        i = b.cursor if start is None else start
        while True:
            with b.lock:
                chunk = b.lines[i:]
            for off, (t, ep, text) in enumerate(chunk):
                if t > tmax:
                    break
                m = rx.search(text)
                if m:
                    if start is None:
                        b.cursor = i + off + 1
                    if self.sim:
                        self.vnow = max(self.vnow, t)
                    return t, ep, text, m
            i += len(chunk)
            if self.sim or self.now() >= tmax:
                if self.sim:
                    self.vnow = max(self.vnow, tmax)
                return None
            time.sleep(0.05)

    def collect(self, b, t_from, t_to):
        """All lines with t_from <= t <= t_to, after waiting until t_to."""
        if self.sim:
            self.vnow = max(self.vnow, t_to)
        else:
            while self.now() < t_to:
                time.sleep(0.1)
        with b.lock:
            return [l for l in b.lines if t_from <= l[0] <= t_to]

    # steps -----------------------------------------------------------
    def board(self, tag):
        b = self.boards.get(tag)
        if b is None:
            raise Abort(f"board {tag} not configured (--port {tag}=...)")
        return b

    def run_test(self, t):
        need = {s["board"] for s in t["steps"] if "board" in s}
        missing = sorted(x for x in need if x not in self.boards)
        all_missing = bool(need) and len(missing) == len(need)
        self.say("")
        self.say(f"=== [{t['track']}/{t['batch']}] test {t['id']}: {t['title']}  (約 {t['est']} 分鐘{', 長' if t['long'] else ''}) ===")
        if t["requires"]:
            self.say(f"    前提：{t['requires']}")
        if all_missing and t["batch"] in ("F1", "H1"):
            self.say(f"    SKIP: boards {missing} not configured")
            return dict(test=t, status=SKIP, items=[], notes=[f"boards {missing} not configured"])
        if t["long"] and self.args.skip_long:
            self.say("    SKIP: --skip-long")
            return dict(test=t, status=SKIP, items=[], notes=["--skip-long"])
        items = []
        notes = []
        for s in t["steps"]:
            if s.get("board") in missing and s["k"] != "connect":
                if s["k"] in ("expect", "expect_not", "interval", "tcjump", "tod", "reset"):
                    items.append((SKIP, f"board {s['board']} not configured: {s.get('label') or s['k']}", []))
                    continue
            try:
                r = self.step(s)
            except Abort as e:
                items.append((FAIL, str(e), []))
                self.say(f"    FAIL  {e}")
                break
            if r is None:
                continue
            if r[0] == "note":
                notes.append(r[1])
                continue
            items.append(r)
            if r[0] == FAIL:
                break  # later steps depend on this one
        sts = [i[0] for i in items]
        if FAIL in sts:
            status = FAIL
        elif not sts or all(x == SKIP for x in sts) or any(i[0] == SKIP and "WAV" in i[1] for i in items):
            status = SKIP  # a recording that was not made / given means the test was not done
        elif WARN in sts:
            status = WARN
        else:
            status = PASS
        self.say(f"--- test {t['id']}: {status}")
        return dict(test=t, status=status, items=items, notes=notes)

    def step(self, s):
        k = s["k"]
        return getattr(self, "s_" + k)(s)

    def report(self, status, label, ev):
        for tag in self.boards:
            if label.startswith(f"{tag} {tag} "):
                label = label[len(tag) + 1:]
        self.say(f"    {status:4}  {label}")
        for e in ev[:3]:
            self.say(f"            {e}")
        return (status, label, ev)

    def ev(self, tag, ep, text):
        return f"{tag} {self.wall(ep)} {text.strip()[:160]}"

    def s_prompt(self, s):
        self.say("")
        self.say(f"  >> {s['text']}")
        if self.sim:
            if self.args.sim_prompt_s:
                self.vnow += self.args.sim_prompt_s
        else:
            try:
                input("     [Enter] ")
            except EOFError:
                raise Abort("no input (stdin closed)")
        if s["mark"]:
            self.mark()

    def s_note(self, s):
        self.say(f"  (note) {s['text']}")
        return ("note", s["text"])

    def s_reset(self, s):
        b = self.board(s["board"])
        ok = False if self.sim else b.reset()
        self.mark_t = self.now()
        self.prev = {}
        b.seek_time(self.mark_t)
        if not self.sim and not ok:
            self.say(f"     (board {b.tag}: RTS reset not available, press its reset button, then Enter)")
            input("     [Enter] ")
            b.seek_time(self.now())
            self.mark_t = self.now()
        else:
            self.say(f"  reset {b.tag}" + (" (simulated)" if self.sim else ""))

    def s_connect(self, s):
        b = self.board(s["board"])
        end = self.now() + s["t"]
        self.say(f"  waiting for board {b.tag} port to appear ...")
        if self.sim:
            return None
        while self.now() < end and not b.ser:
            if b.port and os.path.exists(b.port):
                b.open(self)
                self.mark_t = self.now()
                b.seek_time(self.mark_t - 0.5)
                return None
            time.sleep(0.5)
        raise Abort(f"port of board {b.tag} did not appear")

    def s_expect(self, s):
        b = self.board(s["board"])
        base = self.mark_t if s["rel"] == "mark" else self.prev.get(b.tag, self.mark_t)
        tmax = base + s["t"]
        label = s["label"] or s["rx"][:60]
        rx = re.compile(s["rx"])
        if not self.sim and self.now() < tmax and s["t"] > 5:
            self.say(f"  waiting {b.tag}: {label}  (<= {s['t']} s)")
        r = self.find(b, rx, tmax, b.mark_cursor if s.get("anyorder") else None)
        if r is None:
            if s["soft"]:
                return self.report(WARN, f"{b.tag} {label}: 沒出現（記錄、不當失敗）", [])
            return self.report(FAIL, f"{b.tag} {label}: 沒在 {s['t']} s 內出現 /{s['rx'][:70]}/", [])
        t, ep, text, m = r
        self.prev[b.tag] = t
        ev = [self.ev(b.tag, ep, text)]
        if s["save"]:
            try:
                v = float(m.group(1))
            except (IndexError, ValueError):
                return self.report(FAIL, f"{b.tag} {label}: 抓不到數值", ev)
            self.vars[s["save"]] = v
            if s["abs_max"] is not None and abs(v) > s["abs_max"]:
                return self.report(WARN if s["soft"] else FAIL, f"{b.tag} {label}: {v} 超過 +-{s['abs_max']}", ev)
        return self.report(PASS, f"{b.tag} {label} (+{t - base:.1f} s)", ev)

    def s_expect_not(self, s):
        b = self.board(s["board"])
        t0 = self.now()
        label = s["label"] or s["rx"][:60]
        if not self.sim:
            self.say(f"  watching {b.tag} for {s['w']} s: not /{s['rx'][:50]}/")
        rx = re.compile(s["rx"])
        lines = self.collect(b, t0, t0 + s["w"])
        hit = [l for l in lines if rx.search(l[2])]
        if hit:
            return self.report(WARN if s["soft"] else FAIL, f"{b.tag} {label}: 出現了", [self.ev(b.tag, hit[0][1], hit[0][2])])
        return self.report(PASS, f"{b.tag} {label} ({s['w']} s)", [])

    def s_ask(self, s):
        self.say(f"  ? {s['q']}")
        if self.sim:
            a = self.args.assume
        else:
            hint = "[y/n/s]" if s["skip_ok"] else "[y/n]"
            a = ""
            while a not in ("y", "n", "s"):
                a = input(f"     {hint} ").strip().lower()[:1]
                if a == "s" and not s["skip_ok"]:
                    a = ""
        label = s["q"][:80]
        if a == "y":
            return self.report(PASS, label, ["使用者回答 yes"])
        if a == "s":
            return self.report(SKIP, label, ["略過"])
        return self.report(WARN if s["soft"] else FAIL, label, ["使用者回答 no"])

    def s_input(self, s):
        name = s["name"]
        if name in self.args.set:
            v = float(self.args.set[name])
        elif self.sim:
            v = 0.0
        else:
            while True:
                try:
                    v = float(input(f"  ? {s['text']} ").strip())
                    break
                except ValueError:
                    pass
        self.vars[name] = v
        self.say(f"  {name} = {v}")
        return self.report(PASS, f"記錄 {name} = {v}  ({s['text'].strip(' ：:')})", [])

    def s_check(self, s):
        a, b = self.vars.get(s["a"]), self.vars.get(s["b"])
        if a is None or b is None:
            return self.report(WARN, f"{s['label']}: 缺少數值", [])
        d = abs(a - b)
        ok = d <= s["tol"]
        return self.report(PASS if ok else (WARN if s["soft"] else FAIL), f"{s['label']} (差 {d:.3f})", [f"{s['a']}={a} {s['b']}={b}"])

    def s_interval(self, s):
        b = self.board(s["board"])
        rx = re.compile(s["rx"])
        got = []
        tmax = self.mark_t + s["t"]
        label = s["label"] or s["rx"][:50]
        while len(got) < s["n"]:
            r = self.find(b, rx, tmax)
            if r is None:
                break
            got.append(r)
        if len(got) < s["n"]:
            return self.report(FAIL, f"{b.tag} {label}: 只有 {len(got)}/{s['n']} 行", [])
        gaps = [got[i + 1][1] - got[i][1] for i in range(len(got) - 1)]
        ok = all(s["lo"] <= g <= s["hi"] for g in gaps)
        ev = [self.ev(b.tag, g[1], g[2]) for g in got[:2]] + ["間隔 " + ", ".join(f"{g:.1f}" for g in gaps) + " s"]
        return self.report(PASS if ok else FAIL, f"{b.tag} {label}", ev)

    def tc_secs(self, text, fps):
        m = TC_RE.search(text)
        if not m:
            return None
        h, mi, se, fr = map(int, m.groups())
        return h * 3600 + mi * 60 + se + fr / fps

    def fps(self, s):
        return s["fps"] or self.args.fps

    def s_tcjump(self, s):
        b = self.board(s["board"])
        t0 = self.now()
        lines = self.collect(b, t0, t0 + s["w"])
        pts = [(ep, self.tc_secs(tx, self.fps(s))) for _, ep, tx in lines]
        pts = [p for p in pts if p[1] is not None]
        label = s["label"] or "timecode 連續"
        if len(pts) < 3:
            return self.report(FAIL, f"{b.tag} {label}: 只有 {len(pts)} 行 stats", [])
        jumps = []
        for (e1, c1), (e2, c2) in zip(pts, pts[1:]):
            d = (c2 - c1) - (e2 - e1)
            d = (d + 43200) % 86400 - 43200
            if abs(d) > s["tol"]:
                jumps.append((e2, d))
        if jumps:
            return self.report(FAIL, f"{b.tag} {label}: {len(jumps)} 次跳號", [f"{self.wall(e)} 跳 {d:+.2f} s" for e, d in jumps[:3]])
        return self.report(PASS, f"{b.tag} {label} ({len(pts)} 行, 容許 {s['tol']} s)", [])

    def s_tod(self, s):
        b = self.board(s["board"])
        r = self.find(b, re.compile(r"stats: .*\btc \d\d"), self.now() + 40)
        label = s["label"] or "timecode = 當地時間"
        if r is None:
            return self.report(FAIL, f"{b.tag} {label}: 沒有 stats 行", [])
        t, ep, text, _ = r
        v = self.tc_secs(text, self.fps(s))
        lt = datetime.datetime.fromtimestamp(ep)
        host = lt.hour * 3600 + lt.minute * 60 + lt.second + lt.microsecond / 1e6
        d = (v - host + 43200) % 86400 - 43200
        ok = abs(d) <= s["tol"]
        return self.report(PASS if ok else FAIL, f"{b.tag} {label} (差 {d:+.2f} s)", [self.ev(b.tag, ep, text)])

    def s_rec(self, s):
        key, dur = s["key"], s["dur"]
        if not self.args.rec or self.sim or key in self.args.wav:
            if self.args.rec and not self.sim:
                self.say(f"  (--wav {key} given: not recording)")
                return None
            what = s["text"].replace("**錄音已開始，現在開機**", "**先開始錄音，再開機**")
            return self.s_prompt(dict(text=what + f" 存成 WAV（--wav {key}=file）。", mark=True))
        path = os.path.join(self.outdir, f"rec_{key}.wav")
        # timed: no stdin (stops by itself); open-ended: stdin stays open for the 'q' that stops it
        cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error"] + (["-nostdin"] if dur else []) + \
              ["-f", "avfoundation", "-i", ":" + self.args.rec_device, "-ac", "2", "-c:a", "pcm_s16le"] + \
              (["-t", str(dur)] if dur else []) + ["-y", path]
        try:
            proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        except FileNotFoundError:
            raise Abort("ffmpeg not found (brew install ffmpeg), or record yourself and give --wav")
        time.sleep(1.0)
        if proc.poll() is not None:
            raise Abort(f"ffmpeg could not record from '{self.args.rec_device}': {proc.stderr.read().strip()[:200]}")
        self.say("")
        self.say(f"  ● 錄音中（{self.args.rec_device}）→ {path}")
        self.say(f"  >> {s['text']}")
        self.mark()
        if dur:
            try:
                proc.wait(timeout=dur + 15)
            except subprocess.TimeoutExpired:
                proc.terminate()
        else:
            try:
                input("     [Enter] 停止錄音 ")
            except EOFError:
                pass
            try:
                proc.communicate("q", timeout=15)  # ffmpeg stops cleanly on 'q' and finishes the WAV header
            except subprocess.TimeoutExpired:
                proc.terminate()
        proc.wait()
        if not os.path.exists(path) or os.path.getsize(path) < 1000:
            raise Abort(f"recording failed: {path} missing or empty")
        self.args.wav[key] = path
        self.say(f"  ■ 錄音完成：{path}（{os.path.getsize(path) / 1e6:.1f} MB）")
        return None

    def s_compare(self, s):
        path = self.args.wav.get(s["key"])
        if not path and not self.sim:
            path = input(f"  ? WAV for '{s['label']}' (key {s['key']}; Enter = skip): ").strip()
        if not path or not os.path.exists(path):
            return self.report(SKIP, f"{s['label']}: 沒有 WAV（--wav {s['key']}=file）", [])
        summary, vals = run_compare(path, s["pair"])
        self.say("\n".join("        " + l for l in summary.splitlines()))
        ev = summary.splitlines()[:6]
        if vals is None:
            return self.report(FAIL, f"{s['label']}: ltc_compare 失敗", ev)
        issues, warn = [], []
        exp_frames = vals["minutes"] * 60 * s["fps"]
        dec = vals["a"] / exp_frames * 100 if exp_frames else 0
        if dec < s["min_decoded"]:
            issues.append(f"解出 {dec:.1f} % < {s['min_decoded']} %")
        if abs(vals["frame_us"] * s["fps"] / 1e6 - 1) > 0.02:
            issues.append(f"fps 不符（1 幀 = {vals['frame_us']:.0f} us）")
        if s["pair"]:
            if vals["match"] < s["min_match"]:
                issues.append(f"matched {vals['match']:.1f} % < {s['min_match']} %")
            if vals["p2p"] is not None:
                if vals["p2p"] > s["max_p2p"]:
                    issues.append(f"峰對峰 {vals['p2p']:.0f} us > {s['max_p2p']} us")
                elif vals["p2p"] > s["warn_p2p"]:
                    warn.append(f"峰對峰 {vals['p2p']:.0f} us > {s['warn_p2p']} us")
        label = f"{s['label']}: 解出 {dec:.1f} %" + (f", matched {vals['match']:.1f} %, p2p {vals['p2p']:.0f} us" if s["pair"] and vals["p2p"] is not None else "")
        if issues:
            return self.report(FAIL, label + " / " + "; ".join(issues), ev)
        if warn:
            return self.report(WARN, label + " / " + "; ".join(warn), ev)
        return self.report(PASS, label, ev)


def run_compare(path, pair):
    cmd = [sys.executable, os.path.join(HERE, "ltc_compare.py"), path]
    if not pair:
        cmd += ["--right", "0"]  # same channel twice: single-node decode (continuity / fps)
    p = subprocess.run(cmd, capture_output=True, text=True)
    out = (p.stdout or "") + (p.stderr or "")
    v = {}
    m = re.search(r"([\d.]+) min at", out)
    a = re.search(r"channel A: (\d+) frames decoded", out)
    fr = re.search(r"\(1 frame = (\d+) us\)", out)
    mm = re.search(r"matched frames: \d+\s+\(([\d.]+) % of A\)", out)
    pp = re.search(r"peak-to-peak ([\d.]+) us", out)
    if p.returncode != 0 or not (m and a):
        return out.strip(), None
    v = dict(minutes=float(m.group(1)), a=int(a.group(1)), frame_us=float(fr.group(1)) if fr else 0.0,
             match=float(mm.group(1)) if mm else 0.0, p2p=float(pp.group(1)) if pp else None)
    return out.strip(), v


# ---------------------------------------------------------------------------
# results.md
# ---------------------------------------------------------------------------
ICON = {PASS: "✅", FAIL: "❌", WARN: "⚠️", SKIP: "⬜"}


def write_results(r, args, results, outdir, started, aborted):
    lines = []
    ts = started.strftime("%Y-%m-%d %H:%M")
    track = "硬體" if any(x["test"]["track"] == "hw" for x in results) and not any(x["test"]["track"] == "fw" for x in results) else "韌體"
    ver = f"硬體 {args.hw_version or '（未填 --hw-version）'}" if track == "硬體" else f"韌體 {args.fw_version or '（未填 --fw-version）'}"
    lines.append(f"### {started.strftime('%Y-%m-%d')}：{track}功能測試（tools/hwtest.py，{ver}）" + ("（中途中止）" if aborted else ""))
    lines.append("")
    lines.append(f"環境：{ts} 開始；{ver}" + (f"；板子設定檔 / 硬體版本 {args.hw_version}" if args.hw_version and track != "硬體" else "")
                 + (f"；手機 {args.phone}" if args.phone else "") + (f"；{args.note}" if args.note else "")
                 + f"；板子 {', '.join(sorted(r.boards)) or '無'}" + ("；**模擬（--simulate），不是實機結果**" if r.sim else "")
                 + f"。完整 log 在 `{outdir if os.path.relpath(outdir, ROOT).startswith('..') else os.path.relpath(outdir, ROOT)}/`。")
    lines.append("")
    lines.append("| 測試 | 結果 | 證據（log 行，主機時間） | 備註 |")
    lines.append("|---|---|---|---|")
    for x in results:
        t = x["test"]
        ev, notes = [], []
        for st, label, e in x["items"]:
            if st in (FAIL, WARN, SKIP):
                notes.append(f"{ICON[st]} {label}")
            if e and len(ev) < 3 and st == PASS:
                ev.append(e[0])
        notes += x["notes"]
        esc = lambda s: s.replace("|", "\\|")
        lines.append(f"| {t['id']} {esc(t['title'])} | {ICON[x['status']]} {x['status']} | {'<br>'.join('`' + esc(e) + '`' for e in ev) or '—'} | {'<br>'.join(esc(n) for n in notes) or ''} |")
    lines.append("")
    lines.append("明細：")
    for x in results:
        lines.append(f"- **{x['test']['id']} {x['test']['title']}**：{ICON[x['status']]}")
        for st, label, e in x["items"]:
            lines.append(f"  - {ICON[st]} {label}")
            for l in e[:2]:
                lines.append(f"    - `{l}`")
    lines.append("")
    lines.append("結果回填：到 local/test-results/<日期>.md（一天一檔，並在 docs/dev/functional-tests.md 的實測紀錄加索引），並更新對應項目的「實測結果」、docs/dev/status.md 的狀態表，結果留言到該批次的 GitHub issue；"
                 + ("模擬結果不可標 ✅。" if r.sim else "只有 ✅（PASS）且有證據的才標 ✅。"))
    with open(os.path.join(outdir, "results.md"), "w") as f:
        f.write("\n".join(lines) + "\n")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
def pick_line_in(want):
    """Name of the avfoundation input to record: `want`, or with 'auto' the default input if it
    has 2+ channels, else the first input that has (macOS system_profiler)."""
    if want != "auto":
        return want
    try:
        out = subprocess.run(["system_profiler", "SPAudioDataType", "-json"], capture_output=True, text=True).stdout
        import json
        devs = [d for d in json.loads(out)["SPAudioDataType"][0]["_items"] if d.get("coreaudio_device_input", 0) >= 2]
    except Exception as e:  # not macOS, or no audio devices
        sys.exit(f"--rec: cannot list audio inputs ({e}); give the device name: --rec \"Name\"")
    if not devs:
        sys.exit("--rec: no stereo input found (a built-in mic is mono); connect a line-in or record yourself (--wav)")
    devs.sort(key=lambda d: d.get("coreaudio_default_audio_input_device") != "spaudio_yes")
    return devs[0]["_name"]


def kv(items, what):
    d = {}
    for it in items or []:
        if "=" not in it:
            sys.exit(f"{what}: expected KEY=VALUE, got '{it}'")
        k, v = it.split("=", 1)
        d[k] = v
    return d


def list_tests():
    for b, desc in BATCHES.items():
        print(f"\n批次 {b}（{desc}）")
        for t in batch_tests(b):
            boards = sorted({s['board'] for s in t['steps'] if 'board' in s})
            print(f"  {t['id']:6} {t['track']}  約{t['est']:>3} 分  板子 {','.join(boards) or '-':5} {t['title']}" + ("  [長]" if t["long"] else ""))
    print("\n用法：--test smoke,9,12 或 --batch F1（--track fw|hw 選預設批次）")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", action="append", help="TAG=/dev/cu.usbmodemXXXX (A, B, ...)")
    ap.add_argument("--simulate", action="append", help="TAG=FILE: replay a recorded log per board (no hardware)")
    ap.add_argument("--test", help="comma list of test ids (smoke,9,12)")
    ap.add_argument("--batch", help="F1 | F2 | F3 | H1 | H2 | H3 (comma list ok)")
    ap.add_argument("--track", choices=["fw", "hw"], help="all batches of one track")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--out", help="output folder (default logs/hwtest-YYYYmmdd-HHMMSS)")
    ap.add_argument("--fw-version", default="", help="firmware version / commit under test (fw track)")
    ap.add_argument("--hw-version", default="", help="hardware tag + board profile, e.g. hw-carrier-revA (hw track)")
    ap.add_argument("--phone", default="", help="phone model, recorded in results.md")
    ap.add_argument("--note", default="", help="free text for results.md")
    ap.add_argument("--wav", action="append", help="KEY=file.wav for compare steps (1-24, 1-25, 1-29.97, 1-30, 3, 4, 7)")
    ap.add_argument("--rec", nargs="?", const="auto", default=None, metavar="DEVICE",
                    help="record the WAVs with ffmpeg from a stereo line-in (default: the first input with 2+ channels)")
    ap.add_argument("--compare", metavar="WAV", help="just run ltc_compare.py on a WAV and print the summary")
    ap.add_argument("--set", action="append", help="NAME=value: preset an input step (also in --simulate)")
    ap.add_argument("--skip-long", action="store_true", help="skip tests marked long")
    ap.add_argument("--assume", choices=["y", "n"], default="y", help="--simulate: answer to ask steps")
    ap.add_argument("--sim-prompt-s", type=float, default=0.0, help="--simulate: virtual seconds each prompt takes")
    ap.add_argument("--fps", type=float, default=25.0, help="fps used to read timecode in stats lines (default 25)")
    ap.add_argument("--echo", action="store_true", help="print board log lines live")
    args = ap.parse_args()
    args.wav = kv(args.wav, "--wav")
    args.set = kv(args.set, "--set")
    if args.rec and not args.simulate:
        args.rec_device = pick_line_in(args.rec)
        print(f"line-in: {args.rec_device}")

    if args.list:
        list_tests()
        return 0
    if args.compare:
        out, v = run_compare(args.compare, True)
        print(out)
        return 0 if v else 1

    sel = []
    if args.test:
        sel += [test_by_id(i.strip()) for i in args.test.split(",") if i.strip()]
    if args.batch:
        for b in args.batch.split(","):
            if b.strip() not in BATCHES:
                sys.exit(f"unknown batch {b}")
            sel += batch_tests(b.strip())
    if args.track:
        for b in BATCHES:
            if (b[0] == "F") == (args.track == "fw"):
                sel += batch_tests(b)
    if not sel:
        sys.exit("nothing selected: use --test, --batch or --track (see --list)")
    seen, tests = set(), []
    for t in sel:
        if t["id"] not in seen:
            seen.add(t["id"])
            tests.append(t)
    if len({t["track"] for t in tests}) > 1:
        print("note: firmware and hardware tests are separate tracks; results.md is written for the mix, record them separately.")

    started = datetime.datetime.now()
    outdir = args.out or os.path.join(ROOT, "logs", "hwtest-" + started.strftime("%Y%m%d-%H%M%S"))
    os.makedirs(outdir, exist_ok=True)

    boards = {}
    sims = kv(args.simulate, "--simulate")
    ports = kv(args.port, "--port")
    for tag, f in sims.items():
        boards[tag] = Board(tag, sim_file=f)
    if not sims:
        for tag, p in ports.items():
            boards[tag] = Board(tag, port=p)

    runner = Runner(args, boards, outdir)
    if runner.sim:
        data = {tag: load_sim(b.sim_file) for tag, b in boards.items()}
        t0 = min((d[0][0] for d in data.values() if d), default=0.0)
        runner.t0 = t0
        for tag, b in boards.items():
            for ep, text in data[tag]:
                b.add(ep - t0, ep, text)
    else:
        for tag, b in boards.items():
            b.logf = open(os.path.join(outdir, f"log_{tag}.txt"), "a")
            if b.port and os.path.exists(b.port):
                b.open(runner)
                print(f"opened {tag}: {b.port} (the board reboots; boot log is recorded)")
            else:
                print(f"note: port of {tag} ({b.port}) not found yet; a 'connect' step waits for it")
        time.sleep(1.0)
    if runner.sim:
        for tag, b in boards.items():
            b.logf = open(os.path.join(outdir, f"log_{tag}.txt"), "w")
            for t, ep, text in b.lines:
                b.logf.write(f"{ep:.3f} {text}\n")
        runner.mark_t = 0.0

    if args.echo and not runner.sim:
        def echo():
            seen = {k: 0 for k in boards}
            while True:
                for k, b in boards.items():
                    with b.lock:
                        new = b.lines[seen[k]:]
                        seen[k] += len(new)
                    for _, _, tx in new:
                        print(f"[{k}] {tx}")
                time.sleep(0.2)
        threading.Thread(target=echo, daemon=True).start()

    results, aborted = [], False
    try:
        for t in tests:
            results.append(runner.run_test(t))
    except KeyboardInterrupt:
        aborted = True
        print("\naborted")
    for b in boards.values():
        b.stop = True
    text = write_results(runner, args, results, outdir, started, aborted)
    print("\n" + "=" * 60)
    for x in results:
        print(f"{ICON[x['status']]} {x['test']['id']:6} {x['status']:5} {x['test']['title']}")
    print(f"\nresults: {os.path.join(outdir, 'results.md')}")
    return 1 if any(x["status"] == FAIL for x in results) else 0


if __name__ == "__main__":
    sys.exit(main())
