#!/usr/bin/env bash
# Create the local build / test environment inside the repo, in .tools/
# (git-ignored; delete the folder to remove everything):
#   .tools/venv        Python venv with ESPHome (same version as CI), esptool, pyserial, numpy
#   .tools/idf         ESP-IDF framework + toolchains (installed by ESPHome on the first build)
#   .tools/platformio  PlatformIO core dir
# Usage:  tools/setup_env.sh   then   source tools/env.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VER="$(grep -m1 'ESPHOME_VERSION:' "$ROOT/.github/workflows/build.yml" | sed -E 's/.*"([^"]+)".*/\1/')"
PY="${PYTHON:-python3}"
mkdir -p "$ROOT/.tools"
if [ ! -x "$ROOT/.tools/venv/bin/python" ]; then
  "$PY" -m venv "$ROOT/.tools/venv"
fi
"$ROOT/.tools/venv/bin/pip" install -q --upgrade pip
"$ROOT/.tools/venv/bin/pip" install -q "esphome==$VER" pyserial numpy
echo "ESPHome $("$ROOT/.tools/venv/bin/esphome" version | sed 's/Version: //') in $ROOT/.tools/venv"
echo "Next: source tools/env.sh   (the first build downloads ESP-IDF into .tools/idf, about 3 GB)"
