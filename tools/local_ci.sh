#!/usr/bin/env bash
# Local CI: mirrors .github/workflows/ci.yml (host tests + esphome config); --full also does build.yml (compile).
#   tools/local_ci.sh [--quick]            host tests + esphome config for each matrix target (default; never compiles)
#   tools/local_ci.sh --full               also esphome compile (also builds the IDF project if firmware/idf and idf.py exist); manual only
#   tools/local_ci.sh --changed <base>     quick or skip-all (docs only) from git diff <base>..HEAD; never compiles (used by the pre-push hook)
# Compatible with macOS bash 3.2 and Linux. Does not read or copy anything under local/.
set -euo pipefail

ROOT="$(git rev-parse --show-toplevel)"
cd "$ROOT"
CI_YML=".github/workflows/ci.yml"
BUILD_YML=".github/workflows/build.yml"

MODE="quick"
BASE=""
while [ $# -gt 0 ]; do
  case "$1" in
    --quick) MODE="quick" ;;
    --full) MODE="full" ;;
    --changed)
      MODE="changed"
      [ $# -ge 2 ] || { echo "--changed 需要 <base>" >&2; exit 2; }
      BASE="$2"; shift ;;
    -h|--help) sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "未知參數：$1（用 --quick / --full / --changed <base>）" >&2; exit 2 ;;
  esac
  shift
done

# ---- Matrix (read from build.yml, in sync with Build): board targets of ltc-node.yaml (tools/esphome_target.py) ----
MATRIX="$(grep -E '^[[:space:]]*target:[[:space:]]*\[' "$BUILD_YML" | head -1 | sed -E 's/.*\[(.*)\].*/\1/' | tr ',' ' ')"
[ -n "$MATRIX" ] || { echo "讀不到 $BUILD_YML 的 matrix target 清單" >&2; exit 2; }

# ---- --changed: decide the actual mode ----
RUN_HOST=1
RUN_ESPHOME=1
if [ "$MODE" = "changed" ]; then
  if ! git rev-parse --verify -q "$BASE^{commit}" >/dev/null; then
    echo "[local-ci] 找不到 base ${BASE}，改跑 --quick"
    MODE="quick"
  else
    CHANGED="$(git diff --name-only "$BASE"..HEAD)"
    relevant=0
    while IFS= read -r p; do
      [ -n "$p" ] || continue
      case "$p" in
        test/hw/*) continue ;;   # hardware-test tools are not built in CI
        components/*|boards/*|test/*|firmware/*|"$CI_YML"|"$BUILD_YML") relevant=1 ;;
        tools/check_boards.py|tools/esphome_target.py|tools/ltc_compare.py|tools/hwtest.py|tools/hwtest_samples/*) relevant=1 ;;   # only the tools CI runs
        */*) ;;
        *.yaml) relevant=1 ;;
      esac
    done <<EOT
$CHANGED
EOT
    if [ "$relevant" = 0 ]; then
      echo "[local-ci] ${BASE}..HEAD 只有文件類變動，CI 與 Build 也不會跑，略過。"
      exit 0
    fi
    MODE="quick"   # the hook only runs fast checks; compiling is Build on GitHub or --full by hand
    echo "[local-ci] --changed $BASE → $MODE"
  fi
fi

# ---- Environment ----
if [ -d "$ROOT/.tools" ]; then
  # shellcheck disable=SC1091
  . "$ROOT/tools/env.sh" >/dev/null
fi
if ! command -v esphome >/dev/null 2>&1; then
  echo "找不到 esphome。請先執行 tools/setup_env.sh 再重試（或自行把 esphome 放進 PATH）。" >&2
  exit 2
fi
WANT="$(grep -m1 'ESPHOME_VERSION:' "$BUILD_YML" | sed -E 's/.*"([^"]+)".*/\1/')"
HAVE="$(esphome version 2>/dev/null | sed -E 's/^Version:[[:space:]]*//' | head -1)"
if [ -n "$WANT" ] && [ "$WANT" != "$HAVE" ]; then
  echo "[local-ci] 警告：CI 用 ESPHome ${WANT}，本機是 ${HAVE:-?}"
fi

LOGDIR="$(mktemp -d "${TMPDIR:-/tmp}/ltc-local-ci.XXXXXX")"

NAMES=(); RESULTS=(); SECS=(); FAIL=0

run_step() { # $1=name $2=working dir, rest=command
  local name="$1" dir="$2" log t0 rc
  shift 2
  log="$LOGDIR/$(echo "$name" | tr ' /:' '___').log"
  echo "[local-ci] $name ..."
  t0=$SECONDS; rc=0
  ( cd "$dir" && "$@" ) >"$log" 2>&1 || rc=$?
  NAMES+=("$name"); SECS+=("$((SECONDS - t0))")
  if [ "$rc" = 0 ]; then RESULTS+=("PASS")
  else
    RESULTS+=("FAIL"); FAIL=1
    echo "---- ${name} 失敗（exit ${rc}），log 尾端（完整：${log}）----"
    tail -n 40 "$log"
    echo "----"
  fi
}

# ---- 1. Host tests ----
if [ "$RUN_HOST" = 1 ]; then
  if [ ! -d "$ROOT/test/libltc" ]; then
    run_step "host: make libltc" "$ROOT/test" make libltc
  fi
  if [ "$FAIL" = 0 ]; then
    run_step "host: make test" "$ROOT/test" make test
  fi
fi

# ---- 2. ESPHome ----
if [ "$RUN_ESPHOME" = 1 ]; then
  for t in $MATRIX; do
    run_step "esphome config $t" "$ROOT" python3 tools/esphome_target.py "$t" config
    [ "$MODE" = "full" ] && run_step "esphome compile $t" "$ROOT" python3 tools/esphome_target.py "$t" compile
  done
fi

# ---- 3. Native IDF project (if any) ----
if [ "$MODE" = "full" ]; then
  if [ -d "$ROOT/firmware/idf" ] && command -v idf.py >/dev/null 2>&1; then
    run_step "idf.py build firmware/idf" "$ROOT/firmware/idf" idf.py build
  else
    echo "[local-ci] 略過 firmware/idf（目錄不存在或找不到 idf.py）"
  fi
fi

# ---- Summary ----
echo
printf '%-44s %-6s %s\n' "step" "result" "sec"
i=0
while [ "$i" -lt "${#NAMES[@]}" ]; do
  printf '%-44s %-6s %s\n' "${NAMES[$i]}" "${RESULTS[$i]}" "${SECS[$i]}"
  i=$((i + 1))
done
echo "logs: $LOGDIR"
if [ "$FAIL" != 0 ]; then echo "本機 CI 失敗"; exit 1; fi
echo "本機 CI 通過（${MODE}）"
