# Development

The core (`components/ltc_gen/ltc_core.h`) does not depend on ESP-IDF and can be tested on a PC. The type, range and scope (synced or per unit) of every option are gathered in `components/ltc_gen/ltc_settings.h` (key name = YAML option name; the native firmware's settings file uses it; `test/check_params.py` checks that it matches the YAML schema). Test commands:

```bash
cd test
make libltc     # download x42/libltc as an independent reference implementation
make test       # unit tests, libltc comparison/decoding, 24 h simulation, comparison tool tests
```

## Local CI (check before push)

`tools/local_ci.sh` mirrors GitHub CI (host tests plus every board target in the `.github/workflows/ci.yml` matrix, built with `tools/esphome_target.py`), so errors are caught before the push. It needs the local environment first (`tools/setup_env.sh`); the script loads `.tools/` automatically.

```bash
tools/install_hooks.sh                 # enable the pre-push hook (git config core.hooksPath .githooks)
tools/install_hooks.sh --uninstall     # disable it

tools/local_ci.sh                      # --quick (default): make test + esphome config for every YAML
tools/local_ci.sh --full               # plus esphome compile (downloads ESP-IDF the first time, very slow)
tools/local_ci.sh --changed origin/main  # choose by diff: full if components/, ltc-node.yaml, boards/ or tools/esphome_target.py changed, skipped if only docs changed
```

- The hook runs `--changed <remote sha>` only when pushing `main`; the real secrets or `local/` are never touched.
- Skip: `SKIP_LOCAL_CI=1 git push` or `git push --no-verify`.
- If `firmware/idf/` exists and `idf.py` is available, full mode compiles it too; otherwise it prints that it was skipped.
- The log of each step is in `$TMPDIR/ltc-local-ci.*`, and the tail is shown on failure.

## CI toolchain

GitHub CI compiles every YAML with ESP-IDF 5.5.6 and ESPHome 2026.10.2 (the ESPHome version is pinned in the workflow's `ESPHOME_VERSION`).
