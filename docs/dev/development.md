# Development

The core (`components/ltc_gen/ltc_core.h`) does not depend on ESP-IDF and can be tested on a PC. The type, range and scope (synced or per unit) of every option are gathered in `components/ltc_gen/ltc_settings.h` (key name = YAML option name; the native firmware's settings file uses it; `test/check_params.py` checks that it matches the YAML schema; `test/check_parity.py` and `test_params` run the shared vectors of `test/parity_vectors.txt` through the schema helpers and the C++ validation, and compare the duration limits). Test commands:

```bash
cd test
make libltc     # download x42/libltc as an independent reference implementation
make test       # unit tests, libltc comparison/decoding, 24 h simulation, comparison tool tests
```

## Local CI (check before push)

`tools/local_ci.sh` mirrors GitHub CI (host tests plus `esphome config` of every board target in the `.github/workflows/build.yml` matrix, via `tools/esphome_target.py`; compiling is only in `--full`, like the separate Build workflow), so errors are caught before the push. It needs the local environment first (`tools/setup_env.sh`); the script loads `.tools/` automatically.

```bash
tools/install_hooks.sh                 # enable the pre-push hook (git config core.hooksPath .githooks)
tools/install_hooks.sh --uninstall     # disable it

tools/local_ci.sh                      # --quick (default): make test + esphome config for every YAML
tools/local_ci.sh --full               # plus esphome compile (downloads ESP-IDF the first time, very slow)
tools/local_ci.sh --changed origin/main  # by diff: quick (never compiles) if code changed, skipped if only docs changed
```

- The hook runs `--changed <remote sha>` only when pushing `main`, and only the fast checks (host tests + `esphome config`), never a compile. Full local builds: run `tools/local_ci.sh --full` by hand; the real secrets or `local/` are never touched.
- Skip: `SKIP_LOCAL_CI=1 git push` or `git push --no-verify`.
- If `firmware/idf/` exists and `idf.py` is available, full mode compiles it too; otherwise it prints that it was skipped.
- The log of each step is in `$TMPDIR/ltc-local-ci.*`, and the tail is shown on failure.

## CI toolchain

GitHub has two workflows: CI (`ci.yml`: host tests + `esphome config` of every target) and Build (`build.yml`: ESPHome compile + native ESP-IDF build) with ESP-IDF 5.5.6 and ESPHome 2026.10.2 (pinned in `ESPHOME_VERSION` of both files).
