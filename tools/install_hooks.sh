#!/usr/bin/env bash
# Enable / disable the git hooks in the repo (.githooks/).  Usage: tools/install_hooks.sh [--uninstall]
set -euo pipefail
ROOT="$(git rev-parse --show-toplevel)"
cd "$ROOT"
if [ "${1:-}" = "--uninstall" ]; then
  git config --unset core.hooksPath 2>/dev/null || true
  echo "已移除 core.hooksPath，pre-push 檢查停用。"
  exit 0
fi
chmod +x .githooks/* tools/local_ci.sh
git config core.hooksPath .githooks
echo "已設定 core.hooksPath=.githooks：推 main 前會自動跑 tools/local_ci.sh --changed（只做快速檢查，不編譯）。"
echo "跳過：SKIP_LOCAL_CI=1 git push  或  git push --no-verify。停用：tools/install_hooks.sh --uninstall"
