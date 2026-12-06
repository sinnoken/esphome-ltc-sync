# Use the repo-local tools from tools/setup_env.sh:   source tools/env.sh
# Puts .tools/venv/bin first in PATH and keeps ESP-IDF and PlatformIO data in .tools/.
_ltc_root="$(cd "$(dirname "${BASH_SOURCE[0]:-${(%):-%x}}")/.." && pwd)"
export PATH="$_ltc_root/.tools/venv/bin:$PATH"
export ESPHOME_ESP_IDF_PREFIX="$_ltc_root/.tools/idf"
export PLATFORMIO_CORE_DIR="$_ltc_root/.tools/platformio"
echo "ltc tools: $(command -v esphome) | IDF in $ESPHOME_ESP_IDF_PREFIX"
unset _ltc_root
