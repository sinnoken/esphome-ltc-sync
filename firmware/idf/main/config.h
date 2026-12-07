#pragma once
// Kconfig -> ltc_params::Config / Hardware（原生韌體的設定來源）。
#include "ltc_device.h"
#include "ltc_params.h"

using Hardware = ltc_device::Hardware;  // 腳位（裝置層的型別）

// 讀 Kconfig 並驗證（含 start timecode 與原生專屬規則、ltc_params::validate()）。
// 失敗時記錄錯誤並回傳 false，cfg 內容不可用。
bool load_config_from_kconfig(ltc_params::Config *cfg);
Hardware load_hardware_from_kconfig();
