#!/usr/bin/env bash
# Local CI: mirrors .github/workflows/ci.yml (host-tests + esphome matrix).
#   tools/local_ci.sh [--quick]            host tests + esphome config for each matrix YAML (default)
#   tools/local_ci.sh --full               also esphome compile (also builds the IDF project if firmware/idf and idf.py exist)
#   tools/local_ci.sh --changed <base>     decide quick / full / skip-all from git diff <base>..HEAD
# Compatible with macOS bash 3.2 and Linux. Does not read or copy anything under local/.
set -euo pipefail

ROOT="$(git rev-parse --show-toplevel)"
cd "$ROOT"
CI_YML=".github/workflows/ci.yml"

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

# ---- Matrix (read from ci.yml, in sync with CI) ----
MATRIX="$(grep -E '^[[:space:]]*file:[[:space:]]*\[' "$CI_YML" | head -1 | sed -E 's/.*\[(.*)\].*/\1/' | tr ',' ' ')"
[ -n "$MATRIX" ] || { echo "讀不到 $CI_YML 的 matrix file 清單" >&2; exit 2; }

in_matrix() { # $1 = path (relative to repo root)
  local f m
  f="$(basename "$1")"
  for m in $MATRIX; do
    if [ "$f" = "$m" ]; then
      case "$1" in "$f"|examples/"$f") return 0 ;; esac
    fi
  done
  return 1
}

# ---- --changed: decide the actual mode ----
RUN_HOST=1
RUN_ESPHOME=1
if [ "$MODE" = "changed" ]; then
  if ! git rev-parse --verify -q "$BASE^{commit}" >/dev/null; then
    echo "[local-ci] 找不到 base ${BASE}，改跑 --quick"
    MODE="quick"
  else
    CHANGED="$(git diff --name-only "$BASE"..HEAD)"
    relevant=0; full=0
    while IFS= read -r p; do
      [ -n "$p" ] || continue
      case "$p" in
        test/hw/*) continue ;;   # hardware-test tools are not built in CI
        components/*|examples/*|test/*|tools/*|"$CI_YML") relevant=1 ;;
        */*) ;;
        *.yaml) relevant=1 ;;
      esac
      case "$p" in
        components/*|"$CI_YML"|firmware/*) full=1 ;;
      esac
      if in_matrix "$p"; then full=1; relevant=1; fi
    done <<EOT
$CHANGED
EOT
    if [ "$relevant" = 0 ] && [ "$full" = 0 ]; then
      echo "[local-ci] ${BASE}..HEAD 只有文件類變動，CI 也不會跑，略過。"
      exit 0
    fi
    if [ "$full" = 1 ]; then MODE="full"; else MODE="quick"; fi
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
WANT="$(grep -m1 'ESPHOME_VERSION:' "$CI_YML" | sed -E 's/.*"([^"]+)".*/\1/')"
HAVE="$(esphome version 2>/dev/null | sed -E 's/^Version:[[:space:]]*//' | head -1)"
if [ -n "$WANT" ] && [ "$WANT" != "$HAVE" ]; then
  echo "[local-ci] 警告：CI 用 ESPHome ${WANT}，本機是 ${HAVE:-?}"
fi

LOGDIR="$(mktemp -d "${TMPDIR:-/tmp}/ltc-local-ci.XXXXXX")"
# Dummy secrets and component links live in a git-ignored location inside the repo, so the esphome build cache can be reused across runs
if [ -d "$ROOT/.tools" ]; then WORK="$ROOT/.tools/ci-work"; else WORK="$ROOT/.git/ltc-local-ci"; fi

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

# ---- Prepare examples working dir (dummy secrets, does not touch the real examples/secrets.yaml) ----
prepare_examples() {
  rm -rf "$WORK/examples"
  mkdir -p "$WORK/examples"
  cp "$ROOT"/examples/*.yaml "$WORK/examples/"
  cp "$ROOT/examples/secrets.example.yaml" "$WORK/examples/secrets.yaml"
  rm -f "$WORK/components"
  ln -s "$ROOT/components" "$WORK/components"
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
  prepare_examples
  VERB="config"; [ "$MODE" = "full" ] && VERB="compile"
  for f in $MATRIX; do
    if [ -f "$ROOT/examples/$f" ]; then
      run_step "esphome config $f" "$WORK/examples" esphome config "$f"
      [ "$MODE" = "full" ] && run_step "esphome compile $f" "$WORK/examples" esphome compile "$f"
    elif [ -f "$ROOT/$f" ]; then
      run_step "esphome config $f" "$ROOT" esphome -s ltc_source components config "$f"
      [ "$MODE" = "full" ] && run_step "esphome compile $f" "$ROOT" esphome -s ltc_source components compile "$f"
    else
      NAMES+=("esphome $f"); RESULTS+=("FAIL"); SECS+=(0); FAIL=1
      echo "[local-ci] ci.yml 的 $f 不存在於根目錄或 examples/"
    fi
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
