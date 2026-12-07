#pragma once
// 開機 timecode 字串轉影格數；不依賴 ESP-IDF，可在主機測試。
// 規則與 components/ltc_gen/__init__.py 的 _timecode / _tc_to_frames / drop-frame 檢查一致。
#include <cstdint>
#include <cstring>

#include "ltc_core.h"

namespace tc_parse {

// 成功回傳 nullptr 並填 *frames；失敗回傳原因（靜態字串）。
inline const char *parse(const char *s, ltc_core::Rate rate, int64_t *frames) {
  if (s == nullptr) return "timecode must look like HH:MM:SS:FF";
  // H 一或兩位，其餘兩位：H(H):MM:SS[:;.]FF
  auto dig = [](char c) { return c >= '0' && c <= '9'; };
  size_t n = strlen(s);
  size_t i = 0;
  int v[4];
  if (n < 1 || !dig(s[0])) return "timecode must look like HH:MM:SS:FF";
  v[0] = s[0] - '0';
  i = 1;
  if (i < n && dig(s[i])) {
    v[0] = v[0] * 10 + (s[i] - '0');
    i++;
  }
  for (int k = 1; k < 4; k++) {
    char sep = s[i];
    bool ok = (k < 3) ? (sep == ':') : (sep == ':' || sep == ';' || sep == '.');
    if (i >= n || !ok) return "timecode must look like HH:MM:SS:FF";
    i++;
    if (!dig(s[i]) || !dig(s[i + 1])) return "timecode must look like HH:MM:SS:FF";
    v[k] = (s[i] - '0') * 10 + (s[i + 1] - '0');
    i += 2;
  }
  if (i != n) return "timecode must look like HH:MM:SS:FF";
  int h = v[0], m = v[1], sec = v[2], f = v[3];
  if (h > 23 || m > 59 || sec > 59 || f > 29) return "timecode out of range";
  ltc_core::RateInfo ri = ltc_core::rate_info(rate);
  if (f >= (int) ri.nominal) return "start_timecode frame does not exist at this fps";
  if (ri.drop && sec == 0 && f < 2 && m % 10 != 0)
    return "start_timecode uses a label skipped by drop-frame (frames 00/01 of most minutes)";
  int64_t fr = (((int64_t) h * 60 + m) * 60 + sec) * ri.nominal + f;
  if (ri.drop) {
    int64_t total_min = (int64_t) h * 60 + m;
    fr -= 2 * (total_min - total_min / 10);
  }
  *frames = fr;
  return nullptr;
}

}  // namespace tc_parse
