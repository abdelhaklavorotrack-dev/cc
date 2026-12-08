# Contributing

## Before opening a pull request

Run the same cheap checks CI runs in its `hygiene` job:

```sh
tools/check_personal_paths.sh   # no C:/Users/... or /home/... paths in tracked files
tools/check_deps_pinned.sh      # every FetchContent dependency has a SHA-256 or a 40-char commit
tools/check_adr_sequence.sh     # docs/adr numbering has no gaps
tools/check_test_counts.sh      # no hand-written test counts in docs/workflows
tools/check_timing_asserts.sh   # wall-clock budgets are gated by NOVA_PERF_ASSERTS
tools/check_comment_style.sh origin/<base-branch>   # added comments follow docs/COMMENT_STYLE.md
tools/check_roadmap_ids.sh      # every P<n>-<nn> ID mentioned in docs exists in docs/ROADMAP.md
python3 tools/check_module_includes.py  # cross-module includes only reach linked modules (ADR 0017)
tools/check_stdio_logging.sh    # engine/app code logs through nova::log, never printf/cout
```

## Logging

Use `NOVA_INFO("Renderer", ...)` and the other `NOVA_*` macros from `nova/core/log.hpp`. Engine modules should
use the channel names in `nova/core/log_channels.hpp`. Two environment variables control output without a
rebuild:

```sh
NOVA_LOG="warn,physics=trace,renderer=debug"   # global level, then per-channel overrides (case-insensitive)
NOVA_LOG_FILE=logs/nova.log                    # also write a rotating log file
```

The Guerrilla app always writes `nova_last_run.log`, flushed after every line, for crash diagnostics.

Module layering itself is checked when CMake configures (`cmake/NovaLayers.cmake`, ADR 0017). A new module
needs a row there, and an upward or forbidden dependency fails configure with the offending edge.

## Formatting and static analysis

`.clang-format` and `.clang-tidy` live at the repository root. CI runs both on the C++ files a pull request
changes (the `lint` job). It does not run them on the whole tree, so old code is cleaned up as it is touched.

```sh
# format only what you changed
git diff --name-only origin/<base-branch> -- '*.cpp' '*.hpp' '*.inl' | xargs clang-format -i

# clang-tidy needs compile_commands.json; the presets export it
cmake --preset linux-gcc
git diff --name-only origin/<base-branch> -- '*.cpp' | xargs clang-tidy -p build/linux-gcc
```

## Tests

- `ctest --preset linux-gcc-debug` (or `windows-msvc-debug`) runs everything CI runs.
- Performance budgets are not checked by default because wall-clock limits fail on shared or sanitizer
  runners. Set `NOVA_PERF_ASSERTS=1` on an optimised build to enforce them. The timings are always printed.
- Optional large inputs: `NOVA_TEST_HDRI_16K=<path to .hdr>` enables the 16K HDRI loader check.
- CI publishes a JUnit report and a pass/fail summary for every run. Do not copy test counts into docs.

## Pull requests

Fill in the **Roadmap item** field of the PR template with an ID from [`ROADMAP.md`](ROADMAP.md) (for example
`P0-06`), or `none` for maintenance work.
